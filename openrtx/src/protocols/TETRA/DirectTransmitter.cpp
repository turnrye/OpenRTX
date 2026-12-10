/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <cstring>

#include "tetra/tetra_tx.h"

#include "protocols/TETRA/DirectTransmitter.hpp"

using namespace TETRA;

constexpr size_t DirectTransmitter::SLOT_BITS;
constexpr size_t DirectTransmitter::SPEECH_BITS;
constexpr size_t DirectTransmitter::TEXT_MAX;

DirectTransmitter::DirectTransmitter() : group(false)
{
    scn_init(&slots, nullptr, nullptr, 1);
}

DirectTransmitter::~DirectTransmitter()
{
}

void DirectTransmitter::init(const Sink sink, void *user, const uint16_t mcc,
                             const uint16_t mnc, const uint32_t issi)
{
    static constexpr unsigned MNC_BITS = 14;

    scn_init(&slots, sink, user, 1);
    slots.mni = (static_cast<uint32_t>(mcc) << MNC_BITS) | mnc;
    slots.src = issi;
    group = false;
}

void DirectTransmitter::startCall(const uint32_t dst, const bool group)
{
    uint8_t l3[L3_BYTES];
    struct scn_msg message = {};

    slots.dst = dst;
    this->group = group;
    message.msg_type = MSG_SETUP;
    message.l3 = l3;
    message.l3_bits = scn_l3_setup(l3, group, PRIORITY);
    repeat(message, SETUP_FRAMES);
}

void DirectTransmitter::speech(const uint8_t first[SPEECH_BITS],
                               const uint8_t second[SPEECH_BITS])
{
    static constexpr uint8_t OCCUPIED_FRAMES[] = { 6, 12 };

    if (slots.fn == LAST_FRAME)
        occupiedFrame();

    uint8_t tch[TCH_BITS];
    tetra_speech_encode_slot(first, second, tch);
    scn_tch(&slots, tch);
    scn_idle(&slots);

    // Slot 3 of frames 6 and 12 tells late comers about the call
    if ((slots.fn == OCCUPIED_FRAMES[0]) || (slots.fn == OCCUPIED_FRAMES[1])) {
        uint8_t l3[L3_BYTES];
        struct scn_msg message = {};
        message.msg_type = MSG_OCCUPIED;
        message.l3 = l3;
        message.l3_bits = scn_l3_setup(l3, group, PRIORITY);
        scn_dsb(&slots, &message);
    } else {
        scn_idle(&slots);
    }
    scn_idle(&slots);
}

void DirectTransmitter::endCall()
{
    uint8_t l3[L3_BYTES];

    if (slots.fn == LAST_FRAME)
        occupiedFrame();

    for (uint8_t frame = 0; frame < CEASED_FRAMES; frame++) {
        struct scn_msg message = {};
        message.msg_type = MSG_TX_CEASED;
        message.frame_countdown = CEASED_FRAMES - 1 - frame;
        message.l3 = l3;
        message.l3_bits = scn_l3_tx_ceased(l3, CAUSE_END);
        scn_stch(&slots, &message, &message, nullptr);
        alignFrame();
    }
}

void DirectTransmitter::sendStatus(const uint32_t dst, const uint16_t status)
{
    uint8_t l3[L3_BYTES];
    struct scn_msg message = {};

    slots.dst = dst;
    message.msg_type = MSG_SDS;
    message.l3 = l3;
    message.l3_bits = scn_l3_sds_status(l3, status);
    repeat(message, STATUS_FRAMES);
}

void DirectTransmitter::sendText(const uint32_t dst, const char *text)
{
    uint8_t l3[L3_BYTES];
    char bounded[TEXT_MAX + 1];
    struct scn_msg message = {};

    strncpy(bounded, text, TEXT_MAX);
    bounded[TEXT_MAX] = '\0';

    slots.dst = dst;
    message.msg_type = MSG_SDS;
    message.l3 = l3;
    message.l3_bits = scn_l3_sds_text(l3, bounded, true);

    // The head goes in a sync burst, twice a frame; the rest in fragments
    unsigned rest = 0;
    if (message.l3_bits > SYNC_L3_BITS)
        rest = message.l3_bits - SYNC_L3_BITS;
    const uint8_t fragments = (rest + FRAG_BITS - 1) / FRAG_BITS;

    unsigned offset = 0;
    for (uint8_t frame = 0; frame < TEXT_HEAD_FRAMES; frame++) {
        message.frame_countdown = TEXT_HEAD_FRAMES - 1 - frame;
        alignFrame();
        offset = scn_dsb_frag(&slots, &message, fragments);
        scn_idle(&slots);
        scn_dsb_frag(&slots, &message, fragments);
        scn_idle(&slots);
    }

    for (uint8_t fragment = 0; fragment < fragments; fragment++) {
        if (slots.fn == LAST_FRAME) {
            scn_idle(&slots);
            alignFrame();
        }

        const bool last = (fragment == (fragments - 1));
        offset += scn_schf_frag(&slots, &message, offset, last);
        alignFrame();
    }
}

void DirectTransmitter::idle(const uint8_t frames)
{
    static constexpr unsigned FRAME_SLOTS = 4;

    alignFrame();
    for (unsigned slot = 0; slot < (frames * FRAME_SLOTS); slot++)
        scn_idle(&slots);
}

void DirectTransmitter::repeat(struct scn_msg &message, const uint8_t frames)
{
    for (uint8_t frame = 0; frame < frames; frame++) {
        message.frame_countdown = frames - 1 - frame;
        alignFrame();
        scn_dsb(&slots, &message);
        scn_idle(&slots);
        scn_dsb(&slots, &message);
        scn_idle(&slots);
    }
}

void DirectTransmitter::occupiedFrame()
{
    uint8_t l3[L3_BYTES];
    struct scn_msg message = {};

    message.msg_type = MSG_OCCUPIED;
    message.l3 = l3;
    message.l3_bits = scn_l3_setup(l3, group, PRIORITY);
    repeat(message, 1);
}

void DirectTransmitter::alignFrame()
{
    while (slots.tn != 1)
        scn_idle(&slots);
}

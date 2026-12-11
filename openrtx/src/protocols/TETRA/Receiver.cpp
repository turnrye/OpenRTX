/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <algorithm>
#include <cstring>
#include "protocols/TETRA/Receiver.hpp"

using namespace TETRA;

constexpr uint32_t Receiver::SAMPLE_RATE;
constexpr size_t Receiver::BLOCK_MAX;
constexpr uint8_t Receiver::MAX_GROUPS;
constexpr size_t Receiver::SOFT_MAX;

Receiver::Receiver() :
    config(), groups(), seenBlocks(0), frontDelay(0), mode(Mode::TMO)
{
}

Receiver::~Receiver()
{
    terminate();
}

void Receiver::init(const Mode mode, const struct tetra_rx_config &config,
                    const struct dqpskCalibration &calibration)
{
    this->mode = mode;
    this->config = config;
    frontDelay = calibration.frontDelay;
    this->config.ngroups = std::min(config.ngroups, MAX_GROUPS);
    for (uint8_t i = 0; i < this->config.ngroups; i++)
        groups[i] = config.groups[i];
    this->config.groups = groups.data();

    soft = std::make_unique<int8_t[]>(SOFT_MAX);
    if (mode == Mode::TMO) {
        tmo = std::make_unique<struct tetra_tmo_rx>();
        demodulator.init(calibration,
                         Modem::DqpskDemodulator::Timing::CONTINUOUS);
    } else {
        dmo = std::make_unique<struct tetra_dmo_rx>();
        demodulator.init(calibration, Modem::DqpskDemodulator::Timing::BURST);
    }

    startStack();
}

void Receiver::terminate()
{
    demodulator.terminate();
    tmo.reset();
    dmo.reset();
    soft.reset();
}

void Receiver::restart()
{
    demodulator.reset();
    startStack();
}

void Receiver::process(const int16_t *in, const size_t len)
{
    size_t count = demodulator.process(in, len, soft.get());

    if (mode == Mode::TMO)
        tetra_tmo_push_soft(tmo.get(), soft.get(), count);
    else
        tetra_dmo_push_soft(dmo.get(), soft.get(), count);

    /* Blocks that decode tell the demodulator that its timing is right */
    uint32_t now = blocks();
    if (now != seenBlocks) {
        seenBlocks = now;
        demodulator.signalOk();
    }
}

void Receiver::setSlots(const uint8_t mask)
{
    if (mode == Mode::TMO)
        tetra_tmo_set_slots(tmo.get(), mask);
}

bool Receiver::locked() const
{
    if (mode == Mode::TMO)
        return tetra_tmo_locked(tmo.get());

    return tetra_dmo_locked(dmo.get());
}

uint32_t Receiver::blocks() const
{
    if (mode == Mode::TMO)
        return tetra_tmo_crc_ok(tmo.get());

    return tetra_dmo_crc_ok(dmo.get());
}

void Receiver::channelBlocks(const enum tetra_tmo_channel channel,
                             uint32_t &good, uint32_t &bad) const
{
    good = 0;
    bad = 0;
    if (mode == Mode::TMO) {
        tetra_tmo_channel_counts(tmo.get(), channel, &good, &bad);
        return;
    }

    // Direct mode has the same blocks but for the access assignment
    switch (channel) {
        case TETRA_TMO_CH_BSCH:
            tetra_dmo_channel_counts(dmo.get(), TETRA_DMO_CH_SCH_S, &good,
                                     &bad);
            break;
        case TETRA_TMO_CH_SCH_HD:
            tetra_dmo_channel_counts(dmo.get(), TETRA_DMO_CH_SCH_H, &good,
                                     &bad);
            break;
        case TETRA_TMO_CH_SCH_F:
            tetra_dmo_channel_counts(dmo.get(), TETRA_DMO_CH_SCH_F, &good,
                                     &bad);
            break;
        default:
            break;
    }
}

bool Receiver::slotTime(struct tetra_time &time, int32_t &ago) const
{
    int32_t bits;

    if (mode == Mode::TMO) {
        if (tetra_tmo_slot_time(tmo.get(), &time, &bits) == false)
            return false;

        ago = demodulator.lag(bits) + frontDelay;
        return true;
    }

    if (tetra_dmo_slot_time(dmo.get(), &time, &bits) == false)
        return false;

    ago = demodulator.lag(bits) + frontDelay;
    return true;
}

const struct tetra_cell *Receiver::cell() const
{
    if (mode != Mode::TMO)
        return nullptr;

    return tetra_tmo_cell(tmo.get());
}

void Receiver::startStack()
{
    if (mode == Mode::TMO)
        tetra_tmo_init(tmo.get(), &config);
    else
        tetra_dmo_init(dmo.get(), &config);

    seenBlocks = 0;
}

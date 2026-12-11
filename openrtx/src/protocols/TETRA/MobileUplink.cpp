/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <tetra/tetra_coding.h>
#include <tetra/tetra_tx.h>
#include <cstring>

#include "protocols/TETRA/MobileUplink.hpp"

using namespace TETRA;

constexpr size_t MobileUplink::HALF_BITS;
constexpr size_t MobileUplink::FULL_BITS;
constexpr size_t MobileUplink::BLOCKS_MAX;
constexpr size_t MobileUplink::TEXT_MAX;
constexpr size_t MobileUplink::BURST_BITS;
constexpr size_t MobileUplink::NORMAL_BITS;
constexpr size_t MobileUplink::STOLEN_BITS;
constexpr size_t MobileUplink::SPEECH_BITS;

/* Mobility management PDU types of the uplink, clause 16.10.39 */
enum mmType {
    MM_U_LOCATION_UPDATE_DEMAND = 2,
    MM_U_ATTACH_DETACH_GROUP = 7,
    MM_U_ATTACH_DETACH_GROUP_ACK = 8,
};

/* Call control PDU types of the uplink, clause 14.8.28 */
enum cmceType {
    CMCE_U_CONNECT = 2,
    CMCE_U_DISCONNECT = 4,
    CMCE_U_SETUP = 7,
    CMCE_U_STATUS = 8,
    CMCE_U_TX_CEASED = 9,
    CMCE_U_TX_DEMAND = 10,
    CMCE_U_SDS_DATA = 15,
};

static constexpr uint8_t PARTY_SSI = 1;        ///< Called party type: SSI.
static constexpr uint8_t COMM_GROUP = 1;       ///< Point to multipoint.
static constexpr uint8_t PRIORITY_NONE = 0;    ///< Priority not defined.
static constexpr uint8_t CAUSE_USER = 1;       ///< User requested disconnect.
static constexpr uint8_t SDS_LENGTH_DATA = 3;  ///< User defined data 4.
static constexpr uint8_t SDS_TL_TEXT = 0x82;   ///< Text messaging, SDS-TL.
static constexpr uint8_t REPORT_RECEIVED = 1;  ///< Report when received.
static constexpr uint8_t SDS_TL_REPORT = 1;    ///< SDS-REPORT.
static constexpr uint8_t STATUS_RECEIVED = 0;  ///< Receipt acknowledged.
static constexpr uint8_t CODING_LATIN1 = 1;    ///< ISO 8859-1.
static constexpr uint8_t ELEMENT_GROUP_UL = 8; ///< Group identity uplink.

static constexpr size_t BLOCK_CODED = 216;     ///< Coded bits of half a burst.

MobileUplink::MobileUplink() : sduBits(0), issi(0), sendNumber(0)
{
}

MobileUplink::~MobileUplink()
{
}

void MobileUplink::init(const uint32_t issi)
{
    this->issi = issi;
    sduBits = 0;
    sendNumber = 0;
}

size_t MobileUplink::acknowledge(const uint8_t number)
{
    sduBits = 0;
    put(LLC_BL_ACK, 4);
    put(number & 1, 1);

    return finish();
}

size_t MobileUplink::locationUpdate(const Update type)
{
    static constexpr uint8_t CLASS_BITS = 24;

    begin(PROTO_MM);
    put(MM_U_LOCATION_UPDATE_DEMAND, 4);
    put(static_cast<uint8_t>(type), 3);
    put(0, 1); // no request to append the location area
    put(0, 1); // ciphering off
    put(1, 1); // optional elements follow
    put(1, 1); // class of MS: one carrier, one slot, clear speech
    put(0, CLASS_BITS);
    put(0, 4); // no energy saving, location area, SSI, address extension
    put(0, 1); // no further element

    return finish();
}

size_t MobileUplink::groupAttachment(const uint32_t gssi, const bool attach)
{
    static constexpr uint8_t ATTACH_BITS = 6 + 1 + 3 + 2 + 24;

    begin(PROTO_MM);
    put(MM_U_ATTACH_DETACH_GROUP, 4);
    put(0, 1); // no report of the groups asked
    put(0, 1); // amendment of the groups attached
    put(1, 1); // optional elements follow
    put(0, 1); // no group report response
    put(1, 1); // an element with a length follows
    put(ELEMENT_GROUP_UL, 4);
    put(attach ? ATTACH_BITS : (ATTACH_BITS - 1), 11);
    put(1, 6);     // one group
    if (attach) {
        put(0, 1); // attachment
        put(0, 3); // class of usage 1
    } else {
        put(1, 1); // detachment
        put(1, 2); // by the user
    }
    put(0, 2);     // a GSSI
    put(gssi, 24);
    put(0, 1);     // no further element

    return finish();
}

size_t MobileUplink::setup(const uint32_t dst, const bool group)
{
    begin(PROTO_CMCE);
    put(CMCE_U_SETUP, 5);
    put(0, 4); // area not defined
    put(0, 1); // no hook signalling
    put(0, 1); // simplex
    put(0, 3); // speech
    put(0, 1); // not encrypted end to end
    put(group ? COMM_GROUP : 0, 2);
    put(0, 2); // TETRA encoded speech
    put(1, 1); // request to transmit
    put(PRIORITY_NONE, 4);
    put(0, 2); // presentation of our identity not restricted
    putCalled(dst);
    put(0, 1); // no optional element

    return finish();
}

size_t MobileUplink::connect(const uint16_t callId)
{
    begin(PROTO_CMCE);
    put(CMCE_U_CONNECT, 5);
    put(callId, 14);
    put(0, 1); // no hook signalling
    put(0, 1); // simplex
    put(0, 1);

    return finish();
}

size_t MobileUplink::txDemand(const uint16_t callId)
{
    begin(PROTO_CMCE);
    put(CMCE_U_TX_DEMAND, 5);
    put(callId, 14);
    put(0, 2); // low priority
    put(0, 1); // clear
    put(0, 1); // reserved
    put(0, 1);

    return finish();
}

size_t MobileUplink::txCeased(const uint16_t callId)
{
    begin(PROTO_CMCE);
    put(CMCE_U_TX_CEASED, 5);
    put(callId, 14);
    put(0, 1);

    return finish();
}

size_t MobileUplink::disconnect(const uint16_t callId)
{
    begin(PROTO_CMCE);
    put(CMCE_U_DISCONNECT, 5);
    put(callId, 14);
    put(CAUSE_USER, 5);
    put(0, 1);

    return finish();
}

size_t MobileUplink::status(const uint32_t dst, const uint16_t status)
{
    begin(PROTO_CMCE);
    put(CMCE_U_STATUS, 5);
    put(0, 4); // area not defined
    putCalled(dst);
    put(status, 16);
    put(0, 1);

    return finish();
}

size_t MobileUplink::text(const uint32_t dst, const char *text,
                          const uint8_t reference)
{
    static constexpr size_t TL_HEADER = 8 + 4 + 2 + 1 + 1 + 8 + 1 + 7;
    const size_t length = strnlen(text, TEXT_MAX);

    begin(PROTO_CMCE);
    put(CMCE_U_SDS_DATA, 5);
    put(0, 4); // area not defined
    putCalled(dst);
    put(SDS_LENGTH_DATA, 2);
    put(TL_HEADER + (8 * length), 11);
    put(SDS_TL_TEXT, 8);
    put(0, 4); // SDS-TRANSFER
    put(REPORT_RECEIVED, 2);
    put(0, 1); // the report may come in short form
    put(0, 1); // no storage
    put(reference, 8);
    put(0, 1); // no time stamp
    put(CODING_LATIN1, 7);
    for (size_t i = 0; i < length; i++)
        put(static_cast<uint8_t>(text[i]), 8);
    put(0, 1);

    return finish();
}

size_t MobileUplink::report(const uint32_t dst, const uint8_t reference)
{
    static constexpr size_t REPORT_BITS = 8 + 4 + 1 + 2 + 1 + 8 + 8;

    begin(PROTO_CMCE);
    put(CMCE_U_SDS_DATA, 5);
    put(0, 4); // area not defined
    putCalled(dst);
    put(SDS_LENGTH_DATA, 2);
    put(REPORT_BITS, 11);
    put(SDS_TL_TEXT, 8);
    put(SDS_TL_REPORT, 4);
    put(0, 1); // no acknowledgement of the report asked
    put(0, 2); // reserved
    put(0, 1); // no storage
    put(STATUS_RECEIVED, 8);
    put(reference, 8);
    put(0, 1);

    return finish();
}

size_t MobileUplink::groupAck()
{
    begin(PROTO_MM);
    put(MM_U_ATTACH_DETACH_GROUP_ACK, 4);
    put(0, 1); // every group accepted
    put(0, 1); // no optional elements

    return finish();
}

void MobileUplink::controlBurst(const Block &block, const uint16_t mcc,
                                const uint16_t mnc, const uint8_t colour,
                                uint8_t burst[BURST_BITS])
{
    static constexpr size_t CODED_BITS = 168;
    uint8_t coded[CODED_BITS];

    tetra_encode_sch(TETRA_SCH_HU, block.bits.data(),
                     tetra_scramb_init(tetra_tmo_colour_code(mcc, mnc, colour)),
                     coded);
    tetra_tmo_build_cb(burst, coded);
}

bool MobileUplink::stolen(Block &block) const
{
    // MAC-DATA: type, fill bit, not encrypted, our short identity, then
    // the length in octets
    static constexpr size_t DATA_HEADER = 2 + 1 + 1 + 2 + 24 + 1 + 6;
    const size_t bits = DATA_HEADER + sduBits;
    const size_t octets = (bits + 7) / 8;
    if ((octets * 8) > STOLEN_BITS)
        return false;

    const bool fill = ((octets * 8) != bits);
    block.bits.fill(0);
    block.length = STOLEN_BITS;
    block.bits[2] = fill ? 1 : 0;

    size_t at = 6;
    for (uint8_t bit = 24; bit > 0; bit--)
        block.bits[at++] = (issi >> (bit - 1)) & 1;
    at++; // a length follows
    for (uint8_t bit = 6; bit > 0; bit--)
        block.bits[at++] = (octets >> (bit - 1)) & 1;
    for (size_t i = 0; i < sduBits; i++)
        block.bits[at++] = sdu[i];
    if (fill)
        block.bits[at] = 1;

    // What is left of the half slot reads as a null PDU
    return true;
}

void MobileUplink::stealingBurst(const Block &block, const uint8_t *speech,
                                 const uint16_t mcc, const uint16_t mnc,
                                 const uint8_t colour,
                                 uint8_t burst[NORMAL_BITS])
{
    const uint32_t scrambling =
        tetra_scramb_init(tetra_tmo_colour_code(mcc, mnc, colour));
    uint8_t first[BLOCK_CODED];
    uint8_t second[BLOCK_CODED];

    tetra_encode_sch(TETRA_SCH_H, block.bits.data(), scrambling, first);
    tetra_speech_encode_half(speech, second);
    tetra_scramble(second, sizeof(second), scrambling);
    tetra_tmo_build_nub(burst, first, second, true);
}

void MobileUplink::normalBurst(const Block &block, const uint16_t mcc,
                               const uint16_t mnc, const uint8_t colour,
                               uint8_t burst[NORMAL_BITS])
{
    uint8_t coded[2 * BLOCK_CODED];

    tetra_encode_sch(TETRA_SCH_F, block.bits.data(),
                     tetra_scramb_init(tetra_tmo_colour_code(mcc, mnc, colour)),
                     coded);
    tetra_tmo_build_nub(burst, coded, &coded[BLOCK_CODED], false);
}

void MobileUplink::trafficBurst(const uint8_t *first, const uint8_t *second,
                                const uint16_t mcc, const uint16_t mnc,
                                const uint8_t colour,
                                uint8_t burst[NORMAL_BITS])
{
    uint8_t coded[2 * BLOCK_CODED];

    tetra_speech_encode_slot(first, second, coded);
    tetra_scramble(coded, sizeof(coded),
                   tetra_scramb_init(tetra_tmo_colour_code(mcc, mnc, colour)));
    tetra_tmo_build_nub(burst, coded, &coded[BLOCK_CODED], false);
}

void MobileUplink::begin(const uint8_t protocol)
{
    sduBits = 0;
    put(LLC_BL_DATA, 4);
    put(sendNumber, 1);
    put(protocol, 3);
}

void MobileUplink::put(const uint32_t value, const uint8_t width)
{
    for (uint8_t bit = width; (bit > 0) && (sduBits < SDU_MAX); bit--)
        sdu[sduBits++] = (value >> (bit - 1)) & 1;
}

void MobileUplink::putCalled(const uint32_t ssi)
{
    put(PARTY_SSI, 2);
    put(ssi, 24);
}

size_t MobileUplink::finish()
{
    const size_t wholeRoom = HALF_BITS - ACCESS_HEADER;
    const size_t startRoom = HALF_BITS - ACCESS_FRAG;
    const size_t fragRoom = FULL_BITS - FRAG_HEADER;
    const size_t endRoom = FULL_BITS - END_HEADER;

    // The whole message in the MAC-ACCESS
    Block &first = blocks[0];
    first.length = HALF_BITS;
    if (sduBits <= wholeRoom) {
        size_t at = macAddress(first, sduBits < wholeRoom);
        first.bits[at++] = 0; // no optional field
        payload(first, at, 0, sduBits, sduBits < wholeRoom);
        return 1;
    }

    // Its start in the MAC-ACCESS, which asks for the slots of the rest
    size_t rest = sduBits - startRoom;
    size_t slots = 1;
    while (rest > (endRoom + ((slots - 1) * fragRoom)))
        slots++;

    size_t at = macAddress(first, false);
    first.bits[at++] = 1; // optional field
    first.bits[at++] = 1; // capacity request
    first.bits[at++] = 1; // start of fragmentation
    for (uint8_t bit = 4; bit > 0; bit--)
        first.bits[at++] = (slots >> (bit - 1)) & 1;
    payload(first, at, 0, startRoom, false);

    size_t from = startRoom;
    size_t count = 1;
    for (; (rest > endRoom) && (count < (BLOCKS_MAX - 1)); count++) {
        Block &frag = blocks[count];
        frag.length = FULL_BITS;
        frag.bits[0] = 0; // MAC-FRAG
        frag.bits[1] = 1;
        frag.bits[2] = 0;
        frag.bits[3] = 0; // no fill bits
        payload(frag, FRAG_HEADER, from, fragRoom, false);
        from += fragRoom;
        rest -= fragRoom;
    }

    // MAC-END, with its length in octets
    Block &last = blocks[count];
    if (rest > endRoom)
        rest = endRoom;
    const size_t octets = (END_HEADER + rest + 7) / 8;
    last.length = FULL_BITS;
    last.bits[0] = 0;
    last.bits[1] = 1;
    last.bits[2] = 1;
    const bool fill = ((END_HEADER + rest) % 8) != 0;
    last.bits[3] = fill ? 1 : 0;
    for (uint8_t bit = 6; bit > 0; bit--)
        last.bits[10 - bit] = (octets >> (bit - 1)) & 1;
    payload(last, END_HEADER, from, rest, fill);

    return count + 1;
}

size_t MobileUplink::macAddress(Block &block, const bool fill) const
{
    size_t at = 0;
    block.bits[at++] = 0; // MAC-ACCESS
    block.bits[at++] = fill ? 1 : 0;
    block.bits[at++] = 0; // not encrypted
    block.bits[at++] = 0; // the address is an SSI
    block.bits[at++] = 0;
    for (uint8_t bit = 24; bit > 0; bit--)
        block.bits[at++] = (issi >> (bit - 1)) & 1;

    return at;
}

void MobileUplink::payload(Block &block, size_t at, const size_t from,
                           const size_t count, const bool fill) const
{
    memcpy(&block.bits[at], &sdu[from], count);
    at += count;

    // Fill bits: a one, then zeros to the end of the block
    if (fill && (at < block.length))
        block.bits[at++] = 1;
    while (at < block.length)
        block.bits[at++] = 0;
}

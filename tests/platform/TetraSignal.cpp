/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <tetra/tetra.h>
#include <tetra/tetra_coding.h>
#include <tetra/tetra_tx.h>
#include <cstring>
#include "TetraSignal.hpp"

extern "C" {
#include "dmo_scenario.h"
}

constexpr size_t TetraDownlink::SLOT_BITS;
constexpr size_t TetraDownlink::SPEECH_BITS;
constexpr size_t TetraDownlink::SCHF_BITS;
constexpr size_t TetraDownlink::SCHH_BITS;
constexpr size_t TetraDownlink::END_GAP;
constexpr size_t TetraDirect::REFERENCE_TRAFFIC;
constexpr size_t TetraDirect::BURST_BITS;
constexpr size_t TetraDirect::GUARD_BITS;

// MAC, LLC and MLE values of EN 300 392-2
static constexpr uint32_t MAC_RESOURCE = 0;
static constexpr uint32_t MAC_BROADCAST = 2;
static constexpr uint32_t ADDR_NULL = 0;
static constexpr uint32_t ADDR_SSI = 1;
static constexpr uint32_t ADDR_SSI_MARKER = 6;
static constexpr uint32_t LLC_BL_DATA = 1;
static constexpr uint32_t LLC_BL_UDATA = 2;
static constexpr uint32_t LLC_BL_ACK = 3;
static constexpr size_t LLC_TYPE_BITS = 4;
static constexpr uint32_t BROADCAST_ACCESS_DEFINE = 1;
static constexpr uint32_t ACCESS_DEFAULT_A = 2; // SYSINFO option field
static constexpr uint32_t GRANT_ONE_SLOT = 1;   // capacity allocation
static constexpr uint8_t ACCESS_IMMEDIATE = 15; // IMM: at once
static constexpr uint8_t ACCESS_WAIT = 5;       // WT
static constexpr uint8_t ACCESS_SENDINGS = 5;   // Nu
static constexpr uint32_t MLE_CMCE = 2;
static constexpr uint32_t MLE_MM = 1;
static constexpr uint32_t MLE_MLE = 5;
static constexpr uint32_t MLE_NWRK_BROADCAST = 2;
static constexpr uint32_t PARTY_SSI = 1;
static constexpr size_t SSI_BITS = 24;
static constexpr size_t CALL_ID_BITS = 14;
static constexpr size_t MAC_HEADER_BITS = 16; // up to the address

// CMCE downlink PDU types, table 14.1 of EN 300 392-2
enum class Cmce : uint32_t {
    CALL_PROCEEDING = 1,
    CONNECT = 2,
    CONNECT_ACK = 3,
    RELEASE = 6,
    SETUP = 7,
    STATUS = 8,
    TX_CEASED = 9,
    TX_GRANTED = 11,
    SDS_DATA = 15,
};

// MM downlink PDU types, table 16.1 of EN 300 392-2
enum class Mm : uint32_t {
    AUTHENTICATION = 1,
    LOCATION_ACCEPT = 5,
    LOCATION_REJECT = 7,
    GROUP_ASSIGN = 10,
    GROUP_ACK = 11,
};

// System information of the cell: 300 MHz band, +12.5 kHz offset
static constexpr uint32_t BAND = 3;
static constexpr uint32_t OFFSET = 3;
static constexpr uint32_t LOCATION_AREA = 77;
static constexpr uint32_t HYPERFRAME = 66;

// Where libtetra's scenario puts a burst in its slot of 510 bits
static constexpr size_t SCENARIO_BURST_START = 34;

static void beginCmce(TetraBits &pdu, const Cmce type)
{
    pdu.put(LLC_BL_UDATA, 4);
    pdu.put(MLE_CMCE, 3);
    pdu.put(static_cast<uint32_t>(type), 5);
}

static void beginMm(TetraBits &pdu, const Mm type)
{
    pdu.put(LLC_BL_UDATA, 4);
    pdu.put(MLE_MM, 3);
    pdu.put(static_cast<uint32_t>(type), 4);
}

static void nullPdu(TetraBits &block)
{
    block.put(MAC_RESOURCE, 2);
    block.put(0, 1 + 4);
    block.put(2, 6); // two octets
    block.put(ADDR_NULL, 3);
}

void TetraBits::put(const uint32_t value, const size_t width)
{
    for (size_t i = 0; i < width; i++)
        bits.push_back((value >> (width - 1 - i)) & 1);
}

void TetraBits::put(const TetraBits &other)
{
    bits.insert(bits.end(), other.bits.begin(), other.bits.end());
}

void TetraBits::fillTo(const size_t end)
{
    if (bits.size() >= end)
        return;

    bits.push_back(1);
    bits.resize(end, 0);
}

TetraDownlink::TetraDownlink(const uint16_t mcc, const uint16_t mnc,
                             const uint8_t colour, const uint16_t carrier) :
    lastFrame(SPEECH_BITS, 0),
    scrambling(tetra_scramb_init(tetra_tmo_colour_code(mcc, mnc, colour))),
    acknowledged(0), mcc(mcc), mnc(mnc), carrier(carrier), colour(colour),
    band(BAND), offset(OFFSET), tn(1), fn(17), mn(1), trafficSlot(0),
    trafficMarker(0), nextMarker(0), linkNumber(0),
    accessImmediate(ACCESS_IMMEDIATE), accessWait(ACCESS_WAIT),
    accessSendings(ACCESS_SENDINGS), callPriority(0),
    textReference(FIRST_REFERENCE), accessLong(false), grant(false),
    synced(false)
{
}

TetraDownlink::~TetraDownlink()
{
}

void TetraDownlink::setBand(const uint8_t band, const uint8_t offset)
{
    this->band = band;
    this->offset = offset;
}

void TetraDownlink::sdsText(const uint32_t dst, const uint32_t src,
                            const char *text, const bool report)
{
    const size_t len = strlen(text);
    const size_t octets = ((7 * len) + 7) / 8;
    std::vector<uint8_t> packed(octets + 1, 0);

    // 7 bit characters packed the GSM way, the first in the low bits
    for (size_t i = 0; i < len; i++) {
        const uint32_t value = static_cast<uint8_t>(text[i]) & 0x7F;
        const size_t bit = 7 * i;

        packed[bit / 8] |= static_cast<uint8_t>(value << (bit % 8));
        if ((bit % 8) > 1)
            packed[(bit / 8) + 1] |= static_cast<uint8_t>(value
                                                          >> (8 - (bit % 8)));
    }

    TetraBits pdu;
    beginCmce(pdu, Cmce::SDS_DATA);
    pdu.put(PARTY_SSI, 2);
    pdu.put(src, SSI_BITS);
    pdu.put(3, 2);              // user defined data 4
    pdu.put(32 + (8 * octets), 11);
    pdu.put(0x82, 8);           // protocol: text messaging with SDS-TL
    pdu.put(0, 4);              // SDS-TRANSFER
    pdu.put(report ? 1 : 0, 2); // report of the receipt asked, or none
    pdu.put(0, 1 + 1);          // no short form report, no storage
    pdu.put(textReference++, 8);
    pdu.put(0, 1);              // no time stamp
    pdu.put(0, 7);              // 7 bit alphabet
    for (size_t i = 0; i < octets; i++)
        pdu.put(packed[i], 8);
    pdu.put(0, 1);

    resource(dst, pdu, TetraBits(), 0);
}

void TetraDownlink::sdsStatus(const uint32_t dst, const uint32_t src,
                              const uint16_t status)
{
    TetraBits pdu;
    beginCmce(pdu, Cmce::STATUS);
    pdu.put(PARTY_SSI, 2);
    pdu.put(src, SSI_BITS);
    pdu.put(status, 16);
    pdu.put(0, 1);

    resource(dst, pdu, TetraBits(), 0);
}

void TetraDownlink::sdsReport(const uint32_t dst, const uint32_t src,
                              const uint8_t reference, const uint8_t status)
{
    TetraBits pdu;
    beginCmce(pdu, Cmce::SDS_DATA);
    pdu.put(PARTY_SSI, 2);
    pdu.put(src, SSI_BITS);
    pdu.put(3, 2);         // user defined data 4
    pdu.put(32, 11);
    pdu.put(0x82, 8);      // protocol: text messaging with SDS-TL
    pdu.put(1, 4);         // SDS-REPORT
    pdu.put(0, 1 + 2 + 1); // no acknowledgement, no storage
    pdu.put(status, 8);
    pdu.put(reference, 8);
    pdu.put(0, 1);

    resource(dst, pdu, TetraBits(), 0);
}

void TetraDownlink::locationAccept(const uint32_t dst)
{
    TetraBits pdu;
    beginMm(pdu, Mm::LOCATION_ACCEPT);
    pdu.put(3, 3); // ITSI attach
    pdu.put(0, 1); // no optional elements

    resource(dst, pdu, TetraBits(), 0);
}

void TetraDownlink::locationReject(const uint32_t dst, const uint8_t cause)
{
    TetraBits pdu;
    beginMm(pdu, Mm::LOCATION_REJECT);
    pdu.put(3, 3); // ITSI attach
    pdu.put(cause, 5);
    pdu.put(0, 1); // ciphering off
    pdu.put(0, 1); // no optional elements

    resource(dst, pdu, TetraBits(), 0);
}

void TetraDownlink::groupAssign(const uint32_t dst, const uint32_t gssi,
                                const bool detach)
{
    static constexpr uint32_t ELEMENT_GROUP_DL = 7;
    static constexpr uint32_t ATTACH_BITS = 6 + 1 + 2 + 3 + 2 + 24;

    TetraBits pdu;
    beginMm(pdu, Mm::GROUP_ASSIGN);
    pdu.put(0, 1); // no report asked
    pdu.put(1, 1); // acknowledgement asked
    pdu.put(0, 1); // amendment of the groups attached
    pdu.put(1, 1); // optional elements follow
    pdu.put(1, 1); // an element with a length follows
    pdu.put(ELEMENT_GROUP_DL, 4);
    pdu.put(detach ? (ATTACH_BITS - 3) : ATTACH_BITS, 11);
    pdu.put(1, 6); // one group
    if (detach) {
        pdu.put(1, 1);
        pdu.put(0, 2); // reason not known
    } else {
        pdu.put(0, 1);
        pdu.put(3, 2); // until the next location update
        pdu.put(0, 3); // class of usage 1
    }
    pdu.put(0, 2);     // a GSSI
    pdu.put(gssi, SSI_BITS);
    pdu.put(0, 1);     // no further element

    resource(dst, pdu, TetraBits(), 0);
}

void TetraDownlink::neighbour(const uint32_t dst, const uint16_t carrier)
{
    TetraBits pdu;
    pdu.put(LLC_BL_UDATA, 4);
    pdu.put(MLE_MLE, 3);
    pdu.put(MLE_NWRK_BROADCAST, 3);
    pdu.put(0, 16); // cell re-select parameters
    pdu.put(0, 2);  // load of the cell not known
    pdu.put(1, 1);  // optional elements follow
    pdu.put(0, 1);  // no network time
    pdu.put(1, 1);  // neighbour cells
    pdu.put(1, 3);  // one of them
    pdu.put(1, 5);  // its identifier
    pdu.put(0, 2);  // no kind of reselection announced
    pdu.put(0, 1);  // not synchronised to this cell
    pdu.put(0, 2);  // load not known
    pdu.put(carrier, 12);
    pdu.put(0, 1);  // nothing optional about it

    resource(dst, pdu, TetraBits(), 0);
}

void TetraDownlink::groupAck(const uint32_t dst, const bool rejected)
{
    TetraBits pdu;
    beginMm(pdu, Mm::GROUP_ACK);
    pdu.put(rejected ? 1 : 0, 1);
    pdu.put(0, 1 + 1); // reserved, no optional elements

    resource(dst, pdu, TetraBits(), 0);
}

void TetraDownlink::authenticationDemand(const uint32_t dst)
{
    TetraBits pdu;
    beginMm(pdu, Mm::AUTHENTICATION);
    pdu.put(0, 2);          // demand
    pdu.put(0x1234567, 32); // a random challenge and seed
    pdu.put(0x89ABCDE, 32);
    pdu.put(0x1357, 16);
    pdu.put(0, 32);
    pdu.put(0, 32);
    pdu.put(0, 16);
    pdu.put(0, 1);

    resource(dst, pdu, TetraBits(), 0);
}

void TetraDownlink::callProceeding(const uint32_t dst, const uint16_t callId)
{
    TetraBits pdu;
    beginCmce(pdu, Cmce::CALL_PROCEEDING);
    pdu.put(callId, CALL_ID_BITS);
    pdu.put(0, 3 + 1 + 1); // time-out, hook method, simplex
    pdu.put(0, 1);         // no optional elements

    resource(dst, pdu, TetraBits(), 0);
}

void TetraDownlink::connect(const uint32_t dst, const uint16_t callId,
                            const bool acknowledge)
{
    TetraBits pdu;
    beginCmce(pdu, acknowledge ? Cmce::CONNECT_ACK : Cmce::CONNECT);
    pdu.put(callId, CALL_ID_BITS);
    pdu.put(0, 4);         // time-out
    if (acknowledge == false)
        pdu.put(0, 1 + 1); // hook method, simplex
    pdu.put(0, 2);         // transmission granted
    pdu.put(0, 1);         // requests to transmit allowed
    if (acknowledge == false)
        pdu.put(0, 1);     // not the owner of the call
    pdu.put(0, 1);         // no optional elements

    resource(dst, pdu, TetraBits(), 0);
}

void TetraDownlink::setAcknowledged(const uint32_t issi)
{
    acknowledged = issi;
}

void TetraDownlink::setAccess(const uint8_t immediate, const uint8_t wait,
                              const uint8_t sendings, const bool longFrame)
{
    accessImmediate = immediate;
    accessWait = wait;
    accessSendings = sendings;
    accessLong = longFrame;
}

void TetraDownlink::accessDefine(const uint8_t immediate, const uint8_t wait,
                                 const uint8_t sendings, const bool longFrame)
{
    TetraBits block;
    block.put(MAC_BROADCAST, 2);
    block.put(BROADCAST_ACCESS_DEFINE, 2);
    block.put(0, 1 + 2); // common control channel, access code A
    putAccess(block, immediate, wait, sendings, longFrame);
    block.put(0, 2 + 3); // no optional field, filler

    nullPdu(block);
    block.fillTo(SCHF_BITS);
    blocks.push_back(block.bits);
}

void TetraDownlink::linkAck(const uint32_t dst, const uint8_t number)
{
    TetraBits pdu;
    pdu.put(LLC_BL_ACK, LLC_TYPE_BITS);
    pdu.put(number & 1u, 1);
    resource(dst, pdu, TetraBits(), 0);
}

void TetraDownlink::slotGrant(const uint32_t dst)
{
    grant = true;
    resource(dst, TetraBits(), TetraBits(), 0);
}

void TetraDownlink::putAccess(TetraBits &pdu, const uint8_t immediate,
                              const uint8_t wait, const uint8_t sendings,
                              const bool longFrame)
{
    pdu.put(immediate, 4);
    pdu.put(wait, 4);
    pdu.put(sendings, 4);
    pdu.put(longFrame ? 1 : 0, 1);
    pdu.put(0, 4 + 3); // time slot pointer, minimum priority
}

void TetraDownlink::txGranted(const uint32_t dst, const uint16_t callId,
                              const uint32_t talker, const bool toTalker)
{
    TetraBits pdu;
    beginCmce(pdu, Cmce::TX_GRANTED);
    pdu.put(callId, CALL_ID_BITS);
    pdu.put(toTalker ? 0 : 3, 2); // granted, or granted to another
    pdu.put(0, 1 + 1 + 1);        // requests allowed, clear, reserved
    pdu.put(1, 1);                // optional elements follow
    pdu.put(0, 1);                // no notification
    pdu.put(1, 1);                // transmitting party
    pdu.put(PARTY_SSI, 2);
    pdu.put(talker, SSI_BITS);
    pdu.put(0, 1 + 1); // no further elements

    resource(dst, pdu, TetraBits(), 0);
}

void TetraDownlink::setup(const uint32_t dst, const uint32_t src,
                          const bool group, const uint16_t callId,
                          const uint16_t carrier, const uint8_t slot,
                          const uint8_t marker)
{
    TetraBits pdu;
    beginCmce(pdu, Cmce::SETUP);
    pdu.put(callId, CALL_ID_BITS);
    pdu.put(0, 4 + 1 + 1);     // time-out, hook method, simplex
    pdu.put(group ? 4 : 0, 8); // clear speech, point to multipoint or not
    pdu.put(0, 2 + 1);         // transmission granted
    pdu.put(callPriority, 4);
    pdu.put(1, 1);             // optional elements follow
    pdu.put(0, 1 + 1);         // no notification, no temporary address
    pdu.put(1, 1);             // calling party
    pdu.put(PARTY_SSI, 2);
    pdu.put(src, SSI_BITS);
    pdu.put(0, 1 + 1 + 1 + 1); // no further elements

    resource(dst, pdu, allocation(carrier, slot), marker);
}

TetraBits TetraDownlink::allocation(const uint16_t carrier, const uint8_t slot)
{
    TetraBits element;
    element.put(0, 2);                // replace the current channel
    element.put(1u << (4 - slot), 4); // time slots, the first on top
    element.put(3, 2);                // uplink and downlink
    element.put(0, 2);
    element.put(carrier, 12);
    element.put(0, 1); // no extended carrier numbering
    element.put(1, 2); // monitoring pattern

    return element;
}

void TetraDownlink::assign(const uint16_t carrier, const uint8_t slot,
                           const uint8_t marker)
{
    nextAllocation = allocation(carrier, slot);
    nextMarker = marker;
}

void TetraDownlink::txCeased(const uint32_t dst, const uint16_t callId)
{
    TetraBits pdu;
    beginCmce(pdu, Cmce::TX_CEASED);
    pdu.put(callId, CALL_ID_BITS);
    pdu.put(0, 1 + 1);

    resource(dst, pdu, TetraBits(), 0);
}

void TetraDownlink::release(const uint32_t dst, const uint16_t callId)
{
    TetraBits pdu;
    beginCmce(pdu, Cmce::RELEASE);
    pdu.put(callId, CALL_ID_BITS);
    pdu.put(1, 5); // cause: user requested
    pdu.put(0, 1);

    resource(dst, pdu, TetraBits(), 0);
}

void TetraDownlink::endCall(const uint32_t dst, const uint16_t callId,
                            const uint8_t times)
{
    for (uint8_t i = 0; i < times; i++) {
        if (i != 0) {
            while (idle() == false)
                run(1);
            run(END_GAP);
        }
        txCeased(dst, callId);
        release(dst, callId);
    }
}

void TetraDownlink::traffic(const uint8_t slot, const uint8_t marker)
{
    trafficSlot = slot;
    trafficMarker = marker;
}

void TetraDownlink::speech(const uint8_t frame[137])
{
    frames.emplace_back(frame, frame + SPEECH_BITS);
}

void TetraDownlink::run(const size_t count)
{
    for (size_t i = 0; i < count; i++)
        slot();
}

std::vector<uint8_t> TetraDownlink::take()
{
    std::vector<uint8_t> bits;
    bits.swap(out);

    return bits;
}

void TetraDownlink::resource(const uint32_t dst, const TetraBits &given,
                             const TetraBits &wanted, const uint8_t usage)
{
    // The allocation of assign() goes with the first message that has none
    TetraBits allocation = wanted;
    uint8_t marker = usage;
    if (allocation.bits.empty() && (nextAllocation.bits.empty() == false)
        && (given.bits.empty() == false)) {
        allocation = nextAllocation;
        marker = nextMarker;
        nextAllocation.bits.clear();
    }

    // To the mobile that is sent to in the acknowledged service, the
    // header of the unacknowledged one becomes a BL-DATA with its number
    TetraBits sdu = given;
    if ((dst == acknowledged) && (sdu.bits.size() > LLC_TYPE_BITS)
        && (sdu.bits[2] == 1) && (sdu.bits[3] == 0)) {
        TetraBits numbered;
        numbered.put(LLC_BL_DATA, LLC_TYPE_BITS);
        numbered.put(linkNumber, 1);
        numbered.bits.insert(numbered.bits.end(),
                             sdu.bits.begin() + LLC_TYPE_BITS, sdu.bits.end());
        sdu = numbered;
        linkNumber ^= 1;
    }

    const bool hasAllocation = (allocation.bits.empty() == false);
    const size_t addrBits = (marker != 0) ? (SSI_BITS + 6) : SSI_BITS;
    const size_t grantBits = grant ? 8 : 0;
    const size_t len = MAC_HEADER_BITS + addrBits + 3 + grantBits
                     + allocation.bits.size() + sdu.bits.size();
    const size_t octets = (len + 7) / 8;

    TetraBits block;
    block.put(MAC_RESOURCE, 2);
    block.put(((octets * 8) != len) ? 1 : 0, 1); // fill bits
    block.put(0, 1 + 2 + 1);                     // grant, clear, no access
    block.put(octets, 6);
    block.put((marker != 0) ? ADDR_SSI_MARKER : ADDR_SSI, 3);
    block.put(dst, SSI_BITS);
    if (marker != 0)
        block.put(marker, 6);
    block.put(0, 1); // no power control
    block.put(grant ? 1 : 0, 1);
    if (grant) {
        block.put(GRANT_ONE_SLOT, 4);
        block.put(0, 4); // at the next opportunity
    }
    grant = false;
    block.put(hasAllocation ? 1 : 0, 1);
    block.put(allocation);
    block.put(sdu);
    block.fillTo(octets * 8);

    if ((block.bits.size() + MAC_HEADER_BITS) <= SCHF_BITS)
        nullPdu(block);
    block.fillTo(SCHF_BITS);
    blocks.push_back(block.bits);
}

void TetraDownlink::slot()
{
    uint8_t bits[SLOT_BITS];
    uint8_t access[30];
    uint8_t first[216];
    uint8_t second[216];
    uint8_t whole[432];
    const bool isTraffic = synced && (trafficSlot == tn) && (fn != 18);

    // Access assignment: common control, or the usage of a traffic slot
    uint16_t assignment = 0;
    if (isTraffic)
        assignment = static_cast<uint16_t>((1u << 12) | (trafficMarker << 6));
    tetra_encode_aach(assignment, scrambling, access);

    if ((fn == 18) && (((mn + tn) % 4) == 3)) {
        // Synchronisation burst: BSCH, then the system information
        TetraBits sync;
        sync.put(1, 4);
        sync.put(colour, 6);
        sync.put(tn - 1u, 2);
        sync.put(fn, 5);
        sync.put(mn, 6);
        sync.put(0, 2 + 3 + 1 + 1 + 1);
        sync.put(mcc, 10);
        sync.put(mnc, 14);
        sync.put(0, 5);

        uint8_t syncBlock[120];
        tetra_encode_sch(TETRA_SCH_S, sync.bits.data(), tetra_scramb_init(0),
                         syncBlock);

        TetraBits info;
        info.put(MAC_BROADCAST, 2);
        info.put(0, 2); // SYSINFO
        info.put(carrier, 12);
        info.put(band, 4);
        info.put(offset, 2);
        info.put(0, 3 + 1 + 2 + 3 + 4 + 4 + 4);
        info.put(0, 1);
        info.put(HYPERFRAME, 16);
        info.put(ACCESS_DEFAULT_A, 2);
        putAccess(info, accessImmediate, accessWait, accessSendings,
                  accessLong);
        info.put(LOCATION_AREA, 14);
        info.put(0xFFFF, 16);
        info.put(0xD70, 12);
        info.bits.resize(SCHH_BITS, 0);

        tetra_encode_sch(TETRA_SCH_H, info.bits.data(), scrambling, second);
        tetra_tmo_build_sb(bits, syncBlock, access, second);
        synced = true;
    } else if (isTraffic) {
        // Two speech frames, the last ones again when there are no more
        std::vector<uint8_t> pair[2] = { lastFrame, lastFrame };
        for (auto &frame : pair) {
            if (frames.empty())
                break;
            frame = frames.front();
            frames.pop_front();
            lastFrame = frame;
        }

        tetra_speech_encode_slot(pair[0].data(), pair[1].data(), whole);
        tetra_scramble(whole, sizeof(whole), scrambling);
        tetra_tmo_build_ndb(bits, whole, access, whole + 216, false);
    } else if (synced && (tn == 1) && (fn != 18) && (blocks.empty() == false)) {
        tetra_encode_sch(TETRA_SCH_F, blocks.front().data(), scrambling, whole);
        blocks.pop_front();
        tetra_tmo_build_ndb(bits, whole, access, whole + 216, false);
    } else {
        TetraBits null;
        nullPdu(null);
        null.fillTo(SCHH_BITS);

        tetra_encode_sch(TETRA_SCH_H, null.bits.data(), scrambling, first);
        tetra_encode_sch(TETRA_SCH_H, null.bits.data(), scrambling, second);
        tetra_tmo_build_ndb(bits, first, access, second, true);
    }

    out.insert(out.end(), bits, bits + SLOT_BITS);

    if (++tn > 4) {
        tn = 1;
        if (++fn > 18) {
            fn = 1;
            if (++mn > 60)
                mn = 1;
        }
    }
}

static void collectSlot(void *user, const uint8_t bits[510], bool active)
{
    auto *slots = static_cast<std::vector<TetraDirect::Slot> *>(user);
    TetraDirect::Slot slot;

    if (active) {
        const uint8_t *burst = bits + SCENARIO_BURST_START;
        slot.bits.assign(burst, burst + TetraDirect::BURST_BITS);
    }

    slots->push_back(slot);
}

std::vector<TetraDirect::Slot> TetraDirect::reference(const uint32_t seed)
{
    std::vector<Slot> slots;
    struct dmo_scn scenario;

    scn_init(&scenario, collectSlot, &slots, seed);
    scn_run_reference(&scenario);

    return slots;
}

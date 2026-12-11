/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <cstring>

#include "protocols/TETRA/Mobile.hpp"

using namespace TETRA;

constexpr size_t Mobile::QUEUE_SIZE;
constexpr uint16_t Mobile::ANSWER_FRAMES;
constexpr uint16_t Mobile::RETRY_FRAMES;
constexpr uint16_t Mobile::SETUP_FRAMES;
constexpr uint8_t Mobile::FRAME_SHORT;
constexpr uint8_t Mobile::FRAME_LONG;
constexpr uint8_t Mobile::IMMEDIATE;
constexpr size_t Mobile::TEXT_SIZE;

static constexpr uint8_t MM_D_AUTHENTICATION = 1; ///< Downlink MM PDU type.
static constexpr uint8_t SDS_TL_TEXT = 0x82;      ///< Text messaging, SDS-TL.
static constexpr uint8_t SDS_TL_REPORT = 1;       ///< SDS-REPORT.
static constexpr uint8_t REPORT_FAILED = 0x20;    ///< Status from here: failed.
static constexpr size_t REPORT_BITS = 32;         ///< Up to the reference.

// Broadcasts and grants of the MAC, as the receiver reports them
static constexpr uint8_t MAC_SYSINFO = 0;
static constexpr uint8_t MAC_ACCESS_DEFINE = 1;
static constexpr uint8_t MAC_SLOT_GRANT = 2;
static constexpr size_t SYSINFO_OPTION = 60;   ///< Bit of its option flag.
static constexpr uint8_t OPTION_ACCESS_A = 2;  ///< Default for code A.
static constexpr size_t DEFINE_CODE = 5;       ///< Bit of the access code.
static constexpr size_t ACCESS_BITS = 13;      ///< IMM, WT, Nu, factor.
static constexpr uint8_t GRANT_WAIT_MORE = 15; ///< Granting delay: not yet.

// Basic link PDU types, two low bits, and where their numbers are
static constexpr uint8_t LLC_ADATA = 0;
static constexpr uint8_t LLC_DATA = 1;
static constexpr uint8_t LLC_ACK = 3;
static constexpr size_t LLC_HEADER_BITS = 5; ///< The type and one number.

/**
 * Read bits of a packed buffer, the first one on top.
 */
static uint32_t bitsAt(const uint8_t *data, const size_t at, const size_t count)
{
    uint32_t value = 0;
    for (size_t i = at; i < (at + count); i++)
        value = (value << 1) | ((data[i / 8] >> (7 - (i % 8))) & 1);

    return value;
}

Mobile::Mobile()
{
    init(0, 0);
}

Mobile::~Mobile()
{
}

void Mobile::init(const uint32_t issi, const uint32_t gssi)
{
    this->issi = issi;
    this->gssi = gssi;
    uplink.init(issi);
    random = issi | 1;
    reference = 0;
    report = Delivery::NONE;
    cellKnown = false;
    reset();
}

void Mobile::reset()
{
    access = { IMMEDIATE, DEFAULT_WAIT, DEFAULT_SENDINGS, false, false };
    builtBlocks = 0;
    call = 0;
    timer = 0;
    queued = 0;
    answerWait = 0;
    sendings = 0;
    wait = 0;
    cause = 0;
    number = 0;
    ackNumber = 0;
    current = State::NO_CELL;
    awaiting = false;
    needGrant = false;
    granted = false;
    ackOwed = false;
    ackBuilt = false;
    groupAttached = false;
    groupCall = false;
    pttHeld = false;
    assigned = 0;
    text[0] = '\0';
}

void Mobile::event(const struct tetra_event &ev)
{
    switch (ev.type) {
        case TETRA_EV_SYNC:
            // The receiver tells about a cell only when it is another one
            if (ev.u.sync.locked == false)
                reset();
            else if ((current == State::NO_CELL) && cellKnown)
                registerNow();
            break;

        case TETRA_EV_CELL:
            cellKnown = ev.u.cell->have_sysinfo;
            if (cellKnown == false)
                reset();
            else if (current == State::NO_CELL)
                registerNow();
            break;

        case TETRA_EV_MM:
            if (ev.u.mm->addressed)
                onMobility(*ev.u.mm);
            break;

        case TETRA_EV_PDU:
            onPdu(ev.u.pdu);
            break;

        case TETRA_EV_CALL:
            onCall(ev.u.call);
            break;

        case TETRA_EV_SDS:
            onShortData(ev.u.sds);
            break;

        default:
            break;
    }
}

void Mobile::frame()
{
    if (wait > 0)
        wait--;

    if ((timer > 0) && (--timer == 0))
        timedOut();

    // What was sent waits for its grant or its acknowledgement
    if ((needGrant == false) && (awaiting == false))
        return;

    if ((answerWait > 0) && (--answerWait > 0))
        return;

    needGrant = false;
    awaiting = false;
    if (sendings < access.sendings) {
        wait = randomWait(false);
        return;
    }

    gaveUp();
}

bool Mobile::ptt(const bool pressed, const uint32_t dst, const bool group)
{
    pttHeld = pressed;
    if (pressed) {
        if (current == State::IDLE) {
            if (push({ dst, 0, Kind::SETUP, group }) == false)
                return false;

            groupCall = group;
            call = 0;
            timer = SETUP_FRAMES;
            current = State::CALLING;
            return true;
        }

        if (current == State::IN_CALL) {
            if (push({ 0, call, Kind::TX_DEMAND, false }) == false)
                return false;

            timer = ANSWER_FRAMES;
            current = State::DEMANDING;
            return true;
        }

        return (current == State::TALKING) || (current == State::CALLING)
            || (current == State::DEMANDING);
    }

    if (current == State::TALKING) {
        push({ 0, call, Kind::TX_CEASED, false });
        current = State::IN_CALL;
    } else if (current == State::DEMANDING) {
        // Granted or not, the talk is over
        push({ 0, call, Kind::TX_CEASED, false });
        timer = 0;
        current = State::IN_CALL;
    }

    return true;
}

bool Mobile::answer()
{
    if (current != State::RINGING)
        return false;

    if (push({ 0, call, Kind::CONNECT, false }) == false)
        return false;

    timer = ANSWER_FRAMES;
    current = State::ANSWERING;
    return true;
}

bool Mobile::hangUp()
{
    const bool inCall = (current == State::RINGING)
                     || (current == State::ANSWERING)
                     || (current == State::IN_CALL)
                     || (current == State::DEMANDING)
                     || (current == State::TALKING)
                     || ((current == State::CALLING) && (call != 0));
    if (inCall == false)
        return false;

    // What still waited belonged to the call
    clearQueue();
    push({ 0, call, Kind::DISCONNECT, false });
    timer = 0;
    current = State::IDLE;
    return true;
}

void Mobile::releaseLost()
{
    if ((current != State::IN_CALL) && (current != State::DEMANDING)
        && (current != State::TALKING))
        return;

    clearQueue();
    timer = 0;
    call = 0;
    current = State::IDLE;
}

bool Mobile::sendStatus(const uint32_t dst, const uint16_t status)
{
    if ((current < State::IDLE) || (current >= State::REJECTED))
        return false;

    return push({ dst, status, Kind::STATUS, false });
}

bool Mobile::sendText(const uint32_t dst, const char *text)
{
    if ((current < State::IDLE) || (current >= State::REJECTED))
        return false;

    // One text at a time: its characters wait here
    for (uint8_t i = 0; i < queued; i++) {
        if (queue[i].kind == Kind::TEXT)
            return false;
    }

    if (push({ dst, 0, Kind::TEXT, false }) == false)
        return false;

    strncpy(this->text.data(), text, TEXT_SIZE - 1);
    this->text[TEXT_SIZE - 1] = '\0';
    reference++;
    report = Delivery::WAITING;
    return true;
}

const MobileUplink *Mobile::pending(size_t &blocks, const bool reserved)
{
    const bool busy = awaiting || needGrant || granted;

    // What the cell sent in the acknowledged service is answered first,
    // unless a message of ours is half way out
    if (ackOwed && (needGrant == false) && (granted == false)) {
        blocks = uplink.acknowledge(ackNumber);
        builtBlocks = 0;
        ackBuilt = true;
        return &uplink;
    }

    if ((queued == 0) || busy || ((wait > 0) && (reserved == false)))
        return nullptr;

    if (builtBlocks == 0)
        builtBlocks = build();

    blocks = builtBlocks;
    return &uplink;
}

void Mobile::sent()
{
    if (ackBuilt) {
        ackBuilt = false;
        ackOwed = false;
        return;
    }

    if ((queued == 0) || (builtBlocks == 0))
        return;

    // The rest of a long message waits for the slots the cell grants; then,
    // or at once, the wait for the acknowledgement
    sendings++;
    answerWait = access.wait;
    if (builtBlocks > 1)
        needGrant = true;
    else
        awaiting = true;
}

const MobileUplink *Mobile::continuation(size_t &blocks)
{
    if ((granted == false) || (builtBlocks < 2))
        return nullptr;

    blocks = builtBlocks;
    return &uplink;
}

void Mobile::continued()
{
    if (granted == false)
        return;

    granted = false;
    awaiting = true;
    answerWait = access.wait;
}

bool Mobile::push(const Request &request)
{
    if (queued >= QUEUE_SIZE)
        return false;

    if (queued == 0) {
        builtBlocks = 0;
        sendings = 0;
        wait = randomWait(true);
    }

    queue[queued++] = request;
    return true;
}

void Mobile::pop()
{
    if (queued == 0)
        return;

    // A message that went out used its number in the link
    if (sendings > 0)
        number ^= 1;

    queued--;
    for (uint8_t i = 0; i < queued; i++)
        queue[i] = queue[i + 1];

    builtBlocks = 0;
    awaiting = false;
    needGrant = false;
    granted = false;
    sendings = 0;
    wait = (queued > 0) ? randomWait(true) : 0;
}

void Mobile::clearQueue()
{
    if ((queued > 0) && (sendings > 0))
        number ^= 1;

    queued = 0;
    builtBlocks = 0;
    awaiting = false;
    needGrant = false;
    granted = false;
    sendings = 0;
}

void Mobile::answered(const Kind kind)
{
    if ((queued > 0) && (queue[0].kind == kind))
        pop();
}

size_t Mobile::build()
{
    const Request &head = queue[0];

    uplink.setNumber(number);
    switch (head.kind) {
        case Kind::LOCATION:
            return uplink.locationUpdate(MobileUplink::Update::ATTACH);
        case Kind::ATTACH:
            return uplink.groupAttachment(head.dst, true);
        case Kind::SETUP:
            return uplink.setup(head.dst, head.group);
        case Kind::CONNECT:
            return uplink.connect(head.value);
        case Kind::TX_DEMAND:
            return uplink.txDemand(head.value);
        case Kind::TX_CEASED:
            return uplink.txCeased(head.value);
        case Kind::DISCONNECT:
            return uplink.disconnect(head.value);
        case Kind::STATUS:
            return uplink.status(head.dst, head.value);
        case Kind::REPORT:
            return uplink.report(head.dst, static_cast<uint8_t>(head.value));
        case Kind::GROUP_ACK:
            return uplink.groupAck();
        case Kind::TEXT:
        default:
            return uplink.text(head.dst, text.data(), reference);
    }
}

void Mobile::gaveUp()
{
    const Kind kind = queue[0].kind;
    pop();
    switch (kind) {
        case Kind::LOCATION:
        case Kind::ATTACH:
            // The cell does not answer: wait, then register again
            clearQueue();
            cause = 0;
            timer = RETRY_FRAMES;
            current = State::REJECTED;
            break;
        case Kind::SETUP:
            timer = 0;
            current = State::IDLE;
            break;
        case Kind::CONNECT:
            timer = 0;
            current = State::IDLE;
            break;
        case Kind::TX_DEMAND:
            timer = 0;
            current = State::IN_CALL;
            break;
        case Kind::TEXT:
            report = Delivery::FAILED;
            break;
        default:
            break;
    }
}

void Mobile::timedOut()
{
    switch (current) {
        case State::REGISTERING:
        case State::ATTACHING:
            // Acknowledged and never answered
            clearQueue();
            cause = 0;
            timer = RETRY_FRAMES;
            current = State::REJECTED;
            break;
        case State::REJECTED:
            registerNow();
            break;
        case State::CALLING:
        case State::ANSWERING:
            answered((current == State::CALLING) ? Kind::SETUP : Kind::CONNECT);
            current = State::IDLE;
            break;
        case State::DEMANDING:
            answered(Kind::TX_DEMAND);
            current = State::IN_CALL;
            break;
        default:
            break;
    }
}

void Mobile::linkAcknowledged(const uint8_t received)
{
    if ((queued == 0) || (sendings == 0) || (received != number))
        return;

    if ((awaiting == false) && (needGrant == false) && (granted == false))
        return;

    // The cell has the message: what it answers at layer 3 has its own wait
    pop();
}

void Mobile::onPdu(const struct tetra_pdu &pdu)
{
    if (pdu.proto == TETRA_PROTO_MM) {
        // What authentication asks for cannot be answered here
        if ((pdu.type == MM_D_AUTHENTICATION) && (pdu.addr == issi)) {
            clearQueue();
            timer = 0;
            current = State::AUTHENTICATION;
        }
        return;
    }

    if (pdu.proto == TETRA_PROTO_LLC) {
        if ((pdu.addr != issi) || (pdu.nbits < LLC_HEADER_BITS))
            return;

        // BL-ADATA: N(R) then N(S); BL-DATA: N(S); BL-ACK: N(R)
        const uint8_t type = pdu.type & 3;
        const uint8_t first = bitsAt(pdu.data, 4, 1);
        if (type == LLC_ACK) {
            linkAcknowledged(first);
        } else if ((type == LLC_ADATA) && (pdu.nbits > LLC_HEADER_BITS)) {
            linkAcknowledged(first);
            ackNumber = bitsAt(pdu.data, 5, 1);
            ackOwed = true;
        } else if (type == LLC_DATA) {
            ackNumber = first;
            ackOwed = true;
        }
        return;
    }

    if (pdu.proto != TETRA_PROTO_MGMT)
        return;

    if (pdu.type == MAC_SLOT_GRANT) {
        // Capacity allocation, then the granting delay
        const bool later = (bitsAt(pdu.data, 4, 4) == GRANT_WAIT_MORE);
        if ((pdu.addr == issi) && needGrant && (later == false)) {
            needGrant = false;
            granted = true;
        }
        return;
    }

    // The random access parameters of access code A, which a mobile has
    // unless the cell gave it another: an ACCESS-DEFINE, and until one is
    // heard the default in the SYSINFO
    size_t at = 0;
    if ((pdu.type == MAC_SYSINFO) && (access.defined == false)
        && (pdu.nbits >= (SYSINFO_OPTION + 2 + ACCESS_BITS))
        && (bitsAt(pdu.data, SYSINFO_OPTION, 2) == OPTION_ACCESS_A))
        at = SYSINFO_OPTION + 2;
    else if ((pdu.type == MAC_ACCESS_DEFINE)
             && (pdu.nbits >= (DEFINE_CODE + 2 + ACCESS_BITS))
             && (bitsAt(pdu.data, DEFINE_CODE, 2) == 0))
        at = DEFINE_CODE + 2;
    if (at == 0)
        return;

    access.defined = (pdu.type == MAC_ACCESS_DEFINE);
    access.immediate = bitsAt(pdu.data, at, 4);
    access.wait = bitsAt(pdu.data, at + 4, 4);
    access.sendings = bitsAt(pdu.data, at + 8, 4);
    access.longFrame = (bitsAt(pdu.data, at + 12, 1) != 0);
    if (access.wait == 0)
        access.wait = 1;
    if (access.sendings == 0)
        access.sendings = 1;
}

void Mobile::onMobility(const struct tetra_mm &mm)
{
    switch (mm.type) {
        case TETRA_MM_LOC_UPDATE_ACCEPT:
            if (current != State::REGISTERING)
                break;

            answered(Kind::LOCATION);
            timer = 0;
            current = State::IDLE;
            if (gssi != 0) {
                push({ gssi, 0, Kind::ATTACH, true });
                timer = ANSWER_FRAMES;
                current = State::ATTACHING;
            }
            break;

        case TETRA_MM_LOC_UPDATE_REJECT:
            if (current != State::REGISTERING)
                break;

            clearQueue();
            cause = mm.cause;
            timer = RETRY_FRAMES;
            current = State::REJECTED;
            break;

        case TETRA_MM_LOC_UPDATE_COMMAND:
            if (current >= State::IDLE)
                registerNow();
            break;

        case TETRA_MM_GROUP_ATTACH_DETACH:
            // Dynamic group number assignment: the cell gives a group, or
            // takes one back. The last one given is kept.
            if (current < State::IDLE)
                break;

            if (mm.detach_all)
                assigned = 0;
            for (size_t i = 0; i < mm.ngroups; i++) {
                const struct tetra_mm_group &group = mm.groups[i];
                if ((group.gssi == 0) || (group.gssi == gssi))
                    continue;

                if (group.detach == false)
                    assigned = group.gssi;
                else if (group.gssi == assigned)
                    assigned = 0;
            }
            push({ 0, 0, Kind::GROUP_ACK, false });
            break;

        case TETRA_MM_GROUP_ATTACH_DETACH_ACK:
            if (current != State::ATTACHING)
                break;

            answered(Kind::ATTACH);
            groupAttached = (mm.group_reject == false);
            timer = 0;
            current = State::IDLE;
            break;

        default:
            break;
    }
}

void Mobile::onCall(const struct tetra_call &event)
{
    const bool ours = (call != 0) && (event.call_id == call);

    switch (event.what) {
        case TETRA_CALL_PROCEEDING:
        case TETRA_CALL_ALERT:
            // The answer to our set-up: it names the call
            if ((current == State::CALLING) && (call == 0)) {
                answered(Kind::SETUP);
                call = event.call_id;
            }
            break;

        case TETRA_CALL_CONNECT:
            if ((current == State::CALLING) && ((call == 0) || ours)) {
                // We asked to transmit with the set-up
                answered(Kind::SETUP);
                call = event.call_id;
                timer = 0;
                current = pttHeld ? State::TALKING : State::IN_CALL;
                if (pttHeld == false)
                    push({ 0, call, Kind::TX_CEASED, false });
            } else if ((current == State::ANSWERING) && ours) {
                answered(Kind::CONNECT);
                timer = 0;
                current = State::IN_CALL;
            }
            break;

        case TETRA_CALL_SETUP:
            if ((current != State::IDLE) || (event.addressed == false)
                || (event.src_ssi == issi))
                break;

            call = event.call_id;
            groupCall = event.group;
            current = event.group ? State::IN_CALL : State::RINGING;
            break;

        case TETRA_CALL_TX_GRANTED:
            if (ours == false)
                break;

            if (event.src_ssi == issi) {
                if (current == State::DEMANDING) {
                    answered(Kind::TX_DEMAND);
                    timer = 0;
                    current = State::TALKING;
                }
            } else if ((current == State::DEMANDING)
                       || (current == State::TALKING)) {
                // Given to another party
                answered(Kind::TX_DEMAND);
                timer = 0;
                current = State::IN_CALL;
            }
            break;

        case TETRA_CALL_TX_INTERRUPT:
            if (ours && (current == State::TALKING))
                current = State::IN_CALL;
            break;

        case TETRA_CALL_RELEASE:
            if (ours
                || ((current == State::CALLING) && (call == 0)
                    && event.addressed)) {
                clearQueue();
                timer = 0;
                call = 0;
                current = State::IDLE;
            }
            break;

        default:
            break;
    }
}

void Mobile::onShortData(const struct tetra_sds &sds)
{
    // A text for us alone whose sender asked to be told of its receipt
    struct tetra_sds_text received;
    if ((sds.dst_ssi == issi) && sds.complete && (current >= State::IDLE)
        && (tetra_sds_parse_text(&sds, &received) == 0) && received.sdstl
        && (received.report_req != 0)) {
        push({ sds.src_ssi, received.msg_ref, Kind::REPORT, false });
        return;
    }

    if ((report != Delivery::WAITING) || (sds.type != TETRA_SDS_UDD4)
        || (sds.nbits < REPORT_BITS) || (sds.addressed == false))
        return;

    // Protocol identifier, message type and flags, status, reference
    const uint8_t *data = sds.data;
    if ((data[0] != SDS_TL_TEXT) || ((data[1] >> 4) != SDS_TL_REPORT)
        || (data[3] != reference))
        return;

    report = (data[2] < REPORT_FAILED) ? Delivery::DELIVERED : Delivery::FAILED;
}

void Mobile::registerNow()
{
    clearQueue();
    call = 0;
    groupAttached = false;
    push({ 0, 0, Kind::LOCATION, false });
    timer = ANSWER_FRAMES;
    current = State::REGISTERING;
}

uint8_t Mobile::randomWait(const bool first)
{
    // A first sending may go at once where the cell allows it. Any other
    // is drawn over an access frame, whose base length the cell gives in
    // the access field of each slot, which the receiver does not report:
    // four opportunities are assumed, times four with the long factor
    if (first && (access.immediate != 0))
        return 0;

    random = (random * 1664525u) + 1013904223u;
    const uint8_t length = access.longFrame ? FRAME_LONG : FRAME_SHORT;

    return static_cast<uint8_t>(1 + ((random >> 24) % length));
}

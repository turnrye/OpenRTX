/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <cstring>

#include "protocols/TETRA/Mobile.hpp"

using namespace TETRA;

constexpr size_t Mobile::QUEUE_SIZE;
constexpr uint8_t Mobile::ANSWER_FRAMES;
constexpr uint8_t Mobile::ATTEMPTS;
constexpr uint8_t Mobile::ACCESS_SPREAD;
constexpr uint16_t Mobile::RETRY_FRAMES;
constexpr uint16_t Mobile::SETUP_FRAMES;
constexpr size_t Mobile::TEXT_SIZE;

static constexpr uint8_t MM_D_AUTHENTICATION = 1; ///< Downlink MM PDU type.
static constexpr uint8_t SDS_TL_TEXT = 0x82;      ///< Text messaging, SDS-TL.
static constexpr uint8_t SDS_TL_REPORT = 1;       ///< SDS-REPORT.
static constexpr uint8_t REPORT_FAILED = 0x20;    ///< Status from here: failed.
static constexpr size_t REPORT_BITS = 32;         ///< Up to the reference.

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
    builtBlocks = 0;
    call = 0;
    timer = 0;
    queued = 0;
    attempts = 0;
    sendings = 0;
    wait = 0;
    cause = 0;
    current = State::NO_CELL;
    awaiting = false;
    groupAttached = false;
    groupCall = false;
    pttHeld = false;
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
            // What authentication asks for cannot be answered here
            if ((ev.u.pdu.proto == TETRA_PROTO_MM)
                && (ev.u.pdu.type == MM_D_AUTHENTICATION)
                && (ev.u.pdu.addr == issi)) {
                queued = 0;
                awaiting = false;
                current = State::AUTHENTICATION;
            }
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

    if (timer > 0) {
        timer--;
        if (timer == 0) {
            // The registration is tried again, a call that never connected
            // is given up
            if (current == State::REJECTED)
                registerNow();
            else if (current == State::CALLING)
                current = State::IDLE;
        }
    }

    if ((awaiting == false) || (queued == 0))
        return;

    // The head of the queue was sent and waits for its answer
    if (--attempts > 0)
        return;

    awaiting = false;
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
        answered(Kind::TX_DEMAND);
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
    queued = 0;
    awaiting = false;
    builtBlocks = 0;
    push({ 0, call, Kind::DISCONNECT, false });
    timer = 0;
    current = State::IDLE;
    return true;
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

const MobileUplink *Mobile::pending(size_t &blocks)
{
    if ((queued == 0) || awaiting || (wait > 0))
        return nullptr;

    if (builtBlocks == 0)
        builtBlocks = build();

    blocks = builtBlocks;
    return &uplink;
}

void Mobile::sent()
{
    if (queued == 0)
        return;

    if (expectsAnswer(queue[0].kind) == false) {
        pop();
        return;
    }

    // Repeated after a wait, as long as no answer comes
    awaiting = true;
    attempts = ANSWER_FRAMES + randomWait();
}

bool Mobile::push(const Request &request)
{
    if (queued >= QUEUE_SIZE)
        return false;

    if (queued == 0) {
        builtBlocks = 0;
        attempts = 0;
        sendings = 0;
        wait = randomWait();
    }

    queue[queued++] = request;
    return true;
}

void Mobile::pop()
{
    if (queued == 0)
        return;

    queued--;
    for (uint8_t i = 0; i < queued; i++)
        queue[i] = queue[i + 1];

    builtBlocks = 0;
    awaiting = false;
    sendings = 0;
    wait = (queued > 0) ? randomWait() : 0;
}

void Mobile::answered(const Kind kind)
{
    if ((queued > 0) && (queue[0].kind == kind))
        pop();
}

size_t Mobile::build()
{
    const Request &head = queue[0];

    sendings++;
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
        case Kind::TEXT:
        default:
            return uplink.text(head.dst, text.data(), reference);
    }
}

bool Mobile::expectsAnswer(const Kind kind)
{
    return (kind == Kind::LOCATION) || (kind == Kind::ATTACH)
        || (kind == Kind::SETUP) || (kind == Kind::CONNECT)
        || (kind == Kind::TX_DEMAND);
}

void Mobile::gaveUp()
{
    // Sent again, until it was sent often enough
    if (sendings < ATTEMPTS) {
        builtBlocks = 0;
        wait = randomWait();
        return;
    }

    const Kind kind = queue[0].kind;
    pop();
    switch (kind) {
        case Kind::LOCATION:
        case Kind::ATTACH:
            // The cell does not answer: wait, then register again
            queued = 0;
            cause = 0;
            timer = RETRY_FRAMES;
            current = State::REJECTED;
            break;
        case Kind::SETUP:
            timer = 0;
            current = State::IDLE;
            break;
        case Kind::CONNECT:
            current = State::IDLE;
            break;
        case Kind::TX_DEMAND:
            current = State::IN_CALL;
            break;
        default:
            break;
    }
}

void Mobile::onMobility(const struct tetra_mm &mm)
{
    switch (mm.type) {
        case TETRA_MM_LOC_UPDATE_ACCEPT:
            if (current != State::REGISTERING)
                break;

            answered(Kind::LOCATION);
            current = State::IDLE;
            if (gssi != 0) {
                push({ gssi, 0, Kind::ATTACH, true });
                current = State::ATTACHING;
            }
            break;

        case TETRA_MM_LOC_UPDATE_REJECT:
            if (current != State::REGISTERING)
                break;

            queued = 0;
            awaiting = false;
            cause = mm.cause;
            timer = RETRY_FRAMES;
            current = State::REJECTED;
            break;

        case TETRA_MM_LOC_UPDATE_COMMAND:
            if (current >= State::IDLE)
                registerNow();
            break;

        case TETRA_MM_GROUP_ATTACH_DETACH_ACK:
            if (current != State::ATTACHING)
                break;

            answered(Kind::ATTACH);
            groupAttached = (mm.group_reject == false);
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
                    current = State::TALKING;
                }
            } else if ((current == State::DEMANDING)
                       || (current == State::TALKING)) {
                // Given to another party
                answered(Kind::TX_DEMAND);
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
                queued = 0;
                awaiting = false;
                builtBlocks = 0;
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
    queued = 0;
    awaiting = false;
    builtBlocks = 0;
    timer = 0;
    call = 0;
    groupAttached = false;
    push({ 0, 0, Kind::LOCATION, false });
    current = State::REGISTERING;
}

uint8_t Mobile::randomWait()
{
    random = (random * 1664525u) + 1013904223u;

    return static_cast<uint8_t>((random >> 24) % ACCESS_SPREAD);
}

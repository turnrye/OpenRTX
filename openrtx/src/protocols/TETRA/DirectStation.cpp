/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <tetra/tetra_coding.h>
#include <tetra/tetra_tx.h>
#include <cstring>

#include "protocols/TETRA/DirectStation.hpp"

using namespace TETRA;

constexpr size_t DirectStation::BURST_BITS;
constexpr size_t DirectStation::GUARD_BITS;
constexpr size_t DirectStation::SPEECH_BITS;
constexpr size_t DirectStation::TEXT_MAX;
constexpr uint8_t DirectStation::PRIORITY_NORMAL;
constexpr uint8_t DirectStation::PRIORITY_PREEMPT;
constexpr uint8_t DirectStation::PRIORITY_EMERGENCY;

static constexpr unsigned MNC_BITS = 14;
static constexpr uint8_t LEAD_SLOTS = 3;     // Slots decided ahead
static constexpr uint8_t LAST_SLOT = 4;      // Slots of a frame
static constexpr uint8_t RESERVE_PERIOD = 6; // Frames between reservations
static constexpr size_t L3_BYTES = 8;        // Elements of a call message

/**
 * Write a value into packed bits, the first bit in the top of a byte.
 */
static void put(uint8_t *buf, unsigned &pos, const uint32_t value,
                const unsigned bits)
{
    for (unsigned i = 0; i < bits; i++) {
        const uint8_t mask = 0x80 >> (pos % 8);
        if ((value >> (bits - 1 - i)) & 1)
            buf[pos / 8] |= mask;
        else
            buf[pos / 8] &= static_cast<uint8_t>(~mask);
        pos++;
    }
}

/**
 * Read a value from packed bits; what lies past the end reads as zero.
 */
static uint32_t get(const struct tetra_pdu &pdu, unsigned &pos,
                    const unsigned bits)
{
    uint32_t value = 0;

    for (unsigned i = 0; i < bits; i++) {
        value <<= 1;
        if (pos < pdu.nbits)
            value |= (pdu.data[pos / 8] >> (7 - (pos % 8))) & 1;
        pos++;
    }

    return value;
}

/**
 * @return true for the frames that tell of the call or its reservation.
 */
static bool tellingFrame(const uint8_t frame)
{
    return (frame % RESERVE_PERIOD) == 0;
}

/**
 * Code of the frames a short message still takes, as its head tells it.
 */
static uint8_t timeRemaining(const unsigned frames)
{
    static constexpr uint8_t STEPS[] = { 9, 15, 21, 27, 45, 63 };
    static constexpr uint8_t FIRST_RANGE = 10;

    if (frames <= STEPS[0])
        return static_cast<uint8_t>(frames);

    uint8_t code = FIRST_RANGE;
    for (size_t i = 1; (i < sizeof(STEPS)) && (frames > STEPS[i]); i++)
        code++;

    return code;
}

DirectStation::DirectStation()
{
    init(nullptr, nullptr, nullptr, 0, 0, 0, 1);
}

DirectStation::~DirectStation()
{
}

void DirectStation::init(const BurstSink sink, const SpeechSource speech,
                         void *user, const uint16_t mcc, const uint16_t mnc,
                         const uint32_t issi, const uint32_t slotSamples)
{
    scn_init(&slots, capture, this, 1);
    slots.mni = (static_cast<uint32_t>(mcc) << MNC_BITS) | mnc;
    slots.src = issi;

    this->sink = sink;
    this->speech = speech;
    this->user = user;
    this->issi = issi;
    this->slotSamples = slotSamples;
    clock = {};
    clockStart = 0;
    clockValid = false;
    callDst = 0;
    callGroup = true;
    priority = PRIORITY_NORMAL;
    rng = (issi * 2654435761u) | 1;
    requestCount = 0;
    reply = {};
    message = {};
    repeater = {};
    relayAge = 0;
    pttHeld = false;
    refusal = false;
    current = State::IDLE;
    freeChannel();
}

void DirectStation::setCall(const uint32_t dst, const bool group,
                            const uint8_t priority)
{
    callDst = dst;
    callGroup = group;
    this->priority = priority;
}

void DirectStation::event(const struct tetra_event &ev)
{
    switch (ev.type) {
        case TETRA_EV_PDU:
            if ((ev.u.pdu.proto == TETRA_PROTO_MGMT)
                && (ev.u.pdu.encrypted == false))
                onMessage(ev.u.pdu, ev.time.fn);
            break;

        case TETRA_EV_SDS:
            onShortData(ev.u.sds, ev.time.fn);
            break;

        case TETRA_EV_CHANNEL:
            // The receiver gives a channel up that it no longer hears
            if ((ev.u.channel.state == TETRA_DMO_FREE) && (master() == false)
                && (current != State::IDLE)) {
                if (current == State::ASKING)
                    refusal = true;
                freeChannel();
            }
            break;

        case TETRA_EV_PRESENCE:
            repeater.address = ev.u.presence.relay_addr;
            repeater.kind = static_cast<uint8_t>(ev.u.presence.comm);
            repeater.busy = (ev.u.presence.state != TETRA_DMO_FREE);
            relayAge = 0;
            break;

        default:
            break;
    }
}

void DirectStation::sync(const struct tetra_time &time, const uint32_t start)
{
    // The master keeps its own time
    if (master() && clockValid)
        return;

    struct tetra_time next = time;
    uint32_t nextStart = start;
    next.mn = 0;

    // Slots already decided stay decided: go on from the one that follows
    if (clockValid) {
        const int32_t ahead = static_cast<int32_t>(clockStart - start);
        const int32_t slot = static_cast<int32_t>(slotSamples);
        for (int32_t n = (ahead + (slot / 2)) / slot; n > 0; n--) {
            nextStart += slotSamples;
            if (++next.tn > LAST_SLOT) {
                next.tn = 1;
                next.fn = (next.fn % FRAMES) + 1;
            }
        }
    }

    clock = next;
    clockStart = nextStart;
    clockValid = true;
}

void DirectStation::run(const uint32_t now)
{
    if (clockValid == false) {
        clock = {};
        clock.tn = 1;
        clock.fn = 1;
        clockStart = now + ((LEAD_SLOTS + 1) * slotSamples);
        clockValid = true;
    }

    const int32_t lead = static_cast<int32_t>(LEAD_SLOTS * slotSamples);
    while (static_cast<int32_t>(clockStart - now) <= lead) {
        slot(static_cast<int32_t>(clockStart - now) >= 0);
        clockStart += slotSamples;
        if (++clock.tn > LAST_SLOT) {
            clock.tn = 1;
            clock.fn = (clock.fn % FRAMES) + 1;
        }
    }
}

bool DirectStation::ptt(const bool pressed)
{
    if (pressed == pttHeld)
        return true;

    pttHeld = pressed;
    if (pressed == false) {
        wantCall = false;
        if (current == State::ASKING)
            abandon();
        return true;
    }

    switch (current) {
        case State::IDLE:
            if (repeater.busy)
                break;

            txDst = callDst;
            txGroup = callGroup;
            wantCall = true;
            return true;

        case State::HOLDING:
            wantCall = true;
            return true;

        case State::LISTENING:
            if (ask())
                return true;
            break;

        default:
            break;
    }

    pttHeld = false;
    return false;
}

bool DirectStation::sendStatus(const uint32_t dst, const uint16_t status,
                               const bool acknowledged)
{
    if (message.delivery == Delivery::PENDING)
        return false;

    return queueMessage(dst, scn_l3_sds_status(message.l3.data(), status),
                        acknowledged);
}

bool DirectStation::sendText(const uint32_t dst, const char *text,
                             const bool acknowledged)
{
    if (message.delivery == Delivery::PENDING)
        return false;

    char bounded[TEXT_MAX + 1];
    strncpy(bounded, text, TEXT_MAX);
    bounded[TEXT_MAX] = '\0';

    return queueMessage(dst, scn_l3_sds_text(message.l3.data(), bounded, true),
                        acknowledged);
}

bool DirectStation::master() const
{
    switch (current) {
        case State::IDLE:
        case State::LISTENING:
        case State::ASKING:
            return false;

        default:
            return true;
    }
}

bool DirectStation::refused()
{
    const bool was = refusal;
    refusal = false;
    return was;
}

void DirectStation::capture(void *user, const uint8_t *bits, bool active)
{
    DirectStation *station = static_cast<DirectStation *>(user);

    if (active == false)
        return;

    memcpy(station->burst.data(), &bits[GUARD_BITS], BURST_BITS);
    station->captured = true;
}

void DirectStation::slot(const bool sendable)
{
    this->sendable = sendable;
    if (clock.tn == 1)
        frameStart();

    switch (current) {
        case State::CALLING:
            callingSlot();
            break;

        case State::TALKING:
            talkingSlot();
            break;

        case State::ENDING:
            endingSlot();
            break;

        case State::HOLDING:
            holdingSlot();
            break;

        case State::YIELDING:
            yieldingSlot();
            break;

        case State::MESSAGE:
            messageSlot();
            break;

        case State::ASKING:
            askingSlot();
            break;

        default:
            break;
    }

    if ((reply.type != 0) && (master() == false))
        answerSlot();
}

void DirectStation::frameStart()
{
    if (blocked > 0)
        blocked--;
    if (accessAge < UINT8_MAX)
        accessAge++;
    if (quiet < UINT8_MAX)
        quiet++;
    if (relayAge < UINT8_MAX)
        relayAge++;

    // A repeater or gateway no longer heard is gone
    if (relayAge > INACTIVITY)
        repeater = {};

    switch (current) {
        case State::IDLE:
            if (wantCall) {
                takeChannel(clock.fn, 0);
            } else if (message.queued && (repeater.busy == false)) {
                message.queued = false;
                waitFrames = 0;
                startMessage();
            }
            break;

        case State::TALKING:
            if (yieldPending) {
                // The talk is cut short: the push to talk no longer counts
                yieldPending = false;
                yieldTalking = true;
                pttHeld = false;
                refusal = true;
                framesLeft = ACCEPT_FRAMES;
                current = State::YIELDING;
            } else if (pttHeld == false) {
                framesLeft = CEASED_FRAMES;
                remaining = RESERVATION;
                current = State::ENDING;
            }
            break;

        case State::HOLDING:
            if (yieldPending) {
                yieldPending = false;
                yieldTalking = false;
                framesLeft = ACCEPT_FRAMES;
                current = State::YIELDING;
            } else if (wantCall) {
                takeChannel(clock.fn, 0);
            }
            break;

        case State::LISTENING:
        case State::ASKING:
            // A master that went silent has left the channel
            if (quiet > INACTIVITY) {
                if (current == State::ASKING)
                    refusal = true;
                freeChannel();
                break;
            }

            if ((current != State::ASKING) || (askWait == 0))
                break;

            // No answer to the request: again, later, or not at all
            if (--askWait == 0) {
                const uint8_t most = (priority == PRIORITY_EMERGENCY) ?
                                         SENDINGS_URGENT :
                                         SENDINGS;
                if (askSent >= most) {
                    abandon();
                    break;
                }

                const uint32_t range = 1u << ((askSent > 4) ? 4 : askSent);
                askSkip = static_cast<uint8_t>(random() % range);
            }
            break;

        case State::AWAITING:
            if (--message.wait != 0)
                break;

            if (++message.silent >= TRIES_SILENT) {
                message.delivery = Delivery::FAILED;
                freeChannel();
            } else {
                waitFrames = 0;
                startMessage();
            }
            break;

        default:
            break;
    }
}

void DirectStation::callingSlot()
{
    uint8_t l3[L3_BYTES] = {};

    if (waitFrames > 0) {
        if ((clock.tn != 1) || (framesSince(waitFrom) < waitFrames))
            return;

        waitFrames = 0;
    }

    if ((clock.tn == 1) || (clock.tn == 3))
        sendSync(MSG_SETUP, txDst, l3, setupElements(l3), framesLeft - 1);

    if ((clock.tn == LAST_SLOT) && (--framesLeft == 0))
        current = State::TALKING;
}

void DirectStation::talkingSlot()
{
    uint8_t l3[L3_BYTES] = {};
    const bool telling = (clock.fn == FRAMES)
                      || ((clock.tn == 3) && tellingFrame(clock.fn));

    // Frame 18 has no traffic: it tells of the call, as frames 6 and 12 do
    if (telling) {
        if ((clock.tn == 1) || (clock.tn == 3))
            sendSync(MSG_OCCUPIED, txDst, l3, setupElements(l3), 0);
        return;
    }

    // A request refused is told where no request can come
    if ((clock.tn == 3) && rejectPending && ((clock.fn % 3) == 1)) {
        unsigned pos = 0;
        put(l3, pos, rejectCause, 4);
        sendSync(MSG_REJECT, rejectTo, l3, pos, 0);
        rejectPending = false;
        return;
    }

    if (clock.tn != 1)
        return;

    uint8_t frames[2 * SPEECH_BITS];
    if (speech(user, frames, 2) == false)
        return;

    uint8_t tch[TCH_BITS];
    tetra_speech_encode_slot(frames, &frames[SPEECH_BITS], tch);
    prepare(txDst);
    scn_tch(&slots, tch);
    emit();
}

void DirectStation::endingSlot()
{
    uint8_t l3[L3_BYTES] = {};
    const unsigned bits = ceasedElements(l3, false);
    const uint8_t countdown = framesLeft - 1;

    if ((clock.tn == 1) && (clock.fn != FRAMES)) {
        struct scn_msg ceased = {};
        ceased.msg_type = MSG_TX_CEASED;
        ceased.frame_countdown = countdown;
        ceased.l3 = l3;
        ceased.l3_bits = bits;
        prepare(txDst);
        scn_stch(&slots, &ceased, &ceased, nullptr);
        emit();
    } else if ((clock.tn == 1) || (clock.tn == 3)) {
        sendSync(MSG_TX_CEASED, txDst, l3, bits, countdown);
    }

    if (clock.tn != LAST_SLOT)
        return;

    if (tellingFrame(clock.fn) && (remaining > 0))
        remaining--;
    if (--framesLeft == 0)
        current = State::HOLDING;
}

void DirectStation::holdingSlot()
{
    uint8_t l3[L3_BYTES] = {};

    // A request refused: once, in slot 1
    if ((clock.tn == 1) && rejectPending && (tellingFrame(clock.fn) == false)) {
        unsigned pos = 0;
        put(l3, pos, rejectCause, 4);
        sendSync(MSG_REJECT, rejectTo, l3, pos, 0);
        rejectPending = false;
        return;
    }

    if (tellingFrame(clock.fn) == false)
        return;

    if ((clock.tn == 1) || (clock.tn == 3))
        sendSync(MSG_RESERVED, txDst, l3, reservedElements(l3), 0);

    if (clock.tn != LAST_SLOT)
        return;

    // The last reservation told the channel free
    if (remaining == 0)
        freeChannel();
    else
        remaining--;
}

void DirectStation::yieldingSlot()
{
    uint8_t l3[L3_BYTES] = {};
    const uint8_t type = yieldPreempt ? MSG_PRE_ACCEPT : MSG_TX_ACCEPT;
    const unsigned bits = acceptElements(l3);
    const uint8_t countdown = framesLeft - 1;

    if ((clock.tn == 1) && yieldTalking && (clock.fn != FRAMES)) {
        /*
         * The channel given and the end of our talk, each in one stolen
         * half of the slot. The builder gives both halves one destination,
         * so the slot is built twice and its halves joined.
         */
        uint8_t l3Ceased[L3_BYTES] = {};
        struct scn_msg accept = {};
        accept.msg_type = type;
        accept.frame_countdown = countdown;
        accept.l3 = l3;
        accept.l3_bits = bits;
        struct scn_msg ceased = accept;
        ceased.msg_type = MSG_TX_CEASED;
        ceased.l3 = l3Ceased;
        ceased.l3_bits = ceasedElements(l3Ceased, true);

        std::array<uint8_t, BURST_BITS> first;
        prepare(yieldTo);
        scn_stch(&slots, &accept, &accept, nullptr);
        first = burst;
        prepare(txDst);
        scn_stch(&slots, &ceased, &ceased, nullptr);
        memcpy(burst.data(), first.data(), SECOND_BLOCK);
        emit();
    } else if ((clock.tn == 1) || (clock.tn == 3)) {
        sendSync(type, yieldTo, l3, bits, countdown);
    }

    if ((clock.tn != LAST_SLOT) || (--framesLeft != 0))
        return;

    // The one who asked is the master now; a new call is not ours
    const bool stay = (yieldNewCall == false);
    const uint32_t dst = txDst;
    const uint32_t next = yieldTo;
    const bool group = txGroup;
    freeChannel();
    current = State::LISTENING;
    chanBusy = true;
    chanMaster = next;
    chanReserved = true;
    member = stay;
    if (stay) {
        chanDst = dst;
        chanGroup = group;
    }
}

void DirectStation::messageSlot()
{
    if (waitFrames > 0) {
        if ((clock.tn != 1) || (framesSince(waitFrom) < waitFrames))
            return;

        waitFrames = 0;
    }

    struct scn_msg msg = {};
    msg.msg_type = message.acknowledged ? MSG_SDS_DATA : MSG_SDS_UDATA;
    msg.l3 = message.l3.data();
    msg.l3_bits = message.l3Bits;

    // The frames the message still takes after this one
    unsigned left = (message.fragments - message.sent)
                  + ((framesLeft > 0) ? (framesLeft - 1) : 0);
    if (message.acknowledged)
        left += ANSWER_FRAMES + 1;
    unsigned pos = 0;
    put(message.l3.data(), pos, timeRemaining(left), 4);

    if (framesLeft > 0) {
        // The head, in slots 1 and 3
        if ((clock.tn == 1) || (clock.tn == 3)) {
            msg.frame_countdown = framesLeft - 1;
            prepare(message.dst);
            if (message.fragments > 0)
                message.offset = scn_dsb_frag(&slots, &msg, message.fragments);
            else
                scn_dsb(&slots, &msg);
            emit();
        }

        if (clock.tn == LAST_SLOT)
            framesLeft--;
    } else if ((clock.tn == 1) && (clock.fn != FRAMES)
               && (message.sent < message.fragments)) {
        // The rest, a part in slot 1 of each frame that takes traffic
        const bool last = (message.sent == (message.fragments - 1));
        prepare(message.dst);
        message.offset += scn_schf_frag(&slots, &msg, message.offset, last);
        message.sent++;
        emit();
    }

    if ((clock.tn != LAST_SLOT) || (framesLeft > 0)
        || (message.sent < message.fragments))
        return;

    if (message.acknowledged) {
        message.wait = ACK_FRAMES;
        current = State::AWAITING;
    } else {
        message.delivery = Delivery::DELIVERED;
        freeChannel();
    }
}

void DirectStation::askingSlot()
{
    if ((clock.tn != 3) || (askWait > 0) || (accessFrame() == false))
        return;

    if (askSkip > 0) {
        askSkip--;
        return;
    }

    uint8_t l3[L3_BYTES] = {};
    unsigned pos = 0;
    if (askKind == Ask::CHANGEOVER) {
        put(l3, pos, 0, 1); // No change of the timing
        put(l3, pos, priority, 2);
        sendSync(MSG_TX_REQUEST, chanMaster, l3, pos, 0);
    } else {
        const bool newCall = (member == false) || (callDst != chanDst);
        put(l3, pos, chanReserved ? 1 : 0, 2); // Channel as we see it
        put(l3, pos, 0, 1);                    // No change of the timing
        put(l3, pos, newCall ? 1 : 0, 1);
        put(l3, pos, 0, 4);                    // To transmit speech
        put(l3, pos, priority, 2);
        sendSync(MSG_PREEMPT, chanMaster, l3, pos, 0);
    }

    askSent++;
    requestCount++;
    askWait = RESPONSE_FRAMES + 1;
}

void DirectStation::answerSlot()
{
    if (reply.started == false) {
        if (framesSince(reply.from) < reply.wait)
            return;

        reply.started = true;
    }

    if ((clock.tn == 1) || (clock.tn == 3))
        sendSync(reply.type, reply.dst, reply.l3, reply.l3Bits,
                 reply.frames - 1);

    if ((clock.tn == LAST_SLOT) && (--reply.frames == 0))
        reply.type = 0;
}

void DirectStation::onMessage(const struct tetra_pdu &pdu, const uint8_t frame)
{
    unsigned pos = 0;

    switch (pdu.type) {
        case MSG_SETUP:
        case MSG_CONNECT_ACK:
        case MSG_OCCUPIED:
            // Another station transmits: it is the master
            if (master() && (current != State::AWAITING))
                break;

            // Nobody is asked for a channel that is transmitted on again
            if ((current == State::ASKING)
                && ((pdu.src != chanMaster) || (askKind == Ask::CHANGEOVER)))
                abandon();

            get(pdu, pos, 2);
            preemptible = (get(pdu, pos, 1) != 0);
            get(pdu, pos, 16);
            chanPriority = static_cast<uint8_t>(get(pdu, pos, 2));
            get(pdu, pos, 1);
            chanGroup = (get(pdu, pos, 1) != 0);
            chanBusy = true;
            chanReserved = false;
            chanMaster = pdu.src;
            chanDst = pdu.addr;
            member = (pdu.addr == issi) || (chanGroup && (pdu.addr == callDst));
            accessAge = 0;
            quiet = 0;
            if (current == State::IDLE)
                current = State::LISTENING;
            break;

        case MSG_SETUP_PRES:
            // A call that waits for us to answer
            if ((pdu.addr == issi) && (master() == false)) {
                prepareAnswer(MSG_CONNECT, pdu.src, frame, pdu.countdown + 1);
                reply.l3Bits = 12; // Speech, and the bits kept for later
            }
            break;

        case MSG_TX_CEASED:
        case MSG_RESERVED:
            if (master())
                break;

            // The last reservation tells the channel free
            if (pdu.type == MSG_RESERVED) {
                get(pdu, pos, 1);
                if ((get(pdu, pos, 6) == 0) && tellingFrame(frame)) {
                    if (current == State::ASKING)
                        refusal = true;
                    freeChannel();
                    break;
                }
                pos = 0;
            }

            get(pdu, pos, (pdu.type == MSG_RESERVED) ? 8 : 7);
            requestsOk = (get(pdu, pos, 1) != 0);
            changeoverOk = (get(pdu, pos, 1) != 0);
            if (pdu.type == MSG_TX_CEASED) {
                get(pdu, pos, requestsOk ? 10 : 2);
                chanPriority = static_cast<uint8_t>(get(pdu, pos, 2));
            }
            chanBusy = true;
            chanReserved = true;
            chanMaster = pdu.src;
            chanDst = pdu.addr;
            member = (pdu.addr == issi) || (pdu.addr == callDst);
            blocked = pdu.countdown + 1;
            accessAge = 0;
            quiet = 0;
            if (current == State::IDLE)
                current = State::LISTENING;
            break;

        case MSG_TX_REQUEST:
        case MSG_PREEMPT:
            if (pdu.addr == issi)
                onRequest(pdu);
            break;

        case MSG_TX_ACCEPT:
        case MSG_PRE_ACCEPT:
            if ((current != State::ASKING) || (pdu.src != chanMaster))
                break;

            // The channel is ours, or another station's
            if (pdu.addr == issi) {
                if ((askKind == Ask::PREEMPT)
                    && ((member == false) || (callDst != chanDst))) {
                    txDst = callDst;
                    txGroup = callGroup;
                }
                takeChannel(frame, pdu.countdown + 1);
            } else {
                abandon();
            }
            break;

        case MSG_REJECT:
            if (pdu.addr != issi)
                break;

            if ((current == State::ASKING) && (pdu.src == chanMaster)) {
                abandon();
            } else if ((current == State::AWAITING)
                       && (pdu.src == message.dst)) {
                message.delivery = Delivery::FAILED;
                freeChannel();
            }
            break;

        case MSG_SDS_DATA:
        case MSG_SDS_UDATA:
            sdsFrom = pdu.src;
            sdsFrame = frame;
            sdsCountdown = pdu.countdown;
            sdsExpected = (pdu.type == MSG_SDS_DATA) && (pdu.addr == issi);
            quiet = 0;
            break;

        case MSG_SDS_ACK: {
            if ((current != State::AWAITING) || (pdu.addr != issi)
                || (pdu.src != message.dst))
                break;

            get(pdu, pos, 1);
            const uint32_t kind = get(pdu, pos, 4);
            if (kind <= 1) {
                message.delivery = Delivery::DELIVERED;
                freeChannel();
            } else if (++message.negative >= TRIES_NEGATIVE) {
                message.delivery = Delivery::FAILED;
                freeChannel();
            } else {
                // Again, once the answer is no longer repeated
                waitFrom = frame;
                waitFrames = pdu.countdown + 1;
                startMessage();
            }
            break;
        }

        default:
            break;
    }
}

void DirectStation::onRequest(const struct tetra_pdu &pdu)
{
    unsigned pos = 0;
    bool accept = false;
    bool preempt = (pdu.type == MSG_PREEMPT);
    bool newCall = false;

    if (yieldPending || (current == State::YIELDING))
        return;

    if (preempt) {
        if ((current != State::TALKING) && (current != State::HOLDING))
            return;

        get(pdu, pos, 2);
        const bool retime = (get(pdu, pos, 1) != 0);
        if (retime)
            get(pdu, pos, 12);
        newCall = (get(pdu, pos, 1) != 0);
        get(pdu, pos, 4);
        const uint32_t wanted = get(pdu, pos, 2);
        accept = (retime == false) && (wanted >= PRIORITY_PREEMPT)
              && (wanted > priority);
    } else {
        if (current != State::HOLDING)
            return;

        // A change of the timing is not followed
        accept = (get(pdu, pos, 1) == 0) && (wantCall == false);
    }

    if (accept) {
        yieldTo = pdu.src;
        yieldPreempt = preempt;
        yieldNewCall = newCall;
        yieldPending = true;
        wantCall = false;
    } else {
        rejectTo = pdu.src;
        rejectCause = wantCall ? REJECT_RESTART : REJECT_INVALID;
        rejectPending = true;
    }
}

void DirectStation::onShortData(const struct tetra_sds &sds,
                                const uint8_t frame)
{
    if ((sdsExpected == false) || master() || (sds.dst_ssi != issi)
        || (sds.complete == false))
        return;

    // After the last repeat of a lone message, or the frame after its end
    sdsExpected = false;
    if (frame == sdsFrame)
        prepareAnswer(MSG_SDS_ACK, sdsFrom, frame, sdsCountdown + 1);
    else
        prepareAnswer(MSG_SDS_ACK, sdsFrom, frame, 1);

    const bool good = (sds.has_fcs == false) || sds.fcs_ok;
    unsigned pos = 0;
    put(reply.l3, pos, 0, 1); // No data in the answer
    put(reply.l3, pos, good ? ACK_RECEIVED : ACK_BAD_FCS, 4);
    reply.l3Bits = static_cast<uint8_t>(pos);
}

bool DirectStation::ask()
{
    // A reserved channel is asked of its master by a station of the call
    if (chanReserved && member && requestsOk && changeoverOk) {
        askKind = Ask::CHANGEOVER;
    } else if ((priority >= PRIORITY_PREEMPT) && (priority > chanPriority)
               && (chanReserved ? requestsOk : preemptible)) {
        askKind = Ask::PREEMPT;
    } else {
        return false;
    }

    // In the call of the channel we talk to whom it is for
    if (member) {
        txDst = (chanDst == issi) ? chanMaster : chanDst;
        txGroup = chanGroup;
    }

    askSent = 0;
    askSkip = 0;
    askWait = 0;
    current = State::ASKING;
    return true;
}

bool DirectStation::accessFrame() const
{
    if ((clock.fn % 3) != 2)
        return false;

    return (blocked == 0) && (accessAge < ACCESS_VALID);
}

void DirectStation::abandon()
{
    current = State::LISTENING;
    refusal = pttHeld;
    pttHeld = false;
}

void DirectStation::takeChannel(const uint8_t from, const uint8_t wait)
{
    wantCall = false;
    chanBusy = false;
    chanReserved = false;
    rejectPending = false;
    yieldPending = false;
    reply.type = 0;
    waitFrom = from;
    waitFrames = wait;
    framesLeft = SETUP_FRAMES;
    current = State::CALLING;
}

void DirectStation::freeChannel()
{
    current = State::IDLE;
    txDst = callDst;
    txGroup = callGroup;
    chanMaster = 0;
    chanDst = 0;
    chanPriority = 0;
    chanBusy = false;
    chanReserved = false;
    chanGroup = false;
    member = false;
    preemptible = false;
    requestsOk = false;
    changeoverOk = false;
    wantCall = false;
    yieldPending = false;
    yieldPreempt = false;
    yieldNewCall = false;
    yieldTalking = false;
    rejectPending = false;
    sdsExpected = false;
    yieldTo = 0;
    rejectTo = 0;
    rejectCause = 0;
    sdsFrom = 0;
    sdsFrame = 0;
    sdsCountdown = 0;
    framesLeft = 0;
    remaining = 0;
    waitFrom = 0;
    waitFrames = 0;
    blocked = 0;
    accessAge = UINT8_MAX;
    quiet = 0;
    askSent = 0;
    askSkip = 0;
    askWait = 0;
    askKind = Ask::CHANGEOVER;
    sendable = false;
    captured = false;
}

bool DirectStation::queueMessage(const uint32_t dst, const unsigned bits,
                                 const bool acknowledged)
{
    message.dst = dst;
    message.l3Bits = static_cast<uint16_t>(bits);
    message.acknowledged = acknowledged;
    message.silent = 0;
    message.negative = 0;
    message.queued = true;
    message.delivery = Delivery::PENDING;

    // What does not fit the head goes in parts after it
    unsigned rest = 0;
    if (bits > SYNC_L3_BITS + 4)
        rest = bits - SYNC_L3_BITS;
    message.fragments =
        static_cast<uint8_t>((rest + FRAG_BITS - 1) / FRAG_BITS);

    return true;
}

void DirectStation::startMessage()
{
    message.offset = 0;
    message.sent = 0;
    framesLeft = HEAD_FRAMES;
    if (message.acknowledged && (message.fragments == 0))
        framesLeft = SINGLE_FRAMES;

    chanBusy = false;
    reply.type = 0;
    current = State::MESSAGE;
}

void DirectStation::prepareAnswer(const uint8_t type, const uint32_t dst,
                                  const uint8_t from, const uint8_t wait)
{
    reply = {};
    reply.type = type;
    reply.dst = dst;
    reply.from = from;
    reply.wait = wait;
    reply.frames = ANSWER_FRAMES;
}

uint8_t DirectStation::framesSince(const uint8_t frame) const
{
    return static_cast<uint8_t>((clock.fn + FRAMES - frame) % FRAMES);
}

unsigned DirectStation::setupElements(uint8_t *l3) const
{
    unsigned pos = 0;

    put(l3, pos, 0, 2); // Timing not changed on request, no LCH in frame 3
    put(l3, pos, 1, 1); // Pre-emption allowed
    put(l3, pos, 0, 8); // Power class not told, single frequency
    put(l3, pos, 0, 8); // Speech
    put(l3, pos, priority, 2);
    put(l3, pos, 0, 1); // Clear
    put(l3, pos, txGroup ? 1 : 0, 1);
    put(l3, pos, 0, 3);
    return pos;
}

unsigned DirectStation::ceasedElements(uint8_t *l3, const bool preempted) const
{
    unsigned pos = 0;

    put(l3, pos, preempted ? PREEMPT_UNITS : remaining, 6);
    put(l3, pos, 0, 1);                 // Timing not changed on request
    put(l3, pos, preempted ? 0 : 1, 1); // Requests allowed
    put(l3, pos, preempted ? 0 : 1, 1); // Among them requests to transmit
    if (preempted == false)
        put(l3, pos, 0, 8);             // In the usual frames only
    put(l3, pos, 0, 2); // No priority to the last user, same timing
    put(l3, pos, priority, 2);
    put(l3, pos, preempted ? CAUSE_PREEMPTED : CAUSE_END, 4);
    return pos;
}

unsigned DirectStation::reservedElements(uint8_t *l3) const
{
    unsigned pos = 0;

    put(l3, pos, 0, 1); // Reserved after a transmission
    put(l3, pos, remaining, 6);
    put(l3, pos, 0, 1); // Timing not changed on request
    put(l3, pos, 3, 2); // Requests allowed, to transmit too
    put(l3, pos, 0, 8); // In the usual frames only
    put(l3, pos, 0, 4); // Power class not told
    put(l3, pos, priority, 2);
    put(l3, pos, 0, 2); // Single frequency
    return pos;
}

unsigned DirectStation::acceptElements(uint8_t *l3) const
{
    unsigned pos = 0;

    put(l3, pos, 0, 1); // Same timing
    if (yieldPreempt) {
        put(l3, pos, yieldNewCall ? 1 : 0, 1);
        put(l3, pos, 0, 4); // To transmit speech
    }

    return pos;
}

void DirectStation::sendSync(const uint8_t type, const uint32_t dst,
                             const uint8_t *l3, const unsigned bits,
                             const uint8_t countdown)
{
    struct scn_msg msg = {};

    msg.msg_type = type;
    msg.frame_countdown = countdown;
    msg.l3 = l3;
    msg.l3_bits = bits;
    prepare(dst);
    scn_dsb(&slots, &msg);
    emit();
}

void DirectStation::emit()
{
    if (captured && sendable && (sink != nullptr))
        sink(user, burst.data(), clock, clockStart);

    captured = false;
}

void DirectStation::prepare(const uint32_t dst)
{
    slots.tn = clock.tn;
    slots.fn = clock.fn;
    slots.dst = dst;
}

uint32_t DirectStation::random()
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

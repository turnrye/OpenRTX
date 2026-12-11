/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TETRA_MOBILE_H
#define TETRA_MOBILE_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <tetra/tetra.h>
#include <array>
#include <cstddef>
#include <cstdint>

#include "protocols/TETRA/MobileUplink.hpp"

namespace TETRA
{

/**
 * The procedures of a mobile station on a trunked cell, EN 300 392-2:
 * registration and group attachment (clause 16), group and individual
 * calls (clause 14.5), status and text (clauses 14.5.6 and 29).
 *
 * It is given what the receiver hears of the cell and what the user asks
 * for, and it says which message is to go to the cell next. It keeps no
 * time of its own: frame() is called once per TDMA frame.
 *
 * The messages go in the acknowledged service of the basic link, clause
 * 22.2: each is sent again until the cell acknowledges it, and what the
 * cell sends in that service is acknowledged. A message goes by random
 * access (clause 23.5.1) with the parameters the cell broadcasts for access
 * code A: whether a first sending may go at once, the wait for the
 * response (WT) and the number of sendings (Nu). A message longer than the
 * control burst asks for capacity and its rest waits for the slot the cell
 * grants: continuation().
 *
 * What it leaves out is in docs/tetra.md. The main points: the length of
 * the access frame is assumed, since it comes with each slot's access
 * field, which the receiver does not report; a cell that asks for
 * authentication stops it, since the answer needs an algorithm that is not
 * public.
 */
class Mobile
{
public:
    /**
     * Where the station is with the cell.
     */
    enum class State : uint8_t {
        NO_CELL,        ///< No cell is heard.
        REGISTERING,    ///< Location update asked.
        ATTACHING,      ///< Group attachment asked.
        IDLE,           ///< Registered, no call.
        CALLING,        ///< Call set-up asked.
        RINGING,        ///< An individual call waits for an answer.
        ANSWERING,      ///< The answer was sent.
        IN_CALL,        ///< In a call, listening.
        DEMANDING,      ///< Permission to talk asked.
        TALKING,        ///< Permission to talk granted.
        REJECTED,       ///< The cell refused the registration.
        AUTHENTICATION, ///< The cell asks for authentication: not supported.
    };

    /**
     * What became of the last text sent.
     */
    enum class Delivery : uint8_t {
        NONE,      ///< No text was sent.
        WAITING,   ///< To be sent, or sent and no report yet.
        DELIVERED, ///< The report says it arrived.
        FAILED,    ///< The report says it did not.
    };

    /**
     * Constructor.
     */
    Mobile();

    /**
     * Destructor.
     */
    ~Mobile();

    /**
     * Start over, with no cell.
     *
     * @param issi: individual identity of the station.
     * @param gssi: group to attach to, or zero for none.
     */
    void init(const uint32_t issi, const uint32_t gssi);

    /**
     * Take an event of the receiver on the downlink of the cell.
     *
     * @param ev: the event.
     */
    void event(const struct tetra_event &ev);

    /**
     * A TDMA frame went by: count the waits and send again what got no
     * acknowledgement.
     */
    void frame();

    /**
     * The PTT was pressed or released.
     *
     * @param pressed: true if pressed.
     * @param dst: group or unit to call if there is no call.
     * @param group: true if dst is a group.
     * @return false if a press can do nothing in the current state.
     */
    bool ptt(const bool pressed, const uint32_t dst, const bool group);

    /**
     * Answer the individual call that rings.
     *
     * @return false if none does.
     */
    bool answer();

    /**
     * Leave the call, or refuse the one that rings.
     *
     * @return false if there is no call.
     */
    bool hangUp();

    /**
     * The release of the call in progress was not heard: forget the call
     * as the release would have, without a word to the cell.
     */
    void releaseLost();

    /**
     * Send a pre-coded status.
     *
     * @param dst: unit or group it is for.
     * @param status: status value.
     * @return false if not registered or too much is waiting.
     */
    bool sendStatus(const uint32_t dst, const uint16_t status);

    /**
     * Send a text, and ask for the report of its delivery.
     *
     * @param dst: unit or group it is for.
     * @param text: text in ISO 8859-1, NUL terminated.
     * @return false if not registered or too much is waiting.
     */
    bool sendText(const uint32_t dst, const char *text);

    /**
     * The message to send to the cell, if one is due.
     *
     * @param blocks: number of its blocks.
     * @param reserved: true if the station has a slot of its own to send
     * it in, so that it does not wait as a random access does.
     * @return the blocks, or nullptr if nothing is to be sent now.
     */
    const MobileUplink *pending(size_t &blocks, const bool reserved);

    /**
     * The message given by pending() was sent: its first block if it has
     * several.
     */
    void sent();

    /**
     * The rest of a message of several blocks, once the cell granted the
     * slot for it.
     *
     * @param blocks: number of blocks of the message, the first included.
     * @return the blocks, or nullptr if no slot was granted.
     */
    const MobileUplink *continuation(size_t &blocks);

    /**
     * The blocks given by continuation() were sent.
     */
    void continued();

    /**
     * @return where the station is with the cell.
     */
    State state() const
    {
        return current;
    }

    /**
     * @return identifier of the current call.
     */
    uint16_t callId() const
    {
        return call;
    }

    /**
     * @return what became of the last text sent.
     */
    Delivery delivery() const
    {
        return report;
    }

    /**
     * @return cause the cell gave when it refused the registration.
     */
    uint8_t rejectCause() const
    {
        return cause;
    }

    /**
     * @return the group the cell assigned to us besides our own, by dynamic
     * group number assignment, or zero.
     */
    uint32_t dynamicGroup() const
    {
        return assigned;
    }

    /**
     * @return true if the group attachment was accepted.
     */
    bool attached() const
    {
        return groupAttached;
    }

private:
    /**
     * Kinds of message waiting for the uplink.
     */
    enum class Kind : uint8_t {
        LOCATION,
        ATTACH,
        SETUP,
        CONNECT,
        TX_DEMAND,
        TX_CEASED,
        DISCONNECT,
        STATUS,
        TEXT,
        REPORT,
        GROUP_ACK,
    };

    /**
     * A message waiting for the uplink.
     */
    struct Request {
        uint32_t dst;   ///< Called party, where there is one.
        uint16_t value; ///< Call identifier or status.
        Kind kind;      ///< What to send.
        bool group;     ///< The called party is a group.
    };

    /**
     * Random access parameters of the cell, clause 21.4.4.3.
     */
    struct Access {
        uint8_t immediate; ///< IMM: zero if a first sending must wait.
        uint8_t wait;      ///< WT: frames to wait for the response.
        uint8_t sendings;  ///< Nu: sendings of a message.
        bool longFrame;    ///< Access frames four times as long.
        bool defined;      ///< From an ACCESS-DEFINE, not the default.
    };

    /**
     * Forget the cell: no registration, no call, nothing to send.
     */
    void reset();

    /**
     * Put a message at the end of the queue.
     *
     * @param request: the message.
     * @return false if the queue is full.
     */
    bool push(const Request &request);

    /**
     * Drop the message at the head of the queue.
     */
    void pop();

    /**
     * Drop all the messages of the queue.
     */
    void clearQueue();

    /**
     * Drop the message at the head of the queue if it is of a kind: its
     * answer came.
     *
     * @param kind: the kind answered.
     */
    void answered(const Kind kind);

    /**
     * Build the message at the head of the queue.
     *
     * @return number of its blocks.
     */
    size_t build();

    /**
     * The head of the queue got no acknowledgement after all its sendings.
     */
    void gaveUp();

    /**
     * The wait of the current state ran out.
     */
    void timedOut();

    /**
     * The cell acknowledged a message of the link.
     *
     * @param received: the number it acknowledges, N(R).
     */
    void linkAcknowledged(const uint8_t received);

    /**
     * Take a PDU the receiver reports as it is: link headers, the access
     * parameters and slot grants of the MAC, authentication.
     *
     * @param pdu: the PDU.
     */
    void onPdu(const struct tetra_pdu &pdu);

    /**
     * Take a mobility management event.
     *
     * @param mm: the event.
     */
    void onMobility(const struct tetra_mm &mm);

    /**
     * Take a call control event.
     *
     * @param event: the event.
     */
    void onCall(const struct tetra_call &event);

    /**
     * Take short data: the report of a text we sent.
     *
     * @param sds: the short data.
     */
    void onShortData(const struct tetra_sds &sds);

    /**
     * Ask for the registration.
     */
    void registerNow();

    /**
     * @param first: true for the first sending of a message.
     * @return a number of frames to wait before a random access.
     */
    uint8_t randomWait(const bool first);

    static constexpr size_t QUEUE_SIZE = 4;        ///< Messages waiting.
    static constexpr uint16_t ANSWER_FRAMES = 90;  ///< Wait for an answer.
    static constexpr uint8_t FRAME_SHORT = 4;      ///< Access frame, frames.
    static constexpr uint8_t FRAME_LONG = 16;      ///< With the long factor.
    static constexpr uint8_t IMMEDIATE = 15;       ///< IMM: always at once.
    static constexpr uint8_t DEFAULT_WAIT = 5;     ///< WT before it is heard.
    static constexpr uint8_t DEFAULT_SENDINGS = 5; ///< Nu before it is heard.
    static constexpr uint16_t RETRY_FRAMES = 180;  ///< Before registering anew.
    static constexpr uint16_t SETUP_FRAMES = 530;  ///< For a call to connect.
    static constexpr size_t TEXT_SIZE = MobileUplink::TEXT_MAX + 1;

    MobileUplink uplink;                   ///< Builder of the messages.
    std::array<Request, QUEUE_SIZE> queue; ///< Messages waiting.
    std::array<char, TEXT_SIZE> text;      ///< Text waiting.
    uint32_t issi;                         ///< Our identity.
    uint32_t gssi;                         ///< Our group, or zero.
    uint32_t assigned;                     ///< Group the cell gave us, or 0.
    uint32_t random;                       ///< State of the random waits.
    Access access;                         ///< Random access parameters.
    size_t builtBlocks;                    ///< Blocks of the head, if built.
    uint16_t call;                         ///< Identifier of the call.
    uint16_t timer;                        ///< Frames of the current wait.
    uint8_t queued;                        ///< Messages in the queue.
    uint8_t answerWait;                    ///< Frames left for its response.
    uint8_t sendings;                      ///< Times the head was sent.
    uint8_t wait;                          ///< Frames before the head goes.
    uint8_t cause;                         ///< Reject cause.
    uint8_t reference;                     ///< Reference of the last text.
    uint8_t number;                        ///< N(S) of the head.
    uint8_t ackNumber;                     ///< N(S) to acknowledge.
    State current;                         ///< State with the cell.
    Delivery report;                       ///< State of the last text.
    bool cellKnown;                        ///< The cell told who it is.
    bool awaiting;                         ///< The head waits for its ack.
    bool needGrant;                        ///< Its rest waits for a slot.
    bool granted;                          ///< The slot for it was granted.
    bool ackOwed;                          ///< An acknowledgement is due.
    bool ackBuilt;                         ///< It is what pending() gave.
    bool groupAttached;                    ///< The group was accepted.
    bool groupCall;                        ///< The call is a group call.
    bool pttHeld;                          ///< The PTT is pressed.
};

} // namespace TETRA

#endif // TETRA_MOBILE_H

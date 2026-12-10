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
 * What it leaves out is in docs/tetra.md. The main points: the messages go
 * in the unacknowledged service of the link layer and are repeated until
 * the cell answers them at layer 3; the wait before a random access is
 * drawn here rather than taken from what the cell broadcasts; a cell that
 * asks for authentication stops it, since the answer needs an algorithm
 * that is not public.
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
     * A TDMA frame went by: count the waits and repeat what got no answer.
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
     * @return the blocks, or nullptr if nothing is to be sent now.
     */
    const MobileUplink *pending(size_t &blocks);

    /**
     * The message given by pending() was sent.
     */
    void sent();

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
     * @param kind: a kind of message.
     * @return true if the cell answers it at layer 3.
     */
    static bool expectsAnswer(const Kind kind);

    /**
     * The head of the queue got no answer after all its repetitions.
     */
    void gaveUp();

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
     * @return a number of frames to wait before a random access.
     */
    uint8_t randomWait();

    static constexpr size_t QUEUE_SIZE = 4;       ///< Messages waiting.
    static constexpr uint8_t ANSWER_FRAMES = 18;  ///< Wait for an answer.
    static constexpr uint8_t ATTEMPTS = 4;        ///< Sendings of a message.
    static constexpr uint8_t ACCESS_SPREAD = 4;   ///< Random wait, frames.
    static constexpr uint16_t RETRY_FRAMES = 180; ///< Before registering anew.
    static constexpr uint16_t SETUP_FRAMES = 530; ///< For a call to connect.
    static constexpr size_t TEXT_SIZE = MobileUplink::TEXT_MAX + 1;

    MobileUplink uplink;                   ///< Builder of the messages.
    std::array<Request, QUEUE_SIZE> queue; ///< Messages waiting.
    std::array<char, TEXT_SIZE> text;      ///< Text waiting.
    uint32_t issi;                         ///< Our identity.
    uint32_t gssi;                         ///< Our group, or zero.
    uint32_t random;                       ///< State of the random waits.
    size_t builtBlocks;                    ///< Blocks of the head, if built.
    uint16_t call;                         ///< Identifier of the call.
    uint16_t timer;                        ///< Frames of the current wait.
    uint8_t queued;                        ///< Messages in the queue.
    uint8_t attempts;                      ///< Frames left for its answer.
    uint8_t sendings;                      ///< Times the head was sent.
    uint8_t wait;                          ///< Frames before the head goes.
    uint8_t cause;                         ///< Reject cause.
    uint8_t reference;                     ///< Reference of the last text.
    State current;                         ///< State with the cell.
    Delivery report;                       ///< State of the last text.
    bool cellKnown;                        ///< The cell told who it is.
    bool awaiting;                         ///< The head waits for an answer.
    bool groupAttached;                    ///< The group was accepted.
    bool groupCall;                        ///< The call is a group call.
    bool pttHeld;                          ///< The PTT is pressed.
};

} // namespace TETRA

#endif // TETRA_MOBILE_H

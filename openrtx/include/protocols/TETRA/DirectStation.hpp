/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TETRA_DIRECT_STATION_H
#define TETRA_DIRECT_STATION_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <tetra/tetra.h>
#include <array>
#include <cstddef>
#include <cstdint>

#include "dmo_scenario.h"

namespace TETRA
{

/**
 * A station on a direct mode channel, without repeater or gateway: what it
 * sends and when, EN 300 396-3 clauses 6 and 8.
 *
 * The station keeps the time of the channel: the slot and the frame, and the
 * sample at which a slot starts. Alone, it sets that time itself. When it
 * hears a master, it takes the time of that master, and keeps it when the
 * channel becomes its own, so a call goes from one station to the next
 * without the others losing the slots.
 *
 * A call is a series of transmissions. The station that transmits is the
 * master: it sets the transmission up, sends the speech in slot 1 of frames
 * 1 to 17 and tells of the call in frames 6, 12 and 18. When it stops it
 * keeps the channel reserved for the call for a while. During that time
 * another station of the call asks for the channel with a random access in
 * slot 3 of frames 2, 5, 8, 11, 14 and 17, and transmits once the master has
 * given it over. A station with a pre-emptive priority may ask in the same
 * slots while the master is still talking.
 *
 * Short messages go out on a free channel. One sent to a single station is
 * acknowledged by it, and sent again when it is not.
 *
 * The station decides one slot ahead of the time it is told, so that a
 * transmitter has the time to start. What is simplified is in
 * docs/tetra.md.
 */
class DirectStation
{
public:
    /**
     * What the station is doing.
     */
    enum class State : uint8_t {
        IDLE,      ///< The channel is free.
        CALLING,   ///< Master, setting a transmission up.
        TALKING,   ///< Master, sending speech.
        ENDING,    ///< Master, telling that its transmission is over.
        HOLDING,   ///< Master of a channel reserved for the call.
        YIELDING,  ///< Master, giving the channel to who asked for it.
        LISTENING, ///< Another station is master of the channel.
        ASKING,    ///< Asking the master for the channel.
        MESSAGE,   ///< Sending a short message.
        AWAITING,  ///< Waiting for the acknowledgement of a message.
    };

    /**
     * What became of the last short message.
     */
    enum class Delivery : uint8_t {
        NONE,      ///< Nothing was sent.
        PENDING,   ///< Waiting for the channel, or being sent.
        DELIVERED, ///< Sent, and acknowledged if it had to be.
        FAILED,    ///< Not acknowledged, or refused.
    };

    /**
     * A repeater or gateway heard on the channel.
     */
    struct relay {
        uint16_t address; ///< Its address, 0 when none was heard.
        uint8_t kind;     ///< enum tetra_dmo_comm.
        bool busy;        ///< It tells the channel is in use.
    };

    static constexpr size_t BURST_BITS = 470;     ///< Bits of a burst.
    static constexpr size_t GUARD_BITS = 34;      ///< Of a slot before a burst.
    static constexpr size_t SPEECH_BITS = 137;    ///< Bits of a speech frame.
    static constexpr size_t TEXT_MAX = 120;       ///< Characters of a text.

    static constexpr uint8_t PRIORITY_NORMAL = 0; ///< Normal call.
    static constexpr uint8_t PRIORITY_PREEMPT = 2;   ///< Takes the channel.
    static constexpr uint8_t PRIORITY_EMERGENCY = 3; ///< Emergency call.

    /**
     * Takes a burst to send.
     *
     * @param user: pointer given to init().
     * @param bits: BURST_BITS bits, one per element. The burst starts
     * GUARD_BITS bits into its slot.
     * @param slot: slot and frame the burst is sent in.
     * @param start: sample at which that slot starts.
     */
    using BurstSink = void (*)(void *user, const uint8_t *bits,
                               const struct tetra_time &slot, uint32_t start);

    /**
     * Gives the next encoded speech frames, without waiting for them.
     *
     * @param user: pointer given to init().
     * @param frames: SPEECH_BITS bits each, one per element.
     * @param count: number of frames wanted.
     * @return false if that many are not ready: none is taken then.
     */
    using SpeechSource = bool (*)(void *user, uint8_t *frames, size_t count);

    /**
     * Constructor.
     */
    DirectStation();

    /**
     * Destructor.
     */
    ~DirectStation();

    /**
     * Set the station up, on a channel taken to be free.
     *
     * @param sink: function taking the bursts.
     * @param speech: function giving the speech frames.
     * @param user: pointer handed to both.
     * @param mcc: country code of the station.
     * @param mnc: network code of the station.
     * @param issi: individual identity of the station.
     * @param slotSamples: samples in a time slot.
     */
    void init(const BurstSink sink, const SpeechSource speech, void *user,
              const uint16_t mcc, const uint16_t mnc, const uint32_t issi,
              const uint32_t slotSamples);

    /**
     * Set whom the push to talk calls.
     *
     * @param dst: group or unit called.
     * @param group: true for a group.
     * @param priority: priority of the call, PRIORITY_NORMAL to
     * PRIORITY_EMERGENCY.
     */
    void setCall(const uint32_t dst, const bool group, const uint8_t priority);

    /**
     * Take in what the receiver heard on the channel.
     *
     * @param ev: event of libtetra's direct mode receiver.
     */
    void event(const struct tetra_event &ev);

    /**
     * Tell the slot the receiver is in: the time of the master it hears.
     *
     * @param time: slot and frame coming in.
     * @param start: sample at which that slot started.
     */
    void sync(const struct tetra_time &time, const uint32_t start);

    /**
     * Let the time pass: decide the slots that start up to one slot after
     * the time given, and send their bursts.
     *
     * @param now: sample the station is at.
     */
    void run(const uint32_t now);

    /**
     * Press or release the push to talk.
     *
     * @param pressed: true when pressed.
     * @return false if the channel cannot be asked for now.
     */
    bool ptt(const bool pressed);

    /**
     * Send a status when the channel is free.
     *
     * @param dst: unit or group it is for.
     * @param status: status value.
     * @param acknowledged: true for a single unit, which acknowledges.
     * @return false if a message is still being sent.
     */
    bool sendStatus(const uint32_t dst, const uint16_t status,
                    const bool acknowledged);

    /**
     * Send a text when the channel is free.
     *
     * @param dst: unit or group it is for.
     * @param text: text in ISO 8859-1, NUL terminated, TEXT_MAX at most.
     * @param acknowledged: true for a single unit, which acknowledges.
     * @return false if a message is still being sent.
     */
    bool sendText(const uint32_t dst, const char *text,
                  const bool acknowledged);

    /**
     * @return what the station is doing.
     */
    State state() const
    {
        return current;
    }

    /**
     * @return true while the station wants speech frames.
     */
    bool talking() const
    {
        return (current == State::CALLING) || (current == State::TALKING);
    }

    /**
     * @return true while the station is the master of the channel.
     */
    bool master() const;

    /**
     * @return what became of the last short message.
     */
    Delivery delivery() const
    {
        return message.delivery;
    }

    /**
     * @return true, once, after the channel asked for was not given.
     */
    bool refused();

    /**
     * @return random access requests sent since init().
     */
    uint32_t requests() const
    {
        return requestCount;
    }

    /**
     * @return the repeater or gateway heard on the channel.
     */
    const struct relay &heardRelay() const
    {
        return repeater;
    }

private:
    /**
     * Kinds of random access request.
     */
    enum class Ask : uint8_t {
        CHANGEOVER, ///< The channel reserved for the call we are in.
        PREEMPT,    ///< The channel of a master, by priority.
    };

    /**
     * An answer a station that is not the master sends in slots 1 and 3.
     */
    struct answer {
        uint32_t dst;   ///< Station it is for.
        uint8_t type;   ///< Message type, 0 when there is none.
        uint8_t l3[2];  ///< Elements of the message.
        uint8_t l3Bits; ///< Their number of bits.
        uint8_t from;   ///< Frame of the message answered.
        uint8_t wait;   ///< Frames after it before the answer starts.
        uint8_t frames; ///< Frames the answer is still sent in.
        bool started;   ///< The first frame was reached.
    };

    /**
     * The short message being sent.
     */
    struct shortData {
        std::array<uint8_t, 160> l3; ///< Elements of the message.
        uint32_t dst;                ///< Station or group it is for.
        uint16_t l3Bits;             ///< Their number of bits.
        uint16_t offset;             ///< Bits sent before the next part.
        uint8_t fragments;           ///< Parts after the head.
        uint8_t sent;                ///< Parts sent.
        uint8_t silent;              ///< Sendings that got no answer.
        uint8_t negative;            ///< Sendings answered as not received.
        uint8_t wait;                ///< Frames left to wait for an answer.
        Delivery delivery;           ///< What became of it.
        bool acknowledged;           ///< An answer is expected.
        bool queued;                 ///< Waiting for a free channel.
    };

    /**
     * Take a slot built by libtetra's builders.
     */
    static void capture(void *user, const uint8_t *bits, bool active);

    /**
     * Decide the slot the clock is at.
     *
     * @param sendable: false when it is too late to send in it.
     */
    void slot(const bool sendable);

    /**
     * Start of a frame: timers, and the changes that wait for one.
     */
    void frameStart();

    /**
     * Slots of the master in each of its states.
     */
    void callingSlot();
    void talkingSlot();
    void endingSlot();
    void holdingSlot();
    void yieldingSlot();
    void messageSlot();

    /**
     * Slot of a station asking for the channel.
     */
    void askingSlot();

    /**
     * Slot of an answer to a master.
     */
    void answerSlot();

    /**
     * Take in a message of the channel as it came.
     *
     * @param pdu: message with its addresses.
     * @param frame: frame it came in.
     */
    void onMessage(const struct tetra_pdu &pdu, const uint8_t frame);

    /**
     * Take in a request for the channel sent to us.
     *
     * @param pdu: DM-TX REQUEST or DM-PREEMPT.
     */
    void onRequest(const struct tetra_pdu &pdu);

    /**
     * Take in a short message received.
     *
     * @param sds: message.
     * @param frame: frame it was complete in.
     */
    void onShortData(const struct tetra_sds &sds, const uint8_t frame);

    /**
     * Start asking the master for the channel.
     *
     * @return false if the channel does not allow it.
     */
    bool ask();

    /**
     * @return true if a random access may be sent in slot 3 of the frame.
     */
    bool accessFrame() const;

    /**
     * Stop asking: the channel was not given.
     */
    void abandon();

    /**
     * Become the master and set a transmission up.
     *
     * @param from: frame of the message that allows it.
     * @param wait: frames after it before the set-up starts.
     */
    void takeChannel(const uint8_t from, const uint8_t wait);

    /**
     * Stop being the master: the channel is free.
     */
    void freeChannel();

    /**
     * Queue a short message.
     */
    bool queueMessage(const uint32_t dst, const unsigned bits,
                      const bool acknowledged);

    /**
     * Start sending the short message, or sending it again.
     */
    void startMessage();

    /**
     * Prepare an answer to a master.
     */
    void prepareAnswer(const uint8_t type, const uint32_t dst,
                       const uint8_t from, const uint8_t wait);

    /**
     * @return frames from one to the frame the clock is at.
     */
    uint8_t framesSince(const uint8_t frame) const;

    /**
     * Build the elements of the messages of a call.
     *
     * @param l3: room for the elements.
     * @return their number of bits.
     */
    unsigned setupElements(uint8_t *l3) const;
    unsigned ceasedElements(uint8_t *l3, const bool preempted) const;
    unsigned reservedElements(uint8_t *l3) const;
    unsigned acceptElements(uint8_t *l3) const;

    /**
     * Send a message in a synchronisation burst.
     */
    void sendSync(const uint8_t type, const uint32_t dst, const uint8_t *l3,
                  const unsigned bits, const uint8_t countdown);

    /**
     * Give the burst captured to the sink.
     */
    void emit();

    /**
     * Set the builders to the slot the clock is at.
     *
     * @param dst: destination of the messages built.
     */
    void prepare(const uint32_t dst);

    /**
     * @return a random number.
     */
    uint32_t random();

    static constexpr uint8_t MSG_RESERVED = 0;     ///< DM-RESERVED.
    static constexpr uint8_t MSG_SETUP = 8;        ///< DM-SETUP.
    static constexpr uint8_t MSG_SETUP_PRES = 9;   ///< DM-SETUP PRES.
    static constexpr uint8_t MSG_CONNECT = 10;     ///< DM-CONNECT.
    static constexpr uint8_t MSG_CONNECT_ACK = 12; ///< DM-CONNECT ACK.
    static constexpr uint8_t MSG_OCCUPIED = 13;    ///< DM-OCCUPIED.
    static constexpr uint8_t MSG_TX_CEASED = 15;   ///< DM-TX CEASED.
    static constexpr uint8_t MSG_TX_REQUEST = 16;  ///< DM-TX REQUEST.
    static constexpr uint8_t MSG_TX_ACCEPT = 17;   ///< DM-TX ACCEPT.
    static constexpr uint8_t MSG_PREEMPT = 18;     ///< DM-PREEMPT.
    static constexpr uint8_t MSG_PRE_ACCEPT = 19;  ///< DM-PRE ACCEPT.
    static constexpr uint8_t MSG_REJECT = 20;      ///< DM-REJECT.
    static constexpr uint8_t MSG_SDS_UDATA = 22;   ///< DM-SDS UDATA.
    static constexpr uint8_t MSG_SDS_DATA = 23;    ///< DM-SDS DATA.
    static constexpr uint8_t MSG_SDS_ACK = 24;     ///< DM-SDS ACK.

    static constexpr uint8_t FRAMES = 18;          ///< Frames of a multiframe.
    static constexpr uint8_t SETUP_FRAMES = 2;     ///< Frames of a set-up.
    static constexpr uint8_t CEASED_FRAMES = 2;    ///< Of the end of a talk.
    static constexpr uint8_t ACCEPT_FRAMES = 2;    ///< Of a channel given.
    static constexpr uint8_t ANSWER_FRAMES = 2;    ///< Of an answer, DN210.
    static constexpr uint8_t HEAD_FRAMES = 2;      ///< Of the head of a text.
    static constexpr uint8_t SINGLE_FRAMES = 3;    ///< Of a lone message.
    static constexpr uint8_t RESERVATION = 10;     ///< Units of six frames.
    static constexpr uint8_t PREEMPT_UNITS = 3;    ///< Told when pre-empted.
    static constexpr uint8_t RESPONSE_FRAMES = 3;  ///< DT211.
    static constexpr uint8_t ACCESS_VALID = 36;    ///< DT214, frames.
    static constexpr uint8_t INACTIVITY = 90;      ///< DT221, frames.
    static constexpr uint8_t SENDINGS = 8;         ///< DN213.
    static constexpr uint8_t SENDINGS_URGENT = 16; ///< DN215.
    static constexpr uint8_t ACK_FRAMES = 8;       ///< DT316, frames.
    static constexpr uint8_t TRIES_NEGATIVE = 3;   ///< DN315.
    static constexpr uint8_t TRIES_SILENT = 2;     ///< DN316.
    static constexpr uint8_t CAUSE_END = 1;        ///< Normal end.
    static constexpr uint8_t CAUSE_PREEMPTED = 2;  ///< Channel taken.
    static constexpr uint8_t REJECT_INVALID = 1;   ///< Request invalid.
    static constexpr uint8_t REJECT_RESTART = 2;   ///< Master talks again.
    static constexpr uint8_t ACK_RECEIVED = 0;     ///< Fully received.
    static constexpr uint8_t ACK_BAD_FCS = 2;      ///< Check sum failed.
    static constexpr unsigned SYNC_L3_BITS = 25;   ///< In a fragmented head.
    static constexpr unsigned FRAG_BITS = 264;     ///< In a later part.
    static constexpr unsigned SECOND_BLOCK = 252;  ///< Bit of a normal burst.
    static constexpr size_t TCH_BITS = 432;        ///< Of a traffic slot.

    struct dmo_scn slots;     ///< Builders of libtetra: addresses.
    BurstSink sink;           ///< Takes the bursts.
    SpeechSource speech;      ///< Gives the speech.
    void *user;               ///< For both.
    struct tetra_time clock;  ///< Slot the station decides next.
    uint32_t clockStart;      ///< Sample that slot starts at.
    uint32_t slotSamples;     ///< Samples of a slot.
    uint32_t issi;            ///< Our identity.
    uint32_t callDst;         ///< Whom the push to talk calls.
    uint32_t txDst;           ///< Whom the transmission is for.
    uint32_t chanMaster;      ///< Master of the channel.
    uint32_t chanDst;         ///< Whom its call is for.
    uint32_t yieldTo;         ///< Who asked for the channel.
    uint32_t rejectTo;        ///< Who is refused it.
    uint32_t sdsFrom;         ///< Sender of the message being received.
    uint32_t rng;             ///< Random numbers.
    uint32_t requestCount;    ///< Random accesses sent.
    struct answer reply;      ///< Answer to a master.
    struct shortData message; ///< Short message of ours.
    struct relay repeater;    ///< Repeater or gateway heard.
    std::array<uint8_t, BURST_BITS> burst; ///< Burst built.
    State current;                         ///< What the station does.
    Ask askKind;                           ///< What it asks for.
    uint8_t priority;                      ///< Of our calls.
    uint8_t chanPriority;                  ///< Of the call on the channel.
    uint8_t framesLeft;   ///< Frames left of what is being sent.
    uint8_t remaining;    ///< Reservation left, units of six frames.
    uint8_t waitFrom;     ///< Frame of the message that lets us send.
    uint8_t waitFrames;   ///< Frames after it before we do.
    uint8_t blocked;      ///< Frames without random access.
    uint8_t accessAge;    ///< Frames since access was told allowed.
    uint8_t quiet;        ///< Frames since the master was heard.
    uint8_t relayAge;     ///< Frames since the relay was heard.
    uint8_t askSent;      ///< Requests sent in this attempt.
    uint8_t askSkip;      ///< Access slots to let pass.
    uint8_t askWait;      ///< Frames left to wait for the answer.
    uint8_t sdsFrame;     ///< Frame of the head of a message.
    uint8_t sdsCountdown; ///< Frames the head is still repeated.
    bool clockValid;      ///< The clock was set.
    bool sendable;        ///< The slot can still be sent in.
    bool captured;        ///< A burst was built.
    bool callGroup;       ///< The push to talk calls a group.
    bool txGroup;         ///< The transmission is for a group.
    bool chanBusy;        ///< Another master has the channel.
    bool chanReserved;    ///< It is reserved, not transmitted on.
    bool chanGroup;       ///< Its call is a group call.
    bool member;          ///< We are in the call of the channel.
    bool preemptible;     ///< Its master takes pre-emptions.
    bool requestsOk;      ///< Requests allowed in reservation.
    bool changeoverOk;    ///< And requests to transmit.
    bool pttHeld;         ///< The push to talk is pressed.
    bool wantCall;        ///< A transmission is to be set up.
    bool yieldPending;    ///< The channel is to be given over.
    bool yieldPreempt;    ///< By pre-emption.
    bool yieldNewCall;    ///< For another call.
    bool yieldTalking;    ///< While we were sending speech.
    bool rejectPending;   ///< A request is to be refused.
    bool refusal;         ///< The channel asked for was not given.
    bool sdsExpected;     ///< The message received wants an answer.
    uint8_t rejectCause;  ///< Why.
};

} // namespace TETRA

#endif // TETRA_DIRECT_STATION_H

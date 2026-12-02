/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPMODE_DMR_H
#define OPMODE_DMR_H

#include "protocols/DMR/ChannelAccess.h"
#include "rtx/OpMode.hpp"

/**
 * Operating mode for DMR.
 *
 * Receiving surfaces the link control of the decoded calls, which is what the
 * user interface shows as "last heard", and plays their voice. Transmitting
 * keys a call from the radio's own DMR ID carrying the microphone's voice. The
 * baseband runs the calls on a thread of its own; this mode hands their state
 * to the rtx status and starts and stops the audio: the playback while a call
 * is received, the microphone while transmitting.
 */
class OpMode_DMR : public OpMode
{
public:
    OpMode_DMR()
    {
    }

    ~OpMode_DMR()
    {
    }

    virtual void enable() override;

    virtual void disable() override;

    virtual void update(rtxStatus_t *const status, const bool newCfg) override;

    virtual opmode getID() override
    {
        return OPMODE_DMR;
    }

    virtual bool rxSquelchOpen() override
    {
        return false;
    }

private:
    /**
     * Idle handling: move on to reception once the baseband is up, or into
     * transmission when the PTT is pressed.
     */
    void offState(rtxStatus_t *const status);

    /**
     * Receive handling: run the receiver update, surface the decoded call and
     * play its voice, handing over to transmission when the PTT is pressed.
     */
    void rxState(rtxStatus_t *const status);

    /**
     * Transmit handling: play the talk permit tone, key the call and the
     * microphone, hold it while the PTT is down, and let the terminator play
     * out before returning to reception on release or at the transmit
     * timeout.
     */
    void txState(rtxStatus_t *const status);

    /**
     * Wake-up handling, before keying up through a repeater that is not heard:
     * send the wake-up with the radio transmitting, listen for the repeater
     * with it receiving, and key up once the repeater answers, sending the
     * wake-up again a few times before giving up.
     */
    void wakeupState(rtxStatus_t *const status);

    /**
     * Send the repeater a wake-up, with the radio transmitting.
     */
    void sendWakeup(const rtxStatus_t *const status);

    /**
     * Play the talk permit tone ahead of the key-up, or key up at once if the
     * tone cannot play.
     */
    void permitTx(rtxStatus_t *const status);

    /**
     * Permit tone handling: key up once the tone is over, unless the PTT was
     * released or the repeater lost meanwhile.
     */
    void permitState(rtxStatus_t *const status);

    /**
     * Key the call up, with the microphone.
     */
    void keyUp(rtxStatus_t *const status);

    /**
     * Start capturing and encoding the microphone.
     */
    void startMic();

    /**
     * Refuse a key-up, saying why on the tap and with the talk reject tone
     * while the PTT stays down, and fall back to reception.
     *
     * @param reason: why, for the log.
     */
    void refuseTx(rtxStatus_t *const status, const char *reason);

    /**
     * Tell whether the PTT asks for a transmission: pressed, transmission
     * allowed, and not still held down from a key-up that was refused.
     */
    bool pttAsksTx(const rtxStatus_t *const status);

    /**
     * Send the Feature Not Supported answer owed to a station, if one is,
     * once the channel is free: ETSI TS 102 361-2 clause 5.1.2, with the
     * polite channel access of ETSI TS 102 361-1 clause 5.2.2.3. The answer
     * is dropped where transmitting is not allowed, through a repeater not
     * heard, and on a channel that stays busy.
     *
     * @param status: rtx status.
     * @param callActive: a call is being received.
     * @return true if the answer is being sent, the radio transmitting.
     */
    bool answerFns(rtxStatus_t *const status, const bool callActive);

    /**
     * Drop the Feature Not Supported answer owed, if any.
     *
     * @param reason: why, for the log.
     */
    void dropFns(const char *reason);

    /**
     * Answer handling: wait for the answer to go out, then go back to
     * reception.
     */
    void replyState(rtxStatus_t *const status);

    bool enabled = false;       ///< Baseband brought up.
    bool startRx = false;       ///< Reception has still to be armed.
    bool startTx = false;       ///< A transmission has still to be keyed.
    bool txRefused = false;     ///< A key-up was refused, the PTT still held.
    bool waking = false;        ///< Waking the repeater up before keying up.
    bool wakeupSending = false; ///< The wake-up is being sent.
    uint8_t wakeupCount = 0;    ///< Wake-ups sent for this key-up.
    long long wakeupTick = 0;   ///< When the last wake-up was sent.
    bool permitPending = false; ///< The permit tone plays, key-up owed.
    bool rejectTone = false;    ///< The talk reject tone plays.
    uint8_t talkerSeen = 0;     ///< Talker changes put in the status.
    bool talkerStale = false;   ///< The status lost the talker alias.
    bool replying = false;      ///< A Feature Not Supported answer goes out.
    long long fnsAsked = -1;    ///< Request the access below is for.
    struct dmrPoliteAccess fnsAccess = {}; ///< Access for the answer.
};

#endif /* OPMODE_DMR_H */

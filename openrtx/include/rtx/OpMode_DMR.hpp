/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPMODE_DMR_H
#define OPMODE_DMR_H

#include "protocols/DMR/ChannelAccess.h"
#include "protocols/DMR/CsbkService.h"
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
 *
 * The signalling services of CsbkService.h are answered on their own: a
 * radio check of this radio, a call alert to it, which also goes in the rtx
 * status, as does an emergency alarm it hears. Sending one is asked for with
 * requestService(), and how it went is in the rtx status too.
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

    /**
     * Ask for a signalling service to be sent: a radio check of a radio, a
     * call alert to it, or an emergency alarm to the channel's talkgroup, or
     * its contact for private calls. It goes once the channel is free, and
     * never where transmitting is not allowed nor over a call; how it went is
     * the rtx status's dmrSvcTxResult. This function can be called from any
     * thread.
     *
     * @param service: the service.
     * @param dstId: the radio, for a radio check or a call alert.
     * @return 0 on success, -EINVAL for no such service or radio, -EBUSY
     * while the last one asked for runs, -ENODEV if the DMR mode is not
     * running.
     */
    static int requestService(const enum dmrService service,
                              const uint32_t dstId);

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

    /**
     * Put a CSBK on the air, an answer or a request, the radio transmitting
     * until it is out.
     *
     * @param status: rtx status.
     * @param block: the CSBK, DMR_CSBK_LENGTH octets.
     */
    void sendCsbk(rtxStatus_t *const status, const uint8_t *block);

    /**
     * Start the signalling service asked for with requestService(), if one
     * was.
     *
     * @param status: rtx status the radio's ID and talkgroup come from.
     */
    void startService(const rtxStatus_t *const status);

    /**
     * Send the try of the signalling service request that is due, if one is,
     * once the channel is free, with the polite channel access of ETSI TS
     * 102 361-1 clause 5.2.2.3. A repeater not heard is woken up first, as
     * for a call. The request ends where transmitting is not allowed, on a
     * channel that stays busy, and through a repeater that does not wake up.
     *
     * @param status: rtx status.
     * @param callActive: a call is being received.
     * @return true if the try is being sent, the radio transmitting.
     */
    bool sendService(rtxStatus_t *const status, const bool callActive);

    /**
     * Put the try of the signalling service request that is due on the air.
     *
     * @param status: rtx status.
     */
    void transmitService(rtxStatus_t *const status);

    /**
     * End the signalling service request, a try failing to go out.
     *
     * @param error: why, a negative error code: -EHOSTUNREACH for a repeater
     * that does not wake up.
     * @param reason: why, for the log.
     */
    void failService(const int error, const char *reason);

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
    bool replying = false;      ///< A CSBK answer or request goes out.
    long long fnsAsked = -1;    ///< Request the access below is for.
    struct dmrPoliteAccess fnsAccess = {}; ///< Access for the answer.
    bool serviceSearching = false; ///< Access for a request's try started.
    bool serviceWaking = false;    ///< The repeater is woken up for a try.
    struct dmrPoliteAccess serviceAccess = {}; ///< Access for the try.
};

#endif /* OPMODE_DMR_H */

/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef INTERFACES_DMR_H
#define INTERFACES_DMR_H

#include "protocols/DMR/Burst.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The DMR baseband: what the rtx layer's DMR operating mode drives. Each radio
 * with DMR provides it, receiving and transmitting direct mode voice calls
 * through its baseband chip.
 *
 * Reception ends at the burst: the baseband hands every burst it recognises
 * to the layer above, with what it decoded of it, including those that come
 * before it locks to a transmission. The layer above follows the calls and
 * tells the baseband what each burst means for it. The baseband enforces the
 * colour code it is configured with, so bursts with another colour code are
 * not handed over.
 *
 * Transmission takes its voice frames from the DMR voice pipeline
 * (core/dmr_audio.h) as each burst goes out. Starting and stopping the
 * playback and the microphone is left to the operating mode.
 */

/**
 * What the layer above does with the received bursts. The baseband calls
 * these from its own thread, as it takes each burst in, and acts on the answer
 * straight away: what it does with the slots that follow depends on whether a
 * call is being followed.
 */
struct dmr_rx_ops {
    /**
     * Take a received burst.
     *
     * @param burst: the burst.
     * @return what the baseband is to do: DMR_RX_FOLLOW to get the voice
     * decode ready for a new call, DMR_RX_END to stop following the call,
     * DMR_RX_PLAY to hand the burst's voice payload over through voice().
     */
    enum dmrRxAction (*burst)(const struct dmrBurst *burst);

    /**
     * Take the voice payload of a burst burst() asked to play.
     *
     * @param payload: the burst's DMR_BURST_VOICE_FRAMES voice frames.
     */
    void (*voice)(const uint8_t *payload);

    /**
     * The call being followed ended, and the baseband stopped following it:
     * on its terminator, after burst() answered DMR_RX_END, or for a reason
     * of the baseband's own.
     *
     * @param reason: why it ended.
     */
    void (*ended)(const enum dmrCallEnd reason);

    /**
     * Tell whether the call being followed has had no burst for too long.
     * The baseband then ends it. Also called from the thread calling
     * dmr_task().
     *
     * @param now: current time, ms.
     * @return true if the call is over.
     */
    bool (*expired)(const long long now);
};

/**
 * What the layer above supplies while a call is transmitted. The baseband
 * calls these from its own thread, as it sets each burst up.
 */
struct dmr_tx_ops {
    /**
     * Give the full link control to send in the embedded signalling of the
     * voice superframe about to start. Called before frame A of every
     * superframe, the first included: the link control is the voice call's,
     * or in-band data such as a talker alias or a position taking its turn.
     *
     * @param lc: destination, DMR_BURST_LC_LENGTH octets, to which the
     * baseband adds the error correction.
     */
    void (*superframe)(uint8_t *lc);
};

/**
 * How the channel is reached: directly, both stations on one frequency, or
 * through a repeater, which receives on one frequency and transmits on the
 * other.
 */
enum dmrAccess {
    DMR_ACCESS_DIRECT,  ///< Direct mode.
    DMR_ACCESS_REPEATER ///< Through a repeater.
};

/**
 * What the baseband needs to know about the channel and the radio.
 */
struct dmrConfig {
    enum dmrAccess access; ///< Direct mode or through a repeater.
    uint8_t colorCode;     ///< Color code to accept and to send, 0 to 15.
    uint8_t timeslot;      ///< Timeslot of the channel, 1 or 2.
    uint32_t ownId;        ///< The radio's own DMR ID, sent as the source.
};

/**
 * Bring the baseband up for DMR reception and start handling its interrupts.
 *
 * @param config: channel and radio configuration.
 * @param ops: what to do with the received bursts.
 */
void dmr_init(const struct dmrConfig *config, const struct dmr_rx_ops *ops);

/**
 * Stop the DMR reception.
 */
void dmr_terminate();

/**
 * Apply a new configuration to the running baseband.
 *
 * @param config: channel and radio configuration.
 */
void dmr_configure(const struct dmrConfig *config);

/**
 * Periodic update step while receiving, has to be called from a thread. It
 * keeps the diagnostics going, and wakes the baseband's thread for what it
 * would otherwise only notice on its next event.
 */
void dmr_task();

/**
 * Key a call. The transmission runs until dmr_stopTx is called; this only
 * sets it up.
 *
 * @param lc: the call's full link control, sent in its headers and its
 * terminator: DMR_BURST_LC_LENGTH octets, to which the baseband adds the error
 * correction.
 * @param ops: what supplies the link control of each superframe.
 */
void dmr_startTx(const uint8_t *lc, const struct dmr_tx_ops *ops);

/**
 * Ask the current transmission to end. The terminator is sent at the next
 * superframe boundary, after which dmr_txActive returns false.
 */
void dmr_stopTx();

/**
 * Periodic transmit-side housekeeping, called from a thread while a
 * transmission is in progress, in place of dmr_task(). It keeps the interrupt
 * watchdog fed, which dmr_task() normally does.
 */
void dmr_txTask();

/**
 * What a transmission needs before it can start.
 */
enum dmrTxReadiness {
    DMR_TX_READY,  ///< Nothing: dmr_startTx keys up straight away.
    DMR_TX_WAKEUP, ///< The repeater's timing: wake it up with dmr_startWakeup.
    DMR_TX_UNABLE  ///< The baseband cannot transmit on this channel.
};

/**
 * Tell what a transmission needs before it can start on the configured
 * channel. Direct mode transmits at any time; through a repeater, the bursts
 * have to follow the repeater's timing, which the baseband only has while it
 * hears the repeater.
 *
 * @return what the transmission needs.
 */
enum dmrTxReadiness dmr_txReadiness();

/**
 * Send a repeater the burst that wakes it up, on a repeater channel the
 * baseband is not aligned to, and go back to searching for its downlink. The
 * radio has to be transmitting on the repeater's input meanwhile. Once the
 * repeater answers, dmr_txReadiness returns DMR_TX_READY. Ignored on any other
 * channel.
 *
 * dmr_txActive returns true until the burst has been sent.
 *
 * @param csbk: the wake-up control block, as dmr_buildWakeupCsbk() builds
 * it, DMR_CSBK_LENGTH octets.
 */
void dmr_startWakeup(const uint8_t *csbk);

/**
 * Send a single control signalling block, CSBK, then go back to reception. In
 * direct mode it goes out in the next slot of the baseband's own slot timing,
 * as a key-up does; through a repeater, in the next slot of the channel's
 * timeslot on the timing of the downlink, which the receiver has to be
 * aligned to: dmr_txReadiness() returns DMR_TX_READY. Without it nothing is
 * sent. A call being followed is dropped. The radio has to be transmitting
 * meanwhile.
 *
 * dmr_txActive returns true until the burst has been sent.
 *
 * @param csbk: the control block, DMR_CSBK_LENGTH octets, to which the
 * baseband adds the CRC.
 */
void dmr_sendCsbk(const uint8_t *csbk);

/**
 * Send a run of data and control bursts, such as the Pre_CSBK preambles, the
 * header and the blocks of a data packet, then go back to reception. The
 * bursts go out one in each of the radio's slots: in direct mode on the
 * baseband's own slot timing, every other slot, as a key-up does; through a
 * repeater on the channel's timeslot of the downlink's timing, which the
 * receiver has to be aligned to: dmr_txReadiness() returns DMR_TX_READY.
 * A call being followed is dropped. The radio has to be transmitting
 * meanwhile.
 *
 * The content of a burst is 12 octets for a CSBK, whose last 2 the baseband
 * fills with the CRC, a data header, whose CRC it fills too, and a rate 1/2
 * block; 18 for a rate 3/4 block. The message CRC of the last block is the
 * caller's.
 *
 * dmr_txActive returns true until the last burst has been sent. The bursts
 * are read as they go out, so they must stay unchanged until then.
 *
 * @param bursts: the bursts, in order.
 * @param count: number of bursts, at least one.
 * @return 0 when the bursts are being sent, -EAGAIN without the timing a
 * repeater needs, -EINVAL for no bursts, -ENOTSUP for a data type the
 * baseband does not send.
 */
int dmr_sendData(const struct dmrDataBurst *bursts, const size_t count);

/**
 * Check whether a transmission is still in progress.
 *
 * @return true until the terminator has been sent and the chip handed back to
 * reception.
 */
bool dmr_txActive();

#ifdef __cplusplus
}
#endif

#endif /* INTERFACES_DMR_H */

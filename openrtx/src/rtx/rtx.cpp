/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "interfaces/radio.h"
#include "hwconfig.h"
#include <string.h>
#include "rtx/rtx.h"
#include "rtx/OpMode_FM.hpp"
#include "rtx/OpMode_M17.hpp"
#include "rtx/TxTimeout.hpp"
#ifdef CONFIG_DMR
#include "rtx/OpMode_DMR.hpp"
#endif
#ifdef CONFIG_P25
#include "rtx/OpMode_P25.hpp"
#endif
#ifdef CONFIG_DSTAR
#include "rtx/OpMode_DSTAR.hpp"
#endif
#ifdef CONFIG_APRS
#include "rtx/OpMode_APRS.hpp"
#endif
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include <atomic>

static pthread_mutex_t *cfgMutex; // Mutex for incoming config messages
static const rtxStatus_t *newCnf; // Pointer for incoming config messages
static rtxStatus_t rtxStatus;     // RTX driver status
static rssi_t rssi;               // Current RSSI in dBm
static bool reinitFilter;         // Flag for RSSI filter re-initialisation

static OpMode noMode;             // Empty opMode handler for opmode::NONE
static OpMode_FM fmMode;          // FM mode handler
#ifdef CONFIG_M17
static OpMode_M17 m17Mode;        // M17 mode handler
#endif
#ifdef CONFIG_DMR
static OpMode_DMR dmrMode; // DMR mode handler
#endif
#ifdef CONFIG_P25
static OpMode_P25 p25Mode; // P25 mode handler
#endif
#ifdef CONFIG_DSTAR
static OpMode_DSTAR dstarMode; // D-STAR mode handler
#endif
#ifdef CONFIG_APRS
static OpMode_APRS aprsMode; // APRS mode handler
#endif

/* Currently active opMode handler, valid before rtx_init(): the UI thread
 * may read the squelch before the rtx thread has started. */
static OpMode *currMode = &noMode;

static std::atomic<bool> pttHeld(false);      // PTT held by a remote controller
static std::atomic<uint32_t> pttHeldUntil(0); // End of the hold, from getTick()

static TxTimeout txTimeout;                   // Transmit timeout of every mode

// Milliseconds in a second, the unit of the transmit timeout
static constexpr uint32_t MS_PER_S = 1000;
static std::atomic<bool> txTimedOut(false); // The timeout withdrew the PTT
static std::atomic<bool> monitor(false);    // Monitor squelch asked for

static bool pttHoldRunning();

void rtx_init(pthread_mutex_t *m)
{
    // Initialise mutex for configuration access
    cfgMutex = m;
    newCnf = NULL;

    /*
     * Default initialisation for rtx status
     */
    rtxStatus.opMode = OPMODE_NONE;
    rtxStatus.bandwidth = BW_25;
    rtxStatus.txDisable = 0;
    rtxStatus.opStatus = OFF;
    rtxStatus.rxFrequency = 430000000;
    rtxStatus.txFrequency = 430000000;
    rtxStatus.txPower = 0.0f;
    rtxStatus.sqlLevel = 1;
    rtxStatus.txTimeout = 0;
    rtxStatus.rxToneEn = 0;
    rtxStatus.rxTone = 0;
    rtxStatus.txToneEn = 0;
    rtxStatus.txTone = 0;
    rtxStatus.invertRxPhase = false;
    rtxStatus.lsfOk = false;
    rtxStatus.M17_src[0] = '\0';
    rtxStatus.M17_dst[0] = '\0';
    rtxStatus.M17_link[0] = '\0';
    rtxStatus.M17_refl[0] = '\0';
    rtxStatus.M17_meta_text[0] = '\0';
    currMode = &noMode;

    /*
     * Initialise low-level platform-specific driver
     */
    radio_init(&rtxStatus);
    radio_updateConfiguration();

    /*
     * Initial value for RSSI filter
     */
    rssi = radio_getRssi();
    reinitFilter = false;
}

void rtx_terminate()
{
    rtxStatus.opStatus = OFF;
    rtxStatus.opMode = OPMODE_NONE;
    currMode->disable();
    radio_terminate();
}

void rtx_configure(const rtxStatus_t *cfg)
{
    /*
     * NOTE: an incoming configuration may overwrite a preceding one not yet
     * read by the radio task. This mechanism ensures that the radio driver
     * always gets the most recent configuration.
     */

    pthread_mutex_lock(cfgMutex);
    newCnf = cfg;
    pthread_mutex_unlock(cfgMutex);
}

const rtxStatus_t *rtx_getStatus()
{
    return &rtxStatus;
}

/**
 * Run the transmit timeout: when a transmission runs into it, the PTT is
 * withdrawn, a remote controller's hold ended, until the PTT is released.
 */
static void updateTxTimeout()
{
    bool ptt = pttHoldRunning() || platform_getPttStatus();
    bool transmitting = (rtxStatus.opStatus == TX);
    uint32_t limit = rtxStatus.txTimeout * MS_PER_S;

    if (txTimeout.update(getTick(), ptt, transmitting, limit))
        pttHeld = false;

    txTimedOut = txTimeout.expired();
}

void rtx_task()
{
    // Check if there is a pending new configuration and, in case, read it.
    bool reconfigure = false;
    if (pthread_mutex_trylock(cfgMutex) == 0) {
        if (newCnf != NULL) {
            // Copy new configuration and override opStatus flags, the
            // directed call heard (the UI tells a new call by its sequence),
            // the receive path, which the opMode sets, and the counters of
            // the M17 call under way, the rtx's own
            uint8_t tmp = rtxStatus.opStatus;
            const struct callRx heard = rtxStatus.callRx;
            struct rxPath path = rtxStatus.rxPath;
            m17RxStats_t m17Rx = rtxStatus.M17_rx;
            memcpy(&rtxStatus, newCnf, sizeof(rtxStatus_t));
            rtxStatus.opStatus = tmp;
            rtxStatus.callRx = heard;
            rtxStatus.rxPath = path;
            rtxStatus.M17_rx = m17Rx;

            reconfigure = true;
            newCnf = NULL;
        }

        pthread_mutex_unlock(cfgMutex);
    }

    if (reconfigure) {
        // Hard lockout implies PTT gate: enforce consistency in the RTX thread.
        if (rtxStatus.txDisable)
            rtxStatus.pttDisable = 1;

        // Force TX and RX tone squelch to off for OpModes different from FM.
        if (rtxStatus.opMode != OPMODE_FM) {
            rtxStatus.txToneEn = 0;
            rtxStatus.rxToneEn = 0;
        }

        /*
         * Handle change of opMode:
         * - deactivate current opMode and switch operating status to "OFF";
         * - update pointer to current mode handler to the OpMode object for the
         *   selected mode;
         * - enable the new mode handler
         */
        if (currMode->getID() != rtxStatus.opMode) {
            OpMode *newMode;

            switch (rtxStatus.opMode) {
                case OPMODE_NONE:
                    newMode = &noMode;
                    break;
                case OPMODE_FM:
                    newMode = &fmMode;
                    break;
#ifdef CONFIG_M17
                case OPMODE_M17:
                    newMode = &m17Mode;
                    break;
#endif
#ifdef CONFIG_DMR
                case OPMODE_DMR:
                    newMode = &dmrMode;
                    break;
#endif
#ifdef CONFIG_P25
                case OPMODE_P25:
                    newMode = &p25Mode;
                    break;
#endif
#ifdef CONFIG_DSTAR
                case OPMODE_DSTAR:
                    newMode = &dstarMode;
                    break;
#endif
#ifdef CONFIG_APRS
                case OPMODE_APRS:
                    newMode = &aprsMode;
                    break;
#endif
                default:
                    newMode = &noMode;
            }

            // Forward opMode change also to radio driver. The radio refuses
            // a mode whose receive path it cannot set up: run no mode rather
            // than one that cannot receive.
            rtxStatus.rxPath = newMode->rxPath();
            if (radio_setOpmode(newMode->getID()) < 0) {
                newMode = &noMode;
                rtxStatus.rxPath = newMode->rxPath();
                radio_setOpmode(OPMODE_NONE);
            }

            currMode->disable();
            rtxStatus.opStatus = OFF;
            rtxStatus.callRx.active = 0;
            currMode = newMode;
            currMode->enable();
        }

        // Tell radio driver that there was a change in its configuration.
        radio_updateConfiguration();
    }

    /*
     * RSSI update block, run only when radio is in RX mode.
     *
     * RSSI value is passed through a filter with a time constant of 60ms
     * (cut-off frequency of 15Hz) at an update rate of 33.3Hz.
     *
     * The low pass filter skips an update step if a new configuration has
     * just been applied. This is a workaround for the AT1846S returning a
     * full-scale RSSI value immediately after one of its parameters changed,
     * thus causing the squelch to open briefly.
     *
     * Also, the RSSI filter is re-initialised every time radio stage is
     * switched back from TX/OFF to RX. This provides a workaround for some
     * radios reporting a full-scale RSSI value when transmitting.
     */
    if (rtxStatus.opStatus == RX) {
        if (!reconfigure) {
            if (!reinitFilter) {
                /*
                 * Filter RSSI value using 15.16 fixed point math. Equivalent
                 * floating point code is: rssi = 0.74*radio_getRssi() + 0.26*rssi
                 */
                int32_t filt_rssi = (radio_getRssi() * 0xBD70)
                                  + (rssi * 0x428F);
                rssi = (filt_rssi + 32768) >> 16; // Round to nearest
            } else {
                rssi = radio_getRssi();
                reinitFilter = false;
            }
        }
    } else {
        // Reinit required if current operating status is TX or OFF
        reinitFilter = true;
    }

    updateTxTimeout();

    /*
     * Forward the periodic update step to the currently active opMode handler.
     * Call is placed after RSSI update to allow handler's code have a fresh
     * version of the RSSI level.
     */
    currMode->update(&rtxStatus, reconfigure);
}

rssi_t rtx_getRssi()
{
    return rssi;
}

bool rtx_rxSquelchOpen()
{
    return currMode->rxSquelchOpen();
}

uint32_t rtx_modes()
{
    uint32_t modes = 1u << OPMODE_FM;
#ifdef CONFIG_M17
    modes |= 1u << OPMODE_M17;
#endif
#ifdef CONFIG_DMR
    modes |= 1u << OPMODE_DMR;
#endif
#ifdef CONFIG_P25
    modes |= 1u << OPMODE_P25;
#endif
#ifdef CONFIG_DSTAR
    modes |= 1u << OPMODE_DSTAR;
#endif
#ifdef CONFIG_APRS
    modes |= 1u << OPMODE_APRS;
#endif
    return modes;
}

/**
 * Check whether a remote controller holds the PTT, ending a hold whose time
 * limit has passed.
 *
 * @return true while the hold runs.
 */
static bool pttHoldRunning()
{
    if (pttHeld == false)
        return false;

    // Wrap-safe: the end of the hold is close ahead of now
    uint32_t now = static_cast<uint32_t>(getTick());
    int32_t left = static_cast<int32_t>(pttHeldUntil - now);
    if (left > 0)
        return true;

    pttHeld = false;
    return false;
}

bool rtx_pttActive()
{
    if (txTimedOut)
        return false;

    if (pttHoldRunning())
        return true;

    return platform_getPttStatus();
}

bool rtx_txTimedOut()
{
    return txTimedOut;
}

uint32_t rtx_txTimeLeft()
{
    return txTimeout.remaining(getTick(), rtxStatus.txTimeout * MS_PER_S);
}

int rtx_holdPtt(const long long until)
{
    // The PTT gate: RX-only channels and the UI's menus
    if (rtxStatus.pttDisable != 0)
        return -EPERM;

    // The time limit counts from the first hold
    if (pttHoldRunning() == false) {
        pttHeldUntil = static_cast<uint32_t>(until);
        pttHeld = true;
    }

    return 0;
}

void rtx_releasePtt()
{
    pttHeld = false;
}

void rtx_setMonitor(const bool on)
{
    monitor = on;
}

bool rtx_monitorActive()
{
    return monitor;
}

void rtx_voiceDiag(struct rtxVoiceDiag *diag)
{
    memset(diag, 0, sizeof(*diag));
#if defined(CONFIG_DSTAR) && defined(CONFIG_DSTAR_VOICE)
    OpMode_DSTAR::VoiceStats v;
    dstarMode.getVoiceStats(v);
    diag->frames = v.frames;
    diag->refused = v.refused;
    memcpy(diag->corrected, v.corrected, sizeof(diag->corrected));
    memcpy(diag->gated, v.gated, sizeof(diag->gated));
#endif
#ifdef CONFIG_P25
    OpMode_P25::RxAudioStats p;
    p25Mode.getRxAudioStats(p);
    diag->p25Locks = p.locks;
    diag->p25Unlocks = p.unlocks;
    diag->p25Stops[0] = p.stopLock;
    diag->p25Stops[1] = p.stopUnlock;
    diag->p25Stops[2] = p.stopNotUs;
    diag->p25Stops[3] = p.stopNotClr;
    diag->p25Stops[4] = p.stopEnd;
    diag->p25Played = p.lduPlayed;
    diag->p25Erased = p.lduErased;
#endif
}

#ifdef CONFIG_DUAL_RX
// The rtx drives one receiver; the other one's own driver reports it
rssi_t rtx_getRssiAlt()
{
    return -127;
}

bool rtx_rxSquelchOpenAlt()
{
    return false;
}
#endif

int rtx_addPacketRx(struct pktDesc *packet)
{
    int ret;

    if (packet->status != PKT_STATUS_IDLE)
        return -EPERM;

    if ((packet->buffer == NULL) || (packet->size == 0))
        return -EINVAL;

    packet->status = PKT_STATUS_SUBMITTED;
    packet->res = 0;
    ret = currMode->addPacketRx(packet);
    if (ret)
        packet->status = PKT_STATUS_IDLE;

    return ret;
}

int rtx_addPacketTx(struct pktDesc *packet)
{
    int ret;

    if (packet->status != PKT_STATUS_IDLE)
        return -EPERM;

    if ((packet->buffer == NULL) || (packet->size == 0))
        return -EINVAL;

    packet->status = PKT_STATUS_SUBMITTED;
    packet->res = 0;
    ret = currMode->addPacketTx(packet);
    if (ret)
        packet->status = PKT_STATUS_IDLE;

    return ret;
}

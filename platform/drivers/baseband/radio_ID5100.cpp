/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * OpenRTX radio interface for the ID-5100 main unit: the rtx stage drives
 * the selected tuner's receiver. It transmits FM only. Nothing reaches the SUB CPU until the first
 * configuration from the head (op mode other than NONE).
 */
#include <cerrno>
#include "interfaces/radio.h"
#include "Id5100Radio.hpp"
#include "ctcss_ID5100.h"
#include "radio_ID5100.h"
#include "dsp_host.h"
#include "Id5100Fsk.hpp"
#include "store.h"

using namespace id5100;

static const rtxStatus_t *config;
static enum opstatus status = OFF;
static uint16_t keptDvScale; ///< M17's DV scale while a digital mode keys
static bool afOn;            ///< The rtx opened the receiver's audio
static struct radioId5100DvKeyUp lastKeyUp; ///< radioId5100_lastDvKeyUp()

/** Keep a digital key-up's level, and the deviation it gives, for txd. */
static void noteKeyUp(uint32_t hz, uint32_t wantHz, uint16_t level)
{
    lastKeyUp.hz = hz;
    lastKeyUp.wantHz = static_cast<uint16_t>(wantHz);
    lastKeyUp.level = level;
    lastKeyUp.devHz = static_cast<uint16_t>(radioId5100_dvDeviation(hz, level));
    lastKeyUp.opMode = config->opMode;
}

/** The receiver the rtx drives: the selected tuner's. */
static Receiver &rxA()
{
    Radio &radio = Radio::instance();
    return radio.receiver(radio.activeBand());
}

void radioId5100_select(uint8_t band)
{
    Radio &radio = Radio::instance();
    const Band b = (band != 0) ? Band::B : Band::A;

    // M17 runs on the DSP's demodulator for this receiver's band
    dspHost_setRxBand(band != 0);
    if (b == radio.activeBand())
        return;

    // The rtx squelches on RSSI and gates the audio itself: the receiver it
    // takes over follows suit, with the audio as the rtx left it
    radio.setActiveBand(b);
    rxA().useHardwareSquelch(false);
    rxA().setAudio(afOn);
}

void radio_init(const rtxStatus_t *rtxState)
{
    config = rtxState;
    Radio::instance().init();

    // OpenRTX runs its own (RSSI) squelch on band A and gates the audio
    // through radio_enableAfOutput(), as on every other target.
    rxA().useHardwareSquelch(false);
}

void radio_terminate()
{
    radio_disableRtx();
    rxA().disable();
}

int radio_setOpmode(const enum opmode mode)
{
    (void)mode;

    return 0;
}

bool radio_checkRxDigitalSquelch()
{
    return ctcss_rxTone(config->rxTone);
}

void radio_enableAfOutput()
{
    afOn = true;
    rxA().setAudio(true);
}

void radio_disableAfOutput()
{
    afOn = false;
    rxA().setAudio(false);
}

void radio_enableRx()
{
    status = RX;
}

void radio_enableTx()
{
    // A packet mode has no PTT behind it: only the hard lockout holds it
    const bool packet = (config->opMode == OPMODE_APRS);
    if (config->txDisable || (config->pttDisable && !packet))
        return;

    // FM keys the mic through the FM processing. M17 keys the DV path: the
    // DSP's TX DAC through MAIN_DASEL (SUB reg 0x18 bit 1), the DV deviation
    // from the cal block, Low power (Radio::transmit()), in builds made for
    // it only; no other mode keys.
    bool dv = false;
#ifdef CONFIG_ID5100_M17_TX
    dv = (config->opMode == OPMODE_M17);
#endif
#ifdef CONFIG_ID5100_DIGITAL_TX
    // DMR, P25 and D-STAR key the same DV path, inside the amateur bands
    // only (Id5100Fsk's table): a 12.5 kHz channel, all of it in a band
    if ((config->opMode == OPMODE_DMR) || (config->opMode == OPMODE_P25)
        || (config->opMode == OPMODE_DSTAR)) {
        static constexpr uint32_t DV_HALF_CHANNEL_HZ = 6250;
        const uint32_t f = config->txFrequency;
        if (!fskBandAllowed(f - DV_HALF_CHANNEL_HZ, f + DV_HALF_CHANNEL_HZ))
            return;
        dv = true;

        // Reg 6 at its clamp, whatever the unit's DV calibration, and the
        // DSP's TX level of the mode for its deviation, as M17's from the
        // DV deviation calibration; M17's scale comes back at the unkey
        Radio &radio = Radio::instance();
        keptDvScale = radio.dvScale();
        radio.setDvScale(DV_SCALE_FULL_Q8);

        // Outer deviations: DMR +-1944 Hz (ETSI TS 102 361-1 10.2.1), P25
        // +-1800 Hz (TIA-102.BAAA 9.1), D-STAR's GMSK +-1200 Hz (index 0.5
        // at 4800 bit/s)
        uint32_t outer = 1200;
        uint16_t max = RADIO_ID5100_LEVEL_MAX_DSTAR;
        if (config->opMode == OPMODE_DMR) {
            outer = 1944;
            max = RADIO_ID5100_LEVEL_MAX_DMR;
        } else if (config->opMode == OPMODE_P25) {
            outer = 1800;
            max = RADIO_ID5100_LEVEL_MAX_P25;
        }
        const uint16_t level = radioId5100_dvLevel(f, outer, max);
        noteKeyUp(f, outer, level);
        dspHost_keyPhyLevel(level);
    }
#endif
    bool data = false;
#ifdef CONFIG_ID5100_APRS_TX
    // APRS: the DSP's AFSK tones on the same DV path, a data carrier (the
    // mic off the modulator, no CTCSS, Low power), inside the amateur bands
    // only, the whole channel in a band; 3 kHz peak for the stronger tone
    if (config->opMode == OPMODE_APRS) {
        const uint32_t half = (config->bandwidth == BW_25) ? 12500 : 6250;
        const uint32_t f = config->txFrequency;
        if (!fskBandAllowed(f - half, f + half))
            return;
        dv = true;
        data = true;

        Radio &radio = Radio::instance();
        keptDvScale = radio.dvScale();
        radio.setDvScale(DV_SCALE_FULL_Q8);
        const uint16_t level = radioId5100_dvLevel(f, RADIO_ID5100_AFSK_DEV_HZ,
                                                   RADIO_ID5100_LEVEL_MAX_AFSK);
        noteKeyUp(f, RADIO_ID5100_AFSK_DEV_HZ, level);
        dspHost_keyAfskLevel(level);
    }
#endif
    if ((config->opMode != OPMODE_FM) && !dv)
        return;

    // M17's deviation: the DSP's level for this band and frequency, before
    // the first symbol
    if (dv && (config->opMode == OPMODE_M17)) {
        const uint16_t level = radioId5100_m17Level(config->txFrequency);
        noteKeyUp(config->txFrequency, RADIO_ID5100_M17_OUTER_HZ, level);
        dspHost_keyM17Level(level);
    }

    const bool keyed =
        data ? Radio::instance().transmitData(config->txFrequency, -1, dv) :
               Radio::instance().transmit(config->txFrequency, dv);
    if (keyed)
        status = TX;
    else if (keptDvScale != 0) {
        Radio::instance().setDvScale(keptDvScale);
        keptDvScale = 0;
    }
}

void radio_disableRtx()
{
    if (status == TX)
        Radio::instance().transmit(0);

    // M17's DV scale again after a digital mode's key-up
    if (keptDvScale != 0) {
        Radio::instance().setDvScale(keptDvScale);
        keptDvScale = 0;
    }

    status = OFF;
}

/**
 * The IF filter the configuration needs: the narrow one (x_WN_SEL = 1) for a
 * narrow channel, as stock's FM-N, and for a mode whose receive path is at
 * most 12.5 kHz wide, as stock's DV (rx610-radio-control.md, "x_WN_SEL: 1 =
 * narrow IF filter (FM-N, DV, AM-N)"; audio-paths.md: DV uses the narrow
 * 2nd IF filters FI102/FI100).
 */
static bool narrowIf()
{
    static constexpr uint16_t NARROW_IF_HZ = 12500;

    if (config->bandwidth == BW_12_5)
        return true;

    return (config->rxPath.ifBandwidth != 0)
        && (config->rxPath.ifBandwidth <= NARROW_IF_HZ);
}

void radio_updateConfiguration()
{
    if (config->opMode == OPMODE_NONE)
        return;

    rxA().setBandwidth(narrowIf());
    rxA().tune(config->rxFrequency);

    /* The tone squelch: the receiver's tone line sampled at 2 kHz and
     * run through the shared Goertzel detector. */
    if (config->rxToneEn != 0)
        ctcss_rxStart();
    else
        ctcss_rxStop();
}

rssi_t radio_getRssi()
{
    return rxA().rssi();
}

enum opstatus radio_getStatus()
{
    return status;
}

namespace
{

/* The bench, 2026-12-18, 446.000 MHz: 1971 Hz outer at level 16384 with
 * reg 6 = 255, linear (2380 Hz at 19800). VHF is not measured yet: the same
 * until a DV deviation calibration says otherwise [I] */
constexpr uint16_t M17_DEV16K_DEFAULT_HZ = 1971;
constexpr uint32_t M17_LEVEL_REF = 16384;
constexpr uint32_t M17_LEVEL_MIN = 2048;
constexpr uint32_t TX_BAND_SPLIT_HZ = 300000000; // stock's TX band b

} // namespace

/**
 * The outer deviation at the reference level with the reg 6 a DV key-up
 * writes at a frequency: deviation follows level and reg 6 linearly (bench,
 * 2026-12-18).
 *
 * @return Hz, 0 without a reg 6 or a calibration.
 */
static uint32_t devAtRef(uint32_t hz)
{
    uint16_t cal[2];
    if (store_dvCalRead(cal) != 0)
        cal[0] = cal[1] = M17_DEV16K_DEFAULT_HZ;
    const uint16_t dev16k = cal[(hz >= TX_BAND_SPLIT_HZ) ? 1 : 0];

    uint8_t reg6, reg7;
    Radio::instance().dvRegs(hz, reg6, reg7);
    return (static_cast<uint32_t>(dev16k) * reg6) / 255;
}

uint16_t radioId5100_dvLevel(uint32_t hz, uint32_t outerHz, uint16_t maxLevel)
{
    const uint32_t dev = devAtRef(hz);
    if (dev == 0)
        return M17_LEVEL_REF;

    uint32_t level = (M17_LEVEL_REF * outerHz) / dev;
    if (level > maxLevel)
        level = maxLevel;
    if (level < M17_LEVEL_MIN)
        level = M17_LEVEL_MIN;

    return static_cast<uint16_t>(level);
}

uint32_t radioId5100_dvDeviation(uint32_t hz, uint16_t level)
{
    return (devAtRef(hz) * level) / M17_LEVEL_REF;
}

uint16_t radioId5100_m17Level(uint32_t hz)
{
    return radioId5100_dvLevel(hz, RADIO_ID5100_M17_OUTER_HZ,
                               RADIO_ID5100_LEVEL_MAX_M17);
}

void radioId5100_lastDvKeyUp(struct radioId5100DvKeyUp *out)
{
    *out = lastKeyUp;
}

int radioId5100_m17DevCal(uint16_t measuredHz, uint16_t level, uint16_t *stored)
{
    const Radio::TxAttempt &a = Radio::instance().lastTx();
    if ((a.hz == 0) || (a.reg6 == 0) || (level == 0))
        return -EINVAL;

    uint16_t cal[2];
    if (store_dvCalRead(cal) != 0)
        cal[0] = cal[1] = M17_DEV16K_DEFAULT_HZ;

    const uint32_t v = (static_cast<uint32_t>(measuredHz) * M17_LEVEL_REF * 255)
                     / (static_cast<uint32_t>(level) * a.reg6);
    const unsigned b = (a.hz >= TX_BAND_SPLIT_HZ) ? 1 : 0;
    cal[b] = static_cast<uint16_t>((v > 65535) ? 65535 : v);
    *stored = cal[b];
    return store_dvCalWrite(cal);
}

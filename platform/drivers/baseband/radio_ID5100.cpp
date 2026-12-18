/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * OpenRTX radio interface for the ID-5100 main unit: the rtx stage drives
 * the selected tuner's receiver. It transmits FM only. Nothing reaches the SUB CPU until the first
 * configuration from the head (op mode other than NONE).
 */
#include "interfaces/radio.h"
#include "Id5100Radio.hpp"
#include "ctcss_ID5100.h"
#include "radio_ID5100.h"
#include "dsp_host.h"
#include "Id5100Fsk.hpp"

using namespace id5100;

static const rtxStatus_t *config;
static enum opstatus status = OFF;
static uint16_t keptDvScale; ///< M17's DV scale while a digital mode keys
static bool afOn;            ///< The rtx opened the receiver's audio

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
    if (config->txDisable || config->pttDisable)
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

        // Reg 6 at its clamp: the DSP's TX level of each mode sets its
        // deviation (dsp_host.c); M17's trim comes back at the unkey
        Radio &radio = Radio::instance();
        keptDvScale = radio.dvScale();
        radio.setDvScale(DV_SCALE_FULL_Q8);
    }
#endif
    if ((config->opMode != OPMODE_FM) && !dv)
        return;

    if (Radio::instance().transmit(config->txFrequency, dv))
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

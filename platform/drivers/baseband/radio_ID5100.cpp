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
#include "store.h"

using namespace id5100;

static const rtxStatus_t *config;
static enum opstatus status = OFF;
static bool afOn; ///< The rtx opened the receiver's audio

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

void radio_setOpmode(const enum opmode mode)
{
    (void)mode;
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
    if ((config->opMode != OPMODE_FM) && !dv)
        return;

    // M17's deviation: the DSP's level for this band and frequency, before
    // the first symbol
    if (dv)
        dspHost_keyM17Level(radioId5100_m17Level(config->txFrequency));

    if (Radio::instance().transmit(config->txFrequency, dv))
        status = TX;
}

void radio_disableRtx()
{
    if (status == TX)
        Radio::instance().transmit(0);

    status = OFF;
}

void radio_updateConfiguration()
{
    if (config->opMode == OPMODE_NONE)
        return;

    rxA().setBandwidth(config->bandwidth == BW_12_5);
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
constexpr uint32_t M17_LEVEL_MAX = 21000;
constexpr uint32_t M17_LEVEL_MIN = 2048;
constexpr uint32_t TX_BAND_SPLIT_HZ = 300000000; // stock's TX band b

} // namespace

uint16_t radioId5100_m17Level(uint32_t hz)
{
    uint16_t cal[2];
    if (store_dvCalRead(cal) != 0)
        cal[0] = cal[1] = M17_DEV16K_DEFAULT_HZ;
    const uint16_t dev16k = cal[(hz >= TX_BAND_SPLIT_HZ) ? 1 : 0];

    uint8_t reg6, reg7;
    Radio::instance().dvRegs(hz, reg6, reg7);
    if ((reg6 == 0) || (dev16k == 0))
        return M17_LEVEL_REF;

    // The outer deviation at the reference level with this reg 6, then the
    // level that makes it M17's: deviation follows level and reg 6
    // linearly (bench, 2026-12-18)
    const uint32_t dev = (static_cast<uint32_t>(dev16k) * reg6) / 255;
    uint32_t level = (M17_LEVEL_REF * RADIO_ID5100_M17_OUTER_HZ) / dev;
    if (level > M17_LEVEL_MAX)
        level = M17_LEVEL_MAX;
    if (level < M17_LEVEL_MIN)
        level = M17_LEVEL_MIN;

    return static_cast<uint16_t>(level);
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

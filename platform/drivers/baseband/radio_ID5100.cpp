/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * OpenRTX radio interface for the ID-5100 main unit: the rtx stage drives
 * receiver A only, FM only. Nothing reaches the SUB CPU until the first
 * configuration from the head (op mode other than NONE).
 */
#include "interfaces/radio.h"
#include "Id5100Radio.hpp"
#include "ctcss_ID5100.h"

using namespace id5100;

static const rtxStatus_t *config;
static enum opstatus status = OFF;

static Receiver &rxA()
{
    return Radio::instance().receiver(Band::A);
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
    rxA().setAudio(true);
}

void radio_disableAfOutput()
{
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

    if (Radio::instance().transmit(config->txFrequency))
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

/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The main unit in core/peer's radio role: it masters the state and serves
 * the head the readings, the mic's keys and the storage.
 */
#include <cerrno>
#include <cstring>
#include "peer_main.h"
#include "chardev_rx610.h"
#include "console.h"
#include "hwconfig.h"
#include "id5100_ports.h"
#include "mic_keys.h"
#include "store.h"
#include "core/peer.h"
#include "core/state.h"
#include "interfaces/keyboard.h"
#include "interfaces/platform.h"
#include "rtx/rtx.h"
#include "Id5100Radio.hpp"
#include "Id5100Sub.hpp"
extern "C" {
#include "peripherals/rtc.h"
}

using namespace id5100;

static constexpr uint32_t LINK_RATE = 3840;  // 38400 baud, 8N1
static constexpr long long READINGS_MS = 50; // values go at most every 100 ms
static constexpr long long TIME_MS = 1000;

static const struct chardevRx610Cfg headCfg = { LINK_SCI, SCI_BRR_38400,
                                                SCI_SEMR_38400 };

static const struct chardev headDev = { &headCfg, nullptr, &chardevRx610_api };

/// The head, the front UI, with the first settings area
static const struct peerLink links[] = {
    { &headDev, LINK_RATE, PEER_LINK_FRONT, 0 },
};

static pthread_mutex_t *rtxMutex;
static rtxStatus_t cfg;
static long long timeAt;

/**
 * The HM-207's keys as OpenRTX keys: UP and DOWN step the VFO like the stock
 * mic's, ENT and CLR are ENTER and ESC, the rest the function keys.
 */
static uint32_t micKeys()
{
    static const uint32_t map[MIC_KEY_N] = {
        KEY_UP, KEY_DOWN, KEY_F3,  KEY_F4,    KEY_F5,
        KEY_F1, KEY_F2,   KEY_ESC, KEY_ENTER,
    };

    uint32_t keys = 0;
    for (unsigned k = 0; k < MIC_KEY_N; k++) {
        if (micKeys_held(k))
            keys |= map[k];
    }

    return keys;
}

/**
 * Every tick of the peer thread: publish the radio's readings, the time and
 * the mic's keys.
 */
static void poll(long long now)
{
    static long long readingsAt;

    peer_setKeys(0, micKeys());

    if ((now - readingsAt) >= READINGS_MS) {
        const rtxStatus_t *st = rtx_getStatus();

        peer_setValue(PEER_RSSI, static_cast<int32_t>(rtx_getRssi()));
        peer_setValue(PEER_OP_STATUS, st->opStatus);
        peer_setValue(PEER_SQUELCH, rtx_rxSquelchOpen());
        peer_setValue(PEER_LSF_OK, st->lsfOk);
        peer_setValue(PEER_VBAT, state.v_bat);
        peer_setValue(PEER_MIC_LEVEL, platform_getMicLevel());
        peer_setValue(PEER_PTT, platform_getPttStatus());
        peer_setValue(PEER_VOLUME, state.volume);
        readingsAt = now;
    }

    if ((now - timeAt) >= TIME_MS) {
        datetime_t t = rtc_getTime();
        peer_setTime(&t);
        timeAt = now;
    }
}

/** A head control: its four pots, a volume and a squelch per receiver. */
static void onValue(enum peerValue value, int32_t v)
{
    const uint8_t knob = static_cast<uint8_t>(v);
    Radio &radio = Radio::instance();

    switch (value) {
        case PEER_KNOB_VOL:
            radio.receiver(Band::A).setVolume(knob);
            break;
        case PEER_KNOB_VOL_B:
            radio.receiver(Band::B).setVolume(knob);
            break;
        case PEER_KNOB_SQL:
            radio.receiver(Band::A).setSquelchLevel(knob);
            break;
        case PEER_KNOB_SQL_B:
            radio.receiver(Band::B).setSquelchLevel(knob);
            break;
        default:
            break;
    }
}

/** The head set the clock, from its GPS. */
static void onSetTime(const datetime_t *t)
{
    rtc_setTime(*t);
}

/** Settings > Restart into Loader on the head. */
static void onFrame(uint8_t port, const uint8_t *payload, size_t len)
{
    (void)payload;
    (void)len;

    if (port == ID5100_PORT_LOADER)
        enterBootloader();
}

static int areaRead(uint8_t area, uint32_t offset, uint8_t *data, size_t len)
{
    return (area == 0) ? store_uiRead(offset, data, len) : -EINVAL;
}

static int areaWrite(uint8_t area, uint32_t offset, const uint8_t *data,
                     size_t len)
{
    return (area == 0) ? store_uiWrite(offset, data, len) : -EINVAL;
}

static const struct peerStoreOps storeOps = {
    store_cpsRead, store_cpsWrite, areaRead, areaWrite, store_state, store_gen,
};

static const struct peerTarget target = {
    poll, onValue, onSetTime, onFrame, peerMain_configure, &storeOps,
};

void peerMain_configure()
{
    pthread_mutex_lock(rtxMutex);
    state_rtxConfig(&cfg);

#ifdef CONFIG_ID5100_TX
    Radio::instance().setTxPower(cfg.txPower);
    Radio::instance().setTxTone((cfg.txToneEn != 0) ? cfg.txTone : 0);
    bool txOk = txAllowed(cfg.txFrequency);
#else
    bool txOk = false;
#endif
    // TX only where the radio may transmit: the amateur bands, TX builds
    if (!txOk) {
        cfg.txDisable = 1;
        cfg.pttDisable = 1;
    }
    pthread_mutex_unlock(rtxMutex);

    rtx_configure(&cfg);
}

int peerMain_init(pthread_mutex_t *mutex)
{
    rtxMutex = mutex;
    chardev_init(&headDev);

    return peer_init(links, sizeof(links) / sizeof(links[0]), &target);
}

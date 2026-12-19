/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main unit entry: the radio half of OpenRTX, in core/peer's radio
 * role. The rtx stage runs in its own thread; Miosix's main thread masters
 * the state, serves the head over core/peer and runs the [DATA] port. There
 * is no UI here, it lives on the controller head.
 */
#include <cerrno>
#include <pthread.h>
#include "rtx/rtx.h"
#include "core/peer.h"
#include "core/state.h"
#include "interfaces/delays.h"
#include "interfaces/nvmem.h"
#include "interfaces/platform.h"
#include "console.h"
#include "head_relay.h"
#include "sub_relay.h"
#include "peer_main.h"
#include "tuner_store.h"
#include "store.h"
#include "dsp_host.h"
#include "power.h"
#include "fsk.h"
#include "Id5100Bus.hpp"

static constexpr unsigned TICK_MS = 5;

static pthread_mutex_t rtxMutex;

/**
 * EEPROM read for the store.
 *
 * @param addr: EEPROM address.
 * @param buf: destination.
 * @param n: bytes.
 * @return 0 or a negative errno code.
 */
static int eeRead(uint32_t addr, uint8_t *buf, size_t n)
{
    return id5100::eepromRead(addr, buf, n);
}

/**
 * EEPROM write for the store, refused past its area.
 *
 * @param addr: EEPROM address.
 * @param buf: bytes.
 * @param n: length.
 * @return 0 or a negative errno code.
 */
static int eeWrite(uint32_t addr, const uint8_t *buf, size_t n)
{
    if (addr + n > STORE_AREA_END)
        return -EPERM;

    return id5100::eepromWrite(addr, buf, n);
}

static const storeIo storeEeprom = { eeRead, eeWrite };

static void *rtxThread(void *arg)
{
    (void)arg;
    for (;;)
        rtx_task();

    return nullptr;
}

#ifdef ID5100_CONSOLE_DIAG
/** Diagnostic probe: see console_diag.c. Never returns. */
extern "C" void console_diag(void);
#endif

int main()
{
#ifdef ID5100_CONSOLE_DIAG
    console_diag();
#endif
    // The power state at DC connect is in the store
    store_init(&storeEeprom);
    // DMR transmits only once the bench lets it (dmr tx on): off without
    // the store's flag
    uint16_t benchFlags;
    store_flagsRead(&benchFlags);
    dspHost_setDmrTx((benchFlags & STORE_FLAG_DMR_TX) != 0);
    power_init();
    platform_init();
    console_init();

    // The radio's own settings and VFO, from the store's radio area
    nvm_init();
    state_init();
    tunerStore_load();
    state.devStatus = RUNNING;

    pthread_mutex_init(&rtxMutex, nullptr);
    rtx_init(&rtxMutex);
    peerMain_init(&rtxMutex);
    peerMain_configure();
    fsk_init(); // after rtx_init(): the radio driver is up

    pthread_attr_t attr;
    pthread_t t;
    pthread_attr_init(&attr);
    // The radio driver runs in this thread too: more than RTX_THREAD_STKSIZE,
    // and the frame layers of the digital modes more again
#ifdef CONFIG_ID5100_DIGITAL
    pthread_attr_setstacksize(&attr, 6144);
#else
    pthread_attr_setstacksize(&attr, 4096);
#endif
    pthread_create(&t, &attr, rtxThread, nullptr);

    bool poweringOff = false;
    for (;;) {
        peer_task();

        // The relay ends in a reset: save the tuners before it
        if (console_relayAsked()) {
            tunerStore_task(0);
            headRelay_run();
        }
        if (console_subRelayAsked()) {
            tunerStore_task(0);
            subRelay_run();
        }

        console_poll();
        state_task();
        tunerStore_task(getTick());

        // Power key: the head saves its settings, then answers
        if (!poweringOff && power_keyOff()) {
            fsk_stop(FskEnd::POWER); // the engine unkeys on its next tick
            peer_powerOff();
            poweringOff = true;
        } else if (poweringOff && peer_powerOffDone()) {
            tunerStore_task(0);
            state_terminate();
            platform_terminate();
        }

        sleepFor(0, TICK_MS);
    }

    return 0;
}

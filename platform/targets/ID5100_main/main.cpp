/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main unit entry: the radio half of OpenRTX. The rtx stage runs in
 * its own thread; Miosix's main thread serves the head link and the [DATA]
 * port. There is no UI here, it lives on the controller head.
 */
#include <cerrno>
#include <pthread.h>
#include "rtx/rtx.h"
#include "core/threads.h"
#include "interfaces/platform.h"
#include "link_main.h"
#include "console.h"
#include "store.h"
#include "power.h"
#include "Id5100Bus.hpp"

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
    rtx_init(&rtxMutex);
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
    power_init();
    platform_init();
    console_init();
    pthread_mutex_init(&rtxMutex, nullptr);

    pthread_attr_t attr;
    pthread_t t;
    pthread_attr_init(&attr);
    // The radio driver runs in this thread too: more than RTX_THREAD_STKSIZE
    pthread_attr_setstacksize(&attr, 4096);
    pthread_create(&t, &attr, rtxThread, nullptr);

    link_run(&rtxMutex);
    return 0;
}

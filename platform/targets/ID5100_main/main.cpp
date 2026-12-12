/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main unit entry: the radio half of OpenRTX. The rtx stage runs in
 * its own thread; Miosix's main thread serves the head link and the [DATA]
 * port. There is no UI here, it lives on the controller head.
 */
#include <pthread.h>
#include "rtx/rtx.h"
#include "core/threads.h"
#include "interfaces/platform.h"
#include "link_main.h"
#include "console.h"

static pthread_mutex_t rtxMutex;

static void *rtxThread(void *arg)
{
    (void) arg;
    rtx_init(&rtxMutex);
    for(;;)
        rtx_task();

    return nullptr;
}

int main()
{
    platform_init();
    console_init();
    pthread_mutex_init(&rtxMutex, nullptr);

    pthread_attr_t attr;
    pthread_t      t;
    pthread_attr_init(&attr);
    // The radio driver runs in this thread too: more than RTX_THREAD_STKSIZE
    pthread_attr_setstacksize(&attr, 4096);
    pthread_create(&t, &attr, rtxThread, nullptr);

    link_run(&rtxMutex);
    return 0;
}

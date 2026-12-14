/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdbool.h>
#include <string.h>
#include "core/ui_stats.h"
#include "interfaces/delays.h"
#include "hwconfig.h"
#include "ui_stats_ID5100.h"

/*
 * UI loop timing on the DWT cycle counter, sent to the main unit as
 * ID5100_PORT_DEBUG_STATS once a second (id5100_ports.h). The marks come from the UI
 * thread; uiStats_report() runs in the rtx thread and copies the window with
 * interrupts off.
 */

struct stage {
    uint32_t sum; ///< Cycles spent in the window
    uint32_t max; ///< Longest pass in the window
    uint16_t n;   ///< Passes in the window
};

struct window {
    struct stage stage[UI_STAGE_NUM];
    uint32_t loopMax;  ///< Longest time between two INPUT begin marks
    uint16_t loops;    ///< INPUT begin marks
    uint16_t rows;     ///< Rows flushed
    uint16_t events;   ///< Events whose screen was flushed
    uint32_t eventMax; ///< Longest event to flush end
    uint32_t eventLast;
    uint32_t tap;      ///< Last injected tap, release to flush end
};

static struct window win;
static uint32_t stageAt[UI_STAGE_NUM];
static uint32_t loopAt;
static bool looped;
static uint32_t eventAt;
static bool eventPending;
static uint32_t tapAt;
static bool tapPending;
static uint32_t reportAt;
static long long reportTick;

static uint32_t cycles()
{
    return DWT->CYCCNT;
}

void uiStats_begin(enum uiStage stage)
{
    const uint32_t now = cycles();

    if (stage == UI_STAGE_INPUT) {
        /* delayUs() starts the counter, but nothing says it ran yet */
        if ((DWT->CTRL & DWT_CTRL_CYCCNTENA_Msk) == 0) {
            CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
            DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
        }

        if (looped) {
            const uint32_t period = now - loopAt;
            if (period > win.loopMax)
                win.loopMax = period;
        }

        loopAt = now;
        looped = true;
        win.loops++;

        /* An event that drew nothing has no latency to report */
        eventPending = false;
    }

    stageAt[stage] = now;
}

void uiStats_end(enum uiStage stage, uint16_t rows)
{
    const uint32_t now = cycles();
    struct stage *s = &win.stage[stage];
    const uint32_t t = now - stageAt[stage];

    s->sum += t;
    s->n++;
    if (t > s->max)
        s->max = t;

    if (stage != UI_STAGE_FLUSH)
        return;

    win.rows += rows;

    if (eventPending) {
        const uint32_t lat = now - eventAt;
        win.events++;
        win.eventLast = lat;
        if (lat > win.eventMax)
            win.eventMax = lat;
        eventPending = false;

        if (tapPending) {
            win.tap = now - tapAt;
            tapPending = false;
        }
    }
}

void uiStats_event()
{
    eventAt = cycles();
    eventPending = true;
}

void uiStats_tapReleased(uint32_t lateMs)
{
    tapAt = cycles() - lateMs * (SystemCoreClock / 1000);
    tapPending = true;
}

static uint8_t *put16(uint8_t *p, const uint32_t v)
{
    p[0] = v & 0xFF;
    p[1] = (v >> 8) & 0xFF;
    return p + 2;
}

static uint8_t *put32(uint8_t *p, const uint32_t v)
{
    p = put16(p, v & 0xFFFF);
    return put16(p, v >> 16);
}

static uint32_t toUs(const uint32_t cyc)
{
    return (uint32_t)(((uint64_t)cyc * 1000000u) / SystemCoreClock);
}

size_t uiStats_report(uint8_t *body)
{
    struct window w;

    __disable_irq();
    const uint32_t now = cycles();
    w = win;
    memset(&win, 0, sizeof(win));
    __enable_irq();

    const long long tick = getTick();
    const uint32_t windowMs = (uint32_t)(tick - reportTick);
    const uint32_t windowCyc = now - reportAt;
    reportTick = tick;
    reportAt = now;

    uint32_t busy = 0;
    uint8_t *p = body;
    p = put32(p, SystemCoreClock);
    p = put16(p, windowMs);
    p = put32(p, windowCyc);
    p = put16(p, w.loops);
    p = put32(p, toUs(w.loopMax));
    for (uint8_t i = 0; i < UI_STAGE_NUM; i++) {
        const struct stage *s = &w.stage[i];
        p = put16(p, s->n);
        p = put32(p, (s->n > 0) ? toUs(s->sum / s->n) : 0);
        p = put32(p, toUs(s->max));
        busy += s->sum;
    }
    p = put16(p, w.rows);
    p = put32(p, toUs(busy));
    p = put16(p, w.events);
    p = put32(p, toUs(w.eventMax));
    p = put32(p, toUs(w.eventLast));
    p = put32(p, toUs(w.tap));
    *p++ = FLASH->ACR & 0xFF;

    return (size_t)(p - body);
}

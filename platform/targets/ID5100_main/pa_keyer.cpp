/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "pa_keyer.h"
#include "Id5100Bus.hpp"
#include "interfaces/arch_registers.h"
#include <cmath>
#include <cstdlib>

/* TX_MUTE: the R2A20169's channel 11, 0x00 the PA off, 0xFF on */
static constexpr uint8_t DA_TX_MUTE = 11;

/* The PA fully on this long before a burst, off this long after it */
static constexpr uint32_t GUARD_TICKS = 1;

struct Edge {
    uint32_t at;   ///< Tick
    uint8_t value; ///< TX_MUTE
};

/* On the heap while armed: the main's static RAM is spent */
static Edge *volatile events;
static volatile uint16_t evHead;
static volatile uint16_t evCount;
static volatile uint32_t tick;
static uint8_t ramp[16];   ///< A ramp up's values, the last 0xFF
static uint8_t rampSteps = 1;
static uint32_t rampGap;   ///< Ticks between its steps
static uint16_t leadUs;    ///< paKeyer_setEdges()
static uint16_t lagUs;
static uint32_t leadTicks; ///< Taken at the arm
static uint32_t lagTicks;
static struct paKeyerStats stats;

static inline uint32_t irqMask()
{
    uint32_t psw;
    asm volatile("mvfc psw, %0\n\tclrpsw i" : "=r"(psw)::"memory");
    return psw;
}

static inline void irqRestore(uint32_t psw)
{
    asm volatile("mvtc %0, psw" ::"r"(psw) : "memory", "cc");
}

/**
 * Queue an edge in time order. Interrupts masked.
 */
static void push(uint32_t at, uint8_t value)
{
    if (evCount >= PAK_EVENTS) {
        stats.dropped++;
        return;
    }

    // From the newest back, past those later than this one
    uint16_t n = evCount;
    while (n > 0) {
        const uint16_t prev = (uint16_t)((evHead + n - 1u) % PAK_EVENTS);
        if ((int32_t)(events[prev].at - at) <= 0)
            break;
        events[(evHead + n) % PAK_EVENTS] = events[prev];
        n--;
    }
    events[(evHead + n) % PAK_EVENTS] = { at, value };
    evCount = (uint16_t)(evCount + 1u);
}

extern "C" __attribute__((interrupt)) void isr_vector_29()
{
    tick = tick + 1u;
    while ((events != nullptr) && (evCount > 0)
           && ((int32_t)(events[evHead].at - tick) <= 0)) {
        id5100::r2a20169Write(DA_TX_MUTE, events[evHead].value);
        evHead = (uint16_t)((evHead + 1u) % PAK_EVENTS);
        evCount = (uint16_t)(evCount - 1u);
        stats.edges++;
    }
}

bool paKeyer_arm(uint8_t steps, uint16_t us)
{
    if (events == nullptr)
        events = static_cast<Edge *>(std::malloc(PAK_EVENTS * sizeof(Edge)));
    if (events == nullptr)
        return false;

    if (steps < 1)
        steps = 1;
    if (steps > 16)
        steps = 16;

    // A raised cosine, the last step the end value
    for (unsigned i = 1; i <= steps; i++) {
        const float c = cosf(3.14159265f * static_cast<float>(i)
                             / static_cast<float>(steps));
        ramp[i - 1] = static_cast<uint8_t>((255.0f * (1.0f - c) * 0.5f) + 0.5f);
    }
    rampSteps = steps;
    leadTicks = leadUs / PAK_TICK_US;
    lagTicks = lagUs / PAK_TICK_US;
    rampGap = (steps > 1) ? ((us / PAK_TICK_US) / (steps - 1u)) : 0;
    if ((steps > 1) && (rampGap == 0))
        rampGap = 1;

    const uint32_t psw = irqMask();
    evHead = 0;
    evCount = 0;
    tick = 0;
    stats.armed = true;
    stats.ticks = 0;
    irqRestore(psw);

    id5100::r2a20169Write(DA_TX_MUTE, 0x00);

    // CMT1 at PCLK/8, a compare match every PAK_TICK_US
    SYSTEM_MSTPCRA &= ~MSTPCRA_CMT0_1;
    CMT_CMSTR0 &= static_cast<uint16_t>(~CMSTR_STR1);
    CMT1_CMCR = CMCR_CMIE | CMCR_CKS_PCLK8;
    CMT1_CMCNT = 0;
    CMT1_CMCOR = static_cast<uint16_t>(
        ((rx610_pclkHz() / 8u) / (1000000u / PAK_TICK_US)) - 1u);
    ICU_IPR_CMT1 = 2;
    ICU_IR(VECT_CMT1_CMI1) = 0;
    ICU_IER(VECT_CMT1_CMI1) |= ICU_IER_BIT(VECT_CMT1_CMI1);
    CMT_CMSTR0 |= CMSTR_STR1;
    return true;
}

void paKeyer_disarm(void)
{
    CMT_CMSTR0 &= static_cast<uint16_t>(~CMSTR_STR1);
    ICU_IER(VECT_CMT1_CMI1) &=
        static_cast<uint8_t>(~ICU_IER_BIT(VECT_CMT1_CMI1));

    const uint32_t psw = irqMask();
    stats.ticks += tick;
    evCount = 0;
    stats.armed = false;
    Edge *buf = events;
    events = nullptr;
    irqRestore(psw);

    std::free(buf);
    id5100::r2a20169Write(DA_TX_MUTE, 0x00);
}

void paKeyer_burst(uint32_t inUs, uint32_t lenUs)
{
    if ((stats.armed == false) || (events == nullptr))
        return;

    const uint32_t psw = irqMask();
    const uint32_t now = tick;
    const uint32_t start = now + ((inUs + PAK_TICK_US - 1u) / PAK_TICK_US);
    const uint32_t end = start + ((lenUs + PAK_TICK_US - 1u) / PAK_TICK_US);
    const uint32_t span = (rampSteps - 1u) * rampGap;

    // Up in the guard before it, the last step GUARD_TICKS ahead; at once
    // if that has passed
    uint32_t up = start - GUARD_TICKS - leadTicks - span;
    if ((int32_t)(up - (now + 1u)) < 0) {
        up = now + 1u;
        stats.late++;
    }
    for (unsigned i = 0; i < rampSteps; i++)
        push(up + (i * rampGap), ramp[i]);

    // Down in the guard after it
    const uint32_t down = end + GUARD_TICKS + lagTicks;
    for (unsigned i = 0; i < rampSteps; i++)
        push(down + (i * rampGap), static_cast<uint8_t>(255u - ramp[i]));

    stats.bursts++;
    irqRestore(psw);
}

void paKeyer_stats(struct paKeyerStats *out)
{
    const uint32_t psw = irqMask();
    *out = stats;
    out->ticks = stats.ticks + (stats.armed ? tick : 0u);
    out->pending = evCount;
    irqRestore(psw);
}

void paKeyer_setEdges(uint16_t lead, uint16_t lag)
{
    leadUs = (lead > 5000u) ? 5000u : lead;
    lagUs = (lag > 3000u) ? 3000u : lag;
}

void paKeyer_edges(uint16_t *lead, uint16_t *lag)
{
    *lead = leadUs;
    *lag = lagUs;
}

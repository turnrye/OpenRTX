/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * OpenRTX on the ID-5100's SUB CPU: core/peer's RF processor (ROLE_RF) on
 * the SUB line. A superloop and two interrupts (the burst strobe, the 1 ms
 * tick), no RTOS. See sub-cpu-study.md 6.
 */
#include "board.h"
#include "h8s2010x.h"
#include "h8s_drivers.h"
#include "hwconfig.h"
#include "rf_node.h"
#include "sub_line.h"
#include "sub_rf.h"
#include <string.h>

#ifndef GIT_VERSION
#define GIT_VERSION "dev"
#endif

static struct subLine line;
static struct rfNode node;
static struct subSynth synth;
static struct subRfOut out;
static struct subTx tx;
static bool haveSynth;
static uint8_t pllFault;

static volatile bool inBurst;
static volatile bool burstEnd;
static volatile uint16_t burstLen;
static volatile bool burstError;

static bool lineWrite(void *ctx, const uint8_t *buf, size_t len)
{
    (void)ctx;
    return subLine_write(&line, buf, len);
}

static void rfApply(void *ctx, const rf_Synth *s, const rf_Routing *r,
                    const uint8_t refc[2])
{
    (void)ctx;
    subSynth_fromMsg(s, &synth);
    haveSynth = true;
    pllFault = subRf_apply(&out, &synth, r, refc);
}

static void enterLoader(void *ctx)
{
    (void)ctx;
    board_enterLoader();
}

static const struct rfNodeOps ops = {
    lineWrite, rfApply, enterLoader, NULL, "OpenRTX SUB " GIT_VERSION,
};

/* SCTRG, both edges: a burst starts (falling) or ends (rising) */
void h8s_irq1(void)
{
    ISR = (uint8_t)(ISR & ~0x02);

    if (!board_sctrg()) {
        if (inBurst)
            return;

        inBurst = true;
        sci2_arm(subLine_arm(&line), line.rx, SUB_LINE_BURST);
        board_ready(false);
    } else if (inBurst) {
        bool err;
        burstLen = sci2_stop(&err);
        burstError = err;
        inBurst = false;
        burstEnd = true;
        /* SCACK stays low until the loop has taken the block */
    }
}

static void irqInit(void)
{
    INTCR = 0x00; /* control mode 0: the I bit only */
    ISCRL = (uint8_t)((ISCRL & ~0x0C) | 0x0C); /* IRQ1 both edges */
    PMR1 |= 0x02;                              /* P11 is IRQ1 */
    ISR = (uint8_t)(ISR & ~0x02);
    IER |= 0x02;
}

int main(void)
{
    board_safePins();
    dac_init();
    sci2_init();
    tick_init();
    wdt_start();

    subLine_init(&line);
    rfNode_init(&node, &ops, 0);
    irqInit();
    h8s_irqEnable();

    for (;;) {
        wdt_kick();
        const uint32_t now = tick_ms();

        if (burstEnd) {
            burstEnd = false;

            // Stock MAINs and Icom's updater: FB 02 FE, into the loader
            if (subLine_isLoaderFrame(line.rx, burstLen))
                board_enterLoader();

            subLine_done(&line, burstLen, burstError);
            rfNode_rx(&node, line.rx, burstLen, now);
        }

        // The key line and the rails, every pass
        const bool sctxs = board_sctxs();
        const uint8_t rails = subTx_update(&tx, haveSynth ? &synth : NULL,
                                           sctxs, rfNode_silence(&node, now));
        board_rails(rails);
        rfNode_setStatus(&node, rails, (uint8_t)(tx.fault | pllFault), sctxs);

        rfNode_task(&node, now);

        // A fresh block, then ready: SCACK rises only with the block offered
        uint8_t ccr = h8s_irqSave();
        const bool idle = !inBurst;
        h8s_irqRestore(ccr);
        if (idle && subLine_stale(&line)) {
            subLine_offer(&line);
            board_attention(subLine_attention(&line));
        }

        ccr = h8s_irqSave();
        if (!inBurst && !burstEnd)
            board_ready(true);
        h8s_irqRestore(ccr);
    }
}

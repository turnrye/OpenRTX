/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 SUB CPU RF configuration, see sub_rf.h.
 */
#include "sub_rf.h"
#include "MB15A02.h"
#include "rf_node.h"

static uint32_t orDefault(bool has, uint32_t v, uint32_t dflt)
{
    return (has && (v != 0)) ? v : dflt;
}

void subSynth_fromMsg(const rf_Synth *m, struct subSynth *s)
{
    s->ifHz[0] = orDefault(m->has_if_a_hz, m->if_a_hz, SUB_IF_A_HZ);
    s->ifHz[1] = orDefault(m->has_if_b_hz, m->if_b_hz, SUB_IF_B_HZ);
    s->rxHz[0] = m->has_rx_a_hz ? m->rx_a_hz : 0;
    s->rxHz[1] = m->has_rx_b_hz ? m->rx_b_hz : 0;
    s->txHz = m->has_tx_hz ? m->tx_hz : 0;
    s->stepHz[0] = orDefault(m->has_step_a_hz, m->step_a_hz, SUB_STEP_HZ);
    s->stepHz[1] = orDefault(m->has_step_b_hz, m->step_b_hz, SUB_STEP_HZ);
    s->stepTxHz = orDefault(m->has_step_tx_hz, m->step_tx_hz, SUB_STEP_HZ);
    s->loMode[0] = m->has_lo_mode_a ? (uint8_t)m->lo_mode_a : 0;
    s->loMode[1] = m->has_lo_mode_b ? (uint8_t)m->lo_mode_b : 0;
    s->presc[0] = m->has_presc_a && m->presc_a;
    s->presc[1] = m->has_presc_b && m->presc_b;
    s->txMode = m->has_tx_mode && m->tx_mode;
    s->txPll = m->has_tx_pll ? (uint8_t)m->tx_pll : 0;
}

uint8_t subSynth_txPll(const struct subSynth *s)
{
    if (s->txPll == 1)
        return SUB_PLL_A;
    if (s->txPll == 2)
        return SUB_PLL_B;

    return (s->txHz >= SUB_TX_SPLIT_HZ) ? SUB_PLL_B : SUB_PLL_A;
}

/** The LO a receiver's PLL runs on, as its mode says (stock 0x4932). */
static uint32_t rxLo(uint32_t rx, uint32_t ifHz, uint8_t mode)
{
    if (rx == 0)
        rx = SUB_PARKED_HZ;

    switch (mode) {
        case 1:
            return rx - ifHz;
        case 3:
            return (rx - ifHz) << 1;
        default:
            return rx + ifHz;
    }
}

void subRf_plan(const struct subSynth *s, struct subRfPlan *p)
{
    static const uint32_t ref[2] = { SUB_REF_A_HZ, SUB_REF_B_HZ };

    p->txPll = subSynth_txPll(s);

    for (uint8_t i = 0; i < 2; i++) {
        struct subPll *q = &p->pll[i];
        const bool tx = s->txMode && (i == p->txPll);

        q->sw = s->presc[i];
        if (tx) {
            q->loHz = s->txHz;
            q->step = s->stepTxHz;
        } else {
            q->loHz = rxLo(s->rxHz[i], s->ifHz[i], s->loMode[i]);
            q->step = s->stepHz[i];
        }

        q->r = mb15a02_div(ref[i], q->step);
        q->n = mb15a02_div(q->loHz, q->step);
        q->rWord = mb15a02_rWord(q->r, q->sw);
        q->nWord = mb15a02_nWord(q->n, q->sw);
        q->ok = (q->loHz != 0) && mb15a02_valid(q->r, q->n, q->sw);
    }
}

static uint8_t bit(bool has, bool v, uint8_t mask)
{
    return (has && v) ? mask : 0;
}

void subRf_routingRegs(const rf_Routing *r, uint8_t regs[4])
{
    const uint8_t mic = r->has_mic ? (uint8_t)r->mic : 0;
    const uint8_t clsft = r->has_clsft ? (uint8_t)r->clsft : 0;

    regs[0] = (uint8_t)(((mic & 0x01) ? 0x01 : 0)
                        | bit(r->has_main_dasel, r->main_dasel, 0x02)
                        | ((mic & 0x04) ? 0x04 : 0)
                        | ((mic & 0x02) ? 0x08 : 0));
    regs[1] = (uint8_t)(bit(r->has_play, r->play, 0x01)
                        | bit(r->has_micmute, r->micmute, 0x02)
                        | bit(r->has_vrx_rpt, r->vrx_rpt, 0x04)
                        | bit(r->has_urx_rpt, r->urx_rpt, 0x08)
                        | bit(r->has_r_dasel, r->r_dasel, 0x10)
                        | bit(r->has_fmrec_sel, r->fmrec_sel, 0x20));
    regs[2] = (uint8_t)(bit(r->has_af_sw, r->af_sw, 0x01)
                        | bit(r->has_af_rsw, r->af_rsw, 0x02)
                        | bit(r->has_l_dasel, r->l_dasel, 0x04)
                        | bit(r->has_l_rmute, r->l_rmute, 0x08)
                        | bit(r->has_r_rmute, r->r_rmute, 0x10)
                        | bit(r->has_dtcs_sel, r->dtcs_sel, 0x20));
    regs[3] = (uint8_t)((clsft & 0x07) | bit(r->has_l_afmute, r->l_afmute, 0x08)
                        | bit(r->has_r_afmute, r->r_afmute, 0x10)
                        | bit(r->has_dcsft, r->dcsft, 0x20));
}

uint8_t subRf_txBand(uint32_t hz)
{
    if ((hz >= 137000000UL) && (hz <= 174000000UL))
        return 1;
    if ((hz >= 400000000UL) && (hz <= 470000000UL))
        return 2;

    return 0;
}

uint8_t subTx_update(struct subTx *t, const struct subSynth *s, bool sctxs,
                     uint32_t silenceMs)
{
    if (!sctxs) {
        t->rails = 0;
        t->fault = 0;
        t->latched = false;
        return 0;
    }

    uint8_t want = 0;
    uint8_t fault = t->fault & RF_FAULT_TX_LINK;

    if (s == NULL) {
        fault |= RF_FAULT_NOT_SYNCED;
    } else if (s->txMode) {
        const uint8_t band = subRf_txBand(s->txHz);
        const uint8_t pll = subSynth_txPll(s);

        if (s->txHz == 0)
            fault |= RF_FAULT_TX_NO_FREQ;
        else if (band == 0)
            fault |= RF_FAULT_TX_PLAN;
        else if (pll != (uint8_t)(band - 1))
            fault |= RF_FAULT_TX_PLL;
        else
            want = band;
    }

    if (silenceMs > SUB_TX_SILENCE_MS)
        fault |= RF_FAULT_TX_LINK;

    // Refused, or moved to the other PA, while on: off until the unkey
    if ((t->rails != 0) && ((fault != 0) || (want != t->rails)))
        t->latched = true;

    t->fault = fault;
    t->rails = (t->latched || (fault != 0)) ? 0 : want;

    return t->rails;
}

static void writePll(struct subRfOut *o, const struct subPll *q, uint8_t i,
                     bool r)
{
    if (r) {
        board_pllWord(i, q->rWord, MB15A02_R_BITS);
        o->rWord[i] = q->rWord;
    } else {
        board_pllWord(i, q->nWord, MB15A02_N_BITS);
        o->nWord[i] = q->nWord;
    }

    board_pllLatch(i);
}

uint8_t subRf_apply(struct subRfOut *o, const struct subSynth *s,
                    const rf_Routing *r, const uint8_t refc[2])
{
    struct subRfPlan p;
    uint8_t fault = 0;
    bool ok[2];

    subRf_plan(s, &p);
    for (uint8_t i = 0; i < 2; i++) {
        ok[i] = p.pll[i].ok;
        if (!ok[i])
            fault |= (i == 0) ? RF_FAULT_PLL_A : RF_FAULT_PLL_B;
    }

    // Stock order: both R words, then N for TX, then A, then B
    for (uint8_t i = 0; i < 2; i++) {
        if (ok[i] && (!o->valid || (p.pll[i].rWord != o->rWord[i])))
            writePll(o, &p.pll[i], i, true);
    }

    const uint8_t order[3] = { p.txPll, SUB_PLL_A, SUB_PLL_B };
    for (uint8_t k = 0; k < 3; k++) {
        const uint8_t i = order[k];
        if ((k == 0) && !s->txMode)
            continue;
        if (ok[i] && (!o->valid || (p.pll[i].nWord != o->nWord[i])))
            writePll(o, &p.pll[i], i, false);
    }

    uint8_t regs[4];
    subRf_routingRegs(r, regs);
    bool routing = !o->valid;
    for (uint8_t i = 0; i < 4; i++)
        routing = routing || (regs[i] != o->regs[i]);
    if (routing) {
        board_routing(regs);
        for (uint8_t i = 0; i < 4; i++)
            o->regs[i] = regs[i];
    }

    if (!o->valid || (refc[0] != o->refc[0]) || (refc[1] != o->refc[1])) {
        board_refc(refc);
        o->refc[0] = refc[0];
        o->refc[1] = refc[1];
    }

    o->valid = true;
    o->fault = fault;
    return fault;
}

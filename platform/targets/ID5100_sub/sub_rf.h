/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 SUB CPU: the RF configuration on the pins. Turns the Synth and
 * Routing groups into the two MB15A02s' words, the switch port bits and the
 * reference trims as the stock SUB firmware does (sub-cpu-study.md 2.4-2.6),
 * and gates the PA rails. Hardware-free: the target supplies board_*(), the
 * host simulation its own, so the same code runs in both.
 */
#ifndef SUB_RF_H
#define SUB_RF_H

#include "sub_peer.pb.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SUB_REF_A_HZ 12800000UL     ///< X200, PLL A's reference
#define SUB_REF_B_HZ 15300000UL     ///< X201, PLL B's reference
#define SUB_IF_A_HZ 38850000UL      ///< Band A first IF, stock default
#define SUB_IF_B_HZ 46350000UL      ///< Band B first IF, stock default
#define SUB_PARKED_HZ 1000000000UL  ///< A parked receiver's frequency
#define SUB_TX_SPLIT_HZ 400000000UL ///< TX on PLL B from here (auto)
#define SUB_STEP_HZ 5000UL          ///< Step when none is given
#define SUB_TX_SILENCE_MS 500       ///< Link silence that drops the rails

enum subPllId { SUB_PLL_A = 0, SUB_PLL_B = 1 };

/** Synth with its defaults filled in. */
struct subSynth {
    uint32_t ifHz[2];
    uint32_t rxHz[2]; ///< 0 parked
    uint32_t txHz;    ///< 0 none
    uint32_t stepHz[2];
    uint32_t stepTxHz;
    uint8_t loMode[2];
    bool presc[2];
    bool txMode;
    uint8_t txPll; ///< 0 auto, 1 A, 2 B
};

/** One PLL's words. */
struct subPll {
    uint32_t loHz; ///< What it divides
    uint32_t step; ///< Its comparison step
    uint32_t r;
    uint32_t n;
    uint32_t rWord;
    uint32_t nWord;
    bool sw;
    bool ok; ///< Both words in the chip's range
};

/** Both PLLs, and which one transmits. */
struct subRfPlan {
    struct subPll pll[2];
    uint8_t txPll; ///< enum subPllId
};

/**
 * Take a Synth group, filling what it leaves out with the stock defaults.
 */
void subSynth_fromMsg(const rf_Synth *msg, struct subSynth *s);

/** @return the PLL that transmits, enum subPllId. */
uint8_t subSynth_txPll(const struct subSynth *s);

/**
 * The words of both PLLs: each receives on f +/- IF as its LO mode says,
 * except the TX PLL in TX mode, on f_TX with the TX step.
 */
void subRf_plan(const struct subSynth *s, struct subRfPlan *p);

/**
 * The stock registers 0x18-0x1B of a Routing group: their bits are the pins.
 */
void subRf_routingRegs(const rf_Routing *r, uint8_t regs[4]);

/**
 * The PA rail a TX frequency may use: 1 VHF (VTX_C, PLL A), 2 UHF (UTX_C,
 * PLL B), 0 outside the allow-list (stock's wide TX table, 137-174 and
 * 400-470 MHz, as the main's txAllowed()).
 */
uint8_t subRf_txBand(uint32_t hz);

/** The TX gate: the rails, latched off after a refusal until the unkey. */
struct subTx {
    uint8_t rails; ///< 0 off, 1 VTX_C, 2 UTX_C
    uint8_t fault; ///< enum rfFault, TX bits
    bool latched;  ///< Dropped during this key
};

/**
 * Decide the rails: the key line (SCTXS) and the TX permit and a TX
 * frequency on the allow-list, the TX PLL driving that band's PA, the
 * groups synced and the link alive. A refusal while the rails are on drops
 * them until the key line falls.
 *
 * @param t: gate state.
 * @param s: the synthesizer configuration, NULL before it arrived.
 * @param sctxs: the key line.
 * @param silenceMs: milliseconds since the main was last heard.
 * @return the rails to drive.
 */
uint8_t subTx_update(struct subTx *t, const struct subSynth *s, bool sctxs,
                     uint32_t silenceMs);

/**
 * What the board does, supplied by the target (or the host simulation).
 */
void board_pllWord(uint8_t pll, uint32_t word, uint8_t bits);
void board_pllLatch(uint8_t pll);
void board_routing(const uint8_t regs[4]);
void board_refc(const uint8_t refc[2]);
void board_rails(uint8_t rails);

/** What was last written, so a change writes only what moved. */
struct subRfOut {
    uint32_t rWord[2];
    uint32_t nWord[2];
    uint8_t regs[4];
    uint8_t refc[2];
    uint8_t fault; ///< PLL faults of the last plan
    bool valid;
};

/**
 * Put a configuration on the pins: the R words that changed, then the N
 * words (the TX PLL's first), each latched; the switch ports; the trims.
 * The first call writes everything.
 *
 * @return the plan's PLL faults (RF_FAULT_PLL_A/B): a PLL whose words are
 * out of range keeps the words it had.
 */
uint8_t subRf_apply(struct subRfOut *o, const struct subSynth *s,
                    const rf_Routing *r, const uint8_t refc[2]);

#ifdef __cplusplus
}
#endif

#endif /* SUB_RF_H */

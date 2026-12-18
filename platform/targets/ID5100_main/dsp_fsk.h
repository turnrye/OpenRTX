/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The id5100-dsp firmware's FSK feature (its branch digimodes, docs/
 * protocol.md "FSK (modes 12-13)"): a symbol table played on the SC-1445 TX
 * DAC as a shaped multi-level frequency waveform (mode 12), and one band's
 * discriminator decimated to a narrow stream (mode 13). Modes 12-15, params
 * 60-69 and opcodes 0x90-0x97 are this feature's; it does not move the
 * protocol version, the DSP answers OP_FSK_INFO when it has it.
 *
 * The constants below mirror that firmware's proto.h FSK section (id5100-dsp
 * digimodes 7bb1c85; copied by hand until dsp_proto.h is refreshed from a
 * DSP with it). As built there: OP_FSK_LEVELS and OP_FSK_LOAD have no reply
 * on success; OP_FSK_STATE with state 0 and a reason goes out only once the
 * play's last sample has left the DAC (so the carrier can drop at once); a
 * STOP is answered by that end report; OP_FSK_GO without levels gets NAK 4;
 * OP_FSK_RX frames carry rate / 100 samples, 32 to 96. dsp_fsk.c
 * drives it over dsp_host.c's link; it keys nothing: fsk.cpp keys the
 * transmitter on the DV path around a play.
 */
#ifndef ID5100_DSP_FSK_H
#define ID5100_DSP_FSK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MODE_FSK_TX 12
#define MODE_FSK_RX 13

#define PARAM_FSK_TX_HZ 60       /**< TX DAC rate, 0 = the measured one */
#define PARAM_FSK_PERIOD 61      /**< symbol period, 1/48000 s, integer */
#define PARAM_FSK_PERIOD_FRAC 62 /**< its fraction, Q16 */
#define PARAM_FSK_RAMP 63        /**< raised-cosine transition, 1/48000 s */
#define PARAM_FSK_TAU_MS 64      /**< AC-coupling pre-compensation, 0 off */
#define PARAM_FSK_RX_BAND 65     /**< mode 13: 0 band A, 1 band B */
#define PARAM_FSK_RX_DECIM 66    /**< mode 13: decimation from 24 kHz */
#define PARAM_FSK_RX_INVERT 67   /**< mode 13: negate the samples */
#define PARAM_FSK_MAX_MS 68      /**< the DSP's own ceiling on a play */
#define PARAM_FSK_MAX_MS_HI 69   /**< (feature 2) its high 16 bits */

#define OP_FSK_INFO 0x90         /**< []: reply OP_FSK_STATE */
#define OP_FSK_LEVELS 0x91       /**< [n][int16 le x n] */
#define OP_FSK_LOAD 0x92         /**< [offset le16][count le16][4-bit packed] */
#define OP_FSK_GO 0x93           /**< [flags][count le16][repeat le16] */
#define OP_FSK_STATE 0x94        /**< FS_* below */
#define OP_FSK_RX 0x95           /**< [band][seq le16][n][int16 le x n] */
#define OP_FSK_LEVELS_AT 0x96    /**< (2) [first][n][int16 le x n], to 128 */
#define OP_FSK_LOAD8 0x97        /**< (2) [offset le16][count le16][bytes] */
#define OP_FSK_FIRST 0x90
#define OP_FSK_LAST 0x97

#define FSK_GO_STOP 0x01

#define FS_FEATURE 0
#define FS_STATE 1
#define FS_REASON 2
#define FS_NLEVELS 3
#define FS_PLAYED 4
#define FS_LOADED 8
#define FS_CRC 10
#define FS_TX_HZ 12
#define FS_CAPACITY 14
#define FS_RX_RATE 16
#define FS_RX_DROPS 18
#define FS_CLAMPS 20
#define FS_UNDERRUNS 22
#define FS_LEN 24

/** Why the DSP's last play ended (FS_REASON). */
enum dspFskReason {
    DSPFSK_NONE = 0,
    DSPFSK_DONE = 1,
    DSPFSK_STOPPED = 2,
    DSPFSK_MAXTIME = 3,
    DSPFSK_MODE = 4,
    DSPFSK_NORATE = 5,
};

#define DSPFSK_MAX_LEVELS 16     /**< levels with feature 1 */
#define DSPFSK_MAX_LEVELS2 128   /**< with feature 2 (OP_FSK_LEVELS_AT) */
#define DSPFSK_LEVELS_AT_MAX 120 /**< levels in one OP_FSK_LEVELS_AT */
#define DSPFSK_LOAD_MAX 496   /**< symbols in one OP_FSK_LOAD (LEN <= 0xFE) */
#define DSPFSK_LOAD8_MAX 240  /**< symbols in one OP_FSK_LOAD8 */
#define DSPFSK_FEATURE_WIDE 2 /**< 128 levels, 8-bit symbols, long plays */
#define DSPFSK_DECIM_DEFAULT 48

/** An OP_FSK_STATE payload. */
struct dspFskState {
    uint8_t feature;    ///< FSK feature level, 0 = no reply (no feature)
    uint8_t state;      ///< 0 idle, 1 playing
    uint8_t reason;     ///< dspFskReason of the last play
    uint8_t nlevels;    ///< Levels loaded
    uint32_t played;    ///< Symbols played by the current or last play
    uint16_t loaded;    ///< Table length
    uint16_t crc;       ///< CRC-16/CCITT-FALSE of the packed table
    uint16_t txHz;      ///< TX DAC rate, 0 = none
    uint16_t capacity;  ///< Table capacity, symbols
    uint16_t rxRate;    ///< Mode 13's output rate, S/s
    uint16_t rxDrops;   ///< OP_FSK_RX frames not sent
    uint16_t clamps;    ///< Samples the tau pre-compensation clamped
    uint16_t underruns; ///< TX DAC underruns in the last play
};

/**
 * Parse an OP_FSK_STATE payload.
 *
 * @return false if it is too short.
 */
bool dspFsk_parseState(const uint8_t *p, size_t n, struct dspFskState *st);

/**
 * Build an OP_FSK_LOAD frame.
 *
 * @param f: at least 6 + DSPFSK_LOAD_MAX / 2 + 1 bytes.
 * @param offset: first symbol's index (even, so the bytes line up).
 * @param packed: the symbols, two per byte, the first in the high nibble.
 * @param count: symbols, 0 .. DSPFSK_LOAD_MAX (0 with offset 0 clears).
 * @return the frame's length, 0 for bad arguments.
 */
size_t dspFsk_buildLoad(uint8_t *f, uint16_t offset, const uint8_t *packed,
                        uint16_t count);

/**
 * Build an OP_FSK_LOAD8 frame (feature 2): one symbol (0-127) a byte.
 *
 * @param f: at least 7 + DSPFSK_LOAD8_MAX bytes.
 * @return the frame's length, 0 for bad arguments.
 */
size_t dspFsk_buildLoad8(uint8_t *f, uint16_t offset, const uint8_t *syms,
                         uint16_t count);

/**
 * A symbol period in the DSP's units: 1/48000 s, Q16.
 *
 * @param ns: the period, ns.
 * @param whole: the integer part (PARAM_FSK_PERIOD).
 * @param frac: the fraction (PARAM_FSK_PERIOD_FRAC).
 * @return false when it falls outside 1 .. 65535 units.
 */
bool dspFsk_period(uint32_t ns, uint16_t *whole, uint16_t *frac);

/**
 * CRC-16/CCITT-FALSE, one byte more (the table's checksum, as FS_CRC).
 */
uint16_t dspFsk_crcByte(uint16_t crc, uint8_t b);

/**
 * The FSK messages from the link's receive interrupt (dsp_host.c).
 */
void dspFsk_rxIsr(uint8_t op, const uint8_t *p, uint8_t n);

/**
 * Ask the DSP for its FSK state and wait for the reply.
 *
 * @param st: the reply.
 * @param timeoutMs: how long to wait.
 * @return 0, -ENODEV with no id5100-dsp, -ENOTSUP with no FSK feature (no
 * reply), -EIO if the link stayed busy.
 */
int dspFsk_info(struct dspFskState *st, unsigned timeoutMs);

/**
 * The latest OP_FSK_STATE, and how many have arrived.
 *
 * @return the count of OP_FSK_STATE messages since boot.
 */
uint16_t dspFsk_lastState(struct dspFskState *st);

/**
 * Take the DSP into its FSK TX mode with an empty table: the parameters
 * first, as a parameter set restarts the mode.
 *
 * @param periodNs: symbol period, ns.
 * @param rampNs: transition time, ns.
 * @param tauMs: AC-coupling pre-compensation, 0 off.
  * @param maxMs: the DSP's ceiling on the play (over 65535 ms with wide only).
 * @param wide: the DSP has FSK feature 2: its high half is always sent.
 * @return 0, -EINVAL for a period or ramp out of range, -ENODEV, -EIO.
 */
int dspFsk_txSetup(uint32_t periodNs, uint32_t rampNs, uint16_t tauMs,
                   uint32_t maxMs, bool wide);

/**
 * Load symbols into the DSP's table.
 *
 * @return 0, -EINVAL, -EIO.
 */
int dspFsk_load(uint16_t offset, const uint8_t *packed, uint16_t count);

/**
 * Load 8-bit symbols (feature 2).
 *
 * @return 0, -EINVAL, -EIO.
 */
int dspFsk_load8(uint16_t offset, const uint8_t *syms, uint16_t count);

/**
  * Set the level table: TX DAC values, one per symbol value. Up to 16 in
 * one OP_FSK_LEVELS; more (feature 2) in OP_FSK_LEVELS_AT chunks.
 *
 * @return 0, -EINVAL, -EIO.
 */
int dspFsk_levels(const int16_t *levels, uint8_t n);

/**
 * Play symbols 0 .. count - 1, repeat times.
 *
 * @return 0, -EIO.
 */
int dspFsk_go(uint16_t count, uint16_t repeat);

/**
 * End a play now (the DAC ramps to zero).
 *
 * @return 0, -EIO.
 */
int dspFsk_stop(void);

/**
 * NAKs of FSK opcodes since boot.
 *
 * @param reason: the latest one's reason, or NULL.
 * @return their count.
 */
uint16_t dspFsk_naks(uint8_t *reason);

/**
 * Start the narrow discriminator stream (mode 13).
 *
 * @param band: 0 or 1.
 * @param decim: decimation from 24 kHz.
 * @param invert: negate the samples.
 * @return 0, -ENODEV, -EIO.
 */
int dspFsk_rxStart(uint8_t band, uint16_t decim, bool invert);

/**
 * Take received samples.
 *
 * @param out: buffer.
 * @param max: its size.
 * @param gaps: frames lost so far (sequence gaps and full-ring drops).
 * @return the number of samples taken.
 */
size_t dspFsk_rxRead(int16_t *out, size_t max, uint16_t *gaps);

/**
 * Hand the DSP back to the mode it ran before (M17 or idle).
 */
void dspFsk_release(void);

#ifdef __cplusplus
}
#endif

#endif /* ID5100_DSP_FSK_H */

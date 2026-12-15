/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The HM-207 keypad's serial protocol, decoded the way the stock MAIN does.
 *
 * The mic's key IC emits a pulse-position-coded stream on J100.8 (MICIN);
 * the radio's IC101 slicer conditions it onto 98_DATA = P27 = TIOCA5. The
 * TPU5 free-runs at PCLK/1 and input-captures each rising edge into TGRA,
 * raising IR 133; the ISR differences successive captures into cell widths
 * (the stock resets the counter on its overflow interrupt instead -- same
 * measurement, and our wrap-aware delta needs no second interrupt).
 *
 * The cells: ~19310 counts (~0.39 ms) idle/repeat, ~48631 (~0.99 ms) the
 * frame start, and three data symbols -- ~20660 (~0.42 ms) the bit 0 and
 * the marker, ~21534 (~0.44 ms) the marker, ~30037 (~0.61 ms) the bit 1.
 * A frame is 8 nibbles of 4 data cells plus a marker, then the counter
 * wrap (1.333 ms) of idle: the nibbles form two payload bytes sent twice
 * ([b0, b1, b0, b1]). The bench-labeled pass (each key held, the code
 * stable, the stream stopping on release) gives the matrix codes:
 *
 *   UP 0x12   DOWN 0x02   VFO/MR 0x38   HOME/CALL 0x34   MAIN/DUAL 0x32
 *   F-1 0x18  F-2 0x14    CLR 0x04      ENT 0x08
 *
 * -- a 3x3 matrix in the bits of b1 (rows in bits 5:4, columns one-hot in
 * bits 3:1). The first payload byte reads 0x08 on every observed frame;
 * its role is not yet known, so it is only logged.
 *
 * While a key is held the mic repeats its frame about every 51 ms; release
 * is silence, so held keys expire (stock's model: its keys expire 24 of its
 * ticks after the last frame -- 240 ms here) and the release surfaces as
 * an event. The expiry fires per key, so concurrent holds survive each
 * other's frames.
 *
 * One deliberate deviation from stock: stock runs under the Smalight OS,
 * which arms every interrupt priority at boot; miosix does not, and an IPR
 * left at 0 disables the interrupt on RX. So the decoder sets the TPU4/5
 * group's IPR (0x56 -- the groups are indexed by source GROUP, not vector
 * number; vector 133's group is 0x56 per the vector table).
 */

#include "mic_keys.h"
#include "interfaces/arch_registers.h"
#include "interfaces/delays.h" /* getTick: long long -- no implicit int! */

/* The capture timer is TPU channel 5: TIOCA5 (P27, the sliced mic data)
 * input-captures the free-running 16-bit TCNT into TGRA at every rising
 * edge and raises IR 133; the counter overflow raises IR 136. So the TGRA
 * value at each interrupt is the interval since the previous edge -- the
 * pulse period, in PCLK/1 counts (49.152 MHz; the counter wraps at 1.333
 * ms). The TPU unit 0's module clock is gated by MSTPCRA bit 13 and must be
 * released before any TPU register write takes effect. */
#define SYSTEM_MSTPCRA REG32(0x00080010u)
#define MSTPCRA_TPU_UNIT0 (1u << 13) /* the TPU0-TPU5 module stop */
/* The ICU's IPRs are indexed by interrupt SOURCE GROUP, not by vector
 * number (RX610 manual 10.2.4: "IPRi is provided for each interrupt source
 * group"). Each group covers a pair of vectors: TGI5A (133, the TGRA
 * capture) and TGI5B (134) form group IPR 0x56 (vector table 10.4, the
 * TPU5 rows). Group 0x85 is the SCI5 -- the console UART, whose interrupts
 * the miosix driver runs at priority 5; writing that register at all was a
 * bug, and 0 there (level 0 = prohibited) killed the console. */
#define ICU_IPR_TPU5 ICU_IPR(0x56)
#define ICU_IPR_SCI5 ICU_IPR(0x85)
#define TPU5_TIOR REG8(0x88162)  /* the IOA field: the TGRA capture source */
#define TPU5_TIER REG8(0x88164)  /* the stock writes 0x41: TGRA irq + ovf irq */
#define TPU5_TCNT REG16(0x88166) /* cleared (word) by the reset helper */
#define TPU5_TGRA REG16(0x88168) /* the captured interval = the pulse width */
#define TPU_TSTR REG8(0x88100)   /* bit5: the TPU5 count start */

/* The stock's cell windows, in stock timer counts (the stock's TPU5 ran
 * at a quarter of our PCLK/1 clock, so ours scale by 4 -- bench-verified:
 * the mic's cells land at 19310/20660/21535 (short), 30038 (long) and
 * 48631 (start) of our counts, exactly 4x inside stock's windows). */
#define W_SHORT_MIN (0x0E66u * 4u)
#define W_SHORT_MAX (0x1801u * 4u)
#define W_BIT1_MAX (0x219Au * 4u)
#define W_START_MIN (0x2B33u * 4u)
#define W_START_MAX (0x34CDu * 4u)

/* Stock expires keys 24 of ITS ticks after the last frame; our frames repeat
 * about every 53 ms while a key is held, so the expiry must outlast several
 * missed frames -- 240 ms of our millisecond tick. */
#define KEY_EXPIRY_MS 240

/* The decode state, all touched from the ISR. */
static volatile uint8_t buf[4];
static volatile uint8_t edgeCnt, byteIdx, armed, qualCnt;
static volatile uint8_t frameReady;
static volatile uint8_t frame[2];

/* The bench-labeled matrix codes: the frame's second payload byte. The
 * key indices (MIC_UP..) are shared with consumers via mic_keys.h. The
 * DTMF pad (bench, 2026-12-15) is a 4x4 matrix of its own: rows 7..4 in
 * bits 6:4, columns one-hot in bits 3:0. */
static const uint8_t micCodes[MIC_KEY_N] = {
    0x12, 0x02, 0x38, 0x34, 0x32, 0x18, 0x14, 0x04, 0x08,
    0x78, 0x74, 0x72, 0x71, 0x68, 0x64, 0x62, 0x61, 0x58,
    0x54, 0x52, 0x51, 0x48, 0x44, 0x42, 0x41,
};

/* The decoded key state: bit n = key n held; the events for the consumer. */
static uint32_t keyBits;
static uint8_t keyEvents[MIC_KEY_N]; /* 1 = press to consume, 2 = release */
static long long lastSeen[MIC_KEY_N];
static volatile unsigned pollCount;  /* the heartbeat: is the poll running? */
static bool micOn;
static bool micPresent;

/* The diagnostics: is the ISR alive, and what did the last edges look like? */
static volatile bool forceValid; /* the bench/QEMU override */
static volatile uint32_t forceBits;
static volatile uint32_t isrCount;
static volatile uint16_t lastTGRA; /* the previous capture: for the delta */
static volatile uint16_t lastWidth;
static volatile uint8_t lastLevel;
#define CAP_N 160
static volatile uint16_t capW[CAP_N]; /* the width of each level run */
static volatile uint8_t capL[CAP_N];  /* its level */
static volatile uint8_t capWr;

static void micReset()
{
    armed = 0;
    qualCnt = 0;
}

static void decodeFrame()
{
    /* The frame's second byte is the held key's matrix code; the mic
     * repeats it while the key stays down and goes silent on release. */
    for (unsigned i = 0; i < MIC_KEY_N; i++) {
        if (frame[1] != micCodes[i])
            continue;
        uint32_t bit = 1ul << i;
        if ((keyBits & bit) == 0)
            keyEvents[i] = 1;
        keyBits |= bit;
        lastSeen[i] = getTick();
        return;
    }
    /* An unknown code: logged (mick), not decoded. */
}

__attribute__((interrupt)) void isr_vector_133()
{
    isrCount++;
    lastLevel = (uint8_t)((*(volatile uint8_t *)0x8C042u & 0x80u) != 0);
    uint16_t now = TPU5_TGRA;
    uint16_t w = (uint16_t)(now - lastTGRA); /* the wrap-aware delta */
    lastTGRA = now;
    lastWidth = w;
    capW[capWr] = w;
    capL[capWr] = lastLevel;
    if (++capWr >= CAP_N)
        capWr = 0;

    /* A delta beyond the longest start window means the line went quiet
     * for a whole counter wrap: the frame-gap resync (stock uses the
     * overflow interrupt for this; the delta does the same job). */
    if (w > W_START_MAX) {
        micReset();
        return;
    }

    /* The previous frame is unconsumed: drop this edge, no reset. */
    if (frameReady != 0)
        return;

    if (armed == 0) {
        /* Three qualifying short cells, then a start cell, arms the decode. */
        if (w >= W_SHORT_MIN && w <= W_SHORT_MAX) {
            if (qualCnt < 3)
                qualCnt++;
            return;
        }
        if (qualCnt < 3) {
            micReset();
            return;
        }
        if (w >= W_START_MIN && w <= W_START_MAX) {
            edgeCnt = 0;
            byteIdx = 0;
            armed = 1;
            return;
        }
        micReset();
        return;
    }

    edgeCnt++;
    if (edgeCnt == 5 || edgeCnt == 10) {
        /* The marker edges: no data, short window only. */
        if (w < W_SHORT_MIN || w > W_SHORT_MAX) {
            micReset();
            return;
        }
        if (edgeCnt == 10) {
            edgeCnt = 0;
            byteIdx++;
        }
    } else {
        /* The data edges: the width carries the bit. */
        if (w >= W_SHORT_MIN && w <= W_SHORT_MAX)
            buf[byteIdx] = (uint8_t)(buf[byteIdx] << 1);
        else if (w >= 0x1802 && w <= W_BIT1_MAX)
            buf[byteIdx] = (uint8_t)((buf[byteIdx] << 1) | 1u);
        else {
            micReset();
            return;
        }
    }

    if (edgeCnt == 9 && byteIdx >= 3) {
        if (buf[0] == buf[2] && buf[1] == buf[3]) {
            frame[0] = buf[0];
            frame[1] = buf[1];
            frameReady = 1;
        }
        micReset();
    }
}

void micKeys_enable()
{
    uint8_t pcr = *(volatile uint8_t *)0x8C04Cu; /* PORT C input */
    bool present = (pcr & 0x20u) == 0;           /* MICSEL low = seated */
    if (present == micOn)
        return;
    micOn = present;
    if (!present)
        return;

    /* Stock's enable, FUN_fff37d0e, in order: mask, the timer, the flags,
     * the IER, unmask -- then the port's pin-interrupt bit and the module
     * start. Two additions stock does not need: release the TPU unit 0's
     * module stop first (Smalight's boot does it for every module; miosix
     * never does, and a stopped module ignores register writes), and arm
     * IPR 133 (Smalight's dispatch layer arms every vector; miosix does not,
     * and 0 disables the interrupt on RX). The TPU5's TCR is left at its
     * reset value, exactly as stock leaves it: PCLK/1, input capture on the
     * rising edge, normal mode. */
    __asm volatile("clrpsw i" ::: "memory");
    SYSTEM_MSTPCRA &= ~MSTPCRA_TPU_UNIT0;
    /* The TGRA input capture from the TIOCA5 pin, rising edge: the TIOR's
     * IOA field (table 15.20). Reset value 0 = output compare, which never
     * captures -- stock's boot sets this once, outside FUN_fff37d0e.
     * Unlike stock we do NOT enable the overflow interrupt (stock's 0x41):
     * the ISR measures each cell as the wrap-aware delta of successive
     * captures, which needs the counter free-running without resets. */
    TPU5_TIOR = 0x08;
    TPU5_TIER = 0x01;           /* TGRA capture irq only */
    ICU_IR(136) = (uint8_t)~1u; /* clear both flags */
    ICU_IR(133) = (uint8_t)~1u;
    ICU_IPR_SCI5 = 5; /* restore: the console's group, the miosix's value */
    ICU_IPR_TPU5 = 5; /* the IPR before the IER: the manual's rule (10.2.4) */
    ICU_IER(133) |= 0x20u; /* byte 0x87210, bit 5: enable IR 133 */
    __asm volatile("setpsw i" ::: "memory");
    PORT_ICR(2) |= 0x80u;  /* the P27 pin interrupt on */
    TPU_TSTR |= 0x20u;     /* the TPU5 count start */
}

void micKeys_disable()
{
    if (!micOn)
        return;
    micOn = false;

    /* Stock's disable, FUN_fff37d4f. */
    __asm volatile("clrpsw i" ::: "memory");
    TPU5_TIER = 0x40;
    ICU_IR(133) = (uint8_t)~1u;
    ICU_IER(133) &= (uint8_t)~0x20u;
    ICU_IPR_TPU5 = 0; /* level 0 = prohibited */
    __asm volatile("setpsw i" ::: "memory");
    PORT_ICR(2) &= (uint8_t)~0x80u;
    TPU_TSTR &= (uint8_t)~0x20u;
}

void micKeys_poll()
{
    pollCount++;

    /* The MICSEL gating: enable/disable with the mic's presence. */
    bool present = (PORT_PORT(0xC) & 0x20u) == 0;
    if (present != micPresent) {
        micPresent = present;
        if (present)
            micKeys_enable();
        else
            micKeys_disable();
    }

    /* The frame consumer (stock FUN_fff37c60/cb2's role). */
    if (frameReady != 0) {
        decodeFrame();
        frameReady = 0;
        micReset();
        return;
    }

    /* The expiry: the mic's silence after the last repeat frame is the
     * key-up; 240 ms after it, the held keys release. Per-key, so two
     * concurrently held keys do not expire each other. */
    if (keyBits != 0) {
        long long now = getTick();
        for (unsigned i = 0; i < MIC_KEY_N; i++) {
            uint32_t bit = 1ul << i;
            if ((keyBits & bit) != 0 && now - lastSeen[i] > KEY_EXPIRY_MS) {
                keyEvents[i] = 2;
                keyBits &= ~bit;
            }
        }
    }
}

void micKeys_force(uint32_t bits)
{
    /* bits == 0 releases the override back to the decoder's own state. */
    forceBits = bits;
    forceValid = (bits != 0);
}

bool micKeys_pressed(unsigned idx)
{
    if (idx >= MIC_KEY_N || keyEvents[idx] != 1)
        return false;
    keyEvents[idx] = 0;
    return true;
}

bool micKeys_released(unsigned idx)
{
    if (idx >= MIC_KEY_N || keyEvents[idx] != 2)
        return false;
    keyEvents[idx] = 0;
    return true;
}

bool micKeys_held(unsigned idx)
{
    /* The bench and the QEMU harness can drive the keys by hand (the
     * console's micforce): the override wins while it is valid. */
    uint32_t bits = forceValid ? forceBits : keyBits;
    return idx < MIC_KEY_N && (bits & (1ul << idx)) != 0;
}

const uint8_t *micKeys_state()
{
    static uint8_t out[15];
    uint32_t bits = forceValid ? forceBits : keyBits;
    out[0] = (uint8_t)(bits & 0xFFu); /* bit n = key n held, 9 keys */
    out[1] = (uint8_t)((bits >> 8) & 0x01u);
    out[2] = (uint8_t)((micOn ? 1u : 0u) | (frameReady ? 2u : 0u));
    out[3] = (uint8_t)(isrCount & 0xFFu);
    out[4] = (uint8_t)((isrCount >> 8) & 0xFFu);
    out[5] = (*(volatile uint8_t *)0x8C042u >> 7) & 1u; /* the live P27 */
    out[6] = (uint8_t)(lastWidth & 0xFFu);
    out[7] = (uint8_t)(pollCount & 0xFFu);
    out[8] = (uint8_t)((pollCount >> 8) & 0xFFu);
    uint32_t fa = (uint32_t)lastSeen[MIC_UP];
    out[9] = (uint8_t)(fa & 0xFFu);
    out[10] = (uint8_t)((fa >> 8) & 0xFFu);
    out[11] = (uint8_t)((fa >> 16) & 0xFFu);
    out[12] = (uint8_t)((fa >> 24) & 0xFFu);
    out[13] = frame[0]; /* the last decoded frame's payload bytes */
    out[14] = frame[1];
    return out;
}

unsigned micKeys_capture(uint16_t widths[], bool levels[], unsigned max)
{
    /* The recent edge widths, oldest first: the caller reads while the ISR
     * keeps filling, so a torn read of one entry is possible and harmless. */
    unsigned n = 0;
    unsigned i = capWr;
    while (n < max) {
        if (capW[i] == 0)
            break;
        widths[n] = capW[i];
        levels[n] = capL[i] != 0;
        n++;
        if (++i >= CAP_N)
            i = 0;
        if (i == capWr)
            break;
    }
    return n;
}

/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The HM-207 keypad's serial protocol, decoded from the stock MAIN firmware.
 *
 * The mic's key IC emits a pulse-width-coded frame on J100.8; the radio's
 * IC101 slicer conditions it onto 98_DATA = P27 (PIDR2.7). Stock decodes it
 * with a pin interrupt and a capture timer (FUN_fff37d7b); this decoder polls
 * the pin from the 1 kHz tick instead -- the bit cells are far longer than a
 * tick.
 *
 * Frame: 32 bits, MSB first, one bit per pulse; the pulse WIDTH carries the
 * bit (two cells). The two payload bytes are each transmitted twice (byte 0
 * == byte 2 and byte 1 == byte 3 validate the frame). The payload
 * nibble-decodes: high nibble = key index 0-7, low nibble = pressed. Two keys
 * per frame; the key states live in a 4-byte map (stock 0x1129D..0x112A0).
 *
 * Cell widths, from stock's capture windows (0x0E65..0x1802 short,
 * 0x2B32..0x34CE long timer counts): about 10 and 30 ms; a pulse longer than
 * the idle window is a frame gap. The exact widths calibrate on the bench.
 */

#include "mic_keys.h"
#include "interfaces/arch_registers.h"

#define P27_PIDR 0x8C042u /* port 2 input register, bit 7 */
#define P27_BIT 0x80

/* Cell windows in tick milliseconds: short and long bit cells. Wide on
 * purpose; the bench calibrates. */
#define SHORT_MIN 3
#define SHORT_MAX 22
#define LONG_MIN 23
#define LONG_MAX 60
#define IDLE_MIN 150 /* ms of one level: end of frame */

/* The decoded key-state bits: 8 indices, stock 0x1129D..A0 layout. */
static uint8_t keyBits[4];
static bool frameValid;

/* The decoder's run state. */
static unsigned runLen;   /* ticks of the current level */
static bool runLevel;     /* its level */
static unsigned bitCount; /* bits of the frame in progress */
static uint8_t frame[4];  /* ...shifted MSB first */
static unsigned frameMs;  /* how long the frame has been sitting decoded */

/* The last key events, consumed by the caller each tick. */
static bool pressed[8];
static bool released[8];

static bool pinLevel()
{
    return (*(volatile uint8_t *)P27_PIDR & P27_BIT) != 0;
}

static void decodeByte(uint8_t b)
{
    uint8_t idx = b >> 4, val = b & 0x0F;
    if (idx > 7)
        return;

    bool was = (keyBits[idx >> 1] & ((idx & 1) ? 0x0F : 0xF0)) != 0;
    bool now = (val != 0);
    if (now == was)
        return;

    if (idx & 1)
        keyBits[idx >> 1] = (keyBits[idx >> 1] & 0xF0) | val;
    else
        keyBits[idx >> 1] = (keyBits[idx >> 1] & 0x0F) | (uint8_t)(val << 4);

    (now ? pressed : released)[idx] = true;
}

static void frameDone()
{
    /* The doubled-byte redundancy: the two payload bytes are each sent
     * twice, so byte 0 == byte 2 and byte 1 == byte 3 (stock A1==A3, A2==A4). */
    if (bitCount == 32 && frame[0] == frame[2] && frame[1] == frame[3]) {
        decodeByte(frame[0]);
        decodeByte(frame[1]);
        frameValid = true;
        frameMs = 0;
    }
    bitCount = 0;
}

void micKeys_poll()
{
    bool level = (*(volatile uint8_t *)P27_PIDR & P27_BIT) != 0;

    runLen++;
    if (level == runLevel)
        return;

    /* The level ended: its run length classifies the cell. */
    unsigned w = runLen;
    runLevel = level;
    runLen = 1;

    if (w >= IDLE_MIN) { /* the line idled: close any frame */
        frameDone();
        return;
    }

    bool bit;
    if (w >= SHORT_MIN && w <= SHORT_MAX)
        bit = false;
    else if (w >= LONG_MIN && w <= LONG_MAX)
        bit = true;
    else
        return; /* an unclassified pulse: ignore */

    if (bitCount < 32) {
        frame[bitCount / 8] = (uint8_t)((frame[bitCount / 8] << 1)
                                        | (bit ? 1 : 0));
        bitCount++;
        if (bitCount == 32)
            frameDone();
    }
}

void micKeys_tick()
{
    /* Expire the key states when the stream goes idle (stock expires after
     * ~24 ticks without a frame), and age the decoded frame. */
    if (frameValid && ++frameMs > 24) {
        for (unsigned i = 0; i < 8; i++)
            if (keyBits[i >> 1] & ((i & 1) ? 0x0F : 0xF0)) {
                released[i] = true;
                if (i & 1)
                    keyBits[i >> 1] &= 0xF0;
                else
                    keyBits[i >> 1] &= 0x0F;
            }
        frameValid = false;
    }
}

bool micKeys_pressed(unsigned idx)
{
    if (idx > 7 || !pressed[idx])
        return false;
    pressed[idx] = false;
    return true;
}

bool micKeys_released(unsigned idx)
{
    if (idx > 7 || !released[idx])
        return false;
    released[idx] = false;
    return true;
}

bool micKeys_held(unsigned idx)
{
    return idx <= 7 && frameValid
        && (keyBits[idx >> 1] & ((idx & 1) ? 0x0F : 0xF0)) != 0;
}

const uint8_t *micKeys_bits()
{
    return keyBits;
}

/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The main relaying the SUB's update from [DATA], see sub_relay.h.
 */
#include <cstdio>
#include <cstring>
#include "sub_relay.h"
#include "sub_link.h"
#include "hwconfig.h"
#include "power.h"
#include "interfaces/arch_registers.h"
#include "interfaces/delays.h"
#include "sci_rx610.h"
#include "Id5100Bus.hpp"

namespace
{

/** What the last SUB relay did, kept across its reset for the console. */
struct RelayStats {
    uint32_t magic;
    uint32_t toSub;     // bytes from [DATA] to the SUB
    uint32_t toPc;      // bytes from the SUB to [DATA]
    uint32_t busy;      // times the SUB was not ready for a byte
    uint16_t errors[2]; // [DATA] overrun, framing
    uint32_t ms;
    uint8_t why; // 'E' end message, 'I' idle, 'F' FIFO full, 'S' SUB stuck
    uint8_t lastToSub[16];
    uint8_t lastToPc[16];
};

constexpr uint32_t RELAY_MAGIC = 0x53524C59; // "SRLY"
RelayStats relayStats __attribute__((section(".noinit")));

/* Bytes from the PC waiting for the SUB: the SUB takes one per handshake
 * and is slow to while it programs; Icom's updater sends a frame, then
 * waits for its answer, so a frame's worth is enough */
constexpr size_t FIFO = 1024;
uint8_t fifo[FIFO];

void keep(uint8_t *last, uint32_t count, uint8_t c)
{
    last[count % 16] = c;
}

} // namespace

void subRelay_run()
{
    static const uint8_t enter[] = SUBUPD_ENTER_FRAME;
    static const char *const ends[] = { "EXIT ", "RESET", "ERROR" };
    constexpr uint32_t IDLE_MS = 120000; // the loader's erase, a slow PC
    constexpr uint32_t END_MS = 2000;
    // Bytes waiting that the SUB has not taken for this long: it is not
    // polling (a loader that sent ERROR hangs, 0x1228)
    constexpr uint32_t STUCK_MS = 30000;

    // No register frame in flight, none after; a carrier keyed now ends
    // anyway: the loader's port setup drops the PA rails
    bool held = false;
    for (int i = 0; (i < 30) && !(held = subLink_take()); i++)
        sleepFor(0, 100);
    if (!held)
        id5100::subLock();

    asm volatile("clrpsw i" ::: "memory");

    RelayStats &st = relayStats;
    std::memset(&st, 0, sizeof(st));
    st.magic = RELAY_MAGIC;

    // Stock FUN_fff5d2b4: the application jumps to the loader (0x160A)
    subLink_frame(enter, sizeof(enter));
    delayMs(20);

    // What the PC sent since its 34 84 01
    size_t head = 0;
    size_t count = 0;
    int c;
    while (((c = sci_getc(UPDATE_SCI)) >= 0) && (count < FIFO))
        fifo[(head + count++) % FIFO] = static_cast<uint8_t>(c);

    char tail[5] = { 0, 0, 0, 0, 0 };
    uint32_t idle = 0;
    uint32_t toEnd = 0;
    uint32_t stuck = 0;
    ICU_IR(VECT_CMT0_CMI0) = 0;
    for (;;) {
        if ((c = sci_pollGetc(UPDATE_SCI)) >= 0) {
            if (count < FIFO) {
                fifo[(head + count++) % FIFO] = static_cast<uint8_t>(c);
            } else if (toEnd == 0) {
                st.why = 'F';
                toEnd = END_MS;
            }
            idle = 0;
        } else if (c < -1) {
            st.errors[(c == SCI_OVERRUN) ? 0 : 1]++;
        }

        uint8_t b;
        if (subLink_get(&b) == 0) {
            // The SUB's byte first: the loader drops one sent meanwhile
            sci_putc(UPDATE_SCI, b);
            keep(st.lastToPc, st.toPc++, b);
            // The end words are ASCII: matched without bit 7, so a reader
            // that gets it wrong (sub_bits.hpp) still ends the relay; the
            // byte itself goes to the PC as it came
            std::memmove(tail, tail + 1, sizeof(tail) - 1);
            tail[sizeof(tail) - 1] = static_cast<char>(b & 0x7F);
            for (const char *e : ends)
                if ((toEnd == 0) && (std::memcmp(tail, e, sizeof(tail)) == 0))
                    toEnd = END_MS;
            idle = 0;
        } else if (count > 0) {
            // A short wait: the PC's next byte must not overrun meanwhile
            if (subLink_put(fifo[head], 100) == 0) {
                keep(st.lastToSub, st.toSub++, fifo[head]);
                head = (head + 1) % FIFO;
                count--;
                stuck = 0;
            } else {
                st.busy++;
            }
        }

        // One compare match a millisecond (TICK_FREQ)
        if (ICU_IR(VECT_CMT0_CMI0) != 0) {
            ICU_IR(VECT_CMT0_CMI0) = 0;
            st.ms++;
            stuck = (count > 0) ? stuck + 1 : 0;
            if (((toEnd != 0) && (--toEnd == 0)) || (++idle > IDLE_MS)
                || (stuck > STUCK_MS)) {
                if (st.why == 0)
                    st.why = (stuck > STUCK_MS) ? 'S' :
                             (idle > IDLE_MS)   ? 'I' :
                                                  'E';
                power_reset();
            }
        }
    }
}

void subRelay_report(void (*put)(const char *))
{
    const RelayStats &st = relayStats;
    if (st.magic != RELAY_MAGIC) {
        put("no SUB relay since power-on\r\n");
        return;
    }

    char out[96];
    std::snprintf(out, sizeof(out),
                  "subrelay %lu ms end=%c toSub=%lu toPc=%lu busy=%lu\r\n",
                  static_cast<unsigned long>(st.ms), st.why ? st.why : '?',
                  static_cast<unsigned long>(st.toSub),
                  static_cast<unsigned long>(st.toPc),
                  static_cast<unsigned long>(st.busy));
    put(out);
    std::snprintf(out, sizeof(out), "errors data ovr=%u fe=%u\r\n",
                  st.errors[0], st.errors[1]);
    put(out);
    const uint8_t *last[2] = { st.lastToSub, st.lastToPc };
    const uint32_t cnt[2] = { st.toSub, st.toPc };
    for (int d = 0; d < 2; d++) {
        int n = std::snprintf(out, sizeof(out), "%s",
                              d ? "lastToPc" : "lastToSub");
        for (uint32_t i = (cnt[d] > 16) ? cnt[d] - 16 : 0; i < cnt[d]; i++)
            n += std::snprintf(out + n, sizeof(out) - n, " %02X",
                               last[d][i % 16]);
        std::snprintf(out + n, sizeof(out) - n, "\r\n");
        put(out);
    }
}

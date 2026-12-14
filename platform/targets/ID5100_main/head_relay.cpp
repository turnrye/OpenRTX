/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The main relaying a head update from [DATA], see head_relay.h.
 */
#include <cstdio>
#include <cstring>
#include "head_relay.h"
#include "hwconfig.h"
#include "id5100_ports.h"
#include "power.h"
#include "core/rtxlink/FrameCodec.hpp"
#include "interfaces/arch_registers.h"
#include "sci_rx610.h"

namespace
{

/** What the last head relay did, kept across its reset for the console. */
struct RelayStats {
    uint32_t magic;
    uint32_t toHead;       // bytes from [DATA] to the head
    uint32_t toPc;         // bytes from the head to [DATA]
    uint16_t errors[2][2]; // [DATA], head: overrun, framing
    uint32_t ms;           // how long it ran
    uint8_t why;           // 'E' end message, 'I' idle
    uint8_t lastToHead[16];
    uint8_t lastToPc[16];
};

constexpr uint32_t RELAY_MAGIC = 0x52454C59; // "RELY"
RelayStats relayStats __attribute__((section(".noinit")));

void keep(uint8_t *last, uint32_t count, uint8_t c)
{
    last[count % 16] = c;
}

} // namespace

void headRelay_run()
{
    static const uint8_t stockEnter[] = { 0xFE, 0x00, 0x00, 0x01, 0xFD };
    static const char *const ends[] = { "EXIT ", "RESET", "ERROR" };
    constexpr uint32_t IDLE_MS = 60000; // the head's erase alone takes ~20 s
    constexpr uint32_t END_MS = 2000;

    asm volatile("clrpsw i" ::: "memory");

    // Link frames the head sent before it leaves are not for the PC
    while (sci_getc(LINK_SCI) >= 0)
        ;

    // An OpenRTX head takes its loader port's frame, a stock one its update
    // frame; each ignores the other's
    uint8_t rx[rtxlink::FrameCodec::frameSize(0)];
    uint8_t tx[rtxlink::FrameCodec::frameSize(0)];
    rtxlink::FrameCodec codec(rx, tx, 0);
    size_t n = codec.encode(ID5100_PORT_LOADER, nullptr, 0);
    for (size_t i = 0; i < n; i++)
        sci_putc(LINK_SCI, codec.encoded()[i]);
    for (uint8_t b : stockEnter)
        sci_putc(LINK_SCI, b);

    // What the PC sent since its 34 84 02, then the receivers themselves
    int c;
    while ((c = sci_getc(UPDATE_SCI)) >= 0)
        sci_putc(LINK_SCI, static_cast<uint8_t>(c));

    RelayStats &st = relayStats;
    std::memset(&st, 0, sizeof(st));
    st.magic = RELAY_MAGIC;

    char tail[5] = { 0, 0, 0, 0, 0 };
    uint32_t idle = 0;
    uint32_t toEnd = 0;
    ICU_IR(VECT_CMT0_CMI0) = 0;
    for (;;) {
        if ((c = sci_pollGetc(UPDATE_SCI)) >= 0) {
            sci_putc(LINK_SCI, static_cast<uint8_t>(c));
            keep(st.lastToHead, st.toHead++, c);
            idle = 0;
        } else if (c < -1) {
            st.errors[0][(c == SCI_OVERRUN) ? 0 : 1]++;
        }

        if ((c = sci_pollGetc(LINK_SCI)) < -1)
            st.errors[1][(c == SCI_OVERRUN) ? 0 : 1]++;
        if (c >= 0) {
            sci_putc(UPDATE_SCI, static_cast<uint8_t>(c));
            keep(st.lastToPc, st.toPc++, c);
            std::memmove(tail, tail + 1, sizeof(tail) - 1);
            tail[sizeof(tail) - 1] = static_cast<char>(c);
            for (const char *e : ends)
                if ((toEnd == 0) && (std::memcmp(tail, e, sizeof(tail)) == 0))
                    toEnd = END_MS;
            idle = 0;
        }

        // One compare match a millisecond (TICK_FREQ)
        if (ICU_IR(VECT_CMT0_CMI0) != 0) {
            ICU_IR(VECT_CMT0_CMI0) = 0;
            st.ms++;
            if (((toEnd != 0) && (--toEnd == 0)) || (++idle > IDLE_MS)) {
                st.why = (toEnd == 0 && idle <= IDLE_MS) ? 'E' : 'I';
                power_reset();
            }
        }
    }
}

void headRelay_report(void (*put)(const char *))
{
    const RelayStats &st = relayStats;
    if (st.magic != RELAY_MAGIC) {
        put("no relay since power-on\r\n");
        return;
    }

    char out[96];
    std::snprintf(out, sizeof(out),
                  "relay %lu ms end=%c toHead=%lu toPc=%lu\r\n",
                  static_cast<unsigned long>(st.ms), st.why ? st.why : '?',
                  static_cast<unsigned long>(st.toHead),
                  static_cast<unsigned long>(st.toPc));
    put(out);
    std::snprintf(out, sizeof(out),
                  "errors data ovr=%u fe=%u head ovr=%u fe=%u\r\n",
                  st.errors[0][0], st.errors[0][1], st.errors[1][0],
                  st.errors[1][1]);
    put(out);
    const uint8_t *last[2] = { st.lastToHead, st.lastToPc };
    const uint32_t count[2] = { st.toHead, st.toPc };
    for (int d = 0; d < 2; d++) {
        int n = std::snprintf(out, sizeof(out), "%s",
                              d ? "lastToPc" : "lastToHead");
        for (uint32_t i = (count[d] > 16) ? count[d] - 16 : 0; i < count[d];
             i++)
            n += std::snprintf(out + n, sizeof(out) - n, " %02X",
                               last[d][i % 16]);
        std::snprintf(out + n, sizeof(out) - n, "\r\n");
        put(out);
    }
}

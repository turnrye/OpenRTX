/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main: console tools for the SUB CPU link, see sub_diag.h.
 * Protocol: radio-re analysis/firmware-maps/rx610-radio-control.md section 3
 * and docs/sub-cpu-study.md (the SUB's side, the hello reply).
 */
#include "sub_diag.h"
#include "Id5100Bus.hpp"
#include "Id5100Radio.hpp"
#include "interfaces/arch_registers.h"
#include "interfaces/delays.h"
#include <memory>
#include <new>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace id5100;

namespace
{

constexpr size_t TRACE_LEN = 24;   // frames kept
constexpr size_t TRACE_BYTES = 68; // longest frame: FC idx 31 x 2 FE

struct TraceEntry {
    long long t; // ms, getTick()
    uint8_t n;   // bytes in the frame (bytes[] keeps the first TRACE_BYTES)
    bool ok;     // the SUB acknowledged it
    uint8_t bytes[TRACE_BYTES];
};

TraceEntry trace[TRACE_LEN];
size_t traceNext = 0;
unsigned long traceCount = 0;

/** Called by subSendLocked() with the link lock held. */
void traceHook(const uint8_t *frame, size_t n, bool ok)
{
    TraceEntry &e = trace[traceNext];
    e.t = getTick();
    e.n = static_cast<uint8_t>((n > 255) ? 255 : n);
    e.ok = ok;
    std::memcpy(e.bytes, frame, (n < TRACE_BYTES) ? n : TRACE_BYTES);
    traceNext = (traceNext + 1) % TRACE_LEN;
    traceCount++;
}

void (*out)(const char *) = nullptr;

void printf1(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void printf1(const char *fmt, ...)
{
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    out(line);
}

/** Hex bytes as one line, at most max of them. */
void putHex(const char *lead, const uint8_t *b, size_t n)
{
    char line[TRACE_BYTES * 3 + 48];
    size_t o = std::snprintf(line, sizeof(line), "%s", lead);
    for (size_t i = 0; (i < n) && (o + 4 < sizeof(line)); i++)
        o += std::snprintf(line + o, sizeof(line) - o, " %02X", b[i]);
    std::snprintf(line + o, sizeof(line) - o, "\r\n");
    out(line);
}

/** Undo the link's escape (FF x = F0 | x) of the bytes between the ends. */
size_t unescape(const uint8_t *in, size_t n, uint8_t *dst)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t b = in[i];
        if ((b == 0xFF) && (i + 1 < n))
            b = static_cast<uint8_t>(0xF0 | in[++i]);
        dst[o++] = b;
    }

    return o;
}

/* ---- sub hello ---------------------------------------------------------- */

void helloCmd()
{
    Radio &radio = Radio::instance();
    if (radio.transmitting()) {
        out("sub hello: refused while transmitting (it rewrites reg 0x1E)\r\n");
        return;
    }

    // Reg 0x1E = 0x02: the hello bit, TX mode off (receive is what it holds)
    static const uint8_t frame[] = { 0xFC, 0x1E, 0x02, 0xFE };
    uint8_t reply[48];
    subLock();
    bool rxdLowBefore = (PORT_PORT(PH) & 0x02) == 0;
    long long t0 = getTick();
    bool sent = subSendLocked(frame, sizeof(frame));
    size_t n = sent ? subReceive(reply, sizeof(reply), 50) : 0;
    long long t1 = getTick();
    subUnlock();

    if (rxdLowBefore)
        out("sub hello: note SCRXD (PH1) was low before the frame\r\n");
    if (!sent) {
        out("sub hello: no SCACK (SUB in reset, in its loader, or not powered)\r\n");
        return;
    }
    if (n == 0) {
        out("sub hello: frame taken, no reply in 50 ms (SUB still in its "
            "power-on gate? it answers only after FB 01 FE)\r\n");
        return;
    }

    putHex("sub hello raw", reply, n);
    uint8_t v[48];
    size_t m = unescape(reply, n, v);
    bool framed = (m >= 15) && (v[0] == 0xFC) && (v[m - 1] == 0xFE);
    if (!framed) {
        printf1("sub hello: %u bytes, not FC..FE (%s)\r\n", (unsigned)n,
                (n == sizeof(reply)) ? "no FE" : "bad start");
        return;
    }

    // FC 00, then "301E00" and "100E00": 3.01-E00 / 1.00-E00 in stock e7
    char a[12], b[12];
    std::snprintf(a, sizeof(a), "%c.%c%c-%c%c%c", v[2], v[3], v[4], v[5], v[6],
                  v[7]);
    std::snprintf(b, sizeof(b), "%c.%c%c-%c%c%c", v[8], v[9], v[10], v[11],
                  v[12], v[13]);
    bool e7 = (std::strcmp(a, "3.01-E00") == 0)
           && (std::strcmp(b, "1.00-E00") == 0);
    printf1("sub hello: version %s / %s, %u bytes, %lu ms%s\r\n", a, b,
            (unsigned)n, (unsigned long)(t1 - t0),
            e7 ? ", matches the e7 updater's SUB image" :
                 ", NOT the e7 image: find the matching updater before any "
                 "SUB write");
}

/* ---- sub raw ------------------------------------------------------------ */

int hexNib(char c)
{
    if ((c >= '0') && (c <= '9'))
        return c - '0';
    if ((c >= 'a') && (c <= 'f'))
        return c - 'a' + 10;
    if ((c >= 'A') && (c <= 'F'))
        return c - 'A' + 10;
    return -1;
}

void rawCmd(const char *args)
{
    uint8_t f[TRACE_BYTES];
    size_t n = 0;
    int hi = -1;
    for (const char *p = args; *p; p++) {
        if ((*p == ' ') || (*p == ','))
            continue;
        int v = hexNib(*p);
        if ((v < 0) || (n >= sizeof(f))) {
            out("sub raw: hex bytes, e.g. sub raw FC 1A 09 FE\r\n");
            return;
        }
        if (hi < 0) {
            hi = v;
        } else {
            f[n++] = static_cast<uint8_t>((hi << 4) | v);
            hi = -1;
        }
    }

    if ((hi >= 0) || (n < 3) || (f[n - 1] != 0xFE)) {
        out("sub raw: a whole frame, FC idx data.. FE or FB 01 FE\r\n");
        return;
    }

    // Read-only bench: no loader entry, no TX mode, not while keyed
    if (f[0] == 0xFB) {
        if ((n != 3) || (f[1] != 0x01)) {
            out("sub raw: only FB 01 FE (FB 02 enters the SUB's loader)\r\n");
            return;
        }
    } else if (f[0] == 0xFC) {
        uint8_t d[TRACE_BYTES];
        size_t m = unescape(f + 2, n - 3, d);
        for (size_t i = 0; i < m; i++) {
            if ((f[1] + i == 0x1E) && (d[i] & 0x01)) {
                out("sub raw: refused, it sets TX mode (reg 0x1E bit 0)\r\n");
                return;
            }
        }
    } else {
        out("sub raw: a frame starts FC or FB\r\n");
        return;
    }

    Radio &radio = Radio::instance();
    if (radio.transmitting()) {
        out("sub raw: refused while transmitting\r\n");
        return;
    }

    bool ok = subSend(f, n);
    printf1("sub raw: %s (the radio's image is now stale until `sub sync` "
            "or its next change)\r\n",
            ok ? "ok" : "no SCACK");
}

/* ---- sub trace ---------------------------------------------------------- */

void traceCmd(const char *args)
{
    size_t want = 16;
    if (*args)
        want = std::strtoul(args, nullptr, 0);
    if ((want == 0) || (want > TRACE_LEN))
        want = TRACE_LEN;

    // The copy on the heap while it prints: 1.9 kB
    std::unique_ptr<TraceEntry[]> held(new (std::nothrow)
                                           TraceEntry[TRACE_LEN]);
    TraceEntry *copy = held.get();
    if (copy == nullptr) {
        printf1("sub trace: no memory\r\n");
        return;
    }
    subLock();
    std::memcpy(copy, trace, sizeof(TraceEntry) * TRACE_LEN);
    size_t next = traceNext;
    unsigned long count = traceCount;
    subUnlock();

    size_t have = (count < TRACE_LEN) ? count : TRACE_LEN;
    if (want > have)
        want = have;
    printf1(
        "sub trace: %lu frames sent since boot, last %u (t ms, ok, bytes)\r\n",
        count, (unsigned)want);
    for (size_t k = 0; k < want; k++) {
        const TraceEntry &e = copy[(next + TRACE_LEN - want + k) % TRACE_LEN];
        char lead[40];
        std::snprintf(lead, sizeof(lead), "%8lu %s %2u:", (unsigned long)e.t,
                      e.ok ? "ok" : "NA", e.n);
        putHex(lead, e.bytes, (e.n < TRACE_BYTES) ? e.n : TRACE_BYTES);
    }
}

/* ---- sub rate ----------------------------------------------------------- */

/** Nanoseconds per bit of the link's loop at a pace, from a dry run. */
unsigned long nsPerBit(int loops, int bits)
{
    subLock();
    int old = subPace();
    subSetPace(loops);
    long long s = getTick();
    while (getTick() == s)
        ;
    long long t0 = getTick();
    subDryBits(bits);
    long long t1 = getTick();
    subSetPace(old);
    subUnlock();
    return static_cast<unsigned long>((t1 - t0) * 1000000LL / bits);
}

void rateCmd(const char *args)
{
    constexpr int BITS = 16000;

    if (*args) {
        long kbit = std::strtol(args, nullptr, 0);
        if (kbit <= 0) {
            subSetPace(0);
        } else {
            // Bit time = a + b * loops, from two dry runs
            unsigned long t1 = nsPerBit(1, BITS);
            unsigned long t2 = nsPerBit(33, BITS);
            long b = (static_cast<long>(t2) - static_cast<long>(t1)) / 32;
            long a = static_cast<long>(t1) - b;
            long want = 1000000L / kbit;
            long loops = (b > 0) ? (want - a) / b : 1;
            if (loops < 1)
                loops = 1;
            subSetPace(static_cast<int>(loops));
            if (want < static_cast<long>(t1))
                printf1("sub rate: %ld kbit/s is past the loop's fastest "
                        "(%lu ns a bit at pace 1)\r\n",
                        kbit, t1);
        }
    }

    int pace = subPace();
    unsigned long ns = nsPerBit(pace, BITS);
    printf1("sub rate: pace %d%s, about %lu ns a bit, %lu kbit/s within a "
            "byte (dry run; the analyser has the truth)\r\n",
            pace, (pace == subDefaultPace()) ? " (default)" : "", ns,
            ns ? 1000000UL / ns : 0UL);
}

/* ---- sub pins ----------------------------------------------------------- */

void pinsCmd()
{
    static const char *const names[8] = { "SCSCK", "SCRXD", "SCTXD", "SCTXS",
                                          "SCTXI", "SCTRG", "SCACK", "SCRES" };
    uint8_t lv = PORT_PORT(PH), ddr = PORT_DDR(PH), dr = PORT_DR(PH);
    printf1("sub pins: PH in %02X ddr %02X out %02X\r\n", lv, ddr, dr);
    char line[200];
    size_t o = 0;
    for (int i = 0; i < 8; i++)
        o += std::snprintf(line + o, sizeof(line) - o, "%s%s(PH%d)%c=%d",
                           i ? " " : "sub pins:", names[i], i,
                           (ddr & (1 << i)) ? 'o' : 'i', (lv >> i) & 1);
    std::snprintf(line + o, sizeof(line) - o, "\r\n");
    out(line);
}

} // namespace

extern "C" void subDiag_init(void)
{
    subSetTraceHook(traceHook);
}

extern "C" void subDiag_cmd(char *args, void (*put)(const char *))
{
    out = put;
    while (*args == ' ')
        args++;

    char *rest = std::strchr(args, ' ');
    if (rest) {
        *rest++ = '\0';
        while (*rest == ' ')
            rest++;
    } else {
        rest = args + std::strlen(args);
    }

    if (std::strcmp(args, "hello") == 0)
        helloCmd();
    else if (std::strcmp(args, "raw") == 0)
        rawCmd(rest);
    else if (std::strcmp(args, "sync") == 0) {
        Radio::instance().subResend();
        out("sub sync: register image sent again\r\n");
    } else if (std::strcmp(args, "trace") == 0)
        traceCmd(rest);
    else if (std::strcmp(args, "rate") == 0)
        rateCmd(rest);
    else if (std::strcmp(args, "pins") == 0)
        pinsCmd();
    else
        out("sub hello | raw <hex..> | sync | trace [n] | rate [kbit|0] | pins\r\n");
}

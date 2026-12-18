/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The SUB link one byte at a time, see sub_link.h. The handshake is the
 * stock main's (FUN_fff5d2bf sends a byte, FUN_fff5d2e7 takes one) and
 * Icom's loader's (0x112E takes, 0x1198 sends): a byte to the SUB is a
 * frame of one; a byte from it is asked for with SCRXD low and granted
 * with SCTXD low.
 */
#include <memory>
#include <new>
#include <cerrno>
#include <cstdio>
#include "sub_link.h"
#include "sub_bits.hpp"
#include "Id5100Bus.hpp"
#include "Id5100Radio.hpp"
#include "interfaces/arch_registers.h"
#include "interfaces/delays.h"

using id5100::subPace;

namespace
{

constexpr uint8_t SCSCK = 0x01; // PH0 out, idle high
constexpr uint8_t SCRXD = 0x02; // PH1 in, the SUB's TXD, low = asks
constexpr uint8_t SCTXD = 0x04; // PH2 out, the SUB's RXD, low = grant
constexpr uint8_t SCTRG = 0x20; // PH5 out, low for a transfer to the SUB
constexpr uint8_t SCACK = 0x40; // PH6 in, low = the SUB's receiver armed
constexpr uint8_t SCRES = 0x80; // PH7, low holds the SUB in reset

/*
 * After the grant the SUB turns its transmitter on and loads the byte:
 * a few microseconds at 19.66 MHz (the loader polls SCTXD in a loop of a
 * few instructions, 0x11B0). Stock waits 153 counts of its timer before
 * the first clock; the hello's read (subReceive) waits 50 us.
 */
constexpr unsigned GRANT_US = 100;
unsigned grantUs = GRANT_US;
unsigned gapUs = 0; // before each byte to the SUB (the stock relay: ~260 us)
/* Port reads after SCSCK falls before the bit is read (sub_bits.hpp): one
 * I/O read is a few PCLK cycles, ~0.1 us; the SUB's TXD is valid ~50 ns
 * after the edge, and Icom's loader drops TE ~0.3 us into bit 7 */
constexpr int SAMPLE_READS = 1;
int sampleReads = SAMPLE_READS;
/* After a byte in: the SUB turns its transmitter off, SCRXD back high */
constexpr unsigned SETTLE_US = 20;

/** Half a bit at the SUB link's pace (subSetPace(), Id5100Bus). */
inline void halfBit(int loops)
{
    for (volatile int i = 0; i < loops; i++)
        ;
}

inline uint32_t irqSave()
{
    uint32_t psw;
    asm volatile("mvfc psw, %0\n\tclrpsw i" : "=r"(psw)::"memory");
    return psw;
}

inline void irqRestore(uint32_t psw)
{
    asm volatile("mvtc %0, psw" ::"r"(psw) : "memory", "cc");
}

inline void setBits(uint8_t mask, bool on)
{
    if (on)
        PORT_DR(PH) |= mask;
    else
        PORT_DR(PH) &= static_cast<uint8_t>(~mask);
}

inline bool level(uint8_t mask)
{
    return (PORT_PORT(PH) & mask) != 0;
}

/** Wait up to us for SCACK to read the given level; *took: about how long. */
bool waitAck(bool high, unsigned us, unsigned *took = nullptr)
{
    for (unsigned i = 0;; i += 2) {
        if (level(SCACK) == high) {
            if (took)
                *took = i;
            return true;
        }
        if (i >= us) {
            if (took)
                *took = i;
            return false;
        }
        delayUs(2);
    }
}

/*
 * The byte trace (subLink_trace*): each byte to and from the SUB, the
 * frames and resets, with the port H levels after them.
 */
struct Event {
    uint32_t ms;
    char kind;     // P put, G get, F frame, R reset, M a mark
    uint8_t byte;
    uint8_t pins;  // PORT(PH) after
    int8_t result; // 0, or the error
    uint16_t a, b; // put: us to SCACK high, to SCACK low
};
constexpr size_t TRACE = 160;
// On the heap from the first trace on: 1.9 kB the RAM cannot keep for good
Event *trace;
size_t traced;
bool tracing;

void note(char kind, uint8_t byte, int result, unsigned a = 0, unsigned b = 0)
{
    if (!tracing || (trace == nullptr) || (traced >= TRACE))
        return;
    Event &e = trace[traced++];
    e.ms = static_cast<uint32_t>(getTick());
    e.kind = kind;
    e.byte = byte;
    e.pins = PORT_PORT(PH);
    e.result = static_cast<int8_t>(result);
    e.a = static_cast<uint16_t>((a > 65535) ? 65535 : a);
    e.b = static_cast<uint16_t>((b > 65535) ? 65535 : b);
}

void clockOut(uint8_t b)
{
    const int loops = subPace();
    const uint32_t psw = irqSave();
    for (int i = 0; i < 8; i++) {
        setBits(SCSCK, false);
        setBits(SCTXD, (b & 1) != 0);
        halfBit(loops);
        setBits(SCSCK, true);
        halfBit(loops);
        b >>= 1;
    }
    irqRestore(psw);
}

/** Port H as sub_bits.hpp reads a byte. */
struct PortH {
    int loops;
    void sck(bool high)
    {
        setBits(SCSCK, high);
    }
    bool rxd()
    {
        return level(SCRXD);
    }
    void half()
    {
        halfBit(loops);
    }
};

/** Eight clocks with SCTXD held low (the grant); LSB first, each bit read
 *  in the clock's low half (sub_bits.hpp). */
uint8_t clockIn()
{
    PortH port{ subPace() };
    const uint32_t psw = irqSave();
    const uint8_t b = id5100::subReadByte(port, sampleReads);
    irqRestore(psw);
    return b;
}

int ioPut(void *, uint8_t b)
{
    return subLink_put(b, 10000);
}

int ioGet(void *, uint8_t *b)
{
    return subLink_get(b);
}

uint32_t ioMs(void *)
{
    return static_cast<uint32_t>(getTick());
}

void ioMark(void *, uint8_t step);

} // namespace

const struct subUpdIo subLinkIo = { ioPut, ioGet, ioMs, nullptr, ioMark };

int subLink_put(uint8_t b, unsigned waitUs)
{
    if (gapUs)
        delayUs(gapUs);
    unsigned high = 0;
    unsigned low = 0;
    if (!waitAck(true, waitUs, &high)) {
        note('P', b, -EBUSY, high, 0);
        return -EBUSY;
    }

    setBits(SCTRG, false);
    if (!waitAck(false, waitUs, &low)) {
        // Nothing clocked: the SUB, if it armed late, finds no byte
        setBits(SCTRG, true);
        note('P', b, -ETIMEDOUT, high, low);
        return -EBUSY;
    }

    clockOut(b);
    setBits(SCTXD | SCTRG, true);
    note('P', b, 0, high, low);
    return 0;
}

bool subLink_asking()
{
    return !level(SCRXD);
}

int subLink_get(uint8_t *b)
{
    if (level(SCRXD))
        return -EAGAIN;

    setBits(SCTXD, false);
    delayUs(grantUs);
    *b = clockIn();
    setBits(SCTXD, true);
    delayUs(SETTLE_US);
    note('G', *b, 0);
    return 0;
}

bool subLink_frame(const uint8_t *f, size_t n)
{
    const bool ok = id5100::subSendLocked(f, n);
    note('F', (n > 1) ? f[1] : f[0], ok ? 0 : -EIO, static_cast<unsigned>(n));
    return ok;
}

void subLink_reset(unsigned ms)
{
    note('R', 0, 0, ms);
    setBits(SCRES, false);
    PORT_DDR(PH) |= SCRES;
    delayMs(ms);
    PORT_DDR(PH) &= static_cast<uint8_t>(~SCRES);
}

size_t subLink_hello(uint8_t *buf, size_t max)
{
    static const uint8_t ask[] = { 0xFC, 0x1E, 0x02, 0xFE };
    if (!id5100::subSendLocked(ask, sizeof(ask))) {
        note('H', 0, -EIO);
        return 0;
    }

    // The SUB builds the reply in its main loop, then asks (sub_diag's)
    const size_t n = id5100::subReceive(buf, max, 200);
    delayUs(SETTLE_US);
    note('H', 0, 0, static_cast<unsigned>(n));
    return n;
}

void subLink_setTiming(unsigned grant, unsigned gap, int sample)
{
    grantUs = grant ? grant : GRANT_US;
    gapUs = gap;
    sampleReads = (sample < 0) ? SAMPLE_READS : sample;
}

void subLink_trace(bool on)
{
    if (on && (trace == nullptr))
        trace = new (std::nothrow) Event[TRACE];
    tracing = on && (trace != nullptr);
    if (on)
        traced = 0;
}

void subLink_mark(uint8_t what)
{
    note('M', what, 0);
}

namespace
{
void ioMark(void *, uint8_t step)
{
    subLink_mark(step);
}
} // namespace

size_t subLink_traceCount()
{
    return traced;
}

void subLink_traceLine(size_t i, char *out, size_t n)
{
    if ((trace == nullptr) || (i >= traced)) {
        if (n > 0)
            out[0] = '\0';
        return;
    }
    const Event &e = trace[i];
    const uint32_t t0 = trace[0].ms;
    const unsigned scack = (e.pins & SCACK) ? 1 : 0;
    const unsigned scrxd = (e.pins & SCRXD) ? 1 : 0;
    switch (e.kind) {
        case 'P':
            std::snprintf(
                out, n,
                "%5lu ms  > %02X  %s  SCACK hi after %u us, lo after %u us"
                "  SCACK=%u SCRXD=%u\r\n",
                static_cast<unsigned long>(e.ms - t0), e.byte,
                e.result == 0      ? "ok  " :
                e.result == -EBUSY ? "BUSY" :
                                     "NOACK",
                e.a, e.b, scack, scrxd);
            break;
        case 'G':
            std::snprintf(out, n, "%5lu ms  < %02X  SCACK=%u SCRXD=%u\r\n",
                          static_cast<unsigned long>(e.ms - t0), e.byte, scack,
                          scrxd);
            break;
        case 'F':
            std::snprintf(out, n,
                          "%5lu ms  frame [%u] x%02X %s  SCACK=%u SCRXD=%u\r\n",
                          static_cast<unsigned long>(e.ms - t0), e.a, e.byte,
                          e.result == 0 ? "acked" : "NOT ACKED", scack, scrxd);
            break;
        case 'H':
            std::snprintf(
                out, n,
                "%5lu ms  hello FC 1E 02 FE %s, reply %u bytes  SCACK=%u SCRXD=%u\r\n",
                static_cast<unsigned long>(e.ms - t0),
                e.result == 0 ? "acked" : "NOT ACKED", e.a, scack, scrxd);
            break;
        case 'R':
            std::snprintf(out, n, "%5lu ms  SCRES %u ms\r\n",
                          static_cast<unsigned long>(e.ms - t0), e.a);
            break;
        default:
            std::snprintf(out, n, "%5lu ms  -- step %u  SCACK=%u SCRXD=%u\r\n",
                          static_cast<unsigned long>(e.ms - t0), e.byte, scack,
                          scrxd);
            break;
    }
}

bool subLink_take()
{
    if (!id5100::Radio::instance().holdSubLink())
        return false;
    id5100::subLock();
    return true;
}

void subLink_give(bool restarted)
{
    id5100::subUnlock();
    id5100::Radio::instance().releaseSubLink(restarted);
}

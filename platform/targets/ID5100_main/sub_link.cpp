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
#include <cerrno>
#include "sub_link.h"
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

/** Wait up to us for SCACK to read the given level. */
bool waitAck(bool high, unsigned us)
{
    for (unsigned i = 0;; i += 2) {
        if (level(SCACK) == high)
            return true;
        if (i >= us)
            return false;
        delayUs(2);
    }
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

/** Eight clocks with SCTXD held low (the grant); LSB first. */
uint8_t clockIn()
{
    const int loops = subPace();
    const uint32_t psw = irqSave();
    uint8_t b = 0;
    for (int i = 0; i < 8; i++) {
        setBits(SCSCK, false);
        halfBit(loops);
        setBits(SCSCK, true);
        halfBit(loops);
        b = static_cast<uint8_t>((b >> 1) | (level(SCRXD) ? 0x80 : 0));
    }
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

} // namespace

const struct subUpdIo subLinkIo = { ioPut, ioGet, ioMs, nullptr };

int subLink_put(uint8_t b, unsigned waitUs)
{
    if (!waitAck(true, waitUs))
        return -EBUSY;

    setBits(SCTRG, false);
    if (!waitAck(false, waitUs)) {
        // Nothing clocked: the SUB, if it armed late, finds no byte
        setBits(SCTRG, true);
        return -EBUSY;
    }

    clockOut(b);
    setBits(SCTXD | SCTRG, true);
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
    delayUs(GRANT_US);
    *b = clockIn();
    setBits(SCTXD, true);
    delayUs(SETTLE_US);
    return 0;
}

bool subLink_frame(const uint8_t *f, size_t n)
{
    return id5100::subSendLocked(f, n);
}

void subLink_reset(unsigned ms)
{
    setBits(SCRES, false);
    PORT_DDR(PH) |= SCRES;
    delayMs(ms);
    PORT_DDR(PH) &= static_cast<uint8_t>(~SCRES);
}

size_t subLink_hello(uint8_t *buf, size_t max)
{
    static const uint8_t ask[] = { 0xFC, 0x1E, 0x02, 0xFE };
    if (!id5100::subSendLocked(ask, sizeof(ask)))
        return 0;

    // The SUB builds the reply in its main loop, then asks (sub_diag's)
    const size_t n = id5100::subReceive(buf, max, 200);
    delayUs(SETTLE_US);
    return n;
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

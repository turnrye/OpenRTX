/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main unit bit-banged buses, see Id5100Bus.hpp. Pin use and bus
 * timing follow the stock MAIN firmware.
 */
#include "Id5100Bus.hpp"
#include "interfaces/arch_registers.h"
#include "interfaces/delays.h"
#include "M24M02.h"
#include "store.h"
#include <cerrno>
#include <pthread.h>

namespace id5100
{

namespace
{

// Port H: SUB link
constexpr uint8_t SCSCK = 0x01; // PH0 out, idle high
constexpr uint8_t SCTXD = 0x04; // PH2 out, idle high
constexpr uint8_t SCTXS = 0x08; // PH3 out, TX key request
constexpr uint8_t SCTRG = 0x20; // PH5 out, low for a whole frame
constexpr uint8_t SCACK = 0x40; // PH6 in, SUB ready
constexpr uint8_t SCRES = 0x80; // PH7, low holds the SUB in reset

// Shared serial bus
constexpr uint8_t P7_IOEN = 0x10;  // P74
constexpr uint8_t P7_CK = 0x20;    // P75
constexpr uint8_t P7_DATA = 0x40;  // P76
constexpr uint8_t P3_IOSTB = 0x04; // P32
constexpr uint8_t PG_AUSTB = 0x01; // PG0, SC-1445 CSN
constexpr uint8_t PG_AURES = 0x02; // PG1, SC-1445 NRST

// R2A20169 and M61545
constexpr uint8_t P6_DA_STB = 0x08;   // P63
constexpr uint8_t P6_DA_CK = 0x10;    // P64
constexpr uint8_t P6_DA_DATA = 0x20;  // P65
constexpr uint8_t P8_VOL_CK = 0x01;   // P80
constexpr uint8_t P8_VOL_DATA = 0x02; // P81

/** About half a microsecond: keeps every bus at or below 1 Mbit/s. Eight
 *  iterations at stock's 49.152 MHz ICLK, sixteen at 98.304 MHz. */
#ifdef CONFIG_ID5100_ICLK_X8
constexpr int HALF_BIT_LOOPS = 16;
#else
constexpr int HALF_BIT_LOOPS = 8;
#endif

inline void halfBit()
{
    for (volatile int i = 0; i < HALF_BIT_LOOPS; i++)
        ;
}

/** Mask interrupts (PSW.I) for the length of a byte on the SUB link. */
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

inline void setBits(uint8_t port, uint8_t mask, bool on)
{
    if (on)
        PORT_DR(port) |= mask;
    else
        PORT_DR(port) &= static_cast<uint8_t>(~mask);
}

/** Wait up to about 10 ms for SCACK to read the given level. */
bool waitAck(bool level)
{
    for (int i = 0; i < 1000; i++) {
        if (((PORT_PORT(PH) & SCACK) != 0) == level)
            return true;

        delayUs(10);
    }

    return false;
}

constexpr uint8_t SCRXD = 0x02; // PH1 in, SUB data (low = SUB asks to send)

volatile int subHalfLoops = HALF_BIT_LOOPS;
pthread_mutex_t subMutex = PTHREAD_MUTEX_INITIALIZER;
void (*volatile subTrace)(const uint8_t *, size_t, bool) = nullptr;

inline void subHalfBit()
{
    for (volatile int i = 0; i < subHalfLoops; i++)
        ;
}

/** One byte to the SUB, LSB first; the SUB samples on the rising edge. */
void subByte(uint8_t b)
{
    uint32_t psw = irqSave();
    for (int i = 0; i < 8; i++) {
        setBits(PH, SCSCK, false);
        setBits(PH, SCTXD, (b & 1) != 0);
        subHalfBit();
        setBits(PH, SCSCK, true);
        subHalfBit();
        b >>= 1;
    }
    irqRestore(psw);
}

/** One byte from the SUB, LSB first: its TXD changes after the falling
 *  edge, sampled after the rising one (stock FUN_fff01d2f). */
uint8_t subByteIn()
{
    uint8_t b = 0;
    uint32_t psw = irqSave();
    for (int i = 0; i < 8; i++) {
        setBits(PH, SCSCK, false);
        subHalfBit();
        setBits(PH, SCSCK, true);
        subHalfBit();
        b = static_cast<uint8_t>((b >> 1) | ((PORT_PORT(PH) & SCRXD) ? 0x80 : 0));
    }
    irqRestore(psw);
    return b;
}

/** One byte on DATA/CK, MSB first. */
void serialByte(uint8_t b)
{
    for (int i = 0; i < 8; i++) {
        setBits(7, P7_CK, false);
        setBits(7, P7_DATA, (b & 0x80) != 0);
        halfBit();
        setBits(7, P7_CK, true);
        halfBit();
        b <<= 1;
    }
}

bool expanderEnabled = false;

} // namespace

void subRelease()
{
    PORT_DR(PH) = static_cast<uint8_t>((PORT_DR(PH) | SCSCK | SCTXD | SCTRG)
                                       & ~SCTXS);
    PORT_DDR(PH) = static_cast<uint8_t>(
        (PORT_DDR(PH) | SCSCK | SCTXD | SCTXS | SCTRG) & ~SCRES);
}

void subLock()
{
    pthread_mutex_lock(&subMutex);
}

void subUnlock()
{
    pthread_mutex_unlock(&subMutex);
}

bool subSendLocked(const uint8_t *frame, size_t n)
{
    bool ok = false;

    if (waitAck(true)) {
        setBits(PH, SCTRG, false);
        if (waitAck(false)) {
            for (size_t i = 0; i < n; i++)
                subByte(frame[i]);
            ok = true;
        }

        setBits(PH, SCTXD | SCTRG, true);
    }

    void (*hook)(const uint8_t *, size_t, bool) = subTrace;
    if (hook)
        hook(frame, n, ok);

    return ok;
}

bool subSend(const uint8_t *frame, size_t n)
{
    subLock();
    bool ok = subSendLocked(frame, n);
    subUnlock();
    return ok;
}

size_t subReceive(uint8_t *buf, size_t max, unsigned waitMs)
{
    // The SUB asks with SCRXD low, about 1 ms after the frame in stock
    unsigned waited = 0;
    while ((PORT_PORT(PH) & SCRXD) != 0) {
        if (waited >= waitMs * 10)
            return 0;

        delayUs(100);
        waited++;
    }

    // Grant (SCTXD low), 50 us, then bytes until FE (stock FUN_fff5d638)
    setBits(PH, SCTXD, false);
    delayUs(50);
    size_t n = 0;
    while (n < max) {
        uint8_t b = subByteIn();
        buf[n++] = b;
        delayUs(1);
        if (b == 0xFE)
            break;
    }

    setBits(PH, SCTXD, true);
    return n;
}

bool subBurst(const uint8_t *tx, uint8_t *rx, size_t n)
{
    bool ok = false;

    // Port H is shared with SCTXS, keyed from another thread: every
    // read-modify-write here is masked, as subTxKey()'s is
    subLock();
    if (waitAck(true)) {
        uint32_t psw = irqSave();
        setBits(PH, SCTRG, false);
        irqRestore(psw);
        if (waitAck(false)) {
            for (size_t i = 0; i < n; i++) {
                // The SUB's TXD changes after the falling edge, its RXD
                // samples on the rising one (clocked synchronous slave)
                uint8_t out = tx[i], in = 0;
                psw = irqSave();
                for (int b = 0; b < 8; b++) {
                    setBits(PH, SCSCK, false);
                    setBits(PH, SCTXD, (out & 1) != 0);
                    subHalfBit();
                    setBits(PH, SCSCK, true);
                    subHalfBit();
                    in = static_cast<uint8_t>(
                        (in >> 1) | ((PORT_PORT(PH) & SCRXD) ? 0x80 : 0));
                    out >>= 1;
                }
                irqRestore(psw);
                rx[i] = in;
            }
            ok = true;
        }

        psw = irqSave();
        setBits(PH, SCTXD | SCTRG, true);
        irqRestore(psw);
    }

    void (*hook)(const uint8_t *, size_t, bool) = subTrace;
    if (hook)
        hook(tx, n, ok);
    subUnlock();

    return ok;
}

bool subAttention()
{
    return (PORT_PORT(PH) & SCRXD) == 0;
}

void subDryBits(int bits)
{
    // The same port writes as subByte(), each leaving SCSCK and SCTXD as
    // they are (idle high), interrupts masked per byte as there
    while (bits > 0) {
        uint32_t psw = irqSave();
        for (int i = 0; (i < 8) && (bits > 0); i++, bits--) {
            setBits(PH, SCSCK, true);
            setBits(PH, SCTXD, true);
            subHalfBit();
            setBits(PH, SCSCK, true);
            subHalfBit();
        }
        irqRestore(psw);
    }
}

void subSetPace(int loops)
{
    if (loops <= 0)
        loops = HALF_BIT_LOOPS;
    if (loops > 4096)
        loops = 4096;

    subHalfLoops = loops;
}

int subPace()
{
    return subHalfLoops;
}

int subDefaultPace()
{
    return HALF_BIT_LOOPS;
}

void subSetTraceHook(void (*hook)(const uint8_t *frame, size_t n, bool ok))
{
    subTrace = hook;
}

void subTxKey(bool on)
{
    // Masked: the SUB line's thread changes the other port H bits
    uint32_t psw = irqSave();
    setBits(PH, SCTXS, on);
    irqRestore(psw);
}

void expanderLoad(const uint8_t w[3])
{
    for (int i = 0; i < 3; i++)
        serialByte(w[i]);

    setBits(7, P7_CK | P7_DATA, false);
    setBits(3, P3_IOSTB, true);
    halfBit();
    setBits(3, P3_IOSTB, false);

    if (!expanderEnabled) {
        setBits(7, P7_IOEN, true);
        expanderEnabled = true;
    }
}

void sc1445Write(uint8_t reg, uint8_t val)
{
    setBits(7, P7_CK | P7_DATA, false);
    setBits(PG, PG_AUSTB, true);
    halfBit();
    setBits(PG, PG_AUSTB, false);
    serialByte(static_cast<uint8_t>(0x80 | reg));
    serialByte(val);
    setBits(PG, PG_AUSTB, true);
    setBits(7, P7_CK | P7_DATA, false);
}

void sc1445Run(bool run)
{
    setBits(PG, PG_AURES, run);
}

void r2a20169Write(uint8_t ch, uint8_t val)
{
    // 4-bit channel LSB first, then the value MSB first, then a load pulse
    for (int i = 0; i < 12; i++) {
        bool bit = (i < 4) ? ((ch >> i) & 1) : ((val >> (11 - i)) & 1);
        setBits(6, P6_DA_CK, false);
        setBits(6, P6_DA_DATA, bit);
        halfBit();
        setBits(6, P6_DA_CK, true);
        halfBit();
    }

    setBits(6, P6_DA_STB, true);
    halfBit();
    setBits(6, P6_DA_STB, false);
}

void m61545Write(uint8_t a, uint8_t b)
{
    // A[6:0] B[6:0] 0 0 1 1, MSB first within each field
    uint32_t word = (static_cast<uint32_t>(a & 0x7F) << 11)
                  | (static_cast<uint32_t>(b & 0x7F) << 4) | 0x3;
    for (int i = 17; i >= 0; i--) {
        setBits(8, P8_VOL_DATA, false);
        setBits(8, P8_VOL_CK, false);
        setBits(8, P8_VOL_DATA, ((word >> i) & 1) != 0);
        halfBit();
        setBits(8, P8_VOL_CK, true);
        halfBit();
    }

    setBits(8, P8_VOL_CK | P8_VOL_DATA, false);
}

BitI2c::BitI2c(uint8_t port, uint8_t scl, uint8_t sda) :
    port(port), sclMask(static_cast<uint8_t>(1u << scl)),
    sdaMask(static_cast<uint8_t>(1u << sda))
{
}

void BitI2c::init()
{
    PORT_DR(port) &= static_cast<uint8_t>(~sdaMask);  // SDA low when driven
    PORT_DDR(port) &= static_cast<uint8_t>(~sdaMask); // released
    PORT_DR(port) |= sclMask;
    PORT_DDR(port) |= sclMask;
    PORT_ICR(port) |= sdaMask; // input buffer on

    // Bus recovery, as the stock firmware: clock out a stuck slave
    start();
    write(0xFF);
    start();
    stop();
}

void BitI2c::scl(bool high)
{
    setBits(port, sclMask, high);
    delayUs(2);
}

void BitI2c::sda(bool high)
{
    if (high)
        PORT_DDR(port) &= static_cast<uint8_t>(~sdaMask);
    else
        PORT_DDR(port) |= sdaMask;

    delayUs(2);
}

bool BitI2c::sdaIn()
{
    return (PORT_PORT(port) & sdaMask) != 0;
}

void BitI2c::start()
{
    sda(true);
    scl(true);
    sda(false);
    scl(false);
}

void BitI2c::stop()
{
    sda(false);
    scl(true);
    sda(true);
}

bool BitI2c::write(uint8_t b)
{
    for (int i = 0; i < 8; i++) {
        sda((b & 0x80) != 0);
        scl(true);
        scl(false);
        b <<= 1;
    }

    sda(true);
    scl(true);
    bool ack = !sdaIn();
    scl(false);
    return ack;
}

uint8_t BitI2c::read(bool ack)
{
    uint8_t b = 0;
    sda(true);
    for (int i = 0; i < 8; i++) {
        scl(true);
        b = static_cast<uint8_t>((b << 1) | (sdaIn() ? 1 : 0));
        scl(false);
    }

    sda(!ack);
    scl(true);
    scl(false);
    sda(true);
    return b;
}

namespace
{

int bitI2cRead(const struct i2cDevice *dev, const uint8_t addr, void *data,
               const size_t len, const bool stop)
{
    BitI2c *bus = static_cast<BitI2c *>(const_cast<void *>(dev->periph));
    uint8_t *buf = static_cast<uint8_t *>(data);

    bus->start();
    if (!bus->write(static_cast<uint8_t>((addr << 1) | 1))) {
        bus->stop();
        return -EIO;
    }

    for (size_t i = 0; i < len; i++)
        buf[i] = bus->read((i + 1) < len);

    if (stop)
        bus->stop();

    return 0;
}

int bitI2cWrite(const struct i2cDevice *dev, const uint8_t addr,
                const void *data, const size_t len, const bool stop)
{
    BitI2c *bus = static_cast<BitI2c *>(const_cast<void *>(dev->periph));
    const uint8_t *buf = static_cast<const uint8_t *>(data);

    bus->start();
    bool ok = bus->write(static_cast<uint8_t>(addr << 1));
    for (size_t i = 0; ok && (i < len); i++)
        ok = bus->write(buf[i]);

    if (stop || !ok)
        bus->stop();

    return ok ? 0 : -EIO;
}

} // namespace

const struct i2cApi bitI2cApi = { bitI2cRead, bitI2cWrite };

namespace
{

BitI2c eeBus(5, 7, 6); // ECK = P57, ESIO = P56
pthread_mutex_t eeMutex = PTHREAD_MUTEX_INITIALIZER;
bool eeReady = false;

void eeStart(void *ctx)
{
    static_cast<BitI2c *>(ctx)->start();
}
void eeStop(void *ctx)
{
    static_cast<BitI2c *>(ctx)->stop();
}
bool eeWrite(void *ctx, uint8_t b)
{
    return static_cast<BitI2c *>(ctx)->write(b);
}
uint8_t eeRead(void *ctx, bool ack)
{
    return static_cast<BitI2c *>(ctx)->read(ack);
}

// Icom's calibration is the EEPROM's protected range
const m24m02Bus eeOps = {
    eeStart,
    eeStop,
    eeWrite,
    eeRead,
    &eeBus,
    STORE_ICOM_CAL_START,
    STORE_ICOM_CAL_END,
};

/** Take the EEPROM bus, initialising it on first use. */
void eeLock()
{
    pthread_mutex_lock(&eeMutex);
    if (!eeReady) {
        eeBus.init();
        eeReady = true;
    }
}

} // namespace

int eepromRead(uint32_t addr, uint8_t *buf, size_t n)
{
    eeLock();
    int ret = m24m02_read(&eeOps, addr, buf, n);
    pthread_mutex_unlock(&eeMutex);
    return ret;
}

int eepromWrite(uint32_t addr, const uint8_t *buf, size_t n)
{
    eeLock();
    int ret = m24m02_write(&eeOps, addr, buf, n);
    pthread_mutex_unlock(&eeMutex);
    return ret;
}

} // namespace id5100

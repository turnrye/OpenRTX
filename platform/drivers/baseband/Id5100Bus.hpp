/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main unit: the bit-banged buses of the radio section.
 * - SUB CPU link on port H (clocked serial, LSB first, ACK handshake);
 * - shared DATA/CK (P76/P75) to the CD4094 expanders and the SC-1445;
 * - R2A20169 D/A on P63..P65, M61545 volume on P80/P81;
 * - I2C on two port pins (EEPROM on P57/P56, RTC on P35/P36).
 */
#ifndef ID5100_BUS_HPP
#define ID5100_BUS_HPP

#include <cstddef>
#include <cstdint>
#include "peripherals/i2c.h"

namespace id5100
{

/**
 * Release the SUB CPU from reset (PH7 becomes an input, the pull-up wins).
 */
void subRelease();

/**
 * Send one frame to the SUB: wait for SCACK, strobe SCTRG low, clock the
 * bytes LSB first at about 500 kbit/s, strobe SCTRG high.
 *
 * @param frame: encoded frame (FC idx data... FE).
 * @param n: length.
 * @return false if the SUB did not acknowledge within 10 ms.
 */
bool subSend(const uint8_t *frame, size_t n);

/**
 * Hold the SUB link for a sequence that must not interleave with the radio
 * driver's frames (a frame and the reply it asks for). subSend() takes the
 * same lock, so call subSendLocked() inside.
 */
void subLock();
void subUnlock();

/**
 * subSend() for a caller holding subLock().
 */
bool subSendLocked(const uint8_t *frame, size_t n);

/**
 * Read a reply the SUB asked to send (the hello's version string): wait for
 * the SUB's request (SCRXD low), grant it (SCTXD low), clock bytes LSB first
 * until FE, release the grant. Stock FUN_fff5d638 / FUN_fff01d2f.
 *
 * @param buf: reply bytes, FC ... FE as received (escapes left in).
 * @param max: buffer size.
 * @param waitMs: how long to wait for the request.
 * @return bytes read, 0 if the SUB never asked, max if no FE came.
 */
size_t subReceive(uint8_t *buf, size_t max, unsigned waitMs);

/**
 * One burst of the SUB line, to a SUB running OpenRTX (sub-cpu-study.md
 * 6.1): wait for SCACK, strobe SCTRG low, wait for SCACK low, then for each
 * of the n bytes clock eight bits LSB first, sending tx on SCTXD and
 * sampling SCRXD after each rising edge into rx; SCTXD and SCTRG high.
 * The stock frame handshake at the link's pace, both ways at once. Takes
 * the link lock.
 *
 * @param tx: bytes to the SUB.
 * @param rx: filled with the bytes from the SUB.
 * @param n: bytes each way.
 * @return false if the SUB did not acknowledge within 10 ms: nothing moved.
 */
bool subBurst(const uint8_t *tx, uint8_t *rx, size_t n);

/**
 * @return true while the SUB holds SCRXD low: a peer SUB with bytes to
 * send, or a stock SUB asking to send a reply.
 */
bool subAttention();

/**
 * Pace of the SUB link: busy-loop iterations per half bit. Only the SUB link
 * follows it (the other buses keep their own), for margin measurements.
 *
 * @param loops: 1 (fastest) to 4096; 0 restores the default.
 */
void subSetPace(int loops);
int subPace();
int subDefaultPace();

/**
 * Run the SUB link's bit loop for a number of bits with no edge on any line
 * (SCSCK stays high), to time the pace. Call with subLock() held.
 *
 * @param bits: bits to run.
 */
void subDryBits(int bits);

/**
 * Called after every frame subSend() tried, with whether the SUB took it
 * (bring-up trace). nullptr to stop.
 */
void subSetTraceHook(void (*hook)(const uint8_t *frame, size_t n, bool ok));

/**
 * Drive the SUB's TX key request line (SCTXS, PH3).
 *
 * @param on: true to key.
 */
void subTxKey(bool on);

/**
 * Load the three CD4094 bytes (shift order) and latch them; the first call
 * also enables the expander outputs.
 *
 * @param w: bytes in shift order.
 */
void expanderLoad(const uint8_t w[3]);

/**
 * Write one SC-1445 register.
 *
 * @param reg: register, 0x00..0x14.
 * @param val: value.
 */
void sc1445Write(uint8_t reg, uint8_t val);

/**
 * Hold or release the SC-1445 reset (AURES, PG1).
 *
 * @param run: true to release.
 */
void sc1445Run(bool run);

/**
 * Write one R2A20169 D/A channel.
 *
 * @param ch: channel, 1..12.
 * @param val: value.
 */
void r2a20169Write(uint8_t ch, uint8_t val);

/**
 * Set both M61545 attenuators (0 = loudest, 127 = mute).
 *
 * @param a: band A code.
 * @param b: band B code.
 */
void m61545Write(uint8_t a, uint8_t b);

/**
 * Bit-banged I2C master on one port: SCL push-pull, SDA open drain through
 * the direction register.
 */
class BitI2c
{
public:
    /**
     * @param port: port number (0..17).
     * @param scl: SCL bit.
     * @param sda: SDA bit.
     */
    BitI2c(uint8_t port, uint8_t scl, uint8_t sda);

    void init();
    void start();
    void stop();

    /**
     * @param b: byte, MSB first.
     * @return true if the slave acknowledged.
     */
    bool write(uint8_t b);

    /**
     * @param ack: acknowledge (more bytes follow).
     * @return byte, MSB first.
     */
    uint8_t read(bool ack);

private:
    void scl(bool high);
    void sda(bool high);
    bool sdaIn();

    uint8_t port, sclMask, sdaMask;
};

/**
 * The I2C driver of a BitI2c: an i2cDevice with this driver has a BitI2c as
 * its periph, set up with BitI2c::init() before the first transfer. A
 * transfer whose address or a written byte is not acknowledged ends with a
 * stop and returns -EIO.
 */
extern const struct i2cApi bitI2cApi;

/**
 * Read the M24M02 EEPROM (IC301). Thread safe.
 *
 * @param addr: byte address, 18 bits.
 * @param buf: destination.
 * @param n: count.
 * @return 0 on success, negative errno code on failure.
 */
int eepromRead(uint32_t addr, uint8_t *buf, size_t n);

/**
 * Write the M24M02 EEPROM (IC301). Thread safe. Icom's calibration
 * (0x3FB00-0x3FFFF) is refused by the driver, its protected range, see
 * store.h.
 *
 * @param addr: byte address, 18 bits.
 * @param buf: data.
 * @param n: count.
 * @return 0 on success, -EPERM inside the calibration, -EIO on no answer.
 */
int eepromWrite(uint32_t addr, const uint8_t *buf, size_t n);

} // namespace id5100

#endif // ID5100_BUS_HPP

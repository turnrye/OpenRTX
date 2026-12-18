/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * One byte from the SUB, clocked in by the main (SCSCK), for a byte the SUB
 * sends from its SCI3_2 in clocked synchronous mode with the external
 * clock. Portable: the port is a template argument, so the host test runs
 * it against a model of the SUB's transmitter.
 *
 * Why the bit is read in the clock's low half (bench, 2026-12-18: every
 * byte from Icom's loader read with bit 7 set, 55 as D5, "ERROR" as C5 D2
 * D2 CF D2): the SCI3 puts each bit on TXD after a falling edge of the
 * clock, and checks TDRE "at the timing for sending the MSB" (HM 21.4.3,
 * 4-6): with no next byte, TEND is set as bit 7 starts. Icom's loader
 * (0x11F0) polls TEND and then clears TE, which takes TXD back to its idle
 * high a few tenths of a microsecond into bit 7. A byte read after the
 * rising edge at a slow pace sees that idle level. The stock main reads
 * about 0.3 us after the falling edge (FUN_fff01d2f at its fast pace); here
 * the bit is read a set number of port reads after the falling edge,
 * whatever the pace, then the clock rises. The application's hello is sent
 * by DTC, byte after byte, and its last byte (FE) has bit 7 set: it never
 * showed this.
 */
#ifndef ID5100_SUB_BITS_HPP
#define ID5100_SUB_BITS_HPP

#include <cstdint>

namespace id5100
{

/**
 * Clock one byte in, LSB first: SCSCK low, sampleReads reads of the port
 * (time for the SUB to put the bit out, about 50 ns), the bit read, the rest
 * of the low half, SCSCK high, the high half.
 *
 * Port: void sck(bool high); bool rxd(); void half() (half a bit at the
 * link's pace).
 *
 * @param port: the port.
 * @param sampleReads: port reads to wait after the falling edge.
 * @return the byte.
 */
template <class Port>
uint8_t subReadByte(Port &port, int sampleReads)
{
    uint8_t b = 0;
    for (int i = 0; i < 8; i++) {
        port.sck(false);
        for (int r = 0; r < sampleReads; r++)
            (void)port.rxd();
        const bool bit = port.rxd();
        port.half();
        port.sck(true);
        port.half();
        b = static_cast<uint8_t>((b >> 1) | (bit ? 0x80 : 0));
    }
    return b;
}

} // namespace id5100

#endif // ID5100_SUB_BITS_HPP

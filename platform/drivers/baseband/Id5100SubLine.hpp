/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main unit: its end of the "SUB line" to a SUB running OpenRTX
 * (sub-cpu-study.md 6.1). The main is the clock master: it clocks duplex
 * bursts of BURST bytes on the stock wires (SCTRG low for the burst, SCACK
 * low while the SUB takes it, SCTXD out and SCRXD in on each clock, LSB
 * first) whenever it has bytes for the SUB or the SUB holds SCRXD low. The
 * bytes are rtxlink frames; the SUB pads its blocks with 0x00, which the
 * frame decoder skips, and so does this end.
 *
 * A chardev over the line, with the wire given as functions, so the logic
 * runs on a computer too (Id5100SubWire.cpp is the RX610's wire).
 */
#ifndef ID5100_SUBLINE_HPP
#define ID5100_SUBLINE_HPP

#include "interfaces/chardev.h"
#include <cstddef>
#include <cstdint>
#include <pthread.h>

namespace id5100
{

class SubLine
{
public:
    static constexpr size_t BURST = 32;  ///< Bytes each way per burst
    static constexpr size_t QUEUE = 512; ///< Bytes each way buffered

    /**
     * The wire.
     */
    struct Wire {
        /**
         * Clock one burst: tx out, rx in.
         *
         * @return false if the SUB did not take it (no SCACK): nothing
         * moved.
         */
        bool (*burst)(const uint8_t *tx, uint8_t *rx, size_t n);

        /** @return true while the SUB holds SCRXD low: bytes wait. */
        bool (*attention)();
    };

    explicit SubLine(const Wire &wire);

    /** @return the chardev reading and writing the line. */
    const struct chardev *dev() const
    {
        return &cdev;
    }

    /**
     * Clock the bursts due: while bytes wait either way, at most a number.
     *
     * @param maxBursts: most bursts this call.
     * @return bursts clocked.
     */
    unsigned poll(unsigned maxBursts);

    /** Drop what is queued both ways (the SUB restarted). */
    void flush();

    unsigned bursts() const
    {
        return nBursts;
    }
    unsigned failed() const
    {
        return nFailed;
    }

    /** chardev entry points. */
    ssize_t write(const uint8_t *buf, size_t len);
    ssize_t read(uint8_t *buf, size_t len);

private:
    const Wire wire;
    const struct chardev cdev;
    pthread_mutex_t mutex;
    uint8_t txq[QUEUE];
    uint8_t rxq[QUEUE];
    size_t txHead = 0, txCount = 0;
    size_t rxHead = 0, rxCount = 0;
    unsigned nBursts = 0;
    unsigned nFailed = 0;
};

} // namespace id5100

#endif // ID5100_SUBLINE_HPP

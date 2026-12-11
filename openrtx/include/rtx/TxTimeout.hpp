/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TXTIMEOUT_H
#define TXTIMEOUT_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstdint>

/**
 * Transmit timeout, the same for every operating mode: it times a
 * transmission from its start and, once the limit is reached, withdraws the
 * PTT until it is released. The operating mode then ends the transmission as
 * it does on a release, with its own terminator.
 */
class TxTimeout
{
public:
    /**
     * Constructor.
     */
    TxTimeout();

    /**
     * Destructor.
     */
    ~TxTimeout();

    /**
     * Follow the PTT and the transmitter, once per rtx step.
     *
     * @param now: current time, in milliseconds.
     * @param ptt: the PTT is pressed, on the radio or by a remote controller.
     * @param transmitting: the operating mode transmits.
     * @param limit: transmit timeout in milliseconds, 0 for none.
     * @return true at the step the transmission runs into the timeout.
     */
    bool update(const long long now, const bool ptt, const bool transmitting,
                const uint32_t limit);

    /**
     * Get whether the PTT is withdrawn.
     *
     * @return true from the timeout until the PTT is released.
     */
    bool expired() const
    {
        return timedOut;
    }

    /**
     * Get how long the transmission being timed may still last.
     *
     * @param now: current time, in milliseconds.
     * @param limit: transmit timeout in milliseconds, 0 for none.
     * @return milliseconds left, 0 when no transmission is timed or with no
     * timeout.
     */
    uint32_t remaining(const long long now, const uint32_t limit) const;

private:
    long long start; ///< When the transmission started
    bool timing;     ///< A transmission is being timed
    bool timedOut;   ///< The transmission ran into the timeout
};

#endif // TXTIMEOUT_H

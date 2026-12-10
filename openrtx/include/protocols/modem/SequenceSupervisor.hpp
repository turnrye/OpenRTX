/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MODEM_SEQUENCE_SUPERVISOR_H
#define MODEM_SEQUENCE_SUPERVISOR_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "protocols/modem/ModemProfile.hpp"
#include <cstdint>

namespace Modem
{

/**
 * When a sequence detector forgets the signal and when it drops what its
 * table learnt, the same for every demodulator that runs one:
 *
 * - a retune or a new start resets it and reloads its calibration;
 * - a lost lock reloads the calibration: what was learnt of a signal that
 *   is gone is not for the next one;
 * - a lock the mode has not confirmed with signalOk() for 1.5 s is a lock
 *   on something else, or at a wrong timing: the caller drops it, which
 *   reloads the calibration;
 * - a signal of bursts keeps what the table learnt from burst to burst: it
 *   takes many bursts to learn a transmitter, and the first ones after a
 *   pause, which set up a call or carry a message, cannot wait for it.
 *   After a given number of bursts in a row without signalOk(), of another
 *   station or of noise taken for bursts, the calibration is reloaded.
 *
 * The time without signalOk() is counted in whatever unit the caller
 * counts, symbols or samples, given at init.
 *
 * The methods are a few lines each and run on the receive path, so they
 * are defined here: a target without a sequence detector links none of it.
 */
class SequenceSupervisor
{
public:
    /**
     * Constructor.
     */
    SequenceSupervisor() :
        ops(nullptr), ctx(nullptr), limit(0), quiet(0), bursts(0), unproven(0)
    {
    }

    /**
     * Destructor.
     */
    ~SequenceSupervisor()
    {
    }

    /**
     * Attach a sequence detector.
     *
     * @param ops: the hooks of the detector.
     * @param ctx: the detector, given to every hook.
     * @param rate: units of elapse() per second.
     * @param bursts: bursts in a row without signalOk() burst() lets the
     * table learn from; zero reloads it on every burst.
     */
    void init(const struct seqdet_ops &ops, void *ctx, const uint32_t rate,
              const uint16_t bursts = 0)
    {
        this->ops = &ops;
        this->ctx = ctx;
        limit = (QUIET_SECONDS_X2 * rate) / 2;
        quiet = 0;
        this->bursts = bursts;
        unproven = 0;
    }

    /**
     * A retune or a new start: reset the detector and reload its table.
     */
    void reset()
    {
        ops->reset(ctx);
        ops->reload(ctx);
        quiet = 0;
        unproven = 0;
    }

    /**
     * The lock is lost: reload the table.
     */
    void unlock()
    {
        ops->reload(ctx);
        quiet = 0;
    }

    /**
     * The mode decoded something: the signal is good.
     */
    void signalOk()
    {
        quiet = 0;
        unproven = 0;
    }

    /**
     * A burst begins: reload the table when too many bursts in a row went
     * without signalOk().
     */
    void burst()
    {
        if (++unproven <= bursts)
            return;

        unproven = 0;
        ops->reload(ctx);
    }

    /**
     * Count time under a lock.
     *
     * @param count: units elapsed since the last call.
     * @return true when the mode has not called signalOk() for too long:
     * the caller drops the lock.
     */
    bool elapse(const uint32_t count)
    {
        quiet += count;
        return quiet > limit;
    }

    /**
     * Run the detector on the observations of a symbol.
     *
     * @param first: observation over the first half of the symbol.
     * @param second: observation over the second half.
     * @param out: the symbol the detector decided, when it did.
     * @return true when out was written.
     */
    bool step(const int16_t first, const int16_t second, struct mlseSymbol &out)
    {
        return ops->step(ctx, first, second, &out);
    }

private:
    // 1.5 s without signalOk(), doubled to stay in integers
    static constexpr uint32_t QUIET_SECONDS_X2 = 3;

    const struct seqdet_ops *ops; ///< Hooks of the detector.
    void *ctx;                    ///< The detector.
    uint32_t limit;               ///< Units without signalOk() allowed.
    uint32_t quiet;               ///< Units since signalOk().
    uint16_t bursts;              ///< Bursts without signalOk() allowed.
    uint16_t unproven;            ///< Bursts since signalOk().
};

} // namespace Modem

#endif // MODEM_SEQUENCE_SUPERVISOR_H

/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TETRA_RECEIVER_H
#define TETRA_RECEIVER_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <tetra/tetra.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include "calibration/calibInfo_DQPSK.h"
#include "protocols/modem/DqpskDemodulator.hpp"

namespace TETRA
{

/**
 * What the receiver listens to.
 */
enum class Mode : uint8_t {
    TMO, ///< Trunked mode: the downlink of a base station.
    DMO, ///< Direct mode: the bursts of other radios.
};

/**
 * TETRA receiver: the baseband of the radio in, the events of libtetra out.
 * It joins the demodulator of the modem layer to the layer 2 and 3 of
 * libtetra, for one of the two modes at a time, and knows nothing of what
 * the events are used for.
 *
 * libtetra is by Wojciech Kaczmarski SP5WWP. Its air interface encryption
 * is not part of this build: encrypted traffic is reported as such and
 * nothing more.
 */
class Receiver
{
public:
    /**
     * Constructor.
     */
    Receiver();

    /**
     * Destructor.
     */
    ~Receiver();

    /**
     * Allocate the receiver and start it.
     *
     * @param mode: trunked or direct mode.
     * @param config: identities and callbacks, as libtetra takes them. The
     * groups are copied, at most MAX_GROUPS of them.
     * @param calibration: of the radio's receive path.
     */
    void init(const Mode mode, const struct tetra_rx_config &config,
              const struct dqpskCalibration &calibration);

    /**
     * Stop the receiver and free its memory.
     */
    void terminate();

    /**
     * Change one of the groups given to init() while the receiver runs.
     *
     * @param index: place of the group among those given.
     * @param ssi: the group, or a value no group has to leave it empty.
     */
    void setGroup(const uint8_t index, const uint32_t ssi)
    {
        groups[index] = ssi;
    }

    /**
     * Start again on a signal that has nothing to do with the last one, as
     * after a change of channel. What was learnt of the radio is kept.
     */
    void restart();

    /**
     * Process a block of baseband samples. The callbacks of the
     * configuration are called from here.
     *
     * @param in: samples at SAMPLE_RATE.
     * @param len: number of samples, BLOCK_MAX at most.
     */
    void process(const int16_t *in, const size_t len);

    /**
     * Select the time slots that are decoded, in trunked mode.
     *
     * @param mask: TETRA_TS1 to TETRA_TS4 combined.
     */
    void setSlots(const uint8_t mask);

    /**
     * @return true while the frame structure of a signal is followed.
     */
    bool locked() const;

    /**
     * @return true while the demodulator detects symbols.
     */
    bool detecting() const
    {
        return demodulator.locked();
    }

    /**
     * @return blocks received with a good checksum since init() or
     * restart(). It wraps.
     */
    uint32_t blocks() const;

    /**
     * Blocks of one logical channel of a downlink since init() or
     * restart(), which tell signalling that fails while the lock holds.
     * In direct mode the synchronisation block is that of the sync burst
     * and there is no access assignment. Both counts wrap.
     *
     * @param channel: the logical channel.
     * @param good: blocks whose checksum passed.
     * @param bad: blocks whose checksum failed.
     */
    void channelBlocks(const enum tetra_tmo_channel channel, uint32_t &good,
                       uint32_t &bad) const;

    /**
     * The time slot being received: of the downlink in trunked mode, the
     * time base of the uplink; of the master heard in direct mode, the time
     * base of a station that answers it.
     *
     * @param time: number of the slot.
     * @param ago: samples at SAMPLE_RATE between the start of that slot
     * and the end of the last block given to process().
     * @return false while the frame structure is not followed.
     */
    bool slotTime(struct tetra_time &time, int32_t &ago) const;

    /**
     * @return the cell received in trunked mode, or nullptr.
     */
    const struct tetra_cell *cell() const;

    /**
     * Get the carrier offset of the signal, once per measurement.
     *
     * @param hz: the offset, positive when the signal is above the
     * frequency the receiver is tuned to.
     * @return true if hz is a new measurement.
     */
    bool carrierOffset(int32_t &hz)
    {
        return demodulator.carrierOffset(hz);
    }

    /**
     * @return mean of the baseband, as a deviation in Hz: the carrier
     * offset and the bias of the FM detector together.
     */
    int32_t meanHz() const
    {
        return demodulator.meanHz();
    }

    /**
     * @return symbol timing of the demodulator, in samples of its front
     * end modulo a symbol.
     */
    uint8_t timingPhase() const
    {
        return demodulator.timingPhase();
    }

    /**
     * @return how badly the symbols fit, see DqpskDemodulator::residual().
     */
    uint32_t residual() const
    {
        return demodulator.residual();
    }

    /**
     * @return times the demodulator found a signal or a burst.
     */
    uint32_t acquisitions() const
    {
        return demodulator.acquisitions();
    }

    static constexpr uint32_t SAMPLE_RATE =
        Modem::DqpskDemodulator::SAMPLE_RATE;
    static constexpr size_t BLOCK_MAX = 1440; ///< Samples per process().
    static constexpr uint8_t MAX_GROUPS = 16; ///< Group identities kept.

private:
    /**
     * Start libtetra's receiver of the mode from nothing.
     */
    void startStack();

    /// Samples the signal takes through the receiver ahead of the
    /// demodulator: with the model of the CS7000-PLUS front end.
    static constexpr int32_t FRONT_DELAY = 15;
    static constexpr size_t SOFT_MAX =
        Modem::DqpskDemodulator::softCapacity(BLOCK_MAX);

    Modem::DqpskDemodulator demodulator;      ///< Baseband to soft bits.
    std::unique_ptr<struct tetra_tmo_rx> tmo; ///< Trunked mode stack.
    std::unique_ptr<struct tetra_dmo_rx> dmo; ///< Direct mode stack.
    std::unique_ptr<int8_t[]> soft;           ///< Soft bits of a block.
    struct tetra_rx_config config;            ///< Identities, callbacks.
    std::array<uint32_t, MAX_GROUPS> groups;  ///< Our group identities.
    uint32_t seenBlocks;                      ///< Count the demodulator
                                              ///< was told of.
    Mode mode;                                ///< Mode received.
};

} /* TETRA */

#endif /* TETRA_RECEIVER_H */

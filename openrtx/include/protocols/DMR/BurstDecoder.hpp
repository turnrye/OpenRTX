/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_BURST_DECODER_H
#define DMR_BURST_DECODER_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "protocols/DMR/Burst.h"
#include "protocols/DMR/Constants.hpp"
#include <array>
#include <cstddef>
#include <cstdint>

namespace DMR
{

/**
 * What a demodulator found in the centre of a burst.
 */
enum class SyncKind : uint8_t {
    NONE,  ///< No sync: a burst at the place of the last one, frames on.
    VOICE, ///< A voice sync: voice burst A.
    DATA,  ///< A data sync: a data or control burst.
};

/**
 * The data link layer of the software baseband, receiving: turns the bits of
 * a demodulated burst into the received burst the layers above take
 * (protocols/DMR/Burst.h), with what a DMR chip such as the HR_C6000 decodes
 * in silicon: the slot type and the content of a data burst, error
 * correction and checksum removed, the EMB of a voice burst and the embedded
 * link control its superframe carries, put together from bursts B to E. A
 * voice payload is not decoded here: it stays in the bits for whoever plays
 * it.
 */
class BurstDecoder
{
public:
    /// Most received bursts a demodulated burst gives: a voice burst E and
    /// the embedded link control it completes.
    static constexpr size_t MAX_BURSTS = 2;

    /**
     * Constructor.
     */
    BurstDecoder();

    /**
     * Destructor.
     */
    ~BurstDecoder();

    /**
     * Forget the superframe being followed, for a new transmission.
     */
    void reset();

    /**
     * Decode a demodulated burst.
     *
     * @param bits: the burst, BURST_BYTES octets.
     * @param sync: what the demodulator found in its centre.
     * @param source: who sent the sync, as the demodulator looks for it.
     * @param slot: timeslot, 1 or 2, or DMR_SLOT_UNKNOWN.
     * @param locked: the demodulator was locked to the transmission.
     * @param out: the received bursts.
     * @return how many received bursts were written to out, none for a
     * burst without a sync that does not follow a voice burst.
     */
    size_t decode(const uint8_t *bits, const SyncKind sync,
                  const enum dmrSyncSource source, const uint8_t slot,
                  const bool locked,
                  std::array<struct dmrBurst, MAX_BURSTS> &out);

private:
    /**
     * Decode a data or control burst.
     */
    void decodeData(const uint8_t *bits, struct dmrBurst &burst);

    /**
     * Decode a voice burst B to F and take its fragment of the embedded
     * link control.
     *
     * @return true if the fragment completed an embedded link control,
     * written to lc.
     */
    bool decodeVoice(const uint8_t *bits, struct dmrBurst &burst);

    /**
     * Take a fragment of the embedded link control.
     *
     * @return true if it completed one, written to lc.
     */
    bool takeFragment(const uint8_t lcss, const uint8_t *fragment);

    static constexpr size_t FRAGMENTS = 4;         ///< Bursts B to E.
    static constexpr size_t NO_VOICE = 0xFF;       ///< Not in a superframe.
    static constexpr size_t SUPERFRAME_BURSTS = 6; ///< Bursts A to F.

    std::array<uint8_t, FRAGMENTS * EMBEDDED_BYTES> fragments; ///< B to E.
    std::array<uint8_t, LC_BYTES> lc; ///< Last embedded LC completed.
    size_t voiceIndex; ///< Burst of the superframe, 0 for A, or NO_VOICE.
    size_t taken;      ///< Fragments taken in order so far.
};

} // namespace DMR

#endif // DMR_BURST_DECODER_H

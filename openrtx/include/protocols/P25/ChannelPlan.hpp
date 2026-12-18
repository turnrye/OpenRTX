/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_CHANNEL_PLAN_H
#define P25_CHANNEL_PLAN_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "core/datatypes.h"
#include "protocols/P25/Tsbk.hpp"
#include <array>
#include <cstddef>
#include <cstdint>

namespace P25
{

/**
 * The channel plan of a trunked site: the channel identifiers it
 * broadcasts, which turn the 16-bit channels of the grants into
 * frequencies. A channel is a 4-bit identifier and a 12-bit channel
 * number; its outbound frequency is the base of its identifier plus the
 * number times the spacing, the inbound one adds the transmit offset.
 *
 * Only FDMA identifiers give a channel to follow: a TDMA identifier
 * belongs to Phase 2 voice, which is not received.
 */
class ChannelPlan
{
public:
    /**
     * Constructor.
     */
    ChannelPlan();

    /**
     * Destructor.
     */
    ~ChannelPlan();

    /**
     * Forget every identifier.
     */
    void reset();

    /**
     * Learn an identifier, or update it.
     *
     * @param id: the identifier, from an identifier update.
     */
    void update(const Tsbk::Identifier &id);

    /**
     * Compute the frequencies of a channel.
     *
     * @param channel: the channel, identifier and number.
     * @param rx: outbound frequency, what a subscriber receives, in Hz.
     * @param tx: inbound frequency, what a subscriber transmits, in Hz.
     * @return 0 on success, -ENOENT if the identifier is not known yet,
     * -ENOTSUP for a TDMA identifier, -ERANGE for a frequency out of range.
     */
    int frequency(const uint16_t channel, freq_t &rx, freq_t &tx) const;

    /**
     * @param iden: an identifier, 0 to 15.
     * @return true if the identifier is known.
     */
    bool known(const uint8_t iden) const;

    /**
     * @return the number of identifiers known.
     */
    size_t count() const;

    /**
     * @param channel: a channel.
     * @return its identifier.
     */
    static uint8_t iden(const uint16_t channel)
    {
        return channel >> NUMBER_BITS;
    }

    /// Identifiers in a plan.
    static constexpr size_t IDENTIFIERS = 16;

private:
    /**
     * A channel identifier.
     */
    struct Entry {
        uint32_t base;    ///< Base frequency, in Hz.
        int32_t txOffset; ///< Inbound offset, in Hz.
        uint32_t spacing; ///< Channel spacing, in Hz.
        bool valid;       ///< The identifier is known.
        bool tdma;        ///< A TDMA identifier.
    };

    /// Bits of the channel number in a channel.
    static constexpr unsigned NUMBER_BITS = 12;
    /// Channel number mask.
    static constexpr uint16_t NUMBER_MASK = 0x0FFF;

    std::array<Entry, IDENTIFIERS> entries; ///< Identifiers, by value.
};

} // namespace P25

#endif // P25_CHANNEL_PLAN_H

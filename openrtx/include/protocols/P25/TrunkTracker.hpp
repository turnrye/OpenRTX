/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_TRUNK_TRACKER_H
#define P25_TRUNK_TRACKER_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "core/datatypes.h"
#include "protocols/P25/ChannelPlan.hpp"
#include "protocols/P25/SiteInfo.hpp"
#include "protocols/P25/Tsbk.hpp"
#include <cstddef>
#include <cstdint>

namespace P25
{

/**
 * The receive side of P25 Phase 1 trunking: what a subscriber learns from
 * a control channel. Each signalling block received is decoded and
 * folded into the site, its channel plan and the activity seen on it.
 *
 * The tracker makes no radio call and reads no clock: the time is given
 * with each input, so that it can be run, and tested, without a radio.
 */
class TrunkTracker
{
public:
    /**
     * A voice call granted on the control channel.
     */
    struct Call {
        uint32_t target;              ///< Talkgroup, or the unit called.
        uint32_t source;              ///< Source unit, 0 when not given.
        freq_t frequency;             ///< Outbound frequency, 0 when unknown.
        uint16_t channel;             ///< Channel, identifier and number.
        Tsbk::ServiceOptions options; ///< Service options, if known.
        bool group;                   ///< A group call, not unit to unit.
    };

    /**
     * Counters since the last reset.
     */
    struct Counters {
        uint32_t blocks;  ///< Signalling blocks received, CRC valid.
        uint32_t decoded; ///< ... of a message decoded.
        uint32_t grants;  ///< Voice grants and grant updates.
        uint32_t syncs;   ///< Network times received.
    };

    /**
     * Constructor.
     */
    TrunkTracker();

    /**
     * Destructor.
     */
    ~TrunkTracker();

    /**
     * Forget the site, its channel plan and the counters.
     */
    void reset();

    /**
     * Take a signalling block received on the control channel.
     *
     * @param octets: the block, Trellis::DATA_BYTES octets, its CRC valid.
     * @param nac: NAC of the data unit that carried it.
     * @param now: time of reception, in milliseconds.
     */
    void controlBlock(const uint8_t *octets, const uint16_t nac,
                      const uint32_t now);

    /**
     * @return what the control channel told about its site.
     */
    const SiteInfo &site() const
    {
        return siteInfo;
    }

    /**
     * @return the channel plan of the site.
     */
    const ChannelPlan &plan() const
    {
        return channelPlan;
    }

    /**
     * @return the last voice grant or grant update seen.
     */
    const Call &lastGrant() const
    {
        return grantSeen;
    }

    /**
     * @return the counters.
     */
    const Counters &counters() const
    {
        return count;
    }

private:
    /**
     * Fold a broadcast into the site.
     *
     * @param tsbk: the block, decoded.
     */
    void learnSite(const Tsbk &tsbk);

    /**
     * Note a voice grant, or one call of a grant update.
     *
     * @param call: the call, its frequency not set yet.
     */
    void noteGrant(Call &call);

    /**
     * Keep a secondary control channel, once.
     *
     * @param channel: the channel.
     */
    void addAlternate(const uint16_t channel);

    Tsbk tsbk;               ///< Block being decoded.
    ChannelPlan channelPlan; ///< Channel plan of the site.
    SiteInfo siteInfo;       ///< The site.
    Call grantSeen;          ///< Last voice grant seen.
    Counters count;          ///< Counters.
};

} // namespace P25

#endif // P25_TRUNK_TRACKER_H

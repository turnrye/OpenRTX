/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/TrunkTracker.hpp"
#include <cstring>

using namespace P25;

TrunkTracker::TrunkTracker()
{
    reset();
}

TrunkTracker::~TrunkTracker()
{
}

void TrunkTracker::reset()
{
    channelPlan.reset();
    memset(&siteInfo, 0, sizeof(siteInfo));
    memset(&grantSeen, 0, sizeof(grantSeen));
    memset(&count, 0, sizeof(count));
}

void TrunkTracker::controlBlock(const uint8_t *octets, const uint16_t nac,
                                const uint32_t now)
{
    (void)now;

    count.blocks += 1;
    siteInfo.nac = nac;
    if (tsbk.decode(octets) == false)
        return;

    count.decoded += 1;

    Call call = {};
    switch (tsbk.kind()) {
        case Tsbk::Kind::GROUP_GRANT:
        case Tsbk::Kind::UNIT_GRANT: {
            const Tsbk::Grant &g = tsbk.grant();
            call.target = g.target;
            call.source = g.source;
            call.channel = g.channel;
            call.options = g.options;
            call.group = (tsbk.kind() == Tsbk::Kind::GROUP_GRANT);
            noteGrant(call);
        } break;

        case Tsbk::Kind::GROUP_UPDATE: {
            const Tsbk::GroupUpdate &u = tsbk.update();
            for (size_t i = 0; i < u.count; i++) {
                call.target = u.group[i];
                call.channel = u.channel[i];
                call.options = u.options;
                call.group = true;
                noteGrant(call);
            }
        } break;

        case Tsbk::Kind::IDENTIFIER:
            channelPlan.update(tsbk.identifier());
            break;

        default:
            learnSite(tsbk);
            break;
    }
}

void TrunkTracker::noteGrant(Call &call)
{
    freq_t tx;
    if (channelPlan.frequency(call.channel, call.frequency, tx) != 0)
        call.frequency = 0;

    count.grants += 1;
    grantSeen = call;
}

void TrunkTracker::learnSite(const Tsbk &tsbk)
{
    switch (tsbk.kind()) {
        case Tsbk::Kind::NETWORK_STATUS: {
            const Tsbk::Status &st = tsbk.status();
            siteInfo.wacn = st.wacn;
            siteInfo.sysId = st.sysId;
            siteInfo.lra = st.lra;
            siteInfo.ssc = st.ssc;
            siteInfo.channel = st.channel;
            siteInfo.networkKnown = 1;
        } break;

        case Tsbk::Kind::RFSS_STATUS: {
            const Tsbk::Status &st = tsbk.status();
            siteInfo.sysId = st.sysId;
            siteInfo.rfss = st.rfss;
            siteInfo.site = st.site;
            siteInfo.lra = st.lra;
            siteInfo.ssc = st.ssc;
            siteInfo.channel = st.channel;
            siteInfo.siteKnown = 1;
        } break;

        case Tsbk::Kind::SECONDARY_CC: {
            const Tsbk::Secondary &sc = tsbk.secondary();
            for (size_t i = 0; i < sc.count; i++)
                addAlternate(sc.channel[i]);
        } break;

        case Tsbk::Kind::SYNC:
            if (tsbk.sync().valid) {
                siteInfo.time = tsbk.sync();
                count.syncs += 1;
            }
            break;

        default:
            break;
    }
}

void TrunkTracker::addAlternate(const uint16_t channel)
{
    for (size_t i = 0; i < siteInfo.alternateCount; i++) {
        if (siteInfo.alternates[i] == channel)
            return;
    }

    if (siteInfo.alternateCount < siteInfo.alternates.size()) {
        siteInfo.alternates[siteInfo.alternateCount] = channel;
        siteInfo.alternateCount += 1;
    }
}

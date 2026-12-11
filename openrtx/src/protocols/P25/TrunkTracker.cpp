/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/TrunkTracker.hpp"
#include "protocols/P25/modem/Nid.hpp"
#include <cstring>

using namespace P25;

/**
 * Tell whether a time has come, across the wrap of the millisecond count.
 */
static bool reached(const uint32_t now, const uint32_t time)
{
    return static_cast<int32_t>(now - time) >= 0;
}

TrunkTracker::TrunkTracker()
{
    memset(&config, 0, sizeof(config));
    reset();
}

TrunkTracker::~TrunkTracker()
{
}

void TrunkTracker::reset()
{
    channelPlan.reset();
    memset(&siteInfo, 0, sizeof(siteInfo));
    memset(skips.data(), 0, sizeof(skips));
    memset(ciphers.data(), 0, sizeof(ciphers));
    memset(&grantSeen, 0, sizeof(grantSeen));
    memset(&callFollowed, 0, sizeof(callFollowed));
    memset(&count, 0, sizeof(count));
    tunedAt = 0;
    heardAt = 0;
    tuneTo = 0;
    nextCipher = 0;
    nextSkip = 0;
    trackerState = State::CONTROL;
    trustClear = false;
    voiceHeard = false;
}

void TrunkTracker::configure(const Config &cfg)
{
    const bool newSite = (cfg.control != config.control);
    config = cfg;

    if (newSite) {
        reset();
        return;
    }

    // Following turned off: back to the control channel
    if ((config.follow == false) && (trackerState != State::CONTROL))
        release(0, 0, false);
}

void TrunkTracker::controlBlock(const uint8_t *octets, const uint16_t nac,
                                const uint32_t now)
{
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
            call.group = (tsbk.kind() == Tsbk::Kind::GROUP_GRANT);
            call.options = g.options;
            call.optionsKnown = call.group;
            noteGrant(call, g.update, now);
        } break;

        case Tsbk::Kind::GROUP_UPDATE: {
            const Tsbk::GroupUpdate &u = tsbk.update();
            for (size_t i = 0; i < u.count; i++) {
                call.target = u.group[i];
                call.channel = u.channel[i];
                call.group = true;
                call.options = u.options;
                call.optionsKnown = u.explicitOptions;
                noteGrant(call, true, now);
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

void TrunkTracker::noteGrant(Call &call, const bool update, const uint32_t now)
{
    freq_t tx;
    if (channelPlan.frequency(call.channel, call.frequency, tx) != 0)
        call.frequency = 0;

    count.grants += 1;
    grantSeen = call;

    if (call.optionsKnown)
        noteCipher(call);

    if ((config.follow == false) || (trackerState != State::CONTROL))
        return;

    bool encrypted = call.optionsKnown ? (call.options.encrypted != 0) :
                                         knownEncrypted(call.target);
    if (call.group == false)
        encrypted = false;

    if (cipherFollowable(encrypted) == false) {
        count.encrypted += 1;
        return;
    }

    if (wanted(call) == false)
        return;

    if (call.frequency == 0) {
        count.unplanned += 1;
        return;
    }

    if (skipped(call, update, now))
        return;

    follow(call, now);
}

bool TrunkTracker::cipherFollowable(const bool encrypted)
{
    return FOLLOW_ENCRYPTED || (encrypted == false);
}

bool TrunkTracker::selected(const Call &call) const
{
    return call.group && (call.target == config.talkgroup);
}

bool TrunkTracker::wanted(const Call &call) const
{
    switch (config.policy) {
        case Policy::SELECTIVE:
            if (call.group)
                return selected(call);
            return (config.unit != 0) && (call.target == config.unit);

        case Policy::NORMAL:
            if (call.group)
                return true;
            return (config.unit != 0) && (call.target == config.unit);

        case Policy::MONITOR:
            return true;
    }

    return false;
}

void TrunkTracker::follow(const Call &call, const uint32_t now)
{
    callFollowed = call;
    trustClear = call.optionsKnown && (call.options.encrypted == 0);
    voiceHeard = false;
    trackerState = State::VOICE_WAIT;
    tunedAt = now;
    heardAt = now;
    tuneTo = call.frequency;
    count.follows += 1;
}

void TrunkTracker::release(const uint32_t now, const uint32_t skipFor,
                           const bool updatesOnly)
{
    if (skipFor != 0) {
        Skip &s = skips[nextSkip];
        s.until = now + skipFor;
        s.target = callFollowed.target;
        s.channel = callFollowed.channel;
        s.updatesOnly = updatesOnly;
        s.active = true;
        nextSkip = (nextSkip + 1) % skips.size();
    }

    trackerState = State::CONTROL;
    trustClear = false;
    voiceHeard = false;
    tuneTo = config.control;
}

bool TrunkTracker::skipped(const Call &call, const bool update,
                           const uint32_t now)
{
    for (Skip &s : skips) {
        if ((s.active == false) || reached(now, s.until)) {
            s.active = false;
            continue;
        }

        if ((s.target != call.target) || (s.channel != call.channel))
            continue;

        // A fresh grant of a call left between overs is a new over
        if (s.updatesOnly) {
            if (update)
                return true;

            s.active = false;
            return false;
        }

        // Left out until it stops being granted
        s.until = now + SKIP_MS;
        return true;
    }

    return false;
}

void TrunkTracker::voiceUnit(const uint8_t duid, const uint32_t now)
{
    if (trackerState == State::CONTROL)
        return;

    if (trackerState == State::VOICE_WAIT) {
        trackerState = State::VOICE;
        count.acquired += 1;
    }

    heardAt = now;

    switch (duid) {
        case Nid::DUID_HDU:
        case Nid::DUID_LDU1:
        case Nid::DUID_LDU2:
            voiceHeard = true;
            break;

        case Nid::DUID_TDU:
        case Nid::DUID_TDULC:
            // The end of an over, not of the call: a hang follows. The
            // terminators of the hang before the first voice are not one.
            if (voiceHeard == false)
                break;

            trustClear = false;
            voiceHeard = false;
            if ((config.policy == Policy::NORMAL)
                && (selected(callFollowed) == false)) {
                count.overs += 1;
                release(now, STALE_MS, true);
            }
            break;

        default:
            break;
    }
}

void TrunkTracker::linkControl(const LinkControl &lc, const uint32_t now)
{
    if (trackerState == State::CONTROL)
        return;

    switch (lc.kind()) {
        case LinkControl::Kind::CALL_TERMINATION:
            count.terminated += 1;
            release(now, STALE_MS, true);
            break;

        case LinkControl::Kind::GROUP_VOICE:
        case LinkControl::Kind::UNIT_VOICE: {
            // The channel may carry another call than the one granted
            callFollowed.target = lc.target();
            callFollowed.source = lc.source();
            callFollowed.group = (lc.kind() == LinkControl::Kind::GROUP_VOICE);
            if (cipherFollowable(lc.options().encrypted != 0) == false) {
                count.encrypted += 1;
                release(now, SKIP_MS, false);
            } else if (wanted(callFollowed) == false) {
                release(now, STALE_MS, true);
            }
        } break;

        case LinkControl::Kind::GROUP_UPDATE: {
            if ((config.policy != Policy::NORMAL) || selected(callFollowed))
                break;

            const Tsbk::GroupUpdate &u = lc.update();
            for (size_t i = 0; i < u.count; i++) {
                Call c = {};
                c.target = u.group[i];
                c.channel = u.channel[i];
                c.group = true;
                c.options = u.options;
                c.optionsKnown = u.explicitOptions;

                const bool encrypted = c.optionsKnown ?
                                           (c.options.encrypted != 0) :
                                           knownEncrypted(c.target);
                freq_t tx;
                if ((selected(c) == false)
                    || (channelPlan.frequency(c.channel, c.frequency, tx) != 0)
                    || (cipherFollowable(encrypted) == false)
                    || (c.frequency == callFollowed.frequency))
                    continue;

                count.preempted += 1;
                follow(c, now);
                break;
            }
        } break;

        default:
            break;
    }
}

void TrunkTracker::voiceEncrypted(const uint32_t now)
{
    if ((trackerState == State::CONTROL) || cipherFollowable(true))
        return;

    count.encrypted += 1;
    release(now, SKIP_MS, false);
}

void TrunkTracker::tick(const uint32_t now)
{
    switch (trackerState) {
        case State::VOICE_WAIT:
            if (reached(now, tunedAt + ACQUIRE_MS)) {
                count.timeouts += 1;
                release(now, SKIP_MS, false);
            }
            break;

        case State::VOICE:
            if (reached(now, heardAt + LOSS_MS)) {
                count.lost += 1;
                release(now, STALE_MS, true);
            }
            break;

        default:
            break;
    }
}

bool TrunkTracker::retune(freq_t &frequency)
{
    if (tuneTo == 0)
        return false;

    frequency = tuneTo;
    tuneTo = 0;
    return true;
}

void TrunkTracker::noteCipher(const Call &call)
{
    if (call.group == false)
        return;

    for (Cipher &c : ciphers) {
        if (c.target == call.target) {
            c.encrypted = (call.options.encrypted != 0);
            return;
        }
    }

    ciphers[nextCipher].target = call.target;
    ciphers[nextCipher].encrypted = (call.options.encrypted != 0);
    nextCipher = (nextCipher + 1) % ciphers.size();
}

bool TrunkTracker::knownEncrypted(const uint32_t target) const
{
    for (const Cipher &c : ciphers) {
        if (c.target == target)
            return c.encrypted;
    }

    return false;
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

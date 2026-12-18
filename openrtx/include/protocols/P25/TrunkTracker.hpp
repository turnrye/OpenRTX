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
#include "protocols/P25/LinkControl.hpp"
#include "protocols/P25/SiteInfo.hpp"
#include "protocols/P25/Tsbk.hpp"
#include <array>
#include <cstddef>
#include <cstdint>

namespace P25
{

/**
 * The receive side of P25 Phase 1 trunking: what a subscriber learns from
 * a control channel, and the following of its voice grants. Each
 * signalling block received is decoded and folded into the site, its
 * channel plan and the activity seen on it.
 *
 * When following, a grant the policy wants turns into a request to tune
 * to its voice channel. The tracker stays there through the hang time
 * between the overs, and asks to go back to the control channel when the
 * call is terminated, when the voice channel goes silent, when it never
 * comes up, and, with the Normal policy, between the overs of a call to
 * another talkgroup than the selected one, so that a grant to the
 * selected talkgroup is not missed: a single receiver cannot hear the
 * control channel while on a voice channel. A voice channel that lists
 * the selected talkgroup elsewhere in its link control pre-empts the call
 * at once.
 *
 * The tracker makes no radio call and reads no clock: the time is given
 * with each input and the retunes are requests the caller carries out, so
 * that it can be run, and tested, without a radio.
 */
class TrunkTracker
{
public:
    /**
     * Where the tracker is.
     */
    enum class State : uint8_t {
        CONTROL,    ///< On the control channel.
        VOICE_WAIT, ///< Tuned to a voice channel, nothing received yet.
        VOICE,      ///< Receiving a voice channel.
    };

    /**
     * Which grants are followed: it follows the squelch mode.
     */
    enum class Policy : uint8_t {
        SELECTIVE, ///< The selected talkgroup and calls to our unit.
        NORMAL,    ///< Clear group calls; the selected talkgroup pre-empts.
        MONITOR,   ///< Every clear call, no pre-emption.
    };

    /**
     * What to follow.
     */
    struct Config {
        freq_t control;     ///< Control channel frequency, in Hz.
        uint32_t talkgroup; ///< Selected talkgroup.
        uint32_t unit;      ///< Our unit ID, 0 when unset.
        Policy policy;      ///< Which grants to follow.
        bool follow;        ///< Follow grants, else only monitor.
    };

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
        bool optionsKnown;            ///< The grant gave its options.
    };

    /**
     * Counters since the last reset.
     */
    struct Counters {
        uint32_t blocks;     ///< Signalling blocks received, CRC valid.
        uint32_t decoded;    ///< ... of a message decoded.
        uint32_t grants;     ///< Voice grants and grant updates.
        uint32_t syncs;      ///< Network times received.
        uint32_t follows;    ///< Retunes to a voice channel.
        uint32_t acquired;   ///< ... where a unit came.
        uint32_t timeouts;   ///< ... where none came in time.
        uint32_t terminated; ///< Calls ended by a call termination.
        uint32_t lost;       ///< Calls ended by a silent channel.
        uint32_t overs;      ///< Returns between overs, Normal policy.
        uint32_t preempted;  ///< Calls pre-empted by the selected group.
        uint32_t encrypted;  ///< Calls skipped or left as encrypted.
        uint32_t unplanned;  ///< Grants to a channel not followable.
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
     * Forget the site, its channel plan and the counters, and go back to
     * the control channel without asking to retune: the caller is there.
     */
    void reset();

    /**
     * Set what to follow. A new control channel resets the tracker.
     *
     * @param cfg: configuration.
     */
    void configure(const Config &cfg);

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
     * Take a data unit received on the voice channel followed, its NAC
     * screened.
     *
     * @param duid: data unit ID.
     * @param now: time of reception, in milliseconds.
     */
    void voiceUnit(const uint8_t duid, const uint32_t now);

    /**
     * Take a link control word received on the voice channel followed,
     * from an LDU1 or a TDULC.
     *
     * @param lc: the word, decoded.
     * @param now: time of reception, in milliseconds.
     */
    void linkControl(const LinkControl &lc, const uint32_t now);

    /**
     * Report that the voice channel followed carries encrypted voice, from
     * the ALGID of an HDU or an LDU2.
     *
     * @param now: current time, in milliseconds.
     */
    void voiceEncrypted(const uint32_t now);

    /**
     * Run the timeouts.
     *
     * @param now: current time, in milliseconds.
     */
    void tick(const uint32_t now);

    /**
     * Take the pending retune, if any.
     *
     * @param frequency: frequency to tune to, in Hz.
     * @return true if a retune is asked for.
     */
    bool retune(freq_t &frequency);

    /**
     * @return where the tracker is.
     */
    State state() const
    {
        return trackerState;
    }

    /**
     * @return the call followed, valid out of State::CONTROL.
     */
    const Call &call() const
    {
        return callFollowed;
    }

    /**
     * Tell whether the voice of the call followed may play before its
     * encryption sync is received: its grant said it is clear, and it is
     * still the first over.
     *
     * @return true if the grant vouches for clear voice.
     */
    bool clearTrusted() const
    {
        return trustClear;
    }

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
     * A call left out for a while: one that never came up, was encrypted
     * or was just left.
     */
    struct Skip {
        uint32_t until;   ///< Time the skip ends, in milliseconds.
        uint32_t target;  ///< Talkgroup or unit.
        uint16_t channel; ///< Channel.
        bool updatesOnly; ///< A fresh grant is followed all the same.
        bool active;      ///< The skip holds.
    };

    /**
     * Encryption of a talkgroup, from its last grant: grant updates do not
     * tell.
     */
    struct Cipher {
        uint32_t target; ///< Talkgroup.
        bool encrypted;  ///< Its last grant was encrypted.
    };

    /**
     * Fold a broadcast into the site.
     *
     * @param tsbk: the block, decoded.
     */
    void learnSite(const Tsbk &tsbk);

    /**
     * Note a voice grant, or one call of a grant update, and follow it if
     * the policy wants it.
     *
     * @param call: the call, its frequency not set yet.
     * @param update: a grant update, not the grant itself.
     * @param now: time of reception, in milliseconds.
     */
    void noteGrant(Call &call, const bool update, const uint32_t now);

    /**
     * Tell whether the policy wants a call.
     *
     * @param call: the call.
     * @return true to follow it.
     */
    bool wanted(const Call &call) const;

    /**
     * Tell whether a call may be followed as far as encryption goes: the
     * one place the decision lives, so that it can be lifted the day
     * encrypted voice can be received.
     *
     * @param encrypted: the call is known to be encrypted.
     * @return true to follow it.
     */
    static bool cipherFollowable(const bool encrypted);

    /**
     * Tell whether a call is to the selected talkgroup.
     *
     * @param call: the call.
     * @return true if it is.
     */
    bool selected(const Call &call) const;

    /**
     * Ask to tune to the voice channel of a call.
     *
     * @param call: the call, its frequency known.
     * @param now: current time, in milliseconds.
     */
    void follow(const Call &call, const uint32_t now);

    /**
     * Ask to go back to the control channel.
     *
     * @param now: current time, in milliseconds.
     * @param skipFor: leave the call out for this long, 0 for no skip.
     * @param updatesOnly: let a fresh grant of it through.
     */
    void release(const uint32_t now, const uint32_t skipFor,
                 const bool updatesOnly);

    /**
     * Tell whether a call is left out.
     *
     * @param call: the call.
     * @param update: a grant update, not the grant itself.
     * @param now: current time, in milliseconds.
     * @return true to leave it out.
     */
    bool skipped(const Call &call, const bool update, const uint32_t now);

    /**
     * Remember the encryption of a talkgroup from its grant.
     *
     * @param call: the call granted, its options known.
     */
    void noteCipher(const Call &call);

    /**
     * Look up the encryption of a talkgroup.
     *
     * @param target: the talkgroup.
     * @return true if its last grant was encrypted.
     */
    bool knownEncrypted(const uint32_t target) const;

    /**
     * Keep a secondary control channel, once.
     *
     * @param channel: the channel.
     */
    void addAlternate(const uint16_t channel);

    /// A voice channel with nothing received this long is given up.
    static constexpr uint32_t ACQUIRE_MS = 750;
    /// A voice channel silent this long has lost its call.
    static constexpr uint32_t LOSS_MS = 1000;
    /// A call never acquired or encrypted is left out this long after its
    /// last grant, every grant extending the skip.
    static constexpr uint32_t SKIP_MS = 2000;
    /// Grant updates of a call just left are stale this long.
    static constexpr uint32_t STALE_MS = 2000;
    /// Talkgroups whose encryption is remembered.
    static constexpr size_t CIPHERS = 8;
    /// The skips kept, the oldest replaced.
    static constexpr size_t SKIPS = 2;
    /// Following encrypted calls: never, until they can be received.
    static constexpr bool FOLLOW_ENCRYPTED = false;

    Tsbk tsbk;                           ///< Block being decoded.
    ChannelPlan channelPlan;             ///< Channel plan of the site.
    SiteInfo siteInfo;                   ///< The site.
    std::array<Skip, SKIPS> skips;       ///< Calls left out.
    std::array<Cipher, CIPHERS> ciphers; ///< Encryption of talkgroups.
    Config config;                       ///< What to follow.
    Call grantSeen;                      ///< Last voice grant seen.
    Call callFollowed;                   ///< Call followed.
    Counters count;                      ///< Counters.
    uint32_t tunedAt;                    ///< When the voice was tuned.
    uint32_t heardAt;                    ///< Last voice unit received.
    freq_t tuneTo;                       ///< Pending retune, 0 for none.
    size_t nextCipher;                   ///< Cipher slot to fill next.
    size_t nextSkip;                     ///< Skip slot to fill next.
    State trackerState;                  ///< Where the tracker is.
    bool trustClear;                     ///< The grant vouches for clear.
    bool voiceHeard;                     ///< Voice came in this over.
};

} // namespace P25

#endif // P25_TRUNK_TRACKER_H

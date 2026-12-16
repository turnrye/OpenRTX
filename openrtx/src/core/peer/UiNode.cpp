/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "UiNode.hpp"
#include "interfaces/delays.h"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <utility>

using namespace peer;

/// All the groups, a bit each
static constexpr uint8_t ALL_GROUPS = (1u << GROUP_COUNT) - 1u;
/// How long a storage request waits between two runs of the link
static constexpr unsigned STORE_POLL_MS = 2;

/**
 * Get the error code of a storage answer.
 *
 * @param status: status of the answer.
 * @return zero or a negative errno code.
 */
static int storeError(const StoreStatus status)
{
    switch (status) {
        case StoreStatus_STORE_OK:
            return 0;
        case StoreStatus_STORE_NOT_FOUND:
            return -ENOENT;
        case StoreStatus_STORE_NOT_INIT:
            return -ENODEV;
        case StoreStatus_STORE_FULL:
            return -ENOSPC;
        case StoreStatus_STORE_IO_ERROR:
            return -EIO;
        default:
            return -EINVAL;
    }
}

UiNode::UiNode(const struct peerLink *links, const size_t nLinks,
               const struct peerTarget *target, state_t &st) :
    Node(Role_ROLE_UI, links, nLinks, target), mirror(), req(), out(),
    storeOut(), tmp(), rxGroup(), st(st), origin(0), radioEpoch(0), seq(0),
    storeGen(0), storeSt(0xFF), fullSeen(0), epochKnown(false),
    syncRequest(false)
#ifdef CONFIG_DUAL_RX
    ,
    swapWanted(false)
#endif
{
}

UiNode::~UiNode()
{
}

#ifdef CONFIG_DUAL_RX
/** The groups a tuner swap exchanges, as bits by group. */
static constexpr uint32_t TUNER_GROUPS =
    (1u << static_cast<size_t>(Group::Tuning))
    | (1u << static_cast<size_t>(Group::Channel))
    | (1u << static_cast<size_t>(Group::Vfo))
    | (1u << static_cast<size_t>(Group::TuningAlt))
    | (1u << static_cast<size_t>(Group::ChannelAlt))
    | (1u << static_cast<size_t>(Group::VfoAlt));

/** The selection, as a field bit of the tuning group. */
static constexpr uint32_t SELECTED = 1u << Tuning_selected_tag;

static bool isTunerGroup(const Group g)
{
    return (TUNER_GROUPS & (1u << static_cast<size_t>(g))) != 0;
}

void UiNode::selectOtherTuner()
{
    pthread_mutex_lock(&mutex);
    swapWanted = !swapWanted;
    pthread_mutex_unlock(&mutex);
}

bool UiNode::selecting() const
{
    // From the swap: the selection waits to go, or for the radio's answer
    const Mirror &m = mirror[static_cast<size_t>(Group::Tuning)];
    return ((m.proposeFields & SELECTED) != 0)
        || (m.pending[Tuning_selected_tag] != 0);
}

/**
 * Trade the fields of a tuning group that belong to its tuner.
 *
 * @param a: one tuner's.
 * @param b: the other's.
 */
static void swapTunerFields(Tuning &a, Tuning &b)
{
    std::swap(a.has_tuner_mode, b.has_tuner_mode);
    std::swap(a.tuner_mode, b.tuner_mode);
    std::swap(a.has_channel_index, b.has_channel_index);
    std::swap(a.channel_index, b.channel_index);
    std::swap(a.has_bank_enabled, b.has_bank_enabled);
    std::swap(a.bank_enabled, b.bank_enabled);
    std::swap(a.has_bank, b.has_bank);
    std::swap(a.bank, b.bank);
}

/**
 * Swap the tuners, in the state and in what the radio is known to hold, and
 * propose the selection. Run after a sync took in what the radio sent and
 * found what the UI changed: what the radio sent applied to the tuners as
 * they were. Only when nothing about the tuners waits to be proposed, which
 * would reach the radio after the selection and apply to the other tuner.
 *
 * @return true when swapped.
 */
bool UiNode::swapTuners()
{
    for (size_t g = 0; g < GROUP_COUNT; g++) {
        if (isTunerGroup(static_cast<Group>(g))
            && (mirror[g].proposeFields != 0))
            return false;
    }

    state_swapTuner(&st);

    // What the state now encodes to, without encoding it
    Mirror &tuning = mirror[static_cast<size_t>(Group::Tuning)];
    Mirror &tuningAlt = mirror[static_cast<size_t>(Group::TuningAlt)];
    Mirror &channel = mirror[static_cast<size_t>(Group::Channel)];
    Mirror &channelAlt = mirror[static_cast<size_t>(Group::ChannelAlt)];
    Mirror &vfo = mirror[static_cast<size_t>(Group::Vfo)];
    Mirror &vfoAlt = mirror[static_cast<size_t>(Group::VfoAlt)];
    swapTunerFields(tuning.shadow.tuning, tuningAlt.shadow.tuning);
    swapTunerFields(tuning.seen.tuning, tuningAlt.seen.tuning);
    std::swap(channel.shadow, channelAlt.shadow);
    std::swap(channel.seen, channelAlt.seen);
    std::swap(vfo.shadow, vfoAlt.shadow);
    std::swap(vfo.seen, vfoAlt.seen);
    for (Tuning *t : { &tuning.shadow.tuning, &tuning.seen.tuning }) {
        t->has_selected = true;
        t->selected = st.selected;
    }

    // Proposals still unanswered reached the radio before this one, and
    // applied to the tuners as they were: the tuners the radio sends back
    // whole after its swap hold them
    for (size_t g = 0; g < GROUP_COUNT; g++) {
        if (isTunerGroup(static_cast<Group>(g)))
            mirror[g].pending.fill(0);
    }

    tuning.proposeFields |= SELECTED;
    return true;
}
#endif

void UiNode::sync()
{
    pthread_mutex_lock(&mutex);

    const bool isSynced = (fullSeen == ALL_GROUPS);
    for (size_t g = 0; g < GROUP_COUNT; g++) {
        const Group grp = static_cast<Group>(g);
        Mirror &m = mirror[g];

        // What the UI changed since the last sync, first: what the radio
        // sent meanwhile must not overwrite it. Until the last sync took in
        // the radio's state, the UI's own is defaults, never proposed.
        groupEncode(grp, st, tmp);
        const uint32_t changed = groupDiff(grp, m.seen, tmp);
        if (m.seenSynced && isSynced && (changed != 0)) {
            groupMerge(grp, tmp, m.shadow);
            m.proposeFields |= changed;
        }

        if (m.incomingFields != 0) {
            uint32_t protect = m.proposeFields;
            for (uint32_t f = 0; f < 32; f++) {
                if (m.pending[f] != 0)
                    protect |= (1u << f);
            }

            groupClear(grp, m.incoming, protect);
            groupApply(grp, m.incoming, st);
            groupClear(grp, m.incoming, 0xFFFFFFFFu);
            m.incomingFields = 0;
        }

        groupEncode(grp, st, m.seen);
        m.seenSynced = isSynced;
    }

#ifdef CONFIG_DUAL_RX
    if (swapWanted && isSynced && swapTuners())
        swapWanted = false;
#endif

    pthread_mutex_unlock(&mutex);
}

bool UiNode::synced()
{
    pthread_mutex_lock(&mutex);
    bool up = false;
    for (size_t i = 0; i < nLinks; i++)
        up = up || lnk[i].up;
    bool s = up && (fullSeen == ALL_GROUPS);
    pthread_mutex_unlock(&mutex);

    return s;
}

int UiNode::store(const bool write, const uint8_t kind, const uint32_t index,
                  uint8_t *data, size_t *len, const unsigned timeout)
{
    if ((*len > PEER_STORE_DATA_MAX) || (nLinks == 0))
        return -EINVAL;

    const long long deadline = getTick() + timeout;

    pthread_mutex_lock(&mutex);
    if (req.waiting) {
        pthread_mutex_unlock(&mutex);
        return -EBUSY;
    }

    req.waiting = true;
    req.done = false;
    req.kind = kind;
    req.index = index;

    memset(&storeOut, 0, sizeof(storeOut));
    storeOut.which_msg = write ? StoreMsg_write_tag : StoreMsg_read_tag;
    StoreReq &r = write ? storeOut.msg.write : storeOut.msg.read;
    r.has_kind = true;
    r.kind = static_cast<StoreKind>(kind);
    r.has_index = true;
    r.index = index;
    if (write) {
        r.has_data = true;
        r.data.size = static_cast<pb_size_t>(*len);
        memcpy(r.data.bytes, data, *len);
    } else {
        r.has_length = true;
        r.length = static_cast<uint32_t>(*len);
    }

    bool queued = false;
    for (;;) {
        long long now = getTick();

        if (!queued && lnk[0].up)
            queued = queueBulk(lnk[0], storeOut);

        pump(now);

        if (req.done || (now >= deadline))
            break;

        pthread_mutex_unlock(&mutex);
        sleepFor(0, STORE_POLL_MS);
        pthread_mutex_lock(&mutex);
    }

    int ret = -ETIMEDOUT;
    if (req.done) {
        ret = req.status;
        if (!write && (ret == 0)) {
            size_t n = std::min(*len, req.len);
            memcpy(data, req.data.data(), n);
            *len = n;
        }
    }

    req.waiting = false;
    pthread_mutex_unlock(&mutex);

    return ret;
}

uint8_t UiNode::storeState(uint16_t *gen)
{
    pthread_mutex_lock(&mutex);
    uint8_t s = storeSt;
    if (gen != nullptr)
        *gen = storeGen;
    pthread_mutex_unlock(&mutex);

    return s;
}

void UiNode::reset()
{
    for (Mirror &m : mirror) {
        memset(&m.shadow, 0, sizeof(m.shadow));
        memset(&m.seen, 0, sizeof(m.seen));
        memset(&m.incoming, 0, sizeof(m.incoming));
        m.pending.fill(0);
        m.incomingFields = 0;
        m.proposeFields = 0;
        m.version = 0;
        m.seenSynced = false;
    }
}

void UiNode::take(const Group g, const GroupData &fields, const uint32_t from,
                  const uint32_t msgSeq, const bool full)
{
    Mirror &m = mirror[static_cast<size_t>(g)];
    uint32_t keep = m.proposeFields;

    tmp = fields;
#ifdef CONFIG_DUAL_RX
    // Until the radio answers this UI's selection, what it sends about the
    // tuners is about them before its swap: the tuners it sends whole after
    // the answer replace it. The answer itself is the selection's echo.
    if (isTunerGroup(g) && selecting())
        groupClear(g, tmp, (g == Group::Tuning) ? ~SELECTED : 0xFFFFFFFFu);
#endif
    const uint32_t present = groupFields(g, tmp);
    for (uint32_t f = 0; f < 32; f++) {
        if (((present & (1u << f)) == 0) || (m.pending[f] == 0))
            continue;

        // The echo of this UI's latest proposal for the field confirms it
        if (!full && (from == origin) && (msgSeq >= m.pending[f]))
            m.pending[f] = 0;

        keep |= (1u << f);
    }

    groupClear(g, tmp, keep);
    const uint32_t taken = groupFields(g, tmp);
    if (taken == 0)
        return;

    groupMerge(g, tmp, m.shadow);
    groupMerge(g, tmp, m.incoming);
    m.incomingFields |= taken;
}

void UiNode::onRefused(const StateMsg &msg)
{
    Group g;

    if ((msg.origin != origin) || !groupFromMsg(msg, g, rxGroup))
        return;

    // The FULL that follows brings the radio's values for these fields
    Mirror &m = mirror[static_cast<size_t>(g)];
#ifdef CONFIG_DUAL_RX
    // A refused selection: this UI swapped its tuners and the radio did not.
    // Ask for every tuner whole, by claiming to hold none.
    if ((g == Group::Tuning) && (m.pending[Tuning_selected_tag] != 0)
        && (m.pending[Tuning_selected_tag] <= msg.seq)) {
        for (size_t i = 0; i < GROUP_COUNT; i++) {
            if (isTunerGroup(static_cast<Group>(i)))
                mirror[i].version = 0;
        }
        syncRequest = true;
    }
#endif
    for (uint32_t &p : m.pending) {
        if ((p != 0) && (p <= msg.seq))
            p = 0;
    }
}

void UiNode::onState(LinkState &l, const StateMsg &msg, const long long now)
{
    (void)l;
    (void)now;

    Group g;
    GroupData &data = rxGroup;

    if (!msg.has_kind)
        return;

    switch (msg.kind) {
        case StateKind_STATE_DELTA: {
            if (!groupFromMsg(msg, g, data))
                break;

            Mirror &m = mirror[static_cast<size_t>(g)];
            if (msg.version <= m.version)
                break;

            // A delta skipped: ask for the group whole
            if ((m.version != 0) && (msg.version != m.version + 1))
                syncRequest = true;

            take(g, data, msg.origin, msg.seq, false);
            m.version = msg.version;
            break;
        }

        case StateKind_STATE_FULL: {
            if (!groupFromMsg(msg, g, data))
                break;

            Mirror &m = mirror[static_cast<size_t>(g)];
            if (msg.version < m.version)
                break;

            take(g, data, 0, 0, true);
            m.version = msg.version;
            fullSeen |= (1u << static_cast<size_t>(g));
            break;
        }

        case StateKind_STATE_REFUSED:
            onRefused(msg);
            break;

        default:
            break;
    }
}

void UiNode::onStore(LinkState &l, const StoreMsg &msg)
{
    (void)l;

    if (msg.which_msg == StoreMsg_state_tag) {
        storeSt = static_cast<uint8_t>(msg.msg.state.state);
        storeGen = static_cast<uint16_t>(msg.msg.state.cps_gen);
        return;
    }

    if (msg.which_msg != StoreMsg_reply_tag)
        return;

    const StoreReply &r = msg.msg.reply;
    if (!req.waiting || req.done || (r.kind != req.kind)
        || (r.index != req.index))
        return;

    req.status = storeError(r.status);
    req.len = r.has_data ? r.data.size : 0;
    memcpy(req.data.data(), r.data.bytes, req.len);
    req.done = true;
}

void UiNode::onLinkUp(LinkState &l, const HelloAck *ack)
{
    (void)l;

    origin = ack->origin;
    if (!epochKnown || (ack->epoch != radioEpoch)) {
        reset();
    } else {
        // The same boot of the radio: a proposal sent while the link was
        // down was dropped there, so whatever is unconfirmed goes again
        for (Mirror &m : mirror) {
            for (uint32_t f = 0; f < 32; f++) {
                if (m.pending[f] != 0)
                    m.proposeFields |= (1u << f);
            }

            m.pending.fill(0);
        }
    }

    radioEpoch = ack->epoch;
    epochKnown = true;
    fullSeen = 0;
    syncRequest = false;
}

void UiNode::onLinkDown(LinkState &l)
{
    (void)l;
    fullSeen = 0;
    storeSt = 0xFF;
}

int UiNode::nextRoleFrame(LinkState &l, const int priority, uint8_t &port,
                          uint8_t *buf, const long long now)
{
    (void)l;
    (void)now;

    if (priority != 0)
        return -1;

    if (syncRequest) {
        syncRequest = false;
        memset(&out, 0, sizeof(out));
        out.has_kind = true;
        out.kind = StateKind_STATE_SYNC_REQ;
        out.which_group = StateMsg_versions_tag;
        Versions &v = out.group.versions;
        v.has_tuning = true;
        v.tuning = mirror[0].version;
        v.has_channel = true;
        v.channel = mirror[1].version;
        v.has_vfo = true;
        v.vfo = mirror[2].version;
        v.has_settings = true;
        v.settings = mirror[3].version;
#ifdef CONFIG_DUAL_RX
        v.has_tuning_alt = true;
        v.tuning_alt = mirror[4].version;
        v.has_channel_alt = true;
        v.channel_alt = mirror[5].version;
        v.has_vfo_alt = true;
        v.vfo_alt = mirror[6].version;
#endif
        port = PEER_PORT_STATE;
        return encode(StateMsg_fields, &out, buf);
    }

    if (fullSeen != ALL_GROUPS)
        return -1;

    for (size_t g = 0; g < GROUP_COUNT; g++) {
        const Group grp = static_cast<Group>(g);
        Mirror &m = mirror[g];

        if (m.proposeFields == 0)
            continue;

        seq++;
        if (seq == 0)
            seq = 1;

        tmp = m.shadow;
        groupClear(grp, tmp, ~m.proposeFields);
        for (uint32_t f = 0; f < 32; f++) {
            if ((m.proposeFields & (1u << f)) != 0)
                m.pending[f] = seq;
        }
        m.proposeFields = 0;

        memset(&out, 0, sizeof(out));
        out.has_kind = true;
        out.kind = StateKind_STATE_PROPOSAL;
        groupToMsg(grp, tmp, out);
        out.has_base_version = true;
        out.base_version = m.version;
        out.has_seq = true;
        out.seq = seq;
        port = PEER_PORT_STATE;
        return encode(StateMsg_fields, &out, buf);
    }

    return -1;
}

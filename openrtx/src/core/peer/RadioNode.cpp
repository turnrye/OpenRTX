/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "RadioNode.hpp"
#include <pb_encode.h>
#include <cerrno>
#include <cstring>

using namespace peer;

constexpr size_t RadioNode::INBOX;
constexpr long long RadioNode::RESYNC_MS;
constexpr long long RadioNode::STORE_STATE_MS;
constexpr uint8_t RadioNode::ALL_LINKS;

/**
 * Get the status a storage answer carries for an error code.
 *
 * @param err: zero or a negative errno code.
 * @return the status.
 */
static StoreStatus storeStatus(const int err)
{
    switch (err) {
        case 0:
            return StoreStatus_STORE_OK;
        case -ENOENT:
            return StoreStatus_STORE_NOT_FOUND;
        case -ENODEV:
            return StoreStatus_STORE_NOT_INIT;
        case -ENOSPC:
            return StoreStatus_STORE_FULL;
        case -EIO:
            return StoreStatus_STORE_IO_ERROR;
        default:
            return StoreStatus_STORE_BAD_REQUEST;
    }
}

/**
 * Whether a group changes what the rtx is configured with.
 */
static bool configures(const Group g)
{
#ifdef CONFIG_DUAL_RX
    if (g == Group::VfoAlt)
        return false;
#endif
    return g != Group::Vfo;
}

RadioNode::RadioNode(const struct peerLink *links, const size_t nLinks,
                     const struct peerTarget *target, state_t &st,
                     pthread_mutex_t &stMutex, const uint32_t epoch) :
    Node(Role_ROLE_RADIO, links, nLinks, target), inbox(), published(),
    fieldVer(), version(), sync(), staged(), stageBuf(), out(), reply(), tmp(),
    st(st), stMutex(stMutex), storeStateAt(0), inboxLen(0), lastGen(0),
    lastStoreState(0xFF), primed(false), held(), heldLen(0), heldLink(0)
#ifdef CONFIG_DUAL_RX
    ,
    swapped(false)
#endif
{
    this->epoch = epoch;
    version.fill(1);
}

RadioNode::~RadioNode()
{
}

void RadioNode::task(const long long now)
{
    bool configure = false;

    // The state first, without the node's mutex: whoever holds the state's
    // mutex may be waiting for the node's
    pthread_mutex_lock(&stMutex);
    if (!primed)
        prime();
    applyProposals(configure);
    detectLocal(configure);
    pthread_mutex_unlock(&stMutex);

    if (configure && (target != nullptr) && (target->onConfigure != nullptr))
        target->onConfigure();

    pthread_mutex_lock(&mutex);
    flushStaged();
    scheduleResync(now);
    retryReply();
    storeStateTask(now);
    pump(now);
    pthread_mutex_unlock(&mutex);
}

void RadioNode::prime()
{
    for (size_t g = 0; g < GROUP_COUNT; g++)
        groupEncode(static_cast<Group>(g), st, published[g]);

    primed = true;
}

void RadioNode::applyProposals(bool &configure)
{
    for (size_t i = 0; i < inboxLen; i++) {
        const Proposal &p = inbox[i];
        const size_t g = static_cast<size_t>(p.group);
        const uint32_t origin = p.link + 1u;
        const uint32_t fields = groupFields(p.group, p.data);

        // Stale if another link changed one of its fields since its base
        bool stale = false;
        for (uint32_t f = 0; f < 32; f++) {
            const FieldVersion &fv = fieldVer[g][f];
            if (((fields & (1u << f)) != 0) && (fv.version > p.base)
                && (fv.origin != origin))
                stale = true;
        }

        if (stale) {
            stageRefusal(p);
            continue;
        }

#ifdef CONFIG_DUAL_RX
        // Selecting the other tuner swaps the tuners here, in one step: had
        // the UI swapped them, its proposals of the groups that moved could
        // be refused one by one and pair a tuner with itself
        if ((p.group == Group::Tuning) && p.data.tuning.has_selected
            && (p.data.tuning.selected != st.selected)) {
            state_swapTuner(&st);
            swapped = true;
        }
#endif

        groupApply(p.group, p.data, st);
        groupMerge(p.group, p.data, published[g]);
        version[g]++;
        for (uint32_t f = 0; f < 32; f++) {
            if ((fields & (1u << f)) != 0)
                fieldVer[g][f] = { version[g], origin };
        }

        stageDelta(p.group, p.data, origin, p.seq);
        configure = configure || configures(p.group);
    }

    inboxLen = 0;
}

void RadioNode::detectLocal(bool &configure)
{
    for (size_t g = 0; g < GROUP_COUNT; g++) {
        const Group grp = static_cast<Group>(g);

        groupEncode(grp, st, tmp);
        const uint32_t fields = groupDiff(grp, published[g], tmp);
#ifdef CONFIG_DUAL_RX
        // After a swap every tuner goes whole, even one that reads the same:
        // a UI that swapped its own drops what was sent about the tuners
        // before, and this replaces it
        const bool whole = swapped && (grp != Group::Settings);
#else
        const bool whole = false;
#endif
        if ((fields == 0) && !whole)
            continue;

        groupMerge(grp, tmp, published[g]);
        version[g]++;
        for (uint32_t f = 0; f < 32; f++) {
            if ((fields & (1u << f)) != 0)
                fieldVer[g][f] = { version[g], ORIGIN_LOCAL };
        }

        if (whole)
            groupEncode(grp, st, tmp);
        stageDelta(grp, tmp, ORIGIN_LOCAL, 0);
        configure = configure || configures(grp);
    }

#ifdef CONFIG_DUAL_RX
    swapped = false;
#endif
}

void RadioNode::stageDelta(const Group g, const GroupData &fields,
                           const uint32_t origin, const uint32_t seq)
{
    memset(&out, 0, sizeof(out));
    out.has_kind = true;
    out.kind = StateKind_STATE_DELTA;
    groupToMsg(g, fields, out);
    out.has_version = true;
    out.version = version[static_cast<size_t>(g)];
    out.has_origin = true;
    out.origin = origin;
    if (seq != 0) {
        out.has_seq = true;
        out.seq = seq;
    }

    pb_ostream_t s = pb_ostream_from_buffer(stageBuf.data(), PAYLOAD);
    if (pb_encode(&s, StateMsg_fields, &out))
        staged.push(ALL_LINKS, stageBuf.data(), s.bytes_written);
}

void RadioNode::stageRefusal(const Proposal &p)
{
    memset(&out, 0, sizeof(out));
    out.has_kind = true;
    out.kind = StateKind_STATE_REFUSED;
    memset(&tmp, 0, sizeof(tmp));
    groupToMsg(p.group, tmp, out);
    out.has_version = true;
    out.version = version[static_cast<size_t>(p.group)];
    out.has_seq = true;
    out.seq = p.seq;
    out.has_origin = true;
    out.origin = p.link + 1u;

    pb_ostream_t s = pb_ostream_from_buffer(stageBuf.data(), PAYLOAD);
    if (pb_encode(&s, StateMsg_fields, &out))
        staged.push(p.link, stageBuf.data(), s.bytes_written);

    // The group whole right after: the UI shows what the radio has
    stageFull(p.group, p.link);
}

void RadioNode::stageFull(const Group g, const uint8_t link)
{
    const size_t i = static_cast<size_t>(g);

    memset(&out, 0, sizeof(out));
    out.has_kind = true;
    out.kind = StateKind_STATE_FULL;
    groupToMsg(g, published[i], out);
    out.has_version = true;
    out.version = version[i];

    pb_ostream_t s = pb_ostream_from_buffer(stageBuf.data(), PAYLOAD);
    if (pb_encode(&s, StateMsg_fields, &out))
        staged.push(link, stageBuf.data(), s.bytes_written);
}

void RadioNode::flushStaged()
{
    uint8_t dest;
    int len;

    while ((len = staged.peek(dest, stageBuf.data())) >= 0) {
        staged.pop();
        for (size_t i = 0; i < nLinks; i++) {
            if (!lnk[i].up || ((dest != ALL_LINKS) && (dest != i)))
                continue;

            // A full queue loses the frame: the periodic resync heals it
            lnk[i].urgent.push(PEER_PORT_STATE, stageBuf.data(),
                               static_cast<size_t>(len));
        }
    }
}

void RadioNode::scheduleResync(const long long now)
{
    for (size_t i = 0; i < nLinks; i++) {
        LinkSync &s = sync[i];

        if (!lnk[i].up || (now < s.resyncAt))
            continue;

        s.full |= (1u << s.next);
        s.next = (s.next + 1) % GROUP_COUNT;
        s.resyncAt = now + RESYNC_MS;
    }
}

void RadioNode::storeStateTask(const long long now)
{
    if ((target == nullptr) || (target->store == nullptr))
        return;

    const struct peerStoreOps *ops = target->store;
    uint8_t state = (ops->state != nullptr) ? ops->state() : 3;
    uint16_t gen = (ops->generation != nullptr) ? ops->generation() : 0;

    if ((now - storeStateAt) < STORE_STATE_MS && (state == lastStoreState)
        && (gen == lastGen))
        return;

    memset(&reply, 0, sizeof(reply));
    reply.which_msg = StoreMsg_state_tag;
    reply.msg.state.has_state = true;
    reply.msg.state.state = state;
    reply.msg.state.has_cps_gen = true;
    reply.msg.state.cps_gen = gen;
    for (size_t i = 0; i < nLinks; i++) {
        if (lnk[i].up)
            queueUrgent(lnk[i], PEER_PORT_STORE, StoreMsg_fields, &reply);
    }

    storeStateAt = now;
    lastStoreState = state;
    lastGen = gen;
}

void RadioNode::onState(LinkState &l, const StateMsg &msg, const long long now)
{
    (void)now;

    if (!msg.has_kind)
        return;

    switch (msg.kind) {
        case StateKind_STATE_PROPOSAL: {
            if (inboxLen >= INBOX)
                break; // The UI's proposal is lost; its resync heals it

            Proposal &p = inbox[inboxLen];
            if (!groupFromMsg(msg, p.group, p.data))
                break;

            p.base = msg.base_version;
            p.seq = msg.seq;
            p.link = l.index;
            inboxLen++;
            break;
        }

        case StateKind_STATE_SYNC_REQ: {
            if (msg.which_group != StateMsg_versions_tag)
                break;

            const Versions &v = msg.group.versions;
            const uint32_t held[GROUP_COUNT] = {
                v.tuning,     v.channel,     v.vfo,     v.settings,
#ifdef CONFIG_DUAL_RX
                v.tuning_alt, v.channel_alt, v.vfo_alt,
#endif
            };
            for (size_t g = 0; g < GROUP_COUNT; g++) {
                if (held[g] != version[g])
                    sync[l.index].full |= (1u << g);
            }
            break;
        }

        default:
            break;
    }
}

void RadioNode::onStore(LinkState &l, const StoreMsg &msg)
{
    const struct peerStoreOps *ops = (target != nullptr) ? target->store :
                                                           nullptr;
    const bool write = (msg.which_msg == StoreMsg_write_tag);

    if ((msg.which_msg != StoreMsg_read_tag) && !write)
        return;

    const StoreReq &req = write ? msg.msg.write : msg.msg.read;

    memset(&reply, 0, sizeof(reply));
    reply.which_msg = StoreMsg_reply_tag;
    StoreReply &r = reply.msg.reply;
    r.has_kind = true;
    r.kind = req.kind;
    r.has_index = true;
    r.index = req.index;

    int err = -EINVAL;
    if (ops == nullptr) {
        err = -ENODEV;
    } else if (req.kind == StoreKind_KIND_NVM) {
        uint8_t area = l.cfg->area;
        if (write && (ops->areaWrite != nullptr)) {
            err = ops->areaWrite(area, req.index, req.data.bytes,
                                 req.data.size);
        } else if (!write && (ops->areaRead != nullptr)
                   && (req.length <= sizeof(r.data.bytes))) {
            err = ops->areaRead(area, req.index, r.data.bytes, req.length);
            if (err == 0) {
                r.has_data = true;
                r.data.size = static_cast<pb_size_t>(req.length);
            }
        }
    } else if (write && (ops->write != nullptr)) {
        err = ops->write(static_cast<uint8_t>(req.kind), req.index,
                         req.data.bytes, req.data.size);
    } else if (!write && (ops->read != nullptr)) {
        size_t len = sizeof(r.data.bytes);
        err = ops->read(static_cast<uint8_t>(req.kind), req.index, r.data.bytes,
                        &len);
        if (err == 0) {
            r.has_data = true;
            r.data.size = static_cast<pb_size_t>(len);
        }
    }

    r.has_status = true;
    r.status = storeStatus(err);

    // A UI waits for every answer: one the queue has no room for now goes
    // once it has (retryReply()), ahead of any later one
    if ((heldLen == 0) && queueBulk(l, reply))
        return;

    const int len = encode(StoreMsg_fields, &reply, held.data());
    if (len > 0) {
        heldLen = static_cast<size_t>(len);
        heldLink = l.index;
    }
}

void RadioNode::retryReply()
{
    if (heldLen == 0)
        return;

    LinkState &l = lnk[heldLink];
    if (!l.up || l.bulk.push(PEER_PORT_STORE, held.data(), heldLen))
        heldLen = 0;
}

void RadioNode::onLinkUp(LinkState &l, const HelloAck *ack)
{
    (void)ack;

    // A UI coming up gets everything; the store state follows at once
    sync[l.index].full = (1u << GROUP_COUNT) - 1u;
    sync[l.index].next = 0;
    sync[l.index].resyncAt = 0;
    lastStoreState = 0xFF;
}

void RadioNode::onLinkDown(LinkState &l)
{
    sync[l.index].full = 0;
}

int RadioNode::nextRoleFrame(LinkState &l, const int priority, uint8_t &port,
                             uint8_t *buf, const long long now)
{
    (void)now;

    LinkSync &s = sync[l.index];
    if ((priority != 1) || (s.full == 0))
        return -1;

    for (size_t g = 0; g < GROUP_COUNT; g++) {
        if ((s.full & (1u << g)) == 0)
            continue;

        s.full &= ~(1u << g);
        memset(&out, 0, sizeof(out));
        out.has_kind = true;
        out.kind = StateKind_STATE_FULL;
        groupToMsg(static_cast<Group>(g), published[g], out);
        out.has_version = true;
        out.version = version[g];
        port = PEER_PORT_STATE;
        return encode(StateMsg_fields, &out, buf);
    }

    return -1;
}

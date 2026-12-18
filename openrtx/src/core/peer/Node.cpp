/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "Node.hpp"
#include <pb_decode.h>
#include <pb_encode.h>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <new>

using namespace peer;

constexpr size_t Node::KEY_SOURCES;
constexpr long long Node::HELLO_MS;
constexpr long long Node::PING_MS;
constexpr long long Node::LINK_DOWN_MS;
constexpr long long Node::VALUES_MS;
constexpr long long Node::POWER_OFF_MS;

/// Ports of core/peer itself, from PEER_PORT_LINK
static constexpr uint8_t PEER_PORTS = 6;
/// Ports of the target, from PEER_PORT_TARGET
static constexpr uint8_t TARGET_PORTS = 16;

/**
 * Copy a value into a values message.
 *
 * @param msg: message.
 * @param v: value.
 * @param x: its value.
 */
static void putValue(Values &msg, const enum peerValue v, const int32_t x)
{
    const uint32_t u = static_cast<uint32_t>(x);

    switch (v) {
        case PEER_RSSI:
            msg.has_rssi = true;
            msg.rssi = x;
            break;
        case PEER_OP_STATUS:
            msg.has_op_status = true;
            msg.op_status = u;
            break;
        case PEER_SQUELCH:
            msg.has_squelch = true;
            msg.squelch = (x != 0);
            break;
        case PEER_RSSI_B:
            msg.has_rssi_b = true;
            msg.rssi_b = x;
            break;
        case PEER_SQUELCH_B:
            msg.has_squelch_b = true;
            msg.squelch_b = (x != 0);
            break;
        case PEER_LSF_OK:
            msg.has_lsf_ok = true;
            msg.lsf_ok = (x != 0);
            break;
        case PEER_VBAT:
            msg.has_vbat_mv = true;
            msg.vbat_mv = u;
            break;
        case PEER_MIC_LEVEL:
            msg.has_mic_level = true;
            msg.mic_level = u;
            break;
        case PEER_PTT:
            msg.has_ptt = true;
            msg.ptt = (x != 0);
            break;
        case PEER_VOLUME:
            msg.has_volume = true;
            msg.volume = u;
            break;
        case PEER_REFL_STATE:
            msg.has_refl_state = true;
            msg.refl_state = u;
            break;
        case PEER_MODES:
            msg.has_modes = true;
            msg.modes = u;
            break;
        case PEER_KNOB_VOL:
            msg.has_knob_vol = true;
            msg.knob_vol = u;
            break;
        case PEER_KNOB_VOL_B:
            msg.has_knob_vol_b = true;
            msg.knob_vol_b = u;
            break;
        case PEER_KNOB_SQL:
            msg.has_knob_sql = true;
            msg.knob_sql = u;
            break;
        case PEER_KNOB_SQL_B:
            msg.has_knob_sql_b = true;
            msg.knob_sql_b = u;
            break;
        default:
            break;
    }
}

/**
 * Take a value from a values message.
 *
 * @param msg: message.
 * @param v: value.
 * @param x: set to its value, if the message carries it.
 * @return true if the message carries it.
 */
static bool getValue(const Values &msg, const enum peerValue v, int32_t &x)
{
    switch (v) {
        case PEER_RSSI:
            x = msg.rssi;
            return msg.has_rssi;
        case PEER_OP_STATUS:
            x = static_cast<int32_t>(msg.op_status);
            return msg.has_op_status;
        case PEER_SQUELCH:
            x = msg.squelch;
            return msg.has_squelch;
        case PEER_RSSI_B:
            x = msg.rssi_b;
            return msg.has_rssi_b;
        case PEER_SQUELCH_B:
            x = msg.squelch_b;
            return msg.has_squelch_b;
        case PEER_LSF_OK:
            x = msg.lsf_ok;
            return msg.has_lsf_ok;
        case PEER_VBAT:
            x = static_cast<int32_t>(msg.vbat_mv);
            return msg.has_vbat_mv;
        case PEER_MIC_LEVEL:
            x = static_cast<int32_t>(msg.mic_level);
            return msg.has_mic_level;
        case PEER_PTT:
            x = msg.ptt;
            return msg.has_ptt;
        case PEER_VOLUME:
            x = static_cast<int32_t>(msg.volume);
            return msg.has_volume;
        case PEER_REFL_STATE:
            x = static_cast<int32_t>(msg.refl_state);
            return msg.has_refl_state;
        case PEER_MODES:
            x = static_cast<int32_t>(msg.modes);
            return msg.has_modes;
        case PEER_KNOB_VOL:
            x = static_cast<int32_t>(msg.knob_vol);
            return msg.has_knob_vol;
        case PEER_KNOB_VOL_B:
            x = static_cast<int32_t>(msg.knob_vol_b);
            return msg.has_knob_vol_b;
        case PEER_KNOB_SQL:
            x = static_cast<int32_t>(msg.knob_sql);
            return msg.has_knob_sql;
        case PEER_KNOB_SQL_B:
            x = static_cast<int32_t>(msg.knob_sql_b);
            return msg.has_knob_sql_b;
        default:
            return false;
    }
}

static void putTime(Time &msg, const datetime_t &t)
{
    memset(&msg, 0, sizeof(msg));
    msg.has_hour = true;
    msg.hour = t.hour;
    msg.has_minute = true;
    msg.minute = t.minute;
    msg.has_second = true;
    msg.second = t.second;
    msg.has_day = true;
    msg.day = t.day;
    msg.has_date = true;
    msg.date = t.date;
    msg.has_month = true;
    msg.month = t.month;
    msg.has_year = true;
    msg.year = t.year;
}

/** Copy a text into a message's string field, cut to its room. */
template <size_t N, size_t M>
static void putText(char (&dst)[N], bool &has, const char (&src)[M])
{
    static_assert(N >= M, "a call's text must fit its message");
    strncpy(dst, src, N - 1);
    dst[N - 1] = '\0';
    has = true;
}

/** Take a message's string field, cut to the room of the call's text. */
template <size_t N, size_t M>
static void getText(char (&dst)[N], const char (&src)[M])
{
    strncpy(dst, src, N - 1);
    dst[N - 1] = '\0';
}

static void putCall(CallInfo &msg, const struct peerCall &c)
{
    memset(&msg, 0, sizeof(msg));
    msg.has_mode = true;
    msg.mode = c.mode;
    msg.has_seq = true;
    msg.seq = c.seq;
    msg.has_active = true;
    msg.active = (c.flags & PEER_CALL_ACTIVE) != 0;
    msg.has_src_id = true;
    msg.src_id = c.srcId;
    msg.has_dst_id = true;
    msg.dst_id = c.dstId;
    msg.has_group = true;
    msg.group = (c.flags & PEER_CALL_GROUP) != 0;
    msg.has_encrypted = true;
    msg.encrypted = (c.flags & PEER_CALL_ENCRYPTED) != 0;
    msg.has_emergency = true;
    msg.emergency = (c.flags & PEER_CALL_EMERGENCY) != 0;
    msg.has_access = true;
    msg.access = c.access;
    putText(msg.src, msg.has_src, c.src);
    putText(msg.src_ext, msg.has_src_ext, c.srcExt);
    putText(msg.dst, msg.has_dst, c.dst);
    putText(msg.rpt1, msg.has_rpt1, c.rpt1);
    putText(msg.rpt2, msg.has_rpt2, c.rpt2);
    putText(msg.text, msg.has_text, c.text);
    msg.has_receiver = true;
    msg.receiver = c.receiver;
}

static struct peerCall getCall(const CallInfo &msg)
{
    struct peerCall c;

    memset(&c, 0, sizeof(c));
    c.mode = static_cast<uint8_t>(msg.mode);
    c.seq = static_cast<uint16_t>(msg.seq);
    if (msg.active)
        c.flags |= PEER_CALL_ACTIVE;
    if (msg.group)
        c.flags |= PEER_CALL_GROUP;
    if (msg.encrypted)
        c.flags |= PEER_CALL_ENCRYPTED;
    if (msg.emergency)
        c.flags |= PEER_CALL_EMERGENCY;
    c.srcId = msg.src_id;
    c.dstId = msg.dst_id;
    c.access = static_cast<uint16_t>(msg.access);
    getText(c.src, msg.src);
    getText(c.srcExt, msg.src_ext);
    getText(c.dst, msg.dst);
    getText(c.rpt1, msg.rpt1);
    getText(c.rpt2, msg.rpt2);
    getText(c.text, msg.text);
    c.receiver = static_cast<uint8_t>(msg.receiver);

    return c;
}

static datetime_t getTime(const Time &msg)
{
    datetime_t t;

    t.hour = msg.hour;
    t.minute = msg.minute;
    t.second = msg.second;
    t.day = msg.day;
    t.date = msg.date;
    t.month = msg.month;
    t.year = msg.year;

    return t;
}

Node::Node(const Role role, const struct peerLink *links, const size_t nLinks,
           const struct peerTarget *target) :
    lnk(), scratch(), rxValues(), txValues(), txKeys(), rxKeys(),
    target(target), rxTime(), txTime(), rxCall(), txCall(), powerOffAt(0),
    nLinks(std::min(nLinks, MAX_LINKS)), epoch(0), role(role), txTimeSet(false),
    rxTimeValid(false), txCallSet(false), rxCallValid(false), powerOffRx(false),
    rxState(), rxStore(), values(), rxPacket(), packetBuf(), packetFn(nullptr),
    packetCtx(nullptr)
{
    pthread_mutex_init(&mutex, nullptr);

    for (size_t i = 0; i < this->nLinks; i++) {
        LinkState &l = lnk[i];

        l.cfg = &links[i];
        l.node = this;
        l.index = static_cast<uint8_t>(i);
        l.services[0] = { onPeerFrame, &l, PEER_PORT_LINK, PEER_PORTS };
        l.services[1] = { onTargetFrame, &l, PEER_PORT_TARGET, TARGET_PORTS };
        l.link = new (l.linkMem) rtxlink::Link(
            links[i].dev, l.services, 2, l.rx.data(), l.tx.data(), PAYLOAD);
    }
}

Node::~Node()
{
    for (size_t i = 0; i < nLinks; i++)
        lnk[i].link->~Link();

    pthread_mutex_destroy(&mutex);
}

void Node::task(const long long now)
{
    pthread_mutex_lock(&mutex);
    pump(now);
    pthread_mutex_unlock(&mutex);
}

bool Node::linkUp()
{
    bool up = false;

    pthread_mutex_lock(&mutex);
    for (size_t i = 0; i < nLinks; i++)
        up = up || lnk[i].up;
    pthread_mutex_unlock(&mutex);

    return up;
}

int32_t Node::value(const enum peerValue v)
{
    if (v >= PEER_VALUE_COUNT)
        return 0;

    pthread_mutex_lock(&mutex);
    int32_t x = rxValues[v];
    pthread_mutex_unlock(&mutex);

    return x;
}

void Node::setValue(const enum peerValue v, const int32_t x)
{
    if (v >= PEER_VALUE_COUNT)
        return;

    pthread_mutex_lock(&mutex);
    if (txValues[v] != x) {
        txValues[v] = x;
        for (size_t i = 0; i < nLinks; i++)
            lnk[i].valuesDirty |= (1u << v);
    }
    pthread_mutex_unlock(&mutex);
}

bool Node::time(datetime_t &t)
{
    pthread_mutex_lock(&mutex);
    bool valid = rxTimeValid;
    if (valid)
        t = rxTime;
    pthread_mutex_unlock(&mutex);

    return valid;
}

void Node::setTime(const datetime_t &t)
{
    pthread_mutex_lock(&mutex);
    if (!txTimeSet || (memcmp(&txTime, &t, sizeof(t)) != 0)) {
        txTime = t;
        txTimeSet = true;
        for (size_t i = 0; i < nLinks; i++)
            lnk[i].timeDirty = true;
    }
    pthread_mutex_unlock(&mutex);
}

bool Node::call(struct peerCall &c)
{
    pthread_mutex_lock(&mutex);
    bool valid = rxCallValid;
    if (valid)
        c = rxCall;
    pthread_mutex_unlock(&mutex);

    return valid;
}

void Node::setCall(const struct peerCall &c)
{
    pthread_mutex_lock(&mutex);
    if (!txCallSet || (memcmp(&txCall, &c, sizeof(c)) != 0)) {
        txCall = c;
        txCallSet = true;
        for (size_t i = 0; i < nLinks; i++)
            lnk[i].callDirty = true;
    }
    pthread_mutex_unlock(&mutex);
}

void Node::setKeys(const uint8_t source, const uint32_t held)
{
    if (source >= KEY_SOURCES)
        return;

    pthread_mutex_lock(&mutex);
    if (txKeys[source] != held) {
        txKeys[source] = held;
        for (size_t i = 0; i < nLinks; i++)
            lnk[i].keysDirty |= (1u << source);
    }
    pthread_mutex_unlock(&mutex);
}

uint32_t Node::keys()
{
    uint32_t held = 0;

    pthread_mutex_lock(&mutex);
    for (uint32_t k : rxKeys)
        held |= k;
    pthread_mutex_unlock(&mutex);

    return held;
}

int Node::sendPacket(const PacketMsg &msg)
{
    pthread_mutex_lock(&mutex);

    pb_ostream_t out = pb_ostream_from_buffer(packetBuf.data(),
                                              packetBuf.size());
    if (!pb_encode(&out, PacketMsg_fields, &msg)) {
        pthread_mutex_unlock(&mutex);
        return -EINVAL;
    }

    int ret = -ENOTCONN;
    for (size_t i = 0; i < nLinks; i++) {
        if (!lnk[i].up)
            continue;
        if (ret == -ENOTCONN)
            ret = 0;
        if (!lnk[i].urgent.push(PEER_PORT_PACKET, packetBuf.data(),
                                out.bytes_written))
            ret = -ENOBUFS;
    }
    pthread_mutex_unlock(&mutex);

    return ret;
}

void Node::setPacketHandler(void (*fn)(void *ctx, const PacketMsg &msg),
                            void *ctx)
{
    pthread_mutex_lock(&mutex);
    packetFn = fn;
    packetCtx = ctx;
    pthread_mutex_unlock(&mutex);
}

int Node::sendTarget(const uint8_t port, const uint8_t *payload,
                     const size_t len)
{
    if ((port < PEER_PORT_TARGET) || (port >= PEER_PORT_TARGET + TARGET_PORTS)
        || (len > PAYLOAD))
        return -EINVAL;

    int ret = 0;

    pthread_mutex_lock(&mutex);
    for (size_t i = 0; i < nLinks; i++) {
        if (lnk[i].up && !lnk[i].urgent.push(port, payload, len))
            ret = -ENOBUFS;
    }
    pthread_mutex_unlock(&mutex);

    return ret;
}

void Node::powerOff(const long long now)
{
    pthread_mutex_lock(&mutex);
    powerOffAt = now;
    for (size_t i = 0; i < nLinks; i++) {
        lnk[i].shutdownSeen = (lnk[i].up == false);
        if (lnk[i].up)
            lnk[i].control |= CTL_POWER_OFF;
    }
    pthread_mutex_unlock(&mutex);
}

bool Node::powerOffDone(const long long now)
{
    bool done = true;

    pthread_mutex_lock(&mutex);
    for (size_t i = 0; i < nLinks; i++)
        done = done && lnk[i].shutdownSeen;

    if ((now - powerOffAt) >= POWER_OFF_MS)
        done = true;
    pthread_mutex_unlock(&mutex);

    return done;
}

bool Node::powerOffAsked()
{
    pthread_mutex_lock(&mutex);
    bool asked = powerOffRx;
    pthread_mutex_unlock(&mutex);

    return asked;
}

void Node::shutdown()
{
    pthread_mutex_lock(&mutex);
    for (size_t i = 0; i < nLinks; i++)
        lnk[i].control |= CTL_SHUTDOWN;
    pthread_mutex_unlock(&mutex);
}

bool Node::shutdownSent()
{
    bool sent = true;

    pthread_mutex_lock(&mutex);
    for (size_t i = 0; i < nLinks; i++)
        sent = sent && ((lnk[i].control & CTL_SHUTDOWN) == 0);
    pthread_mutex_unlock(&mutex);

    return sent;
}

void Node::pump(const long long now)
{
    for (size_t i = 0; i < nLinks; i++) {
        lnk[i].link->task(now);
        watch(lnk[i], now);
        send(lnk[i], now);
    }
}

int Node::encode(const pb_msgdesc_t *fields, const void *msg, uint8_t *buf)
{
    pb_ostream_t out = pb_ostream_from_buffer(buf, PAYLOAD);

    if (!pb_encode(&out, fields, msg))
        return -1;

    return static_cast<int>(out.bytes_written);
}

bool Node::queueUrgent(LinkState &l, const uint8_t port,
                       const pb_msgdesc_t *fields, const void *msg)
{
    int len = encode(fields, msg, scratch.data());

    if (len < 0)
        return false;

    return l.urgent.push(port, scratch.data(), static_cast<size_t>(len));
}

bool Node::queueBulk(LinkState &l, const StoreMsg &msg)
{
    int len = encode(StoreMsg_fields, &msg, scratch.data());

    if (len < 0)
        return false;

    return l.bulk.push(PEER_PORT_STORE, scratch.data(),
                       static_cast<size_t>(len));
}

void Node::onPeerFrame(void *ctx, const uint8_t port, const uint8_t *payload,
                       const size_t len, const long long now)
{
    LinkState &l = *static_cast<LinkState *>(ctx);
    Node &n = *l.node;

    l.lastRx = now;

    // A UI talking to a radio that does not know it: the radio rebooted.
    // Answer as to a hello, so the UI learns the new boot and resyncs.
    if ((n.role == Role_ROLE_RADIO) && !l.up && (port != PEER_PORT_LINK)) {
        n.accept(l, now);
        // A frame to send survives: the UI, its link up all along, waits for
        // how it went
        if (port != PEER_PORT_PACKET)
            return;
    }

    switch (port) {
        case PEER_PORT_LINK:
            n.onLink(l, payload, len, now);
            break;

        case PEER_PORT_STATE: {
            if (!l.up)
                break;

            pb_istream_t in = pb_istream_from_buffer(payload, len);
            memset(&n.rxState, 0, sizeof(n.rxState));
            if (pb_decode(&in, StateMsg_fields, &n.rxState))
                n.onState(l, n.rxState, now);
            break;
        }

        case PEER_PORT_VALUES:
            if (l.up)
                n.onValues(payload, len);
            break;

        case PEER_PORT_EVENTS:
            if (l.up)
                n.onEvents(payload, len);
            break;

        case PEER_PORT_STORE: {
            if (!l.up)
                break;

            pb_istream_t in = pb_istream_from_buffer(payload, len);
            memset(&n.rxStore, 0, sizeof(n.rxStore));
            if (pb_decode(&in, StoreMsg_fields, &n.rxStore))
                n.onStore(l, n.rxStore);
            break;
        }

        case PEER_PORT_PACKET: {
            if (!l.up || (n.packetFn == nullptr))
                break;

            pb_istream_t in = pb_istream_from_buffer(payload, len);
            memset(&n.rxPacket, 0, sizeof(n.rxPacket));
            if (pb_decode(&in, PacketMsg_fields, &n.rxPacket))
                n.packetFn(n.packetCtx, n.rxPacket);
            break;
        }

        default:
            break;
    }
}

void Node::onTargetFrame(void *ctx, const uint8_t port, const uint8_t *payload,
                         const size_t len, const long long now)
{
    LinkState &l = *static_cast<LinkState *>(ctx);
    Node &n = *l.node;

    l.lastRx = now;
    if (l.up && (n.target != nullptr) && (n.target->onFrame != nullptr))
        n.target->onFrame(port, payload, len);
}

void Node::onLink(LinkState &l, const uint8_t *payload, const size_t len,
                  const long long now)
{
    LinkMsg msg;
    memset(&msg, 0, sizeof(msg));
    pb_istream_t in = pb_istream_from_buffer(payload, len);

    if (!pb_decode(&in, LinkMsg_fields, &msg))
        return;

    switch (msg.which_msg) {
        case LinkMsg_hello_tag:
            // A UI said hello: the radio answers, the UI starts afresh
            if (role == Role_ROLE_RADIO)
                accept(l, now);
            break;

        case LinkMsg_hello_ack_tag:
            // Even on a link that is up: the radio answers a UI it had
            // dropped, and dropped what came before, so the UI starts again
            if (role != Role_ROLE_UI)
                break;

            l.up = true;
            l.valuesDirty = 0xFFFFFFFFu;
            l.timeDirty = txTimeSet;
            l.callDirty = txCallSet;
            epoch = msg.msg.hello_ack.epoch;
            onLinkUp(l, &msg.msg.hello_ack);
            break;

        case LinkMsg_ping_tag:
            if (l.up)
                l.control |= CTL_PONG;
            else if (role == Role_ROLE_RADIO)
                accept(l, now);
            break;

        case LinkMsg_power_off_tag:
            powerOffRx = true;
            break;

        case LinkMsg_shutdown_tag:
            l.shutdownSeen = true;
            break;

        default:
            break;
    }
}

void Node::accept(LinkState &l, const long long now)
{
    // A hello on a link that is up is a late copy of the first, or a UI that
    // restarted: either way it gets the answer and everything again, and what
    // is queued for it still goes (a restarted UI takes old deltas in stride)
    l.control |= CTL_HELLO_ACK;
    if (!l.up) {
        l.up = true;
        l.budget = 0;
        l.budgetAt = now;
    }

    l.valuesDirty = 0xFFFFFFFFu;
    l.timeDirty = txTimeSet;
    l.callDirty = txCallSet;
    l.keysDirty = 0xFF;
    onLinkUp(l, nullptr);
}

void Node::onValues(const uint8_t *payload, const size_t len)
{
    Values &msg = values;
    memset(&msg, 0, sizeof(msg));
    pb_istream_t in = pb_istream_from_buffer(payload, len);

    if (!pb_decode(&in, Values_fields, &msg))
        return;

    for (int v = 0; v < PEER_VALUE_COUNT; v++) {
        int32_t x;
        const enum peerValue pv = static_cast<enum peerValue>(v);

        if (!getValue(msg, pv, x))
            continue;

        rxValues[v] = x;
        if ((target != nullptr) && (target->onValue != nullptr)
            && (role == Role_ROLE_RADIO))
            target->onValue(pv, x);
    }

    if (msg.has_time) {
        rxTime = getTime(msg.time);
        rxTimeValid = true;
    }

    if (msg.has_call && (role == Role_ROLE_UI)) {
        rxCall = getCall(msg.call);
        rxCallValid = true;
    }

    if (msg.has_set_time && (role == Role_ROLE_RADIO) && (target != nullptr)
        && (target->onSetTime != nullptr)) {
        datetime_t t = getTime(msg.set_time);
        target->onSetTime(&t);
    }
}

void Node::onEvents(const uint8_t *payload, const size_t len)
{
    KeyState msg;
    memset(&msg, 0, sizeof(msg));
    pb_istream_t in = pb_istream_from_buffer(payload, len);

    if (!pb_decode(&in, KeyState_fields, &msg))
        return;

    if (msg.has_source && (msg.source < KEY_SOURCES))
        rxKeys[msg.source] = msg.held;
}

void Node::linkDown(LinkState &l)
{
    l.up = false;
    l.urgent.clear();
    l.bulk.clear();
    l.control &= CTL_HELLO;
    onLinkDown(l);

    // What came from the radio over this link is stale now
    if (role == Role_ROLE_UI) {
        rxValues.fill(0);
        rxKeys.fill(0);
        rxTimeValid = false;
        rxCallValid = false;
    }
}

void Node::watch(LinkState &l, const long long now)
{
    if (l.up && ((now - l.lastRx) > LINK_DOWN_MS))
        linkDown(l);

    if (role != Role_ROLE_UI)
        return;

    if (!l.up && ((now - l.lastPing) >= HELLO_MS)) {
        l.control |= CTL_HELLO;
        l.lastPing = now;
    }

    if (l.up && ((now - l.lastPing) >= PING_MS)) {
        l.control |= CTL_PING;
        l.lastPing = now;
    }
}

void Node::send(LinkState &l, const long long now)
{
    // The budget grows at the line's rate, up to a few frames' worth
    const int32_t cap = static_cast<int32_t>(l.cfg->rate / 20)
                      + static_cast<int32_t>(PAYLOAD);
    long long dt = now - l.budgetAt;
    if (dt > 0) {
        int64_t grown = l.budget + (dt * l.cfg->rate) / 1000;
        l.budget = static_cast<int32_t>(std::min<int64_t>(grown, cap));
        l.budgetAt = now;
    }

    while (l.budget > 0) {
        uint8_t port;
        int len = nextFrame(l, port, now);
        if (len < 0)
            break;

        l.link->send(port, scratch.data(), static_cast<size_t>(len));
        l.budget -= static_cast<int32_t>(
            rtxlink::FrameCodec::frameSize(static_cast<size_t>(len)));
    }
}

int Node::nextFrame(LinkState &l, uint8_t &port, const long long now)
{
    int len;

    if (l.control != 0) {
        port = PEER_PORT_LINK;
        return controlFrame(l);
    }

    if (!l.up)
        return -1;

    len = l.urgent.peek(port, scratch.data());
    if (len >= 0) {
        l.urgent.pop();
        return len;
    }

    len = nextRoleFrame(l, 0, port, scratch.data(), now);
    if (len >= 0)
        return len;

    len = valuesFrame(l, now);
    if (len >= 0) {
        port = PEER_PORT_VALUES;
        return len;
    }

    len = keysFrame(l);
    if (len >= 0) {
        port = PEER_PORT_EVENTS;
        return len;
    }

    len = nextRoleFrame(l, 1, port, scratch.data(), now);
    if (len >= 0)
        return len;

    len = l.bulk.peek(port, scratch.data());
    if (len >= 0) {
        l.bulk.pop();
        return len;
    }

    return -1;
}

int Node::controlFrame(LinkState &l)
{
    LinkMsg msg;
    memset(&msg, 0, sizeof(msg));

    if (l.control & CTL_HELLO) {
        l.control &= ~CTL_HELLO;
        msg.which_msg = LinkMsg_hello_tag;
        msg.msg.hello.has_proto_version = true;
        msg.msg.hello.proto_version = PEER_PROTO_VERSION;
        msg.msg.hello.has_role = true;
        msg.msg.hello.role = role;
    } else if (l.control & CTL_HELLO_ACK) {
        l.control &= ~CTL_HELLO_ACK;
        msg.which_msg = LinkMsg_hello_ack_tag;
        HelloAck &ack = msg.msg.hello_ack;
        ack.has_proto_version = true;
        ack.proto_version = PEER_PROTO_VERSION;
        ack.has_epoch = true;
        ack.epoch = epoch;
        ack.has_remote_tx = true;
        ack.remote_tx = (l.cfg->flags & PEER_LINK_REMOTE_TX) != 0;
        ack.has_front = true;
        ack.front = (l.cfg->flags & PEER_LINK_FRONT) != 0;
        ack.has_origin = true;
        ack.origin = l.index + 1u;
    } else if (l.control & CTL_PING) {
        l.control &= ~CTL_PING;
        msg.which_msg = LinkMsg_ping_tag;
        msg.msg.ping = true;
    } else if (l.control & CTL_PONG) {
        l.control &= ~CTL_PONG;
        msg.which_msg = LinkMsg_pong_tag;
        msg.msg.pong.has_dropped = true;
        msg.msg.pong.dropped = l.link->dropped();
    } else if (l.control & CTL_POWER_OFF) {
        l.control &= ~CTL_POWER_OFF;
        msg.which_msg = LinkMsg_power_off_tag;
        msg.msg.power_off = true;
    } else {
        l.control &= ~CTL_SHUTDOWN;
        msg.which_msg = LinkMsg_shutdown_tag;
        msg.msg.shutdown = true;
    }

    return encode(LinkMsg_fields, &msg, scratch.data());
}

int Node::valuesFrame(LinkState &l, const long long now)
{
    // The radio sends readings, a UI its controls
    const uint32_t knobs = ((1u << PEER_VALUE_COUNT) - 1u)
                         & ~((1u << PEER_KNOB_VOL) - 1u);
    const uint32_t mine = (role == Role_ROLE_RADIO) ? ~knobs : knobs;

    l.valuesDirty &= mine & ((1u << PEER_VALUE_COUNT) - 1u);
    // The radio sends its calls, a UI none
    if (role != Role_ROLE_RADIO)
        l.callDirty = false;
    if (((l.valuesDirty == 0) && !l.timeDirty && !l.callDirty)
        || ((now - l.valuesAt) < VALUES_MS))
        return -1;

    Values &msg = values;

    memset(&msg, 0, sizeof(msg));
    for (int v = 0; v < PEER_VALUE_COUNT; v++) {
        if (l.valuesDirty & (1u << v))
            putValue(msg, static_cast<enum peerValue>(v), txValues[v]);
    }

    if (l.timeDirty) {
        if (role == Role_ROLE_RADIO) {
            msg.has_time = true;
            putTime(msg.time, txTime);
        } else {
            msg.has_set_time = true;
            putTime(msg.set_time, txTime);
        }
    }

    if (l.callDirty) {
        msg.has_call = true;
        putCall(msg.call, txCall);
    }

    l.valuesDirty = 0;
    l.timeDirty = false;
    l.callDirty = false;
    l.valuesAt = now;

    return encode(Values_fields, &msg, scratch.data());
}

int Node::keysFrame(LinkState &l)
{
    // Keys go to the front UI only
    if ((l.keysDirty == 0) || ((l.cfg->flags & PEER_LINK_FRONT) == 0)) {
        l.keysDirty = 0;
        return -1;
    }

    for (size_t s = 0; s < KEY_SOURCES; s++) {
        if ((l.keysDirty & (1u << s)) == 0)
            continue;

        l.keysDirty &= ~(1u << s);
        KeyState msg;
        memset(&msg, 0, sizeof(msg));
        msg.has_source = true;
        msg.source = s;
        msg.has_held = true;
        msg.held = txKeys[s];
        return encode(KeyState_fields, &msg, scratch.data());
    }

    return -1;
}

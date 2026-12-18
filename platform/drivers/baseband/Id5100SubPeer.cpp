/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main unit: the peer SUB's master, see Id5100SubPeer.hpp.
 */
#include "Id5100SubPeer.hpp"
#include "sub_peer.pb.h"
#include <pb_decode.h>
#include <pb_encode.h>
#include <cstring>

namespace id5100
{

constexpr size_t SubPeer::PAYLOAD;
constexpr long long SubPeer::LINK_DOWN_MS;
constexpr long long SubPeer::RESYNC_MS;

// The SUB's codec holds the pruned schema's longest message only
static_assert(SubPeer::PAYLOAD >= RF_SUB_PEER_PB_H_MAX_SIZE,
              "the SUB link must carry the pruned schema");

namespace
{

constexpr uint32_t PARKED = 1000000000;

// core/peer's ports and version (core/peer.h)
constexpr uint8_t PORT_LINK = 0x10;
constexpr uint8_t PORT_STATE = 0x11;
constexpr uint8_t PORT_VALUES = 0x12;
constexpr uint32_t PROTO_VERSION = 1;

uint32_t be32(const SubRegs &r, size_t idx)
{
    return (static_cast<uint32_t>(r.reg(idx)) << 24)
         | (static_cast<uint32_t>(r.reg(idx + 1)) << 16)
         | (static_cast<uint32_t>(r.reg(idx + 2)) << 8) | r.reg(idx + 3);
}

/** Step selector of registers 0x14-0x16 (stock table 0x5666). */
uint32_t stepHz(uint8_t sel)
{
    static const uint32_t steps[3] = { 5000, 6250, 8330 };
    return (sel <= 2) ? steps[sel] : 5000;
}

uint32_t rxHz(const SubRegs &r, size_t idx)
{
    const uint32_t hz = be32(r, idx);
    return (hz == PARKED) ? 0 : hz;
}

#define SET(m, f, v)      \
    do {                  \
        m.has_##f = true; \
        m.f = (v);        \
    } while (0)

/* A field that differs goes in the delta */
#define DIFF(a, alloc, label, type, name, tag)                          \
    if ((cur.has_##name != old.has_##name) || (cur.name != old.name)) { \
        d.has_##name = cur.has_##name;                                  \
        d.name = cur.name;                                              \
        any = true;                                                     \
    }

bool diffSynth(const Synth &cur, const Synth &old, Synth &d)
{
    bool any = false;
    d = Synth_init_zero;
    Synth_FIELDLIST(DIFF, 0) return any;
}

bool diffRouting(const Routing &cur, const Routing &old, Routing &d)
{
    bool any = false;
    d = Routing_init_zero;
    Routing_FIELDLIST(DIFF, 0) return any;
}

bool sameSynth(const Synth &a, const Synth &b)
{
    Synth d;
    return !diffSynth(a, b, d);
}

bool sameRouting(const Routing &a, const Routing &b)
{
    Routing d;
    return !diffRouting(a, b, d);
}

} // namespace

void rfPlanFromRegs(const SubRegs &r, Synth &s, Routing &t, uint8_t refc[2])
{
    s = Synth_init_zero;
    SET(s, if_a_hz, be32(r, 0x00));
    SET(s, if_b_hz, be32(r, 0x04));
    SET(s, rx_a_hz, rxHz(r, 0x08));
    SET(s, rx_b_hz, rxHz(r, 0x0C));
    SET(s, tx_hz, be32(r, 0x10));
    SET(s, step_a_hz, stepHz(r.reg(0x14)));
    SET(s, step_b_hz, stepHz(r.reg(0x15)));
    SET(s, step_tx_hz, stepHz(r.reg(0x16)));
    const uint8_t lo = r.reg(0x17);
    SET(s, lo_mode_a, lo & 0x07u);
    SET(s, presc_a, (lo & 0x08) != 0);
    SET(s, lo_mode_b, (lo >> 4) & 0x07u);
    SET(s, presc_b, (lo & 0x80) != 0);
    SET(s, tx_mode, (r.reg(0x1E) & 0x01) != 0);
    SET(s, tx_pll, 0u);

    const uint8_t r18 = r.reg(0x18), r19 = r.reg(0x19);
    const uint8_t r1a = r.reg(0x1A), r1b = r.reg(0x1B);
    t = Routing_init_zero;
    SET(t, mic,
        ((r18 & 0x01) ? 1u : 0u) | ((r18 & 0x08) ? 2u : 0u)
            | ((r18 & 0x04) ? 4u : 0u));
    SET(t, main_dasel, (r18 & 0x02) != 0);
    SET(t, play, (r19 & 0x01) != 0);
    SET(t, micmute, (r19 & 0x02) != 0);
    SET(t, vrx_rpt, (r19 & 0x04) != 0);
    SET(t, urx_rpt, (r19 & 0x08) != 0);
    SET(t, r_dasel, (r19 & 0x10) != 0);
    SET(t, fmrec_sel, (r19 & 0x20) != 0);
    SET(t, af_sw, (r1a & 0x01) != 0);
    SET(t, af_rsw, (r1a & 0x02) != 0);
    SET(t, l_dasel, (r1a & 0x04) != 0);
    SET(t, l_rmute, (r1a & 0x08) != 0);
    SET(t, r_rmute, (r1a & 0x10) != 0);
    SET(t, dtcs_sel, (r1a & 0x20) != 0);
    SET(t, clsft, r1b & 0x07u);
    SET(t, l_afmute, (r1b & 0x08) != 0);
    SET(t, r_afmute, (r1b & 0x10) != 0);
    SET(t, dcsft, (r1b & 0x20) != 0);

    refc[0] = r.reg(0x1C);
    refc[1] = r.reg(0x1D);
}

SubPeer::SubPeer(const struct chardev *dev, uint32_t epoch) :
    service{ onFrame, this, PORT_LINK, 3 },
    link(dev, &service, 1, rxBuf, txBuf, PAYLOAD), epoch(epoch)
{
    pthread_mutex_init(&mutex, nullptr);
}

void SubPeer::setPlan(const SubRegs &regs)
{
    Synth s;
    Routing t;
    uint8_t trims[2];
    rfPlanFromRegs(regs, s, t, trims);

    pthread_mutex_lock(&mutex);
    if (!havePlan || !sameSynth(s, synth) || !sameRouting(t, routing))
        dirty = true;
    synth = s;
    routing = t;
    refc[0] = trims[0];
    refc[1] = trims[1];
    havePlan = true;
    pthread_mutex_unlock(&mutex);
}

void SubPeer::onFrame(void *ctx, uint8_t port, const uint8_t *payload,
                      size_t len, long long now)
{
    static_cast<SubPeer *>(ctx)->frame(port, payload, len, now);
}

void SubPeer::frame(uint8_t port, const uint8_t *payload, size_t len,
                    long long now)
{
    lastRx = now;

    // A SUB that holds the link from before this boot: answer as a hello,
    // the new epoch makes it ask for the groups again
    if (!up && (port != PORT_LINK))
        ackDue = true;

    pb_istream_t in = pb_istream_from_buffer(payload, len);
    switch (port) {
        case PORT_LINK: {
            LinkMsg m = LinkMsg_init_zero;
            if (!pb_decode(&in, LinkMsg_fields, &m))
                break;
            if (m.which_msg == LinkMsg_hello_tag) {
                ackDue = true;
                std::strncpy(subFirmware, m.msg.hello.firmware,
                             sizeof(subFirmware) - 1);
            } else if (m.which_msg == LinkMsg_ping_tag) {
                if (up)
                    pongDue = true;
                else
                    ackDue = true;
            }
            break;
        }

        case PORT_STATE: {
            StateMsg &m = msg;
            m = StateMsg_init_zero;
            if (up && pb_decode(&in, StateMsg_fields, &m) && m.has_kind
                && (m.kind == StateKind_STATE_SYNC_REQ))
                fullDue = true;
            break;
        }

        case PORT_VALUES: {
            // Only the RF fields: the rest of Values is not the SUB's
            rf_Values v = rf_Values_init_zero;
            if (!up || !pb_decode(&in, rf_Values_fields, &v))
                break;
            if (v.has_rf_applied)
                rxApplied = v.rf_applied;
            if (v.has_tx_rails)
                rxRails = static_cast<uint8_t>(v.tx_rails);
            if (v.has_rf_fault)
                rxFault = static_cast<uint8_t>(v.rf_fault);
            break;
        }

        default:
            break;
    }
}

bool SubPeer::sendMsg(uint8_t port, const pb_msgdesc_t *fields, const void *m)
{
    pb_ostream_t out = pb_ostream_from_buffer(scratch, sizeof(scratch));
    if (!pb_encode(&out, fields, m))
        return true; // never fits: drop it rather than block the link

    return link.send(port, scratch, out.bytes_written) == 0;
}

bool SubPeer::sendState(bool full, bool isSynth)
{
    StateMsg &m = msg;
    m = StateMsg_init_zero;
    m.has_kind = true;
    m.kind = full ? StateKind_STATE_FULL : StateKind_STATE_DELTA;
    m.has_version = true;
    m.version = ver;

    if (isSynth) {
        m.which_group = StateMsg_synth_tag;
        if (full)
            m.group.synth = synth;
        else if (!diffSynth(synth, sentSynth, m.group.synth))
            return true;
    } else {
        m.which_group = StateMsg_routing_tag;
        if (full)
            m.group.routing = routing;
        else if (!diffRouting(routing, sentRouting, m.group.routing))
            return true;
    }

    if (!sendMsg(PORT_STATE, StateMsg_fields, &m))
        return false;

    if (isSynth)
        sentSynth = synth;
    else
        sentRouting = routing;
    return true;
}

void SubPeer::task(long long now)
{
    pthread_mutex_lock(&mutex);
    link.task(now);

    if (up && ((now - lastRx) > LINK_DOWN_MS))
        up = false;

    if (ackDue) {
        LinkMsg m = LinkMsg_init_zero;
        m.which_msg = LinkMsg_hello_ack_tag;
        m.msg.hello_ack.has_proto_version = true;
        m.msg.hello_ack.proto_version = PROTO_VERSION;
        m.msg.hello_ack.has_epoch = true;
        m.msg.hello_ack.epoch = epoch;
        if (sendMsg(PORT_LINK, LinkMsg_fields, &m)) {
            ackDue = false;
            up = true;
            fullDue = true;
        }
    }

    if (up && pongDue) {
        LinkMsg m = LinkMsg_init_zero;
        m.which_msg = LinkMsg_pong_tag;
        m.msg.pong.has_dropped = true;
        m.msg.pong.dropped = link.dropped();
        if (sendMsg(PORT_LINK, LinkMsg_fields, &m))
            pongDue = false;
    }

    if (up && havePlan) {
        if ((now - fullAt) >= RESYNC_MS)
            fullDue = true;

        // One version for each batch of changes, both groups alike: the SUB
        // finds a lost one by a gap
        const bool full = fullDue;
        if (dirty || full) {
            if (dirty)
                ver++;
            dirty = false;
            if (!(sendState(full, true) && sendState(full, false)))
                dirty = true; // the rest goes next time, as a delta
            else if (full) {
                fullDue = false;
                fullAt = now;
                refcDue = true;
            }
        }

        if (refcDue || (refc[0] != sentRefc[0]) || (refc[1] != sentRefc[1])) {
            Values v = Values_init_zero;
            v.has_refc_a = true;
            v.refc_a = refc[0];
            v.has_refc_b = true;
            v.refc_b = refc[1];
            if (sendMsg(PORT_VALUES, Values_fields, &v)) {
                sentRefc[0] = refc[0];
                sentRefc[1] = refc[1];
                refcDue = false;
            }
        }
    }

    pthread_mutex_unlock(&mutex);
}

bool SubPeer::linkUp()
{
    pthread_mutex_lock(&mutex);
    bool u = up;
    pthread_mutex_unlock(&mutex);
    return u;
}

uint32_t SubPeer::version()
{
    // The version the plan set last goes out with
    pthread_mutex_lock(&mutex);
    uint32_t v = dirty ? (ver + 1) : ver;
    pthread_mutex_unlock(&mutex);
    return v;
}

uint32_t SubPeer::applied()
{
    pthread_mutex_lock(&mutex);
    uint32_t v = rxApplied;
    pthread_mutex_unlock(&mutex);
    return v;
}

uint8_t SubPeer::rails()
{
    pthread_mutex_lock(&mutex);
    uint8_t v = rxRails;
    pthread_mutex_unlock(&mutex);
    return v;
}

uint8_t SubPeer::fault()
{
    pthread_mutex_lock(&mutex);
    uint8_t v = rxFault;
    pthread_mutex_unlock(&mutex);
    return v;
}

void SubPeer::firmware(char *out, size_t len)
{
    pthread_mutex_lock(&mutex);
    std::strncpy(out, subFirmware, len - 1);
    out[len - 1] = '\0';
    pthread_mutex_unlock(&mutex);
}

} // namespace id5100

/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "rf_node.h"
#include <pb_decode.h>
#include <pb_encode.h>
#include <string.h>

/* core/peer's ports and version (core/peer.h), which this C needs without
 * the rest of that header */
#define PORT_LINK 0x10
#define PORT_STATE 0x11
#define PORT_VALUES 0x12
#define PROTO_VERSION 1
/** Bit n: port 0x10 + n is spoken (link, state, values) */
#define CAPABILITIES 0x07

/* Bits of rfNode.pending, in the order they go */
#define P_HELLO 0x01
#define P_PONG 0x02
#define P_SYNC 0x04
#define P_PING 0x08
#define P_VALUES 0x10

/* Bits of rfNode.have */
#define HAVE_SYNTH 0x01
#define HAVE_ROUTING 0x02
#define HAVE_BOTH (HAVE_SYNTH | HAVE_ROUTING)

/* A field of a delta replaces the mirror's, if the delta carries it */
#define MERGE(a, alloc, label, type, name, tag) \
    if (src->has_##name) {                      \
        dst->has_##name = true;                 \
        dst->name = src->name;                  \
    }

static void mergeSynth(rf_Synth *dst, const rf_Synth *src)
{
    rf_Synth_FIELDLIST(MERGE, 0)
}

static void mergeRouting(rf_Routing *dst, const rf_Routing *src)
{
    rf_Routing_FIELDLIST(MERGE, 0)
}

void rfNode_init(struct rfNode *n, const struct rfNodeOps *ops, uint32_t now)
{
    memset(n, 0, sizeof(*n));
    n->ops = ops;
    frameCodec_init(&n->codec, n->rxBuf, n->txBuf, RF_PAYLOAD);
    n->lastRx = now;
    n->helloAt = now;
    n->pingAt = now;
    n->valuesAt = now - RF_VALUES_MS;

    // The hello goes at once: a queued hello is what the radio's probe sees
    n->pending = P_HELLO;
}

bool rfNode_synced(const struct rfNode *n)
{
    return n->up && (n->have == HAVE_BOTH);
}

static void apply(struct rfNode *n)
{
    if (!rfNode_synced(n))
        return;

    if (n->ops->apply != NULL)
        n->ops->apply(n->ops->ctx, &n->synth, &n->routing, n->refc);

    n->applied = n->version;
    n->pending |= P_VALUES;
}

static void onLink(struct rfNode *n, const uint8_t *payload, size_t len)
{
    rf_LinkMsg msg;
    memset(&msg, 0, sizeof(msg));
    pb_istream_t in = pb_istream_from_buffer(payload, len);

    if (!pb_decode(&in, rf_LinkMsg_fields, &msg))
        return;

    switch (msg.which_msg) {
        case rf_LinkMsg_hello_ack_tag:
            // The first answer, or a radio that rebooted: start again
            if (!n->up || (msg.msg.hello_ack.epoch != n->epoch)) {
                n->up = true;
                n->have = 0;
                n->epoch = msg.msg.hello_ack.epoch;
                n->pending |= P_SYNC | P_VALUES;
            }
            break;

        case rf_LinkMsg_ping_tag:
            if (n->up)
                n->pending |= P_PONG;
            break;

        default:
            break;
    }
}

static void onState(struct rfNode *n, const uint8_t *payload, size_t len)
{
    rf_StateMsg msg;
    memset(&msg, 0, sizeof(msg));
    pb_istream_t in = pb_istream_from_buffer(payload, len);

    if (!n->up || !pb_decode(&in, rf_StateMsg_fields, &msg))
        return;

    const bool full = msg.has_kind && (msg.kind == rf_StateKind_STATE_FULL);
    if (!full && msg.has_kind && (msg.kind != rf_StateKind_STATE_DELTA))
        return;

    switch (msg.which_group) {
        case rf_StateMsg_synth_tag:
            if (full) {
                n->synth = msg.group.synth;
                n->have |= HAVE_SYNTH;
            } else {
                mergeSynth(&n->synth, &msg.group.synth);
            }
            break;

        case rf_StateMsg_routing_tag:
            if (full) {
                n->routing = msg.group.routing;
                n->have |= HAVE_ROUTING;
            } else {
                mergeRouting(&n->routing, &msg.group.routing);
            }
            break;

        default:
            return;
    }

    // One counter for both groups: a delta that skips one lost another
    if (msg.has_version) {
        if (!full && (n->have == HAVE_BOTH) && (msg.version != n->version + 1)
            && (msg.version != n->version))
            n->pending |= P_SYNC;

        n->version = msg.version;
    }

    apply(n);
}

static void onValues(struct rfNode *n, const uint8_t *payload, size_t len)
{
    rf_Values msg;
    memset(&msg, 0, sizeof(msg));
    pb_istream_t in = pb_istream_from_buffer(payload, len);

    if (!n->up || !pb_decode(&in, rf_Values_fields, &msg))
        return;

    bool changed = false;
    if (msg.has_refc_a) {
        changed = changed || (n->refc[0] != (uint8_t)msg.refc_a);
        n->refc[0] = (uint8_t)msg.refc_a;
    }

    if (msg.has_refc_b) {
        changed = changed || (n->refc[1] != (uint8_t)msg.refc_b);
        n->refc[1] = (uint8_t)msg.refc_b;
    }

    if (changed)
        apply(n);
}

static void onFrame(struct rfNode *n, uint32_t now)
{
    const uint8_t port = frameCodec_port(&n->codec);
    const uint8_t *payload = frameCodec_payload(&n->codec);
    const size_t len = frameCodec_payloadSize(&n->codec);

    n->lastRx = now;

    switch (port) {
        case PORT_LINK:
            onLink(n, payload, len);
            break;

        case PORT_STATE:
            onState(n, payload, len);
            break;

        case PORT_VALUES:
            onValues(n, payload, len);
            break;

        case RF_PORT_LOADER:
            // Recovery comes first: honoured whether the link is up or not
            if (n->ops->loader != NULL)
                n->ops->loader(n->ops->ctx);
            break;

        default:
            break;
    }
}

void rfNode_rx(struct rfNode *n, const uint8_t *buf, size_t len, uint32_t now)
{
    for (size_t i = 0; i < len; i++) {
        if (!frameCodec_push(&n->codec, buf[i], now))
            continue;

        do {
            onFrame(n, now);
        } while (frameCodec_next(&n->codec, now));
    }
}

void rfNode_setStatus(struct rfNode *n, uint8_t txRails, uint8_t fault,
                      bool keyed)
{
    if ((txRails != n->txRails) || (fault != n->fault))
        n->pending |= P_VALUES;

    n->txRails = txRails;
    n->fault = fault;
    n->keyed = keyed;
}

/**
 * Encode the next message due.
 *
 * @param bit: set to its pending bit.
 * @param port: set to its port.
 * @return payload length, -1 when nothing is due or it does not encode.
 */
static int nextMessage(struct rfNode *n, uint32_t now, uint8_t *bit,
                       uint8_t *port)
{
    pb_ostream_t out = pb_ostream_from_buffer(n->msgBuf, sizeof(n->msgBuf));
    bool ok;

    if (n->pending & (P_HELLO | P_PONG | P_PING)) {
        rf_LinkMsg msg;
        memset(&msg, 0, sizeof(msg));
        *port = PORT_LINK;

        if (n->pending & P_HELLO) {
            *bit = P_HELLO;
            msg.which_msg = rf_LinkMsg_hello_tag;
            rf_Hello *h = &msg.msg.hello;
            h->has_proto_version = true;
            h->proto_version = PROTO_VERSION;
            h->has_role = true;
            h->role = rf_Role_ROLE_RF;
            h->has_capabilities = true;
            h->capabilities = CAPABILITIES;
            if (n->ops->firmware != NULL) {
                h->has_firmware = true;
                strncpy(h->firmware, n->ops->firmware, sizeof(h->firmware) - 1);
            }
        } else if (n->pending & P_PONG) {
            *bit = P_PONG;
            msg.which_msg = rf_LinkMsg_pong_tag;
            msg.msg.pong.has_dropped = true;
            msg.msg.pong.dropped = frameCodec_dropped(&n->codec);
        } else {
            *bit = P_PING;
            msg.which_msg = rf_LinkMsg_ping_tag;
            msg.msg.ping = true;
        }

        ok = pb_encode(&out, rf_LinkMsg_fields, &msg);
    } else if (n->pending & P_SYNC) {
        rf_StateMsg msg;
        memset(&msg, 0, sizeof(msg));
        *bit = P_SYNC;
        *port = PORT_STATE;
        msg.has_kind = true;
        msg.kind = rf_StateKind_STATE_SYNC_REQ;
        msg.which_group = rf_StateMsg_versions_tag;
        ok = pb_encode(&out, rf_StateMsg_fields, &msg);
    } else if ((n->pending & P_VALUES)
               && ((uint32_t)(now - n->valuesAt) >= RF_VALUES_MS)) {
        rf_Values msg;
        memset(&msg, 0, sizeof(msg));
        *bit = P_VALUES;
        *port = PORT_VALUES;
        msg.has_rf_applied = true;
        msg.rf_applied = n->applied;
        msg.has_tx_rails = true;
        msg.tx_rails = n->txRails;
        msg.has_rf_fault = true;
        msg.rf_fault = n->fault;
        ok = pb_encode(&out, rf_Values_fields, &msg);
    } else {
        return -1;
    }

    return ok ? (int)out.bytes_written : -1;
}

void rfNode_task(struct rfNode *n, uint32_t now)
{
    if (n->up && (rfNode_silence(n, now) > RF_LINK_DOWN_MS)) {
        n->up = false;
        n->have = 0;
        n->pending &= P_HELLO;
    }

    if (!n->up && ((uint32_t)(now - n->helloAt) >= RF_HELLO_MS)) {
        n->pending |= P_HELLO;
        n->helloAt = now;
    }

    if (n->up && (n->have != HAVE_BOTH)
        && ((uint32_t)(now - n->helloAt) >= RF_SYNC_MS)) {
        n->pending |= P_SYNC;
        n->helloAt = now;
    }

    const uint32_t ping = n->keyed ? RF_PING_KEYED_MS : RF_PING_MS;
    if (n->up && ((uint32_t)(now - n->pingAt) >= ping)) {
        n->pending |= P_PING;
        n->pingAt = now;
    }

    // Values, pings and the rest only while the radio answers
    if (!n->up)
        n->pending &= P_HELLO;

    for (;;) {
        uint8_t bit = 0, port = 0;
        int len = nextMessage(n, now, &bit, &port);
        if (len < 0)
            break;

        size_t size = frameCodec_encode(&n->codec, port, n->msgBuf,
                                        (size_t)len);
        if ((size == 0) || !n->ops->write(n->ops->ctx, n->codec.tx, size))
            break;

        n->pending &= (uint8_t)~bit;
        if (bit == P_SYNC)
            n->helloAt = now;
        if (bit == P_VALUES)
            n->valuesAt = now;
    }
}

/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef PEER_RF_NODE_H
#define PEER_RF_NODE_H

#include "core/rtxlink/frame_codec.h"
#include "sub_peer.pb.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * core/peer's ROLE_RF processor: it mirrors the Synth and Routing groups the
 * radio masters and puts them on its pins, and reports what it applied. It
 * holds no user state and never proposes. Plain C with no threads and no
 * C++ library, for a small processor (the ID-5100's SUB CPU); it speaks the
 * pruned schema sub_peer.proto.
 *
 * The link: the RF processor says hello until the radio answers, asks for
 * the groups (STATE_SYNC_REQ), and applies nothing before it has both whole.
 * Every state message carries the radio's version counter, one for both
 * groups: a gap in it asks for the groups again. A ping goes every second
 * (every RF_PING_KEYED_MS while keyed), and a link silent for
 * RF_LINK_DOWN_MS is down.
 */

/** Longest payload on the RF link: the pruned schema's longest message. */
#define RF_PAYLOAD RF_SUB_PEER_PB_H_MAX_SIZE

#define RF_HELLO_MS 200      ///< Hello, until answered
#define RF_SYNC_MS 500       ///< Sync request, until both groups came
#define RF_PING_MS 1000      ///< Ping, while up
#define RF_PING_KEYED_MS 150 ///< Ping, while keyed
#define RF_LINK_DOWN_MS 2000 ///< Silence that drops the link
#define RF_VALUES_MS 5       ///< Values, at most this often

/** The loader port: a frame on it, any payload, enters the loader. */
#define RF_PORT_LOADER 0x20

/** Bits of Values.rf_fault. */
enum rfFault {
    RF_FAULT_TX_NO_FREQ = 0x01, ///< Keyed without a TX frequency
    RF_FAULT_TX_PLAN = 0x02,    ///< TX frequency outside the allow-list
    RF_FAULT_TX_LINK = 0x04,    ///< Rails dropped: the link went silent
    RF_FAULT_PLL_A = 0x08,      ///< PLL A's words out of the chip's range
    RF_FAULT_PLL_B = 0x10,      ///< PLL B's words out of the chip's range
    RF_FAULT_TX_PLL = 0x20,     ///< TX PLL does not drive that band's PA
    RF_FAULT_NOT_SYNCED = 0x40, ///< Keyed before the groups arrived
};

/**
 * What the target gives the node.
 */
struct rfNodeOps {
    /**
     * Queue bytes on the line to the radio, all or none.
     *
     * @return false if they do not fit now.
     */
    bool (*write)(void *ctx, const uint8_t *buf, size_t len);

    /**
     * Put the RF configuration on the pins. Called once both groups have
     * arrived, then after every change.
     */
    void (*apply)(void *ctx, const rf_Synth *synth, const rf_Routing *routing,
                  const uint8_t refc[2]);

    /** A frame on the loader port, or NULL to ignore it. */
    void (*loader)(void *ctx);

    void *ctx;            ///< Given back to each
    const char *firmware; ///< The build, sent in the hello
};

/**
 * The node; its members are private.
 */
struct rfNode {
    const struct rfNodeOps *ops;
    struct frameCodec codec;
    uint8_t rxBuf[FRAME_CODEC_SIZE(RF_PAYLOAD)];
    uint8_t txBuf[FRAME_CODEC_SIZE(RF_PAYLOAD)];
    uint8_t msgBuf[RF_PAYLOAD];
    rf_Synth synth;     ///< The mirror
    rf_Routing routing; ///< The mirror
    uint8_t refc[2];    ///< Reference trims
    uint32_t epoch;     ///< The radio's boot, from its answer
    uint32_t version;   ///< Last state version received
    uint32_t applied;   ///< Version on the pins
    uint32_t lastRx;    ///< Last frame from the radio
    uint32_t helloAt;   ///< Last hello or sync request sent
    uint32_t pingAt;    ///< Last ping sent
    uint32_t valuesAt;  ///< Last values sent
    uint8_t txRails;    ///< Published: rails on
    uint8_t fault;      ///< Published: enum rfFault
    uint8_t pending;    ///< Messages to send, bits
    uint8_t have;       ///< Groups received whole since the link came up
    bool up;            ///< The radio answered the hello
    bool keyed;         ///< The target is keyed: ping faster
};

/**
 * Start the node, link down.
 *
 * @param n: node.
 * @param ops: the target's hooks, kept by the caller.
 * @param now: current time, in milliseconds.
 */
void rfNode_init(struct rfNode *n, const struct rfNodeOps *ops, uint32_t now);

/**
 * Give the node bytes received from the radio.
 *
 * @param n: node.
 * @param buf: bytes.
 * @param len: count.
 * @param now: current time, in milliseconds.
 */
void rfNode_rx(struct rfNode *n, const uint8_t *buf, size_t len, uint32_t now);

/**
 * Run the timers and send what is due. Called every pass of the main loop.
 *
 * @param n: node.
 * @param now: current time, in milliseconds.
 */
void rfNode_task(struct rfNode *n, uint32_t now);

/**
 * Publish what the target did with the configuration.
 *
 * @param n: node.
 * @param txRails: 0 none, 1 VHF, 2 UHF.
 * @param fault: enum rfFault bits.
 * @param keyed: the key line is high.
 */
void rfNode_setStatus(struct rfNode *n, uint8_t txRails, uint8_t fault,
                      bool keyed);

/** @return true once both groups arrived since the link came up. */
bool rfNode_synced(const struct rfNode *n);

/** @return true while the radio answers. */
static inline bool rfNode_linkUp(const struct rfNode *n)
{
    return n->up;
}

/**
 * @return milliseconds since the last frame from the radio.
 */
static inline uint32_t rfNode_silence(const struct rfNode *n, uint32_t now)
{
    return (uint32_t)(now - n->lastRx);
}

/** @return the version of the configuration on the pins. */
static inline uint32_t rfNode_applied(const struct rfNode *n)
{
    return n->applied;
}

#ifdef __cplusplus
}
#endif

#endif // PEER_RF_NODE_H

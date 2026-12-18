/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef PEER_NODE_H
#define PEER_NODE_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "core/peer.h"
#include "core/rtxlink/Link.hpp"
#include "Outbox.hpp"
#include "peer.pb.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <pthread.h>

namespace peer
{

/// Longest payload on a peer link: the longest message
static constexpr size_t PAYLOAD = PEER_PB_H_MAX_SIZE;
#ifndef CONFIG_PEER_LINKS
#define CONFIG_PEER_LINKS 3
#endif

/// Most links a processor has: a target with a single link says so
static constexpr size_t MAX_LINKS = CONFIG_PEER_LINKS;
/// Origin of a change made on the radio itself; links are 1 and up
static constexpr uint32_t ORIGIN_LOCAL = 0;

/**
 * One processor of the radio, either side: its links, their liveness, the
 * order frames leave in, values, key events, target frames and power off.
 * The radio and a UI add the state and the store.
 *
 * Everything is guarded by one mutex. The peer thread calls task(); other
 * threads call the rest.
 */
class Node
{
public:
    /**
     * Constructor.
     *
     * @param role: this processor's role.
     * @param links: links of this processor, kept by the caller.
     * @param nLinks: number of links, at most MAX_LINKS.
     * @param target: the target's hooks, kept by the caller, may be NULL.
     */
    Node(const Role role, const struct peerLink *links, const size_t nLinks,
         const struct peerTarget *target);

    /**
     * Destructor.
     */
    virtual ~Node();

    /**
     * Do the input and output of every link.
     *
     * @param now: current time, in milliseconds.
     */
    virtual void task(const long long now);

    /**
     * @return true if any link is up.
     */
    bool linkUp();

    /**
     * Get a value received from another processor.
     *
     * @param v: value.
     * @return its latest value, 0 if none arrived.
     */
    int32_t value(const enum peerValue v);

    /**
     * Publish a value of this processor, sent if it changed.
     *
     * @param v: value.
     * @param x: its value.
     */
    void setValue(const enum peerValue v, const int32_t x);

    /**
     * Get the time received from the radio.
     *
     * @param t: filled with it, left as is if none arrived.
     * @return true if one arrived since the link came up.
     */
    bool time(datetime_t &t);

    /**
     * Radio: publish the time. UI: ask the radio to set it.
     *
     * @param t: time.
     */
    void setTime(const datetime_t &t);

    /**
     * Get the last call received from the radio.
     *
     * @param c: filled with it, left as is if none arrived.
     * @return true if one arrived since the link came up.
     */
    bool call(struct peerCall &c);

    /**
     * Radio: publish the last call heard.
     *
     * @param c: the call.
     */
    void setCall(const struct peerCall &c);

    /**
     * Publish the keys held on a device, sent to the front UI.
     *
     * @param source: device, below KEY_SOURCES.
     * @param held: keys held now, as OpenRTX key codes.
     */
    void setKeys(const uint8_t source, const uint32_t held);

    /**
     * @return keys held on the radio's devices, as received.
     */
    uint32_t keys();

    /**
     * Send a frame on a target port to every link that is up.
     *
     * @param port: port.
     * @param payload: payload.
     * @param len: length.
     * @return zero on success, -EINVAL for a port that is not a target's or a
     * payload too long, -ENOBUFS if a queue is full.
     */
    int sendTarget(const uint8_t port, const uint8_t *payload,
                   const size_t len);

    /**
     * Radio: tell every UI that is up the radio is about to lose power.
     *
     * @param now: current time, in milliseconds.
     */
    void powerOff(const long long now);

    /**
     * Radio: whether every UI that was up answered, or the wait is over.
     *
     * @param now: current time, in milliseconds.
     * @return true when the radio may power off.
     */
    bool powerOffDone(const long long now);

    /**
     * @return UI: true once the radio said it is about to lose power.
     */
    bool powerOffAsked();

    /**
     * UI: tell the radio its settings are saved.
     */
    void shutdown();

    /**
     * @return UI: true once the shutdown asked by shutdown() went out.
     */
    bool shutdownSent();

    /**
     * Send a packet message on every link up.
     *
     * @param msg: the message.
     * @return zero if every link queued it, -ENOBUFS if one had no room,
     * -ENOTCONN if no link is up, -EINVAL if it does not encode.
     */
    int sendPacket(const PacketMsg &msg);

    /**
     * The function packet messages received go to. It runs in the peer
     * thread with the node locked: it must not call the node back.
     *
     * @param fn: the function, nullptr for none.
     * @param ctx: its argument.
     */
    void setPacketHandler(void (*fn)(void *ctx, const PacketMsg &msg),
                          void *ctx);

    static constexpr size_t KEY_SOURCES = 4; ///< Devices with keys

protected:
    /**
     * One link and what it waits to send.
     */
    struct LinkState {
        std::array<uint8_t, rtxlink::FrameCodec::frameSize(PAYLOAD)> rx;
        std::array<uint8_t, rtxlink::FrameCodec::frameSize(PAYLOAD)> tx;
        alignas(rtxlink::Link) uint8_t linkMem[sizeof(rtxlink::Link)];
        rtxlink::Service services[2]; ///< Peer ports, target ports
        rtxlink::Link *link;          ///< Built in linkMem by the node
        Outbox urgent;                ///< State changes, refusals, target
        Outbox bulk;                  ///< Storage
        const struct peerLink *cfg;   ///< The target's description
        Node *node;                   ///< Back to the node, for the services
        long long lastRx;             ///< Last frame received
        long long lastPing;           ///< Last ping or hello sent
        long long budgetAt;           ///< Last time the budget grew
        long long valuesAt;           ///< Last values sent
        int32_t budget;               ///< Bytes the line may take now
        uint32_t valuesDirty;         ///< Values to send, bit per value
        uint8_t index;                ///< Position among the links
        uint8_t control;              ///< Control messages to send
        uint8_t keysDirty;            ///< Key sources to send, bit each
        bool timeDirty;               ///< Time to send
        bool callDirty;               ///< Call to send
        bool up;                      ///< Hello answered
        bool shutdownSeen;            ///< UI answered a power off
    };

    /**
     * Handle a state message; the node holds its mutex.
     *
     * @param l: link it came on.
     * @param msg: message.
     * @param now: current time, in milliseconds.
     */
    virtual void onState(LinkState &l, const StateMsg &msg,
                         const long long now) = 0;

    /**
     * Handle a storage message; the node holds its mutex.
     *
     * @param l: link it came on.
     * @param msg: message.
     */
    virtual void onStore(LinkState &l, const StoreMsg &msg) = 0;

    /**
     * A link came up; the node holds its mutex.
     *
     * @param l: link.
     * @param ack: the hello answer (UI side), or NULL on the radio side.
     */
    virtual void onLinkUp(LinkState &l, const HelloAck *ack) = 0;

    /**
     * A link went down; the node holds its mutex.
     *
     * @param l: link.
     */
    virtual void onLinkDown(LinkState &l) = 0;

    /**
     * Get the next frame of the role to send, at a given priority; the node
     * holds its mutex.
     *
     * @param l: link.
     * @param priority: 0 before the values, 1 after the key events.
     * @param port: set to the frame's port.
     * @param buf: filled with the payload, PAYLOAD bytes of room.
     * @param now: current time, in milliseconds.
     * @return payload length, -1 if there is nothing to send.
     */
    virtual int nextRoleFrame(LinkState &l, const int priority, uint8_t &port,
                              uint8_t *buf, const long long now) = 0;

    /**
     * Read and send on every link; the node holds its mutex.
     *
     * @param now: current time, in milliseconds.
     */
    void pump(const long long now);

    /**
     * Encode a message.
     *
     * @param fields: its descriptor.
     * @param msg: message.
     * @param buf: filled with it, PAYLOAD bytes of room.
     * @return its length, -1 if it does not encode.
     */
    static int encode(const pb_msgdesc_t *fields, const void *msg,
                      uint8_t *buf);

    /**
     * Queue a message on a link's queue of state changes.
     *
     * @param l: link.
     * @param port: port.
     * @param fields: descriptor of the message.
     * @param msg: message.
     * @return false if it does not fit.
     */
    bool queueUrgent(LinkState &l, const uint8_t port,
                     const pb_msgdesc_t *fields, const void *msg);

    /**
     * Queue a message on a link's queue of storage messages.
     *
     * @param l: link.
     * @param msg: storage message.
     * @return false if it does not fit.
     */
    bool queueBulk(LinkState &l, const StoreMsg &msg);

    static constexpr long long HELLO_MS = 200;      ///< Hello, until answered
    static constexpr long long PING_MS = 1000;      ///< Ping, while up
    static constexpr long long LINK_DOWN_MS = 2000; ///< Silence that drops it
    static constexpr long long VALUES_MS = 100;     ///< Values, at most
    static constexpr long long POWER_OFF_MS = 2000; ///< Wait for the UIs

    /// Control messages, bits of LinkState::control
    enum Control : uint8_t {
        CTL_HELLO = 0x01,
        CTL_HELLO_ACK = 0x02,
        CTL_PING = 0x04,
        CTL_PONG = 0x08,
        CTL_POWER_OFF = 0x10,
        CTL_SHUTDOWN = 0x20,
    };

    pthread_mutex_t mutex;                          ///< Guards the node
    std::array<LinkState, MAX_LINKS> lnk;           ///< The links
    std::array<uint8_t, PAYLOAD> scratch;           ///< A frame being built
    std::array<int32_t, PEER_VALUE_COUNT> rxValues; ///< Received
    std::array<int32_t, PEER_VALUE_COUNT> txValues; ///< Published
    std::array<uint32_t, KEY_SOURCES> txKeys;       ///< Published key sources
    std::array<uint32_t, KEY_SOURCES> rxKeys;       ///< Received key sources
    const struct peerTarget *const target;          ///< The target's hooks
    datetime_t rxTime;                              ///< Time received
    datetime_t txTime;                              ///< Time published
    struct peerCall rxCall;                         ///< Call received
    struct peerCall txCall;                         ///< Call published
    long long powerOffAt;                           ///< Radio: power off sent
    size_t nLinks;                                  ///< Links in use
    uint32_t epoch;                                 ///< The radio's boot
    const Role role;                                ///< This processor's role
    bool txTimeSet;                                 ///< setTime() was called
    bool rxTimeValid;                               ///< A time arrived
    bool txCallSet;                                 ///< setCall() was called
    bool rxCallValid;                               ///< A call arrived
    bool powerOffRx;                                ///< UI: the radio said so

private:
    static void onPeerFrame(void *ctx, const uint8_t port,
                            const uint8_t *payload, const size_t len,
                            const long long now);
    static void onTargetFrame(void *ctx, const uint8_t port,
                              const uint8_t *payload, const size_t len,
                              const long long now);

    void onLink(LinkState &l, const uint8_t *payload, const size_t len,
                const long long now);
    void accept(LinkState &l, const long long now);
    void onValues(const uint8_t *payload, const size_t len);
    void onEvents(const uint8_t *payload, const size_t len);
    void watch(LinkState &l, const long long now);
    void send(LinkState &l, const long long now);
    int nextFrame(LinkState &l, uint8_t &port, const long long now);
    int controlFrame(LinkState &l);
    int valuesFrame(LinkState &l, const long long now);
    int keysFrame(LinkState &l);
    void linkDown(LinkState &l);

    // Messages are kept here, not on the stack: on a UI the peer thread is
    // the rtx thread, whose stack is small
    StateMsg rxState;   ///< A state message received
    StoreMsg rxStore;   ///< A storage message received
    Values values;      ///< Values received or being sent
    PacketMsg rxPacket; ///< A packet message received
    std::array<uint8_t, PacketMsg_size> packetBuf;     ///< One being sent
    void (*packetFn)(void *ctx, const PacketMsg &msg); ///< Its handler
    void *packetCtx;                                   ///< And its argument
};

} // namespace peer

#endif // PEER_NODE_H

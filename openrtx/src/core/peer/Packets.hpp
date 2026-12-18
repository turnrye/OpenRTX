/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef PEER_PACKETS_H
#define PEER_PACKETS_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "Node.hpp"
#include "rtx/rtx.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <pthread.h>

namespace peer
{

/// Longest frame the packet port carries (PacketFrame.data)
static constexpr size_t PACKET_MAX = sizeof(PacketFrame::data.bytes);

/**
 * The radio's end of the packet port: it keeps a receive descriptor
 * submitted to the rtx stage and sends each frame received to the UIs, and
 * submits the frames a UI sends, answering with how they went. The UI's
 * link layer (core/messages, APRS) thus runs on the UI's processor against
 * the radio's packet mode, as it would against its own rtx stage.
 */
class PacketRelay
{
public:
    /** A function submitting a packet descriptor, as rtx_addPacketRx(). */
    using Submit = int (*)(struct pktDesc *packet);

    /**
     * Constructor.
     *
     * @param node: the radio's node.
     * @param rx: submits receive descriptors.
     * @param tx: submits transmit descriptors.
     */
    PacketRelay(Node &node, Submit rx, Submit tx);

    /**
     * Destructor.
     */
    ~PacketRelay();

    /**
     * Keep a receive descriptor submitted and pass on what completed. Peer
     * thread, outside the node's lock.
     *
     * @param now: current time, ms.
     * @param mode: the operating mode the rtx runs, enum opmode.
     * @param receiver: the receiver it drives, as state.selected numbers
     * them.
     */
    void task(const long long now, const uint8_t mode, const uint8_t receiver);

    /**
     * A frame heard outside the rtx's operating mode (another receiver's
     * packet modem), sent to the UIs as one the mode received.
     *
     * @param mode: the mode it travels in, enum opmode.
     * @param receiver: the receiver that heard it.
     * @param frame: the frame.
     * @param len: its length.
     * @return zero if it was sent, a negative error code otherwise.
     */
    int forward(const uint8_t mode, const uint8_t receiver,
                const uint8_t *frame, const size_t len);

    /** Frames sent to the UIs, refused by the rtx, transmitted. */
    struct Stats {
        uint16_t rx;     ///< Frames received and sent on
        uint16_t lost;   ///< Received with no link room
        uint16_t tx;     ///< Frames a UI sent, transmitted
        uint16_t txFail; ///< Frames a UI sent, failed
    };

    /**
     * Get the counters.
     *
     * @return them.
     */
    Stats stats() const
    {
        return counters;
    }

private:
    static void onMessage(void *ctx, const PacketMsg &msg);
    void finishTx(const int32_t result);

    /// How often a refused receive descriptor is submitted again
    static constexpr long long RX_RETRY_MS = 100;

    Node &node;
    const Submit submitRx;
    const Submit submitTx;
    pthread_mutex_t mutex; ///< txQueued, between the node and the task
    struct pktDesc rxDesc;
    struct pktDesc txDesc;
    std::array<uint8_t, PACKET_MAX> rxBuf;
    std::array<uint8_t, PACKET_MAX> txBuf;
    PacketMsg out;          ///< A message being sent
    long long rxRetryAt;
    uint32_t txId;          ///< The UI's id of the frame in txBuf
    size_t txLen;           ///< Its length
    uint8_t rxMode;         ///< The mode rxDesc was submitted in
    uint8_t rxReceiver;
    volatile bool txQueued; ///< txBuf holds a frame to submit
    bool txBusy;            ///< txDesc is submitted
    int32_t txRefused;      ///< A frame refused before submission: its error
    uint32_t refusedId;
    Stats counters;
};

/**
 * A UI's end of the packet port: the rtx_addPacketRx() and
 * rtx_addPacketTx() of a UI whose radio is on another processor. Received
 * frames fill the descriptors submitted, or wait in a small backlog for the
 * next one; a frame to send goes to the radio, and its descriptor completes
 * when the radio answers.
 */
class PacketProxy
{
public:
    /**
     * Constructor.
     *
     * @param node: the UI's node.
     */
    explicit PacketProxy(Node &node);

    /**
     * Destructor.
     */
    ~PacketProxy();

    /**
     * Submit a receive descriptor. Any thread.
     *
     * @param packet: the descriptor, its status idle.
     * @return zero on success, -EPERM if it is not idle, -EINVAL without a
     * buffer, -EAGAIN if too many are submitted.
     */
    int addRx(struct pktDesc *packet);

    /**
     * Submit a transmit descriptor. Any thread.
     *
     * @param packet: the descriptor, its status idle.
     * @return zero on success, -EPERM if it is not idle, -EINVAL without a
     * buffer or longer than the port carries, -EBUSY while another frame is
     * on its way, -ENOTCONN without the radio, -EAGAIN if the link had no
     * room.
     */
    int addTx(struct pktDesc *packet);

    /**
     * Give up on a frame the radio did not answer for, or that a link
     * going down lost. Peer thread.
     *
     * @param now: current time, ms.
     */
    void task(const long long now);

private:
    static void onMessage(void *ctx, const PacketMsg &msg);
    void fill(struct pktDesc *pkt, const uint8_t *data, size_t len);

    static constexpr size_t RX_SLOTS = 2; ///< Descriptors submitted
    static constexpr size_t BACKLOG = 2;  ///< Frames waiting for one
    /// The radio's answer comes within the frame's channel access (5 s) and
    /// airtime: past this the frame failed
    static constexpr long long TX_ANSWER_MS = 15000;

    Node &node;
    pthread_mutex_t mutex;
    std::array<struct pktDesc *, RX_SLOTS> rx;
    std::array<std::array<uint8_t, PACKET_MAX>, BACKLOG> backlog;
    std::array<uint16_t, BACKLOG> backlogLen;
    size_t backlogHead;
    size_t backlogCount;
    struct pktDesc *tx;
    PacketMsg out;
    long long txSentAt;
    uint32_t txId;
};

} // namespace peer

#endif // PEER_PACKETS_H

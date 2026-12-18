/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "Packets.hpp"
#include <cerrno>
#include <cstring>

using namespace peer;

PacketRelay::PacketRelay(Node &node, Submit rx, Submit tx) :
    node(node), submitRx(rx), submitTx(tx), rxDesc(), txDesc(), rxBuf(),
    txBuf(), out(), rxRetryAt(0), txId(0), txLen(0), rxMode(0), rxReceiver(0),
    txQueued(false), txBusy(false), txRefused(0), refusedId(0), counters()
{
    pthread_mutex_init(&mutex, nullptr);
    rxDesc.status = PKT_STATUS_IDLE;
    txDesc.status = PKT_STATUS_IDLE;
    node.setPacketHandler(onMessage, this);
}

PacketRelay::~PacketRelay()
{
    node.setPacketHandler(nullptr, nullptr);
    pthread_mutex_destroy(&mutex);
}

void PacketRelay::onMessage(void *ctx, const PacketMsg &msg)
{
    PacketRelay &r = *static_cast<PacketRelay *>(ctx);

    if (msg.which_msg != PacketMsg_tx_tag)
        return;

    const PacketFrame &f = msg.msg.tx;
    pthread_mutex_lock(&r.mutex);
    if (r.txQueued || r.txBusy || (f.data.size == 0)) {
        // One frame at a time, as the packet modes take them
        r.txRefused = r.txQueued || r.txBusy ? -EBUSY : -EINVAL;
        r.refusedId = f.id;
    } else {
        memcpy(r.txBuf.data(), f.data.bytes, f.data.size);
        r.txLen = f.data.size;
        r.txId = f.id;
        r.txQueued = true;
    }
    pthread_mutex_unlock(&r.mutex);
}

void PacketRelay::finishTx(const int32_t result)
{
    memset(&out, 0, sizeof(out));
    out.which_msg = PacketMsg_done_tag;
    out.msg.done.has_id = true;
    out.msg.done.id = txId;
    out.msg.done.has_result = true;
    out.msg.done.result = result;
    (void)node.sendPacket(out);

    if (result >= 0)
        counters.tx++;
    else
        counters.txFail++;
}

int PacketRelay::forward(const uint8_t mode, const uint8_t receiver,
                         const uint8_t *frame, const size_t len)
{
    if ((len == 0) || (len > PACKET_MAX))
        return -EINVAL;

    memset(&out, 0, sizeof(out));
    out.which_msg = PacketMsg_rx_tag;
    out.msg.rx.has_mode = true;
    out.msg.rx.mode = mode;
    out.msg.rx.has_receiver = true;
    out.msg.rx.receiver = receiver;
    out.msg.rx.has_data = true;
    out.msg.rx.data.size = static_cast<pb_size_t>(len);
    memcpy(out.msg.rx.data.bytes, frame, len);

    const int ret = node.sendPacket(out);
    if (ret == 0)
        counters.rx++;
    else
        counters.lost++;
    return ret;
}

void PacketRelay::task(const long long now, const uint8_t mode,
                       const uint8_t receiver)
{
    // A frame received: on to the UIs
    switch (rxDesc.status) {
        case PKT_STATUS_DONE:
            if (rxDesc.res > 0)
                (void)forward(rxMode, rxReceiver, rxBuf.data(),
                              static_cast<size_t>(rxDesc.res));
            rxDesc.status = PKT_STATUS_IDLE;
            break;
        case PKT_STATUS_ERROR:
            // Cancelled by a mode change: submitted again at once
            rxDesc.status = PKT_STATUS_IDLE;
            break;
        default:
            break;
    }

    // Submitted again while the mode takes them; a mode without packets
    // refuses it, asked again now and then
    if ((rxDesc.status == PKT_STATUS_IDLE) && (now >= rxRetryAt)) {
        rxDesc.buffer = rxBuf.data();
        rxDesc.size = rxBuf.size();
        rxDesc.res = 0;
        rxMode = mode;
        rxReceiver = receiver;
        if (submitRx(&rxDesc) != 0)
            rxRetryAt = now + RX_RETRY_MS;
    }

    // A frame sent: how it went
    if (txBusy
        && ((txDesc.status == PKT_STATUS_DONE)
            || (txDesc.status == PKT_STATUS_ERROR))) {
        finishTx(static_cast<int32_t>(txDesc.res));
        txDesc.status = PKT_STATUS_IDLE;
        pthread_mutex_lock(&mutex);
        txBusy = false;
        pthread_mutex_unlock(&mutex);
    }

    pthread_mutex_lock(&mutex);
    const int32_t refused = txRefused;
    const uint32_t refusedFor = refusedId;
    txRefused = 0;
    const bool queued = txQueued;
    pthread_mutex_unlock(&mutex);

    if (refused != 0) {
        const uint32_t keep = txId;
        txId = refusedFor;
        finishTx(refused);
        txId = keep;
    }

    // A UI's frame: to the rtx
    if (queued) {
        txDesc.buffer = txBuf.data();
        txDesc.size = txLen;
        txDesc.res = 0;
        const int ret = submitTx(&txDesc);
        pthread_mutex_lock(&mutex);
        txQueued = false;
        txBusy = (ret == 0);
        pthread_mutex_unlock(&mutex);
        if (ret != 0)
            finishTx(ret);
    }
}

PacketProxy::PacketProxy(Node &node) :
    node(node), rx(), backlog(), backlogLen(), backlogHead(0), backlogCount(0),
    tx(nullptr), out(), txSentAt(0), txId(0)
{
    pthread_mutex_init(&mutex, nullptr);
    node.setPacketHandler(onMessage, this);
}

PacketProxy::~PacketProxy()
{
    node.setPacketHandler(nullptr, nullptr);
    pthread_mutex_destroy(&mutex);
}

void PacketProxy::fill(struct pktDesc *pkt, const uint8_t *data, size_t len)
{
    if (len > pkt->size) {
        pkt->res = -EMSGSIZE;
        pkt->status = PKT_STATUS_ERROR;
        return;
    }

    memcpy(pkt->buffer, data, len);
    pkt->res = static_cast<ssize_t>(len);
    pkt->status = PKT_STATUS_DONE;
}

void PacketProxy::onMessage(void *ctx, const PacketMsg &msg)
{
    PacketProxy &p = *static_cast<PacketProxy *>(ctx);

    pthread_mutex_lock(&p.mutex);
    if (msg.which_msg == PacketMsg_rx_tag) {
        const PacketFrame &f = msg.msg.rx;
        struct pktDesc *pkt = nullptr;
        for (size_t i = 0; i < RX_SLOTS; i++) {
            if (p.rx[i] != nullptr) {
                pkt = p.rx[i];
                // In order: the rest move up
                for (size_t j = i; j + 1 < RX_SLOTS; j++)
                    p.rx[j] = p.rx[j + 1];
                p.rx[RX_SLOTS - 1] = nullptr;
                break;
            }
        }

        if (pkt != nullptr) {
            p.fill(pkt, f.data.bytes, f.data.size);
        } else if (f.data.size > 0) {
            // No descriptor yet: kept for the next, the oldest dropped
            const size_t at = (p.backlogHead + p.backlogCount) % BACKLOG;
            memcpy(p.backlog[at].data(), f.data.bytes, f.data.size);
            p.backlogLen[at] = f.data.size;
            if (p.backlogCount < BACKLOG)
                p.backlogCount++;
            else
                p.backlogHead = (p.backlogHead + 1) % BACKLOG;
        }
    } else if (msg.which_msg == PacketMsg_done_tag) {
        const PacketDone &d = msg.msg.done;
        if ((p.tx != nullptr) && (d.id == p.txId)) {
            p.tx->res = d.result;
            p.tx->status = (d.result < 0) ? PKT_STATUS_ERROR : PKT_STATUS_DONE;
            p.tx = nullptr;
        }
    }
    pthread_mutex_unlock(&p.mutex);
}

int PacketProxy::addRx(struct pktDesc *packet)
{
    if (packet->status != PKT_STATUS_IDLE)
        return -EPERM;
    if ((packet->buffer == nullptr) || (packet->size == 0))
        return -EINVAL;

    int ret = -EAGAIN;
    pthread_mutex_lock(&mutex);
    packet->res = 0;
    if (backlogCount > 0) {
        packet->status = PKT_STATUS_SUBMITTED;
        fill(packet, backlog[backlogHead].data(), backlogLen[backlogHead]);
        backlogHead = (backlogHead + 1) % BACKLOG;
        backlogCount--;
        ret = 0;
    } else {
        for (size_t i = 0; i < RX_SLOTS; i++) {
            if (rx[i] == nullptr) {
                packet->status = PKT_STATUS_SUBMITTED;
                rx[i] = packet;
                ret = 0;
                break;
            }
        }
    }
    pthread_mutex_unlock(&mutex);

    return ret;
}

int PacketProxy::addTx(struct pktDesc *packet)
{
    if (packet->status != PKT_STATUS_IDLE)
        return -EPERM;
    if ((packet->buffer == nullptr) || (packet->size == 0)
        || (packet->size > PACKET_MAX))
        return -EINVAL;

    pthread_mutex_lock(&mutex);
    if (tx != nullptr) {
        pthread_mutex_unlock(&mutex);
        return -EBUSY;
    }

    txId++;
    memset(&out, 0, sizeof(out));
    out.which_msg = PacketMsg_tx_tag;
    out.msg.tx.has_id = true;
    out.msg.tx.id = txId;
    out.msg.tx.has_data = true;
    out.msg.tx.data.size = static_cast<pb_size_t>(packet->size);
    memcpy(out.msg.tx.data.bytes, packet->buffer, packet->size);

    packet->status = PKT_STATUS_SUBMITTED;
    packet->res = 0;
    tx = packet;
    txSentAt = -1; // the peer thread's clock starts it
    pthread_mutex_unlock(&mutex);

    // Sent outside the proxy's lock: the node's handler takes it
    const int ret = node.sendPacket(out);
    if (ret != 0) {
        pthread_mutex_lock(&mutex);
        if (tx == packet)
            tx = nullptr;
        pthread_mutex_unlock(&mutex);
        packet->status = PKT_STATUS_IDLE;
        return (ret == -ENOTCONN) ? -ENOTCONN : -EAGAIN;
    }

    return 0;
}

void PacketProxy::task(const long long now)
{
    // A link that went down took the frame, or its answer, with it
    const bool up = node.linkUp();

    pthread_mutex_lock(&mutex);
    if ((tx != nullptr) && !up) {
        tx->res = -ENOTCONN;
        tx->status = PKT_STATUS_ERROR;
        tx = nullptr;
    }
    if ((tx != nullptr) && (txSentAt < 0))
        txSentAt = now;
    if ((tx != nullptr) && ((now - txSentAt) > TX_ANSWER_MS)) {
        tx->res = -ETIMEDOUT;
        tx->status = PKT_STATUS_ERROR;
        tx = nullptr;
    }
    pthread_mutex_unlock(&mutex);
}

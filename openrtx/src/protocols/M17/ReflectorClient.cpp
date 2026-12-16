/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <algorithm>
#include <cstring>
#include "protocols/M17/ReflectorClient.hpp"

using namespace M17;

constexpr int64_t ReflectorClient::CONNECT_RETRY_MS;
constexpr int64_t ReflectorClient::REFUSED_RETRY_MS;
constexpr int64_t ReflectorClient::KEEPALIVE_TIMEOUT_MS;
constexpr int64_t ReflectorClient::STREAM_MAX_MS;
constexpr std::array<uint8_t, 4> ReflectorClient::MAGIC_CONN;
constexpr std::array<uint8_t, 4> ReflectorClient::MAGIC_ACKN;
constexpr std::array<uint8_t, 4> ReflectorClient::MAGIC_NACK;
constexpr std::array<uint8_t, 4> ReflectorClient::MAGIC_PING;
constexpr std::array<uint8_t, 4> ReflectorClient::MAGIC_PONG;
constexpr std::array<uint8_t, 4> ReflectorClient::MAGIC_DISC;

/**
 * Check the magic number opening a packet.
 *
 * @param packet: pointer to the packet, at least four bytes long.
 * @param magic: expected magic number.
 * @return true if the packet opens with the magic number.
 */
static bool hasMagic(const uint8_t *packet, const std::array<uint8_t, 4> &magic)
{
    return memcmp(packet, magic.data(), magic.size()) == 0;
}

ReflectorClient::ReflectorClient()
{
    callsign.fill(0x00);
    module = 'A';
    txStreamId = 0;
    reset();
}

ReflectorClient::~ReflectorClient()
{
}

void ReflectorClient::reset()
{
    state = ReflectorState::IDLE;
    lastConnect = 0;
    lastKeepalive = 0;
    txStart = 0;
    rxPacket.clear();
    rxFrame.clear();
    txFrameNum = 0;
    pongPending = false;
}

void ReflectorClient::connect(const Callsign &source, const char mod,
                              const int64_t now)
{
    reset();

    callsign = source;
    module = mod;

    // Stream identifiers only have to differ from one stream to the next:
    // start their sequence from the time and the callsign
    uint16_t seed = (callsign[4] << 8) | callsign[5];
    txStreamId ^= static_cast<uint16_t>(now) ^ seed;

    // Make the first link request due at once
    lastConnect = now - CONNECT_RETRY_MS;
    state = ReflectorState::CONNECTING;
}

size_t ReflectorClient::disconnect(packet_t &packet)
{
    bool wasIdle = (state == ReflectorState::IDLE);
    reset();

    if (wasIdle)
        return 0;

    return encodeControl(MAGIC_DISC, packet);
}

size_t ReflectorClient::update(const int64_t now, packet_t &packet)
{
    switch (state) {
        case ReflectorState::CONNECTING:
            if ((now - lastConnect) < CONNECT_RETRY_MS)
                return 0;

            return encodeConnect(now, packet);

        case ReflectorState::REFUSED:
            if ((now - lastConnect) < REFUSED_RETRY_MS)
                return 0;

            return encodeConnect(now, packet);

        case ReflectorState::CONNECTED:
            if ((now - lastKeepalive) > KEEPALIVE_TIMEOUT_MS) {
                pongPending = false;
                return encodeConnect(now, packet);
            }

            if (pongPending) {
                pongPending = false;
                return encodeControl(MAGIC_PONG, packet);
            }

            return 0;

        default:
            return 0;
    }
}

ReflectorRx ReflectorClient::receive(const uint8_t *packet, const size_t len,
                                     const int64_t now)
{
    if (len < MAGIC_SIZE)
        return ReflectorRx::NONE;

    switch (state) {
        case ReflectorState::CONNECTING:
            // The answers to a client are the bare magic number, the refusal
            // sent to a reflector also carries a callsign
            if ((len == MAGIC_SIZE) && hasMagic(packet, MAGIC_ACKN)) {
                state = ReflectorState::CONNECTED;
                lastKeepalive = now;
            } else if (hasMagic(packet, MAGIC_NACK)) {
                state = ReflectorState::REFUSED;
            }

            return ReflectorRx::NONE;

        case ReflectorState::CONNECTED:
            if ((len == CONTROL_SIZE) && hasMagic(packet, MAGIC_PING)) {
                lastKeepalive = now;
                pongPending = true;
                return ReflectorRx::NONE;
            }

            if ((len == CONTROL_SIZE) && hasMagic(packet, MAGIC_PONG)) {
                lastKeepalive = now;
                return ReflectorRx::NONE;
            }

            // The reflector dropped the link: ask for it again, in a while
            if (hasMagic(packet, MAGIC_DISC)) {
                state = ReflectorState::CONNECTING;
                lastConnect = now;
                pongPending = false;
                return ReflectorRx::NONE;
            }

            // Traffic of the module is a sign of life of the link, too
            if (rxFrame.load(packet, len)) {
                lastKeepalive = now;
                return ReflectorRx::STREAM;
            }

            if (rxPacket.load(packet, len)) {
                lastKeepalive = now;
                return ReflectorRx::PACKET;
            }

            return ReflectorRx::NONE;

        default:
            return ReflectorRx::NONE;
    }
}

void ReflectorClient::startStream(const int64_t now)
{
    // 16 bit xorshift generator: it never gives zero from a non-zero state,
    // and zero is an identifier that mrefd does not accept
    if (txStreamId == 0)
        txStreamId = 1;

    txStreamId ^= txStreamId << 7;
    txStreamId ^= txStreamId >> 9;
    txStreamId ^= txStreamId << 8;
    txFrameNum = 0;
    txStart = now;
}

bool ReflectorClient::streamOver(const int64_t now) const
{
    if (state != ReflectorState::CONNECTED)
        return true;

    return (now - txStart) >= STREAM_MAX_MS;
}

size_t ReflectorClient::encodeStreamFrame(LinkSetupFrame &lsf,
                                          const payload_t &payload,
                                          const bool isLast, packet_t &packet)
{
    if (state != ReflectorState::CONNECTED)
        return 0;

    IpFrame frame;
    frame.setStreamId(txStreamId);
    frame.setLsf(lsf);
    frame.setFrameNumber(txFrameNum);
    frame.setPayload(payload);
    if (isLast)
        frame.lastFrame();

    txFrameNum = (txFrameNum + 1) & FN_MASK;
    frame.updateCrc();
    std::copy(frame.data(), frame.data() + IpFrame::SIZE, packet.begin());

    return IpFrame::SIZE;
}

size_t ReflectorClient::encodeControl(const std::array<uint8_t, 4> &magic,
                                      packet_t &packet) const
{
    auto it = std::copy(magic.begin(), magic.end(), packet.begin());
    std::copy(callsign.begin(), callsign.end(), it);

    return CONTROL_SIZE;
}

size_t ReflectorClient::encodeConnect(const int64_t now, packet_t &packet)
{
    state = ReflectorState::CONNECTING;
    lastConnect = now;

    encodeControl(MAGIC_CONN, packet);
    packet[CONTROL_SIZE] = module;

    return CONNECT_SIZE;
}

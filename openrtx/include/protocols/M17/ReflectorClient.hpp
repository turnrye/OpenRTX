/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef REFLECTORCLIENT_H
#define REFLECTORCLIENT_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include "protocols/M17/Callsign.hpp"
#include "protocols/M17/Datatypes.hpp"
#include "protocols/M17/IpFrame.hpp"
#include "protocols/M17/IpPacket.hpp"
#include "protocols/M17/LinkSetupFrame.hpp"

namespace M17
{

/**
 * Status of the link with a reflector.
 */
enum class ReflectorState : uint8_t {
    IDLE = 0,       ///< No link requested.
    CONNECTING = 1, ///< Link requested, waiting for the reflector's answer.
    CONNECTED = 2,  ///< Linked to the reflector module.
    REFUSED = 3,    ///< The reflector refused the link, will ask again later.
};

/**
 * What a datagram received from a reflector turned out to be.
 */
enum class ReflectorRx : uint8_t {
    NONE = 0,   ///< Nothing for the application.
    STREAM = 1, ///< A frame of a stream, see ReflectorClient::getFrame().
    PACKET = 2, ///< A whole packet, see ReflectorClient::getPacket().
};

/**
 * Client side of the link with an M17 reflector, as spoken by mrefd: it links
 * to one module of the reflector, keeps the link alive, hands out the stream
 * frames and the packets received from the module and frames the stream sent
 * to it. A packet to send is an IpPacket, sent as it is once the link is up.
 *
 * The stream frames are handed out as they come: putting them back in order
 * and telling one stream from the next is left to a JitterBuffer.
 *
 * The class does no I/O. The application passes it each datagram received from
 * the reflector, together with the current time, and sends to the reflector
 * the datagrams the class hands out. The transport is UDP, the reflectors
 * listening by default on port 17000.
 *
 * The control packets and the keep-alive timing come from mrefd's packet
 * description, the stream frames are those of the IpFrame class:
 * https://github.com/n7tae/mrefd/blob/main/Packet-Description.md
 */
class ReflectorClient
{
public:
    /**
     * Buffer for a datagram exchanged with the reflector.
     */
    using packet_t = std::array<uint8_t, IpFrame::SIZE>;

    /**
     * Constructor.
     */
    ReflectorClient();

    /**
     * Destructor.
     */
    ~ReflectorClient();

    /**
     * Drop the link and any stream without telling the reflector, going back
     * to the idle state.
     */
    void reset();

    /**
     * Start linking to a module of the reflector. The link request goes out
     * with the next call of update() and is repeated until the reflector
     * answers.
     *
     * @param source: callsign of this station.
     * @param mod: reflector module, a letter from 'A' to 'Z'.
     * @param now: current time, in milliseconds.
     */
    void connect(const Callsign &source, const char mod, const int64_t now);

    /**
     * Leave the reflector, going back to the idle state.
     *
     * @param packet: datagram to send to the reflector.
     * @return length of the datagram in bytes, zero if there was no link to
     * leave and nothing has to be sent.
     */
    size_t disconnect(packet_t &packet);

    /**
     * Advance the link state machine: request the link again when it is time
     * to, answer the reflector's keep-alive and detect the loss of the link.
     *
     * @param now: current time, in milliseconds.
     * @param packet: datagram to send to the reflector.
     * @return length of the datagram in bytes, zero if nothing has to be sent.
     */
    size_t update(const int64_t now, packet_t &packet);

    /**
     * Handle a datagram received from the reflector, which can be as long as
     * IpPacket::MAX_SIZE.
     *
     * @param packet: pointer to the datagram.
     * @param len: length of the datagram, in bytes.
     * @param now: current time, in milliseconds.
     * @return what the datagram carries for the application.
     */
    ReflectorRx receive(const uint8_t *packet, const size_t len,
                        const int64_t now);

    /**
     * Begin a new outgoing stream: it gets a new stream identifier and its
     * frame numbers start from zero.
     *
     * @param now: current time, in milliseconds.
     */
    void startStream(const int64_t now);

    /**
     * Check if the outgoing stream has to end: because the link it was going
     * over is no longer there, or because it lasted for STREAM_MAX_MS.
     *
     * @param now: current time, in milliseconds.
     * @return true if the stream is to be closed.
     */
    bool streamOver(const int64_t now) const;

    /**
     * Frame the next frame of the outgoing stream.
     *
     * @param lsf: Link Setup Frame of the stream.
     * @param payload: payload of the stream frame.
     * @param isLast: true if this is the last frame of the stream.
     * @param packet: datagram to send to the reflector.
     * @return length of the datagram in bytes, zero if there is no link and
     * nothing has to be sent.
     */
    size_t encodeStreamFrame(LinkSetupFrame &lsf, const payload_t &payload,
                             const bool isLast, packet_t &packet);

    /**
     * Get the status of the link.
     *
     * @return status of the link with the reflector.
     */
    ReflectorState getState() const
    {
        return state;
    }

    /**
     * Get the callsign the link was requested with.
     *
     * @return the encoded callsign passed to the latest connect() call.
     */
    const call_t &getCallsign() const
    {
        return callsign;
    }

    /**
     * Get the latest stream frame received.
     *
     * @return the frame, valid after receive() returned ReflectorRx::STREAM.
     */
    const IpFrame &getFrame() const
    {
        return rxFrame;
    }

    /**
     * Get the latest packet received.
     *
     * @return the packet, valid after receive() returned ReflectorRx::PACKET.
     */
    const IpPacket &getPacket() const
    {
        return rxPacket;
    }

    /// Time between two link requests left without an answer.
    static constexpr int64_t CONNECT_RETRY_MS = 5000;

    /// Time before asking again for a link the reflector refused.
    static constexpr int64_t REFUSED_RETRY_MS = 30000;

    /// The link is lost after this time without a keep-alive: the reflector
    /// sends one about every 3 seconds, Packet-Description.md section 3.6.
    static constexpr int64_t KEEPALIVE_TIMEOUT_MS = 30000;

    /// Longest outgoing stream. A module is one channel for all the stations
    /// linked to it, from anywhere: a PTT left pressed must not hold it for
    /// good. Three minutes is the usual time-out timer of a repeater.
    static constexpr int64_t STREAM_MAX_MS = 180000;

private:
    /**
     * Write a control packet made of a magic number and of the callsign of
     * this station.
     *
     * @param magic: magic number of the packet.
     * @param packet: destination buffer.
     * @return length of the packet, in bytes.
     */
    size_t encodeControl(const std::array<uint8_t, 4> &magic,
                         packet_t &packet) const;

    /**
     * Write a link request and go to the connecting state.
     *
     * @param now: current time, in milliseconds.
     * @param packet: destination buffer.
     * @return length of the packet, in bytes.
     */
    size_t encodeConnect(const int64_t now, packet_t &packet);

    /// Size of the magic number opening each packet.
    static constexpr size_t MAGIC_SIZE = 4;

    /// Size of a packet made of a magic number and of a callsign.
    static constexpr size_t CONTROL_SIZE = 10;

    /// Size of a link request: magic number, callsign and module.
    static constexpr size_t CONNECT_SIZE = 11;

    /// Bitmask for the frame sequence number.
    static constexpr uint16_t FN_MASK = 0x7FFF;

    static constexpr std::array<uint8_t, 4> MAGIC_CONN = { 'C', 'O', 'N', 'N' };
    static constexpr std::array<uint8_t, 4> MAGIC_ACKN = { 'A', 'C', 'K', 'N' };
    static constexpr std::array<uint8_t, 4> MAGIC_NACK = { 'N', 'A', 'C', 'K' };
    static constexpr std::array<uint8_t, 4> MAGIC_PING = { 'P', 'I', 'N', 'G' };
    static constexpr std::array<uint8_t, 4> MAGIC_PONG = { 'P', 'O', 'N', 'G' };
    static constexpr std::array<uint8_t, 4> MAGIC_DISC = { 'D', 'I', 'S', 'C' };

    int64_t lastConnect;   ///< Time of the latest link request.
    int64_t lastKeepalive; ///< Time of the latest sign of life of the link.
    int64_t txStart;       ///< Time the outgoing stream began.
    IpPacket rxPacket;     ///< Latest received packet.
    IpFrame rxFrame;       ///< Latest received stream frame.
    call_t callsign;       ///< Encoded callsign of this station.
    uint16_t txStreamId;   ///< Identifier of the outgoing stream.
    uint16_t txFrameNum;   ///< Number of the next outgoing frame.
    ReflectorState state;  ///< Status of the link.
    char module;           ///< Reflector module.
    bool pongPending;      ///< A keep-alive waits for its answer.
};

} // namespace M17

#endif // REFLECTORCLIENT_H

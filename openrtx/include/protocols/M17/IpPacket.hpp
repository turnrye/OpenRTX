/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef IPPACKET_H
#define IPPACKET_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include "protocols/M17/LinkSetupFrame.hpp"
#include "protocols/M17/m17.h"

namespace M17
{

/**
 * This class describes and handles an M17 packet in its IP framing, the
 * datagram exchanged with reflectors: a whole Link Setup Frame followed by the
 * packet data, that is the application data and their CRC. One datagram
 * carries what goes on the air as a Link Setup Frame and up to 33 packet
 * frames.
 *
 * The layout is the one mrefd gives to its "M17P" packets, see CPacket in its
 * packet.cpp and GetClient() in its protocol.cpp:
 * https://github.com/n7tae/mrefd/blob/main/packet.cpp
 * https://github.com/n7tae/mrefd/blob/main/protocol.cpp
 */
class IpPacket
{
public:
    /**
     * Constructor.
     */
    IpPacket();

    /**
     * Destructor.
     */
    ~IpPacket();

    /**
     * Clear the packet content, leaving only the magic number in place.
     */
    void clear();

    /**
     * Load a received datagram, replacing the packet content.
     *
     * @param datagram: pointer to the datagram.
     * @param len: length of the datagram, in bytes.
     * @return true if the datagram is a packet whose two CRCs match. On false
     * the packet content is left as it was.
     */
    bool load(const uint8_t *datagram, const size_t len);

    /**
     * Set the Link Setup Frame, updating its CRC.
     *
     * @param lsf: Link Setup Frame of the packet.
     */
    void setLsf(LinkSetupFrame &lsf);

    /**
     * Get the Link Setup Frame.
     *
     * @return the Link Setup Frame of the packet.
     */
    LinkSetupFrame getLsf() const;

    /**
     * Set the application data, appending their CRC.
     *
     * @param payload: pointer to the application data.
     * @param len: length of the application data, in bytes.
     * @return false if the length is below MIN_PAYLOAD or above MAX_PAYLOAD,
     * in which case the packet content is left as it was.
     */
    bool setPayload(const uint8_t *payload, const size_t len);

    /**
     * Get the application data.
     *
     * @return a pointer to the payloadSize() bytes of application data.
     */
    const uint8_t *getPayload() const;

    /**
     * Get the length of the application data.
     *
     * @return length of the application data in bytes, zero if none was set.
     */
    size_t payloadSize() const;

    /**
     * Get underlying data.
     *
     * @return a pointer to the size() bytes of the datagram.
     */
    const uint8_t *data() const;

    /**
     * Get the length of the datagram.
     *
     * @return length of the datagram, in bytes.
     */
    size_t size() const;

    /// Shortest application data: mrefd drops the datagrams which are not
    /// longer than 37 bytes, those with less than two bytes of them.
    static constexpr size_t MIN_PAYLOAD = 2;

    /// Longest application data: what fits in 33 packet frames with its CRC.
    static constexpr size_t MAX_PAYLOAD = M17_MAX_PACKET_DATA - 2;

    /// Size of the longest datagram, in bytes.
    static constexpr size_t MAX_SIZE = 34 + MAX_PAYLOAD + 2;

private:
    static constexpr size_t LSF_OFFSET = 4;      ///< Link Setup Frame.
    static constexpr size_t LSF_SIZE = 30;       ///< Size of the above.
    static constexpr size_t TYPE_OFFSET = 16;    ///< TYPE field of the LSF.
    static constexpr size_t PAYLOAD_OFFSET = 34; ///< Application data.
    static constexpr size_t CRC_SIZE = 2;        ///< CRC closing the data.
    static constexpr uint8_t STREAM_BIT = 0x01;  ///< Stream mode, in TYPE.
    static constexpr std::array<uint8_t, 4> MAGIC = { 'M', '1', '7', 'P' };

    std::array<uint8_t, MAX_SIZE> packet; ///< Datagram content.
    size_t length;                        ///< Datagram length.
};

} // namespace M17

#endif // IPPACKET_H

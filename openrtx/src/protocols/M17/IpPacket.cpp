/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <algorithm>
#include <cstring>
#include "core/crc.h"
#include "protocols/M17/IpPacket.hpp"

using namespace M17;

constexpr size_t IpPacket::MIN_PAYLOAD;
constexpr size_t IpPacket::MAX_PAYLOAD;
constexpr size_t IpPacket::MAX_SIZE;
constexpr std::array<uint8_t, 4> IpPacket::MAGIC;

IpPacket::IpPacket()
{
    clear();
}

IpPacket::~IpPacket()
{
}

void IpPacket::clear()
{
    packet.fill(0x00);
    std::copy(MAGIC.begin(), MAGIC.end(), packet.begin());
    length = PAYLOAD_OFFSET;
}

bool IpPacket::load(const uint8_t *datagram, const size_t len)
{
    if ((len < (PAYLOAD_OFFSET + MIN_PAYLOAD + CRC_SIZE)) || (len > MAX_SIZE))
        return false;

    if (memcmp(datagram, MAGIC.data(), MAGIC.size()) != 0)
        return false;

    // The TYPE field is big-endian: its second byte tells packets from streams
    if ((datagram[TYPE_OFFSET + 1] & STREAM_BIT) != 0)
        return false;

    // The CRC of a block followed by its own big-endian CRC is zero
    if (crc_m17(&datagram[LSF_OFFSET], LSF_SIZE) != 0)
        return false;

    if (crc_m17(&datagram[PAYLOAD_OFFSET], len - PAYLOAD_OFFSET) != 0)
        return false;

    memcpy(packet.data(), datagram, len);
    length = len;

    return true;
}

void IpPacket::setLsf(LinkSetupFrame &lsf)
{
    lsf.updateCrc();
    memcpy(&packet[LSF_OFFSET], lsf.getData(), LSF_SIZE);
}

LinkSetupFrame IpPacket::getLsf() const
{
    LinkSetupFrame lsf;
    memcpy(&lsf.data, &packet[LSF_OFFSET], LSF_SIZE);

    return lsf;
}

bool IpPacket::setPayload(const uint8_t *payload, const size_t len)
{
    if ((len < MIN_PAYLOAD) || (len > MAX_PAYLOAD))
        return false;

    memcpy(&packet[PAYLOAD_OFFSET], payload, len);

    uint16_t crc = crc_m17(payload, len);
    packet[PAYLOAD_OFFSET + len] = crc >> 8;
    packet[PAYLOAD_OFFSET + len + 1] = crc & 0xFF;
    length = PAYLOAD_OFFSET + len + CRC_SIZE;

    return true;
}

const uint8_t *IpPacket::getPayload() const
{
    return &packet[PAYLOAD_OFFSET];
}

size_t IpPacket::payloadSize() const
{
    if (length <= (PAYLOAD_OFFSET + CRC_SIZE))
        return 0;

    return length - PAYLOAD_OFFSET - CRC_SIZE;
}

const uint8_t *IpPacket::data() const
{
    return packet.data();
}

size_t IpPacket::size() const
{
    return length;
}

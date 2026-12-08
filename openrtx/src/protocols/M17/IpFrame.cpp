/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <algorithm>
#include <cstring>
#include "core/crc.h"
#include "protocols/M17/IpFrame.hpp"

using namespace M17;

constexpr size_t IpFrame::SIZE;
constexpr std::array<uint8_t, 4> IpFrame::MAGIC;

IpFrame::IpFrame()
{
    clear();
}

IpFrame::~IpFrame()
{
}

void IpFrame::clear()
{
    frame.fill(0x00);
    std::copy(MAGIC.begin(), MAGIC.end(), frame.begin());
}

bool IpFrame::load(const uint8_t *packet, const size_t len)
{
    if (len != SIZE)
        return false;

    if (memcmp(packet, MAGIC.data(), MAGIC.size()) != 0)
        return false;

    // The CRC of a block followed by its own big-endian CRC is zero
    if (crc_m17(packet, SIZE) != 0)
        return false;

    memcpy(frame.data(), packet, SIZE);
    return true;
}

void IpFrame::setStreamId(const uint16_t streamId)
{
    set16(SID_OFFSET, streamId);
}

uint16_t IpFrame::getStreamId() const
{
    return get16(SID_OFFSET);
}

void IpFrame::setLsf(LinkSetupFrame &lsf)
{
    memcpy(&frame[LSD_OFFSET], lsf.getData(), LSD_SIZE);
}

LinkSetupFrame IpFrame::getLsf() const
{
    LinkSetupFrame lsf;
    memcpy(&lsf.data, &frame[LSD_OFFSET], LSD_SIZE);
    lsf.updateCrc();

    return lsf;
}

void IpFrame::setFrameNumber(const uint16_t seqNum)
{
    uint16_t eos = get16(FN_OFFSET) & EOS_BIT;
    set16(FN_OFFSET, eos | (seqNum & FN_MASK));
}

void IpFrame::lastFrame()
{
    set16(FN_OFFSET, get16(FN_OFFSET) | EOS_BIT);
}

uint16_t IpFrame::getFrameNumber() const
{
    return get16(FN_OFFSET) & FN_MASK;
}

bool IpFrame::isLastFrame() const
{
    return (get16(FN_OFFSET) & EOS_BIT) != 0;
}

void IpFrame::setPayload(const payload_t &payload)
{
    std::copy(payload.begin(), payload.end(), &frame[PAYLOAD_OFFSET]);
}

const uint8_t *IpFrame::getPayload() const
{
    return &frame[PAYLOAD_OFFSET];
}

void IpFrame::updateCrc()
{
    set16(CRC_OFFSET, crc_m17(frame.data(), CRC_OFFSET));
}

const uint8_t *IpFrame::data() const
{
    return frame.data();
}

uint16_t IpFrame::get16(const size_t offset) const
{
    return (static_cast<uint16_t>(frame[offset]) << 8) | frame[offset + 1];
}

void IpFrame::set16(const size_t offset, const uint16_t value)
{
    frame[offset] = value >> 8;
    frame[offset + 1] = value & 0xFF;
}

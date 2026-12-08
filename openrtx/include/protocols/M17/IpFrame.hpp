/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef IPFRAME_H
#define IPFRAME_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include "protocols/M17/Datatypes.hpp"
#include "protocols/M17/LinkSetupFrame.hpp"

namespace M17
{

/**
 * This class describes and handles an M17 stream frame in its IP framing, the
 * datagram exchanged with reflectors: a stream identifier, the link setup data
 * and the content of one stream frame, protected by a CRC.
 *
 * The layout comes from the "Standard IP Framing" section of the "IP
 * Networking" chapter of the M17 specification, revision 1.4.0. Revision 1.5.0
 * dropped that chapter and the current revision has no replacement for it:
 * https://github.com/M17-Project/M17_spec/blob/a3740a68bcc0475462e4802c4400b321638f553c/M17_spec.tex#L1487
 * The mrefd reflector uses the same layout, see CPacket in its packet.cpp:
 * https://github.com/n7tae/mrefd/blob/main/packet.cpp
 */
class IpFrame
{
public:
    /**
     * Constructor.
     */
    IpFrame();

    /**
     * Destructor.
     */
    ~IpFrame();

    /**
     * Clear the frame content, leaving only the magic number in place.
     */
    void clear();

    /**
     * Load a received datagram, replacing the frame content.
     *
     * @param packet: pointer to the datagram.
     * @param len: length of the datagram, in bytes.
     * @return true if the datagram is a stream frame with a matching CRC. On
     * false the frame content is left as it was.
     */
    bool load(const uint8_t *packet, const size_t len);

    /**
     * Set the stream identifier.
     *
     * @param streamId: identifier of the stream the frame belongs to.
     */
    void setStreamId(const uint16_t streamId);

    /**
     * Get the stream identifier.
     *
     * @return identifier of the stream the frame belongs to.
     */
    uint16_t getStreamId() const;

    /**
     * Set the link setup data from a Link Setup Frame.
     *
     * @param lsf: Link Setup Frame of the stream.
     */
    void setLsf(LinkSetupFrame &lsf);

    /**
     * Get the link setup data as a Link Setup Frame with a valid CRC.
     *
     * @return the Link Setup Frame of the stream.
     */
    LinkSetupFrame getLsf() const;

    /**
     * Set the frame sequence number, leaving the end of stream flag as it is.
     *
     * @param seqNum: frame number, between 0 and 0x7FFF.
     */
    void setFrameNumber(const uint16_t seqNum);

    /**
     * Mark this frame as the last one of its stream.
     */
    void lastFrame();

    /**
     * Get the frame sequence number.
     *
     * @return frame number, between 0 and 0x7FFF.
     */
    uint16_t getFrameNumber() const;

    /**
     * Check if this frame is the last one of its stream.
     *
     * @return true if the frame has the end of stream flag set.
     */
    bool isLastFrame() const;

    /**
     * Set the payload.
     *
     * @param payload: payload of the stream frame.
     */
    void setPayload(const payload_t &payload);

    /**
     * Get the payload.
     *
     * @return a pointer to the 16 bytes of payload.
     */
    const uint8_t *getPayload() const;

    /**
     * Compute a new CRC over the frame content and update the corresponding
     * field.
     */
    void updateCrc();

    /**
     * Get underlying data.
     *
     * @return a pointer to the SIZE bytes of the datagram.
     */
    const uint8_t *data() const;

    static constexpr size_t SIZE = 54; ///< Datagram size, in bytes.

private:
    /**
     * Read a big-endian 16 bit field.
     *
     * @param offset: position of the field.
     * @return field value.
     */
    uint16_t get16(const size_t offset) const;

    /**
     * Write a big-endian 16 bit field.
     *
     * @param offset: position of the field.
     * @param value: field value.
     */
    void set16(const size_t offset, const uint16_t value);

    static constexpr size_t SID_OFFSET = 4;      ///< Stream identifier.
    static constexpr size_t LSD_OFFSET = 6;      ///< DST, SRC, TYPE, META.
    static constexpr size_t LSD_SIZE = 28;       ///< Size of the above.
    static constexpr size_t FN_OFFSET = 34;      ///< Frame number.
    static constexpr size_t PAYLOAD_OFFSET = 36; ///< Stream frame payload.
    static constexpr size_t CRC_OFFSET = 52;     ///< CRC of all the above.
    static constexpr uint16_t EOS_BIT = 0x8000;  ///< End of stream flag.
    static constexpr uint16_t FN_MASK = 0x7FFF;  ///< Frame sequence number.
    static constexpr std::array<uint8_t, 4> MAGIC = { 'M', '1', '7', ' ' };

    std::array<uint8_t, SIZE> frame; ///< Datagram content.
};

} // namespace M17

#endif // IPFRAME_H

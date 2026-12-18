/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_LINK_CONTROL_H
#define P25_LINK_CONTROL_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "protocols/P25/Tsbk.hpp"
#include <cstddef>
#include <cstdint>

namespace P25
{

/**
 * The link control words a trunked voice channel sends, in its LDU1s and in
 * the terminators with link control (TDULC) between and after the overs
 * (TIA-102.AABF-D 7.3): who is talking, the other calls in progress on the
 * site, and the release of the channel.
 *
 * A link control word is nine octets: the LCF (protected flag, implicit
 * MFID flag and LCO), then, unless the MFID is implicit, the MFID, and the
 * arguments. Protected words and those of another manufacturer are left
 * undecoded.
 */
class LinkControl
{
public:
    /**
     * LCF values of the words decoded: the protected flag clear, the
     * implicit MFID flag as each word is sent, and the LCO.
     */
    enum Lcf : uint8_t {
        GRP_V_CH_USR = 0x00,      ///< Group voice channel user.
        UU_V_CH_USR = 0x03,       ///< Unit to unit voice channel user.
        GRP_V_CH_UPDT = 0x42,     ///< Group voice channel update.
        GRP_V_CH_UPDT_EXP = 0x44, ///< ... with explicit channels.
        CALL_TERM = 0x4F,         ///< Call termination or cancellation.
    };

    /**
     * What a decoded word carries.
     */
    enum class Kind : uint8_t {
        NONE,             ///< Nothing decoded.
        GROUP_VOICE,      ///< A group call on this channel.
        UNIT_VOICE,       ///< A unit to unit call on this channel.
        GROUP_UPDATE,     ///< Calls in progress elsewhere, update().
        CALL_TERMINATION, ///< The channel is released.
    };

    /// Octets of a link control word.
    static constexpr size_t BYTES = 9;

    /**
     * Constructor.
     */
    LinkControl();

    /**
     * Destructor.
     */
    ~LinkControl();

    /**
     * Decode a link control word whose FEC is valid.
     *
     * @param octets: the word, BYTES octets.
     * @return true if it is one of the words decoded.
     */
    bool decode(const uint8_t *octets);

    /**
     * Read and correct the link control word of a TDULC.
     *
     * @param unit: the TDULC as received, from its frame sync on.
     * @param octets: the word, BYTES octets.
     * @return true if the word is valid or has been corrected.
     */
    static bool fromTdulc(const uint8_t *unit, uint8_t *octets);

    /**
     * Write a link control word into a TDULC, with its FEC.
     *
     * @param octets: the word, BYTES octets.
     * @param unit: the TDULC, from its frame sync on.
     */
    static void toTdulc(const uint8_t *octets, uint8_t *unit);

    /**
     * @return what the last word decoded carries.
     */
    Kind kind() const
    {
        return type;
    }

    /**
     * @return the talkgroup or the unit called, for GROUP_VOICE and
     * UNIT_VOICE; the unit released, for CALL_TERMINATION.
     */
    uint32_t target() const
    {
        return targetId;
    }

    /**
     * @return the source unit, for GROUP_VOICE and UNIT_VOICE.
     */
    uint32_t source() const
    {
        return sourceId;
    }

    /**
     * @return the service options, for GROUP_VOICE and UNIT_VOICE.
     */
    const Tsbk::ServiceOptions &options() const
    {
        return opts;
    }

    /**
     * @return the calls in progress, for GROUP_UPDATE.
     */
    const Tsbk::GroupUpdate &update() const
    {
        return calls;
    }

private:
    /// MFID of the standard words, and its alternative.
    static constexpr uint8_t MFID_STANDARD = 0x00;
    static constexpr uint8_t MFID_STANDARD_ALT = 0x01;
    /// Where the TDULC word and its FEC sit in the unit, in bits.
    static constexpr unsigned TDULC_START = 114;
    static constexpr unsigned TDULC_STOP = 410;
    /// Golay codewords of a TDULC, each carrying 12 bits.
    static constexpr size_t TDULC_CODEWORDS = 12;
    /// Octets of the word with its Reed-Solomon parity.
    static constexpr size_t RS_BYTES = 18;

    Tsbk::GroupUpdate calls;   ///< Calls in progress.
    uint32_t targetId;         ///< Talkgroup or unit.
    uint32_t sourceId;         ///< Source unit.
    Tsbk::ServiceOptions opts; ///< Service options.
    Kind type;                 ///< Kind of the last word decoded.
};

} // namespace P25

#endif // P25_LINK_CONTROL_H

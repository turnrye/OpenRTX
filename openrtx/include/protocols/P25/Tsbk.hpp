/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_TSBK_H
#define P25_TSBK_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>

namespace P25
{

/**
 * Decoder of the outbound trunking signalling blocks (OSPs) a P25 Phase 1
 * control channel sends, one block of a TSDU at a time (TIA-102.AABB-B 4.2,
 * page 8). A block is twelve octets: the last block flag, the protected
 * flag and the opcode, the MFID, eight octets of arguments and the CRC,
 * which the demodulator has already checked.
 *
 * Only the standard messages (MFID $00 or $01) a receiver needs to follow
 * a site are decoded: voice grants and grant updates, the responses to a
 * request, and the broadcasts that describe the site. Blocks of another
 * manufacturer and protected blocks are left undecoded.
 *
 * The argument layouts are those of TIA-102.AABC, which is not on hand:
 * they were taken from the open receivers (OP25, SDRTrunk, dsd-fme) and
 * checked against the frequencies of a real site, whose channel numbers
 * resolve exactly to its known control and voice channels.
 */
class Tsbk
{
public:
    /**
     * Opcodes of the outbound signalling blocks decoded.
     */
    enum Opcode : uint8_t {
        GRP_V_CH_GRANT = 0x00,          ///< Group voice channel grant.
        GRP_V_CH_GRANT_UPDT = 0x02,     ///< Group voice grant update.
        GRP_V_CH_GRANT_UPDT_EXP = 0x03, ///< ... with explicit channels.
        UU_V_CH_GRANT = 0x04,           ///< Unit to unit voice grant.
        UU_V_CH_GRANT_UPDT = 0x06,      ///< Unit to unit grant update.
        ACK_RSP_FNE = 0x20,             ///< Acknowledge response.
        QUE_RSP = 0x21,                 ///< Queued response.
        DENY_RSP = 0x27,                ///< Deny response.
        SCCB_EXP = 0x29,                ///< Secondary CC, explicit.
        SYNC_BCST = 0x30,               ///< Synchronisation broadcast.
        IDEN_UP_TDMA = 0x33,            ///< Identifier update, TDMA.
        IDEN_UP_VU = 0x34,              ///< Identifier update, VHF/UHF.
        SCCB = 0x39,                    ///< Secondary control channels.
        RFSS_STS_BCST = 0x3A,           ///< RFSS status broadcast.
        NET_STS_BCST = 0x3B,            ///< Network status broadcast.
        ADJ_STS_BCST = 0x3C,            ///< Adjacent site status.
        IDEN_UP = 0x3D,                 ///< Identifier update.
    };

    /**
     * What a decoded block carries.
     */
    enum class Kind : uint8_t {
        NONE,           ///< Nothing decoded.
        GROUP_GRANT,    ///< A group voice grant, grant().
        GROUP_UPDATE,   ///< Group grant updates, update().
        UNIT_GRANT,     ///< A unit to unit voice grant, grant().
        RESPONSE,       ///< ACK, queued or deny, response().
        IDENTIFIER,     ///< A channel identifier, identifier().
        NETWORK_STATUS, ///< The system, status().
        RFSS_STATUS,    ///< The site, status().
        ADJACENT,       ///< An adjacent site, status().
        SECONDARY_CC,   ///< Secondary control channels, secondary().
        SYNC,           ///< Network time, sync().
    };

    /**
     * Service options of a voice call.
     */
    struct ServiceOptions {
        uint8_t priority  : 3; ///< Priority, 1 lowest to 7 highest.
        uint8_t emergency : 1; ///< Emergency call.
        uint8_t encrypted : 1; ///< Protected (encrypted) call.
        uint8_t duplex    : 1; ///< Duplex call.
        uint8_t packet    : 1; ///< Packet mode, not circuit.
        uint8_t _reserved : 1;
    };

    /**
     * A voice channel grant, or a unit to unit grant update.
     */
    struct Grant {
        uint32_t source;        ///< Source unit, 24 bits.
        uint32_t target;        ///< Talkgroup, or the target unit.
        uint16_t channel;       ///< Channel, identifier and number.
        uint16_t rxChannel;     ///< Inbound channel, explicit ones only.
        ServiceOptions options; ///< Service options.
        bool update;            ///< A grant update, not the grant itself.
    };

    /**
     * Group voice grant updates: one or two calls in progress. An explicit
     * update gives one call and its service options.
     */
    struct GroupUpdate {
        uint16_t channel[2];    ///< Channels of the calls.
        uint16_t group[2];      ///< Talkgroups of the calls.
        ServiceOptions options; ///< Options, explicit updates only.
        uint8_t count;          ///< Calls given, 1 or 2.
        bool explicitOptions;   ///< options is valid.
    };

    /**
     * Response of the site to a request of a unit.
     */
    struct Response {
        uint32_t target;     ///< Unit the response is for.
        uint8_t opcode;      ///< ACK_RSP_FNE, QUE_RSP or DENY_RSP.
        uint8_t serviceType; ///< Opcode of the service requested.
        uint8_t reason;      ///< Reason code, queued and deny only.
    };

    /**
     * A channel identifier: the frequency of channel n is base + n *
     * spacing; a TDMA identifier counts its channels in slots.
     */
    struct Identifier {
        uint32_t base;    ///< Base frequency, in Hz.
        int32_t txOffset; ///< Inbound frequency offset, in Hz.
        uint32_t spacing; ///< Channel spacing, in Hz.
        uint8_t iden;     ///< Identifier, 0 to 15.
        uint8_t type;     ///< TDMA channel type, 0 for FDMA.
        bool tdma;        ///< A TDMA identifier.
    };

    /**
     * Status of a system, a site or an adjacent site.
     */
    struct Status {
        uint32_t wacn;    ///< WACN, network status only.
        uint16_t sysId;   ///< System ID.
        uint16_t channel; ///< Control channel.
        uint8_t lra;      ///< Location registration area.
        uint8_t rfss;     ///< RFSS ID, not in the network status.
        uint8_t site;     ///< Site ID, not in the network status.
        uint8_t ssc;      ///< System service class.
    };

    /**
     * Secondary control channels of the site.
     */
    struct Secondary {
        uint16_t channel[2]; ///< Control channels.
        uint8_t rfss;        ///< RFSS ID.
        uint8_t site;        ///< Site ID.
        uint8_t count;       ///< Channels given, 1 or 2.
    };

    /**
     * Network time, in UTC.
     */
    struct Sync {
        uint16_t year;      ///< Year, 2000 to 2127.
        uint8_t month;      ///< Month, 1 to 12.
        uint8_t day;        ///< Day, 1 to 31.
        uint8_t hour;       ///< Hour, 0 to 23.
        uint8_t minute;     ///< Minute, 0 to 59.
        uint8_t second;     ///< Second, 0 to 59.
        bool valid;         ///< The site sends a time at all.
        bool external;      ///< The time comes from an external source.
        bool offsetValid;   ///< localOffset is valid.
        int8_t localOffset; ///< Local time offset, in half hours.
    };

    /**
     * Constructor.
     */
    Tsbk();

    /**
     * Destructor.
     */
    ~Tsbk();

    /**
     * Read a service options octet: emergency, protected, duplex, packet
     * mode, a reserved bit and the priority, the first bit the most
     * significant. Link control words carry the same octet.
     *
     * @param octet: the octet.
     * @return the service options.
     */
    static ServiceOptions options(const uint8_t octet);

    /**
     * Decode a signalling block whose CRC is valid.
     *
     * @param octets: the block, Trellis::DATA_BYTES octets.
     * @return true if the block is one of the messages decoded.
     */
    bool decode(const uint8_t *octets);

    /**
     * @return what the last block decoded carries.
     */
    Kind kind() const
    {
        return type;
    }

    /**
     * @return opcode of the last block decoded.
     */
    uint8_t opcode() const
    {
        return op;
    }

    /**
     * @return the grant, for GROUP_GRANT and UNIT_GRANT.
     */
    const Grant &grant() const
    {
        return msg.grant;
    }

    /**
     * @return the grant updates, for GROUP_UPDATE.
     */
    const GroupUpdate &update() const
    {
        return msg.update;
    }

    /**
     * @return the response, for RESPONSE.
     */
    const Response &response() const
    {
        return msg.response;
    }

    /**
     * @return the identifier, for IDENTIFIER.
     */
    const Identifier &identifier() const
    {
        return msg.identifier;
    }

    /**
     * @return the status, for NETWORK_STATUS, RFSS_STATUS and ADJACENT.
     */
    const Status &status() const
    {
        return msg.status;
    }

    /**
     * @return the control channels, for SECONDARY_CC.
     */
    const Secondary &secondary() const
    {
        return msg.secondary;
    }

    /**
     * @return the network time, for SYNC.
     */
    const Sync &sync() const
    {
        return msg.sync;
    }

private:
    /**
     * Read the arguments of a block.
     *
     * @param octets: the block.
     * @return true if the opcode is one decoded.
     */
    bool decodeArgs(const uint8_t *octets);

    void decodeGrant(const uint8_t *args);
    void decodeUnitGrant(const uint8_t *args);
    void decodeUpdate(const uint8_t *args);
    void decodeExplicitUpdate(const uint8_t *args);
    void decodeResponse(const uint8_t *args);
    void decodeIdentifier(const uint8_t *args);
    void decodeNetworkStatus(const uint8_t *args);
    void decodeSiteStatus(const uint8_t *args);
    void decodeSecondary(const uint8_t *args, const bool explicitChannel);
    void decodeSync(const uint8_t *args);

    /// Octet of the arguments in a block.
    static constexpr size_t ARGS_OFFSET = 2;
    /// MFID of the standard messages, and its alternative.
    static constexpr uint8_t MFID_STANDARD = 0x00;
    static constexpr uint8_t MFID_STANDARD_ALT = 0x01;
    /// Protected flag of the first octet.
    static constexpr uint8_t PROTECTED = 0x40;
    /// Opcode bits of the first octet.
    static constexpr uint8_t OPCODE_MASK = 0x3F;

    union {
        Grant grant;
        GroupUpdate update;
        Response response;
        Identifier identifier;
        Status status;
        Secondary secondary;
        Sync sync;
    } msg;      ///< The message decoded, by kind.
    Kind type;  ///< Kind of the last block decoded.
    uint8_t op; ///< Opcode of the last block decoded.
};

} // namespace P25

#endif // P25_TSBK_H

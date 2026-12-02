/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_LINKCONTROL_H
#define DMR_LINKCONTROL_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Length of a DMR full link control block, in bytes. The chip is handed the
 * plain link control and adds the error correction and interleaving itself, so
 * this is the bare 72-bit block with no forward error correction.
 */
#define DMR_LC_LENGTH 12

/**
 * Full link control opcodes of the standard feature set, ETSI TS 102 361-2
 * clause 7.1.1, tables 7.1 to 7.5 (pages 73 and 74).
 */
enum dmrFlco {
    DMR_FLCO_GROUP = 0x00,     ///< Group voice call, Grp_V_Ch_Usr.
    DMR_FLCO_PRIVATE = 0x03,   ///< Private voice call, UU_V_Ch_Usr.
    DMR_FLCO_TA_HEADER = 0x04, ///< Talker alias header.
    DMR_FLCO_TA_BLOCK1 = 0x05, ///< Talker alias block 1.
    DMR_FLCO_TA_BLOCK2 = 0x06, ///< Talker alias block 2.
    DMR_FLCO_TA_BLOCK3 = 0x07, ///< Talker alias block 3.
    DMR_FLCO_GPS_INFO = 0x08,  ///< Position of the talking station.
};

/**
 * Build the full link control transmitted in a voice header or terminator
 * burst, from the perspective of the calling station.
 *
 * The layout matches what the receiver decodes back from the chip: the first
 * byte carries the call type, then the feature set identifier and the service
 * options, then the destination and source addresses, each three bytes big
 * endian. The remaining bytes, which would carry the forward error correction
 * on air, are left zero for the chip to fill in.
 *
 * @param lc: destination buffer, DMR_LC_LENGTH bytes long.
 * @param groupCall: true for a group call, false for a private one.
 * @param dstId: destination address, a talkgroup for a group call.
 * @param srcId: source address, that is the transmitting station's DMR ID.
 */
void dmr_buildVoiceLc(uint8_t *lc, const bool groupCall, const uint32_t dstId,
                      const uint32_t srcId);

/**
 * Length of a control signalling block, CSBK, as handed to the chip: the 80-bit
 * block without its CRC, which the chip adds.
 */
#define DMR_CSBK_LENGTH 10

/* CSBK opcode asking a repeater to start its downlink, BS_Dwn_Act. */
#define DMR_CSBKO_BS_DWN_ACT 0x38

/**
 * Build the control signalling block that wakes a repeater up, BS_Dwn_Act, as
 * the CS7000 Plus stock firmware sends it: the last block, the standard feature
 * set, addressed to every repeater, from the calling station.
 *
 * @param csbk: destination buffer, DMR_CSBK_LENGTH bytes long.
 * @param srcId: the transmitting station's DMR ID.
 */
void dmr_buildWakeupCsbk(uint8_t *csbk, const uint32_t srcId);

/**
 * A voice call, as its full link control describes it.
 */
struct dmrVoiceCall {
    uint32_t dstId; ///< Talkgroup, or the called station for a private call.
    uint32_t srcId; ///< Calling station.
    bool groupCall; ///< Group call, or private.
    bool encrypted; ///< Privacy set in the service options.
};

/**
 * Read the voice call a full link control describes, as received from a voice
 * header, a terminator or the embedded signalling of a superframe.
 *
 * @param lc: full link control, at least 9 bytes.
 * @param call: destination for the call.
 * @return true for the link control of a group or private voice call, false
 * for any other kind, leaving the call untouched.
 */
bool dmr_parseVoiceLc(const uint8_t *lc, struct dmrVoiceCall *call);

/**
 * Get the opcode of a full link control.
 *
 * @param lc: full link control.
 * @return the full link control opcode, FLCO.
 */
static inline uint8_t dmr_lcOpcode(const uint8_t *lc)
{
    return lc[0] & 0x3F;
}

/**
 * Accuracy of a reported position, ETSI TS 102 361-2 clause 7.2.15, table 7.24
 * (page 83). Each step is ten times the one before.
 */
enum dmrPositionError {
    DMR_POS_ERROR_2M = 0,      ///< Less than 2 m.
    DMR_POS_ERROR_20M = 1,     ///< Less than 20 m.
    DMR_POS_ERROR_200M = 2,    ///< Less than 200 m.
    DMR_POS_ERROR_2KM = 3,     ///< Less than 2 km.
    DMR_POS_ERROR_20KM = 4,    ///< Less than 20 km.
    DMR_POS_ERROR_200KM = 5,   ///< 200 km or less.
    DMR_POS_ERROR_OVER = 6,    ///< More than 200 km.
    DMR_POS_ERROR_UNKNOWN = 7, ///< Not known, or no valid fix.
};

/**
 * The position a GPS Info link control carries. Coordinates are in millionths
 * of a degree, the unit of `latitude` and `longitude` in `core/gps.h`. The
 * link control resolves about 1.07e-5 degrees, so no precision is lost.
 */
struct dmrGpsInfo {
    int32_t latitude;  ///< Millionths of a degree, north positive.
    int32_t longitude; ///< Millionths of a degree, east positive.
    uint8_t error;     ///< Accuracy, an enum dmrPositionError.
};

/**
 * Read the position in a GPS Info link control, FLCO 8, as received in the
 * embedded signalling of a voice superframe.
 *
 * @param lc: full link control, at least 9 bytes.
 * @param gps: destination for the position.
 * @return 0 on success, -EINVAL if the link control is not a standard GPS
 * Info one, -EACCES if its protect flag is set; the position is untouched on
 * failure.
 */
int dmr_parseGpsInfoLc(const uint8_t *lc, struct dmrGpsInfo *gps);

/**
 * Build a GPS Info link control, FLCO 8, to send the station's position in the
 * embedded signalling of its voice superframes. Coordinates are rounded to the
 * nearest step of the link control; a latitude past the last step, at the
 * poles, is held at it, and 180 degrees east is sent as 180 degrees west.
 *
 * @param lc: destination buffer, DMR_LC_LENGTH bytes long.
 * @param gps: the position, latitude within -90 to 90 degrees and longitude
 * within -180 to 180 degrees.
 */
void dmr_buildGpsInfoLc(uint8_t *lc, const struct dmrGpsInfo *gps);

/**
 * Get the position error class of an estimated error.
 *
 * @param meters: estimated horizontal error, in metres.
 * @return the narrowest class the error falls into.
 */
enum dmrPositionError dmr_positionError(const uint32_t meters);

/**
 * Character encodings of a talker alias, ETSI TS 102 361-2 clause 7.2.18,
 * table 7.25 (page 84).
 */
enum dmrTalkerAliasFormat {
    DMR_TA_FORMAT_7BIT = 0,  ///< 7-bit ASCII.
    DMR_TA_FORMAT_ISO8 = 1,  ///< ISO/IEC 8859, 8 bits.
    DMR_TA_FORMAT_UTF8 = 2,  ///< Unicode UTF-8.
    DMR_TA_FORMAT_UTF16 = 3, ///< Unicode UTF-16, big endian.
};

/** Bytes of alias data in each talker alias link control. */
#define DMR_TA_DATA_LENGTH 7

/**
 * One talker alias link control, header or block.
 *
 * The alias is a single bit stream running through the header and the three
 * blocks. The header carries its first 49 bits, the blocks 56 bits each. The
 * data of the header is kept right aligned: its top seven bits are zero.
 */
struct dmrTalkerAliasLc {
    uint8_t data[DMR_TA_DATA_LENGTH]; ///< Alias data, most significant first.
    uint8_t block;                    ///< 0 for the header, 1 to 3 for blocks.
    uint8_t format; ///< Header only: an enum dmrTalkerAliasFormat.
    uint8_t length; ///< Header only: length of the alias, in code units.
};

/**
 * Read a talker alias header or block link control, FLCO 4 to 7, as received
 * in the embedded signalling of a voice superframe.
 *
 * @param lc: full link control, at least 9 bytes.
 * @param ta: destination for the alias data.
 * @return 0 on success, -EINVAL if the link control is not a standard talker
 * alias one, -EACCES if its protect flag is set; the destination is untouched
 * on failure.
 */
int dmr_parseTalkerAliasLc(const uint8_t *lc, struct dmrTalkerAliasLc *ta);

/**
 * Build a talker alias header or block link control, FLCO 4 to 7, the reverse
 * of dmr_parseTalkerAliasLc().
 *
 * @param lc: destination buffer, DMR_LC_LENGTH bytes long.
 * @param ta: the header or block; for the header only the lowest bit of the
 * first data byte is sent.
 */
void dmr_buildTalkerAliasLc(uint8_t *lc, const struct dmrTalkerAliasLc *ta);

#ifdef __cplusplus
}
#endif

#endif /* DMR_LINKCONTROL_H */

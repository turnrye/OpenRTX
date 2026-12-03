/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * CAT debug commands reporting what the RTX receives, for bench tests that
 * check reception without listening to it:
 *
 * - ZZRS: operating mode, RTX state, squelch open, RSSI;
 * - ZZRM: M17 link setup frame valid, source and destination;
 * - ZZRD: DMR link control valid, colour code, group call, source and
 *   destination IDs;
 * - ZZRA<n>: chunk n of the DMR talker alias, below;
 * - ZZRG: DMR position valid, latitude, longitude, position error;
 * - ZZRP: P25 call valid, source and destination IDs.
 *
 * And the DMR signalling services, sent and heard:
 *
 * - ZZSC<id>: sends a radio check of a radio;
 * - ZZSA<id>: sends a call alert to a radio;
 * - ZZSE: sends an emergency alarm to the channel's talkgroup or contact;
 * - ZZSR: the last service sent: an enum dmrService, an enum
 *   dmrServiceResult and its target;
 * - ZZSH: the last call alert or emergency alarm heard: its sequence
 *   number, 0 for none, an enum dmrService, its source and target.
 *
 * And one that replaces the P25 modem tuning, to find a target's values on
 * the bench:
 *
 * - ZZPT: TX preamble, TX level, TX inversion, RX inversion; with the four
 *   values, sets them.
 *
 * Numbers are hexadecimal, as in every debug answer; the RSSI is a 16-bit
 * two's complement value in dBm.
 *
 * The DMR talker alias goes out as hexadecimal UTF-8, as it may hold a ';',
 * 16 bytes a chunk: ZZRA<n> <complete> <length> <bytes>, with n the chunk,
 * complete 1 once the whole alias came, length its size in bytes and '-' for
 * a chunk past its end. The DMR position is ZZRG <valid> <latitude>
 * <longitude> <error>: the coordinates in millionths of a degree, as 32-bit
 * two's complement values, and the error an enum dmrPositionError.
 */

#include "core/cat/debug.hpp"
#include "rtx/rtx.h"
#ifdef CONFIG_DMR
#include "rtx/OpMode_DMR.hpp"
#endif
#ifdef CONFIG_P25
#include "rtx/OpMode_P25.hpp"
#endif
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>

// Hexadecimal digits of a DMR or P25 ID, 24 bits wide
static constexpr size_t ID_DIGITS = 6;

// Hexadecimal digits of the RSSI, a 16-bit two's complement value
static constexpr size_t RSSI_DIGITS = 4;

// RSSI bits sent
static constexpr uint32_t RSSI_MASK = 0xFFFF;

// Characters of an M17 callsign, as kept in the RTX status
static constexpr size_t CALLSIGN_CHARS = sizeof(rtxStatus_t::M17_src) - 1;

/**
 * A copy of the RTX status and RSSI, taken on the RTX thread.
 */
struct RtxSnapshot {
    rtxStatus_t status; ///< RTX status.
    rssi_t rssi;        ///< RSSI, in dBm.
    bool squelchOpen;   ///< Squelch open.
};

/**
 * Copy the RTX status on the RTX thread, so that no field is caught while
 * the RTX updates it.
 *
 * @param snap: copy taken.
 * @return 0 on success, a negative error code if the RTX did not answer.
 */
static int snapshot(RtxSnapshot &snap)
{
    return cat_debugOnRtx([&snap]() {
        snap.status = *rtx_getStatus();
        snap.rssi = rtx_getRssi();
        snap.squelchOpen = rtx_rxSquelchOpen();
        return 0;
    });
}

/**
 * Append a callsign, or '-' for an empty one.
 *
 * @param answer: answer to append to.
 * @param call: callsign, null-terminated within CALLSIGN_CHARS + 1 bytes.
 */
static void appendCallsign(CatAnswer &answer, const char *call)
{
    answer.append(' ');
    if (call[0] == '\0')
        answer.append('-');
    else
        answer.append(call, strnlen(call, CALLSIGN_CHARS));
}

/**
 * Append a flag, '0' or '1', after a space.
 *
 * @param answer: answer to append to.
 * @param flag: flag.
 */
static void appendFlag(CatAnswer &answer, const bool flag)
{
    answer.append(' ');
    answer.append(flag ? '1' : '0');
}

/**
 * Append a DMR or P25 ID after a space.
 *
 * @param answer: answer to append to.
 * @param id: ID.
 */
static void appendId(CatAnswer &answer, const uint32_t id)
{
    answer.append(' ');
    answer.appendNumber(id, ID_DIGITS, 16);
}

/**
 * ZZRS: operating mode, RTX state, squelch open and RSSI.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugStatus(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    answer.append("ZZRS ", 5);
    answer.appendNumber(snap.status.opMode, 1, 16);
    answer.append(' ');
    answer.appendNumber(snap.status.opStatus, 1, 16);
    appendFlag(answer, snap.squelchOpen);
    answer.append(' ');
    answer.appendNumber(static_cast<uint32_t>(snap.rssi) & RSSI_MASK,
                        RSSI_DIGITS, 16);
    return 0;
}

/**
 * ZZRM: M17 link setup frame valid, source and destination.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugM17(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    answer.append("ZZRM", 4);
    appendFlag(answer, snap.status.lsfOk);
    appendCallsign(answer, snap.status.M17_src);
    appendCallsign(answer, snap.status.M17_dst);
    return 0;
}

/**
 * ZZRD: DMR link control valid, colour code, group call, source and
 * destination.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugDmr(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    answer.append("ZZRD", 4);
    appendFlag(answer, snap.status.dmrLcValid);
    answer.append(' ');
    answer.appendNumber(snap.status.dmrRxColorCode, 1, 16);
    appendFlag(answer, snap.status.dmrRxGroupCall);
    appendId(answer, snap.status.dmrRxSrcId);
    appendId(answer, snap.status.dmrRxDstId);
    return 0;
}

#ifdef CONFIG_DMR
// Bytes of the talker alias in each ZZRA chunk
static constexpr size_t ALIAS_CHUNK = 16;

// ZZRA chunks covering the longest talker alias
static constexpr uint32_t ALIAS_CHUNKS =
    (DMR_TA_TEXT_SIZE - 1 + ALIAS_CHUNK - 1) / ALIAS_CHUNK;

// Hexadecimal digits of a coordinate, a 32-bit two's complement value
static constexpr size_t COORD_DIGITS = 8;

/**
 * ZZRA: a chunk of the DMR talker alias, as hexadecimal UTF-8, whether the
 * alias is complete and its length.
 *
 * @param req: request, with the chunk number.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugDmrAlias(const CatRequest &req, CatAnswer &answer)
{
    uint32_t chunk;
    if ((cat_debugParseHex(req, &chunk, 1) != 1) || (chunk >= ALIAS_CHUNKS))
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    const char *alias = snap.status.dmrRxAlias;
    size_t len = strnlen(alias, sizeof(snap.status.dmrRxAlias) - 1);
    size_t start = chunk * ALIAS_CHUNK;

    answer.append("ZZRA", 4);
    answer.appendNumber(chunk, 1, 16);
    appendFlag(answer, snap.status.dmrRxAliasDone);
    answer.append(' ');
    answer.appendNumber(len, 2, 16);
    answer.append(' ');

    if (start >= len) {
        answer.append('-');
        return 0;
    }

    size_t end = std::min(start + ALIAS_CHUNK, len);
    for (size_t i = start; i < end; i++)
        answer.appendNumber(static_cast<uint8_t>(alias[i]), 2, 16);

    return 0;
}

/**
 * ZZRG: DMR position valid, latitude, longitude and position error.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugDmrGps(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    answer.append("ZZRG", 4);
    appendFlag(answer, snap.status.dmrRxGpsValid);
    answer.append(' ');
    answer.appendNumber(static_cast<uint32_t>(snap.status.dmrRxLatitude),
                        COORD_DIGITS, 16);
    answer.append(' ');
    answer.appendNumber(static_cast<uint32_t>(snap.status.dmrRxLongitude),
                        COORD_DIGITS, 16);
    answer.append(' ');
    answer.appendNumber(snap.status.dmrRxPosError, 1, 16);
    return 0;
}
#endif

#ifdef CONFIG_DMR
// Highest 24-bit DMR ID
static constexpr uint32_t MAX_DMR_ID = 0xFFFFFF;

/**
 * Ask the DMR mode for a signalling service to a radio.
 *
 * @param req: request, with the radio's ID.
 * @param service: the service.
 * @return 0 on success, a negative error code otherwise.
 */
static int requestToRadio(const CatRequest &req, const enum dmrService service)
{
    uint32_t id;
    if ((cat_debugParseHex(req, &id, 1) != 1) || (id == 0) || (id > MAX_DMR_ID))
        return -EINVAL;

    return OpMode_DMR::requestService(service, id);
}

/**
 * ZZSC: send a radio check of a radio.
 *
 * @param req: request, with the radio's ID.
 * @param answer: answer, empty.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugRadioCheck(const CatRequest &req, CatAnswer &answer)
{
    (void)answer;
    return requestToRadio(req, DMR_SERVICE_RADIO_CHECK);
}

/**
 * ZZSA: send a call alert to a radio.
 *
 * @param req: request, with the radio's ID.
 * @param answer: answer, empty.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugCallAlert(const CatRequest &req, CatAnswer &answer)
{
    (void)answer;
    return requestToRadio(req, DMR_SERVICE_CALL_ALERT);
}

/**
 * ZZSE: send an emergency alarm to the channel's talkgroup or contact.
 *
 * @param req: request, without parameters.
 * @param answer: answer, empty.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugAlarm(const CatRequest &req, CatAnswer &answer)
{
    (void)answer;
    if (req.len != 0)
        return -EINVAL;

    return OpMode_DMR::requestService(DMR_SERVICE_EMERGENCY_ALARM, 0);
}

/**
 * ZZSR: the last signalling service sent, how it went and its target.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugServiceSent(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    answer.append("ZZSR ", 5);
    answer.appendNumber(snap.status.dmrSvcTxKind, 1, 16);
    answer.append(' ');
    answer.appendNumber(snap.status.dmrSvcTxResult, 1, 16);
    appendId(answer, snap.status.dmrSvcTxDstId);
    return 0;
}

/**
 * ZZSH: the last call alert or emergency alarm heard: its sequence number,
 * which service, its source and target.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugServiceHeard(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    answer.append("ZZSH ", 5);
    answer.appendNumber(snap.status.dmrSvcRxSeq, 2, 16);
    answer.append(' ');
    answer.appendNumber(snap.status.dmrSvcRxKind, 1, 16);
    appendId(answer, snap.status.dmrSvcRxSrcId);
    appendId(answer, snap.status.dmrSvcRxDstId);
    return 0;
}
#endif

/**
 * ZZRP: P25 call valid, source and destination.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugP25(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    // lsfOk is the M17 and P25 "a call is being decoded" flag
    bool p25 = (snap.status.opMode == OPMODE_P25) && snap.status.lsfOk;
    answer.append("ZZRP", 4);
    appendFlag(answer, p25);
    appendId(answer, snap.status.P25_SrcId);
    appendId(answer, snap.status.P25_DstId);
    return 0;
}

#ifdef CONFIG_P25
// Lowest and highest TX level of the P25 tuning
static constexpr uint32_t TX_LEVEL_MIN = 1;
static constexpr uint32_t TX_LEVEL_MAX = 255;

/**
 * ZZPT: the P25 modem tuning, preamble, TX level, TX inversion and RX
 * inversion; with those four values, replaces it.
 *
 * @param req: request, without parameters or with the four values.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugP25Tuning(const CatRequest &req, CatAnswer &answer)
{
    OpMode_P25::Tuning tuning;

    if (req.len == 0) {
        int ret = cat_debugOnRtx([&tuning]() {
            tuning = OpMode_P25::tuning();
            return 0;
        });
        if (ret < 0)
            return ret;

        answer.append("ZZPT ", 5);
        answer.appendNumber(tuning.preamble, 1, 16);
        answer.append(' ');
        answer.appendNumber(tuning.txLevel, 2, 16);
        appendFlag(answer, tuning.txInvert);
        appendFlag(answer, tuning.rxInvert);
        return 0;
    }

    std::array<uint32_t, 4> values;
    if (cat_debugParseHex(req, values.data(), values.size())
        != static_cast<int>(values.size()))
        return -EINVAL;

    bool valid = (values[0] < OpMode_P25::PREAMBLE_NUM)
              && (values[1] >= TX_LEVEL_MIN) && (values[1] <= TX_LEVEL_MAX)
              && (values[2] <= 1) && (values[3] <= 1);
    if (valid == false)
        return -EINVAL;

    tuning.preamble = static_cast<uint8_t>(values[0]);
    tuning.txLevel = static_cast<uint8_t>(values[1]);
    tuning.txInvert = (values[2] == 1);
    tuning.rxInvert = (values[3] == 1);

    return cat_debugOnRtx([&tuning]() {
        OpMode_P25::setTuning(tuning);
        return 0;
    });
}
#endif

static CatDebugCommand rtxCommands[] = {
    { { 'R', 'S' }, catDebugStatus, nullptr },
    { { 'R', 'M' }, catDebugM17, nullptr },
    { { 'R', 'D' }, catDebugDmr, nullptr },
#ifdef CONFIG_DMR
    { { 'R', 'A' }, catDebugDmrAlias, nullptr },
    { { 'R', 'G' }, catDebugDmrGps, nullptr },
    { { 'S', 'C' }, catDebugRadioCheck, nullptr },
    { { 'S', 'A' }, catDebugCallAlert, nullptr },
    { { 'S', 'E' }, catDebugAlarm, nullptr },
    { { 'S', 'R' }, catDebugServiceSent, nullptr },
    { { 'S', 'H' }, catDebugServiceHeard, nullptr },
#endif
    { { 'R', 'P' }, catDebugP25, nullptr },
#ifdef CONFIG_P25
    { { 'P', 'T' }, catDebugP25Tuning, nullptr },
#endif
};

void cat_debugRtxInit()
{
    for (auto &cmd : rtxCommands)
        cat_debugRegister(cmd);
}

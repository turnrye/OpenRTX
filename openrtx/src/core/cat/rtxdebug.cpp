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
 * - ZZRP: P25 call valid, source and destination IDs.
 *
 * Numbers are hexadecimal, as in every debug answer; the RSSI is a 16-bit
 * two's complement value in dBm.
 */

#include "core/cat/debug.hpp"
#include "rtx/rtx.h"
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

static std::array<CatDebugCommand, 4> rtxCommands = { {
    { { 'R', 'S' }, catDebugStatus, nullptr },
    { { 'R', 'M' }, catDebugM17, nullptr },
    { { 'R', 'D' }, catDebugDmr, nullptr },
    { { 'R', 'P' }, catDebugP25, nullptr },
} };

void cat_debugRtxInit()
{
    for (auto &cmd : rtxCommands)
        cat_debugRegister(cmd);
}

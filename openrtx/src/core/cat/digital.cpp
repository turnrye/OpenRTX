/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * CAT commands of the DMR and P25 settings, OpenRTX extensions: one
 * fixed-width record each, read with the bare command and set with the
 * whole record.
 */

#include "core/cat/cat.h"
#include "core/cat/commands.hpp"
#include "core/call_session.h"
#include "interfaces/delays.h"
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

// Digits of a DMR or P25 ID or talkgroup
static constexpr size_t ID_DIGITS = 8;

// Largest DMR ID
static constexpr uint32_t ID_MAX = 0xFFFFFF;

// Largest DMR colour code
static constexpr uint32_t COLOR_CODE_MAX = 15;

// Largest P25 network access code
static constexpr uint32_t NAC_MAX = 0xFFF;

// Hexadecimal digits of a P25 network access code
static constexpr size_t NAC_DIGITS = 3;

// ZE record: ID, talkgroup, colour code (2), timeslot, private, all calls,
// then the optional talker alias flag
static constexpr size_t ZE_LENGTH = (2 * ID_DIGITS) + 2 + 3;

// ZF record: source ID, destination ID, NAC, destination check, then the
// unit-to-unit flag, optional when setting: a record without it, as hosts
// sent before it existed, sets a group call
static constexpr size_t ZF_GROUP_LENGTH = (2 * ID_DIGITS) + NAC_DIGITS + 1;
static constexpr size_t ZF_UNIT_LENGTH = ZF_GROUP_LENGTH + 1;

// ZF record with the receive modulation after the unit-to-unit flag, also
// optional when setting: a record without it leaves the modulation as it is
static constexpr size_t ZF_LENGTH = ZF_UNIT_LENGTH + 1;

// ZK record: trunking mode, network time flag
static constexpr size_t ZK_LENGTH = 2;

/**
 * Read a field of digits from a record.
 *
 * @param text: first character of the field.
 * @param len: field length.
 * @param max: largest value accepted.
 * @param value: value read.
 * @return true if the field holds a number no larger than max.
 */
static bool readField(const char *text, const size_t len, const uint32_t max,
                      uint32_t &value)
{
    return cat_parseNumber(text, len, value) && (value <= max);
}

/**
 * Read a flag, '0' or '1', from a record.
 *
 * @param c: flag character.
 * @param flag: flag read.
 * @return true if the character is '0' or '1'.
 */
static bool readFlag(const char c, bool &flag)
{
    if ((c != '0') && (c != '1'))
        return false;

    flag = (c == '1');
    return true;
}

/**
 * Read a hexadecimal field, upper case, from a record.
 *
 * @param text: first character of the field.
 * @param len: field length.
 * @param value: value read.
 * @return true if every character is a hexadecimal digit.
 */
static bool readHex(const char *text, const size_t len, uint32_t &value)
{
    value = 0;
    for (size_t i = 0; i < len; i++) {
        const char c = text[i];
        uint32_t digit;
        if ((c >= '0') && (c <= '9'))
            digit = c - '0';
        else if ((c >= 'A') && (c <= 'F'))
            digit = c - 'A' + 10;
        else
            return false;

        value = (value << 4) | digit;
    }

    return true;
}

int cat_cmdZE(const CatRequest &req, CatAnswer &answer)
{
    if (req.len == 0) {
        struct settings st =
            cat_lockState([](const state_t &s) { return s.settings; });

        answer.append("ZE", 2);
        answer.appendNumber(st.dmr_id, ID_DIGITS);
        answer.appendNumber(st.dmr_talkgroup, ID_DIGITS);
        answer.appendNumber(st.dmr_colorcode, 2);
        answer.appendNumber(st.dmr_timeslot + 1, 1);
        answer.appendNumber(st.dmr_private_call, 1);
        answer.appendNumber(st.dmr_rx_promisc, 1);
        answer.appendNumber(st.dmr_alias_off ? 0 : 1, 1);
        return 0;
    }

    // The talker alias flag came later: a record without it leaves the
    // setting as it is, so tools written before it keep working.
    const bool hasAlias = (req.len == ZE_LENGTH + 1);
    if ((req.len != ZE_LENGTH) && (hasAlias == false))
        return -EINVAL;

    const char *f = req.args;
    uint32_t id, talkgroup, colorCode, timeslot;
    bool privateCall, allCalls, alias = false;
    bool valid = readField(f, ID_DIGITS, ID_MAX, id)
              && readField(f + ID_DIGITS, ID_DIGITS, ID_MAX, talkgroup)
              && readField(f + (2 * ID_DIGITS), 2, COLOR_CODE_MAX, colorCode)
              && readField(f + ZE_LENGTH - 3, 1, 2, timeslot) && (timeslot >= 1)
              && readFlag(f[ZE_LENGTH - 2], privateCall)
              && readFlag(f[ZE_LENGTH - 1], allCalls)
              && ((hasAlias == false) || readFlag(f[ZE_LENGTH], alias));
    if (valid == false)
        return -EINVAL;

    cat_editSettings([=](struct settings &st) {
        st.dmr_id = id;
        st.dmr_talkgroup = talkgroup;
        st.dmr_colorcode = colorCode;
        st.dmr_timeslot = timeslot - 1;
        st.dmr_private_call = privateCall;
        st.dmr_rx_promisc = allCalls;
        if (hasAlias)
            st.dmr_alias_off = !alias;
    });
    return 0;
}

/**
 * Get the P25 private call session peer as a unit ID.
 *
 * @param s: radio state.
 * @return the peer of the P25 session up, 0 for none.
 */
static uint32_t p25SessionPeer(const state_t &s)
{
    if ((callSession_active(&s.call) == false) || (s.call.mode != OPMODE_P25))
        return 0;

    return strtoul(s.call.peer, nullptr, 10);
}

int cat_cmdZF(const CatRequest &req, CatAnswer &answer)
{
    if (req.len == 0) {
        uint32_t peer = 0;
        struct settings st = cat_lockState([&peer](const state_t &s) {
            peer = p25SessionPeer(s);
            return s.settings;
        });

        answer.append("ZF", 2);
        answer.appendNumber(st.p25_srcId, ID_DIGITS);
        answer.appendNumber((peer != 0) ? peer : st.p25_dstId, ID_DIGITS);
        answer.appendNumber(st.p25_nac, NAC_DIGITS, 16);
        answer.appendNumber(st.p25_dst_check, 1);
        answer.appendNumber((peer != 0) ? 1 : 0, 1);
        answer.appendNumber(st.p25_mod, 1);
        return 0;
    }

    if ((req.len != ZF_LENGTH) && (req.len != ZF_UNIT_LENGTH)
        && (req.len != ZF_GROUP_LENGTH))
        return -EINVAL;

    const char *f = req.args;
    uint32_t src, dst, nac;
    bool dstCheck;
    bool privateCall = false;
    bool cqpsk = false;
    // A P25 talkgroup is 16 bits and never 0, a unit ID at most 9,999,999:
    // refuse what the air interface cannot carry rather than truncate it.
    bool valid = readField(f, ID_DIGITS, P25_UNIT_ID_MAX, src)
              && readField(f + ID_DIGITS, ID_DIGITS, P25_UNIT_ID_MAX, dst)
              && (dst != 0) && readHex(f + (2 * ID_DIGITS), NAC_DIGITS, nac)
              && (nac <= NAC_MAX) && readFlag(f[ZF_GROUP_LENGTH - 1], dstCheck);
    if (req.len >= ZF_UNIT_LENGTH)
        valid = valid && readFlag(f[ZF_UNIT_LENGTH - 1], privateCall);
    if (req.len == ZF_LENGTH)
        valid = valid && readFlag(f[ZF_LENGTH - 1], cqpsk);
    if (valid == false)
        return -EINVAL;

    // Only a unit-to-unit call goes to a destination above 16 bits
    if ((privateCall == false) && (dst > P25_TALKGROUP_MAX))
        return -EINVAL;

    // A unit-to-unit call is a private call session with the unit, which
    // needs our unit ID, a P25 channel and no emergency, and leaves the
    // talkgroup as it is; a group call ends the session.
    return cat_lockState([=](state_t &s) {
        struct settings &st = s.settings;
        if (privateCall
            && ((src == 0) || (dst == src) || (st.p25_emergency != 0)
                || (s.channel.mode != OPMODE_P25)))
            return -EINVAL;

        st.p25_srcId = src;
        st.p25_nac = nac;
        st.p25_dst_check = dstCheck;
        if (req.len == ZF_LENGTH)
            st.p25_mod = cqpsk ? P25_MOD_CQPSK : P25_MOD_C4FM;
        if (privateCall) {
            // A unit ID fits 24 bits: the mask tells the compiler so
            char peer[CALL_PEER_LEN];
            snprintf(peer, sizeof(peer), "%lu",
                     static_cast<unsigned long>(dst & 0xFFFFFFu));
            callSession_begin(&s.call, OPMODE_P25, s.channel.rx_frequency, peer,
                              CALL_ORIGIN_DIALLED, getTick());
        } else {
            st.p25_dstId = dst;
            if (s.call.mode == OPMODE_P25)
                callSession_end(&s.call);
        }

        cat_stateChanged();
        return 0;
    });
}

int cat_cmdZK(const CatRequest &req, CatAnswer &answer)
{
    if (req.len == 0) {
        struct settings st =
            cat_lockState([](const state_t &s) { return s.settings; });

        answer.append("ZK", 2);
        answer.appendNumber(st.p25_trunk, 1);
        answer.appendNumber(st.p25_net_time_off ? 0 : 1, 1);
        return 0;
    }

    if (req.len != ZK_LENGTH)
        return -EINVAL;

    uint32_t mode;
    bool netTime;
    const bool valid = readField(req.args, 1, P25_TRUNK_MAX, mode)
                    && readFlag(req.args[1], netTime);
    if (valid == false)
        return -EINVAL;

    cat_editSettings([=](struct settings &st) {
        st.p25_trunk = mode;
        st.p25_net_time_off = !netTime;
    });
    return 0;
}

// ZA record: identity, destination, country code, network code, direct
// mode, calls to a unit, every call played
static constexpr size_t MCC_DIGITS = 4;
static constexpr size_t MNC_DIGITS = 5;
static constexpr size_t ZA_LENGTH = (2 * ID_DIGITS) + MCC_DIGITS + MNC_DIGITS
                                  + 3;

int cat_cmdZA(const CatRequest &req, CatAnswer &answer)
{
    if (req.len == 0) {
        struct settings st =
            cat_lockState([](const state_t &s) { return s.settings; });
        answer.append("ZA", 2);
        answer.appendNumber(st.tetra_issi, ID_DIGITS);
        answer.appendNumber(st.tetra_dstId, ID_DIGITS);
        answer.appendNumber(st.tetra_mcc, MCC_DIGITS);
        answer.appendNumber(st.tetra_mnc, MNC_DIGITS);
        answer.appendNumber(st.tetra_direct, 1);
        answer.appendNumber(st.tetra_private_call, 1);
        answer.appendNumber(st.tetra_rx_all, 1);
        return 0;
    }

    if (req.len != ZA_LENGTH)
        return -EINVAL;

    const char *f = req.args;
    const char *flags = f + ZA_LENGTH - 3;
    uint32_t issi, dst, mcc, mnc;
    bool direct, privateCall, rxAll;
    bool valid = readField(f, ID_DIGITS, TETRA_SSI_MAX, issi)
              && readField(f + ID_DIGITS, ID_DIGITS, TETRA_SSI_MAX, dst)
              && (dst != 0)
              && readField(f + (2 * ID_DIGITS), MCC_DIGITS, TETRA_MCC_MAX, mcc)
              && (mcc != 0)
              && readField(f + (2 * ID_DIGITS) + MCC_DIGITS, MNC_DIGITS,
                           TETRA_MNC_MAX, mnc)
              && readFlag(flags[0], direct) && readFlag(flags[1], privateCall)
              && readFlag(flags[2], rxAll);
    if (valid == false)
        return -EINVAL;

    cat_editSettings([=](struct settings &st) {
        st.tetra_issi = issi;
        st.tetra_dstId = dst;
        st.tetra_mcc = mcc;
        st.tetra_mnc = mnc;
        st.tetra_direct = direct;
        st.tetra_private_call = privateCall;
        st.tetra_rx_all = rxAll;
    });

    return 0;
}

int cat_cmdZJ(const CatRequest &req, CatAnswer &answer)
{
    // The entry, from 1, then its group when it is set
    if ((req.len != 1) && (req.len != (1 + ID_DIGITS)))
        return -EINVAL;

    uint32_t entry;
    if ((readField(req.args, 1, TETRA_SCAN_MAX, entry) == false)
        || (entry == 0))
        return -EINVAL;

    if (req.len == 1) {
        struct settings st =
            cat_lockState([](const state_t &s) { return s.settings; });
        answer.append("ZJ", 2);
        answer.appendNumber(entry, 1);
        answer.appendNumber(st.tetra_scan[entry - 1], ID_DIGITS);
        return 0;
    }

    uint32_t group;
    if (readField(req.args + 1, ID_DIGITS, TETRA_SSI_MAX, group) == false)
        return -EINVAL;

    cat_editSettings(
        [=](struct settings &st) { st.tetra_scan[entry - 1] = group; });

    return 0;
}

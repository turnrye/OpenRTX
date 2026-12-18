/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "Groups.hpp"
#include "rtx/rtx.h"
#include <pb_common.h>
#include <cstring>

using namespace peer;

/// Set an optional field of a message
#define SET(msg, field, value)    \
    do {                          \
        (msg).has_##field = true; \
        (msg).field = (value);    \
    } while (0)

/// Copy an optional field of a message, if it is there
#define GET(msg, field, dst)                                 \
    do {                                                     \
        if ((msg).has_##field)                               \
            (dst) = static_cast<decltype(dst)>((msg).field); \
    } while (0)

/// Set an optional string field of a message from a char array
#define SET_STR(msg, field, src)                                          \
    do {                                                                  \
        (msg).has_##field = true;                                         \
        copyString((msg).field, sizeof((msg).field), (src), sizeof(src)); \
    } while (0)

/// Copy an optional field of a message into a bitfield, if it is there
#define GET_BITS(msg, field, dst)                      \
    do {                                               \
        if ((msg).has_##field)                         \
            (dst) = static_cast<uint8_t>((msg).field); \
    } while (0)

/// Copy an optional string field of a message into a char array
#define GET_STR(msg, field, dst)                                              \
    do {                                                                      \
        if ((msg).has_##field)                                                \
            copyString((dst), sizeof(dst), (msg).field, sizeof((msg).field)); \
    } while (0)

/**
 * Copy a string between two char arrays of possibly different sizes. The
 * destination is padded with zeros: two copies of one string compare equal
 * byte for byte.
 *
 * @param dst: destination.
 * @param dstSize: size of the destination.
 * @param src: source, terminated or filling its array.
 * @param srcSize: size of the source array.
 */
static void copyString(char *dst, const size_t dstSize, const char *src,
                       const size_t srcSize)
{
    size_t n = strnlen(src, srcSize);

    // A text filling a state array whole has no terminator: the message's
    // array is one byte longer, the state's may be one byte shorter
    if (n >= dstSize)
        n = dstSize - 1;

    memset(dst, 0, dstSize);
    memcpy(dst, src, n);
}

/**
 * Get the protobuf descriptor of a group.
 *
 * @param g: group.
 * @return its message descriptor.
 */
static const pb_msgdesc_t *descriptor(const Group g)
{
    switch (g) {
        case Group::Tuning:
#ifdef CONFIG_DUAL_RX
        case Group::TuningAlt:
#endif
            return Tuning_fields;
        case Group::Settings:
            return Settings_fields;
        default:
            return Channel_fields;
    }
}

static void encodeTuning(const state_t &st, Tuning &t)
{
    memset(&t, 0, sizeof(t));
    SET(t, tuner_mode, st.tuner_mode);
    SET(t, channel_index, st.channel_index);
    SET(t, bank_enabled, st.bank_enabled);
    SET(t, bank, st.bank);
    SET(t, step_index, st.step_index);
    SET(t, tone_enabled, st.tone_enabled);
    SET(t, ptt_disable, st.pttDisable);
    SET(t, emergency, st.emergency);
#ifdef CONFIG_DUAL_RX
    SET(t, selected, st.selected);
    SET(t, dual_rx, st.dualRx);
#endif
}

#ifdef CONFIG_DUAL_RX
static void encodeTuningAlt(const struct tunerAlt &a, Tuning &t)
{
    memset(&t, 0, sizeof(t));
    SET(t, tuner_mode, a.tuner_mode);
    SET(t, channel_index, a.channel_index);
    SET(t, bank_enabled, a.bank_enabled);
    SET(t, bank, a.bank);
}
#endif

static void encodeChannel(const channel_t &ch, Channel &c)
{
    memset(&c, 0, sizeof(c));
    SET(c, mode, ch.mode);
    SET(c, bandwidth, ch.bandwidth);
    SET(c, rx_only, ch.rx_only);
    SET(c, m17_can, ch.m17_can);
    SET(c, power_mw, ch.power);
    SET(c, rx_frequency, ch.rx_frequency);
    SET(c, tx_frequency, ch.tx_frequency);
    SET(c, scan_list, ch.scanList_index);
    SET(c, group_list, ch.groupList_index);
    SET_STR(c, name, ch.name);
    SET_STR(c, descr, ch.descr);
    SET(c, lat_int, ch.ch_location.ch_lat_int);
    SET(c, lat_dec, ch.ch_location.ch_lat_dec);
    SET(c, lon_int, ch.ch_location.ch_lon_int);
    SET(c, lon_dec, ch.ch_location.ch_lon_dec);
    SET(c, altitude, ch.ch_location.ch_altitude);
    SET_STR(c, m17_dest, ch.m17_dest);
    SET_STR(c, m17_meta_text, ch.M17_meta_text);
    SET(c, sql_level, ch.sqlLevel);

    // The mode's own information, the union holds only one
    switch (ch.mode) {
        case OPMODE_FM:
            SET(c, fm_rx_tone_en, ch.fm.rxToneEn);
            SET(c, fm_rx_tone, ch.fm.rxTone);
            SET(c, fm_tx_tone_en, ch.fm.txToneEn);
            SET(c, fm_tx_tone, ch.fm.txTone);
            break;

        case OPMODE_DMR:
            SET(c, dmr_rx_cc, ch.dmr.rxColorCode);
            SET(c, dmr_tx_cc, ch.dmr.txColorCode);
            SET(c, dmr_timeslot, ch.dmr.dmr_timeslot);
            SET(c, dmr_contact, ch.dmr.contact_index);
            break;

        case OPMODE_M17:
            SET(c, m17_mode, ch.m17.mode);
            SET(c, m17_encr, ch.m17.encr);
            SET(c, m17_gps_mode, ch.m17.gps_mode);
            SET(c, m17_contact, ch.m17.contact_index);
            break;

        default:
            break;
    }
}

static void encodeSettings(const struct settings &s, Settings &m)
{
    memset(&m, 0, sizeof(m));
    SET_STR(m, callsign, s.callsign);
    SET(m, vox_level, s.voxLevel);
    SET(m, m17_can_rx, s.m17_can_rx);
    SET(m, refl_enabled, s.m17_refl_enabled);
#ifdef CONFIG_M17_REFLECTOR
    SET_STR(m, refl_host, s.m17_refl_host);
    SET(m, refl_module, static_cast<uint8_t>(s.m17_refl_module));
#endif
    SET(m, dmr_id, s.dmr_id);
    SET(m, dmr_talkgroup, s.dmr_talkgroup);
    SET(m, dmr_colorcode, s.dmr_colorcode);
    SET(m, dmr_timeslot, s.dmr_timeslot);
    SET(m, dmr_rx_promisc, s.dmr_rx_promisc);
    SET(m, dmr_private_call, s.dmr_private_call);
    SET(m, dmr_alias_off, s.dmr_alias_off);
    SET(m, p25_src_id, s.p25_srcId);
    SET(m, p25_dst_id, s.p25_dstId);
    SET(m, p25_nac, s.p25_nac);
    SET(m, p25_dst_check, s.p25_dst_check);
    SET(m, p25_emergency, s.p25_emergency);
    SET(m, p25_mod, s.p25_mod);
    SET(m, tx_timeout, s.tx_timeout);
    SET(m, p25_trunk, s.p25_trunk);
    SET(m, call_hang, s.call_hang);
    SET(m, call_answer_off, s.call_answer_off);
    SET_STR(m, dstar_suffix, s.dstar_suffix);
    SET_STR(m, dstar_ur, s.dstar_ur);
    SET_STR(m, dstar_rpt1, s.dstar_rpt1);
    SET_STR(m, dstar_rpt2, s.dstar_rpt2);
    SET_STR(m, dstar_message, s.dstar_message);
    SET(m, p25_net_time_off, s.p25_net_time_off);
}

static void applyTuning(const Tuning &t, state_t &st)
{
    GET(t, tuner_mode, st.tuner_mode);
    GET(t, channel_index, st.channel_index);
    GET(t, bank_enabled, st.bank_enabled);
    GET(t, bank, st.bank);
    GET(t, step_index, st.step_index);
    GET(t, tone_enabled, st.tone_enabled);
    GET(t, ptt_disable, st.pttDisable);
    GET(t, emergency, st.emergency);
#ifdef CONFIG_DUAL_RX
    GET(t, selected, st.selected);
    GET(t, dual_rx, st.dualRx);
#endif
}

#ifdef CONFIG_DUAL_RX
static void applyTuningAlt(const Tuning &t, struct tunerAlt &a)
{
    GET(t, tuner_mode, a.tuner_mode);
    GET(t, channel_index, a.channel_index);
    GET(t, bank_enabled, a.bank_enabled);
    GET(t, bank, a.bank);
}
#endif

static void applyChannel(const Channel &c, channel_t &ch)
{
    // Bit-fields cannot be bound to the macro's decltype: go through locals
    uint8_t bw = ch.bandwidth;
    uint8_t rxOnly = ch.rx_only;
    uint8_t can = ch.m17_can;
    GET(c, bandwidth, bw);
    GET(c, rx_only, rxOnly);
    GET(c, m17_can, can);
    ch.bandwidth = bw;
    ch.rx_only = rxOnly;
    ch.m17_can = can;

    GET(c, mode, ch.mode);
    GET(c, power_mw, ch.power);
    GET(c, rx_frequency, ch.rx_frequency);
    GET(c, tx_frequency, ch.tx_frequency);
    GET(c, scan_list, ch.scanList_index);
    GET(c, group_list, ch.groupList_index);
    GET_STR(c, name, ch.name);
    GET_STR(c, descr, ch.descr);
    GET(c, lat_int, ch.ch_location.ch_lat_int);
    GET(c, lat_dec, ch.ch_location.ch_lat_dec);
    GET(c, lon_int, ch.ch_location.ch_lon_int);
    GET(c, lon_dec, ch.ch_location.ch_lon_dec);
    GET(c, altitude, ch.ch_location.ch_altitude);
    GET_STR(c, m17_dest, ch.m17_dest);
    GET_STR(c, m17_meta_text, ch.M17_meta_text);
    GET(c, sql_level, ch.sqlLevel);

    uint8_t v;
    if (c.has_fm_rx_tone_en || c.has_fm_rx_tone || c.has_fm_tx_tone_en
        || c.has_fm_tx_tone) {
        v = ch.fm.rxToneEn;
        GET(c, fm_rx_tone_en, v);
        ch.fm.rxToneEn = v;
        v = ch.fm.rxTone;
        GET(c, fm_rx_tone, v);
        ch.fm.rxTone = v;
        v = ch.fm.txToneEn;
        GET(c, fm_tx_tone_en, v);
        ch.fm.txToneEn = v;
        v = ch.fm.txTone;
        GET(c, fm_tx_tone, v);
        ch.fm.txTone = v;
    }

    if (c.has_dmr_rx_cc || c.has_dmr_tx_cc || c.has_dmr_timeslot
        || c.has_dmr_contact) {
        v = ch.dmr.rxColorCode;
        GET(c, dmr_rx_cc, v);
        ch.dmr.rxColorCode = v;
        v = ch.dmr.txColorCode;
        GET(c, dmr_tx_cc, v);
        ch.dmr.txColorCode = v;
        GET(c, dmr_timeslot, ch.dmr.dmr_timeslot);
        GET(c, dmr_contact, ch.dmr.contact_index);
    }

    if (c.has_m17_mode || c.has_m17_encr || c.has_m17_gps_mode
        || c.has_m17_contact) {
        v = ch.m17.mode;
        GET(c, m17_mode, v);
        ch.m17.mode = v;
        v = ch.m17.encr;
        GET(c, m17_encr, v);
        ch.m17.encr = v;
        GET(c, m17_gps_mode, ch.m17.gps_mode);
        GET(c, m17_contact, ch.m17.contact_index);
    }
}

static void applySettings(const Settings &m, struct settings &s)
{
    uint8_t v;

    GET_STR(m, callsign, s.callsign);
    GET(m, vox_level, s.voxLevel);
    v = s.m17_can_rx;
    GET(m, m17_can_rx, v);
    s.m17_can_rx = v;
    v = s.m17_refl_enabled;
    GET(m, refl_enabled, v);
    s.m17_refl_enabled = v;
#ifdef CONFIG_M17_REFLECTOR
    GET_STR(m, refl_host, s.m17_refl_host);
    GET(m, refl_module, s.m17_refl_module);
#endif
    GET(m, dmr_id, s.dmr_id);
    GET(m, dmr_talkgroup, s.dmr_talkgroup);
    GET_BITS(m, dmr_colorcode, s.dmr_colorcode);
    GET_BITS(m, dmr_timeslot, s.dmr_timeslot);
    GET_BITS(m, dmr_rx_promisc, s.dmr_rx_promisc);
    GET_BITS(m, dmr_private_call, s.dmr_private_call);
    GET_BITS(m, dmr_alias_off, s.dmr_alias_off);
    GET(m, p25_src_id, s.p25_srcId);
    GET(m, p25_dst_id, s.p25_dstId);
    GET(m, p25_nac, s.p25_nac);
    GET_BITS(m, p25_dst_check, s.p25_dst_check);
    GET_BITS(m, p25_emergency, s.p25_emergency);
    GET_BITS(m, p25_mod, s.p25_mod);
    GET(m, tx_timeout, s.tx_timeout);
    GET_BITS(m, p25_trunk, s.p25_trunk);
    GET_BITS(m, call_hang, s.call_hang);
    GET_BITS(m, call_answer_off, s.call_answer_off);
    GET_STR(m, dstar_suffix, s.dstar_suffix);
    GET_STR(m, dstar_ur, s.dstar_ur);
    GET_STR(m, dstar_rpt1, s.dstar_rpt1);
    GET_STR(m, dstar_rpt2, s.dstar_rpt2);
    GET_STR(m, dstar_message, s.dstar_message);
    GET_BITS(m, p25_net_time_off, s.p25_net_time_off);
}

void peer::groupEncode(const Group g, const state_t &st, GroupData &out)
{
    switch (g) {
        case Group::Tuning:
            encodeTuning(st, out.tuning);
            break;
        case Group::Channel:
            encodeChannel(st.channel, out.channel);
            break;
        case Group::Vfo:
            encodeChannel(st.vfo_channel, out.channel);
            break;
        case Group::Settings:
            encodeSettings(st.settings, out.settings);
            break;
#ifdef CONFIG_DUAL_RX
        case Group::TuningAlt:
            encodeTuningAlt(st.alt, out.tuning);
            break;
        case Group::ChannelAlt:
            encodeChannel(st.alt.channel, out.channel);
            break;
        case Group::VfoAlt:
            encodeChannel(st.alt.vfo_channel, out.channel);
            break;
#endif
    }
}

/**
 * Whether a field holds the same value in two messages of one type.
 *
 * @param a: the field in one message.
 * @param b: the same field in the other.
 * @return true if equal.
 */
static bool sameValue(const pb_field_iter_t &a, const pb_field_iter_t &b)
{
    switch (PB_LTYPE(a.type)) {
        case PB_LTYPE_STRING:
            return strncmp(static_cast<const char *>(a.pData),
                           static_cast<const char *>(b.pData), a.data_size)
                == 0;

        case PB_LTYPE_BYTES: {
            const pb_bytes_array_t *x =
                static_cast<const pb_bytes_array_t *>(a.pData);
            const pb_bytes_array_t *y =
                static_cast<const pb_bytes_array_t *>(b.pData);
            return (x->size == y->size)
                && (memcmp(x->bytes, y->bytes, x->size) == 0);
        }

        default:
            return memcmp(a.pData, b.pData, a.data_size) == 0;
    }
}

uint32_t peer::groupDiff(const Group g, const GroupData &before, GroupData &now)
{
    pb_field_iter_t a, b;
    uint32_t mask = 0;

    if (!pb_field_iter_begin_const(&a, descriptor(g), &before)
        || !pb_field_iter_begin(&b, descriptor(g), &now))
        return 0;

    do {
        bool *hasNow = static_cast<bool *>(b.pSize);
        const bool hasBefore = *static_cast<const bool *>(a.pSize);

        if (*hasNow == false)
            continue;

        if (hasBefore && sameValue(a, b))
            *hasNow = false;
        else
            mask |= (1u << b.tag);
    } while (pb_field_iter_next(&a) && pb_field_iter_next(&b));

    return mask;
}

uint32_t peer::groupFields(const Group g, const GroupData &msg)
{
    pb_field_iter_t it;
    uint32_t mask = 0;

    if (!pb_field_iter_begin_const(&it, descriptor(g), &msg))
        return 0;

    do {
        if (*static_cast<const bool *>(it.pSize))
            mask |= (1u << it.tag);
    } while (pb_field_iter_next(&it));

    return mask;
}

void peer::groupClear(const Group g, GroupData &msg, const uint32_t mask)
{
    pb_field_iter_t it;

    if (!pb_field_iter_begin(&it, descriptor(g), &msg))
        return;

    do {
        if ((mask & (1u << it.tag)) != 0)
            *static_cast<bool *>(it.pSize) = false;
    } while (pb_field_iter_next(&it));
}

void peer::groupMerge(const Group g, const GroupData &from, GroupData &to)
{
    pb_field_iter_t src, dst;

    if (!pb_field_iter_begin_const(&src, descriptor(g), &from)
        || !pb_field_iter_begin(&dst, descriptor(g), &to))
        return;

    do {
        if (*static_cast<const bool *>(src.pSize) == false)
            continue;

        *static_cast<bool *>(dst.pSize) = true;
        memcpy(dst.pData, src.pData, src.data_size);
    } while (pb_field_iter_next(&src) && pb_field_iter_next(&dst));
}

void peer::groupApply(const Group g, const GroupData &msg, state_t &st)
{
    switch (g) {
        case Group::Tuning:
            applyTuning(msg.tuning, st);
            break;
        case Group::Channel:
            applyChannel(msg.channel, st.channel);
            break;
        case Group::Vfo:
            applyChannel(msg.channel, st.vfo_channel);
            break;
        case Group::Settings:
            applySettings(msg.settings, st.settings);
            break;
#ifdef CONFIG_DUAL_RX
        case Group::TuningAlt:
            applyTuningAlt(msg.tuning, st.alt);
            break;
        case Group::ChannelAlt:
            applyChannel(msg.channel, st.alt.channel);
            break;
        case Group::VfoAlt:
            applyChannel(msg.channel, st.alt.vfo_channel);
            break;
#endif
    }
}

void peer::groupToMsg(const Group g, const GroupData &data, StateMsg &msg)
{
    switch (g) {
        case Group::Tuning:
            msg.which_group = StateMsg_tuning_tag;
            msg.group.tuning = data.tuning;
            break;
        case Group::Channel:
            msg.which_group = StateMsg_channel_tag;
            msg.group.channel = data.channel;
            break;
        case Group::Vfo:
            msg.which_group = StateMsg_vfo_tag;
            msg.group.vfo = data.channel;
            break;
        case Group::Settings:
            msg.which_group = StateMsg_settings_tag;
            msg.group.settings = data.settings;
            break;
#ifdef CONFIG_DUAL_RX
        case Group::TuningAlt:
            msg.which_group = StateMsg_tuning_alt_tag;
            msg.group.tuning_alt = data.tuning;
            break;
        case Group::ChannelAlt:
            msg.which_group = StateMsg_channel_alt_tag;
            msg.group.channel_alt = data.channel;
            break;
        case Group::VfoAlt:
            msg.which_group = StateMsg_vfo_alt_tag;
            msg.group.vfo_alt = data.channel;
            break;
#endif
    }
}

bool peer::groupFromMsg(const StateMsg &msg, Group &g, GroupData &data)
{
    switch (msg.which_group) {
        case StateMsg_tuning_tag:
            g = Group::Tuning;
            data.tuning = msg.group.tuning;
            return true;
        case StateMsg_channel_tag:
            g = Group::Channel;
            data.channel = msg.group.channel;
            return true;
        case StateMsg_vfo_tag:
            g = Group::Vfo;
            data.channel = msg.group.vfo;
            return true;
        case StateMsg_settings_tag:
            g = Group::Settings;
            data.settings = msg.group.settings;
            return true;
#ifdef CONFIG_DUAL_RX
        case StateMsg_tuning_alt_tag:
            g = Group::TuningAlt;
            data.tuning = msg.group.tuning_alt;
            return true;
        case StateMsg_channel_alt_tag:
            g = Group::ChannelAlt;
            data.channel = msg.group.channel_alt;
            return true;
        case StateMsg_vfo_alt_tag:
            g = Group::VfoAlt;
            data.channel = msg.group.vfo_alt;
            return true;
#endif
        default:
            return false;
    }
}

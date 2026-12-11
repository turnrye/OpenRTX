/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/DstPicker.hpp"
#include "views/TextInputView.hpp"
#include "views/UiMemory.hpp"
#include "base/UiFormat.hpp"
#include "widgets/Charsets.hpp"
#include "core/messages.h"
#include "core/settings.h"
#include "core/state.h"
#include "core/stations.h"
#include "interfaces/cps_io.h"
#include "interfaces/delays.h"
#include "protocols/M17/Callsign.hpp"
#include "protocols/M17/m17.h"
#include "protocols/P25/p25.h"
#include "rtx/rtx.h"

#include <cstdio>
#include <cstring>

namespace ortxui
{

using Kind = Suggestions::Kind;

/**
 * M17 destinations a reflector answers rather than a station: the echo test
 * and the information service, which M17::Callsign::isSpecial() also
 * recognises, with the broadcast M17_BROADCAST_CALLSIGN.
 */
static constexpr const char *M17_SERVICES[] = { "ECHO", "INFO" };

/**
 * The DMR talkgroup containing every radio, FFFFFF, ETSI TS 102 361-1 annex
 * A, table A.1.
 */
static constexpr uint32_t DMR_ALL_CALL = 0xFFFFFF;

/**
 * The P25 talkgroup containing every radio, $FFFF, TIA-102.AABC, "Trunking
 * Control Channel Messages", talkgroup ID values.
 */
static constexpr uint32_t P25_ALL_CALL = 0xFFFF;

/** Most codeplug contacts read, so a large codeplug opens no slower. */
static constexpr uint16_t CONTACTS_READ = 64;

/** Most codeplug contacts offered, so stations heard keep room. */
static constexpr uint8_t CONTACTS_MAX = 12;

/** Most message peers offered. */
static constexpr uint8_t PEERS_MAX = 4;

/** Digits of a DMR or P25 ID or talkgroup, with the NUL. */
static constexpr uint16_t ID_CAP = 9;

/** Mark of a DMR group address in a message (see DMR/MessageSource.c). */
static constexpr char GROUP_MARK = '#';

/**
 * Offer a number.
 *
 * @param s: suggestions.
 * @param id: number.
 * @param label: label, or nullptr.
 * @param kind: what the number addresses.
 */
static void addId(Suggestions &s, uint32_t id, const char *label, Kind kind)
{
    char value[Suggestions::VALUE_LEN];
    sniprintf(value, sizeof(value), "%lu", static_cast<unsigned long>(id));
    s.add(value, label, kind);
}

/**
 * Offer the codeplug contacts of a mode, named by the contact.
 *
 * @param s: suggestions.
 * @param mode: operating mode.
 */
static void addContacts(Suggestions &s, uint8_t mode)
{
    uint8_t added = 0;
    contact_t ct;

    for (uint16_t i = 0; (i < CONTACTS_READ) && (added < CONTACTS_MAX); i++) {
        if (cps_readContact(&ct, i) != 0)
            break;
        if (ct.mode != mode)
            continue;

        char name[Suggestions::LABEL_LEN];
        strncpy(name, ct.name, sizeof(name) - 1);
        name[sizeof(name) - 1] = '\0';

        if (mode == OPMODE_M17) {
            /* An unset address, all zeros, is no callsign. */
            M17::call_t address;
            memcpy(address.data(), ct.info.m17.address, address.size());
            const M17::call_t unset = {};
            if (address == unset)
                continue;
            const M17::Callsign call(address);
            if (s.add(call, name, Kind::Plain))
                added++;
        } else {
            const bool group = (ct.info.dmr.contactType != PRIVATE);
            char value[Suggestions::VALUE_LEN];
            sniprintf(value, sizeof(value), "%lu",
                      static_cast<unsigned long>(ct.info.dmr.id));
            if (s.add(value, name, group ? Kind::Group : Kind::Individual))
                added++;
        }
    }
}

/**
 * Offer the other party of the latest messages of a mode.
 *
 * @param s: suggestions.
 * @param mode: operating mode.
 */
static void addPeers(Suggestions &s, uint8_t mode)
{
    uint8_t added = 0;

    for (size_t i = 0; (i < messages_count()) && (added < PEERS_MAX); i++) {
        const struct message *m = messages_get(i);
        if (m->mode != mode)
            continue;

        const char *peer = (m->direction == MSG_DIR_TX) ? m->recipient :
                                                          m->sender;
        Kind kind = Kind::Plain;
        if (mode == OPMODE_DMR) {
            kind = (peer[0] == GROUP_MARK) ? Kind::Group : Kind::Individual;
            if (peer[0] == GROUP_MARK)
                peer++;
        }
        if (s.add(peer, nullptr, kind))
            added++;
    }
}

/**
 * Offer the stations heard on a carrier, most recently heard first, with
 * their status text or alias.
 *
 * @param s: suggestions.
 * @param carrier: enum stationCarrier.
 * @param kind: what a station's callsign addresses.
 */
static void addStations(Suggestions &s, uint8_t carrier, Kind kind)
{
    for (size_t i = 0; i < stations_count(); i++) {
        const struct station *st = stations_get(i);
        if ((st->carriers & (1u << carrier)) != 0u)
            s.add(st->call, st->text, kind);
    }
}

/**
 * Offer the units a P25 private call may go to: the peer of the session, or
 * the last one, the caller of the last private call to us, and the peers of
 * recent messages.
 *
 * @param s: suggestions.
 */
static void addP25Units(Suggestions &s)
{
    const struct callSession &call = state.call;
    if ((call.mode == OPMODE_P25) && (call.peer[0] != '\0'))
        s.add(call.peer, nullptr, Kind::Individual);

    const struct callRx &heard = rtx_getStatus()->callRx;
    if ((state.channel.mode == OPMODE_P25) && (heard.peer[0] != '\0'))
        s.add(heard.peer, nullptr, Kind::Individual);

    uint8_t added = 0;
    for (size_t i = 0; (i < messages_count()) && (added < PEERS_MAX); i++) {
        const struct message *m = messages_get(i);
        if (m->mode != OPMODE_P25)
            continue;

        /* The broadcast address is no unit to call. */
        const char *peer = (m->direction == MSG_DIR_TX) ? m->recipient :
                                                          m->sender;
        const uint32_t id = parseId(peer, 10, UINT32_MAX);
        if ((id != 0u) && (id <= P25_UNIT_ID_MAX)
            && s.add(peer, nullptr, Kind::Individual))
            added++;
    }
}

/**
 * Switch the P25 picker between a talkgroup and a private call, which start
 * on the talkgroup set and on the peer of the session, or the last one.
 *
 * @param alt: a private call.
 * @param s: suggestions, refilled.
 * @param text: text to put the starting value in, or nullptr.
 * @param cap: capacity of text, including the NUL.
 * @return the title.
 */
static UiText switchP25(bool alt, Suggestions &s, char *text, uint16_t cap)
{
    const bool peer = (state.call.mode == OPMODE_P25);
    if (alt && (text != nullptr))
        sniprintf(text, cap, "%s", peer ? state.call.peer : "");
    else if (text != nullptr)
        sniprintf(text, cap, "%lu",
                  static_cast<unsigned long>(state.settings.p25_dstId));

    if (!alt) {
        DstPicker::suggest(s, OPMODE_P25);
        return STR(talkgroup);
    }

    s.clear();
    addP25Units(s);
    return STR(privateCallTitle);
}

void DstPicker::suggest(Suggestions &s, uint8_t mode)
{
    const struct settings &st = state.settings;
    s.clear();

    switch (mode) {
        case OPMODE_M17:
            s.add(state.channel.m17_dest, nullptr, Kind::Plain);
            s.add(M17_BROADCAST_CALLSIGN, nullptr, Kind::Plain);
            for (const char *service : M17_SERVICES)
                s.add(service, nullptr, Kind::Plain);
            addContacts(s, mode);
            addPeers(s, mode);
            addStations(s, STATION_CARRIER_M17, Kind::Plain);
            break;

        case OPMODE_DMR:
            addId(s, st.dmr_talkgroup, nullptr,
                  (st.dmr_private_call != 0u) ? Kind::Individual : Kind::Group);
            addId(s, default_settings.dmr_talkgroup, nullptr, Kind::Group);
            addId(s, DMR_ALL_CALL, STR(allShort).str(), Kind::Group);
            addContacts(s, mode);
            addPeers(s, mode);
            addStations(s, STATION_CARRIER_DMR, Kind::Individual);
            break;

        case OPMODE_P25:
            if (st.p25_dstId != 0u)
                addId(s, st.p25_dstId, nullptr, Kind::Group);
            addId(s, P25_ALL_CALL, STR(allShort).str(), Kind::Group);
            break;

        case OPMODE_DSTAR:
            s.add(st.dstar_ur, nullptr, Kind::Plain);
            s.add(default_settings.dstar_ur, nullptr, Kind::Plain);
            addStations(s, STATION_CARRIER_DSTAR, Kind::Plain);
            break;

#ifdef CONFIG_TETRA
        case OPMODE_TETRA:
            addId(s, st.tetra_dstId, nullptr,
                  (st.tetra_private_call != 0u) ? Kind::Individual :
                                                  Kind::Group);
            addId(s, default_settings.tetra_dstId, nullptr, Kind::Group);
            for (size_t i = 0; i < TETRA_SCAN_MAX; i++) {
                if (st.tetra_scan[i] != 0u)
                    addId(s, st.tetra_scan[i], nullptr, Kind::Group);
            }
            addPeers(s, mode);
            addStations(s, STATION_CARRIER_TETRA, Kind::Individual);
            break;
#endif

        default:
            break;
    }
}

/**
 * Get the value a picker commits.
 *
 * @param text: text typed.
 * @param picked: suggestion picked, or nullptr.
 * @return the value.
 */
static const char *pickedValue(const char *text,
                               const Suggestions::Entry *picked)
{
    return (picked != nullptr) ? picked->value : text;
}

/**
 * Store an M17 destination.
 *
 * @param text: text typed.
 * @param picked: suggestion picked, or nullptr.
 */
static bool storeM17(const char *text, const Suggestions::Entry *picked)
{
    char *dst = state.channel.m17_dest;
    strncpy(dst, pickedValue(text, picked), sizeof(channel_t::m17_dest) - 1);
    dst[sizeof(channel_t::m17_dest) - 1] = '\0';
    return true;
}

/**
 * Store a D-STAR UR, the callsign called.
 *
 * @param text: text typed.
 * @param picked: suggestion picked, or nullptr.
 */
static bool storeDstar(const char *text, const Suggestions::Entry *picked)
{
    char *ur = state.settings.dstar_ur;
    strncpy(ur, pickedValue(text, picked), sizeof(settings::dstar_ur) - 1);
    ur[sizeof(settings::dstar_ur) - 1] = '\0';
    return true;
}

/**
 * Store a DMR destination, and the call type of a talkgroup or station
 * picked.
 *
 * @param text: text typed.
 * @param picked: suggestion picked, or nullptr.
 */
static bool storeDmr(const char *text, const Suggestions::Entry *picked)
{
    struct settings &st = state.settings;
    st.dmr_talkgroup = parseId(pickedValue(text, picked), 10, ID_MAX);
    if ((picked != nullptr) && (picked->kind != Kind::Plain))
        st.dmr_private_call = (picked->kind == Kind::Individual) ? 1 : 0;
    return true;
}

/**
 * Begin a P25 private call session with a unit: one of 1 to 9,999,999 but
 * ours, on a P25 channel, with our unit ID set and the emergency state off,
 * as there is no conventional emergency unit-to-unit call (TIA-102.BAAD-B
 * 6.4.1.1).
 *
 * @param unit: unit ID.
 * @return false if the call cannot be made.
 */
static bool beginP25Call(uint32_t unit)
{
    const struct settings &st = state.settings;
    if ((unit == 0u) || (unit > P25_UNIT_ID_MAX) || (st.p25_srcId == 0u)
        || (unit == st.p25_srcId) || (st.p25_emergency != 0u)
        || (state.channel.mode != OPMODE_P25))
        return false;

    char peer[CALL_PEER_LEN];
    sniprintf(peer, sizeof(peer), "%lu", static_cast<unsigned long>(unit));
    callSession_begin(&state.call, OPMODE_P25, state.channel.rx_frequency, peer,
                      CALL_ORIGIN_DIALLED, getTick());
    return true;
}

/**
 * Store a P25 talkgroup, of 1 to 65535, which ends a private call session,
 * or begin a private call to a unit.
 *
 * @param text: text typed.
 * @param picked: suggestion picked, or nullptr.
 * @return false for a destination out of range, or a call refused.
 */
static bool storeP25(const char *text, const Suggestions::Entry *picked)
{
    const uint32_t dst = parseId(pickedValue(text, picked), 10, UINT32_MAX);
    if (uiMemory.edit.alt)
        return beginP25Call(dst);

    if ((dst == 0u) || (dst > P25_TALKGROUP_MAX))
        return false;

    struct settings &st = state.settings;
    st.p25_dstId = dst;
    if (state.call.mode == OPMODE_P25)
        callSession_end(&state.call);
    return true;
}

#ifdef CONFIG_TETRA
/**
 * Store the TETRA destination: a group or a unit, any identity but the
 * broadcast one. A suggestion picked brings its call type.
 *
 * @param text: text typed.
 * @param picked: suggestion picked, or nullptr.
 * @return false for a destination out of range.
 */
static bool storeTetra(const char *text, const Suggestions::Entry *picked)
{
    struct settings &st = state.settings;
    const uint32_t dst = parseId(pickedValue(text, picked), 10, UINT32_MAX);
    if ((dst == 0u) || (dst > TETRA_SSI_MAX))
        return false;

    if ((picked != nullptr) && (picked->kind != Kind::Plain))
        st.tetra_private_call = (picked->kind == Kind::Individual) ? 1 : 0;

    st.tetra_dstId = dst;
    return true;
}
#endif

/**
 * Store the recipient of the message being composed, a DMR talkgroup with
 * its group mark.
 *
 * @param text: text typed.
 * @param picked: suggestion picked, or nullptr.
 */
static bool storeRecipient(const char *text, const Suggestions::Entry *picked)
{
    char *rcpt = uiMemory.draft->recipient;
    const bool group = (picked != nullptr) && (picked->kind == Kind::Group);
    sniprintf(rcpt, sizeof(ComposeDraft::recipient), "%s%s", group ? "#" : "",
              pickedValue(text, picked));
    return true;
}

/**
 * The text the M17 destination editor opens with: the destination, or
 * nothing for the broadcast, the default, which is a suggestion rather than
 * text to type over.
 *
 * @return the text.
 */
static const char *m17Prefill()
{
    if (strcmp(state.channel.m17_dest, M17_BROADCAST_CALLSIGN) == 0)
        return "";

    return state.channel.m17_dest;
}

bool DstPicker::open(uint8_t mode)
{
    const struct settings &st = state.settings;
    char id[ID_CAP];
    Suggestions *s = nullptr;

    switch (mode) {
        case OPMODE_M17:
            s = TextInputView::openPick(STR(to), m17Prefill(),
                                        sizeof(channel_t::m17_dest),
                                        CHARSET_CALLSIGN, MTAP_CALLSIGN,
                                        storeM17, /*rtx=*/true);
            break;

        case OPMODE_DMR:
            sniprintf(id, sizeof(id), "%lu",
                      static_cast<unsigned long>(st.dmr_talkgroup));
            s = TextInputView::openPick(STR(talkgroup), id, sizeof(id),
                                        CHARSET_DIGITS, MTAP_DIGITS, storeDmr,
                                        /*rtx=*/true);
            break;

        case OPMODE_P25:
            return openP25();

        case OPMODE_DSTAR:
            s = TextInputView::openPick(STR(to), st.dstar_ur,
                                        sizeof(settings::dstar_ur),
                                        CHARSET_CALLSIGN, MTAP_CALLSIGN,
                                        storeDstar, /*rtx=*/true);
            break;

#ifdef CONFIG_TETRA
        case OPMODE_TETRA:
            sniprintf(id, sizeof(id), "%lu",
                      static_cast<unsigned long>(st.tetra_dstId));
            s = TextInputView::openPick(STR(talkgroup), id, sizeof(id),
                                        CHARSET_DIGITS, MTAP_DIGITS, storeTetra,
                                        /*rtx=*/true);
            break;
#endif

        default:
            break;
    }

    if (s == nullptr)
        return false;

    suggest(*s, mode);
    return true;
}

bool DstPicker::openP25()
{
    /* With a session up, on its peer, so # # ENTER is back to the group. */
    const bool alt = callSession_active(&state.call)
                  && (state.call.mode == OPMODE_P25);
    Suggestions *s = TextInputView::openPick(STR(talkgroup), "", ID_CAP,
                                             CHARSET_DIGITS, MTAP_DIGITS,
                                             storeP25, /*rtx=*/true);
    if (s == nullptr)
        return false;

    EditRequest &r = uiMemory.edit;
    r.toggle = switchP25;
    r.alt = alt;
    r.title = switchP25(alt, *s, r.work, r.cap);
    return true;
}

bool DstPicker::openRecipient()
{
    /* An M17 recipient is a callsign; a DMR or P25 one is an ID. */
    const uint8_t mode = state.channel.mode;
    const bool callsign = (mode == OPMODE_M17);
    Suggestions *s = TextInputView::openPick(
        STR(to), uiMemory.draft->recipient, sizeof(ComposeDraft::recipient),
        callsign ? CHARSET_CALLSIGN : CHARSET_DIGITS,
        callsign ? MTAP_CALLSIGN : MTAP_DIGITS, storeRecipient,
        /*rtx=*/false);
    if (s == nullptr)
        return false;

    if (mode == OPMODE_P25) {
        /* P25 text goes to a unit, or to every unit: no talkgroups. */
        s->clear();
        s->add(P25_BROADCAST_ADDR, STR(allShort).str(), Kind::Plain);
        addPeers(*s, mode);
#ifdef CONFIG_TETRA
    } else if (mode == OPMODE_TETRA) {
        /* TETRA text goes to an identity, a group's or a unit's alike. */
        s->clear();
        addId(*s, state.settings.tetra_dstId, nullptr, Kind::Plain);
        addPeers(*s, mode);
        addStations(*s, STATION_CARRIER_TETRA, Kind::Plain);
#endif
    } else {
        suggest(*s, mode);
    }

    return true;
}

} // namespace ortxui

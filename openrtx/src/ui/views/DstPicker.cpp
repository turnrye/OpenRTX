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
#include "core/dstar_route.h"
#include "core/heard.h"
#include "interfaces/cps_io.h"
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

/**
 * D-STAR UR commands a repeater's gateway takes: unlink the repeater from its
 * reflector, the echo test and the information service, the command letter
 * eighth after seven blanks.
 */
static constexpr char DSTAR_UNLINK[] = "       U";
static constexpr char DSTAR_ECHO[] = "       E";
static constexpr char DSTAR_INFO[] = "       I";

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
 * @param only: offer only the DMR and P25 contacts of this kind, or
 * Kind::Plain for every one.
 */
static void addContacts(Suggestions &s, uint8_t mode, Kind only = Kind::Plain)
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

        if (mode == OPMODE_DSTAR) {
            /* A D-STAR contact is named by its callsign. */
            if (s.add(name, nullptr, Kind::Plain))
                added++;
        } else if (mode == OPMODE_M17) {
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
            const Kind kind = group ? Kind::Group : Kind::Individual;
            if ((only != Kind::Plain) && (kind != only))
                continue;
            char value[Suggestions::VALUE_LEN];
            sniprintf(value, sizeof(value), "%lu",
                      static_cast<unsigned long>(ct.info.dmr.id));
            if (s.add(value, name, kind))
                added++;
        }
    }
}

/**
 * Offer the other party of the latest messages of a mode.
 *
 * @param s: suggestions.
 * @param mode: operating mode.
 * @param only: offer only the DMR peers of this kind, or Kind::Plain for
 * every one.
 */
static void addPeers(Suggestions &s, uint8_t mode, Kind only = Kind::Plain)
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
        if ((only != Kind::Plain) && (kind != only))
            continue;
        if (s.add(peer, nullptr, kind))
            added++;
    }
}

/** Sources of suggestions the features registered. */
static const DstPicker::Source *sources[DstPicker::SOURCES_MAX];

/**
 * Offer the stations heard on a mode, most recently heard first.
 *
 * @param s: suggestions.
 * @param mode: operating mode.
 * @param kind: what a station addresses.
 */
static void addHeard(Suggestions &s, uint8_t mode, Kind kind)
{
    for (size_t i = 0; i < heard_count(); i++) {
        const struct heardEntry *e = heard_get(i);
        if (e->mode == mode)
            s.add(e->call, nullptr, kind);
    }
}

/**
 * Offer the D-STAR repeaters stations were heard through, with the module
 * letter, most recently heard first.
 *
 * @param s: suggestions.
 */
static void addRepeaters(Suggestions &s)
{
    for (size_t i = 0; i < heard_count(); i++) {
        const struct heardEntry *e = heard_get(i);
        if ((e->mode == OPMODE_DSTAR) && !dstarRoute_isDirect(e->via))
            s.add(e->via, e->call, Kind::Plain);
    }
}

/**
 * Offer what the registered sources know for a field.
 *
 * @param s: suggestions.
 * @param mode: operating mode.
 * @param field: what the picker is opened on.
 */
static void addSources(Suggestions &s, uint8_t mode, DstPicker::Field field)
{
    for (const DstPicker::Source *src : sources) {
        if (src != nullptr)
            src->suggest(s, mode, field);
    }
}

/**
 * Offer a DMR talkgroup, or the private call IDs: the one set, the
 * contacts and message peers of that kind, and the stations heard.
 *
 * @param s: suggestions, emptied first.
 * @param priv: offer private call IDs.
 */
static void suggestDmr(Suggestions &s, bool priv)
{
    const struct settings &st = state.settings;
    const Kind want = priv ? Kind::Individual : Kind::Group;

    s.clear();
    if ((st.dmr_private_call != 0u) == priv)
        addId(s, st.dmr_talkgroup, nullptr, want);
    if (!priv) {
        addId(s, default_settings.dmr_talkgroup, nullptr, Kind::Group);
        addId(s, DMR_ALL_CALL, STR(allShort).str(), Kind::Group);
    }

    addContacts(s, OPMODE_DMR, want);
    addPeers(s, OPMODE_DMR, want);
    if (priv)
        addHeard(s, OPMODE_DMR, Kind::Individual);
    addSources(s, OPMODE_DMR, DstPicker::Field::Destination);
}

/**
 * Switch the DMR picker between a talkgroup and a private call.
 *
 * @param alt: a private call.
 * @param s: suggestions, refilled.
 * @param text: text to put the starting value in, or nullptr.
 * @param cap: capacity of text, including the NUL.
 * @return the title.
 */
static UiText switchDmr(bool alt, Suggestions &s, char *text, uint16_t cap)
{
    const struct settings &st = state.settings;
    if (text != nullptr) {
        if ((st.dmr_private_call != 0u) == alt)
            sniprintf(text, cap, "%lu",
                      static_cast<unsigned long>(st.dmr_talkgroup));
        else
            text[0] = '\0';
    }

    suggestDmr(s, alt);
    return alt ? STR(privateCall) : STR(talkgroup);
}

bool DstPicker::addSource(const Source *src)
{
    for (const Source *&slot : sources) {
        if (slot == nullptr) {
            slot = src;
            return true;
        }
    }

    return false;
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
            addHeard(s, mode, Kind::Plain);
            break;

        case OPMODE_DMR:
            /* The talkgroups, then the stations: a message goes to either. */
            suggestDmr(s, false);
            if (st.dmr_private_call != 0u)
                addId(s, st.dmr_talkgroup, nullptr, Kind::Individual);
            addContacts(s, mode, Kind::Individual);
            addPeers(s, mode, Kind::Individual);
            addHeard(s, mode, Kind::Individual);
            return;

        case OPMODE_P25:
            if (st.p25_dstId != 0u)
                addId(s, st.p25_dstId, nullptr, Kind::Group);
            addId(s, P25_ALL_CALL, STR(allShort).str(), Kind::Group);
            addContacts(s, mode);
            break;

        case OPMODE_DSTAR:
            s.add(st.dstar_ur, nullptr, Kind::Plain);
            s.add(default_settings.dstar_ur, nullptr, Kind::Plain);
            s.add(DSTAR_UNLINK, STR(unlink).str(), Kind::Plain);
            s.add(DSTAR_ECHO, STR(echo).str(), Kind::Plain);
            s.add(DSTAR_INFO, STR(info).str(), Kind::Plain);
            addContacts(s, mode);
            addHeard(s, mode, Kind::Plain);
            break;

        default:
            break;
    }

    addSources(s, mode, Field::Destination);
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
    const uint32_t dst = parseId(pickedValue(text, picked), 10, ID_MAX);
    if (dst == 0u)
        return false;

    st.dmr_talkgroup = dst;
    st.dmr_private_call = uiMemory.edit.alt ? 1 : 0;
    if ((picked != nullptr) && (picked->kind != Kind::Plain))
        st.dmr_private_call = (picked->kind == Kind::Individual) ? 1 : 0;
    return true;
}

/**
 * Store a P25 talkgroup, of 1 to 65535.
 *
 * @param text: text typed.
 * @param picked: suggestion picked, or nullptr.
 * @return false for a talkgroup out of range.
 */
static bool storeP25(const char *text, const Suggestions::Entry *picked)
{
    const uint32_t dst = parseId(pickedValue(text, picked), 10, UINT32_MAX);
    if ((dst == 0u) || (dst > P25_TALKGROUP_MAX))
        return false;

    state.settings.p25_dstId = dst;
    return true;
}

/** The callsign field openCallsign() writes, and its capacity. */
static char *callsignDst;
static uint16_t callsignCap;

/**
 * Store a callsign field.
 *
 * @param text: text typed.
 * @param picked: suggestion picked, or nullptr.
 */
static bool storeCallsign(const char *text, const Suggestions::Entry *picked)
{
    sniprintf(callsignDst, callsignCap, "%s", pickedValue(text, picked));
    return true;
}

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

        case OPMODE_DMR: {
            s = TextInputView::openPick(STR(talkgroup), "", ID_CAP,
                                        CHARSET_DIGITS, MTAP_DIGITS, storeDmr,
                                        /*rtx=*/true);
            if (s == nullptr)
                return false;

            /* # switches between a talkgroup and a private call. */
            EditRequest &r = uiMemory.edit;
            r.toggle = switchDmr;
            r.alt = (st.dmr_private_call != 0u);
            r.title = switchDmr(r.alt, *s, r.work, r.cap);
            return true;
        }

        case OPMODE_P25:
            sniprintf(id, sizeof(id), "%lu",
                      static_cast<unsigned long>(st.p25_dstId));
            s = TextInputView::openPick(STR(talkgroup), id, sizeof(id),
                                        CHARSET_DIGITS, MTAP_DIGITS, storeP25,
                                        /*rtx=*/true);
            break;

        case OPMODE_DSTAR:
            s = TextInputView::openPick(STR(to), st.dstar_ur,
                                        sizeof(settings::dstar_ur),
                                        CHARSET_CALLSIGN, MTAP_CALLSIGN,
                                        storeDstar, /*rtx=*/true);
            break;

        default:
            break;
    }

    if (s == nullptr)
        return false;

    suggest(*s, mode);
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
    } else {
        suggest(*s, mode);
    }

    addSources(*s, mode, Field::Recipient);
    return true;
}

bool DstPicker::openCallsign(const UiText &title, char *dst, uint16_t cap,
                             uint8_t mode, Field field)
{
    Suggestions *s = TextInputView::openPick(title, dst, cap, CHARSET_CALLSIGN,
                                             MTAP_CALLSIGN, storeCallsign,
                                             /*rtx=*/true);
    if (s == nullptr)
        return false;

    callsignDst = dst;
    callsignCap = cap;
    s->add(dst, nullptr, Kind::Plain);
    if (field == Field::Repeater) {
        s->add(DSTAR_DIRECT, nullptr, Kind::Plain);
        s->add(uiMemory.dstarRepeater, nullptr, Kind::Plain);
        addRepeaters(*s);
    } else {
        addHeard(*s, mode, Kind::Plain);
    }

    addSources(*s, mode, field);
    return true;
}

} // namespace ortxui

/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/AprsSettingsView.hpp"
#include "views/TextInputView.hpp"
#include "base/UiFormat.hpp"
#include "core/aprs_station.h"
#include "core/beacon.h"
#include "core/beeps.h"
#include "core/state.h"
#include "core/utils.h"
#include "protocols/APRS/symbols.h"
#include "widgets/Charsets.hpp"

#include <cstdio>
#include <cstring>

namespace ortxui
{

/** Beacon intervals offered, seconds. */
static constexpr uint16_t INTERVALS[] = { 30,  60,  120,  180,  300,
                                          600, 900, 1200, 1800, 3600 };

/** The settings as the screen last saw them: an editor's change shows. */
static struct aprsSettings seen;
static bool seenValid;

/** The fixed position as typed, read back when the editor returns. */
static char fixedText[24];
static bool fixedEditing;

bool parseAprsPosition(const char *text, int32_t *lat, int32_t *lon)
{
    int32_t v[2] = { 0, 0 };
    const char *p = text;

    for (int i = 0; i < 2; i++) {
        while (*p == ' ')
            p++;
        const bool neg = (*p == '-');
        if ((*p == '-') || (*p == '+'))
            p++;
        if ((*p < '0') || (*p > '9'))
            return false;

        int32_t whole = 0;
        while ((*p >= '0') && (*p <= '9') && (whole < 1000))
            whole = (whole * 10) + (*p++ - '0');
        int32_t frac = 0;
        int32_t scale = 1000000;
        if (*p == '.') {
            p++;
            while ((*p >= '0') && (*p <= '9')) {
                if (scale > 1) {
                    scale /= 10;
                    frac += (*p - '0') * scale;
                }
                p++;
            }
        }
        v[i] = (whole * 1000000) + frac;
        if (neg)
            v[i] = -v[i];

        while (*p == ' ')
            p++;
        if ((i == 0) && (*p++ != ','))
            return false;
    }

    if ((*p != '\0') || (v[0] > 90000000) || (v[0] < -90000000)
        || (v[1] > 180000000) || (v[1] < -180000000))
        return false;

    *lat = v[0];
    *lon = v[1];
    return true;
}

/** Write a position as typed: "35.149000,-90.049000". */
static void formatPosition(int32_t lat, int32_t lon, char *out, size_t cap)
{
    const uint32_t a = static_cast<uint32_t>((lat < 0) ? -lat : lat);
    const uint32_t o = static_cast<uint32_t>((lon < 0) ? -lon : lon);
    sniprintf(out, cap, "%s%lu.%06lu,%s%lu.%06lu", (lat < 0) ? "-" : "",
              static_cast<unsigned long>(a / 1000000),
              static_cast<unsigned long>(a % 1000000), (lon < 0) ? "-" : "",
              static_cast<unsigned long>(o / 1000000),
              static_cast<unsigned long>(o % 1000000));
}

void AprsSettingsView::build()
{
    struct aprsSettings &a = state.aprs;

    /* Back from the editor: the position typed, if it is one */
    if (fixedEditing) {
        fixedEditing = false;
        int32_t lat, lon;
        if (parseAprsPosition(fixedText, &lat, &lon)) {
            a.fixedLat = lat;
            a.fixedLon = lon;
        } else {
            vp_beep(BEEP_REFUSED, LONG_BEEP);
        }
    }

    /* A text an editor changed is saved like a stepped value */
    if (seenValid && (memcmp(&seen, &a, sizeof(seen)) != 0))
        aprsStation_settingsChanged();
    seen = a;
    seenValid = true;

    items[RowSsid].label = STR(ssid);
    items[RowBeacon].label = STR(beacon);
    items[RowInterval].label = STR(beaconInterval);
    items[RowSymbol].label = STR(symbol);
    items[RowComment].label = STR(comment);
    /* Longer than a value buffer: the list ellipsizes them */
    items[RowComment].value = a.comment;
    items[RowPath].label = STR(path);
    items[RowPath].value = a.path;
    items[RowPosition].label = STR(position);
    items[RowFixed].label = STR(fixedPosition);
    items[RowTune].label = STR(tuneAprs);

    buildList(STR(aprs), items.data(), RowCount);
}

AprsSettingsView::RowKind AprsSettingsView::rowKind(uint8_t row) const
{
    switch (row) {
        case RowComment:
        case RowPath:
        case RowFixed:
        case RowTune:
            return RowKind::Action;
        default:
            return RowKind::Stepper;
    }
}

void AprsSettingsView::formatValue(uint8_t row, char *out, size_t cap)
{
    const struct aprsSettings &a = state.aprs;

    switch (row) {
        case RowSsid: {
            char call[12];
            aprsSettings_address(state.settings.callsign, a.ssid, call,
                                 sizeof(call));
            sniprintf(out, cap, "%s", call);
            break;
        }

        case RowBeacon: {
            UiText t = STR(off);
            if (a.beaconMethod == BEACON_MANUAL)
                t = STR(beaconManual);
            else if (a.beaconMethod == BEACON_INTERVAL)
                t = STR(beaconInterval);
            else if (a.beaconMethod == BEACON_ADAPTIVE)
                t = STR(beaconSmart);
            sniprintf(out, cap, "%s", t.str());
            break;
        }

        case RowInterval:
            if (a.beaconInterval < 60)
                sniprintf(out, cap, "%us",
                          static_cast<unsigned>(a.beaconInterval));
            else
                sniprintf(out, cap, "%umin",
                          static_cast<unsigned>(a.beaconInterval / 60));
            break;

        case RowSymbol: {
            const int i = aprsSymbolFind(a.symTable, a.symCode);
            if (i >= 0)
                sniprintf(out, cap, "%s", aprsSymbols[i].name);
            else
                sniprintf(out, cap, "%c%c", a.symTable, a.symCode);
            break;
        }

        case RowPosition:
            sniprintf(out, cap, "%s",
                      (a.beaconFixed ? STR(fixedPosition) : STR(gps)).str());
            break;

        case RowFixed:
            if ((a.fixedLat == 0) && (a.fixedLon == 0))
                sniprintf(out, cap, "-");
            else
                sniprintf(out, cap, "%ld.%03lu %ld.%03lu",
                          static_cast<long>(a.fixedLat / 1000000),
                          static_cast<unsigned long>(
                              ((a.fixedLat < 0) ? -a.fixedLat : a.fixedLat)
                              % 1000000 / 1000),
                          static_cast<long>(a.fixedLon / 1000000),
                          static_cast<unsigned long>(
                              ((a.fixedLon < 0) ? -a.fixedLon : a.fixedLon)
                              % 1000000 / 1000));
            break;

        case RowTune:
            sniprintf(out, cap, "%lu.%03lu",
                      static_cast<unsigned long>(a.frequency / 1000000),
                      static_cast<unsigned long>((a.frequency / 1000) % 1000));
            break;

        default:
            out[0] = '\0';
            break;
    }
}

/** Step an index through n values, wrapping. */
static size_t step(size_t at, size_t n, int8_t dir)
{
    return (dir > 0) ? ((at + 1) % n) : ((at + n - 1) % n);
}

void AprsSettingsView::onAdjust(uint8_t row, int8_t dir)
{
    struct aprsSettings &a = state.aprs;

    switch (row) {
        case RowSsid:
            a.ssid = static_cast<uint8_t>(step(a.ssid, 16, dir));
            break;

        case RowBeacon:
            a.beaconMethod = static_cast<uint8_t>(step(a.beaconMethod, 4, dir));
            break;

        case RowInterval: {
            size_t at = 0;
            for (size_t i = 0; i < ARRAY_SIZE(INTERVALS); i++) {
                if (INTERVALS[i] <= a.beaconInterval)
                    at = i;
            }
            at = step(at, ARRAY_SIZE(INTERVALS), dir);
            a.beaconInterval = INTERVALS[at];
            if (a.beaconMaxInterval < a.beaconInterval)
                a.beaconMaxInterval = a.beaconInterval;
            break;
        }

        case RowSymbol: {
            const int i = aprsSymbolFind(a.symTable, a.symCode);
            const size_t at = step((i < 0) ? 0 : static_cast<size_t>(i),
                                   aprsSymbolsNum, dir);
            a.symTable = aprsSymbols[at].table;
            a.symCode = aprsSymbols[at].code;
            break;
        }

        case RowPosition:
            a.beaconFixed = a.beaconFixed ? 0 : 1;
            break;

        default:
            return;
    }

    seen = a;
    aprsStation_settingsChanged();
    refreshValue(row);
}

NavIntent AprsSettingsView::onActivate(uint8_t row)
{
    struct aprsSettings &a = state.aprs;
    bool opened = false;

    switch (row) {
        case RowComment:
            opened = TextInputView::open(STR(comment), a.comment,
                                         sizeof(a.comment), CHARSET_TEXT,
                                         MTAP_TEXT, /*multiline=*/false,
                                         /*rtx=*/false);
            break;

        case RowPath:
            opened = TextInputView::open(STR(path), a.path, sizeof(a.path),
                                         CHARSET_TEXT, MTAP_TEXT,
                                         /*multiline=*/false, /*rtx=*/false);
            break;

        case RowFixed:
            formatPosition(a.fixedLat, a.fixedLon, fixedText,
                           sizeof(fixedText));
            fixedEditing = TextInputView::open(STR(fixedPosition), fixedText,
                                               sizeof(fixedText), CHARSET_TEXT,
                                               MTAP_TEXT, /*multiline=*/false,
                                               /*rtx=*/false);
            opened = fixedEditing;
            break;

        case RowTune:
            /* The selected tuner on the APRS frequency, in APRS mode: an FM
             * channel as wide as most APRS stations send */
            if (!modeAvailable(OPMODE_APRS)) {
                vp_beep(BEEP_REFUSED, LONG_BEEP);
                return NavIntent::none();
            }
            state.channel.mode = OPMODE_APRS;
            state.channel.rx_frequency = a.frequency;
            state.channel.tx_frequency = a.frequency;
            state.channel.bandwidth = BW_25;
            if (state.tuner_mode == VFO)
                state.vfo_channel = state.channel;
            requestSyncRtx();
            return NavIntent::popToRoot();

        default:
            break;
    }

    return opened ? NavIntent::push(ViewId::TextInput) : NavIntent::none();
}

} // namespace ortxui

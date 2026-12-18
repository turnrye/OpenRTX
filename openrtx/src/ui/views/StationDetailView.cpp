/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/StationDetailView.hpp"
#include "views/MessageComposeView.hpp"
#include "views/StationsView.hpp"
#include "base/UiFormat.hpp"
#include "core/beeps.h"
#include "core/messages.h"
#include "core/state.h"
#include "interfaces/delays.h"
#include "protocols/APRS/symbols.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ortxui
{

/** The station shown, by its callsign: the table moves as stations come. */
static char shownCall[STATION_CALL_LEN];

void StationDetailView::open(const char *call)
{
    strncpy(shownCall, call, sizeof(shownCall) - 1);
    shownCall[sizeof(shownCall) - 1] = '\0';
}

void StationDetailView::build()
{
    items[RowSymbol].label = STR(symbol);
    items[RowPosition].label = STR(position);
    items[RowRange].label = STR(distance);
    items[RowCourse].label = STR(speedShort);
    items[RowAltitude].label = STR(altitudeShort);
    items[RowComment].label = STR(comment);
    /* Longer than a value buffer: the list ellipsizes it */
    items[RowComment].value = comment;
    items[RowFreq].label = STR(frequency);
    items[RowHeard].label = STR(heardAgo);
    items[RowMessage].label = STR(newMessage);
    items[RowMessage].value = "";

    buildList(UiText(shownCall), items.data(), RowCount);
    refreshAll();
}

StationDetailView::RowKind StationDetailView::rowKind(uint8_t row) const
{
    (void)row;
    return RowKind::Action;
}

/**
 * Write a coordinate in degrees and thousandths, "35.149N".
 */
static void formatCoord(int32_t micro, char pos, char neg, char *out,
                        size_t cap)
{
    const uint32_t a = static_cast<uint32_t>((micro < 0) ? -micro : micro);
    sniprintf(out, cap, "%lu.%03lu%c", static_cast<unsigned long>(a / 1000000),
              static_cast<unsigned long>((a % 1000000) / 1000),
              (micro < 0) ? neg : pos);
}

void StationDetailView::formatValue(uint8_t row, char *out, size_t cap)
{
    out[0] = '\0';
    const struct station *s = stations_find(shownCall);
    if (s == nullptr)
        return;

    const bool pos = (s->valid & STATION_HAS_POSITION) != 0;
    switch (row) {
        case RowSymbol:
            if ((s->valid & STATION_HAS_SYMBOL) != 0) {
                const int i = aprsSymbolFind(s->symTable, s->symCode);
                if (i >= 0)
                    sniprintf(out, cap, "%s", aprsSymbols[i].name);
                else
                    sniprintf(out, cap, "%c%c", s->symTable, s->symCode);
            }
            break;

        case RowPosition:
            if (pos) {
                char lat[14], lon[14];
                formatCoord(s->latitude, 'N', 'S', lat, sizeof(lat));
                formatCoord(s->longitude, 'E', 'W', lon, sizeof(lon));
                sniprintf(out, cap, "%s %s", lat, lon);
            }
            break;

        case RowRange:
            if (!formatStationRange(*s, out, cap) && pos)
                sniprintf(out, cap, "%s", STR(noPosition).str());
            break;

        case RowCourse:
            if ((s->valid & STATION_HAS_VELOCITY) != 0)
                sniprintf(out, cap, "%u %ukm/h",
                          static_cast<unsigned>(s->course),
                          static_cast<unsigned>(s->speed));
            break;

        case RowAltitude:
            if ((s->valid & STATION_HAS_ALTITUDE) != 0)
                sniprintf(out, cap, "%dm", static_cast<int>(s->altitude));
            break;

        case RowFreq:
            if ((s->valid & STATION_HAS_FREQ) != 0)
                sniprintf(
                    out, cap, "%lu.%03lu",
                    static_cast<unsigned long>(s->freq.freq / 1000000),
                    static_cast<unsigned long>((s->freq.freq / 1000) % 1000));
            break;

        case RowHeard:
            formatStationAge(*s, out, cap);
            break;

        default:
            break;
    }
}

void StationDetailView::refreshAll()
{
    const struct station *s = stations_find(shownCall);
    strncpy(comment, (s != nullptr) ? s->text : "", sizeof(comment) - 1);
    comment[sizeof(comment) - 1] = '\0';

    for (uint8_t r = 0; r < RowCount; r++) {
        if ((r != RowComment) && (r != RowMessage))
            refreshValue(r, false);
    }
}

void StationDetailView::syncFromState(const state_t &s)
{
    View::syncFromState(s);

    const uint32_t now = static_cast<uint32_t>(getTick() / 1000);
    if (now == shownSecond)
        return;

    shownSecond = now;
    refreshAll();
}

NavIntent StationDetailView::onActivate(uint8_t row)
{
    if (row != RowMessage)
        return NavIntent::none();

    /* A message travels in APRS: the inbox must be running it */
    if (!messages_canCompose(OPMODE_APRS)
        || !MessageComposeView::open(shownCall, false)) {
        vp_beep(BEEP_REFUSED, LONG_BEEP);
        return NavIntent::none();
    }

    return NavIntent::push(ViewId::MessageCompose);
}

} // namespace ortxui

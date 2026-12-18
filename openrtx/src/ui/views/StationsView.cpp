/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/StationsView.hpp"
#include "views/StationDetailView.hpp"
#include "base/Event.hpp"
#include "base/UiFormat.hpp"
#include "core/aprs_station.h"
#include "interfaces/delays.h"
#include "interfaces/keyboard.h"
#include "protocols/APRS/symbols.h"
#include "widgets/TopBar.hpp"

#include <cstdio>
#include <cstring>

namespace ortxui
{

bool formatStationRange(const struct station &s, char *out, size_t size)
{
    int32_t lat, lon;

    out[0] = '\0';
    if (((s.valid & STATION_HAS_POSITION) == 0)
        || !aprsStation_position(&lat, &lon))
        return false;

    uint16_t bearing = 0;
    const uint32_t m = stations_distance(lat, lon, s.latitude, s.longitude,
                                         &bearing);
    if (m < 10000u)
        sniprintf(out, size, "%lu.%lukm %u",
                  static_cast<unsigned long>(m / 1000),
                  static_cast<unsigned long>((m % 1000) / 100),
                  static_cast<unsigned>(bearing));
    else
        sniprintf(out, size, "%lukm %u", static_cast<unsigned long>(m / 1000),
                  static_cast<unsigned>(bearing));
    return true;
}

void formatStationAge(const struct station &s, char *out, size_t size)
{
    const uint32_t age = static_cast<uint32_t>(getTick() / 1000) - s.lastHeard;

    if (age < 60)
        sniprintf(out, size, "%lus", static_cast<unsigned long>(age));
    else if (age < 3600)
        sniprintf(out, size, "%lum", static_cast<unsigned long>(age / 60));
    else
        sniprintf(out, size, "%luh", static_cast<unsigned long>(age / 3600));
}

void StationsView::build()
{
    const bool regular = (sizeClass() >= SizeClass::Regular);

    root.setArea(screenArea());
    root.setAxis(Axis::Column);

    TopBar &bar = useTopBar(STR(stations));

    listBox.setContentPad(1);
    listBox.setFlag(FlagFocusable, true);
    listBox.setGrow(1);
    listBox.setModel(this);

    emptyLabel.setFont(regular ? FONT_SIZE_10PT : FONT_SIZE_8PT);
    emptyLabel.setAlign(TEXT_ALIGN_CENTER);
    emptyLabel.setColor(Sem::OnSurfaceMuted);
    emptyLabel.setText(STR(noStations));
    emptyLabel.setGrow(1);

    root.addChild(&bar);
    root.addChild(&listBox);
    root.addChild(&emptyLabel);
    tree.addChild(&root);
    showEmpty();
    tree.focusFirst();
}

void StationsView::showEmpty()
{
    const bool empty = (stations_count() == 0);
    const struct station *first = stations_get(0);

    shown = stations_count();
    newest = (first != nullptr) ? first->lastHeard : 0;
    listBox.setFlag(FlagHidden, empty);
    emptyLabel.setFlag(FlagHidden, !empty);
    root.onLayout();
    tree.markAllDirty();
}

void StationsView::syncFromState(const state_t &s)
{
    View::syncFromState(s);

    /* A station heard anew comes first; the ages move on every second */
    const struct station *first = stations_get(0);
    const uint32_t heard = (first != nullptr) ? first->lastHeard : 0;
    const uint32_t now = static_cast<uint32_t>(getTick() / 1000);
    if ((stations_count() != shown) || (heard != newest)) {
        if ((shown == 0) != (stations_count() == 0))
            showEmpty();
        shown = stations_count();
        newest = heard;
    } else if (now == second) {
        return;
    }

    second = now;
    listBox.invalidate();
}

uint16_t StationsView::rowCount() const
{
    return static_cast<uint16_t>(stations_count());
}

void StationsView::rowAt(uint16_t index, ListItem &out) const
{
    const struct station *s = stations_get(index);
    if (s == nullptr) {
        out.label = "";
        return;
    }

    /* An emergency stands out ahead of the call */
    sniprintf(callBuf, sizeof(callBuf), "%s%s",
              ((s->valid & STATION_EMERGENCY) != 0) ? "! " : "", s->call);

    char range[16];
    char age[8];
    formatStationRange(*s, range, sizeof(range));
    formatStationAge(*s, age, sizeof(age));

    const char *symbol = "";
    if ((s->valid & STATION_HAS_SYMBOL) != 0) {
        const int i = aprsSymbolFind(s->symTable, s->symCode);
        symbol = (i >= 0) ? aprsSymbols[i].name : "";
    }

    sniprintf(valueBuf, sizeof(valueBuf), "%s%s%s%s%s", symbol,
              (symbol[0] != '\0') ? " " : "", range,
              (range[0] != '\0') ? " " : "", age);
    out.label = callBuf;
    out.value = valueBuf;
}

NavIntent StationsView::onEvent(const Event &e)
{
    if ((e.kind != EvKind::Key) || ((e.keys & KEY_ENTER) == 0u)
        || (stations_count() == 0))
        return View::onEvent(e);

    const struct station *s = stations_get(listBox.selected());
    if (s == nullptr)
        return NavIntent::none();

    StationDetailView::open(s->call);
    return NavIntent::push(ViewId::StationDetail);
}

} // namespace ortxui

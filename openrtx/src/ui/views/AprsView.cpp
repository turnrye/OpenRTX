/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/AprsView.hpp"
#include "base/UiFormat.hpp"
#include "core/aprs_beacon.h"
#include "core/aprs_station.h"
#include "core/beeps.h"
#include "core/messages.h"
#include "core/state.h"
#include "core/stations.h"
#include "interfaces/delays.h"

#include <cstdio>

namespace ortxui
{

void AprsView::build()
{
    items[RowStations].label = STR(stations);
    items[RowMessages].label = STR(messages);
    items[RowBeacon].label = STR(beaconNow);
    items[RowSettings].label = STR(settings);
    items[RowSettings].value = "";

    buildList(STR(aprs), items.data(), RowCount);
}

AprsView::RowKind AprsView::rowKind(uint8_t row) const
{
    (void)row;
    return RowKind::Action;
}

void AprsView::formatValue(uint8_t row, char *out, size_t cap)
{
    const uint32_t now = static_cast<uint32_t>(getTick() / 1000);

    switch (row) {
        case RowStations:
            sniprintf(out, cap, "%u", static_cast<unsigned>(stations_count()));
            break;

        case RowMessages: {
            const size_t unread = messages_countUnread();
            if (unread > 0)
                sniprintf(out, cap, "%u/%u", static_cast<unsigned>(unread),
                          static_cast<unsigned>(messages_count()));
            else
                sniprintf(out, cap, "%u",
                          static_cast<unsigned>(messages_count()));
            break;
        }

        case RowBeacon: {
            uint32_t age = 0;
            if (!aprsStation_position(nullptr, nullptr))
                sniprintf(out, cap, "%s", STR(noPosition).str());
            else if (!aprsBeacon_lastSent(&age, now))
                sniprintf(out, cap, "%s", STR(never).str());
            else if (age < 60)
                sniprintf(out, cap, "%lus", static_cast<unsigned long>(age));
            else if (age < 3600)
                sniprintf(out, cap, "%lum",
                          static_cast<unsigned long>(age / 60));
            else
                sniprintf(out, cap, "%luh",
                          static_cast<unsigned long>(age / 3600));
            break;
        }

        default:
            out[0] = '\0';
            break;
    }
}

void AprsView::syncFromState(const state_t &s)
{
    View::syncFromState(s);

    /* Counts and the beacon's age move on: once a second is enough */
    const uint32_t now = static_cast<uint32_t>(getTick() / 1000);
    if (now == shownSecond)
        return;

    shownSecond = now;
    refreshValue(RowStations, false);
    refreshValue(RowMessages, false);
    refreshValue(RowBeacon, false);
}

NavIntent AprsView::onActivate(uint8_t row)
{
    switch (row) {
        case RowStations:
            return NavIntent::push(ViewId::Stations);

        case RowMessages:
            return NavIntent::push(ViewId::Messages);

        case RowBeacon:
            /* Goes out on the selected tuner in APRS mode, once there is a
             * position and the channel is clear */
            if ((state.channel.mode != OPMODE_APRS)
                || !aprsStation_position(nullptr, nullptr)) {
                vp_beep(BEEP_REFUSED, LONG_BEEP);
                return NavIntent::none();
            }
            aprsStation_beaconNow();
            vp_beep(BEEP_FUNCTION_LATCH_ON, SHORT_BEEP);
            return NavIntent::none();

        default:
            return NavIntent::push(ViewId::AprsSettings);
    }
}

} // namespace ortxui

/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/HeardView.hpp"
#include "views/TxTarget.hpp"
#include "base/Event.hpp"
#include "base/UiFormat.hpp"
#include "core/beeps.h"
#include "core/voicePromptUtils.h"
#include "interfaces/delays.h"
#include "interfaces/keyboard.h"
#include "widgets/TopBar.hpp"

#include <cstdio>
#include <cstring>

namespace ortxui
{

/** Seconds in a minute and in an hour, for the age of a station. */
static constexpr uint32_t MINUTE_S = 60;
static constexpr uint32_t HOUR_S = 3600;

/**
 * Write how long ago a station was heard: seconds, minutes or hours.
 *
 * @param age: seconds.
 * @param out: output buffer.
 * @param size: its size.
 */
static void formatAge(uint32_t age, char *out, size_t size)
{
    if (age < MINUTE_S)
        sniprintf(out, size, "%lus", static_cast<unsigned long>(age));
    else if (age < HOUR_S)
        sniprintf(out, size, "%lum",
                  static_cast<unsigned long>(age / MINUTE_S));
    else
        sniprintf(out, size, "%luh", static_cast<unsigned long>(age / HOUR_S));
}

void HeardView::build()
{
    const bool regular = (sizeClass() >= SizeClass::Regular);

    root.setArea(screenArea());
    root.setAxis(Axis::Column);

    TopBar &bar = useTopBar(STR(lastHeard));

    listBox.setContentPad(1);
    listBox.setFlag(FlagFocusable, true);
    listBox.setGrow(1);
    listBox.setModel(this);

    emptyLabel.setFont(regular ? FONT_SIZE_10PT : FONT_SIZE_8PT);
    emptyLabel.setAlign(TEXT_ALIGN_CENTER);
    emptyLabel.setColor(Sem::OnSurfaceMuted);
    emptyLabel.setText(STR(nothingHeard));
    emptyLabel.setGrow(1);

    root.addChild(&bar);
    root.addChild(&listBox);
    root.addChild(&emptyLabel);
    tree.addChild(&root);
    showEmpty();
    tree.focusFirst();
}

void HeardView::showEmpty()
{
    const bool empty = (heard_count() == 0);
    const struct heardEntry *first = heard_get(0);

    shown = heard_count();
    newest = (first != nullptr) ? first->time : 0;
    listBox.setFlag(FlagHidden, empty);
    emptyLabel.setFlag(FlagHidden, !empty);
    root.onLayout();
    tree.markAllDirty();
}

void HeardView::syncFromState(const state_t &s)
{
    View::syncFromState(s);

    /* A station heard anew comes first; the ages move on every second. */
    const struct heardEntry *first = heard_get(0);
    const uint32_t time = (first != nullptr) ? first->time : 0;
    if ((heard_count() != shown) || (time != newest)) {
        if ((shown == 0) != (heard_count() == 0))
            showEmpty();
        shown = heard_count();
        newest = time;
    }

    listBox.invalidate();
}

uint16_t HeardView::rowCount() const
{
    return static_cast<uint16_t>(heard_count());
}

void HeardView::rowAt(uint16_t index, ListItem &out) const
{
    const struct heardEntry *e = heard_get(index);
    if (e == nullptr) {
        out.label = "";
        return;
    }

    char to[HEARD_CALL_LEN + 4];
    if (e->dstId != 0)
        sniprintf(to, sizeof(to), "%s%lu",
                  (e->group ? STR(talkgroupShort) : STR(idShort)).str(),
                  static_cast<unsigned long>(e->dstId));
    else
        sniprintf(to, sizeof(to), "%s", e->dst);

    char age[8];
    formatAge(static_cast<uint32_t>(getTick() / 1000) - e->time, age,
              sizeof(age));

    memcpy(callBuf, e->call, sizeof(callBuf));
    sniprintf(valueBuf, sizeof(valueBuf), "%s %s %s", modeLabel(e->mode).str(),
              to, age);
    out.label = callBuf;
    out.value = valueBuf;
}

NavIntent HeardView::onEvent(const Event &e)
{
    if ((e.kind != EvKind::Key) || ((e.keys & KEY_ENTER) == 0u)
        || (heard_count() == 0))
        return View::onEvent(e);

    /* Call the station back: one station in DMR, M17 and D-STAR, the
     * talkgroup it spoke on in P25. */
    const struct heardEntry *h = heard_get(listBox.selected());
    TxTarget t;
    t.mode = h->mode;
    t.call = h->call;
    t.id = (h->mode == OPMODE_P25) ? h->dstId : h->srcId;
    t.group = (h->mode == OPMODE_P25) && h->group;
    if (!setTxTarget(t)) {
        vp_beep(BEEP_REFUSED, LONG_BEEP);
        return NavIntent::none();
    }

    requestSyncRtx();
    vp_announceRadioMode(t.mode, vp_getVoiceLevelQueueFlags());
    return NavIntent::popToRoot();
}

} // namespace ortxui

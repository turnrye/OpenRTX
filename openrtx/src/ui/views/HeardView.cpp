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
#include "core/cps.h"
#include "core/voicePromptUtils.h"
#include "interfaces/cps_io.h"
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

#ifdef CONFIG_CPS_WRITE
/**
 * Keep a station heard in the contacts, its ID or callsign as its name, if
 * no contact has it. M17 contacts are left out: their address is encoded,
 * and a UI without the M17 stack cannot encode it.
 *
 * @param h: station.
 * @return false if it could not be kept.
 */
static bool saveContact(const struct heardEntry &h)
{
    if (h.mode == OPMODE_M17)
        return false;

    uint16_t free = 0;
    contact_t ct;
    while (cps_readContact(&ct, free) == 0) {
        if ((ct.mode == h.mode)
            && (strncmp(ct.name, h.call, sizeof(ct.name)) == 0))
            return false;
        free++;
    }

    memset(&ct, 0, sizeof(ct));
    strncpy(ct.name, h.call, sizeof(ct.name));
    ct.mode = h.mode;
    ct.info.dmr.id = h.srcId;
    ct.info.dmr.contactType = PRIVATE;
    /* A codeplug stored in records appends by writing past the last one,
     * a codeplug file by inserting there. */
    return (cps_writeContact(ct, free) == 0)
        || (cps_insertContact(ct, free) == 0);
}
#endif

NavIntent HeardView::onEvent(const Event &e)
{
#ifdef CONFIG_CPS_WRITE
    if ((e.kind == EvKind::Key) && ((e.keys & KEY_HASH) != 0u)
        && (heard_count() > 0)) {
        const bool saved = saveContact(*heard_get(listBox.selected()));
        vp_beep(saved ? BEEP_FUNCTION_LATCH_ON : BEEP_REFUSED, LONG_BEEP);
        return NavIntent::none();
    }
#endif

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

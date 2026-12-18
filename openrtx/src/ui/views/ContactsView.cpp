/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/ContactsView.hpp"
#include "views/TxTarget.hpp"
#include "core/beeps.h"
#include "core/voicePromptUtils.h"

extern "C" {
#include "interfaces/cps_io.h"
}

namespace ortxui
{

ContactsView::ContactsView() :
    CodeplugView(STR(contacts), STR(noContacts), UiText())
{
}

int ContactsView::readName(uint16_t index, char *name) const
{
    contact_t ct;
    const int ret = cps_readContact(&ct, index);
    if (ret == 0)
        copyName(name, ct.name);

    return ret;
}

NavIntent ContactsView::pick(uint16_t row)
{
    contact_t ct;
    char name[CPS_STR_SIZE];
    if (cps_readContact(&ct, row) != 0)
        return NavIntent::none();
    copyName(name, ct.name);

    /* M17 and D-STAR contacts are named by their callsign. */
    TxTarget t;
    t.mode = ct.mode;
    t.call = name;
    t.id = ct.info.dmr.id;
    t.group = (ct.info.dmr.contactType != PRIVATE);
    if (!setTxTarget(t)) {
        vp_beep(BEEP_REFUSED, LONG_BEEP);
        return NavIntent::none();
    }

    requestSyncRtx();
    vp_announceRadioMode(t.mode, vp_getVoiceLevelQueueFlags());
    return NavIntent::popToRoot();
}

} // namespace ortxui

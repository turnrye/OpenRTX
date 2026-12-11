/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/LcRotation.h"
#include <errno.h>
#include <string.h>

void dmrLcRotation_reset(struct dmrLcRotation *rot, const uint8_t *voiceLc)
{
    memset(rot, 0, sizeof(*rot));
    memcpy(rot->voice, voiceLc, DMR_LC_LENGTH);
}

int dmrLcRotation_add(struct dmrLcRotation *rot, const uint8_t *lc)
{
    if (rot->count >= DMR_LC_ROTATION_SIZE)
        return -ENOSPC;

    memcpy(rot->inband[rot->count], lc, DMR_LC_LENGTH);
    rot->count++;

    return 0;
}

const uint8_t *dmrLcRotation_next(struct dmrLcRotation *rot)
{
    const bool inband = rot->inbandTurn && (rot->count > 0);
    const uint8_t *lc = rot->voice;

    rot->inbandTurn = !rot->inbandTurn;

    if (inband) {
        lc = rot->inband[rot->next];
        rot->next = (rot->next + 1) % rot->count;
    }

    return lc;
}

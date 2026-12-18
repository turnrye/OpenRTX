/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "rtx/P25Squelch.hpp"

P25Squelch::P25Squelch() :
    unitId(0), talkgroup(0), nac(NAC_ANY), mode(MODE_NORMAL)
{
}

P25Squelch::~P25Squelch()
{
}

void P25Squelch::configure(const Mode mode, const uint16_t nac,
                           const uint32_t unitId, const uint32_t talkgroup)
{
    this->mode = mode;
    this->nac = nac;
    this->unitId = unitId;
    this->talkgroup = talkgroup;
}

bool P25Squelch::nacPasses(const uint16_t nac) const
{
    if ((mode == MODE_MONITOR) || (this->nac == NAC_ANY))
        return true;

    return nac == this->nac;
}

bool P25Squelch::callPasses(const bool unitToUnit, const uint32_t dst,
                            const bool emergency) const
{
    switch (mode) {
        case MODE_SELECTIVE:
            if (unitToUnit)
                return dst == unitId;
            return (dst == talkgroup) || (dst == TGID_ALL_CALL);

        case MODE_PRIVATE:
            if (unitToUnit)
                return dst == unitId;
            return emergency;

        default:
            return true;
    }
}

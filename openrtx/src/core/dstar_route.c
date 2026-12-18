/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/dstar_route.h"
#include <ctype.h>
#include <string.h>

/** Characters of a callsign in a repeater field, before the module. */
#define CALL_CHARS 7

bool dstarRoute_isDirect(const char *rpt)
{
    while (*rpt == ' ')
        rpt++;

    return (*rpt == '\0') || (strncmp(rpt, DSTAR_DIRECT, 6) == 0);
}

void dstarRoute_repeater(char *rpt)
{
    char call[CALL_CHARS + 1] = { 0 };
    char module;
    size_t n = 0;
    const char *c = rpt;

    if (dstarRoute_isDirect(rpt))
        return;

    /* The callsign, up to the first space or seven characters */
    while (*c == ' ')
        c++;
    while ((*c != '\0') && (*c != ' ') && (n < CALL_CHARS))
        call[n++] = (char)toupper((unsigned char)*c++);

    /* The module: the first character after the callsign */
    while (*c == ' ')
        c++;
    module = (char)toupper((unsigned char)*c);

    memset(rpt, ' ', CALL_CHARS);
    memcpy(rpt, call, n);
    rpt[CALL_CHARS] = module;
    rpt[CALL_CHARS + 1] = '\0';
}

void dstarRoute_gateway(const char *rpt1, char *rpt2)
{
    size_t n = strnlen(rpt1, CALL_CHARS);

    memset(rpt2, ' ', CALL_CHARS);
    memcpy(rpt2, rpt1, n);
    rpt2[CALL_CHARS] = 'G';
    rpt2[CALL_CHARS + 1] = '\0';
}

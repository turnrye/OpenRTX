/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstring>

#include "core/heard.h"

/**
 * Describe a DMR call.
 *
 * @param src: source ID.
 * @param dst: talkgroup.
 * @param active: being received.
 * @return the call.
 */
static struct callInfo dmrCall(uint32_t src, uint32_t dst, bool active)
{
    struct callInfo c;
    memset(&c, 0, sizeof(c));
    c.mode = OPMODE_DMR;
    c.srcId = src;
    c.dstId = dst;
    c.group = 1;
    c.active = active;
    return c;
}

/**
 * Describe a D-STAR call.
 *
 * @param my: MY callsign.
 * @param ur: UR callsign.
 * @return the call, being received.
 */
static struct callInfo dstarCall(const char *my, const char *ur)
{
    struct callInfo c;
    memset(&c, 0, sizeof(c));
    c.mode = OPMODE_DSTAR;
    strcpy(c.src, my);
    strcpy(c.dst, ur);
    c.active = 1;
    return c;
}

TEST_CASE("Heard: a call puts its station first, counted once", "[heard]")
{
    heard_clear();

    struct callInfo a = dmrCall(3112345, 91, true);
    for (uint32_t t = 10; t < 15; t++)
        heard_update(&a, t);

    REQUIRE(heard_count() == 1);
    const struct heardEntry *e = heard_get(0);
    REQUIRE(strcmp(e->call, "3112345") == 0);
    REQUIRE(e->calls == 1);
    REQUIRE(e->time == 14);
    REQUIRE(e->dstId == 91);
    REQUIRE(e->group == 1);

    /* The call ends, another station speaks, then the first again */
    struct callInfo idle = dmrCall(3112345, 91, false);
    heard_update(&idle, 15);
    struct callInfo b = dstarCall("N0RYE", "CQCQCQ");
    heard_update(&b, 20);
    REQUIRE(heard_count() == 2);
    REQUIRE(strcmp(heard_get(0)->call, "N0RYE") == 0);
    REQUIRE(strcmp(heard_get(0)->dst, "CQCQCQ") == 0);

    heard_update(&a, 30);
    REQUIRE(heard_count() == 2);
    REQUIRE(strcmp(heard_get(0)->call, "3112345") == 0);
    REQUIRE(heard_get(0)->calls == 2);
    REQUIRE(heard_get(2) == nullptr);
}

TEST_CASE("Heard: a full list drops the oldest station", "[heard]")
{
    heard_clear();

    for (uint32_t i = 0; i <= CONFIG_HEARD_MAX; i++) {
        struct callInfo c = dmrCall(1000 + i, 9, true);
        heard_update(&c, i);
        struct callInfo idle = dmrCall(1000 + i, 9, false);
        heard_update(&idle, i);
    }

    REQUIRE(heard_count() == CONFIG_HEARD_MAX);
    REQUIRE(heard_get(0)->srcId == 1000 + CONFIG_HEARD_MAX);
    REQUIRE(heard_get(CONFIG_HEARD_MAX - 1)->srcId == 1001);
}

TEST_CASE("Heard: nothing heard is no station", "[heard]")
{
    heard_clear();

    struct callInfo none;
    memset(&none, 0, sizeof(none));
    heard_update(&none, 1);
    REQUIRE(heard_count() == 0);
}

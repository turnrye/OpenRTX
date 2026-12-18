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
 * @return the rtx status receiving it.
 */
static rtxStatus_t dmrCall(uint32_t src, uint32_t dst, bool active)
{
    rtxStatus_t st;
    memset(&st, 0, sizeof(st));
    st.opMode = OPMODE_DMR;
    st.dmrRxSrcId = src;
    st.dmrRxDstId = dst;
    st.dmrRxGroupCall = 1;
    st.dmrLcValid = active;
    return st;
}

/**
 * Describe an M17 call.
 *
 * @param src: source callsign.
 * @param dst: destination.
 * @return the rtx status receiving it.
 */
static rtxStatus_t m17Call(const char *src, const char *dst)
{
    rtxStatus_t st;
    memset(&st, 0, sizeof(st));
    st.opMode = OPMODE_M17;
    strcpy(st.M17_src, src);
    strcpy(st.M17_dst, dst);
    st.lsfOk = true;
    return st;
}

TEST_CASE("Heard: a call puts its station first, counted once", "[heard]")
{
    heard_clear();

    rtxStatus_t a = dmrCall(3112345, 91, true);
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
    rtxStatus_t idle = dmrCall(3112345, 91, false);
    heard_update(&idle, 15);
    rtxStatus_t b = m17Call("N0RYE", "ALL");
    heard_update(&b, 20);
    REQUIRE(heard_count() == 2);
    REQUIRE(strcmp(heard_get(0)->call, "N0RYE") == 0);
    REQUIRE(strcmp(heard_get(0)->dst, "ALL") == 0);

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
        rtxStatus_t c = dmrCall(1000 + i, 9, true);
        heard_update(&c, i);
        rtxStatus_t idle = dmrCall(1000 + i, 9, false);
        heard_update(&idle, i);
    }

    REQUIRE(heard_count() == CONFIG_HEARD_MAX);
    REQUIRE(heard_get(0)->srcId == 1000 + CONFIG_HEARD_MAX);
    REQUIRE(heard_get(CONFIG_HEARD_MAX - 1)->srcId == 1001);
}

TEST_CASE("Heard: nothing heard is no station", "[heard]")
{
    heard_clear();

    rtxStatus_t none;
    memset(&none, 0, sizeof(none));
    none.opMode = OPMODE_FM;
    heard_update(&none, 1);
    REQUIRE(heard_count() == 0);
}

TEST_CASE("Heard: the receiver and the repeater of a station", "[heard]")
{
    heard_clear();

    rtxStatus_t st;
    memset(&st, 0, sizeof(st));
    st.opMode = OPMODE_DSTAR;
    st.lsfOk = true;
    st.rxReceiver = 1;
    strcpy(st.dstarRxMy, "KJ4OVA");
    strcpy(st.dstarRxUr, "CQCQCQ");
    strcpy(st.dstarRxRpt1, "W4BS   B");
    heard_update(&st, 5);

    REQUIRE(heard_count() == 1);
    REQUIRE(heard_get(0)->receiver == 1);
    REQUIRE(strcmp(heard_get(0)->via, "W4BS   B") == 0);
    REQUIRE(strcmp(heard_get(0)->dst, "CQCQCQ") == 0);
}

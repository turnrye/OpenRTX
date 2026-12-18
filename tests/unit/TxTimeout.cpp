/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <pthread.h>

#include "emulator.h"
#include "interfaces/delays.h"
#include "rtx/TxTimeout.hpp"
#include "rtx/rtx.h"

static constexpr uint32_t LIMIT_MS = 180000;

/* ---------------------------------------------------------- the class alone */

TEST_CASE("TX timeout times a transmission from its start", "[rtx][tot]")
{
    TxTimeout tot;

    // Pressed, but nothing transmits yet (a menu, a talk permit tone)
    REQUIRE_FALSE(tot.update(0, true, false, LIMIT_MS));
    REQUIRE_FALSE(tot.update(500000, true, false, LIMIT_MS));

    // Transmitting from 500 s: runs out at 680 s, once
    REQUIRE_FALSE(tot.update(500000, true, true, LIMIT_MS));
    REQUIRE_FALSE(tot.update(679999, true, true, LIMIT_MS));
    REQUIRE_FALSE(tot.expired());
    REQUIRE(tot.update(680000, true, true, LIMIT_MS));
    REQUIRE(tot.expired());
    REQUIRE_FALSE(tot.update(680030, true, false, LIMIT_MS));
    REQUIRE(tot.expired());

    // Withdrawn until the release, whatever the mode does meanwhile
    REQUIRE_FALSE(tot.update(900000, true, true, LIMIT_MS));
    REQUIRE(tot.expired());
    REQUIRE_FALSE(tot.update(900030, false, false, LIMIT_MS));
    REQUIRE_FALSE(tot.expired());

    // A new press is a new transmission, timed afresh
    REQUIRE_FALSE(tot.update(900060, true, true, LIMIT_MS));
    REQUIRE_FALSE(tot.update(1080059, true, true, LIMIT_MS));
    REQUIRE(tot.update(1080060, true, true, LIMIT_MS));
}

TEST_CASE("TX timeout tells how long a transmission may last", "[rtx][tot]")
{
    TxTimeout tot;

    // Nothing timed yet
    REQUIRE(tot.remaining(0, LIMIT_MS) == 0);
    REQUIRE_FALSE(tot.update(0, true, false, LIMIT_MS));
    REQUIRE(tot.remaining(0, LIMIT_MS) == 0);

    // From the start of the transmission down to the timeout
    REQUIRE_FALSE(tot.update(1000, true, true, LIMIT_MS));
    REQUIRE(tot.remaining(1000, LIMIT_MS) == LIMIT_MS);
    REQUIRE(tot.remaining(61000, LIMIT_MS) == (LIMIT_MS - 60000));
    REQUIRE(tot.remaining(1000, 0) == 0);
    REQUIRE(tot.update(1000 + LIMIT_MS, true, true, LIMIT_MS));
    REQUIRE(tot.remaining(1000 + LIMIT_MS, LIMIT_MS) == 0);
}

TEST_CASE("TX timeout of 0 never runs out", "[rtx][tot]")
{
    TxTimeout tot;

    REQUIRE_FALSE(tot.update(0, true, true, 0));
    REQUIRE_FALSE(tot.update(24 * 3600 * 1000LL, true, true, 0));
    REQUIRE_FALSE(tot.expired());
}

TEST_CASE("TX timeout restarts on a release before it runs out", "[rtx][tot]")
{
    TxTimeout tot;

    REQUIRE_FALSE(tot.update(0, true, true, LIMIT_MS));
    REQUIRE_FALSE(tot.update(170000, true, true, LIMIT_MS));
    REQUIRE_FALSE(tot.update(170030, false, false, LIMIT_MS));
    REQUIRE_FALSE(tot.update(171000, true, true, LIMIT_MS));
    REQUIRE_FALSE(tot.update(350999, true, true, LIMIT_MS));
    REQUIRE(tot.update(351000, true, true, LIMIT_MS));
}

/* ------------------------------------------------------ through the rtx task */

static pthread_mutex_t rtxMutex = PTHREAD_MUTEX_INITIALIZER;

/**
 * Configure the rtx module for FM with a transmit timeout.
 *
 * @param seconds: transmit timeout, 0 for none.
 */
static void configureFm(const uint16_t seconds)
{
    rtxStatus_t cfg = *rtx_getStatus();
    cfg.opMode = OPMODE_FM;
    cfg.txTimeout = seconds;
    rtx_configure(&cfg);
    rtx_task();
}

/**
 * Run the rtx task for a while.
 *
 * @param ms: how long, in milliseconds.
 */
static void runFor(const long long ms)
{
    long long end = getTick() + ms;
    while (getTick() < end)
        rtx_task();
}

/**
 * Run the rtx task until FM transmits, for one second at most.
 *
 * @return true if it transmits.
 */
static bool keyUp()
{
    long long end = getTick() + 1000;
    while ((rtx_getStatus()->opStatus != TX) && (getTick() < end))
        rtx_task();

    return rtx_getStatus()->opStatus == TX;
}

TEST_CASE("TX timeout ends an FM transmission keyed on the radio",
          "[rtx][tot][fm]")
{
    rtx_init(&rtxMutex);
    configureFm(1);

    emulator_state.PTTstatus = true;
    REQUIRE(keyUp());
    runFor(800);
    REQUIRE(rtx_getStatus()->opStatus == TX);

    // Ended at one second, and not keyed again while held
    runFor(400);
    REQUIRE(rtx_getStatus()->opStatus != TX);
    REQUIRE(rtx_txTimedOut());
    REQUIRE_FALSE(rtx_pttActive());
    runFor(300);
    REQUIRE(rtx_getStatus()->opStatus != TX);

    // Released and pressed again: a new transmission
    emulator_state.PTTstatus = false;
    rtx_task();
    REQUIRE_FALSE(rtx_txTimedOut());
    emulator_state.PTTstatus = true;
    REQUIRE(keyUp());

    emulator_state.PTTstatus = false;
    rtx_task();
    rtx_terminate();
}

TEST_CASE("TX timeout drops a remote controller's PTT hold", "[rtx][tot][fm]")
{
    rtx_init(&rtxMutex);
    configureFm(1);

    REQUIRE(rtx_holdPtt(getTick() + 60000) == 0);
    REQUIRE(keyUp());
    runFor(1200);
    REQUIRE(rtx_getStatus()->opStatus != TX);
    REQUIRE_FALSE(rtx_pttActive());

    // Nothing is held any more: a new hold is a new transmission
    rtx_task();
    REQUIRE_FALSE(rtx_txTimedOut());
    REQUIRE(rtx_holdPtt(getTick() + 60000) == 0);
    REQUIRE(keyUp());

    rtx_releasePtt();
    rtx_task();
    rtx_terminate();
}

TEST_CASE("TX timeout off lets FM transmit on", "[rtx][tot][fm]")
{
    rtx_init(&rtxMutex);
    configureFm(0);

    emulator_state.PTTstatus = true;
    REQUIRE(keyUp());
    runFor(1200);
    REQUIRE(rtx_getStatus()->opStatus == TX);
    REQUIRE_FALSE(rtx_txTimedOut());

    emulator_state.PTTstatus = false;
    rtx_task();
    rtx_terminate();
}

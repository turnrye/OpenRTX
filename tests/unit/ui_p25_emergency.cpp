/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The P25 emergency indications of the tuner's channel line: a received
 * emergency call, and our own emergency state.
 */

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <pthread.h>

extern "C" {
#include "core/settings.h"
#include "core/state.h"
#include "rtx/rtx.h"
}

#include "views/TunerView.hpp"

using namespace ortxui;

static pthread_mutex_t rtxMutex = PTHREAD_MUTEX_INITIALIZER; ///< For rtx_init()

static constexpr uint32_t SRC = 1234567; ///< Source of the received call
static constexpr uint32_t TG = 10100;    ///< Its talkgroup

/**
 * Get the rtx status to play a received call into.
 *
 * @return the status the UI reads.
 */
static rtxStatus_t &status()
{
    return *const_cast<rtxStatus_t *>(rtx_getStatus());
}

/**
 * Describe the live tuner on a P25 channel in VFO mode.
 *
 * @param opStatus: RX or TX.
 * @param emergency: our emergency state is on.
 * @return what the tuner shows.
 */
static TunerState describeP25(uint8_t opStatus, bool emergency = false)
{
    state_t s = state;
    s.settings = default_settings;
    s.settings.p25_emergency = emergency ? 1 : 0;
    s.tuner_mode = VFO;
    s.channel.mode = OPMODE_P25;

    TunerState t;
    TunerView::describe(0, s, opStatus, true, t);
    return t;
}

/**
 * Receive a group call, an emergency or a routine one.
 *
 * @param emergency: the call is an emergency call.
 */
static void receiveCall(bool emergency)
{
    rtxStatus_t &rs = status();
    rs.lsfOk = true;
    rs.P25_SrcId = SRC;
    rs.P25_DstId = TG;
    rs.p25RxGroupCall = 1;
    rs.p25RxEmergency = emergency ? 1 : 0;
}

/** End the call being received. */
static void endCall()
{
    status().lsfOk = false;
}

/*
 * One test case, in order: a received emergency call stays shown for ten
 * seconds, which would hide our own emergency state in a later check.
 */
TEST_CASE("P25 emergencies are shown on the channel line", "[ui][p25]")
{
    rtx_init(&rtxMutex);
    state.settings = default_settings; /* the destination label reads it */
    endCall();

    /* Our emergency state: the default talkgroup is 1. */
    REQUIRE(strcmp(describeP25(RX).name, "TG1") == 0);
    REQUIRE(strcmp(describeP25(RX, true).name, "EMRG TG1") == 0);
    REQUIRE(strcmp(describeP25(TX, true).name, "EMRG TG1") == 0);

    /* A routine call being received does not read as an emergency call. */
    receiveCall(false);
    REQUIRE(strcmp(describeP25(RX).name, "1234567>TG10100") == 0);
    REQUIRE(strcmp(describeP25(RX, true).name, "1234567>TG10100") == 0);

    /* A received emergency call shows EMRG, then its source for a while. */
    receiveCall(true);
    REQUIRE(strcmp(describeP25(RX).name, "EMRG 1234567>TG10100") == 0);

    endCall();
    REQUIRE(strcmp(describeP25(RX).name, "EMRG 1234567") == 0);

    /* A routine call coming meanwhile shows as such. */
    receiveCall(false);
    REQUIRE(strcmp(describeP25(RX).name, "1234567>TG10100") == 0);
    endCall();
}

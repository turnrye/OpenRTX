/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Receiving DMR calls from synthetic bursts, the way a baseband hands them
 * over: what each burst asks of the baseband, and the call it leaves.
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>

#include "protocols/DMR/Receiver.h"
#include "protocols/DMR/LinkControl.h"

static constexpr uint8_t CC = 1;
static constexpr uint32_t OWN_ID = 3101003;
static constexpr uint32_t TALKGROUP = 9;

/* A burst carrying the link control of a voice call. */
static struct dmrBurst lcBurst(enum dmrBurstKind kind,
                               enum dmrDataType dataType, bool group,
                               uint32_t dst, uint32_t src)
{
    uint8_t lc[DMR_LC_LENGTH];
    dmr_buildVoiceLc(lc, group, dst, src);

    struct dmrBurst b;
    memset(&b, 0, sizeof(b));
    b.kind = kind;
    b.dataType = dataType;
    b.sync = DMR_SYNC_UNKNOWN;
    b.colorCode = CC;
    b.slot = DMR_SLOT_UNKNOWN;
    b.crcOk = true;
    b.locked = true;
    b.length = DMR_BURST_LC_LENGTH;
    memcpy(b.data, lc, DMR_BURST_LC_LENGTH);
    return b;
}

static struct dmrBurst header(uint32_t dst = TALKGROUP, uint32_t src = 2357322,
                              bool group = true)
{
    return lcBurst(DMR_BURST_DATA, DMR_DATA_VOICE_HEADER, group, dst, src);
}

static struct dmrBurst terminator(uint32_t dst = TALKGROUP,
                                  uint32_t src = 2357322)
{
    return lcBurst(DMR_BURST_DATA, DMR_DATA_TERMINATOR, true, dst, src);
}

static struct dmrBurst embeddedLc(uint32_t dst = TALKGROUP,
                                  uint32_t src = 2357322)
{
    struct dmrBurst b = lcBurst(DMR_BURST_EMBEDDED_LC, DMR_DATA_PI_HEADER, true,
                                dst, src);
    b.colorCode = 7;
    return b;
}

/* A burst with no link control: voice, or a data type without one. */
static struct dmrBurst plainBurst(enum dmrBurstKind kind,
                                  enum dmrDataType dataType = DMR_DATA_IDLE)
{
    struct dmrBurst b;
    memset(&b, 0, sizeof(b));
    b.kind = kind;
    b.dataType = dataType;
    b.colorCode = (kind == DMR_BURST_VOICE_SYNC) ? DMR_CC_UNKNOWN : CC;
    b.crcOk = true;
    b.locked = true;
    return b;
}

static struct dmrReceiver receiver(bool promiscuous = true)
{
    struct dmrRxFilter filter = { promiscuous, OWN_ID, TALKGROUP };
    struct dmrReceiver rx;
    dmrRx_reset(&rx, &filter);
    return rx;
}

TEST_CASE("DMR receiver follows a call from its header to its terminator",
          "[dmr][receiver]")
{
    struct dmrReceiver rx = receiver();
    struct dmrBurst h = header();
    struct dmrBurst t = terminator();

    REQUIRE(dmrRx_takeBurst(&rx, &h, 0) == DMR_RX_FOLLOW);
    REQUIRE(rx.call.active);
    REQUIRE(rx.call.call.srcId == 2357322);
    REQUIRE(rx.call.colorCode == CC);

    // The headers that follow are the same call
    REQUIRE(dmrRx_takeBurst(&rx, &h, 60) == DMR_RX_NONE);

    REQUIRE(dmrRx_takeBurst(&rx, &t, 120) == DMR_RX_END);
    REQUIRE_FALSE(rx.call.active);

    // A repeated terminator finds no call
    REQUIRE(dmrRx_takeBurst(&rx, &t, 180) == DMR_RX_NONE);
}

TEST_CASE("DMR receiver joins a call late on its embedded link control",
          "[dmr][receiver]")
{
    struct dmrReceiver rx = receiver();
    struct dmrBurst e = embeddedLc();

    REQUIRE(dmrRx_takeBurst(&rx, &e, 0) == DMR_RX_FOLLOW);
    REQUIRE(rx.call.colorCode == 7);
    REQUIRE(dmrRx_takeBurst(&rx, &e, 360) == DMR_RX_NONE);
}

TEST_CASE("DMR receiver plays the voice of a clear call only",
          "[dmr][receiver]")
{
    struct dmrReceiver rx = receiver();
    struct dmrBurst a = plainBurst(DMR_BURST_VOICE_SYNC);
    struct dmrBurst b = plainBurst(DMR_BURST_VOICE);

    // No call yet: voice is not played
    REQUIRE(dmrRx_takeBurst(&rx, &a, 0) == DMR_RX_NONE);

    struct dmrBurst h = header();
    dmrRx_takeBurst(&rx, &h, 0);
    REQUIRE(dmrRx_takeBurst(&rx, &a, 60) == DMR_RX_PLAY);
    REQUIRE(dmrRx_takeBurst(&rx, &b, 120) == DMR_RX_PLAY);

    // An encrypted call is followed but not played
    struct dmrBurst enc = header(TALKGROUP, 1234567);
    enc.data[2] |= 0x40;
    REQUIRE(dmrRx_takeBurst(&rx, &enc, 180) == DMR_RX_FOLLOW);
    REQUIRE(rx.call.call.encrypted);
    REQUIRE(dmrRx_takeBurst(&rx, &b, 240) == DMR_RX_NONE);

    // Its voice still keeps it going
    REQUIRE_FALSE(dmrRx_expired(&rx, 700));
}

TEST_CASE("DMR receiver ignores bursts that failed the baseband's check",
          "[dmr][receiver]")
{
    struct dmrReceiver rx = receiver();
    struct dmrBurst h = header();
    h.crcOk = false;
    REQUIRE(dmrRx_takeBurst(&rx, &h, 0) == DMR_RX_NONE);
    REQUIRE_FALSE(rx.call.active);

    h.crcOk = true;
    dmrRx_takeBurst(&rx, &h, 0);

    // A failed voice burst does not keep the call going
    struct dmrBurst b = plainBurst(DMR_BURST_VOICE);
    b.crcOk = false;
    REQUIRE(dmrRx_takeBurst(&rx, &b, 400) == DMR_RX_NONE);
    REQUIRE(dmrRx_expired(&rx, 501));

    // Nor does a failed terminator end it
    struct dmrBurst t = terminator();
    t.crcOk = false;
    REQUIRE(dmrRx_takeBurst(&rx, &t, 450) == DMR_RX_NONE);
    REQUIRE(rx.call.active);
}

TEST_CASE("DMR receiver counts only the bursts of a transmission locked to",
          "[dmr][receiver]")
{
    struct dmrReceiver rx = receiver();

    // A header heard before the baseband locked starts no call
    struct dmrBurst h = header();
    h.locked = false;
    REQUIRE(dmrRx_takeBurst(&rx, &h, 0) == DMR_RX_NONE);
    REQUIRE_FALSE(rx.call.active);

    // Nor does an embedded link control
    struct dmrBurst e = embeddedLc();
    e.locked = false;
    REQUIRE(dmrRx_takeBurst(&rx, &e, 0) == DMR_RX_NONE);
}

TEST_CASE("DMR receiver leaves other link controls and data bursts alone",
          "[dmr][receiver]")
{
    struct dmrReceiver rx = receiver();
    struct dmrBurst h = header();
    dmrRx_takeBurst(&rx, &h, 0);

    // A talker alias header in the embedded signalling, FLCO 4: it is not a
    // voice call's, so it neither restarts nor ends the call
    struct dmrBurst alias = embeddedLc(0x123456, 0x789ABC);
    alias.data[0] = 0x04;
    REQUIRE(dmrRx_takeBurst(&rx, &alias, 60) == DMR_RX_NONE);
    REQUIRE(rx.call.active);
    REQUIRE(rx.call.call.srcId == 2357322);

    // Nor does a terminator carrying it
    struct dmrBurst t = terminator();
    t.data[0] = 0x04;
    REQUIRE(dmrRx_takeBurst(&rx, &t, 120) == DMR_RX_NONE);
    REQUIRE(rx.call.active);

    // Data types other than the header and the terminator do nothing
    const enum dmrDataType others[] = {
        DMR_DATA_PI_HEADER, DMR_DATA_CSBK,      DMR_DATA_MBC_HEADER,
        DMR_DATA_HEADER,    DMR_DATA_RATE_HALF, DMR_DATA_RATE_3_4,
        DMR_DATA_IDLE,      DMR_DATA_RATE_1,
    };
    for (enum dmrDataType dt : others) {
        struct dmrBurst d = plainBurst(DMR_BURST_DATA, dt);
        REQUIRE(dmrRx_takeBurst(&rx, &d, 180) == DMR_RX_NONE);
    }
    REQUIRE(rx.call.active);

    // A header the baseband gave no link control with is not a call
    struct dmrReceiver idle = receiver();
    struct dmrBurst bare = header();
    bare.length = 0;
    REQUIRE(dmrRx_takeBurst(&idle, &bare, 0) == DMR_RX_NONE);
}

TEST_CASE("DMR receiver takes another station's header as a new call",
          "[dmr][receiver]")
{
    struct dmrReceiver rx = receiver();
    struct dmrBurst first = header(TALKGROUP, 2357322);
    struct dmrBurst other = header(TALKGROUP, 1234567);

    dmrRx_takeBurst(&rx, &first, 0);
    REQUIRE(dmrRx_takeBurst(&rx, &other, 60) == DMR_RX_FOLLOW);
    REQUIRE(rx.call.call.srcId == 1234567);

    // The first station's terminator does not end the second's call
    struct dmrBurst t = terminator(TALKGROUP, 2357322);
    REQUIRE(dmrRx_takeBurst(&rx, &t, 120) == DMR_RX_NONE);
    REQUIRE(rx.call.active);
}

TEST_CASE("DMR receiver takes only the calls its filter lets through",
          "[dmr][receiver]")
{
    struct dmrReceiver rx = receiver(false);

    struct dmrBurst otherGroup = header(91);
    REQUIRE(dmrRx_takeBurst(&rx, &otherGroup, 0) == DMR_RX_NONE);

    struct dmrBurst toUs = header(OWN_ID, 2357322, false);
    REQUIRE(dmrRx_takeBurst(&rx, &toUs, 60) == DMR_RX_FOLLOW);

    struct dmrBurst ours = header(TALKGROUP, 1234567);
    REQUIRE(dmrRx_takeBurst(&rx, &ours, 120) == DMR_RX_FOLLOW);

    // A new filter applies from the next call on
    struct dmrRxFilter everything = { true, OWN_ID, TALKGROUP };
    dmrRx_setFilter(&rx, &everything);
    REQUIRE(dmrRx_takeBurst(&rx, &otherGroup, 180) == DMR_RX_FOLLOW);
}

TEST_CASE("DMR receiver gives a silent call up after half a second",
          "[dmr][receiver]")
{
    struct dmrReceiver rx = receiver();
    REQUIRE_FALSE(dmrRx_expired(&rx, 10000));

    struct dmrBurst h = header();
    dmrRx_takeBurst(&rx, &h, 1000);
    REQUIRE_FALSE(dmrRx_expired(&rx, 1500));
    REQUIRE(dmrRx_expired(&rx, 1501));

    // The baseband ends it
    dmrRx_endCall(&rx, DMR_END_TIMEOUT);
    REQUIRE_FALSE(rx.call.active);
    REQUIRE_FALSE(dmrRx_expired(&rx, 1501));
}

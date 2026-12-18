/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * OpMode_APRS on a frame modem (interfaces/framemodem.h), built with
 * CONFIG_FRAME_MODEM against a fake modem: frames received reach the
 * descriptors the inbox submits, a frame to send keys the radio before the
 * modem has it and unkeys once the modem says it is out, the channel access
 * waits on the modem's carrier, and a modem that never finishes does not
 * leave the radio keyed.
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstring>
#include <deque>
#include <vector>

#include "interfaces/delays.h"
#include "interfaces/framemodem.h"
#include "interfaces/platform.h"
#include "interfaces/radio.h"
#include "protocols/APRS/packet.h"
#include "rtx/OpMode_APRS.hpp"
#include "rtx/rtx.h"

void platform_ledOn(led_t led)
{
    (void)led;
}

void platform_ledOff(led_t led)
{
    (void)led;
}

/* The fake radio: what the mode asked of it, in order */
static std::vector<std::string> radioLog;
static bool keyed;

void radio_enableRx()
{
    radioLog.push_back("rx");
}

void radio_enableTx()
{
    radioLog.push_back("tx");
    keyed = true;
}

void radio_disableRtx()
{
    if (keyed)
        radioLog.push_back("unkey");
    keyed = false;
}

/* The fake modem */
struct FakeModem {
    bool running = false;
    bool startFails = false;
    bool busy = false;
    int sentResult = 0;
    std::deque<std::vector<uint8_t>> rx;
    std::vector<std::vector<uint8_t>> tx;
    bool keyedAtSend = false;
    int aborts = 0;
    struct frameFormat format = {};
};

static FakeModem fake;

static int fakeStart(void *priv, const struct frameFormat *format)
{
    (void)priv;
    if (fake.startFails)
        return -ENODEV;
    fake.running = true;
    fake.format = *format;
    return 0;
}

static void fakeStop(void *priv)
{
    (void)priv;
    fake.running = false;
}

static int fakeRead(void *priv, uint8_t *frame, size_t size,
                    struct frameInfo *info, uint32_t waitMs)
{
    (void)priv;
    (void)waitMs;
    if (!fake.running)
        return -ENODEV;
    if (fake.rx.empty())
        return 0;

    std::vector<uint8_t> f = fake.rx.front();
    fake.rx.pop_front();
    if (f.size() > size)
        return -EMSGSIZE;
    memcpy(frame, f.data(), f.size());
    if (info != nullptr) {
        info->receiver = FRAME_RX_RTX;
        info->level = 200;
    }
    return (int)f.size();
}

static bool fakeBusy(void *priv)
{
    (void)priv;
    return fake.busy;
}

static int fakeSend(void *priv, const uint8_t *frame, size_t len)
{
    (void)priv;
    fake.keyedAtSend = keyed;
    fake.tx.emplace_back(frame, frame + len);
    return 0;
}

static int fakeSent(void *priv)
{
    (void)priv;
    return fake.sentResult;
}

static void fakeAbort(void *priv)
{
    (void)priv;
    fake.aborts++;
}

static const struct frame_modem_ops fakeOps = {
    fakeStart, fakeStop, fakeRead, fakeBusy, fakeSend, fakeSent, fakeAbort,
};

const struct frameModem *frameModem_get(void)
{
    static const struct frameModem m = { &fakeOps, nullptr };
    return &m;
}

static std::vector<uint8_t> makeFrame(const char *info)
{
    uint8_t buf[APRS_PACLEN];
    ssize_t len = aprsFrame_build(buf, sizeof(buf), APRS_TOCALL, "N0CALL-7",
                                  APRS_DEFAULT_PATH, info, strlen(info));
    REQUIRE(len > 0);
    return std::vector<uint8_t>(buf, buf + len);
}

/* Run the mode until the channel access lets the frame go: a 100 ms slot
 * at a time, 5 s at most */
static void waitForTx(OpMode_APRS &mode, rtxStatus_t &st)
{
    for (int i = 0; (i < 6000) && (st.opStatus != TX); i++) {
        mode.update(&st, false);
        sleepFor(0, 1);
    }
}

static void reset()
{
    fake = FakeModem();
    radioLog.clear();
    keyed = false;
}

static rtxStatus_t freshStatus()
{
    rtxStatus_t st;
    memset(&st, 0, sizeof(st));
    st.opMode = OPMODE_APRS;
    st.opStatus = OFF;
    return st;
}

TEST_CASE("APRS on a frame modem: the mode starts the modem's receiver",
          "[aprs][framemodem]")
{
    reset();
    OpMode_APRS mode;
    rtxStatus_t st = freshStatus();

    mode.enable();
    mode.update(&st, true);

    REQUIRE(fake.running);
    CHECK(st.opStatus == RX);
    CHECK(fake.format.modulation == FRAME_AFSK1200);
    CHECK((fake.format.receivers & FRAME_RX_RTX) != 0);
    CHECK(fake.format.txDelayMs > 0);

    mode.disable();
    CHECK_FALSE(fake.running);
}

TEST_CASE("APRS on a frame modem: a frame received fills a descriptor",
          "[aprs][framemodem]")
{
    reset();
    OpMode_APRS mode;
    rtxStatus_t st = freshStatus();
    uint8_t buf[APRS_PACLEN];
    struct pktDesc desc = { PKT_STATUS_SUBMITTED, buf, sizeof(buf), 0 };

    mode.enable();
    mode.update(&st, true);
    REQUIRE(mode.addPacketRx(&desc) == 0);

    const std::vector<uint8_t> f = makeFrame(">heard");
    fake.rx.push_back(f);
    mode.update(&st, false);

    REQUIRE(desc.status == PKT_STATUS_DONE);
    REQUIRE(desc.res == (ssize_t)f.size());
    CHECK(memcmp(buf, f.data(), f.size()) == 0);
    mode.disable();
}

TEST_CASE("APRS on a frame modem: the radio is keyed before the modem gets "
          "the frame, and unkeyed once it is out",
          "[aprs][framemodem]")
{
    reset();
    OpMode_APRS mode;
    rtxStatus_t st = freshStatus();
    std::vector<uint8_t> f = makeFrame(":W1AW     :hello{1");
    struct pktDesc desc = { PKT_STATUS_SUBMITTED, f.data(), f.size(), 0 };

    mode.enable();
    mode.update(&st, true);
    REQUIRE(st.opStatus == RX);
    REQUIRE(mode.addPacketTx(&desc) == 0);

    // The channel access lets it go within its 5 s defer at most
    waitForTx(mode, st);
    REQUIRE(st.opStatus == TX);

    mode.update(&st, false); // KEYUP
    REQUIRE(fake.tx.size() == 1);
    CHECK(fake.tx[0] == f);
    CHECK(fake.keyedAtSend);
    CHECK(keyed);

    // Still sending: the radio stays keyed
    mode.update(&st, false);
    CHECK(keyed);
    CHECK(desc.status == PKT_STATUS_SUBMITTED);

    fake.sentResult = 1;
    mode.update(&st, false);
    CHECK_FALSE(keyed);
    CHECK(desc.status == PKT_STATUS_DONE);
    CHECK(desc.res == (ssize_t)f.size());
    CHECK(st.opStatus == RX);
    mode.disable();
}

TEST_CASE("APRS on a frame modem: a busy channel holds the transmission",
          "[aprs][framemodem]")
{
    reset();
    OpMode_APRS mode;
    rtxStatus_t st = freshStatus();
    std::vector<uint8_t> f = makeFrame(">beacon");
    struct pktDesc desc = { PKT_STATUS_SUBMITTED, f.data(), f.size(), 0 };

    mode.enable();
    mode.update(&st, true);
    fake.busy = true;
    REQUIRE(mode.rxSquelchOpen());
    REQUIRE(mode.addPacketTx(&desc) == 0);

    for (int i = 0; i < 20; i++)
        mode.update(&st, false);
    CHECK(st.opStatus == RX);
    CHECK(fake.tx.empty());
    mode.disable();
}

TEST_CASE("APRS on a frame modem: a transmission that never ends is aborted "
          "and unkeyed",
          "[aprs][framemodem]")
{
    reset();
    OpMode_APRS mode;
    rtxStatus_t st = freshStatus();
    std::vector<uint8_t> f = makeFrame(">x");
    struct pktDesc desc = { PKT_STATUS_SUBMITTED, f.data(), f.size(), 0 };

    mode.enable();
    mode.update(&st, true);
    REQUIRE(mode.addPacketTx(&desc) == 0);
    waitForTx(mode, st);
    REQUIRE(st.opStatus == TX);
    mode.update(&st, false);
    REQUIRE(keyed);

    // The frame's airtime is well under 3 s: the deadline passes
    for (int i = 0; (i < 1000) && (desc.status == PKT_STATUS_SUBMITTED); i++)
        mode.update(&st, false);

    CHECK(desc.status == PKT_STATUS_ERROR);
    CHECK(desc.res == -ETIMEDOUT);
    CHECK(fake.aborts == 1);
    CHECK_FALSE(keyed);
    mode.disable();
}

TEST_CASE("APRS on a frame modem: a hard TX lockout refuses the frame",
          "[aprs][framemodem]")
{
    reset();
    OpMode_APRS mode;
    rtxStatus_t st = freshStatus();
    st.txDisable = 1;
    std::vector<uint8_t> f = makeFrame(">x");
    struct pktDesc desc = { PKT_STATUS_SUBMITTED, f.data(), f.size(), 0 };

    mode.enable();
    mode.update(&st, true);
    REQUIRE(mode.addPacketTx(&desc) == 0);
    mode.update(&st, false);

    CHECK(desc.status == PKT_STATUS_ERROR);
    CHECK(desc.res == -EPERM);
    CHECK(fake.tx.empty());
    CHECK_FALSE(keyed);
    mode.disable();
}

TEST_CASE("APRS on a frame modem: without a modem nothing is keyed",
          "[aprs][framemodem]")
{
    reset();
    fake.startFails = true;
    OpMode_APRS mode;
    rtxStatus_t st = freshStatus();
    std::vector<uint8_t> f = makeFrame(">x");
    struct pktDesc desc = { PKT_STATUS_SUBMITTED, f.data(), f.size(), 0 };

    mode.enable();
    REQUIRE(mode.addPacketTx(&desc) == 0);
    mode.update(&st, true);

    CHECK(st.opStatus == OFF);
    CHECK(desc.status == PKT_STATUS_ERROR);
    CHECK(desc.res == -ENODEV);
    CHECK_FALSE(keyed);
    mode.disable();
}

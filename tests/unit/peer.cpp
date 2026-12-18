/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <atomic>
#include <map>
#include <memory>
#include <thread>
#include <vector>

extern "C" {
#include "core/cps.h"
}
#include "core/peer.h"
#include "core/settings.h"
#include "core/state.h"
#include "interfaces/delays.h"
#include "cps_records.h"
#include "RadioNode.hpp"
#include "UiNode.hpp"
#include "chardev_loopback.hpp"

using namespace peer;

static constexpr uint32_t LINE_RATE = 3840; // 38400 baud, 8N1
static constexpr long long STEP_MS = 5;     // Peer thread period
static constexpr long long UI_MS = 25;      // UI thread period

// What the radio's target hooks saw
static int configured;
static int lastKnob = -1;

static void onConfigure()
{
    configured++;
}

static void onValue(enum peerValue v, int32_t x)
{
    if (v == PEER_KNOB_VOL)
        lastKnob = x;
}

/**
 * A radio and two UIs, each UI on its own line. UI 1 is the front one.
 * Time is simulated: each step runs every peer thread once, and each UI
 * thread every UI_MS.
 */
struct Rig {
    Rig() : now(1000)
    {
        configured = 0;
        lastKnob = -1;

        rst = blankState();
        rst.channel.rx_frequency = 146520000;
        rst.channel.tx_frequency = 146520000;
        rst.vfo_channel = rst.channel;
        s1 = blankState();
        s2 = blankState();
        s2.channel.rx_frequency = 430000000;

        pthread_mutex_init(&rm, nullptr);
        pthread_mutex_init(&m1, nullptr);
        pthread_mutex_init(&m2, nullptr);

        rlinks[0] = { w1.end(0), LINE_RATE, PEER_LINK_FRONT, 0 };
        rlinks[1] = { w2.end(0), LINE_RATE, 0, 1 };
        ulink1 = { w1.end(1), LINE_RATE, 0, 0 };
        ulink2 = { w2.end(1), LINE_RATE, 0, 0 };

        memset(&rtarget, 0, sizeof(rtarget));
        rtarget.onConfigure = onConfigure;
        rtarget.onValue = onValue;

        bootRadio(0x1234);
        u1.reset(new UiNode(&ulink1, 1, nullptr, s1));
        u2.reset(new UiNode(&ulink2, 1, nullptr, s2));
    }

    ~Rig()
    {
        u1.reset();
        u2.reset();
        radio.reset();
    }

    static state_t blankState()
    {
        state_t s;
        memset(&s, 0, sizeof(s));
        s.channel = cps_getDefaultChannel();
        s.vfo_channel = s.channel;
        s.settings = default_settings;
        return s;
    }

    void bootRadio(const uint32_t epoch)
    {
        radio.reset();
        radio.reset(new RadioNode(rlinks, 2, &rtarget, rst, rm, epoch));
    }

    void step()
    {
        radio->task(now);
        u1->task(now);
        u2->task(now);

        if ((now % UI_MS) == 0) {
            pthread_mutex_lock(&m1);
            u1->sync();
            pthread_mutex_unlock(&m1);
            pthread_mutex_lock(&m2);
            u2->sync();
            pthread_mutex_unlock(&m2);
        }

        now += STEP_MS;
    }

    void run(const long long ms)
    {
        const long long end = now + ms;
        while (now < end)
            step();
    }

    LoopbackPair w1, w2;
    struct peerLink rlinks[2];
    struct peerLink ulink1, ulink2;
    struct peerTarget rtarget;
    state_t rst, s1, s2;
    pthread_mutex_t rm, m1, m2;
    std::unique_ptr<RadioNode> radio;
    std::unique_ptr<UiNode> u1, u2;
    long long now;
};

TEST_CASE("Peer UIs take the radio's state when they link", "[peer]")
{
    Rig r;

    REQUIRE(r.u1->synced() == false);
    r.run(500);

    REQUIRE(r.u1->synced());
    REQUIRE(r.u2->synced());
    REQUIRE(r.s1.channel.rx_frequency == 146520000);
    REQUIRE(r.s2.channel.rx_frequency == 146520000);
    REQUIRE(r.rst.channel.rx_frequency == 146520000);
}

TEST_CASE("Peer UI busy at boot takes the radio's state, never sends its own",
          "[peer]")
{
    Rig r;

    // The UI thread is held up (a head waits for its settings at boot) while
    // the whole state arrives: its own boot state must not go to the radio
    for (int i = 0; i < 200; i++) {
        r.radio->task(r.now);
        r.u1->task(r.now);
        r.u2->task(r.now);
        r.now += STEP_MS;
    }
    r.run(500);

    REQUIRE(r.u2->synced());
    REQUIRE(r.rst.channel.rx_frequency == 146520000);
    REQUIRE(r.s2.channel.rx_frequency == 146520000);
    REQUIRE(r.s1.channel.rx_frequency == 146520000);
}

#ifdef CONFIG_DUAL_RX
TEST_CASE("Peer second tuner crosses, and selecting it swaps both sides",
          "[peer]")
{
    Rig r;
    r.run(500);

    r.s1.alt.channel.rx_frequency = 446000000;
    r.run(300);
    REQUIRE(r.rst.alt.channel.rx_frequency == 446000000);
    REQUIRE(r.s2.alt.channel.rx_frequency == 446000000);

    // UI 1 selects the other tuner: the radio swaps the tuners, and every
    // UI gets them swapped
    state_t &u = r.s1;
    const channel_t a = u.channel;
    const channel_t b = u.alt.channel;
    pthread_mutex_lock(&r.m1);
    u.selected ^= 1u;
    pthread_mutex_unlock(&r.m1);
    r.run(500);

    REQUIRE(r.rst.selected == 1);
    REQUIRE(r.rst.channel.rx_frequency == b.rx_frequency);
    REQUIRE(r.rst.alt.channel.rx_frequency == a.rx_frequency);
    REQUIRE(r.s2.selected == 1);
    REQUIRE(r.s2.channel.rx_frequency == 446000000);
    REQUIRE(r.s1.channel.rx_frequency == b.rx_frequency);
    REQUIRE(r.s1.alt.channel.rx_frequency == a.rx_frequency);

    r.radio->setValue(PEER_RSSI_B, -90);
    r.run(300);
    REQUIRE(r.u1->value(PEER_RSSI_B) == -90);
}

/** Most a selection's proposal takes on the line, framed. */
static constexpr size_t SELECTION_BYTES = 12;

/** Select a UI's other tuner, as the tuner screen does. */
static void selectOther(UiNode &n, pthread_mutex_t &m)
{
    pthread_mutex_lock(&m);
    n.selectOtherTuner();
    pthread_mutex_unlock(&m);
}

/** Run one pass of a UI's sync, as its UI thread does. */
static void uiPass(UiNode &n, pthread_mutex_t &m)
{
    pthread_mutex_lock(&m);
    n.sync();
    pthread_mutex_unlock(&m);
}

/** Tell whether a UI holds the radio's tuners. */
static bool sameTuners(const state_t &a, const state_t &b)
{
    const auto same = [](const channel_t &x, const channel_t &y) {
        return (x.rx_frequency == y.rx_frequency)
            && (x.tx_frequency == y.tx_frequency) && (x.sqlLevel == y.sqlLevel)
            && (x.mode == y.mode) && (x.bandwidth == y.bandwidth);
    };
    return (a.selected == b.selected) && (a.tuner_mode == b.tuner_mode)
        && (a.alt.tuner_mode == b.alt.tuner_mode)
        && (a.channel_index == b.channel_index)
        && (a.alt.channel_index == b.alt.channel_index)
        && same(a.channel, b.channel) && same(a.vfo_channel, b.vfo_channel)
        && same(a.alt.channel, b.alt.channel)
        && same(a.alt.vfo_channel, b.alt.vfo_channel);
}

/** Give the UI's tuners different channels, through the radio. */
static void twoTuners(Rig &r)
{
    r.run(500);
    pthread_mutex_lock(&r.rm);
    r.rst.alt.channel.rx_frequency = 430000000;
    r.rst.alt.vfo_channel.rx_frequency = 430000000;
    r.rst.alt.channel.sqlLevel = 2;
    r.rst.alt.channel_index = 3;
    pthread_mutex_unlock(&r.rm);
    r.run(300);
}

TEST_CASE("Peer selection swaps the UI's tuners before the radio answers",
          "[peer]")
{
    Rig r;
    twoTuners(r);
    const freq_t a = r.s1.channel.rx_frequency;

    selectOther(*r.u1, r.m1);
    uiPass(*r.u1, r.m1);
    REQUIRE(r.s1.selected == 1);
    REQUIRE(r.s1.channel.rx_frequency == 430000000);
    REQUIRE(r.s1.alt.channel.rx_frequency == a);
    REQUIRE(r.rst.selected == 0);

    r.run(500);
    REQUIRE(r.rst.selected == 1);
    REQUIRE(r.rst.channel.rx_frequency == 430000000);
    REQUIRE(sameTuners(r.s1, r.rst));
    REQUIRE(sameTuners(r.s2, r.rst));
}

TEST_CASE("Peer selection survives what the radio changed meanwhile", "[peer]")
{
    Rig r;
    twoTuners(r);

    // The radio's knobs move both squelches just as the UI swaps: what it
    // sends about them arrives after the UI's swap
    pthread_mutex_lock(&r.rm);
    r.rst.channel.sqlLevel = 7;
    r.rst.alt.channel.sqlLevel = 7;
    pthread_mutex_unlock(&r.rm);
    selectOther(*r.u1, r.m1);
    uiPass(*r.u1, r.m1);
    r.run(1000);

    REQUIRE(r.rst.selected == 1);
    REQUIRE(r.rst.channel.sqlLevel == 7);
    REQUIRE(sameTuners(r.s1, r.rst));
    REQUIRE(sameTuners(r.s2, r.rst));
}

TEST_CASE("Peer selection never shows a tuner with the other's change",
          "[peer]")
{
    Rig r;
    twoTuners(r);

    // The radio changes the selected tuner's squelch as the UI swaps: on the
    // UI the change must go to that tuner, now the other one, never show on
    // the one selected
    pthread_mutex_lock(&r.rm);
    r.rst.channel.sqlLevel = 7;
    pthread_mutex_unlock(&r.rm);
    selectOther(*r.u1, r.m1);
    uiPass(*r.u1, r.m1);
    for (int i = 0; i < 200; i++) {
        r.step();
        REQUIRE(r.s1.channel.sqlLevel == 2);
    }

    REQUIRE(sameTuners(r.s1, r.rst));
    REQUIRE(r.s1.alt.channel.sqlLevel == 7);
}

TEST_CASE("Peer selection survives a change that leaves the tuners alike",
          "[peer]")
{
    Rig r;
    twoTuners(r);
    pthread_mutex_lock(&r.rm);
    r.rst.channel.sqlLevel = 2;
    r.rst.alt.channel.sqlLevel = 7;
    pthread_mutex_unlock(&r.rm);
    r.run(300);

    // The selected tuner's squelch becomes the other's just as the UI swaps:
    // what changed on the radio is no longer a change after its swap
    pthread_mutex_lock(&r.rm);
    r.rst.channel.sqlLevel = 7;
    pthread_mutex_unlock(&r.rm);
    selectOther(*r.u1, r.m1);
    uiPass(*r.u1, r.m1);
    r.run(1000);

    REQUIRE(r.rst.alt.channel.sqlLevel == 7);
    REQUIRE(sameTuners(r.s1, r.rst));
}

/** Run the links for a while, without the UIs' passes. */
static void linksOnly(Rig &r, const long long ms)
{
    for (const long long end = r.now + ms; r.now < end; r.now += STEP_MS) {
        r.radio->task(r.now);
        r.u1->task(r.now);
        r.u2->task(r.now);
    }
}

TEST_CASE("Peer selection refused leaves the UI as the radio is", "[peer]")
{
    Rig r;
    twoTuners(r);

    // UI 1 selects twice, quickly, and UI 2 once before hearing of either:
    // the radio ends where it began, UI 2 swapped its own tuners, and the
    // radio refuses UI 2's selection, made on a state gone by
    selectOther(*r.u1, r.m1);
    uiPass(*r.u1, r.m1);
    linksOnly(r, STEP_MS);
    selectOther(*r.u1, r.m1);
    uiPass(*r.u1, r.m1);
    linksOnly(r, STEP_MS);
    selectOther(*r.u2, r.m2);
    uiPass(*r.u2, r.m2);

    // Right after, not only once the radio's periodic resend heals it
    r.run(600);

    REQUIRE(sameTuners(r.s1, r.rst));
    REQUIRE(sameTuners(r.s2, r.rst));
}

TEST_CASE("Peer selection lets a change on its way finish", "[peer]")
{
    Rig r;
    twoTuners(r);

    // A frequency proposed and on the line when the other tuner is selected
    pthread_mutex_lock(&r.m1);
    r.s1.channel.rx_frequency = 145500000;
    pthread_mutex_unlock(&r.m1);
    uiPass(*r.u1, r.m1);
    r.step();
    selectOther(*r.u1, r.m1);
    uiPass(*r.u1, r.m1);
    r.run(1000);
    REQUIRE(r.rst.alt.channel.rx_frequency == 145500000);
    REQUIRE(sameTuners(r.s1, r.rst));

    // And the field is not left waiting for an answer: the radio's changes
    // to it, in the group it was proposed in, still reach the UI
    pthread_mutex_lock(&r.rm);
    r.rst.channel.rx_frequency = 146000000;
    pthread_mutex_unlock(&r.rm);
    r.run(500);
    REQUIRE(r.s1.channel.rx_frequency == 146000000);
}

TEST_CASE("Peer selection drops what arrived about the tuners before it",
          "[peer]")
{
    Rig r;
    twoTuners(r);

    // The radio's change reaches the UI, which swaps before taking it in
    pthread_mutex_lock(&r.rm);
    r.rst.channel.sqlLevel = 7;
    pthread_mutex_unlock(&r.rm);
    linksOnly(r, 4 * STEP_MS);
    selectOther(*r.u1, r.m1);
    uiPass(*r.u1, r.m1);
    REQUIRE(r.s1.selected == 1);
    REQUIRE(r.s1.channel.sqlLevel == 2);

    r.run(1000);
    REQUIRE(sameTuners(r.s1, r.rst));
    REQUIRE(r.s1.alt.channel.sqlLevel == 7);
}

TEST_CASE("Peer selection sends the radio the selection alone", "[peer]")
{
    Rig r;
    twoTuners(r);
    r.run(1000);

    // What UI 1 sends anyway over a while, then over as long with a swap:
    // the tuners it swapped must not go as changes of its own
    size_t from = r.w1.written(1);
    r.run(300);
    const size_t idle = r.w1.written(1) - from;

    from = r.w1.written(1);
    selectOther(*r.u1, r.m1);
    uiPass(*r.u1, r.m1);
    r.run(300);
    const size_t swap = r.w1.written(1) - from;

    INFO("idle " << idle << " bytes, with the swap " << swap);
    REQUIRE(r.rst.selected == 1);
    REQUIRE(swap <= idle + SELECTION_BYTES);
}

TEST_CASE("Peer selection made twice in a row ends where it began", "[peer]")
{
    Rig r;
    twoTuners(r);
    const state_t before = r.rst;

    for (int i = 0; i < 2; i++) {
        selectOther(*r.u1, r.m1);
        uiPass(*r.u1, r.m1);
        r.run(10);
    }
    r.run(1000);

    REQUIRE(sameTuners(r.rst, before));
    REQUIRE(sameTuners(r.s1, r.rst));
    REQUIRE(sameTuners(r.s2, r.rst));
}

TEST_CASE("Peer selections from two UIs at once agree in the end", "[peer]")
{
    Rig r;
    twoTuners(r);

    selectOther(*r.u1, r.m1);
    selectOther(*r.u2, r.m2);
    uiPass(*r.u1, r.m1);
    uiPass(*r.u2, r.m2);
    r.run(2000);

    REQUIRE(sameTuners(r.s1, r.rst));
    REQUIRE(sameTuners(r.s2, r.rst));
}

TEST_CASE("Peer selection waits for the UI's own tuner change to go out",
          "[peer]")
{
    Rig r;
    twoTuners(r);

    // A frequency typed and the other tuner selected in the same pass
    pthread_mutex_lock(&r.m1);
    r.s1.channel.rx_frequency = 145500000;
    r.u1->selectOtherTuner();
    r.u1->sync();
    pthread_mutex_unlock(&r.m1);
    r.run(1000);

    REQUIRE(r.rst.selected == 1);
    REQUIRE(r.rst.alt.channel.rx_frequency == 145500000);
    REQUIRE(r.rst.channel.rx_frequency == 430000000);
    REQUIRE(sameTuners(r.s1, r.rst));
}

TEST_CASE("Peer tuners swapped twice come back as they were", "[peer]")
{
    Rig r;
    r.run(500);

    pthread_mutex_lock(&r.m1);
    r.s1.alt.channel.rx_frequency = 430000000;
    pthread_mutex_unlock(&r.m1);
    r.run(300);
    const freq_t a = r.s1.channel.rx_frequency;

    // The radio changes the selected tuner's squelch just before each
    // selection: the selection must not depend on the UI's copy of it
    for (int i = 0; i < 2; i++) {
        pthread_mutex_lock(&r.rm);
        r.rst.channel.sqlLevel = static_cast<uint8_t>(3 + i);
        pthread_mutex_unlock(&r.rm);
        selectOther(*r.u1, r.m1);
        r.run(2000);
        REQUIRE(r.rst.selected == static_cast<uint8_t>((i + 1) & 1));
        REQUIRE(r.s1.channel.rx_frequency == r.rst.channel.rx_frequency);
        REQUIRE(r.s1.alt.channel.rx_frequency
                == r.rst.alt.channel.rx_frequency);
    }

    REQUIRE(r.rst.selected == 0);
    REQUIRE(r.rst.channel.rx_frequency == a);
    REQUIRE(r.rst.alt.channel.rx_frequency == 430000000);
    REQUIRE(r.s1.channel.rx_frequency == a);
    REQUIRE(r.s1.alt.channel.rx_frequency == 430000000);
}
#endif

TEST_CASE("Peer UI change reaches the radio and the other UI", "[peer]")
{
    Rig r;
    r.run(500);
    int before = configured;

    r.s1.channel.rx_frequency = 146550000;
    r.s1.channel.tx_frequency = 146550000;
    r.run(200);

    REQUIRE(r.rst.channel.rx_frequency == 146550000);
    REQUIRE(r.s2.channel.rx_frequency == 146550000);
    REQUIRE(r.s1.channel.rx_frequency == 146550000);
    REQUIRE(configured > before);
}

TEST_CASE("Peer change made on the radio reaches every UI", "[peer]")
{
    Rig r;
    r.run(500);

    pthread_mutex_lock(&r.rm);
    r.rst.channel.sqlLevel = 7;
    strcpy(r.rst.settings.callsign, "N0RYE");
    pthread_mutex_unlock(&r.rm);
    r.run(200);

    REQUIRE(r.s1.channel.sqlLevel == 7);
    REQUIRE(r.s2.channel.sqlLevel == 7);
    REQUIRE(strcmp(r.s1.settings.callsign, "N0RYE") == 0);
}

TEST_CASE("Peer fast dial on one UI keeps up and never jumps back", "[peer]")
{
    Rig r;
    r.run(500);

    // 40 detents a second for three seconds, 12.5 kHz each
    uint32_t f = 146520000;
    for (int i = 0; i < 120; i++) {
        f += 12500;
        r.s1.channel.rx_frequency = f;
        r.s1.channel.tx_frequency = f;
        r.run(25);
        // The UI shows what it set, whatever echo arrived meanwhile
        REQUIRE(r.s1.channel.rx_frequency == f);
    }

    r.run(100);
    REQUIRE(r.rst.channel.rx_frequency == f);
    REQUIRE(r.s2.channel.rx_frequency == f);
}

TEST_CASE("Peer edits of different fields on two UIs both apply", "[peer]")
{
    Rig r;
    r.run(500);

    uint32_t f = 146520000;
    for (int i = 0; i < 60; i++) {
        f += 12500;
        r.s1.channel.rx_frequency = f;
        if (i == 30)
            r.s2.channel.sqlLevel = 9;
        r.run(25);
    }
    r.run(200);

    REQUIRE(r.rst.channel.rx_frequency == f);
    REQUIRE(r.rst.channel.sqlLevel == 9);
    REQUIRE(r.s1.channel.sqlLevel == 9);
    REQUIRE(r.s2.channel.sqlLevel == 9);
    REQUIRE(r.s2.channel.rx_frequency == f);
}

TEST_CASE("Peer edits of one field on two UIs converge on the radio's",
          "[peer]")
{
    Rig r;
    r.run(500);

    r.s1.channel.rx_frequency = 147000000;
    r.s2.channel.rx_frequency = 145000000;
    r.run(500);

    REQUIRE(r.s1.channel.rx_frequency == r.rst.channel.rx_frequency);
    REQUIRE(r.s2.channel.rx_frequency == r.rst.channel.rx_frequency);
}

TEST_CASE("Peer UI takes the state of a rebooted radio", "[peer]")
{
    Rig r;
    r.run(500);
    r.s1.channel.sqlLevel = 4;
    r.run(200);
    REQUIRE(r.rst.channel.sqlLevel == 4);

    // The radio reboots with other values: its versions start again
    r.rst.channel.sqlLevel = 2;
    r.rst.channel.rx_frequency = 433000000;
    r.bootRadio(0x9999);
    r.run(3000);

    REQUIRE(r.u1->synced());
    REQUIRE(r.s1.channel.sqlLevel == 2);
    REQUIRE(r.s1.channel.rx_frequency == 433000000);
}

TEST_CASE("Peer values cross both ways", "[peer]")
{
    Rig r;
    r.run(500);

    r.radio->setValue(PEER_RSSI, -80);
    r.radio->setValue(PEER_VBAT, 13800);
    r.u1->setValue(PEER_KNOB_VOL, 100);
    r.run(300);

    REQUIRE(r.u1->value(PEER_RSSI) == -80);
    REQUIRE(r.u2->value(PEER_VBAT) == 13800);
    REQUIRE(r.radio->value(PEER_KNOB_VOL) == 100);
    REQUIRE(lastKnob == 100);

    datetime_t t = { 12, 30, 15, 2, 15, 12, 26 };
    datetime_t got;
    r.radio->setTime(t);
    r.run(300);
    REQUIRE(r.u1->time(got));
    REQUIRE(got.minute == 30);
    REQUIRE(got.year == 26);
}

TEST_CASE("Peer DMR, P25 and D-STAR settings cross", "[peer]")
{
    Rig r;
    r.run(500);

    r.s1.settings.dmr_talkgroup = 3100;
    r.s1.settings.dmr_timeslot = 0;
    r.s1.settings.dmr_private_call = 1;
    r.s1.settings.p25_nac = 0x1F7;
    r.s1.settings.call_hang = 6;
    strcpy(r.s1.settings.dstar_ur, "W4BS");
    strcpy(r.s1.settings.dstar_rpt1, "W4BS   B");
    r.run(300);

    for (const state_t *s : { &r.rst, &r.s2 }) {
        REQUIRE(s->settings.dmr_talkgroup == 3100);
        REQUIRE(s->settings.dmr_timeslot == 0);
        REQUIRE(s->settings.dmr_private_call == 1);
        REQUIRE(s->settings.p25_nac == 0x1F7);
        REQUIRE(s->settings.call_hang == 6);
        REQUIRE(strcmp(s->settings.dstar_ur, "W4BS") == 0);
        REQUIRE(strcmp(s->settings.dstar_rpt1, "W4BS   B") == 0);
    }
}

TEST_CASE("Peer call heard reaches the UIs", "[peer]")
{
    Rig r;
    r.run(500);

    struct callInfo got;
    REQUIRE_FALSE(r.u1->call(got));

    rtxStatus_t st;
    memset(&st, 0, sizeof(st));
    st.opMode = OPMODE_DMR;
    st.dmrLcValid = 1;
    st.dmrRxSrcId = 3112345;
    st.dmrRxDstId = 91;
    st.dmrRxGroupCall = 1;
    st.dmrRxColorCode = 3;

    struct callInfo call;
    callInfo_fromStatus(&st, 1, &call);
    r.radio->setCall(call);
    r.run(300);

    REQUIRE(r.u1->call(got));
    REQUIRE(got.mode == OPMODE_DMR);
    REQUIRE(got.receiver == 1);
    REQUIRE(got.active == 1);
    REQUIRE(got.srcId == 3112345);
    REQUIRE(r.u2->call(got));

    rtxStatus_t ui;
    memset(&ui, 0xFF, sizeof(ui));
    callInfo_toStatus(&got, &ui);
    REQUIRE(ui.dmrRxSrcId == 3112345);
    REQUIRE(ui.dmrRxDstId == 91);
    REQUIRE(ui.dmrRxGroupCall == 1);
    REQUIRE(ui.dmrRxColorCode == 3);
    REQUIRE(ui.dmrLcValid == 1);
    REQUIRE(ui.P25_SrcId == 0);
    REQUIRE(ui.M17_src[0] == '\0');

    /* The call ends: the UIs keep who it was, no longer active */
    st.dmrLcValid = 0;
    callInfo_fromStatus(&st, 1, &call);
    r.radio->setCall(call);
    r.run(300);
    REQUIRE(r.u1->call(got));
    REQUIRE(got.active == 0);
    REQUIRE(got.srcId == 3112345);
}

TEST_CASE("Peer call fields of each mode round-trip", "[peer]")
{
    rtxStatus_t st;
    rtxStatus_t back;
    struct callInfo call;

    memset(&st, 0, sizeof(st));
    st.opMode = OPMODE_P25;
    st.lsfOk = true;
    st.P25_SrcId = 1234567;
    st.P25_DstId = 65535;
    st.p25RxNac = 0x293;
    st.p25RxEmergency = 1;
    callInfo_fromStatus(&st, 0, &call);
    REQUIRE(call.mode == OPMODE_P25);
    REQUIRE(call.code == 0x293);
    memset(&back, 0, sizeof(back));
    callInfo_toStatus(&call, &back);
    REQUIRE(back.P25_SrcId == 1234567);
    REQUIRE(back.P25_DstId == 65535);
    REQUIRE(back.p25RxNac == 0x293);
    REQUIRE(back.p25RxEmergency == 1);

    memset(&st, 0, sizeof(st));
    st.opMode = OPMODE_M17;
    st.lsfOk = true;
    strcpy(st.M17_src, "N0RYE");
    strcpy(st.M17_dst, "ALL");
    callInfo_fromStatus(&st, 0, &call);
    REQUIRE(call.mode == OPMODE_M17);
    memset(&back, 0, sizeof(back));
    callInfo_toStatus(&call, &back);
    REQUIRE(strcmp(back.M17_src, "N0RYE") == 0);
    REQUIRE(strcmp(back.M17_dst, "ALL") == 0);

    /* Nothing heard yet is no call */
    memset(&st, 0, sizeof(st));
    st.opMode = OPMODE_DMR;
    callInfo_fromStatus(&st, 0, &call);
    REQUIRE(call.mode == OPMODE_NONE);
}

TEST_CASE("Peer UI learns the modes the radio runs", "[peer]")
{
    Rig r;
    REQUIRE(r.u1->radioModes() == 0);
    r.run(500);
    REQUIRE((r.u1->radioModes() & (1u << OPMODE_FM)) != 0);
}

TEST_CASE("Peer key events go to the front UI only", "[peer]")
{
    Rig r;
    r.run(500);

    r.radio->setKeys(0, 0x4000);
    r.run(100);
    REQUIRE(r.u1->keys() == 0x4000);
    REQUIRE(r.u2->keys() == 0);

    r.radio->setKeys(0, 0);
    r.run(100);
    REQUIRE(r.u1->keys() == 0);
}

TEST_CASE("Peer link loss drops the mirror and relinks", "[peer]")
{
    Rig r;
    r.run(500);
    r.radio->setValue(PEER_RSSI, -70);
    r.run(200);
    REQUIRE(r.u1->value(PEER_RSSI) == -70);

    r.w1.hold(0, true);
    r.w1.hold(1, true);
    r.run(2500);
    REQUIRE(r.u1->synced() == false);
    REQUIRE(r.u1->value(PEER_RSSI) == 0);

    r.w1.inFlight(0).clear();
    r.w1.inFlight(1).clear();
    r.w1.hold(0, false);
    r.w1.hold(1, false);
    r.run(1000);
    REQUIRE(r.u1->synced());
    REQUIRE(r.u1->value(PEER_RSSI) == -70);
}

TEST_CASE("Peer UI silent long enough to be dropped links again", "[peer]")
{
    Rig r;
    r.run(500);

    // UI 1 stops, as a halted or resetting processor would: the radio drops
    // the link, then the UI talks again and both sides end up linked
    r.w1.hold(1, true);
    for (int i = 0; i < 600; i++) {
        r.radio->task(r.now);
        r.u2->task(r.now);
        r.now += STEP_MS;
    }
    r.w1.hold(1, false);
    r.run(3000);

    REQUIRE(r.u1->linkUp());
    REQUIRE(r.u1->synced());
    pthread_mutex_lock(&r.rm);
    r.rst.channel.sqlLevel = 8;
    pthread_mutex_unlock(&r.rm);
    r.run(300);
    REQUIRE(r.s1.channel.sqlLevel == 8);
}

TEST_CASE("Peer UI edit made across a dropped link still applies", "[peer]")
{
    Rig r;
    r.run(500);

    // UI 1 is halted, its clock with it, long enough for the radio to drop
    // it. Its clock says no time passed, so it pings no sooner than it
    // would have, and the user's change goes out first, on a link the radio
    // dropped
    const long long halted = 3000;
    r.now += halted;
    r.s1.channel.rx_frequency = 145000000;
    for (long long t = 0; t < 3000; t += STEP_MS) {
        r.radio->task(r.now);
        r.u1->task(r.now - halted);
        r.u2->task(r.now);
        if ((r.now % UI_MS) == 0) {
            pthread_mutex_lock(&r.m1);
            r.u1->sync();
            pthread_mutex_unlock(&r.m1);
        }

        r.now += STEP_MS;
    }

    REQUIRE(r.u1->synced());
    REQUIRE(r.s1.channel.rx_frequency == 145000000);
    REQUIRE(r.rst.channel.rx_frequency == 145000000);
}

TEST_CASE("Peer UI edit is kept when a resync arrives before it is proposed",
          "[peer]")
{
    Rig r;
    r.run(500);

    // The UI changes the frequency, then the radio's periodic resync of the
    // channel arrives before the UI thread runs again
    r.s1.channel.rx_frequency = 145000000;
    for (int i = 0; i < 1200; i++) {
        r.radio->task(r.now);
        r.u1->task(r.now);
        r.u2->task(r.now);
        r.now += STEP_MS;
    }
    r.run(300);

    REQUIRE(r.s1.channel.rx_frequency == 145000000);
    REQUIRE(r.rst.channel.rx_frequency == 145000000);
    REQUIRE(r.s2.channel.rx_frequency == 145000000);
}

TEST_CASE("Peer lost delta heals", "[peer]")
{
    Rig r;
    r.run(500);

    // Every frame the radio sends UI 2 from now is corrupted, for a while
    size_t from = r.w2.written(0);
    r.w2.corrupt(0, [from](uint8_t b, size_t pos) {
        return (pos >= from) ? static_cast<uint8_t>(b ^ 0x5A) : b;
    });
    pthread_mutex_lock(&r.rm);
    r.rst.channel.sqlLevel = 6;
    pthread_mutex_unlock(&r.rm);
    r.run(200);
    REQUIRE(r.s1.channel.sqlLevel == 6);
    REQUIRE(r.s2.channel.sqlLevel != 6);

    r.w2.corrupt(0, nullptr);
    r.run(6000);
    REQUIRE(r.s2.channel.sqlLevel == 6);
}

TEST_CASE("Peer power off waits for the UIs", "[peer]")
{
    Rig r;
    r.run(500);

    r.radio->powerOff(r.now);
    r.run(100);
    REQUIRE(r.u1->powerOffAsked());
    REQUIRE(r.u2->powerOffAsked());
    REQUIRE(r.radio->powerOffDone(r.now) == false);

    r.u1->shutdown();
    r.u2->shutdown();
    r.run(100);
    REQUIRE(r.radio->powerOffDone(r.now));
}

TEST_CASE("Peer target frames cross", "[peer]")
{
    Rig r;
    r.run(500);

    const uint8_t msg[] = { 1, 2, 3 };
    REQUIRE(r.u1->sendTarget(PEER_PORT_TARGET, msg, sizeof(msg)) == 0);
    REQUIRE(r.u1->sendTarget(PEER_PORT_STATE, msg, sizeof(msg)) == -EINVAL);
}

// The radio's storage of the storage tests: records by kind and index, and
// one settings area per UI
static std::map<uint32_t, std::vector<uint8_t>> records;
static std::vector<uint8_t> areas[2];
static uint16_t generation = 7;

static int storeRead(uint8_t kind, uint32_t index, uint8_t *data, size_t *len)
{
    auto it = records.find((kind << 16) | index);
    if (it == records.end())
        return -ENOENT;
    if (it->second.size() > *len)
        return -EINVAL;

    memcpy(data, it->second.data(), it->second.size());
    *len = it->second.size();
    return 0;
}

static int storeWrite(uint8_t kind, uint32_t index, const uint8_t *data,
                      size_t len)
{
    records[(kind << 16) | index] = std::vector<uint8_t>(data, data + len);
    generation++;
    return 0;
}

static int areaRead(uint8_t area, uint32_t offset, uint8_t *data, size_t len)
{
    if (areas[area].empty())
        return -ENOENT;
    if ((offset + len) > areas[area].size())
        return -EINVAL;

    memcpy(data, &areas[area][offset], len);
    return 0;
}

static int areaWrite(uint8_t area, uint32_t offset, const uint8_t *data,
                     size_t len)
{
    if (areas[area].empty())
        areas[area].assign(PEER_STORE_DATA_MAX, 0xFF);
    if ((offset + len) > areas[area].size())
        return -EINVAL;

    memcpy(&areas[area][offset], data, len);
    return 0;
}

static uint8_t storeState()
{
    return 0;
}

static uint16_t storeGeneration()
{
    return generation;
}

static const struct peerStoreOps storeOps = {
    storeRead, storeWrite, areaRead, areaWrite, storeState, storeGeneration,
};

TEST_CASE("Peer storage requests reach the radio's store", "[peer]")
{
    Rig r;
    records.clear();
    areas[0].clear();
    areas[1].clear();
    r.rtarget.store = &storeOps;

    // Real time: the radio and the UI each on a thread of their own
    std::atomic<bool> running(true);
    std::thread radio([&]() {
        while (running) {
            r.radio->task(getTick());
            sleepFor(0, 1);
        }
    });
    std::thread ui([&]() {
        while (running) {
            r.u1->task(getTick());
            sleepFor(0, 1);
        }
    });

    long long until = getTick() + 2000;
    while (!r.u1->linkUp() && (getTick() < until))
        sleepFor(0, 5);
    REQUIRE(r.u1->linkUp());

    // A channel written, then read back through its record
    channel_t ch = cps_getDefaultChannel();
    ch.rx_frequency = 145500000;
    strcpy(ch.name, "Calling");
    uint8_t rec[CPS_RECORD_CHANNEL_LEN];
    cpsRecord_packChannel(&ch, rec);
    size_t len = sizeof(rec);
    REQUIRE(r.u1->store(true, PEER_KIND_CHANNEL, 3, rec, &len, 1000) == 0);

    uint8_t back[CPS_RECORD_CHANNEL_LEN];
    len = sizeof(back);
    REQUIRE(r.u1->store(false, PEER_KIND_CHANNEL, 3, back, &len, 1000) == 0);
    REQUIRE(len == CPS_RECORD_CHANNEL_LEN);
    channel_t got;
    cpsRecord_unpackChannel(back, &got);
    REQUIRE(got.rx_frequency == 145500000);
    REQUIRE(strcmp(got.name, "Calling") == 0);

    len = sizeof(back);
    REQUIRE(r.u1->store(false, PEER_KIND_CHANNEL, 4, back, &len, 1000)
            == -ENOENT);

    // The settings area of this UI, and not the other's
    uint8_t blk[16];
    memset(blk, 0x42, sizeof(blk));
    len = sizeof(blk);
    REQUIRE(r.u1->store(true, PEER_KIND_NVM, 0x100, blk, &len, 1000) == 0);
    REQUIRE(areas[0].size() == PEER_STORE_DATA_MAX);
    REQUIRE(areas[0][0x100] == 0x42);
    REQUIRE(areas[1].empty());

    // The generation reaches the UI
    until = getTick() + 3000;
    uint16_t gen = 0;
    while ((r.u1->storeState(&gen) != 0 || gen != generation)
           && (getTick() < until))
        sleepFor(0, 10);
    REQUIRE(gen == generation);

    running = false;
    radio.join();
    ui.join();
}

TEST_CASE("Peer storage request without a radio times out", "[peer]")
{
    LoopbackPair w;
    struct peerLink link = { w.end(1), LINE_RATE, 0, 0 };
    state_t st = Rig::blankState();
    UiNode ui(&link, 1, nullptr, st);

    uint8_t buf[16];
    size_t len = sizeof(buf);
    long long start = getTick();
    REQUIRE(ui.store(false, PEER_KIND_NVM, 0, buf, &len, 200) == -ETIMEDOUT);
    REQUIRE((getTick() - start) >= 200);
}

TEST_CASE("Codeplug records round-trip a channel and a contact", "[peer]")
{
    channel_t ch = cps_getDefaultChannel();
    ch.mode = 3;
    ch.bandwidth = 2;
    ch.m17_can = 9;
    ch.power = 50000;
    ch.rx_frequency = 433475000;
    ch.tx_frequency = 438475000;
    ch.ch_location.ch_lon_int = -89;
    ch.m17.mode = 1;
    ch.m17.encr = 2;
    ch.m17.contact_index = 513;
    strcpy(ch.name, "Memphis M17");
    strcpy(ch.m17_dest, "ALL");
    ch.sqlLevel = 4;

    uint8_t rec[CPS_RECORD_CHANNEL_LEN];
    cpsRecord_packChannel(&ch, rec);
    REQUIRE(rec[6] == (433475000 & 0xFF)); // little-endian on every CPU

    channel_t back;
    memset(&back, 0, sizeof(back));
    cpsRecord_unpackChannel(rec, &back);
    REQUIRE(memcmp(&ch, &back, sizeof(ch)) == 0);

    contact_t c;
    memset(&c, 0, sizeof(c));
    strcpy(c.name, "N0RYE");
    c.mode = 3;
    c.info.m17.address[0] = 0x12;
    uint8_t crec[CPS_RECORD_CONTACT_LEN];
    cpsRecord_packContact(&c, crec);
    contact_t cback;
    memset(&cback, 0, sizeof(cback));
    cpsRecord_unpackContact(crec, &cback);
    REQUIRE(memcmp(&c, &cback, sizeof(c)) == 0);
}

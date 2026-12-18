/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * A DMR call's voice through the ID-5100's DSP: the OP_PHY_RX messages the
 * DSP's physical layer (id5100-dsp lib/dsp, tools/phyvec/msgdump.c) sends
 * for the callvectors kit's dmr_call.iq, a direct-mode (MS-sourced) group
 * call, go through the MAIN's receive queue (dsp_phy.c), the baseband on the
 * symbol modem (dmr_symbols.cpp) and the receiver OpMode_DMR runs
 * (Receiver.c), into a stand-in for the vocoder: every AMBE+2 frame of the
 * call must come out, bit for bit as sent.
 *
 * The DSP sends no message for a slot with nothing in it, the other
 * timeslot of a direct-mode call: the queue must put that slot's symbols
 * back for the voice bursts without a sync to be found.
 *
 * Assets: id5100_dmr_call.phr and id5100_dmr_call_bs.phr (each message a
 * byte of its length, then the payload; the second the same call from a
 * repeater, dmr_call_bs.iq, on TS1 with idle bursts on TS2), the _inv
 * ones through an inverted discriminator (PHY_INVERT=1 phy_msgdump), and
 * dmr_call.ambe72 (the call's 504 frames, 9 bytes each).
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "interfaces/dmr.h"
#include "interfaces/symbolmodem.h"
#include "platform/targets/ID5100_main/dsp_phy.h"
#include "interfaces/delays.h"
#include "protocols/DMR/Receiver.h"

static std::vector<uint8_t> readAsset(const char *name)
{
    std::vector<uint8_t> v;
    FILE *f = std::fopen((std::string(ASSET_DIR) + "/" + name).c_str(), "rb");
    REQUIRE(f != nullptr);
    int c;
    while ((c = std::fgetc(f)) != EOF)
        v.push_back(static_cast<uint8_t>(c));
    std::fclose(f);
    return v;
}

/* The DSP's messages, fed into the queue as the link's interrupt would */
static std::vector<std::vector<uint8_t>> messages;
static size_t next;
static struct dspPhyRx queue;
static bool running;

static int srcStart(void *priv, struct symbolFormat *format)
{
    (void)priv;
    const uint8_t mode = dspPhy_modeOf(format);
    REQUIRE(mode == MODE_DMR);
    dspPhy_sourceFormat(format);
    dspPhy_rxReset(&queue, mode, 0);
    running = true;
    return 0;
}

static void srcStop(void *priv)
{
    (void)priv;
    running = false;
}

static int srcRead(void *priv, struct softSymbol *out, size_t max,
                   uint32_t waitMs)
{
    (void)priv;
    (void)waitMs;
    while (
        (next < messages.size())
        && dspPhy_rxPush(&queue, messages[next].data(), messages[next].size()))
        next++;
    return static_cast<int>(dspPhy_rxTake(&queue, out, max));
}

static const struct symbol_source_ops SRC = { srcStart, srcStop, srcRead };

extern "C" const struct symbolModem *symbolModem_get(void)
{
    static const struct symbolModem modem = { &SRC, nullptr, nullptr, nullptr };
    return &modem;
}

/* OpMode_DMR's receive path, the vocoder a list of frames */
static struct dmrReceiver receiver;
static std::vector<uint8_t> frames;
static size_t calls, ends;

static enum dmrRxAction onBurst(const struct dmrBurst *burst)
{
    // The time as OpMode_DMR takes it, which the baseband's expiry reads
    enum dmrRxAction a = dmrRx_takeBurst(&receiver, burst, getTick());
    if (a == DMR_RX_FOLLOW)
        calls++;
    return a;
}

static void onVoice(const uint8_t *payload)
{
    // A burst's three AMBE+2 frames, as OpMode_DMR's playVoice() hands them
    frames.insert(frames.end(), payload, payload + 27);
}

static void onEnded(const enum dmrCallEnd reason)
{
    dmrRx_endCall(&receiver, reason);
    ends++;
}

static bool onExpired(const long long t)
{
    return dmrRx_expired(&receiver, t);
}

static const struct dmr_rx_ops RX_OPS = { onBurst, onVoice, onEnded,
                                          onExpired };

/**
 * The call's messages from the first'th on through the receive path.
 */
static void run(const std::vector<uint8_t> &phr, size_t first,
                const enum dmrAccess access = DMR_ACCESS_DIRECT,
                const uint8_t timeslot = 2)
{
    messages.clear();
    size_t k = 0;
    for (size_t i = 0; i < phr.size(); k++) {
        const size_t n = phr[i];
        REQUIRE(i + 1 + n <= phr.size());
        if (k >= first)
            messages.emplace_back(phr.data() + i + 1, phr.data() + i + 1 + n);
        i += 1 + n;
    }
    // A late entry starts a lock: its first message breaks the stream
    if (first > 0)
        messages[0][PHR_FLAGS] |= PHF_BREAK;
    next = 0;
    frames.clear();
    calls = ends = 0;
    std::memset(&queue, 0, sizeof(queue)); // its counters too

    struct dmrRxFilter filter = {};
    filter.talkgroup = 9;
    filter.ownId = 3100001;
    dmrRx_reset(&receiver, &filter);

    struct dmrConfig cfg = {};
    cfg.access = access;
    cfg.colorCode = 1;
    cfg.timeslot = timeslot;
    cfg.ownId = 3100001;
    dmr_init(&cfg, &RX_OPS);
    REQUIRE(running);

    // Until the messages are in and read, and a little after
    for (size_t idle = 0; idle < 20;) {
        const size_t before = next;
        dmr_task();
        if ((next == before) && (next == messages.size()))
            idle++;
    }
    dmr_terminate();
}

TEST_CASE("A direct-mode DMR call through the DSP gives every voice frame",
          "[id5100][dsp][dmr][voice]")
{
    const std::vector<uint8_t> phr = readAsset("id5100_dmr_call.phr");
    const std::vector<uint8_t> sent = readAsset("dmr_call.ambe72");
    REQUIRE(sent.size() == 504 * 9);

    run(phr, 0);
    REQUIRE(messages.size() > 150);

    // Each slot of the other timeslot the DSP left out was put back
    REQUIRE(queue.slotsFilled > 150);
    REQUIRE(queue.gaps == 0);
    REQUIRE(calls == 1);
    REQUIRE(receiver.call.call.srcId == 1234567);
    REQUIRE(receiver.call.call.dstId == 9);
    REQUIRE(frames.size() == sent.size());
    REQUIRE(std::memcmp(frames.data(), sent.data(), sent.size()) == 0);
}

TEST_CASE("A DMR call joined late through the DSP plays from its embedded "
          "link control",
          "[id5100][dsp][dmr][voice]")
{
    const std::vector<uint8_t> phr = readAsset("id5100_dmr_call.phr");
    const std::vector<uint8_t> sent = readAsset("dmr_call.ambe72");

    // The headers and the first superframe missed, as after a mode change
    run(phr, 10);
    REQUIRE(calls == 1);
    REQUIRE(receiver.call.call.srcId == 1234567);
    // From the first superframe whose link control came in whole: at most
    // two superframes (36 frames) lost
    REQUIRE(frames.size() >= sent.size() - 2 * 18 * 9 - 10 * 27);
    REQUIRE(std::memcmp(frames.data(),
                        sent.data() + sent.size() - frames.size(),
                        frames.size())
            == 0);
}

TEST_CASE("A repeater's DMR call through the DSP gives every voice frame",
          "[id5100][dsp][dmr][voice]")
{
    const std::vector<uint8_t> phr = readAsset("id5100_dmr_call_bs.phr");
    const std::vector<uint8_t> sent = readAsset("dmr_call.ambe72");

    // A repeater channel (a split), the call's timeslot: both slots carry
    // bursts, none is put back
    run(phr, 0, DMR_ACCESS_REPEATER, 1);
    REQUIRE(queue.slotsFilled == 0);
    REQUIRE(queue.gaps == 0);
    REQUIRE(calls == 1);
    REQUIRE(receiver.call.call.srcId == 1234567);
    REQUIRE(receiver.call.call.dstId == 9);
    REQUIRE(frames.size() == sent.size());
    REQUIRE(std::memcmp(frames.data(), sent.data(), sent.size()) == 0);

    // The other timeslot is someone else's: nothing of the call
    run(phr, 0, DMR_ACCESS_REPEATER, 2);
    REQUIRE(calls == 0);
    REQUIRE(frames.empty());
}

TEST_CASE("A simplex channel does not take a repeater's DMR call",
          "[id5100][dsp][dmr][voice]")
{
    // Direct mode looks for the mobile stations' syncwords only (DMR's
    // Demodulator): a repeater's downlink heard on a simplex channel is
    // not a call, as the bench found with dmr_call_bs.iq on 446.000
    const std::vector<uint8_t> phr = readAsset("id5100_dmr_call_bs.phr");
    run(phr, 0, DMR_ACCESS_DIRECT, 1);
    REQUIRE(calls == 0);
    REQUIRE(frames.empty());
}

TEST_CASE("A DMR call through an inverted discriminator gives every frame "
          "from the first call",
          "[id5100][dsp][dmr][voice]")
{
    // The DSP starts on the polarity of POL_* (normal) after it starts; a
    // band whose discriminator is the other way round is found from the
    // first burst's slot type: the call's voice headers, not a superframe
    // later (which lost 33 frames of the first call after every boot)
    const std::vector<uint8_t> sent = readAsset("dmr_call.ambe72");

    run(readAsset("id5100_dmr_call_inv.phr"), 0);
    REQUIRE(calls == 1);
    REQUIRE(frames.size() == sent.size());
    REQUIRE(std::memcmp(frames.data(), sent.data(), sent.size()) == 0);

    run(readAsset("id5100_dmr_call_bs_inv.phr"), 0, DMR_ACCESS_REPEATER, 1);
    REQUIRE(calls == 1);
    REQUIRE(frames.size() == sent.size());
    REQUIRE(std::memcmp(frames.data(), sent.data(), sent.size()) == 0);
}

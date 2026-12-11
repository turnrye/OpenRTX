/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <tetra/tetra.h>
#include <tetra/tetra_sds.h>
#include <tetra/tetra_speech.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "dmo_scenario.h"
#include "protocols/TETRA/DirectStation.hpp"

using TETRA::DirectStation;
using State = TETRA::DirectStation::State;
using Delivery = TETRA::DirectStation::Delivery;

static constexpr uint16_t MCC = 901;
static constexpr uint16_t MNC = 9999;
static constexpr uint32_t MNI = (static_cast<uint32_t>(MCC) << 14) | MNC;
static constexpr uint32_t ALICE = 1001;
static constexpr uint32_t BOB = 2002;
static constexpr uint32_t CAROL = 3003;
static constexpr uint32_t DAVE = 4004;
static constexpr uint32_t GROUP = 5000;
static constexpr uint32_t OTHER_GROUP = 6000;
static constexpr uint16_t STATUS = 32770;
static constexpr uint16_t REPEATER = 77;
static constexpr uint32_t SLOT = 510;  // samples of a slot: one for a bit
static constexpr uint32_t CHUNK = 170; // samples the stations get at a time
static constexpr size_t FRAME = 4;     // slots
static constexpr int8_t SOFT = 64;
static constexpr uint8_t MSG_SETUP_PRES = 9; // message types
static constexpr uint8_t MSG_CONNECT = 10;
static constexpr uint8_t MSG_TX_REQUEST = 16;
static constexpr uint8_t MSG_TX_ACCEPT = 17;
static constexpr uint8_t MSG_PREEMPT = 18;
static constexpr uint8_t MSG_PRE_ACCEPT = 19;
static constexpr uint8_t MSG_SDS_ACK = 24;
static const char TEXT[] = "Hello from OpenRTX, in more than one fragment.";

struct air;

// A message of the channel as a station heard it
struct message {
    uint8_t type;
    uint32_t src;
    uint32_t dst;
    uint8_t frame;
    uint8_t slot;
    uint8_t countdown;
};

// A burst a station sent
struct sending {
    uint32_t at; // sample of the air its slot starts at
    uint8_t frame;
    uint8_t slot;
};

// A station with its receiver, somewhere on the air
struct radio {
    DirectStation station;
    std::unique_ptr<struct tetra_dmo_rx> rx;
    struct air *air;
    uint32_t issi;
    uint32_t group;
    uint32_t offset;          // its sample count when the air starts
    std::vector<int8_t> sent; // what it sent, by sample of the air
    std::vector<struct sending> bursts;
    size_t dropped = 0;       // bursts still lost on their way to the air
    bool deaf = false;        // hears nothing
    size_t spoken = 0;        // speech frames it gave
    std::vector<struct tetra_call> calls;
    std::vector<struct message> messages;
    std::vector<std::string> texts;
    std::vector<uint16_t> statuses;
    std::vector<std::vector<uint8_t>> speech; // frames with good parity
    struct tetra_speech_ws speechWs;
};

// The channel: what every station sent, by sample
struct air {
    std::vector<struct radio *> radios;
    std::vector<int8_t> foreign; // sent by stations the test scripts
    uint32_t now = 0;
};

static std::vector<uint8_t> speechFrame(const uint32_t issi, const size_t n)
{
    std::vector<uint8_t> frame(DirectStation::SPEECH_BITS);
    uint32_t r = (issi * 7919u) + static_cast<uint32_t>(n) + 1;
    for (auto &bit : frame) {
        r ^= r << 13;
        r ^= r >> 17;
        r ^= r << 5;
        bit = r & 1;
    }

    return frame;
}

static void place(std::vector<int8_t> &line, const uint32_t at,
                  const uint8_t *bits, const size_t count)
{
    if (line.size() < (at + count))
        line.resize(at + count, 0);
    for (size_t i = 0; i < count; i++)
        line[at + i] = bits[i] ? SOFT : -SOFT;
}

static void onBurst(void *user, const uint8_t *bits,
                    const struct tetra_time &slot, uint32_t start)
{
    struct radio *r = static_cast<struct radio *>(user);
    const uint32_t at = start - r->offset;

    r->bursts.push_back({ at, slot.fn, slot.tn });
    if (r->dropped > 0) {
        r->dropped--;
        return;
    }

    place(r->sent, at + DirectStation::GUARD_BITS, bits,
          DirectStation::BURST_BITS);
}

static bool onSpeech(void *user, uint8_t *frames, size_t count)
{
    struct radio *r = static_cast<struct radio *>(user);

    for (size_t i = 0; i < count; i++) {
        const std::vector<uint8_t> bits = speechFrame(r->issi, r->spoken++);
        std::copy(bits.begin(), bits.end(),
                  &frames[i * DirectStation::SPEECH_BITS]);
    }

    return true;
}

static void onEvent(void *user, const struct tetra_event *ev)
{
    struct radio *r = static_cast<struct radio *>(user);

    switch (ev->type) {
        case TETRA_EV_CALL:
            r->calls.push_back(ev->u.call);
            break;

        case TETRA_EV_PDU:
            if (ev->u.pdu.proto == TETRA_PROTO_MGMT)
                r->messages.push_back({ ev->u.pdu.type, ev->u.pdu.src,
                                        ev->u.pdu.addr, ev->time.fn,
                                        ev->time.tn, ev->u.pdu.countdown });
            break;

        case TETRA_EV_SDS: {
            struct tetra_sds_text text;
            char utf8[256];

            if (ev->u.sds.complete == false)
                break;
            if (ev->u.sds.type == TETRA_SDS_STATUS)
                r->statuses.push_back(ev->u.sds.status);
            else if ((tetra_sds_parse_text(&ev->u.sds, &text) == 0)
                     && (tetra_sds_text_utf8(&text, utf8, sizeof(utf8)) >= 0))
                r->texts.push_back(utf8);
            break;
        }

        case TETRA_EV_TRAFFIC: {
            struct tetra_speech out;

            tetra_speech_decode(&r->speechWs, &ev->u.traffic, &out);
            for (size_t i = 0; i < 2; i++) {
                if (out.bfi[i] == false)
                    r->speech.emplace_back(
                        out.bits[i], out.bits[i] + DirectStation::SPEECH_BITS);
            }
            break;
        }

        default:
            break;
    }

    r->station.event(*ev);
}

static std::unique_ptr<struct radio> join(struct air &a, const uint32_t issi,
                                          const uint32_t group,
                                          const uint32_t offset)
{
    auto r = std::make_unique<struct radio>();
    r->air = &a;
    r->issi = issi;
    r->group = group;
    r->offset = offset;
    r->speechWs = {};

    struct tetra_rx_config cfg = {};
    cfg.cb = onEvent;
    cfg.user = r.get();
    cfg.issi = issi;
    cfg.mni = MNI;
    cfg.groups = &r->group;
    cfg.ngroups = 1;
    r->rx = std::make_unique<struct tetra_dmo_rx>();
    tetra_dmo_init(r->rx.get(), &cfg);

    r->station.init(onBurst, onSpeech, r.get(), MCC, MNC, issi, SLOT);
    r->station.setCall(group, true, DirectStation::PRIORITY_NORMAL);
    a.radios.push_back(r.get());

    return r;
}

// Let the air go on: every station hears the others, then decides
static void run(struct air &a, const size_t slots)
{
    for (size_t chunk = 0; chunk < ((slots * SLOT) / CHUNK); chunk++) {
        for (struct radio *r : a.radios) {
            int8_t soft[CHUNK];
            for (uint32_t i = 0; i < CHUNK; i++) {
                int sum = 0;
                const uint32_t at = a.now + i;
                for (const struct radio *other : a.radios) {
                    if ((other != r) && (at < other->sent.size()))
                        sum += other->sent[at];
                }
                if (at < a.foreign.size())
                    sum += a.foreign[at];
                soft[i] =
                    static_cast<int8_t>(std::max(-127, std::min(127, sum)));
            }

            if (r->deaf == false)
                tetra_dmo_push_soft(r->rx.get(), soft, CHUNK);
        }

        a.now += CHUNK;
        for (struct radio *r : a.radios) {
            struct tetra_time time;
            int32_t bits;
            const uint32_t mine = a.now + r->offset;

            if (tetra_dmo_slot_time(r->rx.get(), &time, &bits))
                r->station.sync(time, mine - static_cast<uint32_t>(bits));
            r->station.run(mine);
        }
    }
}

static bool until(struct air &a, const std::function<bool()> &holds,
                  const size_t slots)
{
    for (size_t slot = 0; slot < slots; slot++) {
        if (holds())
            return true;
        run(a, 1);
    }

    return holds();
}

static size_t count(const struct radio &r, const enum tetra_call_what what)
{
    size_t n = 0;
    for (const auto &call : r.calls)
        n += (call.what == what) ? 1 : 0;

    return n;
}

static size_t count(const struct radio &r, const uint8_t type,
                    const uint32_t src)
{
    size_t n = 0;
    for (const auto &m : r.messages)
        n += ((m.type == type) && (m.src == src)) ? 1 : 0;

    return n;
}

// Speech frames a station heard that another gave, in the order given
static size_t heardFrom(const struct radio &listener,
                        const struct radio &talker)
{
    size_t matched = 0;
    size_t next = 0;

    for (const auto &frame : listener.speech) {
        for (size_t n = next; n < talker.spoken; n++) {
            if (frame == speechFrame(talker.issi, n)) {
                matched++;
                next = n + 1;
                break;
            }
        }
    }

    return matched;
}

// Every burst on the air is in a slot of the first master's time
static bool oneGrid(const struct air &a)
{
    bool found = false;
    uint32_t base = 0;

    for (const struct radio *r : a.radios) {
        for (const auto &burst : r->bursts) {
            if (found == false) {
                base = burst.at % SLOT;
                found = true;
            }
            if ((burst.at % SLOT) != base) {
                if (getenv("TETRA_DEBUG") != nullptr)
                    printf("grid: %u sent at %u (%u/%u), not %u\n", r->issi,
                           burst.at, burst.frame, burst.slot, base);
                return false;
            }
        }
    }

    return found;
}

// A slot of a station the test scripts, on the grid of the air's samples
struct scripted {
    struct air *air;
    uint32_t at;
};

static void onScripted(void *user, const uint8_t *bits, bool active)
{
    struct scripted *s = static_cast<struct scripted *>(user);

    if (active)
        place(s->air->foreign, s->at + DirectStation::GUARD_BITS,
              &bits[DirectStation::GUARD_BITS], DirectStation::BURST_BITS);
    s->at += SLOT;
}

TEST_CASE("TETRA direct mode station calls on a free channel and is heard",
          "[tetra][direct]")
{
    struct air a;
    auto alice = join(a, ALICE, GROUP, 0);
    auto bob = join(a, BOB, GROUP, 137);
    auto late = join(a, CAROL, GROUP, 301);

    late->deaf = true;
    run(a, 10);
    REQUIRE(alice->station.state() == State::IDLE);
    REQUIRE(alice->station.ptt(true));
    REQUIRE(until(
        a, [&] { return alice->station.state() == State::TALKING; },
        3 * FRAME));
    REQUIRE(alice->station.master());
    REQUIRE(alice->station.talking());

    run(a, 20 * FRAME);
    late->deaf = false;
    run(a, 20 * FRAME);
    REQUIRE(bob->station.state() == State::LISTENING);
    REQUIRE(bob->station.ptt(true) == false);

    // The call, and the speech with the bits it was given
    REQUIRE(count(*bob, TETRA_CALL_SETUP) == 1);
    REQUIRE(bob->calls[0].src_ssi == ALICE);
    REQUIRE(bob->calls[0].dst_ssi == GROUP);
    REQUIRE(bob->calls[0].group);
    REQUIRE(bob->calls[0].mni == MNI);
    REQUIRE(bob->speech.size() >= 70);
    REQUIRE(heardFrom(*bob, *alice) == bob->speech.size());

    // Who comes late learns of the call in frames 6, 12 and 18
    REQUIRE(count(*late, TETRA_CALL_LATE_ENTRY) == 1);
    REQUIRE(late->station.state() == State::LISTENING);
    for (const auto &burst : alice->bursts)
        REQUIRE(((burst.slot == 1) || (burst.slot == 3)));

    // The end of the talk, then the channel kept for the call
    alice->station.ptt(false);
    REQUIRE(until(
        a, [&] { return alice->station.state() == State::HOLDING; },
        4 * FRAME));
    REQUIRE(alice->station.talking() == false);
    run(a, 2 * FRAME);
    REQUIRE(count(*bob, TETRA_CALL_TX_CEASED) == 1);
    REQUIRE(bob->station.state() == State::LISTENING);

    const uint32_t reserved = a.now;
    REQUIRE(until(
        a, [&] { return alice->station.state() == State::IDLE; }, 80 * FRAME));
    const uint32_t frames = (a.now - reserved) / (FRAME * SLOT);
    REQUIRE(frames >= 50);
    REQUIRE(frames <= 70);
    run(a, 2 * FRAME);
    REQUIRE(bob->station.state() == State::IDLE);
    REQUIRE(late->station.state() == State::IDLE);
    REQUIRE(count(*bob, TETRA_CALL_RELEASE) == 1);

    REQUIRE(bob->bursts.empty());
    REQUIRE(oneGrid(a));
}

TEST_CASE("TETRA direct mode stations take turns in one call, in the slots "
          "of the first",
          "[tetra][direct]")
{
    struct air a;
    auto alice = join(a, ALICE, GROUP, 0);
    auto bob = join(a, BOB, GROUP, 137);
    auto carol = join(a, CAROL, GROUP, 4242);

    run(a, 7);
    REQUIRE(alice->station.ptt(true));
    run(a, 20 * FRAME);
    alice->station.ptt(false);
    REQUIRE(until(
        a, [&] { return alice->station.state() == State::HOLDING; },
        4 * FRAME));
    run(a, 3 * FRAME);

    // Bob asks for the channel in a slot 3 kept for that, and gets it
    REQUIRE(bob->station.ptt(true));
    REQUIRE(bob->station.state() == State::ASKING);
    REQUIRE(until(
        a, [&] { return bob->station.state() == State::TALKING; }, 12 * FRAME));
    REQUIRE(bob->station.requests() == 1);
    REQUIRE(bob->bursts[0].slot == 3);
    REQUIRE((bob->bursts[0].frame % 3) == 2);
    REQUIRE(count(*alice, MSG_TX_REQUEST, BOB) == 1);
    REQUIRE(count(*bob, MSG_TX_ACCEPT, ALICE) >= 2);
    REQUIRE(alice->station.state() == State::LISTENING);
    REQUIRE(alice->station.master() == false);

    run(a, 20 * FRAME);
    REQUIRE(alice->speech.size() >= 30);
    REQUIRE(heardFrom(*alice, *bob) == alice->speech.size());
    REQUIRE(alice->station.ptt(true) == false);

    // Then Alice again, then Carol
    bob->station.ptt(false);
    REQUIRE(until(
        a, [&] { return bob->station.state() == State::HOLDING; }, 4 * FRAME));
    run(a, 2 * FRAME);
    REQUIRE(alice->station.ptt(true));
    REQUIRE(until(
        a, [&] { return alice->station.state() == State::TALKING; },
        12 * FRAME));
    REQUIRE(bob->station.state() == State::LISTENING);
    run(a, 15 * FRAME);
    alice->station.ptt(false);
    REQUIRE(until(
        a, [&] { return alice->station.state() == State::HOLDING; },
        4 * FRAME));
    run(a, 2 * FRAME);
    REQUIRE(carol->station.ptt(true));
    REQUIRE(until(
        a, [&] { return carol->station.state() == State::TALKING; },
        12 * FRAME));
    run(a, 15 * FRAME);
    carol->station.ptt(false);

    // Everybody heard everybody else, and nothing but them
    REQUIRE(heardFrom(*bob, *alice) + heardFrom(*bob, *carol)
            == bob->speech.size());
    REQUIRE(heardFrom(*bob, *alice) >= 60);
    REQUIRE(heardFrom(*bob, *carol) >= 20);
    REQUIRE(heardFrom(*carol, *alice) >= 60);
    REQUIRE(heardFrom(*carol, *bob) >= 30);
    REQUIRE(heardFrom(*alice, *carol) >= 20);

    // One call throughout: set up once, then the talk passed on
    REQUIRE(count(*carol, TETRA_CALL_SETUP) == 1);
    REQUIRE(count(*carol, TETRA_CALL_TX_GRANTED) == 2);
    REQUIRE(count(*carol, TETRA_CALL_RELEASE) == 0);

    REQUIRE(until(
        a, [&] { return carol->station.state() == State::IDLE; }, 90 * FRAME));
    run(a, 2 * FRAME);
    REQUIRE(alice->station.state() == State::IDLE);
    REQUIRE(bob->station.state() == State::IDLE);
    REQUIRE(oneGrid(a));
}

TEST_CASE("TETRA direct mode station asks again when it is not answered, "
          "then gives up",
          "[tetra][direct]")
{
    struct air a;
    auto alice = join(a, ALICE, GROUP, 0);
    auto bob = join(a, BOB, GROUP, 99);

    run(a, 5);
    REQUIRE(alice->station.ptt(true));
    run(a, 10 * FRAME);
    alice->station.ptt(false);
    REQUIRE(until(
        a, [&] { return alice->station.state() == State::HOLDING; },
        4 * FRAME));
    run(a, 2 * FRAME);

    SECTION("two requests lost")
    {
        bob->dropped = 2;
        REQUIRE(bob->station.ptt(true));
        REQUIRE(until(
            a, [&] { return bob->station.state() == State::TALKING; },
            40 * FRAME));
        REQUIRE(bob->station.requests() == 3);
        REQUIRE(bob->station.refused() == false);
        REQUIRE(alice->station.state() == State::LISTENING);
    }

    SECTION("a master that does not hear")
    {
        alice->deaf = true;
        REQUIRE(bob->station.ptt(true));
        REQUIRE(until(
            a, [&] { return bob->station.state() != State::ASKING; },
            90 * FRAME));
        REQUIRE(bob->station.requests() >= 3);
        REQUIRE(bob->station.requests() <= 8);
        REQUIRE(bob->station.refused());
        REQUIRE(bob->station.refused() == false);
        REQUIRE(bob->station.master() == false);
    }

    SECTION("a master that talks again")
    {
        REQUIRE(alice->station.ptt(true));
        REQUIRE(bob->station.ptt(true));
        REQUIRE(until(
            a, [&] { return alice->station.state() == State::TALKING; },
            6 * FRAME));
        run(a, 4 * FRAME);
        REQUIRE(bob->station.state() == State::LISTENING);
        REQUIRE(bob->station.refused());
    }

    REQUIRE(oneGrid(a));
}

TEST_CASE("TETRA direct mode station with an emergency takes the channel",
          "[tetra][direct]")
{
    struct air a;
    auto alice = join(a, ALICE, GROUP, 0);
    auto bob = join(a, BOB, GROUP, 250);
    auto carol = join(a, CAROL, GROUP, 77);
    auto dave = join(a, DAVE, OTHER_GROUP, 400);

    run(a, 5);
    REQUIRE(alice->station.ptt(true));
    run(a, 12 * FRAME);
    REQUIRE(alice->station.state() == State::TALKING);

    SECTION("in the call it is in")
    {
        bob->station.setCall(GROUP, true, DirectStation::PRIORITY_EMERGENCY);
        REQUIRE(bob->station.ptt(true));
        REQUIRE(until(
            a, [&] { return bob->station.state() == State::TALKING; },
            12 * FRAME));
        REQUIRE(count(*alice, MSG_PREEMPT, BOB) == 1);
        REQUIRE(count(*bob, MSG_PRE_ACCEPT, ALICE) >= 2);
        REQUIRE(alice->station.state() == State::LISTENING);
        REQUIRE(alice->station.talking() == false);
        REQUIRE(alice->station.refused());

        run(a, 12 * FRAME);
        REQUIRE(heardFrom(*alice, *bob) >= 16);
        REQUIRE(heardFrom(*carol, *bob) >= 16);
        REQUIRE(count(*carol, TETRA_CALL_TX_CEASED) == 1);
        REQUIRE(carol->calls.back().what == TETRA_CALL_TX_GRANTED);
        REQUIRE(carol->calls.back().src_ssi == BOB);
        REQUIRE(carol->calls.back().priority
                == DirectStation::PRIORITY_EMERGENCY);
    }

    SECTION("for another call")
    {
        auto erin = join(a, 5005, OTHER_GROUP, 12);
        run(a, 8 * FRAME);
        REQUIRE(dave->station.state() == State::LISTENING);
        REQUIRE(dave->station.ptt(true) == false);

        dave->station.setCall(OTHER_GROUP, true,
                              DirectStation::PRIORITY_EMERGENCY);
        REQUIRE(dave->station.ptt(true));
        REQUIRE(until(
            a, [&] { return dave->station.state() == State::TALKING; },
            12 * FRAME));
        REQUIRE(alice->station.state() == State::LISTENING);
        run(a, 12 * FRAME);
        REQUIRE(heardFrom(*erin, *dave) >= 16);
        REQUIRE(erin->calls.back().dst_ssi == OTHER_GROUP);

        // Nobody of the first call asks the new master for its channel
        REQUIRE(alice->station.ptt(true) == false);
    }

    REQUIRE(oneGrid(a));
}

TEST_CASE("TETRA direct mode short messages, acknowledged by a single unit",
          "[tetra][direct]")
{
    struct air a;
    auto alice = join(a, ALICE, GROUP, 0);
    auto bob = join(a, BOB, GROUP, 333);
    auto carol = join(a, CAROL, GROUP, 55);

    run(a, 5);

    SECTION("a text to the group is not answered")
    {
        REQUIRE(alice->station.sendText(GROUP, TEXT, false));
        REQUIRE(alice->station.delivery() == Delivery::PENDING);
        REQUIRE(alice->station.sendText(GROUP, TEXT, false) == false);
        REQUIRE(until(
            a, [&] { return alice->station.delivery() == Delivery::DELIVERED; },
            12 * FRAME));
        run(a, 6 * FRAME);
        REQUIRE(bob->texts.size() == 1);
        REQUIRE(bob->texts[0] == TEXT);
        REQUIRE(carol->texts.size() == 1);
        REQUIRE(bob->bursts.empty());
        REQUIRE(alice->station.state() == State::IDLE);
    }

    SECTION("a text to a unit is answered by it")
    {
        REQUIRE(alice->station.sendText(BOB, TEXT, true));
        REQUIRE(until(
            a, [&] { return alice->station.delivery() == Delivery::DELIVERED; },
            16 * FRAME));
        REQUIRE(bob->texts.size() == 1);
        REQUIRE(bob->texts[0] == TEXT);
        REQUIRE(carol->texts.empty());
        REQUIRE(count(*alice, MSG_SDS_ACK, BOB) >= 1);

        // In the frame after the one the message ended in, slots 1 and 3
        run(a, 4 * FRAME);
        REQUIRE(bob->bursts.size() >= 3);
        REQUIRE(bob->bursts.size() <= 4);
        REQUIRE(carol->bursts.empty());
        REQUIRE(alice->station.state() == State::IDLE);
    }

    SECTION("a status to a unit is answered by it")
    {
        REQUIRE(alice->station.sendStatus(BOB, STATUS, true));
        REQUIRE(until(
            a, [&] { return alice->station.delivery() == Delivery::DELIVERED; },
            16 * FRAME));
        REQUIRE(bob->statuses.size() == 1);
        REQUIRE(bob->statuses[0] == STATUS);

        // After the last of the frames the status is repeated in
        const size_t heads = alice->bursts.size();
        REQUIRE(heads == 6);
        REQUIRE(bob->bursts[0].frame
                == ((alice->bursts[heads - 1].frame % 18) + 1));
    }

    SECTION("an answer lost has the text sent again")
    {
        bob->dropped = 4;
        REQUIRE(alice->station.sendText(BOB, TEXT, true));
        REQUIRE(until(
            a, [&] { return alice->station.delivery() == Delivery::DELIVERED; },
            40 * FRAME));
        REQUIRE(bob->texts.size() == 2);
    }

    SECTION("a unit that is not there")
    {
        bob->deaf = true;
        REQUIRE(alice->station.sendText(BOB, TEXT, true));
        REQUIRE(until(
            a, [&] { return alice->station.delivery() == Delivery::FAILED; },
            60 * FRAME));
        REQUIRE(alice->station.state() == State::IDLE);
        REQUIRE(bob->bursts.empty());

        // Sent twice: the head in two frames, then the rest
        REQUIRE((alice->bursts.size() % 2) == 0);
        REQUIRE(alice->bursts.size() >= 10);
    }

    SECTION("a message waits for the channel")
    {
        REQUIRE(carol->station.ptt(true));
        run(a, 6 * FRAME);
        REQUIRE(alice->station.state() == State::LISTENING);
        REQUIRE(alice->station.sendText(BOB, TEXT, true));
        run(a, 10 * FRAME);
        REQUIRE(alice->station.delivery() == Delivery::PENDING);
        REQUIRE(alice->bursts.empty());
        carol->station.ptt(false);
        REQUIRE(until(
            a, [&] { return alice->station.delivery() == Delivery::DELIVERED; },
            100 * FRAME));
        REQUIRE(bob->texts.size() == 1);
    }

    REQUIRE(oneGrid(a));
}

TEST_CASE("TETRA direct mode station answers a call that checks it is there",
          "[tetra][direct]")
{
    static constexpr uint8_t SETUP_FRAMES = 3;
    static constexpr uint32_t CALLER = 7007;
    struct air a;
    auto bob = join(a, BOB, GROUP, 60);
    auto carol = join(a, CAROL, GROUP, 0);

    run(a, 4);

    // The set-up of a station made by hand, in three frames from frame 5
    struct scripted script = { &a, a.now + (8 * SLOT) };
    struct dmo_scn scn;
    scn_init(&scn, onScripted, &script, 1);
    scn.mni = MNI;
    scn.src = CALLER;
    scn.dst = BOB;
    scn.fn = 5;

    uint8_t l3[8] = {};
    struct scn_msg setup = {};
    setup.msg_type = MSG_SETUP_PRES;
    setup.l3 = l3;
    setup.l3_bits = scn_l3_setup(l3, false, 0);
    for (uint8_t frame = 0; frame < SETUP_FRAMES; frame++) {
        setup.frame_countdown = SETUP_FRAMES - 1 - frame;
        scn_dsb(&scn, &setup);
        scn_idle(&scn);
        scn_dsb(&scn, &setup);
        scn_idle(&scn);
    }

    run(a, 12 * FRAME);

    // DM-CONNECT in slots 1 and 3 of the frame after the last set-up
    REQUIRE(bob->bursts.size() == 4);
    REQUIRE(bob->bursts[0].frame == 8);
    REQUIRE(bob->bursts[0].slot == 1);
    REQUIRE(bob->bursts[1].slot == 3);
    REQUIRE(bob->bursts[3].frame == 9);
    REQUIRE((bob->bursts[0].at % SLOT) == (script.at % SLOT));
    REQUIRE(count(*carol, MSG_CONNECT, BOB) == 4);
    REQUIRE(carol->bursts.empty());
    for (const auto &m : carol->messages) {
        if (m.type == MSG_CONNECT)
            REQUIRE(m.dst == CALLER);
    }
}

TEST_CASE("TETRA direct mode station keeps off the channel of a repeater",
          "[tetra][direct]")
{
    static constexpr uint8_t OCCUPIED = 1;
    struct air a;
    auto alice = join(a, ALICE, GROUP, 0);

    run(a, 4);
    REQUIRE(alice->station.heardRelay().address == 0);

    struct scripted script = { &a, a.now + (8 * SLOT) };
    struct dmo_scn scn;
    scn_init(&scn, onScripted, &script, 1);
    scn.mni = MNI;
    scn.comm = TETRA_DMO_REP;
    scn.relay = REPEATER;
    scn_dpres(&scn, OCCUPIED, false, 0);
    scn_idle(&scn);
    scn_dpres(&scn, OCCUPIED, false, 0);

    run(a, 6 * FRAME);
    REQUIRE(alice->station.heardRelay().address == REPEATER);
    REQUIRE(alice->station.heardRelay().kind == TETRA_DMO_REP);
    REQUIRE(alice->station.heardRelay().busy);
    REQUIRE(alice->station.ptt(true) == false);
    REQUIRE(alice->station.sendText(GROUP, TEXT, false));
    run(a, 20 * FRAME);
    REQUIRE(alice->bursts.empty());

    // A repeater not heard for five seconds is gone
    run(a, 80 * FRAME);
    REQUIRE(alice->station.heardRelay().address == 0);
    REQUIRE(until(
        a, [&] { return alice->station.delivery() == Delivery::DELIVERED; },
        12 * FRAME));
}

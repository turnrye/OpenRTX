/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * DMR on a symbol modem: the demodulator fed symbols in place of samples
 * finds the bursts, their syncs and a repeater's timeslots, and the baseband
 * of dmr_symbols.cpp hands them up through interfaces/dmr.h.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "core/dmr_audio.h"
#include "interfaces/dmr.h"
#include "interfaces/dmr_codec.h"
#include "interfaces/symbolmodem.h"
#include "protocols/DMR/BlockCoding.hpp"
#include "protocols/DMR/BurstFields.hpp"
#include "protocols/DMR/Constants.hpp"
#include "protocols/DMR/Demodulator.hpp"
#include "protocols/DMR/VoiceFrame.h"

using namespace DMR;
using Burst = std::array<uint8_t, BURST_BYTES>;

static constexpr uint8_t COLOR_CODE = 7;
static constexpr int16_t OUTER = 96; // The ID-5100 DSP's soft outer level

/**
 * A stream of symbols, as a symbol modem gives them.
 */
struct Stream {
    std::vector<struct softSymbol> symbols;

    /** Symbols of octets, two bits each: 01 +3, 00 +1, 10 -1, 11 -3. */
    void octets(const uint8_t *bytes, const size_t count, const bool invert)
    {
        static constexpr int8_t LEVEL[] = { +1, +3, -1, -3 };
        for (size_t i = 0; i < count; i++) {
            for (int shift = 6; shift >= 0; shift -= 2) {
                int v = (LEVEL[(bytes[i] >> shift) & 3] * OUTER) / 3;
                push(static_cast<int16_t>(invert ? -v : v), 0);
            }
        }
    }

    /** Symbols of no deviation: the carrier between bursts. */
    void carrier(const size_t count)
    {
        for (size_t i = 0; i < count; i++)
            push(0, 0);
    }

    void push(const int16_t value, const uint8_t flags)
    {
        struct softSymbol s;
        s.value = value;
        s.reliability = SYMBOL_RELIABLE;
        s.flags = flags;
        symbols.push_back(s);
    }
};

static Burst dataBurst(const uint8_t dataType, const uint8_t seed,
                       const uint64_t sync)
{
    uint8_t content[24];
    for (size_t i = 0; i < sizeof(content); i++)
        content[i] = static_cast<uint8_t>((seed * 37) + (i * 11));

    Burst b;
    REQUIRE(buildDataBurst(dataType, content, COLOR_CODE, sync, b.data()) == 0);
    return b;
}

/**
 * Feed a stream to a demodulator a slot at a time, and keep the bursts it
 * found with a sync.
 */
static std::vector<Demodulator::Event> receive(Demodulator &demod,
                                               const Stream &stream)
{
    std::vector<Demodulator::Event> found;
    static constexpr size_t CHUNK = 144;

    for (size_t i = 0; i < stream.symbols.size(); i += CHUNK) {
        const size_t n = std::min(CHUNK, stream.symbols.size() - i);
        demod.symbols(&stream.symbols[i], n, OUTER);

        Demodulator::Event ev;
        while (demod.popEvent(ev)) {
            if ((ev.type == Demodulator::Event::BURST)
                && (ev.sync != SyncKind::NONE))
                found.push_back(ev);
        }
    }

    return found;
}

TEST_CASE("DMR demodulator takes bursts from symbols bit for bit",
          "[dmr][symbols]")
{
    const bool invert = GENERATE(false, true);

    std::vector<Burst> sent;
    Stream s;
    s.carrier(300);
    for (uint8_t i = 0; i < 6; i++) {
        sent.push_back(dataBurst(DMR_DATA_CSBK, i, MS_DATA_SYNC));
        s.octets(sent.back().data(), BURST_BYTES, invert);
        s.carrier(FRAME_SYMBOLS - BURST_SYMBOLS);
    }
    s.carrier(300);

    Demodulator demod;
    demod.invertPhase(invert);
    const auto found = receive(demod, s);

    REQUIRE(found.size() == sent.size());
    for (size_t i = 0; i < sent.size(); i++) {
        REQUIRE(found[i].sync == SyncKind::DATA);
        REQUIRE(memcmp(found[i].burst, sent[i].data(), BURST_BYTES) == 0);
    }
}

TEST_CASE("DMR demodulator tells a repeater's timeslots from symbols",
          "[dmr][symbols]")
{
    static constexpr size_t SLOTS = 8;

    std::vector<Burst> sent;
    Stream s;
    s.carrier(300);
    for (size_t i = 0; i < SLOTS; i++) {
        uint8_t cach[CACH_BITS / 8];
        const struct Tact tact = { static_cast<uint8_t>(i % 2), LCSS_SINGLE,
                                   true };
        setTact(cach, tact);
        sent.push_back(
            dataBurst(DMR_DATA_CSBK, static_cast<uint8_t>(i), BS_DATA_SYNC));
        s.octets(cach, sizeof(cach), false);
        s.octets(sent.back().data(), BURST_BYTES, false);
    }
    s.carrier(300);

    Demodulator demod;
    demod.setLink(Demodulator::Link::REPEATER);
    const auto found = receive(demod, s);

    REQUIRE(found.size() == SLOTS);
    for (size_t i = 0; i < SLOTS; i++) {
        REQUIRE(memcmp(found[i].burst, sent[i].data(), BURST_BYTES) == 0);
        REQUIRE(found[i].slot == static_cast<int8_t>(i % 2));
    }
}

TEST_CASE("DMR demodulator lets a lock go at a break in the symbols",
          "[dmr][symbols]")
{
    Stream s;
    s.carrier(300);
    const Burst b = dataBurst(DMR_DATA_CSBK, 1, MS_DATA_SYNC);
    s.octets(b.data(), BURST_BYTES, false);

    Demodulator demod;
    REQUIRE(receive(demod, s).size() == 1);
    REQUIRE(demod.locked());

    Stream brk;
    brk.push(0, SYMBOL_EMPTY | SYMBOL_BREAK);
    receive(demod, brk);
    REQUIRE(demod.locked() == false);
}

/*
 * The baseband of dmr_symbols.cpp on a symbol modem of the test's own.
 */
static Stream air;
static size_t airPos;
static struct symbolFormat started;
static bool running;

static int srcStart(void *priv, struct symbolFormat *format)
{
    (void)priv;
    started = *format;
    format->outer = OUTER;
    format->idleMs = 250;
    format->trackLevels = false;
    running = true;
    airPos = 0;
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
    size_t n = 0;
    while ((n < max) && (airPos < air.symbols.size()))
        out[n++] = air.symbols[airPos++];
    return static_cast<int>(n);
}

static const struct symbol_source_ops SRC = { srcStart, srcStop, srcRead };

/*
 * The test's sink: what it is given goes on the air as symbols, carrier as
 * symbols of no deviation, a write refused (-EAGAIN) once every few to
 * exercise the retries. Without a carrier the modem cannot send DMR.
 */
static Stream sent;
static bool sinkRunning;
static bool sinkCarrier = true;
static size_t sinkCalls;
static size_t sinkLargest;

static int sinkStart(void *priv, struct symbolFormat *format)
{
    (void)priv;
    format->chunk = 192;
    sinkRunning = true;
    return 0;
}

static int sinkWrite(void *priv, const uint8_t *bits, size_t count,
                     uint32_t waitMs)
{
    (void)priv;
    (void)waitMs;
    if ((++sinkCalls % 7) == 0)
        return -EAGAIN;
    REQUIRE(sinkRunning);
    REQUIRE(count <= 192);
    REQUIRE((count % 4) == 0);
    sinkLargest = std::max(sinkLargest, count);
    sent.octets(bits, count / 4, false);
    return 0;
}

static void sinkDrain(void *priv)
{
    (void)priv;
}

static void sinkStop(void *priv)
{
    (void)priv;
    sinkRunning = false;
}

static int sinkCarrierOp(void *priv, size_t count, uint32_t waitMs)
{
    (void)priv;
    (void)waitMs;
    if ((++sinkCalls % 7) == 0)
        return -EAGAIN;
    REQUIRE(sinkRunning);
    REQUIRE(count <= 192);
    sent.carrier(count);
    return 0;
}

/*
 * A sink that times the bursts itself, as the ID-5100's DSP: the timeslot
 * asked for, and each burst on the air a frame (288 symbols) after the
 * last, carrier between. It takes no carrier from the baseband.
 */
static bool sinkSlots;
static int slotTimingAsked = -1;
static size_t slotBursts;
static size_t carrierWrites;

static int sinkSlotTiming(void *priv, uint8_t timeslot)
{
    (void)priv;
    REQUIRE(sinkRunning);
    slotTimingAsked = timeslot;
    return 0;
}

static int sinkBurst(void *priv, const uint8_t *bits, size_t count,
                     uint32_t waitMs)
{
    (void)waitMs;
    REQUIRE(slotTimingAsked >= 0);
    REQUIRE(count == BURST_SYMBOLS);
    const int ret = sinkWrite(priv, bits, count, 0);
    if (ret == 0) {
        sent.carrier(FRAME_SYMBOLS - BURST_SYMBOLS);
        slotBursts++;
    }
    return ret;
}

static int sinkCarrierCounted(void *priv, size_t count, uint32_t waitMs)
{
    carrierWrites++;
    return sinkCarrierOp(priv, count, waitMs);
}

static const struct symbol_sink_ops SINK = { sinkStart, sinkWrite, sinkDrain,
                                             sinkStop, sinkCarrierOp };
static const struct symbol_sink_ops SINK_NO_CARRIER = { sinkStart, sinkWrite,
                                                        sinkDrain, sinkStop,
                                                        nullptr };
static const struct symbol_sink_ops SINK_SLOTS = {
    sinkStart,          sinkWrite,      sinkDrain, sinkStop,
    sinkCarrierCounted, sinkSlotTiming, sinkBurst,
};

extern "C" const struct symbolModem *symbolModem_get(void)
{
    static const struct symbolModem slots = { &SRC, nullptr, &SINK_SLOTS,
                                              nullptr };
    if (sinkSlots)
        return &slots;
    static const struct symbolModem modem = { &SRC, nullptr, &SINK, nullptr };
    static const struct symbolModem bare = { &SRC, nullptr, &SINK_NO_CARRIER,
                                             nullptr };
    return sinkCarrier ? &modem : &bare;
}

/*
 * The vocoder's side, as dmr_audio.c gives it: frames from the microphone,
 * numbered, the first few not ready yet (silence goes in their place).
 */
static size_t framesPopped;
static size_t framesLate;
static bool codecHere = true;

extern "C" bool dmrAudio_popFrame(uint8_t frame[DMR_CODEC_FRAME_BYTES])
{
    if (framesLate > 0) {
        framesLate--;
        return false;
    }
    for (size_t i = 0; i < DMR_CODEC_FRAME_BYTES; i++)
        frame[i] = static_cast<uint8_t>((framesPopped * 13) + i + 1);
    framesPopped++;
    return true;
}

extern "C" bool dmr_codec_available(void)
{
    return codecHere;
}

static std::vector<struct dmrBurst> heard;
static std::vector<std::array<uint8_t, VOICE_BYTES>> voices;
static size_t ends;
static bool followCalls; // Follow calls and play their voice

static enum dmrRxAction onBurst(const struct dmrBurst *burst)
{
    heard.push_back(*burst);
    if (followCalls == false)
        return DMR_RX_NONE;

    if (burst->kind == DMR_BURST_DATA) {
        if (burst->dataType == DMR_DATA_VOICE_HEADER)
            return DMR_RX_FOLLOW;
        if (burst->dataType == DMR_DATA_TERMINATOR)
            return DMR_RX_END;
        return DMR_RX_NONE;
    }

    if ((burst->kind == DMR_BURST_VOICE_SYNC)
        || (burst->kind == DMR_BURST_VOICE))
        return DMR_RX_PLAY;

    return DMR_RX_NONE;
}

static void onVoice(const uint8_t *payload)
{
    std::array<uint8_t, VOICE_BYTES> v;
    memcpy(v.data(), payload, VOICE_BYTES);
    voices.push_back(v);
}

static void onEnded(const enum dmrCallEnd reason)
{
    (void)reason;
    ends++;
}

static bool onExpired(const long long now)
{
    (void)now;
    return false;
}

static const struct dmr_rx_ops RX_OPS = { onBurst, onVoice, onEnded,
                                          onExpired };

TEST_CASE("DMR baseband on a symbol modem hands up the channel's bursts",
          "[dmr][symbols]")
{
    air = Stream();
    air.carrier(300);
    for (uint8_t i = 0; i < 4; i++) {
        const Burst b = dataBurst(DMR_DATA_CSBK, i, MS_DATA_SYNC);
        air.octets(b.data(), BURST_BYTES, false);
        air.carrier(FRAME_SYMBOLS - BURST_SYMBOLS);
    }
    air.carrier(300);
    heard.clear();

    struct dmrConfig cfg = {};
    cfg.access = DMR_ACCESS_DIRECT;
    cfg.colorCode = COLOR_CODE;
    cfg.timeslot = 1;
    cfg.ownId = 3100001;
    dmr_init(&cfg, &RX_OPS);

    // The stream a modem picks DMR's physical layer by
    REQUIRE(running);
    REQUIRE(started.symbolRate == SYMBOL_RATE);
    REQUIRE(started.deviation == 1944);
    REQUIRE(started.levels == 4);
    REQUIRE(started.pulse == SYMBOL_PULSE_RRC);

    for (size_t i = 0; i < 40; i++)
        dmr_task();

    REQUIRE(heard.size() == 4);
    for (const auto &b : heard) {
        REQUIRE(b.kind == DMR_BURST_DATA);
        REQUIRE(b.dataType == DMR_DATA_CSBK);
        REQUIRE(b.colorCode == COLOR_CODE);
    }

    // It transmits in direct mode
    REQUIRE(dmr_txReadiness() == DMR_TX_READY);
    REQUIRE(dmr_sendData(nullptr, 0) == -EINVAL);

    dmr_terminate();
    REQUIRE(running == false);

    // Another colour code is another channel
    air.symbols.clear();
    const Burst other = dataBurst(DMR_DATA_CSBK, 9, MS_DATA_SYNC);
    air.carrier(300);
    air.octets(other.data(), BURST_BYTES, false);
    air.carrier(300);
    heard.clear();
    cfg.colorCode = 3;
    dmr_init(&cfg, &RX_OPS);
    for (size_t i = 0; i < 10; i++)
        dmr_task();
    REQUIRE(heard.empty());
    dmr_terminate();
}

/*
 * Transmission: a voice call through the test's sink, then received by the
 * baseband itself from what went on the air.
 */

static uint8_t superframes;

static void onSuperframe(uint8_t *lc)
{
    // The call's link control: group call, TG 91 from 3100001
    lc[0] = 0x00;
    lc[3] = 0x00;
    lc[4] = 0x00;
    lc[5] = 91;
    lc[6] = 0x2F;
    lc[7] = 0x4D;
    lc[8] = 0x61;
    superframes++;
}

static const struct dmr_tx_ops TX_OPS = { onSuperframe };

/**
 * The runs of deviation and of carrier in the symbols sent, after the
 * carrier ahead of the first burst.
 */
static std::vector<size_t> runs(const Stream &s, bool &firstIsBurst)
{
    std::vector<size_t> r;
    size_t i = 0;
    while ((i < s.symbols.size()) && (s.symbols[i].value == 0))
        i++;
    firstIsBurst = (i > 0);

    // A burst's symbols are never zero: runs of zeros are carrier
    while (i < s.symbols.size()) {
        const bool carrier = (s.symbols[i].value == 0);
        size_t n = 0;
        while ((i < s.symbols.size())
               && ((s.symbols[i].value == 0) == carrier)) {
            n++;
            i++;
        }
        r.push_back(n);
    }
    return r;
}

TEST_CASE("DMR baseband on a symbol modem sends a direct-mode voice call",
          "[dmr][symbols][tx]")
{
    struct dmrConfig cfg = {};
    cfg.access = DMR_ACCESS_DIRECT;
    cfg.colorCode = COLOR_CODE;
    cfg.timeslot = 1;
    cfg.ownId = 3100001;

    air = Stream();
    sent = Stream();
    sinkCalls = 0;
    sinkLargest = 0;
    framesPopped = 0;
    framesLate = 4;
    superframes = 0;
    dmr_init(&cfg, &RX_OPS);
    REQUIRE(dmr_txReadiness() == DMR_TX_READY);

    uint8_t lc[LC_BYTES] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 91, 0x2F, 0x4D, 0x61
    };
    dmr_startTx(lc, &TX_OPS);
    REQUIRE(dmr_txActive());

    // A second's worth of the rtx thread's calls, then the PTT released
    size_t tasks = 0;
    for (; tasks < 100; tasks++)
        dmr_txTask();
    dmr_stopTx();
    for (; dmr_txActive() && (tasks < 1000); tasks++)
        dmr_txTask();
    REQUIRE(dmr_txActive() == false);
    REQUIRE(sinkRunning == false);
    REQUIRE(sinkLargest == BURST_SYMBOLS);

    // Bursts of 132 symbols, a frame (288) apart, carrier between them
    bool lead = false;
    const auto r = runs(sent, lead);
    REQUIRE(lead);
    REQUIRE(r.size() >= 2);
    const size_t bursts = (r.size() + 1) / 2;
    for (size_t i = 0; i < r.size(); i++) {
        if ((i % 2) == 0)
            REQUIRE(r[i] == BURST_SYMBOLS);
        else if (i + 1 < r.size())
            REQUIRE(r[i] == FRAME_SYMBOLS - BURST_SYMBOLS);
    }

    // Three headers, whole superframes of voice, a terminator
    REQUIRE(bursts >= 3 + 6 + 1);
    REQUIRE(((bursts - 4) % 6) == 0);
    REQUIRE(superframes == (bursts - 4) / 6);
    REQUIRE(framesPopped + 4 == 3 * (bursts - 4));
    dmr_terminate();

    // DMR_TX_DUMP=<file>: the symbols sent, one int8 a symbol (-3, -1, +1,
    // +3, 0 carrier), for the bench's decoders (txdecode.py, callgen rx dmr)
    if (const char *dump = std::getenv("DMR_TX_DUMP")) {
        if (FILE *f = std::fopen(dump, "wb")) {
            for (const auto &sym : sent.symbols) {
                const int8_t v = static_cast<int8_t>((sym.value * 3) / OUTER);
                std::fwrite(&v, 1, 1, f);
            }
            std::fclose(f);
        }
    }

    // What went on the air, received
    air = sent;
    air.carrier(300);
    heard.clear();
    voices.clear();
    followCalls = true;
    dmr_init(&cfg, &RX_OPS);
    for (size_t i = 0; i <= (air.symbols.size() / 144); i++)
        dmr_task();
    followCalls = false;
    dmr_terminate();

    size_t headers = 0, terminators = 0, frameA = 0, frameBF = 0, lcs = 0;
    for (const auto &b : heard) {
        // Frame A has its sync where the others have their colour code,
        // and a completed embedded LC is no burst of its own
        if ((b.kind == DMR_BURST_DATA) || (b.kind == DMR_BURST_VOICE))
            REQUIRE(b.colorCode == COLOR_CODE);
        switch (b.kind) {
            case DMR_BURST_DATA:
                REQUIRE(b.crcOk);
                if (b.dataType == DMR_DATA_VOICE_HEADER)
                    headers++;
                else if (b.dataType == DMR_DATA_TERMINATOR)
                    terminators++;
                REQUIRE(memcmp(b.data, lc, LC_BYTES) == 0);
                break;
            case DMR_BURST_VOICE_SYNC:
                frameA++;
                break;
            case DMR_BURST_VOICE:
                frameBF++;
                break;
            case DMR_BURST_EMBEDDED_LC:
                REQUIRE(b.crcOk);
                REQUIRE(memcmp(b.data, lc, LC_BYTES) == 0);
                lcs++;
                break;
            default:
                break;
        }
    }
    REQUIRE(headers == 3);
    REQUIRE(terminators == 1);
    REQUIRE(frameA == superframes);
    REQUIRE(frameBF == 5u * superframes);
    REQUIRE(lcs >= superframes - 1u);

    // The voice frames as the vocoder gave them, silence for the late ones
    REQUIRE(voices.size() == 6u * superframes);
    for (size_t v = 0; v < voices.size(); v++) {
        for (size_t f = 0; f < DMR_BURST_VOICE_FRAMES; f++) {
            const size_t n = (v * DMR_BURST_VOICE_FRAMES) + f;
            const uint8_t *frame = &voices[v][f * DMR_CODEC_FRAME_BYTES];
            if (n < 4) {
                REQUIRE(memcmp(frame, DMR_VOICE_SILENCE_FRAME,
                               DMR_CODEC_FRAME_BYTES)
                        == 0);
                continue;
            }
            for (size_t i = 0; i < DMR_CODEC_FRAME_BYTES; i++)
                REQUIRE(frame[i]
                        == static_cast<uint8_t>(((n - 4) * 13) + i + 1));
        }
    }
}

TEST_CASE("DMR baseband on a symbol modem refuses what it cannot send",
          "[dmr][symbols][tx]")
{
    struct dmrConfig cfg = {};
    cfg.access = DMR_ACCESS_DIRECT;
    cfg.colorCode = COLOR_CODE;
    cfg.timeslot = 1;
    cfg.ownId = 3100001;
    uint8_t lc[LC_BYTES] = {};

    // Through a repeater: its timing is not known to this modem yet
    cfg.access = DMR_ACCESS_REPEATER;
    dmr_init(&cfg, &RX_OPS);
    REQUIRE(dmr_txReadiness() == DMR_TX_UNABLE);
    struct dmrDataBurst one = {};
    one.dataType = DMR_DATA_CSBK;
    REQUIRE(dmr_sendData(&one, 1) == -ENOTSUP);
    dmr_terminate();

    // Without a vocoder no voice call goes out
    cfg.access = DMR_ACCESS_DIRECT;
    codecHere = false;
    dmr_init(&cfg, &RX_OPS);
    dmr_startTx(lc, &TX_OPS);
    REQUIRE(dmr_txActive() == false);
    codecHere = true;
    dmr_terminate();

    // A modem that cannot send carrier cannot send DMR
    sinkCarrier = false;
    dmr_init(&cfg, &RX_OPS);
    REQUIRE(dmr_txReadiness() == DMR_TX_UNABLE);
    dmr_startTx(lc, &TX_OPS);
    REQUIRE(dmr_txActive() == false);
    dmr_terminate();
    sinkCarrier = true;

    // A CSBK: one burst
    sent = Stream();
    dmr_init(&cfg, &RX_OPS);
    uint8_t csbk[10] = { 0xBD, 0x00, 0x80, 0x00, 0x00, 91, 0x2F, 0x4D, 0x61 };
    dmr_sendCsbk(csbk);
    for (size_t i = 0; dmr_txActive() && (i < 100); i++)
        dmr_txTask();
    REQUIRE(dmr_txActive() == false);
    bool lead = false;
    const auto r = runs(sent, lead);
    REQUIRE(r.size() == 2);
    REQUIRE(r[0] == BURST_SYMBOLS);
    dmr_terminate();
}

/**
 * A repeater's downlink: CSBKs on both timeslots with their
 * CACH (TC 0 TS1, 1 TS2) and base station syncs.
 */
static void downlink(Stream &st, const size_t slots)
{
    for (size_t i = 0; i < slots; i++) {
        uint8_t cach[CACH_BITS / 8];
        const struct Tact tact = { static_cast<uint8_t>(i % 2), LCSS_SINGLE,
                                   true };
        setTact(cach, tact);
        const Burst b = dataBurst(DMR_DATA_CSBK, static_cast<uint8_t>(i),
                                  BS_DATA_SYNC);
        st.octets(cach, sizeof(cach), false);
        st.octets(b.data(), BURST_BYTES, false);
    }
}

TEST_CASE("DMR baseband lets a sink that times the bursts place them",
          "[dmr][symbols][tx]")
{
    struct dmrConfig cfg = {};
    cfg.access = DMR_ACCESS_DIRECT;
    cfg.colorCode = COLOR_CODE;
    cfg.timeslot = 2;
    cfg.ownId = 3100001;

    sinkSlots = true;
    air = Stream();
    sent = Stream();
    sinkCalls = 0;
    slotTimingAsked = -1;
    slotBursts = 0;
    carrierWrites = 0;
    framesPopped = 0;
    framesLate = 0;
    superframes = 0;

    // Direct mode: on the sink's own timing, no carrier from here
    dmr_init(&cfg, &RX_OPS);
    REQUIRE(dmr_txReadiness() == DMR_TX_READY);
    uint8_t lc[LC_BYTES] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 91, 0x2F, 0x4D, 0x61
    };
    dmr_startTx(lc, &TX_OPS);
    for (size_t i = 0; i < 20; i++)
        dmr_txTask();
    dmr_stopTx();
    for (size_t i = 0; dmr_txActive() && (i < 500); i++)
        dmr_txTask();
    REQUIRE(dmr_txActive() == false);
    REQUIRE(slotTimingAsked == 0);
    REQUIRE(carrierWrites == 0);
    REQUIRE(slotBursts >= 3 + 6 + 1);
    REQUIRE(((slotBursts - 4) % 6) == 0);
    dmr_terminate();

    // What the sink put on the air decodes as the call
    air = sent;
    air.carrier(300);
    heard.clear();
    voices.clear();
    followCalls = true;
    dmr_init(&cfg, &RX_OPS);
    for (size_t i = 0; i <= (air.symbols.size() / 144); i++)
        dmr_task();
    followCalls = false;
    dmr_terminate();
    size_t headers = 0, terminators = 0;
    for (const auto &b : heard) {
        if ((b.kind == DMR_BURST_DATA) && (b.dataType == DMR_DATA_VOICE_HEADER))
            headers++;
        if ((b.kind == DMR_BURST_DATA) && (b.dataType == DMR_DATA_TERMINATOR))
            terminators++;
    }
    REQUIRE(headers == 3);
    REQUIRE(terminators == 1);
    REQUIRE(voices.size() == 6u * superframes);

    // Through a repeater not heard: a wake-up first, on our own timing
    cfg.access = DMR_ACCESS_REPEATER;
    air = Stream();
    sent = Stream();
    slotTimingAsked = -1;
    slotBursts = 0;
    dmr_init(&cfg, &RX_OPS);
    REQUIRE(dmr_txReadiness() == DMR_TX_WAKEUP);
    struct dmrDataBurst one = {};
    one.dataType = DMR_DATA_CSBK;
    REQUIRE(dmr_sendData(&one, 1) == -EAGAIN);
    uint8_t csbk[10] = { 0xB8, 0x00, 0x00, 0x00, 0xFF,
                         0xFF, 0xFF, 0x2F, 0x4D, 0x61 };
    dmr_startWakeup(csbk);
    for (size_t i = 0; dmr_txActive() && (i < 100); i++)
        dmr_txTask();
    REQUIRE(dmr_txActive() == false);
    REQUIRE(slotTimingAsked == 0);
    REQUIRE(slotBursts == 1);

    // Its downlink heard: a call goes on its timeslot, no wake-up
    air = Stream();
    air.carrier(100);
    downlink(air, 40);
    for (size_t i = 0; i < 40; i++)
        dmr_task();
    REQUIRE(dmr_txReadiness() == DMR_TX_READY);
    slotTimingAsked = -1;
    slotBursts = 0;
    dmr_startTx(lc, &TX_OPS);
    dmr_stopTx();
    for (size_t i = 0; dmr_txActive() && (i < 500); i++)
        dmr_txTask();
    REQUIRE(slotTimingAsked == 2);
    REQUIRE(slotBursts == 3 + 6 + 1);
    REQUIRE(carrierWrites == 0);
    dmr_terminate();
    sinkSlots = false;
}

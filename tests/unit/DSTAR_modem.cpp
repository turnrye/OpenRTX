/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "protocols/DSTAR/Demodulator.hpp"
#include "protocols/DSTAR/FrameDecoder.hpp"
#include "protocols/DSTAR/FrameEncoder.hpp"
#include "protocols/DSTAR/Header.hpp"
#include "protocols/DSTAR/Modulator.hpp"

using namespace DStar;

/* Baseband of the transmitter, at 48 kHz, and of the receiver, at 24 kHz. */
static constexpr double TX_PER_RX = 2.0;

/* Idle samples before and after a transmission, at 24 kHz. */
static constexpr size_t IDLE_SAMPLES = 2400;

/* Bits of the bit sync in a crafted transmission. */
static constexpr size_t PREAMBLE_BITS = 480;

static const char *const MESSAGE = "OpenRTX D-STAR test";

/**
 * Channel between the modulator and the demodulator.
 */
struct channel {
    double gain;     ///< Deviation, relative to the modulator's.
    double ppm;      ///< Receiver clock error, in parts per million.
    double noiseRms; ///< Noise added, in counts.
    bool invert;     ///< Turn the baseband over.
};

static struct channel makeChannel(const double gain, const double ppm,
                                  const double noiseRms, const bool invert)
{
    struct channel ch;
    ch.gain = gain;
    ch.ppm = ppm;
    ch.noiseRms = noiseRms;
    ch.invert = invert;
    return ch;
}

static const struct channel CLEAN = makeChannel(1.0, 0.0, 0.0, false);

/**
 * What the receiver made of a transmission.
 */
struct reception {
    std::vector<Header> headers; ///< Headers with a valid CRC.
    size_t badHeaders;           ///< Headers with a bad CRC.
    size_t frames;               ///< Frames received.
    size_t syncFrames;           ///< Frames carrying a data sync.
    size_t framesAfterSync;      ///< Frames after the last sync frame.
    std::string text;            ///< Last text message.
    bool end;                    ///< The end pattern came.
    bool lost;                   ///< The lock went.
};

static void collect(const int16_t *samples, size_t count, void *context)
{
    auto &out = *static_cast<std::vector<int16_t> *>(context);
    out.insert(out.end(), samples, samples + count);
}

static Header makeHeader()
{
    Header h;
    h.setRpt2("DIRECT");
    h.setRpt1("DIRECT");
    h.setUr("CQCQCQ");
    h.setMy("N0CALL");
    h.setSuffix("RTX");
    h.updateCrc();
    return h;
}

/**
 * A whole transmission through the modulator: preamble, header, frames of
 * silence carrying the message, end.
 */
static std::vector<int16_t> transmit(const size_t frames)
{
    FrameEncoder enc;
    codedHeader_t coded;
    enc.setMessage(MESSAGE);
    enc.encodeHeader(makeHeader(), coded);

    std::vector<int16_t> wire;
    Modulator mod;
    mod.init();
    mod.setSampleSink(collect, &wire);
    REQUIRE(mod.start());
    mod.sendPreamble();
    mod.sendHeader(coded);
    for (size_t i = 0; i < frames; i++) {
        frame_t f;
        enc.encodeFrame(SILENCE.data(), f);
        mod.sendFrame(f);
    }
    mod.sendEnd();
    mod.stop();
    mod.terminate();

    return wire;
}

/**
 * Bits of a crafted transmission, one a byte, in the order of the air.
 */
class BitStream
{
public:
    void add(const uint8_t *data, const size_t bits)
    {
        for (size_t i = 0; i < bits; i++)
            this->bits.push_back((data[i / 8] >> (i % 8)) & 1u);
    }

    void flip(const size_t bit)
    {
        bits[bit] ^= 1u;
    }

    size_t size() const
    {
        return bits.size();
    }

    /* The baseband, through the modulator a frame's worth at a time. */
    std::vector<int16_t> modulate() const
    {
        std::vector<int16_t> wire;
        Modulator mod;
        mod.init();
        mod.setSampleSink(collect, &wire);
        REQUIRE(mod.start());

        for (size_t start = 0; start < bits.size(); start += FRAME_BITS) {
            frame_t f;
            f.fill(0x55);
            for (size_t i = 0; i < FRAME_BITS; i++) {
                const size_t pos = start + i;
                if (pos >= bits.size())
                    break;
                if (bits[pos] != 0)
                    f[i / 8] |= static_cast<uint8_t>(1u << (i % 8));
                else
                    f[i / 8] &= static_cast<uint8_t>(~(1u << (i % 8)));
            }
            mod.sendFrame(f);
        }

        mod.stop();
        mod.terminate();
        return wire;
    }

private:
    std::vector<uint8_t> bits;
};

/**
 * Start a crafted transmission: bit sync and frame sync.
 *
 * @return the position of the frame sync's first bit.
 */
static size_t addPreamble(BitStream &bs)
{
    for (size_t i = 0; i < (PREAMBLE_BITS / 8); i++)
        bs.add(&PREAMBLE_BYTE, 8);

    const size_t sync = bs.size();
    bs.add(FRAME_SYNC.data(), FRAME_SYNC_BITS);
    return sync;
}

static uint32_t nextRandom(uint32_t &seed)
{
    seed = (seed * 1664525u) + 1013904223u;
    return seed;
}

/* Gaussian noise of unit variance, from twelve uniform draws. */
static double gaussian(uint32_t &seed)
{
    double sum = 0.0;
    for (size_t i = 0; i < 12; i++)
        sum += nextRandom(seed) / 4294967296.0;

    return sum - 6.0;
}

/**
 * Take the transmitter's baseband to the receiver's rate through a channel,
 * between two idle stretches.
 */
static std::vector<int16_t> receiveSide(const std::vector<int16_t> &wire,
                                        const struct channel &ch)
{
    std::vector<int16_t> out;
    uint32_t seed = 12345;
    const double step = TX_PER_RX * (1.0 + (ch.ppm * 1e-6));

    auto push = [&](double value) {
        value *= ch.invert ? -ch.gain : ch.gain;
        value += ch.noiseRms * gaussian(seed);
        if (value > 32767.0)
            value = 32767.0;
        if (value < -32768.0)
            value = -32768.0;
        out.push_back(static_cast<int16_t>(value));
    };

    for (size_t i = 0; i < IDLE_SAMPLES; i++)
        push(0.0);

    for (double t = 0.0; t < (wire.size() - 1); t += step) {
        const size_t i = static_cast<size_t>(t);
        const double frac = t - i;
        push((wire[i] * (1.0 - frac)) + (wire[i + 1] * frac));
    }

    for (size_t i = 0; i < IDLE_SAMPLES; i++)
        push(0.0);

    return out;
}

/**
 * Demodulate and decode a baseband at 24 kHz.
 */
static struct reception receive(const std::vector<int16_t> &baseband,
                                const bool invertPhase = false)
{
    struct reception rx = {};
    Demodulator demod;
    FrameDecoder dec;
    demod.init();

    for (const int16_t s : baseband) {
        if (demod.sample(s, invertPhase) == false)
            continue;

        if (demod.headerReady()) {
            Header h;
            if (dec.decodeHeader(demod.getHeader(), h) >= 0)
                rx.headers.push_back(h);
            else
                rx.badHeaders++;
            dec.reset();
        }

        if (demod.frameReady()) {
            rx.frames++;
            rx.framesAfterSync++;
            if (dec.decodeFrame(demod.getFrame()) == SlowDataEvent::TEXT)
                rx.text = dec.slowData().message();
            if (dec.syncFrame()) {
                rx.syncFrames++;
                rx.framesAfterSync = 0;
            }
        }

        rx.end |= demod.endReceived();
        rx.lost |= demod.lockLost();
    }

    demod.terminate();
    return rx;
}

/**
 * Check a transmission of some frames came through whole.
 */
static void requireWhole(const struct reception &rx, const size_t frames)
{
    REQUIRE(rx.headers.size() == 1);
    REQUIRE(rx.badHeaders == 0);
    REQUIRE(memcmp(rx.headers[0].data(), makeHeader().data(), HEADER_SIZE)
            == 0);
    REQUIRE(rx.frames == frames);
    REQUIRE(rx.syncFrames
            == ((frames + SUPERFRAME_FRAMES - 1) / SUPERFRAME_FRAMES));
    REQUIRE(rx.text == MESSAGE);
    REQUIRE(rx.end);
    REQUIRE(rx.lost == false);
}

TEST_CASE("D-STAR modem loopback of a clean transmission", "[dstar][modem]")
{
    const size_t frames = 3 * SUPERFRAME_FRAMES;
    requireWhole(receive(receiveSide(transmit(frames), CLEAN)), frames);
}

TEST_CASE("D-STAR modem loopback within deviation and clock tolerances",
          "[dstar][modem]")
{
    const size_t frames = 6 * SUPERFRAME_FRAMES;
    const auto wire = transmit(frames);

    for (const double gain : { 0.95, 1.05, 0.5 }) {
        for (const double ppm : { -100.0, 0.0, 100.0 }) {
            const struct channel ch = makeChannel(gain, ppm, 0.0, false);
            INFO("gain " << gain << ", " << ppm << " ppm");
            requireWhole(receive(receiveSide(wire, ch)), frames);
        }
    }
}

TEST_CASE("D-STAR modem loopback through noise", "[dstar][modem]")
{
    const size_t frames = 3 * SUPERFRAME_FRAMES;
    const struct channel ch =
        makeChannel(1.0, 50.0, 0.4 * Modulator::DEFAULT_LEVEL, false);

    requireWhole(receive(receiveSide(transmit(frames), ch)), frames);
}

TEST_CASE("D-STAR modem loopback with the baseband turned over",
          "[dstar][modem]")
{
    const size_t frames = SUPERFRAME_FRAMES;
    const auto baseband = receiveSide(transmit(frames),
                                      makeChannel(1.0, 0.0, 0.0, true));

    requireWhole(receive(baseband, true), frames);

    const struct reception wrong = receive(baseband, false);
    REQUIRE(wrong.headers.empty());
    REQUIRE(wrong.end == false);
}

TEST_CASE("D-STAR modem frame sync with bit errors", "[dstar][modem]")
{
    FrameEncoder enc;
    codedHeader_t coded;
    enc.setMessage(MESSAGE);
    enc.encodeHeader(makeHeader(), coded);

    std::array<frame_t, SUPERFRAME_FRAMES> frames;
    for (auto &f : frames)
        enc.encodeFrame(SILENCE.data(), f);

    for (size_t errors = 0; errors <= 3; errors++) {
        BitStream bs;
        const size_t sync = addPreamble(bs);
        bs.add(coded.data(), HEADER_CODED_BITS);
        for (const auto &f : frames)
            bs.add(f.data(), FRAME_BITS);
        bs.add(END_SYNC.data(), END_SYNC.size() * 8);

        /*
         * Errors in the bit sync matched before the frame sync: each makes
         * a run of three ones, which every sampling phase sees. A lone
         * flipped bit inside the frame sync is smoothed out at some phases
         * by the Gaussian filters.
         */
        for (size_t e = 0; e < errors; e++)
            bs.flip(sync - 3 - (4 * e));

        INFO(errors << " bit errors");
        const struct reception rx = receive(receiveSide(bs.modulate(), CLEAN));
        if (errors <= 2) {
            REQUIRE(rx.headers.size() == 1);
            REQUIRE(rx.frames == SUPERFRAME_FRAMES);
        } else {
            /* No header, but the stream is still joined at its data sync. */
            REQUIRE(rx.headers.empty());
            REQUIRE(rx.frames > 0);
        }
        REQUIRE(rx.end);
    }
}

TEST_CASE("D-STAR modem data sync with bit errors and late entry",
          "[dstar][modem]")
{
    FrameEncoder enc;
    codedHeader_t coded;
    enc.setMessage(MESSAGE);
    enc.encodeHeader(makeHeader(), coded);

    /* Joined five frames in: no header, the stream picked up at a sync. */
    BitStream bs;
    for (size_t i = 0; i < (PREAMBLE_BITS / 8); i++)
        bs.add(&PREAMBLE_BYTE, 8);

    const size_t frames = 4 * SUPERFRAME_FRAMES;
    for (size_t i = 0; i < frames; i++) {
        frame_t f;
        enc.encodeFrame(SILENCE.data(), f);

        /* The syncs after the first carry 1 and 2 bit errors. */
        const size_t superframe = i / SUPERFRAME_FRAMES;
        if ((i % SUPERFRAME_FRAMES) == 0) {
            if (superframe >= 2)
                f[VOICE_SIZE] ^= 0x04;
            if (superframe >= 3)
                f[VOICE_SIZE + 2] ^= 0x20;
        }

        if (i >= 5)
            bs.add(f.data(), FRAME_BITS);
    }
    bs.add(END_SYNC.data(), END_SYNC.size() * 8);

    const struct reception rx = receive(receiveSide(bs.modulate(), CLEAN));
    REQUIRE(rx.headers.empty());
    REQUIRE(rx.syncFrames == 3);
    REQUIRE(rx.frames == (frames - SUPERFRAME_FRAMES));
    REQUIRE(rx.text == MESSAGE);
    REQUIRE(rx.end);
}

TEST_CASE("D-STAR modem loses the lock without data syncs", "[dstar][modem]")
{
    FrameEncoder enc;
    codedHeader_t coded;
    enc.encodeHeader(makeHeader(), coded);

    SECTION("After 150 frames once a data sync came")
    {
        BitStream bs;
        addPreamble(bs);
        bs.add(coded.data(), HEADER_CODED_BITS);
        for (size_t i = 0; i < 200; i++) {
            frame_t f;
            enc.encodeFrame(SILENCE.data(), f);
            if (i >= SUPERFRAME_FRAMES)
                f[VOICE_SIZE] = 0x00;
            bs.add(f.data(), FRAME_BITS);
        }

        const struct reception rx = receive(receiveSide(bs.modulate(), CLEAN));
        REQUIRE(rx.headers.size() == 1);
        REQUIRE(rx.lost);
        REQUIRE(rx.end == false);
        REQUIRE(rx.frames == (1 + Demodulator::MAX_FRAMES + 1));
    }

    SECTION("After 22 frames when none came")
    {
        BitStream bs;
        addPreamble(bs);
        bs.add(coded.data(), HEADER_CODED_BITS);
        for (size_t i = 0; i < 60; i++) {
            frame_t f;
            enc.encodeFrame(SILENCE.data(), f);
            f[VOICE_SIZE] = 0x00;
            bs.add(f.data(), FRAME_BITS);
        }

        const struct reception rx = receive(receiveSide(bs.modulate(), CLEAN));
        REQUIRE(rx.headers.size() == 1);
        REQUIRE(rx.lost);
        REQUIRE(rx.frames == (Demodulator::FIRST_SYNC_FRAMES + 1));
    }
}

TEST_CASE("D-STAR modem stays quiet on noise", "[dstar][modem]")
{
    std::vector<int16_t> noise(10 * Demodulator::RX_SAMPLE_RATE);
    uint32_t seed = 99;
    for (auto &s : noise)
        s = static_cast<int16_t>(4000.0 * gaussian(seed));

    const struct reception rx = receive(noise);
    REQUIRE(rx.headers.empty());
    REQUIRE(rx.end == false);
}

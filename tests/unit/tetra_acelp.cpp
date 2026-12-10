/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>

extern "C" {
#include <openacelp.h>
}

/*
 * OpenACELP is built with a patch that makes its encoder cheaper. The patch
 * must not change a bit of what the encoder produces: the numbers below are
 * those of the encoder without it.
 */

static constexpr uint32_t FNV_BASIS = 2166136261u;
static constexpr uint32_t FNV_PRIME = 16777619u;
static constexpr size_t FRAMES = 60;

// Kinds of signal
enum class Signal : uint8_t {
    VOICED,  ///< Decaying pulses at a pitch that wanders.
    NOISY,   ///< The same in noise.
    NOISE,   ///< Loud noise alone.
    GAPS,    ///< Pulses with gaps of silence.
    SQUARE,  ///< A square wave at full scale.
    SILENCE, ///< Nothing.
};

struct corpus {
    Signal signal; ///< What is encoded.
    uint8_t pitch; ///< Shortest period of the pulses, in samples.
    uint32_t bits; ///< Hash of the encoded frames.
};

static constexpr struct corpus CORPORA[] = {
    { Signal::VOICED, 40, 0xB0D2BD83 },  { Signal::VOICED, 57, 0x0947E1DE },
    { Signal::VOICED, 121, 0x0040BFF8 }, { Signal::NOISY, 53, 0xEF20390A },
    { Signal::NOISY, 92, 0x521EB78F },   { Signal::NOISE, 0, 0x6B4EBD1A },
    { Signal::GAPS, 66, 0x50480B99 },    { Signal::SQUARE, 0, 0x9B90BEBB },
    { Signal::SILENCE, 0, 0x11BA97C5 },
};

static uint32_t randomState;

static uint32_t random32()
{
    randomState ^= randomState << 13;
    randomState ^= randomState >> 17;
    randomState ^= randomState << 5;
    return randomState;
}

static int16_t sample(const struct corpus &corpus, const int32_t n)
{
    int32_t value = 0;

    if ((corpus.signal == Signal::VOICED) || (corpus.signal == Signal::NOISY)
        || (corpus.signal == Signal::GAPS)) {
        const int32_t period = corpus.pitch + ((n / 4000) % 7);
        const int32_t phase = n % period;
        if (phase < 12)
            value = (9000 - (700 * phase)) * (((phase & 1) != 0) ? -1 : 1);
        value += ((n * 37) % 400) - 200;
    }

    switch (corpus.signal) {
        case Signal::NOISY:
            value += static_cast<int32_t>(random32() % 4001) - 2000;
            break;
        case Signal::NOISE:
            value = static_cast<int32_t>(random32() % 60001) - 30000;
            break;
        case Signal::GAPS:
            if (((n / 2000) & 1) != 0)
                value = 0;
            break;
        case Signal::SQUARE:
            value = ((n & 64) != 0) ? INT16_MAX : INT16_MIN;
            break;
        default:
            break;
    }

    return static_cast<int16_t>(value);
}

static uint32_t encode(const struct corpus &corpus)
{
    auto encoder = std::make_unique<oa_enc_t>();
    oa_enc_init(encoder.get(), &oa_tables_tetra);
    randomState = 12345;

    uint32_t hash = FNV_BASIS;
    for (size_t frame = 0; frame < FRAMES; frame++) {
        int16_t pcm[OA_FRAME_SAMPLES];
        uint8_t bits[OA_FRAME_BITS];

        for (size_t i = 0; i < OA_FRAME_SAMPLES; i++)
            pcm[i] = sample(
                corpus, static_cast<int32_t>((frame * OA_FRAME_SAMPLES) + i));
        oa_enc_frame(encoder.get(), pcm, bits);
        for (size_t i = 0; i < OA_FRAME_BITS; i++)
            hash = (hash ^ bits[i]) * FNV_PRIME;
    }

    return hash;
}

TEST_CASE("TETRA speech encoder gives the bits of the unpatched one",
          "[tetra][acelp]")
{
    for (const struct corpus &corpus : CORPORA) {
        CAPTURE(static_cast<unsigned>(corpus.signal),
                static_cast<unsigned>(corpus.pitch));
        REQUIRE(encode(corpus) == corpus.bits);
    }
}

/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>

#include "TetraVoice.hpp"
#include "core/utils.h"

constexpr size_t TetraVoice::FRAME_SAMPLES;
constexpr size_t TetraVoice::FRAME_BITS;
constexpr uint32_t TetraVoice::SAMPLE_RATE;

// The formants of five vowels of a man's voice, in Hz: G. E. Peterson and
// H. L. Barney, "Control methods used in a study of the vowels", JASA 24
// (1952), table II
struct vowel {
    uint16_t formant[3]; ///< F1 to F3.
};

static constexpr struct vowel VOWELS[] = {
    { { 730, 1090, 2440 } }, // /a/
    { { 270, 2290, 3010 } }, // /i/
    { { 300, 870, 2240 } },  // /u/
    { { 530, 1840, 2480 } }, // /e/
    { { 570, 840, 2410 } },  // /o/
};

static constexpr double PI = 3.14159265358979323846;
static constexpr double BANDWIDTH[3] = { 90.0, 110.0, 170.0 }; // Hz
static constexpr size_t SYLLABLES = 10;
static constexpr size_t SYLLABLE_SAMPLES = 1920;               // 240 ms
static constexpr size_t PAUSE_SAMPLES = 480;                   // 60 ms
static constexpr size_t RAMP_SAMPLES = 320;                    // 40 ms each end
static constexpr double PITCH_TOP = 150.0;  // Hz, first syllable
static constexpr double PITCH_STEP = 8.0;   // lower each syllable
static constexpr double PITCH_GLIDE = 30.0; // fall over a syllable
static constexpr double GLOTTAL_POLE = 0.9; // of each low pass
static constexpr double PEAK = 12000.0;     // of the voice

// WAV header fields: the RIFF and fmt chunks of a PCM file
static constexpr size_t RIFF_HEADER = 12;
static constexpr size_t CHUNK_HEADER = 8;
static constexpr size_t FMT_SIZE = 16;
static constexpr uint16_t WAV_PCM = 1;
static constexpr uint16_t BITS = 16;

static uint32_t little(const uint8_t *bytes, const size_t size)
{
    uint32_t value = 0;
    for (size_t i = 0; i < size; i++)
        value |= static_cast<uint32_t>(bytes[i]) << (8 * i);

    return value;
}

/**
 * Two pole resonator of D. H. Klatt, "Software for a cascade/parallel
 * formant synthesizer", JASA 67 (1980), equations 1 to 3.
 */
struct resonator {
    double a;  ///< Gain.
    double b;  ///< First feedback.
    double c;  ///< Second feedback.
    double y1; ///< Last output.
    double y2; ///< Output before it.
};

static void tune(struct resonator &r, const double hz, const double width)
{
    const double rate = TetraVoice::SAMPLE_RATE;
    r.c = -std::exp(-2.0 * PI * width / rate);
    r.b = 2.0 * std::exp(-PI * width / rate) * std::cos(2.0 * PI * hz / rate);
    r.a = 1.0 - r.b - r.c;
}

static double resonate(struct resonator &r, const double x)
{
    const double y = (r.a * x) + (r.b * r.y1) + (r.c * r.y2);
    r.y2 = r.y1;
    r.y1 = y;

    return y;
}

TetraVoice::TetraVoice() : encoder(std::make_unique<oa_enc_t>()), position(0)
{
    oa_enc_init(encoder.get(), &oa_tables_tetra);
    synthesize();
}

TetraVoice::~TetraVoice()
{
}

int TetraVoice::load(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (file == nullptr)
        return -EIO;

    // A WAV file starts with its RIFF header, anything else is samples
    uint8_t header[RIFF_HEADER];
    const size_t got = fread(header, 1, sizeof(header), file);
    std::vector<int16_t> samples;
    int ret = 0;
    if ((got == sizeof(header)) && (memcmp(header, "RIFF", 4) == 0)
        && (memcmp(&header[8], "WAVE", 4) == 0)) {
        ret = readWav(file, samples);
    } else {
        rewind(file);
        int16_t block[FRAME_SAMPLES];
        size_t n;
        while ((n = fread(block, sizeof(int16_t), FRAME_SAMPLES, file)) > 0)
            samples.insert(samples.end(), block, block + n);
    }
    fclose(file);

    samples.resize(samples.size() - (samples.size() % FRAME_SAMPLES));
    if ((ret == 0) && samples.empty())
        ret = -EINVAL;
    if (ret != 0)
        return ret;

    audio.swap(samples);
    position = 0;
    return 0;
}

void TetraVoice::encode(uint8_t bits[FRAME_BITS])
{
    oa_enc_frame(encoder.get(), &audio[position], bits);
    position = (position + FRAME_SAMPLES) % audio.size();
}

void TetraVoice::synthesize()
{
    std::vector<double> voice;
    double phase = 0.0;
    double glottis[2] = { 0.0, 0.0 };
    double last = 0.0;
    struct resonator tract[3] = {};

    for (size_t s = 0; s < SYLLABLES; s++) {
        const struct vowel &v = VOWELS[s % ARRAY_SIZE(VOWELS)];
        for (size_t f = 0; f < 3; f++)
            tune(tract[f], v.formant[f], BANDWIDTH[f]);

        const double top = PITCH_TOP - (PITCH_STEP * (s % 5));
        for (size_t n = 0; n < (SYLLABLE_SAMPLES + PAUSE_SAMPLES); n++) {
            const bool voiced = (n < SYLLABLE_SAMPLES);
            const double pitch = top - (PITCH_GLIDE * n / SYLLABLE_SAMPLES);

            // A pulse at each period, rounded by two low passes
            phase += pitch / SAMPLE_RATE;
            double x = 0.0;
            if (phase >= 1.0) {
                phase -= 1.0;
                x = voiced ? 1.0 : 0.0;
            }
            for (double &g : glottis) {
                g = (GLOTTAL_POLE * g) + ((1.0 - GLOTTAL_POLE) * x);
                x = g;
            }

            for (struct resonator &r : tract)
                x = resonate(r, x);

            // Radiation from the lips: a difference
            const double y = x - last;
            last = x;

            double gain = 0.0;
            if (voiced) {
                const size_t edge = std::min(n, SYLLABLE_SAMPLES - 1 - n);
                gain = 1.0;
                if (edge < RAMP_SAMPLES)
                    gain = 0.5 - (0.5 * std::cos(PI * edge / RAMP_SAMPLES));
            }
            voice.push_back(gain * y);
        }
    }

    double peak = 0.0;
    for (const double x : voice)
        peak = std::max(peak, std::fabs(x));

    audio.clear();
    for (const double x : voice)
        audio.push_back(static_cast<int16_t>(std::lround(x * PEAK / peak)));
    position = 0;
}

int TetraVoice::readWav(FILE *file, std::vector<int16_t> &samples)
{
    bool format = false;
    uint8_t chunk[CHUNK_HEADER];

    while (fread(chunk, 1, sizeof(chunk), file) == sizeof(chunk)) {
        const uint32_t size = little(&chunk[4], 4);

        if (memcmp(chunk, "fmt ", 4) == 0) {
            uint8_t fmt[FMT_SIZE];
            if ((size < FMT_SIZE)
                || (fread(fmt, 1, FMT_SIZE, file) != FMT_SIZE))
                return -EINVAL;

            format = (little(&fmt[0], 2) == WAV_PCM)
                  && (little(&fmt[2], 2) == 1)
                  && (little(&fmt[4], 4) == SAMPLE_RATE)
                  && (little(&fmt[14], 2) == BITS);
            if (format == false)
                return -EINVAL;

            fseek(file, (size - FMT_SIZE) + (size % 2), SEEK_CUR);
        } else if (memcmp(chunk, "data", 4) == 0) {
            if (format == false)
                return -EINVAL;

            samples.resize(size / sizeof(int16_t));
            const size_t got = fread(samples.data(), sizeof(int16_t),
                                     samples.size(), file);
            samples.resize(got);
            return 0;
        } else {
            fseek(file, size + (size % 2), SEEK_CUR);
        }
    }

    return -EINVAL;
}

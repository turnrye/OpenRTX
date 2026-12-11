/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Write the baseband of a D-STAR transmission carrying voice frames coded
 * beforehand: preamble, header, the frames with the slow data of a text
 * message, end. The frames come from a file of AMBE 3600x2400 voice fields,
 * nine bytes each in air order, after an optional "AMBE" magic: the format
 * of ircDDBGateway's announcement files. Without a file, synthetic frames
 * of speech are sent, whose fields are made up and which decode to a buzz.
 *
 * The baseband is the modulator's, 16 bit at 48 kHz: what the emulator's
 * D-STAR transmitter writes to /tmp/dstar_output.raw, and what a signal
 * generator modulates. At 24 kHz it is what the emulator's receiver reads
 * from /tmp/baseband.raw: scripts/dstar_emu_check.py.
 */

#include <getopt.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "protocols/DSTAR/Constants.hpp"
#include "protocols/DSTAR/FrameEncoder.hpp"
#include "protocols/DSTAR/Header.hpp"
#include "protocols/DSTAR/Modulator.hpp"
#include "protocols/DSTAR/VoiceFrame.hpp"

using namespace DStar;

/// Magic at the start of an ircDDBGateway voice file.
static constexpr char AMBE_MAGIC[] = "AMBE";
static constexpr size_t AMBE_MAGIC_SIZE = 4;

/// Sample rates of the baseband: the modulator's, and the receiver's.
static constexpr uint32_t TX_RATE = 48000;
static constexpr uint32_t RX_RATE = 24000;

/// Frames of synthetic speech without a file: two seconds.
static constexpr size_t SYNTHETIC_FRAMES = 100;

/// Silence around the transmission, in samples at 48 kHz: 200 ms.
static constexpr size_t IDLE_SAMPLES = 9600;

struct options {
    const char *input;   ///< File of voice fields, or NULL.
    const char *output;  ///< File to write.
    const char *my;      ///< Callsign of the station.
    const char *message; ///< Text message of the slow data.
    uint32_t rate;       ///< Sample rate of the output.
    unsigned repeat;     ///< Times the frames are sent.
};

static void printHelp()
{
    puts("Usage: dstar_signal [options] <output.raw>");
    puts("  -a <file>    voice fields to send: 9 bytes each, after an");
    puts("               optional \"AMBE\" magic (default: 100 frames of");
    puts("               synthetic speech)");
    puts("  -n <count>   times the frames are sent, default 1");
    puts("  -m <call>    MY callsign, default N0CALL");
    puts("  -t <text>    text message, default \"OpenRTX voice\"");
    puts("  -r <Hz>      sample rate, 48000 (default) or 24000");
    puts("  -h           this help");
}

static void collect(const int16_t *samples, size_t count, void *context)
{
    auto &out = *static_cast<std::vector<int16_t> *>(context);
    out.insert(out.end(), samples, samples + count);
}

/**
 * Read a file of voice fields.
 *
 * @return 0 on success, a negative value otherwise.
 */
static int readFrames(const char *path, std::vector<uint8_t> &frames)
{
    FILE *in = fopen(path, "rb");
    if (in == NULL) {
        puts("Error: cannot open the voice file");
        return -1;
    }

    std::array<uint8_t, VOICE_SIZE> frame;
    size_t n = fread(frame.data(), 1, AMBE_MAGIC_SIZE, in);
    if ((n == AMBE_MAGIC_SIZE)
        && (memcmp(frame.data(), AMBE_MAGIC, AMBE_MAGIC_SIZE) == 0))
        n = 0;

    // Without the magic, its bytes start the first frame
    while (fread(frame.data() + n, 1, VOICE_SIZE - n, in) == (VOICE_SIZE - n)) {
        frames.insert(frames.end(), frame.begin(), frame.end());
        n = 0;
    }

    fclose(in);
    if (frames.empty()) {
        puts("Error: no voice frame in the file");
        return -1;
    }

    return 0;
}

/**
 * Make frames of speech whose fields walk through their ranges.
 */
static void syntheticFrames(std::vector<uint8_t> &frames)
{
    for (size_t i = 0; i < SYNTHETIC_FRAMES; i++) {
        const std::array<uint16_t, VoiceFrame::FIELDS> fields = {
            static_cast<uint16_t>(40 + (i % 40)),
            static_cast<uint16_t>(i % 16),
            static_cast<uint16_t>(32 + (i % 24)),
            static_cast<uint16_t>((i * 7) % 512),
            static_cast<uint16_t>((i * 3) % 128),
            static_cast<uint16_t>(i % 16),
            static_cast<uint16_t>((i + 5) % 16),
            static_cast<uint16_t>((i + 9) % 16),
            static_cast<uint16_t>((i * 2) % 16),
        };
        std::array<uint8_t, VOICE_SIZE> frame;
        VoiceFrame::pack(fields, frame.data());
        frames.insert(frames.end(), frame.begin(), frame.end());
    }
}

static std::vector<int16_t> modulate(const options &opts,
                                     const std::vector<uint8_t> &frames)
{
    Header h;
    h.setRpt2("DIRECT");
    h.setRpt1("DIRECT");
    h.setUr("CQCQCQ");
    h.setMy(opts.my);
    h.setSuffix("RTX");
    h.updateCrc();

    FrameEncoder enc;
    codedHeader_t coded;
    enc.setMessage(opts.message);
    enc.encodeHeader(h, coded);

    std::vector<int16_t> wire(IDLE_SAMPLES, 0);
    Modulator mod;
    mod.init();
    mod.setSampleSink(collect, &wire);
    mod.start();
    mod.sendPreamble();
    mod.sendHeader(coded);
    for (unsigned r = 0; r < opts.repeat; r++) {
        for (size_t i = 0; i < frames.size(); i += VOICE_SIZE) {
            frame_t f;
            enc.encodeFrame(&frames[i], f);
            mod.sendFrame(f);
        }
    }
    mod.sendEnd();
    mod.stop();
    mod.terminate();
    wire.insert(wire.end(), IDLE_SAMPLES, 0);

    return wire;
}

static int parseOptions(int argc, char *argv[], options &opts)
{
    opts = { NULL, NULL, "N0CALL", "OpenRTX voice", TX_RATE, 1 };

    int c;
    while ((c = getopt(argc, argv, "a:n:m:t:r:h")) != -1) {
        switch (c) {
            case 'a':
                opts.input = optarg;
                break;
            case 'n':
                opts.repeat = static_cast<unsigned>(atoi(optarg));
                break;
            case 'm':
                opts.my = optarg;
                break;
            case 't':
                opts.message = optarg;
                break;
            case 'r':
                opts.rate = static_cast<uint32_t>(atoi(optarg));
                break;
            default:
                printHelp();
                return -1;
        }
    }

    if (optind != (argc - 1)) {
        printHelp();
        return -1;
    }

    if (((opts.rate != TX_RATE) && (opts.rate != RX_RATE))
        || (opts.repeat == 0)) {
        puts("Error: bad sample rate or repeat count");
        return -1;
    }

    opts.output = argv[optind];
    return 0;
}

int main(int argc, char *argv[])
{
    options opts;
    if (parseOptions(argc, argv, opts) < 0)
        return -1;

    std::vector<uint8_t> frames;
    if (opts.input == NULL)
        syntheticFrames(frames);
    else if (readFrames(opts.input, frames) < 0)
        return -1;

    std::vector<int16_t> wire = modulate(opts, frames);

    // The modulator's output is band limited well below 12 kHz: the
    // receiver's rate is every other sample
    const size_t step = TX_RATE / opts.rate;
    std::vector<int16_t> out;
    for (size_t i = 0; i < wire.size(); i += step)
        out.push_back(wire[i]);

    FILE *file = fopen(opts.output, "wb");
    if (file == NULL) {
        puts("Error: cannot open the output file");
        return -1;
    }

    const size_t written = fwrite(out.data(), sizeof(int16_t), out.size(),
                                  file);
    fclose(file);
    if (written != out.size()) {
        puts("Error: cannot write the output file");
        return -1;
    }

    printf("%zu voice frames, %zu samples at %u Hz\n",
           (frames.size() / VOICE_SIZE) * opts.repeat, out.size(),
           static_cast<unsigned>(opts.rate));
    return 0;
}

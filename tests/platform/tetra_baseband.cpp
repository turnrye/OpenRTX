/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Write the baseband a CS7000-PLUS would give the TETRA receiver for a
 * synthetic signal, or with -R c62 a model of a C62, as the Linux emulator
 * reads it from /tmp/baseband.raw:
 * 48 kHz, 16 bit. The signals are those of the unit tests: a trunked cell
 * with two messages and a group call on a traffic channel, or libtetra's
 * direct mode scenario. With -B the bits of the trunked signal are written
 * in place of the baseband, for a signal generator to modulate on the main
 * carrier and on the one of the call at once: scripts/tetra_hackrf_signal.py.
 * The speech of the trunked call is a voice made by TetraVoice, or a file
 * given with -a; -P writes it as OpenACELP decodes the frames sent, the
 * audio a receiver that heard every frame plays.
 */

#include <getopt.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "DqpskChannel.hpp"
#include "TetraRecords.hpp"
#include "TetraSignal.hpp"
#include "TetraVoice.hpp"

static constexpr uint16_t MCC = 901;
static constexpr uint16_t MNC = 9999;
static constexpr uint8_t COLOUR = 5;
static constexpr uint16_t MAIN_CARRIER = 3700;
static constexpr uint16_t CALL_CARRIER = 3705;
static constexpr uint32_t OUR_ISSI = 1001;
static constexpr uint32_t OUR_GROUP = 5000;
static constexpr uint32_t CALLER = 2002;
static constexpr uint16_t CALL_ID = 321;
static constexpr uint8_t MARKER = 9;
static constexpr uint16_t STATUS = 32770;
static constexpr size_t MULTIFRAME_SLOTS = 4 * 18;
static constexpr size_t SLOT_SYMBOLS = 255;
static constexpr size_t BURST_START = 17;
static constexpr size_t LEAD_SYMBOLS = 18000;
static constexpr int MAX_ENDINGS = 6; // N.253 of EN 300 392-2: 5 repeats

struct options {
    const struct dqpskFrontEnd *frontEnd; ///< Receive path of the radio.
    const char *output;                   ///< File to write.
    double esN0;          ///< Symbol energy over noise density, dB.
    double carrierHz;     ///< Carrier offset.
    double biasHz;        ///< Discriminator bias.
    unsigned multiframes; ///< Length of the trunked call.
    bool direct;          ///< Direct mode scenario.
    uint32_t frequency;   ///< Main carrier of the cell, Hz, or zero.
    uint16_t distance;    ///< Carriers from the main one to the call's.
    bool repeat;          ///< The set-up is repeated during the call.
    bool noStatus;        ///< The cell sends the text without the status.
    uint8_t endings;      ///< Times the end of the call is sent.
    const char *speech;   ///< Audio of the call, or the voice made here.
    const char *decoded;  ///< File for the decode of the frames sent.
};

static constexpr uint32_t BAND_HZ = 100000000;
static constexpr uint32_t CARRIER_HZ = 25000;

static void printHelp()
{
    puts("Usage: tetra_baseband [options] <output.raw>");
    puts("  -m <mode>    tmo (default) or dmo");
    puts("  -e <dB>      Es/N0, default 20");
    puts("  -c <Hz>      carrier offset, default 0");
    puts("  -b <Hz>      discriminator bias, default 0");
    puts("  -R <radio>   receive path: cs7000p (default), or c62, a model");
    puts("               of the BK4819's wide path");
    puts("  -n <count>   multiframes of traffic in the trunked call, "
         "default 4");
    puts("  -B           write the bits of the trunked signal, one in a byte,");
    puts("               in place of the baseband");
    puts("  -f <Hz>      main carrier of the trunked cell, a multiple of");
    puts("               25 kHz (default: carrier 3700 of the 300 MHz band,");
    puts("               392.5125 MHz)");
    puts("  -d <count>   carriers from the main one up to the one of the");
    puts("               call, default 5");
    puts("  -l           repeat the set-up in every multiframe of the call,");
    puts("               for a station that comes late");
    puts("  -S           the trunked cell sends no status, only the text:");
    puts("               a status sent again is a new one, a text is not");
    puts("  -r <count>   send the end of the trunked call, D-TX CEASED and");
    puts("               D-RELEASE, this many times, 1 (default) to 6");
    puts("  -a <file>    speech of the trunked call: 16 bit mono at 8 kHz,");
    puts("               raw or WAV, looped (default: a voice made here)");
    puts("  -P <file>    write the speech frames of the call as OpenACELP");
    puts("               decodes them, 16 bit mono at 8 kHz");
    puts("  -I <file>    take the bits of a trunked signal that -B wrote,");
    puts("               instead of making one");
    puts("  -t <file>    take the signal the emulator transmitted, from its");
    puts("               /tmp/tetra_output.raw, instead of making one");
    puts("  -k           with -t: a keyed transmitter, which does not");
    puts("               follow the amplitude of the signal");
    puts("  -h           this help");
}

/**
 * Write what OpenACELP decodes of the frames, all of them good.
 *
 * @param path: file to write.
 * @param frames: the frames one after the other, one bit per element.
 * @return true if the file was written.
 */
static bool decode(const char *path, const std::vector<uint8_t> &frames)
{
    FILE *out = fopen(path, "wb");
    if (out == nullptr)
        return false;

    oa_dec_t decoder;
    oa_dec_init(&decoder, &oa_tables_tetra);
    int16_t pcm[TetraVoice::FRAME_SAMPLES];
    for (size_t at = 0; at < frames.size(); at += TetraVoice::FRAME_BITS) {
        oa_dec_frame(&decoder, &frames[at], 0, pcm);
        fwrite(pcm, sizeof(int16_t), TetraVoice::FRAME_SAMPLES, out);
    }
    fclose(out);

    return true;
}

static std::vector<uint8_t> trunked(const struct options &opts,
                                    TetraVoice &voice)
{
    const unsigned multiframes = opts.multiframes;
    uint16_t mainCarrier = MAIN_CARRIER;
    if (opts.frequency != 0)
        mainCarrier =
            static_cast<uint16_t>((opts.frequency % BAND_HZ) / CARRIER_HZ);
    const uint16_t callCarrier = mainCarrier + opts.distance;

    TetraDownlink cell(MCC, MNC, COLOUR, mainCarrier);
    if (opts.frequency != 0)
        cell.setBand(static_cast<uint8_t>(opts.frequency / BAND_HZ), 0);

    cell.run(MULTIFRAME_SLOTS * 3);
    cell.sdsText(OUR_ISSI, CALLER, "Hello TETRA");
    if (opts.noStatus == false)
        cell.sdsStatus(OUR_ISSI, CALLER, STATUS);
    cell.run(MULTIFRAME_SLOTS * 2);
    cell.setup(OUR_GROUP, CALLER, true, CALL_ID, callCarrier, 2, MARKER);
    cell.run(4 * 2);

    uint8_t frame[TetraDownlink::SPEECH_BITS];
    std::vector<uint8_t> sent;
    for (uint32_t i = 0; i < (multiframes * 34); i++) {
        voice.encode(frame);
        cell.speech(frame);
        sent.insert(sent.end(), frame, frame + sizeof(frame));
    }
    if ((opts.decoded != nullptr) && (decode(opts.decoded, sent) == false))
        puts("Error: cannot write the decoded speech");
    cell.traffic(2, MARKER);
    for (unsigned i = 0; i < multiframes; i++) {
        if (opts.repeat && (i != 0))
            cell.setup(OUR_GROUP, CALLER, true, CALL_ID, callCarrier, 2,
                       MARKER);
        cell.run(MULTIFRAME_SLOTS);
    }
    cell.traffic(0, 0);
    cell.endCall(OUR_GROUP, CALL_ID, opts.endings);
    cell.run(MULTIFRAME_SLOTS * 3);

    return cell.take();
}

static void direct(DqpskChannel &channel)
{
    channel.idle(LEAD_SYMBOLS);
    for (const auto &slot : TetraDirect::reference(1)) {
        if (slot.bits.empty()) {
            channel.idle(SLOT_SYMBOLS);
            continue;
        }

        channel.idle(BURST_START);
        channel.transmit(slot.bits);
        channel.idle(SLOT_SYMBOLS - BURST_START
                     - (TetraDirect::BURST_BITS / 2));
    }
    channel.idle(LEAD_SYMBOLS);
}

/**
 * Put what the emulator transmitted on the channel: its bursts, each where
 * its slot starts, for each sample at 48 kHz the frequency in Hz, as a
 * frequency modulator takes it, and the amplitude of the signal.
 *
 * @param channel: channel to transmit on.
 * @param path: file of bursts the emulator wrote.
 * @param keyed: the transmitter is keyed and ignores the amplitude.
 * @return true if the file held bursts.
 */
static bool transmitted(DqpskChannel &channel, const char *path,
                        const bool keyed)
{
    static constexpr double PI = 3.14159265358979323846;
    static constexpr uint32_t RATE = 48000;
    static constexpr int16_t TOP = 16384;        // amplitude of a lone symbol
    static constexpr int16_t KEYED_ABOVE = 1024; // carrier on above this
    static constexpr size_t LEAD = 9000;         // symbols of silence before

    TetraRecords records(path);
    std::vector<TetraRecords::Burst> bursts;
    if ((records.read(bursts) == false) || bursts.empty())
        return false;

    // From the first slot sent to the end of the last
    const uint32_t first = bursts.front().start;
    const size_t length = (bursts.back().start - first)
                        + bursts.back().hertz.size();
    std::vector<int16_t> i(length, 0);
    std::vector<int16_t> q(length, 0);
    for (const TetraRecords::Burst &burst : bursts) {
        const size_t at = burst.start - first;
        double phase = 0.0;
        for (size_t n = 0; n < burst.hertz.size(); n++) {
            double size = burst.amplitude[n];
            if (keyed)
                size = (burst.amplitude[n] > KEYED_ABOVE) ? TOP : 0.0;
            phase += 2.0 * PI * burst.hertz[n] / RATE;
            i[at + n] =
                static_cast<int16_t>(std::lround(size * std::cos(phase)));
            q[at + n] =
                static_cast<int16_t>(std::lround(size * std::sin(phase)));
        }
    }

    channel.idle(LEAD);
    channel.inject(i.data(), q.data(), i.size(), TOP, RATE);
    channel.idle(LEAD);
    return true;
}

/**
 * Read the bits of a signal, one in a byte, as -B writes them.
 *
 * @param path: file to read.
 * @param bits: the bits.
 * @return true if the file held whole symbols.
 */
static bool readBits(const char *path, std::vector<uint8_t> &bits)
{
    FILE *in = fopen(path, "rb");
    if (in == nullptr)
        return false;

    uint8_t block[4096];
    size_t n;
    while ((n = fread(block, 1, sizeof(block), in)) > 0)
        bits.insert(bits.end(), block, block + n);
    fclose(in);

    return (bits.empty() == false) && ((bits.size() % 2) == 0);
}

int main(int argc, char *argv[])
{
    struct options opts = {};
    opts.esN0 = 20.0;
    opts.frontEnd = &DqpskChannel::FRONT_AK2365A;
    opts.multiframes = 4;
    opts.endings = 1;
    opts.distance = CALL_CARRIER - MAIN_CARRIER;
    bool bits = false;
    const char *sent = nullptr;
    const char *given = nullptr;
    bool keyed = false;
    int opt;

    while ((opt = getopt(argc, argv, "m:e:c:b:R:n:t:kBf:d:lSr:a:P:I:h"))
           != -1) {
        switch (opt) {
            case 't':
                sent = optarg;
                break;
            case 'k':
                keyed = true;
                break;
            case 'B':
                bits = true;
                break;
            case 'f':
                opts.frequency = static_cast<uint32_t>(atol(optarg));
                break;
            case 'd':
                opts.distance = static_cast<uint16_t>(atoi(optarg));
                break;
            case 'l':
                opts.repeat = true;
                break;
            case 'S':
                opts.noStatus = true;
                break;
            case 'r': {
                const int endings = atoi(optarg);
                if ((endings < 1) || (endings > MAX_ENDINGS)) {
                    puts("Error: the end of the call is sent 1 to 6 times");
                    return -1;
                }
                opts.endings = static_cast<uint8_t>(endings);
                break;
            }
            case 'a':
                opts.speech = optarg;
                break;
            case 'P':
                opts.decoded = optarg;
                break;
            case 'I':
                given = optarg;
                break;
            case 'm':
                opts.direct = (strcmp(optarg, "dmo") == 0);
                break;
            case 'e':
                opts.esN0 = atof(optarg);
                break;
            case 'c':
                opts.carrierHz = atof(optarg);
                break;
            case 'R':
                if (strcmp(optarg, "c62") == 0) {
                    opts.frontEnd = &DqpskChannel::FRONT_BK4819;
                } else if (strcmp(optarg, "cs7000p") != 0) {
                    puts("Error: the receive path is cs7000p or c62");
                    return -1;
                }
                break;
            case 'b':
                opts.biasHz = atof(optarg);
                break;
            case 'n':
                opts.multiframes = static_cast<unsigned>(atoi(optarg));
                break;
            case 'h':
                printHelp();
                return 0;
            default:
                printHelp();
                return -1;
        }
    }

    if (optind >= argc) {
        puts("Error: no output file given");
        return -1;
    }
    opts.output = argv[optind];

    if ((opts.frequency % CARRIER_HZ) != 0) {
        puts("Error: the main carrier is not a multiple of 25 kHz");
        return -1;
    }

    TetraVoice voice;
    if ((opts.speech != nullptr) && (voice.load(opts.speech) != 0)) {
        puts("Error: the speech is not 16 bit mono at 8 kHz");
        return -1;
    }

    std::vector<uint8_t> signal;
    if (given != nullptr) {
        if (readBits(given, signal) == false) {
            puts("Error: cannot read the bits");
            return -1;
        }
    } else if ((opts.direct == false) && (sent == nullptr)) {
        signal = trunked(opts, voice);
    }

    if (bits) {
        if (opts.direct || (sent != nullptr)) {
            puts("Error: only the trunked signal is written as bits");
            return -1;
        }

        FILE *out = fopen(opts.output, "wb");
        if (out == nullptr) {
            puts("Error: cannot open the output file");
            return -1;
        }

        fwrite(signal.data(), 1, signal.size(), out);
        fclose(out);
        printf("%zu bits, %.1f s\n", signal.size(),
               signal.size() / (2.0 * DqpskChannel::SYMBOL_RATE));
        return 0;
    }

    struct dqpskChannelSetup setup = DqpskChannel::clean(*opts.frontEnd);
    setup.esN0 = opts.esN0;
    setup.noise = true;
    setup.carrierHz = opts.carrierHz;
    setup.biasHz = opts.biasHz;

    DqpskChannel channel(setup);
    if (sent != nullptr) {
        if (transmitted(channel, sent, keyed) == false) {
            puts("Error: nothing to read in the transmitted signal");
            return -1;
        }
    } else if (opts.direct)
        direct(channel);
    else
        channel.transmit(signal);

    std::vector<int16_t> samples = channel.samples();
    FILE *out = fopen(opts.output, "wb");
    if (out == nullptr) {
        puts("Error: cannot open the output file");
        return -1;
    }

    fwrite(samples.data(), sizeof(int16_t), samples.size(), out);
    fclose(out);
    printf("%zu samples, %.1f s\n", samples.size(),
           samples.size() / static_cast<double>(DqpskChannel::OUTPUT_RATE));

    return 0;
}

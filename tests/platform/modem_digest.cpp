/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Run the M17 and P25 demodulators over a fixed set of test vectors and
 * print, per vector, a digest of everything they deliver: every frame with
 * its soft bits, the P25 unit fields, and the sample index of every lock
 * change. Two builds printing the same digests demodulate the vectors bit
 * for bit the same, which is how a refactoring of the receive chain is
 * proved to change nothing. The time spent in the demodulator is printed
 * too, for a speed comparison on the host.
 *
 * usage: modem_digest [-m m17|p25] [-r repeats] [-h]
 */

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <getopt.h>
#include <string>
#include <vector>

#include "M17Signal.hpp"
#include "NoisyChannel.hpp"
#include "protocols/M17/Demodulator.hpp"
#include "protocols/P25/DataTrellis.hpp"
#include "protocols/P25/PacketFramer.hpp"
#include "protocols/P25/PduHeader.hpp"
#include "protocols/P25/modem/Constants.hpp"
#include "protocols/P25/modem/DataUnit.hpp"
#include "protocols/P25/modem/Demodulator.hpp"
#include "protocols/P25/modem/Modulator.hpp"
#include "protocols/P25/modem/Nid.hpp"
#include "protocols/P25/modem/Trellis.hpp"
#include "protocols/DSTAR/Demodulator.hpp"
#include "protocols/DSTAR/FrameEncoder.hpp"
#include "protocols/DSTAR/Header.hpp"
#include "protocols/DSTAR/Modulator.hpp"
#include "P25CqpskSignal.hpp"

using namespace M17Signal;

static constexpr uint32_t RX_RATE = 24000; ///< Demodulator input rate, Hz.
static constexpr size_t P25_PDU_NID_SLOTS =
    57; ///< Unit slots before a PDU's header block.

/* Where -w writes the basebands. */
static FILE *dumpFile = nullptr;

/**
 * FNV-1a, 64 bit.
 */
struct Digest {
    uint64_t hash = 0xCBF29CE484222325ULL;

    void add(const void *data, const size_t len)
    {
        const uint8_t *bytes = static_cast<const uint8_t *>(data);
        for (size_t i = 0; i < len; i++) {
            hash ^= bytes[i];
            hash *= 0x100000001B3ULL;
        }
    }

    template <typename T>
    void add(const T &value)
    {
        add(&value, sizeof(value));
    }
};

/**
 * What a demodulator delivered over one vector.
 */
struct Result {
    Digest digest;
    uint32_t frames = 0;
    uint32_t locks = 0;
    double seconds = 0.0;
};

static void printHelp()
{
    puts("Print digests of the M17, P25 (C4FM and CQPSK) and D-STAR");
    puts("demodulator outputs over fixed");
    puts("test vectors, to compare two builds bit for bit.");
    puts("Usage: modem_digest [OPTIONS]...");
    puts("Options:");
    puts("-m\t Mode to run: m17, p25, cqpsk or dstar (default: all)");
    puts("-r\t Repeat each vector this many times, for timing (default: 1)");
    puts("-w\t Append every baseband run, 24 kHz int16, to this file");
    puts("-h\t Print this help");
}

/**
 * Take every other sample of a 48 kHz baseband.
 */
static std::vector<int16_t> decimate(const std::vector<int16_t> &in,
                                     const size_t phase)
{
    std::vector<int16_t> out;
    out.reserve(in.size() / 2);
    for (size_t i = phase; i < in.size(); i += 2)
        out.push_back(in[i]);
    return out;
}

static std::vector<int16_t> readRaw(const char *path)
{
    std::vector<int16_t> samples;
    FILE *file = std::fopen(path, "rb");
    if (file == nullptr)
        return samples;

    int16_t chunk[4096];
    size_t len;
    while ((len = std::fread(chunk, sizeof(int16_t), 4096, file)) > 0)
        samples.insert(samples.end(), chunk, chunk + len);

    std::fclose(file);
    return samples;
}

/**
 * Write a baseband to the -w file, if any.
 */
static void dump(const std::vector<int16_t> &rx)
{
    if (dumpFile != nullptr)
        fwrite(rx.data(), sizeof(rx[0]), rx.size(), dumpFile);
}

static Result runM17(const std::vector<int16_t> &rx, const bool invert)
{
    Result r;
    M17::Demodulator demod;
    demod.init();
    dump(rx);

    bool locked = false;
    auto start = std::chrono::steady_clock::now();
    for (size_t i = 0; i < rx.size(); i++) {
        if (demod.sample(rx[i], invert)) {
            const M17::frame_t &hard = demod.getFrame();
            const M17::softFrame_t &soft = demod.getSoftFrame();
            r.digest.add(i);
            r.digest.add(hard.data(), hard.size());
            r.digest.add(soft.data(), soft.size() * sizeof(soft[0]));
            r.frames++;
        }

        bool lock = demod.isLocked();
        if (lock != locked) {
            r.digest.add(i);
            r.digest.add(lock);
            if (lock)
                r.locks++;
            locked = lock;
        }
    }
    auto end = std::chrono::steady_clock::now();
    r.seconds = std::chrono::duration<double>(end - start).count();

    demod.terminate();
    return r;
}

static Result runP25(const std::vector<int16_t> &rx, const bool invert,
                     const P25::Demodulator::Modulation modulation =
                         P25::Demodulator::Modulation::C4FM)
{
    Result r;
    P25::Demodulator demod;
    demod.init();
    demod.setModulation(modulation);
    dump(rx);

    bool locked = false;
    auto start = std::chrono::steady_clock::now();
    for (size_t i = 0; i < rx.size(); i++) {
        if (demod.sample(rx[i], invert)) {
            const size_t len = demod.getFrameLength();
            const uint8_t *raw = demod.getRawUnit();
            const uint8_t *pduSoft = demod.getRawPduSoft();
            const P25::soft_t &soft = demod.getFrameSoft();
            const size_t softLen = std::min(8 * len, soft.size());
            const uint8_t duid = demod.getDuid();
            const uint16_t nac = demod.getNac();

            r.digest.add(i);
            r.digest.add(duid);
            r.digest.add(nac);
            r.digest.add(len);
            r.digest.add(demod.frequencyOffset());
            r.digest.add(raw, len);
            r.digest.add(soft.data(), softLen);
            if (pduSoft != nullptr) {
                // Slots before the header block carry no information.
                // The probabilities pduCollectSoft() gives the decoder.
                const size_t from = 2 * P25_PDU_NID_SLOTS;
                for (size_t j = from; j < (8 * len); j++) {
                    uint8_t prob = (pduSoft[j] + 256U) >> 1;
                    r.digest.add(prob);
                }
            } else {
                const P25::frame_t &frame = demod.getFrame();
                r.digest.add(frame.data(), len);
            }

            demod.getFrame();
            r.frames++;
        }

        bool lock = demod.isLocked();
        if (lock != locked) {
            r.digest.add(i);
            r.digest.add(lock);
            if (lock)
                r.locks++;
            locked = lock;
        }
    }
    auto end = std::chrono::steady_clock::now();
    r.seconds = std::chrono::duration<double>(end - start).count();

    demod.terminate();
    return r;
}

static void report(const char *mode, const std::string &name,
                   const std::function<Result()> &run, const int repeats)
{
    Result r = run();
    double best = r.seconds;
    for (int i = 1; i < repeats; i++)
        best = std::min(best, run().seconds);

    std::printf("%s %-28s %016llx frames %5u locks %3u  %8.2f ms\n", mode,
                name.c_str(), static_cast<unsigned long long>(r.digest.hash),
                r.frames, r.locks, 1000.0 * best);
}

/*
 * M17 vectors: the committed reference basebands, and noisy channels
 * carrying SMS and voice transmissions joined at every symbol phase.
 */
static void m17Vectors(const int repeats)
{
    static const char *const ASSETS[] = {
        ASSET_DIR "/M17_test_baseband.raw",
        ASSET_DIR "/M17_test_baseband_dc.raw",
    };

    for (const char *asset : ASSETS) {
        std::vector<int16_t> wire = readRaw(asset);
        std::string base = std::strrchr(asset, '/') + 1;
        for (size_t phase = 0; phase < 2; phase++) {
            std::vector<int16_t> rx = decimate(wire, phase);
            std::string name = base + "/" + std::to_string(phase);
            report("m17", name, [&] { return runM17(rx, false); }, repeats);
        }

        std::vector<int16_t> rx = decimate(wire, 0);
        report("m17", base + "/inv", [&] { return runM17(rx, true); }, repeats);

        // Hot input, past full scale after the receive filter.
        std::vector<int16_t> hot(rx.size());
        for (size_t i = 0; i < rx.size(); i++) {
            int32_t v = 6 * static_cast<int32_t>(rx[i]);
            v = std::max(-32768, std::min(32767, v));
            hot[i] = static_cast<int16_t>(v);
        }
        report(
            "m17", base + "/hot", [&] { return runM17(hot, false); }, repeats);
    }

    for (uint32_t trial = 0; trial < 10; trial++) {
        M17NoisyChannel channel(12300 + trial);
        channel.idle(0.5 + 0.3 * trial);
        channel.transmit(m17Symbols(smsFrames(4 + trial, 'a' + trial)),
                         trial % M17NoisyChannel::SAMPLES_PER_SYMBOL);
        channel.idle(0.2);
        channel.transmit(otherSymbols(33300 + trial, 1.0), trial % 3);
        channel.idle(0.2);
        channel.transmit(m17Symbols(voiceFrames(20 + trial)),
                         (trial + 5) % M17NoisyChannel::SAMPLES_PER_SYMBOL);
        channel.idle(0.3);

        std::vector<int16_t> rx = decimate(channel.samples(), 0);
        std::string name = "noisy/" + std::to_string(trial);
        report("m17", name, [&] { return runM17(rx, false); }, repeats);
    }
}

static P25::frame_t p25Ldu(uint32_t &rng, const uint32_t index)
{
    P25::frame_t f;
    for (auto &b : f) {
        rng = 0x41C64E6D * rng + 0x3039;
        b = static_cast<uint8_t>(rng >> 16);
    }
    for (size_t i = 0; i < P25::FS_SYNC_BYTES.size(); i++)
        f[i] = P25::FS_SYNC_BYTES[i];

    uint8_t nid[P25::Nid::BYTES];
    uint8_t duid = (index & 1) ? P25::Nid::DUID_LDU2 : P25::Nid::DUID_LDU1;
    P25::Nid::encode(0x293, duid, nid);
    P25::Nid::toFrame(nid, f.data());
    return f;
}

static std::vector<uint8_t> p25Unit(uint32_t &rng, const uint8_t duid)
{
    std::vector<uint8_t> u(P25::Nid::frameBytes(duid));
    for (auto &b : u) {
        rng = 0x41C64E6D * rng + 0x3039;
        b = static_cast<uint8_t>(rng >> 16);
    }
    for (size_t i = 0; i < P25::FS_SYNC_BYTES.size(); i++)
        u[i] = P25::FS_SYNC_BYTES[i];

    uint8_t nid[P25::Nid::BYTES];
    P25::Nid::encode(0x293, duid, nid);
    P25::Nid::toFrame(nid, u.data());
    return u;
}

static std::vector<uint8_t> p25Tsdu(uint32_t &rng, const size_t blocks)
{
    std::vector<uint8_t> u(P25::DataUnit::symbols(blocks) / 4);
    for (auto &b : u) {
        rng = 0x41C64E6D * rng + 0x3039;
        b = static_cast<uint8_t>(rng >> 16);
    }
    for (size_t i = 0; i < P25::FS_SYNC_BYTES.size(); i++)
        u[i] = P25::FS_SYNC_BYTES[i];

    uint8_t nid[P25::Nid::BYTES];
    P25::Nid::encode(0x293, P25::Nid::DUID_TSDU, nid);
    P25::Nid::toFrame(nid, u.data());

    for (size_t i = 0; i < blocks; i++) {
        uint8_t block[P25::Trellis::DATA_BYTES];
        for (auto &b : block) {
            rng = 0x41C64E6D * rng + 0x3039;
            b = static_cast<uint8_t>(rng >> 16);
        }
        // Last block flag on the last one only.
        block[0] = (i == (blocks - 1)) ? 0x80 : 0x00;
        P25::DataUnit::writeBlock(u.data(), i, block);
    }

    return u;
}

static std::vector<uint8_t> p25Pdu(const size_t len, const bool confirmed)
{
    std::vector<uint8_t> payload(len);
    for (size_t i = 0; i < len; i++)
        payload[i] = static_cast<uint8_t>('A' + (i % 26));

    P25::PacketFramer framer;
    framer.init(payload.data(), len, 0x654321, 0x123456);

    const size_t totalBlocks = framer.totalBlocks();
    std::vector<uint8_t> unit(P25::pduUnitBytes(totalBlocks), 0);
    for (size_t i = 0; i < P25::FS_SYNC_BYTES.size(); i++)
        unit[i] = P25::FS_SYNC_BYTES[i];

    uint8_t nid[P25::Nid::BYTES];
    P25::Nid::encode(0x293, P25::Nid::DUID_PDU, nid);
    P25::Nid::toFrame(nid, unit.data());

    for (size_t pos = 70; pos < unit.size() * 8; pos += 72) {
        unit[pos >> 3] |= 0x80 >> (pos & 7);
        unit[(pos + 1) >> 3] &= ~(0x80 >> ((pos + 1) & 7));
    }

    uint8_t block[12];
    uint8_t coded[P25::PDU_CODED_BYTES];
    for (size_t i = 0; i < totalBlocks; i++) {
        framer.nextBlock(block);
        if ((i == 0) && confirmed) {
            P25::PduHeader hdr;
            P25::PduHeader::decode(block, hdr);
            hdr.fmt = P25::PduHeader::FMT_CONFIRMED;
            hdr.encode(block);
        }
        P25::Trellis::encode(block, coded);
        P25::pduSpreadBlock(unit.data(), i, coded);
    }

    return unit;
}

/**
 * Modulate units back to back at 48 kHz.
 */
static std::vector<int16_t>
p25Modulate(const std::vector<std::vector<uint8_t>> &units)
{
    std::vector<int16_t> wire;
    P25::Modulator mod;
    mod.init();
    mod.invertPhase(false);
    mod.setSampleSink(
        [](const int16_t *samples, size_t count, void *context) {
            auto &out = *static_cast<std::vector<int16_t> *>(context);
            out.insert(out.end(), samples, samples + count);
        },
        &wire);
    mod.start();
    mod.sendPreamble();
    for (const auto &u : units)
        mod.sendFrame(u.data(), u.size());
    mod.sendPreamble();
    mod.stop();
    return wire;
}

/**
 * Pass a 48 kHz baseband through a noisy channel with an offset and a gain.
 */
static std::vector<int16_t> p25Channel(const std::vector<int16_t> &wire,
                                       const uint32_t seed, const float rms,
                                       const float gain, const float offset,
                                       const double idle)
{
    NoisyChannel channel(48000, seed, 4000.0f, rms);
    channel.idle(idle);

    std::vector<float> signal(wire.size());
    for (size_t i = 0; i < wire.size(); i++)
        signal[i] = gain * wire[i] + offset;
    channel.transmit(signal);
    channel.idle(idle);
    return channel.samples();
}

static void p25Vectors(const int repeats)
{
    uint32_t rng = 0x12345678;

    std::vector<std::vector<uint8_t>> voice;
    voice.push_back(p25Unit(rng, P25::Nid::DUID_HDU));
    for (uint32_t i = 0; i < 18; i++) {
        P25::frame_t f = p25Ldu(rng, i);
        voice.emplace_back(f.begin(), f.end());
    }
    voice.push_back(p25Unit(rng, P25::Nid::DUID_TDU));
    voice.push_back(p25Unit(rng, P25::Nid::DUID_TDULC));

    std::vector<std::vector<uint8_t>> data;
    data.push_back(p25Tsdu(rng, 1));
    data.push_back(p25Tsdu(rng, 2));
    data.push_back(p25Tsdu(rng, 3));
    data.push_back(p25Pdu(10, false));
    data.push_back(p25Pdu(200, false));
    data.push_back(p25Pdu(40, true));
    data.push_back(p25Tsdu(rng, 1));
    data.push_back(p25Unit(rng, P25::Nid::DUID_TDU));

    const std::vector<int16_t> voiceWire = p25Modulate(voice);
    const std::vector<int16_t> dataWire = p25Modulate(data);

    for (size_t phase = 0; phase < 2; phase++) {
        std::string p = std::to_string(phase);
        std::vector<int16_t> rx = decimate(voiceWire, phase);
        report("p25", "voice/" + p, [&] { return runP25(rx, false); }, repeats);
        std::vector<int16_t> rxd = decimate(dataWire, phase);
        report("p25", "data/" + p, [&] { return runP25(rxd, false); }, repeats);
    }

    std::vector<int16_t> inv = decimate(voiceWire, 0);
    report("p25", "voice/inv", [&] { return runP25(inv, true); }, repeats);

    for (uint32_t trial = 0; trial < 8; trial++) {
        const float rms = 200.0f + 150.0f * trial;
        const float gain = 0.6f + 0.1f * trial;
        const float offset = -1500.0f + 400.0f * trial;
        const double idle = 0.1 + 0.05 * trial;
        std::string t = std::to_string(trial);

        std::vector<int16_t> rx = decimate(p25Channel(voiceWire, 4400 + trial,
                                                      rms, gain, offset, idle),
                                           trial & 1);
        report(
            "p25", "noisy-voice/" + t, [&] { return runP25(rx, false); },
            repeats);

        std::vector<int16_t> rxd = decimate(p25Channel(dataWire, 5500 + trial,
                                                       rms, gain, offset, idle),
                                            trial & 1);
        report(
            "p25", "noisy-data/" + t, [&] { return runP25(rxd, false); },
            repeats);
    }

    // A transmission cut in the middle, then noise, then a new one.
    std::vector<int16_t> cut(voiceWire.begin(),
                             voiceWire.begin() + voiceWire.size() / 2);
    std::vector<int16_t> joined = p25Channel(cut, 6600, 300.0f, 1.0f, 0.0f,
                                             0.5);
    std::vector<int16_t> tail = p25Channel(dataWire, 6601, 300.0f, 1.0f, 800.0f,
                                           0.2);
    joined.insert(joined.end(), tail.begin(), tail.end());
    std::vector<int16_t> rx = decimate(joined, 1);
    report("p25", "cut", [&] { return runP25(rx, false); }, repeats);
}

/*
 * P25 CQPSK vectors: the synthetic simulcast transmissions of the CQPSK
 * receive test, received with the fold, and one received as C4FM.
 */
static void cqpskVectors(const int repeats)
{
    using namespace P25CqpskSignal;
    const auto CQPSK = P25::Demodulator::Modulation::CQPSK;
    const auto C4FM = P25::Demodulator::Modulation::C4FM;

    const auto frames = lduFrames(24, 0x2E5C);
    const auto syms = symbols(frames);

    Channel simulcast;
    simulcast.echoDelay = 30.0e-6f;
    simulcast.echoGain = 0.5f;
    simulcast.echoOffset = 3.0f;
    simulcast.noiseRms = 0.056f;
    simulcast.seed = 7;

    const auto iq = transmit(modulate(syms), simulcast);
    Receiver ideal;
    const auto rx = discriminate(iq, ideal);
    report(
        "cqpsk", "simulcast", [&] { return runP25(rx, false, CQPSK); },
        repeats);
    report(
        "cqpsk", "simulcast/c4fm", [&] { return runP25(rx, false, C4FM); },
        repeats);
    report(
        "cqpsk", "simulcast/inv", [&] { return runP25(rx, true, CQPSK); },
        repeats);

    Receiver audio;
    audio.audioLowPass = true;
    const auto rxa = discriminate(iq, audio);
    report(
        "cqpsk", "audio", [&] { return runP25(rxa, false, CQPSK); }, repeats);

    const auto rxf = discriminate(transmit(modulate(syms, 100.0f), simulcast),
                                  ideal);
    report(
        "cqpsk", "fast-clock", [&] { return runP25(rxf, false, CQPSK); },
        repeats);

    Channel offset = simulcast;
    offset.carrierOffset = 400.0f;
    offset.seed = 11;
    const auto rxo = discriminate(transmit(modulate(syms), offset), ideal);
    report(
        "cqpsk", "offset", [&] { return runP25(rxo, false, CQPSK); }, repeats);

    Receiver clipped;
    clipped.clip = 4000.0f;
    const auto rxc = discriminate(iq, clipped);
    report(
        "cqpsk", "clipped", [&] { return runP25(rxc, false, CQPSK); }, repeats);
}

static void dstarCollect(const int16_t *samples, size_t count, void *context)
{
    auto &out = *static_cast<std::vector<int16_t> *>(context);
    out.insert(out.end(), samples, samples + count);
}

/**
 * A whole D-STAR transmission at 48 kHz: preamble, header, frames of
 * silence carrying a message, end.
 */
static std::vector<int16_t> dstarWire(const size_t frames)
{
    DStar::Header h;
    h.setRpt2("DIRECT");
    h.setRpt1("DIRECT");
    h.setUr("CQCQCQ");
    h.setMy("N0CALL");
    h.setSuffix("RTX");
    h.updateCrc();

    DStar::FrameEncoder enc;
    DStar::codedHeader_t coded;
    enc.setMessage("OpenRTX digest");
    enc.encodeHeader(h, coded);

    std::vector<int16_t> wire;
    DStar::Modulator mod;
    mod.init();
    mod.setSampleSink(dstarCollect, &wire);
    mod.start();
    mod.sendPreamble();
    mod.sendHeader(coded);
    for (size_t i = 0; i < frames; i++) {
        DStar::frame_t f;
        enc.encodeFrame(DStar::SILENCE.data(), f);
        mod.sendFrame(f);
    }
    mod.sendEnd();
    mod.stop();
    mod.terminate();

    return wire;
}

/**
 * Take a 48 kHz baseband to 24 kHz with a clock error, a gain and noise,
 * between two idle stretches.
 */
static std::vector<int16_t> dstarChannel(const std::vector<int16_t> &wire,
                                         const double gain, const double ppm,
                                         const double rms, uint32_t seed)
{
    std::vector<int16_t> out;
    const double step = 2.0 * (1.0 + (ppm * 1e-6));

    auto push = [&](double value) {
        double noise = 0.0;
        for (size_t i = 0; i < 12; i++) {
            seed = (seed * 1664525u) + 1013904223u;
            noise += seed / 4294967296.0;
        }
        value = (value * gain) + (rms * (noise - 6.0));
        value = std::max(-32768.0, std::min(32767.0, value));
        out.push_back(static_cast<int16_t>(value));
    };

    for (size_t i = 0; i < 2400; i++)
        push(0.0);
    for (double t = 0.0; t < (wire.size() - 1); t += step) {
        const size_t i = static_cast<size_t>(t);
        const double frac = t - i;
        push((wire[i] * (1.0 - frac)) + (wire[i + 1] * frac));
    }
    for (size_t i = 0; i < 2400; i++)
        push(0.0);

    return out;
}

static Result runDstar(const std::vector<int16_t> &rx, const bool invert)
{
    Result r;
    DStar::Demodulator demod;
    demod.init();
    dump(rx);

    bool locked = false;
    auto start = std::chrono::steady_clock::now();
    for (size_t i = 0; i < rx.size(); i++) {
        if (demod.sample(rx[i], invert)) {
            r.digest.add(i);
            if (demod.headerReady()) {
                const DStar::softHeader_t &h = demod.getHeader();
                r.digest.add(h.data(), h.size() * sizeof(h[0]));
            }
            if (demod.frameReady()) {
                const DStar::frame_t &f = demod.getFrame();
                r.digest.add(f.data(), f.size());
            }
            r.digest.add(demod.endReceived());
            r.digest.add(demod.lockLost());
            r.frames++;
        }

        bool lock = demod.isLocked();
        if (lock != locked) {
            r.digest.add(i);
            r.digest.add(lock);
            if (lock)
                r.locks++;
            locked = lock;
        }
    }
    auto end = std::chrono::steady_clock::now();
    r.seconds = std::chrono::duration<double>(end - start).count();

    demod.terminate();
    return r;
}

/*
 * D-STAR vectors: transmissions through the modulator, clean, turned over,
 * and through channels with gain, clock and noise errors.
 */
static void dstarVectors(const int repeats)
{
    const std::vector<int16_t> wire = dstarWire(45);

    const auto clean = dstarChannel(wire, 1.0, 0.0, 0.0, 1);
    report("dstar", "clean", [&] { return runDstar(clean, false); }, repeats);
    report(
        "dstar", "clean/inv", [&] { return runDstar(clean, true); }, repeats);

    for (uint32_t trial = 0; trial < 8; trial++) {
        const double gain = 0.5 + 0.15 * trial;
        const double ppm = -200.0 + 60.0 * trial;
        const double rms = 300.0 + 350.0 * trial;
        const auto rx = dstarChannel(wire, gain, ppm, rms, 777 + trial);
        report(
            "dstar", "noisy/" + std::to_string(trial),
            [&] { return runDstar(rx, false); }, repeats);
    }

    // A transmission cut in the middle, then a new one.
    std::vector<int16_t> cut(wire.begin(), wire.begin() + wire.size() / 2);
    auto joined = dstarChannel(cut, 1.0, 0.0, 400.0, 99);
    const auto next = dstarChannel(wire, 0.8, 50.0, 400.0, 100);
    joined.insert(joined.end(), next.begin(), next.end());
    report("dstar", "cut", [&] { return runDstar(joined, false); }, repeats);
}

int main(int argc, char *argv[])
{
    bool m17 = true;
    bool p25 = true;
    bool cqpsk = true;
    bool dstar = true;
    int repeats = 1;
    int opt;

    while ((opt = getopt(argc, argv, "m:r:w:h")) != -1) {
        switch (opt) {
            case 'm':
                m17 = (std::strcmp(optarg, "m17") == 0);
                p25 = (std::strcmp(optarg, "p25") == 0);
                cqpsk = (std::strcmp(optarg, "cqpsk") == 0);
                dstar = (std::strcmp(optarg, "dstar") == 0);
                if (!m17 && !p25 && !cqpsk && !dstar) {
                    puts("Error: unknown mode");
                    return -1;
                }
                break;

            case 'r':
                repeats = std::max(1, std::atoi(optarg));
                break;

            case 'w':
                dumpFile = fopen(optarg, "wb");
                if (dumpFile == nullptr) {
                    puts("Error: cannot open the -w file");
                    return -1;
                }
                break;

            case 'h':
            default:
                printHelp();
                return (opt == 'h') ? 0 : -1;
        }
    }

    if (m17)
        m17Vectors(repeats);
    if (p25)
        p25Vectors(repeats);
    if (cqpsk)
        cqpskVectors(repeats);
    if (dstar)
        dstarVectors(repeats);
    if (dumpFile != nullptr)
        fclose(dumpFile);

    return 0;
}

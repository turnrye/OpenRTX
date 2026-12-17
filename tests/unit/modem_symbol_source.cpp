/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "M17DspFake.hpp"
#include "M17Signal.hpp"
#include "interfaces/symbolmodem.h"
#include "protocols/DSTAR/Demodulator.hpp"
#include "protocols/DSTAR/FrameDecoder.hpp"
#include "protocols/DSTAR/FrameEncoder.hpp"
#include "protocols/DSTAR/Header.hpp"
#include "protocols/DSTAR/Modulator.hpp"
#include "protocols/M17/Demodulator.hpp"
#include "protocols/M17/FrameDecoder.hpp"
#include "protocols/M17/FrameSymbolSource.hpp"
#include "protocols/M17/Modulator.hpp"
#include "protocols/M17/Utils.hpp"
#include "protocols/P25/modem/Demodulator.hpp"
#include "protocols/P25/modem/Modulator.hpp"
#include "protocols/P25/modem/Nid.hpp"
#include "protocols/modem/Demodulator.hpp"
#include "protocols/modem/SymbolSink.hpp"

using namespace M17Signal;

// Reference voice baseband committed in 2021: 48 kHz, 26.6 s, no noise.
static const char *const ASSET = REPLAY_ASSET_DIR "/M17_test_baseband_dc.raw";

// Soft value of an outer symbol from the raw symbol source.
static constexpr int16_t RAW_OUTER = 3000;

/**
 * A transport handing out a stream of symbols it was given, a chunk at a
 * time: the symbol source of a coprocessor that does not frame.
 */
struct rawSource {
    std::vector<struct softSymbol> symbols;
    size_t pos = 0;
    bool started = false;

    static int start(void *priv, struct symbolFormat *format)
    {
        auto *src = static_cast<rawSource *>(priv);
        src->started = true;
        src->pos = 0;
        format->outer = RAW_OUTER;
        format->idleMs = 0;
        format->trackLevels = true;
        return 0;
    }

    static void stop(void *priv)
    {
        static_cast<rawSource *>(priv)->started = false;
    }

    static int read(void *priv, struct softSymbol *out, size_t max,
                    uint32_t waitMs)
    {
        (void)waitMs;
        auto *src = static_cast<rawSource *>(priv);
        if (src->started == false)
            return -ENODEV;

        size_t n = 0;
        while ((n < max) && (src->pos < src->symbols.size()))
            out[n++] = src->symbols[src->pos++];
        return static_cast<int>(n);
    }

    bool done() const
    {
        return pos == symbols.size();
    }

    /**
     * Fill with the symbols a modulator sent through a sink.
     *
     * @param bits: bits of each symbol, as M17DspFake keeps them.
     * @param levels: symbol levels.
     */
    void fill(const std::vector<uint8_t> &bits, const uint8_t levels)
    {
        static constexpr int8_t FOUR[] = { +1, +3, -1, -3 };
        for (const uint8_t b : bits) {
            int8_t level = (levels == 4) ? FOUR[b & 3] : ((b != 0) ? -3 : +3);
            struct softSymbol s;
            s.value = static_cast<int16_t>((level * RAW_OUTER) / 3);
            s.reliability = SYMBOL_RELIABLE;
            s.flags = 0;
            symbols.push_back(s);
        }
    }
};

static const struct symbol_source_ops RAW_OPS = {
    rawSource::start, // start
    rawSource::stop,  // stop
    rawSource::read,  // read
};

/**
 * What an M17 demodulator delivered.
 */
struct m17Rx {
    std::vector<std::vector<uint8_t>> frames; ///< Hard bits of every frame
    std::vector<M17::softFrame_t> soft;       ///< Soft bits of every frame
    size_t locks = 0;                         ///< Locks taken
};

static void takeM17(M17::Demodulator &demod, struct m17Rx &rx)
{
    const M17::frame_t &f = demod.getFrame();
    rx.frames.emplace_back(f.begin(), f.end());
    rx.soft.push_back(demod.getSoftFrame());
}

static struct m17Rx receiveLocal(const std::vector<int16_t> &baseband)
{
    struct m17Rx rx;
    M17::Demodulator demod;
    bool locked = false;

    demod.init();
    for (const int16_t s : baseband) {
        if (demod.sample(s)) {
            REQUIRE(demod.getReliability() == nullptr);
            takeM17(demod, rx);
        }
        if (demod.isLocked() && (locked == false))
            rx.locks++;
        locked = demod.isLocked();
    }
    demod.terminate();

    return rx;
}

/**
 * Run a demodulator on a symbol source until the source has been quiet
 * for a while.
 */
template <typename Demod, typename Busy, typename Take>
static void drive(Demod &demod, Busy busy, Take take, size_t &locks)
{
    bool locked = false;
    size_t quiet = 0;

    while (quiet < 100) {
        if (demod.update())
            take();
        else if (busy() == false)
            quiet++;

        if (demod.isLocked() && (locked == false))
            locks++;
        locked = demod.isLocked();
    }
}

static struct m17Rx receiveRemote(const std::vector<int16_t> &baseband)
{
    struct m17Rx rx;
    M17DspFake dsp(baseband);
    M17::FrameSymbolSource source(M17DspFake::RX_OPS, &dsp);
    M17::Demodulator demod;

    demod.setSymbolSource(M17::FrameSymbolSource::OPS, &source);
    demod.init();
    demod.startBasebandSampling();
    drive(
        demod, [&]() { return dsp.pending() != 0; },
        [&]() { takeM17(demod, rx); }, rx.locks);
    demod.stopBasebandSampling();
    demod.terminate();

    return rx;
}

/**
 * What the frame layer made of the frames: one line per frame.
 */
static std::vector<std::string> decode(const struct m17Rx &rx)
{
    std::vector<std::string> out;
    M17::FrameDecoder dec;
    char line[128];

    for (const auto &soft : rx.soft) {
        M17::FrameType type = dec.decodeFrame(soft);
        snprintf(line, sizeof(line), "type %d", static_cast<int>(type));
        std::string s(line);

        if (type == M17::FrameType::LINK_SETUP) {
            M17::LinkSetupFrame lsf = dec.getLsf();
            s += lsf.valid() ? " valid" : " invalid";
            const uint8_t *data = lsf.getData();
            for (size_t i = 0; i < 30; i++) {
                snprintf(line, sizeof(line), " %02x", data[i]);
                s += line;
            }
        }

        if (type == M17::FrameType::STREAM) {
            M17::StreamFrame sf = dec.getStreamFrame();
            snprintf(line, sizeof(line), " fn %u", sf.getFrameNumber());
            s += line;
            for (size_t i = 0; i < 16; i++) {
                snprintf(line, sizeof(line), " %02x", sf.data()[i]);
                s += line;
            }
        }

        out.push_back(s);
    }

    return out;
}

static bool startsWith(const std::vector<uint8_t> &frame,
                       const M17::syncw_t &sync)
{
    return (frame[0] == sync[0]) && (frame[1] == sync[1]);
}

/**
 * The same capture through the baseband and the remote modem gives the
 * same frames, but for the payload of the EOT frame, which the remote
 * modem does not send.
 */
static void requireSameFrames(const struct m17Rx &local,
                              const struct m17Rx &remote)
{
    INFO("local " << local.frames.size() << " frames, " << local.locks
                  << " locks; remote " << remote.frames.size() << " frames, "
                  << remote.locks << " locks");
    REQUIRE(local.locks == 1);
    REQUIRE(remote.locks == 1);
    REQUIRE(local.frames.size() == remote.frames.size());

    for (size_t i = 0; i < local.frames.size(); i++) {
        INFO("frame " << i);
        if (startsWith(local.frames[i], M17::EOT_SYNC_WORD)) {
            REQUIRE(startsWith(remote.frames[i], M17::EOT_SYNC_WORD));
            continue;
        }
        REQUIRE(local.frames[i] == remote.frames[i]);
    }

    REQUIRE(decode(local) == decode(remote));
}

static std::vector<int16_t> readAsset(const char *path)
{
    std::vector<int16_t> out;
    FILE *f = fopen(path, "rb");
    if (f == nullptr)
        return out;

    // 48 kHz to the 24 kHz of the demodulator, one sample in two
    int16_t pair[2];
    while (fread(pair, sizeof(int16_t), 2, f) == 2)
        out.push_back(pair[0]);
    fclose(f);

    return out;
}

TEST_CASE("M17 voice through the baseband and a remote modem gives the same "
          "frames",
          "[modem][remote][m17]")
{
    std::vector<int16_t> baseband(2400, 0);
    const auto voice = rrcBaseband(m17Symbols(voiceFrames(40)));
    baseband.insert(baseband.end(), voice.begin(), voice.end());
    baseband.insert(baseband.end(), 2400, 0);

    const struct m17Rx local = receiveLocal(baseband);
    const struct m17Rx remote = receiveRemote(baseband);

    // LSF, 40 stream frames, EOT
    REQUIRE(local.frames.size() == 42);
    requireSameFrames(local, remote);
}

TEST_CASE("M17 reference capture through the baseband and a remote modem "
          "gives the same frames",
          "[modem][remote][m17]")
{
    const std::vector<int16_t> baseband = readAsset(ASSET);
    REQUIRE(baseband.size() > 600000);

    const struct m17Rx local = receiveLocal(baseband);
    const struct m17Rx remote = receiveRemote(baseband);

    REQUIRE(local.frames.size() >= 660);
    requireSameFrames(local, remote);
}

/**
 * The soft bits of a frame of the remote modem, as the ID-5100's
 * M17::RemoteDemodulator made them before it moved onto the engine.
 */
static M17::softFrame_t remoteDemodulatorSoft(const M17::syncw_t &sync,
                                              const int8_t *symbols)
{
    static constexpr int32_t OUTER = M17_MODEM_SOFT_OUTER;
    static constexpr int32_t OUTER_THRESHOLD = (2 * OUTER) / 3;
    M17::softFrame_t soft;

    for (size_t i = 0; i < 16; i++)
        soft[i] = M17::getBit(sync, i) ? UINT16_MAX : 0;

    for (size_t i = 0; i < M17_MODEM_SYMBOLS; i++) {
        int32_t sym = symbols[i];
        bool negative = (sym <= 0);
        bool outerSym = (sym > OUTER_THRESHOLD) || (sym < -OUTER_THRESHOLD);
        int32_t threshold = negative ? -OUTER_THRESHOLD : OUTER_THRESHOLD;
        uint32_t signDist = 3 * std::abs(sym);
        uint32_t outerDist = 3 * std::abs(sym - threshold);

        soft[16 + 2 * i] = M17::softBit(negative, signDist, OUTER);
        soft[16 + 2 * i + 1] = M17::softBit(outerSym, outerDist, OUTER);
    }

    return soft;
}

static struct m17ModemFrame modemFrame(const uint8_t sync, const bool newLock,
                                       uint32_t seed)
{
    struct m17ModemFrame f = {};
    f.sync = sync;
    f.newLock = newLock;
    f.nsym = M17_MODEM_SYMBOLS;
    for (size_t i = 0; i < M17_MODEM_SYMBOLS; i++) {
        seed = (seed * 1664525u) + 1013904223u;
        f.symbols[i] = static_cast<int8_t>((seed >> 24) % 255 - 127);
    }
    return f;
}

/**
 * A remote M17 demodulator fed with frames put in its modem by hand.
 */
struct remoteM17 {
    M17DspFake dsp;
    M17::FrameSymbolSource source;
    M17::Demodulator demod;

    remoteM17() : dsp({}), source(M17DspFake::RX_OPS, &dsp)
    {
        demod.setSymbolSource(M17::FrameSymbolSource::OPS, &source);
        demod.init();
        demod.startBasebandSampling();
    }

    /* Updates until a frame comes, at most a few. */
    bool next()
    {
        // The frame before is read
        demod.getFrame();

        for (size_t i = 0; i < 8; i++) {
            if (demod.update())
                return true;
        }
        return false;
    }
};

TEST_CASE("M17 remote modem frames slice as the remote demodulator's did",
          "[modem][remote][m17]")
{
    remoteM17 rx;
    const uint8_t kinds[] = { M17_MODEM_SYNC_LSF, M17_MODEM_SYNC_STREAM,
                              M17_MODEM_SYNC_STREAM, M17_MODEM_SYNC_PACKET };
    const M17::syncw_t *syncs[] = { &M17::LSF_SYNC_WORD, &M17::STREAM_SYNC_WORD,
                                    &M17::STREAM_SYNC_WORD,
                                    &M17::PACKET_SYNC_WORD };

    for (size_t i = 0; i < 4; i++) {
        struct m17ModemFrame f = modemFrame(kinds[i], i == 0, 100 + i);
        f.quality = static_cast<uint8_t>(8 * i);
        rx.dsp.inject(f);
        REQUIRE(rx.next());
        REQUIRE(rx.demod.isLocked());
        REQUIRE(rx.demod.getSoftFrame()
                == remoteDemodulatorSoft(*syncs[i], f.symbols));

        // The syncword the modem found is sure, the payload as its quality
        const uint8_t *rel = rx.demod.getReliability();
        REQUIRE(rel != nullptr);
        REQUIRE(rel[0] == SYMBOL_RELIABLE);
        REQUIRE(rel[M17::SYNCWORD_SYMBOLS] == (255 * (32 - 8 * i)) / 32);
        REQUIRE(rel[M17::FRAME_SYMBOLS - 1] == (255 * (32 - 8 * i)) / 32);
    }
}

TEST_CASE("M17 remote modem lock follows the modem's", "[modem][remote][m17]")
{
    SECTION("A missed syncword is the lock's data syncword")
    {
        remoteM17 rx;
        rx.dsp.inject(modemFrame(M17_MODEM_SYNC_LSF, true, 1));
        rx.dsp.inject(modemFrame(M17_MODEM_SYNC_PACKET, false, 2));
        struct m17ModemFrame missed = modemFrame(M17_MODEM_SYNC_NONE, false, 3);
        missed.guess = M17_MODEM_SYNC_STREAM;
        rx.dsp.inject(missed);

        REQUIRE(rx.next());
        REQUIRE(rx.next());
        REQUIRE(rx.next());
        REQUIRE(startsWith(std::vector<uint8_t>(rx.demod.getFrame().begin(),
                                                rx.demod.getFrame().end()),
                           M17::PACKET_SYNC_WORD));
        REQUIRE(rx.demod.isLocked());

        // A syncword supplied for the modem is half sure
        REQUIRE(rx.demod.getReliability()[0] == SYMBOL_RELIABLE / 2);
    }

    SECTION("A missed syncword after the LSF is the modem's guess")
    {
        remoteM17 rx;
        rx.dsp.inject(modemFrame(M17_MODEM_SYNC_LSF, true, 1));
        struct m17ModemFrame missed = modemFrame(M17_MODEM_SYNC_NONE, false, 3);
        missed.guess = M17_MODEM_SYNC_PACKET;
        rx.dsp.inject(missed);

        REQUIRE(rx.next());
        REQUIRE(rx.next());
        const M17::frame_t &f = rx.demod.getFrame();
        REQUIRE((f[0] == M17::PACKET_SYNC_WORD[0]));
        REQUIRE((f[1] == M17::PACKET_SYNC_WORD[1]));
    }

    SECTION("The EOT is delivered and ends the lock")
    {
        remoteM17 rx;
        rx.dsp.inject(modemFrame(M17_MODEM_SYNC_LSF, true, 1));
        rx.dsp.inject(modemFrame(M17_MODEM_SYNC_STREAM, false, 2));
        struct m17ModemFrame eot = {};
        eot.sync = M17_MODEM_SYNC_EOT;
        rx.dsp.inject(eot);

        REQUIRE(rx.next());
        REQUIRE(rx.next());
        REQUIRE(rx.next());
        const M17::frame_t &f = rx.demod.getFrame();
        REQUIRE((f[0] == M17::EOT_SYNC_WORD[0]));
        REQUIRE((f[1] == M17::EOT_SYNC_WORD[1]));
        REQUIRE(rx.demod.isLocked() == false);

        // The erased payload is unsure either way
        const M17::softFrame_t &soft = rx.demod.getSoftFrame();
        REQUIRE(soft[16] > 0x4000);
        REQUIRE(soft[16] < 0xC000);
    }

    SECTION("A lost lock ends the lock")
    {
        remoteM17 rx;
        rx.dsp.inject(modemFrame(M17_MODEM_SYNC_LSF, true, 1));
        struct m17ModemFrame lost = {};
        lost.sync = M17_MODEM_SYNC_LOST;
        rx.dsp.inject(lost);

        REQUIRE(rx.next());
        REQUIRE(rx.demod.isLocked());
        REQUIRE(rx.next() == false);
        REQUIRE(rx.demod.isLocked() == false);
    }

    SECTION("A new lock reports the old one lost for an update")
    {
        remoteM17 rx;
        rx.dsp.inject(modemFrame(M17_MODEM_SYNC_LSF, true, 1));
        rx.dsp.inject(modemFrame(M17_MODEM_SYNC_STREAM, false, 2));
        rx.dsp.inject(modemFrame(M17_MODEM_SYNC_LSF, true, 3));

        REQUIRE(rx.next());
        REQUIRE(rx.next());
        REQUIRE(rx.demod.isLocked());
        rx.demod.getFrame();
        REQUIRE(rx.demod.update() == false);
        REQUIRE(rx.demod.isLocked() == false);
        REQUIRE(rx.next());
        REQUIRE(rx.demod.isLocked());
    }

    SECTION("Without frames the lock times out")
    {
        remoteM17 rx;
        rx.dsp.inject(modemFrame(M17_MODEM_SYNC_LSF, true, 1));
        REQUIRE(rx.next());

        size_t updates = 0;
        while (rx.demod.isLocked() && (updates < 1000)) {
            rx.demod.update();
            updates++;
        }

        // An update without symbols waits 5 ms
        REQUIRE(updates * 5 >= M17::FrameSymbolSource::LOCK_TIMEOUT_MS);
        REQUIRE(updates * 5 <= M17::FrameSymbolSource::LOCK_TIMEOUT_MS + 10);
    }

    SECTION("Frames held before the start are dropped")
    {
        remoteM17 rx;
        rx.demod.stopBasebandSampling();
        rx.dsp.inject(modemFrame(M17_MODEM_SYNC_LSF, true, 1));
        rx.demod.startBasebandSampling();
        REQUIRE(rx.next() == false);
    }
}

static std::vector<M17::frame_t> someFrames()
{
    std::vector<M17::frame_t> frames(3);
    uint8_t v = 0;
    for (auto &f : frames) {
        for (auto &b : f)
            b = v++;
    }
    return frames;
}

/**
 * An M17 modulator transmitting through the DSP stand-in.
 */
struct remoteTx {
    M17DspFake dsp;
    Modem::SymbolSink sink;
    M17::Modulator mod;

    remoteTx() :
        dsp({}),
        sink(M17DspFake::TX_OPS, &dsp,
             Modem::Demodulator::streamFormat(M17::Demodulator::profile()))
    {
        mod.setSymbolSink(&sink);
        mod.init();
    }
};

TEST_CASE("M17 modulator transmits through a remote modem",
          "[modem][remote][m17]")
{
    for (const bool invert : { false, true }) {
        remoteTx tx;
        tx.mod.invertPhase(invert);
        REQUIRE(tx.mod.start());
        tx.mod.sendPreamble();
        for (const auto &f : someFrames())
            tx.mod.sendFrame(f);
        tx.mod.stop();

        // The 160 ms preamble, +3 -3, then the frames' dibits
        std::vector<uint8_t> expected;
        for (size_t i = 0; i < 4 * M17::FRAME_SYMBOLS; i++)
            expected.push_back(((i % 2) == 0) ? 1 : 3);
        for (const auto &f : someFrames()) {
            for (const uint8_t b : f) {
                for (int shift = 6; shift >= 0; shift -= 2)
                    expected.push_back((b >> shift) & 3);
            }
        }

        // Inverted, every sign bit is flipped
        if (invert) {
            for (auto &d : expected)
                d ^= 2;
        }

        REQUIRE(tx.dsp.txSymbols == expected);
        REQUIRE(tx.dsp.drains == 1);
        REQUIRE(tx.mod.failed() == false);
    }
}

TEST_CASE("M17 modulator ends a transmission the remote modem cannot take",
          "[modem][remote][m17]")
{
    SECTION("No room for too long")
    {
        remoteTx tx;
        tx.dsp.writeResult = -EAGAIN;
        REQUIRE(tx.mod.start());
        tx.mod.sendFrame(someFrames()[0]);
        tx.mod.sendFrame(someFrames()[1]);
        tx.mod.sendFrame(someFrames()[2]);
        tx.mod.stop();

        REQUIRE(tx.mod.failed());
        REQUIRE(tx.sink.error() == -ETIMEDOUT);
        // 200 ms of 2 ms tries on the first chunk, none after
        REQUIRE(tx.dsp.writes == 100);
        REQUIRE(tx.dsp.drains == 0);
    }

    SECTION("Refused")
    {
        remoteTx tx;
        tx.dsp.writeResult = -EPERM;
        REQUIRE(tx.mod.start());
        for (const auto &f : someFrames())
            tx.mod.sendFrame(f);
        tx.mod.stop();

        REQUIRE(tx.mod.failed());
        REQUIRE(tx.sink.error() == -EPERM);
        REQUIRE(tx.dsp.writes == 1);

        // The next transmission starts afresh
        tx.dsp.writeResult = 0;
        REQUIRE(tx.mod.start());
        tx.mod.sendFrame(someFrames()[0]);
        tx.mod.stop();
        REQUIRE(tx.mod.failed() == false);
        REQUIRE(tx.dsp.txSymbols.size() == M17::FRAME_SYMBOLS);
    }
}

/*
 * P25: the variable-length units are delimited by the NID on the MCU,
 * demod_ops::frameLength(), from the symbols of a coprocessor as from the
 * local baseband.
 */

static P25::frame_t p25Frame(const uint32_t i, uint32_t &rng)
{
    P25::frame_t f;
    for (auto &b : f) {
        rng = 0x41C64E6D * rng + 0x3039;
        b = static_cast<uint8_t>(rng >> 16);
    }
    for (size_t j = 0; j < P25::FS_SYNC_BYTES.size(); j++)
        f[j] = P25::FS_SYNC_BYTES[j];
    uint8_t nid[P25::Nid::BYTES];
    P25::Nid::encode(0x293, (i & 1) ? P25::Nid::DUID_LDU2 : P25::Nid::DUID_LDU1,
                     nid);
    P25::Nid::toFrame(nid, f.data());
    return f;
}

static void p25Transmit(P25::Modulator &mod, const uint32_t frames)
{
    uint32_t rng = 0x1234;
    REQUIRE(mod.start());
    mod.sendPreamble();
    for (uint32_t i = 0; i < frames; i++)
        mod.sendFrame(p25Frame(i, rng));
    mod.sendPreamble();
    mod.stop();
}

static void p25Take(P25::Demodulator &d,
                    std::vector<std::vector<uint8_t>> &units)
{
    const uint8_t *raw = d.getRawUnit();
    units.emplace_back(raw, raw + d.getFrameLength());
    d.getFrame();
}

TEST_CASE("P25 voice through the baseband and a remote modem gives the same "
          "units",
          "[modem][remote][p25]")
{
    static constexpr uint32_t FRAMES = 8;

    // Local: the modulator's baseband, at the demodulator's 24 kHz
    std::vector<int16_t> wire;
    {
        P25::Modulator mod;
        mod.init();
        mod.setSampleSink(
            [](const int16_t *samples, size_t count, void *context) {
                auto &out = *static_cast<std::vector<int16_t> *>(context);
                out.insert(out.end(), samples, samples + count);
            },
            &wire);
        p25Transmit(mod, FRAMES);
    }

    std::vector<std::vector<uint8_t>> local;
    {
        P25::Demodulator demod;
        demod.init();
        for (size_t i = 0; i < 2400; i++)
            demod.sample(0);
        for (size_t i = 0; i < wire.size(); i += 2) {
            if (demod.sample(wire[i]))
                p25Take(demod, local);
        }
        for (size_t i = 0; i < 2400; i++) {
            if (demod.sample(0))
                p25Take(demod, local);
        }
    }

    // Remote: the same frames through a symbol sink, back through a source
    M17DspFake dsp({});
    {
        Modem::SymbolSink sink(
            M17DspFake::TX_OPS, &dsp,
            Modem::Demodulator::streamFormat(P25::Demodulator::profile()));
        P25::Modulator mod;
        mod.setSymbolSink(&sink);
        mod.init();
        p25Transmit(mod, FRAMES);
        REQUIRE(mod.failed() == false);
    }

    rawSource source;
    source.fill(dsp.txSymbols, 4);
    std::vector<std::vector<uint8_t>> remote;
    size_t locks = 0;
    {
        P25::Demodulator demod;
        demod.setSymbolSource(RAW_OPS, &source);
        demod.init();
        demod.startBasebandSampling();
        drive(
            demod, [&]() { return source.done() == false; },
            [&]() { p25Take(demod, remote); }, locks);
        demod.terminate();
    }

    REQUIRE(local.size() == FRAMES);
    REQUIRE(locks == 1);
    REQUIRE(remote == local);
}

/*
 * D-STAR: a mode that frames the bit stream itself, demod_ops::stream(),
 * after Acquire::PATTERN.
 */
TEST_CASE("D-STAR through a remote modem decodes header, frames and end",
          "[modem][remote][dstar]")
{
    using namespace DStar;
    static constexpr size_t FRAMES = 2 * SUPERFRAME_FRAMES;
    static const char *const MESSAGE = "OpenRTX remote modem";

    Header header;
    header.setRpt2("DIRECT");
    header.setRpt1("DIRECT");
    header.setUr("CQCQCQ");
    header.setMy("N0CALL");
    header.setSuffix("RTX");
    header.updateCrc();

    M17DspFake dsp({});
    {
        FrameEncoder enc;
        codedHeader_t coded;
        enc.setMessage(MESSAGE);
        enc.encodeHeader(header, coded);

        Modem::SymbolSink sink(
            M17DspFake::TX_OPS, &dsp,
            Modem::Demodulator::streamFormat(DStar::Demodulator::profile()));
        Modulator mod;
        mod.setSymbolSink(&sink);
        mod.init();
        REQUIRE(mod.start());
        mod.sendPreamble();
        mod.sendHeader(coded);
        for (size_t i = 0; i < FRAMES; i++) {
            frame_t f;
            enc.encodeFrame(SILENCE.data(), f);
            mod.sendFrame(f);
        }
        mod.sendEnd();
        mod.stop();
        REQUIRE(mod.failed() == false);
    }

    REQUIRE(dsp.txLevels == 2);
    rawSource source;
    source.fill(dsp.txSymbols, 2);

    Demodulator demod;
    FrameDecoder dec;
    size_t headers = 0;
    size_t frames = 0;
    size_t locks = 0;
    bool end = false;
    std::string text;

    demod.setSymbolSource(RAW_OPS, &source);
    demod.init();
    demod.startBasebandSampling();
    drive(
        demod, [&]() { return source.done() == false; },
        [&]() {
            if (demod.headerReady()) {
                Header h;
                REQUIRE(dec.decodeHeader(demod.getHeader(), h) >= 0);
                REQUIRE(memcmp(h.data(), header.data(), HEADER_SIZE) == 0);
                headers++;
                dec.reset();
            }
            if (demod.frameReady()) {
                frames++;
                if (dec.decodeFrame(demod.getFrame()) == SlowDataEvent::TEXT)
                    text = dec.slowData().message();
            }
            end |= demod.endReceived();
        },
        locks);
    demod.terminate();

    REQUIRE(headers == 1);
    REQUIRE(frames == FRAMES);
    REQUIRE(text == MESSAGE);
    REQUIRE(end);
}

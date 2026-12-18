/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The ID-5100's DSP as the symbol modem of P25 and D-STAR (dsp_phy.c): the
 * symbols a modulator sends become OP_PHY_TX frames, which a fake DSP
 * reads back into symbols and returns as OP_PHY_RX messages, and the
 * demodulator gets the same frames through the receive queue as through a
 * plain symbol stream.
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <string>
#include <vector>

#include "platform/targets/ID5100_main/dsp_phy.h"
#include "protocols/DSTAR/Demodulator.hpp"
#include "protocols/DSTAR/FrameDecoder.hpp"
#include "protocols/DSTAR/FrameEncoder.hpp"
#include "protocols/DSTAR/Header.hpp"
#include "protocols/DSTAR/Modulator.hpp"
#include "protocols/P25/modem/Demodulator.hpp"
#include "protocols/P25/modem/Modulator.hpp"
#include "protocols/P25/modem/Nid.hpp"
#include "protocols/modem/Demodulator.hpp"
#include "protocols/modem/SymbolSink.hpp"

/**
 * The DSP's end of the link: what it got as OP_PHY_TX frames, and the
 * OP_PHY_RX messages it sends back of the same symbols.
 */
struct fakeDsp {
    std::vector<std::vector<uint8_t>> txFrames; ///< OP_PHY_TX, as sent
    std::vector<uint8_t> symbols;               ///< Their symbols' bits
    uint8_t mode = 0;
    uint8_t levels = 0;
    uint8_t seq = 0;
    int writeResult = 0;

    static int start(void *priv, struct symbolFormat *format)
    {
        auto *dsp = static_cast<fakeDsp *>(priv);
        dsp->mode = dspPhy_modeOf(format);
        if (dsp->mode == 0)
            return -ENOTSUP;

        dsp->levels = format->levels;
        format->chunk = DSPPHY_TX_CHUNK;
        return 0;
    }

    static int write(void *priv, const uint8_t *bits, size_t count,
                     uint32_t waitMs)
    {
        (void)waitMs;
        auto *dsp = static_cast<fakeDsp *>(priv);
        if (dsp->writeResult != 0)
            return dsp->writeResult;

        uint8_t f[DSPPHY_TX_FRAME_MAX];
        const size_t n = dspPhy_buildTx(f, dsp->mode, dsp->seq++, bits, count,
                                        dsp->levels);
        REQUIRE(n > 0);
        dsp->txFrames.emplace_back(f, f + n);
        return 0;
    }

    static void drain(void *priv)
    {
        (void)priv;
    }

    static void stop(void *priv)
    {
        (void)priv;
    }

    /** Read the frames back as the DSP's firmware does. */
    void unpack()
    {
        for (const auto &f : txFrames) {
            REQUIRE(f[0] == f.size() - 1);
            REQUIRE(f[1] == OP_PHY_TX);
            REQUIRE(f[2 + PHT_MODE] == mode);
            REQUIRE(f.back() == 0xFF);
            const size_t count = f[2 + PHT_COUNT];
            const uint8_t *bits = &f[2 + PHT_BITS];
            for (size_t i = 0; i < count; i++) {
                if (levels == 4)
                    symbols.push_back((bits[i / 4] >> (6 - (2 * (i % 4)))) & 3);
                else
                    symbols.push_back((bits[i / 8] >> (7 - (i % 8))) & 1);
            }
        }
    }

    /**
     * Send the symbols back as OP_PHY_RX messages of a band, chunk symbols
     * each, from symbol at on, the first breaking the stream and the last
     * ending the lock, until the main's queue is full.
     */
    void receive(struct dspPhyRx &rx, uint8_t band, size_t chunk, size_t &at,
                 size_t &pushed)
    {
        static constexpr int8_t FOUR[] = { +1, +3, -1, -3 };

        while (at < symbols.size()) {
            const size_t n = std::min(chunk, symbols.size() - at);
            std::vector<uint8_t> p(PHR_SYMBOLS + n);
            p[PHR_MODE] = mode;
            p[PHR_BAND] = band;
            p[PHR_SEQ] = static_cast<uint8_t>(pushed);
            p[PHR_FLAGS] = 0;
            if (at == 0)
                p[PHR_FLAGS] |= PHF_BREAK;
            if (at + n >= symbols.size())
                p[PHR_FLAGS] |= PHF_END;
            p[PHR_START] = 0;
            p[PHR_SYNC_AT] = 0xFF;
            p[PHR_QUALITY] = 2;
            p[PHR_INFO] = 0;
            p[PHR_NSYM] = static_cast<uint8_t>(n);
            for (size_t i = 0; i < n; i++) {
                const uint8_t b = symbols[at + i];
                const int level = (levels == 4) ? FOUR[b & 3] :
                                                  ((b != 0) ? -3 : +3);
                p[PHR_SYMBOLS + i] = static_cast<uint8_t>(
                    static_cast<int8_t>((level * RX_SOFT_OUTER) / 3));
            }
            if (dspPhy_rxPush(&rx, p.data(), p.size()) == false)
                return;
            pushed++;
            at += n;
        }
    }
};

static const struct symbol_sink_ops FAKE_TX = {
    fakeDsp::start,
    fakeDsp::write,
    fakeDsp::drain,
    fakeDsp::stop,
};

/**
 * The main's side: the receive queue as the symbol source dsp_host.c makes
 * of it, the messages fed in as the link's interrupt would, a few at a
 * time between reads.
 */
struct phySource {
    struct dspPhyRx rx = {};
    fakeDsp *dsp = nullptr;
    uint8_t band = 0;
    size_t chunk = 144;
    size_t at = 0;
    size_t pushed = 0;

    static int start(void *priv, struct symbolFormat *format)
    {
        auto *src = static_cast<phySource *>(priv);
        const uint8_t mode = dspPhy_modeOf(format);
        if (mode == 0)
            return -ENOTSUP;

        dspPhy_sourceFormat(format);
        dspPhy_rxReset(&src->rx, mode, src->band);
        return 0;
    }

    static void stop(void *priv)
    {
        dspPhy_rxReset(&static_cast<phySource *>(priv)->rx, 0, 0);
    }

    static int read(void *priv, struct softSymbol *out, size_t max,
                    uint32_t waitMs)
    {
        (void)waitMs;
        auto *src = static_cast<phySource *>(priv);
        src->dsp->receive(src->rx, src->band, src->chunk, src->at, src->pushed);
        return static_cast<int>(dspPhy_rxTake(&src->rx, out, max));
    }
};

static const struct symbol_source_ops PHY_RX = {
    phySource::start,
    phySource::stop,
    phySource::read,
};

template <class Demod, class Take>
static void drive(Demod &demod, Take take, size_t &locks, bool invert = false)
{
    bool locked = false;

    for (size_t i = 0; i < 4000; i++) {
        if (demod.update(invert))
            take();
        if (demod.isLocked() && (locked == false))
            locks++;
        locked = demod.isLocked();
    }
}

TEST_CASE("The DSP's physical layer of each stream of the engine",
          "[id5100][dsp][phy]")
{
    const struct symbolFormat p25 =
        Modem::Demodulator::streamFormat(P25::Demodulator::profile());
    const struct symbolFormat dstar =
        Modem::Demodulator::streamFormat(DStar::Demodulator::profile());

    REQUIRE(dspPhy_modeOf(&p25) == MODE_P25);
    REQUIRE(dspPhy_modeOf(&dstar) == MODE_DSTAR);

    struct symbolFormat dmr = p25;
    dmr.deviation = 1944;
    REQUIRE(dspPhy_modeOf(&dmr) == MODE_DMR);

    // M17 has its own messages; nothing else is the DSP's
    struct symbolFormat m17 = p25;
    m17.deviation = 2400;
    REQUIRE(dspPhy_modeOf(&m17) == 0);
    struct symbolFormat slow = p25;
    slow.symbolRate = 2400;
    REQUIRE(dspPhy_modeOf(&slow) == 0);
}

TEST_CASE("OP_PHY_TX frames pack the symbols as the sink does",
          "[id5100][dsp][phy]")
{
    uint8_t f[DSPPHY_TX_FRAME_MAX];
    const uint8_t bits[] = { 0x1B, 0xE4 };

    // Eight 4-level symbols: two bytes
    size_t n = dspPhy_buildTx(f, MODE_P25, 7, bits, 8, 4);
    REQUIRE(n == 2 + PHT_BITS + 2 + 1);
    REQUIRE(f[0] == n - 1);
    REQUIRE(f[1] == OP_PHY_TX);
    REQUIRE(f[2 + PHT_MODE] == MODE_P25);
    REQUIRE(f[2 + PHT_SEQ] == 7);
    REQUIRE(f[2 + PHT_FLAGS] == 0);
    REQUIRE(f[2 + PHT_COUNT] == 8);
    REQUIRE(f[2 + PHT_BITS] == 0x1B);
    REQUIRE(f[2 + PHT_BITS + 1] == 0xE4);
    REQUIRE(f[n - 1] == 0xFF);

    // Nine 2-level symbols: two bytes
    n = dspPhy_buildTx(f, MODE_DSTAR, 0, bits, 9, 2);
    REQUIRE(f[2 + PHT_COUNT] == 9);
    REQUIRE(n == 2 + PHT_BITS + 2 + 1);

    // The longest chunk fits LEN; nothing else goes out
    std::vector<uint8_t> many(DSPPHY_TX_CHUNK / 4, 0x55);
    n = dspPhy_buildTx(f, MODE_DMR, 0, many.data(), DSPPHY_TX_CHUNK, 4);
    REQUIRE(n == DSPPHY_TX_FRAME_MAX);
    REQUIRE(f[0] <= 0xFE);
    REQUIRE(dspPhy_buildTx(f, MODE_DMR, 0, many.data(), 0, 4) == 0);
    REQUIRE(dspPhy_buildTx(f, MODE_DMR, 0, many.data(), DSPPHY_TX_CHUNK + 1, 4)
            == 0);
    REQUIRE(dspPhy_buildTx(f, MODE_DMR, 0, many.data(), 4, 3) == 0);
}

TEST_CASE("The receive queue takes its mode and band, and breaks a lock",
          "[id5100][dsp][phy]")
{
    struct dspPhyRx rx = {};
    dspPhy_rxReset(&rx, MODE_P25, 1);

    std::vector<uint8_t> p(PHR_SYMBOLS + 3);
    p[PHR_MODE] = MODE_P25;
    p[PHR_BAND] = 1;
    p[PHR_FLAGS] = PHF_BREAK | PHK_P25_FS;
    p[PHR_QUALITY] = 0;
    p[PHR_NSYM] = 3;
    p[PHR_SYMBOLS] = 96;
    p[PHR_SYMBOLS + 1] = static_cast<uint8_t>(-32);
    p[PHR_SYMBOLS + 2] = 32;

    // Another band, another mode, a bad length: dropped
    std::vector<uint8_t> other = p;
    other[PHR_BAND] = 0;
    REQUIRE(dspPhy_rxPush(&rx, other.data(), other.size()) == false);
    other = p;
    other[PHR_MODE] = MODE_DSTAR;
    REQUIRE(dspPhy_rxPush(&rx, other.data(), other.size()) == false);
    REQUIRE(dspPhy_rxPush(&rx, p.data(), p.size() - 1) == false);

    REQUIRE(dspPhy_rxPush(&rx, p.data(), p.size()));
    p[PHR_SEQ] = 2; // one lost on the link
    p[PHR_FLAGS] = PHF_END;
    p[PHR_QUALITY] = DSPPHY_QUALITY_NOISE;
    REQUIRE(dspPhy_rxPush(&rx, p.data(), p.size()));

    struct softSymbol s[16];
    REQUIRE(dspPhy_rxTake(&rx, s, 2) == 2);
    REQUIRE(s[0].value == 96);
    REQUIRE(s[0].flags == SYMBOL_BREAK);
    REQUIRE(s[0].reliability == SYMBOL_RELIABLE);
    REQUIRE(s[1].value == -32);
    REQUIRE(s[1].flags == 0);

    // The rest, the noisy message erased, then the end of the lock
    REQUIRE(dspPhy_rxTake(&rx, s, 16) == 5);
    REQUIRE(s[0].value == 32);
    REQUIRE(s[1].reliability == 0);
    REQUIRE(s[4].flags == (SYMBOL_EMPTY | SYMBOL_BREAK));
    REQUIRE(dspPhy_rxTake(&rx, s, 16) == 0);

    REQUIRE(rx.messages == 2);
    REQUIRE(rx.locks == 1);
    REQUIRE(rx.gaps == 1);
    REQUIRE(rx.lastKind == PHK_P25_FS);

    // A full queue drops
    for (size_t i = 0; i < DSPPHY_RX_SLOTS - 1; i++)
        REQUIRE(dspPhy_rxPush(&rx, p.data(), p.size()));
    REQUIRE(dspPhy_rxPush(&rx, p.data(), p.size()) == false);
    REQUIRE(rx.drops == 1);

    // A reset empties it, and none is taken without a mode
    dspPhy_rxReset(&rx, 0, 0);
    REQUIRE(dspPhy_rxTake(&rx, s, 16) == 0);
    REQUIRE(dspPhy_rxPush(&rx, p.data(), p.size()) == false);
}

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

TEST_CASE("P25 through the DSP's physical layer gives the units sent",
          "[id5100][dsp][phy][p25]")
{
    static constexpr uint32_t FRAMES = 8;

    fakeDsp dsp;
    std::vector<P25::frame_t> sent;
    {
        Modem::SymbolSink sink(
            FAKE_TX, &dsp,
            Modem::Demodulator::streamFormat(P25::Demodulator::profile()));
        P25::Modulator mod;
        mod.setSymbolSink(&sink);
        mod.init();
        uint32_t rng = 0x1234;
        REQUIRE(mod.start());
        mod.sendPreamble();
        for (uint32_t i = 0; i < FRAMES; i++) {
            sent.push_back(p25Frame(i, rng));
            mod.sendFrame(sent.back());
        }
        mod.sendPreamble();
        mod.stop();
        REQUIRE(mod.failed() == false);
    }

    REQUIRE(dsp.mode == MODE_P25);
    REQUIRE(dsp.levels == 4);
    dsp.unpack();

    phySource src;
    src.dsp = &dsp;
    src.band = 1;
    std::vector<std::vector<uint8_t>> units;
    size_t locks = 0;
    {
        P25::Demodulator demod;
        demod.setSymbolSource(PHY_RX, &src);
        demod.init();
        demod.startBasebandSampling();
        drive(
            demod,
            [&]() {
                const uint8_t *raw = demod.getRawUnit();
                units.emplace_back(raw, raw + demod.getFrameLength());
                demod.getFrame();
            },
            locks,
            // As OpMode_P25 asks by default for a local baseband
            // (CONFIG_P25_RX_INVERT): the DSP's symbols stay as they are
            true);
        demod.terminate();
    }

    REQUIRE(src.at == dsp.symbols.size());
    REQUIRE(src.rx.gaps == 0);
    REQUIRE(locks == 1);
    REQUIRE(units.size() == FRAMES);
    for (size_t i = 0; i < FRAMES; i++)
        REQUIRE(memcmp(units[i].data(), sent[i].data(), units[i].size()) == 0);
}

TEST_CASE("D-STAR through the DSP's physical layer decodes header, frames "
          "and end",
          "[id5100][dsp][phy][dstar]")
{
    using namespace DStar;
    static constexpr size_t FRAMES = 2 * SUPERFRAME_FRAMES;
    static const char *const MESSAGE = "ID-5100 via its DSP!";

    Header header;
    header.setRpt2("DIRECT");
    header.setRpt1("DIRECT");
    header.setUr("CQCQCQ");
    header.setMy("N0CALL");
    header.setSuffix("5100");
    header.updateCrc();

    fakeDsp dsp;
    {
        FrameEncoder enc;
        codedHeader_t coded;
        enc.setMessage(MESSAGE);
        enc.encodeHeader(header, coded);

        Modem::SymbolSink sink(
            FAKE_TX, &dsp,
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

    REQUIRE(dsp.mode == MODE_DSTAR);
    REQUIRE(dsp.levels == 2);
    dsp.unpack();

    phySource src;
    src.dsp = &dsp;
    src.chunk = 96;
    Demodulator demod;
    FrameDecoder dec;
    size_t headers = 0;
    size_t frames = 0;
    size_t locks = 0;
    bool end = false;
    std::string text;

    demod.setSymbolSource(PHY_RX, &src);
    demod.init();
    demod.startBasebandSampling();
    drive(
        demod,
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

/*
 * The DSP's own messages for the call vectors (id5100-dsp phy_msgdump,
 * normal and PHY_INVERT=1): the first call after the DSP starts, on POL 0,
 * through an inverted discriminator gives the same as through a normal
 * one. P25's and D-STAR's syncwords tell the polarity at the first lock.
 */
static std::vector<std::vector<uint8_t>> recorded(const char *name)
{
    std::vector<std::vector<uint8_t>> msgs;
    FILE *f = std::fopen((std::string(ASSET_DIR) + "/" + name).c_str(), "rb");
    REQUIRE(f != nullptr);
    int n;
    while ((n = std::fgetc(f)) != EOF) {
        std::vector<uint8_t> m(static_cast<size_t>(n));
        REQUIRE(std::fread(m.data(), 1, m.size(), f) == m.size());
        msgs.push_back(m);
    }
    std::fclose(f);
    return msgs;
}

struct replaySource {
    struct dspPhyRx rx = {};
    std::vector<std::vector<uint8_t>> msgs;
    size_t next = 0;

    static int start(void *priv, struct symbolFormat *format)
    {
        auto *src = static_cast<replaySource *>(priv);
        dspPhy_sourceFormat(format);
        dspPhy_rxReset(&src->rx, dspPhy_modeOf(format), 0);
        return 0;
    }

    static void stop(void *priv)
    {
        dspPhy_rxReset(&static_cast<replaySource *>(priv)->rx, 0, 0);
    }

    static int read(void *priv, struct softSymbol *out, size_t max,
                    uint32_t waitMs)
    {
        (void)waitMs;
        auto *src = static_cast<replaySource *>(priv);
        while ((src->next < src->msgs.size())
               && dspPhy_rxPush(&src->rx, src->msgs[src->next].data(),
                                src->msgs[src->next].size()))
            src->next++;
        return static_cast<int>(dspPhy_rxTake(&src->rx, out, max));
    }
};

static const struct symbol_source_ops REPLAY_RX = {
    replaySource::start,
    replaySource::stop,
    replaySource::read,
};

static size_t p25Units(const char *asset, size_t &nids)
{
    replaySource src;
    src.msgs = recorded(asset);
    P25::Demodulator demod;
    size_t units = 0, locks = 0;
    nids = 0;
    demod.setSymbolSource(REPLAY_RX, &src);
    demod.init();
    demod.startBasebandSampling();
    drive(
        demod,
        [&]() {
            const uint8_t *raw = demod.getRawUnit();
            uint8_t nid[8];
            uint16_t nac;
            uint8_t duid;
            P25::Nid::fromFrame(raw, nid);
            if (P25::Nid::decode(nid, nac, duid) && (nac == 0x293))
                nids++;
            units++;
            demod.getFrame();
        },
        locks, true);
    demod.terminate();
    REQUIRE(src.next == src.msgs.size());
    return units;
}

TEST_CASE("P25 through an inverted discriminator: the first call is whole",
          "[id5100][dsp][phy][p25][polarity]")
{
    size_t nidsN, nidsI;
    const size_t normal = p25Units("id5100_p25_call.phr", nidsN);
    const size_t inverted = p25Units("id5100_p25_call_inv.phr", nidsI);
    // HDU, 28 LDU1/LDU2 pairs, TDU
    REQUIRE(normal >= 57);
    REQUIRE(nidsN >= 57);
    REQUIRE(inverted == normal);
    REQUIRE(nidsI == nidsN);
}

static void dstarCall(const char *asset, size_t &headers, size_t &frames,
                      bool &end)
{
    using namespace DStar;
    replaySource src;
    src.msgs = recorded(asset);
    Demodulator demod;
    size_t locks = 0;
    headers = frames = 0;
    end = false;
    demod.setSymbolSource(REPLAY_RX, &src);
    demod.init();
    demod.startBasebandSampling();
    drive(
        demod,
        [&]() {
            if (demod.headerReady()) {
                FrameDecoder dec;
                Header h;
                if (dec.decodeHeader(demod.getHeader(), h) >= 0)
                    headers++;
            }
            if (demod.frameReady()) {
                demod.getFrame();
                frames++;
            }
            end |= demod.endReceived();
        },
        locks);
    demod.terminate();
    REQUIRE(src.next == src.msgs.size());
}

TEST_CASE("D-STAR through an inverted discriminator: the first call is whole",
          "[id5100][dsp][phy][dstar][polarity]")
{
    size_t hN, fN, hI, fI;
    bool eN, eI;
    dstarCall("id5100_dstar_call.phr", hN, fN, eN);
    dstarCall("id5100_dstar_call_inv.phr", hI, fI, eI);
    REQUIRE(hN == 1);
    REQUIRE(fN == 504);
    REQUIRE(eN);
    REQUIRE(hI == hN);
    REQUIRE(fI == fN);
    REQUIRE(eI == eN);
}

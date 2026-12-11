/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <vector>

#include "M17Signal.hpp"
#include "NoisyChannel.hpp"
#include "core/dsp_kernels.h"
#include "protocols/M17/Demodulator.hpp"
#include "protocols/P25/modem/Constants.hpp"
#include "protocols/P25/modem/Demodulator.hpp"
#include "protocols/P25/modem/Modulator.hpp"
#include "protocols/P25/modem/Nid.hpp"
#include "protocols/modem/SequenceSupervisor.hpp"

using namespace M17Signal;

/**
 * Everything a demodulator delivered: every frame, and the sample index of
 * every lock change.
 */
struct Received {
    std::vector<std::vector<uint8_t>> frames;
    std::vector<size_t> lockChanges;

    bool operator==(const Received &other) const
    {
        return (frames == other.frames) && (lockChanges == other.lockChanges);
    }
};

static std::vector<int16_t> decimate(const std::vector<int16_t> &in)
{
    std::vector<int16_t> out;
    for (size_t i = 0; i < in.size(); i += 2)
        out.push_back(in[i]);
    return out;
}

template <typename Demod, typename Deliver>
static Received receive(Demod &demod, const std::vector<int16_t> &rx,
                        Deliver deliver)
{
    Received r;
    bool locked = false;

    for (size_t i = 0; i < rx.size(); i++) {
        if (demod.sample(rx[i], false))
            r.frames.push_back(deliver(demod));

        if (demod.isLocked() != locked) {
            locked = demod.isLocked();
            r.lockChanges.push_back(i);
        }
    }

    return r;
}

/**
 * Something for a demodulator to learn the wrong things from: a strong
 * signal far off centre, as on a channel left for another, in noise, and
 * cut in the middle so that the demodulator is still locked on it.
 */
static std::vector<int16_t> otherChannel(const std::vector<int16_t> &signal,
                                         const uint32_t seed)
{
    NoisyChannel channel(24000, seed, 3000.0f, 200.0f);
    std::vector<float> offset((2 * signal.size()) / 3);
    for (size_t i = 0; i < offset.size(); i++)
        offset[i] = 3.0f * signal[i] + 9000.0f;
    channel.transmit(offset);
    return channel.samples();
}

static std::vector<int16_t> p25Voice(const uint32_t frames = 6)
{
    std::vector<int16_t> wire;
    P25::Modulator mod;
    mod.init();
    mod.setSampleSink(
        [](const int16_t *samples, size_t count, void *context) {
            auto &out = *static_cast<std::vector<int16_t> *>(context);
            out.insert(out.end(), samples, samples + count);
        },
        &wire);
    REQUIRE(mod.start());
    mod.sendPreamble();

    uint32_t rng = 0x1234;
    for (uint32_t i = 0; i < frames; i++) {
        P25::frame_t f;
        for (auto &b : f) {
            rng = 0x41C64E6D * rng + 0x3039;
            b = static_cast<uint8_t>(rng >> 16);
        }
        for (size_t j = 0; j < P25::FS_SYNC_BYTES.size(); j++)
            f[j] = P25::FS_SYNC_BYTES[j];
        uint8_t nid[P25::Nid::BYTES];
        P25::Nid::encode(
            0x293, (i & 1) ? P25::Nid::DUID_LDU2 : P25::Nid::DUID_LDU1, nid);
        P25::Nid::toFrame(nid, f.data());
        mod.sendFrame(f);
    }

    mod.sendPreamble();
    mod.stop();
    return decimate(wire);
}

static std::vector<int16_t> m17Voice()
{
    M17NoisyChannel channel(77);
    channel.idle(0.1);
    channel.transmit(m17Symbols(voiceFrames(12)), 0);
    channel.idle(0.1);
    return decimate(channel.samples());
}

/*
 * The retune contract: whatever a demodulator heard before, after reset()
 * it receives a signal exactly as a new one does. The P25 receive wedge
 * after a trunked call ended "lost" is the bug this rules out: estimates
 * learned on the voice channel survived the return to the control
 * channel.
 */
TEST_CASE("P25 demodulator forgets everything at a retune", "[modem][retune]")
{
    const std::vector<int16_t> signal = p25Voice();
    const std::vector<int16_t> before = otherChannel(signal, 4242);
    auto deliver = [](P25::Demodulator &d) {
        const uint8_t *raw = d.getRawUnit();
        std::vector<uint8_t> unit(raw, raw + d.getFrameLength());
        d.getFrame();
        return unit;
    };

    P25::Demodulator fresh;
    fresh.init();
    Received expected = receive(fresh, signal, deliver);
    REQUIRE(expected.frames.size() >= 6);

    P25::Demodulator used;
    used.init();
    receive(used, before, deliver);
    used.reset();
    REQUIRE(receive(used, signal, deliver) == expected);

    // Without the reset the history shows: the contract is what makes the
    // two receptions equal.
    P25::Demodulator stale;
    stale.init();
    receive(stale, before, deliver);
    REQUIRE_FALSE(receive(stale, signal, deliver) == expected);
}

/*
 * The trunk retune: a CQPSK simulcast voice channel left mid-call for the
 * control channel. The modulation is the system's and stays set across the
 * retune; the fold period, the levels and the lock learned on the voice
 * channel must not.
 */
TEST_CASE("P25 demodulator forgets the voice channel at a trunk retune",
          "[modem][retune][p25]")
{
    const auto CQPSK = P25::Demodulator::Modulation::CQPSK;
    const std::vector<int16_t> control = p25Voice();
    const std::vector<int16_t> voice = otherChannel(control, 4343);
    auto deliver = [](P25::Demodulator &d) {
        const uint8_t *raw = d.getRawUnit();
        std::vector<uint8_t> unit(raw, raw + d.getFrameLength());
        d.getFrame();
        return unit;
    };

    P25::Demodulator fresh;
    fresh.init();
    fresh.setModulation(CQPSK);
    Received expected = receive(fresh, control, deliver);
    REQUIRE(expected.frames.size() >= 6);

    P25::Demodulator used;
    used.init();
    used.setModulation(CQPSK);
    receive(used, voice, deliver);
    REQUIRE(used.isLocked());
    used.reset();
    REQUIRE(receive(used, control, deliver) == expected);

    P25::Demodulator stale;
    stale.init();
    stale.setModulation(CQPSK);
    receive(stale, voice, deliver);
    REQUIRE_FALSE(receive(stale, control, deliver) == expected);
}

TEST_CASE("M17 demodulator forgets everything at a retune", "[modem][retune]")
{
    const std::vector<int16_t> signal = m17Voice();
    const std::vector<int16_t> before = otherChannel(signal, 4343);
    auto deliver = [](M17::Demodulator &d) {
        const M17::frame_t &frame = d.getFrame();
        return std::vector<uint8_t>(frame.begin(), frame.end());
    };

    M17::Demodulator fresh;
    fresh.init();
    Received expected = receive(fresh, signal, deliver);
    REQUIRE(expected.frames.size() >= 12);

    M17::Demodulator used;
    used.init();
    receive(used, before, deliver);
    used.reset();
    REQUIRE(receive(used, signal, deliver) == expected);

    M17::Demodulator stale;
    stale.init();
    receive(stale, before, deliver);
    REQUIRE_FALSE(receive(stale, signal, deliver) == expected);
}

TEST_CASE("DSP kernels accumulate in order", "[modem][kernels]")
{
    // A circular buffer read from index 3, every second sample.
    static constexpr int16_t BUF[] = { 10, 20, 30, 40, 50, 60 };
    static constexpr int8_t PATTERN[] = { +3, -1, +1 };
    int32_t corr = dspKernels.correlateS16(BUF, 6, 3, 2, PATTERN, 3);
    REQUIRE(corr == (3 * 40) - 60 + 20);
}

/*
 * Receive sessions in a row on one channel: each a P25 transmission after a
 * gap of open-squelch noise, as the receiver hears a conversation. Every
 * session must frame as the first one does, whether the demodulator runs
 * through the gaps or is re-armed (reset) for each session.
 */
TEST_CASE("P25 demodulator frames every session of a conversation",
          "[modem][retune][p25]")
{
    static constexpr size_t SESSIONS = 6;
    const std::vector<int16_t> signal = p25Voice();
    std::vector<float> wave(signal.begin(), signal.end());
    auto deliver = [](P25::Demodulator &d) {
        const uint8_t *raw = d.getRawUnit();
        std::vector<uint8_t> unit(raw, raw + d.getFrameLength());
        d.getFrame();
        return unit;
    };

    for (const auto modulation : { P25::Demodulator::Modulation::C4FM,
                                   P25::Demodulator::Modulation::CQPSK }) {
        std::vector<std::vector<int16_t>> sessions;
        for (size_t s = 0; s < SESSIONS; s++) {
            NoisyChannel channel(24000, 5000 + s, 3000.0f, 200.0f);
            channel.idle(0.3 + (0.1 * s));
            channel.transmit(wave);
            channel.idle(0.2);
            sessions.push_back(channel.samples());
        }

        P25::Demodulator through;
        through.init();
        through.setModulation(modulation);

        P25::Demodulator rearmed;
        rearmed.init();
        rearmed.setModulation(modulation);

        for (size_t s = 0; s < SESSIONS; s++) {
            P25::Demodulator fresh;
            fresh.init();
            fresh.setModulation(modulation);
            Received expected = receive(fresh, sessions[s], deliver);
            REQUIRE(expected.frames.size() >= 6);

            rearmed.reset();
            REQUIRE(receive(rearmed, sessions[s], deliver) == expected);
            REQUIRE(receive(through, sessions[s], deliver).frames.size()
                    >= expected.frames.size());
        }
    }
}

/*
 * A sequence detector that only counts what the engine asks of it, under a
 * mode that frames P25 voice with fixed-length frames: enough for the
 * engine to lock, to lose the lock and to hear signalOk().
 */
struct seqCount {
    uint32_t resets;
    uint32_t reloads;
};

static void seqCountReset(void *ctx)
{
    static_cast<struct seqCount *>(ctx)->resets++;
}

static void seqCountReload(void *ctx)
{
    static_cast<struct seqCount *>(ctx)->reloads++;
}

static bool seqCountStep(void *ctx, const int16_t first, const int16_t second,
                         struct Modem::mlseSymbol *out)
{
    (void)ctx;
    (void)first;
    (void)second;
    (void)out;
    return false;
}

static const struct Modem::seqdet_ops SEQ_COUNT_OPS = {
    seqCountReset,  // reset
    seqCountReload, // reload
    seqCountStep,   // step
};

static uint8_t seqSlice(void *priv, float value,
                        const struct Modem::modemLevels *levels, uint8_t *soft)
{
    (void)priv;
    soft[0] = 0;
    soft[1] = 0;

    // TIA dibit map: +3 = 01, +1 = 00, -1 = 10, -3 = 11.
    if (value > (2.0f * levels->outerPos) / 3.0f)
        return 0x01;
    if (value < (2.0f * levels->outerNeg) / 3.0f)
        return 0x03;
    if (value > levels->zero)
        return 0x00;
    return 0x02;
}

static uint8_t seqSyncCheck(void *priv, const uint8_t *frame)
{
    (void)priv;
    size_t errors = 0;
    for (size_t i = 0; i < P25::FS_SYNC_BYTES.size(); i++)
        errors += __builtin_popcount(frame[i] ^ P25::FS_SYNC_BYTES[i]);

    if (errors > P25::FS_MAX_DISTANCE)
        return 0;

    return Modem::SYNC_LEVELS | Modem::SYNC_LOCK;
}

static struct Modem::frameStatus seqFrameLength(void *priv,
                                                const uint8_t *frame,
                                                const uint8_t *soft,
                                                size_t symbols)
{
    (void)priv;
    (void)frame;
    (void)soft;
    (void)symbols;
    return { P25::FRAME_SYMBOLS, true, false };
}

static const struct Modem::demod_ops SEQ_MODE_OPS = {
    seqSlice,       // slice
    seqSyncCheck,   // syncCheck
    seqFrameLength, // frameLength
    nullptr,        // unlock
    nullptr,        // reset
    nullptr,        // acquired
    nullptr,        // stream
};

/* Feed a baseband; count the frames, the locks taken and the locks lost */
struct seqRun {
    size_t frames;
    size_t locks;
    size_t unlocks;
};

static struct seqRun seqReceive(Modem::Demodulator &demod,
                                const std::vector<int16_t> &rx,
                                const bool confirm)
{
    struct seqRun run = { 0, 0, 0 };
    bool locked = demod.isLocked();

    for (size_t i = 0; i < rx.size(); i++) {
        if (demod.sample(rx[i], false)) {
            demod.consume();
            run.frames++;
            if (confirm)
                demod.signalOk();
        }

        if (demod.isLocked() != locked) {
            locked = demod.isLocked();
            if (locked)
                run.locks++;
            else
                run.unlocks++;
        }
    }

    return run;
}

TEST_CASE("Modem engine resets and reloads a sequence detector",
          "[modem][mlse]")
{
    struct Modem::modemProfile profile = P25::Demodulator::profile();
    profile.equaliser = Modem::Equaliser::MLSE;
    struct seqCount count = { 0, 0 };
    Modem::Demodulator demod(profile, SEQ_MODE_OPS, nullptr);
    demod.setSequenceDetector(SEQ_COUNT_OPS, &count);
    demod.init();

    SECTION("a retune resets it and reloads its table")
    {
        const struct seqCount before = count;
        demod.reset();
        REQUIRE(count.resets == before.resets + 1);
        REQUIRE(count.reloads == before.reloads + 1);
    }

    SECTION("a lost lock reloads its table")
    {
        // Six frames, 1.1 s: under the quiet limit
        const std::vector<int16_t> signal = p25Voice(6);
        std::vector<int16_t> silence(24000, 0);
        const struct seqCount before = count;
        struct seqRun run = seqReceive(demod, signal, false);
        REQUIRE(run.locks == 1);
        REQUIRE(run.unlocks == 0);
        run = seqReceive(demod, silence, false);
        REQUIRE(run.unlocks == 1);
        REQUIRE(count.reloads == before.reloads + 1);
        REQUIRE(count.resets == before.resets);
    }

    SECTION("a lock the mode does not confirm for 1.5 s is dropped")
    {
        // Twelve frames, 2.2 s
        const std::vector<int16_t> signal = p25Voice(12);
        const struct seqCount before = count;
        struct seqRun run = seqReceive(demod, signal, false);
        REQUIRE(run.unlocks >= 1);
        REQUIRE(count.reloads >= before.reloads + 1);

        // The same with every frame confirmed: the lock holds
        Modem::Demodulator confirmed(profile, SEQ_MODE_OPS, nullptr);
        struct seqCount kept = { 0, 0 };
        confirmed.setSequenceDetector(SEQ_COUNT_OPS, &kept);
        confirmed.init();
        const uint32_t reloads = kept.reloads;
        run = seqReceive(confirmed, signal, true);
        REQUIRE(run.locks == 1);
        REQUIRE(run.unlocks == 0);
        REQUIRE(kept.reloads == reloads);
    }
}

TEST_CASE("Sequence supervisor keeps what bursts teach while they decode",
          "[modem][mlse]")
{
    static constexpr uint16_t BURSTS = 36;
    struct seqCount count = { 0, 0 };
    Modem::SequenceSupervisor supervisor;
    supervisor.init(SEQ_COUNT_OPS, &count, 18000, BURSTS);
    supervisor.reset();
    const uint32_t reloads = count.reloads;

    SECTION("bursts that go on not decoding reload the table")
    {
        for (uint16_t i = 0; i < BURSTS; i++)
            supervisor.burst();
        REQUIRE(count.reloads == reloads);
        supervisor.burst();
        REQUIRE(count.reloads == reloads + 1);

        // The count starts again from the reload
        for (uint16_t i = 0; i < BURSTS; i++)
            supervisor.burst();
        REQUIRE(count.reloads == reloads + 1);
    }

    SECTION("a burst that decodes starts the count again")
    {
        for (uint32_t i = 0; i < 4u * BURSTS; i++) {
            supervisor.burst();
            if ((i % BURSTS) == (BURSTS - 1u))
                supervisor.signalOk();
        }
        REQUIRE(count.reloads == reloads);
    }

    SECTION("a retune starts the count again")
    {
        for (uint16_t i = 0; i < BURSTS; i++)
            supervisor.burst();
        supervisor.reset();
        const uint32_t after = count.reloads;
        for (uint16_t i = 0; i < BURSTS; i++)
            supervisor.burst();
        REQUIRE(count.reloads == after);
    }

    SECTION("with no bursts allowed every burst reloads the table")
    {
        Modem::SequenceSupervisor strict;
        strict.init(SEQ_COUNT_OPS, &count, 18000);
        const uint32_t before = count.reloads;
        strict.burst();
        strict.burst();
        REQUIRE(count.reloads == before + 2);
    }
}

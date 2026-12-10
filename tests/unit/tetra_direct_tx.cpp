/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <tetra/tetra.h>
#include <tetra/tetra_sds.h>
#include <tetra/tetra_speech.h>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "DqpskChannel.hpp"
#include "calibration/calibInfo_DQPSK.h"
#include "protocols/TETRA/DirectTransmitter.hpp"
#include "protocols/TETRA/Receiver.hpp"
#include "protocols/modem/DqpskModulator.hpp"

using TETRA::DirectTransmitter;

static constexpr uint16_t MCC = 901;
static constexpr uint16_t MNC = 9999;
static constexpr uint32_t CALLER = 2002;
static constexpr uint32_t GROUP = 5000;
static constexpr uint32_t UNIT = 1001;
static constexpr uint16_t STATUS = 32770;
static constexpr double ES_N0 = 20.0;
static constexpr size_t SLOT_SYMBOLS = 255;
static constexpr size_t BURST_START = 17;  // symbols into a slot
static constexpr size_t BURST_BITS = 470;
static constexpr size_t SPEECH_SLOTS = 40; // goes through frame 18 twice
static constexpr size_t MODULATED_SLOTS = 20;
static constexpr size_t MAX_ERRORS = 4;    // in the unprotected bits
static const char TEXT[] = "Hello from OpenRTX, in more than one fragment.";

// What the receiver reported
struct heard {
    std::vector<struct tetra_call> calls;
    std::vector<std::string> texts;
    std::vector<uint16_t> statuses;
    std::vector<uint32_t> sdsSources;
    std::vector<std::vector<uint8_t>> frames; // speech frames with good parity
    struct tetra_speech_ws speech;
    uint32_t traffic;
};

// The transmitter's slots on the air: symbols in front of the model receiver
static void onSlot(void *user, const uint8_t bits[DirectTransmitter::SLOT_BITS],
                   bool active)
{
    DqpskChannel *channel = static_cast<DqpskChannel *>(user);
    if (!active) {
        channel->idle(SLOT_SYMBOLS);
        return;
    }

    const uint8_t *burst = bits + (2 * BURST_START);
    channel->idle(BURST_START);
    channel->transmit(std::vector<uint8_t>(burst, burst + BURST_BITS));
    channel->idle(SLOT_SYMBOLS - BURST_START - (BURST_BITS / 2));
}

static void onEvent(void *user, const struct tetra_event *ev)
{
    struct heard *h = static_cast<struct heard *>(user);

    switch (ev->type) {
        case TETRA_EV_CALL:
            h->calls.push_back(ev->u.call);
            break;
        case TETRA_EV_SDS: {
            struct tetra_sds_text text;
            char utf8[256];

            h->sdsSources.push_back(ev->u.sds.src_ssi);
            if (ev->u.sds.type == TETRA_SDS_STATUS)
                h->statuses.push_back(ev->u.sds.status);
            else if ((tetra_sds_parse_text(&ev->u.sds, &text) == 0)
                     && (tetra_sds_text_utf8(&text, utf8, sizeof(utf8)) >= 0))
                h->texts.push_back(utf8);
            break;
        }
        case TETRA_EV_TRAFFIC: {
            struct tetra_speech out;

            h->traffic++;
            tetra_speech_decode(&h->speech, &ev->u.traffic, &out);
            for (size_t i = 0; i < 2; i++) {
                if (!out.bfi[i])
                    h->frames.emplace_back(out.bits[i], out.bits[i] + 137);
            }
            break;
        }
        default:
            break;
    }
}

static std::vector<uint8_t> speechFrame(const uint32_t seed)
{
    std::vector<uint8_t> frame(DirectTransmitter::SPEECH_BITS);
    uint32_t r = seed;

    for (auto &bit : frame) {
        r ^= r << 13;
        r ^= r >> 17;
        r ^= r << 5;
        bit = r & 1;
    }

    return frame;
}

static bool closeToOne(const std::vector<uint8_t> &frame,
                       const std::vector<std::vector<uint8_t>> &sent)
{
    for (const auto &candidate : sent) {
        size_t errors = 0;
        for (size_t i = 0; i < frame.size(); i++)
            errors += (frame[i] != candidate[i]) ? 1 : 0;
        if (errors <= MAX_ERRORS)
            return true;
    }

    return false;
}

static const struct tetra_call *find(const struct heard &h,
                                     const enum tetra_call_what what)
{
    for (const auto &call : h.calls) {
        if (call.what == what)
            return &call;
    }

    return nullptr;
}

static void receive(struct heard &h, DqpskChannel &channel)
{
    struct tetra_rx_config cfg = {};
    cfg.cb = onEvent;
    cfg.user = &h;
    cfg.issi = UNIT;
    cfg.mni = (static_cast<uint32_t>(MCC) << 14) | MNC;
    cfg.promiscuous = true;

    TETRA::Receiver rx;
    rx.init(TETRA::Mode::DMO, cfg, dqpskRxCalibration);

    std::vector<int16_t> baseband = channel.samples();
    for (size_t pos = 0; pos < baseband.size();
         pos += TETRA::Receiver::BLOCK_MAX) {
        size_t len = std::min(baseband.size() - pos,
                              TETRA::Receiver::BLOCK_MAX + 0);
        rx.process(&baseband[pos], len);
    }
}

static DqpskChannel makeChannel()
{
    struct dqpskChannelSetup setup = DqpskChannel::clean();
    setup.esN0 = ES_N0;
    setup.noise = true;
    setup.carrierHz = -200.0;

    return DqpskChannel(setup);
}

TEST_CASE("TETRA direct mode call sent is the call the receiver hears",
          "[tetra][transmitter]")
{
    auto h = std::make_unique<struct heard>();
    DqpskChannel channel = makeChannel();
    DirectTransmitter tx;
    std::vector<std::vector<uint8_t>> sent;

    channel.idle(9000);
    tx.init(onSlot, &channel, MCC, MNC, CALLER);
    tx.idle(2);
    tx.startCall(GROUP, true);
    for (size_t slot = 0; slot < SPEECH_SLOTS; slot++) {
        sent.push_back(speechFrame((2 * slot) + 1));
        sent.push_back(speechFrame((2 * slot) + 2));
        tx.speech(sent[2 * slot].data(), sent[(2 * slot) + 1].data());
    }
    tx.endCall();
    tx.idle(3);
    receive(*h, channel);

    const struct tetra_call *setup = find(*h, TETRA_CALL_SETUP);
    REQUIRE(setup != nullptr);
    REQUIRE(setup->src_ssi == CALLER);
    REQUIRE(setup->dst_ssi == GROUP);
    REQUIRE(setup->group);
    REQUIRE(!setup->encrypted);
    REQUIRE(setup->circuit_type == 0);
    REQUIRE(setup->mni == ((static_cast<uint32_t>(MCC) << 14) | MNC));
    REQUIRE(find(*h, TETRA_CALL_TX_CEASED) != nullptr);

    REQUIRE(h->traffic >= SPEECH_SLOTS - 1);
    size_t matched = 0;
    for (const auto &frame : h->frames)
        matched += closeToOne(frame, sent) ? 1 : 0;
    REQUIRE(matched >= (2 * SPEECH_SLOTS) - 6);
}

TEST_CASE("TETRA direct mode call to a unit is heard as an individual call",
          "[tetra][transmitter]")
{
    auto h = std::make_unique<struct heard>();
    DqpskChannel channel = makeChannel();
    DirectTransmitter tx;
    std::vector<uint8_t> frame = speechFrame(7);

    channel.idle(9000);
    tx.init(onSlot, &channel, MCC, MNC, CALLER);
    tx.startCall(UNIT, false);
    for (size_t slot = 0; slot < 6; slot++)
        tx.speech(frame.data(), frame.data());
    tx.endCall();
    tx.idle(3);
    receive(*h, channel);

    const struct tetra_call *setup = find(*h, TETRA_CALL_SETUP);
    REQUIRE(setup != nullptr);
    REQUIRE(setup->src_ssi == CALLER);
    REQUIRE(setup->dst_ssi == UNIT);
    REQUIRE(!setup->group);
    REQUIRE(setup->addressed);
    REQUIRE(h->traffic >= 5);
}

TEST_CASE("TETRA direct mode status and text sent reach the receiver",
          "[tetra][transmitter]")
{
    auto h = std::make_unique<struct heard>();
    DqpskChannel channel = makeChannel();
    DirectTransmitter tx;

    channel.idle(9000);
    tx.init(onSlot, &channel, MCC, MNC, CALLER);
    tx.idle(2);
    tx.sendStatus(UNIT, STATUS);
    tx.idle(3);
    tx.sendText(UNIT, TEXT);
    tx.idle(4);
    receive(*h, channel);

    REQUIRE(h->statuses.size() >= 1);
    REQUIRE(h->statuses[0] == STATUS);
    REQUIRE(h->texts.size() >= 1);
    REQUIRE(h->texts[0] == TEXT);
    REQUIRE(h->sdsSources[0] == CALLER);
}

// The transmitter's slots through the modulator, in one of its forms
enum class Form {
    IQ,       // in-phase and quadrature samples, 144 kHz
    POLAR,    // frequency and amplitude, 48 kHz: an FM modulator, a PA that
              // follows the amplitude
    CONSTANT, // frequency alone, 48 kHz: an FM modulator, a keyed PA
};

struct air {
    DqpskChannel *channel;
    Modem::DqpskModulator modulator;
    Form form;
    double phase; // of the frequency modulator
};

static constexpr uint32_t IQ_RATE = 144000;
static constexpr uint32_t FM_RATE = 48000;
static constexpr size_t SLOT_SAMPLES_MAX = SLOT_SYMBOLS * 8;
static constexpr int16_t KEYED = Modem::DqpskModulator::AMPLITUDE / 16;

static size_t render(struct air &a, const uint8_t *bits, const size_t symbols,
                     int16_t *i, int16_t *q)
{
    if (a.form == Form::IQ)
        return a.modulator.modulate(bits, symbols, i, q);

    static constexpr double PI = 3.14159265358979323846;
    std::vector<int16_t> hz(SLOT_SAMPLES_MAX);
    std::vector<int16_t> amplitude(SLOT_SAMPLES_MAX);
    const size_t n = a.modulator.modulateFm(bits, symbols, hz.data(),
                                            amplitude.data());
    for (size_t k = 0; k < n; k++) {
        double size = amplitude[k];
        if (a.form == Form::CONSTANT)
            size = (amplitude[k] > KEYED) ? Modem::DqpskModulator::AMPLITUDE :
                                            0.0;
        a.phase += 2.0 * PI * hz[k] / FM_RATE;
        i[k] = static_cast<int16_t>(std::lround(size * std::cos(a.phase)));
        q[k] = static_cast<int16_t>(std::lround(size * std::sin(a.phase)));
    }

    return n;
}

static void onSlotModulated(void *user,
                            const uint8_t bits[DirectTransmitter::SLOT_BITS],
                            bool active)
{
    struct air *a = static_cast<struct air *>(user);
    std::vector<int16_t> i(SLOT_SAMPLES_MAX);
    std::vector<int16_t> q(SLOT_SAMPLES_MAX);
    size_t n = 0;

    if (active) {
        const size_t burst = BURST_BITS / 2;
        n += render(*a, nullptr, BURST_START, &i[n], &q[n]);
        n += render(*a, bits + (2 * BURST_START), burst, &i[n], &q[n]);
        n += render(*a, nullptr, SLOT_SYMBOLS - BURST_START - burst, &i[n],
                    &q[n]);
    } else {
        n = render(*a, nullptr, SLOT_SYMBOLS, i.data(), q.data());
    }

    a->channel->inject(i.data(), q.data(), n, Modem::DqpskModulator::AMPLITUDE,
                       (a->form == Form::IQ) ? IQ_RATE : FM_RATE);
}

// A call with speech and a text, modulated in a form; what the receiver heard
static std::unique_ptr<struct heard>
modulated(const Form form, std::vector<std::vector<uint8_t>> &sent)
{
    auto h = std::make_unique<struct heard>();
    DqpskChannel channel = makeChannel();
    auto a = std::make_unique<struct air>();
    a->channel = &channel;
    a->form = form;
    a->phase = 0.0;
    a->modulator.init((form == Form::IQ) ? 1 : 3);

    DirectTransmitter tx;
    channel.idle(9000);
    tx.init(onSlotModulated, a.get(), MCC, MNC, CALLER);
    tx.idle(2);
    tx.startCall(GROUP, true);
    for (size_t slot = 0; slot < MODULATED_SLOTS; slot++) {
        sent.push_back(speechFrame((2 * slot) + 1));
        sent.push_back(speechFrame((2 * slot) + 2));
        tx.speech(sent[2 * slot].data(), sent[(2 * slot) + 1].data());
    }
    tx.endCall();
    tx.idle(3);
    tx.sendText(UNIT, TEXT);
    tx.idle(3);
    receive(*h, channel);

    return h;
}

static void requireHeard(const struct heard &h,
                         const std::vector<std::vector<uint8_t>> &sent)
{
    const struct tetra_call *setup = find(h, TETRA_CALL_SETUP);
    REQUIRE(setup != nullptr);
    REQUIRE(setup->src_ssi == CALLER);
    REQUIRE(setup->dst_ssi == GROUP);
    REQUIRE(find(h, TETRA_CALL_TX_CEASED) != nullptr);
    REQUIRE(h.traffic >= MODULATED_SLOTS - 1);

    size_t matched = 0;
    for (const auto &frame : h.frames)
        matched += closeToOne(frame, sent) ? 1 : 0;
    REQUIRE(matched >= (2 * MODULATED_SLOTS) - 6);
    REQUIRE(h.texts.size() >= 1);
    REQUIRE(h.texts[0] == TEXT);
}

TEST_CASE("TETRA direct mode call through the modulator's I/Q is heard",
          "[tetra][transmitter][modulator]")
{
    std::vector<std::vector<uint8_t>> sent;
    auto h = modulated(Form::IQ, sent);
    requireHeard(*h, sent);
}

TEST_CASE("TETRA direct mode call through a frequency modulator is heard "
          "when the amplitude follows",
          "[tetra][transmitter][modulator]")
{
    std::vector<std::vector<uint8_t>> sent;
    auto h = modulated(Form::POLAR, sent);
    requireHeard(*h, sent);
}

TEST_CASE("TETRA direct mode call through a frequency modulator is heard "
          "when the transmitter is keyed",
          "[tetra][transmitter][modulator]")
{
    std::vector<std::vector<uint8_t>> sent;
    auto h = modulated(Form::CONSTANT, sent);
    requireHeard(*h, sent);
}

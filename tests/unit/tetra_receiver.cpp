/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>
#include <SDL2/SDL.h>

#include <openacelp.h>
#include <tetra/tetra.h>
#include <tetra/tetra_sds.h>
#include <tetra/tetra_speech.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "DqpskChannel.hpp"
#include "TetraSignal.hpp"
#include "TetraVoice.hpp"
#include "drivers/baseband/dqpsk_cal_AK2365A.h"
#include "core/utils.h"
#include "protocols/TETRA/Receiver.hpp"
#include "protocols/TETRA/Speech.hpp"

static constexpr uint16_t MCC = 901;
static constexpr uint16_t MNC = 9999;
static constexpr uint8_t COLOUR = 5;
static constexpr uint16_t MAIN_CARRIER = 3700;
static constexpr uint16_t CALL_CARRIER = 3705;
static constexpr uint32_t MAIN_HZ = 392512500;
static constexpr uint32_t CALL_HZ = 392637500;
static constexpr uint32_t OUR_ISSI = 1001;
static constexpr uint32_t OUR_GROUP = 5000;
static constexpr uint32_t CALLER = 2002;
static constexpr uint16_t CALL_ID = 321;
static constexpr uint8_t MARKER = 9;
static constexpr uint16_t STATUS = 32770;
static constexpr double ES_N0 = 20.0;
static constexpr size_t SLOT_SYMBOLS = 255;
static constexpr size_t BURST_START = 17; // symbols into a direct mode slot

// What the receiver reported
struct heard {
    std::vector<struct tetra_call> calls;
    std::vector<struct tetra_retune> retunes;
    std::vector<std::string> texts;
    std::vector<uint16_t> statuses;
    std::vector<std::vector<uint8_t>> frames; // speech frames with good parity
    struct tetra_speech_ws speech;
    struct tetra_cell cell;
    uint32_t cells;
    uint32_t traffic;
    uint32_t badFrames;
    uint32_t locks;
};

static void onEvent(void *user, const struct tetra_event *ev)
{
    struct heard *h = static_cast<struct heard *>(user);

    switch (ev->type) {
        case TETRA_EV_SYNC:
            if (ev->u.sync.locked)
                h->locks++;
            break;
        case TETRA_EV_CELL:
            h->cell = *ev->u.cell;
            h->cells++;
            break;
        case TETRA_EV_CALL:
            h->calls.push_back(ev->u.call);
            break;
        case TETRA_EV_SDS: {
            struct tetra_sds_text text;
            char utf8[256];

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
                if (out.bfi[i])
                    h->badFrames++;
                else
                    h->frames.emplace_back(out.bits[i], out.bits[i] + 137);
            }
            break;
        }
        default:
            break;
    }
}

static bool onRetune(void *user, const struct tetra_retune *r)
{
    static_cast<struct heard *>(user)->retunes.push_back(*r);

    return true;
}

static struct tetra_rx_config config(struct heard &h)
{
    static const uint32_t groups[] = { OUR_GROUP };
    struct tetra_rx_config cfg = {};

    cfg.cb = onEvent;
    cfg.user = &h;
    cfg.issi = OUR_ISSI;
    cfg.mni = (static_cast<uint32_t>(MCC) << 14) | MNC;
    cfg.groups = groups;
    cfg.ngroups = 1;
    cfg.retune = onRetune;

    return cfg;
}

static struct dqpskChannelSetup noisy()
{
    struct dqpskChannelSetup setup = DqpskChannel::clean();
    setup.esN0 = ES_N0;
    setup.noise = true;
    setup.carrierHz = 150.0;

    return setup;
}

static void receive(TETRA::Receiver &rx, DqpskChannel &channel)
{
    std::vector<int16_t> baseband = channel.samples();

    for (size_t pos = 0; pos < baseband.size();
         pos += TETRA::Receiver::BLOCK_MAX) {
        size_t len = std::min(baseband.size() - pos,
                              TETRA::Receiver::BLOCK_MAX + 0);
        rx.process(&baseband[pos], len);
    }
}

static std::vector<uint8_t> speechFrame(const uint32_t seed)
{
    std::vector<uint8_t> frame(TetraDownlink::SPEECH_BITS);
    uint32_t r = seed;

    for (auto &bit : frame) {
        r ^= r << 13;
        r ^= r >> 17;
        r ^= r << 5;
        bit = r & 1;
    }

    return frame;
}

// The bits of the lowest class have no protection: allow a few errors
static bool closeToOne(const std::vector<uint8_t> &frame,
                       const std::vector<std::vector<uint8_t>> &sent)
{
    static constexpr size_t MAX_ERRORS = 4;

    for (const auto &original : sent) {
        size_t errors = 0;
        for (size_t i = 0; i < frame.size(); i++)
            errors += (frame[i] != original[i]) ? 1 : 0;
        if (errors <= MAX_ERRORS)
            return true;
    }

    return false;
}

static size_t count(const struct heard &h, const enum tetra_call_what what)
{
    size_t n = 0;
    for (const auto &call : h.calls)
        n += (call.what == what) ? 1 : 0;

    return n;
}

// The baseband of an idle cell, with noise before it
static std::vector<int16_t> cellBaseband(const size_t multiframes,
                                         const size_t noiseSymbols)
{
    TetraDownlink cell(MCC, MNC, COLOUR, MAIN_CARRIER);
    cell.run(4 * 18 * multiframes);
    DqpskChannel channel(noisy());
    if (noiseSymbols != 0)
        channel.idle(noiseSymbols);
    channel.transmit(cell.take());

    return channel.samples();
}

static void receive(TETRA::Receiver &rx, const std::vector<int16_t> &baseband,
                    const size_t from)
{
    for (size_t pos = from; pos < baseband.size();
         pos += TETRA::Receiver::BLOCK_MAX) {
        size_t len = std::min(baseband.size() - pos,
                              TETRA::Receiver::BLOCK_MAX + 0);
        rx.process(&baseband[pos], len);
    }
}

// What the speaker test hears: every speech frame in order, given to the
// decoder of the firmware as the operating mode gives them
struct listener {
    struct tetra_speech_ws ws;
    TETRA::Speech *speech;
    std::vector<std::vector<uint8_t>> frames;
    size_t badFrames;
    bool released;
};

static void onSpeech(void *user, const struct tetra_event *ev)
{
    struct listener *l = static_cast<struct listener *>(user);

    if ((ev->type == TETRA_EV_CALL) && (ev->u.call.what == TETRA_CALL_RELEASE))
        l->released = true;
    if (ev->type != TETRA_EV_TRAFFIC)
        return;

    struct tetra_speech out;
    tetra_speech_decode(&l->ws, &ev->u.traffic, &out);
    for (size_t i = 0; i < 2; i++) {
        l->badFrames += out.bfi[i] ? 1 : 0;
        l->frames.emplace_back(out.bits[i],
                               out.bits[i] + TetraVoice::FRAME_BITS);
        l->speech->pushFrame(out.bits[i], out.bfi[i]);
    }
}

// What OpenACELP makes of frames, all good, from a decoder just started
static std::vector<int16_t>
decode(const std::vector<std::vector<uint8_t>> &frames)
{
    std::vector<int16_t> audio(frames.size() * TetraVoice::FRAME_SAMPLES);
    oa_dec_t decoder;

    oa_dec_init(&decoder, &oa_tables_tetra);
    for (size_t i = 0; i < frames.size(); i++)
        oa_dec_frame(&decoder, frames[i].data(), 0,
                     &audio[i * TetraVoice::FRAME_SAMPLES]);

    return audio;
}

TEST_CASE("TETRA receiver finds a cell again after it jumped or went away",
          "[tetra][receiver]")
{
    static constexpr size_t MULTIFRAMES = 3;
    static constexpr size_t NOISE = 2 * DqpskChannel::SYMBOL_RATE;
    // Samples cut off the start of each run: its timing against the last
    static constexpr size_t CUTS[] = { 0, 1001, 2503 };
    auto h = std::make_unique<struct heard>();
    TETRA::Receiver rx;
    rx.init(TETRA::Mode::TMO, config(*h), dqpskCal_AK2365A_model);

    // What the cell gives when nothing came before it
    receive(rx, cellBaseband(MULTIFRAMES, 0), 0);
    const uint32_t alone = rx.blocks();
    REQUIRE(alone > (MULTIFRAMES * 4 * 18));

    // The cell again and again: at once with another timing, which the
    // receiver follows at a wrong timing first, then after noise
    uint32_t before = alone;
    for (size_t i = 0; i < ARRAY_SIZE(CUTS); i++) {
        const bool gap = ((i % 2) != 0);
        receive(rx, cellBaseband(MULTIFRAMES, gap ? NOISE : 0), CUTS[i]);

        // A second and a half to notice a jump, up to one more for the
        // synchronisation burst of the cell, of three
        INFO("run " << i);
        REQUIRE((rx.blocks() - before) >= (alone / 5));
        before = rx.blocks();
    }
    REQUIRE(rx.locked());

    rx.terminate();
}

TEST_CASE("TETRA receiver follows a trunked cell behind the radio's front end",
          "[tetra][receiver]")
{
    static constexpr size_t TRAFFIC_SLOTS = 60;
    auto h = std::make_unique<struct heard>();
    TetraDownlink cell(MCC, MNC, COLOUR, MAIN_CARRIER);

    // Two multiframes of an idle cell, then the messages and a group call
    cell.run(4 * 18 * 2);
    cell.sdsText(OUR_ISSI, CALLER, "Hello TETRA");
    cell.sdsStatus(OUR_ISSI, CALLER, STATUS);
    cell.setup(OUR_GROUP, CALLER, true, CALL_ID, CALL_CARRIER, 2, MARKER);
    cell.run(4 * 4);
    REQUIRE(cell.idle());

    std::vector<std::vector<uint8_t>> sent;
    for (size_t i = 0; i < (2 * TRAFFIC_SLOTS); i++) {
        sent.push_back(speechFrame(1000 + i));
        cell.speech(sent.back().data());
    }
    cell.traffic(2, MARKER);
    cell.run(4 * 18 * 4);
    cell.traffic(0, 0);
    cell.txCeased(OUR_GROUP, CALL_ID);
    cell.release(OUR_GROUP, CALL_ID);
    cell.run(4 * 18);

    DqpskChannel channel(noisy());
    channel.transmit(cell.take());

    // The slots are told with the sample they started at: the cell's first
    // one, slot 1 of frame 17, at the first sample
    static constexpr int32_t SLOT_SAMPLES = 680;
    static constexpr int32_t FIRST_FRAME = 17;
    TETRA::Receiver rx;
    rx.init(TETRA::Mode::TMO, config(*h), dqpskCal_AK2365A_model);
    const std::vector<int16_t> baseband = channel.samples();
    int32_t worst = 0;
    size_t timed = 0;
    for (size_t pos = 0; pos < baseband.size();) {
        // Blocks of all sizes, as a radio gives them
        const size_t len = std::min(baseband.size() - pos,
                                    200 + ((pos * 7) % 1000));
        rx.process(&baseband[pos], len);
        pos += len;

        struct tetra_time time;
        int32_t ago;
        if (rx.slotTime(time, ago) == false)
            continue;

        const int32_t slot =
            (((((time.mn - 1) * 18) + time.fn - FIRST_FRAME) * 4) + time.tn
             - 1);
        const int32_t error = (static_cast<int32_t>(pos) - ago)
                            - (slot * SLOT_SAMPLES);
        worst = std::max(worst, std::abs(error));
        timed++;
    }
    REQUIRE(timed > 100);
    REQUIRE(worst <= 1);

    REQUIRE(h->locks == 1);
    REQUIRE(rx.locked());
    REQUIRE(h->cells >= 1);
    REQUIRE(h->cell.mcc == MCC);
    REQUIRE(h->cell.mnc == MNC);
    REQUIRE(h->cell.colour_code == COLOUR);
    REQUIRE(h->cell.dl_freq_hz == MAIN_HZ);
    REQUIRE(rx.cell() != nullptr);

    int32_t offset;
    REQUIRE(rx.carrierOffset(offset));
    REQUIRE(offset > 0);
    REQUIRE(offset < 300);

    REQUIRE(h->texts.size() == 1);
    REQUIRE(h->texts[0] == "Hello TETRA");
    REQUIRE(h->statuses.size() == 1);
    REQUIRE(h->statuses[0] == STATUS);

    REQUIRE(count(*h, TETRA_CALL_SETUP) == 1);
    REQUIRE(h->calls[0].what == TETRA_CALL_SETUP);
    REQUIRE(h->calls[0].call_id == CALL_ID);
    REQUIRE(h->calls[0].dst_ssi == OUR_GROUP);
    REQUIRE(h->calls[0].src_ssi == CALLER);
    REQUIRE(h->calls[0].group);
    REQUIRE(h->calls[0].addressed);
    REQUIRE(h->calls[0].encrypted == false);
    REQUIRE(count(*h, TETRA_CALL_TX_CEASED) == 1);
    REQUIRE(count(*h, TETRA_CALL_RELEASE) == 1);

    REQUIRE(h->retunes.size() == 2);
    REQUIRE(h->retunes[0].reason == TETRA_RETUNE_CALL);
    REQUIRE(h->retunes[0].freq_hz == CALL_HZ);
    REQUIRE(h->retunes[0].timeslots == TETRA_TS2);
    REQUIRE(h->retunes[1].reason == TETRA_RETUNE_MAIN);
    REQUIRE(h->retunes[1].freq_hz == MAIN_HZ);

    // The speech reaches the codec's side with the bits that were sent
    REQUIRE(h->traffic >= TRAFFIC_SLOTS);
    REQUIRE(h->badFrames <= (h->traffic / 20));
    REQUIRE(h->frames.size() >= (2 * TRAFFIC_SLOTS) - 6);
    size_t matched = 0;
    for (const auto &frame : h->frames)
        matched += closeToOne(frame, sent) ? 1 : 0;
    REQUIRE(matched >= (2 * TRAFFIC_SLOTS) - 6);
}

TEST_CASE("TETRA receiver takes the end of a call sent again as one end",
          "[tetra][receiver]")
{
    static constexpr uint8_t ENDINGS = 3;
    static constexpr size_t BLOCK = 960;
    auto h = std::make_unique<struct heard>();
    TetraDownlink cell(MCC, MNC, COLOUR, MAIN_CARRIER);

    cell.run(4 * 18 * 2);
    cell.setup(OUR_GROUP, CALLER, true, CALL_ID, CALL_CARRIER, 2, MARKER);
    cell.run(4 * 4);
    cell.traffic(2, MARKER);
    cell.run(4 * 18);
    cell.traffic(0, 0);
    cell.endCall(OUR_GROUP, CALL_ID, ENDINGS);
    cell.run(4 * 18 * 2);
    REQUIRE(cell.idle());

    DqpskChannel channel(noisy());
    channel.transmit(cell.take());
    TETRA::Receiver rx;
    rx.init(TETRA::Mode::TMO, config(*h), dqpskCal_AK2365A_model);
    const std::vector<int16_t> baseband = channel.samples();
    for (size_t pos = 0; pos < baseband.size(); pos += BLOCK) {
        const size_t len = std::min(baseband.size() - pos, BLOCK);
        rx.process(&baseband[pos], len);
    }

    // One set-up, one end and one release: the repeats are no new call
    REQUIRE(h->calls.size() == 3);
    REQUIRE(h->calls[0].what == TETRA_CALL_SETUP);
    REQUIRE(h->calls[1].what == TETRA_CALL_TX_CEASED);
    REQUIRE(h->calls[2].what == TETRA_CALL_RELEASE);
    REQUIRE(h->calls[2].call_id == CALL_ID);

    // Back on the main carrier, where it stays
    REQUIRE(h->retunes.size() == 2);
    REQUIRE(h->retunes[1].reason == TETRA_RETUNE_MAIN);
    REQUIRE(h->retunes[1].freq_hz == MAIN_HZ);
    REQUIRE(h->locks == 1);
    REQUIRE(rx.locked());
}

TEST_CASE("TETRA receiver hears a direct mode call and its messages",
          "[tetra][receiver]")
{
    auto h = std::make_unique<struct heard>();
    std::vector<TetraDirect::Slot> slots = TetraDirect::reference(1);

    DqpskChannel channel(noisy());
    channel.idle(9000);
    for (const auto &slot : slots) {
        if (slot.bits.empty()) {
            channel.idle(SLOT_SYMBOLS);
            continue;
        }

        channel.idle(BURST_START);
        channel.transmit(slot.bits);
        channel.idle(SLOT_SYMBOLS - BURST_START
                     - (TetraDirect::BURST_BITS / 2));
    }
    channel.idle(2000);

    struct tetra_rx_config cfg = config(*h);
    cfg.promiscuous = true;
    TETRA::Receiver rx;
    rx.init(TETRA::Mode::DMO, cfg, dqpskCal_AK2365A_model);

    // The slots of the master are told with the sample they started at:
    // its first one, slot 1 of frame 1, after the idle time
    static constexpr int32_t SLOT_SAMPLES = 680;
    static constexpr int32_t MULTIFRAME_SAMPLES = 72 * SLOT_SAMPLES;
    static constexpr int32_t FIRST_SAMPLE = 24000;
    const std::vector<int16_t> baseband = channel.samples();
    int32_t worst = 0;
    size_t timed = 0;
    for (size_t pos = 0; pos < baseband.size();) {
        const size_t len = std::min(baseband.size() - pos,
                                    200 + ((pos * 7) % 1000));
        rx.process(&baseband[pos], len);
        pos += len;

        struct tetra_time time;
        int32_t ago;
        if (rx.slotTime(time, ago) == false)
            continue;

        const int32_t slot = ((time.fn - 1) * 4) + time.tn - 1;
        int32_t error = (static_cast<int32_t>(pos) - ago - FIRST_SAMPLE
                         - (slot * SLOT_SAMPLES))
                      % MULTIFRAME_SAMPLES;
        if (error > (MULTIFRAME_SAMPLES / 2))
            error -= MULTIFRAME_SAMPLES;
        if (error < -(MULTIFRAME_SAMPLES / 2))
            error += MULTIFRAME_SAMPLES;
        worst = std::max(worst, std::abs(error));
        timed++;
    }
    REQUIRE(timed > 100);
    REQUIRE(worst <= 1);

    REQUIRE(h->locks >= 1);
    REQUIRE(count(*h, TETRA_CALL_SETUP) >= 1);
    REQUIRE(h->calls[0].group);
    REQUIRE(count(*h, TETRA_CALL_TX_CEASED) >= 1);
    REQUIRE(h->traffic >= (TetraDirect::REFERENCE_TRAFFIC - 1));
    REQUIRE(h->statuses.size() >= 1);
    REQUIRE(h->statuses[0] == 32771);
    REQUIRE(h->texts.size() >= 1);
    REQUIRE(h->texts[0]
            == "Hello from libtetra! This DMO text spans SCH/F fragments.");

    // Its blocks counted by logical channel; it has no access assignment
    uint32_t good;
    uint32_t bad;
    rx.channelBlocks(TETRA_TMO_CH_BSCH, good, bad);
    REQUIRE(good >= 1);
    rx.channelBlocks(TETRA_TMO_CH_SCH_HD, good, bad);
    REQUIRE(good >= 1);
    rx.channelBlocks(TETRA_TMO_CH_SCH_F, good, bad);
    REQUIRE(good >= 1);
    rx.channelBlocks(TETRA_TMO_CH_AACH, good, bad);
    REQUIRE(good == 0);
    REQUIRE(bad == 0);
}

TEST_CASE("TETRA receiver starts again after a change of channel",
          "[tetra][receiver]")
{
    auto h = std::make_unique<struct heard>();
    TetraDownlink cell(MCC, MNC, COLOUR, MAIN_CARRIER);
    cell.run(4 * 18 * 2);
    std::vector<uint8_t> bits = cell.take();

    TETRA::Receiver rx;
    rx.init(TETRA::Mode::TMO, config(*h), dqpskCal_AK2365A_model);
    for (size_t pass = 0; pass < 2; pass++) {
        DqpskChannel channel(noisy());
        channel.transmit(bits);
        receive(rx, channel);
        REQUIRE(rx.locked());
        REQUIRE(h->locks == (pass + 1));
        REQUIRE(rx.blocks() > 100);

        rx.restart();
        REQUIRE(rx.locked() == false);
        REQUIRE(rx.blocks() == 0);
    }
}

TEST_CASE("TETRA speech of a call plays as it was sent", "[tetra][speech]")
{
    static constexpr size_t MULTIFRAMES = 3;
    static constexpr size_t FRAMES = MULTIFRAMES * 34;
    static constexpr auto BLOCK_TIME = std::chrono::microseconds(
        (1000000 * TETRA::Receiver::BLOCK_MAX) / TETRA::Receiver::SAMPLE_RATE);
    static constexpr int DRAIN_MS = 2000;
    const char *speaker = "tetra_speaker.raw";

    // The speaker writes what it plays to a file, in real time
    remove(speaker);
    SDL_setenv("SDL_AUDIODRIVER", "disk", 1);
    SDL_setenv("SDL_DISKAUDIOFILE", speaker, 1);
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO) == 0);

    // A cell, then a group call of a voice
    TetraVoice voice;
    TetraDownlink cell(MCC, MNC, COLOUR, MAIN_CARRIER);
    cell.run(4 * 18 * 2);
    cell.setup(OUR_GROUP, CALLER, true, CALL_ID, CALL_CARRIER, 2, MARKER);
    cell.run(4 * 4);
    std::vector<std::vector<uint8_t>> sent;
    for (size_t i = 0; i < FRAMES; i++) {
        uint8_t frame[TetraVoice::FRAME_BITS];
        voice.encode(frame);
        sent.emplace_back(frame, frame + sizeof(frame));
        cell.speech(frame);
    }
    cell.traffic(2, MARKER);
    cell.run(4 * 18 * MULTIFRAMES);
    cell.traffic(0, 0);
    cell.release(OUR_GROUP, CALL_ID);
    cell.run(4 * 18);

    DqpskChannel channel(DqpskChannel::clean());
    channel.transmit(cell.take());
    const std::vector<int16_t> baseband = channel.samples();

    pathId path = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_RX);
    REQUIRE(path > 0);
    TETRA::Speech speech;
    REQUIRE(speech.startDecode(path));

    // The baseband at the pace a radio receives it
    auto h = std::make_unique<struct heard>();
    auto l = std::make_unique<struct listener>();
    l->speech = &speech;
    struct tetra_rx_config cfg = config(*h);
    cfg.cb = onSpeech;
    cfg.user = l.get();
    cfg.retune = nullptr;
    TETRA::Receiver rx;
    rx.init(TETRA::Mode::TMO, cfg, dqpskCal_AK2365A_model);
    auto due = std::chrono::steady_clock::now();
    for (size_t pos = 0; pos < baseband.size();
         pos += TETRA::Receiver::BLOCK_MAX) {
        const size_t len = std::min(baseband.size() - pos,
                                    TETRA::Receiver::BLOCK_MAX + 0);
        rx.process(&baseband[pos], len);
        due += BLOCK_TIME;
        std::this_thread::sleep_until(due);
    }
    speech.finish();
    for (int i = 0; (i < DRAIN_MS) && (speech.queueEmpty() == false); i++)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const TETRA::Speech::Stats stats = speech.getStats();
    speech.stop();
    audioPath_release(path);
    rx.terminate();
    SDL_QuitSubSystem(SDL_INIT_AUDIO);

    // Every frame sent came, in order, and none twice: the same bits but
    // for a few of the lowest class, which nothing protects
    REQUIRE(l->released);
    REQUIRE(l->badFrames == 0);
    REQUIRE(l->frames.size() >= FRAMES);
    size_t errors = 0;
    for (size_t i = 0; i < FRAMES; i++) {
        for (size_t b = 0; b < TetraVoice::FRAME_BITS; b++)
            errors += (sent[i][b] != l->frames[i][b]) ? 1 : 0;
    }
    REQUIRE(errors <= (FRAMES / 4));

    // The speaker played them one after the other, from the first: what a
    // decoder makes of the frames heard, after the silence it started with
    std::vector<int16_t> played;
    FILE *file = fopen(speaker, "rb");
    REQUIRE(file != nullptr);
    int16_t block[TetraVoice::FRAME_SAMPLES];
    size_t n;
    while ((n = fread(block, sizeof(int16_t), ARRAY_SIZE(block), file)) > 0)
        played.insert(played.end(), block, block + n);
    fclose(file);
    remove(speaker);

    const std::vector<int16_t> expected = decode(l->frames);
    const auto nonZero = [](const int16_t s) { return s != 0; };
    const size_t start = std::find_if(played.begin(), played.end(), nonZero)
                       - played.begin();
    const size_t lead = std::find_if(expected.begin(), expected.end(), nonZero)
                      - expected.begin();
    REQUIRE(start >= lead);
    const size_t at = start - lead;
    INFO("started after " << at << " samples; played " << stats.played
                          << ", concealed " << stats.concealed
                          << ", bit errors " << errors);
    REQUIRE((played.size() - at) >= expected.size());
    size_t wrong = 0;
    for (size_t i = 0; i < expected.size(); i++)
        wrong += (played[at + i] != expected[i]) ? 1 : 0;
    REQUIRE(wrong == 0);
    REQUIRE(stats.played == l->frames.size());
}

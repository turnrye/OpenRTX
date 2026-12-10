/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "core/dmr_audio.h"
#include "interfaces/delays.h"
#include "interfaces/dmr.h"
#include "interfaces/dmr_codec.h"
#include "protocols/DMR/BlockCoding.hpp"
#include "protocols/DMR/BurstFields.hpp"
#include "protocols/DMR/Constants.hpp"
#include "protocols/DMR/Csbk.h"
#include "protocols/DMR/DataHeader.h"
#include "protocols/DMR/DataPacket.h"
#include "protocols/DMR/Fec.hpp"
#include "protocols/DMR/LcRotation.h"
#include "protocols/DMR/LinkControl.h"
#include "protocols/DMR/Modulator.hpp"
#include "protocols/DMR/TalkerAlias.h"

/*
 * The software DMR baseband through the seam the DMR operating mode drives
 * (interfaces/dmr.h), on fake audio streams and a simulated clock: what it
 * transmits is played back to its receiver, and the layer above's view of
 * the bursts is checked with the DMR layers' own parsers.
 */

using namespace DMR;
using Bytes = std::vector<uint8_t>;

static constexpr uint8_t COLOR_CODE = 1;
static constexpr uint32_t OWN_ID = 3100001;
static constexpr uint32_t PEER_ID = 3100002;
static constexpr long long BLOCK_MS = 20;
static constexpr size_t DECIMATION = 2; // 48 kHz out, 24 kHz in
static constexpr auto TIMEOUT = std::chrono::seconds(20);
static constexpr int32_t GPS_LSB = 22;  // Millionths of a degree

/* ---------------------------------------------------------------- fakes -- */

static std::mutex streamMutex;
static std::deque<int16_t> rxQueue;    // Baseband the receiver gets next
static std::vector<int16_t> txSamples; // Baseband transmitted
static stream_sample_t *inBuf;
static stream_sample_t *outBuf;
static size_t inLen;
static size_t outLen;
static int inHalf;
static int outHalf;
static std::atomic<long long> simTime;

static constexpr streamId IN_STREAM = 1;
static constexpr streamId OUT_STREAM = 2;

pathId audioPath_request(enum AudioSource source, enum AudioSink sink,
                         enum AudioPriority prio)
{
    (void)sink;
    (void)prio;
    return (source == SOURCE_RTX) ? IN_STREAM : OUT_STREAM;
}

enum PathStatus audioPath_getStatus(const pathId id)
{
    (void)id;
    return PATH_OPEN;
}

void audioPath_release(const pathId id)
{
    (void)id;
}

streamId audioStream_start(const pathId path, stream_sample_t *const buf,
                           const size_t length, const uint32_t sampleRate,
                           const uint8_t mode)
{
    (void)path;
    (void)sampleRate;
    std::lock_guard<std::mutex> lock(streamMutex);

    if ((mode & STREAM_INPUT) != 0) {
        inBuf = buf;
        inLen = length;
        inHalf = 0;
        return IN_STREAM;
    }

    outBuf = buf;
    outLen = length;
    outHalf = 0;
    return OUT_STREAM;
}

void audioStream_stop(const streamId id)
{
    (void)id;
}

void audioStream_terminate(const streamId id)
{
    (void)id;
}

dataBlock_t inputStream_getData(streamId id)
{
    (void)id;

    // A block every 20 ms of the simulated clock
    std::this_thread::sleep_for(std::chrono::microseconds(200));
    simTime += BLOCK_MS;

    std::lock_guard<std::mutex> lock(streamMutex);
    const size_t half = inLen / 2;
    stream_sample_t *block = inBuf + (inHalf * half);
    for (size_t i = 0; i < half; i++) {
        block[i] = rxQueue.empty() ? 0 : rxQueue.front();
        if (rxQueue.empty() == false)
            rxQueue.pop_front();
    }

    inHalf ^= 1;
    return { block, half };
}

stream_sample_t *outputStream_getIdleBuffer(const streamId id)
{
    (void)id;
    std::lock_guard<std::mutex> lock(streamMutex);
    return outBuf + (outHalf * (outLen / 2));
}

bool outputStream_sync(const streamId id, const bool bufChanged)
{
    (void)id;
    (void)bufChanged;

    // The other half plays out: 20 ms of the simulated clock
    simTime += BLOCK_MS;

    std::lock_guard<std::mutex> lock(streamMutex);
    const size_t half = outLen / 2;
    const stream_sample_t *played = outBuf + (outHalf * half);
    txSamples.insert(txSamples.end(), played, played + half);
    outHalf ^= 1;
    return true;
}

long long getTick()
{
    return simTime;
}

void sleepFor(unsigned int seconds, unsigned int mseconds)
{
    simTime += (seconds * 1000) + mseconds;
    std::this_thread::sleep_for(std::chrono::microseconds(100));
}

void sleepUntil(long long timestamp)
{
    long long now = simTime;
    while ((now < timestamp)
           && (simTime.compare_exchange_weak(now, timestamp) == false)) {
    }
}

/* The vocoder: present or not, and the frames the microphone encoded */
static std::atomic<bool> codecPresent;
static std::atomic<int> micFrames;
static constexpr uint8_t MIC_FRAME_BYTE = 0xA5;

bool dmr_codec_available(void)
{
    return codecPresent;
}

bool dmrAudio_popFrame(uint8_t frame[DMR_CODEC_FRAME_BYTES])
{
    if (micFrames <= 0)
        return false;

    micFrames--;
    memset(frame, MIC_FRAME_BYTE, DMR_CODEC_FRAME_BYTES);
    return true;
}

/* ------------------------------------------------- the layer above, fake -- */

static std::mutex rxMutex;
static std::vector<struct dmrBurst> received;
static std::vector<enum dmrCallEnd> ends;
static std::atomic<int> voicePayloads;
static std::vector<Bytes> payloads; // Voice handed up, under rxMutex

static enum dmrRxAction takeBurst(const struct dmrBurst *burst)
{
    std::lock_guard<std::mutex> lock(rxMutex);
    received.push_back(*burst);

    if (burst->kind == DMR_BURST_DATA) {
        if (burst->dataType == DMR_DATA_VOICE_HEADER)
            return DMR_RX_FOLLOW;
        if (burst->dataType == DMR_DATA_TERMINATOR)
            return DMR_RX_END;
    }

    // Ask for the voice, played when the radio has a vocoder
    if ((burst->kind == DMR_BURST_VOICE_SYNC)
        || (burst->kind == DMR_BURST_VOICE))
        return DMR_RX_PLAY;

    return DMR_RX_NONE;
}

static void takeVoice(const uint8_t *payload)
{
    std::lock_guard<std::mutex> lock(rxMutex);
    payloads.emplace_back(payload, payload + VOICE_BYTES);
    voicePayloads++;
}

static void callEnded(const enum dmrCallEnd reason)
{
    std::lock_guard<std::mutex> lock(rxMutex);
    ends.push_back(reason);
}

static bool callExpired(const long long now)
{
    (void)now;
    return false;
}

static const struct dmr_rx_ops RX_OPS = {
    takeBurst,
    takeVoice,
    callEnded,
    callExpired,
};

/* -------------------------------------------------------------- helpers -- */

/**
 * The baseband running, stopped when the test leaves its scope, even on a
 * failed assertion.
 */
class Baseband
{
public:
    explicit Baseband(const enum dmrAccess access = DMR_ACCESS_DIRECT);

    ~Baseband()
    {
        stop();
    }

    void stop()
    {
        if (running)
            dmr_terminate();

        running = false;
    }

private:
    bool running;
};

Baseband::Baseband(const enum dmrAccess access) : running(true)
{
    {
        std::lock_guard<std::mutex> lock(streamMutex);
        rxQueue.clear();
        txSamples.clear();
    }
    {
        std::lock_guard<std::mutex> lock(rxMutex);
        received.clear();
        ends.clear();
        payloads.clear();
    }
    voicePayloads = 0;
    codecPresent = false;
    micFrames = 0;
    simTime = 1000;

    const struct dmrConfig config = { access, COLOR_CODE, 1, OWN_ID };
    dmr_init(&config, &RX_OPS);
}

static void waitTxDone()
{
    const auto deadline = std::chrono::steady_clock::now() + TIMEOUT;
    while (dmr_txActive() && (std::chrono::steady_clock::now() < deadline))
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    REQUIRE(dmr_txActive() == false);
}

/**
 * Hand the receiver baseband at 48 kHz, as a modulator makes it.
 */
static void feed(const std::vector<int16_t> &baseband)
{
    std::lock_guard<std::mutex> lock(streamMutex);
    for (size_t i = 0; i < baseband.size(); i += DECIMATION)
        rxQueue.push_back(baseband[i]);
}

/**
 * Play what was transmitted back to the receiver.
 */
static void loopBack()
{
    std::vector<int16_t> tx;
    {
        std::lock_guard<std::mutex> lock(streamMutex);
        tx.swap(txSamples);
    }

    REQUIRE(tx.empty() == false);
    feed(tx);
}

/**
 * Wait until the receiver has taken every sample handed to it, and some
 * silence after them for the bursts to come out.
 */
static void waitRxDone()
{
    const auto deadline = std::chrono::steady_clock::now() + TIMEOUT;
    while (std::chrono::steady_clock::now() < deadline) {
        {
            std::lock_guard<std::mutex> lock(streamMutex);
            if (rxQueue.empty())
                break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    // Two more blocks: the last burst ends after its samples
    const long long until = simTime + (4 * BLOCK_MS);
    while ((simTime < until) && (std::chrono::steady_clock::now() < deadline))
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

static std::vector<struct dmrBurst> takeReceived(const enum dmrBurstKind kind)
{
    std::lock_guard<std::mutex> lock(rxMutex);
    std::vector<struct dmrBurst> out;
    for (const auto &b : received) {
        if (b.kind == kind)
            out.push_back(b);
    }

    return out;
}

static void collect(const int16_t *samples, size_t count, void *context)
{
    auto *out = static_cast<std::vector<int16_t> *>(context);
    out->insert(out->end(), samples, samples + count);
}

/**
 * A radio check, as the layer above hands it to the baseband.
 */
static Bytes radioCheck()
{
    struct dmrSignal sig = {};
    sig.kind = DMR_SIGNAL_RADIO_CHECK;
    sig.dstId = PEER_ID;
    sig.srcId = OWN_ID;

    struct dmrCsbk csbk;
    dmrCsbk_buildSignal(&csbk, &sig);

    Bytes block(DMR_CSBK_LENGTH);
    dmrCsbk_build(&csbk, block.data());
    return block;
}

/* ---------------------------------------------------------------- tests -- */

TEST_CASE("DMR soft baseband sends a CSBK its receiver takes back",
          "[dmr][soft][seam]")
{
    Baseband baseband;

    const Bytes csbk = radioCheck();
    REQUIRE(dmr_txReadiness() == DMR_TX_READY);
    dmr_sendCsbk(csbk.data());
    REQUIRE(dmr_txActive());
    waitTxDone();

    loopBack();
    waitRxDone();
    baseband.stop();

    const auto bursts = takeReceived(DMR_BURST_DATA);
    REQUIRE(bursts.size() == 1);
    REQUIRE(bursts[0].dataType == DMR_DATA_CSBK);
    REQUIRE(bursts[0].crcOk);
    REQUIRE(bursts[0].colorCode == COLOR_CODE);
    REQUIRE(bursts[0].sync == DMR_SYNC_MS);
    REQUIRE(bursts[0].length == DMR_CSBK_LENGTH);
    REQUIRE(Bytes(bursts[0].data, bursts[0].data + DMR_CSBK_LENGTH) == csbk);

    struct dmrCsbk parsed;
    dmrCsbk_parse(bursts[0].data, &parsed);
    struct dmrSignal sig;
    REQUIRE(dmrCsbk_parseSignal(&parsed, &sig) == 0);
    REQUIRE(sig.kind == DMR_SIGNAL_RADIO_CHECK);
    REQUIRE(sig.dstId == PEER_ID);
    REQUIRE(sig.srcId == OWN_ID);
}

/**
 * Send a packet of user data through the baseband and its receiver, and put
 * it together again as the DMR data layer does.
 */
static void dataLoopback(const enum dmrDataRate rate, const uint8_t dataType)
{
    Baseband baseband;

    const std::string text = "Hello from the software DMR baseband!";

    struct dmrDataHeader header = {};
    header.format = DMR_DPF_UNCONFIRMED;
    header.sap = DMR_SAP_IP;
    header.dstId = PEER_ID;
    header.srcId = OWN_ID;

    uint8_t blocks[DMR_DATA_MAX_OCTETS];
    const int count = dmrData_buildBlocks(&header, rate,
                                          (const uint8_t *)text.data(),
                                          text.size(), blocks, sizeof(blocks));
    REQUIRE(count > 1);

    const size_t blockLength = (rate == DMR_RATE_1_2) ? DMR_BLOCK_1_2_LENGTH :
                                                        DMR_BLOCK_3_4_LENGTH;
    std::vector<struct dmrDataBurst> bursts(1 + count);
    REQUIRE(dmrDataHeader_build(&header, bursts[0].octets) == 0);
    bursts[0].dataType = DMR_DATA_HEADER;
    for (int i = 0; i < count; i++) {
        memcpy(bursts[1 + i].octets, &blocks[i * blockLength], blockLength);
        bursts[1 + i].dataType = static_cast<enum dmrDataType>(dataType);
    }

    REQUIRE(dmr_sendData(bursts.data(), bursts.size()) == 0);
    waitTxDone();
    loopBack();
    waitRxDone();
    baseband.stop();

    const auto rx = takeReceived(DMR_BURST_DATA);
    REQUIRE(rx.size() == bursts.size());
    REQUIRE(rx[0].dataType == DMR_DATA_HEADER);
    REQUIRE(rx[0].crcOk);

    // The header's CRC is checked again by the data layer
    struct dmrDataHeader parsed;
    REQUIRE(dmrDataHeader_parse(rx[0].data, &parsed) == 0);
    REQUIRE(parsed.srcId == OWN_ID);
    REQUIRE(parsed.dstId == PEER_ID);

    static struct dmrDataPacket packet;
    REQUIRE(dmrDataPacket_start(&packet, &parsed) == 0);
    for (size_t i = 1; i < rx.size(); i++) {
        REQUIRE(rx[i].dataType == dataType);
        REQUIRE(rx[i].length == blockLength);
        REQUIRE(dmrDataPacket_addBlock(&packet, rate, rx[i].data) == 0);
    }

    const uint8_t *payload;
    size_t length;
    REQUIRE(dmrDataPacket_finish(&packet, &payload, &length) == 0);
    REQUIRE(std::string((const char *)payload, length) == text);
}

TEST_CASE("DMR soft baseband sends a rate 1/2 data packet back to itself",
          "[dmr][soft][seam]")
{
    dataLoopback(DMR_RATE_1_2, DMR_DATA_RATE_HALF);
}

TEST_CASE("DMR soft baseband sends a rate 3/4 data packet back to itself",
          "[dmr][soft][seam]")
{
    dataLoopback(DMR_RATE_3_4, DMR_DATA_RATE_3_4);
}

TEST_CASE("DMR soft baseband hands up a voice call's LC, alias and position",
          "[dmr][soft][seam]")
{
    // A call from another radio, with a talker alias and a position
    uint8_t lc[DMR_LC_LENGTH];
    dmr_buildVoiceLc(lc, true, 91, PEER_ID);

    struct dmrTalkerAlias alias;
    dmrTalkerAlias_reset(&alias);
    REQUIRE(dmrTalkerAlias_setText(&alias, "AI5US Lieven", DMR_TA_FORMAT_7BIT)
            == 0);

    struct dmrLcRotation rotation;
    dmrLcRotation_reset(&rotation, lc);
    uint8_t inband[DMR_LC_LENGTH];
    for (uint8_t i = 0; i < dmrTalkerAlias_lcCount(&alias); i++) {
        dmrTalkerAlias_buildLc(&alias, i, inband);
        REQUIRE(dmrLcRotation_add(&rotation, inband) == 0);
    }

    const struct dmrGpsInfo position = { 30267200, -97743100, 2 };
    dmr_buildGpsInfoLc(inband, &position);
    REQUIRE(dmrLcRotation_add(&rotation, inband) == 0);

    std::vector<int16_t> signal;
    Modulator mod;
    mod.init();
    mod.setSampleSink(collect, &signal);
    REQUIRE(mod.start());

    static constexpr size_t GAP = FRAME_SYMBOLS - BURST_SYMBOLS;
    uint8_t burst[BURST_BYTES];
    mod.sendCarrier(3 * Modulator::CHUNK_SYMBOLS);
    for (int i = 0; i < 2; i++) {
        REQUIRE(buildDataBurst(DMR_DATA_VOICE_HEADER, lc, COLOR_CODE,
                               MS_DATA_SYNC, burst)
                == 0);
        mod.sendBurst(burst);
        mod.sendCarrier(GAP);
    }

    uint8_t payload[VOICE_BYTES];
    memset(payload, 0x5A, sizeof(payload));
    static constexpr int SUPERFRAMES = 12;
    for (int sf = 0; sf < SUPERFRAMES; sf++) {
        uint8_t coded[16];
        embeddedLcEncode(dmrLcRotation_next(&rotation), coded);
        for (size_t i = 0; i < 6; i++) {
            buildVoiceBurst(burst, i, COLOR_CODE, MS_VOICE_SYNC, coded,
                            payload);
            mod.sendBurst(burst);
            mod.sendCarrier(GAP);
        }
    }

    REQUIRE(
        buildDataBurst(DMR_DATA_TERMINATOR, lc, COLOR_CODE, MS_DATA_SYNC, burst)
        == 0);
    mod.sendBurst(burst);
    mod.sendCarrier(GAP + (3 * Modulator::CHUNK_SYMBOLS));
    mod.stop();
    mod.terminate();

    Baseband baseband;
    feed(signal);
    waitRxDone();
    baseband.stop();

    // The headers and the terminator, with the call's LC
    const auto data = takeReceived(DMR_BURST_DATA);
    REQUIRE(data.size() == 3);
    for (const auto &b : data) {
        REQUIRE(b.crcOk);
        REQUIRE(b.length == DMR_BURST_LC_LENGTH);
        struct dmrVoiceCall call;
        REQUIRE(dmr_parseVoiceLc(b.data, &call));
        REQUIRE(call.srcId == PEER_ID);
        REQUIRE(call.dstId == 91);
    }

    // Every superframe's embedded LC, in the rotation's order
    const auto embedded = takeReceived(DMR_BURST_EMBEDDED_LC);
    REQUIRE(embedded.size() == SUPERFRAMES);

    struct dmrTalkerAlias heard;
    dmrTalkerAlias_reset(&heard);
    bool positionHeard = false;
    size_t voiceLcs = 0;
    for (const auto &b : embedded) {
        struct dmrTalkerAliasLc ta;
        struct dmrGpsInfo gps;
        struct dmrVoiceCall call;
        if (dmr_parseTalkerAliasLc(b.data, &ta) == 0) {
            dmrTalkerAlias_add(&heard, &ta);
        } else if (dmr_parseGpsInfoLc(b.data, &gps) == 0) {
            // Within the resolution of the LC fields, 1/2^24 of 180 degrees
            REQUIRE(std::abs(gps.latitude - position.latitude) < GPS_LSB);
            REQUIRE(std::abs(gps.longitude - position.longitude) < GPS_LSB);
            positionHeard = true;
        } else {
            REQUIRE(dmr_parseVoiceLc(b.data, &call));
            voiceLcs++;
        }
    }

    char text[DMR_TA_TEXT_SIZE];
    REQUIRE(dmrTalkerAlias_getText(&heard, text, sizeof(text)) == 0);
    REQUIRE(std::string(text) == "AI5US Lieven");
    REQUIRE(positionHeard);
    REQUIRE(voiceLcs == SUPERFRAMES / 2);

    // The call ended on its terminator, every voice payload handed up
    std::lock_guard<std::mutex> lock(rxMutex);
    REQUIRE(ends.size() == 1);
    REQUIRE(ends[0] == DMR_END_TERMINATOR);
    REQUIRE(voicePayloads == SUPERFRAMES * 6);
    for (const auto &p : payloads)
        REQUIRE(p == Bytes(payload, payload + VOICE_BYTES));
}

TEST_CASE("DMR soft baseband drops another colour code", "[dmr][soft][seam]")
{
    std::vector<int16_t> signal;
    Modulator mod;
    mod.init();
    mod.setSampleSink(collect, &signal);
    REQUIRE(mod.start());

    uint8_t content[INFO_BYTES] = {};
    const Bytes csbk = radioCheck();
    memcpy(content, csbk.data(), csbk.size());
    uint8_t burst[BURST_BYTES];
    REQUIRE(buildDataBurst(DMR_DATA_CSBK, content, COLOR_CODE + 1, MS_DATA_SYNC,
                           burst)
            == 0);

    mod.sendCarrier(3 * Modulator::CHUNK_SYMBOLS);
    mod.sendBurst(burst);
    mod.sendCarrier(6 * Modulator::CHUNK_SYMBOLS);
    mod.stop();
    mod.terminate();

    Baseband baseband;
    feed(signal);
    waitRxDone();
    baseband.stop();

    REQUIRE(takeReceived(DMR_BURST_DATA).empty());
}

TEST_CASE("DMR soft baseband refuses what it cannot send", "[dmr][soft][seam]")
{
    struct dmrDataBurst burst = {};

    SECTION("direct mode")
    {
        Baseband baseband;

        REQUIRE(dmr_sendData(&burst, 0) == -EINVAL);
        burst.dataType = DMR_DATA_VOICE_HEADER;
        REQUIRE(dmr_sendData(&burst, 1) == -ENOTSUP);

        // No voice goes out without a vocoder
        uint8_t lc[DMR_LC_LENGTH] = {};
        dmr_startTx(lc, nullptr);
        REQUIRE(dmr_txActive() == false);
        baseband.stop();

        std::lock_guard<std::mutex> lock(streamMutex);
        REQUIRE(txSamples.empty());
    }

    SECTION("a repeater not heard")
    {
        Baseband baseband(DMR_ACCESS_REPEATER);

        REQUIRE(dmr_txReadiness() == DMR_TX_WAKEUP);
        burst.dataType = DMR_DATA_CSBK;
        REQUIRE(dmr_sendData(&burst, 1) == -EAGAIN);

        // The wake-up goes out on the radio's own timing
        uint8_t csbk[DMR_CSBK_LENGTH];
        dmr_buildWakeupCsbk(csbk, OWN_ID);
        dmr_startWakeup(csbk);
        waitTxDone();
        baseband.stop();

        std::lock_guard<std::mutex> lock(streamMutex);
        REQUIRE(txSamples.empty() == false);
    }
}

/* The link control of the voice call sent, for the transmitter's ops */
static uint8_t callLc[DMR_LC_LENGTH];
static std::atomic<int> superframes;

static void nextSuperframe(uint8_t *lc)
{
    memcpy(lc, callLc, DMR_LC_LENGTH);
    superframes++;
}

static const struct dmr_tx_ops TX_OPS = {
    nextSuperframe,
};

TEST_CASE("DMR soft baseband sends a voice call its receiver takes back",
          "[dmr][soft][seam]")
{
    Baseband baseband;
    codecPresent = true;
    superframes = 0;

    // Two superframes of microphone frames, then the silence frame
    static constexpr int MIC_FRAMES = 2 * 6 * DMR_BURST_VOICE_FRAMES;
    micFrames = MIC_FRAMES;
    dmr_buildVoiceLc(callLc, true, 91, OWN_ID);

    dmr_startTx(callLc, &TX_OPS);
    REQUIRE(dmr_txActive());
    const auto deadline = std::chrono::steady_clock::now() + TIMEOUT;
    while ((superframes < 3) && (std::chrono::steady_clock::now() < deadline))
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    dmr_stopTx();
    waitTxDone();

    loopBack();
    waitRxDone();
    baseband.stop();

    // The headers and the terminator carry the call's LC
    const auto data = takeReceived(DMR_BURST_DATA);
    REQUIRE(data.size() == 4);
    for (size_t i = 0; i < data.size(); i++) {
        const auto type = (i < 3) ? DMR_DATA_VOICE_HEADER : DMR_DATA_TERMINATOR;
        REQUIRE(data[i].dataType == type);
        REQUIRE(data[i].crcOk);
        struct dmrVoiceCall call;
        REQUIRE(dmr_parseVoiceLc(data[i].data, &call));
        REQUIRE(call.srcId == OWN_ID);
        REQUIRE(call.dstId == 91);
    }

    // Whole superframes went out, the microphone's frames first
    std::lock_guard<std::mutex> lock(rxMutex);
    REQUIRE(ends.size() == 1);
    REQUIRE(ends[0] == DMR_END_TERMINATOR);
    REQUIRE(payloads.size() >= 3 * 6);
    REQUIRE((payloads.size() % 6) == 0);
    const Bytes mic(VOICE_BYTES, MIC_FRAME_BYTE);
    for (size_t i = 0; i < 2 * 6; i++)
        REQUIRE(payloads[i] == mic);
    REQUIRE(payloads[2 * 6] != mic);
}

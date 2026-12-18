/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The DMR operating mode against fakes of the radio, the platform, the DMR
 * baseband and the DMR audio, which record what it asks of them: how it
 * configures the baseband from the rtx status, how it hands over between
 * reception and transmission, and when it plays a call and runs the
 * microphone.
 */

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cerrno>
#include <cstdarg>
#include <cstring>
#include <string>
#include <vector>
#include "interfaces/platform.h"
#include "interfaces/radio.h"
#include "interfaces/dmr.h"
#include "core/dmr_audio.h"
#include "core/dmr_debug.h"
#include "core/gps.h"
#include "core/state.h"
#include "core/tones.h"
#include "protocols/DMR/DataControl.h"
#include "protocols/DMR/LinkControl.h"
#include "protocols/DMR/TalkerAlias.h"
#include "protocols/DMR/VoiceFrame.h"
#include "rtx/OpMode_DMR.hpp"
#include "rtx/rtx.h"

/* ---------------------------------------------------------------- the fakes */

static std::vector<std::string> calls; // Radio, baseband and audio calls
static bool ptt;                       // PTT pressed
static bool timedOut;                  // The rtx transmit timeout ran out
static bool baseband_tx;               // dmr_txActive
static enum dmrTxReadiness readiness;  // dmr_txReadiness
static bool wakeupHeld;                // The wake-up burst stays in progress
static long long clockMs;              // getTick, moved on by sleepFor
static bool toneFree;                  // A tone can play on the speaker
static bool tonePlaying;               // tones_playing
static const char *toneAsked;          // The last tone asked for
static const struct dmr_rx_ops *rxOps; // What the mode takes bursts with
static const struct dmr_tx_ops *txOps; // What the mode sends with
static bool playing, capturing;        // Playback and microphone running
static bool speakerBusy;               // Playback cannot start
static int playbackAsks;               // dmrAudio_startRx calls
static int playbackStops;              // dmrAudio_stopRx calls
static std::vector<uint8_t> pushed;    // Voice frames queued for playback
static struct dmrConfig lastConfig;    // Last init or configure
static int inits, configures;
static bool startGroup;
static uint32_t startDst;
static uint32_t startSrc;
static uint8_t wakeupCsbk[DMR_CSBK_LENGTH]; // The last wake-up sent
static std::vector<uint8_t> sentCsbk;       // The last CSBK sent
static bool csbkHeld;                       // The CSBK stays in progress

state_t state; // The GPS fix and its setting, as the mode reads them

extern "C" {

bool platform_getPttStatus()
{
    return ptt;
}

// No remote controller here: the PTT is the line alone, withdrawn by the
// transmit timeout until it is released
bool rtx_pttActive()
{
    return ptt && (timedOut == false);
}

bool rtx_txTimedOut()
{
    return ptt && timedOut;
}

void platform_ledOn(led_t led)
{
    (void)led;
}

void platform_ledOff(led_t led)
{
    (void)led;
}

void radio_enableRx()
{
    calls.push_back("enableRx");
}

void radio_enableTx()
{
    calls.push_back("enableTx");
}

void radio_disableRtx()
{
    calls.push_back("disableRtx");
}

void sleepFor(unsigned int seconds, unsigned int mseconds)
{
    clockMs += (seconds * 1000) + mseconds;
}

long long getTick()
{
    return clockMs;
}

static int refusals;                  // "tx: refused" lines logged
static std::vector<std::string> logs; // Every line logged

void dmrDebug_log(const enum dmrDebugChannel channel, const char *fmt, ...)
{
    (void)channel;
    if (strstr(fmt, "tx: refused") != NULL)
        refusals++;

    char line[160];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    logs.push_back(line);
}

void dmr_init(const struct dmrConfig *config, const struct dmr_rx_ops *ops)
{
    lastConfig = *config;
    rxOps = ops;
    inits++;
}

void dmr_configure(const struct dmrConfig *config)
{
    lastConfig = *config;
    configures++;
}

void dmr_terminate()
{
    calls.push_back("terminate");
}

void dmr_task()
{
}

void dmr_startTx(const uint8_t *lc, const struct dmr_tx_ops *ops)
{
    txOps = ops;
    struct dmrVoiceCall call;
    calls.push_back("startTx");
    dmr_parseVoiceLc(lc, &call);
    startGroup = call.groupCall;
    startDst = call.dstId;
    startSrc = call.srcId;
    baseband_tx = true;
}

static int stopRequests; // dmr_stopTx calls

void dmr_stopTx()
{
    stopRequests++;
}

void dmr_txTask()
{
}

enum dmrTxReadiness dmr_txReadiness()
{
    return readiness;
}

bool tones_playRtttl(const char *rtttl)
{
    calls.push_back("tone");
    toneAsked = rtttl;
    tonePlaying = toneFree;
    return toneFree;
}

static uint16_t noteAsked; // First note of the last tone asked for, Hz

bool tones_playNotes(const struct rtttl_note *tone, const size_t length)
{
    (void)length;
    calls.push_back("reject");
    noteAsked = tone[0].freq_hz;
    tonePlaying = toneFree;
    return toneFree;
}

bool tones_playing(void)
{
    return tonePlaying;
}

void tones_stop(void)
{
    if (tonePlaying)
        calls.push_back("toneOff");
    tonePlaying = false;
}

void dmr_startWakeup(const uint8_t *csbk)
{
    calls.push_back("wakeup");
    memcpy(wakeupCsbk, csbk, DMR_CSBK_LENGTH);
    baseband_tx = wakeupHeld;
}

void dmr_sendCsbk(const uint8_t *csbk)
{
    calls.push_back("csbk");
    sentCsbk.assign(csbk, csbk + DMR_CSBK_LENGTH);
    baseband_tx = csbkHeld;
}

static std::vector<std::vector<struct dmrDataBurst>> sentData; // Data sent
static bool dataHeld; // The data bursts stay in progress
static int dataRet;   // What dmr_sendData returns

int dmr_sendData(const struct dmrDataBurst *bursts, const size_t count)
{
    calls.push_back("data");
    if (dataRet < 0)
        return dataRet;
    sentData.emplace_back(bursts, bursts + count);
    baseband_tx = dataHeld;
    return 0;
}

bool dmr_txActive()
{
    return baseband_tx;
}

bool dmrAudio_startRx(void)
{
    playbackAsks++;
    if (speakerBusy || playing)
        return playing;
    calls.push_back("playOn");
    playing = true;
    return true;
}

void dmrAudio_stopRx(void)
{
    playbackStops++;
    if (playing)
        calls.push_back("playOff");
    playing = false;
}

bool dmrAudio_running(void)
{
    return playing;
}

bool dmrAudio_startTx(void)
{
    if (capturing == false)
        calls.push_back("micOn");
    capturing = true;
    return true;
}

void dmrAudio_stopTx(void)
{
    if (capturing)
        calls.push_back("micOff");
    capturing = false;
}

void dmrAudio_pushFrame(const uint8_t *frame)
{
    pushed.insert(pushed.end(), frame, frame + DMR_VOICE_FRAME_LENGTH);
}

} // extern "C"

/* ---------------------------------------------------------------- scenarios */

static void resetFakes()
{
    calls.clear();
    ptt = false;
    baseband_tx = false;
    readiness = DMR_TX_READY;
    wakeupHeld = false;
    clockMs = 0;
    toneFree = false;
    tonePlaying = false;
    toneAsked = NULL;
    rxOps = NULL;
    txOps = NULL;
    memset(&state, 0, sizeof(state));
    playing = capturing = speakerBusy = false;
    playbackAsks = playbackStops = 0;
    pushed.clear();
    refusals = 0;
    logs.clear();
    memset(&lastConfig, 0, sizeof(lastConfig));
    inits = configures = 0;
    startGroup = false;
    startDst = 0;
    startSrc = 0;
    memset(wakeupCsbk, 0, sizeof(wakeupCsbk));
    sentCsbk.clear();
    csbkHeld = false;
    stopRequests = 0;
    timedOut = false;
    sentData.clear();
    dataHeld = false;
    dataRet = 0;
}

static rtxStatus_t channel(freq_t rx, freq_t tx)
{
    rtxStatus_t s;
    memset(&s, 0, sizeof(s));
    s.opMode = OPMODE_DMR;
    s.opStatus = OFF;
    s.rxFrequency = rx;
    s.txFrequency = tx;
    s.dmrId = 3101003;
    s.dmrTalkgroup = 9;
    s.dmrColorCode = 1;
    s.dmrTimeslot = 0;
    s.dmrRxPromisc = 1;
    s.dmrTalkerAlias = 1;
    return s;
}

/* Run the mode until it settles in a state, at most a few steps. */
static void run(OpMode_DMR &mode, rtxStatus_t &s, int steps = 4)
{
    for (int i = 0; i < steps; i++)
        mode.update(&s, false);
}

/*
 * A call comes in, as the baseband hands its voice header to the mode: a
 * group call to a talkgroup, encrypted or not. Returns what the mode asked
 * of the baseband.
 */
static enum dmrRxAction callIn(bool encrypted = false, uint32_t dst = 9,
                               uint32_t src = 2357322)
{
    uint8_t lc[DMR_LC_LENGTH];
    dmr_buildVoiceLc(lc, true, dst, src);
    if (encrypted)
        lc[2] |= 0x40;

    struct dmrBurst b;
    memset(&b, 0, sizeof(b));
    b.kind = DMR_BURST_DATA;
    b.dataType = DMR_DATA_VOICE_HEADER;
    b.colorCode = 1;
    b.crcOk = true;
    b.locked = true;
    b.length = DMR_BURST_LC_LENGTH;
    memcpy(b.data, lc, DMR_BURST_LC_LENGTH);
    return rxOps->burst(&b);
}

/* The call is over, as the baseband reports it. */
static void callOver()
{
    rxOps->ended(DMR_END_TERMINATOR);
}

TEST_CASE("DMR opmode configures the baseband from the rtx status",
          "[dmr][opmode]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 443700000);
    s.dmrTimeslot = 1;

    mode.update(&s, false);
    REQUIRE(inits == 1);
    REQUIRE(lastConfig.access == DMR_ACCESS_DIRECT);
    REQUIRE(lastConfig.colorCode == 1);
    REQUIRE(lastConfig.timeslot == 2);
    REQUIRE(lastConfig.ownId == 3101003);

    // Only a new configuration reaches the running baseband
    mode.update(&s, false);
    REQUIRE(configures == 0);
    s.dmrColorCode = 3;
    mode.update(&s, true);
    REQUIRE(configures == 1);
    REQUIRE(lastConfig.colorCode == 3);
    REQUIRE(inits == 1);
}

TEST_CASE("DMR opmode takes the calls the rtx status asks for", "[dmr][opmode]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 443700000);
    s.dmrRxPromisc = 0;
    run(mode, s);

    // Group calls to the radio's talkgroup only
    REQUIRE(callIn(false, 91) == DMR_RX_NONE);
    REQUIRE(callIn(false, 9) == DMR_RX_FOLLOW);
    callOver();

    // A new talkgroup applies from the next call on
    s.dmrTalkgroup = 91;
    mode.update(&s, true);
    REQUIRE(callIn(false, 9) == DMR_RX_NONE);
    REQUIRE(callIn(false, 91) == DMR_RX_FOLLOW);
    callOver();

    // Promiscuous: every call
    s.dmrRxPromisc = 1;
    mode.update(&s, true);
    REQUIRE(callIn(false, 1234) == DMR_RX_FOLLOW);
}

TEST_CASE("DMR opmode takes a split of more than 10kHz as a repeater",
          "[dmr][opmode]")
{
    struct Case {
        freq_t rx, tx;
        enum dmrAccess access;
    };
    const Case cases[] = {
        { 443700000, 443700000, DMR_ACCESS_DIRECT },
        { 443700000, 443710000, DMR_ACCESS_DIRECT },
        { 443700000, 443710001, DMR_ACCESS_REPEATER },
        { 443710001, 443700000, DMR_ACCESS_REPEATER },
        { 443700000, 448700000, DMR_ACCESS_REPEATER },
    };

    for (const Case &c : cases) {
        resetFakes();
        OpMode_DMR mode;
        mode.enable();
        rtxStatus_t s = channel(c.rx, c.tx);
        mode.update(&s, false);
        REQUIRE(lastConfig.access == c.access);
    }
}

TEST_CASE("DMR opmode keys group and private calls", "[dmr][opmode]")
{
    for (int priv = 0; priv < 2; priv++) {
        resetFakes();
        OpMode_DMR mode;
        mode.enable();
        rtxStatus_t s = channel(443700000, 443700000);
        s.dmrPrivateCall = priv;
        s.dmrTalkgroup = priv ? 9990 : 91;
        run(mode, s);

        ptt = true;
        run(mode, s);
        REQUIRE(startGroup == (priv == 0));
        REQUIRE(startDst == (priv ? 9990u : 91u));
        REQUIRE(startSrc == 3101003);
    }
}

/* The link controls the mode gives for the next superframes. */
static std::vector<std::vector<uint8_t>> superframes(int count)
{
    std::vector<std::vector<uint8_t>> lcs;
    for (int i = 0; i < count; i++) {
        std::vector<uint8_t> lc(DMR_LC_LENGTH, 0);
        txOps->superframe(lc.data());
        lcs.push_back(lc);
    }
    return lcs;
}

TEST_CASE("DMR opmode sends the call in the superframes", "[dmr][opmode]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 443700000);
    run(mode, s);

    ptt = true;
    run(mode, s);
    REQUIRE(txOps != NULL);

    uint8_t call[DMR_LC_LENGTH];
    dmr_buildVoiceLc(call, true, 9, 3101003);
    for (const auto &lc : superframes(4))
        REQUIRE(memcmp(lc.data(), call, DMR_BURST_LC_LENGTH) == 0);
}

TEST_CASE("DMR opmode switches the radio off on every handover",
          "[dmr][opmode]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 443700000);

    run(mode, s); // Into reception
    REQUIRE(s.opStatus == RX);

    ptt = true; // Into transmission
    run(mode, s);
    REQUIRE(s.opStatus == TX);

    ptt = false; // The baseband sends its terminator, then back to reception
    baseband_tx = false;
    run(mode, s);
    REQUIRE(s.opStatus == RX);

    const std::vector<std::string> expected = {
        "disableRtx", "enableRx",   "disableRtx", "tone",
        "micOn",      "disableRtx", "enableTx",   "startTx",
        "micOff",     "disableRtx", "enableRx"
    };
    REQUIRE(calls == expected);
}

TEST_CASE("DMR opmode does not transmit without a DMR ID", "[dmr][opmode]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 443700000);
    s.dmrId = 0;
    run(mode, s);

    ptt = true;
    run(mode, s, 3);
    for (const std::string &c : calls) {
        REQUIRE(c != "enableTx");
        REQUIRE(c != "startTx");
        REQUIRE(c != "micOn");
    }
}

TEST_CASE("DMR opmode transmits only once the baseband is ready to",
          "[dmr][opmode]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 448700000);
    run(mode, s);

    // Not ready, as through a repeater whose timing is not known
    readiness = DMR_TX_UNABLE;
    ptt = true;
    run(mode, s, 3);
    for (const std::string &c : calls) {
        REQUIRE(c != "enableTx");
        REQUIRE(c != "startTx");
        REQUIRE(c != "micOn");
    }

    // Ready on the next press
    ptt = false;
    run(mode, s, 2);
    readiness = DMR_TX_READY;
    ptt = true;
    run(mode, s, 3);
    REQUIRE(s.opStatus == TX);
    REQUIRE(std::count(calls.begin(), calls.end(), "startTx") == 1);
}

TEST_CASE("DMR opmode refuses a key-up once per press of the PTT",
          "[dmr][opmode]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 448700000);
    run(mode, s);
    readiness = DMR_TX_UNABLE;

    // Held down: refused once, then left alone
    ptt = true;
    run(mode, s, 20);
    REQUIRE(refusals == 1);
    REQUIRE(s.opStatus == RX);

    // Released and pressed again: refused again
    ptt = false;
    run(mode, s, 2);
    ptt = true;
    run(mode, s, 5);
    REQUIRE(refusals == 2);
}

TEST_CASE("DMR opmode plays the call being received, unless it is encrypted",
          "[dmr][opmode]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 443700000);
    run(mode, s);
    calls.clear();

    // A call comes in and is played until it is over
    REQUIRE(callIn() == DMR_RX_FOLLOW);
    run(mode, s);
    REQUIRE(calls == std::vector<std::string>({ "playOn" }));
    REQUIRE(s.dmrLcValid == 1);
    REQUIRE(s.dmrRxSrcId == 2357322);
    callOver();
    run(mode, s);
    REQUIRE(calls == std::vector<std::string>({ "playOn", "playOff" }));

    // An encrypted one is shown but not played
    calls.clear();
    callIn(true);
    run(mode, s);
    REQUIRE(s.dmrLcValid == 1);
    REQUIRE(calls.empty());
}

TEST_CASE("DMR opmode queues the voice of the call for playback",
          "[dmr][opmode]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 443700000);
    run(mode, s);

    struct dmrBurst voice;
    memset(&voice, 0, sizeof(voice));
    voice.kind = DMR_BURST_VOICE;
    voice.crcOk = true;
    voice.locked = true;

    // No call: the voice is left alone
    REQUIRE(rxOps->burst(&voice) == DMR_RX_NONE);

    // The call's voice: the baseband hands its payload over, frame by frame
    callIn();
    REQUIRE(rxOps->burst(&voice) == DMR_RX_PLAY);

    uint8_t payload[DMR_BURST_VOICE_FRAMES * DMR_VOICE_FRAME_LENGTH];
    for (size_t i = 0; i < sizeof(payload); i++)
        payload[i] = (uint8_t)i;
    rxOps->voice(payload);
    REQUIRE(pushed == std::vector<uint8_t>(payload, payload + sizeof(payload)));

    // Until the call goes silent
    REQUIRE_FALSE(rxOps->expired(clockMs + 500));
    REQUIRE(rxOps->expired(clockMs + 501));
}

TEST_CASE("DMR opmode asks for playback until the speaker is free",
          "[dmr][opmode]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 443700000);
    run(mode, s);

    speakerBusy = true; // A voice prompt holds the speaker
    callIn();
    run(mode, s, 3);
    REQUIRE(playbackAsks == 3);
    REQUIRE_FALSE(playing);

    speakerBusy = false;
    run(mode, s, 1);
    REQUIRE(playing);
}

TEST_CASE("DMR opmode stops a playback that ended on its own", "[dmr][opmode]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 443700000);
    mode.update(&s, false);
    callIn();
    run(mode, s);
    REQUIRE(playing);

    // A voice prompt takes the speaker over: playback ends on its own, and is
    // asked for again while the call lasts
    playing = false;
    speakerBusy = true;
    int asks = playbackAsks;
    run(mode, s, 2);
    REQUIRE(playbackAsks == asks + 2);

    // The call ends: what that playback left behind is released
    playbackStops = 0;
    callOver();
    run(mode, s, 1);
    REQUIRE(playbackStops == 1);
}

TEST_CASE("DMR opmode runs the microphone for its transmission only",
          "[dmr][opmode]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 443700000);
    mode.update(&s, false);
    callIn(); // A call is being played when the PTT goes down
    run(mode, s);
    REQUIRE(playing);
    calls.clear();

    // The call is no longer played; the microphone starts before the key-up
    ptt = true;
    run(mode, s);
    const std::vector<std::string> keyed = { "playOff",    "disableRtx",
                                             "tone",       "micOn",
                                             "disableRtx", "enableTx",
                                             "startTx" };
    REQUIRE(calls == keyed);

    // The microphone runs until the baseband is done with the terminator
    ptt = false;
    run(mode, s, 1);
    REQUIRE(capturing);
    baseband_tx = false;
    rxOps->ended(DMR_END_TRANSMITTING);
    run(mode, s);
    REQUIRE_FALSE(capturing);
    REQUIRE(s.opStatus == RX);
}

TEST_CASE("DMR opmode stops the audio after the baseband when disabled",
          "[dmr][opmode]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 443700000);
    mode.update(&s, false);
    callIn();
    run(mode, s);
    calls.clear();
    mode.disable();
    REQUIRE(
        calls
        == std::vector<std::string>({ "terminate", "playOff", "disableRtx" }));

    resetFakes();
    mode.enable();
    s = channel(443700000, 443700000);
    run(mode, s);
    ptt = true;
    run(mode, s);
    calls.clear();
    mode.disable();
    REQUIRE(
        calls
        == std::vector<std::string>({ "terminate", "micOff", "disableRtx" }));
}

static int count(const std::string &call)
{
    return std::count(calls.begin(), calls.end(), call);
}

TEST_CASE("DMR opmode wakes the repeater up before keying up",
          "[dmr][opmode][repeater]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 448700000);
    run(mode, s);

    // The wake-up goes out with the radio transmitting, and in full
    readiness = DMR_TX_WAKEUP;
    wakeupHeld = true;
    ptt = true;
    calls.clear();
    run(mode, s, 3);
    REQUIRE(calls
            == std::vector<std::string>(
                { "disableRtx", "disableRtx", "enableTx", "wakeup" }));

    // Built by the mode, from the radio's own ID
    uint8_t expected[DMR_CSBK_LENGTH];
    dmr_buildWakeupCsbk(expected, 3101003);
    REQUIRE(memcmp(wakeupCsbk, expected, DMR_CSBK_LENGTH) == 0);

    // Then the radio listens for the repeater
    baseband_tx = false;
    calls.clear();
    run(mode, s, 3);
    REQUIRE(calls == std::vector<std::string>({ "disableRtx", "enableRx" }));

    // The repeater answers: key up
    readiness = DMR_TX_READY;
    calls.clear();
    run(mode, s, 1);
    REQUIRE(calls
            == std::vector<std::string>(
                { "tone", "micOn", "disableRtx", "enableTx", "startTx" }));
    REQUIRE(s.opStatus == TX);
    REQUIRE(refusals == 0);
}

TEST_CASE("DMR opmode gives up on a repeater after four wake-ups",
          "[dmr][opmode][repeater]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 448700000);
    run(mode, s);

    readiness = DMR_TX_WAKEUP;
    ptt = true;
    run(mode, s, 3);
    REQUIRE(count("wakeup") == 1);

    // Sent again after 600ms without an answer
    long long first = clockMs;
    while ((count("wakeup") < 2) && (clockMs - first < 2000))
        run(mode, s, 1);
    REQUIRE(count("wakeup") == 2);
    REQUIRE(clockMs - first >= 600);
    REQUIRE(clockMs - first < 650);

    // Four in all, then refused, once while the PTT stays down
    run(mode, s, 400);
    REQUIRE(count("wakeup") == 4);
    REQUIRE(refusals == 1);
    REQUIRE(count("startTx") == 0);
    REQUIRE(s.opStatus == RX);
}

TEST_CASE("DMR opmode stops waking the repeater up when the PTT is released",
          "[dmr][opmode][repeater]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 448700000);
    run(mode, s);

    readiness = DMR_TX_WAKEUP;
    ptt = true;
    run(mode, s, 3);

    ptt = false;
    run(mode, s, 3);
    REQUIRE(s.opStatus == RX);
    REQUIRE(count("wakeup") == 1);
    REQUIRE(count("startTx") == 0);
    REQUIRE(refusals == 0);
    REQUIRE(calls.back() == "enableRx");
}

TEST_CASE("DMR opmode waits for the wake-up to go out before letting go",
          "[dmr][opmode][repeater]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 448700000);
    run(mode, s);

    readiness = DMR_TX_WAKEUP;
    wakeupHeld = true;
    ptt = true;
    run(mode, s, 3);

    // Released while the burst is still going out: the radio stays on air
    ptt = false;
    calls.clear();
    run(mode, s, 3);
    REQUIRE(calls.empty());
    REQUIRE(s.opStatus == TX);

    baseband_tx = false;
    run(mode, s, 3);
    REQUIRE(s.opStatus == RX);
}

TEST_CASE("DMR opmode plays the talk permit tone ahead of the key-up",
          "[dmr][opmode][tone]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 443700000);
    run(mode, s);

    // The tone plays with the receiver on, nothing keyed yet
    toneFree = true;
    ptt = true;
    calls.clear();
    run(mode, s, 3);
    REQUIRE(calls
            == std::vector<std::string>({ "disableRtx", "tone", "enableRx" }));
    REQUIRE(std::string(toneAsked) == "permit:d=32,o=6,b=214:g,c,g,e.");
    REQUIRE(s.opStatus == TX);
    REQUIRE_FALSE(capturing);

    // Then the microphone and the key-up, once
    tonePlaying = false;
    calls.clear();
    run(mode, s, 3);
    REQUIRE(calls
            == std::vector<std::string>(
                { "micOn", "disableRtx", "enableTx", "startTx" }));
}

TEST_CASE("DMR opmode keys nothing if the PTT is released under the permit tone",
          "[dmr][opmode][tone]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 443700000);
    run(mode, s);

    toneFree = true;
    ptt = true;
    run(mode, s, 3);
    REQUIRE(tonePlaying);

    // Released before the tone is over: no tone left, no transmission
    ptt = false;
    run(mode, s, 3);
    REQUIRE(s.opStatus == RX);
    REQUIRE_FALSE(tonePlaying);
    REQUIRE(count("micOn") == 0);
    REQUIRE(count("startTx") == 0);
}

TEST_CASE("DMR opmode plays the talk permit tone once the repeater answers",
          "[dmr][opmode][tone][repeater]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 448700000);
    run(mode, s);

    // Not while waking the repeater up and listening for it
    readiness = DMR_TX_WAKEUP;
    toneFree = true;
    ptt = true;
    run(mode, s, 5);
    REQUIRE(count("tone") == 0);

    // Once it answers, with the receiver left on its downlink
    readiness = DMR_TX_READY;
    calls.clear();
    run(mode, s, 2);
    REQUIRE(calls == std::vector<std::string>({ "tone" }));

    // And the voice key-up after the tone
    tonePlaying = false;
    run(mode, s, 2);
    REQUIRE(count("startTx") == 1);
}

TEST_CASE("DMR opmode refuses the key-up if the repeater is lost under the tone",
          "[dmr][opmode][tone][repeater]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 448700000);
    run(mode, s);

    toneFree = true;
    ptt = true;
    run(mode, s, 3);
    REQUIRE(count("tone") == 1);

    // The downlink goes while the tone plays: the reject tone, no key-up
    readiness = DMR_TX_WAKEUP;
    tonePlaying = false;
    run(mode, s, 2);
    REQUIRE(refusals == 1);
    REQUIRE(count("reject") == 1);
    REQUIRE(count("startTx") == 0);
}

TEST_CASE("DMR opmode plays the talk reject tone while the PTT stays down",
          "[dmr][opmode][tone]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 448700000);
    run(mode, s);

    // Refused: the reject tone, once, held with the PTT
    readiness = DMR_TX_UNABLE;
    toneFree = true;
    ptt = true;
    run(mode, s, 10);
    REQUIRE(refusals == 1);
    REQUIRE(count("reject") == 1);
    REQUIRE(noteAsked == 605);
    REQUIRE(tonePlaying);

    // Released: silent
    ptt = false;
    run(mode, s, 2);
    REQUIRE_FALSE(tonePlaying);
    REQUIRE(count("toneOff") == 1);
}

/* ------------------------------------------------- talker alias and position */

/*
 * "AB1CDE Ryan Turner, Memphis TN!", 7-bit, header and three blocks, from the
 * talker alias tests (DMR_talkerAlias.cpp).
 */
static const uint8_t ALIAS_LC[DMR_TA_PDUS][DMR_BURST_LC_LENGTH] = {
    { 0x04, 0x00, 0x3F, 0x06, 0x13, 0x18, 0x71, 0x22, 0xA0 },
    { 0x05, 0x00, 0xA5, 0xE7, 0x0E, 0xE4, 0x15, 0x3A, 0xF2 },
    { 0x06, 0x00, 0xDD, 0x97, 0x92, 0xC4, 0x13, 0x72, 0xED },
    { 0x07, 0x00, 0xE1, 0xA3, 0x4F, 0x34, 0x15, 0x27, 0x21 },
};

static const char ALIAS[] = "AB1CDE Ryan Turner, Memphis TN!";

/* Memphis, 35.1495 N 90.0490 W, within 20 m, from DMR_linkControl.cpp. */
static const uint8_t GPS_LC[DMR_BURST_LC_LENGTH] = {
    0x08, 0x00, 0x03, 0x7F, 0xEE, 0x29, 0x31, 0xFD, 0x8B,
};

/*
 * The baseband hands up a completed embedded link control. Returns what the
 * mode asked of the baseband.
 */
static enum dmrRxAction embeddedLc(const uint8_t *lc, bool locked = true)
{
    struct dmrBurst b;
    memset(&b, 0, sizeof(b));
    b.kind = DMR_BURST_EMBEDDED_LC;
    b.colorCode = 1;
    b.crcOk = true;
    b.locked = locked;
    b.length = DMR_BURST_LC_LENGTH;
    memcpy(b.data, lc, DMR_BURST_LC_LENGTH);
    return rxOps->burst(&b);
}

/* Start the mode receiving on a channel with no call. */
static rtxStatus_t receiving(OpMode_DMR &mode)
{
    mode.enable();
    rtxStatus_t s = channel(443700000, 443700000);
    run(mode, s);
    return s;
}

TEST_CASE("DMR opmode collects the talker alias of the call", "[dmr][opmode]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);
    callIn();

    SECTION("In order, partial from the header on")
    {
        REQUIRE(embeddedLc(ALIAS_LC[0]) == DMR_RX_NONE);
        run(mode, s, 1);
        REQUIRE(std::string(s.dmrRxAlias) == "AB1CDE ");
        REQUIRE(s.dmrRxAliasDone == 0);

        for (size_t i = 1; i < DMR_TA_PDUS; i++)
            embeddedLc(ALIAS_LC[i]);
        run(mode, s, 1);
        REQUIRE(std::string(s.dmrRxAlias) == ALIAS);
        REQUIRE(s.dmrRxAliasDone == 1);
    }

    SECTION("Out of order, nothing before the header")
    {
        embeddedLc(ALIAS_LC[3]);
        embeddedLc(ALIAS_LC[1]);
        run(mode, s, 1);
        REQUIRE(s.dmrRxAlias[0] == '\0');
        REQUIRE(s.dmrRxAliasDone == 0);

        embeddedLc(ALIAS_LC[0]);
        embeddedLc(ALIAS_LC[2]);
        run(mode, s, 1);
        REQUIRE(std::string(s.dmrRxAlias) == ALIAS);
        REQUIRE(s.dmrRxAliasDone == 1);
    }

    // The call is still the same one
    REQUIRE(s.dmrLcValid == 1);
    REQUIRE(s.dmrRxSrcId == 2357322);
}

TEST_CASE("DMR opmode takes the position of the call", "[dmr][opmode]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);
    REQUIRE(s.dmrRxGpsValid == 0);

    callIn();
    REQUIRE(embeddedLc(GPS_LC) == DMR_RX_NONE);
    run(mode, s, 1);
    REQUIRE(s.dmrRxGpsValid == 1);
    REQUIRE(s.dmrRxLatitude == 35149502);
    REQUIRE(s.dmrRxLongitude == -90048999);
    REQUIRE(s.dmrRxPosError == DMR_POS_ERROR_20M);
}

TEST_CASE("DMR opmode keeps the talker alias until the next call",
          "[dmr][opmode]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);
    callIn();
    for (size_t i = 0; i < DMR_TA_PDUS; i++)
        embeddedLc(ALIAS_LC[i]);
    embeddedLc(GPS_LC);
    run(mode, s, 1);

    // Kept once the call is over, as the last heard IDs are
    callOver();
    run(mode, s);
    REQUIRE(s.dmrLcValid == 0);
    REQUIRE(std::string(s.dmrRxAlias) == ALIAS);
    REQUIRE(s.dmrRxGpsValid == 1);

    // And put back when a new configuration overwrites the status
    rtxStatus_t fresh = channel(443700000, 443700000);
    fresh.opStatus = s.opStatus;
    mode.update(&fresh, true);
    REQUIRE(std::string(fresh.dmrRxAlias) == ALIAS);
    REQUIRE(fresh.dmrRxGpsValid == 1);

    SECTION("Another station")
    {
        REQUIRE(callIn(false, 9, 3101003) == DMR_RX_FOLLOW);
    }

    SECTION("The same station, keying up again")
    {
        REQUIRE(callIn() == DMR_RX_FOLLOW);
    }

    run(mode, fresh, 1);
    REQUIRE(fresh.dmrLcValid == 1);
    REQUIRE(fresh.dmrRxAlias[0] == '\0');
    REQUIRE(fresh.dmrRxAliasDone == 0);
    REQUIRE(fresh.dmrRxGpsValid == 0);
}

TEST_CASE("DMR opmode takes a talker alias only during a call", "[dmr][opmode]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);

    // No call yet
    for (size_t i = 0; i < DMR_TA_PDUS; i++)
        embeddedLc(ALIAS_LC[i]);
    embeddedLc(GPS_LC);
    run(mode, s, 1);
    REQUIRE(s.dmrRxAlias[0] == '\0');
    REQUIRE(s.dmrRxGpsValid == 0);

    // A call, but its link controls came before the baseband locked
    callIn();
    embeddedLc(ALIAS_LC[0], false);
    embeddedLc(GPS_LC, false);
    run(mode, s, 1);
    REQUIRE(s.dmrRxAlias[0] == '\0');
    REQUIRE(s.dmrRxGpsValid == 0);

    // The call is over
    callOver();
    embeddedLc(ALIAS_LC[0]);
    embeddedLc(GPS_LC);
    run(mode, s, 1);
    REQUIRE(s.dmrRxAlias[0] == '\0');
    REQUIRE(s.dmrRxGpsValid == 0);
}

/* ------------------------------------------------------------------ CSBKs */

/* The radio's ID, 3101003, as a CSBK carries it. */
static const std::vector<uint8_t> UNDEFINED_TO_US = { 0xBE, 0x00, 0x00, 0x00,
                                                      0x2F, 0x51, 0x4B, 0x12,
                                                      0xD6, 0x87 };

/* A CSBK comes in, as the baseband hands it up. */
static enum dmrRxAction csbkIn(const std::vector<uint8_t> &block,
                               bool locked = true, bool crcOk = true)
{
    struct dmrBurst b;
    memset(&b, 0, sizeof(b));
    b.kind = DMR_BURST_DATA;
    b.dataType = DMR_DATA_CSBK;
    b.colorCode = 1;
    b.crcOk = crcOk;
    b.locked = locked;
    b.length = DMR_CSBK_LENGTH;
    memcpy(b.data, block.data(), block.size());
    return rxOps->burst(&b);
}

static int loggedLines(const char *text)
{
    return std::count_if(logs.begin(), logs.end(), [&](const std::string &l) {
        return l.find(text) != std::string::npos;
    });
}

#ifdef CONFIG_DMR_NO_VOICE
/*
 * A radio without a DMR vocoder: built with CONFIG_DMR_NO_VOICE, this case
 * alone runs ([novoice]).
 */
TEST_CASE("DMR opmode refuses the PTT on a radio without voice",
          "[dmr][opmode][novoice]")
{
    resetFakes();
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 443700000);
    run(mode, s);

    toneFree = true;
    ptt = true;
    run(mode, s, 5);
    for (const std::string &c : calls) {
        REQUIRE(c != "enableTx");
        REQUIRE(c != "startTx");
        REQUIRE(c != "micOn");
    }

    REQUIRE(refusals == 1);
    REQUIRE(loggedLines("tx: refused, no DMR voice on this radio") == 1);
    REQUIRE(count("reject") == 1);
    REQUIRE(noteAsked == 605);
}
#endif

TEST_CASE("DMR opmode takes a CSBK once, even before the lock",
          "[dmr][opmode][csbk]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);

    // The first copy came before the lock, the others are repeats
    REQUIRE(csbkIn(UNDEFINED_TO_US, false) == DMR_RX_NONE);
    clockMs += 60;
    csbkIn(UNDEFINED_TO_US);
    clockMs += 60;
    csbkIn(UNDEFINED_TO_US);
    REQUIRE(loggedLines("csbk: opcode 3E fid 00, 1234567 to 3101003, "
                        "not supported")
            == 1);

    // One that failed the check is not taken
    clockMs += 1000;
    csbkIn(UNDEFINED_TO_US, true, false);
    REQUIRE(loggedLines("csbk:") == 1);

    // Nor does a CSBK start a call
    run(mode, s, 1);
    REQUIRE(s.dmrLcValid == 0);
}

TEST_CASE("DMR opmode routes CSBKs by feature set and target",
          "[dmr][opmode][csbk]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);
    (void)s;

    std::vector<uint8_t> vendor = UNDEFINED_TO_US;
    vendor[1] = 0x10;
    csbkIn(vendor);
    REQUIRE(loggedLines("fid 10, 1234567 to 3101003") == 1);
    REQUIRE(loggedLines("not supported") == 0);

    std::vector<uint8_t> other = UNDEFINED_TO_US;
    other[6] = 0x4C;
    csbkIn(other);
    REQUIRE(loggedLines("to 3101004") == 1);
    REQUIRE(loggedLines("not supported") == 0);
}

/* The Feature Not Supported answer to UNDEFINED_TO_US. */
static const std::vector<uint8_t> FNS_ANSWER = { 0xA6, 0x00, 0xFE, 0x21, 0x2F,
                                                 0x51, 0x4B, 0x12, 0xD6, 0x87 };

/* Step the mode for a while, the clock moving on as it sleeps. */
static void runFor(OpMode_DMR &mode, rtxStatus_t &s, long long ms)
{
    long long end = clockMs + ms;
    while (clockMs < end) {
        long long before = clockMs;
        mode.update(&s, false);
        if (clockMs == before)
            clockMs += 1; // A step that moved on without sleeping
    }
}

static bool sentAnswer()
{
    return std::find(calls.begin(), calls.end(), "csbk") != calls.end();
}

TEST_CASE("DMR opmode answers an unsupported CSBK once the channel is idle",
          "[dmr][opmode][csbk]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);
    calls.clear();

    // Sent three times, a burst apart
    long long last = clockMs;
    csbkIn(UNDEFINED_TO_US, false);
    for (int i = 0; i < 2; i++) {
        runFor(mode, s, 60);
        last = clockMs;
        csbkIn(UNDEFINED_TO_US);
    }

    // Not while its copies come, nor straight after
    runFor(mode, s, 170);
    REQUIRE_FALSE(sentAnswer());

    // Then once, three bursts after the last copy
    while ((sentAnswer() == false) && (clockMs < last + 1000))
        mode.update(&s, false);
    REQUIRE(sentAnswer());
    REQUIRE(clockMs - last >= 180);
    REQUIRE(clockMs - last <= 200);
    REQUIRE(sentCsbk == FNS_ANSWER);
    REQUIRE(s.opStatus == TX);
    REQUIRE(calls
            == std::vector<std::string>({ "disableRtx", "enableTx", "csbk" }));

    // Back to reception once it is out, and not sent again
    calls.clear();
    run(mode, s);
    REQUIRE(s.opStatus == RX);
    REQUIRE(std::find(calls.begin(), calls.end(), "enableRx") != calls.end());
    runFor(mode, s, 4000);
    REQUIRE(std::count(calls.begin(), calls.end(), "csbk") == 0);
}

TEST_CASE("DMR opmode refuses a presence check with Feature Not Supported",
          "[dmr][opmode][csbk]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);

    std::vector<uint8_t> uuVReq = UNDEFINED_TO_US;
    uuVReq[0] = 0x84;
    csbkIn(uuVReq);
    runFor(mode, s, 300);
    REQUIRE(sentAnswer());

    std::vector<uint8_t> expected = FNS_ANSWER;
    expected[2] = 0xC4; // Service type: UU_V_Req
    REQUIRE(sentCsbk == expected);
}

TEST_CASE("DMR opmode stays with the radio while it answers",
          "[dmr][opmode][csbk]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);
    csbkHeld = true;

    csbkIn(UNDEFINED_TO_US);
    runFor(mode, s, 300);
    REQUIRE(sentAnswer());
    REQUIRE(s.opStatus == TX);

    // Held while the burst goes out, the PTT waiting
    ptt = true;
    run(mode, s);
    REQUIRE(s.opStatus == TX);
    REQUIRE(std::count(calls.begin(), calls.end(), "startTx") == 0);

    // Then reception, and the PTT's call
    baseband_tx = false;
    run(mode, s, 8);
    REQUIRE(std::count(calls.begin(), calls.end(), "startTx") == 1);
}

TEST_CASE("DMR opmode does not answer over a call", "[dmr][opmode][csbk]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);

    callIn();
    csbkIn(UNDEFINED_TO_US);
    runFor(mode, s, 3500);
    REQUIRE_FALSE(sentAnswer());
    REQUIRE(loggedLines("fns: not sent, channel busy") == 1);
}

TEST_CASE("DMR opmode answers after a busy channel frees up",
          "[dmr][opmode][csbk]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);

    // Someone else's CSBKs keep the channel busy for 800 ms
    std::vector<uint8_t> other = UNDEFINED_TO_US;
    other[0] = 0xBD; // Pre_CSBK, to another station
    other[6] = 0x4C;
    csbkIn(UNDEFINED_TO_US);
    for (int i = 0; i < 13; i++) {
        runFor(mode, s, 60);
        other[2] = i; // Each a new one
        csbkIn(other);
        REQUIRE_FALSE(sentAnswer());
    }

    runFor(mode, s, 3000);
    REQUIRE(sentAnswer());
    REQUIRE(sentCsbk == FNS_ANSWER);
    REQUIRE(loggedLines("fns: not sent") == 0);
}

TEST_CASE("DMR opmode never answers where it may not transmit",
          "[dmr][opmode][csbk]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);

    SECTION("Transmission disabled")
    {
        s.txDisable = 1;
        csbkIn(UNDEFINED_TO_US);
        runFor(mode, s, 500);
        REQUIRE(loggedLines("fns: not sent, transmit disabled") == 1);
    }

    SECTION("A repeater not heard")
    {
        readiness = DMR_TX_WAKEUP;
        csbkIn(UNDEFINED_TO_US);
        runFor(mode, s, 500);
        REQUIRE(loggedLines("fns: not sent, no repeater timing") == 1);
        REQUIRE(std::count(calls.begin(), calls.end(), "wakeup") == 0);
    }

    SECTION("The PTT pressed")
    {
        csbkIn(UNDEFINED_TO_US);
        ptt = true;
        run(mode, s, 1);
        REQUIRE(loggedLines("fns: not sent, keyed up") == 1);
        ptt = false;
        baseband_tx = false;
        runFor(mode, s, 500);
    }

    REQUIRE_FALSE(sentAnswer());
}

/* ------------------------------------------------------------ the services */

/*
 * Signalling services between this radio, 3101003 (0x2F514B), and 1234567
 * (0x12D687), in the layouts of DMR_csbk.cpp.
 */
static const std::vector<uint8_t> CHECK_OF_US = {
    0xA4, 0x10, 0x00, 0x00, 0x12, 0xD6, 0x87, 0x2F, 0x51, 0x4B
};
static const std::vector<uint8_t> CHECK_ANSWER = {
    0xA4, 0x10, 0x00, 0x80, 0x12, 0xD6, 0x87, 0x2F, 0x51, 0x4B
};
static const std::vector<uint8_t> ALERT_TO_US = {
    0x9F, 0x00, 0x00, 0x00, 0x2F, 0x51, 0x4B, 0x12, 0xD6, 0x87
};
static const std::vector<uint8_t> ALERT_ACK = { 0xA0, 0x00, 0x00, 0x00, 0x12,
                                                0xD6, 0x87, 0x2F, 0x51, 0x4B };
static const std::vector<uint8_t> ALARM_TO_TG9 = {
    0xA7, 0x10, 0x00, 0x00, 0x00, 0x00, 0x09, 0x12, 0xD6, 0x87
};

/* Our radio check of 1234567, and the answer to it. */
static const std::vector<uint8_t> OUR_CHECK = { 0xA4, 0x10, 0x00, 0x00, 0x2F,
                                                0x51, 0x4B, 0x12, 0xD6, 0x87 };
static const std::vector<uint8_t> OUR_CHECK_ANSWER = { 0xA4, 0x10, 0x00, 0x80,
                                                       0x2F, 0x51, 0x4B, 0x12,
                                                       0xD6, 0x87 };

/*
 * The mode, stopped when a scenario ends: a request it leaves running lives
 * in the mode's statics, and would go out in the next scenario.
 */
struct ServicedMode : public OpMode_DMR {
    ~ServicedMode()
    {
        disable();
    }
};

/* Receiving, with no request left over from another scenario. */
static rtxStatus_t servicing(OpMode_DMR &mode)
{
    mode.disable();
    calls.clear();
    rtxStatus_t s = receiving(mode);
    calls.clear();
    return s;
}

/* Step the mode until a CSBK goes out, for at most a while. */
static bool sendsWithin(OpMode_DMR &mode, rtxStatus_t &s, long long ms)
{
    long long end = clockMs + ms;
    while ((sentAnswer() == false) && (clockMs < end)) {
        long long before = clockMs;
        mode.update(&s, false);
        if (clockMs == before)
            clockMs += 1;
    }

    return sentAnswer();
}

/* Let the CSBK out and the mode back to reception. */
static void sendDone(OpMode_DMR &mode, rtxStatus_t &s)
{
    baseband_tx = false;
    run(mode, s);
    REQUIRE(s.opStatus == RX);
    calls.clear();
}

TEST_CASE("DMR opmode answers a radio check of this radio",
          "[dmr][opmode][service]")
{
    resetFakes();
    ServicedMode mode;
    rtxStatus_t s = servicing(mode);
    uint8_t seq = s.dmrSvcRxSeq;

    long long last = clockMs;
    csbkIn(CHECK_OF_US);
    REQUIRE(sendsWithin(mode, s, 1000));
    REQUIRE(sentCsbk == CHECK_ANSWER);
    REQUIRE(clockMs - last >= 180);
    REQUIRE(clockMs - last <= 200);
    REQUIRE(loggedLines("tx: csbk answer 24") == 1);

    // Nothing for the user to see
    sendDone(mode, s);
    REQUIRE(s.dmrSvcRxSeq == seq);

    // Of another radio: no answer
    std::vector<uint8_t> other = CHECK_OF_US;
    other[9] = 0x4C;
    csbkIn(other);
    REQUIRE_FALSE(sendsWithin(mode, s, 2000));
}

TEST_CASE("DMR opmode acknowledges a call alert and tells it",
          "[dmr][opmode][service]")
{
    resetFakes();
    ServicedMode mode;
    rtxStatus_t s = servicing(mode);
    uint8_t seq = s.dmrSvcRxSeq;

    csbkIn(ALERT_TO_US);
    REQUIRE(sendsWithin(mode, s, 1000));
    REQUIRE(sentCsbk == ALERT_ACK);
    sendDone(mode, s);

    REQUIRE(s.dmrSvcRxSeq != seq);
    REQUIRE(s.dmrSvcRxSeq != 0);
    REQUIRE(s.dmrSvcRxKind == DMR_SERVICE_CALL_ALERT);
    REQUIRE(s.dmrSvcRxSrcId == 1234567);
    REQUIRE(s.dmrSvcRxDstId == 3101003);
    seq = s.dmrSvcRxSeq;

    // Its caller, not hearing the ack, tries again: acknowledged, told once
    runFor(mode, s, 1300);
    csbkIn(ALERT_TO_US);
    REQUIRE(sendsWithin(mode, s, 1000));
    REQUIRE(sentCsbk == ALERT_ACK);
    sendDone(mode, s);
    REQUIRE(s.dmrSvcRxSeq == seq);

    // A new alert later on is told again
    runFor(mode, s, 10000);
    csbkIn(ALERT_TO_US);
    run(mode, s, 1);
    REQUIRE(s.dmrSvcRxSeq != seq);

    // A new configuration overwrites the status: told again as it was
    rtxStatus_t fresh = channel(443700000, 443700000);
    fresh.opStatus = s.opStatus;
    s = fresh;
    mode.update(&s, true);
    REQUIRE(s.dmrSvcRxKind == DMR_SERVICE_CALL_ALERT);
    REQUIRE(s.dmrSvcRxSrcId == 1234567);
}

TEST_CASE("DMR opmode tells an emergency alarm it hears",
          "[dmr][opmode][service]")
{
    resetFakes();
    ServicedMode mode;
    rtxStatus_t s = servicing(mode);
    s.dmrRxPromisc = 0;
    mode.update(&s, true);
    uint8_t seq = s.dmrSvcRxSeq;

    // To another talkgroup: not ours to hear
    std::vector<uint8_t> other = ALARM_TO_TG9;
    other[6] = 0x5B;
    csbkIn(other);
    run(mode, s, 1);
    REQUIRE(s.dmrSvcRxSeq == seq);

    csbkIn(ALARM_TO_TG9);
    run(mode, s, 1);
    REQUIRE(s.dmrSvcRxSeq != seq);
    REQUIRE(s.dmrSvcRxKind == DMR_SERVICE_EMERGENCY_ALARM);
    REQUIRE(s.dmrSvcRxSrcId == 1234567);
    REQUIRE(s.dmrSvcRxDstId == 9);

    // Repeated a second later: told once, and never answered
    runFor(mode, s, 1000);
    seq = s.dmrSvcRxSeq;
    csbkIn(ALARM_TO_TG9);
    REQUIRE_FALSE(sendsWithin(mode, s, 3000));
    REQUIRE(s.dmrSvcRxSeq == seq);
}

TEST_CASE("DMR opmode sends a radio check until answered",
          "[dmr][opmode][service]")
{
    resetFakes();
    ServicedMode mode;
    rtxStatus_t s = servicing(mode);

    REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_RADIO_CHECK, 1234567) == 0);
    REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_CALL_ALERT, 1234567)
            == -EBUSY);

    REQUIRE(sendsWithin(mode, s, 1000));
    REQUIRE(sentCsbk == OUR_CHECK);
    REQUIRE(s.dmrSvcTxKind == DMR_SERVICE_RADIO_CHECK);
    REQUIRE(s.dmrSvcTxDstId == 1234567);
    REQUIRE(s.dmrSvcTxResult == DMR_SERVICE_RUNNING);
    REQUIRE(calls
            == std::vector<std::string>({ "disableRtx", "enableTx", "csbk" }));
    sendDone(mode, s);

    // Still busy while waiting for the answer, which comes
    REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_CALL_ALERT, 1234567)
            == -EBUSY);
    runFor(mode, s, 400);
    csbkIn(OUR_CHECK_ANSWER);
    run(mode, s, 1);
    REQUIRE(s.dmrSvcTxResult == DMR_SERVICE_ANSWERED);

    // Not sent again, and the next one may be asked for
    runFor(mode, s, 3000);
    REQUIRE_FALSE(sentAnswer());
    REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_CALL_ALERT, 1234567) == 0);
}

TEST_CASE("DMR opmode tries a radio check three times",
          "[dmr][opmode][service]")
{
    resetFakes();
    ServicedMode mode;
    rtxStatus_t s = servicing(mode);

    REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_RADIO_CHECK, 1234567) == 0);

    std::vector<long long> tries;
    for (int i = 0; i < 4; i++) {
        if (sendsWithin(mode, s, 3000) == false)
            break;
        tries.push_back(clockMs);
        sendDone(mode, s);
    }

    REQUIRE(tries.size() == 3);
    REQUIRE(tries[1] - tries[0] >= 1500);
    REQUIRE(tries[2] - tries[1] >= 1500);
    REQUIRE(s.dmrSvcTxResult == DMR_SERVICE_NO_ANSWER);
}

TEST_CASE("DMR opmode sends a call alert and takes its acknowledgement",
          "[dmr][opmode][service]")
{
    resetFakes();
    ServicedMode mode;
    rtxStatus_t s = servicing(mode);

    REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_CALL_ALERT, 1234567) == 0);
    REQUIRE(sendsWithin(mode, s, 1000));
    const std::vector<uint8_t> alert = { 0x9F, 0x10, 0x00, 0x00, 0x12,
                                         0xD6, 0x87, 0x2F, 0x51, 0x4B };
    REQUIRE(sentCsbk == alert);
    sendDone(mode, s);

    // The acknowledgement, under the standard feature set
    const std::vector<uint8_t> ack = { 0xA0, 0x00, 0x00, 0x00, 0x2F,
                                       0x51, 0x4B, 0x12, 0xD6, 0x87 };
    csbkIn(ack);
    run(mode, s, 1);
    REQUIRE(s.dmrSvcTxResult == DMR_SERVICE_ANSWERED);
}

TEST_CASE("DMR opmode sends an emergency alarm to its talkgroup",
          "[dmr][opmode][service]")
{
    resetFakes();
    ServicedMode mode;
    rtxStatus_t s = servicing(mode);

    REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_EMERGENCY_ALARM, 0) == 0);

    std::vector<long long> tries;
    for (int i = 0; i < 4; i++) {
        if (sendsWithin(mode, s, 3000) == false)
            break;
        tries.push_back(clockMs);
        const std::vector<uint8_t> alarm = { 0xA7, 0x10, 0x00, 0x00, 0x00,
                                             0x00, 0x09, 0x2F, 0x51, 0x4B };
        REQUIRE(sentCsbk == alarm);
        sendDone(mode, s);
    }

    REQUIRE(tries.size() == 3);
    REQUIRE(tries[1] - tries[0] >= 1000);
    REQUIRE(s.dmrSvcTxKind == DMR_SERVICE_EMERGENCY_ALARM);
    REQUIRE(s.dmrSvcTxDstId == 9);
    REQUIRE(s.dmrSvcTxResult == DMR_SERVICE_SENT);
}

TEST_CASE("DMR opmode refuses a service it cannot send",
          "[dmr][opmode][service]")
{
    resetFakes();
    ServicedMode mode;
    mode.disable();

    // Not running
    REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_RADIO_CHECK, 1234567)
            == -ENODEV);

    rtxStatus_t s = servicing(mode);
    (void)s;
    REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_NONE, 1234567) == -EINVAL);
    REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_RADIO_CHECK, 0) == -EINVAL);
    REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_CALL_ALERT, 0x1000000)
            == -EINVAL);
}

TEST_CASE("DMR opmode never sends a service where it may not transmit",
          "[dmr][opmode][service]")
{
    resetFakes();
    ServicedMode mode;
    rtxStatus_t s = servicing(mode);

    SECTION("Transmission disabled")
    {
        s.txDisable = 1;
        REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_EMERGENCY_ALARM, 0)
                == 0);
        REQUIRE_FALSE(sendsWithin(mode, s, 3000));
        REQUIRE(loggedLines("service: not sent, transmit disabled") == 1);
    }

    SECTION("Over a call")
    {
        callIn();
        REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_CALL_ALERT, 1234567)
                == 0);
        REQUIRE_FALSE(sendsWithin(mode, s, 5000));
        REQUIRE(loggedLines("service: not sent, channel busy") == 1);
    }

    REQUIRE(s.dmrSvcTxResult == DMR_SERVICE_NOT_SENT);
}

TEST_CASE("DMR opmode wakes the repeater up for a service request",
          "[dmr][opmode][service][repeater]")
{
    resetFakes();
    ServicedMode mode;
    rtxStatus_t s = servicing(mode);

    readiness = DMR_TX_WAKEUP;
    REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_RADIO_CHECK, 1234567) == 0);
    long long asked = clockMs;
    while ((count("wakeup") == 0) && (clockMs - asked < 1000))
        run(mode, s, 1);
    REQUIRE(count("wakeup") == 1);
    REQUIRE(s.opStatus == TX);
    REQUIRE_FALSE(sentAnswer());

    // Listening for the repeater, nothing sent yet
    runFor(mode, s, 300);
    REQUIRE_FALSE(sentAnswer());
    REQUIRE(s.dmrSvcTxResult == DMR_SERVICE_RUNNING);

    // The repeater answers: the try goes out at once, the PTT never pressed
    readiness = DMR_TX_READY;
    run(mode, s, 1);
    REQUIRE(sentAnswer());
    REQUIRE(sentCsbk == OUR_CHECK);
    REQUIRE(loggedLines("tx: the repeater answered") == 1);
    REQUIRE(loggedLines("tx: service 24, try 1") == 1);
    REQUIRE(count("tone") == 0);
    REQUIRE(count("startTx") == 0);
    sendDone(mode, s);

    // And its answer is taken
    csbkIn(OUR_CHECK_ANSWER);
    run(mode, s, 1);
    REQUIRE(s.dmrSvcTxResult == DMR_SERVICE_ANSWERED);
}

TEST_CASE("DMR opmode ends a service request when the repeater sleeps on",
          "[dmr][opmode][service][repeater]")
{
    resetFakes();
    ServicedMode mode;
    rtxStatus_t s = servicing(mode);

    readiness = DMR_TX_WAKEUP;
    REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_CALL_ALERT, 1234567) == 0);
    runFor(mode, s, 4000);

    // As many wake-ups as for a call, then no repeater, and nothing more
    REQUIRE(count("wakeup") == 4);
    REQUIRE_FALSE(sentAnswer());
    REQUIRE(loggedLines("service: not sent, the repeater does not answer")
            == 1);
    REQUIRE(refusals == 0);
    REQUIRE(s.opStatus == RX);
    REQUIRE(s.dmrSvcTxKind == DMR_SERVICE_CALL_ALERT);
    REQUIRE(s.dmrSvcTxResult == DMR_SERVICE_NO_REPEATER);

    runFor(mode, s, 4000);
    REQUIRE(count("wakeup") == 4);

    // The next request may go
    REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_CALL_ALERT, 1234567) == 0);
}

TEST_CASE("DMR opmode answers before sending its own request",
          "[dmr][opmode][service]")
{
    resetFakes();
    ServicedMode mode;
    rtxStatus_t s = servicing(mode);

    csbkIn(CHECK_OF_US);
    REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_RADIO_CHECK, 1234567) == 0);
    REQUIRE(sendsWithin(mode, s, 1000));
    REQUIRE(sentCsbk == CHECK_ANSWER);

    // Then the request, once the answer is out
    baseband_tx = false;
    calls.clear();
    REQUIRE(sendsWithin(mode, s, 1000));
    REQUIRE(sentCsbk == OUR_CHECK);
}

/* ------------------------------------------------------------ the timeout */

TEST_CASE("DMR opmode ends a transmission at the transmit timeout",
          "[dmr][opmode][tx]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);

    ptt = true;
    run(mode, s);
    REQUIRE(s.opStatus == TX);
    REQUIRE(baseband_tx);

    // Held: still going
    runFor(mode, s, 1000);
    REQUIRE(stopRequests == 0);

    // The rtx timeout withdraws the PTT: asked to end
    toneFree = true;
    timedOut = true;
    run(mode, s);
    REQUIRE(stopRequests >= 1);
    REQUIRE(s.opStatus == TX);

    // The terminator goes out; the PTT still held keys nothing up and the
    // reject tone plays until the release
    baseband_tx = false;
    runFor(mode, s, 2000);
    REQUIRE(s.opStatus == RX);
    REQUIRE(refusals == 1);
    REQUIRE(loggedLines("tx: refused, transmit timeout") == 1);
    REQUIRE(std::count(calls.begin(), calls.end(), "startTx") == 1);
    REQUIRE(std::count(calls.begin(), calls.end(), "reject") == 1);
    REQUIRE(std::count(calls.begin(), calls.end(), "toneOff") == 0);

    // Released: the tone stops; pressed again: a new transmission
    ptt = false;
    timedOut = false;
    run(mode, s);
    REQUIRE(std::count(calls.begin(), calls.end(), "toneOff") == 1);
    toneFree = false;
    ptt = true;
    run(mode, s);
    REQUIRE(std::count(calls.begin(), calls.end(), "startTx") == 2);
}

TEST_CASE("DMR opmode transmit timeout ends without a refusal if released",
          "[dmr][opmode][tx]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);

    ptt = true;
    run(mode, s);
    timedOut = true;
    run(mode, s);
    REQUIRE(stopRequests >= 1);

    // Released before the terminator is out: the timeout is over too
    ptt = false;
    timedOut = false;
    baseband_tx = false;
    run(mode, s);
    REQUIRE(s.opStatus == RX);
    REQUIRE(refusals == 0);
}

/*
 * Key a call up from a station with a callsign, and get the link controls of
 * its first superframes.
 */
static std::vector<std::vector<uint8_t>>
keyCall(const char *callsign, int count = 8, bool alias = true)
{
    OpMode_DMR mode;
    mode.enable();
    rtxStatus_t s = channel(443700000, 443700000);
    memcpy(s.source_address, callsign,
           std::min(strlen(callsign), sizeof(s.source_address)));
    s.dmrTalkerAlias = alias;
    run(mode, s);

    ptt = true;
    run(mode, s);
    REQUIRE(txOps != NULL);
    return superframes(count);
}

/* The opcodes of link controls. */
static std::vector<uint8_t>
opcodesOf(const std::vector<std::vector<uint8_t>> &lcs)
{
    std::vector<uint8_t> out;
    for (const auto &lc : lcs)
        out.push_back(dmr_lcOpcode(lc.data()));
    return out;
}

/* The talker alias a receiver collects from link controls. */
static std::string aliasOf(const std::vector<std::vector<uint8_t>> &lcs)
{
    struct dmrTalkerAlias ta;
    dmrTalkerAlias_reset(&ta);
    for (const auto &lc : lcs) {
        struct dmrTalkerAliasLc pdu;
        if (dmr_parseTalkerAliasLc(lc.data(), &pdu) == 0)
            dmrTalkerAlias_add(&ta, &pdu);
    }

    char text[DMR_TA_TEXT_SIZE];
    REQUIRE(dmrTalkerAlias_getText(&ta, text, sizeof(text)) == 0);
    return std::string(text);
}

TEST_CASE("DMR opmode sends the callsign as talker alias", "[dmr][opmode]")
{
    uint8_t call[DMR_LC_LENGTH];
    dmr_buildVoiceLc(call, true, 9, 3101003);

    SECTION("A callsign whole in the header")
    {
        resetFakes();
        auto lcs = keyCall("AB1CDE");
        REQUIRE(opcodesOf(lcs)
                == std::vector<uint8_t>({ 0, 4, 0, 4, 0, 4, 0, 4 }));
        for (size_t i = 0; i < lcs.size(); i += 2)
            REQUIRE(memcmp(lcs[i].data(), call, DMR_BURST_LC_LENGTH) == 0);
        REQUIRE(aliasOf(lcs) == "AB1CDE");
    }

    SECTION("A callsign as long as its field")
    {
        resetFakes();
        auto lcs = keyCall("AB1CDE/P12");
        REQUIRE(opcodesOf(lcs)
                == std::vector<uint8_t>({ 0, 4, 0, 5, 0, 4, 0, 5 }));
        REQUIRE(aliasOf(lcs) == "AB1CDE/P12");
    }

    SECTION("No callsign, no alias")
    {
        resetFakes();
        auto lcs = keyCall("");
        REQUIRE(opcodesOf(lcs)
                == std::vector<uint8_t>({ 0, 0, 0, 0, 0, 0, 0, 0 }));
    }

    SECTION("No alias when it is turned off")
    {
        resetFakes();
        auto lcs = keyCall("AB1CDE", 8, false);
        REQUIRE(opcodesOf(lcs)
                == std::vector<uint8_t>({ 0, 0, 0, 0, 0, 0, 0, 0 }));
        for (const auto &lc : lcs)
            REQUIRE(memcmp(lc.data(), call, DMR_BURST_LC_LENGTH) == 0);
    }
}

TEST_CASE("DMR opmode sends the position of a fix", "[dmr][opmode]")
{
    resetFakes();
    state.settings.gps_enabled = true;
    state.gps_data.fix_type = FIX_TYPE_3D;
    state.gps_data.latitude = 35149502;
    state.gps_data.longitude = -90048999;
    state.gps_data.hdop = 120;

    SECTION("With the alias, in turns")
    {
        auto lcs = keyCall("AB1CDE");
        REQUIRE(opcodesOf(lcs)
                == std::vector<uint8_t>({ 0, 4, 0, 8, 0, 4, 0, 8 }));

        struct dmrGpsInfo gps;
        REQUIRE(dmr_parseGpsInfoLc(lcs[3].data(), &gps) == 0);
        REQUIRE(gps.latitude == 35149502);
        REQUIRE(gps.longitude == -90048999);
        REQUIRE(gps.error == DMR_POS_ERROR_20M); // HDOP 1.2, about 6 m
    }

    SECTION("A 2D fix will do")
    {
        state.gps_data.fix_type = FIX_TYPE_2D;
        auto lcs = keyCall("");
        REQUIRE(opcodesOf(lcs)
                == std::vector<uint8_t>({ 0, 8, 0, 8, 0, 8, 0, 8 }));
    }

    SECTION("No dilution of precision reported, the error is unknown")
    {
        state.gps_data.hdop = 0;
        auto lcs = keyCall("");
        struct dmrGpsInfo gps;
        REQUIRE(dmr_parseGpsInfoLc(lcs[1].data(), &gps) == 0);
        REQUIRE(gps.error == DMR_POS_ERROR_UNKNOWN);
    }

    SECTION("Not without a fix")
    {
        state.gps_data.fix_type = FIX_TYPE_NOT_AVAIL;
        auto lcs = keyCall("AB1CDE");
        REQUIRE(opcodesOf(lcs)
                == std::vector<uint8_t>({ 0, 4, 0, 4, 0, 4, 0, 4 }));
    }

    SECTION("Alone with the alias turned off")
    {
        auto lcs = keyCall("AB1CDE", 8, false);
        REQUIRE(opcodesOf(lcs)
                == std::vector<uint8_t>({ 0, 8, 0, 8, 0, 8, 0, 8 }));
    }

    SECTION("Not with the GPS off")
    {
        state.settings.gps_enabled = false;
        auto lcs = keyCall("AB1CDE");
        REQUIRE(opcodesOf(lcs)
                == std::vector<uint8_t>({ 0, 4, 0, 4, 0, 4, 0, 4 }));
    }
}

/* ------------------------------------------------------------ packet data */

static constexpr uint32_t OWN_ID = 3101003;
static constexpr uint32_t PEER_ID = 2357322;
static uint8_t dataScratch[DMR_DATA_TX_SCRATCH];

/* A burst as the baseband hands it up, from one as it is sent. */
static struct dmrBurst dataBurst(const struct dmrDataBurst &sent)
{
    struct dmrBurst b;
    memset(&b, 0, sizeof(b));
    b.kind = DMR_BURST_DATA;
    b.dataType = (enum dmrDataType)sent.dataType;
    b.colorCode = 1;
    b.crcOk = true;
    b.locked = true;
    switch (sent.dataType) {
        case DMR_DATA_RATE_3_4:
            b.length = DMR_BLOCK_3_4_LENGTH;
            break;
        case DMR_DATA_CSBK:
            b.length = DMR_CSBK_LENGTH;
            break;
        default:
            b.length = DMR_BLOCK_1_2_LENGTH;
            break;
    }
    memcpy(b.data, sent.octets, b.length);
    return b;
}

static std::vector<struct dmrDataBurst> textFrom(const char *text,
                                                 bool confirmed, bool group,
                                                 uint8_t seq = 2,
                                                 uint8_t format = DMR_TEXT_ETSI)
{
    struct dmrTextSend m = {};
    m.text = text;
    m.srcId = PEER_ID;
    m.dstId = group ? 9 : OWN_ID;
    m.format = format;
    m.rate = confirmed ? DMR_RATE_3_4 : DMR_RATE_1_2;
    m.sendSeq = seq;
    m.group = group;
    m.confirmed = confirmed;

    std::vector<struct dmrDataBurst> bursts(DMR_DATA_TX_MAX_BURSTS);
    int n = dmrData_buildText(&m, 2, dataScratch, bursts.data(), bursts.size());
    REQUIRE(n > 0);
    bursts.resize(n);
    return bursts;
}

/*
 * The bursts come in a slot pair apart, the mode stepping in between, but for
 * those left out.
 */
static void dataIn(OpMode_DMR &mode, rtxStatus_t &s,
                   const std::vector<struct dmrDataBurst> &bursts,
                   const std::vector<size_t> &lost = {})
{
    for (size_t i = 0; i < bursts.size(); i++) {
        if (std::find(lost.begin(), lost.end(), i) == lost.end()) {
            struct dmrBurst b = dataBurst(bursts[i]);
            rxOps->burst(&b);
        }
        if (i + 1 < bursts.size())
            runFor(mode, s, DMR_DATA_BURST_PERIOD);
    }
}

/* A receive or transmit descriptor with its text packet. */
struct TextDesc {
    struct dmrTextPacket packet;
    struct pktDesc desc;

    TextDesc()
    {
        memset(&packet, 0, sizeof(packet));
        desc.status = PKT_STATUS_SUBMITTED;
        desc.buffer = &packet;
        desc.size = sizeof(packet);
        desc.res = 0;
    }
};

/* The response the mode sent, read back. */
static struct dmrDataHeader sentResponse(size_t index = 0)
{
    struct dmrDataHeader h;
    memset(&h, 0, sizeof(h));
    REQUIRE(sentData.size() > index);
    REQUIRE(dmrDataHeader_parse(sentData[index][0].octets, &h) == 0);
    REQUIRE(h.format == DMR_DPF_RESPONSE);
    return h;
}

/*
 * Stops the mode when a scenario ends, so that it hands back the descriptors
 * it holds while they are still there: declared after them.
 */
struct ModeStop {
    OpMode_DMR &mode;

    ~ModeStop()
    {
        mode.disable();
    }
};

static bool sentAny(const char *what)
{
    return std::find(calls.begin(), calls.end(), what) != calls.end();
}

TEST_CASE("DMR opmode hands a received text up", "[dmr][opmode][data]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);
    TextDesc rx, again;
    ModeStop stop{ mode };
    REQUIRE(mode.addPacketRx(&rx.desc) == 0);

    SECTION("Unconfirmed to the group, with no response")
    {
        dataIn(mode, s, textFrom("Hello", false, true));
        REQUIRE(rx.desc.status == PKT_STATUS_DONE);
        REQUIRE(rx.desc.res == (ssize_t)(DMR_TEXT_PKT_HEADER + 6));
        REQUIRE(std::string(rx.packet.text) == "Hello");
        REQUIRE(rx.packet.srcId == PEER_ID);
        REQUIRE(rx.packet.dstId == 9);
        REQUIRE(rx.packet.group == 1);
        REQUIRE(rx.packet.format == DMR_TEXT_ETSI);

        runFor(mode, s, 500);
        REQUIRE(sentData.empty());
    }

    SECTION("Confirmed to this radio, acknowledged at once")
    {
        dataIn(mode, s, textFrom("Hi", true, false, 3));
        REQUIRE(rx.desc.status == PKT_STATUS_DONE);
        REQUIRE(rx.packet.confirmed == 1);

        long long end = clockMs;
        mode.update(&s, false);
        REQUIRE(sentData.size() == 1);
        REQUIRE(clockMs - end <= 10);
        REQUIRE(s.opStatus == TX);
        REQUIRE(sentData[0].size() == 1);

        struct dmrDataHeader h = sentResponse();
        REQUIRE(h.respClass == DMR_RESPONSE_ACK);
        REQUIRE(h.respStatus == 3);
        REQUIRE(h.dstId == PEER_ID);
        REQUIRE(h.srcId == OWN_ID);

        // Back to reception once it is out
        run(mode, s);
        REQUIRE(s.opStatus == RX);
    }

    SECTION("A text with no receiver is not acknowledged")
    {
        mode.disable();
        calls.clear();
        mode.enable();
        run(mode, s);
        REQUIRE(rx.desc.status == PKT_STATUS_ERROR);

        dataIn(mode, s, textFrom("Hi", true, false));
        runFor(mode, s, 500);
        REQUIRE(sentData.empty());
        REQUIRE(loggedLines("data: text not taken, no receiver") == 1);

        char text[DMR_TEXT_MAX_OCTETS];
        struct dmrDataItem item;
        REQUIRE(OpMode_DMR::lastText(&item, text, sizeof(text)) == 1);
        REQUIRE(std::string(text) == "Hi");
        REQUIRE(item.srcId == PEER_ID);
    }

    SECTION("A repeat is acknowledged again, not handed up again")
    {
        auto bursts = textFrom("Once", true, false, 4);
        dataIn(mode, s, bursts);
        run(mode, s);
        REQUIRE(sentData.size() == 1);

        REQUIRE(mode.addPacketRx(&again.desc) == 0);
        runFor(mode, s, 300);
        dataIn(mode, s, bursts);
        run(mode, s);
        REQUIRE(sentData.size() == 2);
        REQUIRE(sentResponse(1).respClass == DMR_RESPONSE_ACK);
        REQUIRE(again.desc.status == PKT_STATUS_SUBMITTED);
    }

    SECTION("A confirmed block lost is asked for again")
    {
        auto bursts = textFrom("A text long enough for blocks", true, false);
        dataIn(mode, s, bursts, { 4 });
        run(mode, s, 1);
        REQUIRE(sentData.size() == 1);
        REQUIRE(sentData[0].size() == 2);
        REQUIRE(sentResponse().respClass == DMR_RESPONSE_SACK);
        REQUIRE(rx.desc.status == PKT_STATUS_SUBMITTED);
    }

    SECTION("The last block lost is noticed when the bursts stop")
    {
        auto bursts = textFrom("A text long enough for blocks", true, false);
        bursts.pop_back();
        dataIn(mode, s, bursts);
        runFor(mode, s, DMR_DATA_RX_TIMEOUT + 20);
        REQUIRE(sentData.size() == 1);
        REQUIRE(sentResponse().respClass == DMR_RESPONSE_SACK);
    }
}

TEST_CASE("DMR opmode never answers data where it may not",
          "[dmr][opmode][data]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);
    TextDesc rx, again;
    ModeStop stop{ mode };
    REQUIRE(mode.addPacketRx(&rx.desc) == 0);

    SECTION("Transmit disabled")
    {
        s.txDisable = 1;
        dataIn(mode, s, textFrom("Hi", true, false));
        runFor(mode, s, 500);
        REQUIRE(sentData.empty());
        REQUIRE(loggedLines("data: response not sent, transmit disabled") == 1);
    }

    SECTION("Over a call")
    {
        callIn();
        dataIn(mode, s, textFrom("Hi", true, false));
        runFor(mode, s, 100);
        REQUIRE(sentData.empty());
        REQUIRE(loggedLines("data: response not sent, a call is received")
                == 1);
    }

    SECTION("Through a repeater not heard")
    {
        readiness = DMR_TX_WAKEUP;
        dataIn(mode, s, textFrom("Hi", true, false));
        runFor(mode, s, 100);
        REQUIRE(sentData.empty());
        REQUIRE(sentAny("wakeup") == false);
    }

    SECTION("To another station")
    {
        auto m = textFrom("Hi", true, false);
        struct dmrTextSend t = {};
        t.text = "Hi";
        t.srcId = PEER_ID;
        t.dstId = OWN_ID + 1;
        t.format = DMR_TEXT_ETSI;
        t.rate = DMR_RATE_3_4;
        t.confirmed = 1;
        std::vector<struct dmrDataBurst> b(DMR_DATA_TX_MAX_BURSTS);
        int n = dmrData_buildText(&t, 0, dataScratch, b.data(), b.size());
        b.resize(n);
        dataIn(mode, s, b);
        runFor(mode, s, 500);
        REQUIRE(rx.desc.status == PKT_STATUS_DONE); // Promiscuous
        REQUIRE(sentData.empty());
    }
}

TEST_CASE("DMR opmode takes a position report", "[dmr][opmode][data]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);

    struct dmrLocation loc;
    memset(&loc, 0, sizeof(loc));
    loc.latitude = 35149502;
    loc.longitude = -90048999;
    loc.speed = DMR_LOCATION_UNKNOWN;
    loc.heading = DMR_LOCATION_UNKNOWN;
    loc.hasPosition = 1;
    uint8_t lrrp[64];
    int n = dmrLrrp_buildResponse(&loc, lrrp, sizeof(lrrp));

    struct dmrUdpDatagram dg;
    memset(&dg, 0, sizeof(dg));
    dg.payload = lrrp;
    dg.length = n;
    dg.srcIp = dmrIp_address(PEER_ID, false);
    dg.dstIp = dmrIp_address(OWN_ID, false);
    dg.srcPort = DMR_PORT_LRRP;
    dg.dstPort = DMR_PORT_LRRP;
    uint8_t ip[128];
    int length = dmrUdp_build(&dg, ip, sizeof(ip));

    struct dmrDataHeader h;
    memset(&h, 0, sizeof(h));
    h.format = DMR_DPF_UNCONFIRMED;
    h.sap = DMR_SAP_IP;
    h.srcId = PEER_ID;
    h.dstId = OWN_ID;
    h.fullMessage = 1;
    uint8_t blocks[256];
    int count = dmrData_buildBlocks(&h, DMR_RATE_1_2, ip, length, blocks,
                                    sizeof(blocks));
    std::vector<struct dmrDataBurst> bursts(1 + count);
    memset(bursts.data(), 0, bursts.size() * sizeof(bursts[0]));
    bursts[0].dataType = DMR_DATA_HEADER;
    dmrDataHeader_build(&h, bursts[0].octets);
    for (int i = 0; i < count; i++) {
        bursts[1 + i].dataType = DMR_DATA_RATE_HALF;
        memcpy(bursts[1 + i].octets, &blocks[i * DMR_BLOCK_1_2_LENGTH],
               DMR_BLOCK_1_2_LENGTH);
    }

    dataIn(mode, s, bursts);
    run(mode, s, 1);
    REQUIRE(s.dmrDataPosValid == 1);
    REQUIRE(s.dmrDataLatitude == 35149502);
    REQUIRE(s.dmrDataLongitude == -90048999);
    REQUIRE(s.dmrDataSrcId == PEER_ID);

    // Put back over a new configuration
    s.dmrDataPosValid = 0;
    mode.update(&s, true);
    REQUIRE(s.dmrDataPosValid == 1);
}

TEST_CASE("DMR opmode takes an MNIS registration without answering it",
          "[dmr][opmode][data]")
{
    /* The ARS packet of DMR_mnis.cpp, confirmed, sent to this radio. */
    static const uint8_t ARS_MF[DMR_DATA_MF_LENGTH] = {
        0x02, 0x01, 0x33, 0x12, 0x34, 0x00, 0x09, 0xF0,
    };
    static const uint8_t ARS_BLOCK[DMR_BLOCK_3_4_LENGTH] = {
        0x00, 0x95, 0x20, 0x04, 0x31, 0x30, 0x30, 0x31, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x17, 0x48, 0x76, 0xFF,
    };

    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);
    TextDesc rx, again;
    ModeStop stop{ mode };
    REQUIRE(mode.addPacketRx(&rx.desc) == 0);

    struct dmrDataHeader h;
    memset(&h, 0, sizeof(h));
    h.format = DMR_DPF_CONFIRMED;
    h.sap = DMR_SAP_PROPRIETARY;
    h.srcId = PEER_ID;
    h.dstId = OWN_ID;
    h.blocks = 2;
    h.padOctets = 4;
    h.fullMessage = 1;
    h.response = 1;
    struct dmrDataHeader ph;
    memset(&ph, 0, sizeof(ph));
    ph.format = DMR_DPF_PROPRIETARY;
    ph.sap = DMR_MNIS_SAP;
    ph.mfid = DMR_MNIS_MFID;
    memcpy(ph.mfData, ARS_MF, sizeof(ARS_MF));

    std::vector<struct dmrDataBurst> bursts(3);
    memset(bursts.data(), 0, bursts.size() * sizeof(bursts[0]));
    bursts[0].dataType = DMR_DATA_HEADER;
    dmrDataHeader_build(&h, bursts[0].octets);
    bursts[1].dataType = DMR_DATA_HEADER;
    dmrDataHeader_build(&ph, bursts[1].octets);
    bursts[2].dataType = DMR_DATA_RATE_3_4;
    memcpy(bursts[2].octets, ARS_BLOCK, sizeof(ARS_BLOCK));

    dataIn(mode, s, bursts);
    runFor(mode, s, 500);
    // The read fails with -ENOTSUP, whose value the host's C library sets
    const std::string line = "data: packet from 2357322 to 3101003, "
                             "confirmed, read "
                           + std::to_string(-ENOTSUP);
    REQUIRE(loggedLines(line.c_str()) == 1);
    REQUIRE(rx.desc.status == PKT_STATUS_SUBMITTED);
    REQUIRE(sentData.empty());
}

/* What the mode sends for a text, as its bursts. */
static std::vector<struct dmrDataBurst>
textTo(TextDesc &tx, const char *text, uint32_t dst, bool group, bool confirmed)
{
    strcpy(tx.packet.text, text);
    tx.packet.dstId = dst;
    tx.packet.group = group;
    tx.packet.confirmed = confirmed;
    tx.packet.format = DMR_TEXT_ETSI;
    tx.packet.rate = confirmed ? DMR_RATE_3_4 : DMR_RATE_1_2;
    tx.desc.status = PKT_STATUS_SUBMITTED;
    return {};
}

/* The response of a station to this radio's packet, as it comes in. */
static void responseIn(uint8_t respClass, uint8_t seq, uint32_t from = PEER_ID)
{
    struct dmrDataHeader h;
    memset(&h, 0, sizeof(h));
    h.format = DMR_DPF_RESPONSE;
    h.sap = DMR_SAP_IP;
    h.srcId = from;
    h.dstId = OWN_ID;
    h.respClass = respClass;
    h.respType = (respClass == DMR_RESPONSE_ACK) ? DMR_ACK_TYPE : 0;
    h.respStatus = seq;

    struct dmrDataBurst b;
    memset(&b, 0, sizeof(b));
    b.dataType = DMR_DATA_HEADER;
    dmrDataHeader_build(&h, b.octets);
    struct dmrBurst in = dataBurst(b);
    rxOps->burst(&in);
}

/* Step until the mode puts data on the air or a time limit passes. */
static bool untilSent(OpMode_DMR &mode, rtxStatus_t &s, size_t count,
                      long long limit)
{
    long long end = clockMs + limit;
    while ((sentData.size() < count) && (clockMs < end))
        runFor(mode, s, 10);
    return sentData.size() >= count;
}

TEST_CASE("DMR opmode sends a text", "[dmr][opmode][data]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);
    TextDesc tx;
    ModeStop stop{ mode };

    SECTION("Unconfirmed to a group, after a polite wait")
    {
        textTo(tx, "Hello all", 9, true, false);
        REQUIRE(mode.addPacketTx(&tx.desc) == 0);
        REQUIRE(mode.addPacketTx(&tx.desc) == -EBUSY);
        REQUIRE(untilSent(mode, s, 1, 1000));

        auto &b = sentData[0];
        REQUIRE(b.size() > DMR_DATA_PREAMBLES + 1);
        REQUIRE(b[0].dataType == DMR_DATA_CSBK);
        REQUIRE(b[DMR_DATA_PREAMBLES].dataType == DMR_DATA_HEADER);
        REQUIRE(b[DMR_DATA_PREAMBLES + 1].dataType == DMR_DATA_RATE_HALF);
        REQUIRE(sentAny("enableTx"));

        // Read back as a receiver would
        struct dmrDataPacket packet;
        static uint8_t work[DMR_DATA_MAX_OCTETS + DMR_MNIS_LEAD_LENGTH];
        struct dmrDataRx rx;
        struct dmrRxFilter f = { true, 1, 9 };
        dmrDataRx_init(&rx, &packet, work, sizeof(work));
        enum dmrDataRxEnd end = DMR_DATA_RX_NONE;
        for (size_t i = 0; i < b.size(); i++) {
            struct dmrBurst in = dataBurst(b[i]);
            enum dmrDataRxEnd e = dmrDataRx_take(&rx, &in, &f, i * 60);
            if (e != DMR_DATA_RX_NONE)
                end = e;
        }
        REQUIRE(end == DMR_DATA_RX_PACKET);
        struct dmrDataItem item;
        char text[64];
        REQUIRE(dmrDataRx_read(&rx, &item, text, sizeof(text)) == 0);
        REQUIRE(std::string(text) == "Hello all");
        REQUIRE(item.srcId == OWN_ID);

        run(mode, s);
        REQUIRE(tx.desc.status == PKT_STATUS_DONE);
        REQUIRE(s.opStatus == RX);
    }

    SECTION("Confirmed, acknowledged")
    {
        textTo(tx, "Hi", PEER_ID, false, true);
        REQUIRE(mode.addPacketTx(&tx.desc) == 0);
        REQUIRE(untilSent(mode, s, 1, 1000));
        REQUIRE(sentData[0][DMR_DATA_PREAMBLES + 1].dataType
                == DMR_DATA_RATE_3_4);
        run(mode, s);
        REQUIRE(tx.desc.status == PKT_STATUS_SUBMITTED);

        responseIn(DMR_RESPONSE_ACK, 0);
        run(mode, s);
        REQUIRE(tx.desc.status == PKT_STATUS_DONE);
        REQUIRE(sentData.size() == 1);
    }

    SECTION("Confirmed, unanswered: tried again, then given up")
    {
        textTo(tx, "Hi", PEER_ID, false, true);
        REQUIRE(mode.addPacketTx(&tx.desc) == 0);
        runFor(mode, s, DMR_DATA_TX_TRIES * (DMR_DATA_RESPONSE_WAIT + 1000));
        REQUIRE(sentData.size() == DMR_DATA_TX_TRIES);
        REQUIRE(tx.desc.status == PKT_STATUS_ERROR);
        REQUIRE(tx.desc.res == -ETIMEDOUT);
    }

    SECTION("A selective acknowledgement brings the packet again")
    {
        textTo(tx, "Hi", PEER_ID, false, true);
        REQUIRE(mode.addPacketTx(&tx.desc) == 0);
        REQUIRE(untilSent(mode, s, 1, 1000));
        run(mode, s);
        responseIn(DMR_RESPONSE_SACK, 0);
        REQUIRE(untilSent(mode, s, 2, 1000));
        REQUIRE(sentData[1].size() == sentData[0].size());
        REQUIRE(memcmp(sentData[1].data(), sentData[0].data(),
                       sentData[0].size() * sizeof(sentData[0][0]))
                == 0);
        run(mode, s);
        responseIn(DMR_RESPONSE_ACK, 0);
        run(mode, s);
        REQUIRE(tx.desc.status == PKT_STATUS_DONE);
    }

    SECTION("Not with transmit disabled")
    {
        s.txDisable = 1;
        textTo(tx, "Hi", 9, true, false);
        REQUIRE(mode.addPacketTx(&tx.desc) == 0);
        run(mode, s);
        REQUIRE(tx.desc.status == PKT_STATUS_ERROR);
        REQUIRE(tx.desc.res == -EPERM);
        REQUIRE(sentData.empty());
    }

    SECTION("Not longer than the transmit timeout")
    {
        s.txTimeout = 1;
        textTo(tx, "Hi", 9, true, false);
        REQUIRE(mode.addPacketTx(&tx.desc) == 0);
        run(mode, s);
        REQUIRE(tx.desc.status == PKT_STATUS_ERROR);
        REQUIRE(tx.desc.res == -EMSGSIZE);
    }

    SECTION("Not over a call")
    {
        callIn();
        textTo(tx, "Hi", 9, true, false);
        REQUIRE(mode.addPacketTx(&tx.desc) == 0);
        REQUIRE_FALSE(untilSent(mode, s, 1, 1000));
        callOver();
        REQUIRE(untilSent(mode, s, 1, 1000));
    }

    SECTION("Through a repeater woken up first")
    {
        readiness = DMR_TX_WAKEUP;
        textTo(tx, "Hi", 9, true, false);
        REQUIRE(mode.addPacketTx(&tx.desc) == 0);
        runFor(mode, s, 1000);
        REQUIRE(sentAny("wakeup"));
        REQUIRE(sentData.empty());

        readiness = DMR_TX_READY;
        REQUIRE(untilSent(mode, s, 1, 1000));
        run(mode, s);
        REQUIRE(tx.desc.status == PKT_STATUS_DONE);
    }

    SECTION("A repeater that does not wake up")
    {
        readiness = DMR_TX_WAKEUP;
        textTo(tx, "Hi", 9, true, false);
        REQUIRE(mode.addPacketTx(&tx.desc) == 0);
        runFor(mode, s, 5000);
        REQUIRE(tx.desc.status == PKT_STATUS_ERROR);
        REQUIRE(tx.desc.res == -EHOSTUNREACH);
        REQUIRE(s.opStatus == RX);

        // The next text goes once the repeater is heard
        readiness = DMR_TX_READY;
        TextDesc next;
        textTo(next, "Again", 9, true, false);
        REQUIRE(mode.addPacketTx(&next.desc) == 0);
        REQUIRE(untilSent(mode, s, 1, 1000));
        run(mode, s);
        REQUIRE(next.desc.status == PKT_STATUS_DONE);
    }

    SECTION("Cancelled when the mode stops")
    {
        textTo(tx, "Hi", 9, true, false);
        REQUIRE(mode.addPacketTx(&tx.desc) == 0);
        mode.disable();
        REQUIRE(tx.desc.status == PKT_STATUS_ERROR);
        REQUIRE(tx.desc.res == -ECANCELED);
    }
}

TEST_CASE("DMR opmode acknowledges a TMS text that asks for it",
          "[dmr][opmode][data]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = receiving(mode);
    TextDesc rx, again;
    ModeStop stop{ mode };
    REQUIRE(mode.addPacketRx(&rx.desc) == 0);

    /* A TMS text with the acknowledgement asked for, header 0xE0. */
    uint8_t tms[64];
    int n = dmrText_buildTms("Hi", 7, tms, sizeof(tms));
    tms[2] = 0xE0;
    struct dmrUdpDatagram dg;
    memset(&dg, 0, sizeof(dg));
    dg.payload = tms;
    dg.length = n;
    dg.srcIp = dmrIp_address(PEER_ID, false);
    dg.dstIp = dmrIp_address(OWN_ID, false);
    dg.srcPort = DMR_PORT_TMS;
    dg.dstPort = DMR_PORT_TMS;
    uint8_t ip[128];
    int length = dmrUdp_build(&dg, ip, sizeof(ip));

    struct dmrDataHeader h;
    memset(&h, 0, sizeof(h));
    h.format = DMR_DPF_CONFIRMED;
    h.sap = DMR_SAP_IP;
    h.srcId = PEER_ID;
    h.dstId = OWN_ID;
    h.fullMessage = 1;
    h.response = 1;
    uint8_t blocks[256];
    int count = dmrData_buildBlocks(&h, DMR_RATE_3_4, ip, length, blocks,
                                    sizeof(blocks));
    std::vector<struct dmrDataBurst> bursts(1 + count);
    memset(bursts.data(), 0, bursts.size() * sizeof(bursts[0]));
    bursts[0].dataType = DMR_DATA_HEADER;
    dmrDataHeader_build(&h, bursts[0].octets);
    for (int i = 0; i < count; i++) {
        bursts[1 + i].dataType = DMR_DATA_RATE_3_4;
        memcpy(bursts[1 + i].octets, &blocks[i * DMR_BLOCK_3_4_LENGTH],
               DMR_BLOCK_3_4_LENGTH);
    }

    dataIn(mode, s, bursts);
    run(mode, s);
    REQUIRE(rx.desc.status == PKT_STATUS_DONE);
    REQUIRE(rx.packet.format == DMR_TEXT_TMS);
    REQUIRE(sentData.size() == 1); // The link acknowledgement

    // The TMS acknowledgement follows, confirmed
    REQUIRE(untilSent(mode, s, 2, 3000));
    auto &ack = sentData[1];
    REQUIRE(ack[0].dataType == DMR_DATA_CSBK);
    struct dmrDataHeader ah;
    REQUIRE(dmrDataHeader_parse(ack[DMR_DATA_PREAMBLES].octets, &ah) == 0);
    REQUIRE(ah.format == DMR_DPF_CONFIRMED);
    REQUIRE(ah.dstId == PEER_ID);
}

/* -------------------------------------------- one transmission at a time */

TEST_CASE("DMR opmode holds a service request behind a packet being sent",
          "[dmr][opmode][data][service]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = servicing(mode);
    TextDesc tx;
    ModeStop stop{ mode };

    SECTION("Asked for while the packet waits for its response")
    {
        textTo(tx, "Hi", PEER_ID, false, true);
        REQUIRE(mode.addPacketTx(&tx.desc) == 0);
        REQUIRE(untilSent(mode, s, 1, 1000));
        run(mode, s);
        REQUIRE(tx.desc.status == PKT_STATUS_SUBMITTED);

        REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_RADIO_CHECK, 1234567)
                == 0);
        runFor(mode, s, 500);
        REQUIRE_FALSE(sentAnswer());
        REQUIRE(s.dmrSvcTxResult == DMR_SERVICE_RUNNING);

        // Its try goes once the packet is answered
        responseIn(DMR_RESPONSE_ACK, 0);
        run(mode, s, 1);
        REQUIRE(tx.desc.status == PKT_STATUS_DONE);
        REQUIRE(sendsWithin(mode, s, 1000));
        REQUIRE(sentCsbk == OUR_CHECK);
        REQUIRE(sentData.size() == 1);
    }

    SECTION("Asked for together: the packet goes first")
    {
        textTo(tx, "Hello all", 9, true, false);
        REQUIRE(mode.addPacketTx(&tx.desc) == 0);
        REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_RADIO_CHECK, 1234567)
                == 0);
        REQUIRE(sendsWithin(mode, s, 1000));
        REQUIRE(sentCsbk == OUR_CHECK);
        REQUIRE(tx.desc.status == PKT_STATUS_DONE);

        auto data = std::find(calls.begin(), calls.end(), "data");
        auto csbk = std::find(calls.begin(), calls.end(), "csbk");
        REQUIRE(data < csbk);
        REQUIRE(sentData.size() == 1);
    }
}

TEST_CASE("DMR opmode sends the data response owed ahead of a service request",
          "[dmr][opmode][data][service]")
{
    resetFakes();
    OpMode_DMR mode;
    rtxStatus_t s = servicing(mode);
    TextDesc rx;
    ModeStop stop{ mode };
    REQUIRE(mode.addPacketRx(&rx.desc) == 0);

    // The request waits for the channel the packet coming in keeps busy
    REQUIRE(OpMode_DMR::requestService(DMR_SERVICE_RADIO_CHECK, 1234567) == 0);
    dataIn(mode, s, textFrom("Hi", true, false));
    REQUIRE_FALSE(sentAnswer());

    // The response goes at once, and alone
    run(mode, s, 1);
    REQUIRE(sentData.size() == 1);
    REQUIRE(sentResponse().respClass == DMR_RESPONSE_ACK);
    REQUIRE_FALSE(sentAnswer());
    REQUIRE(rx.desc.status == PKT_STATUS_DONE);

    // Then the request, once the response is out
    run(mode, s);
    REQUIRE(s.opStatus == RX);
    REQUIRE(sendsWithin(mode, s, 1000));
    REQUIRE(sentCsbk == OUR_CHECK);
    REQUIRE(sentData.size() == 1);
}

TEST_CASE("DMR opmode keys up 360 ms after a PTT during a repeater's call",
          "[dmr][opmode][repeater]")
{
    for (int repeater = 0; repeater < 2; repeater++) {
        resetFakes();
        OpMode_DMR mode;
        mode.enable();
        rtxStatus_t s = repeater ? channel(443700000, 448700000) :
                                   channel(443700000, 443700000);
        run(mode, s);
        readiness = DMR_TX_READY;

        REQUIRE(callIn() == DMR_RX_FOLLOW);
        run(mode, s);
        calls.clear();
        ptt = true;
        const long long pressed = clockMs;
        run(mode, s, 1);
        if (repeater == 0) {
            // Direct mode: the call is dropped and the radio keys up
            REQUIRE(s.opStatus != RX);
            continue;
        }

        // Through a repeater: the call goes quiet, the key-up waits
        REQUIRE(s.opStatus == RX);
        REQUIRE(std::find(calls.begin(), calls.end(), "playOff")
                != calls.end());
        while ((s.opStatus == RX) && (clockMs - pressed < 1000))
            run(mode, s, 1);
        REQUIRE(clockMs - pressed >= 360);
        REQUIRE(clockMs - pressed < 400);
    }
}

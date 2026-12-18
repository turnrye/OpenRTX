/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "rtx/OpMode_DSTAR.hpp"
#include "core/vocoder.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "interfaces/radio.h"
#include "rtx/rtx.h"
#include <cstring>

#ifdef PLATFORM_MOD17
#include "calibration/calibInfo_Mod17.h"

extern mod17Calib_t mod17CalData;
#endif

// The D-STAR demodulator acquires with the modem engine's Acquire::PATTERN
#if defined(CONFIG_DSTAR) && !defined(CONFIG_MODEM_PATTERN)
#error "A target with D-STAR must define CONFIG_MODEM_PATTERN"
#endif

using namespace DStar;

#if defined(CONFIG_DSTAR_VOICE_TX) && !defined(CONFIG_DSTAR_VOICE)
#error CONFIG_DSTAR_VOICE_TX needs CONFIG_DSTAR_VOICE
#endif

// A target's modem tuning comes from its hwconfig.h. Without one the level
// is the modulator's default and the polarity M17's.
#ifndef CONFIG_DSTAR_TX_LEVEL
#define CONFIG_DSTAR_TX_LEVEL 10920
#endif

#ifndef CONFIG_DSTAR_TX_INVERT
#define CONFIG_DSTAR_TX_INVERT false
#endif

#ifndef CONFIG_DSTAR_RX_INVERT
#define CONFIG_DSTAR_RX_INVERT false
#endif

static OpMode_DSTAR::Tuning modemTuning = {
    CONFIG_DSTAR_TX_LEVEL,
    CONFIG_DSTAR_TX_INVERT,
    CONFIG_DSTAR_RX_INVERT,
};

static OpMode_DSTAR::Stats rxStats;

#ifdef CONFIG_DSTAR_VOICE
static OpMode_DSTAR::VoiceStats voiceStats;
#endif

#ifdef CONFIG_DSTAR_VOICE_TX
static OpMode_DSTAR::TxVoiceStats txVoiceStats;
#endif

// Departure repeater of a transmission that goes through none
static constexpr char DIRECT[] = "DIRECT";

OpMode_DSTAR::OpMode_DSTAR() :
    rxAudioPath(-1), txAudioPath(-1), voice(false), startRx(false),
    startTx(false), locked(false), invertTxPhase(false), invertRxPhase(false)
{
}

OpMode_DSTAR::~OpMode_DSTAR()
{
    disable();
}

const OpMode_DSTAR::Tuning &OpMode_DSTAR::tuning()
{
    return modemTuning;
}

void OpMode_DSTAR::setTuning(const Tuning &tuning)
{
    modemTuning = tuning;
}

void OpMode_DSTAR::getStats(Stats &stats)
{
    stats = rxStats;
}

struct rxPath OpMode_DSTAR::rxPath()
{
    // GMSK at 4800 bit/s with a modulation index of 0.5: +/-1.2 kHz,
    // received through the same +/-6 kHz IF as the other sampled modes.
    const struct Modem::modemProfile &profile = DStar::Demodulator::profile();
    struct rxPath path;

    path.ifBandwidth = static_cast<uint16_t>(profile.ifBandwidth);
    path.deviation = static_cast<uint16_t>(profile.deviation);

    return path;
}

void OpMode_DSTAR::enable()
{
#ifdef CONFIG_DSTAR_VOICE
    // Without its decoder the mode still receives, mute
    voice = (vocoder_init(vocoder_provider(VOCODER_AMBE_DSTAR)) == 0);
#endif
    symbols.attach(demodulator, modulator, DStar::Demodulator::profile());
    modulator.init();
    demodulator.init();
    decoder.reset();
    locked = false;
    startRx = true;
}

void OpMode_DSTAR::disable()
{
    startRx = false;
    startTx = false;
    locked = false;
    radio_disableRtx();
    modulator.terminate();
    demodulator.terminate();
    symbols.detach(modulator);

#ifdef CONFIG_DSTAR_VOICE
    stopVoice();
    stopTxVoice();
    if (voice)
        vocoder_terminate();
#endif
    voice = false;
}

void OpMode_DSTAR::update(rtxStatus_t *const status, const bool newCfg)
{
    (void)newCfg;

    updatePolarity();

    switch (status->opStatus) {
        case OFF:
            offState(status);
            break;

        case RX:
            rxState(status);
            break;

        case TX:
            txState(status);
            break;

        default:
            break;
    }
}

void OpMode_DSTAR::offState(rtxStatus_t *const status)
{
    radio_disableRtx();

    if (startRx) {
        status->opStatus = RX;
        return;
    }

    if (rtx_pttActive() && (status->pttDisable == 0)) {
        startTx = true;
        status->opStatus = TX;
        return;
    }

    // Nothing to do: let the other threads run
    sleepFor(0, 30);
}

void OpMode_DSTAR::rxState(rtxStatus_t *const status)
{
    if (startRx) {
        demodulator.startBasebandSampling();
        radio_enableRx();
        startRx = false;
    }

    demodulator.update(invertRxPhase);

    // A new transmission: it opens its own speaker path, ending a held one
    if (demodulator.isLocked() && (locked == false)) {
        stopVoice();
        voiceGate.reset();
        decoder.reset();
        clearReception(status);
    }

    if (demodulator.headerReady())
        receiveHeader(status);

    if (demodulator.frameReady())
        receiveFrame(status);

    if (demodulator.endReceived()) {
        rxStats.ends += 1;
        if (decoder.decodeEnd() == SlowDataEvent::FAST_DATA)
            rxStats.fastData += 1;
    }

    if (demodulator.lockLost())
        rxStats.losses += 1;

    locked = demodulator.isLocked();

    if (rtx_pttActive() && (status->pttDisable == 0)) {
        demodulator.stopBasebandSampling();
        stopVoice();
        locked = false;
        status->opStatus = OFF;
    }

    // Lock lost: keep the speaker path until the queued voice played out,
    // the last frames of the transmission being in the queue still
    if (locked == false) {
        if (voiceQueued() == false)
            stopVoice();

        status->lsfOk = false;
        status->dstarRxFastData = 0;
    }
}

void OpMode_DSTAR::txState(rtxStatus_t *const status)
{
    if (startTx) {
        startTx = false;
        startTransmission(status);
    }

    // PTT released, the timeout expired or the transmit lockout came on
    if ((rtx_pttActive() == false) || (status->txDisable != 0)) {
        stopTxVoice();
        modulator.sendEnd();
        modulator.stop();
        startRx = true;
        status->opStatus = OFF;
        return;
    }

    // One frame a call: the voice encoded, or silence when none is ready,
    // with the slow data
    frame_t frame;
    encoder.encodeFrame(nextTxVoice(), frame);
    modulator.sendFrame(frame);
}

void OpMode_DSTAR::startTransmission(const rtxStatus_t *const status)
{
    Header header;
    header.setMy(status->source_address);
    header.setSuffix(status->dstarSuffix);
    header.setUr(status->dstarUr);
    header.setRpt1(status->dstarRpt1);
    header.setRpt2(status->dstarRpt2);

    const bool direct = (status->dstarRpt1[0] == '\0')
                     || (strcmp(status->dstarRpt1, DIRECT) == 0);
    header.setFlag(0, direct ? 0 : FLAG1_REPEATER);
    header.updateCrc();

    codedHeader_t coded;
    encoder.reset();
    encoder.setMessage(status->dstarMessage);
    encoder.encodeHeader(header, coded);

    startTxVoice();
    radio_enableTx();

    modulator.setLevel(modemTuning.txLevel);
    modulator.invertPhase(invertTxPhase);
    modulator.start();
    modulator.sendPreamble();
    modulator.sendHeader(coded);
}

void OpMode_DSTAR::receiveHeader(rtxStatus_t *const status)
{
    // A header starts a transmission, even one already followed: its voice
    // starts as on a new lock, nothing of the one before held
    stopVoice();
    voiceGate.reset();
    decoder.reset();
    clearReception(status);

    Header header;
    const int corrected = decoder.decodeHeader(demodulator.getHeader(), header);
    if (corrected < 0) {
        rxStats.badHeaders += 1;
        return;
    }

    rxStats.headers += 1;
    rxStats.bitErrors += corrected;
    rxStats.bits += HEADER_CODED_BITS;
    publishHeader(header, status);
}

void OpMode_DSTAR::receiveFrame(rtxStatus_t *const status)
{
    const SlowDataEvent event = decoder.decodeFrame(demodulator.getFrame());

    rxStats.frames += 1;
    if (decoder.syncFrame())
        rxStats.syncs += 1;

    switch (event) {
        case SlowDataEvent::TEXT:
            rxStats.texts += 1;
            strncpy(status->dstarRxText, decoder.slowData().message(),
                    sizeof(status->dstarRxText) - 1);
            status->dstarRxText[sizeof(status->dstarRxText) - 1] = '\0';
            break;

        case SlowDataEvent::HEADER:
            // The header resend names a transmission joined late
            if (status->lsfOk == false) {
                Header header;
                decoder.slowData().header(header);
                publishHeader(header, status);
            }
            break;

        case SlowDataEvent::FAST_DATA:
            rxStats.fastData += 1;
            break;

        default:
            break;
    }

    // Every frame goes to the voice gate, fast data and noise too: its hold
    // counts the frames on the air, never only those it is shown
    status->dstarRxFastData = decoder.fastData() ? 1 : 0;
    playVoice(demodulator.getFrame().data());
}

#ifdef CONFIG_DSTAR_VOICE
void OpMode_DSTAR::getVoiceStats(VoiceStats &stats)
{
    stats = voiceStats;
}

void OpMode_DSTAR::playVoice(const uint8_t *voiceField)
{
    if (voice == false)
        return;

    // Fast data frames are no voice received, and the gate stops them
    const VoiceFrame &voiceFrame = decoder.voice();
    if (decoder.fastData() == false) {
        voiceStats.frames += 1;

        switch (voiceFrame.kind()) {
            case VoiceFrame::Kind::SPEECH:
                voiceStats.speech += 1;
                break;

            case VoiceFrame::Kind::SILENCE:
                voiceStats.silence += 1;
                break;

            case VoiceFrame::Kind::TONE:
                voiceStats.tones += 1;
                break;

            case VoiceFrame::Kind::BAD:
                voiceStats.bad += 1;
                break;
        }
    }

    // Silence and tones are decoded, for the decoder to follow the stream,
    // and played muted. The decoder conceals a frame past correction
    // itself: it repeats the frame before, and mutes after three of them.
    // A frame the gate holds as noise goes to it as one past correction.
    std::array<uint8_t, VOICE_SIZE> lost;
    const uint8_t *field = voiceField;
    uint8_t gain = voiceFrame.muted() ? 0 : 100;

    const uint8_t corrected = voiceFrame.bitErrors();
    voiceStats.corrected[(corrected < 3) ? corrected : 3] += 1;
    switch (voiceGate.update(corrected)) {
        case VoiceGate::Action::PLAY:
            voiceStats.gated[0] += 1;
            break;

        case VoiceGate::Action::CONCEAL:
            voiceStats.gated[1] += 1;
            VoiceFrame::packLost(lost.data());
            field = lost.data();
            gain = 100;
            break;

        case VoiceGate::Action::STOP:
            voiceStats.gated[2] += 1;
            stopVoice();
            return;
    }

    uint8_t pathStatus = audioPath_getStatus(rxAudioPath);
    if (pathStatus == PATH_CLOSED) {
        rxAudioPath = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_RX);
        pathStatus = audioPath_getStatus(rxAudioPath);
    }

    if (pathStatus != PATH_OPEN)
        return;

    if (vocoder_running() == false)
        vocoder_startDecode(rxAudioPath);

    if (vocoder_pushFrame(field, false, gain) < 0)
        voiceStats.refused += 1;
}

bool OpMode_DSTAR::voiceQueued()
{
    return vocoder_queueEmpty(rxAudioPath) == false;
}

void OpMode_DSTAR::stopVoice()
{
    if (rxAudioPath < 0)
        return;

    vocoder_stop(rxAudioPath);
    audioPath_release(rxAudioPath);
    rxAudioPath = -1;
}
#endif

#ifdef CONFIG_DSTAR_VOICE_TX
void OpMode_DSTAR::getTxVoiceStats(TxVoiceStats &stats)
{
    stats = txVoiceStats;
}

void OpMode_DSTAR::startTxVoice()
{
    if (voice == false)
        return;

    txAudioPath = audioPath_request(SOURCE_MIC, SINK_MCU, PRIO_TX);
    if (audioPath_getStatus(txAudioPath) != PATH_OPEN) {
        stopTxVoice();
        return;
    }

    if (vocoder_startEncode(txAudioPath) < 0)
        stopTxVoice();
}

const uint8_t *OpMode_DSTAR::nextTxVoice()
{
    txVoiceStats.frames += 1;

    if ((txAudioPath >= 0) && (vocoder_popFrame(txVoice.data(), false) == 0)) {
        txVoiceStats.speech += 1;
        return txVoice.data();
    }

    txVoiceStats.silence += 1;
    return SILENCE.data();
}

void OpMode_DSTAR::stopTxVoice()
{
    if (txAudioPath < 0)
        return;

    vocoder_stop(txAudioPath);
    audioPath_release(txAudioPath);
    txAudioPath = -1;
}
#else
void OpMode_DSTAR::startTxVoice()
{
}

const uint8_t *OpMode_DSTAR::nextTxVoice()
{
    return SILENCE.data();
}

void OpMode_DSTAR::stopTxVoice()
{
}
#endif

#ifndef CONFIG_DSTAR_VOICE
void OpMode_DSTAR::playVoice(const uint8_t *voiceField)
{
    (void)voiceField;
}

bool OpMode_DSTAR::voiceQueued()
{
    return false;
}

void OpMode_DSTAR::stopVoice()
{
}
#endif

void OpMode_DSTAR::publishHeader(const Header &header,
                                 rtxStatus_t *const status)
{
    header.my(status->dstarRxMy);
    header.suffix(status->dstarRxSuffix);
    header.ur(status->dstarRxUr);
    header.rpt1(status->dstarRxRpt1);
    header.rpt2(status->dstarRxRpt2);
    for (size_t i = 0; i < sizeof(status->dstarRxFlags); i++)
        status->dstarRxFlags[i] = header.flag(i);

    // lsfOk is the digital modes' "a call is being decoded" flag
    status->lsfOk = true;
}

void OpMode_DSTAR::clearReception(rtxStatus_t *const status)
{
    status->lsfOk = false;
    status->dstarRxMy[0] = '\0';
    status->dstarRxSuffix[0] = '\0';
    status->dstarRxUr[0] = '\0';
    status->dstarRxRpt1[0] = '\0';
    status->dstarRxRpt2[0] = '\0';
    status->dstarRxText[0] = '\0';
    memset(status->dstarRxFlags, 0x00, sizeof(status->dstarRxFlags));
    status->dstarRxFastData = 0;
}

void OpMode_DSTAR::updatePolarity()
{
    // The polarity of each radio's baseband, as OpMode_M17::update() sets it
    bool txInvert = false;
    bool rxInvert = false;

#if defined(PLATFORM_MD3x0) || defined(PLATFORM_MDUV3x0)
    txInvert = true;
    rxInvert = (platform_getHwInfo()->vhf_band == 1);
#elif defined(PLATFORM_MOD17)
    txInvert = (mod17CalData.bb_tx_invert == 1);
    rxInvert = (mod17CalData.bb_rx_invert == 1);
#elif defined(PLATFORM_CS7000) || defined(PLATFORM_CS7000P) \
    || defined(PLATFORM_C62)
    txInvert = true;
#elif defined(PLATFORM_DM1701)
    txInvert = true;
    rxInvert = true;
#endif

    invertTxPhase = (txInvert != modemTuning.txInvert);
    invertRxPhase = (rxInvert != modemTuning.rxInvert);
}

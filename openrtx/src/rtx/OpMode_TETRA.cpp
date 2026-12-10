/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <tetra/tetra_sds.h>
#include <tetra/tetra_speech.h>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include "calibration/calibInfo_DQPSK.h"
#include "core/messages.h"
#include "core/tones.h"
#include "interfaces/platform.h"
#include "interfaces/radio.h"
#include "protocols/TETRA/Receiver.hpp"
#include "protocols/TETRA/Speech.hpp"
#include "protocols/TETRA/tetra.h"
#include "protocols/modem/BasebandInput.hpp"
#include "rtx/OpMode_TETRA.hpp"

/**
 * The receive chain, allocated while the mode is enabled.
 */
struct OpMode_TETRA::Context {
    TETRA::Receiver receiver;           ///< Baseband to events.
    TETRA::Speech speech;               ///< Speech frames to the speaker.
    Modem::BasebandInput input;         ///< Baseband from the radio.
    struct tetra_speech_ws speechWs;    ///< Speech channel decoder.
    struct tetraPacket message;         ///< Message waiting to be read.
    uint32_t posSrcId;                  ///< Unit that sent a position.
    int32_t latitude;                   ///< Its latitude, microdegrees.
    int32_t longitude;                  ///< Its longitude, microdegrees.
    std::unique_ptr<int16_t[]> capture; ///< Baseband recording.
    size_t captureWanted;               ///< Its length.
    size_t captureLen;                  ///< Samples recorded so far.
    bool built;                         ///< The receiver was initialised.
};

static_assert(sizeof(struct tetraPacket) <= MSG_PKT_MAX_SIZE,
              "TETRA messages must fit in an inbox packet buffer");
static_assert(sizeof(tetraPacket::src) <= MSG_ADDR_MAX_LEN,
              "TETRA addresses must fit in a message address");

constexpr size_t OpMode_TETRA::CAPTURE_MAX;
constexpr size_t OpMode_TETRA::BLOCK_SAMPLES;
constexpr uint8_t OpMode_TETRA::TRAFFIC_HOLD;

OpMode_TETRA *OpMode_TETRA::active = nullptr;

static constexpr uint32_t MNI_MCC_SHIFT = 14;
static constexpr int32_t E7_PER_MICRODEGREE = 10;

/*
 * The talk reject tone: a steady 605 Hz, for as long as the PTT stays down
 * after a refused key-up, a minute at most.
 */
static const struct rtttl_note TALK_REJECT_TONE[] = { { 605, 60000 } };

static void setPacketError(struct pktDesc *packet, const int error)
{
    if (packet == nullptr)
        return;

    packet->res = error;
    packet->status = PKT_STATUS_ERROR;
}

OpMode_TETRA::OpMode_TETRA() :
    rxPacket(nullptr), current(nullptr), setup(), call(), stats(), homeRx(0),
    homeTx(0), trafficRx(0), trafficTx(0), rxAudioPath(-1), trafficAge(0),
    posSeq(0), startRx(false), following(false), receiving(false),
    txRefused(false), rejectTone(false), haveMessage(false)
{
}

OpMode_TETRA::~OpMode_TETRA()
{
    disable();
}

void OpMode_TETRA::getStats(Stats &stats)
{
    stats = {};
    if ((active == nullptr) || (active->ctx == nullptr))
        return;

    const Context &ctx = *active->ctx;
    stats = active->stats;
    stats.blocks = ctx.receiver.blocks();
    stats.acquisitions = ctx.receiver.acquisitions();
    stats.residual = ctx.receiver.residual();
    stats.meanHz = ctx.receiver.meanHz();
    stats.played = ctx.speech.getStats().played;
    stats.concealed = ctx.speech.getStats().concealed;
}

int OpMode_TETRA::startCapture(const size_t samples)
{
    if ((samples == 0) || (samples > CAPTURE_MAX))
        return -EINVAL;

    if ((active == nullptr) || (active->ctx == nullptr))
        return -EPERM;

    Context &ctx = *active->ctx;
    ctx.capture.reset();
    ctx.capture = std::make_unique<int16_t[]>(samples);
    ctx.captureWanted = samples;
    ctx.captureLen = 0;

    return 0;
}

size_t OpMode_TETRA::readCapture(const size_t offset, int16_t *out,
                                 const size_t count)
{
    if ((active == nullptr) || (active->ctx == nullptr))
        return 0;

    const Context &ctx = *active->ctx;
    if (offset >= ctx.captureLen)
        return 0;

    const size_t len = std::min(count, ctx.captureLen - offset);
    memcpy(out, &ctx.capture[offset], len * sizeof(int16_t));

    return len;
}

size_t OpMode_TETRA::captured(size_t &wanted)
{
    wanted = 0;
    if ((active == nullptr) || (active->ctx == nullptr))
        return 0;

    wanted = active->ctx->captureWanted;
    return active->ctx->captureLen;
}

void OpMode_TETRA::enable()
{
    ctx = std::make_unique<Context>();
    ctx->input.init(BLOCK_SAMPLES);

    setup = {};
    call = {};
    stats = {};
    trafficAge = TRAFFIC_HOLD;
    posSeq = 0;
    startRx = true;
    following = false;
    receiving = false;
    txRefused = false;
    haveMessage = false;
    active = this;

    // Descriptors submitted while the mode was disabled are handed back
    cancelPackets();
}

void OpMode_TETRA::disable()
{
    if (ctx == nullptr)
        return;

    if (rejectTone) {
        tones_stop();
        rejectTone = false;
    }

    cancelPackets();
    stopAudio();
    ctx->input.terminate();
    ctx->receiver.terminate();
    ctx.reset();
    active = nullptr;
    startRx = false;
    following = false;
    receiving = false;

    platform_ledOff(GREEN);
    platform_ledOff(RED);
    radio_disableRtx();
}

void OpMode_TETRA::update(rtxStatus_t *const status, const bool newCfg)
{
    current = status;
    configure(status, newCfg);

    switch (status->opStatus) {
        case OFF:
            offState(status);
            break;

        case RX:
            rxState(status);
            break;

        default:
            // Nothing transmits here: back to reception
            status->opStatus = OFF;
            startRx = true;
            break;
    }

    report(status);

    if ((status->opStatus == RX) && receiving)
        platform_ledOn(GREEN);
    else
        platform_ledOff(GREEN);
    platform_ledOff(RED);
}

int OpMode_TETRA::addPacketRx(struct pktDesc *packet)
{
    if (packet->size < sizeof(struct tetraPacket))
        return -EINVAL;

    struct pktDesc *expected = nullptr;
    if (rxPacket.compare_exchange_strong(expected, packet) == false)
        return -EBUSY;

    return 0;
}

int OpMode_TETRA::addPacketTx(struct pktDesc *packet)
{
    (void)packet;

    return -ENOTSUP;
}

void OpMode_TETRA::offState(rtxStatus_t *const status)
{
    radio_disableRtx();

    if (startRx) {
        status->opStatus = RX;
        return;
    }

    // Sleep for 30ms if there is nothing else to do in order to prevent the
    // rtx thread looping endlessly and locking up all the other tasks
    sleepFor(0, 30);
}

void OpMode_TETRA::rxState(rtxStatus_t *const status)
{
    if (startRx) {
        ctx->input.start(TETRA::Receiver::SAMPLE_RATE);
        radio_enableRx();
        ctx->receiver.restart();
        call = {};
        following = false;
        trafficAge = TRAFFIC_HOLD;
        startRx = false;
    }

    dataBlock_t block = ctx->input.read();
    if ((block.data == nullptr) || (block.len == 0)) {
        sleepFor(0, 30);
        return;
    }

    if (trafficAge < TRAFFIC_HOLD)
        trafficAge += 1;

    if (ctx->captureLen < ctx->captureWanted) {
        const size_t len = std::min(block.len,
                                    ctx->captureWanted - ctx->captureLen);
        memcpy(&ctx->capture[ctx->captureLen], block.data,
               len * sizeof(int16_t));
        ctx->captureLen += len;
    }

    ctx->receiver.process(block.data, block.len);

    int32_t offset;
    if (ctx->receiver.carrierOffset(offset))
        stats.offsetHz = offset;

    // The synchronisation lost takes the call with it
    if (call.valid && (ctx->receiver.locked() == false))
        endCall();

    receiving = call.valid && (trafficAge < TRAFFIC_HOLD);

    // The audio of a call that ended plays out before its path closes
    if ((receiving == false) && (rxAudioPath >= 0) && ctx->speech.queueEmpty())
        stopAudio();

    deliverMessage();

    if (pttAsksTx(status))
        refuseTx();
}

void OpMode_TETRA::configure(rtxStatus_t *const status, const bool newCfg)
{
    if ((newCfg == false) && ctx->built)
        return;

    // A new configuration carries the frequencies of the channel
    homeRx = status->rxFrequency;
    homeTx = status->txFrequency;

    Setup wanted = {};
    wanted.frequency = homeRx;
    wanted.issi = status->tetraIssi;
    wanted.dstId = status->tetraDstId;
    wanted.mni = (static_cast<uint32_t>(status->tetraMcc) << MNI_MCC_SHIFT)
               | status->tetraMnc;
    wanted.direct = status->tetraDirect;
    wanted.rxAll = status->tetraRxAll;
    wanted.privateCall = status->tetraPrivateCall;

    if (ctx->built && (wanted == setup)) {
        // Nothing of ours changed: stay on the traffic channel
        if (following)
            tune(status);
        return;
    }

    setup = wanted;

    struct tetra_rx_config config = {};
    config.cb = eventHook;
    config.user = this;
    config.issi = setup.issi;
    config.mni = setup.mni;
    config.groups = &setup.dstId;
    config.ngroups = setup.privateCall ? 0 : 1;
    config.promiscuous = setup.rxAll;
    config.retune = retuneHook;

    stopAudio();
    ctx->receiver.terminate();
    ctx->receiver.init(setup.direct ? TETRA::Mode::DMO : TETRA::Mode::TMO,
                       config, dqpskRxCalibration);
    ctx->built = true;
    call = {};
    following = false;
    stats.offsetHz = 0;
}

void OpMode_TETRA::report(rtxStatus_t *const status)
{
    const struct tetra_cell *cell = ctx->receiver.cell();
    const bool sync = (status->opStatus == RX) && ctx->receiver.locked();

    status->tetraRxSync = sync;
    status->tetraRxCell = sync && (cell != nullptr);
    if (status->tetraRxCell) {
        status->tetraRxMcc = cell->mcc;
        status->tetraRxMnc = cell->mnc;
        status->tetraRxColour = cell->colour_code;
        status->tetraRxArea = cell->have_sysinfo ? cell->location_area : 0;
    }

    status->tetraRxCall = sync && call.valid;
    status->tetraRxSrcId = call.src;
    status->tetraRxDstId = call.dst;
    status->tetraRxGroup = call.group;
    status->tetraRxEncrypted = call.encrypted;
    status->tetraRxTraffic = following;
    status->tetraRxOffset = static_cast<int16_t>(stats.offsetHz);
    status->tetraRxPosSeq = posSeq;
    status->tetraRxPosSrcId = ctx->posSrcId;
    status->tetraRxLatitude = ctx->latitude;
    status->tetraRxLongitude = ctx->longitude;
}

void OpMode_TETRA::tune(rtxStatus_t *const status)
{
    status->rxFrequency = following ? trafficRx : homeRx;
    status->txFrequency = following ? trafficTx : homeTx;
    radio_updateConfiguration();
}

void OpMode_TETRA::onEvent(const struct tetra_event *ev)
{
    switch (ev->type) {
        case TETRA_EV_CALL:
            // What mobiles send to the base station is not a call to hear
            if (ev->uplink == false)
                onCall(ev->u.call);
            break;

        case TETRA_EV_TRAFFIC:
            if (ev->uplink == false)
                onTraffic(ev->u.traffic);
            break;

        case TETRA_EV_SDS:
            if (ev->uplink == false)
                onSds(ev->u.sds);
            break;

        default:
            break;
    }
}

void OpMode_TETRA::onCall(const struct tetra_call &event)
{
    switch (event.what) {
        case TETRA_CALL_RELEASE:
            endCall();
            return;

        case TETRA_CALL_TX_CEASED:
        case TETRA_CALL_TX_WAIT:
        case TETRA_CALL_TX_INTERRUPT:
            // The call goes on, nobody talks
            call.src = 0;
            return;

        case TETRA_CALL_SETUP:
        case TETRA_CALL_CONNECT:
        case TETRA_CALL_TX_GRANTED:
        case TETRA_CALL_LATE_ENTRY:
        case TETRA_CALL_INFO:
        case TETRA_CALL_TX_CONTINUE:
        case TETRA_CALL_RESTORE:
            break;

        default:
            return;
    }

    // Without the option to play every call, only ours are of interest
    if ((setup.rxAll == false) && (event.addressed == false))
        return;

    call.valid = true;
    call.group = event.group;
    call.encrypted = event.encrypted;
    if (event.dst_ssi != 0)
        call.dst = event.dst_ssi;
    if (event.src_ssi != 0)
        call.src = event.src_ssi;
}

void OpMode_TETRA::onTraffic(const struct tetra_traffic &traffic)
{
    stats.trafficSlots += 1;
    if (call.valid == false)
        return;

    trafficAge = 0;
    if (traffic.talker_ssi != 0)
        call.src = traffic.talker_ssi;
    if (traffic.encrypted)
        call.encrypted = true;

    // Only clear speech can be played
    if (call.encrypted || (traffic.circuit_type != 0))
        return;

    if (rxAudioPath < 0)
        rxAudioPath = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_RX);
    if (ctx->speech.startDecode(rxAudioPath) == false)
        return;

    struct tetra_speech frames;
    tetra_speech_decode(&ctx->speechWs, &traffic, &frames);
    for (size_t i = 0; i < 2; i++) {
        if (frames.bfi[i])
            stats.badFrames += 1;
        ctx->speech.pushFrame(frames.bits[i], frames.bfi[i]);
    }
}

void OpMode_TETRA::onSds(const struct tetra_sds &sds)
{
    // Positions are kept for the stations list, whoever they were sent to
    struct tetra_lip lip;
    if ((tetra_sds_parse_lip(&sds, &lip) == 0) && lip.has_position) {
        ctx->posSrcId = sds.src_ssi;
        ctx->latitude = lip.lat_e7 / E7_PER_MICRODEGREE;
        ctx->longitude = lip.lon_e7 / E7_PER_MICRODEGREE;
        posSeq = static_cast<uint8_t>(posSeq + 1);
        if (posSeq == 0)
            posSeq = 1;
        return;
    }

    // The messages of other people are not ours to read
    if ((sds.addressed == false) || (sds.complete == false))
        return;

    struct tetraPacket &message = ctx->message;
    struct tetra_sds_text text;

    if (sds.type == TETRA_SDS_STATUS) {
        message.kind = TETRA_SDS_KIND_STATUS;
        message.status = sds.status;
        message.text[0] = '\0';
    } else if (tetra_sds_parse_text(&sds, &text) == 0) {
        message.kind = TETRA_SDS_KIND_TEXT;
        message.status = 0;
        if (tetra_sds_text_utf8(&text, message.text, sizeof(message.text)) < 0)
            return;
    } else {
        return;
    }

    snprintf(message.src, sizeof(message.src), "%lu",
             static_cast<unsigned long>(sds.src_ssi));
    snprintf(message.dst, sizeof(message.dst), "%lu",
             static_cast<unsigned long>(sds.dst_ssi));
    message.group = (sds.dst_ssi != setup.issi) ? 1 : 0;
    haveMessage = true;
    stats.messages += 1;
}

bool OpMode_TETRA::onRetune(const struct tetra_retune &retune)
{
    if (retune.reason == TETRA_RETUNE_CALL) {
        if ((setup.rxAll == false) && (retune.addressed == false))
            return false;

        following = true;
        trafficRx = retune.freq_hz;
        trafficTx = retune.ul_freq_hz;
    } else {
        following = false;
    }

    stats.retunes += 1;
    tune(current);

    return true;
}

void OpMode_TETRA::endCall()
{
    call = {};
    trafficAge = TRAFFIC_HOLD;
}

void OpMode_TETRA::stopAudio()
{
    if (rxAudioPath < 0)
        return;

    ctx->speech.stop();
    audioPath_release(rxAudioPath);
    rxAudioPath = -1;
}

void OpMode_TETRA::deliverMessage()
{
    if (haveMessage == false)
        return;

    struct pktDesc *packet = rxPacket.exchange(nullptr);
    if (packet == nullptr)
        return;

    const size_t len = TETRA_PKT_HEADER + strlen(ctx->message.text) + 1;
    memcpy(packet->buffer, &ctx->message, len);
    packet->res = static_cast<ssize_t>(len);
    packet->status = PKT_STATUS_DONE;
    haveMessage = false;
}

void OpMode_TETRA::cancelPackets()
{
    setPacketError(rxPacket.exchange(nullptr), -ECANCELED);
}

bool OpMode_TETRA::pttAsksTx(const rtxStatus_t *const status)
{
    if (rtx_pttActive() == false) {
        // The PTT the transmit timeout withdrew is still held down
        if (rtx_txTimedOut())
            return false;

        txRefused = false;
        if (rejectTone) {
            tones_stop();
            rejectTone = false;
        }

        return false;
    }

    return (status->txDisable == 0) && (txRefused == false);
}

void OpMode_TETRA::refuseTx()
{
    txRefused = true;
    rejectTone = tones_playNotes(TALK_REJECT_TONE, 1);
}

void OpMode_TETRA::eventHook(void *user, const struct tetra_event *ev)
{
    static_cast<OpMode_TETRA *>(user)->onEvent(ev);
}

bool OpMode_TETRA::retuneHook(void *user, const struct tetra_retune *retune)
{
    return static_cast<OpMode_TETRA *>(user)->onRetune(*retune);
}

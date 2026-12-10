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
#ifdef CONFIG_TETRA_TX
#include "protocols/TETRA/DirectTransmitter.hpp"
#include "protocols/modem/BasebandOutput.hpp"
#include "protocols/modem/DqpskModulator.hpp"
#endif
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
#ifdef CONFIG_TETRA_TX
    TETRA::DirectTransmitter slots;     ///< Calls and messages to slots.
    Modem::DqpskModulator modulator;    ///< Slots to baseband.
    Modem::BasebandOutput output;       ///< Baseband to the radio.
#endif
};

/*
 * The transmit baseband: a slot of 255 symbols is 680 samples at 48 kHz.
 * A burst starts 17 symbols into its slot and lasts 235.
 */
static constexpr uint32_t TX_SAMPLE_RATE = 48000;
static constexpr uint8_t TX_DECIMATION = 3;
static constexpr size_t SLOT_SYMBOLS = 255;
static constexpr size_t SLOT_SAMPLES = 680;
static constexpr size_t BURST_START = 17;
static constexpr size_t BURST_SYMBOLS = 235;
static constexpr size_t SPEECH_BITS = 137;

static_assert(sizeof(struct tetraPacket) <= MSG_PKT_MAX_SIZE,
              "TETRA messages must fit in an inbox packet buffer");
static_assert(sizeof(tetraPacket::src) <= MSG_ADDR_MAX_LEN,
              "TETRA addresses must fit in a message address");

constexpr size_t OpMode_TETRA::CAPTURE_MAX;
constexpr size_t OpMode_TETRA::BLOCK_SAMPLES;
constexpr uint8_t OpMode_TETRA::TRAFFIC_HOLD;

OpMode_TETRA *OpMode_TETRA::active = nullptr;

static constexpr uint32_t MNI_MCC_SHIFT = 14;
static constexpr uint8_t PRIORITY_EMERGENCY = 15;
static constexpr uint8_t PRIORITY_EMERGENCY_DIRECT = 3;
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
    rxPacket(nullptr), txPacket(nullptr), current(nullptr), setup(), call(),
    stats(), homeRx(0), homeTx(0), trafficRx(0), trafficTx(0), rxAudioPath(-1),
    txAudioPath(-1), trafficAge(0), posSeq(0), startRx(false), startCall(false),
    following(false), receiving(false), txRefused(false), rejectTone(false),
    haveMessage(false)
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
#ifdef CONFIG_TETRA_TX
    ctx->output.init(SLOT_SAMPLES);
#endif

    setup = {};
    call = {};
    stats = {};
    trafficAge = TRAFFIC_HOLD;
    posSeq = 0;
    startRx = true;
    startCall = false;
    txAudioPath = -1;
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
#ifdef CONFIG_TETRA_TX
    ctx->speech.stop();
    ctx->output.terminate();
    if (txAudioPath >= 0) {
        audioPath_release(txAudioPath);
        txAudioPath = -1;
    }
#endif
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

        case TX:
            txState(status);
            break;

        default:
            break;
    }

    report(status);

    if ((status->opStatus == RX) && receiving)
        platform_ledOn(GREEN);
    else
        platform_ledOff(GREEN);

    if (status->opStatus == TX)
        platform_ledOn(RED);
    else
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
#ifdef CONFIG_TETRA_TX
    if (packet->size <= TETRA_PKT_HEADER)
        return -EINVAL;

    struct pktDesc *expected = nullptr;
    if (txPacket.compare_exchange_strong(expected, packet) == false)
        return -EBUSY;

    return 0;
#else
    (void)packet;

    return -ENOTSUP;
#endif
}

bool OpMode_TETRA::mayTransmit() const
{
#ifdef CONFIG_TETRA_TX
    return setup.direct && (setup.issi != 0) && (call.valid == false);
#else
    return false;
#endif
}

#ifdef CONFIG_TETRA_TX
#ifdef PLATFORM_LINUX
/**
 * On the emulator, keep the baseband sent in a file: for each sample the
 * frequency in Hz, then the amplitude of the signal.
 *
 * @param hertz: frequency samples.
 * @param amplitude: amplitude samples.
 * @param count: number of samples.
 */
static void writeBaseband(const int16_t *hertz, const int16_t *amplitude,
                          const size_t count)
{
    FILE *outfile = fopen("/tmp/tetra_output.raw", "ab");
    if (outfile == NULL)
        return;

    for (size_t i = 0; i < count; i++) {
        fwrite(&hertz[i], sizeof(int16_t), 1, outfile);
        fwrite(&amplitude[i], sizeof(int16_t), 1, outfile);
    }
    fclose(outfile);
}
#endif

/**
 * Turn UTF-8 into the ISO 8859-1 a text message carries; what that
 * character set lacks becomes a question mark.
 *
 * @param utf8: text, NUL terminated.
 * @param out: converted text.
 * @param size: room in out.
 */
static void toLatin1(const char *utf8, char *out, const size_t size)
{
    size_t len = 0;
    while ((*utf8 != '\0') && ((len + 1) < size)) {
        const uint8_t c = static_cast<uint8_t>(*utf8++);
        if (c < 0x80) {
            out[len++] = static_cast<char>(c);
        } else if (((c == 0xC2) || (c == 0xC3))
                   && ((static_cast<uint8_t>(*utf8) & 0xC0) == 0x80)) {
            const uint8_t low = static_cast<uint8_t>(*utf8++) & 0x3F;
            out[len++] = static_cast<char>(((c & 0x03) << 6) | low);
        } else {
            out[len++] = '?';
            while ((static_cast<uint8_t>(*utf8) & 0xC0) == 0x80)
                utf8++;
        }
    }
    out[len] = '\0';
}

bool OpMode_TETRA::startTx()
{
    ctx->input.stop();
    stopAudio();
    endCall();

    radio_enableTx();
    ctx->modulator.init(TX_DECIMATION);
    if (ctx->output.start(TX_SAMPLE_RATE) == false) {
        radio_disableRtx();
        return false;
    }

    ctx->slots.init(slotHook, this, setup.mni >> MNI_MCC_SHIFT,
                    setup.mni & ((1u << MNI_MCC_SHIFT) - 1), setup.issi);
    return true;
}

void OpMode_TETRA::stopTx(rtxStatus_t *const status)
{
    // A frame of silence lets the last pulses out of the modulator
    ctx->slots.idle(1);
    ctx->output.stop();
    ctx->speech.stop();
    if (txAudioPath >= 0) {
        audioPath_release(txAudioPath);
        txAudioPath = -1;
    }

    radio_disableRtx();
    status->opStatus = OFF;
    startRx = true;
}

void OpMode_TETRA::txState(rtxStatus_t *const status)
{
    if (startCall) {
        startCall = false;
        txAudioPath = audioPath_request(SOURCE_MIC, SINK_MCU, PRIO_TX);
        if ((startTx() == false)
            || (ctx->speech.startEncode(txAudioPath) == false)) {
            stopTx(status);
            refuseTx();
            return;
        }

        ctx->slots.startCall(setup.dstId, setup.privateCall == false);
    }

    // Two speech frames make a traffic slot, one frame of the call
    if (rtx_pttActive()) {
        uint8_t first[SPEECH_BITS];
        uint8_t second[SPEECH_BITS];
        if (ctx->speech.popFrame(first) && ctx->speech.popFrame(second)) {
            ctx->slots.speech(first, second);
            return;
        }

        // The encoder stopped: end the call rather than hold the channel
        refuseTx();
    }

    ctx->slots.endCall();
    stopTx(status);
}

void OpMode_TETRA::sendPacket(rtxStatus_t *const status)
{
    struct pktDesc *descriptor = txPacket.exchange(nullptr);
    if (descriptor == nullptr)
        return;

    if (status->txDisable || (startTx() == false)) {
        setPacketError(descriptor, -EPERM);
        if (status->txDisable == 0)
            stopTx(status);
        return;
    }

    const struct tetraPacket *packet =
        static_cast<const struct tetraPacket *>(descriptor->buffer);
    const uint32_t dst = strtoul(packet->dst, nullptr, 10);
    if (packet->kind == TETRA_SDS_KIND_STATUS) {
        ctx->slots.sendStatus(dst, packet->status);
    } else {
        char text[TETRA::DirectTransmitter::TEXT_MAX + 1];
        toLatin1(packet->text, text, sizeof(text));
        ctx->slots.sendText(dst, text);
    }
    stopTx(status);

    descriptor->res = static_cast<ssize_t>(descriptor->size);
    descriptor->status = PKT_STATUS_DONE;
}

void OpMode_TETRA::onSlot(const uint8_t *bits, const bool active)
{
    int16_t *hertz = ctx->output.chunk();
    int16_t amplitude[SLOT_SAMPLES];
    Modem::DqpskModulator &mod = ctx->modulator;
    size_t n = 0;

    if (active) {
        const size_t after = SLOT_SYMBOLS - BURST_START - BURST_SYMBOLS;
        n += mod.modulateFm(nullptr, BURST_START, &hertz[n], &amplitude[n]);
        n += mod.modulateFm(&bits[2 * BURST_START], BURST_SYMBOLS, &hertz[n],
                            &amplitude[n]);
        n += mod.modulateFm(nullptr, after, &hertz[n], &amplitude[n]);
        stats.txSlots++;
    } else {
        n = mod.modulateFm(nullptr, SLOT_SYMBOLS, hertz, amplitude);
    }

#ifdef PLATFORM_LINUX
    writeBaseband(hertz, amplitude, n);
#endif
    ctx->output.send();
}

void OpMode_TETRA::slotHook(void *user, const uint8_t *bits, bool active)
{
    static_cast<OpMode_TETRA *>(user)->onSlot(bits, active);
}
#else
void OpMode_TETRA::txState(rtxStatus_t *const status)
{
    // Nothing transmits on this radio: back to reception
    status->opStatus = OFF;
    startRx = true;
}
#endif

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

    if (pttAsksTx(status)) {
        if (mayTransmit()) {
            startCall = true;
            status->opStatus = TX;
            return;
        }

        refuseTx();
    }

#ifdef CONFIG_TETRA_TX
    // A message waits for the channel to be free
    if ((txPacket.load() != nullptr) && mayTransmit())
        sendPacket(status);
#endif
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
    status->tetraRxEmergency = call.emergency;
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

    // The highest call priority is the emergency call: 15 on a cell, 3 in
    // direct mode
    const uint8_t emergency = setup.direct ? PRIORITY_EMERGENCY_DIRECT :
                                             PRIORITY_EMERGENCY;
    call.valid = true;
    call.group = event.group;
    call.encrypted = event.encrypted;
    if ((event.what == TETRA_CALL_SETUP)
        || (event.what == TETRA_CALL_LATE_ENTRY))
        call.emergency = (event.priority >= emergency);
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
    setPacketError(txPacket.exchange(nullptr), -ECANCELED);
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

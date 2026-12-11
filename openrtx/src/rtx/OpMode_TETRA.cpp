/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <minmea.h>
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
#include "protocols/TETRA/SdsHistory.h"
#include "protocols/TETRA/Speech.hpp"
#include "protocols/TETRA/tetra.h"
#include "protocols/modem/BasebandInput.hpp"
#ifdef CONFIG_TETRA_TX
#include "protocols/TETRA/DirectStation.hpp"
#include "protocols/modem/DqpskModulator.hpp"
#endif
#include "rtx/OpMode_TETRA.hpp"

/**
 * The receive chain, allocated while the mode is enabled.
 */
struct OpMode_TETRA::Context {
    TETRA::Receiver receiver;          ///< Baseband to events.
    TETRA::Speech speech;              ///< Speech frames to the speaker.
    Modem::BasebandInput input;        ///< Baseband from the radio.
    struct tetra_speech_ws speechWs;   ///< Speech channel decoder.
    struct tetraPacket message;        ///< Message waiting to be read.
    struct tetraSdsHistory sdsHistory; ///< Last text transfer received.
    uint32_t posSrcId;                 ///< Unit that sent a position.
    int32_t latitude;                  ///< Its latitude, microdegrees.
    int32_t longitude;                 ///< Its longitude, microdegrees.
    bool built;                        ///< The receiver was initialised.
#ifdef CONFIG_TETRA_TX
    TETRA::DirectStation direct;       ///< The station in direct mode.
    TETRA::MobileTransmitter uplink;   ///< The station on a cell.
    Modem::DqpskModulator modulator;   ///< Bursts to baseband.
#endif
};

/*
 * The transmit baseband: a slot of 255 symbols is 680 samples at 48 kHz.
 */
static constexpr uint8_t TX_DECIMATION = 3;
static constexpr size_t SLOT_SYMBOLS = 255;
static constexpr size_t SLOT_SAMPLES = 680;

/*
 * The samples of a slot at the rate of the receiver, the wait for the
 * report of a text sent to a cell, the symbols that end the pulses of a
 * burst, and the kind a burst of direct mode has in the emulator's file.
 */
static constexpr uint8_t DIRECT_BURST = 4;
static constexpr uint32_t RX_SLOT_SAMPLES =
    (TETRA::Receiver::SAMPLE_RATE * SLOT_SYMBOLS) / 18000;
static constexpr uint32_t REPORT_SAMPLES = 15 * TETRA::Receiver::SAMPLE_RATE;
static constexpr size_t BURST_TAIL = 6;

static_assert(sizeof(struct tetraPacket) <= MSG_PKT_MAX_SIZE,
              "TETRA messages must fit in an inbox packet buffer");
static_assert(sizeof(tetraPacket::src) <= MSG_ADDR_MAX_LEN,
              "TETRA addresses must fit in a message address");

constexpr size_t OpMode_TETRA::BLOCK_SAMPLES;
constexpr size_t OpMode_TETRA::GROUP_SCAN;
constexpr size_t OpMode_TETRA::GROUP_DYNAMIC;
constexpr size_t OpMode_TETRA::GROUPS;
constexpr uint32_t OpMode_TETRA::NO_GROUP;
constexpr uint8_t OpMode_TETRA::TRAFFIC_HOLD;
constexpr uint32_t OpMode_TETRA::RESELECT_SAMPLES;
constexpr uint32_t OpMode_TETRA::CALL_IDLE_SAMPLES;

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
    rxPacket(nullptr), txPacket(nullptr), reportPacket(nullptr),
    current(nullptr), setup(), call(), stats(), homeRx(0), homeTx(0),
    trafficRx(0), trafficTx(0), cellTx(0), rxSamples(0), heardAt(0),
    callHeardAt(0), neighbourCount(0), nextNeighbour(0), reportDeadline(0),
    rxAudioPath(-1), txAudioPath(-1), trafficAge(0), posSeq(0), txPriority(0),
    startRx(false), wasBusy(false), pttHeld(false), following(false),
    receiving(false), txRefused(false), rejectTone(false), haveMessage(false),
    neighbours()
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
    stats.meanHz = ctx.receiver.meanHz() - active->calibration->biasHz;
    for (size_t i = 0; i < CHANNELS; i++)
        ctx.receiver.channelBlocks(static_cast<enum tetra_tmo_channel>(i),
                                   stats.channelGood[i], stats.channelBad[i]);
    stats.speechRunning = ctx.speech.running();
    stats.speechPath = (active->rxAudioPath >= 0);
    stats.played = ctx.speech.getStats().played;
    stats.concealed = ctx.speech.getStats().concealed;
#ifdef CONFIG_TETRA_TX
    if (active->setup.direct) {
        stats.station = static_cast<uint8_t>(ctx.direct.state());
        stats.delivery = static_cast<uint8_t>(ctx.direct.delivery());
        stats.callId = static_cast<uint16_t>(ctx.direct.requests());
        stats.talking = ctx.direct.talking();
        return;
    }

    TETRA::Mobile &station = active->ctx->uplink.station();
    stats.station = static_cast<uint8_t>(station.state());
    stats.delivery = static_cast<uint8_t>(station.delivery());
    stats.callId = station.callId();
    stats.attached = station.attached();
    stats.talking = ctx.uplink.talking();
    stats.dynamicGroup = station.dynamicGroup();
#endif
}

struct rxPath OpMode_TETRA::rxPath()
{
    struct rxPath path;

    path.ifBandwidth = IF_BANDWIDTH;
    path.deviation = DEVIATION;

    return path;
}

void OpMode_TETRA::enable()
{
    // A radio that has no calibration for the receive path cannot receive
    // TETRA: the mode then stays idle, with no receive chain
    const struct rxPath path = rxPath();
    if (radio_rxCalibration(&path, &calibration) < 0)
        return;

    ctx = std::make_unique<Context>();
    ctx->input.init(BLOCK_SAMPLES);
    tetraSdsHistory_reset(&ctx->sdsHistory);

    setup = {};
    call = {};
    stats = {};
    trafficAge = TRAFFIC_HOLD;
    posSeq = 0;
    startRx = true;
    pttHeld = false;
    reportPacket = nullptr;
    cellTx = 0;
    rxSamples = 0;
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
    if (ctx == nullptr)
        return;

    current = status;
    configure(status, newCfg);

    switch (status->opStatus) {
        case OFF:
            offState(status);
            break;

        // The bursts of a transmission go out between those received
        case RX:
        case TX:
            rxState(status);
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

bool OpMode_TETRA::trunkedTx() const
{
#ifdef CONFIG_TETRA_TX
    return (setup.direct == false) && (setup.issi != 0);
#else
    return false;
#endif
}

int OpMode_TETRA::hangUp()
{
#ifdef CONFIG_TETRA_TX
    if ((active == nullptr) || (active->ctx == nullptr)
        || (active->trunkedTx() == false))
        return -ENOTSUP;

    return active->ctx->uplink.station().hangUp() ? 0 : -ENOENT;
#else
    return -ENOTSUP;
#endif
}

int OpMode_TETRA::setPriority(const uint8_t priority)
{
#ifdef CONFIG_TETRA_TX
    if ((active == nullptr) || (active->ctx == nullptr)
        || (priority > TETRA::DirectStation::PRIORITY_EMERGENCY))
        return -EINVAL;

    active->txPriority = priority;
    active->ctx->direct.setCall(active->setup.dstId,
                                active->setup.privateCall == false, priority);
    return 0;
#else
    (void)priority;

    return -ENOTSUP;
#endif
}

#ifdef CONFIG_TETRA_TX
#ifdef PLATFORM_LINUX
/**
 * On the emulator, keep the bursts sent in a file, each with the time it
 * is sent at: a header, then for each sample the frequency in Hz and the
 * amplitude. The samples start with the slot.
 *
 * @param kind: kind of burst: a TETRA::MobileTransmitter::Burst on a cell,
 * DIRECT_BURST in direct mode.
 * @param slot: slot it is sent in.
 * @param start: sample of the reception the slot starts at.
 * @param frequency: frequency it is sent on, Hz.
 * @param hertz: frequency samples.
 * @param amplitude: amplitude samples.
 * @param count: number of samples.
 */
static void writeUplink(const uint8_t kind, const struct tetra_time &slot,
                        const uint32_t start, const uint32_t frequency,
                        const int16_t *hertz, const int16_t *amplitude,
                        const size_t count)
{
    static const char MAGIC[4] = { 'T', 'U', 'B', '1' };
    FILE *outfile = fopen("/tmp/tetra_uplink.raw", "ab");
    if (outfile == NULL)
        return;

    const uint8_t numbers[4] = { slot.mn, slot.fn, slot.tn, kind };
    const uint32_t samples = static_cast<uint32_t>(count);
    fwrite(MAGIC, sizeof(MAGIC), 1, outfile);
    fwrite(&start, sizeof(start), 1, outfile);
    fwrite(&frequency, sizeof(frequency), 1, outfile);
    fwrite(numbers, sizeof(numbers), 1, outfile);
    fwrite(&samples, sizeof(samples), 1, outfile);
    for (size_t i = 0; i < count; i++) {
        fwrite(&hertz[i], sizeof(int16_t), 1, outfile);
        fwrite(&amplitude[i], sizeof(int16_t), 1, outfile);
    }
    fclose(outfile);
}

/**
 * On the emulator, tell in the same file how far the reception got: every
 * burst that starts less than three slots later is in the file by then.
 * What stands for the other stations waits for it before going on.
 *
 * @param samples: samples received so far.
 */
static void writeTick(const uint32_t samples)
{
    static const char MAGIC[4] = { 'T', 'U', 'T', '1' };
    FILE *outfile = fopen("/tmp/tetra_uplink.raw", "ab");
    if (outfile == NULL)
        return;

    fwrite(MAGIC, sizeof(MAGIC), 1, outfile);
    fwrite(&samples, sizeof(samples), 1, outfile);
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

void OpMode_TETRA::directMode(rtxStatus_t *const status)
{
    TETRA::DirectStation &station = ctx->direct;
    struct tetra_time time;
    int32_t ago;

    // The PTT asks for the channel: free, or of the master of the call
    const bool held = pttAsksTx(status);
    if (held != pttHeld) {
        pttHeld = held;
        if ((station.ptt(held) == false) && held)
            refuseTx();
    }

    // The time of the master heard, then the slots that come next
    if (ctx->receiver.slotTime(time, ago))
        station.sync(time, rxSamples - static_cast<uint32_t>(ago));
    station.run(rxSamples);

    // The channel asked for was not given, or was taken from us
    if (station.refused())
        refuseTx();

    // A call that ended with our reservation is over for the display too
    if ((station.state() == TETRA::DirectStation::State::IDLE) && wasBusy
        && call.valid)
        endCall();
    wasBusy = (station.state() != TETRA::DirectStation::State::IDLE);

    microphone(station.talking());
    directPacket();
}

void OpMode_TETRA::directPacket()
{
    using Delivery = TETRA::DirectStation::Delivery;
    TETRA::DirectStation &station = ctx->direct;

    // The message given before: done when sent, and acknowledged if it
    // was for a single unit
    if (reportPacket != nullptr) {
        const Delivery delivery = station.delivery();
        if (delivery == Delivery::PENDING)
            return;

        if (delivery == Delivery::DELIVERED) {
            stats.delivered += 1;
            reportPacket->res = static_cast<ssize_t>(reportPacket->size);
            reportPacket->status = PKT_STATUS_DONE;
        } else {
            setPacketError(reportPacket, -EIO);
        }
        reportPacket = nullptr;
    }

    struct pktDesc *descriptor = txPacket.exchange(nullptr);
    if (descriptor == nullptr)
        return;

    // What is not for our group is for a unit, which acknowledges
    const struct tetraPacket *packet =
        static_cast<const struct tetraPacket *>(descriptor->buffer);
    const uint32_t dst = strtoul(packet->dst, nullptr, 10);
    const bool unit = setup.privateCall || (dst != setup.dstId);
    bool taken;
    if (packet->kind == TETRA_SDS_KIND_STATUS) {
        taken = station.sendStatus(dst, packet->status, unit);
    } else {
        char text[TETRA::DirectStation::TEXT_MAX + 1];
        toLatin1(packet->text, text, sizeof(text));
        taken = station.sendText(dst, text, unit);
    }

    if (taken)
        reportPacket = descriptor;
    else
        setPacketError(descriptor, -EBUSY);
}

void OpMode_TETRA::microphone(const bool wanted)
{
    if (wanted && (txAudioPath < 0)) {
        stopAudio();
        txAudioPath = audioPath_request(SOURCE_MIC, SINK_MCU, PRIO_TX);
        ctx->speech.startEncode(txAudioPath);
    } else if ((wanted == false) && (txAudioPath >= 0)) {
        ctx->speech.stop();
        audioPath_release(txAudioPath);
        txAudioPath = -1;
    }
}

void OpMode_TETRA::trunked(rtxStatus_t *const status)
{
    TETRA::MobileTransmitter &uplink = ctx->uplink;
    TETRA::Mobile &station = uplink.station();
    struct tetra_time time;
    int32_t ago;

    const bool held = pttAsksTx(status);
    if (ctx->receiver.slotTime(time, ago) == false) {
        uplink.lost();
        return;
    }

    // The PTT asks for the talk, or answers the call that rings
    if (held != pttHeld) {
        pttHeld = held;
        const bool rings = (station.state() == TETRA::Mobile::State::RINGING);
        const bool taken = (held && rings) ?
                               station.answer() :
                               station.ptt(held, setup.dstId,
                                           setup.privateCall == false);
        if (held && (taken == false))
            refuseTx();
    }

    uplink.slot(time, rxSamples - static_cast<uint32_t>(ago));

    // The calls of a group the cell assigned are ours while it is
    const uint32_t assigned = station.dynamicGroup();
    ctx->receiver.setGroup(GROUP_DYNAMIC,
                           (assigned != 0) ? assigned : NO_GROUP);

    microphone(uplink.talking());
    trunkedPacket();
}

void OpMode_TETRA::trunkedPacket()
{
    using Delivery = TETRA::Mobile::Delivery;
    TETRA::Mobile &station = ctx->uplink.station();

    // The text sent before: done when the cell reports its delivery
    if (reportPacket != nullptr) {
        const Delivery delivery = station.delivery();
        const bool late = (static_cast<int32_t>(rxSamples - reportDeadline)
                           > 0);
        if ((delivery == Delivery::WAITING) && (late == false))
            return;

        if (delivery == Delivery::DELIVERED) {
            stats.delivered += 1;
            reportPacket->res = static_cast<ssize_t>(reportPacket->size);
            reportPacket->status = PKT_STATUS_DONE;
        } else {
            setPacketError(reportPacket, late ? -ETIMEDOUT : -EIO);
        }
        reportPacket = nullptr;
    }

    struct pktDesc *descriptor = txPacket.exchange(nullptr);
    if (descriptor == nullptr)
        return;

    const struct tetraPacket *packet =
        static_cast<const struct tetraPacket *>(descriptor->buffer);
    const uint32_t dst = strtoul(packet->dst, nullptr, 10);
    if (packet->kind == TETRA_SDS_KIND_STATUS) {
        // A status has no report: it is done once the station has it
        if (station.sendStatus(dst, packet->status) == false) {
            setPacketError(descriptor, -EBUSY);
            return;
        }

        descriptor->res = static_cast<ssize_t>(descriptor->size);
        descriptor->status = PKT_STATUS_DONE;
        return;
    }

    char text[TETRA::MobileUplink::TEXT_MAX + 1];
    toLatin1(packet->text, text, sizeof(text));
    if (station.sendText(dst, text) == false) {
        setPacketError(descriptor, -EBUSY);
        return;
    }

    reportPacket = descriptor;
    reportDeadline = rxSamples + REPORT_SAMPLES;
}

void OpMode_TETRA::onBurst(const TETRA::MobileTransmitter::Burst kind,
                           const uint8_t *bits, const size_t count,
                           const struct tetra_time &slot, const uint32_t start)
{
    using Burst = TETRA::MobileTransmitter::Burst;

    if (kind == Burst::TRAFFIC)
        stats.txSpeech += 2;
    else if (kind == Burst::STEALING)
        stats.txSpeech += 1;

    sendBurst(static_cast<uint8_t>(kind), bits, count, slot, start);
}

void OpMode_TETRA::sendBurst(const uint8_t kind, const uint8_t *bits,
                             const size_t count, const struct tetra_time &slot,
                             const uint32_t start)
{
    // The guard period of the slot, less what the pulses take to come
    // out, then the burst and the end of its last pulses. It is the same
    // on a cell and in direct mode.
    static constexpr size_t GUARD = (TETRA::MobileTransmitter::GUARD_BITS / 2)
                                  - Modem::DqpskModulator::DELAY;
    int16_t hertz[SLOT_SAMPLES];
    int16_t amplitude[SLOT_SAMPLES];
    Modem::DqpskModulator &mod = ctx->modulator;

    mod.init(TX_DECIMATION);
    size_t n = mod.modulateFm(nullptr, GUARD, hertz, amplitude);
    n += mod.modulateFm(bits, count / 2, &hertz[n], &amplitude[n]);
    n += mod.modulateFm(nullptr, BURST_TAIL, &hertz[n], &amplitude[n]);
    stats.txSlots += 1;

#ifdef PLATFORM_LINUX
    writeUplink(kind, slot, start, current->txFrequency, hertz, amplitude, n);
#else
    // No radio keys its transmitter for one slot at a given sample yet
    (void)kind;
    (void)slot;
    (void)start;
#endif
}

void OpMode_TETRA::directBurstHook(void *user, const uint8_t *bits,
                                   const struct tetra_time &slot,
                                   uint32_t start)
{
    static_cast<OpMode_TETRA *>(user)->sendBurst(
        DIRECT_BURST, bits, TETRA::DirectStation::BURST_BITS, slot, start);
}

void OpMode_TETRA::burstHook(void *user, TETRA::MobileTransmitter::Burst kind,
                             const uint8_t *bits, size_t count,
                             const struct tetra_time &slot, uint32_t start)
{
    static_cast<OpMode_TETRA *>(user)->onBurst(kind, bits, count, slot, start);
}

bool OpMode_TETRA::speechHook(void *user, uint8_t *frames, size_t count)
{
    OpMode_TETRA *mode = static_cast<OpMode_TETRA *>(user);

    return (mode->txAudioPath >= 0)
        && mode->ctx->speech.popFrames(frames, count);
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
        rxSamples = 0;
        heardAt = 0;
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

    ctx->receiver.process(block.data, block.len);
    rxSamples += block.len;

    int32_t offset;
    if (ctx->receiver.carrierOffset(offset))
        stats.offsetHz = offset;

    // The synchronisation lost takes the call with it
    if (call.valid && (ctx->receiver.locked() == false))
        endCall();

    // A cell that stays away is left for one of its neighbours
    if (ctx->receiver.locked() || setup.direct)
        heardAt = rxSamples;
    else if ((neighbourCount != 0)
             && ((rxSamples - heardAt) >= RESELECT_SAMPLES))
        reselect(status);

    // A call known by its traffic alone ends with it
    if (call.unheralded && (trafficAge >= TRAFFIC_HOLD))
        endCall();

    // A call whose release was lost ends when it stays quiet too long
    if (call.valid && (txAudioPath < 0)
        && ((rxSamples - callHeardAt) >= CALL_IDLE_SAMPLES))
        leaveCall(status);

    receiving = call.valid && (trafficAge < TRAFFIC_HOLD);

    // The audio of a call that ended plays out before its path closes
    if ((receiving == false) && (rxAudioPath >= 0)) {
        ctx->speech.finish();
        if (ctx->speech.queueEmpty())
            stopAudio();
    }

    deliverMessage();

#ifdef CONFIG_TETRA_TX
    // A station with an identity transmits between the slots it receives
    if (setup.issi != 0) {
        bool talking;
        if (setup.direct) {
            directMode(status);
            talking = ctx->direct.talking();
        } else {
            trunked(status);
            talking = ctx->uplink.talking();
        }

#ifdef PLATFORM_LINUX
        writeTick(rxSamples);
#endif
        status->opStatus = talking ? TX : RX;
        return;
    }
#endif

    if (pttAsksTx(status))
        refuseTx();
}

void OpMode_TETRA::configure(rtxStatus_t *const status, const bool newCfg)
{
    if ((newCfg == false) && ctx->built)
        return;

    // A new configuration carries the frequencies of the channel, whose
    // neighbours are not known yet
    homeRx = status->rxFrequency;
    homeTx = status->txFrequency;
    neighbourCount = 0;
    nextNeighbour = 0;

    Setup wanted = {};
    wanted.frequency = homeRx;
    wanted.issi = status->tetraIssi;
    wanted.dstId = status->tetraDstId;
    wanted.mni = (static_cast<uint32_t>(status->tetraMcc) << MNI_MCC_SHIFT)
               | status->tetraMnc;
    wanted.direct = status->tetraDirect;
    wanted.rxAll = status->tetraRxAll;
    wanted.privateCall = status->tetraPrivateCall;
    memcpy(wanted.scan, status->tetraScan, sizeof(wanted.scan));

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
    std::array<uint32_t, GROUPS> groups;
    groups.fill(NO_GROUP);
    if (setup.privateCall == false)
        groups[0] = setup.dstId;
    for (size_t i = 0; i < TETRA_SCAN_MAX; i++) {
        if (setup.scan[i] != 0)
            groups[GROUP_SCAN + i] = setup.scan[i];
    }
    config.groups = groups.data();
    config.ngroups = GROUPS;
    config.promiscuous = setup.rxAll;
    config.retune = retuneHook;

    stopAudio();
    ctx->receiver.terminate();
    ctx->receiver.init(setup.direct ? TETRA::Mode::DMO : TETRA::Mode::TMO,
                       config, *calibration);
    ctx->built = true;
    call = {};
    following = false;
    cellTx = 0;
    stats.offsetHz = 0;
#ifdef CONFIG_TETRA_TX
    ctx->uplink.init(setup.issi, setup.privateCall ? 0 : setup.dstId, burstHook,
                     speechHook, this, RX_SLOT_SAMPLES);
    ctx->direct.init(directBurstHook, speechHook, this,
                     static_cast<uint16_t>(setup.mni >> MNI_MCC_SHIFT),
                     static_cast<uint16_t>(setup.mni
                                           & ((1u << MNI_MCC_SHIFT) - 1)),
                     setup.issi, RX_SLOT_SAMPLES);
    ctx->direct.setCall(setup.dstId, setup.privateCall == false, txPriority);
    wasBusy = false;
#endif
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
    // On a traffic carrier, or traffic heard on the one of the cell
    status->tetraRxTraffic = following || receiving;
    status->tetraRxOffset = static_cast<int16_t>(stats.offsetHz);
    status->tetraRxPosSeq = posSeq;
    status->tetraRxPosSrcId = ctx->posSrcId;
    status->tetraRxLatitude = ctx->latitude;
    status->tetraRxLongitude = ctx->longitude;
}

void OpMode_TETRA::tune(rtxStatus_t *const status)
{
    // A station that transmits on a cell does so where the cell says
    const uint32_t mainTx = (trunkedTx() && (cellTx != 0)) ? cellTx : homeTx;
    status->rxFrequency = following ? trafficRx : homeRx;
    status->txFrequency = following ? trafficTx : mainTx;
    radio_updateConfiguration();
}

void OpMode_TETRA::onEvent(const struct tetra_event *ev)
{
#ifdef CONFIG_TETRA_TX
    if (trunkedTx() && (ev->uplink == false)) {
        ctx->uplink.event(*ev);

        // The uplink of the cell is where its system information puts it
        if ((ev->type == TETRA_EV_CELL) && ev->u.cell->have_sysinfo
            && (ev->u.cell->ul_freq_hz != cellTx)) {
            cellTx = ev->u.cell->ul_freq_hz;
            if (following == false)
                tune(current);
        }
    }

    if (setup.direct && (setup.issi != 0))
        ctx->direct.event(*ev);
#endif

    switch (ev->type) {
        case TETRA_EV_PDU:
            stats.pdus += 1;
            stats.lastPduProto = static_cast<uint8_t>(ev->u.pdu.proto);
            stats.lastPduType = static_cast<uint8_t>(ev->u.pdu.type);
            break;

        case TETRA_EV_CALL:
            stats.callEvents += 1;
            stats.lastCall = static_cast<uint8_t>(ev->u.call.what) + 1;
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

        case TETRA_EV_NETWORK:
            if (ev->uplink == false)
                onNetwork(*ev->u.network);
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
    call.unheralded = false;
    callHeardAt = rxSamples;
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
    callHeardAt = rxSamples;

    // What comes down while we talk is not played
    if (txAudioPath >= 0)
        return;

    // Asked to play every call, we play the traffic of one whose set-up
    // was missed and is not repeated, or was never sent: nothing is known
    // of it but its talker, if the channel tells
    if ((call.valid == false) && setup.rxAll) {
        call.valid = true;
        call.unheralded = true;
        call.group = true;
    }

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
    stats.speechFailed = (ctx->speech.startDecode(rxAudioPath) == false);
    if (stats.speechFailed)
        return;

    struct tetra_speech frames;
    tetra_speech_decode(&ctx->speechWs, &traffic, &frames);
    for (size_t i = 0; i < 2; i++) {
        if (frames.bfi[i])
            stats.badFrames += 1;
        ctx->speech.pushFrame(frames.bits[i], frames.bfi[i]);
    }
}

/**
 * Read the position of an NMEA sentence: RMC, GGA or GLL with a fix.
 *
 * @param sentence: the sentence, NUL terminated.
 * @param latitude: latitude, microdegrees.
 * @param longitude: longitude, microdegrees.
 * @return true if the sentence holds a position.
 */
static bool nmeaPosition(const char *sentence, int32_t &latitude,
                         int32_t &longitude)
{
    struct minmea_float lat;
    struct minmea_float lon;

    switch (minmea_sentence_id(sentence, false)) {
        case MINMEA_SENTENCE_RMC: {
            struct minmea_sentence_rmc rmc;
            if ((minmea_parse_rmc(&rmc, sentence) == false)
                || (rmc.valid == false))
                return false;
            lat = rmc.latitude;
            lon = rmc.longitude;
            break;
        }

        case MINMEA_SENTENCE_GGA: {
            struct minmea_sentence_gga gga;
            if ((minmea_parse_gga(&gga, sentence) == false)
                || (gga.fix_quality == 0))
                return false;
            lat = gga.latitude;
            lon = gga.longitude;
            break;
        }

        case MINMEA_SENTENCE_GLL: {
            struct minmea_sentence_gll gll;
            if ((minmea_parse_gll(&gll, sentence) == false)
                || (gll.status != MINMEA_GLL_STATUS_DATA_VALID))
                return false;
            lat = gll.latitude;
            lon = gll.longitude;
            break;
        }

        default:
            return false;
    }

    latitude = minmea_tofixedpoint(&lat);
    longitude = minmea_tofixedpoint(&lon);
    return true;
}

void OpMode_TETRA::onPosition(const uint32_t src, const int32_t latitude,
                              const int32_t longitude)
{
    ctx->posSrcId = src;
    ctx->latitude = latitude;
    ctx->longitude = longitude;
    posSeq = static_cast<uint8_t>(posSeq + 1);
    if (posSeq == 0)
        posSeq = 1;
}

void OpMode_TETRA::onSds(const struct tetra_sds &sds)
{
    // Positions are kept for the stations list, whoever they were sent to
    struct tetra_lip lip;
    if ((tetra_sds_parse_lip(&sds, &lip) == 0) && lip.has_position) {
        onPosition(sds.src_ssi, lip.lat_e7 / E7_PER_MICRODEGREE,
                   lip.lon_e7 / E7_PER_MICRODEGREE);
        return;
    }

    // So are those of the location system, which come as NMEA sentences
    struct tetra_sds_location location;
    if (tetra_sds_parse_location(&sds, &location) == 0) {
        char sentence[MINMEA_MAX_LENGTH + 1];
        int32_t latitude;
        int32_t longitude;
        if ((location.coding == TETRA_LCS_NMEA)
            && (tetra_sds_location_ascii(&location, sentence, sizeof(sentence))
                > 0)
            && nmeaPosition(sentence, latitude, longitude))
            onPosition(sds.src_ssi, latitude, longitude);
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
    } else if (sds.type != TETRA_SDS_UDD4) {
        // User defined data of 16, 32 or 64 bits means what its users
        // agreed on: it is shown as it is
        message.kind = TETRA_SDS_KIND_TEXT;
        message.status = 0;
        size_t len = 0;
        for (size_t i = 0;
             (i < (sds.nbits / 8u)) && ((len + 3) < sizeof(message.text)); i++)
            len += snprintf(&message.text[len], sizeof(message.text) - len,
                            "%02X", sds.data[i]);
    } else if (tetra_sds_parse_text(&sds, &text) == 0) {
        // A transfer sent again, as its report was not heard, shows once
        if (text.sdstl
            && tetraSdsHistory_repeated(&ctx->sdsHistory, sds.src_ssi,
                                        text.msg_ref))
            return;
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

void OpMode_TETRA::onNetwork(const struct tetra_network &network)
{
    // A cell reached from a neighbour keeps the list that led to it
    if (following || (network.nneighbours == 0))
        return;

    neighbourCount = 0;
    nextNeighbour = 0;
    for (uint8_t i = 0; i < network.nneighbours; i++) {
        const uint32_t frequency = network.neighbour[i].dl_freq_hz;
        if ((frequency != 0) && (frequency != homeRx))
            neighbours[neighbourCount++] = frequency;
    }
}

void OpMode_TETRA::reselect(rtxStatus_t *const status)
{
    // The uplink keeps its distance to the downlink until the system
    // information of the new cell tells where it is
    const uint32_t left = homeRx;
    homeRx = neighbours[nextNeighbour];
    homeTx += homeRx - left;
    neighbours[nextNeighbour] = left;
    nextNeighbour = static_cast<uint8_t>((nextNeighbour + 1) % neighbourCount);
    cellTx = 0;

    following = false;
    ctx->receiver.restart();
    heardAt = rxSamples;
    stats.retunes += 1;
    tune(status);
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

#ifdef CONFIG_TETRA_TX
    // The slot of the call is where the station talks
    uint8_t slot = 0;
    while (following && (slot < 4) && ((retune.timeslots & (1u << slot)) == 0))
        slot++;
    ctx->uplink.setCallSlot(following ? (slot + 1) : 0);
#endif

    stats.retunes += 1;
    tune(current);

    return true;
}

void OpMode_TETRA::endCall()
{
    call = {};
    trafficAge = TRAFFIC_HOLD;
}

void OpMode_TETRA::leaveCall(rtxStatus_t *const status)
{
    endCall();
#ifdef CONFIG_TETRA_TX
    ctx->uplink.station().releaseLost();
#endif
    if (following == false)
        return;

    following = false;
#ifdef CONFIG_TETRA_TX
    ctx->uplink.setCallSlot(0);
#endif
    ctx->receiver.restart();
    stats.retunes += 1;
    tune(status);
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
    setPacketError(reportPacket, -ECANCELED);
    reportPacket = nullptr;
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

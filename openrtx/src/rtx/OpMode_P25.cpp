/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <interfaces/platform.h>
#include <interfaces/delays.h>
#include <interfaces/audio.h>
#include <interfaces/radio.h>
#include <cstring>
#include <cstdlib>
#include <cstdint>
#include <cerrno>
#include <cstdio>
#include "protocols/P25/P25Defines.h"
#include "protocols/P25/p25.h"
#include "protocols/P25/PduHeader.hpp"
#include "rtx/OpMode_P25.hpp"
#include "rtx/rtx.h"
#include "core/settings.h"
#include "core/tones.h"
#include "protocols/P25/modem/AudioCodec.hpp"
#include "protocols/P25/modem/Nid.hpp"

#ifdef PLATFORM_MOD17
#include "calibration/calibInfo_Mod17.h"
extern mod17Calib_t mod17CalData;
#endif

using namespace P25;

// A target's modem tuning comes from its hwconfig.h. Without one, the values
// the CS7000 path was brought up with: 166 steps is +-1800 Hz there.
#ifndef CONFIG_P25_TX_PREAMBLE
#define CONFIG_P25_TX_PREAMBLE OpMode_P25::PREAMBLE_KENWOOD_SHORT
#endif

#ifndef CONFIG_P25_TX_LEVEL
#define CONFIG_P25_TX_LEVEL 166
#endif

#ifndef CONFIG_P25_TX_INVERT
#define CONFIG_P25_TX_INVERT false
#endif

#ifndef CONFIG_P25_RX_INVERT
#define CONFIG_P25_RX_INVERT true
#endif

// Packet data has one user, P25 SMS: a target without it does not pay the
// flash for the packet paths, which drop out as dead code.
#if defined(CONFIG_P25_SMS)
static constexpr bool PACKET_DATA = true;
#else
static constexpr bool PACKET_DATA = false;
#endif

static OpMode_P25::Tuning modemTuning = {
    CONFIG_P25_TX_PREAMBLE,
    CONFIG_P25_TX_LEVEL,
    CONFIG_P25_TX_INVERT,
    CONFIG_P25_RX_INVERT,
};

namespace
{

constexpr size_t IMBE_PER_LDU = 9;

/// Voice frames of an LDU whose FEC needed more than this many bit
/// corrections are muted as erased: they decode to loud noise. A clean
/// unit typically needs a handful; a faded one hundreds.
// Concealment gate: LDUs whose FEC repair touched more voice bits than
// this are muted instead of played. Raised 20 -> 24 with the erasure
// decoders (line 7c): provably-exact rescues legitimately change more
// bits than blind correction did, and on the field captures T=24 restores
// the delivered-frame count to at least the pre-erasure level at T=20
// (walkA 418 vs 415, walkB 485 vs 468) while still concealing the
// deepest fades (worst LDU touches 163 bits). Bench-listen confirmation
// pending; see FOD-ROADMAP.md line 7c.
constexpr unsigned int VOICE_ERASURE_THRESHOLD = 24;

/// Erasure concealment: the last good frame is repeated with the
/// output gain halved every frame, then silence. The ramp prevents the
/// speaker pop of an abrupt cut and the synthesizer ring-up of a frozen
/// frame played at full level.
constexpr uint8_t ERASURE_GAIN[] = { 50, 25, 13, 6, 3 };
constexpr size_t ERASURE_GAIN_N = 5;
uint8_t lastGoodFrame[AudioCodec::FRAME_BYTES];
bool lastGoodValid = false;
size_t erasureStep = 0;

/*
 * Status symbols, one dibit every 70 bits of a unit, of a value a subscriber
 * may send (TIA-102.BAAA-B 7.4, table 16, page 43).
 */
void addStatusSymbols(uint8_t *data, const size_t bits, const uint8_t symbol)
{
    for (size_t pos = P25_SS0_START; pos < bits; pos += P25_SS_INCREMENT) {
        for (size_t b = 0; b < 2; b++) {
            const size_t bit = pos + b;
            const uint8_t mask = 0x80 >> (bit & 7);
            if ((symbol & (0x02 >> b)) != 0)
                data[bit >> 3] |= mask;
            else
                data[bit >> 3] &= ~mask;
        }
    }
}

void addSyncAndNid(uint8_t *data, const uint8_t duid, const uint16_t nac)
{
    for (size_t i = 0; i < FS_SYNC_BYTES.size(); i++)
        data[i] = FS_SYNC_BYTES[i];
    uint8_t nid[Nid::BYTES];
    Nid::encode(nac, duid, nid);
    Nid::toFrame(nid, data);
}

void setPktError(struct pktDesc *pkt, int error)
{
    if (!pkt)
        return;

    pkt->res = error;
    pkt->status = PKT_STATUS_ERROR;
}

/*
 * Parse a packet address field: a complete decimal radio ID.
 */
bool parseId(const char *addr, uint32_t &id)
{
    if ((addr == nullptr) || (addr[0] == '\0'))
        return false;
    char *end = nullptr;
    unsigned long v = strtoul(addr, &end, 10);
    if ((end == addr) || (*end != '\0') || (v > 0x00FFFFFFUL))
        return false;
    id = static_cast<uint32_t>(v);
    return true;
}

} // namespace

OpMode_P25::OpMode_P25() :
    startRx(false), startTx(false), locked(false), dataValid(false),
    invertTxPhase(false), invertRxPhase(false), ldu2Next(false),
    callForUs(false), txRefused(false), rejectTone(false), txNac(0),
    txStatusSymbol(STATUS_TALKAROUND), rxAudioPath(-1), txAudioPath(-1),
    currRxPkt(nullptr)
{
}

OpMode_P25::~OpMode_P25()
{
    disable();
}

const OpMode_P25::Tuning &OpMode_P25::tuning()
{
    return modemTuning;
}

void OpMode_P25::setTuning(const Tuning &tuning)
{
    modemTuning = tuning;
}

void OpMode_P25::enable()
{
    AudioCodec::init();
    modulator.init();
    demodulator.init();

    locked = false;
    dataValid = false;
    startRx = true;
    startTx = false;
    txRefused = false;

    // Descriptors submitted while the mode was disabled are handed back.
    pktDeframer.reset();
    lastRxPktCrc = 0;
    currRxPkt = nullptr;
    cancelPackets();
}

void OpMode_P25::disable()
{
    startRx = false;
    startTx = false;
    locked = false;
    dataValid = false;

    if (rejectTone) {
        tones_stop();
        rejectTone = false;
    }

    cancelPackets();
    stopRxAudio();
    AudioCodec::stop(txAudioPath);
    audioPath_release(txAudioPath);
    txAudioPath = -1;

    modulator.terminate();
    demodulator.terminate();
    AudioCodec::terminate();

    platform_ledOff(GREEN);
    platform_ledOff(RED);
    radio_disableRtx();
}

void OpMode_P25::update(rtxStatus_t *const status, const bool newCfg)
{
    (void)newCfg;

#if defined(PLATFORM_MOD17)
    invertTxPhase = (mod17CalData.bb_tx_invert == 1) ? false : true;
    invertRxPhase = (mod17CalData.bb_rx_invert == 1) ? false : true;
#else
    invertTxPhase = modemTuning.txInvert;
    invertRxPhase = modemTuning.rxInvert;
#endif

    // Main FSM logic
    switch (status->opStatus) {
        case OFF:
            offState(status);
            break;

        case RX:
            rxState(status);
            break;

        case TX:
            if (PACKET_DATA
                && (currTxPkt.load(std::memory_order_acquire) != nullptr))
                txPacketState(status);
            else
                txState(status);
            break;

        default:
            break;
    }

    // Led control logic
    switch (status->opStatus) {
        case RX:
            if (dataValid)
                platform_ledOn(GREEN);
            else
                platform_ledOff(GREEN);
            break;

        case TX:
            platform_ledOff(GREEN);
            platform_ledOn(RED);
            break;

        default:
            platform_ledOff(GREEN);
            platform_ledOff(RED);
            break;
    }
}

void OpMode_P25::offState(rtxStatus_t *const status)
{
    radio_disableRtx();

    if (startRx) {
        status->opStatus = RX;
        return;
    }

    if (pttAsksTx(status)) {
        if (refuseTx(status)) {
            startRx = true;
            return;
        }

        startTx = true;
        status->opStatus = TX;
        return;
    }

    if (currTxPkt.load(std::memory_order_acquire) != nullptr) {
        // Packet TX bypasses pttDisable (caller authorization via
        // addPacketTx() is sufficient), but the hard RF lockout must still
        // be respected.
        if (status->txDisable) {
            struct pktDesc *pkt = currTxPkt.load(std::memory_order_acquire);
            setPktError(pkt, -EPERM);
            currTxPkt.store(nullptr, std::memory_order_release);
            return;
        }
        startTx = false;
        status->opStatus = TX;
        return;
    }

    // Sleep for 30ms if there is nothing else to do in order to prevent the
    // rtx thread looping endlessly and locking up all the other tasks
    sleepFor(0, 30);
}

void OpMode_P25::rxState(rtxStatus_t *const status)
{
    if (startRx) {
        demodulator.startBasebandSampling();
        radio_enableRx();

        startRx = false;
        locked = false;
        dataValid = false;
        callForUs = false;
        rxData.reset();
        reportEncryption(status);
        lastRxPktCrc = 0;
    }

    bool newUnit = demodulator.update(invertRxPhase);
    bool lock = demodulator.isLocked();

    // Lock acquired: start from a clean link control.
    if (lock && (locked == false)) {
        // A new transmission opens its own audio path: end a held one
        stopRxAudio();

        rxData.reset();
        callForUs = false;
        reportEncryption(status);
        status->p25RxEmergency = 0;
    }

    locked = lock;

    if (newUnit)
        handleUnit(status);

    // Lock lost, for whatever cause: invalidate the call data. Keep the
    // codec and the speaker path until the queued audio played out,
    // unless leaving RX: the last frames of the transmission are usually
    // still in the queue when the lock drops.
    if (locked == false) {
        if ((status->opStatus != RX) || AudioCodec::queueEmpty(rxAudioPath))
            stopRxAudio();

        dataValid = false;
        status->lsfOk = false;
    }

    // Keep receiving while the PTT cannot key up
    if (pttAsksTx(status)
        || (currTxPkt.load(std::memory_order_acquire) != nullptr)) {
        demodulator.stopBasebandSampling();
        stopRxAudio();
        locked = false;
        dataValid = false;
        status->lsfOk = false;
        status->opStatus = OFF;
    }
}

bool OpMode_P25::pttAsksTx(const rtxStatus_t *const status)
{
    if (rtx_pttActive() == false) {
        txRefused = false;
        if (rejectTone) {
            tones_stop();
            rejectTone = false;
        }

        return false;
    }

    return (status->txDisable == 0) && (txRefused == false);
}

/*
 * The talk reject tone: a steady 605 Hz, for as long as the PTT stays down
 * after a refused key-up, a minute at most.
 */
static const struct rtttl_note TALK_REJECT_TONE[] = { { 605, 60000 } };

bool OpMode_P25::refuseTx(const rtxStatus_t *const status)
{
    const bool unitValid = (status->p25SrcId != 0)
                        && (status->p25SrcId <= P25_UNIT_ID_MAX);
    const bool groupValid = (status->p25DstId != 0)
                         && (status->p25DstId <= P25_TALKGROUP_MAX);
    if (unitValid && groupValid)
        return false;

    txRefused = true;
    rejectTone = tones_playNotes(TALK_REJECT_TONE, 1);
    return true;
}

void OpMode_P25::handleUnit(rtxStatus_t *const status)
{
    const frame_t &unit = demodulator.getFrame();
    uint8_t duid = demodulator.getDuid();
    uint16_t nac = demodulator.getNac();

    // NAC screening
    if ((status->p25Nac != NAC_ANY) && (nac != status->p25Nac))
        return;

    status->p25RxNac = nac;

    switch (duid) {
        case Nid::DUID_HDU:
            rxData.reset();
            callForUs = false;
            rxData.decodeHeader(unit.data());
            reportEncryption(status);
            break;

        case Nid::DUID_LDU1:
        case Nid::DUID_LDU2: {
            // Working copy: the FEC repair modifies the unit in place.
            // The return value counts the voice bits the FEC had to
            // change: a quality metric for the frames below.
            memcpy(txUnit, unit.data(), 216);
            const unsigned int voiceErrs =
                audio.process(txUnit, demodulator.getFrameSoft().data());

            if (duid == Nid::DUID_LDU1) {
                // The link control carries the call's addresses: the
                // decision taken here holds for the LDU2s that follow.
                if (rxData.decodeLDU1(txUnit,
                                      demodulator.getFrameSoft().data())) {
                    status->P25_SrcId = rxData.getSrcId();
                    status->P25_DstId = rxData.getDstId();
                    status->p25RxGroupCall =
                        (rxData.getLCF() == P25_LCF_GROUP) ? 1 : 0;
                    status->p25RxEmergency = rxData.getEmergency() ? 1 : 0;
                    callForUs = callAccepted(status);
                }
            } else {
                rxData.decodeLDU2(txUnit, demodulator.getFrameSoft().data());
                reportEncryption(status);
            }

            dataValid = true;
            status->lsfOk = true;

            // Audio only for calls addressed to us; a call entered on an
            // LDU2 stays muted until its LDU1 tells who it is for.
            // Encrypted voice is never played: it may not be decrypted on
            // amateur radio, and decoded as clear it is loud noise. A call
            // entered late stays muted until an LDU2 gives its ALGID.
            if ((callForUs == false) || (rxData.isClear() == false)) {
                stopRxAudio();
                break;
            }

            uint8_t pthSts = audioPath_getStatus(rxAudioPath);
            if (pthSts == PATH_CLOSED) {
                rxAudioPath = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_RX);
                pthSts = audioPath_getStatus(rxAudioPath);
            }

            if (pthSts == PATH_OPEN) {
                if (AudioCodec::running() == false)
                    AudioCodec::startDecode(rxAudioPath);

                uint8_t imbe[AudioCodec::FRAME_BYTES];
                if (voiceErrs <= VOICE_ERASURE_THRESHOLD) {
                    for (unsigned n = 0; n < IMBE_PER_LDU; n++) {
                        audio.decode(txUnit, imbe, n);
                        AudioCodec::pushFrame(imbe, false);
                        if (n == IMBE_PER_LDU - 1) {
                            memcpy(lastGoodFrame, imbe,
                                   AudioCodec::FRAME_BYTES);
                            lastGoodValid = true;
                        }
                    }
                    erasureStep = 0;
                } else {
                    // Frame erasure: a unit whose voice FEC needed this
                    // many corrections decodes to loud garbage. Repeat
                    // the last good frame with the gain halved every
                    // frame - the ramp prevents both the pop of an
                    // abrupt cut and the ring-up of a frozen frame -
                    // then continue with silence frames, keeping the
                    // queue fed so the playback timing is unaffected.
                    static const uint8_t quiet[AudioCodec::FRAME_BYTES] = {
                        0x04, 0x0C, 0xFD, 0x7B, 0xFB, 0x7D,
                        0xF2, 0x7B, 0x3D, 0x9E, 0x45
                    };
                    for (unsigned n = 0; n < IMBE_PER_LDU; n++) {
                        if (lastGoodValid && erasureStep < ERASURE_GAIN_N) {
                            AudioCodec::pushFrame(lastGoodFrame, false,
                                                  ERASURE_GAIN[erasureStep]);
                            erasureStep += 1;
                        } else {
                            AudioCodec::pushFrame(quiet, false);
                        }
                    }
                }
            }
        } break;

        case Nid::DUID_TDU:
        case Nid::DUID_TDULC:
            // End of the call
            stopRxAudio();
            dataValid = false;
            status->lsfOk = false;
            rxData.reset();
            callForUs = false;
            reportEncryption(status);
            break;

        case Nid::DUID_PDU:
            if (PACKET_DATA)
                handlePdu(status);
            break;

        default:
            break;
    }
}

bool OpMode_P25::callAccepted(const rtxStatus_t *const status)
{
    // Destination check disabled: every call is played, like M17 with the
    // CAN check off.
    if (status->p25DstCheck == 0)
        return true;

    uint32_t dst = rxData.getDstId();

    if (rxData.getLCF() == P25_LCF_PRIVATE)
        return (dst == status->p25SrcId);

    return (dst == status->p25DstId) || (dst == TGID_ALL_CALL);
}

void OpMode_P25::reportEncryption(rtxStatus_t *const status)
{
    status->p25RxAlgId = rxData.getAlgId();
    status->p25RxEncrypted = rxData.isEncrypted() ? 1 : 0;
}

void OpMode_P25::stopRxAudio()
{
    if (rxAudioPath < 0)
        return;

    AudioCodec::stop(rxAudioPath);
    audioPath_release(rxAudioPath);
    rxAudioPath = -1;
}

void OpMode_P25::sendVoiceUnit(const bool ldu2)
{
    memset(txUnit, 0x00, sizeof(txUnit));
    addSyncAndNid(txUnit, ldu2 ? Nid::DUID_LDU2 : Nid::DUID_LDU1, txNac);

    if (ldu2)
        txData.encodeLDU2(txUnit);
    else
        txData.encodeLDU1(txUnit);

    // Nine 20 ms IMBE frames; silence if the codec has nothing (path lost)
    static const uint8_t silence[AudioCodec::FRAME_BYTES] = {
        0x04, 0x0C, 0xFD, 0x7B, 0xFB, 0x7D, 0xF2, 0x7B, 0x3D, 0x9E, 0x45
    };
    for (unsigned n = 0; n < IMBE_PER_LDU; n++) {
        uint8_t imbe[AudioCodec::FRAME_BYTES];
        if (AudioCodec::popFrame(imbe, true) != 0)
            memcpy(imbe, silence, sizeof(imbe));
        audio.encode(txUnit, imbe, n);
    }

    lsd.encode(txUnit);
    addStatusSymbols(txUnit, P25_LDU_FRAME_LENGTH_BITS, txStatusSymbol);
    modulator.sendFrame(txUnit, P25_LDU_FRAME_LENGTH_BYTES);
}

void OpMode_P25::sendConfiguredPreamble()
{
    // Preamble pattern, from the tuning
    switch (modemTuning.preamble) {
        case PREAMBLE_EFJ_SHORT:
            modulator.sendPreamble(Modulator::PREAMBLE_EFJ, 1, 144 * 4);
            break;
        case PREAMBLE_EFJ_LONG:
            modulator.sendPreamble(Modulator::PREAMBLE_EFJ, 1, 255 * 4);
            break;
        case PREAMBLE_KENWOOD_SHORT:
        default:
            modulator.sendPreamble(Modulator::PREAMBLE_KENWOOD, 4, 144 * 4);
            break;
        case PREAMBLE_KENWOOD_LONG:
            modulator.sendPreamble(Modulator::PREAMBLE_KENWOOD, 4, 255 * 4);
            break;
        case PREAMBLE_TIA_SHORT:
            modulator.sendPreamble(Modulator::PREAMBLE_TIA, 2, 144 * 4);
            break;
        case PREAMBLE_TIA_LONG:
            modulator.sendPreamble(Modulator::PREAMBLE_TIA, 2, 255 * 4);
            break;
    }
}

void OpMode_P25::setTxChannel(const rtxStatus_t *const status)
{
    // A subscriber never transmits the NACs $F7E and $F7F, reserved to
    // receivers; with "receive any" it sends the default $293
    // (TIA-102.BAAD-B 2.5, page 10).
    txNac = status->p25Nac;
    if ((txNac == NAC_ANY) || (txNac == NAC_REPEAT_ANY))
        txNac = NAC_DEFAULT;

    // Status symbols: "unknown, talk-around" on a simplex channel,
    // "unknown, inbound" towards a repeater, which listens on another
    // frequency (TIA-102.BAAA-B 7.4, table 16, page 43).
    if (status->txFrequency == status->rxFrequency)
        txStatusSymbol = STATUS_TALKAROUND;
    else
        txStatusSymbol = STATUS_INBOUND;
}

void OpMode_P25::txState(rtxStatus_t *const status)
{
    if (startTx) {
        startTx = false;

        txAudioPath = audioPath_request(SOURCE_MIC, SINK_MCU, PRIO_TX);
        AudioCodec::startEncode(txAudioPath);
        radio_enableTx();

        setTxChannel(status);

        // Group voice call: an individual call to a talkgroup ID is shown
        // as such by factory radios and their screening mutes the audio.
        txData.reset();
        txData.setLCF(P25_LCF_GROUP);
        txData.setSrcId(status->p25SrcId);
        txData.setDstId(status->p25DstId);
        lsd.setLSD1(0x00);
        lsd.setLSD2(0x00);

        modulator.invertPhase(invertTxPhase);
        modulator.setLevel(modemTuning.txLevel * LEVEL_COUNTS_PER_STEP);
        if (modulator.start() == false) {
            // Baseband output not available: do not key a dead carrier.
            AudioCodec::stop(txAudioPath);
            audioPath_release(txAudioPath);
            txAudioPath = -1;
            startRx = true;
            status->opStatus = OFF;
            return;
        }

        sendConfiguredPreamble();

        // Header data unit
        memset(txUnit, 0x00, sizeof(txUnit));
        addSyncAndNid(txUnit, Nid::DUID_HDU, txNac);
        txData.encodeHeader(txUnit);
        addStatusSymbols(txUnit, P25_HDR_FRAME_LENGTH_BITS, txStatusSymbol);
        modulator.sendFrame(txUnit, P25_HDR_FRAME_LENGTH_BYTES);

        ldu2Next = false;
    }

    // One voice unit per call: the codec paces us at 180 ms per unit.
    sendVoiceUnit(ldu2Next);
    ldu2Next = !ldu2Next;

    if (rtx_pttActive() == false) {
        // Complete the LDU pair, then terminate the call
        if (ldu2Next) {
            sendVoiceUnit(true);
            ldu2Next = false;
        }

        memset(txUnit, 0x00, sizeof(txUnit));
        addSyncAndNid(txUnit, Nid::DUID_TDU, txNac);
        addStatusSymbols(txUnit, P25_TERM_FRAME_LENGTH_BITS, txStatusSymbol);
        modulator.sendFrame(txUnit, P25_TERM_FRAME_LENGTH_BYTES);
        modulator.stop();

        AudioCodec::stop(txAudioPath);
        audioPath_release(txAudioPath);
        txAudioPath = -1;

        startRx = true;
        status->opStatus = OFF;
    }
}

int OpMode_P25::addPacketRx(struct pktDesc *packet)
{
    if (!PACKET_DATA)
        return -ENOTSUP;

    if ((packet == nullptr) || (packet->buffer == NULL)
        || (packet->size <= P25_PKT_HEADER))
        return -EINVAL;

    int ret = rxPktQueue.tryPush(packet);
    if (ret != 0)
        return -EAGAIN;
    return 0;
}

int OpMode_P25::addPacketTx(struct pktDesc *packet)
{
    if (!PACKET_DATA)
        return -ENOTSUP;

    if ((packet == nullptr) || (packet->buffer == NULL)
        || (packet->size <= P25_PKT_HEADER))
        return -EINVAL;

    struct pktDesc *expected = nullptr;
    if (!currTxPkt.compare_exchange_strong(expected, packet,
                                           std::memory_order_acq_rel,
                                           std::memory_order_relaxed))
        return -EBUSY;
    return 0;
}

void OpMode_P25::cancelPackets()
{
    struct pktDesc *pkt;

    setPktError(currRxPkt, -ECANCELED);
    currRxPkt = nullptr;

    int ret;
    do {
        ret = rxPktQueue.tryPop(pkt);
        if (ret == 0)
            setPktError(pkt, -ECANCELED);
    } while (ret != -EAGAIN);

    pkt = currTxPkt.exchange(nullptr, std::memory_order_acq_rel);
    setPktError(pkt, -ECANCELED);
}

void OpMode_P25::txPacketState(rtxStatus_t *const status)
{
    struct pktDesc *pkt = currTxPkt.load(std::memory_order_acquire);
    if (pkt == nullptr) {
        // Cancelled between the dispatch and here.
        startRx = true;
        status->opStatus = OFF;
        return;
    }

    struct p25Packet *packet = static_cast<struct p25Packet *>(pkt->buffer);
    const size_t payloadLen = pkt->size - P25_PKT_HEADER;

    // Phase 0: frame the packet, key up and emit the whole unit. The
    // modulator's chunk synchronisation paces the send; one update call
    // carries the whole transmission (up to ~450 ms at the largest packet
    // the inbox holds).
    uint32_t srcId = 0;
    uint32_t dstId = 0;
    if ((payloadLen == 0) || !parseId(packet->src, srcId)
        || !parseId(packet->dst, dstId)
        || !pktFramer.init(packet->payload, payloadLen, srcId, dstId)) {
        setPktError(pkt, -EINVAL);
        currTxPkt.store(nullptr, std::memory_order_release);
        startRx = true;
        status->opStatus = OFF;
        return;
    }

    // Raw unit: FS, NID, every 98-dibit block trellised into its slots,
    // status dibits every 72 bits.
    const size_t totalBlocks = pktFramer.totalBlocks();
    const size_t unitLen = pduUnitBytes(totalBlocks);
    pktUnit.assign(unitLen, 0);
    setTxChannel(status);
    addSyncAndNid(pktUnit.data(), Nid::DUID_PDU, txNac);
    addStatusSymbols(pktUnit.data(), unitLen * 8, txStatusSymbol);

    uint8_t block[12];
    uint8_t coded[PDU_CODED_BYTES];
    for (size_t i = 0; i < totalBlocks; i++) {
        pktFramer.nextBlock(block);
        Trellis::encode(block, coded);
        pduSpreadBlock(pktUnit.data(), i, coded);
    }

    radio_enableTx();
    modulator.invertPhase(invertTxPhase);
    modulator.setLevel(modemTuning.txLevel * LEVEL_COUNTS_PER_STEP);
    if (modulator.start() == false) {
        // Baseband output not available: do not key a dead carrier.
        setPktError(pkt, -EIO);
        currTxPkt.store(nullptr, std::memory_order_release);
        startRx = true;
        status->opStatus = OFF;
        return;
    }
    sendConfiguredPreamble();
    // Unconfirmed packet-mode PDUs have no link-layer retry (unlike M17
    // BLAH): a single corrupted dibit anywhere kills the whole-packet CRC.
    // Repeat the unit as the standard-convention retransmission; the
    // receiver keeps the first copy that passes CRC and drops the rest.
    for (int copy = 0; copy < 3; copy++)
        modulator.sendFrame(pktUnit.data(), unitLen);
    modulator.stop();

    pkt->res = (ssize_t)payloadLen;
    pkt->status = PKT_STATUS_DONE;
    currTxPkt.store(nullptr, std::memory_order_release);

    startRx = true;
    status->opStatus = OFF;
}

void OpMode_P25::handlePdu(rtxStatus_t *const status)
{
    const uint8_t *unit = demodulator.getRawUnit();

    // Header block first: the destination decides whether a receive
    // descriptor gets spent on this packet. (NAC screening was applied by
    // handleUnit before the switch.)
    const uint8_t *soft = demodulator.getRawPduSoft();
    uint8_t coded[PDU_CODED_BYTES];
    uint8_t softBlock[Trellis::BLOCK_BITS];
    uint8_t info[PDU_INFO_BYTES];
    pduCollectBlock(unit, 0, coded);
    pduCollectSoft(soft, 0, softBlock);
    Trellis::decode(coded, softBlock, info);

    PduHeader hdr;
    if (!PduHeader::decode(info, hdr) || hdr.confirmed() || (hdr.btf == 0))
        return;

    // A structurally valid unit came in: light the data LED exactly as the
    // voice path does at the HDU. On the bench this is the difference
    // between "never locked" and "locked but the packet went nowhere".
    dataValid = true;

    if ((hdr.llid != status->p25SrcId) && (hdr.llid != P25_BROADCAST_LLID))
        return;

    if (currRxPkt == nullptr) {
        if (rxPktQueue.tryPop(currRxPkt) != 0)
            return; // no consumer armed: drop silently

        struct p25Packet *packet =
            static_cast<struct p25Packet *>(currRxPkt->buffer);
        size_t capacity = currRxPkt->size - P25_PKT_HEADER;
        if (capacity > P25_MAX_PACKET_DATA)
            capacity = P25_MAX_PACKET_DATA;
        if (pktDeframer.init(packet->payload, capacity) != 0) {
            setPktError(currRxPkt, -EINVAL);
            currRxPkt = nullptr;
            return;
        }
    }

    const size_t blocks = hdr.unitBlocks();
    struct p25Packet *packet =
        static_cast<struct p25Packet *>(currRxPkt->buffer);

    for (size_t i = 0; i < blocks; i++) {
        pduCollectBlock(unit, i, coded);
        pduCollectSoft(soft, i, softBlock);
        Trellis::decode(coded, softBlock, info);

        auto result = pktDeframer.pushBlock(info);
        if (result == DeframerResult::COMPLETE) {
            if ((pktDeframer.packetCrc() == lastRxPktCrc)
                && (pktDeframer.sourceId() == lastRxPktSrc)) {
                // A later copy of a packet already stored from this burst:
                // consume the descriptor silently.
                setPktError(currRxPkt, -EALREADY);
                currRxPkt = nullptr;
                return;
            }
            lastRxPktCrc = pktDeframer.packetCrc();
            lastRxPktSrc = pktDeframer.sourceId();
            snprintf(packet->src, sizeof(packet->src), "%lu",
                     static_cast<unsigned long>(pktDeframer.sourceId()));
            snprintf(packet->dst, sizeof(packet->dst), "%lu",
                     static_cast<unsigned long>(pktDeframer.destId()));
            currRxPkt->res = (ssize_t)pktDeframer.length();
            currRxPkt->status = PKT_STATUS_DONE;
            currRxPkt = nullptr;
            return;
        }
        if (result != DeframerResult::IN_PROGRESS) {
            setPktError(currRxPkt, -EIO);
            currRxPkt = nullptr;
            return;
        }
    }

    // The unit ended without the deframer completing: truncated stream.
    setPktError(currRxPkt, -EPROTO);
    currRxPkt = nullptr;
}

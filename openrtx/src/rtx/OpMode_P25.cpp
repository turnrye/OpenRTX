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
#include "core/vocoder.h"
#include "protocols/P25/modem/Nid.hpp"
#include "protocols/P25/modem/DataUnit.hpp"
#include "protocols/P25/modem/Trellis.hpp"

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

static_assert(ImbeConcealment::CODEWORDS == CAMBEFEC::IMBE_CODEWORDS,
              "IMBE codeword count mismatch");
// The IMBE frames of the vocoder interface (VOCODER_IMBE)
static constexpr size_t IMBE_BYTES = ImbeConcealment::FRAME_BYTES;
static_assert(IMBE_BYTES <= VOCODER_MAX_FRAME_BYTES, "IMBE frame too long");

OpMode_P25::RxAudioStats rxStats;
OpMode_P25::RxUnitStats rxUnits;

#ifdef CONFIG_CAT_DEBUG
// Coded bits of an IMBE voice frame, the size of IMBE_INTERLEAVE
static constexpr uint32_t IMBE_CODED_BITS = 144;

/**
 * Count the bits the voice FEC corrected in the frames of an LDU.
 *
 * @param errors: bits corrected in each codeword of each frame.
 */
static void countVoiceErrors(const uint8_t (*errors)[CAMBEFEC::IMBE_CODEWORDS])
{
    for (size_t frame = 0; frame < CP25Audio::IMBE_FRAMES; frame++) {
        for (size_t cw = 0; cw < CAMBEFEC::IMBE_CODEWORDS; cw++)
            rxUnits.voiceErrors += errors[frame][cw];
    }

    rxUnits.voiceBits += CP25Audio::IMBE_FRAMES * IMBE_CODED_BITS;
}
#endif

/// A low-level IMBE frame, sent or played when there is no voice.
constexpr uint8_t QUIET_FRAME[IMBE_BYTES] = {
    0x04, 0x0C, 0xFD, 0x7B, 0xFB, 0x7D, 0xF2, 0x7B, 0x3D, 0x9E, 0x45,
};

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
    rxAudioPath(-1), txAudioPath(-1),
    txStatusSymbol(InboundStatus::UNKNOWN_TALKAROUND),
    rxModulation(Demodulator::Modulation::C4FM), callRx(), callRxSrc(0),
    currRxPkt(nullptr)
{
}

OpMode_P25::~OpMode_P25()
{
    // Not disable(): the rtx disables the mode in use, and the codec this
    // mode sets up must be released once only
}

const OpMode_P25::Tuning &OpMode_P25::tuning()
{
    return modemTuning;
}

void OpMode_P25::setTuning(const Tuning &tuning)
{
    modemTuning = tuning;
}

struct rxPath OpMode_P25::rxPath()
{
    const struct Modem::modemProfile &profile = P25::Demodulator::profile();
    struct rxPath path;

    path.ifBandwidth = static_cast<uint16_t>(profile.ifBandwidth);
    path.deviation = static_cast<uint16_t>(profile.deviation);

    return path;
}

void OpMode_P25::enable()
{
    // Without an IMBE codec the mode runs mute: calls, IDs and data only
    vocoder_init(vocoder_provider(VOCODER_IMBE));
    symbols.attach(demodulator, modulator, P25::Demodulator::profile());
    modulator.init();
    demodulator.init();

    locked = false;
    dataValid = false;
    startRx = true;
    startTx = false;
    txRefused = false;
    callRx.active = 0;
    inbound.reset();
    trunk.reset();
    controlFrequency = 0;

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
    callRx.active = 0;

    if (rejectTone) {
        tones_stop();
        rejectTone = false;
    }

    cancelPackets();
    stopRxAudio();
    vocoder_stop(txAudioPath);
    audioPath_release(txAudioPath);
    txAudioPath = -1;

    modulator.terminate();
    demodulator.terminate();
    symbols.detach(modulator);
    vocoder_terminate();

    platform_ledOff(GREEN);
    platform_ledOff(RED);
    radio_disableRtx();
}

void OpMode_P25::update(rtxStatus_t *const status, const bool newCfg)
{
    configureTrunk(status, newCfg);

    // The monitor switch can change at any time, not only with the config
    configureSquelch(status);
    configureModulation(status);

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

    // Written on every update, as a new configuration overwrites the status
    status->callRx = callRx;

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
        if (status->txDisable || trunking(status)) {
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
        rxStats.locks += 1;
        if (rxAudioPath >= 0)
            rxStats.stopLock += 1;

        // A new transmission opens its own audio path: end a held one
        stopRxAudio();

        rxData.reset();
        callForUs = false;
        reportEncryption(status);
        status->p25RxEmergency = 0;
    }

    if ((lock == false) && locked)
        rxStats.unlocks += 1;

    locked = lock;

    if (newUnit)
        handleUnit(status);

    followTrunk(status);
    if (newUnit)
        reportTrunk(status);

    // Lock lost, for whatever cause: invalidate the call data. Keep the
    // codec and the speaker path until the queued audio played out,
    // unless leaving RX: the last frames of the transmission are usually
    // still in the queue when the lock drops.
    if (locked == false) {
        if ((status->opStatus != RX) || vocoder_queueEmpty(rxAudioPath)) {
            if (rxAudioPath >= 0)
                rxStats.stopUnlock += 1;
            stopRxAudio();
        }

        dataValid = false;
        status->lsfOk = false;
        callRx.active = 0;
    }

    // Keep receiving while the PTT cannot key up. Packet data is always
    // polite: it waits here for the repeater's inbound channel to be idle
    // (TIA-102.BAAD-B 2.6).
    const bool pktPending = (currTxPkt.load(std::memory_order_acquire)
                             != nullptr);
    if (pttAsksTx(status) || (pktPending && (channelBusy(status) == false))) {
        demodulator.stopBasebandSampling();
        stopRxAudio();
        locked = false;
        dataValid = false;
        status->lsfOk = false;
        callRx.active = 0;
        status->opStatus = OFF;
    }
}

bool OpMode_P25::pttAsksTx(const rtxStatus_t *const status)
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

/*
 * The talk reject tone: a steady 605 Hz, for as long as the PTT stays down
 * after a refused key-up, a minute at most.
 */
static const struct rtttl_note TALK_REJECT_TONE[] = { { 605, 60000 } };

bool OpMode_P25::refuseTx(const rtxStatus_t *const status)
{
    const bool unitValid = (status->p25SrcId != 0)
                        && (status->p25SrcId <= P25_UNIT_ID_MAX);
    bool unitToUnit;
    const uint32_t dst = txDestination(status, unitToUnit);
    const uint32_t dstMax = unitToUnit ? P25_UNIT_ID_MAX : P25_TALKGROUP_MAX;
    const bool dstValid = (dst != 0) && (dst <= dstMax);
    if (unitValid && dstValid && (channelBusy(status) == false)
        && (trunking(status) == false))
        return false;

    txRefused = true;
    rejectTone = tones_playNotes(TALK_REJECT_TONE, 1);
    return true;
}

uint32_t OpMode_P25::txDestination(const rtxStatus_t *const status,
                                   bool &unitToUnit)
{
    if (status->callActive == 0) {
        unitToUnit = false;
        return status->p25DstId;
    }

    uint32_t peer = 0;
    unitToUnit = true;
    if (parseId(status->callPeer, peer) == false)
        return 0;

    return peer;
}

void OpMode_P25::noteDirectedCall(const uint32_t unitId)
{
    const bool toUs = (rxData.getLCF() == P25_LCF_PRIVATE) && (unitId != 0)
                   && (rxData.getDstId() == unitId);
    if (toUs == false) {
        callRx.active = 0;
        return;
    }

    const uint32_t src = rxData.getSrcId();
    if ((callRx.active == 0) || (src != callRxSrc))
        callRx.seq += 1;

    callRxSrc = src;
    // A unit ID is 24 bits: eight figures at most
    snprintf(callRx.peer, sizeof(callRx.peer), "%lu",
             static_cast<unsigned long>(src & 0xFFFFFFu));
    callRx.active = 1;
}

bool OpMode_P25::talkaround(const rtxStatus_t *const status)
{
    return status->txFrequency == status->rxFrequency;
}

bool OpMode_P25::channelBusy(const rtxStatus_t *const status)
{
    if (talkaround(status))
        return false;

    return inbound.busy(static_cast<uint32_t>(getTick()));
}

void OpMode_P25::handleUnit(rtxStatus_t *const status)
{
    const frame_t &unit = demodulator.getFrame();
    uint8_t duid = demodulator.getDuid();
    uint16_t nac = demodulator.getNac();
#ifdef CONFIG_CAT_DEBUG
    rxUnits.units += 1;
    rxUnits.lastNac = nac;
#endif

    // The repeater's inbound channel is busy whatever NAC its traffic
    // carries: keying up would collide with it all the same.
    inbound.update(demodulator.getRawUnit(), demodulator.getFrameLength() * 8,
                   static_cast<uint32_t>(getTick()));

    // NAC screening
    if (squelch.nacPasses(nac) == false) {
#ifdef CONFIG_CAT_DEBUG
        rxUnits.nacRejected += 1;
#endif
        return;
    }

    status->p25RxNac = nac;
    trunkVoiceUnit(duid);

    switch (duid) {
        case Nid::DUID_HDU:
            rxData.reset();
            callForUs = false;
            rxData.decodeHeader(unit.data());
            reportEncryption(status);
            trunkCallData(duid);
            break;

        case Nid::DUID_LDU1:
        case Nid::DUID_LDU2: {
            // Working copy: the FEC repair modifies the unit in place and
            // counts the bits it corrected in every voice codeword.
            memcpy(txUnit, unit.data(), 216);
            uint8_t voiceErrs[CP25Audio::IMBE_FRAMES][CAMBEFEC::IMBE_CODEWORDS];
            audio.process(txUnit, demodulator.getFrameSoft().data(), voiceErrs);
#ifdef CONFIG_CAT_DEBUG
            countVoiceErrors(voiceErrs);
#endif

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
                    const bool unitToUnit = (rxData.getLCF()
                                             == P25_LCF_PRIVATE);
                    callForUs = squelch.callPasses(
                        unitToUnit, rxData.getDstId(), rxData.getEmergency());
                    noteDirectedCall(status->p25SrcId);
                }
            } else {
                rxData.decodeLDU2(txUnit, demodulator.getFrameSoft().data());
                reportEncryption(status);
            }

            trunkCallData(duid);

            dataValid = true;
            status->lsfOk = true;

            // Audio only for calls addressed to us; a call entered on an
            // LDU2 stays muted until its LDU1 tells who it is for.
            // Encrypted voice is never played: it may not be decrypted on
            // amateur radio, and decoded as clear it is loud noise. A call
            // entered late stays muted until an LDU2 gives its ALGID.
            const bool clear = rxData.isClear()
                            || (trunk.clearTrusted()
                                && (rxData.isEncrypted() == false));
            if ((callForUs == false) || (clear == false)) {
                if ((rxAudioPath >= 0) && (callForUs == false))
                    rxStats.stopNotUs += 1;
                else if (rxAudioPath >= 0)
                    rxStats.stopNotClr += 1;
                stopRxAudio();
                break;
            }

            uint8_t pthSts = audioPath_getStatus(rxAudioPath);
            if (pthSts == PATH_CLOSED) {
                rxAudioPath = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_RX);
                pthSts = audioPath_getStatus(rxAudioPath);
            }

            if (pthSts == PATH_OPEN) {
                if (vocoder_running() == false) {
                    vocoder_startDecode(rxAudioPath);
                    concealment.reset();
                }

                for (size_t n = 0; n < CP25Audio::IMBE_FRAMES; n++)
                    playVoiceFrame(n, voiceErrs[n]);
            }
        } break;

        case Nid::DUID_TDU:
        case Nid::DUID_TDULC:
            // End of the call
            if (rxAudioPath >= 0)
                rxStats.stopEnd += 1;
            stopRxAudio();
            dataValid = false;
            status->lsfOk = false;
            rxData.reset();
            callForUs = false;
            callRx.active = 0;
            reportEncryption(status);
            break;

        case Nid::DUID_PDU:
            if (PACKET_DATA)
                handlePdu(status);
            break;

        case Nid::DUID_TSDU:
#ifdef CONFIG_CAT_DEBUG
            rxUnits.tsdu += 1;
#endif
            handleTsdu();
            break;

        default:
            break;
    }
}

void OpMode_P25::handleTsdu()
{
    // The demodulator framed the unit block by block, checking each CRC:
    // every block it holds is valid, the last one flagged.
    const uint8_t *unit = demodulator.getRawUnit();
    const size_t bytes = demodulator.getFrameLength();
    const uint32_t now = static_cast<uint32_t>(getTick());

    for (size_t i = 0; i < DataUnit::MAX_TSBK; i++) {
        if ((DataUnit::symbols(i + 1) / 4) > bytes)
            break;

        uint8_t block[Trellis::DATA_BYTES];
        if (DataUnit::readBlock(unit, i, block) == false) {
#ifdef CONFIG_CAT_DEBUG
            if (i == 0)
                rxUnits.noBlock += 1;
#endif
            break;
        }

#ifdef CONFIG_CAT_DEBUG
        rxUnits.blocks += 1;
#endif
        trunk.controlBlock(block, demodulator.getNac(), now);
        if (DataUnit::lastBlock(block))
            break;
    }
}

void OpMode_P25::reportTrunk(rtxStatus_t *const status)
{
    const SiteInfo &site = trunk.site();
    const TrunkTracker::Call &grant = trunk.lastGrant();
    const TrunkTracker::Counters &counters = trunk.counters();
    auto &t = status->p25Trunk;

    t.wacn = site.wacn;
    t.sysId = site.sysId;
    t.nac = site.nac;
    t.rfss = site.rfss;
    t.site = site.site;
    t.siteValid = (site.networkKnown && site.siteKnown) ? 1 : 0;
    t.idens = static_cast<uint8_t>(trunk.plan().count());
    t.alternates = site.alternateCount;
    t.freqOffset = demodulator.frequencyOffset();

    t.blocks = counters.blocks;
    t.grants = counters.grants;
    t.grantTarget = grant.target;
    t.grantSource = grant.source;
    t.grantFrequency = grant.frequency;
    t.grantGroup = grant.group ? 1 : 0;
    t.grantCrypt = grant.options.encrypted;

    t.follow = static_cast<uint8_t>(trunk.state());
    t.follows = static_cast<uint16_t>(counters.follows);
    t.acquired = static_cast<uint16_t>(counters.acquired);
    t.timeouts = static_cast<uint16_t>(counters.timeouts);
    t.terminated = static_cast<uint16_t>(counters.terminated);
    t.lost = static_cast<uint16_t>(counters.lost);
    t.overs = static_cast<uint16_t>(counters.overs);
    t.preempted = static_cast<uint16_t>(counters.preempted);
    t.encrypted = static_cast<uint16_t>(counters.encrypted);

    // The day of the week is left out, as the GPS leaves it
    t.timeSeq = static_cast<uint8_t>(counters.syncs);
    t.timeValid = site.time.valid ? 1 : 0;
    if (site.time.valid) {
        t.time.year = static_cast<uint8_t>(site.time.year % 100);
        t.time.month = static_cast<int8_t>(site.time.month);
        t.time.date = static_cast<int8_t>(site.time.day);
        t.time.day = 0;
        t.time.hour = static_cast<int8_t>(site.time.hour);
        t.time.minute = static_cast<int8_t>(site.time.minute);
        t.time.second = static_cast<int8_t>(site.time.second);
    }
}

void OpMode_P25::configureTrunk(rtxStatus_t *const status, const bool newCfg)
{
    // A new channel: what the demodulator learned is the old one's
    if (newCfg && (controlFrequency != 0)
        && (status->rxFrequency != controlFrequency))
        demodulator.reset();

    if (newCfg || (controlFrequency == 0))
        controlFrequency = status->rxFrequency;

    TrunkTracker::Config cfg;
    cfg.control = controlFrequency;
    cfg.talkgroup = status->p25DstId;
    cfg.unit = status->p25SrcId;
    cfg.follow = (status->p25Trunking == P25_TRUNK_FOLLOW);
    if (rtx_monitorActive())
        cfg.policy = TrunkTracker::Policy::MONITOR;
    else if (status->p25DstCheck)
        cfg.policy = TrunkTracker::Policy::SELECTIVE;
    else
        cfg.policy = TrunkTracker::Policy::NORMAL;

    trunk.configure(cfg);

    // The configuration retuned the radio to the control channel
    if (newCfg && (trunk.state() != TrunkTracker::State::CONTROL)) {
        status->rxFrequency = trunk.call().frequency;
        radio_updateConfiguration();
        demodulator.reset();
    }
}

void OpMode_P25::followTrunk(rtxStatus_t *const status)
{
    trunk.tick(static_cast<uint32_t>(getTick()));

    freq_t frequency;
    if (trunk.retune(frequency) == false)
        return;

    status->rxFrequency = frequency;
    radio_updateConfiguration();

    // Nothing the demodulator learned may outlive the channel it was
    // learned on, the lock and the levels least of all: the retune
    // contract of Modem::Demodulator.
    demodulator.reset();

    // What was received belongs to the channel left
    stopRxAudio();
    rxData.reset();
    callForUs = false;
    dataValid = false;
    status->lsfOk = false;
    reportEncryption(status);
    reportTrunk(status);
}

void OpMode_P25::trunkVoiceUnit(const uint8_t duid)
{
    if (trunk.state() == TrunkTracker::State::CONTROL)
        return;

    const uint32_t now = static_cast<uint32_t>(getTick());
    trunk.voiceUnit(duid, now);
    if (duid != Nid::DUID_TDULC)
        return;

    uint8_t octets[LinkControl::BYTES];
    LinkControl lc;
    if (LinkControl::fromTdulc(demodulator.getFrame().data(), octets)
        && lc.decode(octets))
        trunk.linkControl(lc, now);
}

void OpMode_P25::trunkCallData(const uint8_t duid)
{
    if (trunk.state() == TrunkTracker::State::CONTROL)
        return;

    const uint32_t now = static_cast<uint32_t>(getTick());
    if (rxData.isEncrypted())
        trunk.voiceEncrypted(now);

    uint8_t octets[LinkControl::BYTES];
    LinkControl lc;
    if ((duid == Nid::DUID_LDU1) && rxData.getLinkControl(octets)
        && lc.decode(octets))
        trunk.linkControl(lc, now);
}

bool OpMode_P25::trunking(const rtxStatus_t *const status)
{
    return status->p25Trunking != P25_TRUNK_OFF;
}

void OpMode_P25::getRxAudioStats(RxAudioStats &stats)
{
    stats = rxStats;
}

void OpMode_P25::getRxUnitStats(RxUnitStats &stats)
{
    stats = rxUnits;
}

void OpMode_P25::configureSquelch(const rtxStatus_t *const status)
{
    P25Squelch::Mode mode = P25Squelch::MODE_NORMAL;
    if (rtx_monitorActive())
        mode = P25Squelch::MODE_MONITOR;
    else if (status->callActive)
        mode = P25Squelch::MODE_PRIVATE;
    else if (status->p25DstCheck)
        mode = P25Squelch::MODE_SELECTIVE;

    squelch.configure(mode, status->p25Nac, status->p25SrcId, status->p25DstId);
}

void OpMode_P25::configureModulation(const rtxStatus_t *const status)
{
    Demodulator::Modulation modulation = Demodulator::Modulation::C4FM;
    if (status->p25Mod == P25_MOD_CQPSK)
        modulation = Demodulator::Modulation::CQPSK;

    // Changing it drops the lock: only on a real change
    if (modulation == rxModulation)
        return;

    rxModulation = modulation;
    demodulator.setModulation(modulation);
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

    vocoder_stop(rxAudioPath);
    audioPath_release(rxAudioPath);
    rxAudioPath = -1;
}

void OpMode_P25::playVoiceFrame(const size_t n, const uint8_t *errors)
{
    uint8_t imbe[IMBE_BYTES];
    audio.decode(txUnit, imbe, n);

    switch (concealment.update(imbe, errors)) {
        case ImbeConcealment::Action::PLAY:
            rxStats.lduPlayed += 1;
            memcpy(lastVoiceFrame, imbe, sizeof(lastVoiceFrame));
            vocoder_pushFrame(imbe, false, 100);
            break;

        case ImbeConcealment::Action::REPEAT:
            rxStats.lduErased += 1;
            // Resending the last played bits repeats its model parameters
            // the way the vocoder's own repeat on an invalid b0 does.
            vocoder_pushFrame(lastVoiceFrame, false, 100);
            break;

        case ImbeConcealment::Action::MUTE:
            rxStats.lduErased += 1;
            // A quiet frame rather than none keeps the playback timing.
            vocoder_pushFrame(QUIET_FRAME, false, 100);
            break;
    }
}

void OpMode_P25::sendVoiceUnit(const bool ldu2)
{
    memset(txUnit, 0x00, sizeof(txUnit));
    addSyncAndNid(txUnit, ldu2 ? Nid::DUID_LDU2 : Nid::DUID_LDU1, txNac);

    if (ldu2)
        txData.encodeLDU2(txUnit);
    else
        txData.encodeLDU1(txUnit);

    // Nine 20 ms IMBE frames; quiet if the codec has nothing (path lost)
    for (unsigned n = 0; n < CP25Audio::IMBE_FRAMES; n++) {
        uint8_t imbe[IMBE_BYTES];
        if (vocoder_popFrame(imbe, true) != 0)
            memcpy(imbe, QUIET_FRAME, sizeof(imbe));
        audio.encode(txUnit, imbe, n);
    }

    lsd.encode(txUnit);
    InboundStatus::fill(txUnit, P25_LDU_FRAME_LENGTH_BITS, txStatusSymbol);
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
    if ((txNac == P25Squelch::NAC_ANY) || (txNac == NAC_REPEAT_ANY))
        txNac = NAC_DEFAULT;

    // Status symbols: "unknown, talk-around" on a simplex channel,
    // "unknown, inbound" towards a repeater, which listens on another
    // frequency (TIA-102.BAAA-B 7.4, table 16, page 43).
    if (talkaround(status))
        txStatusSymbol = InboundStatus::UNKNOWN_TALKAROUND;
    else
        txStatusSymbol = InboundStatus::UNKNOWN_INBOUND;
}

void OpMode_P25::txState(rtxStatus_t *const status)
{
    if (startTx) {
        startTx = false;

        txAudioPath = audioPath_request(SOURCE_MIC, SINK_MCU, PRIO_TX);
        vocoder_startEncode(txAudioPath);
        radio_enableTx();

        setTxChannel(status);

        // A group call to the talkgroup, or a unit-to-unit call to the
        // peer of the private call session: a factory radio shows the call
        // type it is sent, and its screening mutes a talkgroup called as a
        // unit. In the emergency state a group call is an emergency call,
        // the E bit set in its link control (TIA-102.BAAD-B 6.2.1).
        bool unitToUnit;
        const uint32_t dst = txDestination(status, unitToUnit);
        txData.setVoiceCall(status->p25SrcId, dst, unitToUnit);
        txData.setEmergency(status->p25Emergency != 0);
        lsd.setLSD1(0x00);
        lsd.setLSD2(0x00);

        modulator.invertPhase(invertTxPhase);
        modulator.setLevel(modemTuning.txLevel * LEVEL_COUNTS_PER_STEP);
        if (modulator.start() == false) {
            // Baseband output not available: do not key a dead carrier.
            vocoder_stop(txAudioPath);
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
        InboundStatus::fill(txUnit, P25_HDR_FRAME_LENGTH_BITS, txStatusSymbol);
        modulator.sendFrame(txUnit, P25_HDR_FRAME_LENGTH_BYTES);

        ldu2Next = false;
    }

    // One voice unit per call: the codec paces us at 180 ms per unit.
    sendVoiceUnit(ldu2Next);
    ldu2Next = !ldu2Next;

    // A release, or the transmit timeout withdrawing the PTT
    if (rtx_pttActive() == false) {
        // Complete the LDU pair, then terminate the call
        if (ldu2Next) {
            sendVoiceUnit(true);
            ldu2Next = false;
        }

        memset(txUnit, 0x00, sizeof(txUnit));
        addSyncAndNid(txUnit, Nid::DUID_TDU, txNac);
        InboundStatus::fill(txUnit, P25_TERM_FRAME_LENGTH_BITS, txStatusSymbol);
        modulator.sendFrame(txUnit, P25_TERM_FRAME_LENGTH_BYTES);
        modulator.stop();

        vocoder_stop(txAudioPath);
        audioPath_release(txAudioPath);
        txAudioPath = -1;

        // Timed out: no new transmission until the PTT is pressed again
        if (rtx_txTimedOut()) {
            txRefused = true;
            rejectTone = tones_playNotes(TALK_REJECT_TONE, 1);
        }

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
    InboundStatus::fill(pktUnit.data(), unitLen * 8, txStatusSymbol);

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

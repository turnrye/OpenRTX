/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "interfaces/platform.h"
#include "interfaces/delays.h"
#include "interfaces/audio.h"
#include "interfaces/radio.h"
#include "protocols/M17/Datatypes.hpp"
#include "protocols/M17/PacketFrame.hpp"
#include "rtx/OpMode_M17.hpp"
#include "core/audio_codec.h"
#include "hwconfig.h"
#include <errno.h>
#include "core/gps.h"
#include "core/state.h"
#include "core/utils.h"
#include "rtx/rtx.h"
#include <cstring>
#ifdef CONFIG_M17_REFLECTOR
#include "interfaces/reflector.h"
#endif
#ifdef CONFIG_M17_REMOTE_MODEM
#include "interfaces/m17modem.h"
#endif

#ifdef PLATFORM_MOD17
#include "calibration/calibInfo_Mod17.h"
#include "interfaces/platform.h"

extern mod17Calib_t mod17CalData;
#endif

/*
 * Gain on the decoded voice of received M17 calls.
 */
#ifndef CONFIG_M17_DECODE_GAIN
#define CONFIG_M17_DECODE_GAIN 1
#endif

/*
 * Received voice is decoded and played: 0 on a target with no sampled audio
 * path to play it on yet, where the codec could not open its stream.
 */
#ifndef CONFIG_M17_RX_VOICE
#define CONFIG_M17_RX_VOICE 1
#endif

using namespace std;
using namespace M17;

static inline void setPktError(struct pktDesc *pkt, int error)
{
    if (!pkt)
        return;

    pkt->res = error;
    pkt->status = PKT_STATUS_ERROR;
}

OpMode_M17::OpMode_M17() :
    startRx(false), startTx(false), locked(false), dataValid(false),
    extendedCall(false), invertTxPhase(false), invertRxPhase(false),
    txFailed(false), currRxPkt(nullptr), currTxPkt(nullptr)
{
#ifdef CONFIG_M17_REFLECTOR
    reflectorHost[0] = '\0';
    reflectorModule = 'A';
    reflectorOn = false;
    reflectorCfgPending = false;
    reflectorLinked = false;
    reflectorTxLockout = false;
    reflectorLinkTime = 0;
#endif
}

OpMode_M17::~OpMode_M17()
{
    disable();
}

void OpMode_M17::enable()
{
    codec_init();
    // Codec 2 on a coprocessor, where the target has one (the ID-5100's
    // DSP): the MCU's own codec runs only when it cannot
    codec_preferProvider(true);
    modulator.init();
    demodulator.init();
    locked = false;
    dataValid = false;
    extendedCall = false;
    startRx = true;
    startTx = false;
    txFailed = false;
    pktDeframer.reset();
    cancelPackets();

#ifdef CONFIG_M17_REFLECTOR
    // The reflector, if any, comes with the configuration on the first update
    reflector.reset();
    reflectorHost[0] = '\0';
    reflectorCfgPending = true;
#endif
}

void OpMode_M17::disable()
{
#ifdef CONFIG_M17_REFLECTOR
    reflectorClose();
#endif

    startRx = false;
    startTx = false;
    platform_ledOff(GREEN);
    platform_ledOff(RED);
    audioPath_release(rxAudioPath);
    audioPath_release(txAudioPath);
    codec_preferProvider(false);
    codec_terminate();
    radio_disableRtx();
    modulator.terminate();
    demodulator.terminate();
    cancelPackets();
}

void OpMode_M17::update(rtxStatus_t *const status, const bool newCfg)
{
#ifdef CONFIG_M17_REFLECTOR
    // A new configuration waits for the end of the transmission under way
    reflectorCfgPending = reflectorCfgPending || newCfg;
    if (reflectorCfgPending && (status->opStatus != TX)) {
        reflectorConfigure(status);
        reflectorCfgPending = false;
    }
#else
    (void)newCfg;
#endif
#if defined(PLATFORM_MD3x0) || defined(PLATFORM_MDUV3x0)
    //
    // Invert TX phase for all MDx models.
    // Invert RX phase for MD-3x0 VHF and MD-UV3x0 radios.
    //
    const hwInfo_t *hwinfo = platform_getHwInfo();
    invertTxPhase = true;
    if (hwinfo->vhf_band == 1)
        invertRxPhase = true;
    else
        invertRxPhase = false;
#elif defined(PLATFORM_MOD17)
    //
    // Get phase inversion settings from calibration.
    //
    invertTxPhase = (mod17CalData.bb_tx_invert == 1) ? true : false;
    invertRxPhase = (mod17CalData.bb_rx_invert == 1) ? true : false;
#elif defined(PLATFORM_CS7000) || defined(PLATFORM_CS7000P)
    invertTxPhase = true;
#elif defined(PLATFORM_DM1701)
    invertTxPhase = true;
    invertRxPhase = true;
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
            if (currTxPkt != nullptr)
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

#ifdef CONFIG_M17_REFLECTOR
    status->reflLink = reflectorLinkState();
#endif
}

int OpMode_M17::addPacketRx(struct pktDesc *packet)
{
    if ((packet->buffer == NULL) || (packet->size < M17_PKT_HEADER))
        return -EINVAL;

    int ret = rxPktQueue.tryPush(packet);
    if (ret != 0)
        return -EAGAIN;
    return 0;
}

int OpMode_M17::addPacketTx(struct pktDesc *packet)
{
    if ((packet->buffer == NULL) || (packet->size < M17_PKT_HEADER))
        return -EINVAL;

    struct pktDesc *expected = nullptr;
    if (!currTxPkt.compare_exchange_strong(expected, packet,
                                           std::memory_order_acq_rel,
                                           std::memory_order_relaxed))
        return -EBUSY;
    return 0;
}

void OpMode_M17::offState(rtxStatus_t *const status)
{
    radio_disableRtx();

    codec_stop(txAudioPath);
    audioPath_release(txAudioPath);

#ifdef CONFIG_M17_REMOTE_MODEM
    // Without its modem the mode neither receives nor transmits: stay off,
    // and hand back a packet waiting to be sent
    if (m17modem_available() == false) {
        struct pktDesc *pkt = currTxPkt.exchange(nullptr,
                                                 std::memory_order_acq_rel);
        setPktError(pkt, -ENODEV);
        sleepFor(0, 30);
        return;
    }
#endif

    if (startRx) {
        status->opStatus = RX;
        return;
    }

    bool pttTx = pttKeys(status);

#ifdef CONFIG_M17_REFLECTOR
    // Without a link there is nobody to talk to
    if (reflectorOn)
        pttTx = pttTx && reflectorCanTx();
#endif

    if (pttTx) {
        startTx = true;
        status->opStatus = TX;
        return;
    }

    if (currTxPkt != nullptr) {
        // Packet TX bypasses pttDisable (caller authorization via addPacketTx()
        // is sufficient), but the hard RF lockout must still be respected.
        if (status->txDisable) {
            struct pktDesc *pkt = currTxPkt.load(std::memory_order_acquire);
            setPktError(pkt, -EPERM);
            currTxPkt.store(nullptr, std::memory_order_release);
            startRx = true;
            return;
        }
        startTx = false;
        status->opStatus = TX;
        return;
    }

#ifdef CONFIG_M17_REFLECTOR
    // Keep answering the reflector's keep-alive while idle. This is where
    // the mode waits when PTT is pressed and cannot transmit: once released,
    // go back to listening.
    if (reflectorOn) {
        reflectorUpdate(status, false);

        if (rtx_pttActive() == false) {
            reflectorTxLockout = false;
            startRx = true;
        }
    }
#endif

    // Sleep for 30ms if there is nothing else to do in order to prevent the
    // rtx thread looping endlessly and locking up all the other tasks
    sleepFor(0, 30);
}

void OpMode_M17::rxState(rtxStatus_t *const status)
{
    if (startRx) {
#ifdef CONFIG_M17_REFLECTOR
        // Nothing of what the reflector sent before now is to be played
        jitter.reset();

        if (reflectorOn == false)
#endif
        {
            demodulator.startBasebandSampling();

            radio_enableRx();
        }

        startRx = false;
    }

    bool newData;
    bool lock;

#ifdef CONFIG_M17_REFLECTOR
    // The stream coming from the reflector stands in for the demodulated
    // one, its frames being handed out at an even pace by the jitter buffer.
    // The demodulator is left alone: it has no baseband to read.
    if (reflectorOn) {
        reflectorUpdate(status, true);
        lock = jitter.streamOpen();
        newData = jitter.pop(getTick());
        if (newData == false)
            sleepFor(0, REFLECTOR_POLL_MS);
    } else
#endif
    {
        newData = demodulator.update(invertRxPhase);
        lock = demodulator.isLocked();
    }

    // Reset frame decoder when transitioning from unlocked to locked state.
    if ((lock == true) && (locked == false)) {
        // A new transmission opens its own audio path: end a held one
        codec_stop(rxAudioPath);
        audioPath_release(rxAudioPath);

        decoder.reset();
        locked = lock;
        memset(&status->M17_rx, 0, sizeof(status->M17_rx));
    }

    if (locked) {
        // Process new data
        if (newData) {
#ifdef CONFIG_M17_REFLECTOR
            auto type = FrameType::STREAM;
            auto lsf = jitter.getLsf();
            if (reflectorOn == false) {
                type = decoder.decodeFrame(demodulator.getSoftFrame());
                lsf = decoder.getLsf();
            }
#else
            auto type = decoder.decodeFrame(demodulator.getSoftFrame());
            auto lsf = decoder.getLsf();
#endif
            status->lsfOk = lsf.valid();
            status->M17_rx.frames++;
            if ((type == FrameType::LINK_SETUP) && status->lsfOk)
                status->M17_rx.lsfs++;

            if (status->lsfOk) {
                dataValid = true;

                // Retrieve stream source and destination data
                Callsign dst = lsf.getDestination();
                Callsign src = lsf.getSource();
                strncpy(status->M17_dst, dst, 10);

                // Copy source callsign (may be overridden for extended callsigns)
                strncpy(status->M17_src, src, 10);

                // Retrieve extended callsign data
                streamType_t streamType = lsf.getType();

                if (streamType.fields.encType == ENCRYPTION_NONE) {
                    meta_t &meta = lsf.metadata();

                    switch (streamType.fields.encSubType) {
                        case META_EXTD_CALLSIGN: {
                            extendedCall = true;
                            Callsign exCall1(meta.extended_call_sign.call1);
                            Callsign exCall2(meta.extended_call_sign.call2);

                            // The source callsign only contains the last link when
                            // receiving extended callsign data: store the first
                            // extended callsign in M17_src.
                            strncpy(status->M17_src, exCall1, 10);
                            strncpy(status->M17_refl, exCall2, 10);
                            strncpy(status->M17_link, src, 10);
                            break;
                        }
                        case META_TEXT: {
                            metaText.addBlock(meta);
                            const char *txt = metaText.getText();
                            if (txt != nullptr)
                                strncpy(status->M17_meta_text, txt,
                                        sizeof(status->M17_meta_text) - 1);
                            break;
                        }
                        default:
                            // M17_src already set above
                            break;
                    }
                }
                // M17_src already set above for non-encrypted streams

                // Check CAN on RX, if enabled.
                // If check is disabled, force match to true.
                bool canMatch = (streamType.fields.CAN == status->m17_can)
                             || (status->canRxEn == false);

                // Check if the destination callsign of the incoming transmission
                // matches with ours
                bool callMatch = (Callsign(status->source_address) == dst)
                              || dst.isSpecial();

#ifdef CONFIG_M17_REFLECTOR
                // All the traffic of the linked module is for its listeners
                callMatch = callMatch || reflectorOn;
#endif

                // Open audio path only for stream frames with matching
                // CAN/callsign, and only on one whose payload was decoded: a
                // rejected frame repeats the previous one, and before the
                // first accepted frame there is none to repeat.
                bool payloadOk = decoder.streamFrameValid();
#ifdef CONFIG_M17_REFLECTOR
                // A reflector hands over whole frames, none of them rejected
                payloadOk = payloadOk || reflectorOn;
#endif
                if (type == FrameType::STREAM) {
                    status->M17_rx.streams++;
                    if (decoder.lichValid())
                        status->M17_rx.lichOk++;
                    if (payloadOk) {
                        status->M17_rx.streamsOk++;
                        StreamFrame sf = decoder.getStreamFrame();
                        status->M17_rx.fn = sf.getFrameNumber() & 0x7FFF;
                    }
                    if (!canMatch || !callMatch)
                        status->M17_rx.audio = M17_RX_AUDIO_GATED;
                }

                uint8_t pthSts = audioPath_getStatus(rxAudioPath);
                if ((pthSts == PATH_CLOSED) && (canMatch == true)
                    && (callMatch == true) && (type == FrameType::STREAM)
                    && payloadOk && CONFIG_M17_RX_VOICE) {
                    rxAudioPath = audioPath_request(SOURCE_MCU, SINK_SPK,
                                                    PRIO_RX);
                    pthSts = audioPath_getStatus(rxAudioPath);
                    if (pthSts != PATH_OPEN)
                        status->M17_rx.audio = M17_RX_AUDIO_NO_PATH;
                }

                // Extract audio data and sent it to codec
                if ((type == FrameType::STREAM) && (pthSts == PATH_OPEN)) {
                    // (re)start codec2 module if not already up
                    // The start only creates the thread, which may still fail
                    // to open the speaker: the codec's diagnostics tell
                    bool decoding = codec_running();
                    if (decoding == false)
                        decoding = codec_startDecode(rxAudioPath,
                                                     CONFIG_M17_DECODE_GAIN);
                    status->M17_rx.audio = decoding ? M17_RX_AUDIO_DECODING :
                                                      M17_RX_AUDIO_NO_DECODER;

                    StreamFrame sf = decoder.getStreamFrame();
                    const uint8_t *voice = sf.data();
#ifdef CONFIG_M17_REFLECTOR
                    if (reflectorOn)
                        voice = jitter.getPayload();
#endif
                    if (codec_pushFrame(voice, false) == 0)
                        status->M17_rx.voice++;
                    if (codec_pushFrame(voice + 8, false) == 0)
                        status->M17_rx.voice++;
                }
                // Handle incoming packet frame; CAN and callsign filters apply
                else if ((type == FrameType::PACKET) && canMatch && callMatch) {
                    PacketFrame pf = decoder.getPacketFrame();

                    // Claim an RX descriptor on the first frame of
                    // a new packet (currRxPkt == nullptr means idle).
                    if (currRxPkt == nullptr) {
                        if (rxPktQueue.tryPop(currRxPkt) != 0)
                            currRxPkt = nullptr;
                        if (currRxPkt != nullptr) {
                            struct m17Packet *packet =
                                static_cast<struct m17Packet *>(
                                    currRxPkt->buffer);
                            pktDeframer.init(packet->payload,
                                             currRxPkt->size - M17_PKT_HEADER);
                        } else {
                            pktDeframer.reset();
                        }
                    }

                    auto result = pktDeframer.pushFrame(pf);

                    if (result == DeframerResult::COMPLETE) {
                        if (currRxPkt != nullptr) {
                            struct m17Packet *packet =
                                static_cast<struct m17Packet *>(
                                    currRxPkt->buffer);
                            Callsign dst = lsf.getDestination();
                            Callsign src = lsf.getSource();
                            strncpy(packet->dst, dst, 10);
                            strncpy(packet->src, src, 10);
                            currRxPkt->res = (ssize_t)pktDeframer.length();
                            currRxPkt->status = PKT_STATUS_DONE;
                            currRxPkt = nullptr;
                        }
                    } else if (result != DeframerResult::IN_PROGRESS) {
                        // Any error: abort reassembly
                        if (currRxPkt != nullptr) {
                            setPktError(currRxPkt, -EIO);
                            currRxPkt = nullptr;
                        }
                    }
                }
            }
        }
    }

    locked = lock;

    // PTT that may not key leaves the receiver on
    bool shouldExit = pttKeys(status) || (currTxPkt != nullptr);
    if (shouldExit) {
        demodulator.stopBasebandSampling();
        locked = false;
        status->opStatus = OFF;
    }

    // Force invalidation of LSF data as soon as lock is lost (for whatever cause)
    if (locked == false) {
        status->lsfOk = false;
        dataValid = false;
        extendedCall = false;
        status->M17_meta_text[0] = '\0';
        status->M17_link[0] = '\0';
        status->M17_refl[0] = '\0';

        metaText.reset();

        // A packet cut short can no longer complete: hand its descriptor back
        if (currRxPkt != nullptr) {
            setPktError(currRxPkt, -EIO);
            currRxPkt = nullptr;
        }

        // Let the codec play the audio already queued, unless leaving RX
        if ((status->opStatus != RX) || codec_queueEmpty(rxAudioPath)) {
            if ((rxAudioPath >= 0)
                && (status->M17_rx.stopped == M17_RX_STOP_NONE))
                status->M17_rx.stopped = (status->opStatus != RX) ?
                                             M17_RX_STOP_LEFT :
                                             M17_RX_STOP_UNLOCK;
            codec_stop(rxAudioPath);
            audioPath_release(rxAudioPath);
        }
    }
}

void OpMode_M17::txState(rtxStatus_t *const status)
{
    frame_t m17Frame;

    if (startTx) {
        startTx = false;

        LinkSetupFrame lsf;

        lsf.clear();
        lsf.setSource(status->source_address);

        Callsign dst(status->destination_address);
        if (!dst.isEmpty())
            lsf.setDestination(dst);

        streamType_t type;
        type.fields.dataMode = DATAMODE_STREAM; // Stream
        type.fields.dataType = DATATYPE_VOICE;  // Voice data
        type.fields.CAN = status->m17_can;      // Channel access number

        lsf.setType(type);

        if (strlen(state.channel.M17_meta_text) > 0) {
            metaText.setText(state.channel.M17_meta_text);
            metaText.getNextBlock(lsf.metadata());
        }

        if (state.settings.gps_enabled) {
            lsf.setGnssData(&state.gps_data, GNSS_STATION_HANDHELD);
            gpsTimer = 0;
        }

        encoder.reset();
        encoder.encodeLsf(lsf, m17Frame);

        txAudioPath = audioPath_request(SOURCE_MIC, SINK_MCU, PRIO_TX);
        codec_startEncode(txAudioPath);

#ifdef CONFIG_M17_REFLECTOR
        // Over the link the stream has no preamble and no frame for the LSF
        if (reflectorOn) {
            reflector.startStream(getTick());
        } else
#endif
        {
            radio_enableTx();

            modulator.invertPhase(invertTxPhase);
            if (!modulator.start() || !modulator.sendPreamble()
                || !modulator.sendFrame(m17Frame)) {
                txAbort(status);
                return;
            }
        }
    }
    payload_t dataFrame;
    bool lastFrame = false;

    // Wait until there are 16 bytes of compressed speech, then send them
    codec_popFrame(dataFrame.data(), true);
    codec_popFrame(dataFrame.data() + 8, true);

    bool keyed = rtx_pttActive();

#ifdef CONFIG_M17_REFLECTOR
    if (reflectorOn)
        keyed = keyed && (reflectorTxOver() == false);
#endif

    if (keyed == false) {
        lastFrame = true;
        startRx = true;
        status->opStatus = OFF;
    }

    encoder.encodeStreamFrame(dataFrame, m17Frame, lastFrame);

    bool sent = true;
#ifdef CONFIG_M17_REFLECTOR
    if (reflectorOn)
        reflectorSend(status, dataFrame, lastFrame);
    else
#endif
        sent = modulator.sendFrame(m17Frame);

    if (!sent) {
        txAbort(status);
        return;
    }

    // After encoding a stream frame the encoder advances its LICH counter.
    // When it wraps back to zero a new superframe begins and the encoder
    // will accept an updated LSF.  Schedule the next meta-text block or
    // GPS update at this boundary so the new data is transmitted during
    // the upcoming superframe.
    if (encoder.superframeBoundary()) {
        if (strlen(state.channel.M17_meta_text) > 0) {
            auto lsf = encoder.getCurrentLsf();
            metaText.getNextBlock(lsf.metadata());
            encoder.updateLsfData(lsf);
        }

        if (state.settings.gps_enabled) {
            gpsTimer++;

            if (gpsTimer >= GPS_UPDATE_TICKS) {
                auto lsf = encoder.getCurrentLsf();
                lsf.setGnssData(&state.gps_data, GNSS_STATION_HANDHELD);
                encoder.updateLsfData(lsf);
                gpsTimer = 0;
            }
        }
    }

    if (lastFrame) {
        encoder.encodeEotFrame(m17Frame);
#ifdef CONFIG_M17_REFLECTOR
        if (reflectorOn == false)
#endif
            modulator.sendFrame(m17Frame);

        modulator.stop();
    }
}

#ifdef CONFIG_M17_REFLECTOR
void OpMode_M17::reflectorConfigure(rtxStatus_t *const status)
{
    if (strncmp(reflectorHost, status->reflHost, sizeof(reflectorHost)) != 0) {
        // Changing between the radio and a link, or between two links, is a
        // new start for the receiver
        if (status->opStatus == RX) {
            if (reflectorOn == false)
                demodulator.stopBasebandSampling();

            codec_stop(rxAudioPath);
            audioPath_release(rxAudioPath);
        }

        locked = false;
        dataValid = false;
        status->lsfOk = false;
        status->opStatus = OFF;
        startRx = true;

        reflectorClose();
        strncpy(reflectorHost, status->reflHost, sizeof(reflectorHost) - 1);
        reflectorHost[sizeof(reflectorHost) - 1] = '\0';
        if (reflectorHost[0] != '\0')
            reflectorOn = (reflector_open(reflectorHost) == 0);

        reflectorLinkTime = getTick();
    }

    // The link is to one module and carries the callsign of the station:
    // when either changes, leave and link again
    call_t source = Callsign(status->source_address);
    bool relink = (source != reflector.getCallsign())
               || (status->reflModule != reflectorModule);
    if (reflectorOn && relink)
        reflectorLeave();

    reflectorModule = status->reflModule;
}

void OpMode_M17::reflectorClose()
{
    if (reflectorOn == false)
        return;

    reflectorLeave();
    reflector_close();
    reflectorOn = false;
}

enum reflLinkState OpMode_M17::reflectorLinkState() const
{
    if (reflectorOn == false)
        return REFL_LINK_OFF;

    switch (reflector.getState()) {
        case ReflectorState::CONNECTED:
            return REFL_LINK_UP;

        case ReflectorState::REFUSED:
            return REFL_LINK_REFUSED;

        default:
            return REFL_LINK_CONNECTING;
    }
}

void OpMode_M17::reflectorUpdate(const rtxStatus_t *const status,
                                 const bool listen)
{
    std::array<uint8_t, IpPacket::MAX_SIZE> datagram;
    ReflectorClient::packet_t packet;
    const int64_t now = getTick();

    reflectorCheckLink(now);

    for (uint8_t i = 0; i < REFLECTOR_MAX_DATAGRAMS; i++) {
        ssize_t len = reflector_recv(datagram.data(), datagram.size());

        // Until the link is up there is nobody to talk to
        if (len == -ENOTCONN)
            return;

        if (len < 0)
            break;

        ReflectorRx rx = reflector.receive(datagram.data(), len, now);
        if ((rx == ReflectorRx::STREAM) && listen)
            jitter.push(reflector.getFrame(), now);
        else if (rx == ReflectorRx::PACKET)
            reflectorPacketIn(status);
    }

    if (reflector.getState() == ReflectorState::IDLE)
        reflector.connect(Callsign(status->source_address), reflectorModule,
                          now);

    size_t txLen = reflector.update(now, packet);
    if (txLen > 0)
        reflector_send(packet.data(), txLen);
}

void OpMode_M17::reflectorCheckLink(const int64_t now)
{
    bool linked = (reflector.getState() == ReflectorState::CONNECTED);
    bool lost = reflectorLinked && (linked == false);
    reflectorLinked = linked;

    if (linked) {
        reflectorLinkTime = now;
        return;
    }

    if ((lost == false) && ((now - reflectorLinkTime) <= REFLECTOR_REOPEN_MS))
        return;

    // The link request under way is repeated by the client on the new socket
    reflector_close();
    reflector_open(reflectorHost);
    reflectorLinkTime = now;
}

bool OpMode_M17::reflectorCanTx() const
{
    return (reflector.getState() == ReflectorState::CONNECTED)
        && (reflectorTxLockout == false);
}

bool OpMode_M17::reflectorTxOver()
{
    if (reflector.streamOver(getTick()) == false)
        return false;

    reflectorTxLockout = true;
    return true;
}

void OpMode_M17::reflectorSend(const rtxStatus_t *const status,
                               const payload_t &payload, const bool isLast)
{
    // Keep answering the reflector's keep-alive while transmitting. What it
    // sends of a stream in the meantime is not listened to.
    reflectorUpdate(status, false);

    // Without a running codec there is no voice to send, and nothing pacing
    // the TX loop to one frame every 40 ms either
    if (codec_running() == false) {
        sleepFor(0, 40);
        return;
    }

    ReflectorClient::packet_t packet;
    auto lsf = encoder.getCurrentLsf();
    size_t len = reflector.encodeStreamFrame(lsf, payload, isLast, packet);
    if (len > 0)
        reflector_send(packet.data(), len);
}

void OpMode_M17::reflectorPacketIn(const rtxStatus_t *const status)
{
    const IpPacket &ipPacket = reflector.getPacket();
    LinkSetupFrame lsf = ipPacket.getLsf();
    Callsign dst = lsf.getDestination();
    Callsign src = lsf.getSource();

    // Unlike the voice of the module, a packet is only for who it names
    bool canMatch = (lsf.getType().fields.CAN == status->m17_can)
                 || (status->canRxEn == false);
    bool callMatch = (Callsign(status->source_address) == dst)
                  || dst.isSpecial();
    if ((canMatch == false) || (callMatch == false))
        return;

    // Without a descriptor nobody is waiting for a packet
    struct pktDesc *pkt;
    if (rxPktQueue.tryPop(pkt) != 0)
        return;

    size_t len = ipPacket.payloadSize();
    if (len > (pkt->size - 20)) {
        pkt->res = -EIO;
        pkt->status = PKT_STATUS_ERROR;
        return;
    }

    struct m17Packet *packet = static_cast<struct m17Packet *>(pkt->buffer);
    memcpy(packet->payload, ipPacket.getPayload(), len);
    strncpy(packet->dst, dst, 10);
    strncpy(packet->src, src, 10);
    pkt->res = (ssize_t)len;
    pkt->status = PKT_STATUS_DONE;
}

void OpMode_M17::reflectorSendPacket(rtxStatus_t *const status,
                                     LinkSetupFrame &lsf)
{
    struct pktDesc *pkt = currTxPkt.load(std::memory_order_acquire);
    struct m17Packet *packet = static_cast<struct m17Packet *>(pkt->buffer);
    size_t len = pkt->size - 20;
    int ret = -ENOTCONN;

    if (reflector.getState() == ReflectorState::CONNECTED) {
        IpPacket ipPacket;
        ipPacket.setLsf(lsf);
        if (ipPacket.setPayload(packet->payload, len))
            ret = reflector_send(ipPacket.data(), ipPacket.size());
        else
            ret = -EINVAL;
    }

    pkt->res = (ret == 0) ? (ssize_t)len : ret;
    pkt->status = (ret == 0) ? PKT_STATUS_DONE : PKT_STATUS_ERROR;
    currTxPkt.store(nullptr, std::memory_order_release);

    startRx = true;
    status->opStatus = OFF;
}

void OpMode_M17::reflectorLeave()
{
    ReflectorClient::packet_t packet;

    size_t len = reflector.disconnect(packet);
    if (len > 0)
        reflector_send(packet.data(), len);

    // Left on purpose: not a link to open anew
    reflectorLinked = false;
}
#endif

bool OpMode_M17::pttKeys(const rtxStatus_t *const status)
{
    const bool ptt = rtx_pttActive();

    // After a failed transmission, PTT has to be released first
    if (ptt == false)
        txFailed = false;

    return ptt && (status->pttDisable == 0) && (txFailed == false);
}

void OpMode_M17::txPacketAbort(rtxStatus_t *const status)
{
    struct pktDesc *pkt = currTxPkt.exchange(nullptr,
                                             std::memory_order_acq_rel);

    radio_disableRtx();
    modulator.stop();
    setPktError(pkt, -EIO);
    pktTxStarted = false;
    pktTxLastSent = false;
    startRx = true;
    status->opStatus = OFF;
}

void OpMode_M17::txAbort(rtxStatus_t *const status)
{
    radio_disableRtx();
    modulator.stop();
    codec_stop(txAudioPath);
    audioPath_release(txAudioPath);

    txFailed = true;
    startRx = true;
    status->opStatus = OFF;
}

void OpMode_M17::txPacketState(rtxStatus_t *const status)
{
    frame_t m17Frame;
    struct pktDesc *pkt = currTxPkt.load(std::memory_order_acquire);

    // Phase 0: initialise and transmit preamble + LSF
    if (!pktTxStarted) {
        struct m17Packet *packet = static_cast<struct m17Packet *>(pkt->buffer);
        size_t payloadLen = pkt->size - M17_PKT_HEADER;

        if (!pktFramer.init(packet->payload, payloadLen)) {
            setPktError(pkt, -EINVAL);
            currTxPkt.store(nullptr, std::memory_order_release);
            startRx = true;
            status->opStatus = OFF;
            return;
        }

        // Build Link Setup Frame
        LinkSetupFrame lsf;
        lsf.clear();
        lsf.setSource(packet->src);

        Callsign dst(packet->dst);
        if (!dst.isEmpty())
            lsf.setDestination(dst);

        streamType_t type;
        type.fields.dataMode = DATAMODE_PACKET;
        type.fields.dataType = DATATYPE_DATA;
        type.fields.CAN = status->m17_can;
        lsf.setType(type);

#ifdef CONFIG_M17_REFLECTOR
        // Over the link a packet is one datagram, with no frames to pace
        if (reflectorOn) {
            reflectorSendPacket(status, lsf);
            return;
        }
#endif

        encoder.reset();
        encoder.encodeLsf(lsf, m17Frame);

        radio_enableTx();
        modulator.invertPhase(invertTxPhase);
        bool sent = modulator.start() && modulator.sendPreamble()
                 && modulator.sendFrame(m17Frame);
        if (!sent) {
            txPacketAbort(status);
            return;
        }

        pktTxStarted = true;
        pktTxLastSent = false;
        return;
    }

    // Phase 2: last packet frame was already sent — send EOT and clean up
    if (pktTxLastSent) {
        encoder.encodeEotFrame(m17Frame);
        modulator.sendFrame(m17Frame);
        modulator.stop();

        pkt->res = (ssize_t)(pkt->size - M17_PKT_HEADER);
        pkt->status = PKT_STATUS_DONE;
        currTxPkt.store(nullptr, std::memory_order_release);
        pktTxStarted = false;
        pktTxLastSent = false;

        startRx = true;
        status->opStatus = OFF;
        return;
    }

    // Phase 1: send one packet frame per tick
    PacketFrame pf;
    bool isLast = pktFramer.nextFrame(pf);
    encoder.encodePacketFrame(pf, m17Frame);
    if (!modulator.sendFrame(m17Frame)) {
        txPacketAbort(status);
        return;
    }
    if (isLast)
        pktTxLastSent = true;
}

void OpMode_M17::cancelPackets()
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

    pktTxStarted = false;
    pktTxLastSent = false;
}

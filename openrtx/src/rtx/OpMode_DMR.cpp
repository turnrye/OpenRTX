/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "interfaces/radio.h"
#include "interfaces/dmr.h"
#include "interfaces/dmr_codec.h"
#include "core/dmr_audio.h"
#include "core/dmr_debug.h"
#ifdef CONFIG_DMR_DUMP
#include "core/dmr_dump.h"
#endif
#include "core/gps.h"
#include "core/state.h"
#include "core/tones.h"
#include "protocols/DMR/CsbkControl.h"
#include "protocols/DMR/CsbkService.h"
#include "protocols/DMR/DataControl.h"
#include "protocols/DMR/LcRotation.h"
#include "protocols/DMR/LinkControl.h"
#include "protocols/DMR/Receiver.h"
#include "protocols/DMR/TalkerAlias.h"
#include "protocols/DMR/VoiceFrame.h"
#include "rtx/OpMode_DMR.hpp"
#include "rtx/rtx.h"
#include "core/ringbuf.hpp"
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

/*
 * The receiver runs on the baseband's thread, which hands it each burst as it
 * comes in, whatever it carries: CSBKs, data blocks and embedded link
 * controls of any kind reach the mode here. The rtx thread reads the call the
 * receiver follows from a copy.
 */
static struct dmrReceiver receiver;
static struct dmrRxCall heard; // The receiver's call, for the rtx thread
static pthread_mutex_t rxMutex = PTHREAD_MUTEX_INITIALIZER;

/*
 * What the station talking tells about itself in the embedded signalling of
 * its call: its talker alias and its position. Like the last heard IDs, it is
 * kept after the call ends, until the next call starts.
 */
struct talkerInfo {
    struct dmrTalkerAlias alias; ///< Talker alias, as collected so far.
    struct dmrGpsInfo gps;       ///< Position, if gpsValid.
    bool gpsValid;               ///< A position was received.
    uint8_t changes;             ///< Bumped on every change.
};

static struct talkerInfo talker; // Taken under rxMutex
static struct dmrCsbkRx csbkRx;  // Taken under rxMutex

/*
 * The CSBK answer owed to a station, which the rtx thread sends once the
 * channel is free: Feature Not Supported, the answer to a radio check or the
 * acknowledgement of a call alert. And when the channel last carried
 * anything. One answer is owed at a time: a request coming while one is owed
 * goes unanswered, and its sender asks again.
 */
struct fnsAnswer {
    long long asked;                 ///< When the request came, ms.
    uint8_t answer[DMR_CSBK_LENGTH]; ///< The NACK_Rsp to send.
    bool owed;                       ///< An answer is to be sent.
};

static struct fnsAnswer fns;    // Taken under rxMutex
static long long channelActive; // Taken under rxMutex

/*
 * Packet data: what it takes, allocated when the mode starts and freed when
 * it stops, so that a radio not in DMR pays nothing for it. The receive side
 * is the baseband's thread's, under rxMutex; the transmit side the rtx
 * thread's.
 */
/* Room to rebuild a datagram behind an MNIS header. */
#define DATA_WORK_SIZE (DMR_DATA_MAX_OCTETS + DMR_MNIS_LEAD_LENGTH)

struct dataRoom {
    struct dmrDataPacket packet;                          ///< Being received.
    uint8_t work[DATA_WORK_SIZE];                         ///< For MNIS.
    struct dmrDataBurst txBursts[DMR_DATA_TX_MAX_BURSTS]; ///< Being sent.
    uint8_t scratch[DMR_DATA_TX_SCRATCH];                 ///< To build in.
    struct dmrDataBurst replyBursts[2];                   ///< Response sent.
    struct dmrDataItem lastItem;        ///< Last text, for debugging.
    char lastText[DMR_TEXT_MAX_OCTETS]; ///< Its text.
    char text[DMR_TEXT_MAX_OCTETS];     ///< A text being read.
    uint16_t texts;                     ///< Texts received.
};

/*
 * The response owed to confirmed data received, built on the baseband's
 * thread and sent by the rtx thread.
 */
struct dataReply {
    struct dmrDataBurst bursts[2]; ///< The response.
    long long at;                  ///< When the packet ended, ms.
    uint8_t count;                 ///< Bursts, 0 when none is owed.
};

/*
 * The TMS acknowledgement owed to a text that asked for one, sent after a
 * gap, as MOTOTRBO radios send it (RadioFoundry, docs/spec/dmr-data.md, 5.1).
 */
struct tmsAckOwed {
    long long at;   ///< When to send it, ms.
    uint32_t dstId; ///< Station to send it to.
    uint8_t seq;    ///< Sequence number acknowledged.
    bool owed;      ///< One is owed.
};

/* The last position reported in packet data. */
struct dataPosition {
    struct dmrLocation location; ///< The position.
    uint32_t srcId;              ///< Station reporting it.
    uint8_t changes;             ///< Bumped on every report.
    bool valid;                  ///< A report came.
};

static struct dataRoom *data;               // Allocated while the mode runs
static struct dmrDataRx dataRx;             // Taken under rxMutex
static struct dataReply reply;              // Taken under rxMutex
static struct dmrDataResponse dataResponse; // Taken under rxMutex
static bool responseNew;                    // Taken under rxMutex
static struct tmsAckOwed tmsAck;            // Taken under rxMutex
static struct dataPosition position;        // Taken under rxMutex

/* Receive descriptor queued, taken on the baseband's thread. */
static NbRingBuffer<struct pktDesc *, 1> rxPktQueue;

/* Gap between the link acknowledgement and the TMS one, ms. */
static const long long TMS_ACK_GAP = 1500;

/*
 * The last call alert to this radio, or emergency alarm it heard, as the rtx
 * status shows it. A caller sends its call alert again until it hears the
 * acknowledgement, and an alarm comes a few times: the same service from the
 * same station within SERVICE_REPEAT_GAP is the same one.
 */
struct serviceHeard {
    long long tick;          ///< When it last came, ms.
    uint32_t srcId;          ///< Station that sent it.
    uint32_t dstId;          ///< Station or group it was for.
    enum dmrService service; ///< Call alert or emergency alarm.
    uint8_t seq;             ///< Bumped on every new one, never 0 then.
};

/*
 * The signalling service another thread asked for, until the rtx thread
 * takes it up, and the request it then sends, whose answer comes on the
 * baseband's thread.
 */
struct serviceAsk {
    uint32_t dstId;          ///< Radio it is for.
    enum dmrService service; ///< The service, none once taken up.
};

static struct serviceHeard heardService; // Taken under rxMutex
static struct serviceAsk askedService;   // Taken under rxMutex
static struct dmrServiceRequest request; // Taken under rxMutex
static bool modeRunning;                 // Taken under rxMutex

/*
 * Time within which the same service from the same station is a repeat of
 * it, in milliseconds: RadioFoundry's, dmr-data.md section 4.
 */
static const long long SERVICE_REPEAT_GAP = 10000;

/* The highest DMR ID: addresses are 24 bits. */
static const uint32_t MAX_DMR_ID = 0xFFFFFF;

/**
 * Forget the talker alias and position, for a new call.
 */
static void resetTalker()
{
    dmrTalkerAlias_reset(&talker.alias);
    talker.gps.latitude = 0;
    talker.gps.longitude = 0;
    talker.gps.error = DMR_POS_ERROR_UNKNOWN;
    talker.gpsValid = false;
    talker.changes++;
}

/**
 * Take the talker alias or the position a link control carries, if it is the
 * embedded signalling of the call being received. GPS Info carries no
 * address: it belongs to whichever call it comes in.
 *
 * @param burst: received burst.
 */
static void takeTalkerLc(const struct dmrBurst *burst)
{
    bool embedded = (burst->kind == DMR_BURST_EMBEDDED_LC)
                 && (burst->length >= DMR_BURST_LC_LENGTH);
    if ((embedded == false) || (burst->crcOk == false)
        || (burst->locked == false) || (receiver.call.active == false))
        return;

    struct dmrTalkerAliasLc ta;
    struct dmrGpsInfo gps;

    switch (dmr_lcOpcode(burst->data)) {
        case DMR_FLCO_TA_HEADER:
        case DMR_FLCO_TA_BLOCK1:
        case DMR_FLCO_TA_BLOCK2:
        case DMR_FLCO_TA_BLOCK3:
            if ((dmr_parseTalkerAliasLc(burst->data, &ta) == 0)
                && dmrTalkerAlias_add(&talker.alias, &ta))
                talker.changes++;
            break;

        case DMR_FLCO_GPS_INFO:
            if (dmr_parseGpsInfoLc(burst->data, &gps) == 0) {
                talker.gps = gps;
                talker.gpsValid = true;
                talker.changes++;
            }
            break;

        default:
            break;
    }
}

/**
 * Note a call alert to this radio, or an emergency alarm it heard, for the
 * rtx status, unless it repeats the last one.
 *
 * @param service: call alert or emergency alarm.
 * @param sig: the PDU.
 * @param now: current time, ms.
 */
static void tellService(const enum dmrService service,
                        const struct dmrSignal *sig, const long long now)
{
    bool repeat = (heardService.seq != 0) && (heardService.service == service)
               && (heardService.srcId == sig->srcId)
               && ((now - heardService.tick) < SERVICE_REPEAT_GAP);

    heardService.tick = now;
    if (repeat)
        return;

    heardService.srcId = sig->srcId;
    heardService.dstId = sig->dstId;
    heardService.service = service;
    heardService.seq++;
    if (heardService.seq == 0)
        heardService.seq = 1;
}

/**
 * Take a signalling service PDU: answer a radio check of this radio,
 * acknowledge a call alert to it and tell it, tell an emergency alarm it
 * hears.
 *
 * @param csbk: the CSBK.
 * @param now: current time, ms.
 */
static void takeService(const struct dmrCsbk *csbk, const long long now)
{
    struct dmrSignal sig;
    dmrCsbk_parseSignal(csbk, &sig);

    bool answer = false;
    switch (dmrService_classify(&sig, &receiver.filter)) {
        case DMR_SERVICE_ASKS_ANSWER:
            answer = true;
            break;

        case DMR_SERVICE_ASKS_ALERT:
            tellService(DMR_SERVICE_CALL_ALERT, &sig, now);
            answer = true;
            break;

        case DMR_SERVICE_ASKS_ALARM:
            tellService(DMR_SERVICE_EMERGENCY_ALARM, &sig, now);
            break;

        default:
            break;
    }

    if ((answer == false) || fns.owed)
        return;

    dmrService_buildAnswer(&sig, receiver.filter.ownId, fns.answer);
    fns.asked = now;
    fns.owed = true;
}

/**
 * Take the CSBK a burst carries, if it is one: its first copy, whether or not
 * the baseband had locked to the transmission when it came. A manufacturer's
 * CSBK is left alone.
 *
 * @param burst: received burst.
 * @param now: current time, ms.
 */
static void takeCsbk(const struct dmrBurst *burst, const long long now)
{
    struct dmrCsbk csbk;
    enum dmrCsbkRoute route = dmrCsbkRx_take(&csbkRx, burst,
                                             receiver.filter.ownId, now, &csbk);
    if (route == DMR_CSBK_DROP)
        return;

    dmrDebug_log(DMR_DBG_LC, "csbk: opcode %02X fid %02X, %lu to %lu%s",
                 csbk.opcode, csbk.fid, (unsigned long)dmrCsbk_source(&csbk),
                 (unsigned long)dmrCsbk_target(&csbk),
                 (route == DMR_CSBK_UNSUPPORTED) ? ", not supported" : "");

    if (dmrServiceRequest_take(&request, &csbk))
        dmrDebug_log(DMR_DBG_INFO, "service: answered, result %d",
                     (int)request.result);

    if (route == DMR_CSBK_SERVICE) {
        takeService(&csbk, now);
        return;
    }

    if ((route != DMR_CSBK_UNSUPPORTED) || fns.owed)
        return;

    dmrCsbkRx_buildFns(&csbk, receiver.filter.ownId, fns.answer);
    fns.asked = now;
    fns.owed = true;
}

/**
 * Tell whether a burst shows the channel in use: anything that passed the
 * baseband's check, but the idle bursts a repeater fills its slots with.
 */
static bool showsActivity(const struct dmrBurst *burst)
{
    bool idle = (burst->kind == DMR_BURST_DATA)
             && (burst->dataType == DMR_DATA_IDLE);

    return burst->crcOk && (idle == false);
}

static void setPktError(struct pktDesc *pkt, const int error)
{
    if (pkt == nullptr)
        return;

    pkt->res = error;
    pkt->status = PKT_STATUS_ERROR;
}

/**
 * Hand a received text over to the receive descriptor queued, if one is.
 *
 * @param item: the text's sender, destination and format.
 * @param text: the text.
 * @return true if it was handed over.
 */
static bool deliverText(const struct dmrDataItem *item, const char *text)
{
    struct pktDesc *pkt;

    if (rxPktQueue.tryPop(pkt) != 0)
        return false;

    size_t length = strlen(text);
    size_t room = (pkt->size > DMR_TEXT_PKT_HEADER) ?
                      pkt->size - DMR_TEXT_PKT_HEADER :
                      0;
    if (room == 0) {
        setPktError(pkt, -EMSGSIZE);
        return false;
    }

    if (length >= room)
        length = room - 1;

    struct dmrTextPacket *packet =
        static_cast<struct dmrTextPacket *>(pkt->buffer);
    packet->srcId = item->srcId;
    packet->dstId = item->dstId;
    packet->format = item->format;
    packet->rate = 0;
    packet->group = item->group;
    packet->confirmed = item->confirmed;
    memcpy(packet->text, text, length);
    packet->text[length] = '\0';

    pkt->res = DMR_TEXT_PKT_HEADER + length + 1;
    pkt->status = PKT_STATUS_DONE;
    return true;
}

/**
 * Take what a packet that came whole carries: a position goes to the status,
 * a text to the receive descriptor, and a TMS acknowledgement asked for is
 * owed. Only a packet taken so is acknowledged, so that its sender tries
 * again when no one took it.
 *
 * @param now: current time, ms.
 */
static void takePacket(const long long now)
{
    struct dmrDataItem item;
    int ret = dmrDataRx_read(&dataRx, &item, data->text, sizeof(data->text));

    dmrDebug_log(DMR_DBG_INFO, "data: packet from %lu to %s%lu, %s, read %d",
                 (unsigned long)item.srcId, item.group ? "group " : "",
                 (unsigned long)item.dstId,
                 item.confirmed ? "confirmed" : "unconfirmed", ret);
    if (ret < 0)
        return;

    if (item.content == DMR_CONTENT_LOCATION) {
        position.location = item.location;
        position.srcId = item.srcId;
        position.valid = true;
        position.changes++;
        dmrDataRx_delivered(&dataRx);
        return;
    }

    data->lastItem = item;
    memcpy(data->lastText, data->text, sizeof(data->lastText));
    data->texts++;

    if (deliverText(&item, data->text) == false) {
        dmrDebug_log(DMR_DBG_INFO, "data: text not taken, no receiver");
        return;
    }

    dmrDataRx_delivered(&dataRx);

    bool toUs = (item.group == 0) && (item.dstId == receiver.filter.ownId);
    if (item.tmsAck && toUs) {
        tmsAck.at = now + TMS_ACK_GAP;
        tmsAck.dstId = item.srcId;
        tmsAck.seq = item.tmsSequence;
        tmsAck.owed = true;
    }
}

/**
 * Act on the end of a packet received, and build the response it is owed.
 *
 * @param end: how it ended.
 * @param now: current time, ms.
 */
static void dataEnded(const enum dmrDataRxEnd end, const long long now)
{
    switch (end) {
        case DMR_DATA_RX_RESPONSE:
            dataResponse = *dmrDataRx_response(&dataRx);
            responseNew = true;
            return;

        case DMR_DATA_RX_PACKET:
            takePacket(now);
            break;

        case DMR_DATA_RX_REPEAT:
            dmrDebug_log(DMR_DBG_INFO, "data: packet repeated");
            break;

        case DMR_DATA_RX_BROKEN:
            dmrDebug_log(DMR_DBG_INFO, "data: packet broken");
            break;

        default:
            return;
    }

    if (dmrDataRx_responseOwed(&dataRx) == false)
        return;

    int count = dmrDataRx_buildResponse(&dataRx, receiver.filter.ownId,
                                        reply.bursts);
    if (count > 0) {
        reply.count = count;
        reply.at = now;
    }
}

static enum dmrRxAction takeBurst(const struct dmrBurst *burst)
{
    long long now = getTick();

    pthread_mutex_lock(&rxMutex);
    enum dmrRxAction action = dmrRx_takeBurst(&receiver, burst, now);
    heard = receiver.call;
    if (action == DMR_RX_FOLLOW) {
        resetTalker();
#ifdef CONFIG_DMR_DUMP
        dmrDump_callStart();
#endif
    } else
        takeTalkerLc(burst);
    takeCsbk(burst, now);
    if ((data != nullptr) && (burst->kind == DMR_BURST_DATA))
        dataEnded(dmrDataRx_take(&dataRx, burst, &receiver.filter, now), now);
    if (showsActivity(burst))
        channelActive = now;
    pthread_mutex_unlock(&rxMutex);

    return action;
}

/**
 * Put the talker alias and position of the last call heard in the rtx status.
 * A partial alias goes in too, flagged as such.
 *
 * @param status: rtx status.
 * @param info: talker alias and position.
 */
static void publishTalker(rtxStatus_t *const status,
                          const struct talkerInfo *info)
{
#ifdef CONFIG_DMR
    int ret = dmrTalkerAlias_getText(&info->alias, status->dmrRxAlias,
                                     sizeof(status->dmrRxAlias));
    status->dmrRxAliasDone = (ret == 0) ? 1 : 0;
    status->dmrRxGpsValid = (info->gpsValid) ? 1 : 0;
    status->dmrRxPosError = info->gps.error;
    status->dmrRxLatitude = info->gps.latitude;
    status->dmrRxLongitude = info->gps.longitude;
#else
    (void)status;
    (void)info;
#endif
}

static_assert(DMR_SERVICE_NO_REPEATER < (1 << 3),
              "dmrSvcTxResult has three bits");

/**
 * Put the last position reported in packet data in the rtx status.
 *
 * @param status: rtx status.
 * @param pos: the position.
 */
static void publishPosition(rtxStatus_t *const status,
                            const struct dataPosition *pos)
{
#ifdef CONFIG_DMR
    status->dmrDataPosValid = pos->valid ? 1 : 0;
    status->dmrDataLatitude = pos->location.latitude;
    status->dmrDataLongitude = pos->location.longitude;
    status->dmrDataSrcId = pos->srcId;
#else
    (void)status;
    (void)pos;
#endif
}

/**
 * Put the last service heard, and how the last request of this radio's
 * went, in the rtx status. Written on every step, as a new configuration
 * overwrites them.
 *
 * @param status: rtx status.
 * @param heard: the last call alert or emergency alarm heard.
 * @param req: the last request.
 */
static void publishServices(rtxStatus_t *const status,
                            const struct serviceHeard *heard,
                            const struct dmrServiceRequest *req)
{
#ifdef CONFIG_DMR
    status->dmrSvcRxSeq = heard->seq;
    status->dmrSvcRxKind = heard->service;
    status->dmrSvcRxSrcId = heard->srcId;
    status->dmrSvcRxDstId = heard->dstId;
    status->dmrSvcTxKind = req->service;
    status->dmrSvcTxResult = req->result;
    status->dmrSvcTxDstId = req->dstId;
#else
    (void)status;
    (void)heard;
    (void)req;
#endif
}

/*
 * Every frame goes to playback, as the stock firmwares do: the vocoder's FEC
 * corrects what it can and conceals the rest. A frame left out would leave a
 * 20 ms gap in the audio instead.
 */
static void playVoice(const uint8_t *payload)
{
#ifdef CONFIG_DMR_DUMP
    dmrDump_frames(payload, DMR_BURST_VOICE_FRAMES);
#endif
    for (size_t f = 0; f < DMR_BURST_VOICE_FRAMES; f++)
        dmrAudio_pushFrame(&payload[f * DMR_VOICE_FRAME_LENGTH]);
}

static void callEnded(const enum dmrCallEnd reason)
{
    pthread_mutex_lock(&rxMutex);
    dmrRx_endCall(&receiver, reason);
    heard = receiver.call;
    pthread_mutex_unlock(&rxMutex);
}

static bool callExpired(const long long now)
{
    pthread_mutex_lock(&rxMutex);
    bool expired = dmrRx_expired(&receiver, now);
    pthread_mutex_unlock(&rxMutex);

    return expired;
}

/* In the order of struct dmr_rx_ops: burst, voice, ended, expired. */
static const struct dmr_rx_ops RX_OPS = {
    takeBurst,
    playVoice,
    callEnded,
    callExpired,
};

/**
 * Allocate the packet data room and start receiving packet data afresh.
 * Without memory the mode runs without packet data.
 */
static void startDataRx()
{
    memset(&reply, 0, sizeof(reply));
    memset(&tmsAck, 0, sizeof(tmsAck));
    memset(&position, 0, sizeof(position));
    responseNew = false;

    if (data == nullptr)
        data = static_cast<struct dataRoom *>(malloc(sizeof(*data)));
    if (data == nullptr) {
        dmrDebug_log(DMR_DBG_INFO, "data: no memory, packet data off");
        return;
    }

    data->texts = 0;
    dmrDataRx_init(&dataRx, &data->packet, data->work, sizeof(data->work));
}

struct rxPath OpMode_DMR::rxPath()
{
    // The narrower IF of the stock firmwares, +/-4.5 kHz; the baseband
    // chip demodulates, nothing is sampled.
    static constexpr uint16_t DMR_IF_BANDWIDTH = 9000;
    struct rxPath path;

    path.ifBandwidth = DMR_IF_BANDWIDTH;
    path.deviation = 0;

    return path;
}

void OpMode_DMR::enable()
{
    /*
     * The baseband is brought up on the first update step, as the color code
     * it has to be configured with is only known once the rtx status is at
     * hand.
     */
    enabled = false;
    startRx = false;
    startTx = false;
    txRefused = false;
    waking = false;
    wakeupSending = false;
    permitPending = false;
    rejectTone = false;
    replying = false;
    fnsAsked = -1;
    dataSending = false;
    dataWaking = false;
    memset(&dataTx, 0, sizeof(dataTx));
    cancelPackets();
    serviceSearching = false;
    serviceWaking = false;
}

void OpMode_DMR::disable()
{
    if (enabled) {
        dmr_terminate();
        enabled = false;
    }

    /* The baseband's thread is gone: nothing takes the data room any more. */
    cancelPackets();
    free(data);
    data = nullptr;
    dataSending = false;
    dataWaking = false;
    memset(&dataTx, 0, sizeof(dataTx));

    // A request asked for or running goes no further
    pthread_mutex_lock(&rxMutex);
    modeRunning = false;
    askedService.service = DMR_SERVICE_NONE;
    if (request.result == DMR_SERVICE_RUNNING)
        dmrServiceRequest_fail(&request, -ECANCELED);
    pthread_mutex_unlock(&rxMutex);
    serviceWaking = false;

    /*
     * The baseband is stopped first, so that it hands no more voice frames
     * over while the audio stops.
     */
    dmrAudio_stopRx();
    dmrAudio_stopTx();
    tones_stop();
    permitPending = false;
    rejectTone = false;

    platform_ledOff(GREEN);
    platform_ledOff(RED);
    radio_disableRtx();
}

/*
 * A channel whose transmit and receive frequencies are more than 10kHz apart
 * goes through a repeater, the rule the MD-UV380 stock firmware applies.
 */
static const freq_t REPEATER_MIN_SPLIT = 10000;

/**
 * Build the baseband configuration from the rtx status.
 *
 * @param status: rtx status the channel and radio settings come from.
 * @param config: destination configuration.
 */
/*
 * A PTT during a call heard through a repeater keys up this much later, ms:
 * the stock CS7000 Plus's T5.
 */
static const long long PTT_CALL_HOLD_MS = 360;

/**
 * Whether the channel goes through a repeater: its frequencies apart.
 *
 * @param status: rtx status.
 * @return true for a repeater channel.
 */
static bool repeaterChannel(const rtxStatus_t *status)
{
    freq_t split = (status->txFrequency > status->rxFrequency) ?
                       (status->txFrequency - status->rxFrequency) :
                       (status->rxFrequency - status->txFrequency);

    return split > REPEATER_MIN_SPLIT;
}

static void buildConfig(const rtxStatus_t *status, struct dmrConfig *config)
{
    freq_t split = (status->txFrequency > status->rxFrequency) ?
                       (status->txFrequency - status->rxFrequency) :
                       (status->rxFrequency - status->txFrequency);

    config->access = (split > REPEATER_MIN_SPLIT) ? DMR_ACCESS_REPEATER :
                                                    DMR_ACCESS_DIRECT;
    config->colorCode = status->dmrColorCode;
    config->timeslot = status->dmrTimeslot + 1;
    config->ownId = status->dmrId;
}

/**
 * Build the receiver's choice of calls from the rtx status: every call when
 * promiscuous, else the group calls to the talkgroup and the private calls to
 * the radio's own ID.
 *
 * @param status: rtx status the radio settings come from.
 * @param filter: destination filter.
 */
static void buildFilter(const rtxStatus_t *status, struct dmrRxFilter *filter)
{
    filter->promiscuous = status->dmrRxPromisc;
    filter->ownId = status->dmrId;
    filter->talkgroup = status->dmrTalkgroup;
}

void OpMode_DMR::update(rtxStatus_t *const status, const bool newCfg)
{
    struct dmrConfig config;
    struct dmrRxFilter filter;
    buildConfig(status, &config);
    buildFilter(status, &filter);

    /*
     * A new configuration overwrites the rtx status with the UI's copy: the
     * talker alias and position are put back.
     */
    if (newCfg)
        talkerStale = true;

    if (enabled == false) {
        dmrRx_reset(&receiver, &filter);
        dmrCsbkRx_reset(&csbkRx);
        fns.owed = false;
        channelActive = 0;
        heard = receiver.call;
        resetTalker();
        talkerStale = true;
        startDataRx();
        pthread_mutex_lock(&rxMutex);
        modeRunning = true;
        pthread_mutex_unlock(&rxMutex);
        dmr_init(&config, &RX_OPS);
        enabled = true;
        startRx = true;
    } else if (newCfg) {
        pthread_mutex_lock(&rxMutex);
        dmrRx_setFilter(&receiver, &filter);
        pthread_mutex_unlock(&rxMutex);
        dmr_configure(&config);
    }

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

void OpMode_DMR::offState(rtxStatus_t *const status)
{
    /*
     * Switch the radio off between receiving and transmitting, as the FM and
     * M17 modes do: it takes the transceiver through its off state and clears
     * any tone or CTCSS the previous direction set up.
     */
    radio_disableRtx();

    if (startRx) {
        status->opStatus = RX;
        return;
    }

    if (pttAsksTx(status)) {
        startTx = true;
        status->opStatus = TX;
        return;
    }

    sleepFor(0u, 10u);
}

void OpMode_DMR::rxState(rtxStatus_t *const status)
{
    if (startRx) {
        radio_enableRx();
        platform_ledOff(RED);
        startRx = false;
    }

    dmr_task();

    pthread_mutex_lock(&rxMutex);
    struct dmrRxCall rx = heard;
    bool talkerNew = talkerStale || (talker.changes != talkerSeen);
    struct talkerInfo info;
    if (talkerNew) {
        info = talker;
        talkerSeen = talker.changes;
    }
    bool positionNew = talkerStale || (position.changes != positionSeen);
    struct dataPosition pos = position;
    positionSeen = position.changes;
    struct serviceHeard service = heardService;
    struct dmrServiceRequest req = request;
    pthread_mutex_unlock(&rxMutex);

    if (talkerNew)
        publishTalker(status, &info);
    if (positionNew)
        publishPosition(status, &pos);
    talkerStale = false;

    publishServices(status, &service, &req);

    status->dmrRxSrcId = rx.call.srcId;
    status->dmrRxDstId = rx.call.dstId;
    status->dmrRxColorCode = rx.colorCode;
    status->dmrRxGroupCall = (rx.call.groupCall) ? 1 : 0;
    status->dmrLcValid = (rx.active) ? 1 : 0;

    if (rx.active)
        platform_ledOn(GREEN);
    else
        platform_ledOff(GREEN);

    /*
     * Play the voice of the call being received, unless it is encrypted, as in
     * OpenGD77. Playback is asked for on every step until it runs, as a voice
     * prompt may hold the speaker when the call comes in, or take it over
     * during the call, which ends playback until the speaker is free again.
     * Stopping also releases what a playback that ended on its own left.
     */
    /*
     * Through a repeater, a PTT during a call being received keys up 360 ms
     * later, the call no longer played meanwhile: the stock CS7000 Plus's
     * T5 (OpenRTX-dmr-repeater-plan.md), which lets the repeater's hang time
     * and the other station's terminator pass the radio by.
     */
    if (rtx_pttActive() == false)
        pttHoldUntil = 0;
    if (rx.active && (pttHoldUntil == 0) && pttAsksTx(status)
        && repeaterChannel(status)) {
        pttHoldUntil = getTick() + PTT_CALL_HOLD_MS;
        dmrDebug_log(DMR_DBG_INFO, "tx: PTT during a call, keying in %u ms",
                     (unsigned)PTT_CALL_HOLD_MS);
    }

    bool play = rx.active && (rx.call.encrypted == false)
             && (pttHoldUntil == 0);
    if (play && (dmrAudio_running() == false)) {
        if (dmrAudio_startRx())
            dmrDebug_log(DMR_DBG_INFO, "audio: voice playback started");
    } else if (play == false) {
        dmrAudio_stopRx();
    }

    /*
     * Pressing the PTT hands over through the OFF state, as the M17 mode does,
     * so the transition into transmission goes through a single place. The
     * call being received is no longer played.
     */
    if (pttAsksTx(status)
        && ((pttHoldUntil == 0) || (getTick() >= pttHoldUntil))) {
        pttHoldUntil = 0;
        dropFns("keyed up");
        dmrAudio_stopRx();
        status->opStatus = OFF;
        return;
    }

    /*
     * One transmission at a time, in this order: the answers owed at once,
     * the data response then a CSBK answer; then the packet being sent; then
     * the signalling service request, whose tries wait for the packet.
     */
    if (answerData(status, rx.active))
        return;

    if (answerFns(status, rx.active))
        return;

    if (sendData(status, rx.active))
        return;

    startService(status);
    if (sendService(status, rx.active))
        return;

    /*
     * Reception runs on the baseband's own thread: this step only hands its
     * state over and lets it notice a call or a transmission winding down.
     */
    sleepFor(0u, 10u);
}

/*
 * A refused key-up is not tried again while the PTT stays down: it would be
 * refused on every step, and said so on the tap every time.
 */
bool OpMode_DMR::pttAsksTx(const rtxStatus_t *const status)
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
 * The Motorola talk reject tone: a steady 605 Hz, for as long as the PTT stays
 * down after a refused key-up, a minute at most.
 */
static const struct rtttl_note TALK_REJECT_TONE[] = { { 605, 60000 } };

void OpMode_DMR::refuseTx(rtxStatus_t *const status, const char *reason)
{
    dmrDebug_log(DMR_DBG_INFO, "tx: refused, %s", reason);
    txRefused = true;
    startRx = true;
    status->opStatus = OFF;

    rejectTone = tones_playNotes(TALK_REJECT_TONE, 1);
}

/*
 * The Motorola talk permit tone, the sign to start talking: G6, C6 and G6 of
 * 35 ms, then E6 of 52 ms.
 */
static const char *const TALK_PERMIT_TONE = "permit:d=32,o=6,b=214:g,c,g,e.";

void OpMode_DMR::startMic()
{
    if (dmrAudio_startTx())
        dmrDebug_log(DMR_DBG_INFO, "audio: microphone encode started");
}

void OpMode_DMR::permitTx(rtxStatus_t *const status)
{
    /*
     * The beeper is not heard while the radio transmits, so the tone plays
     * ahead of the key-up. Without the tone the call keys up at once.
     */
    permitPending = tones_playRtttl(TALK_PERMIT_TONE);
    if (permitPending == false)
        keyUp(status);
}

void OpMode_DMR::permitState(rtxStatus_t *const status)
{
    /* Keeps the interrupt watchdog fed, as dmr_task() is not called. */
    dmr_txTask();

    if (rtx_pttActive() == false) {
        tones_stop();
        permitPending = false;
        startRx = true;
        status->opStatus = OFF;
        return;
    }

    if (tones_playing()) {
        sleepFor(0u, 10u);
        return;
    }

    permitPending = false;

    /* A repeater's downlink can be lost while the tone plays. */
    if (dmr_txReadiness() != DMR_TX_READY) {
        refuseTx(status, "the repeater went away");
        return;
    }

    keyUp(status);
}

/*
 * The link controls sent in the superframes of a transmission: the call's,
 * taking turns with the station's talker alias and position. Set up on the
 * rtx thread before the key-up, used on the baseband's thread while the call
 * is transmitted.
 */
static uint8_t txLc[DMR_LC_LENGTH];
static struct dmrLcRotation txRotation;

/*
 * Error of a position fix per unit of horizontal dilution of precision, in
 * metres: a typical figure for a consumer GPS receiver, as the receivers
 * report no error estimate of their own.
 */
static constexpr uint32_t GPS_ERROR_PER_HDOP = 5;

static void superframeLc(uint8_t *lc)
{
    memcpy(lc, dmrLcRotation_next(&txRotation), DMR_BURST_LC_LENGTH);
}

static const struct dmr_tx_ops TX_OPS = {
    superframeLc,
};

/**
 * Add the station's talker alias to the transmission's link controls, in the
 * format that carries it in the fewest bits.
 *
 * @param text: the alias, UTF-8; nothing is sent for an empty one.
 */
static void addTalkerAlias(const char *text)
{
    if (text[0] == '\0')
        return;

    struct dmrTalkerAlias alias;
    dmrTalkerAlias_setText(&alias, text, dmrTalkerAlias_formatFor(text));

    for (uint8_t i = 0; i < dmrTalkerAlias_lcCount(&alias); i++) {
        uint8_t lc[DMR_LC_LENGTH];
        dmrTalkerAlias_buildLc(&alias, i, lc);
        dmrLcRotation_add(&txRotation, lc);
    }
}

/**
 * Add the station's position to the transmission's link controls, when the
 * GPS is on and has a fix. The fix is read without the state lock, which the
 * rtx thread must not take, as the M17 mode reads it.
 */
static void addPosition()
{
    const gps_t *fix = &state.gps_data;

    if ((state.settings.gps_enabled == false) || (fix->fix_type < FIX_TYPE_2D))
        return;

    struct dmrGpsInfo gps;
    gps.latitude = fix->latitude;
    gps.longitude = fix->longitude;
    gps.error = DMR_POS_ERROR_UNKNOWN;

    // The dilution of precision is reported in hundredths
    if (fix->hdop != 0)
        gps.error = dmr_positionError((fix->hdop * GPS_ERROR_PER_HDOP) / 100);

    uint8_t lc[DMR_LC_LENGTH];
    dmr_buildGpsInfoLc(lc, &gps);
    dmrLcRotation_add(&txRotation, lc);
}

/**
 * Set up the link controls of a transmission: the call's, and taking turns
 * with it the callsign as talker alias, unless it is turned off, and the
 * position.
 *
 * @param status: rtx status the callsign comes from.
 */
static void buildTxRotation(const rtxStatus_t *status)
{
    dmrLcRotation_reset(&txRotation, txLc);

    if (status->dmrTalkerAlias) {
        // The callsign fills its field when it is as long as the field
        char callsign[sizeof(status->source_address) + 1];
        memcpy(callsign, status->source_address,
               sizeof(status->source_address));
        callsign[sizeof(status->source_address)] = '\0';
        addTalkerAlias(callsign);
    }

    addPosition();
}

void OpMode_DMR::keyUp(rtxStatus_t *const status)
{
    platform_ledOff(GREEN);
    platform_ledOn(RED);

    /*
     * The microphone is captured from before the key-up, so that the first
     * voice frames are ready when the headers are over.
     */
    startMic();

    radio_disableRtx();
    radio_enableTx();
    dmr_buildVoiceLc(txLc, status->dmrPrivateCall == 0, status->dmrTalkgroup,
                     status->dmrId);
    buildTxRotation(status);
    dmr_startTx(txLc, &TX_OPS);
}

/*
 * Wake-ups sent before giving up, and the wait for the repeater after each, in
 * milliseconds: OpenGD77's, as the stock firmware takes them from the codeplug.
 */
static const uint8_t WAKEUP_ATTEMPTS = 4;
static const long long WAKEUP_INTERVAL = 600;

void OpMode_DMR::sendWakeup(const rtxStatus_t *const status)
{
    wakeupCount += 1;
    wakeupTick = getTick();
    wakeupSending = true;

    dmrDebug_log(DMR_DBG_INFO, "tx: repeater wake-up %u of %u",
                 (unsigned)wakeupCount, (unsigned)WAKEUP_ATTEMPTS);

    platform_ledOn(RED);
    radio_disableRtx();
    radio_enableTx();
    uint8_t csbk[DMR_CSBK_LENGTH];
    dmr_buildWakeupCsbk(csbk, status->dmrId);
    dmr_startWakeup(csbk);
}

void OpMode_DMR::wakeupState(rtxStatus_t *const status)
{
    /* Keeps the interrupt watchdog fed, as dmr_task() is not called. */
    dmr_txTask();

    /* The wake-up goes out in full before the radio goes back to receive. */
    if (wakeupSending) {
        if (dmr_txActive()) {
            sleepFor(0u, 10u);
            return;
        }

        wakeupSending = false;
        platform_ledOff(RED);
        radio_disableRtx();
        radio_enableRx();
    }

    if ((dataWaking == false) && (serviceWaking == false)
        && (rtx_pttActive() == false)) {
        waking = false;
        startRx = true;
        status->opStatus = OFF;
        return;
    }

    /* The receiver stays on its downlink while the permit tone plays. */
    if (dmr_txReadiness() == DMR_TX_READY) {
        waking = false;
        dmrDebug_log(DMR_DBG_INFO, "tx: the repeater answered");
        if (dataWaking) {
            dataWaking = false;
            transmitData(status);
        } else if (serviceWaking) {
            serviceWaking = false;
            transmitService(status);
        } else {
            permitTx(status);
        }
        return;
    }

    if ((getTick() - wakeupTick) >= WAKEUP_INTERVAL) {
        if (wakeupCount >= WAKEUP_ATTEMPTS) {
            waking = false;
            if (dataWaking) {
                dataWaking = false;
                endData(-EHOSTUNREACH);
            } else if (serviceWaking) {
                serviceWaking = false;
                failService(-EHOSTUNREACH, "the repeater does not answer");
            } else {
                refuseTx(status, "the repeater does not answer");
                return;
            }

            startRx = true;
            status->opStatus = OFF;
            return;
        }

        sendWakeup(status);
    }

    sleepFor(0u, 10u);
}

/*
 * A transmission comes as bursts a slot pair apart, 60 ms. The channel is
 * idle once three in a row are missing.
 */
static constexpr long long CHANNEL_IDLE_GAP = 180;

void OpMode_DMR::dropFns(const char *reason)
{
    pthread_mutex_lock(&rxMutex);
    bool owed = fns.owed;
    fns.owed = false;
    pthread_mutex_unlock(&rxMutex);

    if (owed)
        dmrDebug_log(DMR_DBG_INFO, "fns: not sent, %s", reason);
}

bool OpMode_DMR::answerFns(rtxStatus_t *const status, const bool callActive)
{
    pthread_mutex_lock(&rxMutex);
    struct fnsAnswer owed = fns;
    long long active = channelActive;
    pthread_mutex_unlock(&rxMutex);

    if (owed.owed == false)
        return false;

    long long now = getTick();
    if (owed.asked != fnsAsked) {
        fnsAsked = owed.asked;
        dmrPolite_start(&fnsAccess, now, (uint32_t)now ^ status->dmrId);
    }

    /*
     * Never where transmitting is not allowed, nor through a repeater the
     * radio is not aligned to: waking one up is not worth an answer.
     */
    if (status->txDisable) {
        dropFns("transmit disabled");
        return false;
    }

    if (dmr_txReadiness() != DMR_TX_READY) {
        dropFns("no repeater timing");
        return false;
    }

    bool idle = (callActive == false) && ((now - active) >= CHANNEL_IDLE_GAP);
    switch (dmrPolite_step(&fnsAccess, idle, now)) {
        case DMR_POLITE_SEND:
            break;

        case DMR_POLITE_GIVE_UP:
            dropFns("channel busy");
            return false;

        default:
            return false;
    }

    pthread_mutex_lock(&rxMutex);
    fns.owed = false;
    pthread_mutex_unlock(&rxMutex);

    dmrDebug_log(DMR_DBG_INFO, "tx: csbk answer %02X, %lu ms after asked",
                 (unsigned)(owed.answer[0] & 0x3F),
                 (unsigned long)(now - owed.asked));

    sendCsbk(status, owed.answer);
    return true;
}

void OpMode_DMR::keyTx(rtxStatus_t *const status)
{
    status->opStatus = TX;
    dmrAudio_stopRx();
    platform_ledOff(GREEN);
    platform_ledOn(RED);
    radio_disableRtx();
    radio_enableTx();
}

void OpMode_DMR::sendCsbk(rtxStatus_t *const status, const uint8_t *block)
{
    replying = true;
    keyTx(status);
    dmr_sendCsbk(block);
}

int OpMode_DMR::requestService(const enum dmrService service,
                               const uint32_t dstId)
{
    bool known = (service == DMR_SERVICE_RADIO_CHECK)
              || (service == DMR_SERVICE_CALL_ALERT)
              || (service == DMR_SERVICE_EMERGENCY_ALARM);
    bool toRadio = (dstId != 0) && (dstId <= MAX_DMR_ID);
    if ((known == false)
        || ((service != DMR_SERVICE_EMERGENCY_ALARM) && (toRadio == false)))
        return -EINVAL;

    int ret = 0;
    pthread_mutex_lock(&rxMutex);
    if (modeRunning == false)
        ret = -ENODEV;
    else if ((askedService.service != DMR_SERVICE_NONE)
             || (request.result == DMR_SERVICE_RUNNING))
        ret = -EBUSY;
    else
        askedService = { dstId, service };
    pthread_mutex_unlock(&rxMutex);

    return ret;
}

void OpMode_DMR::startService(const rtxStatus_t *const status)
{
    pthread_mutex_lock(&rxMutex);
    struct serviceAsk ask = askedService;
    askedService.service = DMR_SERVICE_NONE;
    pthread_mutex_unlock(&rxMutex);

    if (ask.service == DMR_SERVICE_NONE)
        return;

    // The alarm goes where the radio's calls go, its talkgroup or contact
    bool group = false;
    if (ask.service == DMR_SERVICE_EMERGENCY_ALARM) {
        ask.dstId = status->dmrTalkgroup;
        group = (status->dmrPrivateCall == 0);
    }

    pthread_mutex_lock(&rxMutex);
    dmrServiceRequest_start(&request, ask.service, ask.dstId, group,
                            status->dmrId, getTick());
    pthread_mutex_unlock(&rxMutex);

    serviceSearching = false;
    dmrDebug_log(DMR_DBG_INFO, "service: %d to %lu asked", (int)ask.service,
                 (unsigned long)ask.dstId);
}

void OpMode_DMR::failService(const int error, const char *reason)
{
    pthread_mutex_lock(&rxMutex);
    dmrServiceRequest_fail(&request, error);
    pthread_mutex_unlock(&rxMutex);

    serviceSearching = false;
    dmrDebug_log(DMR_DBG_INFO, "service: not sent, %s", reason);
}

bool OpMode_DMR::sendService(rtxStatus_t *const status, const bool callActive)
{
    long long now = getTick();

    pthread_mutex_lock(&rxMutex);
    bool due = dmrServiceRequest_due(&request, now);
    long long active = channelActive;
    pthread_mutex_unlock(&rxMutex);

    if (due == false)
        return false;

    /*
     * A packet being sent keeps the channel: waiting for it, on the air, or
     * waiting for its response. The try is sent once it ends, its channel
     * access started over.
     */
    if (dataTx.active) {
        serviceSearching = false;
        return false;
    }

    // Never where transmitting is not allowed, nor from a radio without an ID
    if (status->txDisable) {
        failService(-EPERM, "transmit disabled");
        return false;
    }

    if (status->dmrId == 0) {
        failService(-EINVAL, "no DMR ID");
        return false;
    }

    if (serviceSearching == false) {
        serviceSearching = true;
        dmrPolite_start(&serviceAccess, now, (uint32_t)now ^ status->dmrId);
    }

    bool idle = (callActive == false) && ((now - active) >= CHANNEL_IDLE_GAP);
    switch (dmrPolite_step(&serviceAccess, idle, now)) {
        case DMR_POLITE_SEND:
            break;

        case DMR_POLITE_GIVE_UP:
            failService(-EBUSY, "channel busy");
            return false;

        default:
            return false;
    }

    serviceSearching = false;

    /* Through a repeater not heard, wake it up first, as for a call. */
    switch (dmr_txReadiness()) {
        case DMR_TX_READY:
            transmitService(status);
            return true;

        case DMR_TX_WAKEUP:
            serviceWaking = true;
            waking = true;
            wakeupCount = 0;
            status->opStatus = TX;
            dmrAudio_stopRx();
            sendWakeup(status);
            return true;

        default:
            failService(-ENOTSUP, "no repeater mode on this radio");
            return false;
    }
}

void OpMode_DMR::transmitService(rtxStatus_t *const status)
{
    uint8_t block[DMR_CSBK_LENGTH];

    pthread_mutex_lock(&rxMutex);
    dmrServiceRequest_build(&request, block);
    dmrServiceRequest_sent(&request, getTick());
    uint8_t tries = request.tries;
    pthread_mutex_unlock(&rxMutex);

    dmrDebug_log(DMR_DBG_INFO, "tx: service %02X, try %u",
                 (unsigned)(block[0] & 0x3F), (unsigned)tries);

    sendCsbk(status, block);
}

void OpMode_DMR::replyState(rtxStatus_t *const status)
{
    /* Keeps the interrupt watchdog fed, as dmr_task() is not called. */
    dmr_txTask();

    if (dmr_txActive()) {
        sleepFor(0u, 10u);
        return;
    }

    replying = false;
    platform_ledOff(RED);
    startRx = true;
    status->opStatus = OFF;
}

void OpMode_DMR::txState(rtxStatus_t *const status)
{
    if (startTx) {
        startTx = false;

#ifdef CONFIG_DMR_NO_VOICE
        /*
         * No vocoder on this radio: a voice call has no voice to send, so the
         * PTT is refused. Data, signalling and reception are unaffected.
         */
        refuseTx(status, "no DMR voice on this radio");
        return;
#elif defined(CONFIG_DMR_CODEC_IMAGE)
        /*
         * The vocoder is an image the user installs: refuse the PTT, as
         * above, until there is one.
         */
        if (dmr_codec_available() == false) {
            refuseTx(status, "no DMR vocoder image installed");
            return;
        }
#endif

        /*
         * Refuse to key up without a DMR ID: transmitting as ID zero would put
         * an unidentified call on the air. Say so on the tap, as an unexplained
         * dead PTT is otherwise a puzzle, and fall back to reception.
         */
        if (status->dmrId == 0) {
            refuseTx(status, "no DMR ID set (Settings > DMR > DMR ID)");
            return;
        }

        /*
         * Through a repeater the bursts follow its timing: one that is not
         * heard is woken up first.
         */
        switch (dmr_txReadiness()) {
            case DMR_TX_READY:
                /*
                 * The receiver is on while the permit tone plays, as after a
                 * wake-up: a repeater's downlink stays followed.
                 */
                permitTx(status);
                if (permitPending)
                    radio_enableRx();
                break;

            case DMR_TX_WAKEUP:
                waking = true;
                wakeupCount = 0;
                sendWakeup(status);
                return;

            default:
                refuseTx(status, "no repeater mode on this radio");
                return;
        }
    }

    if (waking) {
        wakeupState(status);
        return;
    }

    if (replying) {
        replyState(status);
        return;
    }

    if (dataSending) {
        dataState(status);
        return;
    }

    if (permitPending) {
        permitState(status);
        return;
    }

    /*
     * Periodic transmit housekeeping: keeps the interrupt watchdog fed while
     * dmr_task(), which normally feeds it, is not called.
     */
    dmr_txTask();

    /*
     * A release, or the transmit timeout (T_TO, ETSI TS 102 361-2 clause 6.1,
     * page 55) withdrawing the PTT: the call ends at the end of its
     * superframe, with its terminator.
     */
    if (rtx_pttActive() == false)
        dmr_stopTx();

    /*
     * The baseband sends the terminator and returns the chip to reception on
     * its own; wait for it to finish before handing back so the terminator is
     * not cut off. It takes no more frames from then on, so the capture stops.
     */
    if (dmr_txActive() == false) {
        dmrAudio_stopTx();
        platform_ledOff(RED);

        /* Timed out: no new transmission until the PTT is pressed again. */
        if (rtx_txTimedOut()) {
            refuseTx(status, "transmit timeout");
            return;
        }

        startRx = true;
        status->opStatus = OFF;
        return;
    }

    sleepFor(0u, 10u);
}

int OpMode_DMR::addPacketRx(struct pktDesc *packet)
{
    if ((packet->buffer == NULL) || (packet->size <= DMR_TEXT_PKT_HEADER))
        return -EINVAL;

    if (rxPktQueue.tryPush(packet) != 0)
        return -EAGAIN;

    return 0;
}

int OpMode_DMR::addPacketTx(struct pktDesc *packet)
{
    if ((packet->buffer == NULL) || (packet->size <= DMR_TEXT_PKT_HEADER))
        return -EINVAL;

    struct pktDesc *expected = nullptr;
    if (currTxPkt.compare_exchange_strong(expected, packet) == false)
        return -EBUSY;

    return 0;
}

int OpMode_DMR::lastText(struct dmrDataItem *item, char *text,
                         const size_t size)
{
    if ((data == nullptr) || (size == 0))
        return -ENODATA;

    pthread_mutex_lock(&rxMutex);
    int count = data->texts;
    *item = data->lastItem;
    strncpy(text, data->lastText, size - 1);
    text[size - 1] = '\0';
    pthread_mutex_unlock(&rxMutex);

    return count;
}

void OpMode_DMR::cancelPackets()
{
    struct pktDesc *pkt;

    while (rxPktQueue.tryPop(pkt) == 0)
        setPktError(pkt, -ECANCELED);

    setPktError(currTxPkt.exchange(nullptr), -ECANCELED);

    dataInternal = false;
}

/*
 * The response is late once its sender stopped waiting: T_RspnsWait, as the
 * longest one ETSI suggests.
 */
static const long long REPLY_LATE = DMR_DATA_RESPONSE_WAIT;

bool OpMode_DMR::answerData(rtxStatus_t *const status, const bool callActive)
{
    if (data == nullptr)
        return false;

    long long now = getTick();

    pthread_mutex_lock(&rxMutex);
    dataEnded(dmrDataRx_expire(&dataRx, now), now);
    struct dataReply owed = reply;
    reply.count = 0;
    struct dmrDataResponse response = dataResponse;
    bool answered = responseNew;
    responseNew = false;
    pthread_mutex_unlock(&rxMutex);

    if (answered)
        dmrDataTx_response(&dataTx, &response);

    if (owed.count == 0)
        return false;

    /* Never where transmitting is not allowed, nor over a call. */
    const char *drop = nullptr;
    if (status->txDisable)
        drop = "transmit disabled";
    else if (callActive)
        drop = "a call is received";
    else if (dmr_txReadiness() != DMR_TX_READY)
        drop = "no repeater timing";
    else if ((now - owed.at) > REPLY_LATE)
        drop = "too late";

    if (drop != nullptr) {
        dmrDebug_log(DMR_DBG_INFO, "data: response not sent, %s", drop);
        return false;
    }

    dmrDebug_log(DMR_DBG_INFO, "tx: data response, %lu ms after the packet",
                 (unsigned long)(now - owed.at));

    memcpy(data->replyBursts, owed.bursts, sizeof(owed.bursts));
    replying = true;
    keyTx(status);
    if (dmr_sendData(data->replyBursts, owed.count) < 0)
        dmrDebug_log(DMR_DBG_INFO, "data: response refused by the baseband");

    return true;
}

/*
 * A packet's bursts go a slot pair apart, 60 ms: one longer on the air than
 * the transmit timeout allows is refused.
 */
static const uint32_t DATA_BURST_AIR = 60;

int OpMode_DMR::startText(const rtxStatus_t *const status, struct pktDesc *pkt,
                          const long long now)
{
    const struct dmrTextPacket *packet =
        static_cast<const struct dmrTextPacket *>(pkt->buffer);
    size_t room = pkt->size - DMR_TEXT_PKT_HEADER;

    if (status->dmrId == 0)
        return -EADDRNOTAVAIL;

    if (memchr(packet->text, '\0', room) == NULL)
        return -EINVAL;

    struct dmrTextSend msg = {};
    msg.text = packet->text;
    msg.dstId = packet->dstId;
    msg.srcId = status->dmrId;
    msg.ident = ipIdent++;
    msg.format = packet->format;
    msg.rate = packet->rate;
    msg.sendSeq = sendSeq;
    msg.tmsSeq = tmsSeq;
    msg.group = packet->group;
    msg.confirmed = packet->confirmed && (packet->group == 0);

    int count = dmrData_buildText(&msg, DMR_DATA_PREAMBLES, data->scratch,
                                  data->txBursts, DMR_DATA_TX_MAX_BURSTS);
    if (count < 0)
        return count;

    uint32_t air = count * DATA_BURST_AIR;
    if ((status->txTimeout != 0) && (air > (status->txTimeout * 1000u)))
        return -EMSGSIZE;

    // A defined short data response carries no N(S)
    uint8_t seq = (msg.format == DMR_TEXT_DEFINED) ? 0 : sendSeq;
    if (msg.confirmed)
        sendSeq = (sendSeq + 1) % 8;
    if (msg.format == DMR_TEXT_TMS)
        tmsSeq = (tmsSeq + 1) % 32;

    dataBursts = count;
    dataInternal = false;
    dmrDataTx_start(&dataTx, msg.confirmed, msg.dstId, seq, now,
                    (uint32_t)now ^ status->dmrId);
    dmrDebug_log(DMR_DBG_INFO, "data: text to %s%lu, %u bursts",
                 msg.group ? "group " : "", (unsigned long)msg.dstId,
                 (unsigned)count);
    return 0;
}

void OpMode_DMR::startData(const rtxStatus_t *const status, const long long now)
{
    pthread_mutex_lock(&rxMutex);
    struct tmsAckOwed ack = tmsAck;
    if (ack.owed && (now >= ack.at))
        tmsAck.owed = false;
    pthread_mutex_unlock(&rxMutex);

    /* TMS acknowledgements go confirmed: BrandMeister ignores others. */
    if (ack.owed && (now >= ack.at)) {
        struct dmrTextSend msg = {};
        msg.dstId = ack.dstId;
        msg.srcId = status->dmrId;
        msg.ident = ipIdent++;
        msg.format = DMR_TEXT_TMS;
        msg.rate = DMR_RATE_3_4;
        msg.sendSeq = sendSeq;
        msg.tmsSeq = ack.seq;
        msg.confirmed = 1;

        int count = dmrData_buildTmsAck(&msg, DMR_DATA_PREAMBLES, data->scratch,
                                        data->txBursts, DMR_DATA_TX_MAX_BURSTS);
        if ((count < 0) || (status->dmrId == 0) || status->txDisable)
            return;

        dataBursts = count;
        dataInternal = true;
        dmrDataTx_start(&dataTx, true, msg.dstId, sendSeq, now,
                        (uint32_t)now ^ status->dmrId);
        sendSeq = (sendSeq + 1) % 8;
        dmrDebug_log(DMR_DBG_INFO, "data: TMS acknowledgement to %lu",
                     (unsigned long)msg.dstId);
        return;
    }

    struct pktDesc *pkt = currTxPkt.load();
    if (pkt == nullptr)
        return;

    /* Packets bypass the PTT gate, but never the hard transmit lockout. */
    int ret = status->txDisable ? -EPERM : startText(status, pkt, now);
    if (ret < 0) {
        dmrDebug_log(DMR_DBG_INFO, "data: text not sent, error %d", ret);
        setPktError(currTxPkt.exchange(nullptr), ret);
    }
}

bool OpMode_DMR::sendData(rtxStatus_t *const status, const bool callActive)
{
    if (data == nullptr)
        return false;

    long long now = getTick();
    if (dataTx.active == 0)
        startData(status, now);

    if (dataTx.active == 0)
        return false;

    pthread_mutex_lock(&rxMutex);
    long long active = channelActive;
    pthread_mutex_unlock(&rxMutex);

    bool idle = (callActive == false) && ((now - active) >= CHANNEL_IDLE_GAP);
    switch (dmrDataTx_step(&dataTx, idle, now)) {
        case DMR_DATA_TX_DONE:
            endData(0);
            return false;

        case DMR_DATA_TX_FAILED:
            endData(dataTx.error);
            return false;

        case DMR_DATA_TX_SEND:
            break;

        default:
            return false;
    }

    if (status->txDisable) {
        endData(-EPERM);
        return false;
    }

    switch (dmr_txReadiness()) {
        case DMR_TX_READY:
            transmitData(status);
            return true;

        case DMR_TX_WAKEUP:
            dataWaking = true;
            waking = true;
            wakeupCount = 0;
            status->opStatus = TX;
            dmrAudio_stopRx();
            sendWakeup(status);
            return true;

        default:
            endData(-ENOTSUP);
            return false;
    }
}

void OpMode_DMR::transmitData(rtxStatus_t *const status)
{
    dmrDebug_log(DMR_DBG_INFO, "tx: data, %u bursts, try %u",
                 (unsigned)dataBursts, (unsigned)dataTx.tries);

    keyTx(status);

    int ret = dmr_sendData(data->txBursts, dataBursts);
    if (ret < 0) {
        endData(ret);
        platform_ledOff(RED);
        startRx = true;
        status->opStatus = OFF;
        return;
    }

    dataSending = true;
}

void OpMode_DMR::dataState(rtxStatus_t *const status)
{
    /* Keeps the interrupt watchdog fed, as dmr_task() is not called. */
    dmr_txTask();

    if (dmr_txActive()) {
        sleepFor(0u, 10u);
        return;
    }

    dataSending = false;
    dmrDataTx_sent(&dataTx, getTick());
    if (dataTx.active == 0)
        endData(0);

    platform_ledOff(RED);
    startRx = true;
    status->opStatus = OFF;
}

void OpMode_DMR::endData(const int error)
{
    dataTx.active = 0;
    dataTx.onAir = 0;
    dataTx.waiting = 0;

    if (error < 0)
        dmrDebug_log(DMR_DBG_INFO, "data: failed, error %d", error);
    else
        dmrDebug_log(DMR_DBG_INFO, "data: sent");

    if (dataInternal) {
        dataInternal = false;
        return;
    }

    struct pktDesc *pkt = currTxPkt.exchange(nullptr);
    if (pkt == nullptr)
        return;

    if (error < 0) {
        setPktError(pkt, error);
        return;
    }

    pkt->res = pkt->size;
    pkt->status = PKT_STATUS_DONE;
}

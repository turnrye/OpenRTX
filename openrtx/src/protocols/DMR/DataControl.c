/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/DataControl.h"
#include "protocols/DMR/Csbk.h"
#include <errno.h>
#include <string.h>

/* Octets of the retry flags block, C_RDATA, as one rate 1/2 block holds. */
#define RETRY_BLOCK DMR_BLOCK_1_2_LENGTH

/* Octets of a header or a CSBK handed to the baseband, its CRC included. */
#define CONTROL_LENGTH DMR_DATA_HEADER_LENGTH

/* Octets of a block by rate, the baseband's. */
static const uint8_t blockLength[] = {
    [DMR_RATE_1_2] = DMR_BLOCK_1_2_LENGTH,
    [DMR_RATE_3_4] = DMR_BLOCK_3_4_LENGTH,
    [DMR_RATE_1] = DMR_BLOCK_1_LENGTH,
};

/* ----------------------------------------------------------- reception */

void dmrDataRx_init(struct dmrDataRx *rx, struct dmrDataPacket *packet,
                    uint8_t *work, const size_t workSize)
{
    memset(rx, 0, sizeof(*rx));
    memset(packet, 0, sizeof(*packet));
    rx->packet = packet;
    rx->work = work;
    rx->workSize = workSize;
}

/**
 * Tell the rate of a data block from its data type.
 *
 * @param dataType: data type of the burst.
 * @param rate: set to the rate.
 * @return true for a data block.
 */
static bool blockRate(const enum dmrDataType dataType, enum dmrDataRate *rate)
{
    switch (dataType) {
        case DMR_DATA_RATE_HALF:
            *rate = DMR_RATE_1_2;
            return true;
        case DMR_DATA_RATE_3_4:
            *rate = DMR_RATE_3_4;
            return true;
        case DMR_DATA_RATE_1:
            *rate = DMR_RATE_1;
            return true;
        default:
            return false;
    }
}

/** Tell whether the filter takes a packet sent to an address. */
static bool wanted(const struct dmrDataHeader *header,
                   const struct dmrRxFilter *filter)
{
    if (filter->promiscuous)
        return true;

    if (header->group)
        return header->dstId == filter->talkgroup;

    return header->dstId == filter->ownId;
}

/** Tell whether a packet asks this radio for a response. */
static bool asksResponse(const struct dmrDataHeader *header,
                         const uint32_t ownId)
{
    return dmrDataHeader_confirmedBlocks(header) && (header->group == 0)
        && (header->dstId == ownId);
}

/**
 * Check the message CRC of a complete packet, with the MNIS rule for one
 * behind an MNIS header, and keep its user data.
 */
static void checkPacket(struct dmrDataRx *rx)
{
    struct dmrDataPacket *p = rx->packet;

    rx->isMnis = (p->hasProprietary != 0) && dmrMnis_isHeader(&p->proprietary);
    if (rx->isMnis) {
        rx->crcOk = dmrMnis_finish(p, rx->work, rx->workSize, &rx->mnis) == 0;
        return;
    }

    rx->crcOk = dmrDataPacket_finish(p, &rx->payload, &rx->length) == 0;
}

/**
 * End the packet: tell how, and keep a confirmed one that missed blocks
 * waiting for its retry.
 */
static enum dmrDataRxEnd endPacket(struct dmrDataRx *rx)
{
    struct dmrDataPacket *p = rx->packet;
    const struct dmrDataHeader *h = &p->header;
    bool complete = dmrDataPacket_complete(p);

    rx->taking = 0;
    rx->ended = 1;
    rx->crcOk = 0;
    if (complete)
        checkPacket(rx);

    /* The packet stays active for its response to be built. */
    if ((complete == false) || (rx->crcOk == 0))
        return DMR_DATA_RX_BROKEN;

    rx->ended = 0;

    bool repeat = dmrDataHeader_confirmedBlocks(h) && rx->hasLast
               && (rx->lastSrc == h->srcId) && (rx->lastSeq == h->sendSeq);
    if (repeat)
        return DMR_DATA_RX_REPEAT;

    /* Owed only once delivered: see dmrDataRx_delivered(). */
    rx->owed = 0;
    return DMR_DATA_RX_PACKET;
}

/**
 * Tell whether a header starts the selective retry of a confirmed packet
 * still missing blocks: F clear, ETSI TS 102 361-3 clause 5.4.2.1.
 */
static bool isRetry(const struct dmrDataRx *rx, const struct dmrDataHeader *h)
{
    const struct dmrDataHeader *p = &rx->packet->header;

    return rx->ended && rx->packet->active && (h->fullMessage == 0)
        && (h->format == p->format) && (h->srcId == p->srcId)
        && (h->dstId == p->dstId) && (h->sendSeq == p->sendSeq);
}

static enum dmrDataRxEnd takeResponse(struct dmrDataRx *rx,
                                      const struct dmrDataHeader *h,
                                      const struct dmrRxFilter *filter)
{
    if ((h->group != 0) || (h->dstId != filter->ownId))
        return DMR_DATA_RX_NONE;

    rx->response.srcId = h->srcId;
    rx->response.respClass = h->respClass;
    rx->response.respType = h->respType;
    rx->response.sendSeq = h->respStatus;
    return DMR_DATA_RX_RESPONSE;
}

static enum dmrDataRxEnd takeHeader(struct dmrDataRx *rx,
                                    const struct dmrBurst *burst,
                                    const struct dmrRxFilter *filter,
                                    const long long now)
{
    struct dmrDataHeader h;
    struct dmrDataPacket *p = rx->packet;

    if (dmrDataHeader_parse(burst->data, &h) != 0)
        return DMR_DATA_RX_NONE;

    if (h.format == DMR_DPF_RESPONSE) {
        rx->taking = 0;
        return takeResponse(rx, &h, filter);
    }

    if (h.format == DMR_DPF_PROPRIETARY) {
        if (rx->taking && (dmrDataPacket_addHeader(p, &h) == 0)) {
            rx->seen += 1;
            rx->lastTick = now;
        }

        return DMR_DATA_RX_NONE;
    }

    if (h.resync)
        rx->hasLast = 0;

    rx->lastTick = now;
    rx->seen = 0;
    rx->expected = h.blocks;

    if (isRetry(rx, &h)) {
        rx->taking = 1;
        rx->owed = 0;
        return DMR_DATA_RX_NONE;
    }

    rx->taking = 0;
    rx->ended = 0;
    rx->owed = 0;
    if (wanted(&h, filter) == false)
        return DMR_DATA_RX_NONE;

    if (dmrDataPacket_start(p, &h) != 0)
        return DMR_DATA_RX_NONE;

    rx->taking = 1;
    rx->toUs = asksResponse(&h, filter->ownId);
    rx->owed = rx->toUs;
    return DMR_DATA_RX_NONE;
}

/**
 * Account for the blocks lost since the last burst: the bursts of a packet
 * come a slot pair apart, so a longer gap stands for bursts missing.
 */
static void skipLost(struct dmrDataRx *rx, const long long now)
{
    bool confirmed = dmrDataHeader_confirmedBlocks(&rx->packet->header);
    long long gap = now - rx->lastTick;
    long long lost =
        ((gap + (DMR_DATA_BURST_PERIOD / 2)) / DMR_DATA_BURST_PERIOD) - 1;

    for (long long i = 0; (i < lost) && (rx->seen < rx->expected); i++) {
        if (confirmed == false)
            dmrDataPacket_skipBlock(rx->packet);
        rx->seen += 1;
    }
}

static enum dmrDataRxEnd takeBlock(struct dmrDataRx *rx,
                                   const struct dmrBurst *burst,
                                   const enum dmrDataRate rate,
                                   const long long now)
{
    struct dmrDataPacket *p = rx->packet;
    bool confirmed = dmrDataHeader_confirmedBlocks(&p->header);

    if ((rx->taking == 0) || (burst->length < blockLength[rate]))
        return DMR_DATA_RX_NONE;

    skipLost(rx, now);
    rx->lastTick = now;
    rx->seen += 1;

    /* A block the baseband could not decode keeps its place, or is asked
     * for again. */
    if (burst->crcOk)
        dmrDataPacket_addBlock(p, rate, burst->data);
    else if (confirmed == false)
        dmrDataPacket_skipBlock(p);

    if (dmrDataPacket_complete(p) || (rx->seen >= rx->expected))
        return endPacket(rx);

    return DMR_DATA_RX_NONE;
}

enum dmrDataRxEnd dmrDataRx_take(struct dmrDataRx *rx,
                                 const struct dmrBurst *burst,
                                 const struct dmrRxFilter *filter,
                                 const long long now)
{
    enum dmrDataRate rate;

    if (burst->kind != DMR_BURST_DATA)
        return DMR_DATA_RX_NONE;

    if (burst->dataType == DMR_DATA_HEADER) {
        if ((burst->crcOk == false) || (burst->length < DMR_DATA_HEADER_LENGTH))
            return DMR_DATA_RX_NONE;

        return takeHeader(rx, burst, filter, now);
    }

    if (blockRate(burst->dataType, &rate))
        return takeBlock(rx, burst, rate, now);

    return DMR_DATA_RX_NONE;
}

enum dmrDataRxEnd dmrDataRx_expire(struct dmrDataRx *rx, const long long now)
{
    if ((rx->taking == 0) || ((now - rx->lastTick) < DMR_DATA_RX_TIMEOUT))
        return DMR_DATA_RX_NONE;

    return endPacket(rx);
}

void dmrDataRx_delivered(struct dmrDataRx *rx)
{
    const struct dmrDataHeader *h = &rx->packet->header;

    if (dmrDataHeader_confirmedBlocks(h) == false)
        return;

    rx->lastSrc = h->srcId;
    rx->lastSeq = h->sendSeq;
    rx->hasLast = 1;
    rx->owed = rx->toUs;
}

bool dmrDataRx_responseOwed(const struct dmrDataRx *rx)
{
    return rx->owed != 0;
}

int dmrDataRx_buildResponse(struct dmrDataRx *rx, const uint32_t ownId,
                            struct dmrDataBurst *bursts)
{
    struct dmrDataHeader h;
    uint8_t flags[DMR_RETRY_FLAGS_LENGTH];
    int count = 1;

    if (rx->owed == 0)
        return -EPROTO;

    rx->owed = 0;
    int ret = dmrDataPacket_buildResponse(rx->packet, ownId, rx->crcOk != 0, &h,
                                          flags);
    if (ret < 0)
        return ret;

    memset(bursts, 0, 2 * sizeof(*bursts));
    if (ret == 1) {
        uint8_t block[RETRY_BLOCK];
        if (dmrData_buildBlocks(&h, DMR_RATE_1_2, flags, sizeof(flags), block,
                                sizeof(block))
            != 1)
            return -EMSGSIZE;

        bursts[1].dataType = DMR_DATA_RATE_HALF;
        memcpy(bursts[1].octets, block, sizeof(block));
        count = 2;
    }

    bursts[0].dataType = DMR_DATA_HEADER;
    dmrDataHeader_build(&h, bursts[0].octets);

    return count;
}

const struct dmrDataResponse *dmrDataRx_response(const struct dmrDataRx *rx)
{
    return &rx->response;
}

/** Read what a UDP datagram carries, by its destination port. */
static int readDatagram(const struct dmrUdpDatagram *dg,
                        struct dmrDataItem *item, char *text, const size_t size)
{
    int ret;

    switch (dg->dstPort) {
        case DMR_PORT_TEXT:
        case DMR_PORT_TMS:
            item->content = DMR_CONTENT_TEXT;
            item->format = (dg->dstPort == DMR_PORT_TMS) ? DMR_TEXT_TMS :
                                                           DMR_TEXT_ETSI;
            ret = dmrText_parseUdp(dg, text, size);
            if ((ret == 0) || (ret == -ENOSPC))
                item->tmsAck = dmrText_tmsAckRequest(dg, &item->tmsSequence)
                            == 0;
            return (ret == -ENOSPC) ? 0 : ret;

        case DMR_PORT_LRRP:
            item->content = DMR_CONTENT_LOCATION;
            return dmrLrrp_parse(dg->payload, dg->length, &item->location);

        case DMR_PORT_LIP:
            item->content = DMR_CONTENT_LOCATION;
            return dmrLip_parse(dg->payload, dg->length, &item->location);

        default:
            return -ENOTSUP;
    }
}

/** Read what a packet behind an MNIS header carries, by its application. */
static int readMnis(const struct dmrDataRx *rx, struct dmrDataItem *item)
{
    const struct dmrUdpDatagram *dg = &rx->mnis.udp;

    switch (rx->mnis.app) {
        case DMR_MNIS_LOCATION:
        case DMR_MNIS_LRRP:
            item->content = DMR_CONTENT_LOCATION;
            return dmrLrrp_parse(dg->payload, dg->length, &item->location);

        default:
            return -ENOTSUP;
    }
}

int dmrDataRx_read(const struct dmrDataRx *rx, struct dmrDataItem *item,
                   char *text, const size_t size)
{
    const struct dmrDataHeader *h = &rx->packet->header;
    struct dmrUdpDatagram dg;
    int ret;

    memset(item, 0, sizeof(*item));
    text[0] = '\0';
    item->srcId = h->srcId;
    item->dstId = h->dstId;
    item->group = h->group;
    item->confirmed = dmrDataHeader_confirmedBlocks(h);

    if (rx->isMnis)
        return readMnis(rx, item);

    switch (h->sap) {
        case DMR_SAP_IP:
            ret = dmrUdp_parse(rx->payload, rx->length, &dg);
            break;

        case DMR_SAP_UDP_HC:
            ret = dmrUdp_parseCompressed(h, rx->payload, rx->length, &dg);
            break;

        case DMR_SAP_SHORT_DATA:
            if (h->format != DMR_DPF_DEFINED)
                return -ENOTSUP;

            item->content = DMR_CONTENT_TEXT;
            item->format = DMR_TEXT_DEFINED;
            ret = dmrText_parseDefined(h, rx->payload, rx->length, text, size);
            return (ret == -ENOSPC) ? 0 : ret;

        default:
            return -ENOTSUP;
    }

    if (ret < 0)
        return ret;

    return readDatagram(&dg, item, text, size);
}

/* -------------------------------------------------------- transmission */

/** Build the data header of a text message, with its format's fields. */
static void textHeader(const struct dmrTextSend *msg, struct dmrDataHeader *h)
{
    memset(h, 0, sizeof(*h));
    h->dstId = msg->dstId;
    h->srcId = msg->srcId;
    h->group = msg->group;
    h->fullMessage = 1;
    h->response = msg->confirmed;

    if (msg->format == DMR_TEXT_DEFINED) {
        h->format = DMR_DPF_DEFINED;
        h->sap = DMR_SAP_SHORT_DATA;
        h->ddFormat = DMR_DD_ISO8859_1;
        return;
    }

    h->format = msg->confirmed ? DMR_DPF_CONFIRMED : DMR_DPF_UNCONFIRMED;
    h->sap = DMR_SAP_IP;
    h->sendSeq = msg->sendSeq;
}

/** Wrap an application payload in a UDP datagram, in place at its end. */
static int wrapUdp(const struct dmrTextSend *msg, const uint16_t port,
                   const uint8_t *payload, const size_t length, uint8_t *out,
                   const size_t size)
{
    struct dmrUdpDatagram dg;

    memset(&dg, 0, sizeof(dg));
    dg.payload = payload;
    dg.length = length;
    dg.srcIp = dmrIp_address(msg->srcId, false);
    dg.dstIp = dmrIp_address(msg->dstId, msg->group != 0);
    dg.srcPort = port;
    dg.dstPort = port;
    dg.ident = msg->ident;

    return dmrUdp_build(&dg, out, size);
}

/** Build the bursts of a packet from its header and its user data. */
static int buildBursts(struct dmrDataHeader *h, const enum dmrDataRate rate,
                       const uint8_t *payload, const size_t length,
                       const uint8_t preambles, uint8_t *blocks,
                       const size_t blocksSize, struct dmrDataBurst *bursts,
                       const size_t capacity)
{
    if ((rate != DMR_RATE_1_2) && (rate != DMR_RATE_3_4))
        return -ENOTSUP;

    int count = dmrData_buildBlocks(h, rate, payload, length, blocks,
                                    blocksSize);
    if (count < 0)
        return count;

    size_t total = (size_t)preambles + 1 + count;
    if (total > capacity)
        return -EMSGSIZE;

    memset(bursts, 0, total * sizeof(*bursts));
    for (uint8_t i = 0; i < preambles; i++) {
        struct dmrPreCsbk pre;
        struct dmrCsbk csbk;

        pre.dstId = h->dstId;
        pre.srcId = h->srcId;
        pre.blocksToFollow = total - 1 - i;
        pre.dataFollows = true;
        pre.groupTarget = h->group != 0;
        dmrCsbk_buildPreCsbk(&csbk, &pre);

        bursts[i].dataType = DMR_DATA_CSBK;
        dmrCsbk_build(&csbk, bursts[i].octets);
    }

    struct dmrDataBurst *header = &bursts[preambles];
    header->dataType = DMR_DATA_HEADER;
    dmrDataHeader_build(h, header->octets);

    uint8_t type = (rate == DMR_RATE_1_2) ? DMR_DATA_RATE_HALF :
                                            DMR_DATA_RATE_3_4;
    for (int n = 0; n < count; n++) {
        struct dmrDataBurst *b = &bursts[preambles + 1 + n];
        b->dataType = type;
        memcpy(b->octets, &blocks[n * blockLength[rate]], blockLength[rate]);
    }

    return total;
}

/** Build the user data of a text message in the scratch room. */
static int textPayload(const struct dmrTextSend *msg, uint8_t *scratch)
{
    static const size_t UDP_HEADERS = DMR_IPV4_HEADER_LENGTH
                                    + DMR_UDP_HEADER_LENGTH;
    uint8_t *app = &scratch[DMR_DATA_TX_MAX_PAYLOAD];
    size_t room = DMR_DATA_TX_MAX_PAYLOAD - UDP_HEADERS;
    int length;

    switch (msg->format) {
        case DMR_TEXT_DEFINED:
            return dmrText_buildDefined(DMR_DD_ISO8859_1, msg->text, scratch,
                                        DMR_DATA_TX_MAX_PAYLOAD);

        case DMR_TEXT_ETSI:
            length = dmrText_buildEtsi(msg->text, app, room);
            break;

        case DMR_TEXT_TMS:
            length = dmrText_buildTms(msg->text, msg->tmsSeq, app, room);
            break;

        default:
            return -ENOTSUP;
    }

    if (length < 0)
        return length;

    uint16_t port = (msg->format == DMR_TEXT_TMS) ? DMR_PORT_TMS :
                                                    DMR_PORT_TEXT;
    return wrapUdp(msg, port, app, length, scratch, DMR_DATA_TX_MAX_PAYLOAD);
}

/*
 * The scratch room holds the user data first, the application payload
 * behind it while the datagram is built, then the blocks behind both.
 */
#define BLOCKS_OFFSET (2 * DMR_DATA_TX_MAX_PAYLOAD)

int dmrData_buildText(const struct dmrTextSend *msg, const uint8_t preambles,
                      uint8_t *scratch, struct dmrDataBurst *bursts,
                      const size_t capacity)
{
    struct dmrDataHeader h;

    int length = textPayload(msg, scratch);
    if (length < 0)
        return length;

    textHeader(msg, &h);
    return buildBursts(&h, msg->rate, scratch, length, preambles,
                       &scratch[BLOCKS_OFFSET],
                       DMR_DATA_TX_SCRATCH - BLOCKS_OFFSET, bursts, capacity);
}

int dmrData_buildTmsAck(const struct dmrTextSend *msg, const uint8_t preambles,
                        uint8_t *scratch, struct dmrDataBurst *bursts,
                        const size_t capacity)
{
    struct dmrDataHeader h;
    uint8_t *app = &scratch[DMR_DATA_TX_MAX_PAYLOAD];

    int ack = dmrText_buildTmsAck(msg->tmsSeq, app, DMR_DATA_TX_MAX_PAYLOAD);
    if (ack < 0)
        return ack;

    int length = wrapUdp(msg, DMR_PORT_TMS, app, ack, scratch,
                         DMR_DATA_TX_MAX_PAYLOAD);
    if (length < 0)
        return length;

    textHeader(msg, &h);
    h.format = msg->confirmed ? DMR_DPF_CONFIRMED : DMR_DPF_UNCONFIRMED;
    h.sap = DMR_SAP_IP;
    h.sendSeq = msg->sendSeq;
    return buildBursts(&h, msg->rate, scratch, length, preambles,
                       &scratch[BLOCKS_OFFSET],
                       DMR_DATA_TX_SCRATCH - BLOCKS_OFFSET, bursts, capacity);
}

void dmrDataTx_start(struct dmrDataTx *tx, const bool confirmed,
                     const uint32_t dstId, const uint8_t sendSeq,
                     const long long now, const uint32_t seed)
{
    memset(tx, 0, sizeof(*tx));
    tx->active = 1;
    tx->confirmed = confirmed;
    tx->dstId = dstId;
    tx->sendSeq = sendSeq;
    tx->deadline = now + DMR_DATA_TX_LIMIT;
    dmrPolite_start(&tx->access, now, seed);
}

/** Fail the packet. */
static enum dmrDataTxStep fail(struct dmrDataTx *tx, const int error)
{
    tx->active = 0;
    tx->waiting = 0;
    tx->error = error;
    return DMR_DATA_TX_FAILED;
}

/** Try the packet again, after a response asking for it or none at all. */
static enum dmrDataTxStep retry(struct dmrDataTx *tx, const int error,
                                const long long now)
{
    tx->waiting = 0;
    tx->answered = 0;
    if (tx->tries >= DMR_DATA_TX_TRIES)
        return fail(tx, error);

    dmrPolite_start(&tx->access, now, tx->access.random);
    return DMR_DATA_TX_WAIT;
}

/** Act on the response to a confirmed packet, or on its absence. */
static enum dmrDataTxStep awaitResponse(struct dmrDataTx *tx,
                                        const long long now)
{
    if (tx->answered) {
        switch (tx->response.respClass) {
            case DMR_RESPONSE_ACK:
                tx->active = 0;
                tx->waiting = 0;
                return DMR_DATA_TX_DONE;

            case DMR_RESPONSE_SACK:
                return retry(tx, -EIO, now);

            default:
                if (tx->response.respType == DMR_NACK_PACKET_CRC)
                    return retry(tx, -EIO, now);
                return fail(tx, -ECONNREFUSED);
        }
    }

    if (now < tx->responseEnd)
        return DMR_DATA_TX_WAIT;

    return retry(tx, -ETIMEDOUT, now);
}

enum dmrDataTxStep dmrDataTx_step(struct dmrDataTx *tx, const bool idle,
                                  const long long now)
{
    if ((tx->active == 0) || tx->onAir)
        return DMR_DATA_TX_WAIT;

    if (tx->waiting)
        return awaitResponse(tx, now);

    if (now >= tx->deadline)
        return fail(tx, -ETIMEDOUT);

    switch (dmrPolite_step(&tx->access, idle, now)) {
        case DMR_POLITE_SEND:
            tx->tries += 1;
            tx->onAir = 1;
            return DMR_DATA_TX_SEND;

        case DMR_POLITE_GIVE_UP:
            // Searched again until T_DataTxLmt
            dmrPolite_start(&tx->access, now, tx->access.random);
            return DMR_DATA_TX_WAIT;

        default:
            return DMR_DATA_TX_WAIT;
    }
}

void dmrDataTx_sent(struct dmrDataTx *tx, const long long now)
{
    tx->onAir = 0;
    if (tx->confirmed == false) {
        tx->active = 0;
        return;
    }

    tx->waiting = 1;
    tx->answered = 0;
    tx->responseEnd = now + DMR_DATA_RESPONSE_WAIT;
}

void dmrDataTx_response(struct dmrDataTx *tx,
                        const struct dmrDataResponse *response)
{
    if ((tx->waiting == 0) || (response->srcId != tx->dstId)
        || (response->sendSeq != tx->sendSeq))
        return;

    tx->response = *response;
    tx->answered = 1;
}

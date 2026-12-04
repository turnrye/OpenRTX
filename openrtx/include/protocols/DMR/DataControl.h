/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_DATACONTROL_H
#define DMR_DATACONTROL_H

#include "protocols/DMR/Burst.h"
#include "protocols/DMR/CallControl.h"
#include "protocols/DMR/ChannelAccess.h"
#include "protocols/DMR/DataPacket.h"
#include "protocols/DMR/IpDatagram.h"
#include "protocols/DMR/Location.h"
#include "protocols/DMR/Mnis.h"
#include "protocols/DMR/TextMessage.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Packet data on the bursts a baseband hands over and takes: receiving
 * packets, with the response a confirmed one is owed, reading the text or
 * the position they carry, and building and sending ours, ETSI TS 102 361-1
 * clause 8.2 and TS 102 361-3 clause 5.4.
 *
 * A packet's bursts come a slot pair apart on its timeslot. A block the
 * baseband lost shows as a gap: an unconfirmed block keeps its place, so the
 * message CRC tells whether the packet came whole; a confirmed one is asked
 * for again with a selective response. A confirmed packet to this radio is
 * answered when it ends, with no channel access wait: ETSI TS 102 361-3
 * clause 5.4 (page 23) has the response sent impolitely through a
 * repeater, impolitely or politely in direct mode, and the sender waits for
 * it only T_RspnsWait, 180 ms recommended (annex A.1, page 46).
 */

/** Time between two bursts of a packet on its timeslot, ms: a slot pair. */
#define DMR_DATA_BURST_PERIOD 60

/**
 * Time without a burst after which a packet being received is over, ms: two
 * bursts missing. A lost last block is noticed then, early enough for the
 * response to reach a sender waiting T_RspnsWait.
 */
#define DMR_DATA_RX_TIMEOUT 120

/**
 * Pre_CSBK preambles sent ahead of a packet. ETSI leaves the count open;
 * BrandMeister only answered packets with 12 or more, and MOTOTRBO radios
 * send 15 or 16 (RadioFoundry, docs/spec/dmr-data.md, 12.6.4).
 */
#define DMR_DATA_PREAMBLES 16

/**
 * Most bursts of a packet sent: the preambles, the header, and the blocks of
 * the longest text, DMR_TEXT_MAX_UNITS in a full IPv4 datagram, at rate 1/2
 * confirmed, which carries the least per block.
 */
#define DMR_DATA_TX_MAX_BURSTS (DMR_DATA_PREAMBLES + 1 + 32)

/**
 * Octets of user data the longest text takes: the IPv4 and UDP headers, a
 * TMS header of 6 octets and a CR LF, and DMR_TEXT_MAX_UNITS UTF-16 units.
 */
#define DMR_DATA_TX_MAX_PAYLOAD                             \
    (DMR_IPV4_HEADER_LENGTH + DMR_UDP_HEADER_LENGTH + 6 + 4 \
     + (2 * DMR_TEXT_MAX_UNITS))

/**
 * Octets of room dmrData_buildText() works in: the user data, then its
 * blocks.
 */
#define DMR_DATA_TX_SCRATCH 1024

/**
 * How a received packet ended.
 */
enum dmrDataRxEnd {
    DMR_DATA_RX_NONE,     ///< Nothing ended.
    DMR_DATA_RX_PACKET,   ///< A new packet came whole, its CRC passed.
    DMR_DATA_RX_REPEAT,   ///< A confirmed packet already delivered, again.
    DMR_DATA_RX_BROKEN,   ///< Blocks missing, or the message CRC failed.
    DMR_DATA_RX_RESPONSE, ///< A response to this radio's confirmed data.
};

/**
 * What a packet carried, as dmrDataRx_read() tells.
 */
enum dmrDataContent {
    DMR_CONTENT_TEXT,     ///< A text message.
    DMR_CONTENT_LOCATION, ///< A position report.
};

/**
 * A response to confirmed data, as received.
 */
struct dmrDataResponse {
    uint32_t srcId;    ///< Station answering.
    uint8_t respClass; ///< An enum dmrResponseClass.
    uint8_t respType;  ///< Response type.
    uint8_t sendSeq;   ///< N(S) of the packet answered.
};

/**
 * The text or the position a received packet carried.
 */
struct dmrDataItem {
    struct dmrLocation location; ///< The position, for a location.
    uint32_t srcId;              ///< Sending station.
    uint32_t dstId;              ///< Station or group it was sent to.
    uint8_t content;             ///< An enum dmrDataContent.
    uint8_t format;              ///< An enum dmrTextFormat, for a text.
    uint8_t tmsSequence;         ///< TMS sequence number to acknowledge.
    // clang-format off: it breaks the alignment of the bitfield
    uint8_t group     : 1,       ///< Sent to a group.
            confirmed : 1,       ///< Sent as confirmed data.
            tmsAck    : 1,       ///< A TMS acknowledgement is asked for.
            _reserved : 5;
    // clang-format on
};

/**
 * State of the packet data reception. The packet and the work room are the
 * caller's, so that they can come from the heap for the time the mode runs.
 */
struct dmrDataRx {
    struct dmrDataPacket *packet;    ///< Packet being received.
    uint8_t *work;                   ///< Room to rebuild an MNIS datagram.
    const uint8_t *payload;          ///< User data of the packet that ended.
    size_t workSize;                 ///< Size of the work room.
    size_t length;                   ///< Octets of user data.
    long long lastTick;              ///< When the last burst came, ms.
    struct dmrMnisDatagram mnis;     ///< Datagram behind an MNIS header.
    struct dmrDataResponse response; ///< The last response to this radio.
    uint32_t lastSrc;                ///< Sender of the last delivered packet.
    uint8_t lastSeq;                 ///< Its N(S).
    uint8_t seen;                    ///< Blocks of this transmission gone by.
    uint8_t expected;                ///< Blocks this transmission announced.
    // clang-format off: it breaks the alignment of the bitfield
    uint8_t taking    : 1,           ///< Blocks belong to the packet.
            ended     : 1,           ///< The packet ended, awaiting a retry.
            owed      : 1,           ///< A response is owed for it.
            crcOk     : 1,           ///< Its message CRC passed.
            isMnis    : 1,           ///< It came behind an MNIS header.
            hasLast   : 1,           ///< lastSrc and lastSeq are set.
            toUs      : 1,           ///< It is confirmed data to this radio.
            _reserved : 1;
    // clang-format on
};

/**
 * Octets of the longest text in UTF-8: DMR_TEXT_MAX_UNITS UTF-16 units of
 * up to 3 octets each, and the terminator, rounded up.
 */
#define DMR_TEXT_MAX_OCTETS 384

/**
 * A text message as it crosses the packet descriptor between the operating
 * mode and the layers above: what was received, or what to send.
 */
struct dmrTextPacket {
    uint32_t srcId; ///< Sending station.
    uint32_t dstId; ///< Station or group.
    uint8_t format; ///< An enum dmrTextFormat.
    uint8_t rate;   ///< To send: an enum dmrDataRate.
    // clang-format off: it breaks the alignment of the bitfield
    uint8_t group     : 1, ///< To a group.
            confirmed : 1, ///< As confirmed data.
            _reserved : 6;
    // clang-format on
    uint8_t _unused;                ///< Padding.
    char text[DMR_TEXT_MAX_OCTETS]; ///< The text, UTF-8, terminated.
};

/** Octets of a struct dmrTextPacket ahead of its text. */
#define DMR_TEXT_PKT_HEADER offsetof(struct dmrTextPacket, text)

/**
 * Start receiving packet data afresh.
 * @param rx: reception state.
 * @param packet: room for the packet being received.
 * @param work: room to rebuild an MNIS datagram, at least
 * DMR_DATA_MAX_OCTETS + DMR_MNIS_LEAD_LENGTH octets.
 * @param workSize: size of the work room.
 */
void dmrDataRx_init(struct dmrDataRx *rx, struct dmrDataPacket *packet,
                    uint8_t *work, const size_t workSize);

/**
 * Take a received burst. Headers are taken whether or not the baseband had
 * locked to the transmission, as the first burst of a packet often comes
 * before; those that fail their CRC are not. A packet is followed when the
 * filter takes its destination, as a call would be; a response only when it
 * is sent to the filter's own ID.
 * @param rx: reception state.
 * @param burst: the burst.
 * @param filter: which packets to take.
 * @param now: current time, ms.
 * @return how a packet ended with this burst, if one did.
 */
enum dmrDataRxEnd dmrDataRx_take(struct dmrDataRx *rx,
                                 const struct dmrBurst *burst,
                                 const struct dmrRxFilter *filter,
                                 const long long now);

/**
 * End a packet whose bursts stopped coming, after DMR_DATA_RX_TIMEOUT.
 * @param rx: reception state.
 * @param now: current time, ms.
 * @return DMR_DATA_RX_BROKEN if a packet ended so, else DMR_DATA_RX_NONE.
 */
enum dmrDataRxEnd dmrDataRx_expire(struct dmrDataRx *rx, const long long now);

/**
 * Record that the packet that ended whole was delivered, so that it is not
 * delivered again if its sender, missing the acknowledgement, sends it again.
 * @param rx: reception state.
 */
void dmrDataRx_delivered(struct dmrDataRx *rx);

/**
 * Tell whether the packet that ended is owed a response: it is confirmed
 * data sent to this radio. A packet that ended whole is acknowledged only
 * once delivered.
 * @param rx: reception state.
 * @return true if a response is owed.
 */
bool dmrDataRx_responseOwed(const struct dmrDataRx *rx);

/**
 * Build the response owed to the packet that ended, and forget the debt:
 * an acknowledgement, a selective one listing the blocks missing, or a
 * negative one for a failed message CRC.
 * @param rx: reception state.
 * @param ownId: the radio's DMR ID.
 * @param bursts: destination, at least 2 bursts.
 * @return the number of bursts, -EPROTO if no response is owed.
 */
int dmrDataRx_buildResponse(struct dmrDataRx *rx, const uint32_t ownId,
                            struct dmrDataBurst *bursts);

/**
 * Get the last response to this radio, after DMR_DATA_RX_RESPONSE.
 * @param rx: reception state.
 * @return the response.
 */
const struct dmrDataResponse *dmrDataRx_response(const struct dmrDataRx *rx);

/**
 * Read the text or the position the packet that ended whole carried: ETSI
 * or TMS text over UDP, with a full or a compressed header, defined short
 * data text, LRRP or LIP over UDP, and LRRP behind an MNIS header.
 * @param rx: reception state.
 * @param item: destination for what it carried.
 * @param text: destination for a text, UTF-8.
 * @param size: size of the text destination, at least 1.
 * @return 0 on success, -ENOTSUP for other content, -ENOMSG for a TMS
 * acknowledgement, -ENODATA for a location report without a position,
 * another negative error code for malformed content.
 */
int dmrDataRx_read(const struct dmrDataRx *rx, struct dmrDataItem *item,
                   char *text, const size_t size);

/**
 * What to send as a text message.
 */
struct dmrTextSend {
    const char *text; ///< The text, UTF-8, terminated.
    uint32_t dstId;   ///< Station or group.
    uint32_t srcId;   ///< This radio.
    uint16_t ident;   ///< IPv4 identification.
    uint8_t format;   ///< An enum dmrTextFormat.
    uint8_t rate;     ///< An enum dmrDataRate: rate 1/2 or 3/4.
    uint8_t sendSeq;  ///< N(S), for confirmed data.
    uint8_t tmsSeq;   ///< TMS sequence number.
    // clang-format off: it breaks the alignment of the bitfield
    uint8_t group     : 1, ///< To a group.
            confirmed : 1, ///< As confirmed data.
            _reserved : 6;
    // clang-format on
};

/**
 * Build the bursts of a text message: the Pre_CSBK preambles, the header and
 * the blocks, the message CRC in the last one. ETSI and TMS text go in a
 * UDP datagram with a full IPv4 header, SAP 4, as RadioFoundry sends them
 * to BrandMeister; defined short data, SAP 10, in ISO 8859-1.
 * @param msg: the message.
 * @param preambles: Pre_CSBK preambles ahead of the header.
 * @param scratch: room to build in, DMR_DATA_TX_SCRATCH octets.
 * @param bursts: destination.
 * @param capacity: bursts the destination holds.
 * @return the number of bursts on success, -EMSGSIZE if the text does not
 * fit, -ENOTSUP for a format or a rate not sent.
 */
int dmrData_buildText(const struct dmrTextSend *msg, const uint8_t preambles,
                      uint8_t *scratch, struct dmrDataBurst *bursts,
                      const size_t capacity);

/**
 * Build the bursts of a TMS acknowledgement, in the way dmrData_buildText()
 * builds a TMS message: msg->text is not used, msg->tmsSeq is the sequence
 * number acknowledged.
 * @param msg: the acknowledgement.
 * @param preambles: Pre_CSBK preambles ahead of the header.
 * @param scratch: room to build in, DMR_DATA_TX_SCRATCH octets.
 * @param bursts: destination.
 * @param capacity: bursts the destination holds.
 * @return the number of bursts on success, a negative error code otherwise.
 */
int dmrData_buildTmsAck(const struct dmrTextSend *msg, const uint8_t preambles,
                        uint8_t *scratch, struct dmrDataBurst *bursts,
                        const size_t capacity);

/**
 * Most tries of a confirmed packet, N_RtryLmt: ETSI TS 102 361-3 annex A.2
 * (page 46) recommends 8 at most.
 */
#define DMR_DATA_TX_TRIES 4

/**
 * Time a confirmed packet's response is waited for, T_RspnsWait, ms. ETSI
 * TS 102 361-3 annex A.1 (page 46) recommends 180 ms, and 2 s through a
 * simulcast system; BrandMeister answered 0.72 s after a packet
 * (RadioFoundry, docs/spec/dmr-data.md, 12.6.4), so the longer one is taken.
 */
#define DMR_DATA_RESPONSE_WAIT 2000

/**
 * Longest time a packet is tried for, T_DataTxLmt, ms: ETSI TS 102 361-3
 * annex A.1 (page 46) recommends 60 s at most.
 */
#define DMR_DATA_TX_LIMIT 20000

/**
 * What to do about a packet being sent now.
 */
enum dmrDataTxStep {
    DMR_DATA_TX_WAIT,   ///< Nothing yet.
    DMR_DATA_TX_SEND,   ///< Send the packet's bursts now.
    DMR_DATA_TX_DONE,   ///< Sent, and acknowledged if confirmed.
    DMR_DATA_TX_FAILED, ///< Given up: see the error.
};

/**
 * State of a packet being sent: the polite channel access of ETSI TS 102
 * 361-1 clause 5.2.2.3, then for confirmed data the wait for the response
 * and the retries, ETSI TS 102 361-3 clause 5.4.2.1 (page 27). A selective
 * response is answered with the whole packet again, which every receiver
 * takes.
 */
struct dmrDataTx {
    struct dmrPoliteAccess access;   ///< Channel access for the next try.
    long long deadline;              ///< T_DataTxLmt ends, ms.
    long long responseEnd;           ///< T_RspnsWait ends, ms.
    struct dmrDataResponse response; ///< The response that came.
    uint32_t dstId;                  ///< Station the packet is sent to.
    int error;                       ///< Why it failed.
    uint8_t sendSeq;                 ///< N(S) of the packet.
    uint8_t tries;                   ///< Times sent.
    // clang-format off: it breaks the alignment of the bitfield
    uint8_t active    : 1,           ///< A packet is being sent.
            confirmed : 1,           ///< It is confirmed data.
            onAir     : 1,           ///< Its bursts are going out.
            waiting   : 1,           ///< Waiting for its response.
            answered  : 1,           ///< Its response came.
            _reserved : 3;
    // clang-format on
};

/**
 * Start sending a packet.
 * @param tx: send state.
 * @param confirmed: confirmed data, waiting for a response.
 * @param dstId: the station it is sent to.
 * @param sendSeq: its N(S).
 * @param now: current time, ms.
 * @param seed: anything differing between radios and attempts.
 */
void dmrDataTx_start(struct dmrDataTx *tx, const bool confirmed,
                     const uint32_t dstId, const uint8_t sendSeq,
                     const long long now, const uint32_t seed);

/**
 * Tell what to do about the packet now. Called periodically while it is not
 * on air.
 * @param tx: send state.
 * @param idle: the channel is idle.
 * @param now: current time, ms.
 * @return what to do.
 */
enum dmrDataTxStep dmrDataTx_step(struct dmrDataTx *tx, const bool idle,
                                  const long long now);

/**
 * The packet's bursts went out: an unconfirmed packet is done, a confirmed
 * one waits for its response.
 * @param tx: send state.
 * @param now: current time, ms.
 */
void dmrDataTx_sent(struct dmrDataTx *tx, const long long now);

/**
 * Take a response, if it answers the packet being sent.
 * @param tx: send state.
 * @param response: the response received.
 */
void dmrDataTx_response(struct dmrDataTx *tx,
                        const struct dmrDataResponse *response);

#ifdef __cplusplus
}
#endif

#endif /* DMR_DATACONTROL_H */

/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * ID-5100 head <-> main link protocol (v3). Portable C99, no platform
 * dependencies: compiled for both the RX610 (big-endian) and the STM32F101.
 * Spec: LINK_PROTOCOL.md.
 */
#ifndef ID5100_LINK_H
#define ID5100_LINK_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define LINK_PROTO_VERSION 3
#define LINK_BAUD 38400
#define LINK_MAX_PAYLOAD 1024
#define LINK_MAX_ENCODED \
    (LINK_MAX_PAYLOAD + 2 + (LINK_MAX_PAYLOAD + 2) / 254 + 2)
#define LINK_ADDR_LEN 10
#define LINK_RTX_CONFIG_LEN 42
#define LINK_RTX_STATUS_LEN 10
#define LINK_DATETIME_LEN 7
#define LINK_CPS_REQ_LEN 3
#define LINK_STORE_RESULT_LEN 4
#define LINK_STORE_STATE_LEN 3
#define LINK_NVM_SIZE 512
#define LINK_NVM_REQ_LEN 4
#define LINK_NVM_DATA_HDR_LEN 4
#define LINK_CPS_INFO_LEN 14
#define LINK_CPS_COUNTS_LEN 6
#define LINK_CPS_CHANNEL_LEN 158
#define LINK_CPS_CONTACT_LEN 39
#define LINK_CPS_BANK_HDR_LEN 34
#define LINK_CPS_BANK_MAX_CH 239
#define LINK_CPS_BANK_MAX_LEN (LINK_CPS_BANK_HDR_LEN + 2 * LINK_CPS_BANK_MAX_CH)
#define LINK_DEBUG_STATS_LEN 77
#define LINK_DEBUG_TAP_LEN 6

/* MIC_KEY: the HM-207's decoded keypad, bit n = key n held (the MIC_UP..
 * MIC_ENT order of mic_keys.h), two bytes for the nine bits, sent on any
 * change. The RTX_STATUS flags keep their MIC_UP/MIC_DOWN bits for older
 * heads. */
#define LINK_MIC_KEY_LEN 2

enum link_msg {
    LINK_HELLO = 0x01,
    LINK_RTX_CONFIG = 0x02,
    LINK_PLATFORM = 0x03,
    LINK_SET_TIME = 0x04,
    LINK_SHUTDOWN = 0x05,
    LINK_PING = 0x06,
    LINK_CPS_READ = 0x0A,
    LINK_CPS_WRITE = 0x0B,
    LINK_NVM_READ = 0x0C,
    LINK_NVM_WRITE = 0x0D,
    LINK_DEBUG_STATS = 0x0E,
    LINK_HELLO_ACK = 0x81,
    LINK_RTX_STATUS = 0x82,
    LINK_M17_INFO = 0x83,
    LINK_TIME = 0x84,
    LINK_POWER_OFF = 0x85,
    LINK_PONG = 0x86,
    LINK_ENTER_LOADER = 0x88,
    LINK_CPS_RECORD = 0x8A,
    LINK_STORE_RESULT = 0x8B,
    LINK_STORE_STATE = 0x8C,
    LINK_NVM_DATA = 0x8D,
    LINK_DEBUG_TAP = 0x8E,
    LINK_MIC_KEY = 0x8F,
};

/* Storage reply status */
enum link_status {
    LINK_ST_OK = 0,
    LINK_ST_NOT_FOUND = 1,   ///< no such record, or nothing in the NVM area
    LINK_ST_NOT_INIT = 2,    ///< EEPROM not initialised for OpenRTX
    LINK_ST_BAD_REQUEST = 3, ///< malformed, wrong length or index
    LINK_ST_IO_ERROR = 4,    ///< EEPROM did not answer
    LINK_ST_FULL = 5,        ///< no room for another record
};

/* Storage state (STORE_STATE, NVM_DATA) */
enum link_store_state {
    LINK_STORE_OK = 0,          ///< OpenRTX area valid, writes persist
    LINK_STORE_NOT_INIT = 1,    ///< no OpenRTX header: RAM only until eeinit
    LINK_STORE_UNSUPPORTED = 2, ///< OpenRTX area of another layout version
    LINK_STORE_FAILED = 3,      ///< EEPROM not answering
};

/* CPS_READ / CPS_WRITE record kinds, and STORE_RESULT's kind */
enum link_cps_kind {
    LINK_CPS_NVM = 0, ///< STORE_RESULT of an NVM_WRITE only, index = offset
    LINK_CPS_CHANNEL = 1,
    LINK_CPS_CONTACT = 2,
    LINK_CPS_BANK = 3,
    LINK_CPS_INFO = 4,
};

/* RTX_CONFIG flags */
#define LINK_CFG_BW_MASK 0x03
#define LINK_CFG_TX_DISABLE 0x04
#define LINK_CFG_PTT_DISABLE 0x08
#define LINK_CFG_SCAN 0x10
#define LINK_CFG_RX_TONE_EN 0x20
#define LINK_CFG_TX_TONE_EN 0x40
#define LINK_CFG_TONE_EN 0x80
#define LINK_M17_CAN_RX_EN 0x01
#define LINK_M17_INVERT_RX 0x02

/* RTX_STATUS flags */
#define LINK_ST_SQL_OPEN 0x01
#define LINK_ST_PTT 0x02
#define LINK_ST_LSF_OK 0x04
#define LINK_ST_MIC_UP 0x08   ///< the HM-207's UP key is held
#define LINK_ST_MIC_DOWN 0x10 ///< the HM-207's DOWN key is held

/* HELLO_ACK caps */
#define LINK_CAP_FM 0x01
#define LINK_CAP_M17 0x02

/* Configuration half of OpenRTX's rtxStatus_t, wire-independent. */
struct link_rtx_config {
    uint8_t cfg_seq;
    uint8_t op_mode;
    uint8_t flags;
    uint32_t rx_freq;
    uint32_t tx_freq;
    uint32_t tx_power_mw;
    uint8_t sql_level;
    uint16_t rx_tone;
    uint16_t tx_tone;
    uint8_t m17_can;
    uint8_t m17_flags;
    char src_addr[LINK_ADDR_LEN];
    char dst_addr[LINK_ADDR_LEN];
};

/* What the main reports back each status cycle. */
struct link_rtx_status {
    uint8_t cfg_seq_applied;
    uint8_t op_status;
    uint8_t flags;
    int32_t rssi;
    uint16_t vbat_mv;
    uint8_t mic_level;
};

/* Same layout and units as OpenRTX's datetime_t. */
struct link_datetime {
    int8_t hour;
    int8_t minute;
    int8_t second;
    int8_t day;
    int8_t date;
    int8_t month;
    uint8_t year;
};

/* Record counts and capacities (CPS_READ of LINK_CPS_INFO). */
struct link_cps_info {
    uint16_t ch_count;
    uint16_t ct_count;
    uint16_t b_count;
    uint16_t ch_max;
    uint16_t ct_max;
    uint16_t b_max;
    uint16_t bank_max_ch;
};

struct link_rx {
    uint8_t buf[LINK_MAX_ENCODED];
    uint8_t dec[LINK_MAX_PAYLOAD + 2];
    size_t len;
    bool overflow;
    uint16_t crc_errors;
    uint16_t overruns;
    void (*cb)(uint8_t type, uint8_t seq, const uint8_t *body, size_t blen,
               void *ctx);
    void *ctx;
};

/**
 * CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF).
 *
 * @param p: data.
 * @param n: length.
 * @return CRC.
 */
uint16_t link_crc16(const uint8_t *p, size_t n);

/**
 * COBS-encode a buffer (no trailing delimiter).
 *
 * @param in: data.
 * @param n: length.
 * @param out: output, at least n + n/254 + 1 bytes.
 * @return encoded length.
 */
size_t link_cobs_encode(const uint8_t *in, size_t n, uint8_t *out);

/**
 * COBS-decode a buffer (delimiter already stripped).
 *
 * @param in: encoded data.
 * @param n: length.
 * @param out: output, at least n bytes.
 * @param max: capacity of out.
 * @return decoded length, 0 on a malformed or oversized input.
 */
size_t link_cobs_decode(const uint8_t *in, size_t n, uint8_t *out, size_t max);

/**
 * Build one wire frame: COBS(type, seq, body, crc16) followed by 0x00.
 *
 * @param type: message type.
 * @param seq: sequence number.
 * @param body: message body, may be NULL when blen is 0.
 * @param blen: body length, at most LINK_MAX_PAYLOAD - 2.
 * @param out: output, at least LINK_MAX_ENCODED bytes.
 * @return frame length, 0 if the body is too long.
 */
size_t link_frame(uint8_t type, uint8_t seq, const uint8_t *body, size_t blen,
                  uint8_t *out);

/**
 * Initialise a receiver.
 *
 * @param rx: receiver state.
 * @param cb: called once per valid frame.
 * @param ctx: passed to cb.
 */
void link_rx_init(struct link_rx *rx,
                  void (*cb)(uint8_t, uint8_t, const uint8_t *, size_t, void *),
                  void *ctx);

/**
 * Feed one received byte.
 *
 * @param rx: receiver state.
 * @param b: byte.
 */
void link_rx_byte(struct link_rx *rx, uint8_t b);

/**
 * Pack an RTX_CONFIG body.
 *
 * @param c: configuration.
 * @param body: output, LINK_RTX_CONFIG_LEN bytes.
 * @return body length.
 */
size_t link_pack_rtx_config(const struct link_rtx_config *c, uint8_t *body);

/**
 * Unpack an RTX_CONFIG body.
 *
 * @param body: body bytes.
 * @param n: body length.
 * @param c: decoded configuration.
 * @return true when the body is well formed.
 */
bool link_unpack_rtx_config(const uint8_t *body, size_t n,
                            struct link_rtx_config *c);

/**
 * Pack an RTX_STATUS body.
 *
 * @param s: status.
 * @param body: output, LINK_RTX_STATUS_LEN bytes.
 * @return body length.
 */
size_t link_pack_rtx_status(const struct link_rtx_status *s, uint8_t *body);

/**
 * Unpack an RTX_STATUS body.
 *
 * @param body: body bytes.
 * @param n: body length.
 * @param s: decoded status.
 * @return true when the body is well formed.
 */
bool link_unpack_rtx_status(const uint8_t *body, size_t n,
                            struct link_rtx_status *s);

/**
 * Pack a datetime (TIME / SET_TIME body).
 *
 * @param t: time.
 * @param body: output, LINK_DATETIME_LEN bytes.
 * @return body length.
 */
size_t link_pack_datetime(const struct link_datetime *t, uint8_t *body);

/**
 * Unpack a datetime.
 *
 * @param body: body bytes.
 * @param n: body length.
 * @param t: decoded time.
 * @return true when the body is well formed.
 */
bool link_unpack_datetime(const uint8_t *body, size_t n,
                          struct link_datetime *t);

/**
 * Pack a CPS_READ body, or the head of a CPS_WRITE body (the record follows).
 *
 * @param kind: record kind (enum link_cps_kind).
 * @param index: record index.
 * @param body: output, LINK_CPS_REQ_LEN bytes.
 * @return body length.
 */
size_t link_pack_cps_req(uint8_t kind, uint16_t index, uint8_t *body);

/**
 * Unpack a CPS_READ or CPS_WRITE body.
 *
 * @param body: body bytes.
 * @param n: body length.
 * @param kind: record kind.
 * @param index: record index.
 * @return the record length that follows the request head (0 for a
 * CPS_READ), or -1 if the body is too short.
 */
int link_unpack_cps_req(const uint8_t *body, size_t n, uint8_t *kind,
                        uint16_t *index);

/**
 * Pack a STORE_RESULT body, or the head of a CPS_RECORD body.
 *
 * @param status: enum link_status.
 * @param kind: record kind the result is for.
 * @param index: record index.
 * @param body: output, LINK_STORE_RESULT_LEN bytes.
 * @return body length.
 */
size_t link_pack_store_result(uint8_t status, uint8_t kind, uint16_t index,
                              uint8_t *body);

/**
 * Unpack a STORE_RESULT or CPS_RECORD body.
 *
 * @param body: body bytes.
 * @param n: body length.
 * @param status: status.
 * @param kind: record kind.
 * @param index: record index.
 * @return the record length that follows, or -1 if the body is too short.
 */
int link_unpack_store_result(const uint8_t *body, size_t n, uint8_t *status,
                             uint8_t *kind, uint16_t *index);

/**
 * Pack a STORE_STATE body.
 *
 * @param state: enum link_store_state.
 * @param gen: codeplug generation, bumped on every change.
 * @param body: output, LINK_STORE_STATE_LEN bytes.
 * @return body length.
 */
size_t link_pack_store_state(uint8_t state, uint16_t gen, uint8_t *body);

/**
 * Unpack a STORE_STATE body.
 *
 * @param body: body bytes.
 * @param n: body length.
 * @param state: storage state.
 * @param gen: codeplug generation.
 * @return true when the body is well formed.
 */
bool link_unpack_store_state(const uint8_t *body, size_t n, uint8_t *state,
                             uint16_t *gen);

/**
 * Pack a LINK_CPS_INFO record.
 *
 * @param i: counts and capacities.
 * @param rec: output, LINK_CPS_INFO_LEN bytes.
 * @return record length.
 */
size_t link_pack_cps_info(const struct link_cps_info *i, uint8_t *rec);

/**
 * Unpack a LINK_CPS_INFO record.
 *
 * @param rec: record bytes.
 * @param n: record length.
 * @param i: decoded counts and capacities.
 * @return true when the record is well formed.
 */
bool link_unpack_cps_info(const uint8_t *rec, size_t n,
                          struct link_cps_info *i);

/**
 * Pack an NVM_READ body, or the head of an NVM_WRITE body (the data follows).
 * @param offset: offset in the head's NVM area.
 * @param len: bytes to read or write.
 * @param body: output, LINK_NVM_REQ_LEN bytes.
 * @return body length.
 */
size_t link_pack_nvm_req(uint16_t offset, uint16_t len, uint8_t *body);

/**
 * Unpack an NVM_READ or NVM_WRITE body.
 * @param body: body bytes.
 * @param n: body length.
 * @param offset: offset in the head's NVM area.
 * @param len: bytes to read or write.
 * @return false if the body is too short, or the range is empty or leaves
 * the area (LINK_NVM_SIZE); an NVM_WRITE body must also carry len bytes.
 */
bool link_unpack_nvm_req(const uint8_t *body, size_t n, uint16_t *offset,
                         uint16_t *len);

/**
 * Pack the head of an NVM_DATA body (the data follows).
 * @param status: enum link_status.
 * @param state: enum link_store_state.
 * @param offset: offset of the data in the head's NVM area.
 * @param body: output, LINK_NVM_DATA_HDR_LEN bytes.
 * @return body length.
 */
size_t link_pack_nvm_data(uint8_t status, uint8_t state, uint16_t offset,
                          uint8_t *body);

/**
 * Unpack an NVM_DATA body.
 * @param body: body bytes.
 * @param n: body length.
 * @param status: status.
 * @param state: storage state.
 * @param offset: offset of the data.
 * @return the data length that follows, or -1 if the body is too short.
 */
int link_unpack_nvm_data(const uint8_t *body, size_t n, uint8_t *status,
                         uint8_t *state, uint16_t *offset);

/**
 * Length the record of a CPS_WRITE of a kind must have.
 *
 * @param kind: record kind (LINK_CPS_INFO takes the three counts).
 * @param rec: record bytes (a bank's length depends on its channel count).
 * @param n: bytes available.
 * @return the expected length, 0 for an unknown kind or a bank whose count
 * exceeds LINK_CPS_BANK_MAX_CH.
 */
size_t link_cps_record_len(uint8_t kind, const uint8_t *rec, size_t n);

/**
 * Read a little-endian u16.
 *
 * @param p: two bytes.
 * @return value.
 */
uint16_t link_get16(const uint8_t *p);

/**
 * Write a little-endian u16.
 *
 * @param p: two bytes.
 * @param v: value.
 */
void link_put16(uint8_t *p, uint16_t v);

#endif /* ID5100_LINK_H */

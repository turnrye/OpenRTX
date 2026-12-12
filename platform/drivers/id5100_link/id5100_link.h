/*
 * ID-5100 head <-> main link protocol (v1). Portable C99, no platform
 * dependencies: compiled for both the RX610 (big-endian) and the STM32F101.
 * Spec: LINK_PROTOCOL.md.
 */
#ifndef ID5100_LINK_H
#define ID5100_LINK_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define LINK_PROTO_VERSION  1
#define LINK_BAUD           307200
#define LINK_MAX_PAYLOAD    1024
#define LINK_MAX_ENCODED    (LINK_MAX_PAYLOAD + 2 + (LINK_MAX_PAYLOAD + 2) / 254 + 2)
#define LINK_ADDR_LEN       10
#define LINK_RTX_CONFIG_LEN 42
#define LINK_RTX_STATUS_LEN 10
#define LINK_DATETIME_LEN   7

enum link_msg
{
    LINK_HELLO      = 0x01,
    LINK_RTX_CONFIG = 0x02,
    LINK_PLATFORM   = 0x03,
    LINK_SET_TIME   = 0x04,
    LINK_SHUTDOWN   = 0x05,
    LINK_PING       = 0x06,
    LINK_HELLO_ACK  = 0x81,
    LINK_RTX_STATUS = 0x82,
    LINK_M17_INFO   = 0x83,
    LINK_TIME       = 0x84,
    LINK_PONG       = 0x86,
};

/* RTX_CONFIG flags */
#define LINK_CFG_BW_MASK      0x03
#define LINK_CFG_TX_DISABLE   0x04
#define LINK_CFG_PTT_DISABLE  0x08
#define LINK_CFG_SCAN         0x10
#define LINK_CFG_RX_TONE_EN   0x20
#define LINK_CFG_TX_TONE_EN   0x40
#define LINK_CFG_TONE_EN      0x80
#define LINK_M17_CAN_RX_EN    0x01
#define LINK_M17_INVERT_RX    0x02

/* RTX_STATUS flags */
#define LINK_ST_SQL_OPEN      0x01
#define LINK_ST_PTT           0x02
#define LINK_ST_LSF_OK        0x04

/* HELLO_ACK caps */
#define LINK_CAP_FM           0x01
#define LINK_CAP_M17          0x02

/* Configuration half of OpenRTX's rtxStatus_t, wire-independent. */
struct link_rtx_config
{
    uint8_t  cfg_seq;
    uint8_t  op_mode;
    uint8_t  flags;
    uint32_t rx_freq;
    uint32_t tx_freq;
    uint32_t tx_power_mw;
    uint8_t  sql_level;
    uint16_t rx_tone;
    uint16_t tx_tone;
    uint8_t  m17_can;
    uint8_t  m17_flags;
    char     src_addr[LINK_ADDR_LEN];
    char     dst_addr[LINK_ADDR_LEN];
};

/* What the main reports back each status cycle. */
struct link_rtx_status
{
    uint8_t  cfg_seq_applied;
    uint8_t  op_status;
    uint8_t  flags;
    int32_t  rssi;
    uint16_t vbat_mv;
    uint8_t  mic_level;
};

/* Same layout and units as OpenRTX's datetime_t. */
struct link_datetime
{
    int8_t  hour;
    int8_t  minute;
    int8_t  second;
    int8_t  day;
    int8_t  date;
    int8_t  month;
    uint8_t year;
};

struct link_rx
{
    uint8_t  buf[LINK_MAX_ENCODED];
    uint8_t  dec[LINK_MAX_PAYLOAD + 2];
    size_t   len;
    bool     overflow;
    uint16_t crc_errors;
    uint16_t overruns;
    void   (*cb)(uint8_t type, uint8_t seq, const uint8_t *body, size_t blen,
                 void *ctx);
    void    *ctx;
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

#endif /* ID5100_LINK_H */

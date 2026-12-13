/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <string.h>
#include "id5100_link.h"

static int fails;
#define CHECK(c)                                               \
    do {                                                       \
        if (!(c)) {                                            \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); \
            fails++;                                           \
        }                                                      \
    } while (0)

static uint8_t got_type, got_seq, got_body[LINK_MAX_PAYLOAD];
static uint8_t rec_body[LINK_MAX_PAYLOAD], nvm_body[LINK_MAX_PAYLOAD];
static size_t got_len, rec_len, nvm_len;
static int got_n;
static void cb(uint8_t t, uint8_t s, const uint8_t *b, size_t n, void *ctx)
{
    (void)ctx;
    got_type = t;
    got_seq = s;
    memcpy(got_body, b, n);
    got_len = n;
    got_n++;
    if (t == LINK_CPS_RECORD) {
        memcpy(rec_body, b, n);
        rec_len = n;
    }
    if (t == LINK_NVM_DATA) {
        memcpy(nvm_body, b, n);
        nvm_len = n;
    }
}

int main(int argc, char **argv)
{
    CHECK(link_crc16((const uint8_t *)"123456789", 9) == 0x29B1);

    for (int len = 0; len < 700; len++) {
        uint8_t in[700], enc[800], dec[800];
        for (int i = 0; i < len; i++)
            in[i] = (uint8_t)((i % 7 == 0) ? 0 : (i * 31 + len));
        size_t e = link_cobs_encode(in, len, enc);
        for (size_t i = 0; i < e; i++)
            CHECK(enc[i] != 0);
        CHECK(link_cobs_decode(enc, e, dec, sizeof dec) == (size_t)len
              && memcmp(in, dec, len) == 0);
    }

    /* RTX_CONFIG round trip: 146.52 MHz FM, 25 kHz, tone 100.0 Hz */
    struct link_rtx_config c = { 7,
                                 1,
                                 1 | LINK_CFG_TX_TONE_EN | LINK_CFG_TONE_EN,
                                 146520000u,
                                 146520000u,
                                 5000,
                                 3,
                                 1000,
                                 1000,
                                 0,
                                 LINK_M17_CAN_RX_EN,
                                 "K0RET",
                                 "ALL" },
                           c2;
    uint8_t cb_[LINK_RTX_CONFIG_LEN];
    CHECK(link_pack_rtx_config(&c, cb_) == LINK_RTX_CONFIG_LEN);
    CHECK(link_unpack_rtx_config(cb_, sizeof cb_, &c2));
    CHECK(c2.rx_freq == 146520000u && c2.tx_power_mw == 5000
          && c2.tx_tone == 1000);
    CHECK(c2.flags == c.flags && strcmp(c2.src_addr, "K0RET") == 0
          && strcmp(c2.dst_addr, "ALL") == 0);
    CHECK(cb_[3] == 0xC0 && cb_[4] == 0xB7 && cb_[5] == 0xBB
          && cb_[6] == 0x08); /* LE on the wire */

    /* RTX_STATUS with negative RSSI */
    struct link_rtx_status s = { 7, 1, LINK_ST_SQL_OPEN, -97, 13800, 42 }, s2;
    uint8_t sb[LINK_RTX_STATUS_LEN];
    CHECK(link_pack_rtx_status(&s, sb) == LINK_RTX_STATUS_LEN);
    CHECK(link_unpack_rtx_status(sb, sizeof sb, &s2));
    CHECK(s2.rssi == -97 && s2.vbat_mv == 13800 && s2.flags == LINK_ST_SQL_OPEN
          && s2.cfg_seq_applied == 7);

    /* Storage messages */
    uint8_t q[LINK_CPS_REQ_LEN + 4] = { 0 }, kind, st;
    uint16_t idx, gen;
    CHECK(link_pack_cps_req(LINK_CPS_BANK, 0x1234, q) == LINK_CPS_REQ_LEN);
    CHECK(q[0] == LINK_CPS_BANK && q[1] == 0x34 && q[2] == 0x12);
    CHECK(link_unpack_cps_req(q, sizeof q, &kind, &idx) == 4
          && kind == LINK_CPS_BANK && idx == 0x1234);
    CHECK(link_unpack_cps_req(q, 2, &kind, &idx) == -1);
    uint8_t r[LINK_STORE_RESULT_LEN];
    CHECK(link_pack_store_result(LINK_ST_FULL, LINK_CPS_CHANNEL, 1023, r) == 4);
    CHECK(link_unpack_store_result(r, sizeof r, &st, &kind, &idx) == 0
          && st == LINK_ST_FULL && kind == LINK_CPS_CHANNEL && idx == 1023);
    uint8_t ss[LINK_STORE_STATE_LEN];
    link_pack_store_state(LINK_STORE_NOT_INIT, 0xBEEF, ss);
    CHECK(link_unpack_store_state(ss, sizeof ss, &st, &gen)
          && st == LINK_STORE_NOT_INIT && gen == 0xBEEF && ss[1] == 0xEF);
    struct link_cps_info info = { 3, 1, 1, 1024, 512, 62, 239 }, info2;
    uint8_t ib[LINK_CPS_INFO_LEN];
    CHECK(link_pack_cps_info(&info, ib) == LINK_CPS_INFO_LEN);
    CHECK(link_unpack_cps_info(ib, sizeof ib, &info2)
          && memcmp(&info, &info2, sizeof info) == 0);
    uint8_t bank[LINK_CPS_BANK_MAX_LEN] = "Simplex";
    link_put16(&bank[32], 2);
    CHECK(link_cps_record_len(LINK_CPS_BANK, bank, 10)
          == LINK_CPS_BANK_HDR_LEN);
    CHECK(link_cps_record_len(LINK_CPS_BANK, bank, sizeof bank) == 38);
    link_put16(&bank[32], 240);
    CHECK(link_cps_record_len(LINK_CPS_BANK, bank, sizeof bank) == 0);
    CHECK(link_cps_record_len(LINK_CPS_CHANNEL, NULL, 0) == 158);
    CHECK(link_cps_record_len(LINK_CPS_INFO, NULL, 0) == LINK_CPS_COUNTS_LEN);
    CHECK(link_cps_record_len(7, NULL, 0) == 0);

    /* NVM area messages */
    uint8_t nq[LINK_NVM_REQ_LEN + 16] = { 0 };
    uint16_t off, len;
    CHECK(link_pack_nvm_req(0x0100, 0x0080, nq) == LINK_NVM_REQ_LEN);
    CHECK(nq[0] == 0x00 && nq[1] == 0x01 && nq[2] == 0x80 && nq[3] == 0x00);
    CHECK(link_unpack_nvm_req(nq, LINK_NVM_REQ_LEN, &off, &len) && off == 0x100
          && len == 0x80);
    CHECK(!link_unpack_nvm_req(nq, LINK_NVM_REQ_LEN + 16, &off, &len));
    link_pack_nvm_req(0x01F0, 16, nq);
    CHECK(link_unpack_nvm_req(nq, LINK_NVM_REQ_LEN + 16, &off, &len)
          && off == 0x1F0 && len == 16);
    link_pack_nvm_req(0x01F1, 16, nq);
    CHECK(!link_unpack_nvm_req(nq, LINK_NVM_REQ_LEN + 16, &off, &len));
    link_pack_nvm_req(0, 0, nq);
    CHECK(!link_unpack_nvm_req(nq, LINK_NVM_REQ_LEN, &off, &len));
    CHECK(!link_unpack_nvm_req(nq, 3, &off, &len));
    uint8_t nd[LINK_NVM_DATA_HDR_LEN + 2];
    CHECK(link_pack_nvm_data(LINK_ST_NOT_FOUND, LINK_STORE_OK, 0x0123, nd)
          == LINK_NVM_DATA_HDR_LEN);
    CHECK(link_unpack_nvm_data(nd, sizeof nd, &st, &kind, &off) == 2
          && st == LINK_ST_NOT_FOUND && kind == LINK_STORE_OK && off == 0x123);
    CHECK(link_unpack_nvm_data(nd, 3, &st, &kind, &off) == -1);

    /* Receiver: garbage, corrupted frame, good frame */
    struct link_rx rx;
    link_rx_init(&rx, cb, NULL);
    uint8_t frame[LINK_MAX_ENCODED], bad[LINK_MAX_ENCODED];
    size_t f = link_frame(LINK_RTX_CONFIG, 9, cb_, sizeof cb_, frame);
    link_rx_byte(&rx, 0x11);
    link_rx_byte(&rx, 0x00);
    memcpy(bad, frame, f);
    bad[6] ^= 0x01;
    for (size_t i = 0; i < f; i++)
        link_rx_byte(&rx, bad[i]);
    for (size_t i = 0; i < f; i++)
        link_rx_byte(&rx, frame[i]);
    CHECK(got_n == 1 && got_type == LINK_RTX_CONFIG && got_seq == 9
          && got_len == LINK_RTX_CONFIG_LEN);
    CHECK(memcmp(got_body, cb_, sizeof cb_) == 0 && rx.crc_errors == 2);

    if (argc > 1) { /* fixtures for Python: RTX_CONFIG, RTX_STATUS, PING,
                       CPS_READ, STORE_STATE, NVM_READ */
        FILE *fp = fopen(argv[1], "wb");
        size_t n = link_frame(LINK_RTX_CONFIG, 1, cb_, sizeof cb_, frame);
        fwrite(frame, 1, n, fp);
        n = link_frame(LINK_RTX_STATUS, 2, sb, sizeof sb, frame);
        fwrite(frame, 1, n, fp);
        n = link_frame(LINK_PING, 3, NULL, 0, frame);
        fwrite(frame, 1, n, fp);
        n = link_frame(LINK_CPS_READ, 4, q, LINK_CPS_REQ_LEN, frame);
        fwrite(frame, 1, n, fp);
        n = link_frame(LINK_STORE_STATE, 5, ss, sizeof ss, frame);
        fwrite(frame, 1, n, fp);
        link_pack_nvm_req(0x0100, 0x0080, nq);
        n = link_frame(LINK_NVM_READ, 6, nq, LINK_NVM_REQ_LEN, frame);
        fwrite(frame, 1, n, fp);
        fclose(fp);
    }
    if (argc > 2) { /* decode what Python wrote */
        FILE *fp = fopen(argv[2], "rb");
        int ch;
        got_n = 0;
        link_rx_init(&rx, cb, NULL);
        while ((ch = fgetc(fp)) != EOF)
            link_rx_byte(&rx, (uint8_t)ch);
        fclose(fp);
        struct link_rtx_status ps;
        CHECK(got_n == 4 && got_type == LINK_RTX_STATUS
              && link_unpack_rtx_status(got_body, got_len, &ps));
        CHECK(ps.rssi == -120 && ps.vbat_mv == 12000);
        int rl = link_unpack_store_result(rec_body, rec_len, &st, &kind, &idx);
        CHECK(rl == 40 && st == LINK_ST_OK && kind == LINK_CPS_BANK
              && idx == 0x1234);
        CHECK(link_cps_record_len(kind, rec_body + 4, (size_t)rl) == 40
              && strcmp((char *)rec_body + 4, "Simplex") == 0
              && link_get16(rec_body + 4 + 34) == 2);
        uint8_t ns;
        int dl = link_unpack_nvm_data(nvm_body, nvm_len, &st, &ns, &off);
        CHECK(dl == 3 && st == LINK_ST_OK && ns == LINK_STORE_NOT_INIT
              && off == 0x1FD && memcmp(nvm_body + 4, "\x4F\x50\x4E", 3) == 0);
        printf("C decoded %d Python frames (last RTX_STATUS rssi %d)\n", got_n,
               (int)ps.rssi);
    }
    printf(fails ? "FAILED %d\n" : "ALL C TESTS PASS\n", fails);
    return fails != 0;
}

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
static size_t got_len;
static int got_n;
static void cb(uint8_t t, uint8_t s, const uint8_t *b, size_t n, void *ctx)
{
    (void)ctx;
    got_type = t;
    got_seq = s;
    memcpy(got_body, b, n);
    got_len = n;
    got_n++;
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

    if (argc > 1) { /* fixtures for Python: RTX_CONFIG, RTX_STATUS, PING */
        FILE *fp = fopen(argv[1], "wb");
        size_t n = link_frame(LINK_RTX_CONFIG, 1, cb_, sizeof cb_, frame);
        fwrite(frame, 1, n, fp);
        n = link_frame(LINK_RTX_STATUS, 2, sb, sizeof sb, frame);
        fwrite(frame, 1, n, fp);
        n = link_frame(LINK_PING, 3, NULL, 0, frame);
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
        CHECK(got_n == 2 && got_type == LINK_RTX_STATUS
              && link_unpack_rtx_status(got_body, got_len, &ps));
        CHECK(ps.rssi == -120 && ps.vbat_mv == 12000);
        printf("C decoded %d Python frames (last RTX_STATUS rssi %d)\n", got_n,
               (int)ps.rssi);
    }
    printf(fails ? "FAILED %d\n" : "ALL C TESTS PASS\n", fails);
    return fails != 0;
}

/*
 * ID-5100 head <-> main link protocol (v1). See id5100_link.h.
 */
#include "id5100_link.h"

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, (uint16_t)v);
    put16(p + 2, (uint16_t)(v >> 16));
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)get16(p) | ((uint32_t)get16(p + 2) << 16);
}

static uint16_t crc16_update(uint16_t crc, uint8_t b)
{
    crc ^= (uint16_t)b << 8;
    for (int i = 0; i < 8; i++)
        crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) :
                               (uint16_t)(crc << 1);

    return crc;
}

uint16_t link_crc16(const uint8_t *p, size_t n)
{
    uint16_t crc = 0xFFFF;

    while (n--)
        crc = crc16_update(crc, *p++);

    return crc;
}

/* Incremental COBS encoder, so a frame is built without a payload copy. */
struct cobs_enc {
    uint8_t *out;
    size_t o;
    size_t code;
    uint8_t run;
};

static void cobs_put(struct cobs_enc *e, uint8_t b)
{
    if (b == 0) {
        e->out[e->code] = e->run;
        e->code = e->o++;
        e->run = 1;
        return;
    }

    e->out[e->o++] = b;
    if (++e->run == 0xFF) {
        e->out[e->code] = e->run;
        e->code = e->o++;
        e->run = 1;
    }
}

size_t link_cobs_encode(const uint8_t *in, size_t n, uint8_t *out)
{
    size_t o = 1;
    size_t code = 0;
    uint8_t run = 1;

    for (size_t i = 0; i < n; i++) {
        if (in[i] == 0) {
            out[code] = run;
            code = o++;
            run = 1;
            continue;
        }

        out[o++] = in[i];
        if (++run == 0xFF) {
            out[code] = run;
            code = o++;
            run = 1;
        }
    }

    out[code] = run;
    return o;
}

size_t link_cobs_decode(const uint8_t *in, size_t n, uint8_t *out, size_t max)
{
    size_t i = 0;
    size_t o = 0;

    while (i < n) {
        uint8_t code = in[i++];
        if (code == 0)
            return 0;

        for (uint8_t k = 1; k < code; k++) {
            if (i >= n || o >= max)
                return 0;
            out[o++] = in[i++];
        }

        if (code != 0xFF && i < n) {
            if (o >= max)
                return 0;
            out[o++] = 0;
        }
    }

    return o;
}

size_t link_frame(uint8_t type, uint8_t seq, const uint8_t *body, size_t blen,
                  uint8_t *out)
{
    if (blen + 2 > LINK_MAX_PAYLOAD)
        return 0;

    uint16_t crc = crc16_update(crc16_update(0xFFFF, type), seq);
    for (size_t i = 0; i < blen; i++)
        crc = crc16_update(crc, body[i]);

    struct cobs_enc e = { out, 1, 0, 1 };
    cobs_put(&e, type);
    cobs_put(&e, seq);
    for (size_t i = 0; i < blen; i++)
        cobs_put(&e, body[i]);
    cobs_put(&e, (uint8_t)crc);
    cobs_put(&e, (uint8_t)(crc >> 8));
    out[e.code] = e.run;

    out[e.o++] = 0x00;
    return e.o;
}

void link_rx_init(struct link_rx *rx,
                  void (*cb)(uint8_t, uint8_t, const uint8_t *, size_t, void *),
                  void *ctx)
{
    rx->len = 0;
    rx->overflow = false;
    rx->crc_errors = 0;
    rx->overruns = 0;
    rx->cb = cb;
    rx->ctx = ctx;
}

void link_rx_byte(struct link_rx *rx, uint8_t b)
{
    if (b != 0x00) {
        if (rx->len < sizeof(rx->buf))
            rx->buf[rx->len++] = b;
        else
            rx->overflow = true;

        return;
    }

    if (rx->overflow) {
        rx->overruns++;
    } else if (rx->len > 0) {
        size_t n = link_cobs_decode(rx->buf, rx->len, rx->dec, sizeof(rx->dec));
        if (n < 4 || get16(&rx->dec[n - 2]) != link_crc16(rx->dec, n - 2))
            rx->crc_errors++;
        else if (rx->cb != NULL)
            rx->cb(rx->dec[0], rx->dec[1], &rx->dec[2], n - 4, rx->ctx);
    }

    rx->len = 0;
    rx->overflow = false;
}

static void putstr(uint8_t *p, const char *s)
{
    size_t i = 0;

    for (; i < LINK_ADDR_LEN && s[i] != '\0'; i++)
        p[i] = (uint8_t)s[i];
    for (; i < LINK_ADDR_LEN; i++)
        p[i] = 0;
}

static void getstr(char *s, const uint8_t *p)
{
    for (size_t i = 0; i < LINK_ADDR_LEN; i++)
        s[i] = (char)p[i];
    s[LINK_ADDR_LEN - 1] = '\0';
}

size_t link_pack_rtx_config(const struct link_rtx_config *c, uint8_t *body)
{
    body[0] = c->cfg_seq;
    body[1] = c->op_mode;
    body[2] = c->flags;
    put32(&body[3], c->rx_freq);
    put32(&body[7], c->tx_freq);
    put32(&body[11], c->tx_power_mw);
    body[15] = c->sql_level;
    put16(&body[16], c->rx_tone);
    put16(&body[18], c->tx_tone);
    body[20] = c->m17_can;
    body[21] = c->m17_flags;
    putstr(&body[22], c->src_addr);
    putstr(&body[32], c->dst_addr);
    return LINK_RTX_CONFIG_LEN;
}

bool link_unpack_rtx_config(const uint8_t *body, size_t n,
                            struct link_rtx_config *c)
{
    if (n != LINK_RTX_CONFIG_LEN)
        return false;

    c->cfg_seq = body[0];
    c->op_mode = body[1];
    c->flags = body[2];
    c->rx_freq = get32(&body[3]);
    c->tx_freq = get32(&body[7]);
    c->tx_power_mw = get32(&body[11]);
    c->sql_level = body[15];
    c->rx_tone = get16(&body[16]);
    c->tx_tone = get16(&body[18]);
    c->m17_can = body[20];
    c->m17_flags = body[21];
    getstr(c->src_addr, &body[22]);
    getstr(c->dst_addr, &body[32]);
    return true;
}

size_t link_pack_rtx_status(const struct link_rtx_status *s, uint8_t *body)
{
    body[0] = s->cfg_seq_applied;
    body[1] = s->op_status;
    body[2] = s->flags;
    put32(&body[3], (uint32_t)s->rssi);
    put16(&body[7], s->vbat_mv);
    body[9] = s->mic_level;
    return LINK_RTX_STATUS_LEN;
}

bool link_unpack_rtx_status(const uint8_t *body, size_t n,
                            struct link_rtx_status *s)
{
    if (n != LINK_RTX_STATUS_LEN)
        return false;

    s->cfg_seq_applied = body[0];
    s->op_status = body[1];
    s->flags = body[2];
    s->rssi = (int32_t)get32(&body[3]);
    s->vbat_mv = get16(&body[7]);
    s->mic_level = body[9];
    return true;
}

size_t link_pack_datetime(const struct link_datetime *t, uint8_t *body)
{
    body[0] = (uint8_t)t->hour;
    body[1] = (uint8_t)t->minute;
    body[2] = (uint8_t)t->second;
    body[3] = (uint8_t)t->day;
    body[4] = (uint8_t)t->date;
    body[5] = (uint8_t)t->month;
    body[6] = t->year;
    return LINK_DATETIME_LEN;
}

bool link_unpack_datetime(const uint8_t *body, size_t n,
                          struct link_datetime *t)
{
    if (n != LINK_DATETIME_LEN)
        return false;

    t->hour = (int8_t)body[0];
    t->minute = (int8_t)body[1];
    t->second = (int8_t)body[2];
    t->day = (int8_t)body[3];
    t->date = (int8_t)body[4];
    t->month = (int8_t)body[5];
    t->year = body[6];
    return true;
}

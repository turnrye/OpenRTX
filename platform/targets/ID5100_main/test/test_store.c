/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Host test of the M24M02 driver (against a model of the chip on a fake I2C
 * bus) and of the main unit's NVM area and codeplug store. Run test.sh.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "M24M02.h"
#include "id5100_link.h"
#include "store.h"

static int fails;
#define CHECK(c)                                               \
    do {                                                       \
        if (!(c)) {                                            \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); \
            fails++;                                           \
        }                                                      \
    } while (0)

/* ---- M24M02 model: page buffer committed on STOP, busy while writing ---- */

enum phase { IDLE, DEV, ADDR_HI, ADDR_LO, DATA, READ };

static struct {
    uint8_t mem[M24M02_SIZE];
    enum phase phase;
    uint32_t ptr;
    uint32_t page;
    uint8_t buf[M24M02_PAGE];
    bool used[M24M02_PAGE];
    int busy;
    int transactions;  /* bus starts */
    int commits;       /* write cycles */
    int protWrites;    /* bytes committed inside the protected range */
    uint32_t maxWrite; /* highest byte committed */
    bool cut;          /* drop the next commit (power loss) */
} chip;

static void fStart(void *ctx)
{
    (void)ctx;
    chip.transactions++;
    chip.phase = DEV;
}

static void fStop(void *ctx)
{
    (void)ctx;
    if (chip.phase == DATA) {
        bool any = false;
        for (unsigned i = 0; i < M24M02_PAGE; i++) {
            if (!chip.used[i])
                continue;
            uint32_t a = chip.page + i;
            if (!chip.cut)
                chip.mem[a] = chip.buf[i];
            if ((a >= M24M02_PROT_START) && (a < M24M02_PROT_END))
                chip.protWrites++;
            if (a > chip.maxWrite)
                chip.maxWrite = a;
            chip.used[i] = false;
            any = true;
        }
        if (any) {
            chip.commits++;
            chip.busy = 3;
            chip.cut = false;
        }
    }
    chip.phase = IDLE;
}

static bool fWrite(void *ctx, uint8_t b)
{
    (void)ctx;
    switch (chip.phase) {
        case DEV:
            if (chip.busy > 0) {
                chip.busy--;
                return false;
            }
            if ((b & 0xF0) != 0xA0)
                return false;
            if (b & 1) {
                chip.phase = READ;
            } else {
                chip.ptr = (uint32_t)((b >> 1) & 3) << 16;
                chip.phase = ADDR_HI;
            }
            return true;
        case ADDR_HI:
            chip.ptr |= (uint32_t)b << 8;
            chip.phase = ADDR_LO;
            return true;
        case ADDR_LO:
            chip.ptr |= b;
            chip.page = chip.ptr & ~(M24M02_PAGE - 1);
            chip.phase = DATA;
            return true;
        case DATA: {
            /* Rolls over inside the page, as the chip does */
            unsigned off = chip.ptr % M24M02_PAGE;
            chip.buf[off] = b;
            chip.used[off] = true;
            chip.ptr = chip.page + ((off + 1) % M24M02_PAGE);
            return true;
        }
        default:
            return false;
    }
}

static uint8_t fRead(void *ctx, bool ack)
{
    (void)ctx;
    (void)ack;
    uint8_t b = chip.mem[chip.ptr];
    chip.ptr = (chip.ptr + 1) % M24M02_SIZE;
    return b;
}

static const struct m24m02Bus bus = { fStart, fStop, fWrite, fRead, NULL };

static int eeRead(uint32_t addr, uint8_t *buf, size_t n)
{
    return m24m02_read(&bus, addr, buf, n);
}

static int eeWrite(uint32_t addr, const uint8_t *buf, size_t n)
{
    return m24m02_write(&bus, addr, buf, n);
}

static const struct storeIo io = { eeRead, eeWrite };

static void blank(uint8_t fill)
{
    memset(&chip, 0, sizeof(chip));
    memset(chip.mem, fill, sizeof(chip.mem));
    for (uint32_t a = 0x3FB80; a < 0x3FB80 + 588; a++)
        chip.mem[a] = (uint8_t)(a * 7); /* calibration stand-in */
}

static bool calIntact()
{
    for (uint32_t a = 0x3FB80; a < 0x3FB80 + 588; a++)
        if (chip.mem[a] != (uint8_t)(a * 7))
            return false;
    return true;
}

/* ---- driver ---- */

static void testDriver()
{
    CHECK(m24m02_writable(0x3FAFF, 1));
    CHECK(m24m02_writable(0x3FA00, 0x100));
    CHECK(!m24m02_writable(0x3FAFF, 2));
    CHECK(!m24m02_writable(0x3FB00, 1));
    CHECK(!m24m02_writable(0x3FB80, 588));
    CHECK(!m24m02_writable(0x3FFFF, 1));
    CHECK(!m24m02_writable(0x00000, M24M02_SIZE));
    CHECK(!m24m02_writable(0x40000, 1));
    CHECK(!m24m02_writable(0x00100, SIZE_MAX));
    CHECK(!m24m02_writable(0xFFFFFFFFu, 2));

    /* Refused writes never reach the bus */
    static uint8_t junk[M24M02_SIZE];
    memset(junk, 0x5A, sizeof(junk));
    blank(0xFF);
    CHECK(m24m02_write(&bus, 0x3FB80, junk, 16) == -EPERM);
    CHECK(m24m02_write(&bus, 0x3FA00, junk, 0x200) == -EPERM);
    CHECK(m24m02_write(&bus, 0x3FFFF, junk, 1) == -EPERM);
    CHECK(m24m02_write(&bus, 0, junk, M24M02_SIZE) == -EPERM);
    CHECK(chip.transactions == 0 && chip.protWrites == 0 && calIntact());

    /* Page split: 0xF0..0x21F is three write cycles */
    uint8_t d[0x130], r[0x130];
    for (unsigned i = 0; i < sizeof(d); i++)
        d[i] = (uint8_t)(i ^ 0xA5);
    CHECK(m24m02_write(&bus, 0xF0, d, sizeof(d)) == 0);
    CHECK(chip.commits == 3);
    CHECK(memcmp(&chip.mem[0xF0], d, sizeof(d)) == 0);
    CHECK(chip.mem[0xEF] == 0xFF && chip.mem[0x220] == 0xFF);

    /* Reads cross the 64 KB device-select boundary */
    CHECK(m24m02_write(&bus, 0xFF80, d, 0x100) == 0);
    memset(r, 0, sizeof(r));
    CHECK(m24m02_read(&bus, 0xFF80, r, 0x100) == 0);
    CHECK(memcmp(r, d, 0x100) == 0);
    CHECK(m24m02_read(&bus, 0x3FFF0, r, 0x20) == -EINVAL);

    /* Up to the edge of the protected range */
    CHECK(m24m02_write(&bus, 0x3FAF0, d, 0x10) == 0);
    CHECK(memcmp(&chip.mem[0x3FAF0], d, 0x10) == 0);
    CHECK(chip.protWrites == 0 && calIntact());
}

/* ---- store ---- */

static uint8_t body[LINK_STORE_RESULT_LEN + LINK_CPS_BANK_MAX_LEN];
static uint8_t nvmBody[LINK_NVM_DATA_HDR_LEN + LINK_NVM_SIZE];

/** NVM_READ of the whole area: its data, or NULL; status and state out. */
static const uint8_t *readNvm(uint8_t *status, uint8_t *state)
{
    size_t n = store_nvmRead(0, LINK_NVM_SIZE, nvmBody);
    uint16_t off;
    int len = link_unpack_nvm_data(nvmBody, n, status, state, &off);
    CHECK(off == 0);
    return (len == LINK_NVM_SIZE) ? &nvmBody[LINK_NVM_DATA_HDR_LEN] : NULL;
}

static int readRec(uint8_t kind, uint16_t index, const uint8_t **rec,
                   uint8_t *status)
{
    size_t n = store_cpsRead(kind, index, body);
    uint8_t k;
    uint16_t i;
    int len = link_unpack_store_result(body, n, status, &k, &i);
    CHECK(k == kind && i == index);
    *rec = &body[LINK_STORE_RESULT_LEN];
    return len;
}

static void channel(uint8_t *c, int n)
{
    memset(c, 0, LINK_CPS_CHANNEL_LEN);
    c[0] = 1; /* FM */
    snprintf((char *)&c[16], 32, "CH%d", n);
}

static void testStore()
{
    uint8_t st, ss;
    const uint8_t *rec, *area;
    uint8_t set[100], set2[100];
    uint8_t ch[LINK_CPS_CHANNEL_LEN];
    memset(set, 0x11, sizeof(set));
    memset(set2, 0x22, sizeof(set2));
    channel(ch, 0);

    /* Blank and stock-formatted: RAM only, nothing written */
    for (int stock = 0; stock < 2; stock++) {
        blank(stock ? 0x00 : 0xFF);
        if (stock)
            memcpy(chip.mem, "ICOM ID-5100 ...", 16);
        store_init(&io);
        CHECK(store_state() == LINK_STORE_NOT_INIT);
        area = readNvm(&st, &ss);
        CHECK(area && area[0] == 0xFF && st == LINK_ST_NOT_FOUND
              && ss == LINK_STORE_NOT_INIT);
        CHECK(store_nvmWrite(0x100, set, sizeof(set)) == LINK_ST_NOT_INIT);
        area = readNvm(&st, &ss);
        CHECK(area && st == LINK_ST_OK
              && memcmp(&area[0x100], set, sizeof(set)) == 0);
        CHECK(store_cpsWrite(LINK_CPS_CHANNEL, 0, ch, sizeof(ch))
              == LINK_ST_NOT_INIT);
        CHECK(readRec(LINK_CPS_CHANNEL, 0, &rec, &st) == 0
              && st == LINK_ST_NOT_INIT);
        CHECK(chip.commits == 0);
    }

    /* eeinit: the NVM area held in RAM goes in with the header */
    uint16_t gen = store_gen();
    CHECK(store_format() == 0);
    CHECK(store_state() == LINK_STORE_OK && store_gen() != gen);
    CHECK(chip.maxWrite < STORE_AREA_END && chip.protWrites == 0);
    store_init(&io);
    CHECK(store_state() == LINK_STORE_OK);
    area = readNvm(&st, &ss);
    CHECK(area && st == LINK_ST_OK && ss == LINK_STORE_OK
          && memcmp(&area[0x100], set, sizeof(set)) == 0 && area[0] == 0xFF);

    /* NVM area: written through, unchanged bytes not written again */
    CHECK(store_nvmWrite(0x180, set2, sizeof(set2)) == LINK_ST_OK);
    int commits = chip.commits;
    CHECK(store_nvmWrite(0x180, set2, sizeof(set2)) == LINK_ST_OK);
    CHECK(chip.commits == commits); /* unchanged: no write */
    store_init(&io);
    area = readNvm(&st, &ss);
    CHECK(area && memcmp(&area[0x180], set2, sizeof(set2)) == 0
          && memcmp(&area[0x100], set, sizeof(set)) == 0);
    CHECK(store_nvmWrite(0x1F0, set, 0x11) == LINK_ST_BAD_REQUEST);
    CHECK(store_nvmWrite(0, set, 0) == LINK_ST_BAD_REQUEST);
    CHECK(store_nvmRead(0x1FF, 2, nvmBody) == LINK_NVM_DATA_HDR_LEN
          && nvmBody[0] == LINK_ST_BAD_REQUEST);
    CHECK(chip.mem[0x200 + 0x180] == 0x22 && chip.mem[0x200 + 0x163] == 0x11);

    /* A blank area after eeinit reads as nothing stored */
    blank(0xFF);
    store_init(&io);
    CHECK(store_format() == 0);
    area = readNvm(&st, &ss);
    CHECK(area && st == LINK_ST_NOT_FOUND && ss == LINK_STORE_OK);

    /* Channels: append, replace, out of range */
    for (int i = 0; i < 3; i++) {
        channel(ch, i);
        CHECK(store_cpsWrite(LINK_CPS_CHANNEL, (uint16_t)i, ch, sizeof(ch))
              == LINK_ST_OK);
    }
    channel(ch, 11);
    CHECK(store_cpsWrite(LINK_CPS_CHANNEL, 1, ch, sizeof(ch)) == LINK_ST_OK);
    CHECK(store_cpsWrite(LINK_CPS_CHANNEL, 4, ch, sizeof(ch))
          == LINK_ST_BAD_REQUEST);
    CHECK(store_cpsWrite(LINK_CPS_CHANNEL, 3, ch, sizeof(ch) - 1)
          == LINK_ST_BAD_REQUEST);
    store_init(&io);
    CHECK(readRec(LINK_CPS_CHANNEL, 1, &rec, &st) == LINK_CPS_CHANNEL_LEN
          && st == LINK_ST_OK && strcmp((const char *)&rec[16], "CH11") == 0);
    CHECK(readRec(LINK_CPS_CHANNEL, 2, &rec, &st) == LINK_CPS_CHANNEL_LEN
          && strcmp((const char *)&rec[16], "CH2") == 0);
    CHECK(readRec(LINK_CPS_CHANNEL, 3, &rec, &st) == 0
          && st == LINK_ST_NOT_FOUND);
    CHECK(readRec(9, 0, &rec, &st) == 0 && st == LINK_ST_BAD_REQUEST);

    /* Contacts and banks */
    uint8_t ct[LINK_CPS_CONTACT_LEN] = "ALL";
    CHECK(store_cpsWrite(LINK_CPS_CONTACT, 0, ct, sizeof(ct)) == LINK_ST_OK);
    uint8_t bk[LINK_CPS_BANK_MAX_LEN + 2] = "Simplex";
    link_put16(&bk[32], 3);
    link_put16(&bk[34], 2);
    link_put16(&bk[36], 0);
    link_put16(&bk[38], 1);
    CHECK(store_cpsWrite(LINK_CPS_BANK, 0, bk, 40) == LINK_ST_OK);
    CHECK(store_cpsWrite(LINK_CPS_BANK, 1, bk, 41) == LINK_ST_BAD_REQUEST);
    link_put16(&bk[32], LINK_CPS_BANK_MAX_CH + 1);
    CHECK(store_cpsWrite(LINK_CPS_BANK, 1, bk, sizeof(bk))
          == LINK_ST_BAD_REQUEST);
    CHECK(readRec(LINK_CPS_BANK, 0, &rec, &st) == 40 && st == LINK_ST_OK
          && strcmp((const char *)rec, "Simplex") == 0
          && link_get16(&rec[32]) == 3 && link_get16(&rec[38]) == 1);

    struct link_cps_info info;
    int n = readRec(LINK_CPS_INFO, 0, &rec, &st);
    CHECK(link_unpack_cps_info(rec, (size_t)n, &info));
    CHECK(info.ch_count == 3 && info.ct_count == 1 && info.b_count == 1
          && info.ch_max == STORE_CH_MAX && info.bank_max_ch == 239);

    /* A header write cut by a power loss: the previous copy stays */
    uint8_t cnt[LINK_CPS_COUNTS_LEN];
    link_put16(&cnt[0], 2);
    link_put16(&cnt[2], 1);
    link_put16(&cnt[4], 1);
    chip.cut = false;
    channel(ch, 3);
    CHECK(store_cpsWrite(LINK_CPS_CHANNEL, 3, ch, sizeof(ch)) == LINK_ST_OK);
    uint32_t hdr = (chip.mem[4] | chip.mem[5] << 8)
                         > (chip.mem[0x104] | chip.mem[0x105] << 8) ?
                       0x000 :
                       0x100;
    chip.mem[hdr + 12] ^= 0xFF; /* tear the newest copy */
    store_init(&io);
    readRec(LINK_CPS_INFO, 0, &rec, &st);
    link_unpack_cps_info(rec, LINK_CPS_INFO_LEN, &info);
    CHECK(store_state() == LINK_STORE_OK && info.ch_count == 3);

    /* Truncation only */
    link_put16(&cnt[0], 9);
    CHECK(store_cpsWrite(LINK_CPS_INFO, 0, cnt, sizeof(cnt))
          == LINK_ST_BAD_REQUEST);
    link_put16(&cnt[0], 2);
    CHECK(store_cpsWrite(LINK_CPS_INFO, 0, cnt, sizeof(cnt)) == LINK_ST_OK);
    CHECK(readRec(LINK_CPS_CHANNEL, 2, &rec, &st) == 0
          && st == LINK_ST_NOT_FOUND);

    /* Capacity */
    for (uint16_t i = 2; i < STORE_CH_MAX; i++) {
        channel(ch, i);
        if (store_cpsWrite(LINK_CPS_CHANNEL, i, ch, sizeof(ch)) != LINK_ST_OK)
            break;
    }
    CHECK(store_cpsWrite(LINK_CPS_CHANNEL, STORE_CH_MAX, ch, sizeof(ch))
          == LINK_ST_FULL);
    store_init(&io);
    CHECK(readRec(LINK_CPS_CHANNEL, STORE_CH_MAX - 1, &rec, &st)
              == LINK_CPS_CHANNEL_LEN
          && strcmp((const char *)&rec[16], "CH1023") == 0);
    CHECK(readRec(LINK_CPS_CONTACT, 0, &rec, &st) == LINK_CPS_CONTACT_LEN
          && strcmp((const char *)rec, "ALL") == 0); /* no overlap */

    /* Banks fill the area up to its end, and no further */
    memset(bk, 0, sizeof(bk));
    link_put16(&bk[32], LINK_CPS_BANK_MAX_CH);
    for (uint16_t i = 1; i < STORE_B_MAX; i++) {
        snprintf((char *)bk, 32, "B%u", i);
        CHECK(store_cpsWrite(LINK_CPS_BANK, i, bk, LINK_CPS_BANK_MAX_LEN)
              == LINK_ST_OK);
    }
    CHECK(store_cpsWrite(LINK_CPS_BANK, STORE_B_MAX, bk, LINK_CPS_BANK_MAX_LEN)
          == LINK_ST_FULL);
    CHECK(chip.maxWrite == STORE_AREA_END - 1);
    CHECK(readRec(LINK_CPS_BANK, 0, &rec, &st) == 40
          && strcmp((const char *)rec, "Simplex") == 0);
    CHECK(readRec(LINK_CPS_CHANNEL, STORE_CH_MAX - 1, &rec, &st)
              == LINK_CPS_CHANNEL_LEN
          && strcmp((const char *)&rec[16], "CH1023") == 0);

    /* A layout 1 area (94-byte channels, settings record) is left alone */
    uint8_t slot[20] = { 'O', 'R', 'T', 'X', 0xFF, 0xFF, 0xFF, 0x7F, 8, 0, 1 };
    link_put16(&slot[18], link_crc16(slot, 18));
    memcpy(&chip.mem[0x100], slot, sizeof(slot));
    commits = chip.commits;
    store_init(&io);
    CHECK(store_state() == LINK_STORE_UNSUPPORTED);
    CHECK(store_cpsWrite(LINK_CPS_CHANNEL, 0, ch, sizeof(ch))
              == LINK_ST_NOT_INIT
          && chip.commits == commits);

    CHECK(chip.maxWrite < STORE_AREA_END && chip.protWrites == 0
          && calIntact());
}

/* ---- power state ---- */

static void testPower()
{
    /* Stock EEPROM: on, and nothing written */
    blank(0x00);
    store_init(&io);
    int commits = chip.commits;
    CHECK(store_powerOn());
    store_setPowerOn(false);
    CHECK(store_powerOn() && chip.commits == commits);

    /* eeinit writes "on"; off is written once and read back */
    CHECK(store_format() == 0);
    CHECK(store_powerOn() && chip.mem[0xFF] == 1);
    store_setPowerOn(false);
    commits = chip.commits;
    store_setPowerOn(false);
    CHECK(!store_powerOn() && chip.mem[0xFF] == 0 && chip.commits == commits);
    store_init(&io);
    CHECK(!store_powerOn() && store_state() == LINK_STORE_OK);
    store_setPowerOn(true);
    store_init(&io);
    CHECK(store_powerOn() && chip.mem[0xFF] == 1);
}

int main()
{
    testDriver();
    testStore();
    testPower();
    printf(fails ? "FAILED %d\n" : "ALL STORE TESTS PASS\n", fails);
    return fails != 0;
}

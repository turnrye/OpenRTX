/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "core/crc.h"
#include "platform/drivers/NVM/M24M02.h"
#include "platform/targets/ID5100_main/store.h"

// The M24M02 model: the page buffer is committed on STOP, the chip is busy
// for a few polls after
enum class Phase {
    IDLE,
    DEV,
    ADDR_HI,
    ADDR_LO,
    DATA,
    READ,
};

static struct {
    uint8_t mem[M24M02_SIZE];
    Phase phase;
    uint32_t ptr;
    uint32_t page;
    uint8_t buf[M24M02_PAGE];
    bool used[M24M02_PAGE];
    int busy;
    int transactions;  ///< Bus starts
    int commits;       ///< Write cycles
    int protWrites;    ///< Bytes committed inside the protected range
    uint32_t maxWrite; ///< Highest byte committed
    bool cut;          ///< Drop the next commit (power loss)
} chip;

static constexpr uint32_t CAL_ADDR = 0x3FB80;
static constexpr uint32_t CAL_LEN = 588;
static constexpr uint32_t BANKS_END = 0x2FE00; // The radio's area follows
static constexpr size_t CH_LEN = 158;
static constexpr size_t CT_LEN = 39;
static constexpr size_t BK_HDR_LEN = 34;
static constexpr size_t BK_MAX_CH = 239;
static constexpr size_t BK_MAX_LEN = BK_HDR_LEN + 2 * BK_MAX_CH;
static constexpr size_t INFO_LEN = 14;

static void fStart(void *ctx)
{
    (void)ctx;
    chip.transactions++;
    chip.phase = Phase::DEV;
}

static void fStop(void *ctx)
{
    (void)ctx;
    if (chip.phase == Phase::DATA) {
        bool any = false;
        for (unsigned i = 0; i < M24M02_PAGE; i++) {
            if (!chip.used[i])
                continue;

            uint32_t a = chip.page + i;
            if (!chip.cut)
                chip.mem[a] = chip.buf[i];
            if ((a >= STORE_ICOM_CAL_START) && (a < STORE_ICOM_CAL_END))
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

    chip.phase = Phase::IDLE;
}

static bool fWrite(void *ctx, uint8_t b)
{
    (void)ctx;
    switch (chip.phase) {
        case Phase::DEV:
            if (chip.busy > 0) {
                chip.busy--;
                return false;
            }
            if ((b & 0xF0) != 0xA0)
                return false;
            if (b & 1) {
                chip.phase = Phase::READ;
            } else {
                chip.ptr = static_cast<uint32_t>((b >> 1) & 3) << 16;
                chip.phase = Phase::ADDR_HI;
            }
            return true;

        case Phase::ADDR_HI:
            chip.ptr |= static_cast<uint32_t>(b) << 8;
            chip.phase = Phase::ADDR_LO;
            return true;

        case Phase::ADDR_LO:
            chip.ptr |= b;
            chip.page = chip.ptr & ~(M24M02_PAGE - 1);
            chip.phase = Phase::DATA;
            return true;

        case Phase::DATA: {
            // Rolls over inside the page, as the chip does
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

// The ID-5100's device, Icom's calibration protected, and the default one
static const struct m24m02Bus bus = {
    fStart,
    fStop,
    fWrite,
    fRead,
    nullptr,
    STORE_ICOM_CAL_START,
    STORE_ICOM_CAL_END,
};
static const struct m24m02Bus plain = { fStart, fStop, fWrite, fRead, nullptr };

static int eeRead(uint32_t addr, uint8_t *buf, size_t n)
{
    return m24m02_read(&bus, addr, buf, n);
}

static int eeWrite(uint32_t addr, const uint8_t *buf, size_t n)
{
    return m24m02_write(&bus, addr, buf, n);
}

static const struct storeIo io = { eeRead, eeWrite };

static void blank(const uint8_t fill)
{
    memset(&chip, 0, sizeof(chip));
    memset(chip.mem, fill, sizeof(chip.mem));
    for (uint32_t a = CAL_ADDR; a < CAL_ADDR + CAL_LEN; a++)
        chip.mem[a] = static_cast<uint8_t>(a * 7);
}

static bool calIntact()
{
    for (uint32_t a = CAL_ADDR; a < CAL_ADDR + CAL_LEN; a++) {
        if (chip.mem[a] != static_cast<uint8_t>(a * 7))
            return false;
    }

    return true;
}

static void put16(uint8_t *p, const uint16_t v)
{
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
}

static uint16_t get16(const uint8_t *p)
{
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

static void channel(uint8_t *c, const unsigned n)
{
    memset(c, 0, CH_LEN);
    c[0] = 1; // FM
    snprintf(reinterpret_cast<char *>(&c[16]), 32, "CH%u", n);
}

static int readRec(const uint8_t kind, const uint32_t index, uint8_t *rec,
                   size_t *len)
{
    *len = BK_MAX_LEN;
    return store_cpsRead(kind, index, rec, len);
}

static const char *name(const uint8_t *rec, const size_t off)
{
    return reinterpret_cast<const char *>(&rec[off]);
}

/// Layout 3 header in slot A: the given layout and counts
static void writeHeader(const uint16_t layout, const uint16_t banks)
{
    uint8_t slot[20] = { 'O', 'R', 'T', 'X', 1, 0, 0, 0, 8, 0 };
    put16(&slot[10], layout);
    put16(&slot[16], banks);
    put16(&slot[18], crc_ccittFalse(slot, 18));
    memcpy(&chip.mem[0], slot, sizeof(slot));
}

TEST_CASE("M24M02 refuses the protected range and splits pages",
          "[id5100][store]")
{
    REQUIRE(m24m02_writable(&bus, 0x3FAFF, 1));
    REQUIRE(m24m02_writable(&bus, 0x3FA00, 0x100));
    REQUIRE_FALSE(m24m02_writable(&bus, 0x3FAFF, 2));
    REQUIRE_FALSE(m24m02_writable(&bus, 0x3FB00, 1));
    REQUIRE_FALSE(m24m02_writable(&bus, CAL_ADDR, CAL_LEN));
    REQUIRE_FALSE(m24m02_writable(&bus, 0x3FFFF, 1));
    REQUIRE_FALSE(m24m02_writable(&bus, 0x00000, M24M02_SIZE));
    REQUIRE_FALSE(m24m02_writable(&bus, 0x40000, 1));
    REQUIRE_FALSE(m24m02_writable(&bus, 0x00100, SIZE_MAX));
    REQUIRE_FALSE(m24m02_writable(&bus, 0xFFFFFFFFu, 2));

    // Refused writes never reach the bus
    static uint8_t junk[M24M02_SIZE];
    memset(junk, 0x5A, sizeof(junk));
    blank(0xFF);
    REQUIRE(m24m02_write(&bus, CAL_ADDR, junk, 16) == -EPERM);
    REQUIRE(m24m02_write(&bus, 0x3FA00, junk, 0x200) == -EPERM);
    REQUIRE(m24m02_write(&bus, 0x3FFFF, junk, 1) == -EPERM);
    REQUIRE(m24m02_write(&bus, 0, junk, M24M02_SIZE) == -EPERM);
    REQUIRE(chip.transactions == 0);
    REQUIRE(chip.protWrites == 0);
    REQUIRE(calIntact());

    // Page split: 0xF0..0x21F is three write cycles
    uint8_t d[0x130], r[0x130];
    for (size_t i = 0; i < sizeof(d); i++)
        d[i] = static_cast<uint8_t>(i ^ 0xA5);
    REQUIRE(m24m02_write(&bus, 0xF0, d, sizeof(d)) == 0);
    REQUIRE(chip.commits == 3);
    REQUIRE(memcmp(&chip.mem[0xF0], d, sizeof(d)) == 0);
    REQUIRE(chip.mem[0xEF] == 0xFF);
    REQUIRE(chip.mem[0x220] == 0xFF);

    // Reads cross the 64 KB device-select boundary
    REQUIRE(m24m02_write(&bus, 0xFF80, d, 0x100) == 0);
    memset(r, 0, sizeof(r));
    REQUIRE(m24m02_read(&bus, 0xFF80, r, 0x100) == 0);
    REQUIRE(memcmp(r, d, 0x100) == 0);
    REQUIRE(m24m02_read(&bus, 0x3FFF0, r, 0x20) == -EINVAL);

    // Up to the edge of the protected range
    REQUIRE(m24m02_write(&bus, 0x3FAF0, d, 0x10) == 0);
    REQUIRE(memcmp(&chip.mem[0x3FAF0], d, 0x10) == 0);
    REQUIRE(chip.protWrites == 0);
    REQUIRE(calIntact());
}

TEST_CASE("M24M02 without a protected range writes everywhere",
          "[id5100][store]")
{
    REQUIRE(m24m02_writable(&plain, 0x3FB00, 1));
    REQUIRE(m24m02_writable(&plain, CAL_ADDR, CAL_LEN));
    REQUIRE(m24m02_writable(&plain, 0x3FFFF, 1));
    REQUIRE(m24m02_writable(&plain, 0x00000, M24M02_SIZE));
    REQUIRE_FALSE(m24m02_writable(&plain, 0x40000, 1));
    REQUIRE_FALSE(m24m02_writable(&plain, 0x3FFFF, 2));

    uint8_t d[16];
    for (size_t i = 0; i < sizeof(d); i++)
        d[i] = static_cast<uint8_t>(i ^ 0x3C);
    blank(0xFF);
    REQUIRE(m24m02_write(&plain, CAL_ADDR, d, sizeof(d)) == 0);
    REQUIRE(memcmp(&chip.mem[CAL_ADDR], d, sizeof(d)) == 0);
    REQUIRE(chip.protWrites == sizeof(d));
    REQUIRE(m24m02_write(&plain, 0x3FFF0, d, sizeof(d)) == 0);
    REQUIRE(memcmp(&chip.mem[0x3FFF0], d, sizeof(d)) == 0);
}

TEST_CASE("ID-5100 store writes nothing before eeinit", "[id5100][store]")
{
    uint8_t set[100], area[STORE_UI_AREA_SIZE], ch[CH_LEN], rec[BK_MAX_LEN];
    size_t len;
    memset(set, 0x11, sizeof(set));
    channel(ch, 0);

    for (int stock = 0; stock < 2; stock++) {
        blank(stock ? 0x00 : 0xFF);
        if (stock)
            memcpy(chip.mem, "ICOM ID-5100 ...", 16);

        store_init(&io);
        REQUIRE(store_state() == STORE_NOT_INIT);
        REQUIRE(store_uiRead(0, area, sizeof(area)) == -ENOENT);

        // The head's area is held in RAM, so the head runs with what it set
        REQUIRE(store_uiWrite(0x100, set, sizeof(set)) == -ENODEV);
        REQUIRE(store_uiRead(0, area, sizeof(area)) == 0);
        REQUIRE(memcmp(&area[0x100], set, sizeof(set)) == 0);

        REQUIRE(store_cpsWrite(STORE_KIND_CHANNEL, 0, ch, sizeof(ch))
                == -ENODEV);
        REQUIRE(readRec(STORE_KIND_CHANNEL, 0, rec, &len) == -ENODEV);
        REQUIRE(store_radioWrite(0, set, sizeof(set)) == -ENODEV);
        REQUIRE(store_radioRead(0, area, 16) == -ENODEV);
        REQUIRE(chip.commits == 0);
    }

    // eeinit: the head's area held in RAM goes in with the header
    const uint16_t gen = store_gen();
    REQUIRE(store_format() == 0);
    REQUIRE(store_state() == STORE_OK);
    REQUIRE(store_gen() != gen);
    REQUIRE(chip.maxWrite < STORE_AREA_END);
    REQUIRE(chip.protWrites == 0);

    store_init(&io);
    REQUIRE(store_state() == STORE_OK);
    REQUIRE(store_uiRead(0, area, sizeof(area)) == 0);
    REQUIRE(memcmp(&area[0x100], set, sizeof(set)) == 0);
    REQUIRE(area[0] == 0xFF);
}

TEST_CASE("ID-5100 store keeps the settings areas", "[id5100][store]")
{
    uint8_t set[100], set2[100], area[STORE_UI_AREA_SIZE];
    memset(set, 0x11, sizeof(set));
    memset(set2, 0x22, sizeof(set2));

    blank(0xFF);
    store_init(&io);
    REQUIRE(store_format() == 0);

    // A blank area after eeinit reads as nothing stored
    REQUIRE(store_uiRead(0, area, sizeof(area)) == -ENOENT);

    // Written through, unchanged bytes not written again
    REQUIRE(store_uiWrite(0x100, set, sizeof(set)) == 0);
    REQUIRE(store_uiWrite(0x180, set2, sizeof(set2)) == 0);
    const int commits = chip.commits;
    REQUIRE(store_uiWrite(0x180, set2, sizeof(set2)) == 0);
    REQUIRE(chip.commits == commits);

    store_init(&io);
    REQUIRE(store_uiRead(0, area, sizeof(area)) == 0);
    REQUIRE(memcmp(&area[0x180], set2, sizeof(set2)) == 0);
    REQUIRE(memcmp(&area[0x100], set, sizeof(set)) == 0);
    REQUIRE(store_uiWrite(0x1F0, set, 0x11) == -EINVAL);
    REQUIRE(store_uiWrite(0, set, 0) == -EINVAL);
    REQUIRE(store_uiRead(0x1FF, area, 2) == -EINVAL);
    REQUIRE(chip.mem[0x200 + 0x180] == 0x22);
    REQUIRE(chip.mem[0x200 + 0x163] == 0x11);

    // The radio's own area, after the banks
    REQUIRE(store_radioWrite(0x40, set2, sizeof(set2)) == 0);
    REQUIRE(store_radioRead(0x40, area, sizeof(set2)) == 0);
    REQUIRE(memcmp(area, set2, sizeof(set2)) == 0);
    REQUIRE(chip.mem[BANKS_END + 0x40] == 0x22);
    REQUIRE(store_radioWrite(0x1F0, set, 0x11) == -EINVAL);
    REQUIRE(store_radioRead(0, area, 0) == -EINVAL);
    REQUIRE(chip.maxWrite == STORE_AREA_END - 0x200 + 0x40 + sizeof(set2) - 1);
}

TEST_CASE("ID-5100 store keeps the codeplug", "[id5100][store]")
{
    uint8_t ch[CH_LEN], rec[BK_MAX_LEN];
    size_t len;

    blank(0xFF);
    store_init(&io);
    REQUIRE(store_format() == 0);

    // Channels: append, replace, out of range
    for (unsigned i = 0; i < 3; i++) {
        channel(ch, i);
        REQUIRE(store_cpsWrite(STORE_KIND_CHANNEL, i, ch, sizeof(ch)) == 0);
    }
    channel(ch, 11);
    REQUIRE(store_cpsWrite(STORE_KIND_CHANNEL, 1, ch, sizeof(ch)) == 0);
    REQUIRE(store_cpsWrite(STORE_KIND_CHANNEL, 4, ch, sizeof(ch)) == -EINVAL);
    REQUIRE(store_cpsWrite(STORE_KIND_CHANNEL, 3, ch, sizeof(ch) - 1)
            == -EINVAL);

    store_init(&io);
    REQUIRE(readRec(STORE_KIND_CHANNEL, 1, rec, &len) == 0);
    REQUIRE(len == CH_LEN);
    REQUIRE(strcmp(name(rec, 16), "CH11") == 0);
    REQUIRE(readRec(STORE_KIND_CHANNEL, 2, rec, &len) == 0);
    REQUIRE(strcmp(name(rec, 16), "CH2") == 0);
    REQUIRE(readRec(STORE_KIND_CHANNEL, 3, rec, &len) == -ENOENT);
    REQUIRE(readRec(9, 0, rec, &len) == -EINVAL);

    // Contacts and banks
    uint8_t ct[CT_LEN] = "ALL";
    REQUIRE(store_cpsWrite(STORE_KIND_CONTACT, 0, ct, sizeof(ct)) == 0);
    uint8_t bk[BK_MAX_LEN + 2] = "Simplex";
    put16(&bk[32], 3);
    put16(&bk[34], 2);
    put16(&bk[36], 0);
    put16(&bk[38], 1);
    REQUIRE(store_cpsWrite(STORE_KIND_BANK, 0, bk, 40) == 0);
    REQUIRE(store_cpsWrite(STORE_KIND_BANK, 1, bk, 41) == -EINVAL);
    put16(&bk[32], BK_MAX_CH + 1);
    REQUIRE(store_cpsWrite(STORE_KIND_BANK, 1, bk, sizeof(bk)) == -EINVAL);
    REQUIRE(readRec(STORE_KIND_BANK, 0, rec, &len) == 0);
    REQUIRE(len == 40);
    REQUIRE(strcmp(name(rec, 0), "Simplex") == 0);
    REQUIRE(get16(&rec[32]) == 3);
    REQUIRE(get16(&rec[38]) == 1);

    // Counts and capacities
    REQUIRE(readRec(STORE_KIND_INFO, 0, rec, &len) == 0);
    REQUIRE(len == INFO_LEN);
    REQUIRE(get16(&rec[0]) == 3);
    REQUIRE(get16(&rec[2]) == 1);
    REQUIRE(get16(&rec[4]) == 1);
    REQUIRE(get16(&rec[6]) == STORE_CH_MAX);
    REQUIRE(get16(&rec[8]) == STORE_CT_MAX);
    REQUIRE(get16(&rec[10]) == STORE_B_MAX);
    REQUIRE(get16(&rec[12]) == BK_MAX_CH);

    // A header write cut by a power loss: the previous copy stays
    channel(ch, 3);
    REQUIRE(store_cpsWrite(STORE_KIND_CHANNEL, 3, ch, sizeof(ch)) == 0);
    const uint32_t hdr = (get16(&chip.mem[4]) > get16(&chip.mem[0x104])) ?
                             0x000 :
                             0x100;
    chip.mem[hdr + 12] ^= 0xFF;
    store_init(&io);
    REQUIRE(store_state() == STORE_OK);
    REQUIRE(readRec(STORE_KIND_INFO, 0, rec, &len) == 0);
    REQUIRE(get16(&rec[0]) == 3);

    // Counts only ever shrink
    uint8_t cnt[6];
    put16(&cnt[0], 9);
    put16(&cnt[2], 1);
    put16(&cnt[4], 1);
    REQUIRE(store_cpsWrite(STORE_KIND_INFO, 0, cnt, sizeof(cnt)) == -EINVAL);
    put16(&cnt[0], 2);
    REQUIRE(store_cpsWrite(STORE_KIND_INFO, 0, cnt, sizeof(cnt)) == 0);
    REQUIRE(readRec(STORE_KIND_CHANNEL, 2, rec, &len) == -ENOENT);

    // Capacity
    for (uint32_t i = 2; i < STORE_CH_MAX; i++) {
        channel(ch, i);
        REQUIRE(store_cpsWrite(STORE_KIND_CHANNEL, i, ch, sizeof(ch)) == 0);
    }
    REQUIRE(store_cpsWrite(STORE_KIND_CHANNEL, STORE_CH_MAX, ch, sizeof(ch))
            == -ENOSPC);
    store_init(&io);
    REQUIRE(readRec(STORE_KIND_CHANNEL, STORE_CH_MAX - 1, rec, &len) == 0);
    REQUIRE(strcmp(name(rec, 16), "CH1023") == 0);
    REQUIRE(readRec(STORE_KIND_CONTACT, 0, rec, &len) == 0);
    REQUIRE(len == CT_LEN);
    REQUIRE(strcmp(name(rec, 0), "ALL") == 0);

    // Banks fill their part of the area up to the radio's area, and no further
    memset(bk, 0, sizeof(bk));
    put16(&bk[32], BK_MAX_CH);
    for (uint32_t i = 1; i < STORE_B_MAX; i++) {
        snprintf(reinterpret_cast<char *>(bk), 32, "B%u", i);
        REQUIRE(store_cpsWrite(STORE_KIND_BANK, i, bk, BK_MAX_LEN) == 0);
    }
    REQUIRE(store_cpsWrite(STORE_KIND_BANK, STORE_B_MAX, bk, BK_MAX_LEN)
            == -ENOSPC);
    REQUIRE(chip.maxWrite == BANKS_END - 1);
    REQUIRE(readRec(STORE_KIND_BANK, 0, rec, &len) == 0);
    REQUIRE(strcmp(name(rec, 0), "Simplex") == 0);
    REQUIRE(readRec(STORE_KIND_CHANNEL, STORE_CH_MAX - 1, rec, &len) == 0);
    REQUIRE(strcmp(name(rec, 16), "CH1023") == 0);
    REQUIRE(chip.protWrites == 0);
    REQUIRE(calIntact());
}

TEST_CASE("ID-5100 store takes layout 2 and leaves other layouts alone",
          "[id5100][store]")
{
    uint8_t ch[CH_LEN];
    channel(ch, 0);

    // Layout 2 with at most 41 banks is layout 3, and is rewritten so
    blank(0xFF);
    writeHeader(2, STORE_B_MAX);
    store_init(&io);
    REQUIRE(store_state() == STORE_OK);
    store_init(&io);
    REQUIRE(store_state() == STORE_OK);
    REQUIRE(get16(&chip.mem[0x100 + 10]) == STORE_LAYOUT);

    // Layout 2 with its 42nd bank in use, and layout 1, wait for eeinit
    for (uint16_t layout = 1; layout <= 2; layout++) {
        blank(0xFF);
        writeHeader(layout, STORE_B_MAX + 1);
        store_init(&io);
        REQUIRE(store_state() == STORE_UNSUPPORTED);
        REQUIRE(store_cpsWrite(STORE_KIND_CHANNEL, 0, ch, sizeof(ch))
                == -ENODEV);
        REQUIRE(chip.commits == 0);
    }
}

TEST_CASE("ID-5100 store remembers the power state", "[id5100][store]")
{
    // Stock EEPROM: on, and nothing written
    blank(0x00);
    store_init(&io);
    int commits = chip.commits;
    REQUIRE(store_powerOn());
    store_setPowerOn(false);
    REQUIRE(store_powerOn());
    REQUIRE(chip.commits == commits);

    // eeinit writes "on"; off is written once and read back
    REQUIRE(store_format() == 0);
    REQUIRE(store_powerOn());
    REQUIRE(chip.mem[0xFF] == 1);
    store_setPowerOn(false);
    commits = chip.commits;
    store_setPowerOn(false);
    REQUIRE_FALSE(store_powerOn());
    REQUIRE(chip.mem[0xFF] == 0);
    REQUIRE(chip.commits == commits);

    store_init(&io);
    REQUIRE_FALSE(store_powerOn());
    REQUIRE(store_state() == STORE_OK);
    store_setPowerOn(true);
    store_init(&io);
    REQUIRE(store_powerOn());
    REQUIRE(chip.mem[0xFF] == 1);
}

TEST_CASE("ID-5100 store keeps the M17 DV deviation record", "[id5100][store]")
{
    uint16_t hz[2];
    const uint16_t cal[2] = { 2100, 1971 };

    // Not before eeinit: a stock EEPROM's page is not ours to write
    blank(0x00);
    store_init(&io);
    REQUIRE(store_dvCalRead(hz) == -ENODATA);
    REQUIRE(store_dvCalWrite(cal) == -EPERM);
    REQUIRE(chip.commits == 0);

    blank(0xFF);
    store_init(&io);
    REQUIRE(store_format() == 0);
    REQUIRE(store_dvCalRead(hz) == -ENODATA);
    REQUIRE(store_dvCalWrite(cal) == 0);
    REQUIRE(chip.mem[0x1F0] == 'D');
    REQUIRE(chip.mem[0x1F1] == 'V');

    // Across a restart and the header's own writes
    store_init(&io);
    REQUIRE(store_format() == 0);
    REQUIRE(store_dvCalRead(hz) == 0);
    REQUIRE(hz[0] == 2100);
    REQUIRE(hz[1] == 1971);

    // A damaged record is no record
    chip.mem[0x1F3] ^= 0x01;
    REQUIRE(store_dvCalRead(hz) == -ENODATA);
}

TEST_CASE("ID-5100 store keeps the APRS settings' record", "[id5100][store]")
{
    uint8_t rec[128];
    size_t len = sizeof(rec);
    uint8_t a[90], b[90];
    for (size_t i = 0; i < sizeof(a); i++) {
        a[i] = static_cast<uint8_t>(i + 1);
        b[i] = static_cast<uint8_t>(200 - i);
    }

    // Not before eeinit
    blank(0x00);
    store_init(&io);
    REQUIRE(store_cpsRead(STORE_KIND_APRS, 0, rec, &len) == -ENODEV);
    REQUIRE(store_cpsWrite(STORE_KIND_APRS, 0, a, sizeof(a)) == -ENODEV);
    REQUIRE(chip.commits == 0);

    blank(0xFF);
    store_init(&io);
    REQUIRE(store_format() == 0);
    len = sizeof(rec);
    REQUIRE(store_cpsRead(STORE_KIND_APRS, 0, rec, &len) == -ENOENT);

    // Written, read back, across a restart and eeinit's header writes
    REQUIRE(store_cpsWrite(STORE_KIND_APRS, 0, a, sizeof(a)) == 0);
    REQUIRE(store_cpsWrite(STORE_KIND_APRS, 0, b, sizeof(b)) == 0);
    store_init(&io);
    REQUIRE(store_format() == 0);
    len = sizeof(rec);
    REQUIRE(store_cpsRead(STORE_KIND_APRS, 0, rec, &len) == 0);
    REQUIRE(len == sizeof(b));
    CHECK(memcmp(rec, b, sizeof(b)) == 0);

    // Both slots used: a damaged newer one leaves the older
    CHECK(memcmp(&chip.mem[0x20], "APRS", 4) == 0);
    CHECK(memcmp(&chip.mem[0x120], "APRS", 4) == 0);
    chip.mem[0x120 + 20] ^= 0x01;
    len = sizeof(rec);
    REQUIRE(store_cpsRead(STORE_KIND_APRS, 0, rec, &len) == 0);
    CHECK(memcmp(rec, a, sizeof(a)) == 0);

    // The header, the power state and the DV record are untouched
    const uint16_t cal[2] = { 2100, 1971 };
    uint16_t hz[2];
    REQUIRE(store_dvCalWrite(cal) == 0);
    REQUIRE(store_cpsWrite(STORE_KIND_APRS, 0, b, sizeof(b)) == 0);
    REQUIRE(store_dvCalRead(hz) == 0);
    store_init(&io);
    CHECK(store_state() == STORE_OK);

    // Other indexes and lengths are refused
    CHECK(store_cpsWrite(STORE_KIND_APRS, 1, a, sizeof(a)) == -EINVAL);
    uint8_t big[130] = { 0 };
    CHECK(store_cpsWrite(STORE_KIND_APRS, 0, big, sizeof(big)) == -EINVAL);
    CHECK(calIntact());
}

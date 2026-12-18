/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Settings and codeplug in the main unit's EEPROM, see store.h.
 */

#include <errno.h>
#include <string.h>
#include "core/crc.h"
#include "store.h"

#define HDR_A 0x00000u
#define HDR_B 0x00100u
#define POWER_ADDR 0x000FFu /* last byte of the first header page */
#define DVCAL_ADDR 0x001F0u /* the DV deviation record, in the second's */
#define DVCAL_LEN 8u        /* "DV", VHF u16, UHF u16, CRC-16 */
#define APRS_A 0x00020u     /* the APRS settings, in the header pages */
#define APRS_B 0x00120u
#define APRS_MAX 120u       /* its record's longest */
#define NVM_BASE 0x00200u
#define CH_BASE 0x00400u
#define CT_BASE 0x28400u
#define BK_BASE 0x2AC00u
#define RADIO_BASE 0x2FE00u
#define CH_SLOT 160u
#define CT_SLOT 40u
#define BK_SLOT 512u
#define SLOT_HEAD 10u /* tag, seq, len */
#define SLOT_MAX (256u - SLOT_HEAD - 2u)
#define HDR_LEN 8u
#define CH_LEN 158u    /* a channel record, codeplug v0.2 */
#define CT_LEN 39u     /* a contact record */
#define BK_HDR_LEN 34u /* a bank's name and channel count */
#define BK_MAX_CH 239u /* channels a bank record holds */
#define INFO_LEN 14u   /* counts and capacities, 7 x u16 */
#define INFO_W_LEN 6u  /* new counts, 3 x u16 */
#define LAYOUT_2 2u    /* layout 3 with a 42nd bank for the radio's area */

static const uint8_t TAG_HDR[4] = { 'O', 'R', 'T', 'X' };
static const uint8_t TAG_APRS[4] = { 'A', 'P', 'R', 'S' };

/* The layout must fill the area and no more */
_Static_assert(CH_BASE + STORE_CH_MAX * CH_SLOT == CT_BASE, "channels");
_Static_assert(CT_BASE + STORE_CT_MAX * CT_SLOT == BK_BASE, "contacts");
_Static_assert(BK_BASE + STORE_B_MAX * BK_SLOT == RADIO_BASE, "banks");
_Static_assert(RADIO_BASE + STORE_RADIO_AREA_SIZE == STORE_AREA_END, "radio");
_Static_assert(NVM_BASE + STORE_UI_AREA_SIZE == CH_BASE, "head area");
_Static_assert(HDR_A + SLOT_HEAD + HDR_LEN + 2u <= POWER_ADDR, "power state");
_Static_assert(HDR_B + SLOT_HEAD + HDR_LEN + 2u <= DVCAL_ADDR, "DV record");
_Static_assert((HDR_A + SLOT_HEAD + HDR_LEN + 2u <= APRS_A)
                   && (APRS_A + SLOT_HEAD + APRS_MAX + 2u <= POWER_ADDR),
               "APRS slot A");
_Static_assert((HDR_B + SLOT_HEAD + HDR_LEN + 2u <= APRS_B)
                   && (APRS_B + SLOT_HEAD + APRS_MAX + 2u <= DVCAL_ADDR),
               "APRS slot B");
_Static_assert(CH_SLOT >= CH_LEN, "channel slot");
_Static_assert(CT_SLOT >= CT_LEN, "contact slot");
_Static_assert(BK_SLOT >= BK_HDR_LEN + 2u * BK_MAX_CH, "bank slot");

/** One of the two copies of a dual-slot record. */
struct slot {
    bool valid;
    uint32_t seq;
    uint16_t len;
};

static const struct storeIo *io;
static uint8_t state;
static uint16_t gen;
static uint16_t counts[3];              /* channels, contacts, banks */
static uint32_t hdrSeq;
static uint32_t hdrNext;                /* address of the older header slot */
static uint8_t nvm[STORE_UI_AREA_SIZE]; /* the head's area, as in the EEPROM */
static bool nvmWritten;                 /* the area holds something */
static bool powerOn;                    /* not switched off by the key */
static uint8_t page[256];

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)get16(p) | ((uint32_t)get16(p + 2) << 16);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, (uint16_t)v);
    put16(p + 2, (uint16_t)(v >> 16));
}

/**
 * Read one slot into page[].
 *
 * @return 0 (s says if it is valid) or a negative errno code.
 */
static int readSlot(uint32_t addr, const uint8_t *tag, struct slot *s)
{
    s->valid = false;

    int ret = io->read(addr, page, SLOT_HEAD);
    if (ret < 0)
        return ret;

    uint16_t len = get16(&page[8]);
    if ((memcmp(page, tag, 4) != 0) || (len > SLOT_MAX))
        return 0;

    ret = io->read(addr + SLOT_HEAD, &page[SLOT_HEAD], len + 2u);
    if (ret < 0)
        return ret;

    uint16_t crc = get16(&page[SLOT_HEAD + len]);
    if (crc != crc_ccittFalse(page, SLOT_HEAD + len))
        return 0;

    s->valid = true;
    s->seq = get32(&page[4]);
    s->len = len;
    return 0;
}

static int writeSlot(uint32_t addr, const uint8_t *tag, uint32_t seq,
                     const uint8_t *data, uint16_t len)
{
    memcpy(page, tag, 4);
    put32(&page[4], seq);
    put16(&page[8], len);
    memcpy(&page[SLOT_HEAD], data, len);
    put16(&page[SLOT_HEAD + len], crc_ccittFalse(page, SLOT_HEAD + len));
    return io->write(addr, page, SLOT_HEAD + len + 2u);
}

/** True if sequence a is newer than b. */
static bool newer(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) > 0;
}

/**
 * Pick the newer valid slot of a pair; its data is left in page[].
 *
 * @param win: the winner, not valid if neither slot is.
 * @param next: the address to write next (the loser).
 * @return 0 or a negative errno code.
 */
static int pickSlot(uint32_t a, uint32_t b, const uint8_t *tag,
                    struct slot *win, uint32_t *next)
{
    struct slot sa, sb;
    int ret = readSlot(a, tag, &sa);
    if (ret == 0)
        ret = readSlot(b, tag, &sb);
    if (ret < 0)
        return ret;

    bool useA = sa.valid && (!sb.valid || newer(sa.seq, sb.seq));
    *win = useA ? sa : sb;
    *next = useA ? b : a;

    /* page[] holds b; read a again if it won */
    if (useA)
        return readSlot(a, tag, &sa);

    return 0;
}

/** Forget the NVM area held in RAM. */
static void nvmBlank()
{
    memset(nvm, 0xFF, sizeof(nvm));
    nvmWritten = false;
}

static int writeHeader(const uint16_t *c)
{
    uint8_t d[HDR_LEN];
    put16(&d[0], STORE_LAYOUT);
    put16(&d[2], c[0]);
    put16(&d[4], c[1]);
    put16(&d[6], c[2]);

    int ret = writeSlot(hdrNext, TAG_HDR, hdrSeq + 1, d, HDR_LEN);
    if (ret < 0)
        return ret;

    hdrSeq++;
    hdrNext = (hdrNext == HDR_A) ? HDR_B : HDR_A;
    memcpy(counts, c, sizeof(counts));
    gen++;
    return 0;
}

void store_reload()
{
    struct slot s;

    state = STORE_NOT_INIT;
    powerOn = true;
    counts[0] = counts[1] = counts[2] = 0;
    hdrSeq = 0;
    hdrNext = HDR_A;
    gen++;

    if (pickSlot(HDR_A, HDR_B, TAG_HDR, &s, &hdrNext) < 0) {
        state = STORE_FAILED;
        return;
    }

    if (s.valid == false)
        return;

    hdrSeq = s.seq;
    uint16_t layout = get16(&page[SLOT_HEAD]);
    counts[0] = get16(&page[SLOT_HEAD + 2]);
    counts[1] = get16(&page[SLOT_HEAD + 4]);
    counts[2] = get16(&page[SLOT_HEAD + 6]);

    /* Layout 2 is layout 3 unless its 42nd bank is in use */
    bool upgrade = (layout == LAYOUT_2) && (counts[2] <= STORE_B_MAX);
    if ((s.len != HDR_LEN) || ((layout != STORE_LAYOUT) && !upgrade)) {
        counts[0] = counts[1] = counts[2] = 0;
        state = STORE_UNSUPPORTED;
        return;
    }

    if (counts[0] > STORE_CH_MAX)
        counts[0] = STORE_CH_MAX;
    if (counts[1] > STORE_CT_MAX)
        counts[1] = STORE_CT_MAX;
    if (counts[2] > STORE_B_MAX)
        counts[2] = STORE_B_MAX;

    if (io->read(NVM_BASE, nvm, sizeof(nvm)) < 0) {
        nvmBlank();
        state = STORE_FAILED;
        return;
    }

    nvmWritten = false;
    for (size_t i = 0; i < sizeof(nvm); i++)
        nvmWritten |= (nvm[i] != 0xFF);

    uint8_t power;
    if (io->read(POWER_ADDR, &power, 1) == 0)
        powerOn = (power != 0);

    state = STORE_OK;
    if (upgrade && (writeHeader(counts) < 0))
        state = STORE_FAILED;
}

void store_init(const struct storeIo *eeprom)
{
    io = eeprom;
    nvmBlank();
    store_reload();
}

uint8_t store_state()
{
    return state;
}

uint16_t store_gen()
{
    return gen;
}

bool store_powerOn()
{
    return powerOn;
}

void store_setPowerOn(bool on)
{
    uint8_t b = on ? 1 : 0;
    if ((state == STORE_OK) && (on != powerOn)
        && (io->write(POWER_ADDR, &b, 1) == 0))
        powerOn = on;
}

int store_dvCalRead(uint16_t hz[2])
{
    uint8_t r[DVCAL_LEN];

    if (state != STORE_OK)
        return -ENODATA;
    int ret = io->read(DVCAL_ADDR, r, sizeof(r));
    if (ret < 0)
        return ret;
    if ((r[0] != 'D') || (r[1] != 'V')
        || (get16(&r[6]) != crc_ccittFalse(r, 6)))
        return -ENODATA;

    hz[0] = get16(&r[2]);
    hz[1] = get16(&r[4]);
    return 0;
}

int store_dvCalWrite(const uint16_t hz[2])
{
    uint8_t r[DVCAL_LEN] = { 'D', 'V' };

    if (state != STORE_OK)
        return -EPERM;
    put16(&r[2], hz[0]);
    put16(&r[4], hz[1]);
    put16(&r[6], crc_ccittFalse(r, 6));
    return io->write(DVCAL_ADDR, r, sizeof(r));
}

int store_format()
{
    static const uint16_t zero[3] = { 0, 0, 0 };

    /* Newest seq of either header copy, valid or not, so ours wins */
    for (uint32_t a = HDR_A; a <= HDR_B; a += HDR_B - HDR_A) {
        int ret = io->read(a, page, SLOT_HEAD);
        if (ret < 0)
            return ret;
        if ((memcmp(page, TAG_HDR, 4) == 0) && newer(get32(&page[4]), hdrSeq))
            hdrSeq = get32(&page[4]);
    }

    /* Both copies, so an older valid one can never come back; then the NVM
     * area held in RAM, blank if the head sent none, and the power state */
    static const uint8_t on = 1;
    int ret = writeHeader(zero);
    if (ret == 0)
        ret = writeHeader(zero);
    if (ret == 0)
        ret = io->write(NVM_BASE, nvm, sizeof(nvm));
    if (ret == 0)
        ret = io->write(POWER_ADDR, &on, 1);
    if (ret < 0)
        return ret;

    /* Read back what was written, as a power-up would */
    store_reload();
    return (state == STORE_OK) ? 0 : -EIO;
}

static bool inArea(uint32_t offset, size_t len, size_t size)
{
    return (len > 0) && (offset + len <= size);
}

int store_uiRead(uint32_t offset, uint8_t *data, size_t len)
{
    if (!inArea(offset, len, sizeof(nvm)))
        return -EINVAL;

    if (!nvmWritten)
        return -ENOENT;

    memcpy(data, &nvm[offset], len);
    return 0;
}

int store_uiWrite(uint32_t offset, const uint8_t *data, size_t len)
{
    if (!inArea(offset, len, sizeof(nvm)))
        return -EINVAL;

    /* Held in RAM until eeinit, so the head runs with what it set */
    if (state != STORE_OK) {
        memcpy(&nvm[offset], data, len);
        nvmWritten = true;
        return -ENODEV;
    }

    if (nvmWritten && (memcmp(&nvm[offset], data, len) == 0))
        return 0;

    if (io->write(NVM_BASE + offset, data, len) < 0)
        return -EIO;

    memcpy(&nvm[offset], data, len);
    nvmWritten = true;
    return 0;
}

int store_radioRead(uint32_t offset, uint8_t *data, size_t len)
{
    if (!inArea(offset, len, STORE_RADIO_AREA_SIZE))
        return -EINVAL;

    if (state != STORE_OK)
        return -ENODEV;

    return (io->read(RADIO_BASE + offset, data, len) < 0) ? -EIO : 0;
}

int store_radioWrite(uint32_t offset, const uint8_t *data, size_t len)
{
    if (!inArea(offset, len, STORE_RADIO_AREA_SIZE))
        return -EINVAL;

    if (state != STORE_OK)
        return -ENODEV;

    return (io->write(RADIO_BASE + offset, data, len) < 0) ? -EIO : 0;
}

/** EEPROM address of a record, 0 for an unknown kind. */
static uint32_t recordAddr(uint8_t kind, uint32_t index)
{
    switch (kind) {
        case STORE_KIND_CHANNEL:
            return CH_BASE + index * CH_SLOT;
        case STORE_KIND_CONTACT:
            return CT_BASE + index * CT_SLOT;
        case STORE_KIND_BANK:
            return BK_BASE + index * BK_SLOT;
        default:
            return 0;
    }
}

/** Fixed length of a record kind; a bank's is its header's. */
static size_t recordLen(uint8_t kind)
{
    switch (kind) {
        case STORE_KIND_CHANNEL:
            return CH_LEN;
        case STORE_KIND_CONTACT:
            return CT_LEN;
        default:
            return BK_HDR_LEN;
    }
}

/** Error for a store that cannot serve records. */
static int notReady()
{
    return (state == STORE_FAILED) ? -EIO : -ENODEV;
}

/** The APRS record: the newer valid slot. */
static int aprsRead(uint8_t *data, size_t *len)
{
    struct slot win;
    uint32_t next;

    if (state != STORE_OK)
        return notReady();
    if (pickSlot(APRS_A, APRS_B, TAG_APRS, &win, &next) < 0)
        return -EIO;
    if (!win.valid)
        return -ENOENT;
    if (*len < win.len)
        return -EINVAL;

    memcpy(data, &page[SLOT_HEAD], win.len);
    *len = win.len;
    return 0;
}

/** The APRS record: into the older slot, one sequence on. */
static int aprsWrite(const uint8_t *data, size_t n)
{
    struct slot win;
    uint32_t next;

    if (state != STORE_OK)
        return notReady();
    if ((n == 0) || (n > APRS_MAX))
        return -EINVAL;
    if (pickSlot(APRS_A, APRS_B, TAG_APRS, &win, &next) < 0)
        return -EIO;

    const uint32_t seq = win.valid ? win.seq + 1u : 1u;
    return (writeSlot(next, TAG_APRS, seq, data, (uint16_t)n) < 0) ? -EIO : 0;
}

int store_cpsRead(uint8_t kind, uint32_t index, uint8_t *data, size_t *len)
{
    if (kind == STORE_KIND_INFO) {
        static const uint16_t max[4] = { STORE_CH_MAX, STORE_CT_MAX,
                                         STORE_B_MAX, BK_MAX_CH };
        if (*len < INFO_LEN)
            return -EINVAL;

        for (int i = 0; i < 3; i++)
            put16(&data[2 * i], counts[i]);
        for (int i = 0; i < 4; i++)
            put16(&data[6 + 2 * i], max[i]);
        *len = INFO_LEN;
        return 0;
    }

    if (kind == STORE_KIND_APRS)
        return (index == 0) ? aprsRead(data, len) : -EINVAL;

    if ((kind < STORE_KIND_CHANNEL) || (kind > STORE_KIND_BANK))
        return -EINVAL;

    if (index >= counts[kind - 1])
        return (state == STORE_OK) ? -ENOENT : notReady();

    uint32_t addr = recordAddr(kind, index);
    size_t n = recordLen(kind);
    if ((*len < n) || (io->read(addr, data, n) < 0))
        return (*len < n) ? -EINVAL : -EIO;

    if (kind == STORE_KIND_BANK) {
        uint16_t count = get16(&data[BK_HDR_LEN - 2]);
        size_t full = BK_HDR_LEN + 2u * count;
        if ((count > BK_MAX_CH) || (*len < full))
            return -EIO;
        if (io->read(addr + n, data + n, full - n) < 0)
            return -EIO;
        n = full;
    }

    *len = n;
    return 0;
}

int store_cpsWrite(uint8_t kind, uint32_t index, const uint8_t *rec, size_t n)
{
    if (state != STORE_OK)
        return notReady();

    if (kind == STORE_KIND_INFO) {
        uint16_t c[3];
        if (n != INFO_W_LEN)
            return -EINVAL;

        for (int i = 0; i < 3; i++) {
            c[i] = get16(&rec[2 * i]);
            if (c[i] > counts[i])
                return -EINVAL;
        }

        return (writeHeader(c) < 0) ? -EIO : 0;
    }

    if (kind == STORE_KIND_APRS)
        return (index == 0) ? aprsWrite(rec, n) : -EINVAL;

    if ((kind < STORE_KIND_CHANNEL) || (kind > STORE_KIND_BANK))
        return -EINVAL;

    /* A record of its kind's length; a bank as long as its count says */
    size_t want = recordLen(kind);
    if (kind == STORE_KIND_BANK) {
        uint16_t count = (n >= BK_HDR_LEN) ? get16(&rec[BK_HDR_LEN - 2]) : 0;
        if (count > BK_MAX_CH)
            return -EINVAL;
        want = BK_HDR_LEN + 2u * count;
    }

    if (n != want)
        return -EINVAL;

    static const uint16_t max[3] = { STORE_CH_MAX, STORE_CT_MAX, STORE_B_MAX };
    uint8_t k = (uint8_t)(kind - 1);
    if (index > counts[k])
        return -EINVAL;
    if (index >= max[k])
        return -ENOSPC;

    /* Record first: an append shows only once the header counts it */
    if (io->write(recordAddr(kind, index), rec, n) < 0)
        return -EIO;

    if (index == counts[k]) {
        uint16_t c[3];
        memcpy(c, counts, sizeof(c));
        c[k]++;
        if (writeHeader(c) < 0)
            return -EIO;
    } else {
        gen++;
    }

    return 0;
}

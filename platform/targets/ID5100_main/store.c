/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Settings and codeplug in the main unit's EEPROM, see store.h.
 */

#include <errno.h>
#include <string.h>
#include "id5100_link.h"
#include "store.h"

#define HDR_A 0x00000u
#define HDR_B 0x00100u
#define POWER_ADDR 0x000FFu /* last byte of the first header page */
#define NVM_BASE 0x00200u
#define CH_BASE 0x00400u
#define CT_BASE 0x28400u
#define BK_BASE 0x2AC00u
#define CH_SLOT 160u
#define CT_SLOT 40u
#define BK_SLOT 512u
#define SLOT_HEAD 10u /* tag, seq, len */
#define SLOT_MAX (256u - SLOT_HEAD - 2u)
#define HDR_LEN 8u

static const uint8_t TAG_HDR[4] = { 'O', 'R', 'T', 'X' };

/* The layout must fill the area and no more */
_Static_assert(CH_BASE + STORE_CH_MAX * CH_SLOT == CT_BASE, "channels");
_Static_assert(CT_BASE + STORE_CT_MAX * CT_SLOT == BK_BASE, "contacts");
_Static_assert(BK_BASE + STORE_B_MAX * BK_SLOT == STORE_AREA_END, "banks");
_Static_assert(NVM_BASE + LINK_NVM_SIZE == CH_BASE, "NVM area");
_Static_assert(HDR_A + SLOT_HEAD + HDR_LEN + 2u <= POWER_ADDR, "power state");
_Static_assert(CH_SLOT >= LINK_CPS_CHANNEL_LEN, "channel slot");
_Static_assert(CT_SLOT >= LINK_CPS_CONTACT_LEN, "contact slot");
_Static_assert(BK_SLOT >= LINK_CPS_BANK_MAX_LEN, "bank slot");

/** One of the two copies of a dual-slot record. */
struct slot {
    bool valid;
    uint32_t seq;
    uint16_t len;
};

static const struct storeIo *io;
static uint8_t state;
static uint16_t gen;
static uint16_t counts[3];         /* channels, contacts, banks */
static uint32_t hdrSeq;
static uint32_t hdrNext;           /* address of the older header slot */
static uint8_t nvm[LINK_NVM_SIZE]; /* the head's NVM area, as in the EEPROM */
static bool nvmWritten;            /* the area holds something */
static bool powerOn;               /* not switched off by the key */
static uint8_t page[256];

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)link_get16(p) | ((uint32_t)link_get16(p + 2) << 16);
}

static void put32(uint8_t *p, uint32_t v)
{
    link_put16(p, (uint16_t)v);
    link_put16(p + 2, (uint16_t)(v >> 16));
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

    uint16_t len = link_get16(&page[8]);
    if ((memcmp(page, tag, 4) != 0) || (len > SLOT_MAX))
        return 0;

    ret = io->read(addr + SLOT_HEAD, &page[SLOT_HEAD], len + 2u);
    if (ret < 0)
        return ret;

    uint16_t crc = link_get16(&page[SLOT_HEAD + len]);
    if (crc != link_crc16(page, SLOT_HEAD + len))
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
    link_put16(&page[8], len);
    memcpy(&page[SLOT_HEAD], data, len);
    link_put16(&page[SLOT_HEAD + len], link_crc16(page, SLOT_HEAD + len));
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

void store_reload()
{
    struct slot s;

    state = LINK_STORE_NOT_INIT;
    powerOn = true;
    counts[0] = counts[1] = counts[2] = 0;
    hdrSeq = 0;
    hdrNext = HDR_A;
    gen++;

    if (pickSlot(HDR_A, HDR_B, TAG_HDR, &s, &hdrNext) < 0) {
        state = LINK_STORE_FAILED;
        return;
    }

    if (s.valid == false)
        return;

    hdrSeq = s.seq;
    if ((s.len != HDR_LEN) || (link_get16(&page[SLOT_HEAD]) != STORE_LAYOUT)) {
        state = LINK_STORE_UNSUPPORTED;
        return;
    }

    counts[0] = link_get16(&page[SLOT_HEAD + 2]);
    counts[1] = link_get16(&page[SLOT_HEAD + 4]);
    counts[2] = link_get16(&page[SLOT_HEAD + 6]);
    if (counts[0] > STORE_CH_MAX)
        counts[0] = STORE_CH_MAX;
    if (counts[1] > STORE_CT_MAX)
        counts[1] = STORE_CT_MAX;
    if (counts[2] > STORE_B_MAX)
        counts[2] = STORE_B_MAX;

    if (io->read(NVM_BASE, nvm, sizeof(nvm)) < 0) {
        nvmBlank();
        state = LINK_STORE_FAILED;
        return;
    }

    nvmWritten = false;
    for (size_t i = 0; i < sizeof(nvm); i++)
        nvmWritten |= (nvm[i] != 0xFF);

    uint8_t power;
    if (io->read(POWER_ADDR, &power, 1) == 0)
        powerOn = (power != 0);

    state = LINK_STORE_OK;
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
    if ((state == LINK_STORE_OK) && (on != powerOn)
        && (io->write(POWER_ADDR, &b, 1) == 0))
        powerOn = on;
}

static int writeHeader(const uint16_t *c)
{
    uint8_t d[HDR_LEN];
    link_put16(&d[0], STORE_LAYOUT);
    link_put16(&d[2], c[0]);
    link_put16(&d[4], c[1]);
    link_put16(&d[6], c[2]);

    int ret = writeSlot(hdrNext, TAG_HDR, hdrSeq + 1, d, HDR_LEN);
    if (ret < 0)
        return ret;

    hdrSeq++;
    hdrNext = (hdrNext == HDR_A) ? HDR_B : HDR_A;
    memcpy(counts, c, sizeof(counts));
    gen++;
    return 0;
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
    return (state == LINK_STORE_OK) ? 0 : -EIO;
}

static bool nvmRange(uint16_t offset, uint16_t len)
{
    return (len > 0) && ((uint32_t)offset + len <= LINK_NVM_SIZE);
}

size_t store_nvmRead(uint16_t offset, uint16_t len, uint8_t *body)
{
    if (nvmRange(offset, len) == false) {
        link_pack_nvm_data(LINK_ST_BAD_REQUEST, state, offset, body);
        return LINK_NVM_DATA_HDR_LEN;
    }

    link_pack_nvm_data(nvmWritten ? LINK_ST_OK : LINK_ST_NOT_FOUND, state,
                       offset, body);
    memcpy(&body[LINK_NVM_DATA_HDR_LEN], &nvm[offset], len);
    return LINK_NVM_DATA_HDR_LEN + len;
}

uint8_t store_nvmWrite(uint16_t offset, const uint8_t *data, uint16_t len)
{
    if (nvmRange(offset, len) == false)
        return LINK_ST_BAD_REQUEST;

    if (state != LINK_STORE_OK) {
        memcpy(&nvm[offset], data, len);
        nvmWritten = true;
        return LINK_ST_NOT_INIT;
    }

    if (nvmWritten && (memcmp(&nvm[offset], data, len) == 0))
        return LINK_ST_OK;

    if (io->write(NVM_BASE + offset, data, len) < 0)
        return LINK_ST_IO_ERROR;

    memcpy(&nvm[offset], data, len);
    nvmWritten = true;
    return LINK_ST_OK;
}

/** EEPROM address of a record, 0 for an unknown kind. */
static uint32_t recordAddr(uint8_t kind, uint16_t index)
{
    switch (kind) {
        case LINK_CPS_CHANNEL:
            return CH_BASE + (uint32_t)index * CH_SLOT;
        case LINK_CPS_CONTACT:
            return CT_BASE + (uint32_t)index * CT_SLOT;
        case LINK_CPS_BANK:
            return BK_BASE + (uint32_t)index * BK_SLOT;
        default:
            return 0;
    }
}

static uint8_t errStatus()
{
    return (state == LINK_STORE_FAILED) ? LINK_ST_IO_ERROR : LINK_ST_NOT_INIT;
}

size_t store_cpsRead(uint8_t kind, uint16_t index, uint8_t *body)
{
    uint8_t *rec = &body[LINK_STORE_RESULT_LEN];
    size_t len = 0;
    uint8_t status = LINK_ST_OK;

    if (kind == LINK_CPS_INFO) {
        struct link_cps_info i = { counts[0],           counts[1],
                                   counts[2],           STORE_CH_MAX,
                                   STORE_CT_MAX,        STORE_B_MAX,
                                   LINK_CPS_BANK_MAX_CH };
        len = link_pack_cps_info(&i, rec);
    } else if ((kind < LINK_CPS_CHANNEL) || (kind > LINK_CPS_BANK)) {
        status = LINK_ST_BAD_REQUEST;
    } else if (index >= counts[kind - 1]) {
        status = (state == LINK_STORE_OK) ? LINK_ST_NOT_FOUND : errStatus();
    } else {
        uint32_t addr = recordAddr(kind, index);
        len = link_cps_record_len(kind, NULL, 0);
        if (io->read(addr, rec, len) < 0) {
            status = LINK_ST_IO_ERROR;
            len = 0;
        } else if (kind == LINK_CPS_BANK) {
            size_t full = link_cps_record_len(kind, rec, len);
            if ((full == 0)
                || (io->read(addr + len, rec + len, full - len) < 0)) {
                status = LINK_ST_IO_ERROR;
                full = 0;
            }
            len = full;
        }
    }

    link_pack_store_result(status, kind, index, body);
    return LINK_STORE_RESULT_LEN + len;
}

uint8_t store_cpsWrite(uint8_t kind, uint16_t index, const uint8_t *rec,
                       size_t n)
{
    if (state != LINK_STORE_OK)
        return errStatus();

    if ((n == 0) || (link_cps_record_len(kind, rec, n) != n))
        return LINK_ST_BAD_REQUEST;

    if (kind == LINK_CPS_INFO) {
        uint16_t c[3];
        for (int i = 0; i < 3; i++) {
            c[i] = link_get16(&rec[2 * i]);
            if (c[i] > counts[i])
                return LINK_ST_BAD_REQUEST;
        }

        return (writeHeader(c) < 0) ? LINK_ST_IO_ERROR : LINK_ST_OK;
    }

    static const uint16_t max[3] = { STORE_CH_MAX, STORE_CT_MAX, STORE_B_MAX };
    uint8_t k = (uint8_t)(kind - 1);
    if (index > counts[k])
        return LINK_ST_BAD_REQUEST;
    if (index >= max[k])
        return LINK_ST_FULL;

    /* Record first: an append shows only once the header counts it */
    if (io->write(recordAddr(kind, index), rec, n) < 0)
        return LINK_ST_IO_ERROR;

    if (index == counts[k]) {
        uint16_t c[3];
        memcpy(c, counts, sizeof(c));
        c[k]++;
        if (writeHeader(c) < 0)
            return LINK_ST_IO_ERROR;
    } else {
        gen++;
    }

    return LINK_ST_OK;
}

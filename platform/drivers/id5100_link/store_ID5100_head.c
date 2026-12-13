/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Settings and codeplug of the ID-5100 head, kept by the main unit: see
 * store_ID5100_head.h and LINK_PROTOCOL.md.
 */

#include <errno.h>
#include <pthread.h>
#include <string.h>
#include "interfaces/cps_io.h"
#include "interfaces/delays.h"
#include "interfaces/nvmem.h"
#include "core/nvmem_access.h"
#include "core/settings.h"
#include "core/utils.h"
#include "core/vfo.h"
#include "id5100_link.h"
#include "records_ID5100.h"
#include "rtx_ID5100_proxy.h"
#include "store_ID5100_head.h"

enum {
    REPLY_MS = 400, // the NVM area, the longest reply, is ~140 ms at 38400
    BOOT_MS = 2000, // the main unit boots alongside the head
    LATE_GET_MS = 2000,
    CHECK_MS = 500,
    PUT_RETRY_MS = 1000,
    CACHE_SIZE = 12, // a list screen of channel names, and some
    NVM_BLOCK = 16,  // dirty-tracking unit of the NVM area
};

_Static_assert(LINK_NVM_SIZE / NVM_BLOCK == 32, "one dirty bit a block");

/*
 * The head's NVM area: one device, laid out as the Linux emulator's state
 * file, so settings.c keeps two copies of the settings and vfo.c the VFO in
 * checked slices, as on any other radio. Its backing store is the main
 * unit's EEPROM; a RAM mirror serves reads, takes writes and is written back
 * by the rtx task.
 */
static int linkNvmRead(const struct nvmDevice *dev, uint32_t offset, void *data,
                       size_t len);
static int linkNvmWrite(const struct nvmDevice *dev, uint32_t offset,
                        const void *data, size_t len);

static const struct nvmOps linkNvmOps = {
    .read = linkNvmRead,
    .write = linkNvmWrite,
    .erase = NULL,
    .sync = NULL,
};

static const struct nvmInfo linkNvmInfo = {
    .write_size = 1,
    .erase_size = 1,
    .erase_cycles = 0xFFFFFFFF,
    .device_info = NVM_EEPROM | NVM_WRITE,
};

static const struct nvmDevice linkNvm = {
    .priv = NULL,
    .ops = &linkNvmOps,
    .info = &linkNvmInfo,
};

static const struct nvmPartition linkNvmParts[] = {
    NVM_PART_DEFINE(0x000, 256), // VFO, 170 bytes in slices
    NVM_PART_DEFINE(0x100, 128), // settings, copy A
    NVM_PART_DEFINE(0x180, 128), // settings, copy B
};

static const struct nvmDescriptor linkNvmArea = {
    .name = "Main unit EEPROM",
    .dev = &linkNvm,
    .baseAddr = 0,
    .size = LINK_NVM_SIZE,
    .nbPart = ARRAY_SIZE(linkNvmParts),
    .partitions = linkNvmParts,
};

const struct nvmTable nvmTab = {
    .areas = &linkNvmArea,
    .nbAreas = 1,
};

/* The request waiting for a reply; written by onFrame under the rx lock */
static struct {
    bool active;
    bool done;
    uint8_t type;
    uint8_t kind;
    uint16_t index;
    uint8_t status;
    uint8_t *dst;
    size_t cap;
    size_t len;
} want;

static pthread_mutex_t reqMutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t cpsMutex = PTHREAD_MUTEX_INITIALIZER;
static bool silent; // last request timed out, nothing since

static uint8_t storeState = ID5100_STORE_UNKNOWN;
static uint16_t gen;
static bool genValid;

/* NVM area: the mirror and its write-back, under the rx lock */
static uint8_t mirror[LINK_NVM_SIZE];
static bool loadTried;    // the boot load ran
static bool loaded;       // mirror holds the main unit's area
static bool canWrite;     // write-back allowed
static bool lateDone;     // after a boot without the main unit: it answered
static uint32_t dirty;    // blocks changed, not sent
static uint32_t inFlight; // blocks of the write awaiting its result
static uint16_t putOffset;
static long long putAt;
static long long checkAt;
static bool getInFlight;
static long long getAt;

/* Codeplug records, and the last bank whole */
struct entry {
    bool valid;
    uint8_t kind;
    uint16_t index;
    uint8_t rec[REC_CHANNEL_LEN];
};

static struct entry cache[CACHE_SIZE];
static unsigned victim;
static struct {
    bool valid;
    uint16_t index;
    uint8_t rec[LINK_CPS_BANK_MAX_LEN];
} bank;

static void flush()
{
    for (unsigned i = 0; i < CACHE_SIZE; i++)
        cache[i].valid = false;
    bank.valid = false;
}

static void complete(uint8_t status, const uint8_t *data, size_t n)
{
    if (n > want.cap)
        n = want.cap;
    if (n > 0)
        memcpy(want.dst, data, n);

    want.status = status;
    want.len = n;
    want.done = true;
    want.active = false;
}

static bool wanted(uint8_t type, uint8_t kind, uint16_t index)
{
    return want.active && (want.type == type) && (want.kind == kind)
        && (want.index == index);
}

/** The result of the NVM_WRITE in flight. */
static void putDone(uint8_t status)
{
    /* Held in RAM by an uninitialised main unit counts as written */
    if ((status != LINK_ST_OK) && (status != LINK_ST_NOT_INIT))
        dirty |= inFlight;

    inFlight = 0;
}

void id5100Store_onFrame(uint8_t type, const uint8_t *body, size_t len)
{
    uint8_t st;
    uint8_t kind;
    uint16_t index;
    int n;

    silent = false;

    switch (type) {
        case LINK_STORE_STATE:
            if (link_unpack_store_state(body, len, &st, &index) == false)
                break;
            storeState = st;
            if ((genValid == false) || (index != gen))
                flush();
            gen = index;
            genValid = true;
            break;

        case LINK_NVM_DATA:
            n = link_unpack_nvm_data(body, len, &st, &kind, &index);
            if (n < 0)
                break;
            storeState = kind;
            if (wanted(type, 0, index)) {
                complete(st, body + LINK_NVM_DATA_HDR_LEN, (size_t)n);
            } else if (getInFlight && (index == 0)) {
                /* Late answer, after a boot without the main unit: write
                 * only if it holds nothing, never over its own */
                getInFlight = false;
                if ((st == LINK_ST_OK) || (st == LINK_ST_NOT_FOUND)) {
                    lateDone = true;
                    canWrite = (st == LINK_ST_NOT_FOUND);
                    if (canWrite == false)
                        dirty = 0;
                }
            }
            break;

        case LINK_CPS_RECORD:
        case LINK_STORE_RESULT:
            n = link_unpack_store_result(body, len, &st, &kind, &index);
            if (n < 0)
                break;
            if ((type == LINK_STORE_RESULT) && (kind == LINK_CPS_NVM)
                && (inFlight != 0) && (index == putOffset))
                putDone(st);
            if (wanted(type, kind, index))
                complete(st, body + LINK_STORE_RESULT_LEN, (size_t)n);
            break;

        default:
            break;
    }
}

/**
 * Send a request and wait for its reply, pumping the link meanwhile.
 *
 * @param force: send even if the main unit was silent last time.
 * @return the reply status, or -1 on no reply.
 */
static int request(uint8_t type, const uint8_t *body, size_t blen,
                   uint8_t replyType, uint8_t kind, uint16_t index,
                   uint8_t *dst, size_t cap, size_t *got, unsigned timeout,
                   bool force)
{
    int ret = -1;

    pthread_mutex_lock(&reqMutex);
    rtxProxy_linkStart();

    rtxProxy_lock();
    bool skip = silent && (force == false);
    want.active = true;
    want.done = false;
    want.type = replyType;
    want.kind = kind;
    want.index = index;
    want.dst = dst;
    want.cap = cap;
    want.len = 0;
    rtxProxy_unlock();

    if (skip == false) {
        rtxProxy_send(type, body, blen);

        long long end = getTick() + timeout;
        for (;;) {
            rtxProxy_poll();

            rtxProxy_lock();
            bool done = want.done;
            if (done) {
                ret = want.status;
                if (got != NULL)
                    *got = want.len;
            }
            rtxProxy_unlock();

            if (done || (getTick() >= end))
                break;

            sleepFor(0u, 2u);
        }
    }

    rtxProxy_lock();
    want.active = false;
    if ((ret < 0) && (skip == false))
        silent = true;
    rtxProxy_unlock();

    pthread_mutex_unlock(&reqMutex);
    return ret;
}

uint8_t id5100Store_state()
{
    return storeState;
}

/* ---- NVM area (nvmem.h) ---- */

/** Fetch the NVM area once, waiting for the main unit to boot. */
static void loadNvm()
{
    /* Static: the caller may be on a small stack */
    static uint8_t buf[LINK_NVM_SIZE];

    if (loadTried)
        return;

    memset(mirror, 0xFF, sizeof(mirror));

    uint8_t req[LINK_NVM_REQ_LEN];
    link_pack_nvm_req(0, LINK_NVM_SIZE, req);

    long long end = getTick() + BOOT_MS;
    do {
        size_t n = 0;
        int st = request(LINK_NVM_READ, req, sizeof(req), LINK_NVM_DATA, 0, 0,
                         buf, sizeof(buf), &n, REPLY_MS, true);
        if (st < 0)
            continue;

        rtxProxy_lock();
        if (((st == LINK_ST_OK) || (st == LINK_ST_NOT_FOUND))
            && (n == LINK_NVM_SIZE)) {
            memcpy(mirror, buf, LINK_NVM_SIZE);
            loaded = true;
            canWrite = true;
        }
        rtxProxy_unlock();
        break;
    } while (getTick() < end);

    loadTried = true;
}

/** Dirty-block mask of a byte range. */
static uint32_t blocks(uint32_t offset, size_t len)
{
    uint32_t first = offset / NVM_BLOCK;
    uint32_t last = (offset + len - 1) / NVM_BLOCK;
    uint32_t m = (last >= 31u) ? 0xFFFFFFFFu : ((1u << (last + 1u)) - 1u);
    return m & ~((1u << first) - 1u);
}

static int linkNvmRead(const struct nvmDevice *dev, uint32_t offset, void *data,
                       size_t len)
{
    (void)dev;

    if ((offset + len) > LINK_NVM_SIZE)
        return -EINVAL;

    loadNvm();

    rtxProxy_lock();
    bool ok = loaded;
    if (ok)
        memcpy(data, &mirror[offset], len);
    rtxProxy_unlock();

    return ok ? 0 : -EIO;
}

static int linkNvmWrite(const struct nvmDevice *dev, uint32_t offset,
                        const void *data, size_t len)
{
    (void)dev;

    if ((offset + len) > LINK_NVM_SIZE)
        return -EINVAL;
    if (len == 0)
        return 0;

    rtxProxy_lock();
    if (memcmp(&mirror[offset], data, len) != 0) {
        memcpy(&mirror[offset], data, len);
        dirty |= blocks(offset, len);
    }
    rtxProxy_unlock();

    return 0;
}

/**
 * Send the changed part of the NVM area, one write at a time; rx lock held.
 *
 * @return true while something is left to write.
 */
static bool writeBack(long long now)
{
    if (inFlight != 0) {
        if ((now - putAt) < PUT_RETRY_MS)
            return true;
        dirty |= inFlight; /* no result: send again */
        inFlight = 0;
    }

    if ((dirty == 0) || (canWrite == false) || !rtxProxy_linkUp())
        return dirty != 0;

    /* The span from the first to the last changed block */
    unsigned first = 0, last = 31;
    while ((dirty & (1u << first)) == 0)
        first++;
    while ((dirty & (1u << last)) == 0)
        last--;

    /* Static: the rtx thread has a small stack */
    static uint8_t body[LINK_NVM_REQ_LEN + LINK_NVM_SIZE];
    uint16_t off = (uint16_t)(first * NVM_BLOCK);
    uint16_t len = (uint16_t)((last - first + 1) * NVM_BLOCK);
    link_pack_nvm_req(off, len, body);
    memcpy(&body[LINK_NVM_REQ_LEN], &mirror[off], len);

    inFlight = blocks(off, len);
    dirty &= ~inFlight;
    putOffset = off;
    putAt = now;
    rtxProxy_send(LINK_NVM_WRITE, body, LINK_NVM_REQ_LEN + len);
    return true;
}

void id5100Store_task(long long now)
{
    if (loadTried == false)
        return;

    /* Booted without the main unit: ask again once it is there */
    if ((loaded == false) && (lateDone == false)) {
        if (rtxProxy_linkUp()
            && (!getInFlight || (now - getAt) > LATE_GET_MS)) {
            uint8_t req[LINK_NVM_REQ_LEN];
            link_pack_nvm_req(0, 1, req);
            rtxProxy_send(LINK_NVM_READ, req, sizeof(req));
            getInFlight = true;
            getAt = now;
        }
        return;
    }

    if ((now - checkAt) < CHECK_MS)
        return;

    checkAt = now;
    writeBack(now);
}

bool id5100Store_flush(unsigned timeout)
{
    long long end = getTick() + timeout;
    bool left;

    for (;;) {
        rtxProxy_poll();

        rtxProxy_lock();
        left = writeBack(getTick());
        bool waiting = (inFlight != 0);
        rtxProxy_unlock();

        if ((left == false) || (getTick() >= end))
            break;
        if ((waiting == false) && (canWrite == false || !rtxProxy_linkUp()))
            break;

        sleepFor(0u, 2u);
    }

    return left == false;
}

void nvm_init()
{
    /*
     * Settings: device 0, partitions 2 and 3
     * VFO: device 0, partition 1
     */
    settings_init(0, 2, 0, 3);
    vfo_init(0, 1);
}

void nvm_terminate()
{
}

void nvm_readCalibData(void *buf)
{
    (void)buf;
}

void nvm_readHwInfo(hwInfo_t *info)
{
    (void)info;
}

/* Nothing to migrate from: the head never had the legacy layout */
int nvm_readVfoChannelData(channel_t *channel)
{
    (void)channel;
    return -1;
}

int nvm_readSettings(settings_t *settings)
{
    (void)settings;
    return -1;
}

/* ---- Codeplug (cps_io.h) ---- */

static bool cacheGet(uint8_t kind, uint16_t index, uint8_t *rec, size_t n)
{
    bool hit = false;

    rtxProxy_lock();
    for (unsigned i = 0; (i < CACHE_SIZE) && !hit; i++) {
        struct entry *e = &cache[i];
        if (e->valid && (e->kind == kind) && (e->index == index)) {
            memcpy(rec, e->rec, n);
            hit = true;
        }
    }
    rtxProxy_unlock();

    return hit;
}

static void cachePut(uint8_t kind, uint16_t index, const uint8_t *rec, size_t n)
{
    rtxProxy_lock();
    struct entry *e = NULL;
    for (unsigned i = 0; (i < CACHE_SIZE) && (e == NULL); i++) {
        if (cache[i].valid && (cache[i].kind == kind)
            && (cache[i].index == index))
            e = &cache[i];
    }

    if (e == NULL) {
        e = &cache[victim];
        victim = (victim + 1) % CACHE_SIZE;
    }

    e->valid = true;
    e->kind = kind;
    e->index = index;
    memcpy(e->rec, rec, n);
    rtxProxy_unlock();
}

/** Read one record of a fixed length, through the cache. */
static int readRecord(uint8_t kind, uint16_t index, uint8_t *rec, size_t len)
{
    if (cacheGet(kind, index, rec, len))
        return 0;

    uint8_t req[LINK_CPS_REQ_LEN];
    size_t n = 0;
    link_pack_cps_req(kind, index, req);
    int st = request(LINK_CPS_READ, req, sizeof(req), LINK_CPS_RECORD, kind,
                     index, rec, len, &n, REPLY_MS, false);
    if ((st != LINK_ST_OK) || (n != len))
        return -1;

    cachePut(kind, index, rec, len);
    return 0;
}

/** Write one record, waiting for the result. */
static int writeRecord(uint8_t kind, uint16_t index, const uint8_t *rec,
                       size_t len)
{
    static uint8_t body[LINK_CPS_REQ_LEN + LINK_CPS_BANK_MAX_LEN];

    link_pack_cps_req(kind, index, body);
    memcpy(&body[LINK_CPS_REQ_LEN], rec, len);
    int st = request(LINK_CPS_WRITE, body, LINK_CPS_REQ_LEN + len,
                     LINK_STORE_RESULT, kind, index, NULL, 0, NULL, REPLY_MS,
                     false);
    return (st == LINK_ST_OK) ? 0 : -1;
}

/** Make bank.rec hold bank pos; cpsMutex held. */
static int loadBank(uint16_t pos)
{
    rtxProxy_lock();
    bool hit = bank.valid && (bank.index == pos);
    bank.valid = hit;
    rtxProxy_unlock();
    if (hit)
        return 0;

    uint8_t req[LINK_CPS_REQ_LEN];
    size_t n = 0;
    link_pack_cps_req(LINK_CPS_BANK, pos, req);
    int st = request(LINK_CPS_READ, req, sizeof(req), LINK_CPS_RECORD,
                     LINK_CPS_BANK, pos, bank.rec, sizeof(bank.rec), &n,
                     REPLY_MS, false);
    if ((st != LINK_ST_OK)
        || (n != link_cps_record_len(LINK_CPS_BANK, bank.rec, n)))
        return -1;

    rtxProxy_lock();
    bank.valid = true;
    bank.index = pos;
    rtxProxy_unlock();
    return 0;
}

static uint16_t bankCount()
{
    return link_get16(&bank.rec[LINK_CPS_BANK_HDR_LEN - 2]);
}

int cps_open(char *cps_name)
{
    (void)cps_name;

    /* Records are read on demand; the main unit may still be booting */
    rtxProxy_linkStart();
    return 0;
}

void cps_close()
{
}

int cps_create(char *cps_name)
{
    (void)cps_name;
    return 0;
}

/* Record buffers of the cps_* functions, under cpsMutex: off the UI stack */
static uint8_t recBuf[REC_CHANNEL_LEN];

int cps_readContact(contact_t *contact, uint16_t pos)
{
    pthread_mutex_lock(&cpsMutex);
    int ret = readRecord(LINK_CPS_CONTACT, pos, recBuf, REC_CONTACT_LEN);
    if (ret == 0)
        rec_unpackContact(recBuf, contact);
    pthread_mutex_unlock(&cpsMutex);

    return ret;
}

int cps_readChannel(channel_t *channel, uint16_t pos)
{
    pthread_mutex_lock(&cpsMutex);
    int ret = readRecord(LINK_CPS_CHANNEL, pos, recBuf, REC_CHANNEL_LEN);
    if (ret == 0)
        rec_unpackChannel(recBuf, channel);
    pthread_mutex_unlock(&cpsMutex);

    return ret;
}

int cps_readBankHeader(bankHdr_t *b_header, uint16_t pos)
{
    pthread_mutex_lock(&cpsMutex);
    int ret = loadBank(pos);
    if (ret == 0) {
        memcpy(b_header->name, bank.rec, CPS_STR_SIZE);
        b_header->ch_count = bankCount();
    }
    pthread_mutex_unlock(&cpsMutex);

    return ret;
}

int cps_readBankData(uint16_t bank_pos, uint16_t pos)
{
    pthread_mutex_lock(&cpsMutex);
    int ret = loadBank(bank_pos);
    if ((ret == 0) && (pos < bankCount()))
        ret = link_get16(&bank.rec[LINK_CPS_BANK_HDR_LEN + 2u * pos]);
    else
        ret = -1;
    pthread_mutex_unlock(&cpsMutex);

    return ret;
}

int cps_writeContact(contact_t contact, uint16_t pos)
{
    pthread_mutex_lock(&cpsMutex);
    rec_packContact(&contact, recBuf);
    int ret = writeRecord(LINK_CPS_CONTACT, pos, recBuf, REC_CONTACT_LEN);
    if (ret == 0)
        cachePut(LINK_CPS_CONTACT, pos, recBuf, REC_CONTACT_LEN);
    pthread_mutex_unlock(&cpsMutex);

    return ret;
}

int cps_writeChannel(channel_t channel, uint16_t pos)
{
    pthread_mutex_lock(&cpsMutex);
    rec_packChannel(&channel, recBuf);
    int ret = writeRecord(LINK_CPS_CHANNEL, pos, recBuf, REC_CHANNEL_LEN);
    if (ret == 0)
        cachePut(LINK_CPS_CHANNEL, pos, recBuf, REC_CHANNEL_LEN);
    pthread_mutex_unlock(&cpsMutex);

    return ret;
}

/** Write bank.rec as bank pos; cpsMutex held. */
static int writeBank(uint16_t pos)
{
    size_t len = LINK_CPS_BANK_HDR_LEN + 2u * bankCount();
    int ret = writeRecord(LINK_CPS_BANK, pos, bank.rec, len);

    rtxProxy_lock();
    bank.valid = (ret == 0);
    bank.index = pos;
    rtxProxy_unlock();
    return ret;
}

int cps_writeBankHeader(bankHdr_t b_header, uint16_t pos)
{
    if (b_header.ch_count > LINK_CPS_BANK_MAX_CH)
        return -1;

    pthread_mutex_lock(&cpsMutex);

    /* A new bank has no channels yet; an existing one keeps its own */
    uint16_t old = 0;
    if (loadBank(pos) == 0)
        old = bankCount();

    for (uint16_t i = old; i < b_header.ch_count; i++)
        link_put16(&bank.rec[LINK_CPS_BANK_HDR_LEN + 2u * i], 0);

    memcpy(bank.rec, b_header.name, CPS_STR_SIZE);
    link_put16(&bank.rec[LINK_CPS_BANK_HDR_LEN - 2], b_header.ch_count);
    int ret = writeBank(pos);

    pthread_mutex_unlock(&cpsMutex);
    return ret;
}

int cps_writeBankData(uint32_t ch, uint16_t bank_pos, uint16_t pos)
{
    pthread_mutex_lock(&cpsMutex);

    int ret = loadBank(bank_pos);
    uint16_t count = (ret == 0) ? bankCount() : 0;
    if ((ret == 0) && (pos <= count) && (pos < LINK_CPS_BANK_MAX_CH)
        && (ch <= 0xFFFF)) {
        if (pos == count)
            link_put16(&bank.rec[LINK_CPS_BANK_HDR_LEN - 2], count + 1);
        link_put16(&bank.rec[LINK_CPS_BANK_HDR_LEN + 2u * pos], (uint16_t)ch);
        ret = writeBank(bank_pos);
    } else {
        ret = -1;
    }

    pthread_mutex_unlock(&cpsMutex);
    return ret;
}

/* Records are replaced or appended in place; no insertion or removal */

int cps_insertContact(contact_t contact, uint16_t pos)
{
    (void)contact;
    (void)pos;
    return -1;
}

int cps_insertChannel(channel_t channel, uint16_t pos)
{
    (void)channel;
    (void)pos;
    return -1;
}

int cps_insertBankHeader(bankHdr_t b_header, uint16_t pos)
{
    (void)b_header;
    (void)pos;
    return -1;
}

int cps_insertBankData(uint32_t ch, uint16_t bank_pos, uint16_t pos)
{
    (void)ch;
    (void)bank_pos;
    (void)pos;
    return -1;
}

int cps_deleteContact(uint16_t pos)
{
    (void)pos;
    return -1;
}

int cps_deleteChannel(channel_t channel, uint16_t pos)
{
    (void)channel;
    (void)pos;
    return -1;
}

int cps_deleteBankHeader(uint16_t pos)
{
    (void)pos;
    return -1;
}

int cps_deleteBankData(uint16_t bank_pos, uint16_t pos)
{
    (void)bank_pos;
    (void)pos;
    return -1;
}

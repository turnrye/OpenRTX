/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "peer_storage.h"
#include "cps_records.h"
#include "core/peer.h"
#include "core/settings.h"
#include "core/utils.h"
#include "core/vfo.h"
#include "interfaces/cps_io.h"
#include "interfaces/delays.h"
#include "interfaces/nvmem.h"
#include <errno.h>
#include <pthread.h>
#include <string.h>

enum {
    REPLY_MS = 400,      ///< The area, the longest answer, takes ~150 ms
    BOOT_MS = 2000,      ///< The radio boots alongside the UI
    LATE_READ_MS = 2000, ///< Retry of the late read, after a boot alone
    CHECK_MS = 500,      ///< Write-back period
    AREA_SIZE = PEER_STORE_DATA_MAX,
    AREA_BLOCK = 16,     ///< Write-back unit
    CACHE_SIZE = 12,     ///< A list screen of channel names, and some
};

_Static_assert(AREA_SIZE / AREA_BLOCK == 32, "one dirty bit a block");

static int areaRead(const struct nvmDevice *dev, uint32_t offset, void *data,
                    size_t len);
static int areaWrite(const struct nvmDevice *dev, uint32_t offset,
                     const void *data, size_t len);

static const struct nvmOps areaOps = {
    .read = areaRead,
    .write = areaWrite,
    .erase = NULL,
    .sync = NULL,
};

static const struct nvmInfo areaInfo = {
    .write_size = 1,
    .erase_size = 1,
    .erase_cycles = 0xFFFFFFFF,
    .device_info = NVM_EEPROM | NVM_WRITE,
};

static const struct nvmDevice areaDev = {
    .priv = NULL,
    .ops = &areaOps,
    .info = &areaInfo,
};

// A copy of the settings must fit its 128-byte partition
_Static_assert(SETTINGS_STORE_SIZE <= 128, "settings outgrew the UI area");

static const struct nvmPartition areaParts[] = {
    NVM_PART_DEFINE(0x000, 256), // VFO, in slices
    NVM_PART_DEFINE(0x100, 128), // Settings, copy A
    NVM_PART_DEFINE(0x180, 128), // Settings, copy B
};

static const struct nvmDescriptor areaDesc = {
    .name = "Radio storage",
    .dev = &areaDev,
    .baseAddr = 0,
    .size = AREA_SIZE,
    .nbPart = ARRAY_SIZE(areaParts),
    .partitions = areaParts,
};

const struct nvmTable nvmTab = {
    .areas = &areaDesc,
    .nbAreas = 1,
};

/// Guards the area's copy and its write-back
static pthread_mutex_t areaMutex = PTHREAD_MUTEX_INITIALIZER;
/// Guards the codeplug functions and their buffers
static pthread_mutex_t cpsMutex = PTHREAD_MUTEX_INITIALIZER;

static uint8_t area[AREA_SIZE]; ///< Copy of the area
static uint32_t dirty;          ///< Blocks changed, not written back
static long long checkAt;       ///< Last write-back
static long long lateAt;        ///< Last late read
static bool loadTried;          ///< The first read ran
static bool loaded;             ///< The copy holds the radio's area
static bool canWrite;           ///< Writing back is allowed

/**
 * A cached codeplug record.
 */
struct entry {
    uint8_t rec[CPS_RECORD_CHANNEL_LEN];
    uint16_t index;
    uint8_t kind;
    bool valid;
};

static struct entry cache[CACHE_SIZE];
static unsigned victim;
static uint16_t generation;
static bool generationValid;

/// The last bank read, whole
static struct {
    uint8_t rec[PEER_STORE_DATA_MAX];
    uint16_t index;
    bool valid;
} bank;

/// Record buffer of the codeplug functions: off the UI's stack
static uint8_t recBuf[CPS_RECORD_CHANNEL_LEN];

/**
 * Read the area once, waiting for the radio to boot.
 */
static void loadArea()
{
    // Static: the caller may be on a small stack
    static uint8_t buf[AREA_SIZE];

    pthread_mutex_lock(&areaMutex);
    if (loadTried) {
        pthread_mutex_unlock(&areaMutex);
        return;
    }

    memset(area, 0xFF, sizeof(area));
    pthread_mutex_unlock(&areaMutex);

    long long end = getTick() + BOOT_MS;
    int ret;
    size_t n;
    do {
        n = sizeof(buf);
        ret = peer_store(false, PEER_KIND_NVM, 0, buf, &n, REPLY_MS);
    } while ((ret == -ETIMEDOUT) && (getTick() < end));

    pthread_mutex_lock(&areaMutex);
    // An area never written reads as not found: it is ours to fill
    if (((ret == 0) && (n == AREA_SIZE)) || (ret == -ENOENT)) {
        if (ret == 0)
            memcpy(area, buf, AREA_SIZE);
        loaded = true;
        canWrite = true;
    }

    loadTried = true;
    pthread_mutex_unlock(&areaMutex);
}

/**
 * Get the mask of the blocks a range of the area covers.
 *
 * @param offset: start of the range.
 * @param len: its length, at least one byte.
 * @return a bit per block.
 */
static uint32_t blocks(uint32_t offset, size_t len)
{
    uint32_t first = offset / AREA_BLOCK;
    uint32_t last = (offset + len - 1) / AREA_BLOCK;
    uint32_t m = (last >= 31u) ? 0xFFFFFFFFu : ((1u << (last + 1u)) - 1u);

    return m & ~((1u << first) - 1u);
}

static int areaRead(const struct nvmDevice *dev, uint32_t offset, void *data,
                    size_t len)
{
    (void)dev;

    if ((offset + len) > AREA_SIZE)
        return -EINVAL;

    loadArea();

    pthread_mutex_lock(&areaMutex);
    bool ok = loaded;
    if (ok)
        memcpy(data, &area[offset], len);
    pthread_mutex_unlock(&areaMutex);

    return ok ? 0 : -EIO;
}

static int areaWrite(const struct nvmDevice *dev, uint32_t offset,
                     const void *data, size_t len)
{
    (void)dev;

    if ((offset + len) > AREA_SIZE)
        return -EINVAL;

    if (len == 0)
        return 0;

    pthread_mutex_lock(&areaMutex);
    if (memcmp(&area[offset], data, len) != 0) {
        memcpy(&area[offset], data, len);
        dirty |= blocks(offset, len);
    }
    pthread_mutex_unlock(&areaMutex);

    return 0;
}

/**
 * Write the span of changed blocks back, waiting for the result.
 *
 * @return true while something is left to write.
 */
static bool writeBack()
{
    // Static: the peer thread has a small stack
    static uint8_t buf[AREA_SIZE];

    pthread_mutex_lock(&areaMutex);
    if ((dirty == 0) || !canWrite) {
        bool left = (dirty != 0);
        pthread_mutex_unlock(&areaMutex);
        return left;
    }

    unsigned first = 0, last = 31;
    while ((dirty & (1u << first)) == 0)
        first++;
    while ((dirty & (1u << last)) == 0)
        last--;

    uint32_t off = first * AREA_BLOCK;
    size_t len = (last - first + 1) * AREA_BLOCK;
    uint32_t sent = blocks(off, len);
    memcpy(buf, &area[off], len);
    dirty &= ~sent;
    pthread_mutex_unlock(&areaMutex);

    int ret = peer_store(true, PEER_KIND_NVM, off, buf, &len, REPLY_MS);

    // Held in RAM by a radio without storage yet counts as written
    if ((ret != 0) && (ret != -ENODEV)) {
        pthread_mutex_lock(&areaMutex);
        dirty |= sent;
        pthread_mutex_unlock(&areaMutex);
    }

    pthread_mutex_lock(&areaMutex);
    bool left = (dirty != 0);
    pthread_mutex_unlock(&areaMutex);

    return left;
}

/**
 * After a boot without the radio: once it is there, find out whether it
 * holds an area of its own. Ours is written back only if it does not.
 *
 * @param now: current time, in milliseconds.
 */
static void lateRead(long long now)
{
    uint8_t probe;
    size_t n = 1;

    if (!peer_linkUp() || ((now - lateAt) < LATE_READ_MS))
        return;

    lateAt = now;
    int ret = peer_store(false, PEER_KIND_NVM, 0, &probe, &n, REPLY_MS);
    if ((ret != 0) && (ret != -ENOENT))
        return;

    pthread_mutex_lock(&areaMutex);
    loaded = true;
    canWrite = (ret == -ENOENT);
    if (!canWrite)
        dirty = 0;
    pthread_mutex_unlock(&areaMutex);
}

static void flushCache()
{
    for (unsigned i = 0; i < CACHE_SIZE; i++)
        cache[i].valid = false;

    bank.valid = false;
}

void peerStorage_task(long long now)
{
    uint16_t gen;

    // A new codeplug on the radio: what is cached is stale
    if (peer_storeState(&gen) != 0xFF) {
        pthread_mutex_lock(&cpsMutex);
        if (!generationValid || (gen != generation))
            flushCache();
        generation = gen;
        generationValid = true;
        pthread_mutex_unlock(&cpsMutex);
    }

    pthread_mutex_lock(&areaMutex);
    bool tried = loadTried;
    bool have = loaded;
    pthread_mutex_unlock(&areaMutex);

    if (!tried)
        return;

    if (!have) {
        lateRead(now);
        return;
    }

    if ((now - checkAt) < CHECK_MS)
        return;

    checkAt = now;
    if (peer_linkUp())
        writeBack();
}

bool peerStorage_flush(unsigned timeout)
{
    long long end = getTick() + timeout;
    bool left;

    do {
        if (!peer_linkUp())
            break;

        left = writeBack();
        if (!left)
            return true;
    } while (getTick() < end);

    pthread_mutex_lock(&areaMutex);
    left = (dirty != 0);
    pthread_mutex_unlock(&areaMutex);

    return !left;
}

void nvm_init()
{
    // Partitions count from 1: the VFO is the first, the settings follow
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

/* Nothing to migrate from: a UI on the radio's storage had no old layout */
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

int nvm_writeSettings(const settings_t *settings)
{
    (void)settings;
    return -1;
}

int nvm_writeSettingsAndVfo(const settings_t *settings, const channel_t *vfo)
{
    (void)settings;
    (void)vfo;
    return -1;
}

/* ---- Codeplug ---- */

static bool cacheGet(uint8_t kind, uint16_t index, uint8_t *rec, size_t n)
{
    for (unsigned i = 0; i < CACHE_SIZE; i++) {
        struct entry *e = &cache[i];
        if (e->valid && (e->kind == kind) && (e->index == index)) {
            memcpy(rec, e->rec, n);
            return true;
        }
    }

    return false;
}

static void cachePut(uint8_t kind, uint16_t index, const uint8_t *rec, size_t n)
{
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
}

/** Read a record of a fixed length, through the cache; cpsMutex held. */
static int readRecord(uint8_t kind, uint16_t index, uint8_t *rec, size_t len)
{
    if (cacheGet(kind, index, rec, len))
        return 0;

    size_t n = len;
    int ret = peer_store(false, kind, index, rec, &n, REPLY_MS);
    if ((ret != 0) || (n != len))
        return -1;

    cachePut(kind, index, rec, len);
    return 0;
}

/** Write a record, waiting for the result; cpsMutex held. */
static int writeRecord(uint8_t kind, uint16_t index, uint8_t *rec, size_t len)
{
    int ret = peer_store(true, kind, index, rec, &len, REPLY_MS);
    return (ret == 0) ? 0 : -1;
}

static uint16_t bankCount()
{
    return cpsRecord_get16(&bank.rec[CPS_RECORD_BANK_HDR_LEN - 2]);
}

/** Make bank.rec hold a bank; cpsMutex held. */
static int loadBank(uint16_t pos)
{
    if (bank.valid && (bank.index == pos))
        return 0;

    bank.valid = false;
    size_t n = sizeof(bank.rec);
    int ret = peer_store(false, PEER_KIND_BANK, pos, bank.rec, &n, REPLY_MS);
    if ((ret != 0) || (n < CPS_RECORD_BANK_HDR_LEN)
        || (n != CPS_RECORD_BANK_HDR_LEN + 2u * bankCount()))
        return -1;

    bank.valid = true;
    bank.index = pos;
    return 0;
}

/** Write bank.rec as a bank; cpsMutex held. */
static int writeBank(uint16_t pos)
{
    size_t len = CPS_RECORD_BANK_HDR_LEN + 2u * bankCount();
    int ret = writeRecord(PEER_KIND_BANK, pos, bank.rec, len);

    bank.valid = (ret == 0);
    bank.index = pos;
    return ret;
}

int cps_open(char *cps_name)
{
    (void)cps_name;

    // Records are read on demand; the radio may still be booting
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

int cps_readContact(contact_t *contact, uint16_t pos)
{
    pthread_mutex_lock(&cpsMutex);
    int ret = readRecord(PEER_KIND_CONTACT, pos, recBuf,
                         CPS_RECORD_CONTACT_LEN);
    if (ret == 0)
        cpsRecord_unpackContact(recBuf, contact);
    pthread_mutex_unlock(&cpsMutex);

    return ret;
}

int cps_readChannel(channel_t *channel, uint16_t pos)
{
    pthread_mutex_lock(&cpsMutex);
    int ret = readRecord(PEER_KIND_CHANNEL, pos, recBuf,
                         CPS_RECORD_CHANNEL_LEN);
    if (ret == 0)
        cpsRecord_unpackChannel(recBuf, channel);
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
        ret = cpsRecord_get16(&bank.rec[CPS_RECORD_BANK_HDR_LEN + 2u * pos]);
    else
        ret = -1;
    pthread_mutex_unlock(&cpsMutex);

    return ret;
}

int cps_writeContact(contact_t contact, uint16_t pos)
{
    pthread_mutex_lock(&cpsMutex);
    cpsRecord_packContact(&contact, recBuf);
    int ret = writeRecord(PEER_KIND_CONTACT, pos, recBuf,
                          CPS_RECORD_CONTACT_LEN);
    if (ret == 0)
        cachePut(PEER_KIND_CONTACT, pos, recBuf, CPS_RECORD_CONTACT_LEN);
    pthread_mutex_unlock(&cpsMutex);

    return ret;
}

int cps_writeChannel(channel_t channel, uint16_t pos)
{
    pthread_mutex_lock(&cpsMutex);
    cpsRecord_packChannel(&channel, recBuf);
    int ret = writeRecord(PEER_KIND_CHANNEL, pos, recBuf,
                          CPS_RECORD_CHANNEL_LEN);
    if (ret == 0)
        cachePut(PEER_KIND_CHANNEL, pos, recBuf, CPS_RECORD_CHANNEL_LEN);
    pthread_mutex_unlock(&cpsMutex);

    return ret;
}

int cps_writeBankHeader(bankHdr_t b_header, uint16_t pos)
{
    if (b_header.ch_count > CPS_RECORD_BANK_MAX_CH)
        return -1;

    pthread_mutex_lock(&cpsMutex);

    // A new bank has no channels yet; an existing one keeps its own
    uint16_t old = 0;
    if (loadBank(pos) == 0)
        old = bankCount();

    for (uint16_t i = old; i < b_header.ch_count; i++)
        cpsRecord_put16(&bank.rec[CPS_RECORD_BANK_HDR_LEN + 2u * i], 0);

    memcpy(bank.rec, b_header.name, CPS_STR_SIZE);
    cpsRecord_put16(&bank.rec[CPS_RECORD_BANK_HDR_LEN - 2], b_header.ch_count);
    int ret = writeBank(pos);

    pthread_mutex_unlock(&cpsMutex);
    return ret;
}

int cps_writeBankData(uint32_t ch, uint16_t bank_pos, uint16_t pos)
{
    pthread_mutex_lock(&cpsMutex);

    int ret = loadBank(bank_pos);
    uint16_t count = (ret == 0) ? bankCount() : 0;
    if ((ret == 0) && (pos <= count) && (pos < CPS_RECORD_BANK_MAX_CH)
        && (ch <= 0xFFFF)) {
        if (pos == count)
            cpsRecord_put16(&bank.rec[CPS_RECORD_BANK_HDR_LEN - 2], count + 1);
        cpsRecord_put16(&bank.rec[CPS_RECORD_BANK_HDR_LEN + 2u * pos],
                        (uint16_t)ch);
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

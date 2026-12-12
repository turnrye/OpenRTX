/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Settings and codeplug of the ID-5100 head, kept by the main unit: see
 * store_ID5100_head.h and LINK_PROTOCOL.md.
 */

#include <pthread.h>
#include <string.h>
#include "interfaces/cps_io.h"
#include "interfaces/delays.h"
#include "interfaces/nvmem.h"
#include "core/state.h"
#include "id5100_link.h"
#include "records_ID5100.h"
#include "rtx_ID5100_proxy.h"
#include "store_ID5100_head.h"

enum {
    REPLY_MS = 400, // a bank, the longest reply, is ~140 ms at 38400
    BOOT_MS = 2000, // the main unit boots alongside the head
    GET_RETRY_MS = 250,
    LATE_GET_MS = 2000,
    CHECK_MS = 500,
    SETTLE_MS = 2000, // settings unchanged this long are written
    PUT_RETRY_MS = 1000,
    CACHE_SIZE = 12,  // a list screen of channel names, and some
};

const struct nvmTable nvmTab = {
    .areas = NULL,
    .nbAreas = 0,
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

/* Settings: blob is what the main unit holds */
static bool loaded;
static bool haveBlob;
static bool canWrite;
static uint8_t blob[REC_BLOB_LEN];
static uint8_t pending[REC_BLOB_LEN];
static uint8_t sent[REC_BLOB_LEN];
static bool pendingValid;
static bool putInFlight;
static bool getInFlight;
static long long changedAt;
static long long checkAt;
static long long putAt;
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

        case LINK_SETTINGS:
            if (len < 2)
                break;
            storeState = body[1];
            if (wanted(type, 0, 0)) {
                complete(body[0], body + 2, len - 2);
            } else if (getInFlight) {
                /* Late answer, after a boot without the main unit: write
                 * only if it holds no settings, never over its own */
                getInFlight = false;
                canWrite = (body[0] == LINK_ST_NOT_FOUND);
            }
            break;

        case LINK_CPS_RECORD:
        case LINK_STORE_RESULT:
            n = link_unpack_store_result(body, len, &st, &kind, &index);
            if (n < 0)
                break;
            if ((type == LINK_STORE_RESULT) && (kind == LINK_CPS_SETTINGS)
                && putInFlight) {
                putInFlight = false;
                if ((st == LINK_ST_OK) || (st == LINK_ST_NOT_INIT)) {
                    memcpy(blob, sent, REC_BLOB_LEN);
                    haveBlob = true;
                }
            }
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

/* ---- Settings (nvmem.h) ---- */

/** Fetch the settings once, waiting for the main unit to boot. */
static void loadSettings()
{
    static uint8_t buf[LINK_SETTINGS_MAX];

    if (loaded)
        return;

    long long end = getTick() + BOOT_MS;
    do {
        size_t n = 0;
        int st = request(LINK_SETTINGS_GET, NULL, 0, LINK_SETTINGS, 0, 0, buf,
                         sizeof(buf), &n, GET_RETRY_MS, true);
        if (st < 0)
            continue;

        rtxProxy_lock();
        if ((st == LINK_ST_OK) && (n == REC_BLOB_LEN)
            && (buf[0] == REC_SETTINGS_VERSION)) {
            memcpy(blob, buf, REC_BLOB_LEN);
            haveBlob = true;
        }
        canWrite = true;
        rtxProxy_unlock();
        break;
    } while (getTick() < end);

    loaded = true;
}

/** The settings and VFO the main unit holds, if it holds any. */
static bool readBlob(struct settings *s, channel_t *vfo)
{
    loadSettings();

    rtxProxy_lock();
    bool ok = haveBlob && rec_unpackSettings(blob, REC_BLOB_LEN, s, vfo);
    rtxProxy_unlock();
    return ok;
}

void id5100Store_task(long long now)
{
    if ((loaded == false) || ((now - checkAt) < CHECK_MS))
        return;

    checkAt = now;

    if (canWrite == false) {
        /* Booted without the main unit: ask again once it is there */
        if (rtxProxy_linkUp()
            && (!getInFlight || (now - getAt) > LATE_GET_MS)) {
            rtxProxy_send(LINK_SETTINGS_GET, NULL, 0);
            getInFlight = true;
            getAt = now;
        }
        return;
    }

    /* Static: the rtx thread has a small stack */
    static struct settings s;
    static channel_t vfo;
    static uint8_t cur[REC_BLOB_LEN];

    if (pthread_mutex_trylock(&state_mutex) != 0)
        return;

    s = state.settings;
    vfo = state.channel;
    pthread_mutex_unlock(&state_mutex);

    /* As state_terminate(): never boot to a black screen */
    if (s.brightness == 0)
        s.brightness = 5;

    rec_packSettings(&s, &vfo, cur);

    if (haveBlob && (memcmp(cur, blob, REC_BLOB_LEN) == 0)) {
        pendingValid = false;
        return;
    }

    if (!pendingValid || (memcmp(cur, pending, REC_BLOB_LEN) != 0)) {
        memcpy(pending, cur, REC_BLOB_LEN);
        pendingValid = true;
        changedAt = now;
        return;
    }

    if (((now - changedAt) < SETTLE_MS)
        || (putInFlight && ((now - putAt) < PUT_RETRY_MS)))
        return;

    memcpy(sent, pending, REC_BLOB_LEN);
    putInFlight = true;
    putAt = now;
    rtxProxy_send(LINK_SETTINGS_PUT, sent, REC_BLOB_LEN);
}

void nvm_init()
{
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

/*
 * state_init() loads the settings and the VFO through the legacy calls below,
 * as it does to migrate them from an older version: the head keeps no
 * settings storage of its own, id5100Store_task() writes them back.
 */
int nvm_readVfoChannelData(channel_t *channel)
{
    struct settings s = default_settings;
    *channel = cps_getDefaultChannel();
    return readBlob(&s, channel) ? 0 : -1;
}

int nvm_readSettings(settings_t *settings)
{
    struct settings s = default_settings;
    channel_t vfo = cps_getDefaultChannel();
    if (readBlob(&s, &vfo) == false)
        return -1;

    /* The legacy layout, VFO fields included, as state_init() migrates it */
    memset(settings, 0, sizeof(*settings));
    settings->brightness = s.brightness;
    settings->contrast = s.contrast;
    settings->sqlLevel = vfo.sqlLevel;
    settings->voxLevel = s.voxLevel;
    settings->utc_timezone = s.utc_timezone;
    settings->gps_enabled = s.gps_enabled;
    strncpy(settings->callsign, s.callsign, sizeof(settings->callsign) - 1);
    settings->display_timer = s.display_timer;
    settings->m17_can = vfo.m17_can;
    settings->vpLevel = s.vpLevel;
    settings->vpPhoneticSpell = s.vpPhoneticSpell;
    settings->macroMenuLatch = s.macroMenuLatch;
    settings->m17_can_rx = s.m17_can_rx;
    memcpy(settings->m17_dest, vfo.m17_dest, sizeof(settings->m17_dest));
    settings->showBatteryIcon = s.showBatteryIcon;
    settings->gpsSetTime = s.gpsSetTime;
    memcpy(settings->M17_meta_text, vfo.M17_meta_text,
           sizeof(settings->M17_meta_text));
    return 0;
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

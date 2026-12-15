/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <errno.h>
#include <stddef.h>
#include <string.h>
#include <pthread.h>
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "rtx/rtx.h"
#include "drivers/USART3.h"
#include "id5100_link.h"
#include "rtx_ID5100_proxy.h"
#include "store_ID5100_head.h"
#include "icom_loader.h"
#ifdef CONFIG_ID5100_DEBUG
#include "ui_stats_ID5100.h"
#include "drivers/touch/touch_ID5100.h"
#endif

/*
 * rtx stage of the ID-5100 head: the radio runs on the main unit, this file
 * forwards the configuration over the head <-> main link (USART3) and answers
 * from the main unit's reports. See LINK_PROTOCOL.md.
 */

enum {
    HELLO_PERIOD_MS = 200,
    CFG_RESEND_MS = 500,
    VOLUME_PERIOD_MS = 100,
    LINK_TIMEOUT_MS = 2000,
    STATS_PERIOD_MS = 1000, ///< DEBUG_STATS period, debug heads
    POLL_MS = 5,
    FW_VERSION = 1,
};

static pthread_mutex_t *cfgMutex;
static const rtxStatus_t *newCnf;
static rtxStatus_t rtxStatus;

/*
 * rxMutex serialises everything that reads the link and the state it feeds:
 * the rtx task and, while they wait for a reply, storage requests.
 */
static struct link_rx linkRx;
static bool linkStarted;
static pthread_mutex_t rxMutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t txMutex = PTHREAD_MUTEX_INITIALIZER;
static uint8_t txBuf[LINK_MAX_ENCODED];
static uint8_t txSeq;

static bool linkUp;
static long long lastRx;
static long long helloAt;

static uint8_t cfgSeq;
static bool cfgPending;
static long long cfgSentAt;

static uint8_t volume[4] = { 0xFF, 0xFF, 0xFF, 0xFF };
static long long volumeAt;
#ifdef CONFIG_UI_STATS
static long long statsAt;
#endif

static bool sqlOpen;
static rssi_t rssi = -121;
static bool pttOn;
static uint16_t vbat;
static uint8_t micLevel;
static uint8_t micKeys;      ///< the status flags' MIC_UP/MIC_DOWN bits
static uint16_t micKeysFull; ///< the MIC_KEY frame's nine held-key bits

static datetime_t mainTime;
static bool timeValid;
static datetime_t newTime;
static bool timePending;
static bool powerOff;

static void sendFrame(const uint8_t type, const uint8_t *body, const size_t len)
{
    pthread_mutex_lock(&txMutex);

    size_t n = link_frame(type, txSeq++, body, len, txBuf);
    if (n > 0)
        usart3_writeBlock(txBuf, n, 0);

    pthread_mutex_unlock(&txMutex);
}

static void sendHello()
{
    uint8_t body[3] = { LINK_PROTO_VERSION, FW_VERSION & 0xFF,
                        FW_VERSION >> 8 };
    sendFrame(LINK_HELLO, body, sizeof(body));
}

static void sendConfig()
{
    /* Static: the rtx thread has a small stack */
    static struct link_rtx_config c;
    static uint8_t body[LINK_RTX_CONFIG_LEN];

    c.cfg_seq = cfgSeq;
    c.op_mode = rtxStatus.opMode;
    c.flags = (rtxStatus.bandwidth & LINK_CFG_BW_MASK)
            | (rtxStatus.txDisable ? LINK_CFG_TX_DISABLE : 0)
            | (rtxStatus.pttDisable ? LINK_CFG_PTT_DISABLE : 0)
            | (rtxStatus.scan ? LINK_CFG_SCAN : 0)
            | (rtxStatus.rxToneEn ? LINK_CFG_RX_TONE_EN : 0)
            | (rtxStatus.txToneEn ? LINK_CFG_TX_TONE_EN : 0)
            | (rtxStatus.toneEn ? LINK_CFG_TONE_EN : 0);
    c.rx_freq = rtxStatus.rxFrequency;
    c.tx_freq = rtxStatus.txFrequency;
    c.tx_power_mw = rtxStatus.txPower;
    c.sql_level = rtxStatus.sqlLevel;
    c.rx_tone = rtxStatus.rxTone;
    c.tx_tone = rtxStatus.txTone;
    c.m17_can = rtxStatus.m17_can;
    c.m17_flags = (rtxStatus.canRxEn ? LINK_M17_CAN_RX_EN : 0)
                | (rtxStatus.invertRxPhase ? LINK_M17_INVERT_RX : 0);
    memcpy(c.src_addr, rtxStatus.source_address, LINK_ADDR_LEN);
    memcpy(c.dst_addr, rtxStatus.destination_address, LINK_ADDR_LEN);

    size_t len = link_pack_rtx_config(&c, body);
    sendFrame(LINK_RTX_CONFIG, body, len);
}

static void sendTime(const datetime_t *t)
{
    struct link_datetime d = {
        .hour = t->hour,
        .minute = t->minute,
        .second = t->second,
        .day = t->day,
        .date = t->date,
        .month = t->month,
        .year = t->year,
    };

    uint8_t body[LINK_DATETIME_LEN];
    size_t len = link_pack_datetime(&d, body);
    sendFrame(LINK_SET_TIME, body, len);
}

static void copyString(char *dst, const uint8_t *src, const size_t size)
{
    memcpy(dst, src, size);
    dst[size - 1] = '\0';
}

static void onFrame(uint8_t type, uint8_t seq, const uint8_t *body, size_t len,
                    void *ctx)
{
    (void)seq;
    (void)ctx;

    lastRx = getTick();
    id5100Store_onFrame(type, body, len);

    switch (type) {
        case LINK_HELLO_ACK:
            linkUp = true;
            cfgPending = (cfgSeq != 0);
            cfgSentAt = lastRx - CFG_RESEND_MS;
            break;

        case LINK_RTX_STATUS: {
            struct link_rtx_status s;
            if (link_unpack_rtx_status(body, len, &s) == false)
                break;

            if (s.cfg_seq_applied == cfgSeq)
                cfgPending = false;

            rtxStatus.opStatus = s.op_status;
            rtxStatus.lsfOk = (s.flags & LINK_ST_LSF_OK) != 0;
            rssi = s.rssi;
            sqlOpen = (s.flags & LINK_ST_SQL_OPEN) != 0;
            pttOn = (s.flags & LINK_ST_PTT) != 0;
            vbat = s.vbat_mv;
            micLevel = s.mic_level;
            micKeys = s.flags & (LINK_ST_MIC_UP | LINK_ST_MIC_DOWN);
            break;
        }

        case LINK_MIC_KEY:
            if (len >= LINK_MIC_KEY_LEN)
                micKeysFull = (uint16_t)body[0] | ((uint16_t)body[1] << 8);
            break;

        case LINK_TIME: {
            struct link_datetime d;
            if (link_unpack_datetime(body, len, &d) == false)
                break;

            mainTime.hour = d.hour;
            mainTime.minute = d.minute;
            mainTime.second = d.second;
            mainTime.day = d.day;
            mainTime.date = d.date;
            mainTime.month = d.month;
            mainTime.year = d.year;
            timeValid = true;
            break;
        }

        case LINK_POWER_OFF:
            powerOff = true;
            break;

        case LINK_M17_INFO:
            if (len < 4 * LINK_ADDR_LEN + 53)
                break;

            copyString(rtxStatus.M17_dst, body, LINK_ADDR_LEN);
            copyString(rtxStatus.M17_src, body + 10, LINK_ADDR_LEN);
            copyString(rtxStatus.M17_link, body + 20, LINK_ADDR_LEN);
            copyString(rtxStatus.M17_refl, body + 30, LINK_ADDR_LEN);
            copyString(rtxStatus.M17_meta_text, body + 40, 53);
            break;

        case LINK_ENTER_LOADER:
            icomLoader_enter();
            break;

#ifdef CONFIG_ID5100_DEBUG
        case LINK_DEBUG_TAP:
            if (len < LINK_DEBUG_TAP_LEN)
                break;

            touch_inject(link_get16(body), link_get16(body + 2),
                         link_get16(body + 4));
            break;
#endif

        default:
            break;
    }
}

/**
 * Take a configuration posted by rtx_configure() and the pending time, if
 * any. The fields reported by the main unit are kept.
 */
static void takeUpdates(const long long now)
{
    if (pthread_mutex_trylock(cfgMutex) != 0)
        return;

    if (newCnf != NULL) {
        /*
         * The configuration is everything before lsfOk; the fields after it
         * and opStatus are reported by the main unit.
         */
        uint8_t opStatus = rtxStatus.opStatus;
        memcpy(&rtxStatus, newCnf, offsetof(rtxStatus_t, lsfOk));
        rtxStatus.opStatus = opStatus;

        newCnf = NULL;

        // Sequence 0 is what the main unit reports before any config
        cfgSeq++;
        if (cfgSeq == 0)
            cfgSeq = 1;

        cfgPending = true;
        cfgSentAt = now - CFG_RESEND_MS;
    }

    /* A time set while the link is down waits for the link */
    datetime_t t = newTime;
    bool sendT = timePending && linkUp;
    if (sendT)
        timePending = false;

    pthread_mutex_unlock(cfgMutex);

    if (sendT)
        sendTime(&t);
}

/** Feed every byte received so far to the link receiver; rxMutex held. */
static void drain()
{
    uint8_t buf[32];
    ssize_t n;

    while ((n = usart3_readNonBlocking(buf, sizeof(buf))) > 0) {
        for (ssize_t i = 0; i < n; i++)
            link_rx_byte(&linkRx, buf[i]);
    }
}

/** Start USART3 and the receiver, once; rxMutex held. */
static void linkStart()
{
    if (linkStarted == false) {
        link_rx_init(&linkRx, onFrame, NULL);
        usart3_init(LINK_BAUD);
        linkStarted = true;
    }
}

void rtxProxy_linkStart()
{
    pthread_mutex_lock(&rxMutex);
    linkStart();
    pthread_mutex_unlock(&rxMutex);
}

void rtxProxy_send(const uint8_t type, const uint8_t *body, const size_t len)
{
    sendFrame(type, body, len);
}

void rtxProxy_poll()
{
    pthread_mutex_lock(&rxMutex);
    drain();
    pthread_mutex_unlock(&rxMutex);
}

void rtxProxy_lock()
{
    pthread_mutex_lock(&rxMutex);
}

void rtxProxy_unlock()
{
    pthread_mutex_unlock(&rxMutex);
}

void rtx_init(pthread_mutex_t *m)
{
    pthread_mutex_lock(&rxMutex);

    cfgMutex = m;
    newCnf = NULL;

    memset(&rtxStatus, 0x00, sizeof(rtxStatus));
    rtxStatus.opMode = OPMODE_NONE;
    rtxStatus.bandwidth = BW_25;
    rtxStatus.opStatus = OFF;
    rtxStatus.rxFrequency = 430000000;
    rtxStatus.txFrequency = 430000000;
    rtxStatus.sqlLevel = 1;

    linkUp = false;
    cfgSeq = 0;
    cfgPending = false;
    helloAt = getTick() - HELLO_PERIOD_MS;

    linkStart();
    pthread_mutex_unlock(&rxMutex);
}

void rtx_terminate()
{
    rtxStatus.opStatus = OFF;
}

void rtx_configure(const rtxStatus_t *cfg)
{
    pthread_mutex_lock(cfgMutex);
    newCnf = cfg;
    pthread_mutex_unlock(cfgMutex);
}

const rtxStatus_t *rtx_getStatus()
{
    return &rtxStatus;
}

void rtx_task()
{
    pthread_mutex_lock(&rxMutex);

    long long now = getTick();

    takeUpdates(now);
    drain();

    now = getTick();

    if (linkUp && ((now - lastRx) > LINK_TIMEOUT_MS)) {
        linkUp = false;
        sqlOpen = false;
        pttOn = false;
        rtxStatus.opStatus = OFF;
    }

    if (linkUp == false) {
        if ((now - helloAt) >= HELLO_PERIOD_MS) {
            sendHello();
            helloAt = now;
        }
    } else {
        if (cfgPending && ((now - cfgSentAt) >= CFG_RESEND_MS)) {
            sendConfig();
            cfgSentAt = now;
        }

        if ((now - volumeAt) >= VOLUME_PERIOD_MS) {
            /* The head's four pots: per-band volume and squelch knob. A
             * 1-byte body (band A volume only) is the legacy form. */
            uint8_t pots[4] = { platform_getVolumeLevel(),
                                platform_getVolumeLevelB(),
                                platform_getSqlLevel(),
                                platform_getSqlLevelB() };
            if (memcmp(pots, volume, sizeof(pots)) != 0) {
                sendFrame(LINK_PLATFORM, pots, sizeof(pots));
                memcpy(volume, pots, sizeof(pots));
            }

            volumeAt = now;
        }

#ifdef CONFIG_UI_STATS
        if ((now - statsAt) >= STATS_PERIOD_MS) {
            /* Static: the rtx thread has a small stack */
            static uint8_t body[LINK_DEBUG_STATS_LEN];
            sendFrame(LINK_DEBUG_STATS, body, uiStats_report(body));
            statsAt = now;
        }
#endif
    }

    id5100Store_task(now);
    pthread_mutex_unlock(&rxMutex);

    sleepFor(0u, POLL_MS);
}

rssi_t rtx_getRssi()
{
    return linkUp ? rssi : -121;
}

bool rtx_rxSquelchOpen()
{
    return sqlOpen;
}

int rtx_addPacketRx(struct pktDesc *packet)
{
    (void)packet;
    return -ENOSYS;
}

int rtx_addPacketTx(struct pktDesc *packet)
{
    (void)packet;
    return -ENOSYS;
}

uint16_t rtxProxy_getVbat()
{
    return vbat;
}

uint8_t rtxProxy_getMicKeys()
{
    return micKeys;
}

uint16_t rtxProxy_getMicKeysFull()
{
    return micKeysFull;
}

uint8_t rtxProxy_getMicLevel()
{
    return micLevel;
}

bool rtxProxy_getPtt()
{
    return pttOn;
}

bool rtxProxy_getTime(datetime_t *time)
{
    if (timeValid == false)
        return false;

    *time = mainTime;
    return true;
}

void rtxProxy_setTime(const datetime_t time)
{
    if (cfgMutex == NULL)
        return;

    pthread_mutex_lock(cfgMutex);
    newTime = time;
    timePending = true;
    pthread_mutex_unlock(cfgMutex);
}

void rtxProxy_shutdown()
{
    sendFrame(LINK_SHUTDOWN, NULL, 0);
}

bool rtxProxy_powerOff()
{
    return powerOff;
}

bool rtxProxy_linkUp()
{
    return linkUp;
}

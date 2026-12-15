/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Main-unit end of the head link (platform/drivers/id5100_link). Fields are
 * packed by id5100_link, never memcpy'd: this CPU is big-endian.
 */
#include <cerrno>
#include <cstdio>
#include <cstring>
#include "link_main.h"
#include "console.h"
#include "mic_keys.h"
#include "hwconfig.h"
#include "rtx/rtx.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"
extern "C" {
#include "peripherals/rtc.h"
}
extern "C" {
#include "id5100_link.h"
}
#include "store.h"
#include "power.h"
#include "interfaces/arch_registers.h"
#include "sci_rx610.h"
#include "Id5100Sub.hpp"
#include "Id5100Radio.hpp"
#include "Id5100Bus.hpp"

namespace
{

constexpr int STATUS_MS = 100;
constexpr int TIME_MS = 1000;
constexpr int SHUTDOWN_MS = 2000; // the head's answer to POWER_OFF
constexpr uint16_t FW_VERSION = 1;

/** What the last head relay did, kept across its reset for the console. */
struct RelayStats {
    uint32_t magic;
    uint32_t toHead;       // bytes from [DATA] to the head
    uint32_t toPc;         // bytes from the head to [DATA]
    uint16_t errors[2][2]; // [DATA], head: overrun, framing
    uint32_t ms;           // how long it ran
    uint8_t why;           // 'E' end message, 'I' idle
    uint8_t lastToHead[16];
    uint8_t lastToPc[16];
};

constexpr uint32_t RELAY_MAGIC = 0x52454C59; // "RELY"
RelayStats relayStats __attribute__((section(".noinit")));

void keep(uint8_t *last, uint32_t count, uint8_t c)
{
    last[count % 16] = c;
}

struct link_rx rx;
uint8_t txSeq;
pthread_mutex_t *rtxMutex;
// The longest storage reply: a whole bank, or the whole NVM area
uint8_t storeBody[LINK_STORE_RESULT_LEN + LINK_CPS_BANK_MAX_LEN];
static_assert(sizeof(storeBody) >= LINK_NVM_DATA_HDR_LEN + LINK_NVM_SIZE,
              "storeBody");
uint8_t lastStoreState = 0xFF;
rtxStatus_t cfg;
uint8_t cfgSeqApplied;
bool configured;

void send(uint8_t type, const uint8_t *body, size_t len)
{
    static uint8_t frame[LINK_MAX_ENCODED]; // link thread only
    size_t n = link_frame(type, txSeq++, body, len, frame);
    for (size_t i = 0; i < n; i++)
        sci_putc(LINK_SCI, frame[i]);
}

/**
 * The configuration half of rtxStatus_t from a wire RTX_CONFIG. TX stays
 * disabled unless built with CONFIG_ID5100_TX and inside the amateur bands.
 */
void applyConfig(const struct link_rtx_config *c)
{
    pthread_mutex_lock(rtxMutex);
    std::memset(&cfg, 0, sizeof(cfg));
    cfg.opMode = c->op_mode;
    cfg.bandwidth = c->flags & LINK_CFG_BW_MASK;
    cfg.txDisable = (c->flags & LINK_CFG_TX_DISABLE) ? 1 : 0;
    cfg.pttDisable = (c->flags & LINK_CFG_PTT_DISABLE) ? 1 : 0;
    cfg.scan = (c->flags & LINK_CFG_SCAN) ? 1 : 0;
    cfg.rxFrequency = c->rx_freq;
    cfg.txFrequency = c->tx_freq;
    cfg.txPower = c->tx_power_mw;
    cfg.sqlLevel = c->sql_level;
    cfg.rxToneEn = (c->flags & LINK_CFG_RX_TONE_EN) ? 1 : 0;
    cfg.rxTone = c->rx_tone;
    cfg.txToneEn = (c->flags & LINK_CFG_TX_TONE_EN) ? 1 : 0;
    cfg.txTone = c->tx_tone;
    cfg.toneEn = (c->flags & LINK_CFG_TONE_EN) ? 1 : 0;
    cfg.m17_can = c->m17_can & 0x0F;
    cfg.canRxEn = (c->m17_flags & LINK_M17_CAN_RX_EN) ? 1 : 0;
    cfg.invertRxPhase = (c->m17_flags & LINK_M17_INVERT_RX) ? 1 : 0;
    std::memcpy(cfg.source_address, c->src_addr, LINK_ADDR_LEN);
    std::memcpy(cfg.destination_address, c->dst_addr, LINK_ADDR_LEN);

#ifdef CONFIG_ID5100_TX
    id5100::Radio::instance().setTxPower(c->tx_power_mw);
    id5100::Radio::instance().setTxTone((cfg.txToneEn != 0) ? cfg.txTone : 0);
    bool txOk = id5100::txAllowed(cfg.txFrequency);
#else
    bool txOk = false;
#endif
    if (!txOk) {
        cfg.txDisable = 1;
        cfg.pttDisable = 1;
    }
    pthread_mutex_unlock(rtxMutex);

    configured = true;
    cfgSeqApplied = c->cfg_seq;
    rtx_configure(&cfg);
}

/** TIME from the RTC; the link and the RTC carry UTC. */
void sendTime()
{
    datetime_t t = rtc_getTime();
    struct link_datetime d = { t.hour, t.minute, t.second, t.day,
                               t.date, t.month,  t.year };
    uint8_t body[LINK_DATETIME_LEN];
    link_pack_datetime(&d, body);
    send(LINK_TIME, body, sizeof(body));
}

/** STORE_STATE: whether the EEPROM holds an OpenRTX area, codeplug generation. */
void sendStoreState()
{
    uint8_t body[LINK_STORE_STATE_LEN];
    lastStoreState = store_state();
    link_pack_store_state(lastStoreState, store_gen(), body);
    send(LINK_STORE_STATE, body, sizeof(body));
}

void onStore(uint8_t type, const uint8_t *body, size_t len)
{
    uint8_t kind = 0;
    uint16_t index = 0;
    uint8_t st;

    uint16_t len16 = 0;

    switch (type) {
        case LINK_NVM_READ:
            if (!link_unpack_nvm_req(body, len, &index, &len16)
                || (len != LINK_NVM_REQ_LEN)) {
                link_pack_nvm_data(LINK_ST_BAD_REQUEST, store_state(), index,
                                   storeBody);
                send(LINK_NVM_DATA, storeBody, LINK_NVM_DATA_HDR_LEN);
                return;
            }
            send(LINK_NVM_DATA, storeBody,
                 store_nvmRead(index, len16, storeBody));
            return;

        case LINK_NVM_WRITE:
            kind = LINK_CPS_NVM;
            if (!link_unpack_nvm_req(body, len, &index, &len16)
                || (len != LINK_NVM_REQ_LEN + static_cast<size_t>(len16)))
                st = LINK_ST_BAD_REQUEST;
            else
                st = store_nvmWrite(index, body + LINK_NVM_REQ_LEN, len16);
            break;

        case LINK_CPS_READ:
            if (link_unpack_cps_req(body, len, &kind, &index) != 0)
                return;
            send(LINK_CPS_RECORD, storeBody,
                 store_cpsRead(kind, index, storeBody));
            return;

        default: // LINK_CPS_WRITE
        {
            int n = link_unpack_cps_req(body, len, &kind, &index);
            if (n < 0)
                return;
            st = store_cpsWrite(kind, index, body + LINK_CPS_REQ_LEN,
                                static_cast<size_t>(n));
            break;
        }
    }

    uint8_t res[LINK_STORE_RESULT_LEN];
    link_pack_store_result(st, kind, index, res);
    send(LINK_STORE_RESULT, res, sizeof(res));
}

void onFrame(uint8_t type, uint8_t seq, const uint8_t *body, size_t len,
             void *ctx)
{
    (void)seq;
    (void)ctx;

    switch (type) {
        case LINK_HELLO: {
            const uint8_t ack[4] = { LINK_PROTO_VERSION, FW_VERSION & 0xFF,
                                     FW_VERSION >> 8, LINK_CAP_FM };
            send(LINK_HELLO_ACK, ack, sizeof(ack));
            break;
        }

        case LINK_RTX_CONFIG: {
            struct link_rtx_config c;
            if (link_unpack_rtx_config(body, len, &c))
                applyConfig(&c);
            break;
        }

        case LINK_PLATFORM:
            // The head's four pots: per-band volume and squelch knob. A
            // 1-byte body (band A volume) is the legacy form.
            if (len >= 1)
                id5100::Radio::instance()
                    .receiver(id5100::Band::A)
                    .setVolume(body[0]);
            if (len >= 2)
                id5100::Radio::instance()
                    .receiver(id5100::Band::B)
                    .setVolume(body[1]);
            if (len >= 3)
                id5100::Radio::instance()
                    .receiver(id5100::Band::A)
                    .setSquelchLevel(body[2]);
            if (len >= 4)
                id5100::Radio::instance()
                    .receiver(id5100::Band::B)
                    .setSquelchLevel(body[3]);
            break;

        case LINK_SET_TIME: {
            struct link_datetime d;
            if (link_unpack_datetime(body, len, &d)) {
                datetime_t t = { d.hour, d.minute, d.second, d.day,
                                 d.date, d.month,  d.year };
                rtc_setTime(t);
                sendTime();
            }
            break;
        }

        // v2's SETTINGS_GET/PUT (0x08/0x09) are not answered: a v2 head
        // times out and runs on its defaults
        case LINK_NVM_READ:
        case LINK_NVM_WRITE:
        case LINK_CPS_READ:
        case LINK_CPS_WRITE:
            onStore(type, body, len);
            break;

        case LINK_SHUTDOWN:
            platform_terminate();
            break;

        case LINK_ENTER_LOADER:
            // Settings > Restart into Loader, or the flasher's CAT LD;:
            // the same handoff as the console's bootloader command
            enterBootloader();
            break;

        case LINK_PING: {
            uint32_t up = static_cast<uint32_t>(getTick());
            const uint8_t pong[8] = { static_cast<uint8_t>(up),
                                      static_cast<uint8_t>(up >> 8),
                                      static_cast<uint8_t>(up >> 16),
                                      static_cast<uint8_t>(up >> 24),
                                      static_cast<uint8_t>(rx.crc_errors),
                                      static_cast<uint8_t>(rx.crc_errors >> 8),
                                      static_cast<uint8_t>(rx.overruns),
                                      static_cast<uint8_t>(rx.overruns >> 8) };
            send(LINK_PONG, pong, sizeof(pong));
            break;
        }

        default:
            break;
    }
}

} // namespace

/**
 * Relay the head's update between the [DATA] port and the head, as the stock
 * main does after 34 84 02: send the head to Icom's loader, then pass bytes
 * both ways unchanged. The head's RAM flasher ends with "EXIT " (reset into the
 * new image), "RESET" or "ERROR"; two seconds after any of them, or after a
 * minute with no byte either way, this CPU resets. Does not return.
 *
 * Every interrupt stays masked and both SCIs are polled: nothing else runs, so
 * no byte is lost to a masked receive interrupt and no frame reaches the head
 * with a gap in it. Time is kept by polling the kernel tick's compare flag.
 */
[[noreturn]] static void relayToHead()
{
    static const uint8_t stockEnter[] = { 0xFE, 0x00, 0x00, 0x01, 0xFD };
    static const char *const ends[] = { "EXIT ", "RESET", "ERROR" };
    constexpr uint32_t IDLE_MS = 60000; // the head's erase alone takes ~20 s
    constexpr uint32_t END_MS = 2000;

    asm volatile("clrpsw i" ::: "memory");

    // Link frames the head sent before it leaves are not for the PC
    while (sci_getc(LINK_SCI) >= 0)
        ;

    // An OpenRTX head takes ENTER_LOADER, a stock one its update frame; each
    // ignores the other's
    send(LINK_ENTER_LOADER, nullptr, 0);
    for (uint8_t b : stockEnter)
        sci_putc(LINK_SCI, b);

    // What the PC sent since its 34 84 02, then the receivers themselves
    int c;
    while ((c = sci_getc(UPDATE_SCI)) >= 0)
        sci_putc(LINK_SCI, static_cast<uint8_t>(c));

    RelayStats &st = relayStats;
    std::memset(&st, 0, sizeof(st));
    st.magic = RELAY_MAGIC;

    char tail[5] = { 0, 0, 0, 0, 0 };
    uint32_t idle = 0;
    uint32_t toEnd = 0;
    ICU_IR(VECT_CMT0_CMI0) = 0;
    for (;;) {
        if ((c = sci_pollGetc(UPDATE_SCI)) >= 0) {
            sci_putc(LINK_SCI, static_cast<uint8_t>(c));
            keep(st.lastToHead, st.toHead++, c);
            idle = 0;
        } else if (c < -1) {
            st.errors[0][(c == SCI_OVERRUN) ? 0 : 1]++;
        }

        if ((c = sci_pollGetc(LINK_SCI)) < -1)
            st.errors[1][(c == SCI_OVERRUN) ? 0 : 1]++;
        if (c >= 0) {
            sci_putc(UPDATE_SCI, static_cast<uint8_t>(c));
            keep(st.lastToPc, st.toPc++, c);
            std::memmove(tail, tail + 1, sizeof(tail) - 1);
            tail[sizeof(tail) - 1] = static_cast<char>(c);
            for (const char *e : ends)
                if ((toEnd == 0) && (std::memcmp(tail, e, sizeof(tail)) == 0))
                    toEnd = END_MS;
            idle = 0;
        }

        // One compare match a millisecond (TICK_FREQ)
        if (ICU_IR(VECT_CMT0_CMI0) != 0) {
            ICU_IR(VECT_CMT0_CMI0) = 0;
            st.ms++;
            if (((toEnd != 0) && (--toEnd == 0)) || (++idle > IDLE_MS)) {
                st.why = (toEnd == 0 && idle <= IDLE_MS) ? 'E' : 'I';
                power_reset();
            }
        }
    }
}

void link_relayReport(void (*put)(const char *))
{
    const RelayStats &st = relayStats;
    if (st.magic != RELAY_MAGIC) {
        put("no relay since power-on\r\n");
        return;
    }

    char out[96];
    std::snprintf(out, sizeof(out),
                  "relay %lu ms end=%c toHead=%lu toPc=%lu\r\n",
                  static_cast<unsigned long>(st.ms), st.why ? st.why : '?',
                  static_cast<unsigned long>(st.toHead),
                  static_cast<unsigned long>(st.toPc));
    put(out);
    std::snprintf(out, sizeof(out),
                  "errors data ovr=%u fe=%u head ovr=%u fe=%u\r\n",
                  st.errors[0][0], st.errors[0][1], st.errors[1][0],
                  st.errors[1][1]);
    put(out);
    const uint8_t *last[2] = { st.lastToHead, st.lastToPc };
    const uint32_t count[2] = { st.toHead, st.toPc };
    for (int d = 0; d < 2; d++) {
        int n = std::snprintf(out, sizeof(out), "%s",
                              d ? "lastToPc" : "lastToHead");
        for (uint32_t i = (count[d] > 16) ? count[d] - 16 : 0; i < count[d];
             i++)
            n += std::snprintf(out + n, sizeof(out) - n, " %02X",
                               last[d][i % 16]);
        std::snprintf(out + n, sizeof(out) - n, "\r\n");
        put(out);
    }
}

void link_run(pthread_mutex_t *mutex)
{
    struct link_rtx_status last = {};
    long long nextStatus = 0;
    long long nextTime = 0;
    long long offAt = 0;
    uint8_t body[LINK_RTX_STATUS_LEN];

    rtxMutex = mutex;
    sci_init(LINK_SCI, SCI_BRR_38400, SCI_SEMR_38400);
    link_rx_init(&rx, onFrame, nullptr);

    for (;;) {
        int c;
        while ((c = sci_getc(LINK_SCI)) >= 0)
            link_rx_byte(&rx, static_cast<uint8_t>(c));

        if (console_relayAsked())
            relayToHead();

        console_poll();

        // No TX before the first RTX_CONFIG holds by construction: rtx stays
        // in OPMODE_NONE until rtx_configure() is first called.
        const rtxStatus_t *st = rtx_getStatus();
        struct link_rtx_status s = {};
        s.cfg_seq_applied = cfgSeqApplied;
        s.op_status = st->opStatus;
        // The HM-207's serial decoder: the nine held-key bits, sent in
        // full on any change and summarised into the status flags.
        const uint8_t *ks = micKeys_state();
        uint16_t mic = static_cast<uint16_t>(ks[0])
                     | (static_cast<uint16_t>(ks[1]) << 8);
        static uint16_t micSent = 0;
        if (mic != micSent) {
            uint8_t body[LINK_MIC_KEY_LEN] = { ks[0], ks[1] };
            send(LINK_MIC_KEY, body, sizeof(body));
            micSent = mic;
        }

        s.flags = static_cast<uint8_t>(
            (rtx_rxSquelchOpen() ? LINK_ST_SQL_OPEN : 0)
            | (platform_getPttStatus() ? LINK_ST_PTT : 0)
            | (st->lsfOk ? LINK_ST_LSF_OK : 0)
            | ((mic & (1u << MIC_UP)) ? LINK_ST_MIC_UP : 0)
            | ((mic & (1u << MIC_DOWN)) ? LINK_ST_MIC_DOWN : 0));
        s.rssi = rtx_getRssi();
        s.vbat_mv = platform_getVbat();
        s.mic_level = platform_getMicLevel();

        // Power key: the head saves its settings, then answers SHUTDOWN
        long long now = getTick();
        if ((offAt == 0) && power_keyOff()) {
            send(LINK_POWER_OFF, nullptr, 0);
            offAt = now + SHUTDOWN_MS;
        } else if ((offAt != 0) && (now >= offAt)) {
            platform_terminate();
        }

        if (configured
            && (now >= nextStatus || std::memcmp(&s, &last, sizeof(s)) != 0)) {
            link_pack_rtx_status(&s, body);
            send(LINK_RTX_STATUS, body, sizeof(body));
            last = s;
            nextStatus = now + STATUS_MS;
        }

        if (now >= nextTime) {
            sendTime();
            sendStoreState();
            nextTime = now + TIME_MS;
        } else if (store_state() != lastStoreState) {
            sendStoreState();
        }

        sleepFor(0, 10);
    }
}

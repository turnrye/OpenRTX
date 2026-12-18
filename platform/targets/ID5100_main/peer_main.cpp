/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The main unit in core/peer's radio role: it masters the state and serves
 * the head the readings, the mic's keys and the storage.
 */
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include "peer_main.h"
#include "interfaces/delays.h"
#include "chardev_rx610.h"
#include "console.h"
#include "dsp_host.h"
#include "dsp_proto.h"
#include "hwconfig.h"
#include "id5100_ports.h"
#include "mic_keys.h"
#include "store.h"
#include "voice_main.h"
#include "core/peer.h"
#include "core/state.h"
#include "core/utils.h"
#include "interfaces/keyboard.h"
#include "interfaces/platform.h"
#include "rtx/rtx.h"
#include "Id5100Radio.hpp"
#include "Id5100Sub.hpp"
#include "dtmf_ID5100.h"
#include "radio_ID5100.h"
extern "C" {
#include "peripherals/rtc.h"
}

using namespace id5100;

static constexpr uint32_t LINK_RATE = 3840;  // 38400 baud, 8N1
static constexpr long long READINGS_MS = 50; // values go at most every 100 ms
static constexpr long long TIME_MS = 1000;

/// A configure from the link's proposals, not a local one
static bool linkConfigure;

/// The last tick the mic's F2, which selects the other tuner, was held
static long long micF2At = -1;

static const struct chardevRx610Cfg headCfg = { LINK_SCI, SCI_BRR_38400,
                                                SCI_SEMR_38400 };

static const struct chardev headDev = { &headCfg, nullptr, &chardevRx610_api };

/// The head, the front UI, with the first settings area
static const struct peerLink links[] = {
    { &headDev, LINK_RATE, PEER_LINK_FRONT, 0 },
};

static pthread_mutex_t *rtxMutex;
static rtxStatus_t cfg;
static long long timeAt;

/**
 * The HM-207's keys as OpenRTX keys: UP and DOWN step the VFO like the stock
 * mic's, ENT and CLR are ENTER and ESC, the rest the function keys. On the
 * DTMF pad the digits, * and # are the keypad's; A-D have no UI key. While
 * the transmitter is keyed the pad sends its tones instead (sendDtmf()).
 */
static uint32_t micKeys(const bool transmitting)
{
    static const uint32_t map[MIC_KEY_N] = {
        KEY_UP,   KEY_DOWN, KEY_F3,   KEY_F4,    KEY_F5, // the nine keys
        KEY_F1,   KEY_F2,   KEY_ESC,  KEY_ENTER,         //
        KEY_1,    KEY_2,    KEY_3,    0,                 // 1 2 3 A
        KEY_4,    KEY_5,    KEY_6,    0,                 // 4 5 6 B
        KEY_7,    KEY_8,    KEY_9,    0,                 // 7 8 9 C
        KEY_STAR, KEY_0,    KEY_HASH, 0,                 // * 0 # D
    };

    uint32_t keys = 0;
    for (unsigned k = 0; k < MIC_KEY_N; k++) {
        if (transmitting && (k >= MIC_1))
            continue;
        if (micKeys_held(k))
            keys |= map[k];
    }

    return keys;
}

/**
 * While keyed, the DTMF pad's held key sends its tone pair; the pad is laid
 * out as the DTMF matrix, so a key's row and column are its tones'. As
 * stock does (tone-encode.md 5.3), the mic is off the modulator while a
 * tone sounds and comes back 150 ms after the last.
 */
static void sendDtmf(const bool transmitting, const long long now)
{
    static constexpr long long MIC_BACK_MS = 150;
    static long long toneEndAt;
    static bool micOff;

    for (unsigned k = MIC_1; transmitting && (k < MIC_KEY_N); k++) {
        if (!micKeys_held(k))
            continue;

        if (!micOff) {
            Radio::instance().setMicPass(false);
            micOff = true;
        }

        const unsigned i = k - MIC_1;
        dtmf_start(static_cast<uint8_t>(i / 4), static_cast<uint8_t>(i % 4));
        toneEndAt = now;
        return;
    }

    dtmf_stop();
    if (micOff && (!transmitting || ((now - toneEndAt) >= MIC_BACK_MS))) {
        Radio::instance().setMicPass(true);
        micOff = false;
    }
}

/// The [SQL] knobs of bands A and B, as the head last sent them; -1 before
/// the first
static volatile int sqlKnob = -1;
static volatile int sqlKnobB = -1;

/**
 * Each band's [SQL] knob sets the squelch of the tuner on that band, the
 * S-level OpenRTX runs, as the knob sets its band's squelch on the stock
 * radio: the selected tuner's in the channel, the other's in the second
 * tuner. Applied here, on the peer thread with no lock held, and only when
 * the knob moved by more than its noise, so a squelch set from the menu
 * stays until then.
 */
static void applySqlKnob()
{
    static constexpr int KNOB_DEADBAND = 6;
    static int applied[2] = { -1000, -1000 };

    for (uint8_t band = 0; band < 2; band++) {
        const int knob = (band != 0) ? sqlKnobB : sqlKnob;
        if ((knob < 0) || (std::abs(knob - applied[band]) < KNOB_DEADBAND))
            continue;

        applied[band] = knob;
        const uint8_t level =
            static_cast<uint8_t>((knob * SLEVEL_MAX + 127) / 255);

        pthread_mutex_lock(&state_mutex);
        if (band == (state.selected & 1u))
            state.channel.sqlLevel = level;
        else
            state.alt.channel.sqlLevel = level;
        pthread_mutex_unlock(&state_mutex);
    }
}

/// The other tuner's receiver squelch, open or closed
static bool monOpen;

/**
 * The other tuner's squelch, as OpMode_FM runs the rtx's: open above the
 * S-level its squelch sets, with 1 dB of hysteresis either side, and its
 * audio on only while open.
 */
static void runMonitorSquelch()
{
    Radio &radio = Radio::instance();
    Receiver &mon = radio.receiver((radio.activeBand() == Band::A) ? Band::B :
                                                                     Band::A);
    if (!mon.enabled()) {
        monOpen = false;
        return;
    }

    const rssi_t squelch = sLevelToRssi(state.alt.channel.sqlLevel);
    const int rssi = mon.rssi();
    bool open = monOpen;
    if (!monOpen && (rssi > (squelch + 1)))
        open = true;
    if (monOpen && (rssi < (squelch - 1)))
        open = false;

    if (open != monOpen) {
        monOpen = open;
        // A data band's packets are for the modem, not the speaker
        mon.setAudio(open && (state.alt.channel.mode != OPMODE_APRS));
    }
}

#ifdef CONFIG_APRS
/**
 * The data band: the other tuner set to APRS is heard by the DSP's packet
 * modem in the background, while the rtx runs a mode that leaves the DSP
 * free (FM); its frames go to the head as the rtx's APRS mode would send
 * them. Transmitting stays the selected tuner's, in APRS mode.
 */
static void aprsDataBand()
{
    static uint8_t frame[AFSK_MAX_FRAME];

    const bool on = state.dualRx && (state.alt.channel.mode == OPMODE_APRS)
                 && (rtx_getStatus()->opMode != OPMODE_APRS);
    dspHost_afskBackground(on);
    if (!on)
        return;

    uint8_t band = 0;
    const int n = dspHost_afskTake(frame, sizeof(frame), &band);
    if (n > 0)
        (void)peer_packetForward(OPMODE_APRS, band, frame,
                                 static_cast<size_t>(n));
}
#endif

/**
 * Every tick of the peer thread: publish the radio's readings, the time and
 * the mic's keys.
 */
static void poll(long long now)
{
    static long long readingsAt;

    applySqlKnob();
    runMonitorSquelch();
#ifdef CONFIG_APRS
    aprsDataBand();
#endif

    const bool keyed = Radio::instance().transmitting();
#ifdef CONFIG_ID5100_VOICE
    voiceMain_poll(keyed);
#endif
    // A data carrier (the FSK modes) sends no DTMF: its modulator input is
    // the FSK engine's, so the pad stays the UI's
    const bool transmitting = keyed && !Radio::instance().dataKeyed();
    if (micKeys_held(MIC_F2))
        micF2At = now;
    peer_setKeys(0, micKeys(transmitting));
    sendDtmf(transmitting, now);

    if ((now - readingsAt) >= READINGS_MS) {
        const rtxStatus_t *st = rtx_getStatus();

        peer_setValue(PEER_RSSI, static_cast<int32_t>(rtx_getRssi()));
        peer_setValue(PEER_OP_STATUS, st->opStatus);
        peer_setValue(PEER_SQUELCH, rtx_rxSquelchOpen());
        peer_setValue(PEER_LSF_OK, st->lsfOk);
        peer_setValue(PEER_VBAT, state.v_bat);
        peer_setValue(PEER_MIC_LEVEL, platform_getMicLevel());
        peer_setValue(PEER_PTT, platform_getPttStatus());
        peer_setValue(PEER_VOLUME, state.volume);
        peer_setValue(PEER_MODES, static_cast<int32_t>(rtx_modes()));

        // The last call heard, as the operating mode keeps it, on the
        // receiver the rtx drives
        static struct peerCall call;
        const uint8_t rx = (Radio::instance().activeBand() == Band::B) ? 1 : 0;
        peer_callFromStatus(st, rtx_rxSquelchOpen(), rx, &call);
        peer_setCall(&call);

        Radio &radio = Radio::instance();
        Receiver &mon =
            radio.receiver((radio.activeBand() == Band::A) ? Band::B : Band::A);
        peer_setValue(PEER_RSSI_B, mon.enabled() ? mon.rssi() : -127);
        peer_setValue(PEER_SQUELCH_B, mon.enabled() && monOpen);
        readingsAt = now;
    }

    if ((now - timeAt) >= TIME_MS) {
        datetime_t t = rtc_getTime();
        peer_setTime(&t);
        timeAt = now;
    }
}

/** A head control: its four pots, a volume and a squelch per receiver. */
static void onValue(enum peerValue value, int32_t v)
{
    const uint8_t knob = static_cast<uint8_t>(v);
    Radio &radio = Radio::instance();

    switch (value) {
        case PEER_KNOB_VOL:
            radio.receiver(Band::A).setVolume(knob);
            break;
        case PEER_KNOB_VOL_B:
            radio.receiver(Band::B).setVolume(knob);
            break;
        case PEER_KNOB_SQL:
            radio.receiver(Band::A).setSquelchLevel(knob);
            sqlKnob = knob;
            break;
        case PEER_KNOB_SQL_B:
            radio.receiver(Band::B).setSquelchLevel(knob);
            sqlKnobB = knob;
            break;
        default:
            break;
    }
}

/** The head set the clock, from its GPS. */
static void onSetTime(const datetime_t *t)
{
    rtc_setTime(*t);
}

/** Settings > Restart into Loader on the head. */
static void onFrame(uint8_t port, const uint8_t *payload, size_t len)
{
    switch (port) {
        case ID5100_PORT_LOADER:
            enterBootloader();
            break;

        case ID5100_PORT_BEEP:
            if (len >= 4)
                dspHost_toneEvent(payload[0] | (payload[1] << 8),
                                  payload[2] | (payload[3] << 8));
            break;

#ifdef CONFIG_ID5100_VOICE
        case ID5100_PORT_VOICE:
            voiceMain_onFrame(payload, len);
            break;
#endif

        default:
            break;
    }
}

static int areaRead(uint8_t area, uint32_t offset, uint8_t *data, size_t len)
{
    return (area == 0) ? store_uiRead(offset, data, len) : -EINVAL;
}

static int areaWrite(uint8_t area, uint32_t offset, const uint8_t *data,
                     size_t len)
{
    return (area == 0) ? store_uiWrite(offset, data, len) : -EINVAL;
}

static const struct peerStoreOps storeOps = {
    store_cpsRead, store_cpsWrite, areaRead, areaWrite, store_state, store_gen,
};

/** The link's configure: the state changed by the link's proposals. */
static void onConfigure()
{
    linkConfigure = true;
    peerMain_configure();
    linkConfigure = false;
}

static const struct peerTarget target = {
    poll, onValue, onSetTime, onFrame, onConfigure, &storeOps,
};

/// Changes of the selected tuner since boot, for the console's st.
static uint8_t lastSelected;
static uint32_t selectChanges;
static long long selectChangedAt;

/**
 * Where the changes of the selected tuner came from, as far as the main can
 * tell, kept across a reset as relayStats is: a proposal over the link, one
 * within MIC_F2_MS of the mic's F2 (or the console's micforce), and a local
 * configure (the console, CAT).
 */
struct SelectOrigins {
    uint32_t magic;
    uint32_t count[SEL_ORIGINS];
};

static constexpr uint32_t SELECT_MAGIC = 0x53454C4F; // "SELO"
static constexpr long long MIC_F2_MS = 2000;
static SelectOrigins selectOrigins __attribute__((section(".noinit")));

void peerMain_selectChanges(uint32_t *count, long long *at)
{
    *count = selectChanges;
    *at = selectChangedAt;
}

void peerMain_selectOrigins(uint32_t count[SEL_ORIGINS])
{
    for (unsigned i = 0; i < SEL_ORIGINS; i++)
        count[i] = selectOrigins.count[i];
}

/** Count a change of the selected tuner by where it came from. */
static void countSelect(const long long now)
{
    unsigned origin = SEL_LOCAL;
    if (linkConfigure)
        origin = ((micF2At >= 0) && ((now - micF2At) < MIC_F2_MS)) ? SEL_MIC :
                                                                     SEL_LINK;

    selectOrigins.count[origin]++;
}

/**
 * The receivers: the selected tuner's to the rtx, the other one receiving
 * the other tuner's channel on its own, with the squelch its own [SQL] knob
 * sets, or off in the single-tuner mode.
 */
static void configureReceivers()
{
    const uint8_t sel = state.selected & 1u;
    if (sel != lastSelected) {
        selectChanges++;
        selectChangedAt = getTick();
        countSelect(selectChangedAt);
        lastSelected = sel;
    }
    radioId5100_select(sel);

    Receiver &mon = Radio::instance().receiver((sel != 0) ? Band::A : Band::B);
    const channel_t &ch = state.alt.channel;
    if (!state.dualRx || !mon.tune(ch.rx_frequency)) {
        mon.disable();
        return;
    }

    // Muted until its squelch opens (runMonitorSquelch())
    mon.setBandwidth(ch.bandwidth == BW_12_5);
    mon.useHardwareSquelch(false);
    monOpen = false;
    mon.setAudio(false);
}

static uint16_t configures; /* rtx reconfigurations, for the console */

uint16_t peerMain_configures()
{
    return configures;
}

void peerMain_configure()
{
    configures++;
    pthread_mutex_lock(rtxMutex);
    configureReceivers();
    state_rtxConfig(&cfg);

#ifdef CONFIG_ID5100_TX
    Radio::instance().setTxPower(cfg.txPower);
    Radio::instance().setTxTone((cfg.txToneEn != 0) ? cfg.txTone : 0);
    bool txOk = txAllowed(cfg.txFrequency);
#else
    bool txOk = false;
#endif
    // TX only where the radio may transmit: the amateur bands, TX builds,
    // FM, and M17, the digital modes and APRS in the builds with their DV
    // path (radio_enableTx())
    bool modeTx = (cfg.opMode == OPMODE_FM);
#ifdef CONFIG_ID5100_M17_TX
    modeTx = modeTx || (cfg.opMode == OPMODE_M17);
#endif
#ifdef CONFIG_ID5100_DIGITAL_TX
    // DMR, P25 and D-STAR on the DV path, in the amateur bands only, which
    // radio_enableTx() checks
    modeTx = modeTx || (cfg.opMode == OPMODE_DMR) || (cfg.opMode == OPMODE_P25)
          || (cfg.opMode == OPMODE_DSTAR);
#endif
#ifdef CONFIG_ID5100_APRS_TX
    // APRS frames on the DV path as a data carrier, in the amateur bands
    // only, which radio_enableTx() checks
    modeTx = modeTx || (cfg.opMode == OPMODE_APRS);
#endif
    if (!modeTx)
        txOk = false;
    if (!txOk) {
        cfg.txDisable = 1;
        cfg.pttDisable = 1;
    }
    pthread_mutex_unlock(rtxMutex);

    rtx_configure(&cfg);
}

int peerMain_sqlKnob(uint8_t band)
{
    return (band != 0) ? sqlKnobB : sqlKnob;
}

int peerMain_init(pthread_mutex_t *mutex)
{
    rtxMutex = mutex;

    // The store's restore of the selected tuner is not a change
    lastSelected = state.selected & 1u;
    if (selectOrigins.magic != SELECT_MAGIC) {
        std::memset(&selectOrigins, 0, sizeof(selectOrigins));
        selectOrigins.magic = SELECT_MAGIC;
    }
    chardev_init(&headDev);

    return peer_init(links, sizeof(links) / sizeof(links[0]), &target);
}

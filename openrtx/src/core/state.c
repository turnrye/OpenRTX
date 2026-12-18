/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/ui.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "core/event.h"
#include "core/state.h"
#include "core/battery.h"
#include "core/vfo.h"
#include "core/volume.h"
#include "rtx/rtx.h"
#include "hwconfig.h"
#include "interfaces/platform.h"
#include "interfaces/nvmem.h"
#include "core/crc.h"
#include "interfaces/delays.h"

#define STATE_UPDATE_TICK_MS 100
#define NVM_WRITE_DEBOUNCE_MS 3000

struct debouncer {
    uint16_t timeout;
    uint16_t crc;
};

state_t state;
pthread_mutex_t state_mutex;
static long long int lastUpdate = 0;
static struct debouncer settingsDb;
static struct debouncer vfoDb;
static struct volumeFilter volume;

// Commonly used frequency steps, expressed in Hz
const uint32_t freq_steps[] = { 1000,  5000,  6250,  10000, 12500,
                                15000, 20000, 25000, 50000, 100000 };
const size_t n_freq_steps = sizeof(freq_steps) / sizeof(freq_steps[0]);

static void debouncer_init(struct debouncer *db, const void *data,
                           const size_t len)
{
    db->crc = crc_ccitt(data, len);
    db->timeout = 0;
}

static bool debouncer_update(struct debouncer *db, const void *data,
                             const size_t len)
{
    uint16_t crc = crc_ccitt(data, len);
    if (crc != db->crc) {
        db->crc = crc;
        db->timeout = NVM_WRITE_DEBOUNCE_MS / STATE_UPDATE_TICK_MS;
    } else if (db->timeout > 0) {
        db->timeout -= 1;
        return (db->timeout == 0);
    }

    return false;
}

static void migrateSettings(struct settings *new_settings,
                            const settings_t *old_settings)
{
    new_settings->brightness = old_settings->brightness;
    new_settings->contrast = old_settings->contrast;
    new_settings->voxLevel = old_settings->voxLevel;
    new_settings->utc_timezone = old_settings->utc_timezone;
    new_settings->display_timer = old_settings->display_timer;
    new_settings->vpLevel = old_settings->vpLevel;
    new_settings->vpPhoneticSpell = old_settings->vpPhoneticSpell;
    new_settings->macroMenuLatch = old_settings->macroMenuLatch;
    new_settings->gps_enabled = old_settings->gps_enabled;
    new_settings->gpsSetTime = old_settings->gpsSetTime;
    new_settings->m17_can_rx = old_settings->m17_can_rx;
    new_settings->showBatteryIcon = old_settings->showBatteryIcon;

    memset(new_settings->callsign, 0, sizeof(new_settings->callsign));
    strncpy(new_settings->callsign, old_settings->callsign, 10);
}

static void migrateVfo(channel_t *new_vfo, const channel_t *old_vfo,
                       const settings_t *old_settings)
{
    *new_vfo = cps_getDefaultChannel();

    new_vfo->mode = old_vfo->mode;
    new_vfo->bandwidth = old_vfo->bandwidth;
    new_vfo->rx_only = old_vfo->rx_only;
    new_vfo->m17_can = old_settings->m17_can;
    new_vfo->sqlLevel = old_settings->sqlLevel;
    new_vfo->power = old_vfo->power;
    new_vfo->rx_frequency = old_vfo->rx_frequency;
    new_vfo->tx_frequency = old_vfo->tx_frequency;
    new_vfo->scanList_index = old_vfo->scanList_index;
    new_vfo->groupList_index = old_vfo->groupList_index;
    strncpy(new_vfo->name, old_vfo->name, 32);
    strncpy(new_vfo->descr, old_vfo->descr, 32);
    new_vfo->ch_location = old_vfo->ch_location;
    strncpy(new_vfo->m17_dest, old_settings->m17_dest, 10);
    strncpy(new_vfo->M17_meta_text, old_settings->M17_meta_text, 53);

    switch (new_vfo->mode) {
        case OPMODE_M17:
            new_vfo->m17 = old_vfo->m17;
            break;
        case OPMODE_FM:
            new_vfo->fm = old_vfo->fm;
            break;
        case OPMODE_DMR:
            new_vfo->dmr = old_vfo->dmr;
            break;
    }
}

static void updatePersistentStorage()
{
    struct settings settings;
    channel_t vfo;

    pthread_mutex_lock(&state_mutex);
    settings = state.settings;
    vfo = state.channel;
    pthread_mutex_unlock(&state_mutex);

    if (debouncer_update(&settingsDb, &settings, sizeof(settings)))
        settings_save(&settings);

    if (debouncer_update(&vfoDb, &vfo, sizeof(vfo)))
        vfo_save(&vfo);
}

/**
 * Settings saved before a text field existed carry anything in its place:
 * fall back to the default unless the field holds a terminated string of
 * printable characters.
 *
 * @param text: the field.
 * @param size: its size, terminator included.
 * @param fallback: its default.
 */
static void sanitizeText(char *text, const size_t size, const char *fallback)
{
    const char *end = memchr(text, '\0', size);
    bool valid = (end != NULL);

    for (const char *c = text; valid && (c < end); c++)
        valid = (*c >= ' ') && (*c <= '~');

    if (valid == false) {
        strncpy(text, fallback, size - 1);
        text[size - 1] = '\0';
    }
}

void state_init()
{
    settings_t oldSettings;
    channel_t oldVfo;
    int settingsRead, vfoRead;

    pthread_mutex_init(&state_mutex, NULL);

    // The target loads the stored ones, where it keeps them
    state.aprs = aprsSettings_default;

    settingsRead = nvm_readSettings(&oldSettings);
    vfoRead = nvm_readVfoChannelData(&oldVfo);

    /*
     * Load settings from new location first with a fallback to the old one.
     * TODO: remove in OpenRTX v0.6.x
     */
    if (settings_load(&state.settings) < 0) {
        if (settingsRead == 0)
            migrateSettings(&state.settings, &oldSettings);
        else
            state.settings = default_settings;
    }

    /*
     * Load VFO state from new location first with a fallback to the old one.
     * TODO: remove in OpenRTX v0.6.x
     */
    if (vfo_load(&state.channel) < 0) {
        if ((settingsRead == 0) && (vfoRead == 0))
            migrateVfo(&state.channel, &oldVfo, &oldSettings);
        else
            state.channel = cps_getDefaultChannel();
    }

    // Seed the saved VFO channel so a memory-mode -> VFO switch restores a
    // valid channel even before the user has tuned the VFO once.
    state.vfo_channel = state.channel;

    /*
     * Initialise remaining fields
     */
#ifdef CONFIG_RTC
    state.time = platform_getCurrentTime();
#endif
    state.v_bat = platform_getVbat();
    state.charge = battery_getCharge(state.v_bat);
    state.rssi = -127.0f;
    volume_init(&volume, platform_getVolumeLevel());
    state.volume = volume.level;

    state.channel_index = 0; // Set default channel index (it is 0-based)
    state.bank_enabled = false;
    state.rtxStatus = RTX_OFF;
    state.emergency = false;
    state.pttDisable = false;
    state.step_index = 4; // Default frequency step 12.5kHz

    // Force brightness field to be in range 0 - 100
    if (state.settings.brightness > 100) {
        state.settings.brightness = 100;
    }

    // Settings saved before the transmit timeout existed carry any value
    if (state.settings.tx_timeout > TX_TIMEOUT_MAX)
        state.settings.tx_timeout = TX_TIMEOUT_DEFAULT;

    // Settings saved before P25 trunking existed carry any value
    if (state.settings.p25_trunk > P25_TRUNK_MAX) {
        state.settings.p25_trunk = default_settings.p25_trunk;
        state.settings.p25_net_time_off = default_settings.p25_net_time_off;
    }

    // Nor did they have the private call settings: their spare bits are set
    if ((state.settings.call_hang < CALL_HANG_MIN)
        || (state.settings.call_hang > CALL_HANG_MAX)
        || (state.settings._call_reserved != 0)) {
        state.settings.call_hang = CALL_HANG_DEFAULT;
        state.settings.call_answer_off = 0;
        state.settings._call_reserved = 0;
    }
    sanitizeText(state.settings.dstar_suffix,
                 sizeof(state.settings.dstar_suffix),
                 default_settings.dstar_suffix);
    sanitizeText(state.settings.dstar_ur, sizeof(state.settings.dstar_ur),
                 default_settings.dstar_ur);
    sanitizeText(state.settings.dstar_rpt1, sizeof(state.settings.dstar_rpt1),
                 default_settings.dstar_rpt1);
    sanitizeText(state.settings.dstar_rpt2, sizeof(state.settings.dstar_rpt2),
                 default_settings.dstar_rpt2);
    sanitizeText(state.settings.dstar_message,
                 sizeof(state.settings.dstar_message),
                 default_settings.dstar_message);

    /*
     * A P25 talkgroup is 16 bits and never 0, a P25 unit ID at most
     * 9,999,999 (TIA-102.BAAD-B 6.1.1.1, page 24): fall back to the defaults
     * for values an older firmware let through.
     */
    if ((state.settings.p25_dstId == 0)
        || (state.settings.p25_dstId > P25_TALKGROUP_MAX)) {
        state.settings.p25_dstId = default_settings.p25_dstId;
    }

    if (state.settings.p25_srcId > P25_UNIT_ID_MAX)
        state.settings.p25_srcId = default_settings.p25_srcId;

    // The emergency state is off at power-on
    state.settings.p25_emergency = 0;

#ifdef CONFIG_DUAL_RX
    // The second tuner starts as a VFO on the default channel, both
    // receiving; a target that stores it loads it over this
    state.alt.channel = cps_getDefaultChannel();
    state.alt.vfo_channel = state.alt.channel;
    state.alt.channel_index = 0;
    state.alt.bank = 0;
    state.alt.tuner_mode = VFO;
    state.alt.bank_enabled = false;
    state.rssiAlt = -127;
    state.selected = 0;
    state.dualRx = true;
#endif

    debouncer_init(&settingsDb, &state.settings, sizeof(settings_t));
    debouncer_init(&vfoDb, &state.channel, sizeof(channel_t));
}

void state_terminate()
{
    // Never store a brightness of 0 to avoid booting with a black screen
    if (state.settings.brightness == 0) {
        state.settings.brightness = 5;
    }

    settings_save(&state.settings);
    vfo_save(&state.channel);
    pthread_mutex_destroy(&state_mutex);
}

void state_task()
{
    // Update radio state once every 100ms
    if ((getTick() - lastUpdate) < STATE_UPDATE_TICK_MS)
        return;

    lastUpdate = getTick();

    pthread_mutex_lock(&state_mutex);

    /*
     * Low-pass filtering with a time constant of 10s when updated at 1Hz
     * Original computation: state.v_bat = 0.02*vbat + 0.98*state.v_bat
     * Peak error is 18mV when input voltage is 49mV.
     *
     * NOTE: GD77 and DM-1801 already have an hardware low-pass filter on the
     * vbat pin. Adding also the digital one seems to cause more troubles than
     * benefits.
     */
    uint16_t vbat = platform_getVbat();
#if defined(PLATFORM_GD77) || defined(PLATFORM_DM1801)
    state.v_bat = vbat;
#else
    state.v_bat -= (state.v_bat * 2) / 100;
    state.v_bat += (vbat * 2) / 100;
#endif

    /*
     * Update the volume level from the knob, averaged and with hysteresis so
     * that the level does not jitter when the knob is not being moved. The
     * knob is not read while transmitting: on some radios the TX current
     * draw and RF pickup shift the reading of a knob nobody is touching.
     */
    if (rtx_getStatus()->opStatus != TX) {
        volume_update(&volume, platform_getVolumeLevel());
        state.volume = volume.level;
    }

    state.charge = battery_getCharge(state.v_bat);
    state.rssi = rtx_getRssi();
#ifdef CONFIG_DUAL_RX
    state.rssiAlt = rtx_getRssiAlt();
#endif

#ifdef CONFIG_RTC
    state.time = platform_getCurrentTime();
#endif

#ifndef CONFIG_PEER_RADIO
    // A radio without a screen has no UI to wake: its UIs take the state
    ui_pushEvent(EVENT_STATUS, 0);
#endif

    pthread_mutex_unlock(&state_mutex);

    updatePersistentStorage();
}

void state_resetSettingsAndVfo()
{
    state.settings = default_settings;
    state.aprs = aprsSettings_default;
    state.channel = cps_getDefaultChannel();
    state.vfo_channel = state.channel;
}

#ifdef CONFIG_DUAL_RX
void state_swapTuner(state_t *st)
{
    struct tunerAlt sel = {
        .channel = st->channel,
        .vfo_channel = st->vfo_channel,
        .channel_index = st->channel_index,
        .bank = st->bank,
        .tuner_mode = st->tuner_mode,
        .bank_enabled = st->bank_enabled,
    };

    st->channel = st->alt.channel;
    st->vfo_channel = st->alt.vfo_channel;
    st->channel_index = st->alt.channel_index;
    st->bank = st->alt.bank;
    st->tuner_mode = st->alt.tuner_mode;
    st->bank_enabled = st->alt.bank_enabled;
    st->alt = sel;

    const rssi_t rssi = st->rssi;
    st->rssi = st->rssiAlt;
    st->rssiAlt = rssi;
    st->selected ^= 1u;
}
#endif

void state_rtxConfig(rtxStatus_t *cfg)
{
    cfg->opMode = state.channel.mode;
    cfg->bandwidth = state.channel.bandwidth;
    cfg->rxFrequency = state.channel.rx_frequency;
    cfg->txFrequency = state.channel.tx_frequency;
    cfg->txPower = state.channel.power;
    cfg->sqlLevel = state.channel.sqlLevel;
    cfg->txTimeout = state.settings.tx_timeout * TX_TIMEOUT_STEP_S;
    cfg->rxToneEn = state.channel.fm.rxToneEn;
    cfg->rxTone = ctcss_tone[state.channel.fm.rxTone];
    cfg->txToneEn = state.channel.fm.txToneEn;
    cfg->txTone = ctcss_tone[state.channel.fm.txTone];
    cfg->toneEn = state.tone_enabled;

    // Hard channel TX lockout: rx-only channels block all transmission.
    // PTT gate: additionally blocked when the UI is outside VFO/MEM screens.
    cfg->txDisable = state.channel.rx_only;
    cfg->pttDisable = state.channel.rx_only || state.pttDisable;

    // M17 CAN, source and destination addresses
    cfg->m17_can = state.channel.m17_can;
    cfg->canRxEn = state.settings.m17_can_rx;
    strncpy(cfg->source_address, state.settings.callsign, 10);
    strncpy(cfg->destination_address, state.channel.m17_dest, 10);

    // DMR identity and channel
    cfg->dmrId = state.settings.dmr_id;
    cfg->dmrTalkgroup = state.settings.dmr_talkgroup;
    cfg->dmrColorCode = state.settings.dmr_colorcode;
    cfg->dmrTimeslot = state.settings.dmr_timeslot;
    cfg->dmrRxPromisc = state.settings.dmr_rx_promisc;
    cfg->dmrPrivateCall = state.settings.dmr_private_call;
    cfg->dmrTalkerAlias = !state.settings.dmr_alias_off;

    // P25 NAC, IDs and options
    cfg->p25Nac = state.settings.p25_nac;
    cfg->p25SrcId = state.settings.p25_srcId;
    cfg->p25DstId = state.settings.p25_dstId;
    cfg->p25DstCheck = state.settings.p25_dst_check;
    cfg->p25Emergency = state.settings.p25_emergency;
    cfg->p25Trunking = state.settings.p25_trunk;
    cfg->p25Mod = state.settings.p25_mod;

#ifdef CONFIG_DSTAR
    // D-STAR routing and message
    strncpy(cfg->dstarSuffix, state.settings.dstar_suffix,
            sizeof(cfg->dstarSuffix));
    strncpy(cfg->dstarUr, state.settings.dstar_ur, sizeof(cfg->dstarUr));
    strncpy(cfg->dstarRpt1, state.settings.dstar_rpt1, sizeof(cfg->dstarRpt1));
    strncpy(cfg->dstarRpt2, state.settings.dstar_rpt2, sizeof(cfg->dstarRpt2));
    strncpy(cfg->dstarMessage, state.settings.dstar_message,
            sizeof(cfg->dstarMessage));
#endif

#ifdef CONFIG_M17_REFLECTOR
    // The M17 reflector to link to, if any
    cfg->reflModule = state.settings.m17_refl_module;
    if (state.settings.m17_refl_enabled)
        strncpy(cfg->reflHost, state.settings.m17_refl_host,
                sizeof(cfg->reflHost) - 1);
    else
        cfg->reflHost[0] = '\0';
#endif
}

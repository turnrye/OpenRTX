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
#include "core/volume.h"
#include "core/crc.h"
#include "core/vfo.h"
#include "rtx/rtx.h"
#include "hwconfig.h"
#include "interfaces/platform.h"
#include "interfaces/nvmem.h"
#include "interfaces/delays.h"

#define STATE_UPDATE_TICK_MS 100
#define NVM_WRITE_DEBOUNCE_MS 3000
#define NVM_WRITE_DEBOUNCE_TICKS (NVM_WRITE_DEBOUNCE_MS / STATE_UPDATE_TICK_MS)

struct debouncer {
    uint16_t timeout;
    uint16_t crc;
};

state_t state;
pthread_mutex_t state_mutex;
static long long int lastUpdate = 0;
static struct volumeFilter volume;
static struct debouncer settingsDb;
static struct debouncer vfoDb;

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
        db->timeout = NVM_WRITE_DEBOUNCE_TICKS;
    } else if (db->timeout > 0) {
        db->timeout -= 1;
        return (db->timeout == 0);
    }

    return false;
}

/*
 * The VFO to store: in memory mode state.channel holds the memory channel, and
 * the VFO waits in state.vfo_channel.
 */
static const channel_t *vfoToStore()
{
    if (state.tuner_mode == VFO)
        return &state.channel;

    return &state.vfo_channel;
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

    // A write to the nonvolatile memory can stall the system: never during a
    // transmission
    if (rtx_getStatus()->opStatus == TX)
        return;

    pthread_mutex_lock(&state_mutex);
    settings = state.settings;
    vfo = *vfoToStore();
    pthread_mutex_unlock(&state_mutex);

    // Both are updated at every call, to keep their timeouts running
    bool save = debouncer_update(&settingsDb, &settings, sizeof(settings));
    save |= debouncer_update(&vfoDb, &vfo, sizeof(vfo));
    if (!save)
        return;

    // Each save skips the data which did not change. On failure, try again
    // after another debounce time
    if ((settings_save(&settings) < 0) || (vfo_save(&vfo) < 0)) {
        settingsDb.timeout = NVM_WRITE_DEBOUNCE_TICKS;
        vfoDb.timeout = NVM_WRITE_DEBOUNCE_TICKS;
    }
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

    settingsRead = nvm_readSettings(&oldSettings);
    vfoRead = nvm_readVfoChannelData(&oldVfo);

    /*
     * Load settings from new location first with a fallback to the old one.
     * TODO: remove in OpenRTX v0.6.x
     */
    if (settings_load(&state.settings) < 0) {
        state.settings = default_settings;
        if (settingsRead == 0)
            migrateSettings(&state.settings, &oldSettings);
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
    memset(&state.call, 0, sizeof(state.call));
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
     * for values an older firmware let through, such as the unit ID of a
     * unit-to-unit call, now made in a private call session.
     */
    if ((state.settings.p25_dstId == 0)
        || (state.settings.p25_dstId > P25_TALKGROUP_MAX)) {
        state.settings.p25_dstId = default_settings.p25_dstId;
    }

    if (state.settings.p25_srcId > P25_UNIT_ID_MAX)
        state.settings.p25_srcId = default_settings.p25_srcId;

    // The reserved P25 modulation values fall back to C4FM
    if (state.settings.p25_mod > P25_MOD_MAX)
        state.settings.p25_mod = default_settings.p25_mod;

#ifdef CONFIG_TETRA
    // Settings saved before TETRA existed carry any value
    if ((state.settings.tetra_issi > TETRA_SSI_MAX)
        || (state.settings.tetra_dstId == 0)
        || (state.settings.tetra_dstId > TETRA_SSI_MAX)
        || (state.settings.tetra_mcc > TETRA_MCC_MAX)
        || (state.settings.tetra_mnc > TETRA_MNC_MAX)
        || (state.settings.tetra_mcc == 0)) {
        state.settings.tetra_issi = default_settings.tetra_issi;
        state.settings.tetra_dstId = default_settings.tetra_dstId;
        state.settings.tetra_mcc = default_settings.tetra_mcc;
        state.settings.tetra_mnc = default_settings.tetra_mnc;
        state.settings.tetra_direct = default_settings.tetra_direct;
        state.settings.tetra_private_call = 0;
        state.settings.tetra_rx_all = default_settings.tetra_rx_all;
    }
    // An entry of the scan list that is no group is an empty one
    for (size_t i = 0; i < TETRA_SCAN_MAX; i++) {
        if (state.settings.tetra_scan[i] > TETRA_SSI_MAX)
            state.settings.tetra_scan[i] = 0;
    }
#endif

    /*
     * The P25 emergency state lasts until the user clears it
     * (TIA-102.BAAD-B 6.2.1.3); powering off clears it too, so a radio is
     * never switched on into emergency calls.
     */
    state.settings.p25_emergency = 0;

    debouncer_init(&settingsDb, &state.settings, sizeof(state.settings));
    debouncer_init(&vfoDb, &state.channel, sizeof(channel_t));
}

void state_terminate()
{
    // Never store a brightness of 0 to avoid booting with a black screen
    if (state.settings.brightness == 0) {
        state.settings.brightness = 5;
    }

    settings_save(&state.settings);
    vfo_save(vfoToStore());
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

#ifdef CONFIG_RTC
    state.time = platform_getCurrentTime();
#endif

    ui_pushEvent(EVENT_STATUS, 0);

    pthread_mutex_unlock(&state_mutex);

    updatePersistentStorage();
}

void state_resetSettingsAndVfo()
{
    state.settings = default_settings;
    state.channel = cps_getDefaultChannel();
    state.vfo_channel = state.channel;
}

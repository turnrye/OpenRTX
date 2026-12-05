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

static void updatePersistentStorage()
{
    settings_t settings;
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

    // The write skips the data which did not change. On failure, try again
    // after another debounce time
    if (nvm_writeSettingsAndVfo(&settings, &vfo) < 0) {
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
    pthread_mutex_init(&state_mutex, NULL);

    /*
     * Try loading settings from nonvolatile memory and default to sane values
     * in case of failure.
     */
    if (nvm_readSettings(&state.settings) < 0) {
        state.settings = default_settings;
    }

    /*
     * Try loading VFO configuration from nonvolatile memory and default to sane
     * values in case of failure.
     */
    if (nvm_readVfoChannelData(&state.channel) < 0) {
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
        || (state.settings.p25_dstId > settings_p25DstMax(&state.settings))) {
        state.settings.p25_dstId = default_settings.p25_dstId;
    }

    if (state.settings.p25_srcId > P25_UNIT_ID_MAX)
        state.settings.p25_srcId = default_settings.p25_srcId;

    /*
     * The P25 emergency state lasts until the user clears it
     * (TIA-102.BAAD-B 6.2.1.3); powering off clears it too, so a radio is
     * never switched on into emergency calls.
     */
    state.settings.p25_emergency = 0;

    debouncer_init(&settingsDb, &state.settings, sizeof(settings_t));
    debouncer_init(&vfoDb, &state.channel, sizeof(channel_t));
}

void state_terminate()
{
    // Never store a brightness of 0 to avoid booting with a black screen
    if (state.settings.brightness == 0) {
        state.settings.brightness = 5;
    }

    nvm_writeSettingsAndVfo(&state.settings, vfoToStore());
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

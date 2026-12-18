/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef STATE_H
#define STATE_H

#include "core/datatypes.h"
#include "core/settings.h"
#include "core/aprs_settings.h"
#include <pthread.h>
#include <stdbool.h>
#include "core/cps.h"
#include "core/gps.h"
#include "rtx/rtx.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifdef CONFIG_DUAL_RX
/**
 * The tuner not selected on a radio with two receivers: what the selected
 * one keeps in the state's own fields. Selecting the other tuner swaps them,
 * so everything that acts on the selected tuner keeps using those fields.
 */
struct tunerAlt {
    channel_t channel;      ///< Its current channel
    channel_t vfo_channel;  ///< Its VFO
    uint16_t channel_index; ///< Its channel in memory mode
    uint16_t bank;          ///< Its bank
    uint8_t tuner_mode;     ///< VFO or memory
    bool bank_enabled;      ///< Its channel is from a bank
};
#endif

/**
 * Part of this structure has been commented because the corresponding
 * functionality is not yet implemented.
 * Uncomment once the related feature is ready
 */
typedef struct {
    uint8_t devStatus;
    datetime_t time;
    uint16_t v_bat;
    uint8_t charge;
    rssi_t rssi;
    uint8_t volume;

    uint8_t tuner_mode;

    uint16_t channel_index;
    channel_t channel;
    channel_t vfo_channel;
    bool bank_enabled;
    uint16_t bank;
    uint8_t rtxStatus;
    bool tone_enabled;

    bool emergency;
    struct settings settings;
    struct aprsSettings aprs; ///< The APRS station's settings
    gps_t gps_data;
    bool gps_set_time;
    bool gpsDetected;
    bool backup_eflash;
    bool restore_eflash;
    bool pttDisable;
    uint8_t step_index;
#ifdef CONFIG_DUAL_RX
    struct tunerAlt alt; ///< The tuner not selected
    rssi_t rssiAlt;      ///< Its RSSI
    uint8_t selected;    ///< Receiver of the selected tuner, 0 or 1
    bool dualRx;         ///< The tuner not selected receives too
#endif
} state_t;

extern const uint32_t freq_steps[];
extern const size_t n_freq_steps;

enum TunerMode {
    VFO = 0,
    CH,
    SCAN,
    CHSCAN,
};

enum RtxStatus {
    RTX_OFF = 0,
    RTX_RX,
    RTX_TX,
};

enum DeviceStatus {
    PWROFF = 0,
    STARTUP,
    RUNNING,
    DATATRANSFER,
    SHUTDOWN,
};

extern state_t state;
extern pthread_mutex_t state_mutex;

/**
 * Initialise radio state mutex and radio state variable, reading the
 * informations from device drivers.
 */
void state_init();

/**
 * Terminate the radio state saving persistent settings to flash and destroy
 * the state mutex.
 */
void state_terminate();

/**
 * Update radio state fetching data from device drivers.
 */
void state_task();

/**
 * Reset the fields of radio state containing user settings and VFO channel.
 */
void state_resetSettingsAndVfo();

/**
 * Fill the configuration half of an rtx status from the state: the channel,
 * the tone, the PTT gate, the M17 settings and the reflector. The fields the
 * rtx reports are left as they are. The caller holds what guards the status.
 *
 * @param cfg: filled with the configuration.
 */
void state_rtxConfig(rtxStatus_t *cfg);

#ifdef CONFIG_DUAL_RX
/**
 * Select the other tuner: the selected tuner's fields and the other's trade
 * places, and the selected receiver changes. The caller holds the state.
 *
 * On a radio split over processors only the radio swaps; a UI proposes the
 * change of `selected` and gets the swapped tuners back.
 *
 * @param st: the state to swap in.
 */
void state_swapTuner(state_t *st);
#endif

#ifdef __cplusplus
} // extern "C"
#endif

#endif /* STATE_H */

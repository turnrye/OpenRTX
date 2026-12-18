/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/aprs_beacon.h"
#include "core/aprs_msg.h"
#include "core/aprs_station.h"
#include "core/aprs_traffic.h"
#include "core/messages.h"
#include "core/state.h"
#include "core/stations.h"
#include "interfaces/delays.h"
#include "protocols/APRS/symbols.h"
#include "rtx/rtx.h"
#include <errno.h>

/** How long after a change the settings are saved, ms */
#define SAVE_DELAY_MS 3000
/** How often a load or a save the target could not do yet is retried, ms */
#define RETRY_MS 1000

static struct beaconState beacon;
static uint32_t lastBeaconSec;
static bool beaconStarted;
static bool loaded;
static bool saveDue;
static long long saveAt;
static long long retryAt;

/* Targets without a store of their own keep the settings in RAM */
__attribute__((weak)) int aprsStation_load(void)
{
    return -ENOENT;
}

__attribute__((weak)) int aprsStation_save(void)
{
    return 0;
}

void aprsStation_init(void)
{
    messages_registerSource(&aprs_msg_ops);
    aprsTraffic_init();
    stations_init();
    beacon_reset(&beacon);
    beaconStarted = false;
}

uint8_t aprsStation_inboxMode(uint8_t mode)
{
    if (mode == OPMODE_APRS)
        return mode;

#ifdef CONFIG_DUAL_RX
    // The data band: the other tuner, receiving beside the selected one
    if (state.dualRx && (state.alt.channel.mode == OPMODE_APRS))
        return OPMODE_APRS;
#endif

    return mode;
}

bool aprsStation_position(int32_t *lat, int32_t *lon)
{
    int32_t la, lo;

    if (state.aprs.beaconFixed) {
        la = state.aprs.fixedLat;
        lo = state.aprs.fixedLon;
        if ((la == 0) && (lo == 0))
            return false;
    } else {
        // A fix the receiver stopped confirming is no position
        const gps_t *g = &state.gps_data;
        const uint32_t age = (uint32_t)getTick() - g->fix_tick;
        if (!state.settings.gps_enabled || (g->fix_tick == 0)
            || (g->fix_quality == FIX_QUALITY_NO_FIX)
            || (g->fix_quality == FIX_QUALITY_ESTIMATED)
            || (age >= BEACON_FIX_MAX_AGE_MS))
            return false;
        la = g->latitude;
        lo = g->longitude;
    }

    if (lat != NULL)
        *lat = la;
    if (lon != NULL)
        *lon = lo;
    return true;
}

/**
 * The beacon's turn: its configuration and the position, from the state.
 * The scheduler decides whether anything goes out.
 */
static void beaconService(uint32_t nowSec)
{
    static char call[12];

    if (!beaconStarted) {
        beacon_reset(&beacon);
        beaconStarted = true;
        lastBeaconSec = nowSec;
        return;
    }

    if (nowSec == lastBeaconSec)
        return;
    lastBeaconSec = nowSec;

    const struct aprsSettings *a = &state.aprs;
    aprsSettings_address(state.settings.callsign, a->ssid, call, sizeof(call));

    struct aprsBeaconParams params;
    params.sched.method = (enum beaconMethod)a->beaconMethod;
    params.sched.minInterval = a->beaconInterval;
    params.sched.maxInterval = a->beaconMaxInterval;
    params.sched.errThreshold = a->beaconErrThreshold;
    params.callsign = call;
    params.path = a->path;
    params.symbolTable = a->symTable;
    params.symbolCode = a->symCode;
    params.comment = a->comment;
    params.sendCourseSpeed = a->beaconCourseSpeed;
    params.sendAltitude = a->beaconAltitude;
    params.carrier = OPMODE_APRS;
    params.m17Callsign = state.settings.callsign;

    struct beaconFix fix;
    fix.valid = aprsStation_position(&fix.latitude, &fix.longitude);
    if (a->beaconFixed) {
        // A fixed position has no course, speed or altitude to report, and
        // "/A=000000" would claim sea level
        params.sendCourseSpeed = false;
        params.sendAltitude = false;
        fix.course = 0;
        fix.speed = 0;
        fix.altitude = 0;
    } else {
        fix.course = (uint16_t)state.gps_data.tmg_true;
        fix.speed = state.gps_data.speed;
        fix.altitude = state.gps_data.altitude;
    }

    aprsBeacon_tick(&params, &fix, &beacon, nowSec);
}

size_t aprsStation_suggest(void (*add)(void *ctx, const char *call,
                                       const char *label),
                           void *ctx)
{
    size_t n = 0;

    for (size_t i = 0; i < stations_count(); i++) {
        const struct station *s = stations_get(i);
        if ((s->kind == STATION_KIND_OBJECT) || (s->kind == STATION_KIND_ITEM))
            continue;

        const char *label = s->text;
        if ((s->valid & STATION_HAS_SYMBOL) != 0) {
            const int sym = aprsSymbolFind(s->symTable, s->symCode);
            if (sym >= 0)
                label = aprsSymbols[sym].name;
        }
        add(ctx, s->call, label);
        n++;
    }

    return n;
}

void aprsStation_beaconNow(void)
{
    aprsBeacon_requestNow();
}

void aprsStation_settingsChanged(void)
{
    saveDue = true;
    saveAt = getTick() + SAVE_DELAY_MS;
}

void aprsStation_task(long long nowMs)
{
    // The stored settings, once the target can tell
    if (!loaded && (nowMs >= retryAt)) {
        const int ret = aprsStation_load();
        if (ret == -EAGAIN)
            retryAt = nowMs + RETRY_MS;
        else
            loaded = true;
    }

    if (saveDue && loaded && (nowMs >= saveAt)) {
        if (aprsStation_save() == -EAGAIN) {
            saveAt = nowMs + RETRY_MS;
        } else {
            saveDue = false;
        }
    }

    // Beacons go out on the selected tuner, in APRS mode; the schedule
    // starts over when it comes back to it
    if (state.channel.mode == OPMODE_APRS)
        beaconService((uint32_t)(nowMs / 1000));
    else
        beaconStarted = false;
}

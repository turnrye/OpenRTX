/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "hwconfig.h"
#include <pthread.h>
#include "core/ui.h"
#include "core/state.h"
#include "core/threads.h"
#include "core/graphics.h"
#include "interfaces/platform.h"
#include "interfaces/delays.h"
#include "interfaces/radio.h"
#include "core/event.h"
#include "rtx/rtx.h"
#include <stdlib.h>
#include <string.h>
#include "core/utils.h"
#include "core/input.h"
#include "core/backup.h"
#include "core/cat/cat.h"
#include "core/gps.h"
#include "core/voicePrompts.h"
#include "core/messages.h"
#include "core/stations.h"
#include "core/m17_stations.h"
#include "core/dmr_stations.h"
#if defined(CONFIG_DSTAR)
#include "core/dstar_stations.h"
#endif
#include "core/tetra_stations.h"
#include "protocols/M17/MessageSource.h"
#include "protocols/DMR/MessageSource.h"
#include "protocols/P25/MessageSource.h"
#include "protocols/TETRA/MessageSource.h"
#include "core/beeps.h"
#include "core/dmr_debug.h"

#if defined(PLATFORM_TTWRPLUS)
#include "pmu.h"
#endif

/* Mutex for concurrent access to RTX state variable */
pthread_mutex_t rtx_mutex;

/* RTX sync asked from outside the UI, guarded by state_mutex */
static bool rtxSyncRequested = false;

#if defined(CONFIG_RTC) && defined(CONFIG_P25)
/* The clock has been set from the network time of a P25 trunked system */
static bool p25TimeSet = false;
#endif

void threads_requestRtxSync()
{
    rtxSyncRequested = true;
}

#if defined(CONFIG_RTC) && defined(CONFIG_P25)
/**
 * \internal Set the clock once from the network time a P25 control channel
 * broadcasts, and again once the setting is turned back on. The rtx thread
 * writes the time: read it twice to tell it did not change meanwhile.
 */
static void syncP25Time()
{
    if (state.settings.p25_net_time_off) {
        p25TimeSet = false;
        return;
    }

    const rtxStatus_t *status = rtx_getStatus();
    if (p25TimeSet || (status->opMode != OPMODE_P25)
        || (status->p25Trunk.timeValid == 0))
        return;

    const uint8_t seq = status->p25Trunk.timeSeq;
    const datetime_t time = status->p25Trunk.time;
    if (seq != status->p25Trunk.timeSeq)
        return;

    platform_setTime(time);
    p25TimeSet = true;
}
#endif

/**
 * \internal Thread managing user input and UI
 */
void *ui_threadFunc(void *arg)
{
    (void) arg;

    kbd_msg_t   kbd_msg;
    rtxStatus_t rtx_cfg = { 0 };
    bool        sync_rtx = true;
    long long   time     = 0;

    #if defined(CONFIG_MESSAGES)
    messages_init();
    #endif

    #if defined(CONFIG_M17_SMS)
    messages_registerSource(&m17_sms_src);
    #endif

    #if defined(CONFIG_DMR_TEXT)
    messages_registerSource(&dmr_text_src);
    #endif

    #if defined(CONFIG_P25_SMS)
    messages_registerSource(&p25_sms_src);
    #endif

    #if defined(CONFIG_TETRA) && defined(CONFIG_MESSAGES)
    messages_registerSource(&tetra_sds_src);
    #endif

    #if defined(CONFIG_STATIONS)
    // Without memory for it the station list just stays empty
    stations_init();
    #endif

    // Load initial state
    ui_saveState();

    // Keep the splash screen for one second before drawing the UI screen
    sleepFor(1u, 0u);
    ui_updateGUI();

    while(state.devStatus != SHUTDOWN)
    {
        time = getTick();

        bool newKey = input_scanKeyboard(&kbd_msg);

        pthread_mutex_lock(&state_mutex);   // Lock r/w access to radio state
        if(newKey)
            ui_pushEvent(EVENT_KBD, kbd_msg.value);
        ui_updateFSM(&sync_rtx);            // Update UI FSM
        ui_saveState();                     // Save local state copy

        if(rtxSyncRequested)                // Sync asked from outside the UI
        {
            sync_rtx         = true;
            rtxSyncRequested = false;
        }

        pthread_mutex_unlock(&state_mutex); // Unlock r/w access to radio state

        vp_tick();                           // continue playing voice prompts in progress if any.

        #if defined(CONFIG_MESSAGES)
        if(messages_task(state.channel.mode) > 0)
            vp_beep(BEEP_NEW_MESSAGE, LONG_BEEP);
        #endif

        #if defined(CONFIG_CAT)
        cat_messagesService();
        #endif

        #if defined(CONFIG_M17) && defined(CONFIG_STATIONS)
        m17Stations_update(rtx_getStatus(), (uint32_t)(time / 1000));
        #endif

        #if defined(CONFIG_DMR) && defined(CONFIG_STATIONS)
        dmrStations_update(rtx_getStatus(), (uint32_t)(time / 1000));
        #endif

        #if defined(CONFIG_DSTAR) && defined(CONFIG_STATIONS)
        dstarStations_update(rtx_getStatus(), (uint32_t)(time / 1000));
        #endif

        #if defined(CONFIG_TETRA) && defined(CONFIG_STATIONS)
        tetraStations_update(rtx_getStatus(), (uint32_t)(time / 1000));
        #endif

        #if defined(CONFIG_CAT_DEBUG) && defined(CONFIG_STATIONS)
        cat_debugStationsService();
        #endif

        // If synchronization needed take mutex and update RTX configuration
        if(sync_rtx)
        {
            pthread_mutex_lock(&rtx_mutex);
            rtx_cfg.opMode      = state.channel.mode;
            rtx_cfg.bandwidth   = state.channel.bandwidth;
            rtx_cfg.rxFrequency = state.channel.rx_frequency;
            rtx_cfg.txFrequency = state.channel.tx_frequency;
            rtx_cfg.txPower     = state.channel.power;
            rtx_cfg.sqlLevel    = state.channel.sqlLevel;
            rtx_cfg.txTimeout   = state.settings.tx_timeout
                                * TX_TIMEOUT_STEP_S;
            rtx_cfg.rxToneEn    = state.channel.fm.rxToneEn;
            rtx_cfg.rxTone      = ctcss_tone[state.channel.fm.rxTone];
            rtx_cfg.txToneEn    = state.channel.fm.txToneEn;
            rtx_cfg.txTone      = ctcss_tone[state.channel.fm.txTone];
            rtx_cfg.toneEn      = state.tone_enabled;

            // Hard channel TX lockout: rx-only channels block all transmission.
            // PTT gate: additionally blocked when the UI is outside VFO/MEM screens.
            rtx_cfg.txDisable  = state.channel.rx_only;
            rtx_cfg.pttDisable = state.channel.rx_only || state.pttDisable;

            // Copy new M17 CAN, source and destination addresses
            rtx_cfg.m17_can = state.channel.m17_can;
            rtx_cfg.canRxEn = state.settings.m17_can_rx;
            strncpy(rtx_cfg.source_address,      state.settings.callsign, 10);
            strncpy(rtx_cfg.destination_address, state.channel.m17_dest, 10);

            // Copy new DMR configuration
            rtx_cfg.dmrId        = state.settings.dmr_id;
            rtx_cfg.dmrTalkgroup = state.settings.dmr_talkgroup;
            rtx_cfg.dmrColorCode = state.settings.dmr_colorcode;
            rtx_cfg.dmrTimeslot  = state.settings.dmr_timeslot;
            rtx_cfg.dmrRxPromisc = state.settings.dmr_rx_promisc;
            rtx_cfg.dmrPrivateCall = state.settings.dmr_private_call;
            rtx_cfg.dmrTalkerAlias = !state.settings.dmr_alias_off;

            // Copy new P25 NAC, IDs and options
            rtx_cfg.p25Nac      = state.settings.p25_nac;
            rtx_cfg.p25SrcId    = state.settings.p25_srcId;
            rtx_cfg.p25DstId    = state.settings.p25_dstId;
            rtx_cfg.p25DstCheck = state.settings.p25_dst_check;
            rtx_cfg.p25Emergency = state.settings.p25_emergency;
            rtx_cfg.p25Trunking = state.settings.p25_trunk;
            rtx_cfg.p25Mod = state.settings.p25_mod;

            // The private call session of the mode the radio is on
            rtx_cfg.callActive = callSession_active(&state.call)
                              && (state.call.mode == state.channel.mode);
            strncpy(rtx_cfg.callPeer, state.call.peer, CALL_PEER_LEN);

            // Copy new D-STAR routing and message
            #if defined(CONFIG_DSTAR)
            strncpy(rtx_cfg.dstarSuffix,  state.settings.dstar_suffix,
                    sizeof(rtx_cfg.dstarSuffix));
            strncpy(rtx_cfg.dstarUr,      state.settings.dstar_ur,
                    sizeof(rtx_cfg.dstarUr));
            strncpy(rtx_cfg.dstarRpt1,    state.settings.dstar_rpt1,
                    sizeof(rtx_cfg.dstarRpt1));
            strncpy(rtx_cfg.dstarRpt2,    state.settings.dstar_rpt2,
                    sizeof(rtx_cfg.dstarRpt2));
            strncpy(rtx_cfg.dstarMessage, state.settings.dstar_message,
                    sizeof(rtx_cfg.dstarMessage));
            #endif

#ifdef CONFIG_TETRA
            // Copy new TETRA identities and options
            rtx_cfg.tetraIssi        = state.settings.tetra_issi;
            rtx_cfg.tetraDstId       = state.settings.tetra_dstId;
            rtx_cfg.tetraMcc         = state.settings.tetra_mcc;
            rtx_cfg.tetraMnc         = state.settings.tetra_mnc;
            rtx_cfg.tetraDirect      = state.settings.tetra_direct;
            rtx_cfg.tetraPrivateCall = state.settings.tetra_private_call;
            rtx_cfg.tetraRxAll       = state.settings.tetra_rx_all;
            memcpy(rtx_cfg.tetraScan, state.settings.tetra_scan,
                   sizeof(rtx_cfg.tetraScan));
#endif

            pthread_mutex_unlock(&rtx_mutex);

            rtx_configure(&rtx_cfg);
            sync_rtx = false;
        }

        #if defined(CONFIG_RTC) && defined(CONFIG_P25)
        syncP25Time();
        #endif

        // Update UI and render on screen, if necessary
        ui_updateGUI();

        // 40Hz update rate for keyboard and UI
        time += 25;
        sleepUntil(time);
    }

    ui_terminate();
    gfx_terminate();

    #if defined(CONFIG_MESSAGES)
    messages_terminate();
    #endif

    #if defined(CONFIG_STATIONS)
    stations_terminate();
    #endif

    return NULL;
}

/**
 * \internal Thread managing the device and update the global state variable.
 */
void *main_thread(void *arg)
{
    (void) arg;

    long long time = 0;

    #if defined(CONFIG_GPS)
    const struct gpsDevice *gps = platform_initGps();
    if(gps != NULL)
        state.gpsDetected = true;
    #endif

    #if defined(CONFIG_DMR)
    dmrDebug_init();
    #endif

    // A CAT device that fails to start reports why and leaves CAT off
    #if defined(CONFIG_CAT)
    cat_init(&cat_chardev);
    #endif

    while(state.devStatus != SHUTDOWN)
    {
        time = getTick();

        #if defined(PLATFORM_TTWRPLUS)
        pmu_handleIRQ();
        #endif

        // Check if power off is requested
        pthread_mutex_lock(&state_mutex);
        if(platform_pwrButtonStatus() == false)
            state.devStatus = SHUTDOWN;
        pthread_mutex_unlock(&state_mutex);

        // Run GPS task
        #if defined(CONFIG_GPS)
        gps_task(gps);
        #endif

        // Run CAT task
        #if defined(CONFIG_CAT)
        cat_task(time);
        #endif

        // Run state update task
        state_task();

        // Flush the DMR debug tap towards the host
        #if defined(CONFIG_DMR)
        dmrDebug_task();
        #endif

        // Run this loop once every 5ms
        time += 5;
        sleepUntil(time);
    }

    return NULL;
}

/**
 * \internal Thread for RTX management.
 */
void *rtx_threadFunc(void *arg)
{
    (void) arg;

    while(state.devStatus == RUNNING)
    {
        rtx_task();

        #if defined(CONFIG_CAT_DEBUG)
        cat_debugService();
        #endif
    }

    rtx_terminate();

    return NULL;
}

/**
 * \internal This function creates all the system tasks and mutexes.
 */
void create_threads()
{
    // Create RTX state mutex
    pthread_mutex_init(&rtx_mutex, NULL);

    // The UI thread configures the rtx from its first loop, so initialise the
    // rtx before any thread starts
    rtx_init(&rtx_mutex);

    // Create rtx radio thread
    pthread_attr_t rtx_attr;
    pthread_attr_init(&rtx_attr);

    #ifndef __ZEPHYR__
    pthread_attr_setstacksize(&rtx_attr, RTX_THREAD_STKSIZE);
    #else
    void *rtx_thread_stack = malloc(RTX_THREAD_STKSIZE * sizeof(uint8_t));
    pthread_attr_setstack(&rtx_attr, rtx_thread_stack, RTX_THREAD_STKSIZE);
    #endif

    #ifdef _MIOSIX
    // Max priority for RTX thread when running with miosix rtos
    struct sched_param param;
    param.sched_priority = THREAD_PRIO_HIGH;
    pthread_attr_setschedparam(&rtx_attr, &param);
    #elif defined(PLATFORM_C62)
    // The UI and codec threads run at the default POSIX priority, the lowest
    // Zephyr preemptive one, and do not preempt each other. Run the RTX
    // thread above them, so that a screen refresh or a vocoder frame cannot
    // delay the baseband it feeds in real time (still below the C62 audio
    // worker). In Zephyr's POSIX layer a higher number is a higher priority.
    struct sched_param param;
    param.sched_priority = 5;
    pthread_attr_setschedparam(&rtx_attr, &param);
    #endif

    pthread_t rtx_thread;
    pthread_create(&rtx_thread, &rtx_attr, rtx_threadFunc, NULL);

    // Create UI thread
    pthread_attr_t ui_attr;
    pthread_attr_init(&ui_attr);

    #ifndef __ZEPHYR__
    pthread_attr_setstacksize(&ui_attr, UI_THREAD_STKSIZE);
    #else
    void *ui_thread_stack = malloc(UI_THREAD_STKSIZE * sizeof(uint8_t));
    pthread_attr_setstack(&ui_attr, ui_thread_stack, UI_THREAD_STKSIZE);
    #endif

    pthread_t ui_thread;
    pthread_create(&ui_thread, &ui_attr, ui_threadFunc, NULL);
}

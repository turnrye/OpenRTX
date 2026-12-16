/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <jni.h>
#include "android/android_host.h"

#define CHARGE_FULL 100 ///< Battery charge of a full battery, in percent

static uint8_t batteryCharge = CHARGE_FULL; ///< Last reported charge

uint8_t androidHost_getBatteryCharge(void)
{
    return __atomic_load_n(&batteryCharge, __ATOMIC_ACQUIRE);
}

/**
 * Take the charge of the phone's battery, called by OpenRTXActivity on the
 * Android main thread whenever it changes.
 *
 * @param env: JNI environment.
 * @param cls: calling class.
 * @param percent: charge in percent.
 */
JNIEXPORT void JNICALL Java_org_openrtx_emulator_OpenRTXActivity_nativeBattery(
    JNIEnv *env, jclass cls, jint percent)
{
    (void)env;
    (void)cls;

    if (percent < 0)
        percent = 0;
    else if (percent > CHARGE_FULL)
        percent = CHARGE_FULL;

    __atomic_store_n(&batteryCharge, (uint8_t)percent, __ATOMIC_RELEASE);
}

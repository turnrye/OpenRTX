/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <jni.h>
#include <android/keycodes.h>
#include "android/android_keys.h"
#include "emulator/sdl_engine.h"

static keyboard_t heldKeys;    ///< Radio keys of the held hardware keys
static keyboard_t latchedKeys; ///< Keys pressed since the last read
static bool pttHeld;           ///< The hardware PTT key is held

keyboard_t androidKeys_getKeys(void)
{
    /* A key let go before it was read is still seen as pressed, once. */
    return __atomic_load_n(&heldKeys, __ATOMIC_ACQUIRE)
         | __atomic_exchange_n(&latchedKeys, 0, __ATOMIC_ACQ_REL);
}

bool androidKeys_getPtt(void)
{
    return __atomic_load_n(&pttHeld, __ATOMIC_ACQUIRE);
}

/**
 * Take a press or release of a hardware key of the phone, called by
 * OpenRTXActivity on the Android main thread.
 *
 * @param env: JNI environment.
 * @param cls: calling class.
 * @param keyCode: Android key code.
 * @param down: true for a press, false for a release.
 */
JNIEXPORT void JNICALL Java_org_openrtx_emulator_OpenRTXActivity_nativeHardKey(
    JNIEnv *env, jclass cls, jint keyCode, jboolean down)
{
    (void)env;
    (void)cls;

    keyboard_t key = 0;
    switch (keyCode) {
        case AKEYCODE_VOLUME_UP:
        case AKEYCODE_CAMERA:
            __atomic_store_n(&pttHeld, down != JNI_FALSE, __ATOMIC_RELEASE);
            return;

        case AKEYCODE_VOLUME_DOWN:
            key = KEY_MONI;
            break;

        case AKEYCODE_BACK:
            // The back gesture of the phone starts as a touch on the screen
            // that Android then takes away without ever lifting it
            if (down != JNI_FALSE)
                sdlEngine_cancelTouch();
            key = KEY_ESC;
            break;

        default:
            return;
    }

    if (down != JNI_FALSE) {
        __atomic_fetch_or(&heldKeys, key, __ATOMIC_ACQ_REL);
        __atomic_fetch_or(&latchedKeys, key, __ATOMIC_ACQ_REL);
    } else {
        __atomic_fetch_and(&heldKeys, ~key, __ATOMIC_ACQ_REL);
    }
}

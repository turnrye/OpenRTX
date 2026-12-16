/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <jni.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <SDL2/SDL.h>
#include "core/gps.h"

/*
 * GPS driver of the Android build: the phone's GNSS receiver. Android hands
 * out the NMEA sentences of the receiver as they come, which OpenRTXActivity
 * passes on while the receiver is enabled.
 */

#define NMEA_QUEUE_LEN 32 ///< Sentences kept until the GPS task reads them
#define NMEA_MAX_LEN 128  ///< Longest sentence kept, with its NUL

static pthread_mutex_t queueLock = PTHREAD_MUTEX_INITIALIZER;
static char queue[NMEA_QUEUE_LEN][NMEA_MAX_LEN]; ///< Sentences, a ring
static uint8_t queueRd;                          ///< Next sentence to read
static uint8_t queueCount;                       ///< Sentences waiting

/**
 * Take an NMEA sentence from the phone's receiver, called by OpenRTXActivity
 * on the Android main thread. With the queue full the oldest one is dropped.
 *
 * @param env: JNI environment.
 * @param cls: calling class.
 * @param sentence: the sentence.
 */
JNIEXPORT void JNICALL Java_org_openrtx_emulator_OpenRTXActivity_nativeNmea(
    JNIEnv *env, jclass cls, jstring sentence)
{
    (void)cls;

    const char *text = (*env)->GetStringUTFChars(env, sentence, NULL);
    if (text == NULL)
        return;

    if (strlen(text) < NMEA_MAX_LEN) {
        pthread_mutex_lock(&queueLock);
        if (queueCount == NMEA_QUEUE_LEN) {
            queueRd = (uint8_t)((queueRd + 1) % NMEA_QUEUE_LEN);
            queueCount--;
        }
        strcpy(queue[(queueRd + queueCount) % NMEA_QUEUE_LEN], text);
        queueCount++;
        pthread_mutex_unlock(&queueLock);
    }

    (*env)->ReleaseStringUTFChars(env, sentence, text);
}

/**
 * Turn the phone's receiver on or off through OpenRTXActivity.
 *
 * @param on: true to turn it on.
 */
static void setReceiver(bool on)
{
    JNIEnv *env = (JNIEnv *)SDL_AndroidGetJNIEnv();
    jobject activity = (jobject)SDL_AndroidGetActivity();
    if ((env == NULL) || (activity == NULL))
        return;

    jclass cls = (*env)->GetObjectClass(env, activity);
    jmethodID method = (*env)->GetStaticMethodID(env, cls, "setGpsEnabled",
                                                 "(Z)V");
    if (method != NULL)
        (*env)->CallStaticVoidMethod(env, cls, method,
                                     on ? JNI_TRUE : JNI_FALSE);

    (*env)->DeleteLocalRef(env, cls);
    (*env)->DeleteLocalRef(env, activity);
}

static void enable(void *priv)
{
    (void)priv;

    setReceiver(true);
}

static void disable(void *priv)
{
    (void)priv;

    setReceiver(false);

    pthread_mutex_lock(&queueLock);
    queueCount = 0;
    pthread_mutex_unlock(&queueLock);
}

static int getNmeaSentence(void *priv, char *buf, const size_t bufSize)
{
    (void)priv;

    int len = 0;

    pthread_mutex_lock(&queueLock);
    if (queueCount > 0) {
        const char *sentence = queue[queueRd];
        const size_t n = strlen(sentence);

        /* A sentence too long for the caller is dropped. */
        if (n < bufSize) {
            memcpy(buf, sentence, n + 1);
            len = (int)n;
        }
        queueRd = (uint8_t)((queueRd + 1) % NMEA_QUEUE_LEN);
        queueCount--;
    }
    pthread_mutex_unlock(&queueLock);

    return len;
}

const struct gpsDevice gps = {
    .enable = enable,
    .disable = disable,
    .getSentence = getNmeaSentence,
};

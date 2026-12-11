/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/cat/CatCall.hpp"
#include "interfaces/delays.h"
#include <cerrno>

CatCall::CatCall() :
    state(State::IDLE), function(nullptr), context(nullptr), result(0)
{
    pthread_mutex_init(&mutex, nullptr);
}

CatCall::~CatCall()
{
    pthread_mutex_destroy(&mutex);
}

int CatCall::run(int (*fn)(void *ctx), void *ctx, const unsigned int timeoutMs)
{
    pthread_mutex_lock(&mutex);
    function = fn;
    context = ctx;
    state = State::QUEUED;
    pthread_mutex_unlock(&mutex);

    for (unsigned int waited = 0;; waited++) {
        pthread_mutex_lock(&mutex);
        State status = state;
        bool timeout = (status == State::QUEUED) && (waited >= timeoutMs);
        if ((status == State::DONE) || timeout)
            state = State::IDLE;

        int ret = result;
        pthread_mutex_unlock(&mutex);

        // A call already running is waited for, as it uses ctx
        if (status == State::DONE)
            return ret;

        if (timeout)
            return -ETIMEDOUT;

        sleepFor(0, 1);
    }
}

void CatCall::service()
{
    // Nothing queued, the common case: no lock on the serving thread
    if (state != State::QUEUED)
        return;

    pthread_mutex_lock(&mutex);
    bool queued = (state == State::QUEUED);
    if (queued)
        state = State::RUNNING;

    pthread_mutex_unlock(&mutex);

    if (queued == false)
        return;

    int ret = function(context);

    pthread_mutex_lock(&mutex);
    result = ret;
    state = State::DONE;
    pthread_mutex_unlock(&mutex);
}

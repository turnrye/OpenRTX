/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CATCALL_H
#define CATCALL_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <atomic>
#include <pthread.h>

/**
 * A call the thread running CAT hands to another thread, which runs it from
 * its own loop: the RTX thread for the radio chips, the UI thread for the
 * message inbox. One call at a time, as CAT executes one command at a time.
 */
class CatCall
{
public:
    /**
     * Constructor.
     */
    CatCall();

    /**
     * Destructor.
     */
    ~CatCall();

    /**
     * Hand a function to the serving thread and wait for it.
     *
     * @param fn: function to run.
     * @param ctx: parameter of fn.
     * @param timeoutMs: longest wait for the thread to take the call.
     * @return what fn returned, or -ETIMEDOUT if the thread did not take it.
     */
    int run(int (*fn)(void *ctx), void *ctx, const unsigned int timeoutMs);

    /**
     * Hand a function to the serving thread, as run().
     *
     * @param fn: function or lambda taking no parameters and returning an int.
     * @param timeoutMs: longest wait for the thread to take the call.
     * @return what fn returned, or -ETIMEDOUT if the thread did not take it.
     */
    template <typename Function>
    int run(Function fn, const unsigned int timeoutMs)
    {
        auto call = [](void *ctx) { return (*static_cast<Function *>(ctx))(); };

        return run(call, &fn, timeoutMs);
    }

    /**
     * Run the queued call, if any. Called periodically by the serving thread.
     */
    void service();

private:
    /**
     * State of the call.
     */
    enum class State {
        IDLE,    ///< No call.
        QUEUED,  ///< Waiting for the serving thread.
        RUNNING, ///< Running on the serving thread.
        DONE,    ///< Returned, result in result.
    };

    std::atomic<State> state;   ///< State of the call.
    int (*function)(void *ctx); ///< Function to run.
    void *context;              ///< Parameter of function.
    int result;                 ///< What function returned.
    pthread_mutex_t mutex;      ///< Protects the members above.
};

#endif // CATCALL_H

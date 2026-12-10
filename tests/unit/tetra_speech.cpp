/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>
#include <SDL2/SDL.h>

#include <array>
#include <chrono>
#include <thread>

#include "protocols/TETRA/Speech.hpp"

using TETRA::Speech;

static constexpr int WAIT_MS = 2000;   ///< Longest wait for the queue.
static constexpr int HOLD_MS = 500;    ///< Time a held frame stays queued.
static constexpr size_t CALL_TAIL = 3; ///< Frames left when a call ends.

/**
 * Wait for the queue of the decoder to empty.
 *
 * @param speech: decoder.
 * @param ms: longest wait, milliseconds.
 * @return true if the queue emptied in time.
 */
static bool waitQueueEmpty(Speech &speech, const int ms)
{
    for (int i = 0; i < ms; i++) {
        if (speech.queueEmpty())
            return true;

        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    return false;
}

/**
 * Push frames of silence to the decoder.
 *
 * @param speech: decoder.
 * @param frames: number of frames.
 */
static void pushFrames(Speech &speech, const size_t frames)
{
    const std::array<uint8_t, Speech::FRAME_BITS> bits = {};

    for (size_t i = 0; i < frames; i++)
        REQUIRE(speech.pushFrame(bits.data(), false));
}

TEST_CASE("TETRA speech plays the tail of a call that ended", "[tetra][speech]")
{
    // The speaker is an SDL stream: the dummy driver plays it in real time
    SDL_setenv("SDL_AUDIODRIVER", "dummy", 1);
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO) == 0);

    pathId path = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_RX);
    REQUIRE(path > 0);

    Speech speech;
    REQUIRE(speech.startDecode(path));

    SECTION("Fewer frames than the prebuffer wait for more of the call")
    {
        pushFrames(speech, CALL_TAIL);
        REQUIRE_FALSE(waitQueueEmpty(speech, HOLD_MS));
    }

    SECTION("The end of the call plays what waits")
    {
        pushFrames(speech, CALL_TAIL);
        speech.finish();
        REQUIRE(waitQueueEmpty(speech, WAIT_MS));
    }

    SECTION("Nothing is concealed after the end of the call")
    {
        pushFrames(speech, CALL_TAIL);
        speech.finish();
        REQUIRE(waitQueueEmpty(speech, WAIT_MS));
        std::this_thread::sleep_for(std::chrono::milliseconds(HOLD_MS));
        REQUIRE(speech.getStats().played == CALL_TAIL);
        REQUIRE(speech.getStats().concealed == 0);
    }

    SECTION("The next call prebuffers again")
    {
        pushFrames(speech, CALL_TAIL);
        speech.finish();
        REQUIRE(waitQueueEmpty(speech, WAIT_MS));

        // Past the frames concealed after the last one, the decoder is quiet
        std::this_thread::sleep_for(std::chrono::milliseconds(HOLD_MS));
        pushFrames(speech, 1);
        REQUIRE_FALSE(waitQueueEmpty(speech, HOLD_MS));
    }

    speech.stop();
    audioPath_release(path);
}

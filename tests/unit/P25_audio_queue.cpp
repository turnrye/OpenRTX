/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>
#include <SDL2/SDL.h>
#include <chrono>
#include <thread>
#include "core/vocoder.h"
#include "protocols/P25/modem/Vocoder.hpp"

/**
 * Wait for the codec queue of a path to empty.
 *
 * @param path: audio path of the decoding operation.
 * @return true if the queue emptied within two seconds.
 */
static bool waitQueueEmpty(const pathId path)
{
    for (int i = 0; i < 2000; i++) {
        if (vocoder_queueEmpty(path))
            return true;

        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    return false;
}

TEST_CASE("P25 codec queue empties as the decoded frames play", "[p25][codec]")
{
    // The speaker is an SDL stream: the dummy driver plays it in real time
    SDL_setenv("SDL_AUDIODRIVER", "dummy", 1);
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO) == 0);

    REQUIRE(vocoder_init(&P25::imbe_ops) == 0);
    pathId path = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_RX);
    REQUIRE(path > 0);

    // Empty before anything runs, and for a path that is not ours
    REQUIRE(vocoder_queueEmpty(path));
    REQUIRE(vocoder_queueEmpty(path + 1));

    REQUIRE(vocoder_startDecode(path) == 0);

    // Push past the queue size, so the decoder is paced by playback.
    // Frames are the standard encoded-silence pattern.
    const uint8_t frame[P25::Vocoder::FRAME_BYTES] = { 0x04, 0x0C, 0xFD, 0x7B,
                                                       0xFB, 0x7D, 0xF2, 0x7B,
                                                       0x3D, 0x9E, 0x45 };
    for (int i = 0; i < VOCODER_QUEUE_DEPTH; i++)
        REQUIRE(vocoder_pushFrame(frame, false, 100) == 0);

    REQUIRE_FALSE(vocoder_queueEmpty(path));
    REQUIRE(waitQueueEmpty(path));

    // Stopped codec reports an empty queue again
    vocoder_stop(path);
    REQUIRE(vocoder_queueEmpty(path));

    audioPath_release(path);
    vocoder_terminate();
}

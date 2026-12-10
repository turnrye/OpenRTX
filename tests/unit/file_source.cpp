/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <cstdlib>
#include <unistd.h>

#include "file_source.h"

/*
 * The emulator's baseband comes from a file source, started and stopped
 * with every receive session. A stopped source must start again: the
 * stream slot it holds is free only once it is not running, and the
 * emulator has three.
 */
TEST_CASE("File source restarts after every stop", "[audio][linux]")
{
    char path[] = "/tmp/file_source_testXXXXXX";
    const int fd = mkstemp(path);
    REQUIRE(fd >= 0);
    const int16_t samples[64] = {};
    REQUIRE(write(fd, samples, sizeof(samples)) == sizeof(samples));
    close(fd);

    stream_sample_t buffer[32];
    struct streamCtx ctx = {};
    ctx.buffer = buffer;
    ctx.bufSize = 32;
    ctx.bufMode = BUF_CIRC_DOUBLE;
    ctx.sampleRate = 24000;

    const struct audioDriver *drv = &file_source_audio_driver;
    for (int session = 0; session < 6; session++) {
        REQUIRE(drv->start(0, path, &ctx) == 0);
        stream_sample_t *data;
        REQUIRE(drv->data(&ctx, &data) == 16);

        if ((session % 2) == 0)
            drv->stop(&ctx);
        else
            drv->terminate(&ctx);

        REQUIRE(ctx.running == 0);
    }

    unlink(path);
}

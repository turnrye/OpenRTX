/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * CAT debug commands reading the station list, for bench tests that check
 * what each carrier fed it:
 *
 * - ZZSL: how many stations the list holds;
 * - ZZSL<n>: station n, newest first, n echoed in two digits: the carrier it was last heard on, the
 *   carriers it was heard on as a mask of (1 << carrier), the fields holding
 *   a value as enum stationValid bits, the seconds since it was last heard,
 *   up to FFFF, its latitude and longitude and its callsign;
 * - ZZST<n> <c>: chunk c of the text of station n, 16 bytes a chunk, in
 *   hexadecimal UTF-8, after its length; '-' for a chunk past its end.
 *
 * Numbers are hexadecimal, as in every debug answer; the coordinates are in
 * millionths of a degree, as 32-bit two's complement values, as in ZZRG. The
 * list belongs to the UI thread, so every command runs there.
 */

#include "hwconfig.h"
#include "core/cat/cat.h"
#include "core/cat/debug.hpp"

#ifdef CONFIG_STATIONS

#include "core/cat/CatCall.hpp"
#include "core/stations.h"
#include "interfaces/delays.h"
#include <algorithm>
#include <cerrno>
#include <cstring>

// Longest wait for the UI thread to take a call, in milliseconds
static constexpr unsigned int UI_TIMEOUT_MS = 500;

// Bytes of text in one ZZST answer
static constexpr size_t TEXT_CHUNK = 16;

// Chunks the longest text takes
static constexpr size_t TEXT_CHUNKS = (STATION_TEXT_LEN - 1 + TEXT_CHUNK - 1)
                                    / TEXT_CHUNK;

// Longest age sent, in seconds
static constexpr uint32_t AGE_MAX = 0xFFFF;

// Hexadecimal digits of a station index, of the coordinates, of the age and
// of the flags
static constexpr size_t INDEX_DIGITS = 2;
static constexpr size_t COORD_DIGITS = 8;
static constexpr size_t AGE_DIGITS = 4;
static constexpr size_t VALID_DIGITS = 2;

static CatCall uiCall;

/**
 * Copy a station out of the list, on the UI thread.
 *
 * @param index: position in the list, newest first.
 * @param rec: copy taken.
 * @param age: seconds since it was last heard.
 * @return 0 on success, -ENOENT past the end of the list, or -ETIMEDOUT.
 */
static int copyStation(const uint32_t index, struct station &rec, uint32_t &age)
{
    return uiCall.run(
        [index, &rec, &age]() {
            const struct station *s = stations_get(index);
            if (s == nullptr)
                return -ENOENT;

            rec = *s;
            age = static_cast<uint32_t>(getTick() / 1000) - s->lastHeard;
            return 0;
        },
        UI_TIMEOUT_MS);
}

/**
 * ZZSL: the number of stations, or station n.
 *
 * @param req: request, with or without n.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugStation(const CatRequest &req, CatAnswer &answer)
{
    uint32_t index;
    int count = cat_debugParseHex(req, &index, 1);
    if (count < 0)
        return count;

    if (count == 0) {
        size_t n = 0;
        int ret = uiCall.run(
            [&n]() {
                n = stations_count();
                return 0;
            },
            UI_TIMEOUT_MS);
        if (ret < 0)
            return ret;

        answer.append("ZZSL ", 5);
        answer.appendNumber(n, INDEX_DIGITS, 16);
        return 0;
    }

    struct station rec;
    uint32_t age;
    int ret = copyStation(index, rec, age);
    if (ret < 0)
        return ret;

    answer.append("ZZSL", 4);
    answer.appendNumber(index, INDEX_DIGITS, 16);
    answer.append(' ');
    answer.appendNumber(rec.carrier, 1, 16);
    answer.append(' ');
    answer.appendNumber(rec.carriers, 1, 16);
    answer.append(' ');
    answer.appendNumber(rec.valid, VALID_DIGITS, 16);
    answer.append(' ');
    answer.appendNumber(std::min(age, AGE_MAX), AGE_DIGITS, 16);
    answer.append(' ');
    answer.appendNumber(static_cast<uint32_t>(rec.latitude), COORD_DIGITS, 16);
    answer.append(' ');
    answer.appendNumber(static_cast<uint32_t>(rec.longitude), COORD_DIGITS, 16);
    answer.append(' ');
    answer.append(rec.call, strnlen(rec.call, sizeof(rec.call) - 1));
    return 0;
}

/**
 * ZZST: a chunk of the text of a station.
 *
 * @param req: request, the station and the chunk.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugStationText(const CatRequest &req, CatAnswer &answer)
{
    uint32_t values[2];
    int count = cat_debugParseHex(req, values, 2);
    if ((count != 2) || (values[1] >= TEXT_CHUNKS))
        return -EINVAL;

    struct station rec;
    uint32_t age;
    int ret = copyStation(values[0], rec, age);
    if (ret < 0)
        return ret;

    const size_t len = strnlen(rec.text, sizeof(rec.text) - 1);
    const size_t start = values[1] * TEXT_CHUNK;

    answer.append("ZZST", 4);
    answer.appendNumber(values[0], INDEX_DIGITS, 16);
    answer.append(' ');
    answer.appendNumber(values[1], 1, 16);
    answer.append(' ');
    answer.appendNumber(len, 2, 16);
    answer.append(' ');
    if (start >= len) {
        answer.append('-');
        return 0;
    }

    const size_t end = std::min(start + TEXT_CHUNK, len);
    for (size_t i = start; i < end; i++)
        answer.appendNumber(static_cast<uint8_t>(rec.text[i]), 2, 16);

    return 0;
}

static CatDebugCommand stationCommands[] = {
    { { 'S', 'L' }, catDebugStation, nullptr },
    { { 'S', 'T' }, catDebugStationText, nullptr },
};

void cat_debugStationsInit()
{
    for (auto &cmd : stationCommands)
        cat_debugRegister(cmd);
}

void cat_debugStationsService()
{
    uiCall.service();
}

#endif // CONFIG_STATIONS

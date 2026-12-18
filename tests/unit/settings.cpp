/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdlib>
#include <cstring>

extern "C" {
#include "core/crc.h"
#include "core/nvmem_access.h"
#include "core/settings.h"
#include "interfaces/nvmem.h"
}

static constexpr uint32_t SETTINGS_MAGIC = 0x584E504F;
static constexpr uint32_t DEV = 0;
static constexpr uint32_t PART_A = 2;
static constexpr uint32_t PART_B = 3;

/* Layout of a settings store in NVM, as written by settings.c */
struct storeHeader {
    uint32_t magic;
    uint16_t length;
    uint16_t counter;
    uint16_t crc;
} __attribute__((packed));

struct settingsStore {
    struct storeHeader header;
    struct settings settings;
} __attribute__((packed));

static uint16_t storeCrc(struct settingsStore store, size_t len)
{
    store.header.crc = 0;
    return crc_ccitt(&store, len);
}

/**
 * Start from blank settings partitions on the emulator's NVM file.
 */
static void clearStores()
{
    setenv("XDG_STATE_HOME", "/tmp/openrtx_settings_test", 1);
    nvm_init();

    struct settingsStore blank = {};
    REQUIRE(nvm_write(DEV, PART_A, 0, &blank, sizeof(blank)) == 0);
    REQUIRE(nvm_write(DEV, PART_B, 0, &blank, sizeof(blank)) == 0);
    settings_init(DEV, PART_A, DEV, PART_B);
}

/**
 * Read back the store holding the settings: the one with the magic number.
 */
static struct settingsStore readStore(uint32_t *part)
{
    struct settingsStore store = {};

    for (uint32_t p : { PART_A, PART_B }) {
        REQUIRE(nvm_read(DEV, p, 0, &store, sizeof(store)) == 0);
        if (store.header.magic == SETTINGS_MAGIC) {
            *part = p;
            return store;
        }
    }

    FAIL("no settings store written");
    return store;
}

TEST_CASE("Settings CRC covers the whole store", "[settings]")
{
    clearStores();

    struct settings s = default_settings;
    strcpy(s.callsign, "AB1CDEFGHIJ");
    s.gps_enabled = 1;
    REQUIRE(settings_save(&s) == 0);

    /* Corrupt the last byte of the settings */
    uint32_t part = 0;
    struct settingsStore store = readStore(&part);
    reinterpret_cast<uint8_t *>(&store)[sizeof(store) - 1] ^= 0x80;
    REQUIRE(nvm_write(DEV, part, 0, &store, sizeof(store)) == 0);

    settings_init(DEV, PART_A, DEV, PART_B);
    struct settings loaded;
    REQUIRE(settings_load(&loaded) != 0);
    REQUIRE(memcmp(&loaded, &default_settings, sizeof(loaded)) == 0);
    nvm_terminate();
}

TEST_CASE("Settings stored with the old CRC are kept and rewritten",
          "[settings]")
{
    clearStores();

    /* The old CRC covered only header.length bytes from the header */
    struct settingsStore old = {};
    old.header.magic = SETTINGS_MAGIC;
    old.header.length = sizeof(struct settings);
    old.header.counter = 5;
    old.settings = default_settings;
    strcpy(old.settings.callsign, "AB1CDEFGHIJ");
    old.settings.gps_enabled = 1;
    old.header.crc = storeCrc(old, sizeof(struct settings));
    REQUIRE(nvm_write(DEV, PART_A, 0, &old, sizeof(old)) == 0);

    settings_init(DEV, PART_A, DEV, PART_B);
    struct settings loaded;
    REQUIRE(settings_load(&loaded) == 0);
    REQUIRE(memcmp(&loaded, &old.settings, sizeof(loaded)) == 0);

    /* The next save rewrites them with the CRC over the whole store */
    REQUIRE(settings_save(&loaded) == 0);
    struct settingsStore store = {};
    REQUIRE(nvm_read(DEV, PART_A, 0, &store, sizeof(store)) == 0);
    REQUIRE(store.header.counter == 6);
    REQUIRE(store.header.crc == storeCrc(store, sizeof(store)));
    REQUIRE(memcmp(&store.settings, &old.settings, sizeof(loaded)) == 0);
    nvm_terminate();
}

TEST_CASE("Settings stored before the digital modes load with their defaults",
          "[settings]")
{
    clearStores();

    /* A store of the settings up to the first digital mode field */
    const size_t oldLen = offsetof(struct settings, dmr_id);
    struct settingsStore old = {};
    old.header.magic = SETTINGS_MAGIC;
    old.header.length = oldLen;
    old.header.counter = 3;
    old.settings = default_settings;
    strcpy(old.settings.callsign, "AB1CDE");
    memset(reinterpret_cast<uint8_t *>(&old.settings) + oldLen, 0xFF,
           sizeof(struct settings) - oldLen);
    old.header.crc = storeCrc(old, sizeof(struct storeHeader) + oldLen);
    REQUIRE(nvm_write(DEV, PART_A, 0, &old, sizeof(old)) == 0);

    settings_init(DEV, PART_A, DEV, PART_B);
    struct settings loaded;
    REQUIRE(settings_load(&loaded) == 0);
    REQUIRE(strcmp(loaded.callsign, "AB1CDE") == 0);
    REQUIRE(loaded.dmr_id == default_settings.dmr_id);
    REQUIRE(loaded.dmr_talkgroup == default_settings.dmr_talkgroup);
    REQUIRE(loaded.p25_nac == default_settings.p25_nac);
    REQUIRE(loaded.tx_timeout == default_settings.tx_timeout);
    REQUIRE(strcmp(loaded.dstar_ur, default_settings.dstar_ur) == 0);
    REQUIRE(strcmp(loaded.dstar_rpt1, default_settings.dstar_rpt1) == 0);
    nvm_terminate();
}

TEST_CASE("Digital mode settings survive a save and a load", "[settings]")
{
    clearStores();

    struct settings s = default_settings;
    s.dmr_id = 3100001;
    s.dmr_talkgroup = 91;
    s.dmr_colorcode = 7;
    s.dmr_timeslot = 0;
    s.p25_srcId = 1234567;
    s.p25_dstId = 10100;
    s.p25_nac = 0x3A1;
    s.tx_timeout = 4;
    strcpy(s.dstar_suffix, "5100");
    strcpy(s.dstar_ur, "CQCQCQ");
    strcpy(s.dstar_rpt1, "W1AW   B");
    strcpy(s.dstar_rpt2, "W1AW   G");
    strcpy(s.dstar_message, "Hello from OpenRTX");
    REQUIRE(settings_save(&s) == 0);

    settings_init(DEV, PART_A, DEV, PART_B);
    struct settings loaded;
    REQUIRE(settings_load(&loaded) == 0);
    REQUIRE(memcmp(&loaded, &s, sizeof(loaded)) == 0);
    nvm_terminate();
}

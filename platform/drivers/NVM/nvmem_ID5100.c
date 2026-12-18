/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/nvmem_access.h"
#include "core/settings.h"
#include "core/utils.h"
#include "core/vfo.h"
#include "interfaces/nvmem.h"
#include "store.h"
#include <errno.h>

/*
 * The ID-5100 main unit's settings and VFO: the store's radio area in the
 * M24M02, 512 bytes, laid out as the Linux emulator's state file. Nothing is
 * written there until the store is initialised (console eeinit): until then
 * the settings and the VFO are the defaults, kept in RAM.
 */

static int areaRead(const struct nvmDevice *dev, uint32_t offset, void *data,
                    size_t len)
{
    (void)dev;
    return store_radioRead(offset, data, len);
}

static int areaWrite(const struct nvmDevice *dev, uint32_t offset,
                     const void *data, size_t len)
{
    (void)dev;
    return store_radioWrite(offset, data, len);
}

static const struct nvmOps areaOps = {
    .read = areaRead,
    .write = areaWrite,
    .erase = NULL,
    .sync = NULL,
};

static const struct nvmInfo areaInfo = {
    .write_size = 1,
    .erase_size = 1,
    .erase_cycles = 0xFFFFFFFF,
    .device_info = NVM_EEPROM | NVM_WRITE,
};

static const struct nvmDevice areaDev = {
    .priv = NULL,
    .ops = &areaOps,
    .info = &areaInfo,
};

// A copy of the settings must fit its 128-byte partition: the settings
// grow at their end, and the tuners' record after the VFO cannot move
_Static_assert(SETTINGS_STORE_SIZE <= 128, "settings outgrew the radio area");

static const struct nvmPartition areaParts[] = {
    NVM_PART_DEFINE(0x000, 176), // VFO, in slices (170 bytes)
    NVM_PART_DEFINE(0x100, 128), // Settings, copy A
    NVM_PART_DEFINE(0x180, 128), // Settings, copy B
    NVM_PART_DEFINE(0x0B0, 80),  // The tuners (tuner_store.c)
};

static const struct nvmDescriptor areaDesc = {
    .name = "M24M02 radio area",
    .dev = &areaDev,
    .baseAddr = 0,
    .size = STORE_RADIO_AREA_SIZE,
    .nbPart = ARRAY_SIZE(areaParts),
    .partitions = areaParts,
};

const struct nvmTable nvmTab = {
    .areas = &areaDesc,
    .nbAreas = 1,
};

void nvm_init()
{
    // Partitions count from 1: the VFO is the first, the settings follow
    settings_init(0, 2, 0, 3);
    vfo_init(0, 1);
}

void nvm_terminate()
{
}

void nvm_readCalibData(void *buf)
{
    (void)buf;
}

void nvm_readHwInfo(hwInfo_t *info)
{
    (void)info;
}

/* Nothing to migrate from: the main unit never had the legacy layout */
int nvm_readVfoChannelData(channel_t *channel)
{
    (void)channel;
    return -1;
}

int nvm_readSettings(settings_t *settings)
{
    (void)settings;
    return -1;
}

int nvm_writeSettings(const settings_t *settings)
{
    (void)settings;
    return -1;
}

int nvm_writeSettingsAndVfo(const settings_t *settings, const channel_t *vfo)
{
    (void)settings;
    (void)vfo;
    return -1;
}

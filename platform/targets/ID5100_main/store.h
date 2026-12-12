/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef STORE_H
#define STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Settings and codeplug of the ID-5100, kept in the main unit's M24M02 for
 * the head (link messages SETTINGS_GET/PUT, CPS_READ/WRITE). Portable C: the
 * EEPROM is reached through the two functions given to store_init(). The
 * main CPU is big-endian, so every field is packed byte by byte and records
 * are stored as the bytes the head sent.
 *
 * OpenRTX area, 0x00000-0x2FFFF. The top 64 KB, with Icom's calibration at
 * 0x3FB80, is never written:
 *
 * | Address         | Content                                      |
 * |-----------------|----------------------------------------------|
 * | 0x00000/0x00100 | header, two slots                            |
 * | 0x00200/0x00300 | settings, two slots                          |
 * | 0x00400-0x203FF | 1024 channels, 128-byte slots (94 used)      |
 * | 0x20400-0x283FF | 512 contacts, 64-byte slots (39 used)        |
 * | 0x28400-0x2FFFF | 62 banks, 512-byte slots                     |
 *
 * A slot is `tag[4], seq u32, len u16, data[len], crc16` (CRC-16/CCITT-FALSE
 * over tag..data), all in one EEPROM page; the valid slot with the higher seq
 * wins and the next write goes to the other one, so a write cut by a power
 * loss leaves the previous copy. Header tag "ORTX", data `layout u16,
 * ch_count u16, ct_count u16, b_count u16`; settings tag "ORTS", data as the
 * head sent it.
 *
 * Without a valid header (blank or stock EEPROM) nothing is written: settings
 * are held in RAM, the codeplug is empty and store_format() (console eeinit)
 * must be run first.
 */

#define STORE_AREA_END 0x30000u
#define STORE_LAYOUT 1u
#define STORE_CH_MAX 1024u
#define STORE_CT_MAX 512u
#define STORE_B_MAX 62u

/** EEPROM access, 0 on success, negative errno code on failure. */
struct storeIo {
    int (*read)(uint32_t addr, uint8_t *buf, size_t n);
    int (*write)(uint32_t addr, const uint8_t *buf, size_t n);
};

/**
 * Scan the EEPROM for the OpenRTX area. RAM settings are dropped.
 *
 * @param io: EEPROM access.
 */
void store_init(const struct storeIo *io);

/**
 * Scan again after the EEPROM changed under the store (console eerestore).
 * Settings held in RAM are kept if the area is still not initialised.
 */
void store_reload();

/**
 * @return enum link_store_state.
 */
uint8_t store_state();

/**
 * @return codeplug generation, bumped on every change.
 */
uint16_t store_gen();

/**
 * Write an empty OpenRTX area: header with no records, and the settings held
 * in RAM, if any. Only the console's eeinit calls it, after a backup.
 *
 * @return 0 on success, negative errno code on failure.
 */
int store_format();

/**
 * Build a SETTINGS body.
 *
 * @param body: output, 2 + LINK_SETTINGS_MAX bytes.
 * @return body length.
 */
size_t store_settingsGet(uint8_t *body);

/**
 * Store the settings sent by a SETTINGS_PUT.
 *
 * @param data: settings bytes.
 * @param n: length.
 * @return enum link_status; LINK_ST_NOT_INIT means held in RAM only.
 */
uint8_t store_settingsPut(const uint8_t *data, size_t n);

/**
 * Build a CPS_RECORD body.
 *
 * @param kind: record kind.
 * @param index: record index.
 * @param body: output, LINK_STORE_RESULT_LEN + LINK_CPS_BANK_MAX_LEN bytes.
 * @return body length.
 */
size_t store_cpsRead(uint8_t kind, uint16_t index, uint8_t *body);

/**
 * Write a record sent by a CPS_WRITE: an index below the count replaces
 * that record, the index equal to the count appends one. LINK_CPS_INFO takes
 * new counts, each at most the current one (truncation).
 *
 * @param kind: record kind.
 * @param index: record index.
 * @param rec: record bytes.
 * @param n: record length.
 * @return enum link_status.
 */
uint8_t store_cpsWrite(uint8_t kind, uint16_t index, const uint8_t *rec,
                       size_t n);

#ifdef __cplusplus
}
#endif

#endif /* STORE_H */

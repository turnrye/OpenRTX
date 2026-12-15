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
 * the head (link messages NVM_READ/WRITE, CPS_READ/WRITE). Portable C: the
 * EEPROM is reached through the two functions given to store_init(). The
 * main CPU is big-endian, so every field is packed byte by byte; the head's
 * NVM area and its records are stored as the bytes the head sent.
 *
 * OpenRTX area, 0x00000-0x2FFFF. The top 64 KB, with Icom's calibration at
 * 0x3FB80, is never written:
 *
 * | Address         | Content                                       |
 * |-----------------|-----------------------------------------------|
 * | 0x00000/0x00100 | header, two slots                             |
 * | 0x000FF         | power state: 0 after a power-off by the key   |
 * | 0x00200-0x003FF | the head's NVM area (settings and VFO), 512 B |
 * | 0x00400-0x283FF | 1024 channels, 160-byte slots (158 used)      |
 * | 0x28400-0x2ABFF | 256 contacts, 40-byte slots (39 used)         |
 * | 0x2AC00-0x2FFFF | 42 banks, 512-byte slots                      |
 *
 * A header slot is `tag[4], seq u32, len u16, data[len], crc16`
 * (CRC-16/CCITT-FALSE over tag..data), in one EEPROM page; the valid slot
 * with the higher seq wins and the next write goes to the other one, so a
 * write cut by a power loss leaves the previous copy. Tag "ORTX", data
 * `layout u16, ch_count u16, ct_count u16, b_count u16`. The NVM area has no
 * framing of its own: the head's settings.c keeps two checked copies of the
 * settings in it and vfo.c checks each slice of the VFO.
 *
 * Without a valid header (blank or stock EEPROM) nothing is written: the NVM
 * area is held in RAM, the codeplug is empty and store_format() (console
 * eeinit) must be run first. A header of another layout (layout 1: 94-byte
 * channels, 1024/512/62 slots, a settings record in place of the NVM area)
 * is reported unsupported and left alone until eeinit.
 */

#define STORE_AREA_END 0x30000u
#define STORE_LAYOUT 2u
#define STORE_CH_MAX 1024u
#define STORE_CT_MAX 256u
#define STORE_B_MAX 42u

/** EEPROM access, 0 on success, negative errno code on failure. */
struct storeIo {
    int (*read)(uint32_t addr, uint8_t *buf, size_t n);
    int (*write)(uint32_t addr, const uint8_t *buf, size_t n);
};

/**
 * Scan the EEPROM for the OpenRTX area. An NVM area held in RAM is dropped.
 *
 * @param io: EEPROM access.
 */
void store_init(const struct storeIo *io);

/**
 * Scan again after the EEPROM changed under the store (console eerestore).
 * An NVM area held in RAM is kept if the area is still not initialised.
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
 * @return false if the radio was last switched off by the key; true
 * otherwise, and while the area is not initialised.
 */
bool store_powerOn();

/**
 * Remember the power state for the next DC connect; nothing is written while
 * the area is not initialised.
 *
 * @param on: false when switched off by the key.
 */
void store_setPowerOn(bool on);

/**
 * Write an empty OpenRTX area: header with no records, the NVM area held in
 * RAM (blank if the head sent none) and the power state "on". Only the console's eeinit calls it,
 * after a backup.
 *
 * @return 0 on success, negative errno code on failure.
 */
int store_format();

/**
 * Build an NVM_DATA body for an NVM_READ.
 *
 * @param offset: offset in the NVM area.
 * @param len: bytes to read.
 * @param body: output, LINK_NVM_DATA_HDR_LEN + LINK_NVM_SIZE bytes.
 * @return body length.
 */
size_t store_nvmRead(uint16_t offset, uint16_t len, uint8_t *body);

/**
 * Store the bytes sent by an NVM_WRITE.
 *
 * @param offset: offset in the NVM area.
 * @param data: bytes.
 * @param len: length.
 * @return enum link_status; LINK_ST_NOT_INIT means held in RAM only.
 */
uint8_t store_nvmWrite(uint16_t offset, const uint8_t *data, uint16_t len);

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

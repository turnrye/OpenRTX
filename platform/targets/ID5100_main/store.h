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

/*
 * Settings and codeplug of the ID-5100, kept in the main unit's M24M02: the
 * radio's own settings and VFO, the head's settings area, and the codeplug
 * the head reads through core/peer. Portable C: the EEPROM is reached
 * through the two functions given to store_init(). The main CPU is
 * big-endian, so every field of the store's own is packed byte by byte; the
 * head's area and the codeplug records are stored as the head sent them.
 *
 * OpenRTX area, 0x00000-0x2FFFF. The top 64 KB, with Icom's calibration at
 * 0x3FB80, is never written:
 *
 * | Address         | Content                                         |
 * |-----------------|-------------------------------------------------|
 * | 0x00000/0x00100 | header, two slots                               |
 * | 0x000FF         | power state: 0 after a power-off by the key     |
 * | 0x001E8-0x001ED | bench flags record (store_flagsRead())          |
 * | 0x001F0-0x001F7 | DV deviation record (store_dvCalRead())         |
 * | 0x00200-0x003FF | the head's settings area, 512 B                 |
 * | 0x00400-0x283FF | 1024 channels, 160-byte slots (158 used)        |
 * | 0x28400-0x2ABFF | 256 contacts, 40-byte slots (39 used)           |
 * | 0x2AC00-0x2FDFF | 41 banks, 512-byte slots                        |
 * | 0x2FE00-0x2FFFF | the radio's settings and VFO, 512 B (layout 3)  |
 *
 * A header slot is `tag[4], seq u32, len u16, data[len], crc16`
 * (CRC-16/CCITT-FALSE over tag..data), in one EEPROM page; the valid slot
 * with the higher seq wins and the next write goes to the other one, so a
 * write cut by a power loss leaves the previous copy. Tag "ORTX", data
 * `layout u16, ch_count u16, ct_count u16, b_count u16`. The settings areas
 * have no framing of their own: settings.c keeps two checked copies of the
 * settings in each and vfo.c checks each slice of the VFO.
 *
 * Layout 2 had a 42nd bank where layout 3 keeps the radio's settings: a
 * layout 2 header with at most 41 banks is taken as layout 3 and rewritten
 * so. Without a valid header (blank or stock EEPROM) nothing is written: the
 * head's area is held in RAM, the codeplug is empty and store_format()
 * (console eeinit) must be run first. A header of another layout (layout 1,
 * or layout 2 with 42 banks) is reported unsupported and left alone until
 * eeinit.
 */

#define STORE_AREA_END 0x30000u

/*
 * Icom's per-unit calibration area, 0x3FB00-0x3FFFF (README.md, "Settings
 * and codeplug (EEPROM)"; the block is 588 bytes at 0x3FB80): the EEPROM
 * driver is given it as its protected range and refuses every write to it.
 */
#define STORE_ICOM_CAL_START 0x3FB00u
#define STORE_ICOM_CAL_END 0x40000u
#define STORE_LAYOUT 3u
#define STORE_CH_MAX 1024u
#define STORE_CT_MAX 256u
#define STORE_B_MAX 41u
#define STORE_UI_AREA_SIZE 512u    ///< The head's settings area
#define STORE_RADIO_AREA_SIZE 512u ///< The radio's settings and VFO

/** What the store holds, as core/peer's store state reports it. */
enum storeState {
    STORE_OK = 0,          ///< An OpenRTX area of this layout
    STORE_NOT_INIT = 1,    ///< Blank or stock: waits for eeinit
    STORE_UNSUPPORTED = 2, ///< An OpenRTX area of another layout
    STORE_FAILED = 3,      ///< The EEPROM does not answer
};

/** Kinds of codeplug records, as core/peer's store requests carry them. */
enum storeKind {
    STORE_KIND_CHANNEL = 1,
    STORE_KIND_CONTACT = 2,
    STORE_KIND_BANK = 3,
    STORE_KIND_INFO = 4, ///< Counts and capacities
};

/** EEPROM access, 0 on success, negative errno code on failure. */
struct storeIo {
    int (*read)(uint32_t addr, uint8_t *buf, size_t n);
    int (*write)(uint32_t addr, const uint8_t *buf, size_t n);
};

/**
 * Scan the EEPROM for the OpenRTX area. A head area held in RAM is dropped.
 *
 * @param io: EEPROM access.
 */
void store_init(const struct storeIo *io);

/**
 * Scan again after the EEPROM changed under the store (console eerestore).
 * A head area held in RAM is kept if the area is still not initialised.
 */
void store_reload();

/**
 * @return the storage state, an enum storeState.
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
 * Write an empty OpenRTX area: header with no records, the head's area held
 * in RAM (blank if the head sent none) and the power state "on". Only the
 * console's eeinit calls it, after a backup.
 *
 * @return 0 on success, negative errno code on failure.
 */
int store_format();

/**
 * The M17 DV deviation calibration: the outer deviation, Hz, measured at the
 * DSP's TX level 16384 with SC-1445 reg 6 = 255, VHF then UHF ("DV", two
 * u16, CRC-16/CCITT-FALSE; in the second header page, after its slot).
 *
 * @param hz: filled with the two values.
 * @return 0, -ENODATA if there is none (or no OpenRTX store), or a read
 * error.
 */
int store_dvCalRead(uint16_t hz[2]);

/**
 * Store the M17 DV deviation calibration (store_dvCalRead()).
 *
 * @param hz: VHF and UHF.
 * @return 0, -EPERM without an OpenRTX store, or a write error.
 */
int store_dvCalWrite(const uint16_t hz[2]);

/** Bench flags (store_flagsRead()): DMR may transmit (dspHost_setDmrTx()). */
#define STORE_FLAG_DMR_TX 0x0001u

/**
 * The bench flags, STORE_FLAG_*: features kept off until they pass on the
 * bench ("TF", flags u16, CRC-16/CCITT-FALSE; in the second header page,
 * before the DV record). No record, a damaged one or no OpenRTX store
 * reads all off.
 *
 * @param flags: filled with them, 0 on an error.
 * @return 0, -ENODATA if there is none (or no OpenRTX store), or a read
 * error.
 */
int store_flagsRead(uint16_t *flags);

/**
 * Store the bench flags (store_flagsRead()).
 *
 * @param flags: STORE_FLAG_* bits.
 * @return 0, -EPERM without an OpenRTX store, or a write error.
 */
int store_flagsWrite(uint16_t flags);

/**
 * Read the head's settings area.
 *
 * @param offset: offset in the area.
 * @param data: filled with what was read.
 * @param len: bytes to read.
 * @return 0, -ENOENT if nothing was ever written there, -EINVAL out of range.
 */
int store_uiRead(uint32_t offset, uint8_t *data, size_t len);

/**
 * Write the head's settings area.
 *
 * @param offset: offset in the area.
 * @param data: bytes.
 * @param len: length.
 * @return 0, -ENODEV if only held in RAM (not initialised), -EINVAL out of
 * range, -EIO.
 */
int store_uiWrite(uint32_t offset, const uint8_t *data, size_t len);

/**
 * Read the radio's own settings area.
 *
 * @param offset: offset in the area.
 * @param data: filled with what was read.
 * @param len: bytes to read.
 * @return 0, -ENODEV while not initialised, -EINVAL out of range, -EIO.
 */
int store_radioRead(uint32_t offset, uint8_t *data, size_t len);

/**
 * Write the radio's own settings area; nothing is written while the area is
 * not initialised.
 *
 * @param offset: offset in the area.
 * @param data: bytes.
 * @param len: length.
 * @return 0, -ENODEV while not initialised, -EINVAL out of range, -EIO.
 */
int store_radioWrite(uint32_t offset, const uint8_t *data, size_t len);

/**
 * Read a codeplug record. STORE_KIND_INFO gives `ch_count, ct_count,
 * b_count, ch_max, ct_max, b_max, bank_max_ch`, 16 bits each, little-endian.
 *
 * @param kind: an enum storeKind.
 * @param index: record index.
 * @param data: filled with the record.
 * @param len: room in data; set to the record's length.
 * @return 0, -ENOENT no such record, -ENODEV not initialised, -EINVAL a bad
 * request, -EIO.
 */
int store_cpsRead(uint8_t kind, uint32_t index, uint8_t *data, size_t *len);

/**
 * Write a codeplug record: an index below the count replaces that record,
 * the index equal to the count appends one. STORE_KIND_INFO takes new
 * counts, each at most the current one (truncation).
 *
 * @param kind: an enum storeKind.
 * @param index: record index.
 * @param rec: record bytes.
 * @param n: record length.
 * @return 0, -ENODEV not initialised, -EINVAL a bad request, -ENOSPC full,
 * -EIO.
 */
int store_cpsWrite(uint8_t kind, uint32_t index, const uint8_t *rec, size_t n);

#ifdef __cplusplus
}
#endif

#endif /* STORE_H */

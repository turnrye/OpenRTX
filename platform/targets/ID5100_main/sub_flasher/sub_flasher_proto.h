/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The wire protocol between the main unit and OpenRTX's RAM flasher for the
 * SUB CPU (H8S/20103, sub_flasher.c). The flasher is loaded by Icom's boot
 * block loader to RAM 0xFFE0FC once the loader has erased the application
 * area 0x4000-0x17FFF; it never touches the boot block, and it has no
 * command for an erase or for Icom's compare (08) frames.
 *
 * Every byte goes one at a time over the SUB link's per-byte handshake
 * (sub_update.md). A command is
 *
 *     A5 <op> <args> <CRC-16/CCITT-FALSE of op and args, big-endian>
 *
 * and its reply
 *
 *     5A <op> <status> <data> <CRC-16 of op, status and data>
 *
 * Shared by the flasher (C for h8300-elf) and the main (sub_update.c).
 */
#ifndef SUB_FLASHER_PROTO_H
#define SUB_FLASHER_PROTO_H

/** Command and reply start bytes. */
#define SUBF_CMD 0xA5
#define SUBF_REPLY 0x5A

/** HELLO: no args. Reply data: "ORTX", protocol version, then the
 *  flasher's own counters: receive errors (1 byte). */
#define SUBF_OP_HELLO 0x01
/** PROGRAM: addr (3 bytes, big-endian, 256-aligned) and 256 data bytes.
 *  No reply data. Words of FFFFFFFF are left erased. */
#define SUBF_OP_PROGRAM 0x02
/** CRC: start, end (3 bytes each, end exclusive). Reply data: the
 *  CRC-32 (zlib's) of the flash bytes, big-endian. */
#define SUBF_OP_CRC 0x03

#define SUBF_PROTO_VERSION 1

/** Reply status codes. */
#define SUBF_OK 0x00
#define SUBF_ERR_CRC 0x01    ///< the command's CRC-16 did not match: resend
#define SUBF_ERR_ADDR 0x02   ///< outside 0x4000-0x17FFF, or not a page
#define SUBF_ERR_BLANK 0x03  ///< the page was not erased: nothing written
#define SUBF_ERR_FLASH 0x04  ///< the flash reported a program error
#define SUBF_ERR_VERIFY 0x05 ///< the page read back differs
#define SUBF_ERR_OP 0x06     ///< unknown command

/** The application area: the only flash the flasher programs. */
#define SUBF_APP_START 0x4000UL
#define SUBF_APP_END 0x18000UL
#define SUBF_PAGE 256U
/** The page with the boot block's "Icom Inc\0" (0x17FF0) and the
 *  application vector table pointer (0x17FFC). */
#define SUBF_SIG_PAGE 0x17F00UL
/** The signature's last word (its NUL at 0x17FF8): programmed last of all,
 *  so the boot block finds the signature only once everything else is in. */
#define SUBF_SIG_LAST_WORD 0x17FF8UL

/** Where Icom's loader puts the flasher, and the room it has: the loader
 *  copies its erase table to 0xFFE5FC after the download. */
#define SUBF_LOAD_ADDR 0xFFE0FCUL
#define SUBF_MAX_SIZE 0x500U

#endif /* SUB_FLASHER_PROTO_H */

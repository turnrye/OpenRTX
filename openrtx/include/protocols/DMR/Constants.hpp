/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * SPDX-FileCopyrightText: Copyright 2015-2025 Jonathan Naylor G4KLX
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_CONSTANTS_H
#define DMR_CONSTANTS_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>

/*
 * Layer 1 and 2 constants of DMR (ETSI TS 102 361-1) for the software
 * baseband, the radios whose transceiver has no DMR chip. Values as in MMDVM
 * and MMDVMHost (DMRDefines.h).
 *
 * Bit order: a burst is 264 bits, bit 0 being the most significant bit of
 * octet 0. Each pair of bits is a symbol, sent first bit first: 01 is +3, 00
 * is +1, 10 is -1 and 11 is -3, the map of Modem::byteToSymbols().
 */

namespace DMR
{

static constexpr uint32_t SYMBOL_RATE = 4800; ///< Symbols per second.

static constexpr size_t BURST_BYTES = 33;     ///< A burst: 264 bits, 27.5 ms.
static constexpr size_t BURST_BITS = BURST_BYTES * 8;
static constexpr size_t BURST_SYMBOLS = BURST_BITS / 2;

static constexpr size_t SLOT_SYMBOLS = 144; ///< A timeslot, 30 ms.
static constexpr size_t FRAME_SYMBOLS = 2 * SLOT_SYMBOLS; ///< Two, 60 ms.

static constexpr size_t SYNC_START_BIT = 108; ///< Sync or EMB, centre.
static constexpr size_t SYNC_BITS = 48;
static constexpr size_t SYNC_SYMBOLS = SYNC_BITS / 2;

static constexpr size_t CACH_BITS = 24; ///< CACH before a repeater burst.
static constexpr size_t CACH_SYMBOLS = CACH_BITS / 2;

static constexpr size_t VOICE_BYTES = 27;   ///< Voice payload, 216 bits.
static constexpr size_t EMBEDDED_BYTES = 4; ///< Embedded fragment, 32 bits.

static constexpr size_t LC_BYTES = 9;       ///< Full link control, data only.
static constexpr size_t INFO_BYTES = 12;    ///< A BPTC (196,96) block.

/*
 * Sync patterns, ETSI TS 102 361-1 9.1.1, table 9.2: base station sourced,
 * sent by a repeater, and mobile station sourced, sent by a radio in direct
 * mode or towards a repeater.
 */
static constexpr uint64_t BS_VOICE_SYNC = 0x755FD7DF75F7ULL;
static constexpr uint64_t BS_DATA_SYNC = 0xDFF57D75DF5DULL;
static constexpr uint64_t MS_VOICE_SYNC = 0x7F7D5DD57DFDULL;
static constexpr uint64_t MS_DATA_SYNC = 0xD5D7F77FD757ULL;

/*
 * Symbol signs of the data syncs, one bit per symbol, the first in the most
 * significant bit, 1 for +3. The sync symbols are all +3 or -3, and a voice
 * sync is the complement of the data sync of its source.
 */
static constexpr uint32_t BS_DATA_SYNC_SIGNS = 0x439B4D;
static constexpr uint32_t MS_DATA_SYNC_SIGNS = 0x76286E;
static constexpr uint32_t SYNC_SIGNS_MASK = 0xFFFFFF;

/**
 * The syncs of one source.
 */
struct SyncSet {
    uint64_t voice;     ///< Voice sync.
    uint64_t data;      ///< Data sync.
    uint32_t dataSigns; ///< Symbol signs of the data sync.
};

/* Designated initializers are not C++14: the fields go in their order. */
static constexpr SyncSet BS_SYNCS = { BS_VOICE_SYNC, BS_DATA_SYNC,
                                      BS_DATA_SYNC_SIGNS };
static constexpr SyncSet MS_SYNCS = { MS_VOICE_SYNC, MS_DATA_SYNC,
                                      MS_DATA_SYNC_SIGNS };

/**
 * Link control start and stop, in the EMB of voice bursts B to F: ETSI TS
 * 102 361-1 9.3.3, table 9.13.
 */
enum Lcss : uint8_t {
    LCSS_SINGLE = 0, ///< Single fragment, or no embedded LC.
    LCSS_FIRST = 1,  ///< First fragment.
    LCSS_LAST = 2,   ///< Last fragment.
    LCSS_CONT = 3,   ///< Continuation fragment.
};

} // namespace DMR

#endif // DMR_CONSTANTS_H

/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * SPDX-FileCopyrightText: Copyright 2026 Lieven AI5US
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DSTAR_CONSTANTS_H
#define DSTAR_CONSTANTS_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>

/*
 * D-STAR digital voice (DV) air interface, after the JARL D-STAR standard
 * 6.0a (English, https://www.jarl.org/English/7_dstar/STD6_0_E.pdf), cited
 * by section below.
 *
 * Bit order, in every D-STAR module: a byte array holds bits in the order
 * they go on the air, the first one in the least significant bit of the
 * first byte (appendix 1.4). Bit i is bit (i % 8) of byte i / 8.
 */
namespace DStar
{

static constexpr uint32_t SYMBOL_RATE = 4800;    ///< Bits a second (3.1.2(4)).

static constexpr size_t HEADER_SIZE = 41;        ///< Radio header with CRC.
static constexpr size_t HEADER_CRC_OFFSET = 39;  ///< CRC, low byte first.
static constexpr size_t HEADER_CODED_BITS = 660; ///< Header after its FEC.
static constexpr size_t HEADER_CODED_SIZE = 83;  ///< Bytes of those bits.

/// AMBE bytes of a frame.
static constexpr size_t VOICE_SIZE = 9;

/// Slow data bytes of a frame.
static constexpr size_t DATA_SIZE = 3;

/// Bytes of a frame: 20 ms.
static constexpr size_t FRAME_SIZE = VOICE_SIZE + DATA_SIZE;

/// Bits of a frame.
static constexpr size_t FRAME_BITS = FRAME_SIZE * 8;

/// Frames of a superframe; the first carries the data sync (4.1.2c).
static constexpr size_t SUPERFRAME_FRAMES = 21;

static constexpr size_t CALLSIGN_SIZE = 8; ///< Callsign, space padded.
static constexpr size_t SUFFIX_SIZE = 4;   ///< Callsign suffix.
static constexpr size_t MESSAGE_SIZE = 20; ///< Slow data text message.

/// Bit sync byte: 1, 0, 1, 0... once sent least significant bit first.
static constexpr uint8_t PREAMBLE_BYTE = 0x55;

/// Bits of the frame sync, sent after the bit sync (4.1.1b).
static constexpr size_t FRAME_SYNC_BITS = 15;

/// Frame sync 111011001010000, before the radio header.
static constexpr std::array<uint8_t, 2> FRAME_SYNC = { 0x37, 0x05 };

/// Data sync, in the slow data of the first frame of each superframe:
/// ten bits of bit sync, then 1101000 twice (4.1.2c,d).
static constexpr std::array<uint8_t, DATA_SIZE> DATA_SYNC = { 0x55, 0x2D,
                                                              0x16 };

/// End of transmission: 32 bits of bit sync, 000100110101111, then a 0
/// (4.1.2g,h). MMDVM sends it in place of a frame.
static constexpr std::array<uint8_t, 6> END_SYNC = {
    0x55, 0x55, 0x55, 0x55, 0xC8, 0x7A,
};

/// AMBE frame of silence, also sent for a lost frame (6.6).
static constexpr std::array<uint8_t, VOICE_SIZE> SILENCE = {
    0x9E, 0x8D, 0x32, 0x88, 0x26, 0x1A, 0x3F, 0x61, 0xE8,
};

/// Slow data whitening, XORed with each 3-byte field: the first 24 bits of
/// the x^7 + x^4 + 1 scrambler sequence (6.1, appendix 1).
static constexpr std::array<uint8_t, DATA_SIZE> SLOW_DATA_SCRAMBLER = {
    0x70,
    0x4F,
    0x93,
};

} /* DStar */

#endif /* DSTAR_CONSTANTS_H */

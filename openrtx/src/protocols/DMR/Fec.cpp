/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * SPDX-FileCopyrightText: Copyright 2012 Ian Wraith
 * SPDX-FileCopyrightText: Copyright 2015-2025 Jonathan Naylor G4KLX
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/Fec.hpp"
#include "protocols/DMR/Bits.hpp"
#include "protocols/DMR/Constants.hpp"
#include <cerrno>
#include <cstring>

using namespace DMR;

/*
 * Parity bits of the Golay (20,8,7) code word of each 8-bit value, MMDVMHost
 * ENCODING_TABLE_2087 rearranged: the code word is the data followed by these
 * 12 bits.
 */
static constexpr uint16_t GOLAY2087_PARITY[256] = {
    0x000, 0x8EB, 0x93E, 0x1D5, 0xA97, 0x27C, 0x3A9, 0xB42, 0xDC6, 0x52D, 0x4F8,
    0xC13, 0x751, 0xFBA, 0xE6F, 0x684, 0x367, 0xB8C, 0xA59, 0x2B2, 0x9F0, 0x11B,
    0x0CE, 0x825, 0xEA1, 0x64A, 0x79F, 0xF74, 0x436, 0xCDD, 0xD08, 0x5E3, 0x6CD,
    0xE26, 0xFF3, 0x718, 0xC5A, 0x4B1, 0x564, 0xD8F, 0xB0B, 0x3E0, 0x235, 0xADE,
    0x19C, 0x977, 0x8A2, 0x049, 0x5AA, 0xD41, 0xC94, 0x47F, 0xF3D, 0x7D6, 0x603,
    0xEE8, 0x86C, 0x087, 0x152, 0x9B9, 0x2FB, 0xA10, 0xBC5, 0x32E, 0xD99, 0x572,
    0x4A7, 0xC4C, 0x70E, 0xFE5, 0xE30, 0x6DB, 0x05F, 0x8B4, 0x961, 0x18A, 0xAC8,
    0x223, 0x3F6, 0xB1D, 0xEFE, 0x615, 0x7C0, 0xF2B, 0x469, 0xC82, 0xD57, 0x5BC,
    0x338, 0xBD3, 0xA06, 0x2ED, 0x9AF, 0x144, 0x091, 0x87A, 0xB54, 0x3BF, 0x26A,
    0xA81, 0x1C3, 0x928, 0x8FD, 0x016, 0x692, 0xE79, 0xFAC, 0x747, 0xC05, 0x4EE,
    0x53B, 0xDD0, 0x833, 0x0D8, 0x10D, 0x9E6, 0x2A4, 0xA4F, 0xB9A, 0x371, 0x5F5,
    0xD1E, 0xCCB, 0x420, 0xF62, 0x789, 0x65C, 0xEB7, 0x3DA, 0xB31, 0xAE4, 0x20F,
    0x94D, 0x1A6, 0x073, 0x898, 0xE1C, 0x6F7, 0x722, 0xFC9, 0x48B, 0xC60, 0xDB5,
    0x55E, 0x0BD, 0x856, 0x983, 0x168, 0xA2A, 0x2C1, 0x314, 0xBFF, 0xD7B, 0x590,
    0x445, 0xCAE, 0x7EC, 0xF07, 0xED2, 0x639, 0x517, 0xDFC, 0xC29, 0x4C2, 0xF80,
    0x76B, 0x6BE, 0xE55, 0x8D1, 0x03A, 0x1EF, 0x904, 0x246, 0xAAD, 0xB78, 0x393,
    0x670, 0xE9B, 0xF4E, 0x7A5, 0xCE7, 0x40C, 0x5D9, 0xD32, 0xBB6, 0x35D, 0x288,
    0xA63, 0x121, 0x9CA, 0x81F, 0x0F4, 0xE43, 0x6A8, 0x77D, 0xF96, 0x4D4, 0xC3F,
    0xDEA, 0x501, 0x385, 0xB6E, 0xABB, 0x250, 0x912, 0x1F9, 0x02C, 0x8C7, 0xD24,
    0x5CF, 0x41A, 0xCF1, 0x7B3, 0xF58, 0xE8D, 0x666, 0x0E2, 0x809, 0x9DC, 0x137,
    0xA75, 0x29E, 0x34B, 0xBA0, 0x88E, 0x065, 0x1B0, 0x95B, 0x219, 0xAF2, 0xB27,
    0x3CC, 0x548, 0xDA3, 0xC76, 0x49D, 0xFDF, 0x734, 0x6E1, 0xE0A, 0xBE9, 0x302,
    0x2D7, 0xA3C, 0x17E, 0x995, 0x840, 0x0AB, 0x62F, 0xEC4, 0xF11, 0x7FA, 0xCB8,
    0x453, 0x586, 0xD6D,
};

/*
 * Parity bits of the quadratic residue (16,7,6) code word of each 7-bit
 * value, MMDVMHost ENCODING_TABLE_1676: the code word is the data followed by
 * these 9 bits.
 */
static constexpr uint16_t QR1676_PARITY[128] = {
    0x000, 0x073, 0x0E5, 0x096, 0x1C9, 0x1BA, 0x12C, 0x15F, 0x1E2, 0x191, 0x107,
    0x174, 0x02B, 0x058, 0x0CE, 0x0BD, 0x1B7, 0x1C4, 0x152, 0x121, 0x07E, 0x00D,
    0x09B, 0x0E8, 0x055, 0x026, 0x0B0, 0x0C3, 0x19C, 0x1EF, 0x179, 0x10A, 0x11E,
    0x16D, 0x1FB, 0x188, 0x0D7, 0x0A4, 0x032, 0x041, 0x0FC, 0x08F, 0x019, 0x06A,
    0x135, 0x146, 0x1D0, 0x1A3, 0x0A9, 0x0DA, 0x04C, 0x03F, 0x160, 0x113, 0x185,
    0x1F6, 0x14B, 0x138, 0x1AE, 0x1DD, 0x082, 0x0F1, 0x067, 0x014, 0x04F, 0x03C,
    0x0AA, 0x0D9, 0x186, 0x1F5, 0x163, 0x110, 0x1AD, 0x1DE, 0x148, 0x13B, 0x064,
    0x017, 0x081, 0x0F2, 0x1F8, 0x18B, 0x11D, 0x16E, 0x031, 0x042, 0x0D4, 0x0A7,
    0x01A, 0x069, 0x0FF, 0x08C, 0x1D3, 0x1A0, 0x136, 0x145, 0x151, 0x122, 0x1B4,
    0x1C7, 0x098, 0x0EB, 0x07D, 0x00E, 0x0B3, 0x0C0, 0x056, 0x025, 0x17A, 0x109,
    0x19F, 0x1EC, 0x0E6, 0x095, 0x003, 0x070, 0x12F, 0x15C, 0x1CA, 0x1B9, 0x104,
    0x177, 0x1E1, 0x192, 0x0CD, 0x0BE, 0x028, 0x05B,
};

/* Generator polynomial of the Reed-Solomon (12,9) code, MMDVMHost RS129.cpp */
static constexpr uint8_t RS129_POLY[3] = { 64, 56, 14 };

/* Bit corrections of each code, beyond which a word is not believed */
static constexpr int GOLAY2087_CORRECTS = 3;
static constexpr int QR1676_CORRECTS = 2;

/* Bits of the codes, and their data bits */
static constexpr size_t GOLAY2087_DATA_VALUES = 256;
static constexpr uint32_t GOLAY2087_MASK = 0xFFFFF;
static constexpr size_t QR1676_DATA_VALUES = 128;
static constexpr size_t RS129_PARITY = 3;

/*
 * The BPTC (196,96), B.1.1: a reserved bit, then a matrix of 13 rows of 15
 * bits. Rows 0 to 8 hold 11 data bits and 4 row parity bits, rows 9 to 12
 * the column parity. The 96 data bits fill the data positions from bit 4,
 * bits 1 to 3 being reserved. Coded bit a goes out as bit (a * 181) % 196.
 */
static constexpr size_t BPTC_BITS = 196;
static constexpr size_t BPTC_COLUMNS = 15;
static constexpr size_t BPTC_DATA_ROWS = 9;
static constexpr size_t BPTC_INTERLEAVE = 181;
static constexpr size_t BPTC_HALF = 98;   ///< Coded bits before the centre.
static constexpr size_t BPTC_CENTRE = 68; ///< Slot type and sync, skipped.
static constexpr size_t BPTC_PASSES = 5;  ///< Row and column passes at most.

/*
 * The embedded link control matrix, B.2.1: 8 rows of 16 bits, read out
 * column by column.
 */
static constexpr size_t ELC_BITS = 128;
static constexpr size_t ELC_COLUMNS = 16;
static constexpr size_t ELC_CODED_ROWS = 7;
static constexpr size_t ELC_CRC_BITS = 5;

static uint32_t golayCodeWord(const uint8_t data)
{
    return (static_cast<uint32_t>(data) << 12) | GOLAY2087_PARITY[data];
}

uint32_t DMR::golay2087Encode(const uint8_t data)
{
    return golayCodeWord(data);
}

int DMR::golay2087Decode(const uint32_t code, uint8_t *data)
{
    int best = GOLAY2087_CORRECTS + 1;

    for (size_t d = 0; d < GOLAY2087_DATA_VALUES; d++) {
        const uint8_t value = static_cast<uint8_t>(d);
        const uint32_t diff = (code & GOLAY2087_MASK) ^ golayCodeWord(value);
        const int dist = __builtin_popcount(diff);

        if (dist < best) {
            best = dist;
            *data = value;
        }
    }

    return (best > GOLAY2087_CORRECTS) ? -EBADMSG : best;
}

static uint16_t qrCodeWord(const uint8_t data)
{
    return static_cast<uint16_t>((data << 9) | QR1676_PARITY[data]);
}

uint16_t DMR::qr1676Encode(const uint8_t data)
{
    return qrCodeWord(data & 0x7F);
}

int DMR::qr1676Decode(const uint16_t code, uint8_t *data)
{
    int best = QR1676_CORRECTS + 1;

    for (size_t d = 0; d < QR1676_DATA_VALUES; d++) {
        const uint8_t value = static_cast<uint8_t>(d);
        const int dist = __builtin_popcount(code ^ qrCodeWord(value));

        if (dist < best) {
            best = dist;
            *data = value;
        }
    }

    return (best > QR1676_CORRECTS) ? -EBADMSG : best;
}

/**
 * Multiply in GF(2^8) with the field polynomial x^8 + x^4 + x^3 + x^2 + 1,
 * the field of the Reed-Solomon (12,9) code, B.3.6.
 */
static uint8_t gfMult(uint8_t a, uint8_t b)
{
    uint8_t res = 0;

    while (b != 0) {
        if ((b & 0x01) != 0)
            res ^= a;

        const bool carry = (a & 0x80) != 0;
        a = static_cast<uint8_t>(a << 1);
        if (carry)
            a ^= 0x1D;

        b >>= 1;
    }

    return res;
}

void DMR::rs129Encode(const uint8_t *lc, uint8_t *parity)
{
    uint8_t reg[RS129_PARITY] = { 0, 0, 0 };

    for (size_t i = 0; i < LC_BYTES; i++) {
        const uint8_t feedback = lc[i] ^ reg[2];

        reg[2] = reg[1] ^ gfMult(RS129_POLY[2], feedback);
        reg[1] = reg[0] ^ gfMult(RS129_POLY[1], feedback);
        reg[0] = gfMult(RS129_POLY[0], feedback);
    }

    parity[0] = reg[2];
    parity[1] = reg[1];
    parity[2] = reg[0];
}

bool DMR::rs129Check(const uint8_t *data)
{
    uint8_t parity[RS129_PARITY];
    rs129Encode(data, parity);

    return memcmp(&data[LC_BYTES], parity, RS129_PARITY) == 0;
}

uint8_t DMR::crc5(const uint8_t *lc)
{
    uint16_t total = 0;

    for (size_t i = 0; i < LC_BYTES; i++)
        total += lc[i];

    return static_cast<uint8_t>(total % 31);
}

/*
 * The Hamming codes of the BPTC rows, (15,11,3), and of the embedded link
 * control rows, (16,11,4), B.3.4 and B.3.5, as MMDVMHost Hamming.cpp has
 * them: the first four parity bits are the same. Bits are one per octet.
 */
static uint8_t rowParity(const uint8_t *d, const size_t bit)
{
    switch (bit) {
        case 0:
            return d[0] ^ d[1] ^ d[2] ^ d[3] ^ d[5] ^ d[7] ^ d[8];
        case 1:
            return d[1] ^ d[2] ^ d[3] ^ d[4] ^ d[6] ^ d[8] ^ d[9];
        case 2:
            return d[2] ^ d[3] ^ d[4] ^ d[5] ^ d[7] ^ d[9] ^ d[10];
        case 3:
            return d[0] ^ d[1] ^ d[2] ^ d[4] ^ d[6] ^ d[7] ^ d[10];
        default:
            return d[0] ^ d[2] ^ d[5] ^ d[6] ^ d[8] ^ d[9] ^ d[10];
    }
}

/**
 * Compute the syndrome of a row: bit i set when parity bit i fails.
 *
 * @param d: the row, data then parity bits.
 * @param parityBits: 4 for a BPTC row, 5 for an embedded LC row.
 */
static uint8_t rowSyndrome(const uint8_t *d, const size_t parityBits)
{
    uint8_t syndrome = 0;

    for (size_t i = 0; i < parityBits; i++) {
        if (rowParity(d, i) != d[11 + i])
            syndrome |= static_cast<uint8_t>(1 << i);
    }

    return syndrome;
}

/* Syndrome of a single error on each bit of a row: data, then parity */
static constexpr uint8_t ROW_SYNDROMES[16] = {
    0x19, 0x0B, 0x1F, 0x07, 0x0E, 0x15, 0x1A, 0x0D,
    0x13, 0x16, 0x1C, 0x01, 0x02, 0x04, 0x08, 0x10,
};

/**
 * Check a row and correct a single error in it.
 *
 * @param d: the row, corrected in place.
 * @param parityBits: 4 for a BPTC row, 5 for an embedded LC row.
 * @return 1 if a bit was corrected, 0 if none, -EBADMSG if it cannot be.
 */
static int correctRow(uint8_t *d, const size_t parityBits)
{
    const uint8_t mask = static_cast<uint8_t>((1 << parityBits) - 1);
    const uint8_t syndrome = rowSyndrome(d, parityBits);
    const size_t bits = 11 + parityBits;

    if (syndrome == 0)
        return 0;

    for (size_t i = 0; i < bits; i++) {
        if ((ROW_SYNDROMES[i] & mask) == syndrome) {
            d[i] ^= 0x01;
            return 1;
        }
    }

    return -EBADMSG;
}

static void encodeRow(uint8_t *d, const size_t parityBits)
{
    for (size_t i = 0; i < parityBits; i++)
        d[11 + i] = rowParity(d, i);
}

/*
 * The Hamming (13,9,3) code of the BPTC columns, B.3.4: the column bits are
 * BPTC_COLUMNS apart in the matrix.
 */
static uint8_t columnParity(const uint8_t *d, const size_t bit)
{
    switch (bit) {
        case 0:
            return d[0] ^ d[1] ^ d[3] ^ d[5] ^ d[6];
        case 1:
            return d[0] ^ d[1] ^ d[2] ^ d[4] ^ d[6] ^ d[7];
        case 2:
            return d[0] ^ d[1] ^ d[2] ^ d[3] ^ d[5] ^ d[7] ^ d[8];
        default:
            return d[0] ^ d[2] ^ d[4] ^ d[5] ^ d[8];
    }
}

/* Row in error for each column syndrome, -1 for the ones not correctable */
static constexpr int8_t COLUMN_ERROR[16] = {
    -1, 9, 10, 6, 11, 3, 7, 1, 12, -1, 4, -1, 8, 5, 2, 0,
};

static void readColumn(const uint8_t *m, const size_t col, uint8_t *d)
{
    for (size_t r = 0; r < 13; r++)
        d[r] = m[col + (r * BPTC_COLUMNS)];
}

static void encodeColumn(uint8_t *m, const size_t col)
{
    uint8_t d[13];
    readColumn(m, col, d);

    for (size_t i = 0; i < 4; i++)
        m[col + ((BPTC_DATA_ROWS + i) * BPTC_COLUMNS)] = columnParity(d, i);
}

/**
 * Check a column and correct a single error in it.
 *
 * @return 1 if a bit was corrected, 0 if none, -EBADMSG if it cannot be.
 */
static int correctColumn(uint8_t *m, const size_t col)
{
    uint8_t d[13];
    readColumn(m, col, d);

    uint8_t syndrome = 0;
    for (size_t i = 0; i < 4; i++) {
        if (columnParity(d, i) != d[BPTC_DATA_ROWS + i])
            syndrome |= static_cast<uint8_t>(1 << i);
    }

    if (syndrome == 0)
        return 0;

    if (COLUMN_ERROR[syndrome] < 0)
        return -EBADMSG;

    m[col + (COLUMN_ERROR[syndrome] * BPTC_COLUMNS)] ^= 0x01;
    return 1;
}

/**
 * Burst bit carrying sent bit i of a BPTC: bits 0 to 97, then 166 to 263,
 * around the slot type and the sync.
 */
static size_t bptcBurstBit(const size_t i)
{
    return (i < BPTC_HALF) ? i : (i + BPTC_CENTRE);
}

/**
 * Position, among the coded bits, of data bit i, 0 to 95.
 */
static size_t bptcDataPos(const size_t i)
{
    if (i < 8)
        return 4 + i;

    const size_t row = ((i - 8) / 11) + 1;
    return (row * BPTC_COLUMNS) + 1 + ((i - 8) % 11);
}

void DMR::bptc19696Encode(const uint8_t *data, uint8_t *burst)
{
    uint8_t m[BPTC_BITS];
    memset(m, 0x00, sizeof(m));

    for (size_t i = 0; i < (INFO_BYTES * 8); i++)
        m[bptcDataPos(i)] = getBit(data, i) ? 1 : 0;

    for (size_t r = 0; r < BPTC_DATA_ROWS; r++)
        encodeRow(&m[(r * BPTC_COLUMNS) + 1], 4);

    for (size_t c = 0; c < BPTC_COLUMNS; c++)
        encodeColumn(m, c + 1);

    for (size_t a = 0; a < BPTC_BITS; a++) {
        const size_t pos = bptcBurstBit((a * BPTC_INTERLEAVE) % BPTC_BITS);
        setBit(burst, pos, m[a] != 0);
    }
}

/**
 * Run a correction pass over the columns and the rows of a BPTC matrix.
 *
 * @param m: the matrix.
 * @param uncorrectable: set if a row or a column could not be corrected.
 * @return true if a bit was corrected.
 */
static bool bptcPass(uint8_t *m, bool *uncorrectable)
{
    bool fixed = false;
    *uncorrectable = false;

    for (size_t c = 0; c < BPTC_COLUMNS; c++) {
        const int ret = correctColumn(m, c + 1);
        fixed |= (ret > 0);
        *uncorrectable |= (ret < 0);
    }

    for (size_t r = 0; r < BPTC_DATA_ROWS; r++) {
        const int ret = correctRow(&m[(r * BPTC_COLUMNS) + 1], 4);
        fixed |= (ret > 0);
        *uncorrectable |= (ret < 0);
    }

    return fixed;
}

int DMR::bptc19696Decode(const uint8_t *burst, uint8_t *data)
{
    uint8_t m[BPTC_BITS];

    for (size_t a = 0; a < BPTC_BITS; a++) {
        const size_t pos = bptcBurstBit((a * BPTC_INTERLEAVE) % BPTC_BITS);
        m[a] = getBit(burst, pos) ? 1 : 0;
    }

    // Columns and rows in turn, while they find errors to correct
    bool uncorrectable = false;
    bool fixed = true;
    for (size_t pass = 0; fixed && (pass < BPTC_PASSES); pass++)
        fixed = bptcPass(m, &uncorrectable);

    memset(data, 0x00, INFO_BYTES);
    for (size_t i = 0; i < (INFO_BYTES * 8); i++)
        setBit(data, i, m[bptcDataPos(i)] != 0);

    return (fixed || uncorrectable) ? -EBADMSG : 0;
}

/**
 * Matrix position of bit i of the 72 link control bits: rows 0 and 1 hold
 * 11, rows 2 to 6 hold 10 and a checksum bit.
 */
static size_t elcLcPos(const size_t i)
{
    if (i < 22)
        return ((i / 11) * ELC_COLUMNS) + (i % 11);

    const size_t row = ((i - 22) / 10) + 2;
    return (row * ELC_COLUMNS) + ((i - 22) % 10);
}

/**
 * Matrix position of the checksum bit of weight 2^(4 - i).
 */
static size_t elcCrcPos(const size_t i)
{
    return (2 * ELC_COLUMNS) + 10 + (i * ELC_COLUMNS);
}

/**
 * Matrix position of sent bit a: column by column, the last bit in place.
 */
static size_t elcMatrixPos(const size_t a)
{
    return (a == (ELC_BITS - 1)) ? a : ((a * ELC_COLUMNS) % (ELC_BITS - 1));
}

void DMR::embeddedLcEncode(const uint8_t *lc, uint8_t *coded)
{
    uint8_t m[ELC_BITS];
    memset(m, 0x00, sizeof(m));

    for (size_t i = 0; i < (LC_BYTES * 8); i++)
        m[elcLcPos(i)] = getBit(lc, i) ? 1 : 0;

    const uint8_t crc = crc5(lc);
    for (size_t i = 0; i < ELC_CRC_BITS; i++)
        m[elcCrcPos(i)] = (crc >> (4 - i)) & 0x01;

    for (size_t r = 0; r < ELC_CODED_ROWS; r++)
        encodeRow(&m[r * ELC_COLUMNS], 5);

    // The last row is the parity of each column
    for (size_t c = 0; c < ELC_COLUMNS; c++) {
        uint8_t parity = 0;
        for (size_t r = 0; r < ELC_CODED_ROWS; r++)
            parity ^= m[(r * ELC_COLUMNS) + c];

        m[(ELC_CODED_ROWS * ELC_COLUMNS) + c] = parity;
    }

    for (size_t a = 0; a < ELC_BITS; a++)
        setBit(coded, a, m[elcMatrixPos(a)] != 0);
}

int DMR::embeddedLcDecode(const uint8_t *coded, uint8_t *lc)
{
    uint8_t m[ELC_BITS];

    for (size_t a = 0; a < ELC_BITS; a++)
        m[elcMatrixPos(a)] = getBit(coded, a) ? 1 : 0;

    for (size_t r = 0; r < ELC_CODED_ROWS; r++) {
        if (correctRow(&m[r * ELC_COLUMNS], 5) < 0)
            return -EBADMSG;
    }

    for (size_t c = 0; c < ELC_COLUMNS; c++) {
        uint8_t parity = 0;
        for (size_t r = 0; r <= ELC_CODED_ROWS; r++)
            parity ^= m[(r * ELC_COLUMNS) + c];

        if (parity != 0)
            return -EBADMSG;
    }

    memset(lc, 0x00, LC_BYTES);
    for (size_t i = 0; i < (LC_BYTES * 8); i++)
        setBit(lc, i, m[elcLcPos(i)] != 0);

    uint8_t crc = 0;
    for (size_t i = 0; i < ELC_CRC_BITS; i++)
        crc = static_cast<uint8_t>((crc << 1) | m[elcCrcPos(i)]);

    return (crc == crc5(lc)) ? 0 : -EBADMSG;
}

/*
 * The Hamming (7,4,3) code of the TACT, B.3.3: parity bits of the data bits
 * AT, TC, LCSS1 and LCSS0 (d0 to d3), as MMDVM DMRTX.cpp createCACH() sends
 * them.
 */
static uint8_t tactParity(const uint8_t data)
{
    const uint8_t d0 = (data >> 3) & 1;
    const uint8_t d1 = (data >> 2) & 1;
    const uint8_t d2 = (data >> 1) & 1;
    const uint8_t d3 = data & 1;

    const uint8_t p0 = d0 ^ d1 ^ d2;
    const uint8_t p1 = d1 ^ d2 ^ d3;
    const uint8_t p2 = d0 ^ d1 ^ d3;

    return static_cast<uint8_t>((p0 << 2) | (p1 << 1) | p2);
}

uint8_t DMR::hamming743Encode(const uint8_t data)
{
    return static_cast<uint8_t>(((data & 0x0F) << 3) | tactParity(data));
}

uint8_t DMR::hamming743Decode(const uint8_t code)
{
    uint8_t data = (code >> 3) & 0x0F;
    const uint8_t syndrome = (code & 0x07) ^ tactParity(data);

    // Data bit in error for each syndrome; the others point at a parity bit
    switch (syndrome) {
        case 0x05:
            data ^= 0x08;
            break;
        case 0x07:
            data ^= 0x04;
            break;
        case 0x06:
            data ^= 0x02;
            break;
        case 0x03:
            data ^= 0x01;
            break;
        default:
            break;
    }

    return data;
}

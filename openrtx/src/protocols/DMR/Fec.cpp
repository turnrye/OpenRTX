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
#include "core/golay.h"
#include "core/hamming.h"
#include <cerrno>
#include <cstring>

using namespace DMR;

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
static constexpr int QR1676_CORRECTS = 2;

/* Bits of the codes, and their data bits */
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

/*
 * The Golay (20,8,7) code is the extended Golay (24,12) code with the four
 * upper data bits zero: its parity bits are MMDVMHost's ENCODING_TABLE_2087
 * rearranged, the code word being the data followed by them.
 */
uint32_t DMR::golay2087Encode(const uint8_t data)
{
    return golay24_encode(data);
}

int DMR::golay2087Decode(const uint32_t code, uint8_t *data)
{
    const uint32_t word = code & GOLAY2087_MASK;
    const uint32_t errors = golay24_errors(word);
    if (errors == GOLAY24_UNCORRECTABLE)
        return -EBADMSG;

    // A correction of the four bits the shortened code leaves out is past
    // the reach of the (20,8) code.
    const uint32_t corrected = word ^ errors;
    if ((corrected & ~GOLAY2087_MASK) != 0)
        return -EBADMSG;

    *data = static_cast<uint8_t>(corrected >> 12);
    return __builtin_popcount(errors);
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
 * them: the syndrome of an error on each bit, data then parity. The first
 * four parity bits are the same in both.
 */
static constexpr uint8_t ROW_SYNDROMES[] = {
    0x19, 0x0B, 0x1F, 0x07, 0x0E, 0x15, 0x1A, 0x0D,
    0x13, 0x16, 0x1C, 0x01, 0x02, 0x04, 0x08, 0x10,
};

static constexpr uint8_t BPTC_ROW_SYNDROMES[] = {
    0x9, 0xB, 0xF, 0x7, 0xE, 0x5, 0xA, 0xD, 0x3, 0x6, 0xC, 0x1, 0x2, 0x4, 0x8,
};

static const struct hammingCode BPTC_ROW_CODE = {
    BPTC_ROW_SYNDROMES,
    15,
    11,
};

static const struct hammingCode ELC_ROW_CODE = {
    ROW_SYNDROMES,
    16,
    11,
};

/* The Hamming (13,9,3) code of the BPTC columns, B.3.4 */
static constexpr uint8_t COLUMN_SYNDROMES[] = {
    0xF, 0x7, 0xE, 0x5, 0xA, 0xD, 0x3, 0x6, 0xC, 0x1, 0x2, 0x4, 0x8,
};

static const struct hammingCode COLUMN_CODE = {
    COLUMN_SYNDROMES,
    13,
    9,
};

/*
 * The Hamming (7,4,3) code of the TACT, B.3.3, over the data bits AT, TC,
 * LCSS1 and LCSS0, as MMDVM DMRTX.cpp createCACH() sends them.
 */
static constexpr uint8_t TACT_SYNDROMES[] = {
    0x5, 0x7, 0x3, 0x6, 0x1, 0x2, 0x4,
};

static const struct hammingCode TACT_CODE = {
    TACT_SYNDROMES,
    7,
    4,
};

/* Pack n bits, one per octet and stride octets apart, into a word */
static uint32_t packBits(const uint8_t *d, const size_t n, const size_t stride)
{
    uint32_t word = 0;

    for (size_t i = 0; i < n; i++)
        word = (word << 1) | (d[i * stride] & 0x01);

    return word;
}

static void unpackBits(const uint32_t word, uint8_t *d, const size_t n,
                       const size_t stride)
{
    for (size_t i = 0; i < n; i++)
        d[i * stride] = (word >> (n - 1 - i)) & 0x01;
}

/**
 * Check a row or a column and correct a single error in it.
 *
 * @param code: the code.
 * @param d: its first bit, corrected in place.
 * @param stride: octets between its bits.
 * @return 1 if a bit was corrected, 0 if none, -EBADMSG if it cannot be.
 */
static int correctBits(const struct hammingCode *code, uint8_t *d,
                       const size_t stride)
{
    uint32_t word = packBits(d, code->n, stride);
    const int ret = hamming_decode(code, &word, 0);

    if (ret > 0)
        unpackBits(word, d, code->n, stride);

    return ret;
}

static void encodeBits(const struct hammingCode *code, uint8_t *d,
                       const size_t stride)
{
    const uint32_t data = packBits(d, code->k, stride);

    unpackBits(hamming_encode(code, data), d, code->n, stride);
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
        encodeBits(&BPTC_ROW_CODE, &m[(r * BPTC_COLUMNS) + 1], 1);

    for (size_t c = 0; c < BPTC_COLUMNS; c++)
        encodeBits(&COLUMN_CODE, &m[c + 1], BPTC_COLUMNS);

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
        const int ret = correctBits(&COLUMN_CODE, &m[c + 1], BPTC_COLUMNS);
        fixed |= (ret > 0);
        *uncorrectable |= (ret < 0);
    }

    for (size_t r = 0; r < BPTC_DATA_ROWS; r++) {
        const int ret = correctBits(&BPTC_ROW_CODE, &m[(r * BPTC_COLUMNS) + 1],
                                    1);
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
        encodeBits(&ELC_ROW_CODE, &m[r * ELC_COLUMNS], 1);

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
        if (correctBits(&ELC_ROW_CODE, &m[r * ELC_COLUMNS], 1) < 0)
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

uint8_t DMR::hamming743Encode(const uint8_t data)
{
    return static_cast<uint8_t>(hamming_encode(&TACT_CODE, data & 0x0F));
}

uint8_t DMR::hamming743Decode(const uint8_t code)
{
    uint32_t word = code & 0x7F;

    hamming_decode(&TACT_CODE, &word, 0);
    return static_cast<uint8_t>(word >> 3);
}

/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "Id5100Cal.hpp"
#include <climits>
#include <cstring>

namespace id5100
{

namespace
{

// Block offsets (calibration.md section 2)
constexpr uint16_t CAL_TRIM = 0x000;
constexpr uint16_t CAL_APC = 0x002;    // 2 points x 3 levels x 2 bands
constexpr uint16_t CAL_APC_HZ = 0x010; // their frequencies, u32
constexpr uint16_t CAL_FMS = 0x040;    // reg 6: L C H, FM then FM-N, per band
constexpr uint16_t CAL_FMS_HZ = 0x04C; // their frequencies, u32
constexpr uint16_t CAL_FMB = 0x07C;    // reg 7, same layout
constexpr uint16_t CAL_FMB_HZ = 0x088;
constexpr uint16_t CAL_DVS = 0x0B8;    // DV reg 6 (MDS): L C H, per band
constexpr uint16_t CAL_DVS_HZ = 0x0C0; // their frequencies, u32
constexpr uint16_t CAL_DVB = 0x0D8;    // DV reg 7 (MDB), same layout
constexpr uint16_t CAL_DVB_HZ = 0x0E0;
constexpr uint16_t CAL_TONE = 0x0F8;   // CTCSS level
constexpr uint16_t CAL_DTMF = 0x100;   // DTMF level
constexpr uint16_t CAL_BPF = 0x108;
constexpr uint16_t CAL_SMETER = 0x198;
constexpr uint16_t CAL_SQUELCH = 0x1B6;
constexpr uint16_t CAL_IDET = 0x1CA;          // PA current limit, per band
constexpr uint16_t CAL_FMS_TRIM = 0x1CC;      // reg 6 temperature trim, signed
constexpr uint16_t CAL_FMB_TRIM = 0x1D0;      // reg 7 temperature trim
constexpr uint16_t CAL_APC_EDGE = 0x1D4;      // APC offsets at the band edges
constexpr uint16_t CAL_APC_EDGE_HZ = 0x1D8;
constexpr uint16_t CAL_TEMP_X = 0x1F2;        // E1 E2 E3, the curves' x points
constexpr uint16_t CAL_SQL_TEMP = 0x1F5;      // squelch temperature curve

constexpr uint32_t TX_BAND_SPLIT = 300000000; // stock's TX band b (3.3)
constexpr uint8_t TONE_LEVEL_DEFAULT = 43;    // the bench radio's bytes
constexpr uint8_t DTMF_LEVEL_DEFAULT = 142;
constexpr uint8_t SQUELCH_DEFAULT = 0x60;
constexpr uint8_t IDET_DEFAULT = 156; // stock's ROM default block

// Squelch and S-meter segment breakpoints (ROM 0xFFFAC214)
constexpr uint32_t SEG_BP[4] = { 136999999, 174000000, 399999999, 450000000 };

/// Stock's signature at EEPROM 0x3FB70 (FUN_fff1f4c7)
constexpr char SIGNATURE[] = "DX3484 V0.20    ";

/// APC temperature steps, ROM 0xFFFAFAF0: the first row whose threshold the
/// TEMP reading reaches; VHF then UHF counts (4.2, 3.4)
struct ApcTemp {
    uint8_t threshold;
    int8_t vhf;
    int8_t uhf;
};
constexpr ApcTemp APC_TEMP[] = {
    { 147, 1, 1 },  { 115, 0, 0 },  { 83, -1, -2 }, { 55, -2, -4 },
    { 33, -3, -6 }, { 18, -4, -8 }, { 9, -5, -10 }, { 0, -6, -12 },
};

/// reg 6/7 trim rows, ROM 0xFFFC8F48: from the threshold, the trim of one
/// side (0 cold, 1 hot) is added that many times (4.4)
struct ModTemp {
    uint8_t threshold;
    uint8_t side;
    uint8_t count;
};
constexpr ModTemp MOD_TEMP[] = {
    { 0xF1, 1, 7 }, { 0xEC, 1, 6 }, { 0xE5, 1, 5 }, { 0xDB, 1, 4 },
    { 0xCD, 1, 3 }, { 0xBA, 1, 2 }, { 0xA1, 1, 1 }, { 0x45, 1, 0 },
    { 0x2C, 0, 1 }, { 0x1A, 0, 2 }, { 0x0E, 0, 3 }, { 0x07, 0, 4 },
    { 0x00, 0, 5 },
};

/**
 * Stock's two-point line, FUN_fff6684e (3.1): v_lo at f_lo, v_hi at f_hi,
 * frequencies in 256 Hz steps, a signed division truncating toward zero,
 * extrapolating outside the points, and anything outside 0-255 as 255.
 */
uint8_t line(uint32_t fHi, uint32_t fLo, uint32_t f, uint8_t vHi, uint8_t vLo)
{
    const int32_t num = (static_cast<int32_t>(f - fLo) >> 8)
                      * static_cast<int16_t>(vHi - vLo);
    const int32_t den = static_cast<int32_t>(fHi - fLo) >> 8;
    const int32_t v = ((den != 0) ? (num / den) : num) + vLo;

    return (static_cast<uint32_t>(v) > 255) ? 255 : static_cast<uint8_t>(v);
}

uint8_t clamp8(int v)
{
    return (v < 0) ? 0 : ((v > 255) ? 255 : static_cast<uint8_t>(v));
}

} // namespace

unsigned calSegment(uint32_t hz)
{
    unsigned s = 0;
    while ((s < 4) && (hz > SEG_BP[s]))
        s++;

    return s;
}

bool Calibration::signatureOk(const uint8_t sig[SIGNATURE_LEN])
{
    return std::memcmp(sig, SIGNATURE, SIGNATURE_LEN) == 0;
}

uint32_t Calibration::be32(uint16_t off) const
{
    return (static_cast<uint32_t>(raw[off]) << 24)
         | (static_cast<uint32_t>(raw[off + 1]) << 16)
         | (static_cast<uint32_t>(raw[off + 2]) << 8) | raw[off + 3];
}

/**
 * Stock's five-point temperature curve, FUN_fff20fc7 (3.2): x at 0, E1, E2,
 * E3 and 255, y the four signed bytes at ys with 0 at E2.
 */
int Calibration::tempCurve(uint8_t temp, uint16_t ys) const
{
    const int x[5] = { 0, raw[CAL_TEMP_X], raw[CAL_TEMP_X + 1],
                       raw[CAL_TEMP_X + 2], 255 };
    const int y[5] = { static_cast<int8_t>(raw[ys]),
                       static_cast<int8_t>(raw[ys + 1]), 0,
                       static_cast<int8_t>(raw[ys + 2]),
                       static_cast<int8_t>(raw[ys + 3]) };

    if (temp >= x[4])
        return y[4];

    int i = 1;
    while (temp >= x[i])
        i++;

    const int dx = x[i] - x[i - 1];
    const int dy = y[i] - y[i - 1];
    const int u = temp - x[i - 1];
    if (dx == 0)
        return y[i - 1];

    return (dy >= 0) ? (y[i - 1] + (dy * u) / dx) : (y[i - 1] - (-dy * u) / dx);
}

/** The reg 6/7 temperature trim, FUN_fff665b7 / fff667f8 (4.4). */
uint8_t Calibration::modTrim(uint8_t v, uint16_t trims, uint8_t temp) const
{
    const ModTemp *row = &MOD_TEMP[0];
    while (temp < row->threshold)
        row++;

    const int trim = static_cast<int8_t>(raw[trims + row->side]);
    int out = v;
    for (uint8_t i = 0; i < row->count; i++)
        out = clamp8(out + trim);

    return static_cast<uint8_t>(out);
}

uint8_t Calibration::refTrim(Band band) const
{
    // Without the block: stock's ROM defaults (calibration.md 4.6)
    static const uint8_t def[2] = { 0x78, 0x83 };
    const unsigned b = static_cast<unsigned>(band);

    return valid ? raw[CAL_TRIM + b] : def[b];
}

uint8_t Calibration::squelch(Band band, uint32_t hz, bool narrow, uint8_t knob,
                             uint8_t temp) const
{
    const unsigned b = static_cast<unsigned>(band);
    const unsigned seg = calSegment(hz);
    int base = valid ? raw[CAL_SQUELCH + 10 * b + (narrow ? 5 : 0) + seg] :
                       SQUELCH_DEFAULT;

    if (knob > 37)
        base += ((knob - 37) * (255 - base)) / 91;
    if (valid)
        base += tempCurve(temp, CAL_SQL_TEMP + 20 * b + 4 * seg);

    return clamp8(base);
}

void Calibration::smeter(Band band, uint32_t hz, uint8_t pts[3]) const
{
    static const uint8_t def[3] = { 40, 90, 160 };
    const uint8_t *p = valid ?
                         &raw[CAL_SMETER + static_cast<unsigned>(band) * 15
                              + calSegment(hz) * 3] :
                         def;
    std::memcpy(pts, p, 3);
}

int Calibration::rssiDbm(Band band, uint32_t hz, uint8_t x) const
{
    uint8_t p[3];
    smeter(band, hz, p);

    // Below the first point the line runs from a reading of 0, as stock's
    // display units do (0 to 28 over 0 to p0): the receiver's own noise
    // then reads about -120 dBm, so the lowest squelch level opens
    const int d0 = (p[0] > 0) ? p[0] : 1;
    const int d01 = (p[1] > p[0]) ? (p[1] - p[0]) : 1;
    const int d12 = (p[2] > p[1]) ? (p[2] - p[1]) : 1;
    if (x < p[0])
        return -127 + (14 * x) / d0;

    return (x <= p[1]) ? (-113 + (6 * (x - p[0])) / d01) :
                         (-107 + (10 * (x - p[1])) / d12);
}

void Calibration::bpf(Band band, uint32_t hz, uint8_t out[4]) const
{
    if (!valid) {
        std::memset(out, 0x80, 4);
        return;
    }

    // Each point: 4 D/A bytes then the frequency, big-endian Hz
    auto point = [&](unsigned r, unsigned p) {
        return &raw[CAL_BPF + static_cast<unsigned>(band) * 72 + r * 24 + p * 8];
    };
    auto pointHz = [&](const uint8_t *pt) {
        return (static_cast<uint32_t>(pt[4]) << 24)
             | (static_cast<uint32_t>(pt[5]) << 16)
             | (static_cast<uint32_t>(pt[6]) << 8) | pt[7];
    };

    // The range whose span holds hz, else the nearest one
    unsigned r = 0;
    uint32_t best = UINT32_MAX;
    for (unsigned i = 0; i < 3; i++) {
        uint32_t lo = pointHz(point(i, 0)), hi = pointHz(point(i, 2));
        uint32_t d = (hz < lo) ? (lo - hz) : (hz > hi) ? (hz - hi) : 0;
        if (d < best) {
            best = d;
            r = i;
        }
    }

    // Bracketing points; clamp outside the range
    const uint8_t *a = point(r, 0), *b = point(r, 1);
    if (hz > pointHz(b)) {
        a = b;
        b = point(r, 2);
    }

    uint32_t fa = pointHz(a), fb = pointHz(b);
    if (hz <= fa || fb <= fa) {
        std::memcpy(out, a, 4);
        return;
    }
    if (hz >= fb) {
        std::memcpy(out, b, 4);
        return;
    }

    uint32_t num = (hz - fa) / 1000, den = (fb - fa) / 1000;
    for (int i = 0; i < 4; i++)
        out[i] = static_cast<uint8_t>(a[i]
                                      + (static_cast<int>(b[i]) - a[i])
                                            * static_cast<int>(num)
                                            / static_cast<int>(den));
}

uint8_t Calibration::modulation(uint8_t reg, uint32_t hz, bool narrow,
                                uint8_t temp) const
{
    if (!valid)
        return 0;

    const unsigned b = (hz >= TX_BAND_SPLIT) ? 1 : 0;
    const unsigned n = narrow ? 3 : 0;
    const uint16_t vo = ((reg == 6) ? CAL_FMS : CAL_FMB) + 6 * b + n;
    const uint16_t fo = ((reg == 6) ? CAL_FMS_HZ : CAL_FMB_HZ) + 24 * b + 4 * n;
    const uint32_t fL = be32(fo), fC = be32(fo + 4), fH = be32(fo + 8);

    // FUN_fff663d3 / fff6660d: the lower segment up to and with the centre
    const uint8_t v = (hz <= fC) ? line(fC, fL, hz, raw[vo + 1], raw[vo]) :
                                   line(fH, fC, hz, raw[vo + 2], raw[vo + 1]);

    return modTrim(v, ((reg == 6) ? CAL_FMS_TRIM : CAL_FMB_TRIM) + 2 * b, temp);
}

uint8_t Calibration::dvModulation(uint8_t reg, uint32_t hz, uint8_t temp) const
{
    if (!valid)
        return 0;

    // FUN_fff663cd's DV branch (0xfff664f7) and FUN_fff6660d's (0xfff66738):
    // three values and three frequencies per band, no narrow set, the same
    // two-point line and temperature trims as FM
    const unsigned b = (hz >= TX_BAND_SPLIT) ? 1 : 0;
    const uint16_t vo = ((reg == 6) ? CAL_DVS : CAL_DVB) + 3 * b;
    const uint16_t fo = ((reg == 6) ? CAL_DVS_HZ : CAL_DVB_HZ) + 12 * b;
    const uint32_t fL = be32(fo), fC = be32(fo + 4), fH = be32(fo + 8);

    const uint8_t v = (hz <= fC) ? line(fC, fL, hz, raw[vo + 1], raw[vo]) :
                                   line(fH, fC, hz, raw[vo + 2], raw[vo + 1]);

    return modTrim(v, ((reg == 6) ? CAL_FMS_TRIM : CAL_FMB_TRIM) + 2 * b, temp);
}

uint8_t Calibration::apc(uint32_t hz, unsigned level, uint8_t temp) const
{
    if (!valid)
        return 0;

    // FUN_fff6626f: the two points, flat or edge lines outside them
    const unsigned b = (hz >= TX_BAND_SPLIT) ? 1 : 0;
    const unsigned i = 2 * level + 6 * b;
    const uint8_t v0 = raw[CAL_APC + i], v1 = raw[CAL_APC + i + 1];
    const uint32_t f0 = be32(CAL_APC_HZ + 4 * i);
    const uint32_t f1 = be32(CAL_APC_HZ + 4 * i + 4);
    const uint32_t edgeLo = be32(CAL_APC_EDGE_HZ + 8 * b);
    const uint32_t edgeHi = be32(CAL_APC_EDGE_HZ + 8 * b + 4);
    const uint8_t offLo = raw[CAL_APC_EDGE + 2 * b];
    const uint8_t offHi = raw[CAL_APC_EDGE + 2 * b + 1];

    uint8_t v;
    if (hz < f0)
        v = line(f0, edgeLo, hz, v0, static_cast<uint8_t>(v0 + offLo));
    else if (hz <= f1)
        v = line(f1, f0, hz, v1, v0);
    else
        v = line(edgeHi, f1, hz, static_cast<uint8_t>(v1 + offHi), v1);

    // FUN_fff66319: the temperature step
    const ApcTemp *row = &APC_TEMP[0];
    while (temp < row->threshold)
        row++;

    return clamp8(v + (b ? row->uhf : row->vhf));
}

uint8_t Calibration::idetLimit(uint32_t hz) const
{
    return valid ? raw[CAL_IDET + ((hz >= TX_BAND_SPLIT) ? 1 : 0)] :
                   IDET_DEFAULT;
}

uint8_t Calibration::toneLevel(uint32_t hz, bool narrow) const
{
    // Stock FUN_fff5ef5b: + 2 from 300 MHz, + 1 for FM-N
    if (!valid)
        return TONE_LEVEL_DEFAULT;
    return raw[CAL_TONE + ((hz >= TX_BAND_SPLIT) ? 2 : 0) + (narrow ? 1 : 0)];
}

uint8_t Calibration::dtmfLevel(uint32_t hz, bool narrow) const
{
    // Stock FUN_fff243aa: + 2 in its 375-550 MHz band, + 1 for FM-N
    if (!valid)
        return DTMF_LEVEL_DEFAULT;
    const bool uhf = (hz >= 375000000) && (hz < 550000001);
    return raw[CAL_DTMF + (uhf ? 2 : 0) + (narrow ? 1 : 0)];
}

} // namespace id5100

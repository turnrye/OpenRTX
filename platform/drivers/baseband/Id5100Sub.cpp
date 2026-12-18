/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 SUB register image and expander words. See Id5100Sub.hpp.
 */
#include "Id5100Sub.hpp"

namespace id5100
{

namespace
{

constexpr uint32_t IF_A = 38850000;     // Band A 1st IF.
constexpr uint32_t IF_B = 46350000;     // Band B 1st IF.
constexpr uint32_t PARKED = 1000000000; // SUB's "receiver off" frequency.

// Stock tables from the MAIN image (u32 Hz breakpoints, normal heterodyne).
constexpr uint32_t RX_BP_A[8] = { 118000000, 160000000, 174000001, 375000000,
                                  400000000, 450000001, 470000001, 550000001 };
constexpr uint32_t RX_BP_B[8] = { 118000000, 144000000, 174000001, 375000000,
                                  400000000, 450000001, 470000001, 550000001 };
constexpr uint8_t RX_E[8] = { 0x00, 0x90, 0xB0, 0x00, 0x6C, 0x4C, 0x48, 0x68 };
constexpr uint32_t TX_BP[4] = { 137000000, 174000001, 400000000, 470000001 };
constexpr uint8_t TX_E_A[4] = { 0x00, 0x80, 0x00, 0x00 };
constexpr uint8_t TX_E_B[4] = { 0x00, 0x00, 0x00, 0x60 };
constexpr uint32_t LO_BP_A[7] = { 118000000, 160000000, 174000001, 375000000,
                                  400000000, 470000001, 550000001 };
constexpr uint32_t LO_BP_B[7] = { 118000000, 144000000, 174000001, 375000000,
                                  400000000, 470000001, 550000001 };
constexpr uint8_t LO_MODE[7] = { 0, 0, 0, 0, 0, 1, 1 };

// E-byte bits.
constexpr uint8_t E_VVCOC = 0x80, E_UVCOC = 0x40, E_VCOSHIFT = 0x20;
constexpr uint8_t E_VR5C = 0x10, E_UR5C = 0x08, E_400S = 0x04;

// SUB step selectors (regs 0x14-0x16; rx610-radio-control.md 3.4).
enum : uint8_t {
    STEP_5K = 0,
    STEP_6K25 = 1,
};

/*
 * The SUB sets N = round(LO / step), so a frequency off the step's grid is
 * rounded to it. Stock takes the step from the channel's tuning step; we
 * pick the one whose grid holds the frequency: 5 kHz, else 6.25 kHz, which
 * covers the 12.5 and 6.25 kHz channels. Both IFs and both references are
 * multiples of each.
 */
uint8_t stepFor(uint32_t hz)
{
    if (((hz % 5000) == 0) || ((hz % 6250) != 0))
        return STEP_5K;

    return STEP_6K25;
}

template <size_t N>
size_t segment(const uint32_t (&bp)[N], uint32_t hz)
{
    size_t idx = 0;
    while (idx < N && bp[idx] <= hz)
        idx++;

    return (idx == N) ? 0 : idx;
}

} // namespace

SubRegs::SubRegs() : shadowValid(false)
{
    // Stock reset image (FUN_fff5d464), band A/B parked, everything muted.
    put32(0x00, IF_A);
    put32(0x04, IF_B);
    put32(0x08, PARKED);
    put32(0x0C, PARKED);
    put32(0x10, 0);
    regs[0x14] = STEP_5K;
    regs[0x15] = STEP_5K;
    regs[0x16] = STEP_5K;
    regs[0x17] = 0;
    regs[0x18] = 0x09; // MIC1, MIC2; MAIN_DASEL = 0 (analog FM)
    regs[0x19] = 0x02; // MICMUTE in RX
    regs[0x1A] = 0x01; // AF_SW, both squelch gates closed
    regs[0x1B] = 0x3B; // CLSFT1/2, both AFMUTE, DCSFT
    regs[0x1C] = 0x80;
    regs[0x1D] = 0x80;
    regs[0x1E] = 0x00;

    for (size_t i = 0; i < SUB_REGS; i++)
        shadow[i] = 0;
}

uint32_t SubRegs::get32(size_t idx) const
{
    return (static_cast<uint32_t>(regs[idx]) << 24)
         | (static_cast<uint32_t>(regs[idx + 1]) << 16)
         | (static_cast<uint32_t>(regs[idx + 2]) << 8) | regs[idx + 3];
}

void SubRegs::put32(size_t idx, uint32_t v)
{
    regs[idx] = static_cast<uint8_t>(v >> 24);
    regs[idx + 1] = static_cast<uint8_t>(v >> 16);
    regs[idx + 2] = static_cast<uint8_t>(v >> 8);
    regs[idx + 3] = static_cast<uint8_t>(v);
}

void SubRegs::setRx(Band band, uint32_t hz)
{
    bool a = (band == Band::A);
    uint8_t mode = 0;

    if (hz == 0)
        hz = PARKED;
    else
        mode = a ? LO_MODE[segment(LO_BP_A, hz)] :
                   LO_MODE[segment(LO_BP_B, hz)];

    put32(a ? 0x08 : 0x0C, hz);
    regs[a ? 0x14 : 0x15] = stepFor(hz);

    // 0x17: b0-2 band A LO mode, b4-6 band B LO mode; PLL SW bits only in
    // the reverse-heterodyne set, which we don't use. While this band
    // transmits, its mode is the TX one setTx() put there.
    const bool txMode = (regs[0x1E] & 0x01) != 0;
    const bool txA = get32(0x10) < 400000000;
    if (txMode && (txA == a))
        return;

    uint8_t shift = a ? 0 : 4;
    regs[0x17] = static_cast<uint8_t>((regs[0x17] & ~(0x0F << shift))
                                      | (mode << shift));
}

void SubRegs::setTx(uint32_t hz)
{
    put32(0x10, hz);
    regs[0x16] = stepFor(hz);

    /* The SUB computes the TX PLL's LO from f_TX and the LO mode field of
     * the TX band (reg 0x17). Without this, a UHF key inherited the parked
     * band's mode 0 and asked for 446 + IF -- outside the UHF VCO, and the
     * lock never came (bench: P8 bit 2 low through every key attempt).
     * The unkey's apply() restores the receive modes via setRx. */
    bool a = hz < 400000000;
    uint8_t mode = LO_MODE[segment(a ? LO_BP_A : LO_BP_B, hz)];
    uint8_t shift = a ? 0 : 4;
    regs[0x17] = static_cast<uint8_t>((regs[0x17] & ~(0x0F << shift))
                                      | (mode << shift));
}

void SubRegs::setToneFilter(bool on)
{
    /* Reg 0x1A b5, DTCS_SEL: switches C523 in the tone ladder that sums
     * the D/A's tone into the modulator. Stock sets it while sending. */
    regs[0x1A] = static_cast<uint8_t>((regs[0x1A] & ~0x20) | (on ? 0x20 : 0));
}

void SubRegs::setMicMuteBit(uint8_t bit)
{
    /* Reg 0x19 b1, the MICMUTE net: which level passes the mic is exactly
     * what the bench is deciding, so this sets the raw bit as given. */
    regs[0x19] = static_cast<uint8_t>((regs[0x19] & ~0x02) | (bit ? 0x02 : 0));
}

void SubRegs::setDvPath(bool dv)
{
    /* Reg 0x18 b1, MAIN_DASEL: IC104 sw4 takes the modulator's input from
     * the SC-1445 TX DAC (the DSP) and sw3, through Q108, drops the FM mic
     * chain (audio-paths.md (a)). Stock: FUN_fff647e3, mode 5 (DV). */
    regs[0x18] = static_cast<uint8_t>((regs[0x18] & ~0x02) | (dv ? 0x02 : 0));
}

void SubRegs::setTxMode(bool tx)
{
    /* Reg 0x1E b0 is the TX permit -- the only bit here. Reg 0x19 b1 is
     * the MICMUTE net into IC104's series switch, and the bench settled
     * its polarity live (2026-12-14): keyed, speaking, flipping the bit
     * by radio command -- the voice is on the air with the bit SET. The
     * service manual's "H = Mute" label is backwards; stock's value is 1
     * in receive and transmit alike, so this never touches the bit: the
     * init image's 1 simply stays.
     */
    regs[0x1E] = static_cast<uint8_t>((regs[0x1E] & ~0x01) | (tx ? 0x01 : 0));
}

void SubRegs::setTrim(uint8_t a, uint8_t b)
{
    regs[0x1C] = a;
    regs[0x1D] = b;
}

void SubRegs::setSquelchOpen(Band band, bool open)
{
    uint8_t bit = (band == Band::A) ? 0x08 : 0x10;
    regs[0x1A] = static_cast<uint8_t>(open ? (regs[0x1A] | bit) :
                                             (regs[0x1A] & ~bit));
}

void SubRegs::setDspAudio(Band band, bool on)
{
    /* L_DASEL is reg 0x1A b2, R_DASEL reg 0x19 b4: IC111 takes that band's
     * speaker audio from the PCM3008 DAC, the DSP (dsp-beep-playback.md
     * 5.3, stock FUN_fff5d842 / fff5d7ea) */
    const size_t reg = (band == Band::A) ? 0x1A : 0x19;
    const uint8_t bit = (band == Band::A) ? 0x04 : 0x10;
    regs[reg] = static_cast<uint8_t>(on ? (regs[reg] | bit) :
                                          (regs[reg] & ~bit));
}

void SubRegs::setAudio(Band band, bool on)
{
    uint8_t bit = (band == Band::A) ? 0x08 : 0x10;
    regs[0x1B] = static_cast<uint8_t>(on ? (regs[0x1B] & ~bit) :
                                           (regs[0x1B] | bit));
}

void SubRegs::invalidate()
{
    shadowValid = false;
}

size_t SubRegs::nextFrame(uint8_t *out)
{
    size_t first = 0;
    size_t last = SUB_REGS - 1;

    if (shadowValid) {
        while (first < SUB_REGS && regs[first] == shadow[first])
            first++;

        if (first == SUB_REGS)
            return 0;

        while (regs[last] == shadow[last])
            last--;
    }

    for (size_t i = first; i <= last; i++)
        shadow[i] = regs[i];

    shadowValid = true;
    return subEncode(static_cast<uint8_t>(first), &regs[first],
                     last - first + 1, out);
}

size_t subEncode(uint8_t idx, const uint8_t *data, size_t n, uint8_t *out)
{
    size_t o = 0;

    out[o++] = 0xFC;
    out[o++] = idx;
    for (size_t i = 0; i < n; i++) {
        if (data[i] >= 0xFB) {
            out[o++] = 0xFF;
            out[o++] = data[i] & 0x0F;
        } else {
            out[o++] = data[i];
        }
    }

    out[o++] = 0xFE;
    return o;
}

void expanderWords(uint32_t rxA, uint32_t rxB, bool narrowA, bool narrowB,
                   uint32_t txHz, uint8_t out[3], bool keepB, int forceA,
                   int forceB)
{
    bool txA = (txHz != 0) && (txHz < 400000000);
    bool txB = (txHz != 0) && !txA;
    uint8_t eA = (rxA != 0) ? RX_E[segment(RX_BP_A, rxA)] : 0;
    uint8_t eB = (rxB != 0) ? RX_E[segment(RX_BP_B, rxB)] : 0;
    if ((rxA != 0) && (forceA >= 0))
        eA = static_cast<uint8_t>(forceA);
    if ((rxB != 0) && (forceB >= 0))
        eB = static_cast<uint8_t>(forceB);

    // In TX the transmitting band's VCO follows the TX table, its front end is off.
    if (txA)
        eA = TX_E_A[segment(TX_BP, txHz)];
    if (txB)
        eB = TX_E_B[segment(TX_BP, txHz)];

    bool onA = (rxA != 0) || txA;
    bool onB = (rxB != 0) || txB || keepB;
    if (keepB && (rxB == 0) && !txB) {
        // Parked but powered, as stock runs band B: its V and U VCOs on
        eB = E_VVCOC | E_UVCOC | E_VR5C | E_UR5C;
    }

    // IC317: R_R5C R_400S R_UR5C R_VR5C L_UR5C L_400S L_VR5C L_R5C
    out[0] = static_cast<uint8_t>(
        (onB ? 0x80 : 0) | ((eB & E_400S) ? 0x40 : 0)
        | ((eB & E_UR5C) ? 0x20 : 0) | ((eB & E_VR5C) ? 0x10 : 0)
        | ((eA & E_UR5C) ? 0x08 : 0) | ((eA & E_400S) ? 0x04 : 0)
        | ((eA & E_VR5C) ? 0x02 : 0) | (onA ? 0x01 : 0));

    // IC316: nc R_AMC R_WN_SEL R_PLLSW L_AMC L_WN_SEL L_MODMUTE L_PLLSW
    out[1] = static_cast<uint8_t>(0x40 | (narrowB ? 0x20 : 0) | 0x10 | 0x08
                                  | (narrowA ? 0x04 : 0) | (txA ? 0x02 : 0)
                                  | 0x01);

    // IC315: R_MODMUTE R_VCOSHIFT R_UVCOC R_VVCOC L_VCOSHIFT L_VVCOC L_UVCOC LOSW
    out[2] = static_cast<uint8_t>(
        (txB ? 0x80 : 0) | ((eB & E_VCOSHIFT) ? 0x40 : 0)
        | ((eB & E_UVCOC) ? 0x20 : 0) | ((eB & E_VVCOC) ? 0x10 : 0)
        | ((eA & E_VCOSHIFT) ? 0x08 : 0) | ((eA & E_VVCOC) ? 0x04 : 0)
        | ((eA & E_UVCOC) ? 0x02 : 0));
}

bool txAllowed(uint32_t hz)
{
    // Stock's wide TX table, ROM 0xFFFCC2B4: 137-174 and 400-470 MHz, which
    // FUN_fff45077 picks when the region straps D310/D312 are absent (the
    // narrow 144-148 / 430-450 MHz table is ROM 0xFFFCC2C4). Inside the PA
    // modules' ratings, RA60H1317M1A 135-175 MHz and RA60H4047M1 400-470 MHz
    // (service manual parts list); the APC runs on stock's edge lines there.
    return ((hz >= 137000000) && (hz <= 174000000))
        || ((hz >= 400000000) && (hz <= 470000000));
}

} // namespace id5100

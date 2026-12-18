/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main unit: register image of the SUB CPU (H8S) that runs the PLLs,
 * and the band-switch words of the CD4094 expanders. Pure logic, no I/O: the
 * caller clocks the bytes out (SUB: port H bit-bang, expanders: DATA/CK).
 * Source: reverse engineering of the stock MAIN firmware (SUB link and
 * expander tables).
 */
#ifndef ID5100_SUB_HPP
#define ID5100_SUB_HPP

#include <cstddef>
#include <cstdint>

namespace id5100
{

static constexpr size_t SUB_REGS = 0x1F; ///< Registers 0x00..0x1E.
static constexpr size_t SUB_FRAME_MAX = 2 + 2 * SUB_REGS + 1;

enum class Band : uint8_t {
    A = 0, ///< Left receiver, PLL A (also VHF TX).
    B = 1  ///< Right receiver, PLL B (also UHF TX).
};

/**
 * SUB register image with a shadow of what the SUB last received, so only the
 * changed span goes out.
 */
class SubRegs
{
public:
    SubRegs();

    /**
     * Set the receive frequency of a band; also picks its LO mode.
     *
     * @param band: receiver.
     * @param hz: frequency in Hz, 0 parks the receiver at 1 GHz.
     */
    void setRx(Band band, uint32_t hz);

    /**
     * Set the transmit frequency (used by the SUB only in TX mode).
     *
     * @param hz: frequency in Hz.
     */
    void setTx(uint32_t hz);

    /**
     * Write reg 0x19's MICMUTE bit raw (a bench diagnostic: which level
     * passes the mic is the question under test).
     *
     * @param bit: 1 sets the bit, 0 clears it.
     */
    void setMicMuteBit(uint8_t bit);

    /**
     * Reg 0x1A b5, DTCS_SEL: the tone ladder's filter switch, set while
     * a CTCSS/DTCS tone is being sent.
     *
     * @param on: true while sending.
     */
    void setToneFilter(bool on);

    /**
     * Route the modulator's input: the DSP's TX DAC (DV, MAIN_DASEL = 1)
     * or the FM mic chain.
     *
     * @param dv: true for the DV path.
     */
    void setDvPath(bool dv);

    /**
     * Enter or leave TX mode; the SUB retunes the TX PLL.
     *
     * @param tx: true for TX.
     */
    void setTxMode(bool tx);

    /**
     * Set the reference oscillator trims from the EEPROM calibration.
     *
     * @param a: band A trim (EEPROM 0x3FB80).
     * @param b: band B trim (EEPROM 0x3FB81).
     */
    void setTrim(uint8_t a, uint8_t b);

    /**
     * Open or close a band's squelch gate (x_RMUTE).
     *
     * @param band: receiver.
     * @param open: true to pass audio.
     */
    void setSquelchOpen(Band band, bool open);

    /**
     * Take a band's speaker audio from the DSP's DAC instead of its
     * receiver (x_DASEL).
     *
     * @param band: receiver.
     * @param on: true for the DSP.
     */
    void setDspAudio(Band band, bool on);

    /**
     * Enable or mute a band's audio (x_AFMUTE).
     *
     * @param band: receiver.
     * @param on: true to enable.
     */
    void setAudio(Band band, bool on);

    /**
     * Build the next frame for the SUB: the changed span, escaped.
     *
     * @param out: at least SUB_FRAME_MAX bytes.
     * @return frame length, 0 when the SUB is up to date.
     */
    size_t nextFrame(uint8_t *out);

    /**
     * Forget what the SUB holds, so the next frame carries every register.
     */
    void invalidate();

    /**
     * Read a register (for tests and diagnostics).
     *
     * @param idx: register index.
     * @return value.
     */
    uint8_t reg(size_t idx) const
    {
        return regs[idx];
    }

private:
    uint32_t get32(size_t idx) const;
    void put32(size_t idx, uint32_t v);

    uint8_t regs[SUB_REGS];
    uint8_t shadow[SUB_REGS];
    bool shadowValid;
};

/**
 * Encode a SUB register write: FC idx data... FE, bytes >= 0xFB escaped.
 *
 * @param idx: first register.
 * @param data: values.
 * @param n: count.
 * @param out: at least 2 + 2n + 1 bytes.
 * @return frame length.
 */
size_t subEncode(uint8_t idx, const uint8_t *data, size_t n, uint8_t *out);

/**
 * Compute the three expander bytes, in shift order (first byte lands in IC317).
 *
 * @param rxA: band A RX frequency in Hz, 0 = receiver off.
 * @param rxB: band B RX frequency in Hz, 0 = receiver off.
 * @param narrowA: band A narrow IF filter.
 * @param narrowB: band B narrow IF filter.
 * @param txHz: transmit frequency in Hz, 0 = receive.
 * @param out: three bytes.
 * @param keepB: band B powered while parked, as stock runs it.
 * @param forceA: band A's E byte (VCO and front-end enables) instead of
 * the table's while it receives, -1 for the table; for the VCO reach and
 * filter surveys.
 * @param forceB: the same for band B.
 */
void expanderWords(uint32_t rxA, uint32_t rxB, bool narrowA, bool narrowB,
                   uint32_t txHz, uint8_t out[3], bool keepB = false,
                   int forceA = -1, int forceB = -1);

/**
 * Check whether a frequency is one we allow the radio to transmit on.
 *
 * @param hz: frequency in Hz.
 * @return true for 137-174 MHz and 400-470 MHz, stock's wide TX table.
 */
bool txAllowed(uint32_t hz);

} // namespace id5100

#endif // ID5100_SUB_HPP

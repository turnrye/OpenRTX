/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main unit: direct-carrier FSK (FT8, Q65, JT65, RTTY, QRSS) driven
 * from a computer over the [DATA] console, and the discriminator stream for
 * receiving them.
 *
 * Transmit: a host uploads a symbol table, then the engine keys a data
 * carrier (Radio::transmitData(): Low power, mic off, no CTCSS) on a 5 kHz
 * PLL grid point and plays the table on the TCXO trim (REFC) and,
 * optionally, the modulator D/A (DA0), from its own thread on the 1 ms
 * tick: the timing never depends on the serial line (Id5100Fsk.hpp).
 *
 * Safety, enforced here whatever the host sends:
 * - TX builds only (CONFIG_ID5100_TX), and the carrier's whole excursion
 *   inside 144-148 or 420-450 MHz;
 * - Low power always;
 * - a ceiling on each key-up, 30 s by default, at most 120 s;
 * - a table plays to its end, or stops on any console byte but LF, on the
 *   mic's PTT, on "fsk stop", or when something else unkeys;
 * - only from FM idle: refused while the radio transmits or PTT is held;
 * - at unkey REFC goes back to the calibration's value and DA0 to
 *   mid-scale, and the mic back on the modulator.
 *
 * Receive: the band's tone line (L_DTCSIN AN12 / R_DTCSIN AN1), the FM
 * detector through the CTCSS low-pass with no series capacitor (service
 * manual p51: IC119 -> R506 / R499 / R492 68k -> Q126 -> R488 / R470),
 * follows the carrier's offset from the channel down to DC. The stream
 * sends it to the host, which decodes.
 *
 * The DSP path, with the id5100-dsp firmware's FSK feature (dsp_fsk.h):
 * the host loads a table of 4-bit symbols into the DSP and a level (mHz
 * from the carrier) per symbol value; the engine keys a data carrier on
 * the DV path (MAIN_DASEL: the SC-1445 TX DAC into the modulator, flat to
 * about 11.6 kHz, AC-coupled), REFC holds the carrier's mean, and the DSP
 * plays the table on its own clock: the fast modes (MSK144, POCSAG, 9600
 * bd, PSK31's phase pulses). The same limits hold. And the DSP's capture of
 * a band's discriminator (the PCM3008, 24 kHz, about 3 Hz of high-pass:
 * dsp-hardware.md 2.1), decimated on the DSP, streams to the host.
 *
 * Built with -Did5100_digimodes=true (CONFIG_ID5100_DIGIMODES) only;
 * without it the hooks below are empty and "fsk" answers "fsk ERR off".
 */
#ifndef FSK_H
#define FSK_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>

/**
 * Why a key-up or a stream ended.
 */
enum class FskEnd : uint8_t {
    NONE = 0, ///< Still running, or never ran
    DONE,     ///< The table played out
    STOP,     ///< fsk stop
    BYTE,     ///< A console byte
    PTT,      ///< The mic's PTT
    TIMEOUT,  ///< The key-up ceiling
    NOLOCK,   ///< The TX PLL did not lock, nothing was keyed
    UNKEYED,  ///< Something else unkeyed the transmitter
    POWER,    ///< The radio is powering off
    DSP,      ///< The DSP refused, stopped early or never reported the end
};

#ifdef CONFIG_ID5100_DIGIMODES

/**
 * Start the engine's thread. Call once, after the radio is up.
 */
void fsk_init();

/**
 * Set one of a band's calibration values.
 *
 * @param band: 0 band A (VHF, REFC reg 0x1C), 1 band B (UHF, reg 0x1D).
 * @param key: 'k' REFC mHz per count, 'c' REFC centre (-1: the stock
 * calibration's), 'd' DA0 mHz per count (0: DA0 unused), 't' DA0 time
 * constant in ms (0: no pre-compensation), 'g' SC-1445 reg 6 while keyed
 * (-1: the stock calibration's).
 * @param value: the value.
 * @return 0, -EINVAL for a key or value out of range, -EBUSY while keyed.
 */
int fsk_setParam(uint8_t band, char key, int32_t value);

/**
 * Print a band's calibration values.
 *
 * @param band: 0 or 1.
 * @param out: buffer.
 * @param n: its size.
 */
void fsk_params(uint8_t band, char *out, size_t n);

/**
 * Set the ceiling on a key-up.
 *
 * @param seconds: 1-120.
 * @return 0 or -EINVAL.
 */
int fsk_setMaxKey(uint32_t seconds);

/**
 * Key a steady calibration carrier at Low, REFC at the band's centre, DA0
 * at mid-scale; fsk_calSet() then moves them. The ceiling applies, console
 * bytes do not stop it.
 *
 * @param hz: carrier, on the 5 kHz grid.
 * @return 0, -ENOTSUP in a receive-only build, -EINVAL off the grid,
 * -EPERM outside the bands, -EBUSY when not idle.
 */
int fsk_cal(uint32_t hz);

/**
 * Move the calibration carrier.
 *
 * @param trim: REFC 0-255, or -1 to leave it.
 * @param da: DA0 from mid-scale, -511..511, or INT32_MIN to leave it.
 * @return 0, -EINVAL out of range, -ENOTCONN when not in calibration.
 */
int fsk_calSet(int32_t trim, int32_t da);

/**
 * Start a new symbol table.
 *
 * @param mode: the mode's name, for the status (ft8, rtty...).
 * @param unitUs: the time unit, us.
 * @param spacingMilliHz: the tone spacing, mHz.
 * @param count: symbols to come.
 * @param rampMs: transition time, ms.
 * @return 0, -EINVAL, -EBUSY while keyed.
 */
int fsk_load(const char *mode, uint32_t unitUs, int32_t spacingMilliHz,
             size_t count, uint32_t rampMs);

/**
 * Append symbols, four hex digits each: tone, then units.
 *
 * @param hex: the digits.
 * @return the symbols loaded so far, -EINVAL for bad hex, -ENOSPC past the
 * count, -EBUSY while keyed.
 */
int fsk_symbols(const char *hex);

/**
 * @param count: symbols loaded.
 * @param expected: symbols declared.
 * @return CRC-16/CCITT-FALSE of the loaded symbols.
 */
uint16_t fsk_checksum(size_t *count, size_t *expected);

/**
 * Key at Low and play the table.
 *
 * @param hz: carrier, on the 5 kHz grid.
 * @param offsetHz: tone 0's offset from the carrier, Hz.
 * @param delayMs: time from now to the first symbol; the carrier holds
 * the first tone meanwhile.
 * @return the table's duration in ms, -ENOTSUP in a receive-only build,
 * -EINVAL off the grid or with no REFC calibration, -EPERM outside the
 * bands, -ENODATA for an incomplete table, -ERANGE past REFC's range,
 * -E2BIG past the ceiling, -EBUSY when not idle.
 */
int fsk_go(uint32_t hz, int32_t offsetHz, uint32_t delayMs);

/**
 * Stream a band's discriminator (tone line) until a console byte: lines
 * "R <seq> <25 samples>", each four hex digits, the sum of 16 A/D
 * readings at 1 kHz, so 250 samples per second.
 *
 * @param band: 0 or 1.
 * @return 0, or -EBUSY when not idle.
 */
int fsk_rx(uint8_t band);

/**
 * End what is running.
 *
 * @param why: the reason to report.
 */
void fsk_stop(FskEnd why);

/**
 * The console saw a byte: any but LF ends a playing table or a stream.
 *
 * @param c: the byte.
 * @return true when it stopped one.
 */
bool fsk_consoleByte(uint8_t c);

/**
 * @return true while keyed, armed or streaming.
 */
bool fsk_busy();

/**
 * @return true when the console's commands may run now: idle, or a
 * calibration carrier (which the console moves); false while a table plays
 * or the stream runs, or while either is stopping.
 */
bool fsk_takesCommands();

/**
 * Print the engine's state.
 *
 * @param out: buffer.
 * @param n: its size.
 */
void fsk_status(char *out, size_t n);

/**
 * Take the line that reports the end of the last run, once.
 *
 * @param out: buffer.
 * @param n: its size.
 * @return true when there was one.
 */
bool fsk_takeEnd(char *out, size_t n);

/**
 * This unit's identity for the host's calibration files: the CRC-32 of the
 * factory calibration block (EEPROM 0x3FB80, 588 bytes), unique per unit.
 *
 * @param crc: the CRC.
 * @param factory: true when the block is the factory's (signed).
 * @return 0.
 */
int fsk_unitId(uint32_t *crc, bool *factory);

/**
 * Print the DSP's FSK state ("fsk dsp ...").
 *
 * @return 0, -ENODEV without the id5100-dsp firmware or its FSK feature.
 */
int fsk_dspInfo(char *out, size_t n);

/**
 * Start a DSP table: the DSP leaves M17 (or idle) for its FSK TX mode with
 * an empty table, until fsk_drel(), fsk_drx() or the next load.
 *
 * @param mode: the mode's name, for the status.
 * @param periodNs: symbol period, ns (20.8 us .. 1.36 s).
 * @param rampNs: raised-cosine transition, ns, at most the period.
 * @param count: symbols to come, up to the DSP's capacity.
  * @param tauMs: the DV path's AC-coupling pre-compensation, 0 off.
 * @param bits: symbol width, 4 (fsk dsym: a hex digit each) or 8 (two hex
 * digits each, 0-127: 65 tones and more; the DSP's feature 2).
 * @return 0, -EINVAL, -ENOSPC past the capacity, -ENODEV, -EPROTO for 8
 * bits on a feature-1 DSP, -EIO, -EBUSY.
 */
int fsk_dload(const char *mode, uint32_t periodNs, uint32_t rampNs,
              uint32_t count, uint32_t tauMs, uint32_t bits = 4);

/**
  * Append symbols: one hex digit each (0-F), or two with 8-bit symbols.
 *
 * @return symbols loaded so far, -EINVAL, -ENOSPC, -ENODATA with no
 * fsk_dload(), -EIO, -EBUSY.
 */
int fsk_dsym(const char *hex);

/**
 * Check the DSP's table against what was sent.
 *
 * @param out: " <have>/<want> <crc> dsp <loaded> <crc>".
 * @return 0 when they match, -EIO when not, -ENODATA, -ENODEV.
 */
int fsk_dsum(char *out, size_t n);

/**
  * Set the levels: symbol value first + i moves the carrier mhz[i] from
 * where REFC holds it. first 0 starts the table again; else it continues
 * it from its end (several console lines for 65 levels). Over 16 needs the
 * DSP's feature 2 (fsk dgo says -EPROTO otherwise).
 *
 * @return the levels set so far, -EINVAL, -EBUSY.
 */
int fsk_dlev(const int32_t *mhz, size_t count, size_t first = 0);

/**
 * Key on the DV path at Low and have the DSP play its table.
 *
 * @param hz: carrier, on the 5 kHz grid.
 * @param refc: REFC counts from the centre while keyed (the mean; 0 needs
 * no REFC calibration).
 * @param delayMs: time to the first symbol.
 * @param repeat: plays of the table in a row (1-65535).
 * @return the play's duration, ms; -ENOTSUP in a receive-only build,
 * -ENODATA with no full table or the DSP taken back, -EDOM with no DSP
 * (or REFC) calibration, -ERANGE for a level past the DAC or REFC's range,
 * -EPERM outside the bands, -E2BIG past the ceiling, -EBUSY.
 */
int fsk_dgo(uint32_t hz, int32_t refc, uint32_t delayMs, uint32_t repeat);

/**
 * Stream a band's discriminator through the DSP until a console byte:
 * lines "D <line> <25 samples>", four hex digits each (int16, the DSP's
 * capture units), and "G <frames lost>" when the DSP loses some.
 *
 * @param band: 0 or 1.
 * @param decim: from 24 kHz, at least 32 (750 S/s) for the console.
 * @return the sample rate, -EINVAL, -ENODEV, -EBUSY.
 */
int fsk_drx(uint8_t band, uint32_t decim);

/**
 * Give the DSP back to M17 (or idle) after fsk_dload().
 *
 * @return 0, -EBUSY.
 */
int fsk_drel();

#else  // !CONFIG_ID5100_DIGIMODES

// Without the digital modes: nothing runs, the console runs everything
inline void fsk_init()
{
}
inline void fsk_stop(FskEnd)
{
}
inline bool fsk_consoleByte(uint8_t)
{
    return false;
}
inline bool fsk_busy()
{
    return false;
}
inline bool fsk_takesCommands()
{
    return true;
}
inline bool fsk_takeEnd(char *, size_t)
{
    return false;
}

#endif // CONFIG_ID5100_DIGIMODES

#endif // FSK_H

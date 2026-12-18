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
};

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

#endif // FSK_H

/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main unit radio section: the two receivers (A = left, B = right),
 * FM only. A Receiver tunes through the SUB CPU, switches its front end with
 * the CD4094 expanders, sets its noise squelch threshold in the SC-1445 and
 * gates its audio with the SUB's x_RMUTE (squelch) and x_AFMUTE (audio path)
 * and the M61545 volume. A background thread debounces L_SQL / R_SQL and
 * pushes changes to the hardware.
 */
#ifndef ID5100_RADIO_HPP
#define ID5100_RADIO_HPP

#include <cstdint>
#include <pthread.h>
#include "Id5100Sub.hpp"

namespace id5100
{

/**
 * Calibration block read from the EEPROM (588 bytes at 0x3FB80).
 */
struct Calibration {
    static constexpr uint32_t EEPROM_ADDR = 0x3FB80;
    static constexpr uint16_t SIZE = 588;

    uint8_t raw[SIZE];
    bool valid; ///< False if unreadable or blank: defaults are used.

    /** Reference oscillator trim of a band (SUB regs 0x1C/0x1D). */
    uint8_t refTrim(Band band) const;

    /** Noise squelch threshold for a band, frequency and IF width. */
    uint8_t squelch(Band band, uint32_t hz, bool narrow) const;

    /** The three S-meter ADC points (8-bit) of a band at a frequency. */
    void smeter(Band band, uint32_t hz, uint8_t pts[3]) const;

    /**
     * RX band-pass filter varactor settings of a band at a frequency
     * (R2A20169 ch 1-4 for band A, 10-7 for band B), interpolated from the
     * tracking table: per band, 3 ranges of 3 points {4 D/A bytes, u32 Hz}.
     */
    void bpf(Band band, uint32_t hz, uint8_t out[4]) const;

    /**
     * The CTCSS level for a TX frequency, the same for every tone
     * (tone-encode.md: EEPROM 0x3FC78, by band and FM/FM-N).
     */
    uint8_t toneLevel(uint32_t hz, bool narrow) const;

    /** The DTMF level for a TX frequency (EEPROM 0x3FC80, likewise). */
    uint8_t dtmfLevel(uint32_t hz, bool narrow) const;
};

class Radio;

/**
 * One of the two receivers.
 */
class Receiver
{
public:
    /**
     * Tune and switch the receiver on.
     *
     * @param hz: frequency in Hz, 118-550 MHz.
     * @return false if out of range.
     */
    bool tune(uint32_t hz);

    /**
     * Switch the receiver off (parked, front end off, muted).
     */
    void disable();

    /**
     * @return true when the receiver is on.
     */
    bool enabled() const
    {
        return freq != 0;
    }

    /**
     * @return tuned frequency in Hz, 0 when off.
     */
    uint32_t frequency() const
    {
        return freq;
    }

    /**
     * Select the IF filter.
     *
     * @param narrow: true for 12.5 kHz channels, false for 25 kHz.
     */
    void setBandwidth(bool narrow);

    /**
     * @return true for the 12.5 kHz IF filter, false for 25 kHz.
     */
    bool isNarrow() const
    {
        return narrow;
    }

    /**
     * Set the noise squelch level as the stock SQL knob does: 0..37 is the
     * calibrated threshold, higher values tighten it up to 255.
     *
     * @param level: knob position, 0-255.
     */
    void setSquelchLevel(uint8_t level);

    /**
     * @return the knob position, 0-255.
     */
    uint8_t squelchLevel() const
    {
        return sqlKnob;
    }

    /**
     * @return true when the (debounced) noise squelch is open.
     */
    bool squelchOpen() const
    {
        return sqlOpen;
    }

    /**
     * Choose what opens this band's audio gate (SUB x_RMUTE).
     *
     * @param hw: true for the hardware noise squelch (default), false to
     *            follow setAudio() only, when the caller runs its own squelch.
     */
    void useHardwareSquelch(bool hw);

    /**
     * @return signal level in dBm, from the RSSI A/D and the S-meter
     *         calibration (scale is an estimate).
     */
    int rssi() const;

    /**
     * Set the volume as the stock knob does.
     *
     * @param knob: 0-255, below 3 is muted.
     */
    void setVolume(uint8_t knob);

    /**
     * Open or close this receiver's audio path (x_AFMUTE); the squelch
     * gate (x_RMUTE) still has to be open for audio to pass.
     *
     * @param on: true to pass audio.
     */
    void setAudio(bool on);

private:
    friend class Radio;
    Receiver(Radio &radio, Band band) : radio(radio), band(band)
    {
    }

    Radio &radio;
    Band band;
    uint32_t freq = 0;
    bool narrow = false;
    uint8_t sqlKnob = 0;
    uint8_t volume = 127; ///< M61545 code.
    bool audioOn = false;
    bool sqlOpen = false;
    bool hwSql = true;    ///< Noise squelch drives the gate.
    uint8_t sqlCount = 0; ///< Debounce counter.
};

/**
 * The radio section.
 */
class Radio
{
public:
    /**
     * @return the single instance.
     */
    static Radio &instance();

    /**
     * Power-on sequence (no SUB traffic until the first tune) and start of
     * the housekeeping thread.
     */
    void init();
    /**
     * Keep band B's 5 V rail and VCOs on while it is parked, as the stock
     * firmware runs it (both receivers are never off). Bench experiment for
     * a shared rail or LO buffer.
     *
     * @param on: true to keep band B powered.
     */
    void setBandBKeptOn(bool on);

    /**
     * @param band: receiver.
     * @return that receiver.
     */
    Receiver &receiver(Band band)
    {
        return (band == Band::A) ? rxA : rxB;
    }

    /**
     * Key or unkey the transmitter. TX below 400 MHz uses PLL A, from
     * 400 MHz PLL B; that receiver's front end is off while transmitting.
     * Always fails unless built with CONFIG_ID5100_TX, and outside the
     * amateur bands (txAllowed()).
     *
     * @param hz: TX frequency in Hz, 0 to unkey.
     * @return true if transmitting as requested.
     */
    bool transmit(uint32_t hz);

    /**
     * @return true while transmitting.
     */
    bool transmitting() const
    {
        return txFreq != 0;
    }

    /**
     * What the last key-up saw, for the console (diagnostics).
     */
    struct TxAttempt {
        uint32_t hz;      ///< TX frequency asked for
        uint8_t sub17;    ///< SUB reg 0x17 (LO modes) at the key-up
        uint8_t exp[3];   ///< CD4094 bytes at the key-up
        uint8_t p8;       ///< Port 8 when the wait for the lock ended
        uint8_t waitedMs; ///< How long the lock took, or the whole wait
        bool locked;      ///< The TX band's PLL locked
    };

    /**
     * @return the last key-up's attempt.
     */
    const TxAttempt &lastTx() const
    {
        return txAttempt;
    }

    /**
     * @return the CD4094 bytes last loaded, in shift order (diagnostics).
     */
    const uint8_t *expanderWord() const
    {
        return expWord;
    }

    /**
     * @return the calibration block read from the EEPROM (diagnostics).
     */
    const Calibration &calibration() const
    {
        return cal;
    }

    /**
     * Write the SUB's MICMUTE bit live (a bench diagnostic during a keyed
     * carrier: which level passes the mic is the question under test).
     *
     * @param bit: 1 sets the bit, 0 clears it.
     */
    void micMuteBitPoke(uint8_t bit);

    /**
     * Pass the mic to the modulator, or take it off while the D/A's DTMF
     * is summed there, as stock does (tone-encode.md 5.3).
     *
     * @param pass: true to pass the mic.
     */
    void setMicPass(bool pass);

    /**
     * The configured CTCSS for transmit, in deci-Hz (0 = none): the
     * key-up starts the D/A's tone into the modulator's summing node.
     *
     * @param deciHz: the tone, or 0 for none.
     */
    void setTxTone(uint16_t deciHz);

    /**
     * The configured TX power, in mW, picked by the head's channel state.
     * The cal block carries three hardware levels (High/Mid/Low as
     * stock's PHL..PLH items); the closest one is keyed.
     *
     * @param mw: power in mW (0 keeps the High level).
     */
    void setTxPower(uint32_t mw);

    /**
     * @param band: receiver.
     * @return the SC-1445 squelch threshold last written, -1 if none.
     */
    int squelchThreshold(Band band) const
    {
        return sqlReg[static_cast<unsigned>(band)];
    }

    /**
     * @return true if the EEPROM calibration block was read.
     */
    bool calibrated() const
    {
        return cal.valid;
    }

    /**
     * @return SUB frames sent and frames the SUB did not acknowledge
     *         (diagnostics).
     */
    unsigned subFramesSent() const
    {
        return subSent;
    }
    unsigned subFramesFailed() const
    {
        return subFailed;
    }

private:
    friend class Receiver;
    Radio();

    void lock()
    {
        pthread_mutex_lock(&mutex);
    }
    void unlock()
    {
        pthread_mutex_unlock(&mutex);
    }
    void apply();
    void applyVolume();
    void poll();
    static void *threadFunc(void *arg);

    pthread_mutex_t mutex;
    SubRegs sub;
    Calibration cal;
    uint32_t txPowerMw = 0;  ///< configured power, mW; 0 = High
    uint16_t txToneDeci = 0; ///< configured CTCSS, deci-Hz; 0 = none
    Receiver rxA;
    Receiver rxB;
    uint32_t txFreq = 0;
    TxAttempt txAttempt = {};
    bool subActive = false; ///< First tune done, SUB in use.
    uint8_t expWord[3] = { 0, 0, 0 };
    int sqlReg[2] = { -1, -1 };
    int bpfReg[2] = { -1, -1 };
    int volReg = -1;
    unsigned subSent = 0;
    unsigned subFailed = 0;
    bool subPinged = false;  ///< The power-on ping FB 01 FE has been sent.
    bool bandBKeptOn = true; ///< Band B powered while parked, as stock runs.
};

} // namespace id5100

#endif // ID5100_RADIO_HPP

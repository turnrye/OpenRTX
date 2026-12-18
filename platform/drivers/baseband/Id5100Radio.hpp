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
#include "Id5100Cal.hpp"
#include "Id5100Fan.hpp"
#include "Id5100Sub.hpp"

namespace id5100
{

/**
 * M17's DV deviation scale, Q8. On the bench (2026-12-18, 446.000 MHz, DV
 * cal reg 6 = 89), M17 preamble at the DSP's TX level 8192 came out at
 * 346 Hz outer deviation, and 1128 Hz at 32767, where the DAC clips the
 * preamble's peaks (1.41 x the level; random symbols 1.46 x). 2400 Hz at
 * level 16384 would need reg 6 x 3.47 if the deviation follows reg 6
 * linearly, as stock's FM-N set at half the FM values suggests
 * (calibration.md 2, 4.1; FM 150 / FM-N 75 at 144.1 MHz): x 3.47 runs
 * into reg 6's 255 on both bands, and the DSP's level makes up the rest.
 */
constexpr uint16_t DV_SCALE_M17_Q8 = 888;

/**
 * A DV deviation scale that puts reg 6 at its clamp, 255, whatever the
 * unit's DV calibration: the digital modes of the DSP's physical layers
 * key with it and set their deviation with the DSP's TX level alone
 * (radioId5100_dvLevel()), from the DV deviation calibration.
 */
constexpr uint16_t DV_SCALE_FULL_Q8 = 0xFFFF;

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
     * Take the SUB link for its update or the [DATA] relay (sub_update.md):
     * no register frames and no key-up until releaseSubLink(). Waits for a
     * frame in flight.
     *
     * @return false while transmitting (nothing taken).
     */
    bool holdSubLink();

    /**
     * Give the SUB link back.
     *
     * @param restarted: the SUB was reset: the power-on ping and the whole
     * register image go again, after its boot time; otherwise the whole
     * image goes again (what the SUB holds is not known).
     */
    void releaseSubLink(bool restarted);

    /**
     * @param band: receiver.
     * @return that receiver.
     */
    Receiver &receiver(Band band)
    {
        return (band == Band::A) ? rxA : rxB;
    }

    /**
     * Get the fan's D/A code and the temperature reading it ran on.
     *
     * @param code: the code last written.
     * @param temp: the reading, A/D channel 14 in 8 bits.
     */
    void fanState(uint8_t &code, uint8_t &temp) const
    {
        code = fanCode;
        temp = fanTemp;
    }

    /**
     * Force a band's E byte (expander VCO and front-end enables) while it
     * receives, for the VCO reach survey; it never applies while keyed.
     *
     * @param band: the band.
     * @param e: the E byte, -1 to use the stock table again.
     */
    void forceVco(Band band, int e);

    /**
     * Force all four of a band's BPF varactor D/As, for the filter survey.
     *
     * @param band: the band.
     * @param v: 0-255, -1 to use the tracking calibration again.
     */
    void forceBpf(Band band, int v);

    /**
     * @param band: the band.
     * @return true while that band's PLL reports lock (L_UNLK P83 / R_UNLK
     * P82 high, rx610-radio-control.md).
     */
    bool pllLocked(Band band) const;

    /**
     * @param band: the band.
     * @return that band's VCO lock voltage, L_LV AN4 / R_LV AN3 in 8 bits
     * (rx610-radio-control.md:82).
     */
    uint8_t lockVoltage(Band band) const;

    /**
     * @return the receiver the rtx drives: the selected tuner's.
     */
    Band activeBand() const
    {
        return active;
    }

    /**
     * Give the rtx the other receiver (radio_ID5100.cpp hands it over).
     *
     * @param band: the receiver the rtx drives from now on.
     */
    void setActiveBand(Band band)
    {
        active = band;
    }

    /**
     * Key or unkey the transmitter. TX below 400 MHz uses PLL A, from
     * 400 MHz PLL B; that receiver's front end is off while transmitting.
     * Always fails unless built with CONFIG_ID5100_TX, and outside stock's
     * wide TX bands (txAllowed()).
     *
     * @param hz: TX frequency in Hz, 0 to unkey.
     * @param dv: key the DV path, the DSP's TX DAC into the modulator
     * (MAIN_DASEL, the DV deviation; Low power only), not the FM mic chain.
     * @return true if transmitting as requested.
     */
    bool transmit(uint32_t hz, bool dv = false);

    /**
     * @return true while transmitting on the DV path.
     */
    bool transmittingDv() const
    {
        return (txFreq != 0) && txDv;
    }

    /**
     * Key a data carrier, for the direct-carrier FSK modes: as transmit(),
     * but always at the Low power level, with the mic off the modulator, no
     * CTCSS, and the FM-wide deviation (or the given SC-1445 reg 6) whatever
     * the receiver's width, so the D/A's deviation per count stays fixed.
     * Unkey with transmit(0).
     *
     * @param hz: TX frequency in Hz.
     * @param deviation: SC-1445 reg 6 while keyed, -1 for the calibration's.
     * @param dv: take the DV path (the DSP's TX DAC, transmit()'s dv) in
     * place of the FM chain, for the modes the DSP modulates; reg 6 is then
     * the DV calibration's times the DV scale (setDvScale()) unless given.
     * @return true if transmitting.
     */
    bool transmitData(uint32_t hz, int deviation, bool dv = false);

    /**
     * Gate the PA while keyed, for a TDMA mode's bursts (radio_setPa()):
     * TX_MUTE, the R2A20169's channel 11, ramped between its receive value
     * (0x00) and its TX value (0xFF) in a raised cosine of setPaRamp()'s
     * steps. The synthesiser, the modulator and the APC stay as keyed.
     * Any thread, no lock: each write masks interrupts for its few us, and
     * the ramp sleeps in delayUs() between them. Nothing while not keyed.
     *
     * @param on: true for the PA on.
     */
    void setPa(bool on);

    /**
     * The ramp of setPa().
     *
     * @param steps: writes per edge, 1 (a hard switch) to 16.
     * @param us: the edge's length, from the first write to the last.
     */
    void setPaRamp(uint8_t steps, uint16_t us);

    /**
     * @param steps: set to setPaRamp()'s steps.
     * @param us: set to its length.
     */
    void paRamp(uint8_t &steps, uint16_t &us) const
    {
        steps = paSteps;
        us = paRampUs;
    }

    /**
     * Key up with the PA off (TX_MUTE 0x00), for a TDMA mode whose bursts
     * then switch it on: until the next key-up.
     *
     * @param off: true to key up with the PA off.
     */
    void setKeyPaOff(bool off)
    {
        keyPaOff = off;
    }

    /**
     * @return setPa()'s edges since the boot.
     */
    uint32_t paEdges() const
    {
        return paEdgeCount;
    }

    /**
     * @return true while transmitting.
     */
    bool transmitting() const
    {
        return txFreq != 0;
    }

    /**
     * @return the power level keyed: 0 High, 1 Mid, 2 Low; -1 in receive.
     */
    int txLevel() const
    {
        return apcOn ? static_cast<int>(apcLevel) : -1;
    }

    /**
     * @return the TX power set (setTxPower()), mW; 0 is High.
     */
    uint32_t txPower() const
    {
        return txPowerMw;
    }

    /**
     * @param mw: power, mW.
     * @return the level a key-up at that power takes: 0 High, 1 Mid, 2 Low.
     */
    static unsigned txPowerLevel(uint32_t mw)
    {
        return powerLevel(mw);
    }

    /**
     * @return true while a transmitData() carrier is keyed.
     */
    bool dataKeyed() const
    {
        return (txFreq != 0) && dataTx;
    }

    /**
     * Override a band's reference trim (SUB reg 0x1C band A, 0x1D band B,
     * the TCXO's DC-coupled VCON lever). A write to those registers only
     * updates the SUB's port outputs, with no PLL retune
     * (rx610-radio-control.md 3: "A write to 0x18..0x1D only updates port
     * outputs"), so it can move a keyed carrier.
     *
     * @param band: the band.
     * @param value: 0-255, or -1 for the calibration's value again.
     */
    void setRefTrim(Band band, int value);

    /**
     * @param band: the band.
     * @return the reference trim the calibration gives that band.
     */
    uint8_t calRefTrim(Band band) const
    {
        return cal.refTrim(band);
    }

    /**
     * Send the SUB the whole register image again (after bring-up frames sent
     * behind the driver, console `sub raw`).
     */
    void subResend()
    {
        sub.invalidate();
        apply();
    }

    /**
     * @param band: the band.
     * @return the reference trim the SUB holds for that band.
     */
    uint8_t refTrim(Band band) const
    {
        return sub.reg((band == Band::A) ? 0x1C : 0x1D);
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
        uint8_t reg6;     ///< SC-1445 reg 6 written (deviation)
        uint8_t reg7;     ///< and reg 7 (balance)
        uint8_t level;    ///< APC level keyed: 0 High, 1 Mid, 2 Low
    };

    /**
     * The DV deviation scale, Q8 (256 = stock's DV deviation): reg 6 is the
     * DV calibration's value times it, clamped to 255; reg 7 stays the
     * calibration's (dvRegs()). Stock calibrates DV for D-STAR's GMSK,
     * about +-1.05 kHz; M17's outer symbols are +-2.4 kHz.
     *
     * @param q8: the scale, 0 for the default (DV_SCALE_M17_Q8).
     */
    void setDvScale(uint16_t q8);

    /**
     * @return the DV deviation scale, Q8.
     */
    uint16_t dvScale() const
    {
        return dvScaleQ8;
    }

    /**
     * SC-1445 reg 6 and 7 a DV key-up writes at a frequency: the DV
     * calibration (Calibration::dvModulation()) with the deviation scale.
     *
     * @param hz: TX frequency.
     * @param reg6: set to the deviation.
     * @param reg7: set to the balance.
     */
    void dvRegs(uint32_t hz, uint8_t &reg6, uint8_t &reg7);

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

    /**
     * The speaker's sources as last applied (diagnostics): SUB regs 0x19
     * (b4 R_DASEL), 0x1A (b2 L_DASEL, b3 L_RMUTE, b4 R_RMUTE, 1 = pass) and
     * 0x1B (b3 L_AFMUTE, b4 R_AFMUTE, 1 = mute), and the M61545 codes, band
     * A then B (127 = mute).
     */
    void afState(uint8_t regs[3], uint8_t vol[2]) const
    {
        regs[0] = sub.reg(0x19);
        regs[1] = sub.reg(0x1A);
        regs[2] = sub.reg(0x1B);
        vol[0] = static_cast<uint8_t>((volReg >= 0) ? (volReg >> 8) : 127);
        vol[1] = static_cast<uint8_t>((volReg >= 0) ? (volReg & 0xFF) : 127);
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

    /**
     * The TX power while keyed: interpolated, temperature-stepped and
     * folded back under PA over-current, as stock. Called at key-up (now)
     * and from the housekeeping poll, which it paces to 100 ms.
     */
    void applyApc(bool now);

    /**
     * Run the fan as stock does, and drop a transmission to Low power at
     * the fan's top temperature level; every poll.
     */
    void runFan();

    /**
     * Get the cal power level for a power: 0 High, 1 Mid, 2 Low.
     *
     * @param mw: power, mW.
     * @return the level.
     */
    static unsigned powerLevel(uint32_t mw);

    /**
     * Key up or down, for transmit() and transmitData().
     *
     * @param hz: TX frequency, 0 to unkey.
     * @param dv: on the DV path (see transmit()).
     * @param data: a data carrier (see transmitData()).
     * @param deviation: reg 6 for a data carrier, -1 for the calibration's.
     * @return true if transmitting as requested.
     */
    bool key(uint32_t hz, bool dv, bool data, int deviation);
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
    unsigned apcLevel = 2;        ///< TX power level: 0 High, 1 Mid, 2 Low
    uint8_t apcStep = 0;          ///< PA current foldback, counts
    int apcOut = -1;              ///< APC last written, -1 none
    long long apcAt = 0;          ///< Last APC pass, ms
    bool apcOn = false;           ///< Keyed: the APC is live
    bool dspAudio = false;        ///< The DSP's DAC on a band's speaker
    Band dspBand = Band::A;       ///< That band
    bool dspVoice = false;        ///< And it plays voice: the other band muted
    bool dspOpen = false;         ///< Its speaker open: AFMUTE off, the volume
    bool txDv = false;            ///< The key-up took the DV path
    volatile uint8_t paSteps = 4; ///< setPa()'s writes per edge
    volatile uint16_t paRampUs = 600;     ///< setPa()'s edge length, us
    volatile uint32_t paEdgeCount = 0;    ///< setPa()'s edges
    volatile bool paOn = true;            ///< setPa()'s last state
    bool keyPaOff = false;                ///< key up with the PA off
    uint16_t dvScaleQ8 = DV_SCALE_M17_Q8; ///< DV deviation scale, Q8
    Band active = Band::A;                ///< The receiver the rtx drives
    Fan fan;                              ///< The cooling fan's rule
    long long fanTempAt = -1; ///< Last temperature read for the fan, ms
    uint8_t fanTemp = 0;      ///< That reading
    uint8_t fanCode = 0;      ///< The fan's D/A code last written
    bool subActive = false;   ///< First tune done, SUB in use.
    uint8_t expWord[3] = { 0, 0, 0 };
    int sqlReg[2] = { -1, -1 };
    int bpfReg[2] = { -1, -1 };
    int trimForce[2] = { -1, -1 }; ///< setRefTrim(), -1 = the calibration
    bool dataTx = false;           ///< The carrier keyed is transmitData()'s
    int vcoForce[2] = { -1, -1 };  ///< forceVco(), -1 = the stock table
    int bpfForce[2] = { -1, -1 };  ///< forceBpf(), -1 = the calibration
    int volReg = -1;
    unsigned subSent = 0;
    unsigned subFailed = 0;
    bool subPinged = false;  ///< The power-on ping FB 01 FE has been sent.
    bool subHeld = false;    ///< holdSubLink(): no SUB traffic here
    bool bandBKeptOn = true; ///< Band B powered while parked, as stock runs.
};

} // namespace id5100

#endif // ID5100_RADIO_HPP

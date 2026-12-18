/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main unit radio section, see Id5100Radio.hpp. Register values and
 * sequences follow the stock MAIN firmware.
 */
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include "Id5100Radio.hpp"
#include "ctcss_ID5100.h"
#include "dac_rx610.h"
#include "dtmf_ID5100.h"
#include "Id5100Bus.hpp"
#include "interfaces/arch_registers.h"
#include "interfaces/delays.h"
#include "adc_rx610.h"
extern "C" {
#include "mic_keys.h"
#include "dsp_host.h"
}

namespace id5100
{

namespace
{

constexpr uint8_t P3_L_SQL = 0x02;  // P31, high = noise (squelch closed)
constexpr uint8_t P3_R_SQL = 0x80;  // P37
constexpr uint8_t P8_L_UNLK = 0x08; // P83, low = PLL A unlocked
constexpr uint8_t P8_R_UNLK = 0x04; // P82
constexpr unsigned AN_L_RSSI = 13;
constexpr unsigned AN_R_RSSI = 2;
constexpr unsigned AN_L_LV = 4; // VCO lock voltages (rx610-radio-control.md:82)
constexpr unsigned AN_R_LV = 3;
constexpr uint8_t SQL_DEBOUNCE = 3;      // polls of 10 ms
constexpr long long SUB_BOOT_MS = 150;   // SUB init time after reset release
constexpr long long SUB_INIT_MS = 400;   // after the ping, as stock leaves
constexpr unsigned TX_LOCK_MS = 35;      // stock's wait before SCTXS
constexpr unsigned TX_LOCK_MAX_MS = 150; // then polled for the lock up to
constexpr unsigned TX_LOCK_POLL_MS = 5;

constexpr unsigned AN_IDET = 10;        // PA current sense (calibration.md 4.2)
constexpr unsigned AN_TEMP = 14;        // the NTC (calibration.md 3.4)
constexpr long long APC_PASS_MS = 100;  // stock's foldback period
constexpr long long FAN_TEMP_MS = 1200; // stock's fan temperature period
constexpr uint8_t DA_FAN = 12;          // R2A20169 channel FANC

// Stock volume knob map, (knob, M61545 code) anchors, interpolated between
constexpr uint8_t VOL_MAP[][2] = { { 3, 127 }, { 4, 93 },   { 5, 90 },
                                   { 64, 31 }, { 127, 16 }, { 251, 1 },
                                   { 255, 0 } };

/** An analog input, 8 bits, as stock reads them. */
uint8_t adc8(unsigned ch)
{
    return static_cast<uint8_t>(adc_rx610_read(ch) >> 2);
}

uint8_t volumeCode(uint8_t knob)
{
    if (knob < VOL_MAP[0][0])
        return 127;

    for (size_t i = 1; i < sizeof(VOL_MAP) / sizeof(VOL_MAP[0]); i++) {
        if (knob <= VOL_MAP[i][0]) {
            int k0 = VOL_MAP[i - 1][0], c0 = VOL_MAP[i - 1][1];
            int k1 = VOL_MAP[i][0], c1 = VOL_MAP[i][1];
            return static_cast<uint8_t>(c0
                                        + (c1 - c0) * (knob - k0) / (k1 - k0));
        }
    }

    return 0;
}

long long subReleasedAt = 0;

} // namespace

bool Receiver::tune(uint32_t hz)
{
    if (hz < 118000000 || hz > 550000000)
        return false;

    radio.lock();
    if (!radio.subActive) {
        radio.sub.invalidate(); // first frame carries the whole image
        radio.subActive = true;
    }
    freq = hz;
    radio.apply();
    radio.unlock();
    return true;
}

void Receiver::disable()
{
    radio.lock();
    freq = 0;
    sqlOpen = false;
    radio.apply();
    radio.unlock();
}

void Receiver::setBandwidth(bool nar)
{
    radio.lock();
    narrow = nar;
    radio.apply();
    radio.unlock();
}

void Receiver::setSquelchLevel(uint8_t level)
{
    radio.lock();
    sqlKnob = level;
    radio.apply();
    radio.unlock();
}

int Receiver::rssi() const
{
    if (freq == 0)
        return -127;

    // The reading rises with signal strength when both bands' VCO rails are
    // powered, as stock always runs them (bench 2026-12-14: a nearby
    // handheld takes AN13 from ~108 to ~173). With band B's rail off it
    // runs the other way, one more reason band B is kept powered.
    return radio.cal.rssiDbm(band, freq,
                             adc8((band == Band::A) ? AN_L_RSSI : AN_R_RSSI));
}

void Receiver::setVolume(uint8_t knob)
{
    radio.lock();
    volume = volumeCode(knob);
    radio.applyVolume();
    radio.unlock();
}

void Receiver::useHardwareSquelch(bool hw)
{
    radio.lock();
    hwSql = hw;
    radio.apply();
    radio.unlock();
}

void Receiver::setAudio(bool on)
{
    radio.lock();
    audioOn = on;
    radio.apply();
    radio.unlock();
}

Radio &Radio::instance()
{
    static Radio radio;
    return radio;
}

Radio::Radio() : rxA(*this, Band::A), rxB(*this, Band::B)
{
    pthread_mutex_init(&mutex, nullptr);
    cal.valid = false;
}

void Radio::init()
{
    // Stock power-on order. The ports were set by the platform with the SUB
    // and the SC-1445 held in reset.
    subRelease();
    subReleasedAt = getTick();

    // The D/A, as stock's power-on (FUN_fff2470d): both outputs on, at rest
    dacRx610_init();

    // The DSP bring-up, at stock's placement in FUN_fff62e9b: after the
    // SUB region, before the SC-1445 init, so the C5517's 110 ms of
    // self-boot overlap nothing and the SC-1445 registers follow as in
    // stock. With no DSP answering it costs about half a second and the
    // radio runs on without the beep.
    dspHost_start();

    sc1445Write(0, 0); // CSN high, then the reset release
    sc1445Run(true);
    static const uint8_t initRegs[0x15] = {
        0x01, 0, 0, 0, 0, 0, 0,    0,    0,    0,   0x20,
        0,    0, 0, 0, 0, 0, 0x8E, 0x02, 0x02, 0x44
    };
    for (uint8_t r = 0; r < sizeof(initRegs); r++)
        sc1445Write(r, initRegs[r]);
    delayMs(2);
    sc1445Write(0, 0x03);

    // FM receive mode registers
    static const uint8_t rxRegs[][2] = {
        { 0x00, 0x1F }, { 0x01, 0x60 }, { 0x02, 0x34 }, { 0x03, 0x0E },
        { 0x04, 0x1C }, { 0x05, 0x01 }, { 0x14, 0x45 }, { 0x06, 0x00 },
        { 0x07, 0x00 }, { 0x08, 0x00 }, { 0x09, 0x00 }, { 0x0E, 0x00 },
        { 0x0F, 0x00 }
    };
    for (auto &rv : rxRegs)
        sc1445Write(rv[0], rv[1]);

    static const uint8_t expInit[3] = { 0xA9, 0x11, 0x22 };
    expanderLoad(expInit);
    std::memcpy(expWord, expInit, 3);

    // Taken only with stock's signature in front of it (calibration.md 1)
    uint8_t sig[Calibration::SIGNATURE_LEN];
    cal.valid =
        (eepromRead(Calibration::SIGNATURE_ADDR, sig, sizeof(sig)) == 0)
        && Calibration::signatureOk(sig)
        && (eepromRead(Calibration::EEPROM_ADDR, cal.raw, Calibration::SIZE)
            == 0);

    m61545Write(127, 127);
    for (uint8_t ch = 1; ch <= 12; ch++)
        r2a20169Write(ch, 0x00); // BPF, ATT, TX_MUTE (RX), fan off

    pthread_attr_t attr;
    pthread_t t;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 1536);
    pthread_create(&t, &attr, threadFunc, this);
}

void Radio::setBandBKeptOn(bool on)
{
    pthread_mutex_lock(&mutex);
    bandBKeptOn = on;
    apply();
    pthread_mutex_unlock(&mutex);
}

bool Radio::holdSubLink()
{
    pthread_mutex_lock(&mutex);
    const bool ok = (txFreq == 0);
    if (ok)
        subHeld = true;
    pthread_mutex_unlock(&mutex);
    return ok;
}

void Radio::releaseSubLink(bool restarted)
{
    pthread_mutex_lock(&mutex);
    subHeld = false;
    if (restarted) {
        subPinged = false;
        subReleasedAt = getTick();
    }
    sub.invalidate();
    apply();
    pthread_mutex_unlock(&mutex);
}

void Radio::apply()
{
    // The SUB's update owns the link (and the SUB may be in its loader)
    if (!subActive || subHeld)
        return;

    while (getTick() < subReleasedAt + SUB_BOOT_MS)
        sleepFor(0, 10);

    // The SUB boots into a gate loop that only exits on the stock main's
    // power-on ping FB 01 FE (SUB 0x41D8 gate, 0x470E dispatch: only FB 01
    // returns 2 and leaves the loop). Everything sent before it is stored in
    // the register file but never applied: no PLL programming, no port
    // fan-out, no hello. Send it once, then the first register image applies.
    if (!subPinged) {
        static const uint8_t ping[3] = { 0xFB, 0x01, 0xFE };
        if (subSend(ping, sizeof(ping)))
            subSent++;
        else
            subFailed++;
        subPinged = true;

        // Stock leaves about 400 ms between the ping and the first register
        // frame (FUN_fff62e9b: SC-1445 init and mode registers, the
        // expanders, then the main loop). The SUB's own init chain runs
        // once the gate opens; give it the same room.
        sleepFor(0, SUB_INIT_MS);
    }

    const Receiver *rx[2] = { &rxA, &rxB };
    for (const Receiver *r : rx) {
        // In TX mode the SUB itself moves the TX band's PLL to f_TX
        sub.setRx(r->band, r->freq);

        // The DSP's audio on its band's speaker: the DAC through DASEL, the
        // receiver muted, the speaker on, as stock's announcer does. The
        // other band's receiver plays on: IC111 sums both into the M61545
        // While it plays voice (M17 receive, prompts), the other band's
        // analog is muted too: in dual watch on the call's frequency, or a
        // carrier strong enough to open it, it plays the M17 carrier's
        // 4FSK as FM noise over the voice (the bench, 2026-12-18: both
        // squelches open, flat noise 15 dB over the DSP's level) [I]
        // The DSP's band opens its speaker (AFMUTE, the volume) only once
        // the DAC is selected and its analog shut, and the DSP plays
        // (dspOpen); it shuts the speaker before the DAC goes (poll())
        const bool dsp = dspAudio && (r->band == dspBand);
        const bool held = dspAudio && dspVoice && (r->band != dspBand);
        const bool analog = !held && r->enabled()
                         && (r->hwSql ? r->sqlOpen : r->audioOn);
        sub.setDspAudio(r->band, dsp);
        sub.setSquelchOpen(r->band, !dsp && analog);
        sub.setAudio(r->band,
                     dsp ? dspOpen : (!held && r->enabled() && r->audioOn));
    }
    // The reference trims, or a data carrier's override (setRefTrim())
    const uint8_t trimA = (trimForce[0] >= 0) ?
                              static_cast<uint8_t>(trimForce[0]) :
                              cal.refTrim(Band::A);
    const uint8_t trimB = (trimForce[1] >= 0) ?
                              static_cast<uint8_t>(trimForce[1]) :
                              cal.refTrim(Band::B);
    sub.setTrim(trimA, trimB);

    uint8_t frame[SUB_FRAME_MAX];
    size_t n;
    while ((n = sub.nextFrame(frame)) != 0) {
        if (subSend(frame, n))
            subSent++;
        else
            subFailed++;
    }

    uint8_t exp[3];
    expanderWords(rxA.freq, rxB.freq, rxA.narrow, rxB.narrow, txFreq, exp,
                  bandBKeptOn, vcoForce[0], vcoForce[1]);
    if (std::memcmp(exp, expWord, 3) != 0) {
        expanderLoad(exp);
        std::memcpy(expWord, exp, 3);
    }

    // Noise squelch thresholds (SC-1445 regs 8/9) and BPF tuning (R2A20169)
    static const uint8_t bpfCh[2][4] = { { 1, 2, 3, 4 }, { 10, 9, 8, 7 } };
    for (const Receiver *r : rx) {
        unsigned b = static_cast<unsigned>(r->band);
        int sql = 0;
        if (r->enabled())
            sql = cal.squelch(r->band, r->freq, r->narrow, r->sqlKnob,
                              adc8(AN_TEMP));

        if (sql != sqlReg[b]) {
            sc1445Write(static_cast<uint8_t>(8 + b), static_cast<uint8_t>(sql));
            sqlReg[b] = sql;
        }

        // BPF varactors from the tracking calibration, 0 when off, and on
        // the transmitting band, as stock's key-up (calibration.md 6)
        const bool txBand = (txFreq != 0)
                         && ((txFreq >= 300000000) == (b == 1));
        uint8_t bpf[4] = { 0, 0, 0, 0 };
        if (r->enabled() && !txBand) {
            cal.bpf(r->band, r->freq, bpf);
            if (bpfForce[b] >= 0)
                std::memset(bpf, bpfForce[b], sizeof(bpf));
        }
        int key = static_cast<int>((static_cast<uint32_t>(bpf[0]) << 24)
                                   | (bpf[1] << 16) | (bpf[2] << 8) | bpf[3]);
        if (key != bpfReg[b]) {
            for (int i = 0; i < 4; i++)
                r2a20169Write(bpfCh[b][i], bpf[i]);
            bpfReg[b] = key;
        }
    }

    applyVolume();
}

void Radio::setRefTrim(Band band, int value)
{
    lock();
    trimForce[static_cast<unsigned>(band)] = value;
    apply(); // only the trim register changed: one short SUB frame
    unlock();
}

void Radio::forceVco(Band band, int e)
{
    lock();
    vcoForce[static_cast<unsigned>(band)] = e;
    apply();
    unlock();
}

void Radio::forceBpf(Band band, int v)
{
    lock();
    bpfForce[static_cast<unsigned>(band)] = v;
    apply();
    unlock();
}

bool Radio::pllLocked(Band band) const
{
    const uint8_t bit = (band == Band::A) ? P8_L_UNLK : P8_R_UNLK;
    return (PORT_PORT(8) & bit) != 0;
}

uint8_t Radio::lockVoltage(Band band) const
{
    return adc8((band == Band::A) ? AN_L_LV : AN_R_LV);
}

void Radio::applyVolume()
{
    const bool dspA = dspAudio && (dspBand == Band::A);
    const bool dspB = dspAudio && (dspBand == Band::B);
    const bool heldA = dspAudio && dspVoice && !dspA;
    const bool heldB = dspAudio && dspVoice && !dspB;
    const bool onA = dspA ? dspOpen : (!heldA && rxA.enabled() && rxA.audioOn);
    const bool onB = dspB ? dspOpen : (!heldB && rxB.enabled() && rxB.audioOn);
    uint8_t a = onA ? rxA.volume : 127;
    uint8_t b = onB ? rxB.volume : 127;
    int v = (a << 8) | b;
    if (v != volReg) {
        m61545Write(a, b);
        volReg = v;
    }
}

void Radio::poll()
{
    micKeys_poll();
    // The receivers' bands, for their discriminators' polarity on the DSP
    dspHost_setRxFreq(0, rxA.frequency());
    dspHost_setRxFreq(1, rxB.frequency());
    dspHost_poll(); // the DSP link: REQ filler bursts and the PCM player

    // The DSP's audio on its band's speaker while it plays (beeps, voice
    // prompts, M17 voice)
    //
    // In steps, each its own SUB frame, so the speaker is never open on a
    // source that is not the DSP's sound: to start, the DAC selected and the
    // band's analog shut (DASEL, RMUTE) with the speaker still shut, then
    // the speaker (AFMUTE, the volume) once the DSP plays; to stop, the
    // speaker shut first, then the DAC handed back. Stock's playback sends
    // the player's flags first, then DASEL/RMUTE and AFMUTE
    // (dsp-beep-playback.md 2.2)
    const Band band = (dspHost_speakerBand() != 0) ? Band::B : Band::A;
    const bool voice = dspHost_speakerVoice();
    const bool wanted = dspHost_speakerWanted();
    if ((wanted != dspAudio)
        || (dspAudio && ((band != dspBand) || (voice != dspVoice)))) {
        // Voice starting or ending only changes the other band: the speaker
        // stays as it is
        if (dspOpen && (!wanted || (band != dspBand))) {
            dspOpen = false;
            apply();
        }
        dspAudio = wanted;
        dspBand = band;
        dspVoice = voice;
        apply();
    }
    const bool open = dspAudio && dspHost_speakerPlaying();
    if (open != dspOpen) {
        dspOpen = open;
        apply();
    }

    uint8_t p3 = PORT_PORT(3);
    bool changed = false;
    Receiver *rx[2] = { &rxA, &rxB };
    for (Receiver *r : rx) {
        bool open = (p3 & ((r->band == Band::A) ? P3_L_SQL : P3_R_SQL)) == 0;
        if (!r->enabled() || open == r->sqlOpen) {
            r->sqlCount = 0;
            continue;
        }

        if (++r->sqlCount >= SQL_DEBOUNCE) {
            r->sqlOpen = open;
            r->sqlCount = 0;
            changed = true;
        }
    }

    if (changed)
        apply();

    applyApc(false);
    runFan();
}

unsigned Radio::powerLevel(uint32_t mw)
{
    // The cal block carries three levels per band (stock's PHL..PLH
    // items, level 0 High, 1 Mid, 2 Low); stock's 50/15/5 W (service
    // manual p.1-2) land on their own
    if (mw >= 30000)
        return 0;
    return (mw >= 12000) ? 1 : 2;
}

void Radio::runFan()
{
    // Stock reads the temperature for the fan every 1.2 s and at key-up
    // (fan-control.md 6.2); the key-up's read sets fanTempAt
    const long long now = getTick();
    if ((fanTempAt < 0) || ((now - fanTempAt) >= FAN_TEMP_MS)) {
        fanTemp = adc8(AN_TEMP);
        fanTempAt = now;
    }

    const bool keyed = (txFreq != 0);
    const unsigned level = keyed ? apcLevel : powerLevel(txPowerMw);
    const uint8_t code = fan.update(now, keyed, level, fanTemp);
    if (code != fanCode) {
        r2a20169Write(DA_FAN, code);
        fanCode = code;
    }

    // At the top level stock transmits at Low until unkey (fan-control.md 3)
    if (apcOn && fan.overTemp() && (apcLevel != 2)) {
        apcLevel = 2;
        applyApc(true);
    }
}

void Radio::applyApc(bool now)
{
    // Stock FUN_fff66139, every apply pass while keyed: the APC for the
    // frequency, level and temperature, then the PA current foldback, one
    // count per 100 ms while IDET is over its limit (calibration.md 4.2)
    const long long tick = getTick();
    if (!apcOn || (!now && ((tick - apcAt) < APC_PASS_MS)))
        return;

    apcAt = tick;
    const uint8_t v = cal.apc(txFreq, apcLevel, adc8(AN_TEMP));
    if (!now && (adc8(AN_IDET) > cal.idetLimit(txFreq)) && (apcStep < v))
        apcStep++;

    const int out = (v > apcStep) ? (v - apcStep) : 0;
    if (out != apcOut) {
        const uint8_t reg = (txFreq < 400000000) ? 0x0E : 0x0F;
        sc1445Write(reg, static_cast<uint8_t>(out));
        apcOut = out;
    }
}

void *Radio::threadFunc(void *arg)
{
    Radio *radio = static_cast<Radio *>(arg);
    for (;;) {
        radio->lock();
        radio->poll();
        radio->unlock();
        sleepFor(0, 10);
    }

    return nullptr;
}

void Radio::setTxPower(uint32_t mw)
{
    lock();
    txPowerMw = mw;
    unlock();
}

void Radio::setTxTone(uint16_t deciHz)
{
    lock();
    // DTCS_SEL stays 0: stock sets it for DTCS only, and with it set the
    // ladder rolls CTCSS off by 7 dB from 67 to 254 Hz (tone-encode.md)
    txToneDeci = deciHz;
    unlock();
}

void Radio::setMicPass(bool pass)
{
    micMuteBitPoke(pass ? 1 : 0);
}

void Radio::micMuteBitPoke(uint8_t bit)
{
    lock();
    sub.setMicMuteBit(bit);
    apply(); // drains the changed register to the SUB
    unlock();
}

void Radio::setDvScale(uint16_t q8)
{
    lock();
    dvScaleQ8 = (q8 != 0) ? q8 : DV_SCALE_M17_Q8;
    unlock();
}

void Radio::dvRegs(uint32_t hz, uint8_t &reg6, uint8_t &reg7)
{
    const uint8_t temp = adc8(AN_TEMP);

    // Reg 6 is the level D/A of the modulation (audio-paths.md (a)), an
    // 8-bit register: stock's line() clamps it to 255 (FUN_fff6684e).
    // Reg 7, the two-point balance, does not follow the deviation: stock's
    // FM-N set halves reg 6 and keeps reg 7 (calibration.md 2: VHF reg 6
    // 150/75, reg 7 141/131), so it stays the DV calibration's
    const uint32_t v =
        (static_cast<uint32_t>(cal.dvModulation(6, hz, temp)) * dvScaleQ8 + 128)
        >> 8;
    reg6 = static_cast<uint8_t>((v > 255) ? 255 : v);
    reg7 = cal.dvModulation(7, hz, temp);
}

void Radio::setPaRamp(uint8_t steps, uint16_t us)
{
    paSteps = (steps == 0) ? 1 : ((steps > 16) ? 16 : steps);
    paRampUs = us;
}

void Radio::setPa(bool on)
{
    if ((txFreq == 0) || (on == paOn))
        return;

    // A raised cosine from one end to the other, the last write the end
    // value itself: v = 255 (1 - cos(pi i / n)) / 2, i = 1..n
    const unsigned n = paSteps;
    const unsigned gap = (n > 1) ? (paRampUs / (n - 1)) : 0;
    for (unsigned i = 1; i <= n; i++) {
        const float c =
            cosf(3.14159265f * static_cast<float>(i) / static_cast<float>(n));
        unsigned v = static_cast<unsigned>((255.0f * (1.0f - c) * 0.5f) + 0.5f);
        if (!on)
            v = 255u - v;
        r2a20169Write(11, static_cast<uint8_t>(v));
        if ((i < n) && (gap != 0))
            delayUs(gap);
    }
    paOn = on;
    paEdgeCount++;
}

bool Radio::transmit(uint32_t hz, bool dv)
{
    return key(hz, dv, false, -1);
}

bool Radio::transmitData(uint32_t hz, int deviation, bool dv)
{
    if (hz == 0)
        return false;

    return key(hz, dv, true, deviation);
}

bool Radio::key(uint32_t hz, bool dv, bool data, int deviation)
{
#ifndef CONFIG_ID5100_TX
    (void)hz;
    (void)dv;
    (void)data;
    (void)deviation;
    return false;
#else
    if (hz != 0 && !txAllowed(hz))
        return false;

    lock();
    if ((hz != 0) && subHeld) {
        unlock();
        return false;
    }
    bool ok = true;
    if (hz != 0 && txFreq == 0) {
        // Key: TX PLL pre-tune, TX rows on the expander, wait for lock,
        // then the SUB raises the PA rails; TX_MUTE released last.
        txFreq = hz;
        txDv = dv;
        dataTx = data;
        sub.setTx(hz);
        sub.setTxMode(true);
        // DV: the modulator takes the SC-1445 TX DAC, the DSP's, through
        // MAIN_DASEL (SUB reg 0x18 b1). Stock holds it for as long as the
        // channel is DV (FUN_fff647e3); here only while keyed [I: IC104
        // only switches the TX path, the receivers do not see it]
        sub.setDvPath(dv);
        // A data carrier takes the mic off the modulator (MICMUTE clear,
        // as stock's DTMF does, tone-encode.md 5.3)
        if (data)
            sub.setMicMuteBit(0);
        apply();
        uint8_t unlk = (hz < 400000000) ? P8_L_UNLK : P8_R_UNLK;
        unsigned waited = TX_LOCK_MS;
        sleepFor(0, TX_LOCK_MS);
        while (((PORT_PORT(8) & unlk) == 0) && (waited < TX_LOCK_MAX_MS)) {
            sleepFor(0, TX_LOCK_POLL_MS);
            waited += TX_LOCK_POLL_MS;
        }

        TxAttempt &a = txAttempt;
        a.hz = hz;
        a.sub17 = sub.reg(0x17);
        std::memcpy(a.exp, expWord, sizeof(a.exp));
        a.p8 = PORT_PORT(8);
        a.waitedMs = static_cast<uint8_t>(waited);
        a.locked = (a.p8 & unlk) != 0;
        if (!a.locked) {
            ok = false; // PLL not locked: stay in receive
        } else {
            // The modulator, before the PA: stock's key-up writes (the
            // 7.4 table) -- reg 2 on, reg 0x14's TX value, and the FM
            // deviation and balance for this frequency and width, from the
            // cal block (calibration.md 4.1); the width is the rtx
            // receiver's, a data carrier's always FM-wide
            const bool narrow = !data && receiver(active).narrow;
            const uint8_t temp = adc8(AN_TEMP);
            fanTemp = temp;
            fanTempAt = getTick();
            if (dv) {
                // Stock's DV key-up (FUN_fff67861's mode registers in TX
                // with mode 5): reg 1 = 0x63 (bits 1, 0: FUN_fff67786 /
                // fff677dc) and reg 2 = 0x37 (bit 0: FUN_fff67834), where
                // FM has 0x60 / 0x36; the DV deviation and balance at cal
                // 0x0B8 / 0x0D8 (FUN_fff663cd / fff6660d DV branches)
                // A data carrier on the DV path (the DSP's FSK modes) may
                // set its own reg 6
                uint8_t r6, r7;
                dvRegs(hz, r6, r7);
                if (data && (deviation >= 0))
                    r6 = static_cast<uint8_t>(deviation);
                sc1445Write(0x01, 0x63);
                sc1445Write(0x02, 0x37);
                sc1445Write(0x14, 0x44);
                sc1445Write(0x06, r6);
                sc1445Write(0x07, r7);
                a.reg6 = r6;
                a.reg7 = r7;
            } else {
                sc1445Write(0x02, 0x36);
                sc1445Write(0x14, 0x44);
                a.reg6 = (data && (deviation >= 0)) ?
                             static_cast<uint8_t>(deviation) :
                             cal.modulation(6, hz, narrow, temp);
                a.reg7 = cal.modulation(7, hz, narrow, temp);
                sc1445Write(0x06, a.reg6);
                sc1445Write(0x07, a.reg7);
            }
            // The power level, Low while the fan is at its top level, and
            // always for a data carrier. DV stays at Low until its
            // deviation and spectrum are measured
            apcLevel = (fan.overTemp() || dv || data) ? 2 :
                                                        powerLevel(txPowerMw);
            a.level = static_cast<uint8_t>(apcLevel);
            // Stock never starts a CTCSS tone in DV (FUN_fff5efdc)
            if ((txToneDeci != 0) && !dv && !data)
                ctcss_txStart(txToneDeci, cal.toneLevel(hz, narrow));
            dtmf_setLevel(cal.dtmfLevel(hz, narrow));
            subTxKey(true);
            r2a20169Write(11, keyPaOff ? 0x00 : 0xFF);
            paOn = !keyPaOff;
            apcStep = 0;
            apcOut = -1;
            apcOn = true;
            applyApc(true);
        }
    }

    if ((hz == 0 || !ok) && txFreq != 0) {
        // Unkey in the stock order: the tone off, TX_MUTE and APC, PA
        // rails, TX mode; then the SC-1445 to its FM receive values
        ctcss_txStop();
        apcOn = false;
        r2a20169Write(11, 0x00);
        sc1445Write(0x0E, 0);
        sc1445Write(0x0F, 0);
        if (txDv)
            sc1445Write(0x01, 0x60);
        sc1445Write(0x02, 0x34);
        sc1445Write(0x14, 0x45);
        sc1445Write(0x06, 0x00);
        sc1445Write(0x07, 0x00);
        sleepFor(0, 5);
        subTxKey(false);
        sleepFor(0, 15);
        txFreq = 0;
        txDv = false;
        sub.setTxMode(false);
        sub.setDvPath(false);
        if (dataTx)
            sub.setMicMuteBit(1); // stock's value, in receive as in TX
        dataTx = false;
        apply();
    }

    unlock();
    return ok && (txFreq == hz);
#endif
}

} // namespace id5100

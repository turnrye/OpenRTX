/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main unit radio section, see Id5100Radio.hpp. Register values and
 * sequences follow the stock MAIN firmware.
 */
#include <climits>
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
constexpr uint8_t SQL_DEBOUNCE = 3;      // polls of 10 ms
constexpr long long SUB_BOOT_MS = 150;   // SUB init time after reset release
constexpr long long SUB_INIT_MS = 400;   // after the ping, as stock leaves
constexpr unsigned TX_LOCK_MS = 35;      // stock's wait before SCTXS
constexpr unsigned TX_LOCK_MAX_MS = 150; // then polled for the lock up to
constexpr unsigned TX_LOCK_POLL_MS = 5;

// Calibration block offsets (from the start of the block at 0x3FB80)
constexpr uint16_t CAL_TRIM = 0x000;
constexpr uint16_t CAL_TXPWR = 0x002;
constexpr uint16_t CAL_SMETER = 0x198;
constexpr uint16_t CAL_BPF = 0x108;
constexpr uint16_t CAL_SQUELCH = 0x1B6;
constexpr uint16_t CAL_TONE = 0x0F8;       // EEPROM 0x3FC78, tone-encode.md
constexpr uint16_t CAL_DTMF = 0x100;       // EEPROM 0x3FC80
constexpr uint8_t TONE_LEVEL_DEFAULT = 43; // the bench radio's bytes
constexpr uint8_t DTMF_LEVEL_DEFAULT = 142;
constexpr uint16_t CAL_FMS = 0x040;        // FM deviation, FM L/C/H per band
constexpr uint16_t CAL_FMB = 0x07C;        // FM modulation balance, same layout

// Squelch and S-meter frequency segments
constexpr uint32_t SEG_BP[4] = { 136999999, 174000000, 399999999, 450000000 };

// Stock volume knob map, (knob, M61545 code) anchors, interpolated between
constexpr uint8_t VOL_MAP[][2] = { { 3, 127 }, { 4, 93 },   { 5, 90 },
                                   { 64, 31 }, { 127, 16 }, { 251, 1 },
                                   { 255, 0 } };

unsigned segment(uint32_t hz)
{
    unsigned s = 0;
    while (s < 4 && SEG_BP[s] <= hz)
        s++;

    return s;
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

uint8_t Calibration::refTrim(Band band) const
{
    return valid ? raw[CAL_TRIM + static_cast<unsigned>(band)] : 0x80;
}

uint8_t Calibration::toneLevel(uint32_t hz, bool narrow) const
{
    // Stock FUN_fff5ef5b: + 2 from 300 MHz, + 1 for FM-N
    if (!valid)
        return TONE_LEVEL_DEFAULT;
    return raw[CAL_TONE + ((hz >= 300000000) ? 2 : 0) + (narrow ? 1 : 0)];
}

uint8_t Calibration::dtmfLevel(uint32_t hz, bool narrow) const
{
    // Stock FUN_fff243aa: + 2 in its 375-550 MHz band, + 1 for FM-N
    if (!valid)
        return DTMF_LEVEL_DEFAULT;
    const bool uhf = (hz >= 375000000) && (hz < 550000001);
    return raw[CAL_DTMF + (uhf ? 2 : 0) + (narrow ? 1 : 0)];
}

uint8_t Calibration::squelch(Band band, uint32_t hz, bool narrow) const
{
    if (!valid)
        return 0x60;

    return raw[CAL_SQUELCH + static_cast<unsigned>(band) * 10 + (narrow ? 5 : 0)
               + segment(hz)];
}

void Calibration::smeter(Band band, uint32_t hz, uint8_t pts[3]) const
{
    static const uint8_t def[3] = { 40, 90, 160 };
    const uint8_t *p = valid ?
                         &raw[CAL_SMETER + static_cast<unsigned>(band) * 15
                              + segment(hz) * 3] :
                         def;
    std::memcpy(pts, p, 3);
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

    // 8-bit reading through the three S-meter points onto the stock display
    // scale 0/28/70, then up to 224. The reading rises with signal strength
    // when both bands' VCO rails are powered, as stock always runs them
    // (bench 2026-12-14: a nearby handheld takes AN13 from ~108 to ~173).
    // With band B's rail off the reading runs the other way — one more
    // reason band B is kept powered while parked.
    unsigned an = (band == Band::A) ? AN_L_RSSI : AN_R_RSSI;
    int v = adc_rx610_read(an) >> 2;
    uint8_t p[3];
    radio.cal.smeter(band, freq, p);

    int u;
    if (v <= p[0])
        u = 0;
    else if (v <= p[1])
        u = 28 * (v - p[0]) / ((p[1] > p[0]) ? (p[1] - p[0]) : 1);
    else
        u = 28 + 42 * (v - p[1]) / ((p[2] > p[1]) ? (p[2] - p[1]) : 1);

    if (u > 224)
        u = 224;

    // Display units to dBm: an estimate (S0 at 0, about S9+40 at full scale)
    return -127 + (u * 94) / 224;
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

    cal.valid =
        (eepromRead(Calibration::EEPROM_ADDR, cal.raw, Calibration::SIZE) == 0);
    if (cal.valid) {
        bool blank = true;
        for (uint16_t i = 0; i < Calibration::SIZE && blank; i++)
            blank = (cal.raw[i] == 0xFF);
        cal.valid = !blank;
    }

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

void Radio::apply()
{
    if (!subActive)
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
        sub.setSquelchOpen(
            r->band, r->enabled() && (r->hwSql ? r->sqlOpen : r->audioOn));
        sub.setAudio(r->band, r->enabled() && r->audioOn);
    }
    sub.setTrim(cal.refTrim(Band::A), cal.refTrim(Band::B));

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
                  bandBKeptOn);
    if (std::memcmp(exp, expWord, 3) != 0) {
        expanderLoad(exp);
        std::memcpy(expWord, exp, 3);
    }

    // Noise squelch thresholds (SC-1445 regs 8/9) and BPF tuning (R2A20169)
    static const uint8_t bpfCh[2][4] = { { 1, 2, 3, 4 }, { 10, 9, 8, 7 } };
    for (const Receiver *r : rx) {
        unsigned b = static_cast<unsigned>(r->band);
        int sql = 0;
        if (r->enabled()) {
            int base = cal.squelch(r->band, r->freq, r->narrow);
            if (r->sqlKnob > 37)
                base += (r->sqlKnob - 37) * (255 - base) / 91;
            sql = (base > 255) ? 255 : base;
        }

        if (sql != sqlReg[b]) {
            sc1445Write(static_cast<uint8_t>(8 + b), static_cast<uint8_t>(sql));
            sqlReg[b] = sql;
        }

        // BPF varactors from the tracking calibration, 0 when off
        uint8_t bpf[4] = { 0, 0, 0, 0 };
        if (r->enabled())
            cal.bpf(r->band, r->freq, bpf);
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

void Radio::applyVolume()
{
    uint8_t a = (rxA.enabled() && rxA.audioOn) ? rxA.volume : 127;
    uint8_t b = (rxB.enabled() && rxB.audioOn) ? rxB.volume : 127;
    int v = (a << 8) | b;
    if (v != volReg) {
        m61545Write(a, b);
        volReg = v;
    }
}

void Radio::poll()
{
    micKeys_poll();
    dspHost_poll(); // the DSP link: REQ filler bursts and the beep pacing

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

bool Radio::transmit(uint32_t hz)
{
#ifndef CONFIG_ID5100_TX
    (void)hz;
    return false;
#else
    if (hz != 0 && !txAllowed(hz))
        return false;

    lock();
    bool ok = true;
    if (hz != 0 && txFreq == 0) {
        // Key: TX PLL pre-tune, TX rows on the expander, wait for lock,
        // then the SUB raises the PA rails; TX_MUTE released last.
        txFreq = hz;
        sub.setTx(hz);
        sub.setTxMode(true);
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
            unsigned b = (hz < 400000000) ? 0 : 1;
            // The modulator, before the PA: stock's key-up writes (the
            // 7.4 table) -- reg 2 on, reg 0x14's TX value, and the FM
            // deviation and balance from the cal block (its centre byte;
            // stock also interpolates per frequency and trims per
            // temperature, a refinement for when a deviation meter is
            // on the bench).
            sc1445Write(0x02, 0x36);
            sc1445Write(0x14, 0x44);
            sc1445Write(0x06, cal.valid ? cal.raw[CAL_FMS + b * 6 + 1] : 0);
            sc1445Write(0x07, cal.valid ? cal.raw[CAL_FMB + b * 6 + 1] : 0);
            // The power level: the cal block carries three per band
            // (stock's PHL..PLH items, level 0 High, 1 Mid, 2 Low); pick
            // by the configured mW. Stock's 50/15/5 W (service manual
            // p.1-2) land on their own levels.
            unsigned lvl = (txPowerMw >= 30000) ?
                               0 :
                               ((txPowerMw >= 12000) ? 1 : 2);
            if (txToneDeci != 0)
                ctcss_txStart(txToneDeci, cal.toneLevel(hz, rxA.narrow));
            dtmf_setLevel(cal.dtmfLevel(hz, rxA.narrow));
            subTxKey(true);
            r2a20169Write(11, 0xFF);
            sc1445Write(static_cast<uint8_t>(0x0E + b),
                        cal.valid ? cal.raw[CAL_TXPWR + b * 6 + lvl * 2] : 0);
        }
    }

    if ((hz == 0 || !ok) && txFreq != 0) {
        // Unkey in the stock order: the tone off, TX_MUTE and APC, PA
        // rails, TX mode; then the SC-1445 to its FM receive values
        ctcss_txStop();
        r2a20169Write(11, 0x00);
        sc1445Write(0x0E, 0);
        sc1445Write(0x0F, 0);
        sc1445Write(0x02, 0x34);
        sc1445Write(0x14, 0x45);
        sc1445Write(0x06, 0x00);
        sc1445Write(0x07, 0x00);
        sleepFor(0, 5);
        subTxKey(false);
        sleepFor(0, 15);
        txFreq = 0;
        sub.setTxMode(false);
        apply();
    }

    unlock();
    return ok && (txFreq == hz);
#endif
}

} // namespace id5100

/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Basic CAT on the [DATA] port: a cut-out of the FT-991A command set, driven
 * to the radio driver directly, so a PC (Hamlib's FT-991 backend among
 * others) can tune and read the radio without a head.
 *
 * Wire grammar, as OpenRTX's CAT: two letters, fixed-width parameters, ';'
 * terminator. A set is silent, a read answers with the command and its
 * value, and any error answers "?;". CR/LF are ignored, so commands can be
 * typed in a terminal.
 *
 * Commands (the bench-useful subset; TX answers "?" unless built with
 * CONFIG_ID5100_TX):
 *
 *   FA<hz>       the rtx receiver (the selected tuner's), 9 digits in Hz;
 *                FA000146520 sets 146.52 MHz
 *   FB<hz>       TX frequency, 9 digits in Hz, as VFO-B is in split
 *   MD<d>        4 = FM wide, B = FM narrow, which also leaves a digital
 *                mode for FM; a read in a digital mode answers "?"
 *   ZM<nn>       OpenRTX's mode: 00 FM, 01 FM narrow, 02 M17, 03 DMR,
 *                04 P25, 05 D-STAR (06 TETRA); a mode the main was not
 *                built with is refused. As fork test/cs7000p-p25's CAT
 *   SQ0<pct>     squelch, 000-100 percent of the knob's range
 *   SM0          S-meter, 000-255 from the RSSI
 *   TX<d>        0 receive, 1 transmit (the FA frequency)
 *   CN0<nnn>     CTCSS tone number, 000 (67.0 Hz) to 049 (254.1 Hz)
 *   CT0<d>       tone mode: 0 off; 1 and 2 send the CN tone when keyed
 *   ID           answers ID0999;
 *   AI           auto information, answers AI0;
 *   PS           power switch, answers PS1;
 *   IF           the information record of the rtx receiver
 */

#include "cat.h"
#include "Id5100Radio.hpp"
#include "ctcss_ID5100.h"
#include "core/state.h"
#include "rtx/rtx.h"
#include <cstdlib>
#include <cstdio>
#include <cstring>

#include "console.h"

namespace
{

constexpr size_t FREQ_DIGITS = 9;

/// Map an RSSI in dBm to the S-meter's 0-255: -130 dBm is zero, -40 dBm full.
uint32_t smeterOf(int rssi)
{
    if (rssi <= -130)
        return 0;
    if (rssi >= -40)
        return 255;
    return static_cast<uint32_t>((rssi + 130) * 255 / 90);
}

/// Parse n digits of decimal, 0 on malformed input.
uint32_t parseDigits(const char *t, size_t n, bool &ok)
{
    uint32_t v = 0;
    ok = (n > 0);
    for (size_t i = 0; i < n && ok; i++) {
        if ((t[i] < '0') || (t[i] > '9'))
            ok = false;
        else
            v = v * 10 + static_cast<uint32_t>(t[i] - '0');
    }
    return v;
}

void answerFreq(const char *cmd, uint32_t hz)
{
    char out[16];
    int n = snprintf(out, sizeof(out), "%s%09lu;", cmd,
                     static_cast<unsigned long>(hz));
    puts5(out);
    (void)n;
}

/// The receiver the rtx drives, the selected tuner's: CAT acts on it.
id5100::Receiver &rtxReceiver()
{
    id5100::Radio &radio = id5100::Radio::instance();
    return radio.receiver(radio.activeBand());
}

/// The TX frequency the CAT layer holds (FB), used only by TX.
uint32_t catTxFreq = 0;

/// FA/FB: a read answers the frequency, a set tunes the rtx receiver (FA) or
/// stores the TX frequency (FB).
bool cmdF(char *args, size_t len, bool bandB)
{
    if (len == 0) {
        uint32_t hz = bandB ? catTxFreq : rtxReceiver().frequency();
        answerFreq(bandB ? "FB" : "FA", hz);
        return true;
    }

    bool ok;
    uint32_t hz = parseDigits(args, len, ok);
    if (!ok || (len != FREQ_DIGITS) || (hz < 30000000) || (hz > 999999999))
        return false;

    if (bandB) {
        catTxFreq = hz;
    } else {
        rtxReceiver().tune(hz);
    }
    return true;
}

/// The selected tuner's operating mode, as the head would set it: the state,
/// which the peer publishes to the head and hands to the rtx.
uint8_t currentMode()
{
    pthread_mutex_lock(&state_mutex);
    const uint8_t mode = state.channel.mode;
    pthread_mutex_unlock(&state_mutex);
    return mode;
}

void setMode(uint8_t mode)
{
    pthread_mutex_lock(&state_mutex);
    state.channel.mode = mode;
    pthread_mutex_unlock(&state_mutex);
}

/// MD: 4 = FM wide, B = FM narrow; a digital mode reads as none.
bool cmdMD(char *args, size_t len)
{
    id5100::Receiver &a = rtxReceiver();

    if (len == 0) {
        if (currentMode() != OPMODE_FM)
            return false;

        char out[8];
        snprintf(out, sizeof(out), "MD%c;", a.isNarrow() ? 'B' : '4');
        puts5(out);
        return true;
    }

    if (len != 1)
        return false;
    if ((args[0] == '4') || (args[0] == 'b') || (args[0] == 'B')) {
        if (currentMode() != OPMODE_FM)
            setMode(OPMODE_FM);
        a.setBandwidth((args[0] == 'b') || (args[0] == 'B'));
        return true;
    }
    return false;
}

/// The modes of ZM, numbered as fork test/cs7000p-p25's CAT
enum class ZmMode : uint8_t {
    FM = 0,
    NFM = 1,
    M17 = 2,
    DMR = 3,
    P25 = 4,
    DSTAR = 5,
    TETRA = 6,
};

/// ZM: OpenRTX's operating mode, among the ones the main runs.
bool cmdZM(char *args, size_t len)
{
    static constexpr uint8_t OPMODE_OF[] = {
        OPMODE_FM,  OPMODE_FM,    OPMODE_M17,   OPMODE_DMR,
        OPMODE_P25, OPMODE_DSTAR, OPMODE_TETRA,
    };

    if (len == 0) {
        const uint8_t mode = currentMode();
        ZmMode zm = ZmMode::FM;
        if (mode == OPMODE_FM)
            zm = rtxReceiver().isNarrow() ? ZmMode::NFM : ZmMode::FM;
        else
            for (uint8_t i = 0; i < sizeof(OPMODE_OF); i++)
                if ((i > 1) && (OPMODE_OF[i] == mode))
                    zm = static_cast<ZmMode>(i);

        char out[8];
        snprintf(out, sizeof(out), "ZM%02u;", static_cast<unsigned>(zm));
        puts5(out);
        return true;
    }

    bool ok;
    const uint32_t v = parseDigits(args, len, ok);
    if (!ok || (len != 2) || (v >= sizeof(OPMODE_OF)))
        return false;

    const uint8_t mode = OPMODE_OF[v];
    if ((rtx_modes() & (1u << mode)) == 0)
        return false;

    setMode(mode);
    if (mode == OPMODE_FM)
        rtxReceiver().setBandwidth(static_cast<ZmMode>(v) == ZmMode::NFM);
    return true;
}

/// SQ0<000-100>: the squelch knob as a percentage of its range.
bool cmdSQ(char *args, size_t len)
{
    id5100::Receiver &a = rtxReceiver();

    if ((len == 3) && (args[0] == '0')) {
        bool ok;
        uint32_t pct = parseDigits(args + 1, 2, ok);
        if (!ok || (pct > 100))
            return false;
        a.setSquelchLevel(static_cast<uint8_t>(pct * 255 / 100));
        return true;
    }

    if (len == 4 && (args[0] == '0')) {
        bool ok;
        uint32_t pct = parseDigits(args + 1, 3, ok);
        if (!ok || (pct > 100))
            return false;
        a.setSquelchLevel(static_cast<uint8_t>(pct * 255 / 100));
        return true;
    }

    if (len == 0) {
        char out[16];
        snprintf(out, sizeof(out), "SQ0%03lu;",
                 static_cast<unsigned long>(a.squelchLevel() * 100 / 255));
        puts5(out);
        return true;
    }

    return false;
}

/// SM0: the S-meter of receiver A, 000-255.
bool cmdSM(char *args, size_t len)
{
    if ((len != 1) || (args[0] != '0'))
        return false;

    char out[16];
    snprintf(out, sizeof(out), "SM0%03lu;",
             static_cast<unsigned long>(smeterOf(rtxReceiver().rssi())));
    puts5(out);
    return true;
}

/// TX0/TX1: unkey/key the transmitter on the FB frequency.
bool cmdTX(char *args, size_t len)
{
#if !defined(CONFIG_ID5100_TX)
    (void)args;
    (void)len;
    return false;
#else
    if (len != 1)
        return false;

    id5100::Radio &radio = id5100::Radio::instance();
    if (args[0] == '0') {
        radio.transmit(0);
        return true;
    }
    if (args[0] == '1') {
        radio.transmit(catTxFreq);
        return true;
    }
    return false;
#endif
}

/// The CTCSS tone number (CN) and mode (CT) the CAT layer holds.
uint8_t catToneIdx = 0;
uint8_t catToneMode = 0;

/// Give the radio the CN tone while CT says to send one.
void applyTone()
{
    const uint16_t deciHz = (catToneMode != 0) ? ctcss_toneAt(catToneIdx) : 0;
    id5100::Radio::instance().setTxTone(deciHz);
}

/// CN0<nnn>: the CTCSS tone number; CN0 reads it.
bool cmdCN(char *args, size_t len)
{
    char out[12];
    bool ok;

    if ((len < 1) || (args[0] != '0'))
        return false;

    if (len == 1) {
        snprintf(out, sizeof(out), "CN0%03u;", catToneIdx);
        puts5(out);
        return true;
    }

    uint32_t idx = parseDigits(args + 1, len - 1, ok);
    if (!ok || (len != 4) || (idx >= 50))
        return false;

    catToneIdx = static_cast<uint8_t>(idx);
    applyTone();
    return true;
}

/// CT0<d>: the tone mode, 0 off, 1 encode and decode, 2 encode; CT0 reads it.
bool cmdCT(char *args, size_t len)
{
    char out[8];

    if ((len < 1) || (args[0] != '0'))
        return false;

    if (len == 1) {
        snprintf(out, sizeof(out), "CT0%u;", catToneMode);
        puts5(out);
        return true;
    }

    if ((len != 2) || (args[1] < '0') || (args[1] > '2'))
        return false;

    catToneMode = static_cast<uint8_t>(args[1] - '0');
    applyTone();
    return true;
}

/// IF: the information record of receiver A, in the FT-991A's layout.
bool cmdIF(char *args, size_t len)
{
    (void)args;
    if (len != 0)
        return false;

    id5100::Receiver &a = rtxReceiver();
    char out[48];
    // Memory number (000), frequency, clarifier, mode, VFO, tone, fixed,
    // repeater shift
    snprintf(out, sizeof(out), "IF000%09lu+000000%c000000",
             static_cast<unsigned long>(a.frequency()),
             a.isNarrow() ? 'B' : '4');
    puts5(out);
    return true;
}

} // namespace

bool catRun(char *line, size_t len)
{
    // Two uppercase letters, then optional parameters
    if (len < 2)
        return false;
    for (size_t i = 0; i < 2; i++) {
        if ((line[i] < 'A') || (line[i] > 'Z'))
            return false;
    }

    char *args = line + 2;
    size_t argLen = len - 2;
    const char c0 = line[0], c1 = line[1];

    if ((c0 == 'F') && (c1 == 'A'))
        return cmdF(args, argLen, false);
    if ((c0 == 'F') && (c1 == 'B'))
        return cmdF(args, argLen, true);
    if ((c0 == 'M') && (c1 == 'D'))
        return cmdMD(args, argLen);
    if ((c0 == 'Z') && (c1 == 'M'))
        return cmdZM(args, argLen);
    if ((c0 == 'S') && (c1 == 'Q'))
        return cmdSQ(args, argLen);
    if ((c0 == 'S') && (c1 == 'M'))
        return cmdSM(args, argLen);
    if ((c0 == 'T') && (c1 == 'X'))
        return cmdTX(args, argLen);
    if ((c0 == 'I') && (c1 == 'F'))
        return cmdIF(args, argLen);
    if ((c0 == 'C') && (c1 == 'N'))
        return cmdCN(args, argLen);
    if ((c0 == 'C') && (c1 == 'T'))
        return cmdCT(args, argLen);
    if ((c0 == 'I') && (c1 == 'D') && (argLen == 0)) {
        puts5("ID0999;");
        return true;
    }
    if ((c0 == 'A') && (c1 == 'I') && (argLen == 0)) {
        puts5("AI0;");
        return true;
    }
    if ((c0 == 'P') && (c1 == 'S') && (argLen == 0)) {
        puts5("PS1;");
        return true;
    }
    if ((c0 == 'L') && (c1 == 'D') && (argLen == 0)) {
        // Flash support: enter Icom's update loader, so a running radio can
        // be reflashed over this same port without the break escape. The
        // flasher sends this, waits for the reset, then speaks the loader's
        // protocol.
        enterBootloader();
        return true;
    }

    return false; // not a command this radio knows
}

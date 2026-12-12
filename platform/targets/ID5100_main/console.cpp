/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The [DATA] port (SCI5, 38400 8N1) of the ID-5100 main unit:
 *
 * - Stock updater: the bytes 34 84 00 hand over to the boot block's loader
 *   (0xFFFFC7AE) from the receive interrupt, as the stock firmware does, so
 *   the PC update tool can always reflash the radio.
 * - Debug console, one command per line, to drive both receivers without
 *   the head UI:
 *     a|b <hz>              tune receiver A or B
 *     a|b off               switch it off
 *     sql a|b <0-255>       squelch knob
 *     vol a|b <0-255>       volume knob
 *     bw a|b n|w            narrow (12.5 kHz) or wide (25 kHz)
 *     audio a|b on|off      audio path gate
 *     st                    receiver status
 *     time [YY MM DD hh mm ss]   read or set the RTC
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "console.h"
#include "hwconfig.h"
#include "sci_rx610.h"
extern "C" {
#include "peripherals/rtc.h"
}
#include "Id5100Radio.hpp"

using namespace id5100;

namespace
{

constexpr uintptr_t BOOT_LOADER_CORE = 0xFFFFC7AE;

uint32_t window;            // last three bytes, for the updater sequence
char     line[64];
size_t   lineLen;

void puts5(const char *s)
{
    while(*s)
        sci_putc(UPDATE_SCI, static_cast<uint8_t>(*s++));
}

Receiver *pick(const char *s)
{
    if(s == nullptr)
        return nullptr;
    if(s[0] == 'a')
        return &Radio::instance().receiver(Band::A);
    if(s[0] == 'b')
        return &Radio::instance().receiver(Band::B);
    return nullptr;
}

void status()
{
    char out[96];
    const char name[2] = {'A', 'B'};
    for(int i = 0; i < 2; i++)
    {
        Receiver &r = Radio::instance().receiver(i == 0 ? Band::A : Band::B);
        std::snprintf(out, sizeof(out), "%c %lu sql=%s rssi=%d\r\n", name[i],
                      static_cast<unsigned long>(r.frequency()),
                      r.squelchOpen() ? "open" : "closed", r.rssi());
        puts5(out);
    }

    Radio &radio = Radio::instance();
    const uint8_t *e = radio.expanderWord();
    std::snprintf(out, sizeof(out),
                  "exp %02X %02X %02X  sqlth A=%d B=%d  cal=%s\r\n",
                  e[0], e[1], e[2], radio.squelchThreshold(Band::A),
                  radio.squelchThreshold(Band::B),
                  radio.calibrated() ? "eeprom" : "default");
    puts5(out);
}

void timeCmd(char *args)
{
    int v[6];
    if(std::sscanf(args, "%d %d %d %d %d %d", &v[0], &v[1],
                                      &v[2], &v[3], &v[4], &v[5]) == 6)
    {
        datetime_t t = {static_cast<int8_t>(v[3]), static_cast<int8_t>(v[4]),
                        static_cast<int8_t>(v[5]), 1, static_cast<int8_t>(v[2]),
                        static_cast<int8_t>(v[1]), static_cast<uint8_t>(v[0])};
        rtc_setTime(t);
    }

    datetime_t t = rtc_getTime();
    char out[40];
    std::snprintf(out, sizeof(out), "time 20%02u-%02d-%02d %02d:%02d:%02d\r\n",
                  t.year, t.month, t.date, t.hour, t.minute, t.second);
    puts5(out);
}

void run(char *cmd)
{
    if(std::strncmp(cmd, "time", 4) == 0 && (cmd[4] == '\0' || cmd[4] == ' '))
    {
        timeCmd(cmd + 4);
        return;
    }

    char *save = nullptr;
    char *w0   = strtok_r(cmd, " ", &save);
    char *w1   = strtok_r(nullptr, " ", &save);
    char *w2   = strtok_r(nullptr, " ", &save);
    if(w0 == nullptr)
        return;

    Receiver *r = nullptr;
    bool ok = true;
    if((std::strcmp(w0, "a") == 0) || (std::strcmp(w0, "b") == 0))
    {
        r = pick(w0);
        if(w1 != nullptr && std::strcmp(w1, "off") == 0)
            r->disable();
        else
            ok = (w1 != nullptr) && r->tune(std::strtoul(w1, nullptr, 10));
    }
    else if(std::strcmp(w0, "sql") == 0 && (r = pick(w1)) && w2)
        r->setSquelchLevel(static_cast<uint8_t>(std::atoi(w2)));
    else if(std::strcmp(w0, "vol") == 0 && (r = pick(w1)) && w2)
        r->setVolume(static_cast<uint8_t>(std::atoi(w2)));
    else if(std::strcmp(w0, "bw") == 0 && (r = pick(w1)) && w2)
        r->setBandwidth(w2[0] == 'n');
    else if(std::strcmp(w0, "audio") == 0 && (r = pick(w1)) && w2)
        r->setAudio(std::strcmp(w2, "on") == 0);
    else if(std::strcmp(w0, "st") == 0)
        status();
    else
        ok = false;

    puts5(ok ? "ok\r\n" : "?\r\n");
}

}  // namespace

/** SCI5 receive hook: the stock updater sequence, from the interrupt. */
extern "C" void sci_rxHook(int ch, uint8_t c)
{
    if(ch != UPDATE_SCI)
        return;

    window = ((window << 8) | c) & 0xFFFFFFu;
    if(window == 0x348400u)
    {
        asm volatile("clrpsw i" ::: "memory");
        sci_putc(UPDATE_SCI, 0xAA);
        reinterpret_cast<void (*)()>(BOOT_LOADER_CORE)();
        for(;;) ;
    }
}

void console_init()
{
    sci_init(UPDATE_SCI, SCI_BRR_38400, SCI_SEMR_38400);
    puts5("\r\nID-5100 main: OpenRTX radio\r\n");
}

void console_poll()
{
    int c;
    while((c = sci_getc(UPDATE_SCI)) >= 0)
    {
        if(c == '\r' || c == '\n')
        {
            line[lineLen] = '\0';
            if(lineLen > 0)
                run(line);
            lineLen = 0;
        }
        else if(c >= 0x20 && c < 0x7F && lineLen < sizeof(line) - 1)
        {
            line[lineLen++] = static_cast<char>(c);
        }
    }
}

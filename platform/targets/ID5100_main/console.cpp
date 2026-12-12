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
 *     eest                  settings/codeplug store state
 *     eedump [addr len]     EEPROM backup, binary with a CRC-32 (README)
 *     eerestore             EEPROM restore, hex lines (README)
 *     eeinit [force]        write an empty OpenRTX area, after an eedump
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
#include "Id5100Bus.hpp"
#include "M24M02.h"
#include "store.h"
extern "C" {
#include "id5100_link.h"
}

using namespace id5100;

namespace
{

constexpr uintptr_t BOOT_LOADER_CORE = 0xFFFFC7AE;

constexpr uint32_t DUMP_CHUNK = 128;     // per poll, so the link keeps going
constexpr size_t   LINE_DATA  = 64;      // eerestore bytes per line

uint32_t window;            // last three bytes, for the updater sequence
char     line[160];
size_t   lineLen;

// eedump in progress, sent a chunk per console_poll()
bool     dumping;
uint32_t dumpAddr;
uint32_t dumpEnd;
uint32_t dumpCrc;
bool     dumpFull;
bool     dumped;            // a whole-EEPROM eedump finished this session

bool     restoring;         // eerestore: lines are W/END
uint32_t restoreWritten;
uint32_t restoreSkipped;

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

/** CRC-32 (ISO-HDLC, as zlib), reflected, one byte at a time. */
uint32_t crc32(uint32_t crc, const uint8_t *p, size_t n)
{
    crc = ~crc;
    while(n--)
    {
        crc ^= *p++;
        for(int i = 0; i < 8; i++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }

    return ~crc;
}

int hexNibble(char c)
{
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

/** Parse exactly n hex digits. */
bool hexValue(const char *s, size_t n, uint32_t *v)
{
    *v = 0;
    for(size_t i = 0; i < n; i++)
    {
        int d = hexNibble(s[i]);
        if(d < 0)
            return false;
        *v = (*v << 4) | static_cast<uint32_t>(d);
    }

    return true;
}

void putsf(const char *fmt, unsigned long a, unsigned long b = 0,
           unsigned long c = 0)
{
    char out[64];
    std::snprintf(out, sizeof(out), fmt, a, b, c);
    puts5(out);
}

/** eedump [addr len]: start the dump, console_poll() sends it. */
void dumpCmd(char *args)
{
    unsigned long addr = 0;
    unsigned long len  = M24M02_SIZE;
    if(args[0] != '\0'
       && std::sscanf(args, "%lx %lx", &addr, &len) != 2)
    {
        puts5("?\r\n");
        return;
    }

    if(addr >= M24M02_SIZE || len == 0 || len > M24M02_SIZE - addr)
    {
        puts5("?\r\n");
        return;
    }

    putsf("EEDUMP %05lX %05lX\r\n", addr, len);
    dumping  = true;
    dumpAddr = addr;
    dumpEnd  = addr + len;
    dumpCrc  = 0;
    dumpFull = (addr == 0 && len == M24M02_SIZE);
}

/** One chunk of the dump; a read failure ends it with a bad CRC line. */
void dumpChunk()
{
    static uint8_t buf[DUMP_CHUNK];
    uint32_t n = dumpEnd - dumpAddr;
    if(n > DUMP_CHUNK)
        n = DUMP_CHUNK;

    if(id5100::eepromRead(dumpAddr, buf, n) < 0)
    {
        dumping = false;
        puts5("\r\nEEDUMP ERR IO\r\n");
        return;
    }

    dumpCrc = crc32(dumpCrc, buf, n);
    for(uint32_t i = 0; i < n; i++)
        sci_putc(UPDATE_SCI, buf[i]);

    dumpAddr += n;
    if(dumpAddr == dumpEnd)
    {
        dumping = false;
        putsf("EEDUMP CRC32 %08lX\r\n", dumpCrc);
        if(dumpFull)
            dumped = true;
    }
}

/**
 * One eerestore line: "W AAAAA <hex data> CCCC" (CRC-16/CCITT-FALSE of the
 * data) or "END". Calibration lines are skipped, unchanged lines not
 * rewritten.
 */
void restoreLine(char *l)
{
    if(std::strcmp(l, "END") == 0)
    {
        restoring = false;
        store_reload();
        putsf("EERESTORE DONE %lu %lu\r\n", restoreWritten, restoreSkipped);
        return;
    }

    size_t   len = std::strlen(l);
    uint32_t addr;
    uint32_t crc;
    if(len < 15 || l[0] != 'W' || l[1] != ' ' || l[7] != ' '
       || l[len - 5] != ' ' || !hexValue(&l[2], 5, &addr)
       || !hexValue(&l[len - 4], 4, &crc))
    {
        puts5("ERR FORMAT\r\n");
        return;
    }

    size_t  hex = len - 13;
    uint8_t data[LINE_DATA];
    uint8_t old[LINE_DATA];
    size_t  n = hex / 2;
    bool    ok = (hex % 2 == 0) && n > 0 && n <= LINE_DATA;
    for(size_t i = 0; ok && i < n; i++)
    {
        uint32_t v;
        ok = hexValue(&l[8 + 2 * i], 2, &v);
        data[i] = static_cast<uint8_t>(v);
    }

    if(!ok)
    {
        putsf("ERR %05lX FORMAT\r\n", addr);
        return;
    }

    if(link_crc16(data, n) != crc)
    {
        putsf("ERR %05lX CRC\r\n", addr);
        return;
    }

    if(addr >= M24M02_SIZE || n > M24M02_SIZE - addr)
    {
        putsf("ERR %05lX ADDR\r\n", addr);
        return;
    }

    // Icom's calibration is never written, whatever the backup holds
    if(addr >= M24M02_PROT_START)
    {
        restoreSkipped++;
        putsf("SKIP %05lX\r\n", addr);
        return;
    }

    if(addr + n > M24M02_PROT_START)
    {
        putsf("ERR %05lX ADDR\r\n", addr);
        return;
    }

    if(id5100::eepromRead(addr, old, n) == 0 && std::memcmp(old, data, n) == 0)
    {
        putsf("OK %05lX\r\n", addr);
        return;
    }

    if(id5100::eepromWrite(addr, data, n) < 0
       || id5100::eepromRead(addr, old, n) < 0
       || std::memcmp(old, data, n) != 0)
    {
        putsf("ERR %05lX IO\r\n", addr);
        return;
    }

    restoreWritten++;
    putsf("OK %05lX\r\n", addr);
}

void eeinitCmd(char *args)
{
    bool force = std::strcmp(args, " force") == 0;
    if(!dumped && !force)
    {
        puts5("EEINIT ERR run eedump first, or eeinit force\r\n");
        return;
    }

    int ret = store_format();
    if(ret < 0)
        putsf("EEINIT ERR %lu\r\n", static_cast<unsigned long>(-ret));
    else
        puts5("EEINIT OK\r\n");
}

void storeStatus()
{
    static const char *const names[] = {"ok", "not-initialised",
                                        "unsupported", "failed"};
    uint8_t body[LINK_STORE_RESULT_LEN + LINK_CPS_INFO_LEN];
    struct link_cps_info i = {};
    store_cpsRead(LINK_CPS_INFO, 0, body);
    link_unpack_cps_info(&body[LINK_STORE_RESULT_LEN], LINK_CPS_INFO_LEN, &i);

    uint8_t st = store_state();
    char out[96];
    std::snprintf(out, sizeof(out),
                  "store %s gen %u ch %u ct %u b %u dumped %s\r\n",
                  st < 4 ? names[st] : "?", store_gen(), i.ch_count,
                  i.ct_count, i.b_count, dumped ? "yes" : "no");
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

/** True if cmd is word, alone or followed by a space. */
bool isCmd(const char *cmd, const char *word)
{
    size_t n = std::strlen(word);
    return std::strncmp(cmd, word, n) == 0
        && (cmd[n] == '\0' || cmd[n] == ' ');
}

void run(char *cmd)
{
    if(restoring)
    {
        restoreLine(cmd);
        return;
    }

    if(isCmd(cmd, "time"))
    {
        timeCmd(cmd + 4);
        return;
    }

    if(isCmd(cmd, "eedump"))
    {
        dumpCmd(cmd[6] == ' ' ? cmd + 7 : cmd + 6);
        return;
    }

    if(isCmd(cmd, "eeinit"))
    {
        eeinitCmd(cmd + 6);
        return;
    }

    if(std::strcmp(cmd, "eerestore") == 0)
    {
        restoring      = true;
        restoreWritten = 0;
        restoreSkipped = 0;
        puts5("EERESTORE READY\r\n");
        return;
    }

    if(std::strcmp(cmd, "eest") == 0)
    {
        storeStatus();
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
    if(dumping)
    {
        dumpChunk();
        return;
    }

    int c;
    while(!dumping && (c = sci_getc(UPDATE_SCI)) >= 0)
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

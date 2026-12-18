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
 *     bkeep on|off          keep band B's rail and VCOs on while parked (stock does)
 *     st                    receiver status
 *     time [YY MM DD hh mm ss]   read or set the RTC
 *     eest                  settings/codeplug store state
 *     eedump [addr len]     EEPROM backup, binary with a CRC-32 (README)
 *     eerestore             EEPROM restore, hex lines (README)
 *     eeinit [force]        write an empty OpenRTX area, after an eedump
 *     memdump rom|dflash [off len]  on-chip flash, same framing as eedump
 *     dsp                   DSP link status: bring-up, frames, counters
 *     dsp reset            re-run the DSP bring-up (the bench tool)
 *     dsp hold | release   hold the DSP in reset (its flash free) or boot it
 *     tone <hz> [ms]        a tone through the DSP (default 300 ms)
 *     fsk ...               direct-carrier FSK and the discriminator
 *                           stream (fsk.h; "fsk help" lists them)
 */
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "console.h"
#include "core/state.h"
#include "peer_main.h"
#include "interfaces/platform.h"
#include "head_relay.h"
#include "hwconfig.h"
#include "sci_rx610.h"
extern "C" {
#include "peripherals/rtc.h"
}
#include "Id5100Radio.hpp"
#include "Id5100Bus.hpp"
#include "M24M02.h"
#include "adc_rx610.h"

/**
 * The startup.S recovery hook: set to "LOAD" and reset to enter Icom's
 * update loader instead of booting the app (see _PowerON_Reset).
 */
extern "C" uint32_t recovery_request; /* the ELF symbol: _recovery_request */

void enterBootloader()
{
    // The WDT registers are write-protected; each write goes through its
    // key window (manual 19.5.1): WINB with 5Ah for the RSTCSR's RSTE bit,
    // WINA with A5h for TCSR. TMS|TME starts the watchdog; TCNT overflows
    // in a few milliseconds and the RSTE-enabled overflow resets the chip.
    *(volatile uint16_t *)0x00008802Au = 0x5A40u; /* RSTE = 1 */
    recovery_request = 0x4C4F4144u;               /* "LOAD" */
    *(volatile uint16_t *)0x000088028u = 0xA5F8u; /* TMS|TME|CKS=0 */
    for (;;) {
    } /* the reset comes; nothing answers after this point */
}
extern "C" {
#include "mic_keys.h"
#include "ctcss_ID5100.h"
#include "dtmf_ID5100.h"
#include "dsp_host.h"
}
#include "interfaces/delays.h" /* getTick: the poll/expiry diagnostics */
#include "interfaces/arch_registers.h"
#include "store.h"
#include "fsk.h"
extern "C" {
#include "core/crc.h"
}

using namespace id5100;

void puts5(const char *s)
{
    while (*s)
        sci_putc(UPDATE_SCI, static_cast<uint8_t>(*s++));
}

namespace
{

constexpr uintptr_t BOOT_LOADER_CORE = 0xFFFFC7AE;

constexpr uint32_t DUMP_CHUNK = 128; // per poll, so the link keeps going
constexpr size_t LINE_DATA = 64;     // eerestore bytes per line

uint32_t window; // last three bytes, for the updater sequence
// 34 84 02 seen: the main loop relays [DATA] to the head
volatile bool relayAsked;
char line[160];
size_t lineLen;

// eedump in progress, sent a chunk per console_poll()
bool dumping;
uint32_t dumpAddr;
uint32_t dumpEnd;
uint32_t dumpCrc;
bool dumpFull;
bool dumped;                     // a whole-EEPROM eedump finished this session
const volatile uint8_t *dumpMem; // memdump: on-chip flash, else EEPROM
bool dumpDflash;                 // memdump dflash: DFLRE to restore at the end

// On-chip flash for memdump (R01UH0032EJ0120 §26, §27). Named regions only:
// an arbitrary address could be an I/O register that a read disturbs.
constexpr uintptr_t ROM_START = 0xFFF00000;
constexpr uint32_t ROM_SIZE = 0x100000;
constexpr uintptr_t DFLASH_START = 0x00100000;
constexpr uint32_t DFLASH_SIZE = 0x8000;
// DFLRE (§27.2.4): reads of data blocks DB0-DB3 are off after reset; a word
// write with key 2Dh in the upper byte sets them.
volatile uint16_t *const DFLRE =
    reinterpret_cast<volatile uint16_t *>(0x007FC440);
constexpr uint16_t DFLRE_ALL = 0x2D0F;
constexpr uint16_t DFLRE_NONE = 0x2D00;

bool restoring;   // eerestore: lines are W/END
bool fskDropping; // the line of a byte that stopped the FSK engine
uint32_t restoreWritten;
uint32_t restoreSkipped;

Receiver *pick(const char *s)
{
    if (s == nullptr)
        return nullptr;
    if (s[0] == 'a')
        return &Radio::instance().receiver(Band::A);
    if (s[0] == 'b')
        return &Radio::instance().receiver(Band::B);
    return nullptr;
}

/** The last key-up: the TX band's PLL lock, the LO modes, the expanders. */
void txDiag()
{
    const Radio::TxAttempt &a = Radio::instance().lastTx();
    char out[96];
    snprintf(out, sizeof(out),
             "tx %lu %s after %u ms P8=%02X sub17=%02X exp %02X %02X %02X\r\n",
             static_cast<unsigned long>(a.hz), a.locked ? "locked" : "UNLOCKED",
             a.waitedMs, a.p8, a.sub17, a.exp[0], a.exp[1], a.exp[2]);
    puts5(out);
}

void status()
{
    char out[96];
    uint32_t selN;
    long long selAt;
    peerMain_selectChanges(&selN, &selAt);
    std::snprintf(out, sizeof(out),
                  "active %c dual %u  selected changed %lu times, last at "
                  "%lu s\r\n",
                  (Radio::instance().activeBand() == Band::A) ? 'A' : 'B',
                  state.dualRx ? 1u : 0u, static_cast<unsigned long>(selN),
                  static_cast<unsigned long>(selAt / 1000));
    puts5(out);
    uint32_t by[SEL_ORIGINS];
    peerMain_selectOrigins(by);
    std::snprintf(out, sizeof(out),
                  "selected by link %lu mic %lu local %lu since power-on\r\n",
                  static_cast<unsigned long>(by[SEL_LINK]),
                  static_cast<unsigned long>(by[SEL_MIC]),
                  static_cast<unsigned long>(by[SEL_LOCAL]));
    puts5(out);
    uint8_t fanCode, fanTemp;
    Radio::instance().fanState(fanCode, fanTemp);
    std::snprintf(out, sizeof(out), "fan %02X temp %02X\r\n", fanCode, fanTemp);
    puts5(out);
    std::snprintf(
        out, sizeof(out),
        "tuners: ch %lu vfo %lu mode %u S%u | alt ch %lu vfo %lu mode %u "
        "S%u\r\n",
        static_cast<unsigned long>(state.channel.rx_frequency),
        static_cast<unsigned long>(state.vfo_channel.rx_frequency),
        state.tuner_mode, state.channel.sqlLevel,
        static_cast<unsigned long>(state.alt.channel.rx_frequency),
        static_cast<unsigned long>(state.alt.vfo_channel.rx_frequency),
        state.alt.tuner_mode, state.alt.channel.sqlLevel);
    puts5(out);
    const char name[2] = { 'A', 'B' };
    for (int i = 0; i < 2; i++) {
        Receiver &r = Radio::instance().receiver(i == 0 ? Band::A : Band::B);
        std::snprintf(out, sizeof(out), "%c %lu sql=%s rssi=%d\r\n", name[i],
                      static_cast<unsigned long>(r.frequency()),
                      r.squelchOpen() ? "open" : "closed", r.rssi());
        puts5(out);
    }

    Radio &radio = Radio::instance();
    const uint8_t *e = radio.expanderWord();
    std::snprintf(
        out, sizeof(out),
        "exp %02X %02X %02X  sqlth A=%d B=%d  cal=%s  knob=%d/%d sql=%u\r\n",
        e[0], e[1], e[2], radio.squelchThreshold(Band::A),
        radio.squelchThreshold(Band::B),
        radio.calibrated() ? "eeprom" : "default", peerMain_sqlKnob(0),
        peerMain_sqlKnob(1), state.channel.sqlLevel);
    puts5(out);

    // Raw inputs: RSSI A/D (AN13 A, AN2 B, 8-bit), P3 (P31 L_SQL, P37 R_SQL,
    // high = noise), P8 (P83 L_UNLK, P82 R_UNLK, low = unlocked),
    // PH (PH6 SCACK), SUB frames sent / not acknowledged
    std::snprintf(out, sizeof(out),
                  "raw rssiA=%d rssiB=%d P3=%02X P8=%02X PH=%02X sub=%u/%u\r\n",
                  adc_rx610_read(13) >> 2, adc_rx610_read(2) >> 2, PORT_PORT(3),
                  PORT_PORT(8), PORT_PORT(PH), radio.subFramesSent(),
                  radio.subFramesFailed());
    puts5(out);

    fsk_status(out, sizeof(out));
    puts5(out);
}

/** CRC-32 (ISO-HDLC, as zlib), reflected, one byte at a time. */
uint32_t crc32(uint32_t crc, const uint8_t *p, size_t n)
{
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }

    return ~crc;
}

int hexNibble(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

/** Parse exactly n hex digits. */
bool hexValue(const char *s, size_t n, uint32_t *v)
{
    *v = 0;
    for (size_t i = 0; i < n; i++) {
        int d = hexNibble(s[i]);
        if (d < 0)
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
    unsigned long len = M24M02_SIZE;
    if (args[0] != '\0' && std::sscanf(args, "%lx %lx", &addr, &len) != 2) {
        puts5("?\r\n");
        return;
    }

    if (addr >= M24M02_SIZE || len == 0 || len > M24M02_SIZE - addr) {
        puts5("?\r\n");
        return;
    }

    putsf("EEDUMP %05lX %05lX\r\n", addr, len);
    dumping = true;
    dumpAddr = addr;
    dumpEnd = addr + len;
    dumpCrc = 0;
    dumpFull = (addr == 0 && len == M24M02_SIZE);
    dumpMem = nullptr;
    dumpDflash = false;
}

/** memdump rom|dflash [off len]: read-only, console_poll() sends it. */
void memdumpCmd(char *args)
{
    uintptr_t base;
    uint32_t size;
    bool dflash = false;
    char *rest;
    if (std::strncmp(args, "rom", 3) == 0
        && (args[3] == '\0' || args[3] == ' ')) {
        base = ROM_START;
        size = ROM_SIZE;
        rest = args + 3;
    } else if (std::strncmp(args, "dflash", 6) == 0
               && (args[6] == '\0' || args[6] == ' ')) {
        base = DFLASH_START;
        size = DFLASH_SIZE;
        dflash = true;
        rest = args + 6;
    } else {
        puts5("?\r\n");
        return;
    }

    unsigned long off = 0;
    unsigned long len = size;
    if (rest[0] != '\0' && std::sscanf(rest, "%lx %lx", &off, &len) != 2) {
        puts5("?\r\n");
        return;
    }

    if (off >= size || len == 0 || len > size - off) {
        puts5("?\r\n");
        return;
    }

    if (dflash)
        *DFLRE = DFLRE_ALL;

    putsf("MEMDUMP %08lX %05lX\r\n", base + off, len);
    dumping = true;
    dumpAddr = base + off;
    dumpEnd = base + off + len;
    dumpCrc = 0;
    dumpFull = false;
    dumpMem = reinterpret_cast<const volatile uint8_t *>(base);
    dumpDflash = dflash;
}

/** One chunk of the dump; a read failure ends it with a bad CRC line. */
void dumpChunk()
{
    static uint8_t buf[DUMP_CHUNK];
    uint32_t n = dumpEnd - dumpAddr;
    if (n > DUMP_CHUNK)
        n = DUMP_CHUNK;

    if (dumpMem != nullptr) {
        // dumpAddr is the CPU address; dumpMem is the region's base
        uintptr_t base = reinterpret_cast<uintptr_t>(dumpMem);
        for (uint32_t i = 0; i < n; i++)
            buf[i] = dumpMem[dumpAddr - base + i];
    } else if (id5100::eepromRead(dumpAddr, buf, n) < 0) {
        dumping = false;
        puts5("\r\nEEDUMP ERR IO\r\n");
        return;
    }

    dumpCrc = crc32(dumpCrc, buf, n);
    for (uint32_t i = 0; i < n; i++)
        sci_putc(UPDATE_SCI, buf[i]);

    dumpAddr += n;
    if (dumpAddr == dumpEnd) {
        dumping = false;
        if (dumpDflash) {
            *DFLRE = DFLRE_NONE;
            dumpDflash = false;
        }
        putsf(dumpMem != nullptr ? "MEMDUMP CRC32 %08lX\r\n" :
                                   "EEDUMP CRC32 %08lX\r\n",
              dumpCrc);
        if (dumpFull)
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
    if (std::strcmp(l, "END") == 0) {
        restoring = false;
        store_reload();
        putsf("EERESTORE DONE %lu %lu\r\n", restoreWritten, restoreSkipped);
        return;
    }

    size_t len = std::strlen(l);
    uint32_t addr;
    uint32_t crc;
    if (len < 15 || l[0] != 'W' || l[1] != ' ' || l[7] != ' '
        || l[len - 5] != ' ' || !hexValue(&l[2], 5, &addr)
        || !hexValue(&l[len - 4], 4, &crc)) {
        puts5("ERR FORMAT\r\n");
        return;
    }

    size_t hex = len - 13;
    uint8_t data[LINE_DATA];
    uint8_t old[LINE_DATA];
    size_t n = hex / 2;
    bool ok = (hex % 2 == 0) && n > 0 && n <= LINE_DATA;
    for (size_t i = 0; ok && i < n; i++) {
        uint32_t v;
        ok = hexValue(&l[8 + 2 * i], 2, &v);
        data[i] = static_cast<uint8_t>(v);
    }

    if (!ok) {
        putsf("ERR %05lX FORMAT\r\n", addr);
        return;
    }

    if (crc_ccittFalse(data, n) != crc) {
        putsf("ERR %05lX CRC\r\n", addr);
        return;
    }

    if (addr >= M24M02_SIZE || n > M24M02_SIZE - addr) {
        putsf("ERR %05lX ADDR\r\n", addr);
        return;
    }

    // Icom's calibration is never written, whatever the backup holds
    if (addr >= STORE_ICOM_CAL_START) {
        restoreSkipped++;
        putsf("SKIP %05lX\r\n", addr);
        return;
    }

    if (addr + n > STORE_ICOM_CAL_START) {
        putsf("ERR %05lX ADDR\r\n", addr);
        return;
    }

    if (id5100::eepromRead(addr, old, n) == 0
        && std::memcmp(old, data, n) == 0) {
        putsf("OK %05lX\r\n", addr);
        return;
    }

    if (id5100::eepromWrite(addr, data, n) < 0
        || id5100::eepromRead(addr, old, n) < 0
        || std::memcmp(old, data, n) != 0) {
        putsf("ERR %05lX IO\r\n", addr);
        return;
    }

    restoreWritten++;
    putsf("OK %05lX\r\n", addr);
}

void eeinitCmd(char *args)
{
    bool force = std::strcmp(args, " force") == 0;
    if (!dumped && !force) {
        puts5("EEINIT ERR run eedump first, or eeinit force\r\n");
        return;
    }

    int ret = store_format();
    if (ret < 0)
        putsf("EEINIT ERR %lu\r\n", static_cast<unsigned long>(-ret));
    else
        puts5("EEINIT OK\r\n");
}

void storeStatus()
{
    static const char *const names[] = { "ok", "not-initialised", "unsupported",
                                         "failed" };
    // Counts first in the info record, 16 bits each, little-endian
    uint8_t info[14] = {};
    size_t len = sizeof(info);
    store_cpsRead(STORE_KIND_INFO, 0, info, &len);
    unsigned c[3];
    for (int i = 0; i < 3; i++)
        c[i] = info[2 * i] | (info[2 * i + 1] << 8);

    uint8_t st = store_state();
    char out[96];
    std::snprintf(out, sizeof(out),
                  "store %s gen %u ch %u ct %u b %u dumped %s\r\n",
                  st < 4 ? names[st] : "?", store_gen(), c[0], c[1], c[2],
                  dumped ? "yes" : "no");
    puts5(out);
}

void timeCmd(char *args)
{
    int v[6];
    if (std::sscanf(args, "%d %d %d %d %d %d", &v[0], &v[1], &v[2], &v[3],
                    &v[4], &v[5])
        == 6) {
        datetime_t t = { static_cast<int8_t>(v[3]), static_cast<int8_t>(v[4]),
                         static_cast<int8_t>(v[5]), 1,
                         static_cast<int8_t>(v[2]), static_cast<int8_t>(v[1]),
                         static_cast<uint8_t>(v[0]) };
        rtc_setTime(t);
    }

    datetime_t t = rtc_getTime();
    char out[40];
    std::snprintf(out, sizeof(out), "time 20%02u-%02d-%02d %02d:%02d:%02d\r\n",
                  t.year, t.month, t.date, t.hour, t.minute, t.second);
    puts5(out);
}

/** dsp [reset]: the DSP link's bring-up state, live pins and counters. */
void dspCmd(char *args)
{
    struct dspDiag d;
    dspHost_diag(&d);

    if ((std::strcmp(args, "hold") == 0)
        || (std::strcmp(args, "release") == 0)) {
        // Hold the DSP in reset with the radio on, so a programmer can
        // reach its boot flash; release boots it again
        const bool hold = (args[0] == 'h');
        dspHost_holdReset(hold);
        puts5(hold ? "dsp held in reset\r\n" : "dsp released\r\n");
        return;
    }

    if (std::strncmp(args, "clock ", 6) == 0) {
        // Clock filler bytes by hand, then show what came back
        dspHost_clock(static_cast<uint8_t>(std::strtoul(args + 6, nullptr, 0)));
        sleepFor(0, 20);
        uint8_t raw[16];
        uint8_t n = dspHost_rawRx(raw, sizeof(raw));
        char out[64];
        int k = std::snprintf(out, sizeof(out), "rx %u:", n);
        for (uint8_t i = 0; (i < n) && (k < 60); i++)
            k += std::snprintf(out + k, sizeof(out) - k, " %02X", raw[i]);
        puts5(out);
        puts5("\r\n");
        return;
    }

    if (std::strncmp(args, "reset", 5) == 0) {
        if (args[5] == ' ')
            dspHost_setBootMs(
                static_cast<uint16_t>(std::strtoul(args + 6, nullptr, 0)));
        // One thread runs the bring-up (the housekeeping poll), so ask it
        // and wait for the completion counter.
        uint16_t before = d.resets;
        dspHost_requestReset();
        for (int i = 0; i < 400; i++) { // 2 s at 5 ms steps
            dspHost_diag(&d);
            if (d.resets != before)
                break;
            sleepFor(0, 5);
        }
        char out[48];
        std::snprintf(out, sizeof(out), "dsp reset %s present=%u ready=%u\r\n",
                      d.resets != before ? "done" : "timeout", d.present,
                      d.ready);
        puts5(out);
        return;
    }

    if (args[0] != '\0') {
        puts5("?\r\n");
        return;
    }

    char out[96];
    std::snprintf(out, sizeof(out),
                  "dsp %s ready=%u resets=%u status=%02X "
                  "last=%02X %02X %02X %02X\r\n",
                  d.started ? (d.present ? "present" : "absent") : "off",
                  d.ready, d.resets, d.status, d.lastStatus[0], d.lastStatus[1],
                  d.lastStatus[2], d.lastStatus[3]);
    puts5(out);
    std::snprintf(out, sizeof(out),
                  "tx=%u rx=%u other=%u resync=%u busy=%u req=%u "
                  "P47=%u P33=%u\r\n",
                  d.txFrames, d.rxFrames, d.rxOther, d.resyncs, d.linkActive,
                  d.dspReq, (PORT_PORT(4) >> 7) & 1, (PORT_PORT(3) >> 3) & 1);
    puts5(out);
    std::snprintf(out, sizeof(out), "pcm state=%u frames=%u lost=%u\r\n",
                  d.pcmState, d.pcmFrames, d.pcmUnderruns);
    puts5(out);
    std::snprintf(out, sizeof(out), "reqEdges=%u rxBytes=%u bootMs=%u\r\n",
                  d.reqEdges, d.rxBytes, d.bootMs);
    puts5(out);
}

/** tone <hz> [ms]: a tone on band A's speaker through the DSP. */
void toneCmd(char *args)
{
    char *end = nullptr;
    const unsigned long hz = std::strtoul(args, &end, 0);
    const unsigned long ms = (end && *end) ? std::strtoul(end, nullptr, 0) :
                                             300;

    if ((hz == 0) || (hz > 3500) || (ms > 5000)) {
        puts5("?\r\n");
        return;
    }

    dspHost_tonePlay(static_cast<uint16_t>(hz), static_cast<uint16_t>(ms));
    puts5("tone ok\r\n");
}

/** The console's name for an FSK error. */
const char *fskError(int err)
{
    switch (-err) {
        case ENOTSUP:
            return "notx";
        case EBUSY:
            return "busy";
        case EPERM:
            return "band";
        case ENODATA:
            return "incomplete";
        case ERANGE:
            return "range";
        case E2BIG:
            return "toolong";
        case ENOSPC:
            return "full";
        case ENOTCONN:
            return "notcal";
        default:
            return "inval";
    }
}

/** Answer an FSK command: "fsk <what> ok[ detail]" or "fsk ERR <name>". */
void fskReply(const char *what, int ret, const char *detail = "")
{
    char out[96];
    if (ret < 0)
        std::snprintf(out, sizeof(out), "fsk ERR %s\r\n", fskError(ret));
    else
        std::snprintf(out, sizeof(out), "fsk %s ok%s\r\n", what, detail);
    puts5(out);
}

const char FSK_HELP[] =
    "fsk                         status and both bands' values\r\n"
    "fsk par [a|b [k|c|d|t|g <v>]]  band values: k REFC mHz/count, c REFC "
    "centre (-1 stock), d DA0 mHz/count (0 off), t DA0 tau ms, g reg 6 "
    "(-1 stock)\r\n"
    "fsk max <s>                 key-up ceiling, 1-120 s\r\n"
    "fsk cal <hz>                calibration carrier at Low\r\n"
    "fsk trim <0-255> | da <+-511>  move it\r\n"
    "fsk load <mode> <unit us> <spacing mHz> <n> [ramp ms]\r\n"
    "fsk sym <TTUU...>           append symbols (tone, units; hex)\r\n"
    "fsk sum                     symbols loaded and their CRC-16\r\n"
    "fsk go <hz> <offset Hz> [delay ms]  key at Low and play\r\n"
    "fsk stop                    unkey; any byte but LF also stops a play\r\n"
    "fsk rx a|b                  stream the band's discriminator\r\n";

/** fsk ...: the direct-carrier FSK engine (fsk.h). */
void fskCmd(char *args)
{
    char *save = nullptr;
    char *w[7] = {};
    w[0] = strtok_r(args, " ", &save);
    for (int i = 1; i < 7; i++)
        w[i] = strtok_r(nullptr, " ", &save);

    char out[112];
    auto num = [](const char *t) { return std::strtol(t, nullptr, 0); };
    auto band = [](const char *t) -> int {
        if ((t == nullptr) || (t[1] != '\0'))
            return -1;
        return (t[0] == 'a') ? 0 : ((t[0] == 'b') ? 1 : -1);
    };

    if (w[0] == nullptr) {
        fsk_status(out, sizeof(out));
        puts5(out);
        for (uint8_t b = 0; b < 2; b++) {
            fsk_params(b, out, sizeof(out));
            puts5(out);
        }
        return;
    }

    const char *cmd = w[0];
    if (std::strcmp(cmd, "help") == 0) {
        puts5(FSK_HELP);
    } else if (std::strcmp(cmd, "par") == 0) {
        const int b = band(w[1]);
        if ((w[1] != nullptr) && (b < 0)) {
            fskReply("par", -EINVAL);
            return;
        }
        if ((b >= 0) && (w[2] != nullptr)) {
            const int ret = (w[3] != nullptr) ?
                                fsk_setParam(static_cast<uint8_t>(b), w[2][0],
                                             num(w[3])) :
                                -EINVAL;
            if ((ret < 0) || (w[2][1] != '\0')) {
                fskReply("par", (ret < 0) ? ret : -EINVAL);
                return;
            }
        }
        for (uint8_t i = 0; i < 2; i++) {
            if ((b < 0) || (b == i)) {
                fsk_params(i, out, sizeof(out));
                puts5(out);
            }
        }
    } else if ((std::strcmp(cmd, "max") == 0) && w[1]) {
        fskReply("max", fsk_setMaxKey(static_cast<uint32_t>(num(w[1]))));
    } else if ((std::strcmp(cmd, "cal") == 0) && w[1]) {
        fskReply("cal", fsk_cal(std::strtoul(w[1], nullptr, 10)));
    } else if ((std::strcmp(cmd, "trim") == 0) && w[1]) {
        fskReply("trim", fsk_calSet(num(w[1]), INT32_MIN));
    } else if ((std::strcmp(cmd, "da") == 0) && w[1]) {
        fskReply("da", fsk_calSet(-1, num(w[1])));
    } else if ((std::strcmp(cmd, "load") == 0) && w[1] && w[2] && w[3]
               && w[4]) {
        const uint32_t ramp = w[5] ? std::strtoul(w[5], nullptr, 10) : 0;
        fskReply("load",
                 fsk_load(w[1], std::strtoul(w[2], nullptr, 10), num(w[3]),
                          std::strtoul(w[4], nullptr, 10), ramp));
    } else if ((std::strcmp(cmd, "sym") == 0) && w[1]) {
        const int ret = fsk_symbols(w[1]);
        size_t have, want;
        fsk_checksum(&have, &want);
        char detail[24];
        std::snprintf(detail, sizeof(detail), " %u/%u",
                      static_cast<unsigned>(have), static_cast<unsigned>(want));
        fskReply("sym", ret, detail);
    } else if (std::strcmp(cmd, "sum") == 0) {
        size_t have, want;
        const uint16_t crc = fsk_checksum(&have, &want);
        char detail[24];
        std::snprintf(detail, sizeof(detail), " %u/%u %04X",
                      static_cast<unsigned>(have), static_cast<unsigned>(want),
                      crc);
        fskReply("sum", 0, detail);
    } else if ((std::strcmp(cmd, "go") == 0) && w[1] && w[2]) {
        const uint32_t delay = w[3] ? std::strtoul(w[3], nullptr, 10) : 0;
        const int ret = fsk_go(std::strtoul(w[1], nullptr, 10),
                               static_cast<int32_t>(num(w[2])), delay);
        char detail[16];
        std::snprintf(detail, sizeof(detail), " %d", ret);
        fskReply("go", ret, detail);
    } else if (std::strcmp(cmd, "stop") == 0) {
        fsk_stop(FskEnd::STOP);
        fskReply("stop", 0);
    } else if ((std::strcmp(cmd, "rx") == 0) && (band(w[1]) >= 0)) {
        // The reply goes first: the stream follows it
        const int b = band(w[1]);
        if (fsk_busy()) {
            fskReply("rx", -EBUSY);
            return;
        }
        fskReply("rx", 0);
        fsk_rx(static_cast<uint8_t>(b));
    } else {
        fskReply("?", -EINVAL);
    }
}

/** True if cmd is word, alone or followed by a space. */
bool isCmd(const char *cmd, const char *word)
{
    size_t n = std::strlen(word);
    return std::strncmp(cmd, word, n) == 0 && (cmd[n] == '\0' || cmd[n] == ' ');
}

void run(char *cmd)
{
    if (restoring) {
        restoreLine(cmd);
        return;
    }

    if (isCmd(cmd, "time")) {
        timeCmd(cmd + 4);
        return;
    }

    if (isCmd(cmd, "eedump")) {
        dumpCmd(cmd[6] == ' ' ? cmd + 7 : cmd + 6);
        return;
    }

    if (isCmd(cmd, "memdump")) {
        memdumpCmd(cmd[7] == ' ' ? cmd + 8 : cmd + 7);
        return;
    }

    if (isCmd(cmd, "dsp")) {
        dspCmd(cmd[3] == ' ' ? cmd + 4 : cmd + 3);
        return;
    }

    if (isCmd(cmd, "tone")) {
        toneCmd(cmd[4] == ' ' ? cmd + 5 : cmd + 4);
        return;
    }

    if (isCmd(cmd, "fsk")) {
        fskCmd(cmd[3] == ' ' ? cmd + 4 : cmd + 3);
        return;
    }

    if (isCmd(cmd, "eeinit")) {
        eeinitCmd(cmd + 6);
        return;
    }

    if (std::strcmp(cmd, "eerestore") == 0) {
        restoring = true;
        restoreWritten = 0;
        restoreSkipped = 0;
        puts5("EERESTORE READY\r\n");
        return;
    }

    if (std::strcmp(cmd, "eest") == 0) {
        storeStatus();
        return;
    }

    char *save = nullptr;
    char *w0 = strtok_r(cmd, " ", &save);
    char *w1 = strtok_r(nullptr, " ", &save);
    char *w2 = strtok_r(nullptr, " ", &save);
    char *w3 = strtok_r(nullptr, " ", &save);
    char *w4 = strtok_r(nullptr, " ", &save);
    char *w5 = strtok_r(nullptr, " ", &save);
    char *w6 = strtok_r(nullptr, " ", &save);
    if (w0 == nullptr)
        return;

    // Bring-up pokes, bypassing the radio driver (receive-side parts only)
    auto num = [](const char *w) {
        return static_cast<uint8_t>(std::strtoul(w, nullptr, 0));
    };
    if (std::strcmp(w0, "subw") == 0 && w1 && w2) {
        // One SUB register; 0x1E only with the TX-mode bit clear (hello)
        uint8_t idx = num(w1), val = num(w2), frame[8];
        bool ok = (idx < 0x1E) || ((idx == 0x1E) && ((val & 0x01) == 0));
        if (ok)
            ok = subSend(frame, subEncode(idx, &val, 1, frame));
        puts5(ok ? "ok\r\n" : "?\r\n");
        return;
    }
    if (std::strcmp(w0, "scw") == 0 && w1 && w2) {
        // SC-1445 register; the TX power registers 0x0E/0x0F are refused
        uint8_t reg = num(w1);
        bool ok = (reg != 0x0E) && (reg != 0x0F) && (reg < 0x20);
        if (ok)
            sc1445Write(reg, num(w2));
        puts5(ok ? "ok\r\n" : "?\r\n");
        return;
    }
    if (std::strcmp(w0, "vco") == 0 && pick(w1) && w2) {
        /* The VCO reach survey, receive only: force a band's expander E byte
         * (VCO and front-end enables, Id5100Sub.cpp RX_E) while it
         * receives, or step its frequency and log the PLL's lock.
         *   vco a|b <E byte>|off
         *   vco a|b sweep <start Hz> <stop Hz> <step Hz> [settle ms]
         * Each sweep line is "<Hz> <locked 0/1> <lock voltage 0-255>". */
        Receiver *r = pick(w1);
        const Band band = (w1[0] == 'a') ? Band::A : Band::B;
        Radio &radio = Radio::instance();
        if (std::strcmp(w2, "off") == 0) {
            radio.forceVco(band, -1);
        } else if ((std::strcmp(w2, "sweep") == 0) && w3 && w4 && w5) {
            const uint32_t start = std::strtoul(w3, nullptr, 10);
            const uint32_t stop = std::strtoul(w4, nullptr, 10);
            const uint32_t step = std::strtoul(w5, nullptr, 10);
            const unsigned settle = w6 ? std::strtoul(w6, nullptr, 10) : 30;
            if ((step == 0) || (stop < start)
                || ((stop - start) / step > 1000)) {
                puts5("?\r\n");
                return;
            }
            const uint32_t was = r->frequency();
            char line[48];
            for (uint32_t f = start; f <= stop; f += step) {
                if (!r->tune(f)) {
                    std::snprintf(line, sizeof(line), "%lu -\r\n",
                                  static_cast<unsigned long>(f));
                } else {
                    sleepFor(0, settle);
                    std::snprintf(line, sizeof(line), "%lu %u %u\r\n",
                                  static_cast<unsigned long>(f),
                                  radio.pllLocked(band) ? 1u : 0u,
                                  radio.lockVoltage(band));
                }
                puts5(line);
                if (stop - f < step)
                    break;
            }
            if (was != 0)
                r->tune(was);
        } else {
            radio.forceVco(band, num(w2));
        }
        puts5("ok\r\n");
        return;
    }
    if (std::strcmp(w0, "bpf") == 0 && pick(w1) && w2) {
        // All four BPF varactor D/As of a band, for the filter survey:
        // bpf a|b <0-255>|off ("off" = the tracking calibration again)
        const Band band = (w1[0] == 'a') ? Band::A : Band::B;
        Radio::instance().forceBpf(
            band, (std::strcmp(w2, "off") == 0) ? -1 : num(w2));
        puts5("ok\r\n");
        return;
    }
    if (std::strcmp(w0, "daw") == 0 && w1 && w2) {
        // R2A20169 channel; 11 (TX_MUTE) is refused
        uint8_t ch = num(w1);
        bool ok = (ch >= 1) && (ch <= 12) && (ch != 11);
        if (ok)
            r2a20169Write(ch, num(w2));
        puts5(ok ? "ok\r\n" : "?\r\n");
        return;
    }
    if (std::strcmp(w0, "expw") == 0 && w1 && w2 && w3) {
        // CD4094 words; the MODMUTE bits (TX modulation) are cleared
        uint8_t w[3] = { num(w1), static_cast<uint8_t>(num(w2) & ~0x02),
                         static_cast<uint8_t>(num(w3) & ~0x80) };
        expanderLoad(w);
        puts5("ok\r\n");
        return;
    }
    if (std::strcmp(w0, "peek") == 0 && w1) {
        // Read-only: up to 32 bytes from the I/O register area
        uint32_t a = std::strtoul(w1, nullptr, 0);
        unsigned n = w2 ? std::strtoul(w2, nullptr, 0) : 1;
        if (n > 32 || a < 0x00080000u || a + n > 0x00100000u) {
            puts5("?\r\n");
            return;
        }
        char out[8];
        for (unsigned i = 0; i < n; i++) {
            std::snprintf(out, sizeof(out), "%02X ",
                          *reinterpret_cast<volatile uint8_t *>(a + i));
            puts5(out);
        }
        puts5("\r\nok\r\n");
        return;
    }

    Receiver *r = nullptr;
    bool ok = true;
    if ((std::strcmp(w0, "a") == 0) || (std::strcmp(w0, "b") == 0)) {
        r = pick(w0);
        if (w1 != nullptr && std::strcmp(w1, "off") == 0)
            r->disable();
        else
            ok = (w1 != nullptr) && r->tune(std::strtoul(w1, nullptr, 10));
    } else if (std::strcmp(w0, "sql") == 0 && (r = pick(w1)) && w2)
        r->setSquelchLevel(static_cast<uint8_t>(std::atoi(w2)));
    else if (std::strcmp(w0, "vol") == 0 && (r = pick(w1)) && w2)
        r->setVolume(static_cast<uint8_t>(std::atoi(w2)));
    else if (std::strcmp(w0, "bw") == 0 && (r = pick(w1)) && w2)
        r->setBandwidth(w2[0] == 'n');
    else if (std::strcmp(w0, "audio") == 0 && (r = pick(w1)) && w2)
        r->setAudio(std::strcmp(w2, "on") == 0);
    else if (std::strcmp(w0, "miccap") == 0) {
        // A 3 s tight-loop capture of P27 (98_DATA) transitions: the pulse
        // widths of one mic-key press, printed as loop-count deltas.
        static struct {
            uint32_t t;
            bool lvl;
        } edges[200];
        unsigned n = 0;
        bool lastL = (*(volatile uint8_t *)0x8C042 & 0x80) != 0;
        uint32_t t = 0;
        for (; t < 150000000u && n < 200u; t++) {
            bool l = (*(volatile uint8_t *)0x8C042 & 0x80) != 0;
            if (l != lastL) {
                edges[n].t = t;
                edges[n].lvl = l;
                n++;
                lastL = l;
            }
        }
        char out3[64];
        std::snprintf(out3, sizeof(out3), "miccap %u edges in %lu loops\r\n", n,
                      static_cast<unsigned long>(t));
        puts5(out3);
        uint32_t prev = 0;
        for (unsigned i = 0; i < n && i < 60u; i++) {
            std::snprintf(out3, sizeof(out3), "  %3u: +%6lu %s\r\n", i,
                          static_cast<unsigned long>(edges[i].t - prev),
                          edges[i].lvl ? "HIGH" : "LOW");
            puts5(out3);
            prev = edges[i].t;
        }
    } else if (std::strcmp(w0, "mick") == 0) {
        // The HM-207's serial decoder: the key bits, the state, the ISR
        // activity, and the recent edge widths (the pulse structure)
        char out2[96];
        const uint8_t *ks = micKeys_state();
        uint16_t w[48];
        bool lv[48];
        unsigned n = micKeys_capture(w, lv, 48);
        unsigned bits = (unsigned)ks[0] | ((unsigned)ks[1] << 8);
        unsigned isr = (unsigned)ks[3] | ((unsigned)ks[4] << 8);
        unsigned poll = (unsigned)ks[7] | ((unsigned)ks[8] << 8);
        unsigned long fa = (unsigned long)ks[9] | ((unsigned long)ks[10] << 8)
                         | ((unsigned long)ks[11] << 16)
                         | ((unsigned long)ks[12] << 24);
        std::snprintf(out2, sizeof(out2),
                      "mick bits=%03X st=%02X isr=%u last=%u/%u poll=%u "
                      "fat=%lu now=%lld frame=%02X%02X\r\n",
                      bits, ks[2], isr, ks[5], ks[6], poll, fa, getTick(),
                      ks[13], ks[14]);
        puts5(out2);
        for (unsigned i = 0; i < n; i++) {
            std::snprintf(out2, sizeof(out2), "  %2u: %5u %s\r\n", i, w[i],
                          lv[i] ? "HIGH" : "LOW");
            puts5(out2);
        }
    } else if (std::strcmp(w0, "bkeep") == 0 && w1)
        Radio::instance().setBandBKeptOn(std::strcmp(w1, "on") == 0);
    else if (std::strcmp(w0, "bootloader") == 0)
        enterBootloader();
    else if (std::strcmp(w0, "st") == 0)
        status();
    else if (std::strcmp(w0, "txd") == 0)
        txDiag();
    else if (std::strcmp(w0, "dtmf") == 0 && w1) {
        // Run the tone generator by hand: "dtmf R C" or "dtmf off"; then
        // the sampler's count, the D/A control and channel 1, port G
        if (std::strcmp(w1, "off") == 0)
            dtmf_stop();
        else if (w2)
            dtmf_start(num(w1), num(w2));
        char out[80];
        snprintf(out, sizeof(out),
                 "dtmf samples %lu DACR %02X DADR1 %04X PGDR %02X\r\n",
                 static_cast<unsigned long>(dtmf_samples()),
                 *reinterpret_cast<volatile uint8_t *>(0x880C4),
                 *reinterpret_cast<volatile uint16_t *>(0x880C2),
                 *reinterpret_cast<volatile uint8_t *>(0x8C030));
        puts5(out);
    } else if (std::strcmp(w0, "dtmflvl") == 0 && w1) {
        // The DTMF level, for the bench, until the next key-up sets the
        // calibration's (one tone's peak in D/A counts, about)
        dtmf_setLevel(static_cast<uint8_t>(std::strtoul(w1, nullptr, 0)));
        puts5("ok\r\n");
    } else if (std::strcmp(w0, "cal") == 0) {
        // The TX-relevant calibration bytes: the APC power bytes and the
        // FM deviation/balance tables the key-up writes feed the SC-1445
        const id5100::Calibration &c = id5100::Radio::instance().calibration();
        char out2[96];
        puts5(c.valid ? "cal valid\r\n" : "cal INVALID\r\n");
        for (unsigned b = 0; b < 2; b++) {
            std::snprintf(out2, sizeof(out2),
                          "b%u pwr %02X %02X fms %02X %02X %02X %02X %02X "
                          "%02X fmb %02X %02X %02X %02X %02X %02X\r\n",
                          b, c.raw[0x002 + b * 6], c.raw[0x003 + b * 6],
                          c.raw[0x040 + b * 6], c.raw[0x041 + b * 6],
                          c.raw[0x042 + b * 6], c.raw[0x043 + b * 6],
                          c.raw[0x044 + b * 6], c.raw[0x045 + b * 6],
                          c.raw[0x07C + b * 6], c.raw[0x07D + b * 6],
                          c.raw[0x07E + b * 6], c.raw[0x07F + b * 6],
                          c.raw[0x080 + b * 6], c.raw[0x081 + b * 6]);
            puts5(out2);
        }
    } else if (std::strcmp(w0, "alt") == 0 && w1) {
        // Tune the other tuner as the head would: the state, then the peer
        const uint32_t hz = std::strtoul(w1, nullptr, 0);
        pthread_mutex_lock(&state_mutex);
        state.alt.channel.rx_frequency = hz;
        state.alt.channel.tx_frequency = hz;
        pthread_mutex_unlock(&state_mutex);
        puts5("alt ok\r\n");
    } else if (std::strcmp(w0, "txpwr") == 0 && w1) {
        // The power the next CAT key-up uses, mW: High, Mid or Low from it
        Radio::instance().setTxPower(std::strtoul(w1, nullptr, 0));
        puts5("txpwr ok\r\n");
    } else if (std::strcmp(w0, "micforce") == 0 && w1) {
        // Drive the HM-207's decoded keys by hand (bit n = key n, in the
        // order of mic_keys.h); 0 releases the override. The bench's
        // labeled key pass and the QEMU harness's end-to-end mic-key check
        // both use it.
        micKeys_force(static_cast<uint32_t>(std::strtoul(w1, nullptr, 0)));
        puts5("micforce ok\r\n");
    } else if (std::strcmp(w0, "micmute") == 0 && w1) {
        // The MICMUTE polarity experiment, live: with the transmitter
        // keyed (TX1;), flip the SUB's MICMUTE bit and speak -- which
        // level lets the mic through is the question under test.
        int bit = std::atoi(w1);
        id5100::Radio::instance().micMuteBitPoke(bit ? 1 : 0);
        puts5(bit ? "micmute bit SET\r\n" : "micmute bit CLEAR\r\n");
    } else if (std::strcmp(w0, "dtcs") == 0 && w1) {
        // The CTCSS injection test: square-wave the DTCS net (P66), which
        // RC-filters into the SC-1445's OP2 summing node -- the modulator
        // path AFTER the mic chain. Key the transmitter first (TX1;):
        // a tone on the air means the modulator works and the fault is
        // upstream, in the mic's analog chain.
        long ms = std::strtol(w1, nullptr, 10);
        if (ms < 1 || ms > 30000)
            ms = 5000;
        PORT_DDR(6) |= 0x40; /* P66 as an output */
        for (long i = 0; i < ms * 2; i++) {
            PORT_DR(6) ^= 0x40;
            delayUs(500);              /* ~1 kHz */
        }
        PORT_DR(6) &= (uint8_t)~0x40u; /* idle low */
        puts5("dtcs done\r\n");
    } else if (std::strcmp(w0, "relay") == 0)
        headRelay_report(puts5);
    else
        ok = false;

    puts5(ok ? "ok\r\n" : "?\r\n");
}

} // namespace

/**
 * SCI5 receive hook: the stock updater sequences, from the interrupt. 34 84 00
 * hands this CPU to Icom's loader; 34 84 02 asks for the head's update to be
 * relayed (the main loop does it). While relaying, the bytes are the head's update
 * and are not matched.
 */
extern "C" void sci_rxHook(int ch, uint8_t c)
{
    if (ch == DSP_SCI) {
        // The DSP link's burst engine owns channel 3 (dsp_host.c)
        dspHost_rxIsr(c);
        return;
    }

    if ((ch != UPDATE_SCI) || relayAsked)
        return;

    window = ((window << 8) | c) & 0xFFFFFFu;
    if (window == 0x348402u) {
        sci_putc(UPDATE_SCI, 0xAA);
        relayAsked = true;
        return;
    }

    if (window == 0x348400u) {
        asm volatile("clrpsw i" ::: "memory");
        sci_putc(UPDATE_SCI, 0xAA);
        reinterpret_cast<void (*)()>(BOOT_LOADER_CORE)();
        for (;;)
            ;
    }
}

/**
 * Wait for the FSK engine to finish a stop a console byte asked for (the
 * unkey, or the rest of the stream), so a reply never lands inside it; a
 * calibration carrier keeps running.
 */
static void fskSettle()
{
    for (int i = 0; (i < 200) && fsk_busy() && !fsk_takesCommands(); i++)
        sleepFor(0, 5);
}

bool console_relayAsked()
{
    return relayAsked;
}

void console_init()
{
    sci_init(UPDATE_SCI, SCI_BRR_38400, SCI_SEMR_38400);
    puts5("\r\nID-5100 main: OpenRTX radio\r\n");
}

void console_poll()
{
    if (dumping) {
        dumpChunk();
        return;
    }

    int c;
    while (!dumping && (c = sci_getc(UPDATE_SCI)) >= 0) {
        // Any byte ends a playing FSK table or the discriminator stream;
        // it and the rest of its line are dropped, so nothing typed during
        // a run executes; the next command waits for the engine to let go
        const bool end = (c == ';') || (c == '\r') || (c == '\n');
        if (fsk_consoleByte(static_cast<uint8_t>(c))) {
            lineLen = 0;
            fskDropping = !end;
            continue;
        }
        if (fskDropping) {
            fskDropping = !end;
            continue;
        }
        if (end && (lineLen > 0))
            fskSettle();

        if (c == ';') {
            // CAT: two letters and parameters, answered on the same port
            line[lineLen] = '\0';
            if (lineLen > 0 && !catRun(line, lineLen))
                puts5("?;");
            lineLen = 0;
        } else if (c == '\r' || c == '\n') {
            line[lineLen] = '\0';
            if (lineLen > 0)
                run(line);
            lineLen = 0;
        } else if (c >= 0x20 && c < 0x7F && lineLen < sizeof(line) - 1) {
            line[lineLen++] = static_cast<char>(c);
        }
    }

    char end[64];
    if (fsk_takeEnd(end, sizeof(end)))
        puts5(end);
}

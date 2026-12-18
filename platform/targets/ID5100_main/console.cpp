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
 *     dsp m17 [on|off]     M17 on the id5100-dsp firmware: start or stop its
 *                           modem by hand, or show the frames received by
 *                           syncword, and the rtx's callsigns in M17 mode
 *     dsp m17 st           the id5100-dsp firmware's status counters
 *     dsp m17 pol [rx|tx 0|1]  its M17 polarity; rx: the selected tuner's band
 *     dsp m17 selftest [flags]  its M17 self-test on a recorded capture
 *                           (flags: 1 inverted, the default; 2 flat filter;
 *                           4 its demodulator instance in SARAM),
 *                           the report in hex for id5100-dsp's
 *                           tools/m17selftest.py
 *     dspfw check          what runs on the DSP, and whether it can be updated
 *     dspfw LLLLL CCCCCCCC a new DSP Image B through Icom's Image A: hex
 *                           lines like eerestore's, then END (dsp_update.md)
 *     mode fm|m17          the selected tuner's mode, as the head sets it
 *                           (m17 with -Did5100_m17=true only)
 *     tone <hz> [ms]        a tone through the DSP (default 300 ms)
 */
#include <cerrno>
#include <cmath>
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
#if defined(CONFIG_ID5100_VOICE) || defined(CONFIG_M17)
#include "core/audio_codec.h"
#endif
#ifdef CONFIG_M17
#include "m17_bits.h"
#endif
#ifdef CONFIG_ID5100_VOICE
#include <pthread.h>
#include "codec2.h"
#include "core/audio_path.h"
#include "core/threads.h"
#include "voice_main.h"
#endif
}
#include "Id5100Radio.hpp"
#include "Id5100Sub.hpp"
#include "radio_ID5100.h"
#include "audio_ID5100.h"
#include "util/util.h"
#include "Id5100Bus.hpp"
#include "interfaces/m17modem.h"
#include "rtx/rtx.h"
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
#include "dsp_proto.h"
#include "dsp_m17.h"
#include "dsp_update.h"
}
#include "interfaces/delays.h" /* getTick: the poll/expiry diagnostics */
#include "interfaces/arch_registers.h"
#include "store.h"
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
char line[400]; // "J" lines carry a 188-byte frame in hex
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

bool restoring; // eerestore: lines are W/END
uint32_t restoreWritten;
uint32_t restoreSkipped;

// dspfw: a DSP boot-flash update session (dsp_update.h, dsp_update.md).
// The long steps (Image A's erase, the fill, the new image's boot) run a
// slice per console_poll(), as eedump does, so the head link keeps going.
enum class DspFw : uint8_t {
    Idle,      // no session
    Entering,  // C1 sent, Image A erasing
    Writing,   // lines are W/END/ABORT
    Padding,   // the fill and the marker
    Booting,   // the DSP restarting on the new image
    Verifying, // asking it for its flash CRC
};
DspFw dspFw;
struct dspUpd dspFwUpd;
const struct dspUpdIo dspFwIo = { dspHost_updateCf, nullptr };
long long dspFwDeadline; // ms: the current step gives up
long long dspFwAskAt;    // ms: the next status request
uint16_t dspFwMark;      // bring-ups, or status replies, before the step
uint32_t dspFwWant;      // CRC-32 of flash 0x10000-0x3FFFB to expect
constexpr long long DSPFW_ENTER_MS = 15000; // stock waits 10000 ticks
constexpr long long DSPFW_LINE_MS = 60000;  // a quiet PC ends the session
constexpr long long DSPFW_BOOT_MS = 3000;
constexpr long long DSPFW_VERIFY_MS = 5000;
constexpr long long DSPFW_ASK_MS = 200;
constexpr unsigned DSPFW_PAD_FRAMES = 64; // per poll: 512 bytes, ~30 ms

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
    snprintf(out, sizeof(out), "tx reg6=%u reg7=%u%s\r\n", a.reg6, a.reg7,
             Radio::instance().transmittingDv() ? " dv" : "");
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

/**
 * Ask the housekeeping thread for a DSP bring-up and wait for it, and for
 * the hello's reply, which may come after the bring-up's own window (3 s
 * at most in all).
 */
void dspBringUp()
{
    struct dspDiag d;
    dspHost_diag(&d);
    const uint16_t before = d.resets;
    dspHost_requestReset();
    for (int i = 0; i < 500; i++) {
        dspHost_diag(&d);
        if (d.resets != before)
            break;
        sleepFor(0, 5);
    }
    for (int i = 0; (i < 100) && !d.ready; i++) {
        sleepFor(0, 5);
        dspHost_diag(&d);
    }
}

const char *dspFwName(enum dspFirmware fw)
{
    switch (fw) {
        case DSP_FW_ORTX:
            return "ORTX";
        case DSP_FW_ORTX_OLD:
            return "ORTX-OLD";
        case DSP_FW_ICOM:
            return "ICOM";
        case DSP_FW_LOADER:
            return "LOADER";
        default:
            return "NONE";
    }
}

/**
 * End a session. Before the marker Image A keeps the DSP and a bring-up
 * finds it (LOADER); after it the DSP was restarted already.
 */
void dspFwEnd(bool restart)
{
    dspUpd_abort(&dspFwUpd);
    dspHost_setUpdating(false);
    if (restart)
        dspHost_requestReset();
    dspFw = DspFw::Idle;
}

/** dspfw check: what answers the DSP's hello, without writing anything. */
void dspFwCheck()
{
    struct dspDiag d;
    dspHost_diag(&d);
    if (!d.ready)
        dspBringUp();

    char ver[9];
    const enum dspFirmware fw = dspHost_firmware(ver, sizeof(ver));
    dspHost_diag(&d);
    char proto[8] = "-";
    if ((fw == DSP_FW_ORTX) || (fw == DSP_FW_ORTX_OLD))
        std::snprintf(proto, sizeof(proto), "%u.%u", d.ortxProto >> 8,
                      d.ortxProto & 0xFFu);
    char out[64];
    std::snprintf(out, sizeof(out), "DSPFW CHECK %s %s %s\r\n", dspFwName(fw),
                  ver, proto);
    puts5(out);
}

/**
 * dspfw LLLLL CCCCCCCC: open a session: restart the DSP to know what runs,
 * then the C1 that hands it to Image A, which erases 0x10000-0x3FFFF.
 */
void dspFwCmd(char *args)
{
    if (std::strcmp(args, "check") == 0) {
        dspFwCheck();
        return;
    }

    uint32_t len;
    uint32_t crc;
    if ((std::strlen(args) != 14) || (args[5] != ' ')
        || !hexValue(args, 5, &len) || !hexValue(&args[6], 8, &crc)) {
        puts5("?\r\n");
        return;
    }

    if (dspUpd_open(&dspFwUpd, len, crc) != 0) {
        puts5("DSPFW ERR LEN\r\n");
        return;
    }

    if (dspHost_setUpdating(true) != 0) {
        puts5("DSPFW ERR BUSY\r\n");
        return;
    }

    dspBringUp();
    const enum dspFirmware fw = dspHost_firmware(nullptr, 0);
    if ((fw == DSP_FW_NONE) || (fw == DSP_FW_ORTX_OLD)) {
        puts5(fw == DSP_FW_NONE ? "DSPFW ERR NODSP\r\n" :
                                  "DSPFW ERR NORETURN\r\n");
        dspFwEnd(false);
        return;
    }

    // Ours (0.4 on) and Icom's application jump to Image A on it; Image A
    // itself was synchronised by the bring-up's hello
    uint8_t c1[8];
    const size_t n = dspUpd_enterFrame(c1);
    if (dspHost_updateSend(c1, n) != 0) {
        puts5("DSPFW ERR ENTER\r\n");
        dspFwEnd(true);
        return;
    }

    dspFw = DspFw::Entering;
    dspFwDeadline = getTick() + DSPFW_ENTER_MS;
}

/** One session line: "W AAAAA <hex> CCCC", "END" or "ABORT". */
void dspFwLine(char *l)
{
    dspFwDeadline = getTick() + DSPFW_LINE_MS;

    if (std::strcmp(l, "ABORT") == 0) {
        puts5("DSPFW ABORTED\r\n");
        dspFwEnd(true);
        return;
    }

    if (std::strcmp(l, "END") == 0) {
        const int ret = dspUpd_finish(&dspFwUpd);
        if (ret != 0) {
            puts5(ret == -EMSGSIZE ? "DSPFW ERR SIZE\r\n" :
                                     "DSPFW ERR CRC\r\n");
            dspFwEnd(true);
            return;
        }
        dspFwWant = dspUpd_areaCrc(dspFwUpd.len, dspFwUpd.crcWant);
        dspFw = DspFw::Padding;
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

    // Out of order, or outside the image: the session ends without the
    // marker, Image A keeps the DSP
    const int ret = dspUpd_write(&dspFwUpd, addr, data, n, &dspFwIo);
    if (ret != 0) {
        putsf(ret == -EINVAL ? "ERR %05lX ADDR\r\n" : "ERR %05lX DSP\r\n",
              addr);
        dspFwEnd(true);
        return;
    }

    putsf("OK %05lX\r\n", addr);
}

/** The new image's verdict on its flash: the CRC it reports. */
void dspFwVerdict(const struct dspStatus *st)
{
    char ver[9];
    char out[64];
    dspHost_firmware(ver, sizeof(ver));
    if ((st != nullptr) && st->flash && (st->flags & STF_FLASH_CRC)
        && (st->flashCrc == dspFwWant)) {
        std::snprintf(out, sizeof(out), "DSPFW DONE %s %08lX\r\n", ver,
                      static_cast<unsigned long>(dspFwWant));
    } else if ((st != nullptr) && st->flash && (st->flags & STF_FLASH_CRC)) {
        std::snprintf(out, sizeof(out), "DSPFW ERR VERIFY %08lX %08lX\r\n",
                      static_cast<unsigned long>(st->flashCrc),
                      static_cast<unsigned long>(dspFwWant));
    } else {
        std::snprintf(out, sizeof(out), "DSPFW ERR VERIFY -------- %08lX\r\n",
                      static_cast<unsigned long>(dspFwWant));
    }
    puts5(out);
    dspFwEnd(false);
}

/** A slice of the session's long steps, from console_poll(). */
void dspFwStep()
{
    const long long now = getTick();
    struct dspDiag d;

    switch (dspFw) {
        case DspFw::Entering:
            if (dspHost_updateAcked(DSPUPD_ACK_ENTER)) {
                dspUpd_entered(&dspFwUpd);
                putsf("DSPFW READY %05lX\r\n", DSPUPD_BASE);
                dspFw = DspFw::Writing;
                dspFwDeadline = now + DSPFW_LINE_MS;
            } else if (now > dspFwDeadline) {
                puts5("DSPFW ERR ENTER\r\n");
                dspFwEnd(true);
            }
            return;

        case DspFw::Writing:
            if (now > dspFwDeadline) {
                puts5("DSPFW ERR TIMEOUT\r\n");
                dspFwEnd(true);
            }
            return;

        case DspFw::Padding: {
            const int ret = dspUpd_pad(&dspFwUpd, &dspFwIo, DSPFW_PAD_FRAMES);
            if (ret < 0) {
                puts5("DSPFW ERR DSP\r\n");
                dspFwEnd(true);
            } else if (ret == 0) {
                // The marker is in: a cold start boots the new image
                dspHost_diag(&d);
                dspFwMark = d.resets;
                dspHost_requestReset();
                dspFw = DspFw::Booting;
                dspFwDeadline = now + DSPFW_BOOT_MS;
            }
            return;
        }

        case DspFw::Booting: {
            dspHost_diag(&d);
            const enum dspFirmware fw = dspHost_firmware(nullptr, 0);
            const bool restarted = (d.resets != dspFwMark);
            if (restarted && (fw == DSP_FW_ORTX)) {
                struct dspStatus st;
                dspHost_ortxStatus(&st, &dspFwMark);
                dspFw = DspFw::Verifying;
                dspFwAskAt = now;
                dspFwDeadline = now + DSPFW_VERIFY_MS;
            } else if (restarted
                       && ((fw == DSP_FW_ICOM) || (fw == DSP_FW_ORTX_OLD))) {
                // It runs, but reports no flash CRC
                char ver[9];
                char out[48];
                dspHost_firmware(ver, sizeof(ver));
                std::snprintf(out, sizeof(out), "DSPFW DONE %s UNCHECKED\r\n",
                              ver);
                puts5(out);
                dspFwEnd(false);
            } else if (now > dspFwDeadline) {
                // Nothing, or Image A still waiting: the image did not boot
                puts5("DSPFW ERR BOOT\r\n");
                dspFwEnd(false);
            }
            return;
        }

        case DspFw::Verifying: {
            struct dspStatus st;
            uint16_t count;
            const int ret = dspHost_ortxStatus(&st, &count);
            if ((ret == 0) && (count != dspFwMark)
                && (st.flags & (STF_FLASH_CRC | STF_FLASH_ERR))) {
                dspFwVerdict((st.flags & STF_FLASH_CRC) ? &st : nullptr);
                return;
            }
            if (now > dspFwDeadline) {
                dspFwVerdict(ret == 0 ? &st : nullptr);
                return;
            }
            if (now >= dspFwAskAt) {
                dspHost_requestStatus();
                dspFwAskAt = now + DSPFW_ASK_MS;
            }
            return;
        }

        default:
            return;
    }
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

/**
 * The rtx's M17 fields, while it runs M17: whether the LSF decoded, and the
 * callsigns in it.
 */
static void m17RtxLine()
{
    const rtxStatus_t *rtx = rtx_getStatus();
    if (rtx->opMode != OPMODE_M17)
        return;

    char out[96];
    std::snprintf(out, sizeof(out), "m17 rtx lsf=%u src=%.9s dst=%.9s\r\n",
                  rtx->lsfOk, rtx->lsfOk ? rtx->M17_src : "",
                  rtx->lsfOk ? rtx->M17_dst : "");
    puts5(out);
    // What gates the voice: the CAN check, and the call to us or a group
    std::snprintf(out, sizeof(out), "m17 rtx can=%u canrx=%u me=%.9s\r\n",
                  rtx->m17_can, rtx->canRxEn, rtx->source_address);
    puts5(out);
    // This call, kept after it ends until the next lock: frames decoded,
    // valid LSFs, stream frames, their LICH decoded, their payload accepted,
    // the last accepted frame number, Codec 2 frames to the decoder, and the
    // voice path (0 none yet, 1 CAN or call gated, 2 no speaker, 3 no
    // decoder, 4 decoding); the rtx state, and its reconfigurations
    char call[128];
    std::snprintf(call, sizeof(call),
                  "m17 rtx call frames=%u lsfs=%u streams=%u lich=%u ok=%u "
                  "fn=%u voice=%u audio=%u op=%u cfg=%u\r\n",
                  rtx->M17_rx.frames, rtx->M17_rx.lsfs, rtx->M17_rx.streams,
                  rtx->M17_rx.lichOk, rtx->M17_rx.streamsOk, rtx->M17_rx.fn,
                  rtx->M17_rx.voice, rtx->M17_rx.audio, rtx->opStatus,
                  peerMain_configures());
    puts5(call);
}

/**
 * dsp m17 st: ask the id5100-dsp firmware for its status and show it.
 */
static void dspM17Status()
{
    struct dspStatus st;
    uint16_t before, count;
    char out[112];

    dspHost_ortxStatus(&st, &before);
    int ret = dspHost_requestStatus();
    for (int i = 0; (ret == 0) && (i < 20); i++) {
        sleepFor(0, 5);
        dspHost_ortxStatus(&st, &count);
        if (count != before)
            break;
    }

    if ((ret != 0) || (dspHost_ortxStatus(&st, &count) != 0)
        || (count == before)) {
        std::snprintf(out, sizeof(out), "dsp st none %d\r\n", ret);
        puts5(out);
        return;
    }

    std::snprintf(out, sizeof(out),
                  "dsp st proto %u.%u mode %u flags %02X i2s2 %u Hz "
                  "linkerr %u ovr %u udr %u\r\n",
                  st.major, st.minor, st.mode, st.flags, st.i2s2Hz,
                  st.linkErrors, st.overruns, st.underruns);
    puts5(out);
    if (!st.extended)
        return;

    std::snprintf(out, sizeof(out),
                  "dsp st ringdrops %u rxsdrops %u txsgaps %u pol %u\r\n",
                  st.linkDrops, st.rxsDrops, st.txsGaps, st.pol);
    puts5(out);
    // The codecs' frame counts since the DSP booted: PCM3008 (the
    // discriminators, what the M17 demodulators read) and SC-1445
    std::snprintf(out, sizeof(out),
                  "dsp st codecs pcm3008 %lu sc1445 %lu capdrops %u\r\n",
                  static_cast<unsigned long>(st.mcbspFrames),
                  static_cast<unsigned long>(st.i2s2Frames), st.capDrops);
    puts5(out);
    for (size_t b = 0; b < 2; b++) {
        std::snprintf(out, sizeof(out),
                      "dsp st %c locks %u verified %u held-dropped %u\r\n",
                      'A' + static_cast<char>(b), st.locks[b], st.verified[b],
                      st.held[b]);
        puts5(out);
    }
    if (!st.flash)
        return;

    // Protocol 0.4: the DSP's own read of its Image B area (dspfw's check)
    if (st.flags & STF_FLASH_CRC)
        std::snprintf(out, sizeof(out), "dsp st flash crc %08lX\r\n",
                      static_cast<unsigned long>(st.flashCrc));
    else
        std::snprintf(out, sizeof(out), "dsp st flash %s\r\n",
                      (st.flags & STF_FLASH_ERR) ? "unreadable" : "pending");
    puts5(out);
    if (!st.pcm)
        return;

    // Protocol 0.6: the speaker's PCM player and the mic
    std::snprintf(out, sizeof(out),
                  "dsp st pcm state %02X fill %u frames %lu drops %u udr %u "
                  "gaps %u\r\n",
                  st.pcmState, st.pcmFill,
                  static_cast<unsigned long>(st.pcmFrames), st.pcmDrops,
                  st.pcmUnderruns, st.pcmGaps);
    puts5(out);
    std::snprintf(out, sizeof(out), "dsp st mic frames %lu drops %u\r\n",
                  static_cast<unsigned long>(st.micFrames), st.micDrops);
    puts5(out);
}

/**
 * dsp m17 pol [rx|tx 0|1 | <bits>]: show or set the DSP's M17 polarity;
 * rx is the band of the selected tuner.
 */
static void dspM17Pol(const char *args)
{
    struct dspDiag d;
    dspHost_diag(&d);
    uint8_t pol = d.m17Pol;
    int ret = 0;

    const bool rx = std::strncmp(args, "rx ", 3) == 0;
    const bool tx = std::strncmp(args, "tx ", 3) == 0;
    if (rx || tx) {
        const uint8_t bit = tx ? POL_TX : (d.m17WantBand ? POL_RX_B : POL_RX_A);
        pol = (args[3] == '1') ? (pol | bit) : (pol & ~bit);
        ret = dspHost_setM17Polarity(pol);
    } else if (args[0] != '\0') {
        pol = static_cast<uint8_t>(std::strtoul(args, nullptr, 0));
        ret = dspHost_setM17Polarity(pol);
    }

    dspHost_diag(&d);
    char out[80];
    std::snprintf(out, sizeof(out), "m17 pol=%u (rxA %u rxB %u tx %u) %d\r\n",
                  d.m17Pol, (d.m17Pol & POL_RX_A) != 0,
                  (d.m17Pol & POL_RX_B) != 0, (d.m17Pol & POL_TX) != 0, ret);
    puts5(out);
}

/**
 * dsp m17 level [n]: show or set the M17 TX DAC level of a +3 symbol (Q15,
 * the firmware's default 8192): with the SC-1445's DV deviation from the
 * calibration it sets the deviation, which the bench measures.
 */
static void dspM17Level(const char *args)
{
    int ret = 0;
    if (args[0] != '\0')
        ret = dspHost_setM17Level(
            static_cast<uint16_t>(std::strtoul(args, nullptr, 0)));

    struct dspDiag d;
    dspHost_diag(&d);
    char out[96];
    std::snprintf(out, sizeof(out), "m17 level=%u %d\r\n", d.m17Level, ret);
    puts5(out);
    const uint32_t hz = rtx_getStatus()->txFrequency;
    std::snprintf(out, sizeof(out),
                  "m17 level %s, at %lu Hz a key-up wants %u\r\n",
                  d.m17LevelSet ? "set by hand (0: back to the key-ups)" :
                                  "from the key-ups",
                  static_cast<unsigned long>(hz), radioId5100_m17Level(hz));
    puts5(out);
}

/**
 * dsp m17 devcal <hz>: the outer deviation measured on the last DV key-up
 * (dsp m17 txtest, m17_tx_check.py): stored for its band in the EEPROM,
 * scaled to level 16384 and reg 6 = 255, for the key-ups' levels
 * (radioId5100_m17Level()).
 */
static void dspM17DevCal(const char *args)
{
    const unsigned long measured = std::strtoul(args, nullptr, 0);
    struct dspDiag d;
    dspHost_diag(&d);
    char out[96];
    if ((measured == 0) || (measured > 10000)) {
        puts5("?\r\n");
        return;
    }

    uint16_t stored = 0;
    const int ret = radioId5100_m17DevCal(static_cast<uint16_t>(measured),
                                          d.m17Level, &stored);
    const uint32_t hz = Radio::instance().lastTx().hz;
    std::snprintf(
        out, sizeof(out),
        "m17 devcal %s %lu Hz at level %u reg6 %u: %u Hz at 16384/255, "
        "now level %u %d\r\n",
        (hz >= 300000000) ? "uhf" : "vhf", measured, d.m17Level,
        Radio::instance().lastTx().reg6, stored, radioId5100_m17Level(hz), ret);
    puts5(out);
}

/**
 * dsp m17 dev [q8]: show or set the DV deviation scale (Q8, 256 = stock's
 * DV deviation, 0 = the M17 default) and the SC-1445 reg 6 / 7 a DV key-up
 * writes at the tuner's TX frequency with it. Until the next restart.
 */
static void dspM17Dev(const char *args)
{
    id5100::Radio &radio = id5100::Radio::instance();
    if (args[0] != '\0')
        radio.setDvScale(static_cast<uint16_t>(std::strtoul(args, nullptr, 0)));

    const uint32_t hz = rtx_getStatus()->txFrequency;
    uint8_t r6, r7;
    radio.dvRegs(hz, r6, r7);
    char out[80];
    std::snprintf(out, sizeof(out),
                  "m17 dev scale=%u/256 at %lu Hz reg6=%u reg7=%u%s\r\n",
                  radio.dvScale(), static_cast<unsigned long>(hz), r6, r7,
                  (r6 == 255) ? " (clamped)" : "");
    puts5(out);
}

#ifdef CONFIG_ID5100_M17_TX
/**
 * dsp m17 txtest [ms]: key the DV path on the tuner's TX frequency (the
 * amateur bands only, Low power) and send M17 preamble, +3 -3 +3 -3...: a
 * 2.4 kHz tone at the outer deviation, for the bench's first deviation and
 * spectrum check. At most 3 s: the console holds the main thread.
 */
static void dspM17TxTest(const char *args)
{
    unsigned long ms = std::strtoul(args, nullptr, 0);
    if ((ms == 0) || (ms > 3000))
        ms = 1000;

    char out[112];
    const uint32_t hz = rtx_getStatus()->txFrequency;
    if (!id5100::txAllowed(hz)) {
        std::snprintf(out, sizeof(out), "m17 txtest refused: %lu Hz\r\n",
                      static_cast<unsigned long>(hz));
        puts5(out);
        return;
    }

    const bool wasOn = (rtx_getStatus()->opMode == OPMODE_M17);
    int err = m17modem_start();
    if (err == 0)
        dspHost_keyM17Level(radioId5100_m17Level(hz));
    id5100::Radio &radio = id5100::Radio::instance();
    if ((err == 0) && !radio.transmit(hz, true))
        err = -EIO;

    struct dspDiag d;
    dspHost_diag(&d);
    const uint16_t naks = d.m17TxNaks;
    unsigned frames = 0;
    if (err == 0) {
        uint8_t pre[48];
        std::memset(pre, 0x77, sizeof(pre)); // RemoteModulator's preamble
        const long long end = getTick() + static_cast<long long>(ms);
        while (getTick() < end) {
            const int r = m17modem_send(pre, 192);
            if (r == 0)
                frames++;
            else if (r == -EAGAIN)
                sleepFor(0, 5);
            else {
                err = r;
                break;
            }
        }
        m17modem_drain();
        radio.transmit(0);
    }
    if (!wasOn)
        m17modem_stop();

    dspHost_diag(&d);
    std::snprintf(out, sizeof(out),
                  "m17 txtest %lu Hz %lu ms frames %u naks %u level %u %d\r\n",
                  static_cast<unsigned long>(hz), ms, frames,
                  static_cast<unsigned>(d.m17TxNaks - naks), d.m17Level, err);
    puts5(out);
}
#endif

/**
 * dsp m17 selftest [flags]: run the id5100-dsp firmware's M17 self-test and
 * print its report in hex, 32 bytes a line with the offset, then a summary.
 * id5100-dsp's tools/m17selftest.py compares the lines with the host's.
 */
static void dspM17Selftest(const char *args)
{
    static uint8_t rep[SLT_LEN];
    uint8_t flags = 1;
    char out[128];

    if (args[0] != '\0')
        flags = static_cast<uint8_t>(std::strtoul(args, nullptr, 0));

    const int got = dspHost_selftest(flags, rep, sizeof(rep));
    std::snprintf(out, sizeof(out), "dsp selftest %d flags %u\r\n", got, flags);
    puts5(out);
    if (got <= 0)
        return;

    for (int i = 0; i < got; i += 32) {
        int k = std::snprintf(out, sizeof(out), "dsp selftest +%03d ", i);
        for (int j = i; (j < got) && (j < i + 32); j++)
            k += std::snprintf(out + k, sizeof(out) - k, "%02X", rep[j]);
        std::snprintf(out + k, sizeof(out) - k, "\r\n");
        puts5(out);
    }
    if (got < SLT_CORE_LEN)
        return;

    auto le16 = [](const uint8_t *p) {
        return static_cast<unsigned>(p[0] | (p[1] << 8));
    };
    std::snprintf(out, sizeof(out),
                  "dsp selftest frames lsf %u stream %u none %u lost %u "
                  "acquired %u verified %u\r\n",
                  le16(&rep[SLT_FRAMES + 2 * RXK_LSF]),
                  le16(&rep[SLT_FRAMES + 2 * RXK_STREAM]),
                  le16(&rep[SLT_FRAMES + 2 * RXK_NONE]),
                  le16(&rep[SLT_FRAMES + 2 * RXK_LOST]),
                  le16(&rep[SLT_ACQUIRED]), le16(&rep[SLT_VERIFIED]));
    puts5(out);
    std::snprintf(out, sizeof(out),
                  "dsp selftest peaks %u scored %u locked %u (host flags 1: "
                  "stream 3 verified 1 peaks 187)\r\n",
                  le16(&rep[SLT_PEAKS]), le16(&rep[SLT_SCORED]),
                  le16(&rep[SLT_LOCKED]));
    puts5(out);
}

/**
 * dsp m17 [on|off|st|pol ...]: start or stop the M17 modem by hand, or show
 * what it received, counted as the frames arrive by syncword, for the
 * bench. With the rtx in M17 mode the frames are its; otherwise nothing
 * else takes them, so this drops those waiting.
 */
static void dspM17Cmd(const char *args)
{
    if ((std::strcmp(args, "on") == 0) || (std::strcmp(args, "off") == 0)) {
        int ret = 0;
        if (args[1] == 'n')
            ret = m17modem_start();
        else
            m17modem_stop();

        char out[32];
        std::snprintf(out, sizeof(out), "dsp m17 %s %d\r\n", args, ret);
        puts5(out);
        return;
    }

    if (std::strcmp(args, "st") == 0) {
        dspM17Status();
        return;
    }

    if (std::strncmp(args, "pol", 3) == 0) {
        dspM17Pol(args[3] == ' ' ? args + 4 : args + 3);
        return;
    }

    if (std::strncmp(args, "selftest", 8) == 0) {
        dspM17Selftest(args[8] == ' ' ? args + 9 : args + 8);
        return;
    }

    if (std::strncmp(args, "level", 5) == 0) {
        dspM17Level(args[5] == ' ' ? args + 6 : args + 5);
        return;
    }

    if (std::strncmp(args, "fake", 4) == 0) {
        // Tests: the M17 mode on a link with no DSP behind it, for "J";
        // "fake off" ends it
        // "fake old": protocol 0.5, a DSP without the PCM player
        const bool on = std::strcmp(args + 4, " off") != 0;
        const bool old = std::strcmp(args + 4, " old") == 0;
        dspHost_fakeOrtx(on, old ? 5 : 6);
        puts5(on ? "dsp m17 fake on\r\n" : "dsp m17 fake off\r\n");
        return;
    }

    if (std::strcmp(args, "hello") == 0) {
        // Tests: the DSP restarted on its own, mid-session
        dspHost_injectHello();
        puts5("dsp m17 hello\r\n");
        return;
    }

    if (std::strncmp(args, "devcal", 6) == 0) {
        dspM17DevCal(args[6] == ' ' ? args + 7 : args + 6);
        return;
    }

    if (std::strncmp(args, "dev", 3) == 0) {
        dspM17Dev(args[3] == ' ' ? args + 4 : args + 3);
        return;
    }

#ifdef CONFIG_ID5100_M17_TX
    if (std::strncmp(args, "txtest", 6) == 0) {
        dspM17TxTest(args[6] == ' ' ? args + 7 : args + 6);
        return;
    }
#endif

    if (args[0] != '\0') {
        puts5("?\r\n");
        return;
    }

    if (rtx_getStatus()->opMode != OPMODE_M17) {
        struct m17ModemFrame f;
        while (m17modem_receive(&f) == 0)
            ;
    }

    // Missed, LSF, stream, packet, BERT, EOT and lost syncwords
    static const char names[] = "-LSPBEX";
    struct dspDiag d;
    dspHost_diag(&d);
    char out[128];
    int k = std::snprintf(out, sizeof(out),
                          "m17 avail=%u on=%u band=%c want=%c pol=%u locks=%u",
                          m17modem_available(), d.m17On, d.m17Band ? 'B' : 'A',
                          d.m17WantBand ? 'B' : 'A', d.m17Pol, d.m17Locks);
    for (size_t i = 0; i < (sizeof(names) - 1); i++)
        k += std::snprintf(out + k, sizeof(out) - k, " %c=%u", names[i],
                           d.m17Kinds[i]);
    std::snprintf(out + k, sizeof(out) - k, " q=%u\r\n", d.m17Quality);
    puts5(out);
    std::snprintf(out, sizeof(out),
                  "m17 rx=%u gaps=%u drops=%u tx=%u naks=%u last nak=%02X/%u"
                  "\r\n",
                  d.m17RxFrames, d.m17RxGaps, d.m17RxDrops, d.m17TxFrames,
                  d.naks, d.nakOp, d.nakReason);
    puts5(out);
    m17RtxLine();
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

    if (std::strncmp(args, "m17", 3) == 0) {
        dspM17Cmd(args[3] == ' ' ? args + 4 : args + 3);
        return;
    }

    if ((std::strncmp(args, "cap ", 4) == 0)
        && ((args[4] == 'a') || (args[4] == 'b'))) {
        /* dsp cap a|b [n]: n raw discriminator samples at 24 kHz (default
         * 1200, at most 4096) from the id5100-dsp firmware, in hex, 16 per
         * line; the DSP goes back to the mode it ran */
        static int16_t buf[4096];
        unsigned long n = 1200;
        if (args[5] == ' ')
            n = std::strtoul(args + 6, nullptr, 10);
        if ((n == 0) || (n > 4096))
            n = 1200;
        const uint8_t src = (args[4] == 'a') ? CAP_SRC_DISC_A : CAP_SRC_DISC_B;
        const int got = dspHost_capture(src, buf, static_cast<uint16_t>(n));
        char out[96];
        std::snprintf(out, sizeof(out), "dsp cap %c %d\r\n", args[4], got);
        puts5(out);
        for (int i = 0; i < got; i += 16) {
            int k = 0;
            for (int j = i; (j < got) && (j < i + 16); j++)
                k += std::snprintf(out + k, sizeof(out) - k, "%04X ",
                                   static_cast<uint16_t>(buf[j]));
            std::snprintf(out + k, sizeof(out) - k, "\r\n");
            puts5(out);
        }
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

    char out[128];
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
    std::snprintf(out, sizeof(out),
                  "pcm state=%u band=%c frames=%u lost=%u voice=%u gaps=%u "
                  "P46=%u\r\n",
                  d.pcmState, d.pcmBand ? 'B' : 'A', d.pcmFrames,
                  d.pcmUnderruns, d.voiceOn, d.voiceGaps,
                  (PORT_PORT(4) >> 6) & 1);
    puts5(out);
    std::snprintf(out, sizeof(out), "mic on=%u frames=%u drops=%u gaps=%u\r\n",
                  d.micOn, d.micFrames, d.micDrops, d.micGaps);
    puts5(out);
    // While a stream plays: the polls with a frame due and the flow line
    // (P46 on our DSP, P47 on Icom's) high or low, the polls voice waited
    std::snprintf(out, sizeof(out),
                  "flow hi=%u lo=%u voice fill=%u waits=%u peak=%u P47=%u\r\n",
                  d.flowHigh, d.flowLow, d.voiceFill, d.voiceWaits, d.voicePeak,
                  (PORT_PORT(4) >> 7) & 1);
    puts5(out);
    struct audioId5100Diag a;
    audioId5100_diag(&a);
    int codec = -1;
#if defined(CONFIG_ID5100_VOICE) || defined(CONFIG_M17)
    codec = codec_running() ? 1 : 0;
#endif
    std::snprintf(out, sizeof(out),
                  "audio spk starts=%u rejects=%u syncs=%u mic starts=%u "
                  "fails=%u codec=%d heap=%u\r\n",
                  a.spkStarts, a.spkRejects, a.spkSyncs, a.micStarts,
                  a.micFails, codec,
                  miosix::MemoryProfiling::getCurrentFreeHeap());
    puts5(out);
#if defined(CONFIG_ID5100_VOICE) || defined(CONFIG_M17)
    // The codec thread: started, not created, refused for a higher
    // priority, ended for its stream (and that error) or for memory, ended
    // on its own, stopped
    struct codecDiag cd;
    codec_getDiag(&cd);
    std::snprintf(out, sizeof(out),
                  "codec starts=%u nothread=%u refused=%u nostream=%u err=%d "
                  "nomem=%u exits=%u stops=%u\r\n",
                  cd.starts, cd.threadFails, cd.refused, cd.streamFails,
                  cd.streamErr, cd.memFails, cd.exits, cd.stops);
    puts5(out);
#endif
    std::snprintf(out, sizeof(out), "reqEdges=%u rxBytes=%u bootMs=%u\r\n",
                  d.reqEdges, d.rxBytes, d.bootMs);
    puts5(out);
    // The speaker's sources as sent: per band the DSP's DAC (DASEL), the
    // analog AF (RMUTE, 1 passes), the AF mute and the volume (127 mutes)
    {
        uint8_t r[3], v[2];
        Radio::instance().afState(r, v);
        std::snprintf(out, sizeof(out),
                      "af A dasel=%u rmute=%u afmute=%u vol=%u  B dasel=%u "
                      "rmute=%u afmute=%u vol=%u\r\n",
                      (r[1] >> 2) & 1, (r[1] >> 3) & 1, (r[2] >> 3) & 1, v[0],
                      (r[0] >> 4) & 1, (r[1] >> 4) & 1, (r[2] >> 4) & 1, v[1]);
        puts5(out);
    }
    // The DSP's resets as hellos, and the setup sent again after each
    std::snprintf(out, sizeof(out),
                  "setup hellos=%u reapplied=%u flags=%u m17 enters=%u\r\n",
                  d.hellos, d.reapplies, d.flagFrames, d.m17Enters);
    puts5(out);
    std::snprintf(out, sizeof(out), "firmware %s proto %u.%u m17=%u\r\n",
                  d.ortx ? "ORTX-DSP" : "stock", d.ortxProto >> 8,
                  d.ortxProto & 0xFF, d.m17On);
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

/**
 * voice <hz> [ms]: up to 3 s of a sine through the voice path (the FIFO the codec's
 * samples take), not the tone generator: the bench's check of voice output
 * without Codec 2.
 */
void voiceCmd(char *args)
{
    char *end = nullptr;
    const unsigned long hz = std::strtoul(args, &end, 0);
    const unsigned long ms = (end && *end) ? std::strtoul(end, nullptr, 0) :
                                             1000;

    if ((hz == 0) || (hz > 3500) || (ms > 3000)) {
        puts5("?\r\n");
        return;
    }

    static int16_t buf[160];
    float ph = 0.0f;
    const float step = 6.2831853f * static_cast<float>(hz) / 8000.0f;
    dspHost_voiceOpen();
    for (unsigned long t = 0; t < ms; t += 20) {
        for (int16_t &v : buf) {
            v = static_cast<int16_t>(8000.0f * sinf(ph));
            ph += step;
            if (ph > 6.2831853f)
                ph -= 6.2831853f;
        }
        if (dspHost_voiceWrite(buf, 160) < 0)
            break;
    }
    dspHost_voiceClose();
    puts5("voice ok\r\n");
}

#ifdef CONFIG_M17
/*
 * Tests: "J <hex>" queues an OP_RX_SYMBOLS payload as the DSP sends it (the
 * id5100-dsp "make m17-voice-loop" writes a call's), "J go" hands the queue
 * to the M17 receiver a frame every 40 ms, as the DSP does, then empties it.
 * Queued first: the console's serial line is slower than the frames.
 */
/** The call's speaker in the middle of "J go": what the head cannot ask
 *  then, the console being busy with the frames. */
static void injectSnapshot(const char *tag)
{
    uint8_t r[3], v[2];
    Radio::instance().afState(r, v);
    struct dspDiag d;
    dspHost_diag(&d);
    struct audioId5100Diag a;
    audioId5100_diag(&a);
    char out[160];
    std::snprintf(out, sizeof(out),
                  "J %s A dasel=%u rmute=%u afmute=%u vol=%u B rmute=%u "
                  "afmute=%u vol=%u codec=%u spk=%u flags=%u reapplied=%u\r\n",
                  tag, (r[1] >> 2) & 1, (r[1] >> 3) & 1, (r[2] >> 3) & 1, v[0],
                  (r[1] >> 4) & 1, (r[2] >> 4) & 1, v[1],
                  codec_running() ? 1 : 0, a.spkStarts, d.flagFrames,
                  d.reapplies);
    puts5(out);
}

static void injectCmd(const char *arg)
{
    static constexpr size_t MSG_LEN = 188;
    static constexpr size_t MAX_MSGS = 80;
    static uint8_t *queue;
    static uint8_t lens[MAX_MSGS];
    static size_t queued;
    char out[48];

    // "J go": the frames, and the speaker halfway through; "J go hello"
    // also a hello reply there, as a DSP restarting mid-call sends it
    if (std::strncmp(arg, "go", 2) == 0) {
        const bool hello = std::strcmp(arg + 2, " hello") == 0;
        const size_t mid = queued / 2;
        size_t errors = 0;
        long long due = getTick();
        for (size_t i = 0; i < queued; i++) {
            while (getTick() < due)
                sleepFor(0, 1);
            due += 40;
            if (dspHost_injectRx(&queue[i * MSG_LEN], lens[i]) != 0)
                errors++;
            if (i == mid) {
                injectSnapshot("mid");
                if (hello)
                    dspHost_injectHello();
            }
            if (hello && (i == mid + 8))
                injectSnapshot("hello");
        }
        std::snprintf(out, sizeof(out), "J played %u errors %u\r\n",
                      static_cast<unsigned>(queued),
                      static_cast<unsigned>(errors));
        puts5(out);
        std::free(queue);
        queue = nullptr;
        queued = 0;
        return;
    }

    if (queue == nullptr)
        queue = static_cast<uint8_t *>(std::malloc(MSG_LEN * MAX_MSGS));
    if ((queue == nullptr) || (queued >= MAX_MSGS)) {
        puts5("J full\r\n");
        return;
    }

    uint8_t *msg = &queue[queued * MSG_LEN];
    size_t n = 0;
    for (const char *p = arg; p[0] && p[1] && (n < MSG_LEN); p += 2) {
        const char hx[3] = { p[0], p[1], 0 };
        msg[n++] = static_cast<uint8_t>(std::strtoul(hx, nullptr, 16));
    }
    lens[queued++] = static_cast<uint8_t>(n);
    std::snprintf(out, sizeof(out), "J %u\r\n", static_cast<unsigned>(queued));
    puts5(out);
}

/**
 * m17bits: encode a fixed M17 transmission and decode it back on this
 * big-endian CPU; the CRC must equal a little-endian host's (m17_bits.h).
 */
void m17bitsCmd()
{
    struct m17BitsResult r;
    m17Bits_run(&r);
    char out[112];
    std::snprintf(out, sizeof(out),
                  "m17bits crc %08lX type %04X lsf %u gnss %u streams %u/%u "
                  "eos %u lich %u\r\n",
                  static_cast<unsigned long>(r.crc), r.type, r.lsfOk, r.gnssOk,
                  r.streamsOk, M17_BITS_STREAMS, r.eosOk, r.lichOk);
    puts5(out);
    std::snprintf(out, sizeof(out), "m17bits soft lsf %u streams %u/%u\r\n",
                  r.softLsfOk, r.softStreamsOk, M17_BITS_STREAMS);
    puts5(out);
    int k = std::snprintf(out, sizeof(out), "m17bits lsf");
    for (uint8_t b : r.lsf)
        k += std::snprintf(out + k, sizeof(out) - k, " %02X", b);
    std::snprintf(out + k, sizeof(out) - k, "\r\n");
    puts5(out);
    k = std::snprintf(out, sizeof(out), "m17bits frames");
    for (uint32_t c : r.frameCrc)
        k += std::snprintf(out + k, sizeof(out) - k, " %08lX",
                           static_cast<unsigned long>(c));
    std::snprintf(out + k, sizeof(out) - k, "\r\n");
    puts5(out);
}
#endif

/** clock: the CPU's clocks, from SCKCR. */
void clockCmd()
{
    char out[64];
    std::snprintf(out, sizeof(out), "clock iclk %lu pclk %lu sckcr %08lX\r\n",
                  static_cast<unsigned long>(rx610_iclkHz()),
                  static_cast<unsigned long>(rx610_pclkHz()),
                  static_cast<unsigned long>(SYSTEM_SCKCR));
    puts5(out);
}

#ifdef CONFIG_ID5100_VOICE
/** The Codec 2 benchmark's job: its own thread, for Codec 2's 15 KB stack. */
struct C2Bench {
    unsigned n;
    long long encMs, decMs;
    unsigned worstEnc, worstDec; // ms of the slowest frame
    bool ok;
};

void *c2benchThread(void *arg)
{
    C2Bench *b = static_cast<C2Bench *>(arg);
    struct CODEC2 *c2 = codec2_create(CODEC2_MODE_3200);
    if (c2 == nullptr)
        return nullptr;

    // A voiced test signal: a 140 Hz pulse train's first harmonics, the
    // level swinging at 4 Hz; Codec 2's work hardly depends on the input
    static int16_t pcm[160];
    uint8_t bits[8];
    float t = 0.0f;
    for (unsigned i = 0; i < b->n; i++) {
        for (int16_t &v : pcm) {
            float s = 0.0f;
            for (int h = 1; h <= 12; h++)
                s += sinf(6.2831853f * 140.0f * h * t) / static_cast<float>(h);
            s *= 0.5f + 0.5f * sinf(6.2831853f * 4.0f * t);
            v = static_cast<int16_t>(6000.0f * s);
            t += 1.0f / 8000.0f;
        }
        const long long t0 = getTick();
        codec2_encode(c2, bits, pcm);
        const long long t1 = getTick();
        codec2_decode(c2, pcm, bits);
        const long long t2 = getTick();
        b->encMs += t1 - t0;
        b->decMs += t2 - t1;
        if (static_cast<unsigned>(t1 - t0) > b->worstEnc)
            b->worstEnc = static_cast<unsigned>(t1 - t0);
        if (static_cast<unsigned>(t2 - t1) > b->worstDec)
            b->worstDec = static_cast<unsigned>(t2 - t1);
    }
    codec2_destroy(c2);
    b->ok = true;
    return nullptr;
}

/**
 * c2bench [n]: encode and decode n Codec 2 3200 frames (default 50, at most 200) on
 * this CPU and report the wall time per 20 ms frame, the load M17 voice
 * puts on it. Wall time includes whatever else runs: bench it idle.
 */
void c2benchCmd(char *args)
{
    unsigned long n = std::strtoul(args, nullptr, 0);
    // The console holds the main thread, and with it the head's link:
    // keep it to a few seconds
    if ((n == 0) || (n > 200))
        n = 50;

    C2Bench b = {};
    b.n = static_cast<unsigned>(n);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, CODEC2_THREAD_STKSIZE);
    pthread_t th;
    if (pthread_create(&th, &attr, c2benchThread, &b) != 0) {
        puts5("c2bench no thread\r\n");
        return;
    }
    pthread_join(th, nullptr);
    if (!b.ok) {
        puts5("c2bench no memory\r\n");
        return;
    }

    // us per frame, and the load: per cent of the frame's 20 ms
    const unsigned long encUs = static_cast<unsigned long>(b.encMs * 1000 / n);
    const unsigned long decUs = static_cast<unsigned long>(b.decMs * 1000 / n);
    char out[128];
    std::snprintf(out, sizeof(out),
                  "c2bench n %lu iclk %lu enc %lu us (%lu%%, worst %u ms) "
                  "dec %lu us (%lu%%, worst %u ms)\r\n",
                  n, static_cast<unsigned long>(rx610_iclkHz()), encUs,
                  encUs / 200, b.worstEnc, decUs, decUs / 200, b.worstDec);
    puts5(out);
}

/*
 * c2ref: 50 Codec 2 3200 frames of codec2's hts1a sample (from 0.5 s in),
 * encoded on a little-endian host with this tree's codec2, and the RMS of
 * each frame that host decodes back. M17 voice is frames another radio
 * encoded: decoding them here must give the same speech, which c2play,
 * encoding and decoding on this CPU alike, cannot show.
 */
const uint8_t C2REF_FRAMES[50 * 8] = {
    0x40, 0x49, 0x62, 0x5E, 0x14, 0x2C, 0x9D, 0xAD, 0xCE, 0x45, 0x43, 0xC6,
    0x54, 0x3C, 0x89, 0x24, 0xCF, 0x4D, 0x41, 0xE6, 0xD8, 0x27, 0x17, 0xE6,
    0xCC, 0x55, 0xC3, 0x92, 0x4A, 0xC2, 0x36, 0xA1, 0xC6, 0x6D, 0xC2, 0xBB,
    0xD8, 0xF6, 0x3B, 0xA3, 0xC2, 0xE5, 0x46, 0xE3, 0x88, 0xD5, 0x3F, 0xE2,
    0xC6, 0xF9, 0x43, 0xA2, 0x4A, 0x44, 0xBB, 0x42, 0xC7, 0xE9, 0xC1, 0x56,
    0x12, 0x32, 0x16, 0x06, 0xC7, 0xED, 0xE1, 0x6E, 0x36, 0x37, 0x9A, 0x43,
    0xC6, 0xA1, 0xA3, 0x26, 0x34, 0x36, 0x33, 0x65, 0xC6, 0xA1, 0xE1, 0x2E,
    0x34, 0x27, 0xB3, 0xE6, 0xC7, 0xED, 0x40, 0x2E, 0x90, 0x15, 0x1A, 0x87,
    0xC7, 0x7D, 0x21, 0x2E, 0x9A, 0x6D, 0x8E, 0xA5, 0xC5, 0x71, 0x01, 0x66,
    0x58, 0x6D, 0x1A, 0xE7, 0xC5, 0xD1, 0x01, 0x52, 0xDA, 0x2F, 0x1B, 0xAD,
    0xC5, 0x7D, 0x66, 0x42, 0xC8, 0x4F, 0x8B, 0x65, 0xC0, 0x19, 0x63, 0x32,
    0x1C, 0x7F, 0x93, 0x58, 0xF1, 0x85, 0xA7, 0x3A, 0x1E, 0xF5, 0xE7, 0x2F,
    0xC2, 0x8D, 0x84, 0x52, 0xDE, 0xA5, 0x3D, 0xC9, 0x46, 0xFF, 0x46, 0xDB,
    0x5E, 0xE4, 0x99, 0x23, 0x84, 0xEB, 0x4C, 0x5B, 0xDE, 0xDC, 0x33, 0x03,
    0x0D, 0xEB, 0x22, 0x5A, 0x9A, 0x5E, 0x0F, 0xA6, 0x40, 0x79, 0x2C, 0x52,
    0x9A, 0x6F, 0x0A, 0xA2, 0xCF, 0xD5, 0x06, 0x42, 0x9A, 0x3C, 0x95, 0x29,
    0xCF, 0xC3, 0x63, 0xC2, 0xCA, 0x5C, 0x9F, 0x2A, 0xCD, 0x5B, 0x61, 0x62,
    0xDC, 0x6C, 0x9D, 0x0B, 0xCC, 0xD3, 0x21, 0x3A, 0x56, 0x35, 0x91, 0x0E,
    0xC4, 0xF9, 0x23, 0x3A, 0xD0, 0x56, 0x37, 0xA5, 0xC0, 0x35, 0x42, 0x2E,
    0x54, 0x56, 0x97, 0x44, 0xC0, 0x99, 0x62, 0x3A, 0x5C, 0xF4, 0xAB, 0x0F,
    0x8F, 0x11, 0x67, 0x72, 0x9C, 0xD5, 0x97, 0x6C, 0xCE, 0x0D, 0x8F, 0x7A,
    0xD8, 0xFC, 0x3B, 0x09, 0xC4, 0x80, 0xEB, 0x62, 0x94, 0xFC, 0x39, 0x7B,
    0x42, 0x73, 0x66, 0xBB, 0x4A, 0xA4, 0x08, 0x85, 0x42, 0x6B, 0x2D, 0xB1,
    0x48, 0xBD, 0x0D, 0xE3, 0x07, 0x29, 0x4A, 0xEB, 0x08, 0x94, 0x15, 0x43,
    0x9B, 0x18, 0xA8, 0x62, 0x94, 0xEC, 0x91, 0x26, 0x11, 0x0C, 0xAF, 0x72,
    0xDC, 0xE4, 0xA5, 0x44, 0xC4, 0x80, 0xEE, 0x52, 0x9E, 0xE4, 0xA1, 0x64,
    0xC1, 0x31, 0xE2, 0xDB, 0xD8, 0xB4, 0x35, 0x04, 0xC4, 0x79, 0x61, 0x42,
    0x84, 0xDA, 0x0B, 0x4C, 0xCC, 0x5D, 0x21, 0xDB, 0xC4, 0xAC, 0x9E, 0xE6,
    0xC4, 0xF9, 0x61, 0xF3, 0x45, 0x86, 0x32, 0x40, 0xC3, 0x91, 0xE2, 0x2A,
    0x04, 0xED, 0xAB, 0xA4, 0xC6, 0x89, 0xA6, 0x36, 0x0C, 0xFE, 0xAB, 0xC9,
    0xC3, 0x0D, 0x82, 0x7A, 0x0C, 0xAC, 0x65, 0x24, 0xC7, 0x89, 0xA3, 0x52,
    0x18, 0xAC, 0x39, 0xCF, 0x4A, 0xE5, 0x43, 0xC2, 0x08, 0x44, 0x0A, 0xC3,
    0xCC, 0xD9, 0x41, 0xD6, 0xCE, 0x45, 0x9A, 0xA3, 0xCC, 0xD9, 0xC3, 0xC6,
    0xDA, 0x74, 0x9A, 0x83,
};
const uint16_t C2REF_RMS[50] = {
    1277, 3935, 4621, 2805, 1151, 339, 558, 808, 1572, 1006, 1117, 1313, 2045,
    2513, 2824, 2491, 350,  73,   29,  88,  455, 380,  441,  746,  3184, 5754,
    4919, 3564, 969,  208,  82,   43,  12,  106, 924,  205,  46,   19,   14,
    99,   676,  3247, 2835, 483,  257, 103, 73,  302,  1734, 3231,
};

struct C2Ref {
    uint16_t rms[50];
    bool ok;
};

void *c2refThread(void *arg)
{
    C2Ref *r = static_cast<C2Ref *>(arg);
    struct CODEC2 *c2 = codec2_create(CODEC2_MODE_3200);
    if (c2 == nullptr)
        return nullptr;

    static int16_t pcm[160];
    for (unsigned i = 0; i < 50; i++) {
        codec2_decode(c2, pcm, &C2REF_FRAMES[8 * i]);
        float acc = 0.0f;
        for (int16_t v : pcm)
            acc += static_cast<float>(v) * static_cast<float>(v);
        r->rms[i] = static_cast<uint16_t>(sqrtf(acc / 160.0f));
    }
    codec2_destroy(c2);
    r->ok = true;
    return nullptr;
}

/**
 * c2ref: decode the host's hts1a frames on this CPU and compare each
 * frame's RMS with the host's: "match" when every one is within 30 % (or
 * 30 counts; single precision here, the quiet frames drift most), with
 * the first that is not otherwise. Frames decoded from the wrong bits are
 * nowhere near.
 */
void c2refCmd()
{
    C2Ref r = {};
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, CODEC2_THREAD_STKSIZE);
    pthread_t th;
    if (pthread_create(&th, &attr, c2refThread, &r) != 0) {
        puts5("c2ref no thread\r\n");
        return;
    }
    pthread_join(th, nullptr);
    if (!r.ok) {
        puts5("c2ref no memory\r\n");
        return;
    }

    unsigned good = 0;
    int worst = -1; // the first frame that differs
    for (unsigned i = 0; i < 50; i++) {
        const int d = static_cast<int>(r.rms[i]) - C2REF_RMS[i];
        const int tol = (C2REF_RMS[i] > 100) ? (C2REF_RMS[i] * 3 / 10) : 30;
        if ((d <= tol) && (d >= -tol))
            good++;
        else if (worst < 0)
            worst = static_cast<int>(i);
    }
    char out[128];
    std::snprintf(out, sizeof(out),
                  "c2ref %s %u/50 rms %u %u %u %u (host %u %u %u %u)"
                  " first %d: %u (host %u)\r\n",
                  (good == 50) ? "match" : "differ", good, r.rms[0], r.rms[1],
                  r.rms[2], r.rms[25], C2REF_RMS[0], C2REF_RMS[1], C2REF_RMS[2],
                  C2REF_RMS[25], worst, (worst >= 0) ? r.rms[worst] : 0,
                  (worst >= 0) ? C2REF_RMS[worst] : 0);
    puts5(out);
}

/** c2play's encoder job: a tone's Codec 2 frames, in its own thread. */
struct C2Play {
    unsigned n;
    uint8_t frames[150][8];
    bool ok;
};

void *c2playThread(void *arg)
{
    C2Play *p = static_cast<C2Play *>(arg);
    struct CODEC2 *c2 = codec2_create(CODEC2_MODE_3200);
    if (c2 == nullptr)
        return nullptr;

    static int16_t pcm[160];
    float t = 0.0f;
    for (unsigned i = 0; i < p->n; i++) {
        for (int16_t &v : pcm) {
            v = static_cast<int16_t>(8000.0f * sinf(6.2831853f * 700.0f * t));
            t += 1.0f / 8000.0f;
        }
        codec2_encode(c2, p->frames[i], pcm);
    }
    codec2_destroy(c2);
    p->ok = true;
    return nullptr;
}

/**
 * c2play [ms]: a 700 Hz tone, Codec 2 encoded first, then played through
 * the chain M17 receive voice and the prompts take: an MCU to speaker audio
 * path (at the prompts' priority, so an FM receiver's open squelch does not
 * refuse it), the codec's decoder thread, the speaker stream into the DSP's
 * player. At most 3 s.
 */
void c2playCmd(char *args)
{
    static C2Play p;
    unsigned long ms = std::strtoul(args, nullptr, 0);
    if ((ms < 20) || (ms > 3000))
        ms = 1000;
    p.n = static_cast<unsigned>(ms / 20);
    p.ok = false;

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, CODEC2_THREAD_STKSIZE);
    pthread_t th;
    if ((pthread_create(&th, &attr, c2playThread, &p) != 0)
        || (pthread_join(th, nullptr) != 0) || !p.ok) {
        puts5("c2play no encoder\r\n");
        return;
    }

    struct audioId5100Diag before, after;
    audioId5100_diag(&before);
    // The prompts' priority, over an FM receiver's open squelch (RX)
    const pathId path = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_PROMPT);
    const int status = audioPath_getStatus(path);
    bool started = (status == PATH_OPEN) && codec_startDecode(path, 1);
    unsigned pushed = 0;
    for (unsigned i = 0; started && (i < p.n); i++) {
        if (codec_pushFrame(p.frames[i], true) != 0)
            break;
        pushed++;
    }
    const long long end = getTick() + 500;
    while (started && !codec_queueEmpty(path) && (getTick() < end))
        sleepFor(0, 10);
    const bool running = codec_running();
    codec_stop(path);
    audioPath_release(path);
    audioId5100_diag(&after);

    char out[112];
    std::snprintf(out, sizeof(out),
                  "c2play path %d status %d decoder %u frames %u/%u running %u "
                  "spk starts +%u syncs +%u\r\n",
                  static_cast<int>(path), status, started, pushed, p.n, running,
                  after.spkStarts - before.spkStarts,
                  static_cast<unsigned>(
                      static_cast<uint16_t>(after.spkSyncs - before.spkSyncs)));
    puts5(out);
}

/** vp: the voice prompts the head sent. */
void vpCmd()
{
    struct voiceMainDiag d;
    voiceMain_diag(&d);
    char out[96];
    std::snprintf(out, sizeof(out),
                  "vp state %u queued %u prompts %u frames %u drops %u "
                  "gaps %u\r\n",
                  d.state, d.queued, d.prompts, d.frames, d.drops, d.gaps);
    puts5(out);
}
#endif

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

    if (dspFw == DspFw::Writing) {
        dspFwLine(cmd);
        return;
    }

    if (isCmd(cmd, "dspfw")) {
        dspFwCmd(cmd[5] == ' ' ? cmd + 6 : cmd + 5);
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

    if (isCmd(cmd, "voice")) {
        voiceCmd(cmd[5] == ' ' ? cmd + 6 : cmd + 5);
        return;
    }

    if (std::strcmp(cmd, "clock") == 0) {
        clockCmd();
        return;
    }

#ifdef CONFIG_M17
    if (std::strcmp(cmd, "m17bits") == 0) {
        m17bitsCmd();
        return;
    }

    if ((cmd[0] == 'J') && (cmd[1] == ' ')) {
        injectCmd(cmd + 2);
        return;
    }
#endif

#ifdef CONFIG_ID5100_VOICE
    if (std::strcmp(cmd, "c2ref") == 0) {
        c2refCmd();
        return;
    }

    if (isCmd(cmd, "c2bench")) {
        c2benchCmd(cmd[7] == ' ' ? cmd + 8 : cmd + 7);
        return;
    }

    if (std::strcmp(cmd, "vp") == 0) {
        vpCmd();
        return;
    }

    if (isCmd(cmd, "c2play")) {
        c2playCmd(cmd[6] == ' ' ? cmd + 7 : cmd + 6);
        return;
    }
#endif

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
    } else if (std::strcmp(w0, "mode") == 0 && w1) {
        // The selected tuner's mode as the head would set it: the state,
        // then the peer publishes it to the head and reconfigures the rtx.
        // It is saved with the tuner: set fm back before flashing a main
        // without M17
        uint8_t mode = OPMODE_NONE;
        if (std::strcmp(w1, "fm") == 0)
            mode = OPMODE_FM;
#ifdef CONFIG_M17
        else if (std::strcmp(w1, "m17") == 0)
            mode = OPMODE_M17;
#endif
        if (mode != OPMODE_NONE) {
            pthread_mutex_lock(&state_mutex);
            state.channel.mode = mode;
            pthread_mutex_unlock(&state_mutex);
            puts5("mode set\r\n");
        } else {
            ok = false;
        }
    } else if (std::strcmp(w0, "freq") == 0 && w1) {
        // The selected tuner's frequency, RX and TX, as the head would set
        // it: the state, which the peer publishes and gives the rtx
        const uint32_t hz = std::strtoul(w1, nullptr, 10);
        if ((hz >= 100000000) && (hz <= 600000000)) {
            pthread_mutex_lock(&state_mutex);
            state.channel.rx_frequency = hz;
            state.channel.tx_frequency = hz;
            pthread_mutex_unlock(&state_mutex);
            puts5("freq set\r\n");
        } else {
            ok = false;
        }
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

    if (dspFw != DspFw::Idle) {
        dspFwStep();
        // Lines wait in the SCI ring until the session takes them again
        if (dspFw != DspFw::Writing && dspFw != DspFw::Idle)
            return;
    }

    int c;
    while (!dumping && (dspFw == DspFw::Idle || dspFw == DspFw::Writing)
           && (c = sci_getc(UPDATE_SCI)) >= 0) {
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
}

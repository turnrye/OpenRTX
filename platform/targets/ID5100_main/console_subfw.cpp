/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The console's subfw, see console_subfw.h and sub_update.md.
 */
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "console.h"
#include "console_subfw.h"
#include "sub_link.h"
#include "sub_relay.h"
#include "Id5100Radio.hpp"
#include "interfaces/delays.h"
extern "C" {
#include "sub_update.h"
#include "sub_flasher_blob.h"
#include "core/crc.h"
}

using id5100::Radio;

namespace
{

enum class SubFw : uint8_t {
    Idle,    // no session
    Erasing, // the flasher uploaded, the loader erasing
    Writing, // lines are W/END/ABORT
    Checking // the CRCs, the signature between them
};

SubFw subFw;
struct subUpd subFwUpd;
long long subFwDeadline;                   // ms: a quiet PC ends the session
constexpr long long SUBFW_LINE_MS = 60000;
constexpr unsigned SCRES_MS = 210;         // stock's RESET pulse
constexpr unsigned SUB_BOOT_MS = 150;      // Id5100Radio's
constexpr unsigned SUB_INIT_MS = 400;      // after the ping, Id5100Radio's
constexpr size_t LINE_DATA = 64;

const char *const stepName[] = { "-",      "SYNC",   "ZERO",
                                  "KEY",    "CODE",   "VERSION",
                                  "LENGTH", "UPLOAD", "ERASE",
                                  "HELLO" };

void outf(const char *fmt, unsigned long a = 0, unsigned long b = 0)
{
    char out[80];
    std::snprintf(out, sizeof(out), fmt, a, b);
    puts5(out);
}

void outs(const char *fmt, const char *s)
{
    char out[80];
    std::snprintf(out, sizeof(out), fmt, s);
    puts5(out);
}

bool hex(const char *s, size_t n, uint32_t *v)
{
    uint32_t r = 0;
    for (size_t i = 0; i < n; i++) {
        const char c = s[i];
        uint32_t d;
        if ((c >= '0') && (c <= '9'))
            d = static_cast<uint32_t>(c - '0');
        else if ((c >= 'A') && (c <= 'F'))
            d = static_cast<uint32_t>(c - 'A' + 10);
        else if ((c >= 'a') && (c <= 'f'))
            d = static_cast<uint32_t>(c - 'a' + 10);
        else
            return false;
        r = (r << 4) | d;
    }
    *v = r;
    return true;
}

/**
 * The application's version, "3.01-E00/1.00-E00"-style from the 12
 * characters of its hello, or false when nothing answers it.
 */
bool hello(char *ver, size_t n)
{
    uint8_t r[40];
    const size_t len = subLink_hello(r, sizeof(r));
    if ((len < 15) || (r[0] != 0xFC) || (r[1] != 0x00) || (r[len - 1] != 0xFE))
        return false;
    // Two versions of six characters, "301E00" and "100E00" on the bench:
    // shown as sub hello does, 3.01-E00/1.00-E00
    size_t chars = 0;
    while ((2 + chars < len - 1) && (r[2 + chars] >= 0x21) && (r[2 + chars] < 0x7F))
        chars++;
    size_t o = 0;
    const size_t half = chars / 2;
    for (size_t i = 0; (i < chars) && (o + 4 < n); i++) {
        const size_t k = (i < half) ? i : i - half;
        if ((i == half) && (half > 0))
            ver[o++] = '/';
        if ((half == 6) && (k == 1))
            ver[o++] = '.';
        if ((half == 6) && (k == 3))
            ver[o++] = '-';
        ver[o++] = static_cast<char>(r[2 + i]);
    }
    ver[o] = '\0';
    return true;
}

/** How the SUB went to the loader. */
enum class Entry : uint8_t {
    App,     // the application took FB 02 FE
    Loader,  // no application: the loader after a reset
    Stayed,  // the application still answers its hello after FB 02 FE
};

/**
 * Hand the SUB to Icom's loader, fresh, as the stock relay does: FB 02 FE
 * (FUN_fff5d2b4), which the application's main loop takes (0x47D8) and
 * jumps to the loader (0x160A). A frame the SUB does not acknowledge
 * means an application in its gate loop (only the ping lets it out) or a
 * stuck one: reset, ping, FB 02 FE again; a SUB without an application
 * comes up in the loader by itself. Then the application's hello must go
 * unanswered (the loader takes the frame as one byte of its sync window).
 */
Entry toLoader()
{
    static const uint8_t enter[] = SUBUPD_ENTER_FRAME;
    static const uint8_t ping[] = { 0xFB, 0x01, 0xFE };
    char ver[24];

    bool took = subLink_frame(enter, sizeof(enter));
    if (!took) {
        subLink_reset(SCRES_MS);
        delayMs(SUB_BOOT_MS);
        subLink_frame(ping, sizeof(ping));
        delayMs(SUB_INIT_MS);
        took = subLink_frame(enter, sizeof(enter));
    }
    delayMs(20);
    if (hello(ver, sizeof(ver))) {
        outs("SUBFW the application still answers after FB 02 FE: %s\r\n", ver);
        return Entry::Stayed;
    }
    return took ? Entry::App : Entry::Loader;
}

/**
 * End a session. The SUB is reset: it runs the new application, or, with
 * no signature, waits in Icom's loader for the next session.
 */
void end()
{
    subUpd_abort(&subFwUpd);
    subLink_reset(SCRES_MS);
    delayMs(SUB_BOOT_MS);
    subLink_give(true);
    subFw = SubFw::Idle;
}

void fail(const char *what)
{
    puts5(what);
    end();
    puts5("SUBFW the SUB waits in Icom's loader: run subfw again\r\n");
}

void check()
{
    if (subFw != SubFw::Idle) {
        puts5("SUBFW ERR BUSY\r\n");
        return;
    }
    if (!subLink_take()) {
        puts5("SUBFW ERR TX\r\n");
        return;
    }

    char ver[24];
    if (hello(ver, sizeof(ver))) {
        outs("SUBFW CHECK APP %s\r\n", ver);
    } else {
        // In the loader (no application, or an update cut short), held in
        // reset, or not there
        puts5("SUBFW CHECK NOREPLY\r\n");
    }
    subLink_give(false);
}

/** Print the byte trace (subfw trace, subfw probe trace). */
void printTrace()
{
    char line[112];
    const size_t n = subLink_traceCount();
    for (size_t i = 0; i < n; i++) {
        subLink_traceLine(i, line, sizeof(line));
        puts5(line);
    }
    outf("SUBFW TRACE %lu events (steps: 1 SYNC 2 ZERO 3 KEY 4 CODE 5 VERSION 6 LENGTH)\r\n",
         static_cast<unsigned long>(n));
}

/**
 * subfw probe [trace] [grant <us>] [gap <us>] [sample <reads>]: FB 02 FE, the loader's
 * handshake up to the length's echo, no program; then a reset brings the
 * application back. Erases nothing. trace prints every byte both ways;
 * grant, gap and sample set subLink_setTiming() (they stay for later
 * sessions).
 */
void probe(char *args)
{
    bool show = false;
    unsigned grant = 0;
    unsigned gap = 0;
    int sample = -1;
    for (char *w = std::strtok(args, " "); w; w = std::strtok(nullptr, " ")) {
        if (std::strcmp(w, "trace") == 0)
            show = true;
        else if (std::strcmp(w, "sample") == 0) {
            char *v = std::strtok(nullptr, " ");
            const int n = v ? std::atoi(v) : -1;
            sample = (n > 64) ? 64 : n;
        } else if ((std::strcmp(w, "grant") == 0) || (std::strcmp(w, "gap") == 0)) {
            char *v = std::strtok(nullptr, " ");
            const unsigned us = v ? static_cast<unsigned>(std::strtoul(v, nullptr, 0)) : 0;
            if (w[1] == 'r')
                grant = (us > 5000) ? 5000 : us;
            else
                gap = (us > 5000) ? 5000 : us;
        }
    }
    if (subFw != SubFw::Idle) {
        puts5("SUBFW ERR BUSY\r\n");
        return;
    }
    if (!subLink_take()) {
        puts5("SUBFW ERR TX\r\n");
        return;
    }

    subLink_setTiming(grant, gap, sample);
    subLink_trace(true);
    const Entry entry = toLoader();
    int ret = -EIO;
    uint8_t step = 0;
    subUpd_open(&subFwUpd, 0);
    if (entry != Entry::Stayed) {
        ret = subUpd_probe(&subFwUpd, &subLinkIo);
        step = subFwUpd.step;
    }
    const int lastRx = subFwUpd.lastRx;
    subUpd_abort(&subFwUpd);
    subLink_reset(SCRES_MS);
    delayMs(SUB_BOOT_MS);
    subLink_trace(false);
    subLink_give(true);

    char ver[24];
    bool up = false;
    if (subLink_take()) {
        up = hello(ver, sizeof(ver));
        subLink_give(false);
    }
    if (show)
        printTrace();
    char out[96];
    std::snprintf(out, sizeof(out),
                  "SUBFW TIMING grant %u us, gap %u us, sample %d; last byte from the loader %02X%s\r\n",
                  grant ? grant : 100u, gap, (sample < 0) ? 1 : sample,
                  (lastRx >= 0) ? lastRx : 0,
                  (lastRx >= 0) ? "" : " (none)");
    puts5(out);
    if (ret != 0)
        std::snprintf(out, sizeof(out), "SUBFW PROBE ERR %s %s\r\n",
                      (entry == Entry::Stayed) ? "ENTER" : stepName[step],
                      up ? ver : "NOREPLY");
    else
        std::snprintf(out, sizeof(out), "SUBFW PROBE OK %s %s\r\n",
                      (entry == Entry::Loader) ? "LOADER" : "APP",
                      up ? ver : "NOREPLY");
    puts5(out);
}

void begin(char *args)
{
    uint32_t crc;
    if ((std::strlen(args) != 8) || !hex(args, 8, &crc)) {
        puts5("?\r\n");
        return;
    }
    if (subFw != SubFw::Idle) {
        puts5("SUBFW ERR BUSY\r\n");
        return;
    }
    if (!subLink_take()) {
        puts5("SUBFW ERR TX\r\n");
        return;
    }

    const Entry entry = toLoader();
    if (entry == Entry::Stayed) {
        puts5("SUBFW ERR LOADER ENTER\r\n");
        subLink_give(false);
        return;
    }
    const bool app = (entry == Entry::App);
    subUpd_open(&subFwUpd, crc);
    if (subUpd_upload(&subFwUpd, &subLinkIo, subFlasherBlob, SUB_FLASHER_LEN)
        != 0) {
        outs("SUBFW ERR LOADER %s\r\n", stepName[subFwUpd.step]);
        // Before the erase: an application that answered is still there
        subUpd_abort(&subFwUpd);
        subLink_reset(SCRES_MS);
        delayMs(SUB_BOOT_MS);
        subLink_give(true);
        subFw = SubFw::Idle;
        if (!app)
            puts5("SUBFW no application answered: check the SUB's link\r\n");
        return;
    }

    subFw = SubFw::Erasing;
}

void line(char *l)
{
    subFwDeadline = getTick() + SUBFW_LINE_MS;

    if (std::strcmp(l, "ABORT") == 0) {
        puts5("SUBFW ABORTED\r\n");
        end();
        return;
    }

    if (std::strcmp(l, "END") == 0) {
        const int ret = subUpd_finish(&subFwUpd, &subLinkIo);
        if (ret != 0) {
            fail(ret == -EBADMSG   ? "SUBFW ERR CRC\r\n" :
                 ret == -ENOEXEC   ? "SUBFW ERR SIGNATURE\r\n" :
                                     "SUBFW ERR SUB\r\n");
            return;
        }
        subFw = SubFw::Checking;
        return;
    }

    const size_t len = std::strlen(l);
    uint32_t addr;
    uint32_t crc;
    if ((len < 15) || (l[0] != 'W') || (l[1] != ' ') || (l[7] != ' ')
        || (l[len - 5] != ' ') || !hex(&l[2], 5, &addr)
        || !hex(&l[len - 4], 4, &crc)) {
        puts5("ERR FORMAT\r\n");
        return;
    }

    const size_t digits = len - 13;
    const size_t n = digits / 2;
    uint8_t data[LINE_DATA];
    bool ok = (digits % 2 == 0) && (n > 0) && (n <= LINE_DATA);
    for (size_t i = 0; ok && (i < n); i++) {
        uint32_t v;
        ok = hex(&l[8 + 2 * i], 2, &v);
        data[i] = static_cast<uint8_t>(v);
    }
    if (!ok) {
        outf("ERR %05lX FORMAT\r\n", addr);
        return;
    }
    if (crc_ccittFalse(data, n) != crc) {
        outf("ERR %05lX CRC\r\n", addr);
        return;
    }

    // Below 0x4000, backwards or past the area: refused, the session as it
    // was; the flasher refusing: the session ends, no signature
    const int ret = subUpd_write(&subFwUpd, &subLinkIo, addr, data, n);
    if (ret == -EINVAL) {
        outf("ERR %05lX ADDR\r\n", addr);
        return;
    }
    if (ret != 0) {
        outf("ERR %05lX SUB\r\n", addr);
        outf("SUBFW ERR SUB %02lX\r\n", subFwUpd.status);
        end();
        puts5("SUBFW the SUB waits in Icom's loader: run subfw again\r\n");
        return;
    }
    outf("OK %05lX\r\n", addr);
}

void step()
{
    const bool body = (subFwUpd.state == SUBUPD_CHECKBODY);
    const int ret = subUpd_poll(&subFwUpd, &subLinkIo);
    if (ret == 1)
        return;

    if (subFw == SubFw::Erasing) {
        if (ret != 0) {
            outs("SUBFW ERR %s\r\n", (ret == -ETIMEDOUT) ?
                                          "ERASE TIMEOUT" :
                                          stepName[subFwUpd.step]);
            end();
            puts5("SUBFW the SUB waits in Icom's loader: run subfw again\r\n");
            return;
        }
        outf("SUBFW READY %05lX %lu\r\n", SUBUPD_APP_START,
             subFwUpd.hello[4]);
        subFw = SubFw::Writing;
        subFwDeadline = getTick() + SUBFW_LINE_MS;
        return;
    }

    // Checking
    if (ret == -EFAULT) {
        outf("SUBFW ERR VERIFY %08lX %08lX\r\n", subFwUpd.got,
             body ? subFwUpd.crcBody : subFwUpd.crcWant);
        end();
        puts5("SUBFW the SUB waits in Icom's loader: run subfw again\r\n");
        return;
    }
    if (ret != 0) {
        fail(ret == -ETIMEDOUT ? "SUBFW ERR SUB TIMEOUT\r\n" :
                                 "SUBFW ERR SUB\r\n");
        return;
    }
    if (subFwUpd.state != SUBUPD_DONE)
        return; // the signature is in; the whole area's CRC next

    // The new application: a reset, the ping and the registers again
    const unsigned long pages = subFwUpd.pages;
    const unsigned long crc = subFwUpd.crcWant;
    subLink_reset(SCRES_MS);
    delayMs(SUB_BOOT_MS);
    subLink_give(true);
    subFw = SubFw::Idle;

    char ver[24];
    if (subLink_take()) {
        const bool up = hello(ver, sizeof(ver));
        subLink_give(false);
        if (!up)
            std::strcpy(ver, "NOREPLY");
    } else {
        std::strcpy(ver, "-");
    }
    char out[80];
    std::snprintf(out, sizeof(out), "SUBFW DONE %08lX %lu %s\r\n", crc, pages,
                  ver);
    puts5(out);
}

} // namespace

void subFw_cmd(char *args)
{
    if (std::strcmp(args, "check") == 0)
        check();
    else if (std::strcmp(args, "relay") == 0)
        subRelay_report(puts5);
    else if ((std::strncmp(args, "probe", 5) == 0)
             && ((args[5] == '\0') || (args[5] == ' ')))
        probe(args + 5);
    else if (std::strcmp(args, "trace") == 0)
        printTrace();
    else
        begin(args);
}

bool subFw_active()
{
    return subFw != SubFw::Idle;
}

bool subFw_takesLines()
{
    return subFw == SubFw::Writing;
}

void subFw_line(char *l)
{
    line(l);
}

void subFw_step()
{
    if ((subFw == SubFw::Writing) && (getTick() > subFwDeadline)) {
        fail("SUBFW ERR TIMEOUT\r\n");
        return;
    }
    if ((subFw == SubFw::Erasing) || (subFw == SubFw::Checking))
        step();
}

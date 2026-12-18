/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The ID-5100 SUB firmware on a computer: the same core/peer RF node, SUB
 * line and RF code as platform/targets/ID5100_sub, with the SCI, the DTC
 * and the pins replaced by a socket to the QEMU RX610 machine's SUB model
 * (sub-peer=) or to a test standing in for it. What the pins would do is
 * printed, one line each.
 *
 * Socket messages, [type][length][payload]:
 *   QEMU to SUB  'R' [sctrg]       out of reset, SCTRG's level then
 *                'H'               held in reset
 *                'P' [sctrg sctxs] the main's lines changed
 *                'B' [id err] data a burst ended: the block it sent (0 none)
 *                                  and the bytes the main clocked
 *   SUB to QEMU  'T' [id] 32 bytes the block for the next burst
 *                'A' [level]       SCRXD between bursts, 0 = bytes waiting
 *                'I' [level]       SCTXI
 *
 * usage: openrtx_id5100_sub_sim HOST:PORT
 */
#include "rf_node.h"
#include "sub_line.h"
#include "sub_rf.h"
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#ifndef GIT_VERSION
#define GIT_VERSION "dev"
#endif

static int sock = -1;
static struct subLine line;
static struct rfNode node;
static struct subSynth synth;
static struct subRfOut out;
static struct subTx tx;
static bool haveSynth;
static uint8_t pllFault;
static uint8_t blockId;    ///< Id of the block sent last
static bool outstanding;   ///< That block has not come back yet
static int attention = -1; ///< SCRXD level last sent
static int sctxi = -1;     ///< SCTXI level last sent
static bool sctxs;         ///< The key line
static bool sctrg = true;  ///< The burst strobe
static bool inReset;       ///< SCRES low
static bool inLoader;      ///< Handed over to Icom's loader
static uint32_t lastApplied = 0xFFFFFFFFu;
static uint8_t lastRails = 0xFF;
static uint8_t lastFault = 0xFF;
static bool lastUp;
static uint32_t pllAcc[2];

static uint32_t nowMs(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000u
                      + (uint64_t)t.tv_nsec / 1000000u);
}

static void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    printf("SUB %u ", nowMs());
    vprintf(fmt, ap);
    printf("\n");
    fflush(stdout);
    va_end(ap);
}

static void sendMsg(uint8_t type, const uint8_t *payload, uint8_t len)
{
    uint8_t buf[2 + 255];
    buf[0] = type;
    buf[1] = len;
    memcpy(&buf[2], payload, len);
    if (write(sock, buf, 2u + len) != (ssize_t)(2u + len)) {
        say("socket write failed");
        exit(1);
    }
}

/* ---- board ------------------------------------------------------------- */

void board_pllWord(uint8_t pll, uint32_t word, uint8_t bits)
{
    (void)bits;
    pllAcc[pll] = word;
    say("PLL %c %s 0x%05X", pll ? 'B' : 'A', (bits == 16) ? "R" : "N", word);
}

void board_pllLatch(uint8_t pll)
{
    (void)pll;
}

void board_routing(const uint8_t r[4])
{
    say("ROUTING %02X %02X %02X %02X", r[0], r[1], r[2], r[3]);
}

void board_refc(const uint8_t refc[2])
{
    say("REFC %02X %02X", refc[0], refc[1]);
}

void board_rails(uint8_t rails)
{
    if (rails != lastRails) {
        say("RAILS %u", rails);
        lastRails = rails;
    }

    const int level = (rails != 0) ? 1 : 0;
    if (level != sctxi) {
        uint8_t b = (uint8_t)level;
        sendMsg('I', &b, 1);
        sctxi = level;
    }
}

/* ---- the node's hooks -------------------------------------------------- */

static bool lineWrite(void *ctx, const uint8_t *buf, size_t len)
{
    (void)ctx;
    return subLine_write(&line, buf, len);
}

static void rfApply(void *ctx, const rf_Synth *s, const rf_Routing *r,
                    const uint8_t refc[2])
{
    (void)ctx;
    subSynth_fromMsg(s, &synth);
    haveSynth = true;

    struct subRfPlan p;
    subRf_plan(&synth, &p);
    say("SYNTH rxA %u rxB %u tx %u txmode %u txpll %c", synth.rxHz[0],
        synth.rxHz[1], synth.txHz, synth.txMode, p.txPll ? 'B' : 'A');
    for (int i = 0; i < 2; i++)
        say("PLAN %c lo %u step %u r %u n %u ok %u", i ? 'B' : 'A',
            p.pll[i].loHz, p.pll[i].step, p.pll[i].r, p.pll[i].n, p.pll[i].ok);

    pllFault = subRf_apply(&out, &synth, r, refc);
}

static void enterLoader(void *ctx)
{
    (void)ctx;
    say("LOADER port 0x20");
    inLoader = true;
}

static const struct rfNodeOps ops = {
    lineWrite, rfApply, enterLoader, NULL, "OpenRTX SUB sim " GIT_VERSION,
};

/* ---- the SUB line over the socket -------------------------------------- */

static void boot(void)
{
    subLine_init(&line);
    rfNode_init(&node, &ops, nowMs());
    memset(&out, 0, sizeof(out));
    memset(&tx, 0, sizeof(tx));
    haveSynth = false;
    pllFault = 0;
    outstanding = false;
    attention = -1;
    lastApplied = 0xFFFFFFFFu;
    lastFault = 0xFF;
    lastUp = false;
    inLoader = false;
    say("BOOT");
    board_rails(0);
}

static void offer(void)
{
    if (outstanding || inLoader || inReset)
        return;

    uint8_t buf[1 + SUB_LINE_BURST];
    subLine_offer(&line);
    blockId = (uint8_t)((blockId % 255u) + 1u);
    buf[0] = blockId;
    memcpy(&buf[1], line.tx[line.cur], SUB_LINE_BURST);
    sendMsg('T', buf, sizeof(buf));
    outstanding = true;
}

static void onBurst(const uint8_t *p, uint8_t len)
{
    const uint8_t id = p[0];
    const bool err = p[1] != 0;
    const uint8_t *rx = &p[2];
    const size_t n = len - 2u;

    if (subLine_isLoaderFrame(rx, n)) {
        say("LOADER FB 02 FE");
        inLoader = true;
        return;
    }

    if ((id != 0) && outstanding && (id == blockId)) {
        line.armed = line.cur;
        subLine_done(&line, n, err);
        outstanding = false;
    }

    rfNode_rx(&node, rx, n, nowMs());
}

/** Wait for the hold of SCTRG across the reset to end, as the firmware. */
static void escapeCheck(void)
{
    const uint32_t start = nowMs();

    while (!sctrg && ((nowMs() - start) < 50u)) {
        struct pollfd pfd = { sock, POLLIN, 0 };
        if (poll(&pfd, 1, 1) <= 0)
            continue;

        uint8_t hdr[2], payload[255];
        if ((read(sock, hdr, 2) != 2)
            || ((hdr[1] > 0) && (read(sock, payload, hdr[1]) != hdr[1])))
            exit(0);
        if ((hdr[0] == 'P') && (hdr[1] == 2)) {
            sctrg = payload[0] != 0;
            sctxs = payload[1] != 0;
        }
    }

    if (!sctrg) {
        say("LOADER escape");
        inLoader = true;
    }
}

static bool readFull(void *buf, size_t n)
{
    uint8_t *p = buf;
    while (n > 0) {
        ssize_t r = read(sock, p, n);
        if (r <= 0)
            return false;
        p += r;
        n -= (size_t)r;
    }

    return true;
}

static void onMessage(void)
{
    uint8_t hdr[2], payload[255];

    if (!readFull(hdr, 2) || ((hdr[1] > 0) && !readFull(payload, hdr[1]))) {
        say("socket closed");
        exit(0);
    }

    switch (hdr[0]) {
        case 'H':
            if (!inReset)
                say("RESET held");
            inReset = true;
            break;
        case 'R':
            inReset = false;
            sctrg = (hdr[1] > 0) ? (payload[0] != 0) : true;
            boot();
            escapeCheck();
            break;
        case 'P':
            if (hdr[1] == 2) {
                sctrg = payload[0] != 0;
                sctxs = payload[1] != 0;
            }
            break;
        case 'B':
            if (!inReset && !inLoader && (hdr[1] >= 2))
                onBurst(payload, hdr[1]);
            break;
        default:
            break;
    }
}

static int connectTo(const char *spec)
{
    char host[256];
    const char *colon = strrchr(spec, ':');
    if (colon == NULL || (size_t)(colon - spec) >= sizeof(host))
        return -1;

    memcpy(host, spec, (size_t)(colon - spec));
    host[colon - spec] = '\0';

    struct addrinfo hints = { 0 }, *res;
    hints.ai_socktype = SOCK_STREAM;
    for (int tries = 0; tries < 200; tries++) {
        if (getaddrinfo(host, colon + 1, &hints, &res) == 0) {
            int s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
            if ((s >= 0) && (connect(s, res->ai_addr, res->ai_addrlen) == 0)) {
                freeaddrinfo(res);
                return s;
            }
            if (s >= 0)
                close(s);
            freeaddrinfo(res);
        }
        usleep(50000);
    }

    return -1;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s HOST:PORT\n", argv[0]);
        return 2;
    }

    sock = connectTo(argv[1]);
    if (sock < 0) {
        fprintf(stderr, "cannot connect to %s\n", argv[1]);
        return 1;
    }

    boot();

    for (;;) {
        struct pollfd pfd = { sock, POLLIN, 0 };
        if (poll(&pfd, 1, 1) > 0)
            onMessage();

        if (inReset || inLoader)
            continue;

        const uint32_t now = nowMs();
        const uint8_t rails = subTx_update(&tx, haveSynth ? &synth : NULL,
                                           sctxs, rfNode_silence(&node, now));
        board_rails(rails);
        const uint8_t fault = (uint8_t)(tx.fault | pllFault);
        rfNode_setStatus(&node, rails, fault, sctxs);
        rfNode_task(&node, now);

        if (rfNode_linkUp(&node) != lastUp) {
            lastUp = rfNode_linkUp(&node);
            say("LINK %s", lastUp ? "up" : "down");
        }
        if (rfNode_applied(&node) != lastApplied && rfNode_synced(&node)) {
            lastApplied = rfNode_applied(&node);
            say("APPLIED %u", lastApplied);
        }
        if (fault != lastFault) {
            lastFault = fault;
            say("FAULT %02X", fault);
        }

        if (subLine_stale(&line))
            offer();

        const int level = subLine_attention(&line) ? 0 : 1;
        if (level != attention) {
            uint8_t b = (uint8_t)level;
            sendMsg('A', &b, 1);
            attention = level;
        }
    }
}

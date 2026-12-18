/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The ID-5100 SUB running OpenRTX, on a computer: the PLL words against a
 * model of the stock SUB's arithmetic, the pruned schema against peer.proto,
 * the C frame codec against FrameCodec, and the main's SUB line and master
 * against the SUB's node, line and RF code over a simulated wire.
 */

#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <random>
#include <vector>
#include "Id5100Sub.hpp"
#include "Id5100SubLine.hpp"
#include "Id5100SubPeer.hpp"
#include "MB15A02.h"
#include "core/rtxlink/FrameCodec.hpp"
#include "core/rtxlink/frame_codec.h"
#include "peer.pb.h"
#include "rf_node.h"
#include "sub_line.h"
#include "sub_peer.pb.h"
#include "sub_rf.h"
#include <pb_decode.h>
#include <pb_encode.h>

using namespace id5100;

// ---- The stock SUB's arithmetic (sub-cpu-study.md 2.5, SUB 0x48A0-0x4A34),
// written from the disassembly on its own, apart from MB15A02.c ------------

namespace stock
{

uint32_t div(uint32_t x, uint32_t step) // 0x48A0
{
    uint32_t d;
    if (step == 0x208A) {
        x = (x << 1) + x;
        d = 0x30D4;
    } else {
        d = step >> 1;
    }
    return ((x / d) + 1) >> 1;
}

uint32_t rWord(uint32_t r, uint8_t sw) // 0x490A: two bytes sent
{
    uint32_t er2 = r << 1;
    uint8_t hi = static_cast<uint8_t>(er2 >> 8);
    hi = (sw == 1) ? (hi | 0x80) : (hi & 0x7F);
    uint8_t lo = static_cast<uint8_t>(er2 | 1);
    return (static_cast<uint32_t>(hi) << 8) | lo;
}

uint32_t nWord(uint32_t n, uint8_t sw) // 0x4A34: 3 + 8 + 8 bits sent
{
    uint32_t er0 = n;
    if (sw == 1) {
        uint32_t er1 = n << 1;
        er1 = (er1 & 0xFFFFFF00u) | (er1 & 0x80u);
        er0 = (n & 0x3F) | er1;
    }
    uint32_t er2 = er0 << 1;
    uint32_t top3 = (er2 >> 16) & 0x07;
    return (top3 << 16) | (er2 & 0xFF00) | (er2 & 0xFE);
}

struct Words {
    uint32_t r[2], n[2];
};

uint32_t be32(const uint8_t *r)
{
    return (uint32_t(r[0]) << 24) | (uint32_t(r[1]) << 16)
         | (uint32_t(r[2]) << 8) | r[3];
}

/** The words a stock SUB latches for a register image (0x4A88/0x4A76). */
Words words(const uint8_t reg[0x1F])
{
    static const uint32_t steps[3] = { 5000, 6250, 8330 };
    auto step = [&](uint8_t sel) { return (sel <= 2) ? steps[sel] : 5000u; };
    const uint32_t ref[2] = { 0xC35000, 0xE975A0 };
    const uint32_t ifHz[2] = { be32(&reg[0x00]), be32(&reg[0x04]) };
    const uint32_t rx[2] = { be32(&reg[0x08]), be32(&reg[0x0C]) };
    const uint32_t tx = be32(&reg[0x10]);
    const uint32_t stp[2] = { step(reg[0x14]), step(reg[0x15]) };
    const uint32_t stpTx = step(reg[0x16]);
    uint8_t mode[2] = { uint8_t(reg[0x17] & 7), uint8_t((reg[0x17] >> 4) & 7) };
    const uint8_t sw[2] = { uint8_t((reg[0x17] >> 3) & 1),
                            uint8_t((reg[0x17] >> 7) & 1) };
    for (auto &m : mode)
        if (m != 0 && m != 1 && m != 3)
            m = 0;
    const bool txMode = reg[0x1E] & 1;
    const int txPll = (tx < 400000000u) ? 0 : 1; // the 0x561E row

    Words w;
    for (int p = 0; p < 2; p++) {
        if (txMode && p == txPll) {
            w.r[p] = rWord(div(ref[p], stpTx), sw[p]);
            w.n[p] = nWord(div(tx, stpTx), 0);
            continue;
        }
        uint32_t x;
        if (mode[p] == 1)
            x = rx[p] - ifHz[p];
        else if (mode[p] == 3)
            x = (rx[p] - ifHz[p]) << 1;
        else
            x = rx[p] + ifHz[p];
        w.r[p] = rWord(div(ref[p], stp[p]), sw[p]);
        w.n[p] = nWord(div(x, stp[p]), sw[p]);
    }
    return w;
}

} // namespace stock

/** A register image through the peer path: groups encoded with peer.proto,
 *  decoded with the SUB's pruned schema, planned by the SUB's code. */
static subRfPlan peerPlan(const SubRegs &regs)
{
    Synth s;
    Routing r;
    uint8_t refc[2];
    rfPlanFromRegs(regs, s, r, refc);

    StateMsg m = StateMsg_init_zero;
    m.has_kind = true;
    m.kind = StateKind_STATE_FULL;
    m.which_group = StateMsg_synth_tag;
    m.group.synth = s;
    uint8_t buf[128];
    pb_ostream_t out = pb_ostream_from_buffer(buf, sizeof(buf));
    REQUIRE(pb_encode(&out, StateMsg_fields, &m));

    rf_StateMsg rm = rf_StateMsg_init_zero;
    pb_istream_t in = pb_istream_from_buffer(buf, out.bytes_written);
    REQUIRE(pb_decode(&in, rf_StateMsg_fields, &rm));
    REQUIRE(rm.which_group == rf_StateMsg_synth_tag);

    subSynth ss;
    subSynth_fromMsg(&rm.group.synth, &ss);
    subRfPlan p;
    subRf_plan(&ss, &p);
    return p;
}

static void regsOf(const SubRegs &s, uint8_t r[0x1F])
{
    for (size_t i = 0; i < 0x1F; i++)
        r[i] = s.reg(i);
}

static void sameAsStock(const SubRegs &s)
{
    uint8_t r[0x1F];
    regsOf(s, r);
    stock::Words w = stock::words(r);
    subRfPlan p = peerPlan(s);
    for (int i = 0; i < 2; i++) {
        CAPTURE(i);
        REQUIRE(p.pll[i].ok);
        REQUIRE(p.pll[i].rWord == w.r[i]);
        REQUIRE(p.pll[i].nWord == w.n[i]);
    }
}

TEST_CASE("SUB PLL words: golden values", "[id5100][sub]")
{
    SubRegs s;
    s.setRx(Band::A, 146520000);
    s.setRx(Band::B, 446000000);
    subRfPlan p = peerPlan(s);

    // 146.520 + 38.85 = 185.37 MHz / 5 kHz; R 12.8 MHz / 5 kHz
    REQUIRE(p.pll[0].r == 2560);
    REQUIRE(p.pll[0].n == 37074);
    REQUIRE(p.pll[0].rWord == 0x1401);
    REQUIRE(p.pll[0].nWord == 0x121A4);
    // 446.000 - 46.35 = 399.65 MHz (LO below, stock's 400-470 row)
    REQUIRE(p.pll[1].r == 3060);
    REQUIRE(p.pll[1].n == 79930);
    sameAsStock(s);
}

TEST_CASE("SUB PLL words equal the stock arithmetic", "[id5100][sub]")
{
    const uint32_t freqs[] = { 118000000, 144390000, 146520000, 162550000,
                               174000000, 222000000, 223500000, 380000000,
                               420000000, 446000000, 446006250, 449987500,
                               470000000, 550000000, 0 };
    for (uint32_t fa : freqs) {
        for (uint32_t fb : { 0u, 146520000u, 446000000u, 446006250u }) {
            CAPTURE(fa, fb);
            SubRegs s;
            s.setRx(Band::A, fa);
            s.setRx(Band::B, fb);
            sameAsStock(s);
        }
    }

    SECTION("TX on either PLL, the 400 MHz split")
    {
        for (uint32_t tx :
             { 146520000u, 144000000u, 174000000u, 222000000u, 399995000u,
               400000000u, 446000000u, 446006250u, 470000000u }) {
            CAPTURE(tx);
            SubRegs s;
            s.setRx(Band::A, 146520000);
            s.setRx(Band::B, 446000000);
            s.setTx(tx);
            s.setTxMode(true);
            sameAsStock(s);
            subRfPlan p = peerPlan(s);
            REQUIRE(p.txPll == ((tx < 400000000u) ? SUB_PLL_A : SUB_PLL_B));
            REQUIRE(p.pll[p.txPll].loHz == tx);
        }
    }

    SECTION("6.25 and 8.33 kHz steps, the LO modes, the prescaler")
    {
        SubRegs s;
        s.setRx(Band::A, 135000000);
        s.setRx(Band::B, 440006250);
        uint8_t r[0x1F];
        for (uint8_t sel : { 0, 1, 2, 3 }) {
            for (uint8_t lo : { 0x00, 0x01, 0x03, 0x10, 0x31, 0x88, 0x99 }) {
                CAPTURE(sel, lo);
                SubRegs t = s;
                regsOf(t, r);
                // registers set directly, as a stock MAIN would send them
                Synth sy;
                Routing ro;
                uint8_t refc[2];
                rfPlanFromRegs(t, sy, ro, refc);
                r[0x14] = r[0x15] = sel;
                r[0x17] = lo;
                stock::Words w = stock::words(r);

                sy.step_a_hz = sy.step_b_hz = (sel == 1) ? 6250 :
                                              (sel == 2) ? 8330 :
                                                           5000;
                sy.lo_mode_a = lo & 7;
                sy.presc_a = (lo & 0x08) != 0;
                sy.lo_mode_b = (lo >> 4) & 7;
                sy.presc_b = (lo & 0x80) != 0;
                if (sy.lo_mode_a == 2)
                    sy.lo_mode_a = 0;
                rf_Synth rs = rf_Synth_init_zero;
                std::memcpy(&rs, &sy, sizeof(rs));
                subSynth ss;
                subSynth_fromMsg(&rs, &ss);
                subRfPlan p;
                subRf_plan(&ss, &p);
                for (int i = 0; i < 2; i++) {
                    REQUIRE(p.pll[i].rWord == w.r[i]);
                    REQUIRE(p.pll[i].nWord == w.n[i]);
                }
            }
        }
    }
}

TEST_CASE("SUB PLL: arbitrary steps and the chip's range", "[id5100][sub]")
{
    REQUIRE(mb15a02_div(12800000, 12500) == 1024);
    REQUIRE(mb15a02_div(12800000, 25000) == 512);
    REQUIRE(mb15a02_div(15300000, 12500) == 1224);
    REQUIRE(mb15a02_div(12800000, MB15A02_STEP_8K33) == 1536);
    REQUIRE(mb15a02_valid(2560, 37074, false));
    REQUIRE_FALSE(mb15a02_valid(20000, 37074, false)); // R over 14 bits
    REQUIRE_FALSE(mb15a02_valid(2560, 300000, false)); // B over 11 bits
    REQUIRE_FALSE(mb15a02_valid(2560, 127, false));    // B < A
}

TEST_CASE("Routing: the stock registers bit for bit", "[id5100][sub]")
{
    std::mt19937 rng(5100);
    for (int k = 0; k < 200; k++) {
        SubRegs s;
        // random 0x18-0x1B images through the driver's own setters
        s.setDvPath(rng() & 1);
        s.setMicMuteBit(rng() & 1);
        s.setToneFilter(rng() & 1);
        s.setSquelchOpen(Band::A, rng() & 1);
        s.setSquelchOpen(Band::B, rng() & 1);
        s.setDspAudio(Band::A, rng() & 1);
        s.setDspAudio(Band::B, rng() & 1);
        s.setAudio(Band::A, rng() & 1);
        s.setAudio(Band::B, rng() & 1);
        s.setTrim(rng() & 0xFF, rng() & 0xFF);

        Synth sy;
        Routing ro;
        uint8_t refc[2];
        rfPlanFromRegs(s, sy, ro, refc);
        rf_Routing rr;
        static_assert(sizeof(rr) == sizeof(ro), "same layout");
        std::memcpy(&rr, &ro, sizeof(rr));
        uint8_t regs[4];
        subRf_routingRegs(&rr, regs);
        for (int i = 0; i < 4; i++)
            REQUIRE(regs[i] == s.reg(0x18 + i));
        REQUIRE(refc[0] == s.reg(0x1C));
        REQUIRE(refc[1] == s.reg(0x1D));
    }
}

// ---- The pruned schema is a subset of peer.proto ---------------------------

namespace
{

struct Field {
    unsigned tag;
    const char *label, *type, *name;
};

#define ROW(a, alloc, label, type, name, tag) { tag, #label, #type, #name },

template <size_t N, size_t M>
void subset(const char *msg, const Field (&sub)[N], const Field (&full)[M])
{
    for (const Field &f : sub) {
        CAPTURE(msg, f.name, f.tag);
        bool found = false;
        for (const Field &g : full) {
            if (g.tag != f.tag)
                continue;
            found = true;
            REQUIRE(std::strcmp(f.label, g.label) == 0);
            REQUIRE(std::strcmp(f.type, g.type) == 0);
            REQUIRE(std::strcmp(f.name, g.name) == 0);
        }
        REQUIRE(found);
    }
}

#define SUBSET(m)                                                \
    do {                                                         \
        static const Field s[] = { rf_##m##_FIELDLIST(ROW, 0) }; \
        static const Field f[] = { m##_FIELDLIST(ROW, 0) };      \
        subset(#m, s, f);                                        \
    } while (0)

} // namespace

TEST_CASE("sub_peer.proto is a subset of peer.proto", "[id5100][sub][peer]")
{
    SUBSET(Hello);
    SUBSET(HelloAck);
    SUBSET(Pong);
    SUBSET(LinkMsg);
    SUBSET(Synth);
    SUBSET(Routing);
    SUBSET(Versions);
    SUBSET(StateMsg);
    SUBSET(Values);

    static_assert(int(rf_Role_ROLE_RF) == int(Role_ROLE_RF), "Role");
    static_assert(int(rf_Role_ROLE_UI) == int(Role_ROLE_UI), "Role");
    static_assert(int(rf_Role_ROLE_RADIO) == int(Role_ROLE_RADIO), "Role");
    static_assert(int(rf_StateKind_STATE_FULL) == int(StateKind_STATE_FULL),
                  "Kind");
    static_assert(int(rf_StateKind_STATE_DELTA) == int(StateKind_STATE_DELTA),
                  "Kind");
    static_assert(int(rf_StateKind_STATE_SYNC_REQ)
                      == int(StateKind_STATE_SYNC_REQ),
                  "Kind");
    STATIC_REQUIRE(sizeof(rf_Hello().firmware) == sizeof(Hello().firmware));
    // Synth and Routing whole, so the SUB's structures are the main's
    STATIC_REQUIRE(sizeof(rf_Synth) == sizeof(Synth));
    STATIC_REQUIRE(sizeof(rf_Routing) == sizeof(Routing));
}

// ---- The C frame codec decodes as FrameCodec ------------------------------

TEST_CASE("frame_codec, the C twin of FrameCodec", "[rtxlink][sub]")
{
    constexpr size_t MAXP = 96;
    std::mt19937 rng(42);
    std::vector<uint8_t> stream;

    for (int k = 0; k < 400; k++) {
        uint8_t payload[MAXP + 8];
        size_t len = rng() % (MAXP + 4);
        for (size_t i = 0; i < len; i++)
            payload[i] = rng() & 0xFF;
        uint8_t rx[FRAME_CODEC_SIZE(MAXP + 8)], tx[FRAME_CODEC_SIZE(MAXP + 8)];
        struct frameCodec enc;
        frameCodec_init(&enc, rx, tx, MAXP + 8);
        size_t n = frameCodec_encode(&enc, rng() & 0x3F, payload, len);
        std::vector<uint8_t> f(tx, tx + n);
        switch (rng() % 6) {
            case 0: // a flipped bit
                f[rng() % f.size()] ^= 1u << (rng() % 8);
                break;
            case 1: // cut short
                f.resize(rng() % f.size());
                break;
            case 2: // padding, as the SUB line's
                f.insert(f.end(), rng() % 40, 0x00);
                break;
            default:
                break;
        }
        stream.insert(stream.end(), f.begin(), f.end());
    }

    uint8_t crx[FRAME_CODEC_SIZE(MAXP)], ctx[FRAME_CODEC_SIZE(MAXP)];
    uint8_t prx[FRAME_CODEC_SIZE(MAXP)], ptx[FRAME_CODEC_SIZE(MAXP)];
    struct frameCodec c;
    frameCodec_init(&c, crx, ctx, MAXP);
    rtxlink::FrameCodec p(prx, ptx, MAXP);
    std::vector<std::vector<uint8_t>> a, b;
    uint32_t t = 0;

    for (uint8_t byte : stream) {
        t += (rng() % 1000 == 0) ? 600 : 1; // now and then past the timeout
        if (frameCodec_push(&c, byte, t)) {
            do {
                std::vector<uint8_t> v(1, frameCodec_port(&c));
                const uint8_t *pl = frameCodec_payload(&c);
                v.insert(v.end(), pl, pl + frameCodec_payloadSize(&c));
                a.push_back(v);
            } while (frameCodec_next(&c, t));
        }
        if (p.push(byte, t)) {
            do {
                std::vector<uint8_t> v(1, p.port());
                v.insert(v.end(), p.payload(), p.payload() + p.payloadSize());
                b.push_back(v);
            } while (p.next(t));
        }
    }

    REQUIRE(a.size() > 100);
    REQUIRE(a == b);
    REQUIRE(frameCodec_dropped(&c) == p.dropped());

    // and the encodings are the same bytes
    uint8_t payload[10] = { 1, 2, 3, 0, 0xFF, 9, 8, 7, 6, 5 };
    size_t n1 = frameCodec_encode(&c, 0x11, payload, sizeof(payload));
    size_t n2 = p.encode(0x11, payload, sizeof(payload));
    REQUIRE(n1 == n2);
    REQUIRE(std::memcmp(ctx, p.encoded(), n1) == 0);
}

// ---- The main and the SUB over a simulated SUB line ------------------------

namespace
{

/** The SUB, as the firmware's main loop and burst interrupt run it. */
struct Sub {
    struct subLine line;
    struct rfNode node;
    struct subSynth synth;
    struct subRfOut out;
    struct subTx tx;
    bool haveSynth = false;
    uint8_t pllFault = 0;
    bool alive = true;  // answers bursts (SCACK)
    bool sctxs = false; // the key line
    uint8_t rails = 0;
    uint32_t now = 0;
    int loaders = 0;
    uint32_t r[2] = { 0, 0 }, n[2] = { 0, 0 };
    uint8_t regs[4] = { 0, 0, 0, 0 };
    uint8_t refc[2] = { 0, 0 };
};

Sub *sub;

bool lineWrite(void *, const uint8_t *buf, size_t len)
{
    return subLine_write(&sub->line, buf, len);
}

void rfApply(void *, const rf_Synth *s, const rf_Routing *r,
             const uint8_t refc[2])
{
    subSynth_fromMsg(s, &sub->synth);
    sub->haveSynth = true;
    sub->pllFault = subRf_apply(&sub->out, &sub->synth, r, refc);
}

void loader(void *)
{
    sub->loaders++;
}

const rfNodeOps ops = { lineWrite, rfApply, loader, nullptr, "test SUB" };

void subStep()
{
    Sub &s = *sub;
    s.rails = subTx_update(&s.tx, s.haveSynth ? &s.synth : nullptr, s.sctxs,
                           rfNode_silence(&s.node, s.now));
    rfNode_setStatus(&s.node, s.rails, s.tx.fault | s.pllFault, s.sctxs);
    rfNode_task(&s.node, s.now);
    if (subLine_stale(&s.line))
        subLine_offer(&s.line);
}

bool wireBurst(const uint8_t *tx, uint8_t *rx, size_t n)
{
    Sub &s = *sub;
    if (!s.alive)
        return false;
    // SCTRG falls: the block offered goes, the main's bytes come in
    std::memcpy(rx, subLine_arm(&s.line), n);
    std::memcpy(s.line.rx, tx, n);
    // SCTRG rises: the loop takes the block, then offers the next
    if (subLine_isLoaderFrame(s.line.rx, n))
        s.loaders++;
    subLine_done(&s.line, n, false);
    rfNode_rx(&s.node, s.line.rx, n, s.now);
    subStep();
    return true;
}

bool wireAttention()
{
    return sub->alive && subLine_attention(&sub->line);
}

} // namespace

void board_pllWord(uint8_t pll, uint32_t word, uint8_t bits)
{
    if (bits == MB15A02_R_BITS)
        sub->r[pll] = word;
    else
        sub->n[pll] = word;
}

void board_pllLatch(uint8_t)
{
}

void board_routing(const uint8_t regs[4])
{
    std::memcpy(sub->regs, regs, 4);
}

void board_refc(const uint8_t refc[2])
{
    std::memcpy(sub->refc, refc, 2);
}

void board_rails(uint8_t)
{
}

TEST_CASE("SUB line: main and peer SUB", "[id5100][sub][peer]")
{
    Sub s;
    sub = &s;
    subLine_init(&s.line);
    rfNode_init(&s.node, &ops, 0);
    std::memset(&s.out, 0, sizeof(s.out));
    std::memset(&s.tx, 0, sizeof(s.tx));
    subStep();

    // The identity probe: a peer SUB holds SCRXD low from the start
    REQUIRE(wireAttention());

    SubLine line({ wireBurst, wireAttention });
    SubPeer peer(line.dev(), 0x5100);
    long long now = 0;
    auto run = [&](int ms) {
        for (int i = 0; i < ms; i++) {
            now++;
            s.now = static_cast<uint32_t>(now);
            subStep();
            line.poll(8);
            peer.task(now);
            line.poll(8);
        }
    };

    SubRegs regs;
    regs.setRx(Band::A, 146520000);
    regs.setRx(Band::B, 446000000);
    regs.setTrim(0x81, 0x7E);
    peer.setPlan(regs);
    run(20);

    REQUIRE(peer.linkUp());
    REQUIRE(rfNode_linkUp(&s.node));
    REQUIRE(rfNode_synced(&s.node));
    REQUIRE(peer.applied() == peer.version());
    char fw[25];
    peer.firmware(fw, sizeof(fw));
    REQUIRE(std::string(fw) == "test SUB");

    auto pinsMatch = [&]() {
        uint8_t r[0x1F];
        regsOf(regs, r);
        stock::Words w = stock::words(r);
        for (int i = 0; i < 2; i++) {
            REQUIRE(s.r[i] == w.r[i]);
            REQUIRE(s.n[i] == w.n[i]);
            REQUIRE(s.regs[i] == regs.reg(0x18 + i));
            REQUIRE(s.regs[i + 2] == regs.reg(0x1A + i));
        }
        REQUIRE(s.refc[0] == regs.reg(0x1C));
        REQUIRE(s.refc[1] == regs.reg(0x1D));
    };
    pinsMatch();

    SECTION("a tune is a delta, rf_applied follows")
    {
        const uint32_t v0 = peer.applied();
        regs.setRx(Band::A, 145500000);
        regs.setSquelchOpen(Band::A, true);
        peer.setPlan(regs);
        REQUIRE(peer.version() == v0 + 1);
        run(10);
        REQUIRE(peer.applied() == v0 + 1);
        pinsMatch();

        // the same plan again changes nothing
        peer.setPlan(regs);
        REQUIRE(peer.version() == v0 + 1);
    }

    SECTION("TX: the gate's truth table")
    {
        regs.setTx(146520000);
        regs.setTxMode(true);
        peer.setPlan(regs);
        run(10);
        pinsMatch();
        REQUIRE(s.rails == 0); // no key yet

        s.sctxs = true;
        run(30);
        REQUIRE(s.rails == 1);
        REQUIRE(peer.rails() == 1);

        // moved to the UHF PA while keyed: off until the unkey
        regs.setTx(446000000);
        peer.setPlan(regs);
        run(10);
        REQUIRE(s.rails == 0);
        s.sctxs = false;
        run(10);
        s.sctxs = true;
        run(30);
        REQUIRE(s.rails == 2);
        REQUIRE(peer.rails() == 2);

        // TX permit off: no rails, no fault
        s.sctxs = false;
        regs.setTxMode(false);
        peer.setPlan(regs);
        run(10);
        s.sctxs = true;
        run(10);
        REQUIRE(s.rails == 0);
        REQUIRE(s.tx.fault == 0);

        // outside the allow-list: refused
        s.sctxs = false;
        regs.setTx(222000000);
        regs.setTxMode(true);
        peer.setPlan(regs);
        run(10);
        s.sctxs = true;
        run(30);
        REQUIRE(s.rails == 0);
        REQUIRE((peer.fault() & RF_FAULT_TX_PLAN) != 0);
    }

    SECTION("TX: rails drop when the link goes silent")
    {
        regs.setTx(146520000);
        regs.setTxMode(true);
        peer.setPlan(regs);
        s.sctxs = true;
        run(30);
        REQUIRE(s.rails == 1);

        // the main stops clocking: no frames for the SUB
        for (int i = 0; i < 600; i++) {
            s.now++;
            subStep();
        }
        REQUIRE(s.rails == 0);
        REQUIRE((s.tx.fault & RF_FAULT_TX_LINK) != 0);
        run(30); // the link back: still off until the unkey
        REQUIRE(s.rails == 0);
        s.sctxs = false;
        run(5);
        s.sctxs = true;
        run(30);
        REQUIRE(s.rails == 1);
    }

    SECTION("the SUB restarts: hello, groups again")
    {
        subLine_init(&s.line);
        rfNode_init(&s.node, &ops, s.now);
        std::memset(&s.out, 0, sizeof(s.out));
        std::memset(s.r, 0, sizeof(s.r));
        run(50);
        REQUIRE(rfNode_synced(&s.node));
        pinsMatch();
    }

    SECTION("the main restarts: the SUB takes the groups again")
    {
        SubLine line2({ wireBurst, wireAttention });
        SubPeer peer2(line2.dev(), 0x5101);
        peer2.setPlan(regs);
        for (int i = 0; i < 1500; i++) {
            now++;
            s.now = static_cast<uint32_t>(now);
            subStep();
            line2.poll(8);
            peer2.task(now);
            line2.poll(8);
        }
        REQUIRE(peer2.linkUp());
        REQUIRE(peer2.applied() == peer2.version());
    }

    SECTION("a SUB that does not answer: nothing moves")
    {
        s.alive = false;
        const uint8_t b = 0x00;
        REQUIRE(chardev_write(line.dev(), &b, 1) == 1);
        REQUIRE(line.poll(4) == 1);
        REQUIRE(line.failed() == 1);
        REQUIRE(line.bursts() > 0);
    }

    SECTION("loader: port 0x20 and the stock FB 02 FE")
    {
        uint8_t buf[FRAME_CODEC_SIZE(0)], rxb[FRAME_CODEC_SIZE(0)];
        struct frameCodec c;
        frameCodec_init(&c, rxb, buf, 0);
        size_t n = frameCodec_encode(&c, RF_PORT_LOADER, nullptr, 0);
        REQUIRE(chardev_write(line.dev(), buf, n) == (ssize_t)n);
        run(3);
        REQUIRE(s.loaders == 1);

        const uint8_t stockFrame[3] = { 0xFB, 0x02, 0xFE };
        REQUIRE(subLine_isLoaderFrame(stockFrame, 3));
        uint8_t padded[SUB_LINE_BURST] = { 0xFB, 0x02, 0xFE };
        REQUIRE(subLine_isLoaderFrame(padded, sizeof(padded)));
        const uint8_t ping[3] = { 0xFB, 0x01, 0xFE };
        REQUIRE_FALSE(subLine_isLoaderFrame(ping, 3));
        padded[10] = 0x01;
        REQUIRE_FALSE(subLine_isLoaderFrame(padded, sizeof(padded)));
    }
}

TEST_CASE("SUB line: blocks", "[id5100][sub]")
{
    struct subLine l;
    subLine_init(&l);
    uint8_t data[40];
    for (int i = 0; i < 40; i++)
        data[i] = static_cast<uint8_t>(i + 1);
    REQUIRE(subLine_write(&l, data, 40));
    subLine_offer(&l);
    const uint8_t *b = subLine_arm(&l);
    REQUIRE(b[0] == 1);
    REQUIRE(b[31] == 32);

    // a short burst: nothing leaves the queue, the same bytes go again
    REQUIRE_FALSE(subLine_done(&l, 10, false));
    subLine_offer(&l);
    b = subLine_arm(&l);
    REQUIRE(b[0] == 1);
    REQUIRE(subLine_done(&l, SUB_LINE_BURST, false));
    subLine_offer(&l);
    b = subLine_arm(&l);
    REQUIRE(b[0] == 33);
    REQUIRE(b[7] == 40);
    REQUIRE(b[8] == 0);
    REQUIRE(subLine_done(&l, SUB_LINE_BURST, false));
    REQUIRE_FALSE(subLine_attention(&l));

    // all or nothing
    uint8_t big[SUB_LINE_QUEUE + 1] = {};
    REQUIRE_FALSE(subLine_write(&l, big, sizeof(big)));
    REQUIRE(subLine_write(&l, big, SUB_LINE_QUEUE));
    REQUIRE_FALSE(subLine_write(&l, big, 1));
}

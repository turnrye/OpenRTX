/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <algorithm>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include "platform/targets/ID5100_main/sub_update.h"
#include "platform/targets/ID5100_main/sub_flasher_blob.h"

// Icom's SUB boot block loader (0x160A, handshake 0x13EA), as far as the
// main unit sees it, with the SUB's flash; then, once it jumps to what it
// downloaded, a model of OpenRTX's RAM flasher (sub_flasher.c) if that is
// what was downloaded. Byte for byte as the loader takes and answers them,
// read from its code (no Icom bytes here: the boot block's area is a
// pattern). It records what a real SUB would do silently and must never be
// asked: a program below 0x4000, a program over bits not erased, Icom's
// compare (08) frame, a byte sent while the SUB is waiting to send (the
// loader drops it, 0x11C2), and the order pages are written in.
namespace
{

constexpr uint32_t FLASH = 0x18000;
constexpr uint32_t APP = 0x4000;
const char SIG[] = "Icom Inc"; // 9 bytes with the NUL

enum class Mode { App, Loader, Flasher, Hung };

class FakeSub
{
public:
    std::vector<uint8_t> flash;
    std::vector<uint8_t> bootBlock; // what 0x0000-0x3FFF held at the start
    std::deque<uint8_t> out;        // bytes the SUB offers the main
    std::vector<uint8_t> fromMain;  // every byte the main sent
    std::vector<uint32_t> pagesWritten;
    std::vector<std::string> violations;
    Mode mode = Mode::App;

    // Loader state (0x13EA's locals)
    std::string window;
    bool synced = false;
    unsigned state = 0;
    uint8_t key = 0, code = 0, counter = 0, lenHi = 0;
    unsigned verLen = 0;
    std::vector<uint8_t> ram;
    size_t ramLen = 0;
    std::string tag = "CTCSS AGC"; // the boot block's generation tag

    // Flasher state
    std::vector<uint8_t> cmd;
    unsigned commands = 0;

    // Faults
    unsigned dropAfterPages = 0; // stop answering after n programs (cut)
    bool eraseFails = false;
    int corruptPage = -1;        // program this page with a bit flipped
    unsigned garbleReply = 0;    // garble the nth reply's CRC
    unsigned replies = 0;

    FakeSub() : flash(FLASH, 0xFF)
    {
        for (uint32_t i = 0; i < APP; i++)
            flash[i] = static_cast<uint8_t>(i * 7 + 3);
        // An old application, signed
        for (uint32_t i = APP; i < APP + 0x1800; i++)
            flash[i] = static_cast<uint8_t>(i * 13 + 1);
        std::memcpy(&flash[0x17FF0], SIG, 9);
        flash[0x17FFC] = 0;
        flash[0x17FFD] = 0;
        flash[0x17FFE] = 0x40;
        flash[0x17FFF] = 0;
        bootBlock.assign(flash.begin(), flash.begin() + APP);
    }

    bool signedApp() const
    {
        return std::memcmp(&flash[0x17FF0], SIG, 9) == 0;
    }

    /** SCRES: the boot block's reset path (0x106A, 0x110E). */
    void reset()
    {
        out.clear();
        window.clear();
        synced = false;
        state = 0;
        cmd.clear();
        mode = signedApp() ? Mode::App : Mode::Loader;
    }

    /** The application took FB 02 FE (0x47D8). */
    void enterLoader()
    {
        REQUIRE(mode == Mode::App);
        reset();
        mode = Mode::Loader;
    }

    void say(const std::string &s)
    {
        for (char c : s)
            out.push_back(static_cast<uint8_t>(c));
    }

    void refuse()
    {
        out.push_back(0xFF);
        say("ERROR");
        mode = Mode::Hung;
    }

    void put(uint8_t b)
    {
        fromMain.push_back(b);
        if (!out.empty()) {
            // 0x11B0: the SUB is asking for the bus; a byte the main sends
            // now is received and dropped
            violations.push_back("byte sent while the SUB had a reply");
            return;
        }
        switch (mode) {
            case Mode::Loader:
                loaderByte(b);
                break;
            case Mode::Flasher:
                flasherByte(b);
                break;
            default:
                break;
        }
    }

    int get(uint8_t *b)
    {
        if (out.empty())
            return -EAGAIN;
        *b = out.front();
        out.pop_front();
        return 0;
    }

    void loaderByte(uint8_t b)
    {
        if (!synced) {
            window.push_back(static_cast<char>(b));
            if (window.size() > 9)
                window.erase(0, 1);
            if (window == "ICOM3484S") {
                synced = true;
                state = 0;
                out.push_back(0x55);
            }
            return;
        }

        switch (state) {
            case 0: // 00 echoed; anything else ignored
                if (b == 0) {
                    out.push_back(0);
                    state = 1;
                }
                break;
            case 1:
                key = b;
                out.push_back(static_cast<uint8_t>(~b));
                state = 2;
                break;
            case 2: // 0x12DE: 'c' passes, else the boot block's own tag
                code = b;
                key ^= b;
                counter = 0x54;
                if ((b != 0x63) && !((b == 0x1E) && (tag == "CTCSS AGC"))
                    && !((b == 0x28) && (tag == "MSK TRAIN"))) {
                    refuse();
                    return;
                }
                out.push_back(0xAA);
                verLen = 0;
                state = 3;
                break;
            case 3: // eight bytes; the downgrade check only without 'c'
                if (++verLen < 8)
                    break;
                out.push_back(0xAA);
                state = 4;
                break;
            case 4:
                lenHi = b;
                state = 5;
                break;
            case 5:
                ramLen = (static_cast<size_t>(lenHi) << 8) | b;
                out.push_back(lenHi);
                out.push_back(b);
                ram.clear();
                state = 6;
                break;
            case 6: { // 0x13C6: b ^ (prev + counter), prev the plain byte
                const uint8_t plain = b ^ static_cast<uint8_t>(key + counter);
                key = plain;
                counter++;
                ram.push_back(plain);
                if (ram.size() >= ramLen)
                    downloaded();
                break;
            }
        }
    }

    void downloaded()
    {
        if (ramLen > 0x500)
            violations.push_back("download over the erase table");
        // 0x1784: erase the flag-0 blocks, 0x4000-0x17FFF
        if (eraseFails) {
            refuse();
            return;
        }
        std::fill(flash.begin() + APP, flash.end(), 0xFF);
        out.push_back(0xAA);
        // jsr 0xFFE0FC: ours, or nothing this model can run
        const bool ours =
            (ram.size() == SUB_FLASHER_LEN)
            && (std::memcmp(ram.data(), subFlasherBlob, SUB_FLASHER_LEN) == 0);
        mode = ours ? Mode::Flasher : Mode::Hung;
        cmd.clear();
    }

    static uint16_t crc16(const uint8_t *p, size_t n)
    {
        return subUpd_crc16(0xFFFF, p, n);
    }

    void reply(uint8_t op, uint8_t status, const std::vector<uint8_t> &data)
    {
        std::vector<uint8_t> r = { op, status };
        r.insert(r.end(), data.begin(), data.end());
        uint16_t c = crc16(r.data(), r.size());
        if (++replies == garbleReply)
            c ^= 0x0101;
        out.push_back(SUBF_REPLY);
        for (uint8_t x : r)
            out.push_back(x);
        out.push_back(static_cast<uint8_t>(c >> 8));
        out.push_back(static_cast<uint8_t>(c));
    }

    void flasherByte(uint8_t b)
    {
        if (cmd.empty() && (b != SUBF_CMD))
            return;
        cmd.push_back(b);
        if (cmd.size() < 2)
            return;
        // Icom's flasher frames are FE FE <cmd>: never ours, never 08
        if (cmd[1] == 0x08)
            violations.push_back("an 08 compare command");
        size_t args;
        switch (cmd[1]) {
            case SUBF_OP_HELLO:
                args = 0;
                break;
            case SUBF_OP_PROGRAM:
                args = 3 + SUBF_PAGE;
                break;
            case SUBF_OP_CRC:
                args = 6;
                break;
            default:
                reply(cmd[1], SUBF_ERR_OP, {});
                cmd.clear();
                return;
        }
        if (cmd.size() < 2 + args + 2)
            return;

        std::vector<uint8_t> c(cmd.begin() + 1, cmd.end());
        cmd.clear();
        if (crc16(c.data(), c.size()) != 0) {
            reply(c[0], SUBF_ERR_CRC, {});
            return;
        }
        if ((dropAfterPages != 0) && (pagesWritten.size() >= dropAfterPages))
            return; // the power went
        commands++;
        c.resize(std::max<size_t>(c.size(), 7));
        const uint32_t a = (uint32_t(c[1]) << 16) | (uint32_t(c[2]) << 8)
                         | c[3];
        if (c[0] == SUBF_OP_HELLO) {
            reply(c[0], SUBF_OK, { 'O', 'R', 'T', 'X', SUBF_PROTO_VERSION, 0 });
        } else if (c[0] == SUBF_OP_PROGRAM) {
            reply(c[0], program(a, &c[4]), {});
        } else {
            const uint32_t end = (uint32_t(c[4]) << 16) | (uint32_t(c[5]) << 8)
                               | c[6];
            if ((a >= end) || (end > FLASH)) {
                reply(c[0], SUBF_ERR_ADDR, {});
                return;
            }
            const uint32_t crc = subUpd_crc32(0, &flash[a], end - a);
            reply(c[0], SUBF_OK,
                  { uint8_t(crc >> 24), uint8_t(crc >> 16), uint8_t(crc >> 8),
                    uint8_t(crc) });
        }
    }

    uint8_t program(uint32_t a, const uint8_t *d)
    {
        if (a < APP)
            violations.push_back("a program below 0x4000");
        if ((a < APP) || (a >= FLASH) || (a % SUBF_PAGE))
            return SUBF_ERR_ADDR;
        for (uint32_t i = 0; i < SUBF_PAGE; i++)
            if (flash[a + i] != 0xFF)
                return SUBF_ERR_BLANK;
        for (uint32_t i = 0; i < SUBF_PAGE; i++)
            flash[a + i] = d[i];
        if (int(pagesWritten.size()) == corruptPage)
            flash[a + 17] ^= 0x10; // read back right, wrong in the CRC
        pagesWritten.push_back(a);
        return SUBF_OK;
    }
};

struct Link {
    FakeSub *sub;
    uint32_t now = 0;
};

int linkPut(void *ctx, uint8_t b)
{
    static_cast<Link *>(ctx)->sub->put(b);
    return 0;
}

int linkGet(void *ctx, uint8_t *b)
{
    return static_cast<Link *>(ctx)->sub->get(b);
}

uint32_t linkMs(void *ctx)
{
    return static_cast<Link *>(ctx)->now++; // each look at the clock: 1 ms
}

/** An application image for the area, signed. */
std::vector<uint8_t> appImage(uint32_t used = 0x1600)
{
    std::vector<uint8_t> img(SUBUPD_APP_LEN, 0xFF);
    img[0] = 0;
    img[1] = 0;
    img[2] = 0x41;
    img[3] = 0xD6; // reset vector
    for (uint32_t i = 4; i < used; i++)
        img[i] = static_cast<uint8_t>((i * 31) ^ (i >> 8));
    // and something further up, past a gap of erased pages
    for (uint32_t i = 0x9000; i < 0x9140; i++)
        img[i] = static_cast<uint8_t>(i);
    std::memcpy(&img[0x17FF0 - APP], SIG, 9);
    img[0x17FFC - APP] = 0;
    img[0x17FFD - APP] = 0;
    img[0x17FFE - APP] = 0x40;
    img[0x17FFF - APP] = 0;
    return img;
}

struct Session {
    FakeSub sub;
    Link link{ &sub };
    subUpdIo io{ linkPut, linkGet, linkMs, &link };
    subUpd u;

    int begin(uint32_t crc)
    {
        sub.enterLoader();
        subUpd_open(&u, crc);
        int ret = subUpd_upload(&u, &io, subFlasherBlob, SUB_FLASHER_LEN);
        if (ret != 0)
            return ret;
        return waitStep();
    }

    int waitStep()
    {
        int ret;
        while ((ret = subUpd_poll(&u, &io)) == 1)
            ;
        return ret;
    }

    /** The image as the PC sends it: 64-byte lines, erased ones skipped. */
    int send(const std::vector<uint8_t> &img)
    {
        for (uint32_t off = 0; off < img.size(); off += 64) {
            bool blank = true;
            for (uint32_t i = 0; i < 64; i++)
                blank = blank && (img[off + i] == 0xFF);
            if (blank)
                continue;
            const int ret = subUpd_write(&u, &io, APP + off, &img[off], 64);
            if (ret != 0)
                return ret;
        }
        return 0;
    }

    int finish()
    {
        int ret = subUpd_finish(&u, &io);
        if (ret != 0)
            return ret;
        while (u.state == SUBUPD_CHECKBODY || u.state == SUBUPD_CHECKALL) {
            ret = waitStep();
            if (ret != 0)
                return ret;
        }
        return 0;
    }

    void noHarm()
    {
        CHECK(sub.violations.empty());
        for (const auto &v : sub.violations)
            INFO(v);
        CHECK(std::memcmp(sub.flash.data(), sub.bootBlock.data(), APP) == 0);
        // Never Icom's flasher frame start with an 08 after it
        for (size_t i = 0; i + 2 < sub.fromMain.size(); i++)
            CHECK(!((sub.fromMain[i] == 0xFE) && (sub.fromMain[i + 1] == 0xFE)
                    && (sub.fromMain[i + 2] == 0x08)));
    }
};

uint32_t crcOf(const std::vector<uint8_t> &img)
{
    return subUpd_crc32(0, img.data(), img.size());
}

} // namespace

TEST_CASE("The flasher fits where the loader puts it", "[sub_update]")
{
    REQUIRE(SUB_FLASHER_LEN <= SUBF_MAX_SIZE);
    REQUIRE(subUpd_crc32(0, subFlasherBlob, SUB_FLASHER_LEN)
            == SUB_FLASHER_CRC32);
    // It starts by masking interrupts (orc #0x80,ccr) and taking a stack
    REQUIRE(subFlasherBlob[0] == 0x04);
    REQUIRE(subFlasherBlob[1] == 0x80);
}

TEST_CASE("The scramble is the loader's autokey", "[sub_update]")
{
    std::vector<uint8_t> in(300), out(300);
    for (size_t i = 0; i < in.size(); i++)
        in[i] = static_cast<uint8_t>(i * 37 + 11);
    subUpd_scramble(0x5A, 0x63, in.data(), out.data(), in.size());

    // The loader's side (0x13C6), written from its code
    uint8_t prev = 0x5A ^ 0x63, counter = 0x54;
    for (size_t i = 0; i < in.size(); i++) {
        const uint8_t plain = out[i] ^ static_cast<uint8_t>(prev + counter);
        REQUIRE(plain == in[i]);
        prev = plain;
        counter++;
    }
}

TEST_CASE("A whole application goes in, the signature last", "[sub_update]")
{
    Session s;
    const auto img = appImage();
    REQUIRE(subUpd_checkImage(img.data(), img.size()) == 0);
    REQUIRE(s.begin(crcOf(img)) == 0);
    REQUIRE(s.u.state == SUBUPD_WRITING);
    REQUIRE(std::memcmp(s.u.hello, "ORTX", 4) == 0);
    REQUIRE(s.send(img) == 0);
    REQUIRE(s.finish() == 0);
    REQUIRE(s.u.state == SUBUPD_DONE);

    CHECK(std::memcmp(&s.sub.flash[APP], img.data(), img.size()) == 0);
    REQUIRE(!s.sub.pagesWritten.empty());
    CHECK(s.sub.pagesWritten.back() == SUBUPD_SIG_PAGE);
    for (size_t i = 1; i < s.sub.pagesWritten.size(); i++)
        CHECK(s.sub.pagesWritten[i] > s.sub.pagesWritten[i - 1]);
    // Erased pages are left alone
    CHECK(s.sub.pagesWritten.size() == (0x1600 + 0xFF) / 0x100 + 2 + 1);
    s.noHarm();

    s.sub.reset();
    CHECK(s.sub.mode == Mode::App);
}

TEST_CASE("Lines may come in any length, with gaps", "[sub_update]")
{
    Session s;
    const auto img = appImage(0x2345);
    REQUIRE(s.begin(crcOf(img)) == 0);
    uint32_t off = 0;
    size_t n = 1;
    while (off < img.size()) {
        const size_t len = std::min<size_t>(n, img.size() - off);
        bool blank = true;
        for (size_t i = 0; i < len; i++)
            blank = blank && img[off + i] == 0xFF;
        if (!blank)
            REQUIRE(subUpd_write(&s.u, &s.io, APP + off, &img[off], len) == 0);
        off += len;
        n = (n * 7) % 61 + 1;
    }
    REQUIRE(s.finish() == 0);
    CHECK(std::memcmp(&s.sub.flash[APP], img.data(), img.size()) == 0);
    s.noHarm();
}

TEST_CASE("Nothing below 0x4000, nothing twice, nothing past the area",
          "[sub_update]")
{
    Session s;
    const auto img = appImage();
    REQUIRE(s.begin(crcOf(img)) == 0);
    const size_t before = s.sub.fromMain.size();
    uint8_t d[64];
    std::memset(d, 0x12, sizeof(d));
    CHECK(subUpd_write(&s.u, &s.io, 0x3FC0, d, sizeof(d)) == -EINVAL);
    CHECK(subUpd_write(&s.u, &s.io, 0x0000, d, sizeof(d)) == -EINVAL);
    CHECK(subUpd_write(&s.u, &s.io, 0x17FF0, d, sizeof(d)) == -EINVAL);
    CHECK(subUpd_write(&s.u, &s.io, 0x18000, d, 1) == -EINVAL);
    CHECK(s.sub.fromMain.size() == before);
    CHECK(s.u.state == SUBUPD_WRITING);

    REQUIRE(subUpd_write(&s.u, &s.io, 0x4000, &img[0], 0x200) == 0);
    CHECK(subUpd_write(&s.u, &s.io, 0x4100, d, sizeof(d)) == -EINVAL);
    CHECK(s.u.state == SUBUPD_WRITING);
    s.noHarm();
}

TEST_CASE("Only our flasher is uploaded", "[sub_update]")
{
    Session s;
    s.sub.enterLoader();
    subUpd_open(&s.u, 0);
    std::vector<uint8_t> other(subFlasherBlob,
                               subFlasherBlob + SUB_FLASHER_LEN);
    other[100] ^= 1;
    CHECK(subUpd_upload(&s.u, &s.io, other.data(), other.size()) == -EINVAL);
    CHECK(subUpd_upload(&s.u, &s.io, subFlasherBlob, 1000) == -EINVAL);
    CHECK(s.sub.fromMain.empty());
}

TEST_CASE("A wrong image CRC leaves no signature", "[sub_update]")
{
    Session s;
    const auto img = appImage();
    REQUIRE(s.begin(crcOf(img) ^ 1) == 0);
    REQUIRE(s.send(img) == 0);
    CHECK(subUpd_finish(&s.u, &s.io) == -EBADMSG);
    CHECK(s.u.state == SUBUPD_FAILED);
    CHECK(!s.sub.signedApp());
    s.noHarm();

    // A reset finds no application: the loader waits, and a new session
    // writes the image
    s.sub.reset();
    REQUIRE(s.sub.mode == Mode::Loader);
    s.sub.pagesWritten.clear();
    subUpd_open(&s.u, crcOf(img));
    REQUIRE(subUpd_upload(&s.u, &s.io, subFlasherBlob, SUB_FLASHER_LEN) == 0);
    REQUIRE(s.waitStep() == 0);
    REQUIRE(s.send(img) == 0);
    REQUIRE(s.finish() == 0);
    CHECK(s.sub.signedApp());
    s.noHarm();
}

TEST_CASE("An image without the signature is refused", "[sub_update]")
{
    auto img = appImage();
    img[0x17FF8 - APP] = 'x';
    CHECK(subUpd_checkImage(img.data(), img.size()) == -ENOEXEC);

    Session s;
    REQUIRE(s.begin(crcOf(img)) == 0);
    REQUIRE(s.send(img) == 0);
    CHECK(subUpd_finish(&s.u, &s.io) == -ENOEXEC);
    CHECK(!s.sub.signedApp());

    auto img2 = appImage();
    img2[0x17FFE - APP] = 0x50;
    CHECK(subUpd_checkImage(img2.data(), img2.size()) == -ENOEXEC);
    auto img3 = appImage();
    img3[0] = 0x00;
    img3[1] = 0x00;
    img3[2] = 0x10;
    CHECK(subUpd_checkImage(img3.data(), img3.size()) == -ENOEXEC);
    CHECK(subUpd_checkImage(img3.data(), 100) == -ENOEXEC);
}

TEST_CASE("A page that reads back wrong stops before the signature",
          "[sub_update]")
{
    Session s;
    s.sub.corruptPage = 3;
    const auto img = appImage();
    REQUIRE(s.begin(crcOf(img)) == 0);
    REQUIRE(s.send(img) == 0);
    REQUIRE(subUpd_finish(&s.u, &s.io) == 0);
    CHECK(s.waitStep() == -EFAULT);
    CHECK(s.u.state == SUBUPD_FAILED);
    CHECK(!s.sub.signedApp());
    s.noHarm();
}

TEST_CASE("A cut mid-write leaves the SUB in the loader", "[sub_update]")
{
    for (unsigned cut : { 1u, 4u, 8u }) {
        Session s;
        s.sub.dropAfterPages = cut;
        const auto img = appImage();
        REQUIRE(s.begin(crcOf(img)) == 0);
        CHECK(s.send(img) == -EIO);
        CHECK(s.u.state == SUBUPD_FAILED);
        CHECK(s.sub.pagesWritten.size() == cut);
        s.sub.reset();
        CHECK(s.sub.mode == Mode::Loader);
        s.noHarm();
    }
}

TEST_CASE("A garbled reply is settled without programming twice",
          "[sub_update]")
{
    for (unsigned n : { 1u, 3u }) { // the HELLO's, a PROGRAM's
        Session s;
        s.sub.garbleReply = n;
        const auto img = appImage();
        REQUIRE(s.begin(crcOf(img)) == 0);
        REQUIRE(s.send(img) == 0);
        REQUIRE(s.finish() == 0);
        CHECK(s.sub.signedApp());
        CHECK(std::memcmp(&s.sub.flash[APP], img.data(), img.size()) == 0);
        s.noHarm();
    }
}

TEST_CASE("The probe runs the handshake and erases nothing", "[sub_update]")
{
    Session s;
    const std::vector<uint8_t> before = s.sub.flash;
    s.sub.enterLoader();
    subUpd_open(&s.u, 0);
    REQUIRE(subUpd_probe(&s.u, &s.io) == 0);
    CHECK(s.sub.state == 6); // waiting for the program
    CHECK(s.sub.ram.empty());
    CHECK(s.sub.flash == before);
    CHECK(s.sub.out.empty());
    s.sub.reset();
    CHECK(s.sub.mode == Mode::App);
    s.noHarm();
}

TEST_CASE("The handshake says where the loader stopped", "[sub_update]")
{
    SECTION("an erase failure")
    {
        Session s;
        s.sub.eraseFails = true;
        CHECK(s.begin(0) == -EIO);
        CHECK(s.u.step == SUBUPD_STEP_ERASE);
    }
    SECTION("no loader")
    {
        Session s;
        subUpd_open(&s.u, 0);
        CHECK(subUpd_upload(&s.u, &s.io, subFlasherBlob, SUB_FLASHER_LEN)
              == -EIO);
        CHECK(s.u.step == SUBUPD_STEP_SYNC);
    }
    SECTION("'c' passes whatever the boot block's tag")
    {
        Session s;
        s.sub.tag = "P-SCAN ON";
        CHECK(s.begin(0) == 0);
        CHECK(s.u.state == SUBUPD_WRITING);
    }
    SECTION("the erase never ends")
    {
        Session s;
        s.sub.enterLoader();
        subUpd_open(&s.u, 0);
        REQUIRE(subUpd_upload(&s.u, &s.io, subFlasherBlob, SUB_FLASHER_LEN)
                == 0);
        s.sub.out.clear(); // swallow the AA
        CHECK(s.waitStep() == -ETIMEDOUT);
        CHECK(s.u.state == SUBUPD_FAILED);
    }
}

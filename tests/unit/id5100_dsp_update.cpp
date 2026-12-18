/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "platform/targets/ID5100_main/dsp_update.h"

// Icom's Image A (1.11), as far as the update relay sees it, and its boot
// flash. Byte addresses are Image A's (dsp_update.md). The model goes
// through the SPI commands Image A sends, so the tests can say which
// erases and programs an update causes, and it refuses what Image A would
// do silently but must never be asked for: a write outside 0x10000-0x3FFFF
// (Image A has no upper limit), a program over bits not erased, a chip
// erase, an erase of block 0.
namespace
{

constexpr uint32_t FLASH_SIZE = 0x80000; // EN25Q40
constexpr uint32_t BLOCK = 0x10000;

struct SpiOp {
    uint8_t cmd; // 02 page program, D8 block erase, 60 chip erase
    uint32_t addr;
};

class FakeImageA
{
public:
    std::vector<uint8_t> flash;
    std::vector<SpiOp> ops;
    std::vector<std::string> violations;
    bool synced = false;      // 0x2C1A: a hello came, or a warm start
    unsigned state = 3;       // 0x2CA8: 4 once C1 erased
    uint32_t addr = 0;        // 0x2C1C: the next page's address
    unsigned idx = 1;         // 0x2CA4
    uint8_t page[129];        // 0x2C20: type, then 128 bytes
    unsigned dropReplyAt = 0; // the nth CF goes unanswered (0: none)
    unsigned cfs = 0;

    FakeImageA() : flash(FLASH_SIZE, 0xFF)
    {
        // Image A itself, an old Image B, the marker, the factory upper half
        for (uint32_t i = 0; i < 0x1540; i++)
            flash[i] = static_cast<uint8_t>(i * 7 + 1);
        for (uint32_t i = BLOCK; i < BLOCK + 0xE328; i++)
            flash[i] = static_cast<uint8_t>(i * 13 + 5);
        std::memcpy(&flash[0x3FFFC], "ICOM", 4);
        for (uint32_t i = 0x40000; i < FLASH_SIZE; i++)
            flash[i] = static_cast<uint8_t>(i >> 3);
    }

    /** 0xF111 on a cold reset: boot Image B if the marker is there. */
    bool bootsImageB() const
    {
        return std::memcmp(&flash[0x3FFFC], "ICOM", 4) == 0;
    }

    /** A DSP reset: Image A starts over, cold. */
    void reset()
    {
        synced = false;
        state = 3;
    }

    /** Image B handed over (Icom's, or ours on C1): 0xE550, warm. */
    void warmStart()
    {
        synced = true;
        enter();
    }

    /** One frame from the MAIN; the reply bytes, empty for none. */
    std::vector<uint8_t> frame(const uint8_t *f, size_t n)
    {
        // 0xECCA: LEN 3..0xA5, the byte at LEN must be FF
        if (n < 4 || f[0] < 3 || f[0] > 0xA5 || n != f[0] + 1u
            || f[n - 1] != 0xFF)
            return {};

        const unsigned key = (f[0] << 8) | f[1];
        if (!synced) { // 0xEC1E: nothing but the sync before it
            if (key == 0x0300) {
                synced = true;
                return hello();
            }
            return {};
        }

        if (key == 0x0300)
            return hello();
        if (key == 0x04C1 && f[2] == 0x34 && f[3] == 0x84) {
            enter();
            return { 0x02, 0xC1, 0xFF };
        }
        if (key == 0x0ACF) {
            cf(&f[2]);
            if (++cfs == dropReplyAt)
                return {};
            return { 0x02, 0xCE, 0xFF };
        }
        return {}; // anything else is dropped
    }

private:
    std::vector<uint8_t> hello()
    {
        std::vector<uint8_t> r = { 0x16, 0x00 };
        for (char c : std::string("0.01-0000.00-000"))
            r.push_back(static_cast<uint8_t>(c));
        r.insert(r.end(), { 0, 0, 0, 0, 0xFF });
        return r;
    }

    void spiErase(uint32_t a)
    {
        ops.push_back({ 0xD8, a });
        if (a < BLOCK || a >= 0x40000)
            violations.push_back("erase of block " + std::to_string(a));
        for (uint32_t i = a; i < a + BLOCK; i++)
            flash[i] = 0xFF;
    }

    void spiProgram(uint32_t a, const uint8_t *d, unsigned n)
    {
        ops.push_back({ 0x02, a });
        if (a < BLOCK || a + n > 0x40000)
            violations.push_back("program at " + std::to_string(a));
        for (unsigned i = 0; i < n; i++) {
            if ((flash[a + i] & d[i]) != d[i])
                violations.push_back("program over unerased bits");
            flash[a + i] &= d[i];
        }
    }

    /** 0xE4DE: entries 3, 2, 1 of the sector table at word 0x7990. */
    void enter()
    {
        for (uint32_t a : { 0x30000u, 0x20000u, 0x10000u })
            spiErase(a);
        idx = 1;
        addr = 0x10000;
        state = 4;
    }

    /** 0xE36F and 0xE2E5: 128-byte pages, in order, the type forced to 0. */
    void cf(const uint8_t *d)
    {
        if (state != 4)
            return;
        for (int i = 0; i < 8; i++) {
            page[idx++] = d[i];
            if (idx < 129)
                continue;
            page[0] = 0;
            if (addr > 0xFFFF)
                spiProgram(addr, &page[1], 128);
            addr += 128;
            idx = 1;
        }
    }
};

/** dspUpdIo's cf onto the model: zero when it answered 02 CE FF. */
int toFake(void *ctx, const uint8_t *f, size_t n)
{
    auto *a = static_cast<FakeImageA *>(ctx);
    const std::vector<uint8_t> r = a->frame(f, n);
    if (r.size() == 3 && r[0] == 0x02 && r[1] == 0xCE && r[2] == 0xFF)
        return 0;
    return -ETIMEDOUT;
}

std::vector<uint8_t> testImage(size_t len)
{
    std::vector<uint8_t> img(len);
    for (size_t i = 0; i < len; i++)
        img[i] = static_cast<uint8_t>((i * 31) ^ (i >> 8));
    if (len >= 2) { // a boot table's signature, as Image A wants
        img[0] = 0x09;
        img[1] = 0xAA;
    }
    return img;
}

uint32_t crcOf(const std::vector<uint8_t> &v)
{
    return dspUpd_crc32(0, v.data(), v.size());
}

/** Open, then the bring-up's hello and the C1, as the console does. */
void enter(struct dspUpd &u, FakeImageA &a, const std::vector<uint8_t> &img)
{
    const uint8_t hello[] = { 0x03, 0x00, 0x01, 0xFF };
    REQUIRE(a.frame(hello, 4).size() == 0x17);
    REQUIRE(dspUpd_open(&u, img.size(), crcOf(img)) == 0);
    uint8_t c1[5];
    const size_t n = dspUpd_enterFrame(c1);
    const std::vector<uint8_t> r = a.frame(c1, n);
    REQUIRE(r == std::vector<uint8_t>({ 0x02, 0xC1, 0xFF }));
    REQUIRE(dspUpd_entered(&u) == 0);
}

/** The image in 64-byte lines, as the PC sends it. */
int writeAll(struct dspUpd &u, const struct dspUpdIo &io,
             const std::vector<uint8_t> &img, size_t upTo)
{
    for (size_t off = 0; off < upTo; off += 64) {
        const size_t n = (upTo - off < 64) ? upTo - off : 64;
        const int ret = dspUpd_write(&u, DSPUPD_BASE + off, &img[off], n, &io);
        if (ret != 0)
            return ret;
    }
    return 0;
}

int padAll(struct dspUpd &u, const struct dspUpdIo &io)
{
    int ret;
    while ((ret = dspUpd_pad(&u, &io, 64)) == 1)
        ;
    return ret;
}

/** Flash 0x10000-0x3FFFB as an update should leave it. */
std::vector<uint8_t> expectedArea(const std::vector<uint8_t> &img)
{
    std::vector<uint8_t> area(DSPUPD_MAX_IMAGE, 0xFF);
    std::copy(img.begin(), img.end(), area.begin());
    return area;
}

} // namespace

TEST_CASE("DSP update: CRC-32 is zlib's", "[id5100][dsp_update]")
{
    const uint8_t check[] = { '1', '2', '3', '4', '5', '6', '7', '8', '9' };
    REQUIRE(dspUpd_crc32(0, check, 9) == 0xCBF43926u);
    REQUIRE(dspUpd_crc32(dspUpd_crc32(0, check, 4), check + 4, 5)
            == 0xCBF43926u);
}

TEST_CASE("DSP update: an image goes in, the marker last",
          "[id5100][dsp_update]")
{
    for (size_t len : { size_t(58160), size_t(1), size_t(DSPUPD_MAX_IMAGE),
                        size_t(DSPUPD_MAX_IMAGE - 3) }) {
        FakeImageA a;
        const std::vector<uint8_t> before = a.flash;
        const std::vector<uint8_t> img = testImage(len);
        struct dspUpd u;
        const struct dspUpdIo io = { toFake, &a };

        a.warmStart(); // our Image B (or Icom's) handed over on C1
        a.ops.clear();
        REQUIRE(dspUpd_open(&u, img.size(), crcOf(img)) == 0);
        REQUIRE(dspUpd_entered(&u) == 0);
        REQUIRE(writeAll(u, io, img, img.size()) == 0);
        REQUIRE_FALSE(a.bootsImageB()); // erased from the C1 on
        REQUIRE(dspUpd_finish(&u) == 0);
        REQUIRE(padAll(u, io) == 0);
        REQUIRE(u.state == DSPUPD_DONE);
        CHECK(a.violations.empty());

        // Image A, and the half above 0x40000, untouched
        CHECK(std::equal(a.flash.begin(), a.flash.begin() + DSPUPD_BASE,
                         before.begin()));
        CHECK(std::equal(a.flash.begin() + DSPUPD_END, a.flash.end(),
                         before.begin() + DSPUPD_END));
        // The image, the fill and the marker
        const std::vector<uint8_t> area = expectedArea(img);
        CHECK(std::equal(area.begin(), area.end(),
                         a.flash.begin() + DSPUPD_BASE));
        CHECK(a.bootsImageB());
        // What the new image will report against what the MAIN computes
        CHECK(dspUpd_crc32(0, &a.flash[DSPUPD_BASE], DSPUPD_MAX_IMAGE)
              == dspUpd_areaCrc(img.size(), crcOf(img)));

        // Every page of 0x10000-0x3FFFF programmed once, in order, the
        // marker's page last; no erase in this session
        REQUIRE(a.ops.size() == (DSPUPD_END - DSPUPD_BASE) / 128);
        for (size_t i = 0; i < a.ops.size(); i++) {
            CHECK(a.ops[i].cmd == 0x02);
            CHECK(a.ops[i].addr == DSPUPD_BASE + 128 * i);
        }
    }
}

TEST_CASE("DSP update: C1 on Image A erases blocks 3, 2, 1 only",
          "[id5100][dsp_update]")
{
    FakeImageA a;
    const std::vector<uint8_t> img = testImage(4096);
    struct dspUpd u;

    // No marker: Image A cold, waiting; the bring-up's hello syncs it
    const uint8_t hello[] = { 0x03, 0x00, 0x01, 0xFF };
    REQUIRE(a.frame(hello, 4).size() == 0x17);
    enter(u, a, img);

    REQUIRE(a.ops.size() == 3);
    CHECK(a.ops[0].cmd == 0xD8);
    CHECK(a.ops[0].addr == 0x30000); // the marker's block first
    CHECK(a.ops[1].addr == 0x20000);
    CHECK(a.ops[2].addr == 0x10000);
    CHECK(a.violations.empty());
    for (const SpiOp &op : a.ops)
        CHECK(op.cmd != 0x60);
}

TEST_CASE("DSP update: refusals before anything is sent",
          "[id5100][dsp_update]")
{
    FakeImageA a;
    const struct dspUpdIo io = { toFake, &a };
    struct dspUpd u;
    uint8_t b[64] = { 0 };

    CHECK(dspUpd_open(&u, 0, 0) == -EINVAL);
    CHECK(dspUpd_open(&u, DSPUPD_MAX_IMAGE + 1, 0) == -EINVAL);
    CHECK(dspUpd_open(&u, 0x40000, 0) == -EINVAL);

    // Nothing before Image A answered the C1
    REQUIRE(dspUpd_open(&u, 100, 0) == 0);
    CHECK(dspUpd_write(&u, DSPUPD_BASE, b, 8, &io) == -EPERM);
    CHECK(dspUpd_finish(&u) == -EPERM);
    CHECK(dspUpd_pad(&u, &io, 1) == -EPERM);
    CHECK(a.cfs == 0);

    a.warmStart();
    REQUIRE(dspUpd_entered(&u) == 0);
    CHECK(dspUpd_entered(&u) == -EPERM);
    // Out of sequence, below Image B, past the image: refused, no frame
    CHECK(dspUpd_write(&u, 0x0, b, 8, &io) == -EINVAL);
    CHECK(dspUpd_write(&u, 0xFFF8, b, 8, &io) == -EINVAL);
    CHECK(dspUpd_write(&u, DSPUPD_BASE + 8, b, 8, &io) == -EINVAL);
    CHECK(dspUpd_write(&u, DSPUPD_BASE, b, 0, &io) == -EINVAL);
    REQUIRE(dspUpd_write(&u, DSPUPD_BASE, b, 64, &io) == 0);
    CHECK(dspUpd_write(&u, DSPUPD_BASE + 64, b, 37, &io) == -EINVAL);
    CHECK(dspUpd_write(&u, 0x3FFF8, b, 4, &io) == -EINVAL);
    CHECK(dspUpd_write(&u, 0x40000, b, 4, &io) == -EINVAL);
    CHECK(u.state == DSPUPD_WRITING); // refusals leave the session as it was
    CHECK(a.cfs == 8);
    CHECK(a.violations.empty());
}

TEST_CASE("DSP update: a short or wrong image gets no marker",
          "[id5100][dsp_update]")
{
    const std::vector<uint8_t> img = testImage(3000);

    SECTION("short")
    {
        FakeImageA a;
        const struct dspUpdIo io = { toFake, &a };
        struct dspUpd u;
        enter(u, a, img);
        REQUIRE(writeAll(u, io, img, 2048) == 0);
        CHECK(dspUpd_finish(&u) == -EMSGSIZE);
        CHECK(u.state == DSPUPD_FAILED);
        CHECK(dspUpd_pad(&u, &io, 1000) == -EPERM);
        CHECK_FALSE(a.bootsImageB());
    }

    SECTION("CRC")
    {
        FakeImageA a;
        const struct dspUpdIo io = { toFake, &a };
        struct dspUpd u;
        REQUIRE(dspUpd_open(&u, img.size(), crcOf(img) ^ 1) == 0);
        a.warmStart();
        REQUIRE(dspUpd_entered(&u) == 0);
        REQUIRE(writeAll(u, io, img, img.size()) == 0);
        CHECK(dspUpd_finish(&u) == -EBADMSG);
        CHECK(dspUpd_pad(&u, &io, 100000) == -EPERM);
        CHECK_FALSE(a.bootsImageB());
    }

    SECTION("aborted")
    {
        FakeImageA a;
        const struct dspUpdIo io = { toFake, &a };
        struct dspUpd u;
        enter(u, a, img);
        REQUIRE(writeAll(u, io, img, 1024) == 0);
        dspUpd_abort(&u);
        CHECK(dspUpd_write(&u, DSPUPD_BASE + 1024, &img[1024], 64, &io)
              == -EPERM);
        CHECK_FALSE(a.bootsImageB());
    }
}

TEST_CASE("DSP update: a CF without an answer stops it before the marker",
          "[id5100][dsp_update]")
{
    const std::vector<uint8_t> img = testImage(20000);

    SECTION("in the image")
    {
        FakeImageA a;
        const struct dspUpdIo io = { toFake, &a };
        struct dspUpd u;
        a.dropReplyAt = 500;
        enter(u, a, img);
        CHECK(writeAll(u, io, img, img.size()) == -EIO);
        CHECK(u.state == DSPUPD_FAILED);
        CHECK(dspUpd_finish(&u) == -EPERM);
        CHECK_FALSE(a.bootsImageB());
    }

    SECTION("in the fill")
    {
        FakeImageA a;
        const struct dspUpdIo io = { toFake, &a };
        struct dspUpd u;
        a.dropReplyAt = 20000 / 8 + 1000;
        enter(u, a, img);
        REQUIRE(writeAll(u, io, img, img.size()) == 0);
        REQUIRE(dspUpd_finish(&u) == 0);
        CHECK(padAll(u, io) == -EIO);
        CHECK(u.state == DSPUPD_FAILED);
        CHECK_FALSE(a.bootsImageB());
    }
}

TEST_CASE("DSP update: power cut part way, then the MAIN alone recovers",
          "[id5100][dsp_update]")
{
    FakeImageA a;
    const struct dspUpdIo io = { toFake, &a };
    const std::vector<uint8_t> img = testImage(58160);
    struct dspUpd u;

    a.warmStart();
    REQUIRE(dspUpd_open(&u, img.size(), crcOf(img)) == 0);
    REQUIRE(dspUpd_entered(&u) == 0);
    REQUIRE(writeAll(u, io, img, 30000) == 0);

    // The power goes: at the next start Image A finds no marker and waits
    a.reset();
    REQUIRE_FALSE(a.bootsImageB());

    // The MAIN's bring-up says hello, sees Image A's "0.01-000", sends C1
    const uint8_t hello[] = { 0x03, 0x00, 0x01, 0xFF };
    const std::vector<uint8_t> r = a.frame(hello, 4);
    REQUIRE(r.size() == 0x17);
    CHECK(std::memcmp(&r[2], "0.01-000", 8) == 0);
    a.ops.clear();
    enter(u, a, img);
    REQUIRE(writeAll(u, io, img, img.size()) == 0);
    REQUIRE(dspUpd_finish(&u) == 0);
    REQUIRE(padAll(u, io) == 0);
    CHECK(a.bootsImageB());
    CHECK(a.violations.empty());
    const std::vector<uint8_t> area = expectedArea(img);
    CHECK(std::equal(area.begin(), area.end(), a.flash.begin() + DSPUPD_BASE));
}

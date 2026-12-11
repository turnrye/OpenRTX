/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sys/mman.h>
#include <vector>

#include "core/crc.h"
#include "dmr_codec_image.h"

/*
 * The vocoder image check against the stub image scripts/dmr_vocoder_tool.py
 * makes from the made-up donor of tests/unit/dmr_vocoder_tool.py, for the C62
 * vocoder partition. The stub is code of ours, no vocoder; the image is
 * mapped where the C62 reads its partition, the address it was built for.
 */

static constexpr uintptr_t C62_PARTITION = 0x18360000;
static constexpr size_t C62_PARTITION_SIZE = 0x50000;

static std::vector<uint8_t> readAsset()
{
    std::vector<uint8_t> data;
    FILE *f = fopen(ASSET_DIR "/dmr_vocoder_stub.img", "rb");
    REQUIRE(f != nullptr);
    int c;
    while ((c = fgetc(f)) != EOF)
        data.push_back(static_cast<uint8_t>(c));
    fclose(f);
    return data;
}

/** The partition, mapped at its C62 address. */
static uint8_t *mapPartition()
{
    void *p = mmap(reinterpret_cast<void *>(C62_PARTITION), C62_PARTITION_SIZE,
                   PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    REQUIRE(p == reinterpret_cast<void *>(C62_PARTITION));
    memset(p, 0xFF, C62_PARTITION_SIZE);
    return static_cast<uint8_t *>(p);
}

static void unmapPartition(uint8_t *p)
{
    munmap(p, C62_PARTITION_SIZE);
}

TEST_CASE("CRC32 gives zlib's check value", "[crc]")
{
    const char *check = "123456789";
    REQUIRE(crc_32(check, strlen(check)) == 0xCBF43926u);
}

TEST_CASE("DMR codec image from the tool is found in place", "[dmr][codec]")
{
    const std::vector<uint8_t> asset = readAsset();
    uint8_t *part = mapPartition();
    memcpy(part, asset.data(), asset.size());

    struct dmrCodecImage img;
    REQUIRE(dmrCodecImage_check(part, C62_PARTITION_SIZE, &img) == 0);
    REQUIRE(img.length == 0x400);
    REQUIRE(strcmp(img.profile, "STUB") == 0);

    // The stub's entries are 0x10 + 4 * i into the codec, Thumb
    const uintptr_t codec = C62_PARTITION + 0x37C;
    for (size_t i = 0; i < DMR_CODEC_ENTRY_NUM; i++)
        REQUIRE(img.entries[i] == (codec + 0x10 + (4 * i)) + 1);

    SECTION("an erased partition holds no image")
    {
        memset(part, 0xFF, C62_PARTITION_SIZE);
        REQUIRE(dmrCodecImage_check(part, C62_PARTITION_SIZE, &img) == -ENOENT);
    }

    SECTION("a damaged codec is refused")
    {
        part[0x37C + 0x200] ^= 0x01;
        REQUIRE(dmrCodecImage_check(part, C62_PARTITION_SIZE, &img)
                == -EBADMSG);
    }

    SECTION("a damaged header is refused")
    {
        part[20] ^= 0x01;
        REQUIRE(dmrCodecImage_check(part, C62_PARTITION_SIZE, &img)
                == -EBADMSG);
    }

    SECTION("a partition too small for the codec is refused")
    {
        REQUIRE(dmrCodecImage_check(part, 0x37C + 0x3FF, &img) == -EBADMSG);
    }

    unmapPartition(part);
}

TEST_CASE("DMR codec image built for another address is refused",
          "[dmr][codec]")
{
    const std::vector<uint8_t> asset = readAsset();
    std::vector<uint8_t> copy(C62_PARTITION_SIZE, 0xFF);
    memcpy(copy.data(), asset.data(), asset.size());

    struct dmrCodecImage img;
    REQUIRE(dmrCodecImage_check(copy.data(), copy.size(), &img) == -EBADMSG);
}

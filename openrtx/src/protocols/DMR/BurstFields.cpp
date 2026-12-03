/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * SPDX-FileCopyrightText: Copyright 2015-2025 Jonathan Naylor G4KLX
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/BurstFields.hpp"
#include "protocols/DMR/Bits.hpp"
#include "protocols/DMR/Constants.hpp"
#include "protocols/DMR/Fec.hpp"
#include <cstring>

using namespace DMR;

/* Slot type halves, bits 98-107 and 156-165, around the sync */
static constexpr size_t SLOT_TYPE_BITS = 20;
static constexpr size_t SLOT_TYPE_START1 = 98;
static constexpr size_t SLOT_TYPE_START2 = 156;

/* EMB halves, bits 108-115 and 148-155, embedded signalling in between */
static constexpr size_t EMB_BITS = 16;
static constexpr size_t EMB_START1 = 108;
static constexpr size_t EMB_START2 = 148;
static constexpr size_t EMBEDDED_START = 116;

/* Voice payload, around the centre */
static constexpr size_t VOICE_HALF_BITS = 108;

/* Positions of the 7 TACT bits in the CACH (MMDVM DMRTX.cpp createCACH) */
static constexpr uint8_t TACT_POS[7] = { 0, 4, 8, 12, 14, 18, 22 };

/**
 * Burst position of bit i of a field split in two halves around the centre.
 */
static size_t splitPos(const size_t i, const size_t half, const size_t start1,
                       const size_t start2)
{
    return (i < half) ? (start1 + i) : (start2 + i - half);
}

static void writeField(uint8_t *burst, const uint32_t value, const size_t bits,
                       const size_t start1, const size_t start2)
{
    for (size_t i = 0; i < bits; i++) {
        const bool bit = ((value >> (bits - 1 - i)) & 1) != 0;
        setBit(burst, splitPos(i, bits / 2, start1, start2), bit);
    }
}

static uint32_t readField(const uint8_t *burst, const size_t bits,
                          const size_t start1, const size_t start2)
{
    uint32_t value = 0;

    for (size_t i = 0; i < bits; i++) {
        const size_t pos = splitPos(i, bits / 2, start1, start2);
        value = (value << 1) | (getBit(burst, pos) ? 1 : 0);
    }

    return value;
}

void DMR::setSync(uint8_t *burst, const uint64_t sync)
{
    for (size_t i = 0; i < SYNC_BITS; i++) {
        const bool bit = ((sync >> (SYNC_BITS - 1 - i)) & 1) != 0;
        setBit(burst, SYNC_START_BIT + i, bit);
    }
}

uint64_t DMR::getSync(const uint8_t *burst)
{
    uint64_t sync = 0;

    for (size_t i = 0; i < SYNC_BITS; i++)
        sync = (sync << 1) | (getBit(burst, SYNC_START_BIT + i) ? 1 : 0);

    return sync;
}

void DMR::setSlotType(uint8_t *burst, const uint8_t colorCode,
                      const uint8_t dataType)
{
    const uint8_t data = static_cast<uint8_t>(((colorCode & 0x0F) << 4)
                                              | (dataType & 0x0F));

    writeField(burst, golay2087Encode(data), SLOT_TYPE_BITS, SLOT_TYPE_START1,
               SLOT_TYPE_START2);
}

int DMR::getSlotType(const uint8_t *burst, uint8_t *colorCode,
                     uint8_t *dataType)
{
    const uint32_t code = readField(burst, SLOT_TYPE_BITS, SLOT_TYPE_START1,
                                    SLOT_TYPE_START2);
    uint8_t data = 0;
    const int ret = golay2087Decode(code, &data);

    *colorCode = (data >> 4) & 0x0F;
    *dataType = data & 0x0F;

    return ret;
}

void DMR::setEmb(uint8_t *burst, const struct Emb &emb)
{
    const uint8_t data = static_cast<uint8_t>(((emb.colorCode & 0x0F) << 3)
                                              | (emb.pi ? 0x04 : 0x00)
                                              | (emb.lcss & 0x03));

    writeField(burst, qr1676Encode(data), EMB_BITS, EMB_START1, EMB_START2);
}

int DMR::getEmb(const uint8_t *burst, struct Emb &emb)
{
    const uint32_t code = readField(burst, EMB_BITS, EMB_START1, EMB_START2);
    uint8_t data = 0;
    const int ret = qr1676Decode(static_cast<uint16_t>(code), &data);

    emb.colorCode = (data >> 3) & 0x0F;
    emb.pi = (data & 0x04) != 0;
    emb.lcss = data & 0x03;

    return ret;
}

void DMR::setEmbedded(uint8_t *burst, const uint8_t *fragment)
{
    for (size_t i = 0; i < (EMBEDDED_BYTES * 8); i++)
        setBit(burst, EMBEDDED_START + i, getBit(fragment, i));
}

void DMR::getEmbedded(const uint8_t *burst, uint8_t *fragment)
{
    for (size_t i = 0; i < (EMBEDDED_BYTES * 8); i++)
        setBit(fragment, i, getBit(burst, EMBEDDED_START + i));
}

/**
 * Burst position of bit i of the voice payload.
 */
static size_t voicePos(const size_t i)
{
    return (i < VOICE_HALF_BITS) ? i : (i + SYNC_BITS);
}

void DMR::setVoice(uint8_t *burst, const uint8_t *payload)
{
    for (size_t i = 0; i < (VOICE_BYTES * 8); i++)
        setBit(burst, voicePos(i), getBit(payload, i));
}

void DMR::getVoice(const uint8_t *burst, uint8_t *payload)
{
    for (size_t i = 0; i < (VOICE_BYTES * 8); i++)
        setBit(payload, i, getBit(burst, voicePos(i)));
}

void DMR::setTact(uint8_t *cach, const struct Tact &tact)
{
    const uint8_t data = static_cast<uint8_t>((tact.busy ? 0x08 : 0x00)
                                              | ((tact.slot & 1) << 2)
                                              | (tact.lcss & 0x03));
    const uint8_t code = hamming743Encode(data);

    cach[0] = 0;
    cach[1] = 0;
    cach[2] = 0;
    for (size_t i = 0; i < sizeof(TACT_POS); i++)
        setBit(cach, TACT_POS[i], ((code >> (6 - i)) & 1) != 0);
}

void DMR::getTact(const uint8_t *cach, struct Tact &tact)
{
    uint8_t code = 0;
    for (size_t i = 0; i < sizeof(TACT_POS); i++)
        code = static_cast<uint8_t>((code << 1)
                                    | (getBit(cach, TACT_POS[i]) ? 1 : 0));

    const uint8_t data = hamming743Decode(code);

    tact.busy = (data & 0x08) != 0;
    tact.slot = (data >> 2) & 1;
    tact.lcss = data & 0x03;
}

/* LCSS of the embedded signalling of bursts B to F */
static constexpr uint8_t VOICE_LCSS[5] = {
    LCSS_FIRST, LCSS_CONT, LCSS_CONT, LCSS_LAST, LCSS_SINGLE,
};

/* Burst F carrying the embedded link control's last fragment */
static constexpr size_t LAST_FRAGMENT = 4;

void DMR::buildVoiceBurst(uint8_t *burst, const size_t index,
                          const uint8_t colorCode, const uint64_t voiceSync,
                          const uint8_t *embedded, const uint8_t *payload)
{
    memset(burst, 0x00, BURST_BYTES);
    setVoice(burst, payload);

    if (index == 0) {
        setSync(burst, voiceSync);
        return;
    }

    struct Emb emb = {
        colorCode,
        VOICE_LCSS[index - 1],
        false,
    };
    setEmb(burst, emb);

    // Burst F carries the null embedded message, all zeros
    static constexpr uint8_t NULL_EMBEDDED[EMBEDDED_BYTES] = {};
    const uint8_t *fragment = NULL_EMBEDDED;
    if (index <= LAST_FRAGMENT)
        fragment = &embedded[(index - 1) * EMBEDDED_BYTES];

    setEmbedded(burst, fragment);
}

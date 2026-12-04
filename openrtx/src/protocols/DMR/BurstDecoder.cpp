/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/BurstDecoder.hpp"
#include "protocols/DMR/BlockCoding.hpp"
#include "protocols/DMR/BurstFields.hpp"
#include "protocols/DMR/Fec.hpp"
#include <cerrno>
#include <cstring>

using namespace DMR;

constexpr size_t BurstDecoder::MAX_BURSTS;

BurstDecoder::BurstDecoder()
{
    reset();
}

BurstDecoder::~BurstDecoder()
{
}

void BurstDecoder::reset()
{
    fragments.fill(0);
    lc.fill(0);
    voiceIndex = NO_VOICE;
    taken = 0;
}

void BurstDecoder::decodeData(const uint8_t *bits, struct dmrBurst &burst)
{
    uint8_t colorCode = 0;
    uint8_t dataType = 0;

    burst.kind = DMR_BURST_DATA;
    if (getSlotType(bits, &colorCode, &dataType) < 0) {
        burst.colorCode = DMR_CC_UNKNOWN;
        burst.crcOk = false;
        return;
    }

    burst.colorCode = colorCode;
    burst.dataType = static_cast<enum dmrDataType>(dataType);

    size_t length = 0;
    int ret = decodeBlock(dataType, bits, burst.data, &length);
    burst.length = static_cast<uint8_t>(length);

    // A data type without content here passes on its slot type alone
    burst.crcOk = (ret == 0) || (ret == -ENOTSUP);
}

bool BurstDecoder::takeFragment(const uint8_t lcss, const uint8_t *fragment)
{
    // The fragments come in order: first, two continuations, last
    if (lcss == LCSS_FIRST) {
        taken = 0;
    } else {
        bool cont = (lcss == LCSS_CONT) && ((taken == 1) || (taken == 2));
        bool last = (lcss == LCSS_LAST) && (taken == 3);
        if ((cont == false) && (last == false)) {
            taken = 0;
            return false;
        }
    }

    memcpy(&fragments[taken * EMBEDDED_BYTES], fragment, EMBEDDED_BYTES);
    taken += 1;
    if (taken < FRAGMENTS)
        return false;

    taken = 0;
    return embeddedLcDecode(fragments.data(), lc.data()) == 0;
}

bool BurstDecoder::decodeVoice(const uint8_t *bits, struct dmrBurst &burst)
{
    struct Emb emb;

    burst.kind = DMR_BURST_VOICE;
    if (getEmb(bits, emb) < 0) {
        burst.colorCode = DMR_CC_UNKNOWN;
        burst.crcOk = false;
        taken = 0;
        return false;
    }

    burst.colorCode = emb.colorCode;
    burst.crcOk = true;

    // A privacy indicator says the embedded signalling is not a link control
    if (emb.pi || (emb.lcss == LCSS_SINGLE))
        return false;

    uint8_t fragment[EMBEDDED_BYTES];
    getEmbedded(bits, fragment);
    return takeFragment(emb.lcss, fragment);
}

size_t BurstDecoder::decode(const uint8_t *bits, const SyncKind sync,
                            const enum dmrSyncSource source, const uint8_t slot,
                            const bool locked,
                            std::array<struct dmrBurst, MAX_BURSTS> &out)
{
    struct dmrBurst &burst = out[0];
    memset(&burst, 0, sizeof(burst));
    burst.sync = source;
    burst.slot = slot;
    burst.locked = locked;
    burst.colorCode = DMR_CC_UNKNOWN;

    switch (sync) {
        case SyncKind::DATA:
            voiceIndex = NO_VOICE;
            taken = 0;
            decodeData(bits, burst);
            return 1;

        case SyncKind::VOICE:
            voiceIndex = 0;
            taken = 0;
            burst.kind = DMR_BURST_VOICE_SYNC;
            burst.crcOk = true;
            return 1;

        case SyncKind::NONE:
            break;
    }

    // Without a sync, only a burst of a voice superframe is believed
    if (voiceIndex == NO_VOICE)
        return 0;

    voiceIndex = (voiceIndex + 1) % SUPERFRAME_BURSTS;
    if (decodeVoice(bits, burst) == false)
        return 1;

    struct dmrBurst &embedded = out[1];
    memset(&embedded, 0, sizeof(embedded));
    embedded.kind = DMR_BURST_EMBEDDED_LC;
    embedded.sync = DMR_SYNC_UNKNOWN;
    embedded.slot = slot;
    embedded.locked = locked;
    embedded.colorCode = burst.colorCode;
    embedded.crcOk = true;
    memcpy(embedded.data, lc.data(), LC_BYTES);
    embedded.length = LC_BYTES;

    return 2;
}

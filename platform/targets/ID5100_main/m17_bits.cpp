/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <memory>
#include <new>
#include <cstdlib>
#include <cstring>
#include "m17_bits.h"
#include "protocols/M17/Callsign.hpp"
#include "protocols/M17/FrameDecoder.hpp"
#include "protocols/M17/FrameEncoder.hpp"
#include "protocols/M17/LinkSetupFrame.hpp"
#include "protocols/M17/Utils.hpp"

using namespace M17;

namespace
{

uint32_t crc32(uint32_t crc, const uint8_t *p, size_t n)
{
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

/** A received frame with no noise: every bit fully confident. */
softFrame_t soft(const frame_t &f)
{
    softFrame_t s;
    for (size_t i = 0; i < s.size(); i++)
        s[i] = getBit(f, i) ? 0xFFFF : 0x0000;
    return s;
}

/** As the DSP sends it, then the main slices it (RemoteDemodulator):
 *  symbols at +-96 / +-32 with a little noise, two soft bits each. */
softFrame_t graded(const frame_t &f, uint32_t &rng)
{
    softFrame_t s;
    for (size_t i = 0; i < 16; i++)
        s[i] = getBit(f, i) ? 0xFFFF : 0x0000;
    for (size_t i = 0; i < 184; i++) {
        const bool b1 = getBit(f, 16 + 2 * i), b0 = getBit(f, 17 + 2 * i);
        int32_t sym = b1 ? (b0 ? -96 : -32) : (b0 ? 96 : 32);
        rng = rng * 1103515245u + 12345u;
        sym += static_cast<int32_t>((rng >> 16) % 41) - 20;
        const bool negative = (sym <= 0);
        const bool outerSym = (sym > 64) || (sym < -64);
        const int32_t threshold = negative ? -64 : 64;
        s[16 + 2 * i] = softBit(negative, 3 * std::abs(sym), 96);
        s[17 + 2 * i] = softBit(outerSym, 3 * std::abs(sym - threshold), 96);
    }
    return s;
}

payload_t payload(uint8_t n)
{
    payload_t p;
    for (size_t i = 0; i < p.size(); i++)
        p[i] = static_cast<uint8_t>(n * 37 + i * 11 + 5);
    return p;
}

} // namespace

void m17Bits_run(struct m17BitsResult *r)
{
    // The coders and the frames are a few kB, more than the console's stack
    // holds, and more than the RAM keeps for a test: on the heap while it
    // runs
    struct Work {
        FrameEncoder enc;
        FrameDecoder dec, dec2;
        frame_t frames[1 + M17_BITS_STREAMS];
    };
    std::memset(r, 0, sizeof(*r));
    std::unique_ptr<Work> work(new (std::nothrow) Work());
    if (!work)
        return;
    FrameEncoder &enc = work->enc;
    FrameDecoder &dec = work->dec;
    FrameDecoder &dec2 = work->dec2;
    frame_t(&frames)[1 + M17_BITS_STREAMS] = work->frames;

    // The LSF: callsigns, a voice stream on CAN 3, GNSS metadata (bit fields
    // and big-endian fields of every kind)
    LinkSetupFrame lsf;
    lsf.clear();
    lsf.setSource(Callsign("N0CALL"));
    lsf.setDestination(Callsign("W1AW-7"));
    streamType_t type;
    type.value = 0;
    type.fields.dataMode = DATAMODE_STREAM;
    type.fields.dataType = DATATYPE_VOICE;
    type.fields.CAN = 3;
    lsf.setType(type);
    gps_t gps;
    std::memset(&gps, 0, sizeof(gps));
    gps.fix_type = FIX_TYPE_3D;
    gps.latitude = 35149000;   // 35.149 N
    gps.longitude = -90049000; // 90.049 W
    gps.altitude = 77;
    gps.speed = 23;
    gps.tmg_true = 300;
    gps.hdop = 3;
    lsf.setGnssData(&gps, GNSS_STATION_HANDHELD);

    enc.reset();
    enc.encodeLsf(lsf, frames[0]);
    for (uint8_t i = 0; i < M17_BITS_STREAMS; i++)
        enc.encodeStreamFrame(payload(i), frames[1 + i],
                              i + 1 == M17_BITS_STREAMS);

    std::memcpy(r->lsf, lsf.getData(), sizeof(r->lsf));
    for (size_t i = 0; i < 1 + M17_BITS_STREAMS; i++) {
        r->crc = crc32(r->crc, frames[i].data(), frames[i].size());
        r->frameCrc[i] = crc32(0, frames[i].data(), frames[i].size());
    }

    // Back through the decoder, as the receiver would
    dec.reset();
    if (dec.decodeFrame(soft(frames[0])) == FrameType::LINK_SETUP) {
        LinkSetupFrame got = dec.getLsf();
        streamType_t t = got.getType();
        r->type = t.value;
        r->lsfOk = got.valid() && (std::strcmp(got.getSource(), "N0CALL") == 0)
                && (std::strcmp(got.getDestination(), "W1AW-7") == 0)
                && (t.fields.dataMode == DATAMODE_STREAM)
                && (t.fields.dataType == DATATYPE_VOICE) && (t.fields.CAN == 3);
        r->gnssOk =
            (std::memcmp(&got.metadata(), &lsf.metadata(), sizeof(meta_t)) == 0)
            && (t.fields.encSubType == META_GNSS);
    }

    // The LICH rebuilds the LSF from six stream frames: drop the LSF first
    dec2.reset();
    for (uint8_t i = 0; i < M17_BITS_STREAMS; i++) {
        if (dec2.decodeFrame(soft(frames[1 + i])) != FrameType::STREAM)
            continue;
        StreamFrame sf = dec2.getStreamFrame();
        if (((sf.getFrameNumber() & 0x7FFF) == i)
            && (std::memcmp(sf.data(), payload(i).data(), 16) == 0))
            r->streamsOk++;
        if (i + 1 == M17_BITS_STREAMS)
            r->eosOk = sf.isLastFrame();
    }
    // The same through graded soft bits, as the DSP's symbols arrive
    uint32_t rng = 7;
    dec.reset();
    if ((dec.decodeFrame(graded(frames[0], rng)) == FrameType::LINK_SETUP)
        && dec.getLsf().valid())
        r->softLsfOk = true;
    for (uint8_t i = 0; i < M17_BITS_STREAMS; i++)
        if ((dec.decodeFrame(graded(frames[1 + i], rng)) == FrameType::STREAM)
            && dec.streamFrameValid())
            r->softStreamsOk++;

    LinkSetupFrame lich = dec2.getLsf();
    r->lichOk = lich.valid() && (std::strcmp(lich.getSource(), "N0CALL") == 0);
}

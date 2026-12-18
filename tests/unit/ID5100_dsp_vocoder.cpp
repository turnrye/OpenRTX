/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>

extern "C" {
#include "platform/targets/ID5100_main/dsp_proto.h"
#include "platform/targets/ID5100_main/dsp_vocoder.h"
}

// The DSP side of the vocoder opcodes, as id5100-dsp's fw/vocoder.c speaks
// them: OP_VOC_ENC halves [seq][half][80 x s16 le] gathered into 160
// samples, OP_VOC_BITS [seq][n][n bytes][r] back; OP_VOC_DEC [seq][frame],
// two OP_VOC_PCM [seq][half][info][80 x s16 le] back. Its codec is a stand-in
// whose output is a known function of its input, so the test checks what the
// provider packs and unpacks, not a codec.
static struct {
    uint8_t codec = VOC_CODEC_OFF;
    int16_t pcm[160]; // what the DSP put together from the halves
    std::deque<std::vector<uint8_t>> replies; // queued until a pump
    unsigned halves = 0;
    bool nakEnc = false;                      // NAK the next OP_VOC_ENC
    bool shortBits = false; // answer OP_VOC_ENC with a truncated frame
} dsp;

static unsigned frameBytes()
{
    return (dsp.codec == VOC_CODEC_IMBE) ? 11 : 9;
}

// The stand-in codec: the frame is the low bytes of samples 0, 17, 34 ...;
// decoding gives sample i = frame[i % n] * 256 + i.
static void fakeEncode(const int16_t *pcm, uint8_t *frame, unsigned n)
{
    for (unsigned k = 0; k < n; k++)
        frame[k] = (uint8_t)(pcm[17 * k] & 0xFF);
}

static int16_t fakeSample(const uint8_t *frame, unsigned n, unsigned i)
{
    return (int16_t)((frame[i % n] << 8) + i);
}

static void reply(uint8_t op, const std::vector<uint8_t> &payload)
{
    std::vector<uint8_t> r{ op };
    r.insert(r.end(), payload.begin(), payload.end());
    dsp.replies.push_back(r);
}

extern "C" {

void dspHost_vocLock(void)
{
}

void dspHost_vocUnlock(void)
{
}

bool dspHost_ortxReady(void)
{
    return true;
}

bool dspHost_vocSend(const uint8_t *f, uint8_t n)
{
    // [LEN][OP][payload][FF], LEN = OP + payload + trailer
    REQUIRE(n >= 3);
    REQUIRE(f[0] == n - 1);
    REQUIRE(f[n - 1] == 0xFF);
    REQUIRE(n <= 166); // the main's frame buffer (PCM_FRAME_LEN)
    const uint8_t op = f[1];
    const uint8_t *p = &f[2];
    const unsigned len = n - 3;

    switch (op) {
        case OP_VOC_CFG: {
            REQUIRE(len == 2);
            dsp.codec = p[0];
            std::vector<uint8_t> st(VST_LEN, 0);
            st[VST_IFACE] = 1;
            st[VST_OVERLAY] = VOC_OVL_READY;
            st[VST_CODEC] = dsp.codec;
            reply(OP_VOC_STATUS, st);
            break;
        }
        case OP_VOC_STATUS_REQ: {
            std::vector<uint8_t> st(VST_LEN, 0);
            st[VST_OVERLAY] = VOC_OVL_READY;
            reply(OP_VOC_STATUS, st);
            break;
        }
        case OP_VOC_ENC: {
            REQUIRE(len == 2 + 160);
            if (dsp.nakEnc) {
                dspVoc_nakIsr(op, NAK_NOT_READY);
                break;
            }
            const unsigned half = p[1];
            REQUIRE(half == dsp.halves % 2);
            dsp.halves++;
            for (unsigned i = 0; i < 80; i++)
                dsp.pcm[half * 80 + i] = (int16_t)(p[2 + 2 * i]
                                                   | (p[3 + 2 * i] << 8));
            if (half == 1) {
                const unsigned nb = frameBytes();
                std::vector<uint8_t> b{ p[0], (uint8_t)nb };
                b.resize(2 + nb + 1);
                fakeEncode(dsp.pcm, &b[2], nb);
                if (dsp.shortBits)
                    b.resize(4);
                reply(OP_VOC_BITS, b);
            }
            break;
        }
        case OP_VOC_DEC: {
            const unsigned nb = frameBytes();
            REQUIRE(len == 1 + nb);
            for (uint8_t half = 0; half < 2; half++) {
                std::vector<uint8_t> b{ p[0], half, 0 };
                for (unsigned i = 0; i < 80; i++) {
                    const uint16_t v = (uint16_t)fakeSample(&p[1], nb,
                                                            half * 80 + i);
                    b.push_back(v & 0xFF);
                    b.push_back(v >> 8);
                }
                reply(OP_VOC_PCM, b);
            }
            break;
        }
        default:
            FAIL("unexpected opcode");
    }
    return true;
}

void dspHost_vocPump(void)
{
    // One reply per pump, as DSP_REQ brings them one frame at a time
    if (dsp.replies.empty())
        return;
    std::vector<uint8_t> r = dsp.replies.front();
    dsp.replies.pop_front();
    dspVoc_rxIsr(r[0], &r[1], (uint8_t)(r.size() - 1));
}

} // extern "C"

static void tone(int16_t *pcm, unsigned seed)
{
    for (unsigned i = 0; i < 160; i++)
        pcm[i] = (int16_t)((i * 977 + seed * 31) * 37 - 20000);
}

TEST_CASE("DSP vocoder: AMBE frames and PCM cross the link intact",
          "[id5100][vocoder]")
{
    REQUIRE(dsp_vocoder_ambe.init() == 0);
    REQUIRE(dsp_vocoder_ambe.frameBytes == 9);

    for (unsigned k = 0; k < 4; k++) {
        int16_t pcm[160], back[160];
        uint8_t frame[VOCODER_MAX_FRAME_BYTES], want[9];

        tone(pcm, k);
        REQUIRE(dsp_vocoder_ambe.encode(pcm, frame) == 0);
        // the DSP got the 160 samples in order, both halves
        REQUIRE(std::memcmp(dsp.pcm, pcm, sizeof(pcm)) == 0);
        fakeEncode(pcm, want, 9);
        REQUIRE(std::memcmp(frame, want, 9) == 0);

        REQUIRE(dsp_vocoder_ambe.decode(frame, back) == 0);
        for (unsigned i = 0; i < 160; i++)
            REQUIRE(back[i] == fakeSample(frame, 9, i));
    }
    dsp_vocoder_ambe.terminate();
}

TEST_CASE("DSP vocoder: IMBE's 11-byte frames", "[id5100][vocoder]")
{
    REQUIRE(dsp_vocoder_imbe.init() == 0);
    REQUIRE(dsp_vocoder_imbe.frameBytes == 11);

    int16_t pcm[160], back[160];
    uint8_t frame[VOCODER_MAX_FRAME_BYTES], want[11];

    tone(pcm, 7);
    REQUIRE(dsp_vocoder_imbe.encode(pcm, frame) == 0);
    fakeEncode(pcm, want, 11);
    REQUIRE(std::memcmp(frame, want, 11) == 0);
    REQUIRE(dsp_vocoder_imbe.decode(frame, back) == 0);
    for (unsigned i = 0; i < 160; i++)
        REQUIRE(back[i] == fakeSample(frame, 11, i));
    dsp_vocoder_imbe.terminate();
}

TEST_CASE("DSP vocoder: refusals and broken replies", "[id5100][vocoder]")
{
    int16_t pcm[160] = { 0 };
    uint8_t frame[VOCODER_MAX_FRAME_BYTES];
    struct dspVocDiag d0, d1;

    REQUIRE(dsp_vocoder_ambe.init() == 0);
    dspVoc_diag(&d0);

    dsp.nakEnc = true;
    REQUIRE(dsp_vocoder_ambe.encode(pcm, frame) == -EINVAL);
    dsp.nakEnc = false;

    dsp.shortBits = true;
    dsp.halves = 0;
    REQUIRE(dsp_vocoder_ambe.encode(pcm, frame) == -EIO);
    dsp.shortBits = false;
    dspVoc_diag(&d1);
    REQUIRE(d1.naks == d0.naks + 2); // both halves refused
    REQUIRE(d1.badReplies == d0.badReplies + 1);

    dsp.halves = 0;
    REQUIRE(dsp_vocoder_ambe.encode(pcm, frame) == 0);
    dsp_vocoder_ambe.terminate();
}

TEST_CASE("DSP vocoder: frames the DSP sends from the mic by itself",
          "[id5100][vocoder]")
{
    uint8_t frame[VOCODER_MAX_FRAME_BYTES], len = 0;

    REQUIRE(dspVoc_micFrame(frame, &len) == -EAGAIN);
    // [seq][n][n bytes][r], with no exchange waiting
    const uint8_t bits[] = { 5, 9, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0 };
    dspVoc_rxIsr(OP_VOC_BITS, bits, sizeof(bits));
    REQUIRE(dspVoc_micFrame(frame, &len) == 0);
    REQUIRE(len == 9);
    REQUIRE(std::memcmp(frame, &bits[2], 9) == 0);
    REQUIRE(dspVoc_micFrame(frame, &len) == -EAGAIN);
}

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
    uint8_t minor = 7;      // the protocol it answered the hello with
    bool routes = true;     // it takes the 0.7 route flags
    uint8_t flags = 0;      // VOC_CF_* in force
    uint8_t rxBand = 0;     // the rtx's receiver
    bool speaker = false;   // dspHost_vocSpeaker()
    uint8_t speakerBand = 0;
    std::vector<std::vector<uint8_t>> played; // routed OP_VOC_DEC frames
    uint8_t c2 = VOC_C2_IDLE; // its Codec 2 overlay (codec 4, VST_C2)
    bool before4 = false;     // a firmware before codec 4: VST is 36 bytes
} dsp;

static unsigned frameBytes()
{
    if (dsp.codec == VOC_CODEC_C2)
        return 8;
    return (dsp.codec == VOC_CODEC_IMBE) ? 11 : 9;
}

static std::vector<uint8_t> status()
{
    std::vector<uint8_t> st(dsp.before4 ? VST_C2 : VST_LEN, 0);
    st[VST_IFACE] = 1;
    st[VST_OVERLAY] = VOC_OVL_READY;
    st[VST_CODEC] = dsp.codec;
    st[VST_FLAGS] = dsp.flags;
    if (!dsp.before4) {
        st[VST_C2] = dsp.c2;
        st[VST_C2_ABI] = 1;
        st[VST_C2_CRC] = 0x5A;
    }
    return st;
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
            // codec 4 loads its overlay: refused when it cannot
            if ((p[0] == VOC_CODEC_C2)
                && (dsp.before4
                    || ((dsp.c2 != VOC_C2_IDLE) && (dsp.c2 != VOC_C2_READY)))) {
                dspVoc_nakIsr(op, NAK_NOT_READY);
                break;
            }
            if (p[0] == VOC_CODEC_C2)
                dsp.c2 = VOC_C2_READY;
            dsp.codec = p[0];
            dsp.flags = dsp.routes ? p[1] : 0;
            reply(OP_VOC_STATUS, status());
            break;
        }
        case OP_VOC_STATUS_REQ: {
            reply(OP_VOC_STATUS, status());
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
            if (dsp.flags & VOC_CF_SPEAKER) {
                // Played on the DSP's speaker: nothing comes back
                dsp.played.emplace_back(p, p + len);
                break;
            }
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

uint8_t dspHost_ortxMinor(void)
{
    return dsp.minor;
}

uint8_t dspHost_rxBand(void)
{
    return dsp.rxBand;
}

void dspHost_vocSpeaker(bool on, uint8_t band)
{
    dsp.speaker = on;
    dsp.speakerBand = band;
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

TEST_CASE("DSP vocoder: Codec 2's 8-byte frames (codec 4)", "[id5100][vocoder]")
{
    dsp.before4 = false;
    dsp.c2 = VOC_C2_IDLE;
    REQUIRE(dsp_vocoder_codec2.init() == 0);
    REQUIRE(dsp.codec == VOC_CODEC_C2);
    REQUIRE(dsp.c2 == VOC_C2_READY);
    REQUIRE(dsp_vocoder_codec2.frameBytes == 8);

    int16_t pcm[160], back[160];
    uint8_t frame[8];
    tone(pcm, 5);
    REQUIRE(dsp_vocoder_codec2.encode(pcm, frame) == 0);
    for (unsigned k = 0; k < 8; k++)
        REQUIRE(frame[k] == (uint8_t)(pcm[17 * k] & 0xFF));
    REQUIRE(dsp_vocoder_codec2.decode(frame, back) == 0);
    for (unsigned i = 0; i < 160; i++)
        REQUIRE(back[i] == fakeSample(frame, 8, i));
    dsp_vocoder_codec2.terminate();
    REQUIRE(dsp.codec == VOC_CODEC_OFF);

    uint8_t st;
    uint32_t crc;
    REQUIRE(dspVoc_codec2(&st, &crc) == DSPVOC_C2_OK);
    REQUIRE(crc == 0x5A);
}

TEST_CASE("DSP vocoder: Codec 2 missing, stale or not in the firmware",
          "[id5100][vocoder]")
{
    uint8_t st;
    uint32_t crc;

    // Nothing at 0x50000, or a blob of another build: the main's Codec 2
    dsp.before4 = false;
    dsp.c2 = VOC_C2_NONE;
    REQUIRE(dspVoc_codec2(&st, &crc) == DSPVOC_C2_MISSING);
    REQUIRE(dsp_vocoder_codec2.init() == -ENOENT);
    dsp.c2 = VOC_C2_ABI;
    REQUIRE(dspVoc_codec2(&st, &crc) == DSPVOC_C2_STALE);
    REQUIRE(dsp_vocoder_codec2.init() == -ENOENT);
    dsp.c2 = VOC_C2_CRC;
    REQUIRE(dsp_vocoder_codec2.init() == -ENOENT);
    dsp.c2 = VOC_C2_WAIT;
    REQUIRE(dsp_vocoder_codec2.init() == -EAGAIN);

    // A firmware before codec 4 answers 36 bytes
    dsp.before4 = true;
    REQUIRE(dspVoc_codec2(&st, &crc) == DSPVOC_C2_NOCODEC);
    REQUIRE(dsp_vocoder_codec2.init() == -ENOTSUP);
    uint8_t vst[VST_LEN];
    REQUIRE(dspVoc_status(vst) == VST_C2);
    dsp.before4 = false;
    dsp.c2 = VOC_C2_IDLE;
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

TEST_CASE("DSP vocoder: decoded speech to the DSP's speaker (0.7)",
          "[id5100][vocoder]")
{
    REQUIRE(dsp_vocoder_ambe.init() == 0);
    REQUIRE(dsp_vocoder_ambe.routeStart != nullptr);

    // Band B's receiver: its speaker, the right channel
    dsp.rxBand = 1;
    dsp.played.clear();
    REQUIRE(dsp_vocoder_ambe.routeStart(0, false) == 0);
    REQUIRE(dsp.codec == VOC_CODEC_AMBE);
    REQUIRE(dsp.flags == (VOC_CF_SPEAKER | VOC_CF_CHAN_B));
    REQUIRE(dsp.speaker);
    REQUIRE(dsp.speakerBand == 1);

    for (uint8_t k = 0; k < 3; k++) {
        const uint8_t frame[9] = { k, 1, 2, 3, 4, 5, 6, 7, 8 };
        REQUIRE(dsp_vocoder_ambe.routePlay(frame, 100) == 0);
    }
    REQUIRE(dsp.played.size() == 3);
    for (uint8_t k = 0; k < 3; k++) {
        REQUIRE(dsp.played[k].size() == 10); // [seq][9 bytes]
        REQUIRE(dsp.played[k][0] == k);
        REQUIRE(dsp.played[k][1] == k);
        REQUIRE(dsp.played[k][9] == 8);
    }
    REQUIRE(dsp.replies.empty());

    dsp_vocoder_ambe.routeStop();
    REQUIRE(dsp.flags == 0);
    REQUIRE(!dsp.speaker);
    dsp.rxBand = 0;
    dsp_vocoder_ambe.terminate();
}

TEST_CASE("DSP vocoder: the mic encoded on the DSP (0.7)", "[id5100][vocoder]")
{
    uint8_t frame[VOCODER_MAX_FRAME_BYTES];

    REQUIRE(dsp_vocoder_imbe.init() == 0);
    REQUIRE(dsp_vocoder_imbe.routeStart(0, true) == 0);
    REQUIRE(dsp.codec == VOC_CODEC_IMBE);
    REQUIRE(dsp.flags == VOC_CF_MIC);
    REQUIRE(!dsp.speaker);
    REQUIRE(dsp_vocoder_imbe.routeRecord(frame) == -EAGAIN);

    // [seq][n][n bytes][r]: an IMBE frame, a frame of the wrong length
    // (dropped), another IMBE frame
    const uint8_t a[] = { 0, 11, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 0 };
    const uint8_t bad[] = { 1, 9, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0 };
    const uint8_t b[] = { 2, 11, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 };
    dspVoc_rxIsr(OP_VOC_BITS, a, sizeof(a));
    dspVoc_rxIsr(OP_VOC_BITS, bad, sizeof(bad));
    dspVoc_rxIsr(OP_VOC_BITS, b, sizeof(b));
    REQUIRE(dsp_vocoder_imbe.routeRecord(frame) == 0);
    REQUIRE(std::memcmp(frame, &a[2], 11) == 0);
    REQUIRE(dsp_vocoder_imbe.routeRecord(frame) == 0);
    REQUIRE(std::memcmp(frame, &b[2], 11) == 0);
    REQUIRE(dsp_vocoder_imbe.routeRecord(frame) == -EAGAIN);

    dsp_vocoder_imbe.routeStop();
    REQUIRE(dsp.flags == 0);
    dsp_vocoder_imbe.terminate();
}

TEST_CASE("DSP vocoder: no route before 0.7, nor from a DSP without it",
          "[id5100][vocoder]")
{
    REQUIRE(dsp_vocoder_ambe.init() == 0);

    // A 0.6 DSP: the MAIN carries the samples, the DSP is not asked
    dsp.minor = 6;
    dsp.flags = 0;
    REQUIRE(dsp_vocoder_ambe.routeStart(0, false) == -ENOTSUP);
    REQUIRE(!dsp.speaker);

    // A DSP that leaves the flags off
    dsp.minor = 7;
    dsp.routes = false;
    REQUIRE(dsp_vocoder_ambe.routeStart(0, false) == -ENOTSUP);
    REQUIRE(dsp.flags == 0);
    REQUIRE(!dsp.speaker);
    dsp.routes = true;
    dsp_vocoder_ambe.terminate();
}

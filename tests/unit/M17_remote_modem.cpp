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

#include "interfaces/m17modem.h"
#include "platform/targets/ID5100_main/dsp_m17.h"
#include "platform/targets/ID5100_main/dsp_proto.h"
#include "protocols/M17/Constants.hpp"
#include "protocols/M17/FrameDecoder.hpp"
#include "protocols/M17/FrameEncoder.hpp"
#include "protocols/M17/LinkSetupFrame.hpp"
#include "protocols/M17/PacketFramer.hpp"
#include "protocols/M17/RemoteDemodulator.hpp"
#include "protocols/M17/RemoteModulator.hpp"
#include "protocols/M17/Utils.hpp"
#include "protocols/M17/m17.h"
#include "rtx/OpMode_M17.hpp"
#include "rtx/rtx.h"

using namespace M17;

// The modem, standing in for the ID-5100's DSP: received frames come from
// OP_RX_SYMBOLS payloads and symbols sent are kept as OP_TX_SYMBOLS frames,
// both through the ID-5100 driver's message code.
static struct {
    std::deque<struct m17ModemFrame> rx;
    std::vector<std::vector<uint8_t>> tx;
    unsigned busy;   // sends refused with -EAGAIN before one goes through
    unsigned drains; // calls to m17modem_drain()
    bool refuse;     // sends refused with -EPERM: the modem may not transmit
    uint8_t txSeq;
    bool available;
    bool started;
} modem;

extern "C" {

bool m17modem_available(void)
{
    return modem.available;
}

int m17modem_start(void)
{
    if (!modem.available)
        return -ENODEV;

    modem.started = true;
    return 0;
}

void m17modem_stop(void)
{
    modem.started = false;
}

int m17modem_receive(struct m17ModemFrame *frame)
{
    if (!modem.started)
        return -ENODEV;
    if (modem.rx.empty())
        return -EAGAIN;

    *frame = modem.rx.front();
    modem.rx.pop_front();
    return 0;
}

int m17modem_send(const uint8_t *dibits, size_t nsym)
{
    if (!modem.started)
        return -ENODEV;
    if (modem.refuse)
        return -EPERM;
    if (modem.busy > 0) {
        modem.busy--;
        return -EAGAIN;
    }

    std::vector<uint8_t> f(DSPM17_TX_FRAME_MAX);
    size_t len = dspM17_buildTx(f.data(), modem.txSeq++, dibits, nsym);
    f.resize(len);
    modem.tx.push_back(f);
    return 0;
}

void m17modem_drain(void)
{
    modem.drains++;
}
}

static void resetModem()
{
    modem.rx.clear();
    modem.tx.clear();
    modem.busy = 0;
    modem.drains = 0;
    modem.refuse = false;
    modem.txSeq = 0;
    modem.available = true;
    modem.started = false;
}

/// Noise added to the soft symbols, at most this far from the level: a third
/// of the way to the next level.
static constexpr int NOISE = 21;

/**
 * Queue a frame as the DSP sends it: the payload symbols of an encoded frame
 * as soft values, with some noise, in an OP_RX_SYMBOLS payload.
 *
 * @param frame: encoded frame, syncword included.
 * @param kind: RXK_* of its syncword, flags included.
 * @param seq: sequence number.
 */
static void receiveFrame(const frame_t &frame, uint8_t kind, uint8_t seq)
{
    static const int8_t levels[4] = { 32, 96, -32, -96 }; // dibits 00..11
    static uint32_t rng = 1;
    std::vector<uint8_t> payload(RXS_SYMBOLS + RX_M17_SYMBOLS);

    payload[RXS_BAND] = 0;
    payload[RXS_SEQ] = seq;
    payload[RXS_KIND] = kind;
    payload[RXS_QUALITY] = 10;
    for (size_t i = 0; i < RX_M17_SYMBOLS; i++) {
        size_t sym = SYNCWORD_SYMBOLS + i;
        uint8_t dibit = (frame[sym / 4] >> (6 - 2 * (sym % 4))) & 3;
        rng = rng * 1103515245u + 12345u;
        int noise = static_cast<int>((rng >> 16) % (2 * NOISE + 1)) - NOISE;
        payload[RXS_SYMBOLS + i] = static_cast<uint8_t>(levels[dibit] + noise);
    }

    struct m17ModemFrame f;
    uint8_t band, s;
    REQUIRE(dspM17_parseRx(payload.data(), payload.size(), &f, &band, &s) == 0);
    REQUIRE(band == 0);
    REQUIRE(s == seq);
    modem.rx.push_back(f);
}

/**
 * Queue a frame without symbols: EOT or a lost lock.
 *
 * @param kind: RXK_EOT or RXK_LOST.
 * @param seq: sequence number.
 */
static void receiveEnd(uint8_t kind, uint8_t seq)
{
    const uint8_t payload[RXS_SYMBOLS] = { 0, seq, kind, 0 };
    struct m17ModemFrame f;
    uint8_t band, s;

    REQUIRE(dspM17_parseRx(payload, sizeof(payload), &f, &band, &s) == 0);
    REQUIRE(f.nsym == 0);
    modem.rx.push_back(f);
}

/**
 * Run the demodulator until it has a frame, a few turns at most.
 *
 * @param demod: demodulator.
 * @return true if a frame came.
 */
static bool nextFrame(RemoteDemodulator &demod)
{
    for (int i = 0; i < 4; i++) {
        if (demod.update())
            return true;
    }

    return false;
}

/**
 * Soft bits of a frame, every bit fully confident.
 *
 * @param frame: frame.
 * @return the soft bits.
 */
static softFrame_t hardSoft(const frame_t &frame)
{
    softFrame_t soft;
    for (size_t i = 0; i < soft.size(); i++)
        soft[i] = getBit(frame, i) ? UINT16_MAX : 0;

    return soft;
}

static LinkSetupFrame testLsf(DataMode mode)
{
    LinkSetupFrame lsf;
    lsf.clear();
    lsf.setSource("N0CALL");
    lsf.setDestination(M17_BROADCAST_CALLSIGN);

    streamType_t type;
    type.value = 0;
    type.fields.dataMode = mode;
    type.fields.dataType = (mode == DATAMODE_STREAM) ? DATATYPE_VOICE :
                                                       DATATYPE_DATA;
    lsf.setType(type);
    return lsf;
}

static payload_t testPayload(uint8_t n)
{
    payload_t p;
    for (size_t i = 0; i < p.size(); i++)
        p[i] = static_cast<uint8_t>(n * 31 + i * 7);

    return p;
}

TEST_CASE("M17 remote modem: received symbol frames decode", "[m17][remote]")
{
    resetModem();
    FrameEncoder enc;
    FrameDecoder dec;
    RemoteDemodulator demod;
    frame_t frame;

    demod.init();
    demod.startBasebandSampling();
    REQUIRE(modem.started);

    LinkSetupFrame lsf = testLsf(DATAMODE_STREAM);
    enc.encodeLsf(lsf, frame);
    receiveFrame(frame, RXK_LSF | RXK_NEW_LOCK, 0);
    for (uint8_t i = 0; i < 3; i++) {
        enc.encodeStreamFrame(testPayload(i), frame, i == 2);
        receiveFrame(frame, RXK_STREAM, i + 1);
    }
    receiveEnd(RXK_EOT, 4);

    REQUIRE(nextFrame(demod));
    CHECK(demod.isLocked());
    REQUIRE(dec.decodeFrame(demod.getSoftFrame()) == FrameType::LINK_SETUP);
    LinkSetupFrame got = dec.getLsf();
    REQUIRE(got.valid());
    CHECK(std::strcmp(got.getSource(), "N0CALL") == 0);

    for (uint8_t i = 0; i < 3; i++) {
        REQUIRE(nextFrame(demod));
        REQUIRE(dec.decodeFrame(demod.getSoftFrame()) == FrameType::STREAM);
        CHECK(dec.streamFrameValid());
        StreamFrame sf = dec.getStreamFrame();
        payload_t want = testPayload(i);
        CHECK(std::memcmp(sf.data(), want.data(), want.size()) == 0);
        CHECK((sf.getFrameNumber() & 0x7FFF) == i);
        CHECK(sf.isLastFrame() == (i == 2));
    }

    // The EOT frame comes out as the lock ends
    REQUIRE(nextFrame(demod));
    CHECK(!demod.isLocked());
    CHECK(dec.decodeFrame(demod.getSoftFrame()) == FrameType::EOT);

    demod.terminate();
    CHECK(!modem.started);
}

TEST_CASE("M17 remote modem: missed syncwords, new and lost locks",
          "[m17][remote]")
{
    resetModem();
    FrameEncoder enc;
    FrameDecoder dec;
    RemoteDemodulator demod;
    LinkSetupFrame lsf = testLsf(DATAMODE_STREAM);
    frame_t frame;
    PacketFrame pf;

    demod.init();
    demod.startBasebandSampling();

    // A missed syncword takes the latest stream or packet one
    enc.encodePacketFrame(pf, frame);
    receiveFrame(frame, RXK_PACKET | RXK_NEW_LOCK, 0);
    receiveFrame(frame, RXK_NONE, 1);
    REQUIRE(nextFrame(demod));
    CHECK(dec.decodeFrame(demod.getSoftFrame()) == FrameType::PACKET);
    REQUIRE(nextFrame(demod));
    CHECK(dec.decodeFrame(demod.getSoftFrame()) == FrameType::PACKET);

    // A new lock while one holds: unlocked for a turn, then its frame
    enc.encodeLsf(lsf, frame);
    receiveFrame(frame, RXK_LSF | RXK_NEW_LOCK, 7);
    CHECK(!demod.update());
    CHECK(!demod.isLocked());
    REQUIRE(demod.update());
    CHECK(demod.isLocked());
    CHECK(dec.decodeFrame(demod.getSoftFrame()) == FrameType::LINK_SETUP);

    // A lost lock gives no frame
    receiveEnd(RXK_LOST, 8);
    CHECK(!demod.update());
    CHECK(!demod.isLocked());

    // Nor does the end of receiving
    receiveFrame(frame, RXK_LSF | RXK_NEW_LOCK, 0);
    REQUIRE(nextFrame(demod));
    demod.stopBasebandSampling();
    CHECK(!demod.isLocked());
    demod.terminate();
}

TEST_CASE("M17 remote modem: symbol frames carry FrameEncoder's frames",
          "[m17][remote]")
{
    resetModem();
    FrameEncoder enc;
    RemoteModulator mod;
    std::vector<frame_t> sent;
    frame_t frame;

    frame_t preamble;
    preamble.fill(0x77); // +3 -3 +3 -3
    for (int i = 0; i < 4; i++)
        sent.push_back(preamble);

    LinkSetupFrame lsf = testLsf(DATAMODE_STREAM);
    enc.encodeLsf(lsf, frame);
    sent.push_back(frame);
    for (uint8_t i = 0; i < 3; i++) {
        enc.encodeStreamFrame(testPayload(i), frame, i == 2);
        sent.push_back(frame);
    }
    enc.encodeEotFrame(frame);
    sent.push_back(frame);

    mod.init();
    REQUIRE(mod.start());
    modem.busy = 3; // the first frame waits for room
    mod.sendPreamble();
    for (size_t i = 4; i < sent.size(); i++)
        mod.sendFrame(sent[i]);
    mod.stop();
    CHECK(modem.drains == 1);

    REQUIRE(modem.tx.size() == sent.size());
    for (size_t i = 0; i < sent.size(); i++) {
        const std::vector<uint8_t> &f = modem.tx[i];
        REQUIRE(f.size() == 3 + TXS_DIBITS + FRAME_BYTES);
        CHECK(f[0] == f.size() - 1); // LEN: all but itself
        CHECK(f[1] == OP_TX_SYMBOLS);
        CHECK(f[2 + TXS_SEQ] == i);
        CHECK(f[2 + TXS_COUNT] == TX_M17_SYMBOLS);
        CHECK(std::memcmp(&f[2 + TXS_DIBITS], sent[i].data(), FRAME_BYTES)
              == 0);
        CHECK(f.back() == 0xFF);
    }

    // Inverted, each symbol changes sign: +3 01 <-> -3 11, +1 00 <-> -1 10
    modem.tx.clear();
    mod.invertPhase(true);
    REQUIRE(mod.start());
    mod.sendFrame(sent[4]);
    REQUIRE(modem.tx.size() == 1);
    for (size_t i = 0; i < FRAME_BYTES; i++)
        CHECK(modem.tx[0][2 + TXS_DIBITS + i] == (sent[4][i] ^ 0xAA));
}

/**
 * Build a packet descriptor.
 *
 * @param pkt: packet buffer.
 * @param len: payload bytes.
 * @return the descriptor, submitted.
 */
static struct pktDesc packetDesc(struct m17Packet *pkt, size_t len)
{
    struct pktDesc d;
    d.status = PKT_STATUS_SUBMITTED;
    d.buffer = pkt;
    d.size = M17_PKT_HEADER + len;
    d.res = 0;
    return d;
}

static rtxStatus_t m17Status()
{
    rtxStatus_t status = {};
    status.opMode = OPMODE_M17;
    status.opStatus = OFF;
    std::strcpy(status.source_address, "N0CALL");
    return status;
}

TEST_CASE("M17 remote modem: OpMode_M17 receives a packet", "[m17][remote]")
{
    resetModem();
    OpMode_M17 mode;
    rtxStatus_t status = m17Status();

    static struct m17Packet rxPkt;
    struct pktDesc rxDesc = packetDesc(&rxPkt, sizeof(rxPkt.payload));

    mode.enable();
    REQUIRE(mode.addPacketRx(&rxDesc) == 0);
    mode.update(&status, true);
    REQUIRE(status.opStatus == RX);
    mode.update(&status, false);
    REQUIRE(modem.started);

    // An SMS as the DSP would deliver it: LSF, packet frames, EOT
    uint8_t text[] = "\x05hello from the DSP";
    FrameEncoder enc;
    PacketFramer framer;
    PacketFrame pf;
    frame_t frame;
    uint8_t seq = 0;

    LinkSetupFrame lsf = testLsf(DATAMODE_PACKET);
    enc.encodeLsf(lsf, frame);
    receiveFrame(frame, RXK_LSF | RXK_NEW_LOCK, seq++);
    REQUIRE(framer.init(text, sizeof(text)));
    bool last;
    do {
        last = framer.nextFrame(pf);
        enc.encodePacketFrame(pf, frame);
        receiveFrame(frame, RXK_PACKET, seq++);
    } while (!last);
    receiveEnd(RXK_EOT, seq++);

    for (int i = 0; (i < 20) && (rxDesc.status != PKT_STATUS_DONE); i++)
        mode.update(&status, false);

    REQUIRE(rxDesc.status == PKT_STATUS_DONE);
    REQUIRE(rxDesc.res == static_cast<ssize_t>(sizeof(text)));
    CHECK(std::memcmp(rxPkt.payload, text, sizeof(text)) == 0);
    CHECK(std::strcmp(rxPkt.src, "N0CALL") == 0);

    mode.disable();
    CHECK(!modem.started);
}

TEST_CASE("M17 remote modem: OpMode_M17 transmits a packet", "[m17][remote]")
{
    resetModem();
    OpMode_M17 mode;
    rtxStatus_t status = m17Status();

    static struct m17Packet txPkt;
    const size_t len = 30;
    std::strcpy(txPkt.src, "N0CALL");
    std::strcpy(txPkt.dst, M17_BROADCAST_CALLSIGN);
    for (size_t i = 0; i < len; i++)
        txPkt.payload[i] = static_cast<uint8_t>(i * 3);
    struct pktDesc txDesc = packetDesc(&txPkt, len);

    mode.enable();
    REQUIRE(mode.addPacketTx(&txDesc) == 0);
    for (int i = 0; (i < 20) && (txDesc.status != PKT_STATUS_DONE); i++)
        mode.update(&status, false);
    REQUIRE(txDesc.status == PKT_STATUS_DONE);
    CHECK(modem.drains == 1);

    // Preamble, LSF, the packet's frames, EOT: what FrameEncoder makes. The
    // LSF is checked by its fields, the rest byte for byte
    FrameEncoder enc;
    PacketFramer framer;
    PacketFrame pf;
    std::vector<frame_t> want(4);
    frame_t frame;

    for (auto &f : want)
        f.fill(0x77);
    LinkSetupFrame lsf = testLsf(DATAMODE_PACKET);
    enc.encodeLsf(lsf, frame);
    want.push_back(frame);
    REQUIRE(framer.init(txPkt.payload, len));
    bool last;
    do {
        last = framer.nextFrame(pf);
        enc.encodePacketFrame(pf, frame);
        want.push_back(frame);
    } while (!last);
    enc.encodeEotFrame(frame);
    want.push_back(frame);

    REQUIRE(modem.tx.size() == want.size());
    std::vector<frame_t> got(want.size());
    for (size_t i = 0; i < want.size(); i++)
        std::memcpy(got[i].data(), &modem.tx[i][2 + TXS_DIBITS], FRAME_BYTES);

    FrameDecoder dec;
    REQUIRE(dec.decodeFrame(hardSoft(got[4])) == FrameType::LINK_SETUP);
    LinkSetupFrame sentLsf = dec.getLsf();
    REQUIRE(sentLsf.valid());
    CHECK(std::strcmp(sentLsf.getSource(), "N0CALL") == 0);
    CHECK(sentLsf.getDestination().isSpecial());
    CHECK(sentLsf.getType().fields.dataMode == DATAMODE_PACKET);

    for (size_t i = 0; i < want.size(); i++) {
        if (i != 4)
            CHECK(got[i] == want[i]);
    }

    mode.disable();
}

TEST_CASE("M17 remote modem: OpMode_M17 stays off without the modem",
          "[m17][remote]")
{
    resetModem();
    modem.available = false;
    OpMode_M17 mode;
    rtxStatus_t status = m17Status();

    static struct m17Packet txPkt;
    std::strcpy(txPkt.src, "N0CALL");
    std::strcpy(txPkt.dst, M17_BROADCAST_CALLSIGN);
    struct pktDesc txDesc = packetDesc(&txPkt, 10);

    mode.enable();
    REQUIRE(mode.addPacketTx(&txDesc) == 0);
    mode.update(&status, true);
    mode.update(&status, false);

    CHECK(status.opStatus == OFF);
    CHECK(!modem.started);
    CHECK(modem.tx.empty());
    CHECK(txDesc.status == PKT_STATUS_ERROR);
    CHECK(txDesc.res == -ENODEV);

    // The modem comes up: the mode starts receiving
    modem.available = true;
    mode.update(&status, false);
    CHECK(status.opStatus == RX);

    mode.disable();
}

TEST_CASE("M17 remote modem: a missed syncword's guess", "[m17][remote]")
{
    resetModem();
    FrameEncoder enc;
    FrameDecoder dec;
    RemoteDemodulator demod;
    LinkSetupFrame lsf = testLsf(DATAMODE_PACKET);
    PacketFrame pf;
    frame_t frame;
    const uint8_t guessPacket = RXK_PACKET << RXK_GUESS_SHIFT;
    const uint8_t guessStream = RXK_STREAM << RXK_GUESS_SHIFT;

    demod.init();
    demod.startBasebandSampling();

    // Right after the LSF the lock has shown no data syncword: the modem's
    // guess decides, where a stream was assumed before
    enc.encodeLsf(lsf, frame);
    receiveFrame(frame, RXK_LSF | RXK_NEW_LOCK, 0);
    enc.encodePacketFrame(pf, frame);
    receiveFrame(frame, RXK_NONE | guessPacket, 1);
    REQUIRE(nextFrame(demod));
    CHECK(dec.decodeFrame(demod.getSoftFrame()) == FrameType::LINK_SETUP);
    REQUIRE(nextFrame(demod));
    CHECK(dec.decodeFrame(demod.getSoftFrame()) == FrameType::PACKET);

    // Once the lock showed its kind, that wins over the guess
    receiveFrame(frame, RXK_PACKET, 2);
    receiveFrame(frame, RXK_NONE | guessStream, 3);
    REQUIRE(nextFrame(demod));
    REQUIRE(nextFrame(demod));
    CHECK(dec.decodeFrame(demod.getSoftFrame()) == FrameType::PACKET);

    // A new lock forgets it; without a guess, a stream is assumed
    LinkSetupFrame voiceLsf = testLsf(DATAMODE_STREAM);
    enc.encodeLsf(voiceLsf, frame);
    receiveFrame(frame, RXK_LSF | RXK_NEW_LOCK, 4);
    enc.encodeStreamFrame(testPayload(0), frame, false);
    receiveFrame(frame, RXK_NONE, 5);
    CHECK(!demod.update()); // the new lock's turn
    REQUIRE(nextFrame(demod));
    REQUIRE(nextFrame(demod));
    CHECK(dec.decodeFrame(demod.getSoftFrame()) == FrameType::STREAM);
    CHECK(dec.streamFrameValid());

    demod.terminate();
}

TEST_CASE("M17 remote modem: the DSP's status, NAK and guess messages",
          "[m17][remote]")
{
    // Protocol 0.2: the first 22 bytes only
    std::vector<uint8_t> p(ST_LEN, 0);
    p[ST_PROTO] = 0;
    p[ST_PROTO + 1] = 2;
    p[ST_MODE] = MODE_M17;
    p[ST_FLAGS] = STF_CODECS_ON | STF_I2S2_CLOCK;
    p[ST_I2S2_HZ] = 0x80;       // 48000
    p[ST_I2S2_HZ + 1] = 0xBB;
    p[ST_MCBSP_FRAMES + 2] = 1; // 65536
    p[ST_LINK_ERRORS] = 7;
    struct dspStatus st;
    CHECK(dspM17_parseStatus(p.data(), ST_LEN_0_2 - 1, &st) == -EINVAL);
    REQUIRE(dspM17_parseStatus(p.data(), ST_LEN_0_2, &st) == 0);
    CHECK(!st.extended);
    CHECK(st.minor == 2);
    CHECK(st.mode == MODE_M17);
    CHECK(st.i2s2Hz == 48000);
    CHECK(st.mcbspFrames == 65536);
    CHECK(st.linkErrors == 7);

    // Protocol 0.3: the counters after it
    p[ST_PROTO + 1] = 3;
    p[ST_LINK_DROPS] = 1;
    p[ST_RXS_DROPS] = 2;
    p[ST_TXS_GAPS] = 3;
    p[ST_M17_LOCKS + 2] = 4; // band B
    p[ST_M17_VERIFIED] = 5;  // band A
    p[ST_M17_DROPS + 3] = 1; // band B, 256
    p[ST_M17_POL] = POL_RX_B | POL_TX;
    REQUIRE(dspM17_parseStatus(p.data(), ST_LEN_0_3, &st) == 0);
    CHECK(st.extended);
    CHECK(!st.flash);
    CHECK(st.linkDrops == 1);
    CHECK(st.rxsDrops == 2);
    CHECK(st.txsGaps == 3);
    CHECK(st.locks[0] == 0);
    CHECK(st.locks[1] == 4);
    CHECK(st.verified[0] == 5);
    CHECK(st.held[1] == 256);
    CHECK(st.pol == (POL_RX_B | POL_TX));

    // Protocol 0.4: the boot flash's CRC-32
    p[ST_PROTO + 1] = 4;
    p[ST_FLAGS] |= STF_FLASH_CRC;
    p[ST_FLASH_CRC] = 0x4A;
    p[ST_FLASH_CRC + 1] = 0xCE;
    p[ST_FLASH_CRC + 2] = 0xB3;
    p[ST_FLASH_CRC + 3] = 0x30;
    REQUIRE(dspM17_parseStatus(p.data(), ST_LEN_0_5, &st) == 0);
    CHECK(st.extended);
    CHECK(st.flash);
    CHECK(!st.pcm);
    CHECK(st.flashCrc == 0x30B3CE4Au);
    CHECK((st.flags & STF_FLASH_CRC) != 0);
    CHECK(st.pol == (POL_RX_B | POL_TX));

    // Protocol 0.6: the speaker player and the mic
    p[ST_PROTO + 1] = 6;
    p[ST_PCM_STATE] = PCMS_ON | PCMS_PLAYING | PCMS_ROOM;
    p[ST_PCM_FILL] = 12;
    p[ST_PCM_FRAMES + 1] = 2; // 512
    p[ST_PCM_DROPS] = 3;
    p[ST_PCM_UNDERRUNS] = 4;
    p[ST_PCM_GAPS] = 5;
    p[ST_MIC_FRAMES + 3] = 1; // 1 << 24
    p[ST_MIC_DROPS + 1] = 1;  // 256
    REQUIRE(dspM17_parseStatus(p.data(), ST_LEN_0_6V, &st) == 0);
    CHECK(st.pcm);
    CHECK(st.flashCrc == 0x30B3CE4Au);
    CHECK(st.pcmState == (PCMS_ON | PCMS_PLAYING | PCMS_ROOM));
    CHECK(st.pcmFill == 12);
    CHECK(st.pcmFrames == 512);
    CHECK(st.pcmDrops == 3);
    CHECK(st.pcmUnderruns == 4);
    CHECK(st.pcmGaps == 5);
    CHECK(st.micFrames == (1u << 24));
    CHECK(st.micDrops == 256);

    const uint8_t nak[2] = { OP_TX_SYMBOLS, NAK_NOT_READY };
    uint8_t op, reason;
    REQUIRE(dspM17_parseNak(nak, sizeof(nak), &op, &reason) == 0);
    CHECK(op == OP_TX_SYMBOLS);
    CHECK(reason == NAK_NOT_READY);
    CHECK(dspM17_parseNak(nak, 1, &op, &reason) == -EINVAL);

    // The guess comes with a missed syncword only, and only stream or packet
    uint8_t rx[RXS_SYMBOLS + RX_M17_SYMBOLS] = {};
    struct m17ModemFrame f;
    uint8_t band, seq;
    rx[RXS_BAND] = 1;
    rx[RXS_KIND] = RXK_NONE | (RXK_PACKET << RXK_GUESS_SHIFT);
    REQUIRE(dspM17_parseRx(rx, sizeof(rx), &f, &band, &seq) == 0);
    CHECK(band == 1);
    CHECK(f.sync == M17_MODEM_SYNC_NONE);
    CHECK(f.guess == M17_MODEM_SYNC_PACKET);
    rx[RXS_KIND] = RXK_NONE | (RXK_LSF << RXK_GUESS_SHIFT);
    REQUIRE(dspM17_parseRx(rx, sizeof(rx), &f, &band, &seq) == 0);
    CHECK(f.guess == M17_MODEM_SYNC_NONE);
    rx[RXS_KIND] = RXK_STREAM | (RXK_PACKET << RXK_GUESS_SHIFT);
    REQUIRE(dspM17_parseRx(rx, sizeof(rx), &f, &band, &seq) == 0);
    CHECK(f.sync == M17_MODEM_SYNC_STREAM);
    CHECK(f.guess == M17_MODEM_SYNC_NONE);
}

TEST_CASE("M17 remote modem: a modem that may not transmit", "[m17][remote]")
{
    resetModem();
    modem.refuse = true;
    RemoteModulator mod;
    frame_t frame;
    frame.fill(0);

    // The first frame refused ends the transmission at once: no 200 ms
    // retries, nothing later goes out, no drain
    mod.init();
    REQUIRE(mod.start());
    CHECK(!mod.sendPreamble());
    CHECK(!mod.sendFrame(frame));
    mod.stop();
    CHECK(modem.tx.empty());
    CHECK(modem.drains == 0);

    // A modem with no room for five frames' time ends it as well
    modem.refuse = false;
    modem.busy = 1000;
    REQUIRE(mod.start());
    CHECK(!mod.sendFrame(frame));
    CHECK(!mod.sendFrame(frame));
    CHECK(modem.busy > 800); // the second did not wait
    mod.stop();
    CHECK(modem.drains == 0);

    // The modem stopping under a transmission too
    modem.busy = 0;
    REQUIRE(mod.start());
    CHECK(mod.sendFrame(frame));
    m17modem_stop();
    CHECK(!mod.sendFrame(frame));
    mod.stop();
    CHECK(modem.tx.size() == 1);

    // OpMode_M17 hands the packet back and goes back to receiving
    resetModem();
    modem.refuse = true;
    OpMode_M17 mode;
    rtxStatus_t status = m17Status();
    static struct m17Packet txPkt;
    std::strcpy(txPkt.src, "N0CALL");
    std::strcpy(txPkt.dst, M17_BROADCAST_CALLSIGN);
    struct pktDesc txDesc = packetDesc(&txPkt, 10);

    mode.enable();
    REQUIRE(mode.addPacketTx(&txDesc) == 0);
    for (int i = 0; (i < 5) && (txDesc.status == PKT_STATUS_SUBMITTED); i++)
        mode.update(&status, false);
    CHECK(txDesc.status == PKT_STATUS_ERROR);
    CHECK(txDesc.res == -EIO);
    CHECK(modem.tx.empty());
    CHECK(modem.drains == 0);
    mode.update(&status, false);
    CHECK(status.opStatus == RX);
    mode.disable();
}

TEST_CASE("M17 remote modem: a packet on a TX-disabled channel",
          "[m17][remote]")
{
    resetModem();
    OpMode_M17 mode;
    rtxStatus_t status = m17Status();
    status.txDisable = 1;
    status.pttDisable = 1;
    static struct m17Packet txPkt;
    std::strcpy(txPkt.src, "N0CALL");
    std::strcpy(txPkt.dst, M17_BROADCAST_CALLSIGN);
    struct pktDesc txDesc = packetDesc(&txPkt, 10);

    // Refused, and the mode receives again instead of waiting in OFF
    mode.enable();
    mode.update(&status, true);
    REQUIRE(status.opStatus == RX);
    REQUIRE(mode.addPacketTx(&txDesc) == 0);
    for (int i = 0; i < 4; i++)
        mode.update(&status, false);
    CHECK(txDesc.status == PKT_STATUS_ERROR);
    CHECK(txDesc.res == -EPERM);
    CHECK(modem.tx.empty());
    CHECK(status.opStatus == RX);
    mode.disable();
}

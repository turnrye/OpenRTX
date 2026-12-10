/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Tests of the CAT debug commands (CONFIG_CAT_DEBUG): dispatch to the
 * registered commands, their parameters, calls on the RTX thread and the
 * debug lines the radio sends on its own, and the station list read on the
 * UI thread.
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <thread>

#include "core/baseband_capture.h"
#include "core/cat/cat.h"
#include "core/cat/debug.hpp"
#include "core/dmr_audio.h"
#include "core/stations.h"
#include "core/utils.h"
#include "interfaces/delays.h"
#include "protocols/DMR/CsbkService.h"
#include "rtx/rtx.h"

/**
 * Loopback of the link: what the host sends and what the radio answers.
 */
using Text = std::array<char, 1024>;

static Text hostToRadio;
static size_t hostToRadioLen;
static size_t hostToRadioPos;
static Text radioToHost;
static size_t radioToHostLen;

/**
 * Read of the loopback device: the bytes the host sent.
 *
 * @param buf: destination buffer.
 * @param len: size of buf.
 * @return number of bytes read.
 */
static ssize_t loopRead(void *buf, size_t len)
{
    size_t count = std::min(len, hostToRadioLen - hostToRadioPos);

    memcpy(buf, &hostToRadio[hostToRadioPos], count);
    hostToRadioPos += count;
    return count;
}

/**
 * Write of the loopback device: collect what the radio sends.
 *
 * @param buf: bytes to send.
 * @param len: number of bytes.
 * @return number of bytes written.
 */
static ssize_t loopWrite(const void *buf, size_t len)
{
    size_t count = std::min(len, radioToHost.size() - 1 - radioToHostLen);

    memcpy(&radioToHost[radioToHostLen], buf, count);
    radioToHostLen += count;
    return count;
}

static const struct chardev_ops loopDev = {
    .init = nullptr,
    .read = loopRead,
    .write = loopWrite,
};

/**
 * Send commands to the radio and collect what it sends back.
 *
 * @param cmds: commands as the host writes them.
 * @return what the radio sent.
 */
static Text cat(const char *cmds)
{
    hostToRadioLen = strlen(cmds);
    hostToRadioPos = 0;
    memcpy(hostToRadio.data(), cmds, hostToRadioLen);
    radioToHost = {};
    radioToHostLen = 0;

    do {
        cat_task(1);
    } while (hostToRadioPos < hostToRadioLen);

    return radioToHost;
}

/**
 * Check what the radio sends back to commands.
 *
 * @param cmds: commands as the host writes them.
 * @param expected: what the radio must send.
 * @return true if the radio sent exactly that.
 */
static bool answers(const char *cmds, const char *expected)
{
    return strcmp(cat(cmds).data(), expected) == 0;
}

/**
 * Registers of a pretend chip, which only the RTX thread may touch.
 */
static std::array<uint8_t, 256> chipRegs;
static std::atomic<bool> onRtxThread;

/**
 * ZZT1: read (ZZT1<reg>;) or write (ZZT1<reg> <value>;) a register of the
 * pretend chip, on the RTX thread.
 */
static int testCommand(const CatRequest &req, CatAnswer &answer)
{
    std::array<uint32_t, 2> arg;
    int count = cat_debugParseHex(req, arg.data(), arg.size());
    if ((count < 1) || (arg[0] > 0xFF))
        return -EINVAL;

    uint8_t value = 0;
    int ret = cat_debugOnRtx([count, &arg, &value]() {
        if (onRtxThread == false)
            return -EFAULT;

        if (count == 2)
            chipRegs[arg[0]] = arg[1];
        else
            value = chipRegs[arg[0]];

        return 0;
    });

    if ((ret < 0) || (count == 2))
        return ret;

    answer.append("ZZT1", 4);
    answer.appendNumber(arg[0], 2, 16);
    answer.append(' ');
    answer.appendNumber(value, 2, 16);
    return 0;
}

static CatDebugCommand testCmd = { { 'T', '1' }, testCommand, nullptr };
static CatDebugCommand otherCmd = { { 'T', '2' }, testCommand, nullptr };
static CatDebugCommand clashCmd = { { 'T', '1' }, testCommand, nullptr };

/**
 * Run the RTX thread's side of the debug calls while in scope.
 */
class RtxThread
{
public:
    RtxThread() : running(true), thread([this]() { loop(); })
    {
    }

    ~RtxThread()
    {
        running = false;
        thread.join();
    }

private:
    void loop()
    {
        onRtxThread = true;
        while (running) {
            cat_debugService();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        onRtxThread = false;
    }

    std::atomic<bool> running;
    std::thread thread;
};

TEST_CASE("CAT debug commands are listed and dispatched", "[cat][debug]")
{
    REQUIRE(cat_init(&loopDev) == 0);

    cat_debugRegister(testCmd);
    cat_debugRegister(otherCmd);
    cat_debugRegister(testCmd);
    cat_debugRegister(clashCmd);

    SECTION("Registered once each, a taken name ignored")
    {
        // Test cases run in any order, and so register in any order; CAT
        // registers its own commands as well, more than a page holds
        size_t t1 = 0;
        size_t t2 = 0;
        size_t pages = 0;
        for (const char page : { '0', '1', '2', '3', '4', '5', '6', '7' }) {
            char cmd[] = "ZZ0;";
            cmd[2] = page;
            Text list = cat(cmd);
            const char *names = list.data();
            const size_t len = strlen(names);
            REQUIRE(strncmp(names, cmd, 3) == 0);
            REQUIRE(names[len - 1] == ';');
            REQUIRE(len <= (3 + (2 * 22) + 1));
            if (len == 4)
                break;

            pages++;
            for (size_t i = 3; (i + 2) < len; i += 2) {
                t1 += (strncmp(&names[i], "T1", 2) == 0) ? 1 : 0;
                t2 += (strncmp(&names[i], "T2", 2) == 0) ? 1 : 0;
            }
        }
        REQUIRE(pages > 1);
        REQUIRE(t1 == 1);
        REQUIRE(t2 == 1);

        // ZZ; is the first page
        REQUIRE(strcmp(cat("ZZ;").data(), cat("ZZ0;").data()) == 0);
        REQUIRE(answers("ZZG;", "?;"));
    }

    SECTION("Unknown or incomplete commands answer an error")
    {
        REQUIRE(answers("ZZT9;", "?;"));
        REQUIRE(answers("ZZT;", "?;"));
        REQUIRE(answers("ZZT1;", "?;"));
    }
}

TEST_CASE("CAT debug parameters are hexadecimal numbers", "[cat][debug]")
{
    std::array<uint32_t, 2> arg = {};

    auto parse = [&arg](const char *text) {
        CatRequest req = { text, strlen(text), 0 };
        return cat_debugParseHex(req, arg.data(), arg.size());
    };

    REQUIRE(parse("") == 0);
    REQUIRE(parse(" 1f  A0 ") == 2);
    REQUIRE(arg[0] == 0x1F);
    REQUIRE(arg[1] == 0xA0);
    REQUIRE(parse("10") == 1);

    REQUIRE(parse("1 2 3") == -EINVAL);
    REQUIRE(parse("-1") == -EINVAL);
    REQUIRE(parse("1G") == -EINVAL);
    REQUIRE(parse("100000000") == -EINVAL);
    REQUIRE(parse("FFFFFFFF") == 1);
    REQUIRE(arg[0] == 0xFFFFFFFF);
    REQUIRE(parse("012345678901234567890123456789012") == -EINVAL);
}

TEST_CASE("CAT debug commands run on the RTX thread", "[cat][debug]")
{
    REQUIRE(cat_init(&loopDev) == 0);
    cat_debugRegister(testCmd);

    SECTION("Reads and writes reach the chip from the RTX thread")
    {
        RtxThread rtx;

        REQUIRE(answers("ZZT110 3F;ZZT110;", "ZZT110 3F;"));
        REQUIRE(chipRegs[0x10] == 0x3F);
    }

    SECTION("A call the RTX thread never takes times out")
    {
        REQUIRE(answers("ZZT110;", "?;"));

        // Nothing left queued for a late RTX thread
        chipRegs[0x10] = 0;
        cat_debugService();
        REQUIRE(chipRegs[0x10] == 0);
    }
}

TEST_CASE("CAT debug lines go out with the answers", "[cat][debug]")
{
    static constexpr char LINE[] = "T2 0123456789012345678901234567890123456789"
                                   "0123456789012345678901234567890123456789";

    REQUIRE(cat_init(&loopDev) == 0);

    SECTION("Queued lines after the answers")
    {
        cat_debugEmit("T2 A", 4);
        cat_debugEmit("T2 B", 4);

        REQUIRE(answers("ZZT9;", "?;ZZT2 A;ZZT2 B;"));
        REQUIRE(answers("ZZT9;", "?;"));
    }

    SECTION("Lines that do not fit are dropped and counted")
    {
        static constexpr size_t LEN = sizeof(LINE) - 1;
        std::array<char, 1024> expected = {};

        // Five lines fit in 512 characters, each sent as ZZ<line>;
        for (size_t i = 0; i < 8; i++)
            cat_debugEmit(LINE, LEN);

        for (size_t i = 0; i < 5; i++) {
            strcat(expected.data(), "ZZ");
            strcat(expected.data(), LINE);
            strcat(expected.data(), ";");
        }

        strcat(expected.data(), "ZZ!00003;");
        REQUIRE(answers("", expected.data()));
    }
}

/**
 * Put the talker alias and position of a DMR call in the RTX status, as the
 * DMR mode does.
 *
 * @param alias: talker alias, UTF-8.
 * @param done: whether the alias is complete.
 */
static void dmrTalker(const char *alias, bool done)
{
    static pthread_mutex_t rtxMutex = PTHREAD_MUTEX_INITIALIZER;
    static rtxStatus_t cfg;

    rtx_init(&rtxMutex);
    memset(&cfg, 0, sizeof(cfg));
    cfg.opMode = OPMODE_NONE;
    strncpy(cfg.dmrRxAlias, alias, sizeof(cfg.dmrRxAlias) - 1);
    cfg.dmrRxAliasDone = done ? 1 : 0;
    cfg.dmrRxGpsValid = 1;
    cfg.dmrRxLatitude = 35149502;
    cfg.dmrRxLongitude = -90048999;
    cfg.dmrRxPosError = DMR_POS_ERROR_20M;
    rtx_configure(&cfg);
    rtx_task();
}

TEST_CASE("CAT debug reports the DMR talker alias and position", "[cat][debug]")
{
    REQUIRE(cat_init(&loopDev) == 0);
    RtxThread rtx;

    SECTION("The alias in hexadecimal chunks of 16 bytes")
    {
        dmrTalker("AB1CDE Ryan Turner, Memphis TN!", true);
        REQUIRE(
            answers("ZZRA0;", "ZZRA0 1 1F 414231434445205279616E205475726E;"));
        REQUIRE(
            answers("ZZRA1;", "ZZRA1 1 1F 65722C204D656D7068697320544E21;"));
        REQUIRE(answers("ZZRA2;", "ZZRA2 1 1F -;"));
        REQUIRE(answers("ZZRA3;", "ZZRA3 1 1F -;"));
    }

    SECTION("A partial alias, holding a ';'")
    {
        dmrTalker("\xC3\xBC;", false);
        REQUIRE(answers("ZZRA0;", "ZZRA0 0 03 C3BC3B;"));
    }

    SECTION("No chunk past the longest alias, and one at a time")
    {
        dmrTalker("", false);
        REQUIRE(answers("ZZRA0;", "ZZRA0 0 00 -;"));
        REQUIRE(answers("ZZRA4;", "?;"));
        REQUIRE(answers("ZZRA;", "?;"));
        REQUIRE(answers("ZZRA0 1;", "?;"));
    }

    SECTION("The position, as 32-bit two's complement millionths of a degree")
    {
        dmrTalker("", false);
        REQUIRE(answers("ZZRG;", "ZZRG 1 021856BE FAA1F619 1;"));
        REQUIRE(answers("ZZRG0;", "?;"));
    }
}

TEST_CASE("CAT debug counts the DMR voice frames", "[cat][debug]")
{
    REQUIRE(cat_init(&loopDev) == 0);
    cat_debugRtxInit();
    RtxThread rtx;
    REQUIRE(answers("ZZCL;", ""));
    REQUIRE(answers("ZZRV;", "ZZRV 0000 0000 0000 0000 0000;"));

    // Frames of a call, with no playback running: counted, then refused
    const std::array<uint8_t, DMR_CODEC_FRAME_BYTES> frame = {};
    for (size_t i = 0; i < 3; i++)
        dmrAudio_pushFrame(frame.data());
    REQUIRE(answers("ZZRV;", "ZZRV 0003 0003 0000 0000 0000;"));

    REQUIRE(answers("ZZCL;", ""));
    REQUIRE(answers("ZZRV;", "ZZRV 0000 0000 0000 0000 0000;"));
    REQUIRE(answers("ZZRV1;", "?;"));
}

/**
 * Put a position reported in DMR packet data in the RTX status, as the DMR
 * mode does.
 */
static void dmrDataPosition()
{
    static pthread_mutex_t rtxMutex = PTHREAD_MUTEX_INITIALIZER;
    static rtxStatus_t cfg;

    rtx_init(&rtxMutex);
    memset(&cfg, 0, sizeof(cfg));
    cfg.opMode = OPMODE_NONE;
    cfg.dmrDataPosValid = 1;
    cfg.dmrDataSrcId = 2357322;
    cfg.dmrDataLatitude = 35149502;
    cfg.dmrDataLongitude = -90048999;
    rtx_configure(&cfg);
    rtx_task();
}

TEST_CASE("CAT debug reads and sends DMR packet data", "[cat][debug]")
{
    REQUIRE(cat_init(&loopDev) == 0);
    RtxThread rtx;

    SECTION("The position reported")
    {
        dmrDataPosition();
        REQUIRE(answers("ZZDG;", "ZZDG 1 23F84A 021856BE FAA1F619;"));
        REQUIRE(answers("ZZDG0;", "?;"));
    }

    SECTION("No text outside the DMR mode")
    {
        REQUIRE(answers("ZZDH;", "?;"));
        REQUIRE(answers("ZZDT0;", "?;"));
        REQUIRE(answers("ZZDT18;", "?;"));
    }

    SECTION("The text to send is built in pieces")
    {
        REQUIRE(answers("ZZDA;ZZDQ;", "ZZDQ 0 00000000;"));
        REQUIRE(answers("ZZDS 9 1 0 0 0;", "?;")); // Nothing to send
        REQUIRE(answers("ZZDA48656C6C6F;", ""));
        REQUIRE(answers("ZZDA2C20776F726C64212048656C6C6F;", "")); // 14
        REQUIRE(answers("ZZDA486;", "?;"));
        REQUIRE(answers("ZZDA4G;", "?;"));
        REQUIRE(answers("ZZDS 9 1 0;", "?;"));

        // Not taken outside the DMR mode, and left free to try again
        REQUIRE(answers("ZZDS 9 1 0 0 0;", "?;"));
        REQUIRE(answers("ZZDQ;", "ZZDQ 0 00000000;"));
    }
}

/**
 * Put the last DMR signalling services sent and heard in the RTX status, as
 * the DMR mode does.
 */
static void dmrServices()
{
    static pthread_mutex_t rtxMutex = PTHREAD_MUTEX_INITIALIZER;
    static rtxStatus_t cfg;

    rtx_init(&rtxMutex);
    memset(&cfg, 0, sizeof(cfg));
    cfg.opMode = OPMODE_NONE;
    cfg.dmrSvcTxKind = DMR_SERVICE_RADIO_CHECK;
    cfg.dmrSvcTxResult = DMR_SERVICE_ANSWERED;
    cfg.dmrSvcTxDstId = 1234567;
    cfg.dmrSvcRxSeq = 0x2A;
    cfg.dmrSvcRxKind = DMR_SERVICE_EMERGENCY_ALARM;
    cfg.dmrSvcRxSrcId = 3101003;
    cfg.dmrSvcRxDstId = 9;
    rtx_configure(&cfg);
    rtx_task();
}

TEST_CASE("CAT debug sends and reports the DMR signalling services",
          "[cat][debug]")
{
    REQUIRE(cat_init(&loopDev) == 0);
    RtxThread rtx;
    dmrServices();

    SECTION("The last sent and the last heard")
    {
        REQUIRE(answers("ZZSR;", "ZZSR 1 2 12D687;"));
        REQUIRE(answers("ZZSH;", "ZZSH 2A 3 2F514B 000009;"));
        REQUIRE(answers("ZZSR1;", "?;"));
    }

    SECTION("Nothing is sent outside the DMR mode, nor to no radio")
    {
        REQUIRE(answers("ZZSC12D687;", "?;"));
        REQUIRE(answers("ZZSA12D687;", "?;"));
        REQUIRE(answers("ZZSE;", "?;"));
        REQUIRE(answers("ZZSC;", "?;"));
        REQUIRE(answers("ZZSC0;", "?;"));
        REQUIRE(answers("ZZSA1000000;", "?;"));
        REQUIRE(answers("ZZSE1;", "?;"));
    }
}

/**
 * Run the UI thread's side of the station list calls while in scope.
 */
class UiThread
{
public:
    UiThread() : running(true), thread([this]() { loop(); })
    {
    }

    ~UiThread()
    {
        running = false;
        thread.join();
    }

private:
    void loop()
    {
        while (running) {
            cat_debugStationsService();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    std::atomic<bool> running;
    std::thread thread;
};

TEST_CASE("CAT debug reads the station list", "[cat][debug][stations]")
{
    REQUIRE(cat_init(&loopDev) == 0);
    REQUIRE(stations_init() == 0);
    UiThread ui;

    // Heard long enough ago for the age to read FFFF
    const uint32_t then = static_cast<uint32_t>(getTick() / 1000) - 100000;

    SECTION("An empty list")
    {
        REQUIRE(answers("ZZSL;", "ZZSL 00;"));
        REQUIRE(answers("ZZSL0;", "?;"));
        REQUIRE(answers("ZZST0 0;", "?;"));
    }

    SECTION("A DMR station with its alias and position")
    {
        struct station *s = stations_update("2357322", STATION_CARRIER_DMR,
                                            then);
        REQUIRE(s != nullptr);
        s->valid = STATION_HAS_POSITION;
        s->latitude = 35149502;
        s->longitude = -90048999;
        strcpy(s->text, "AB1CDE Ryan Turner, Memphis TN!");
        stations_update("N0CALL", STATION_CARRIER_M17, then);

        REQUIRE(answers("ZZSL;", "ZZSL 02;"));
        REQUIRE(
            answers("ZZSL1;", "ZZSL01 1 2 01 FFFF 021856BE FAA1F619 2357322;"));
        REQUIRE(
            answers("ZZSL0;", "ZZSL00 0 1 00 FFFF 00000000 00000000 N0CALL;"));
        REQUIRE(answers("ZZST1 0;",
                        "ZZST01 0 1F 414231434445205279616E205475726E;"));
        REQUIRE(
            answers("ZZST1 1;", "ZZST01 1 1F 65722C204D656D7068697320544E21;"));
        REQUIRE(answers("ZZST1 2;", "ZZST01 2 1F -;"));
        REQUIRE(answers("ZZST1 3;", "?;"));
        REQUIRE(answers("ZZST0 0;", "ZZST00 0 00 -;"));
        REQUIRE(answers("ZZST1;", "?;"));
        REQUIRE(answers("ZZSL2;", "?;"));
    }

    stations_terminate();
}

TEST_CASE("CAT debug reports the TETRA receiver, idle", "[cat][debug]")
{
    REQUIRE(cat_init(&loopDev) == 0);
    cat_debugRtxInit();
    RtxThread rtx;

    // Not in TETRA: no flag set, no cell, no call, no offset
    REQUIRE(answers("ZZTS;", "ZZTS 0000000 000 0000 00 000000 000000 0000;"));
    REQUIRE(answers("ZZTS1;", "?;"));
    REQUIRE(answers("ZZTC;", "ZZTC 000000 000000 000000 0000;"));
    REQUIRE(
        answers("ZZTA;", "ZZTA 000000 000000 000000 000000 000000 000000;"));

    // No recording, and none can start out of the mode
    REQUIRE(answers("ZZTL;", "ZZTL 0000 0000 0000 0000 0000 0000 0000 0000;"));
    REQUIRE(answers("ZZTD;", "ZZTD 000000 00 00 000000 00 000;"));
    REQUIRE(answers("ZZTB;", "?;"));
}

TEST_CASE("CAT debug clears the counters and reports the system",
          "[cat][debug]")
{
    REQUIRE(cat_init(&loopDev) == 0);
    cat_debugRtxInit();
    RtxThread rtx;

    SECTION("ZZCL is silent and the counters read from zero")
    {
        REQUIRE(answers("ZZCL;", ""));
        REQUIRE(answers("ZZPU;", "ZZPU 0000 0000 0000 0000 0000 000;"));
        REQUIRE(answers("ZZCL1;", "?;"));
    }

    SECTION("ZZSY: uptime, heap and RTX stack, fixed width")
    {
        Text sys = cat("ZZSY;");
        const char *text = sys.data();
        REQUIRE(strncmp(text, "ZZSY ", 5) == 0);
        // ZZSY, then 8, 6, 6, 6, 5 and 5 digits after a space each
        REQUIRE(strlen(text) == (4 + 9 + (3 * 7) + (2 * 6) + 1));
        REQUIRE(answers("ZZSY1;", "?;"));
    }
}

TEST_CASE("CAT debug records the baseband", "[cat][debug]")
{
    REQUIRE(cat_init(&loopDev) == 0);
    cat_debugRtxInit();
    RtxThread rtx;
    basebandCapture_free();

    SECTION("Nothing recorded, and bad lengths refused")
    {
        REQUIRE(answers("ZZBB;", "ZZBB 000000 000000 00000;"));
        REQUIRE(answers("ZZBB 0;", "?;"));
        REQUIRE(answers("ZZBB 17701;", "?;"));
        REQUIRE(answers("ZZBB 0 A;", "ZZBB ;"));
    }

    SECTION("Samples recorded up to the length asked for, then read back")
    {
        REQUIRE(answers("ZZBB C;", ""));
        basebandCapture_setRate(48000);
        const int16_t samples[] = { 1, -1, 2, -2, 3, -3, 4, -4 };
        basebandCapture_record(samples, ARRAY_SIZE(samples));
        REQUIRE(answers("ZZBB;", "ZZBB 000008 00000C 0BB80;"));
        basebandCapture_record(samples, ARRAY_SIZE(samples));
        REQUIRE(answers("ZZBB;", "ZZBB 00000C 00000C 0BB80;"));
        REQUIRE(answers("ZZBB 0 3;", "ZZBB 0001FFFF0002;"));
        REQUIRE(answers("ZZBB A 5;", "ZZBB 0002FFFE;"));
        REQUIRE(answers("ZZBB 0 B;", "?;"));
        basebandCapture_free();
        REQUIRE(answers("ZZBB;", "ZZBB 000000 000000 00000;"));
    }
}

TEST_CASE("CAT debug reports the transmitter", "[cat][debug]")
{
    REQUIRE(cat_init(&loopDev) == 0);
    cat_debugRtxInit();
    RtxThread rtx;

    // Nobody holds the PTT: who holds it, transmitting, barred, timed out,
    // the timeout and the time left
    Text tx = cat("ZZSP;");
    REQUIRE(strncmp(tx.data(), "ZZSP 0 0 ", 9) == 0);
    REQUIRE(strlen(tx.data()) == (4 + (4 * 2) + (2 * 4) + 1));
    REQUIRE(answers("ZZSP1;", "?;"));
}

TEST_CASE("CAT debug reports the carriers the radio is tuned to",
          "[cat][debug]")
{
    static pthread_mutex_t rtxMutex = PTHREAD_MUTEX_INITIALIZER;
    static rtxStatus_t cfg;

    rtx_init(&rtxMutex);
    memset(&cfg, 0, sizeof(cfg));
    cfg.opMode = OPMODE_NONE;
    cfg.rxFrequency = 430012500;
    cfg.txFrequency = 439012500;
    rtx_configure(&cfg);
    rtx_task();

    REQUIRE(cat_init(&loopDev) == 0);
    cat_debugRtxInit();
    RtxThread rtx;

    // 430.0125 MHz and 439.0125 MHz in hexadecimal
    REQUIRE(answers("ZZFQ;", "ZZFQ 19A17854 1A2ACC94;"));
    REQUIRE(answers("ZZFQ1;", "?;"));
}

TEST_CASE("CAT debug presses keys", "[cat][debug]")
{
    REQUIRE(cat_init(&loopDev) == 0);
    cat_debugUiInit();

    REQUIRE(answers("ZZKP 1 0;", ""));
    REQUIRE(answers("ZZKP 1;", "?;"));
    REQUIRE(answers("ZZKP 0 0;", "?;"));
    REQUIRE(answers("ZZKP 20000000 0;", "?;"));
    REQUIRE(answers("ZZKP 1 2;", "?;"));
}

TEST_CASE("CAT debug ZZRP reports the P25 call fields", "[cat][debug]")
{
    REQUIRE(cat_init(&loopDev) == 0);
    cat_debugRtxInit();
    RtxThread rtx;

    // No P25 call: valid, source, destination, NAC, group, ALGID, emergency
    REQUIRE(answers("ZZRP;", "ZZRP 0 000000 000000 000 0 00 0;"));
    REQUIRE(answers("ZZRP1;", "?;"));
}

TEST_CASE("CAT debug reports the P25 control channel", "[cat][debug]")
{
    REQUIRE(cat_init(&loopDev) == 0);
    cat_debugRtxInit();
    RtxThread rtx;

    // No control channel received yet
    REQUIRE(answers("ZZPK;", "ZZPK 0 00000 000 000 00 00 00 00 -;"));
    REQUIRE(answers("ZZPG;", "ZZPG 00000000 00000000 0 0 000000 00000000;"));
    REQUIRE(answers("ZZPO;", "ZZPO 00000000;"));
    REQUIRE(answers("ZZPK1;", "?;"));
    REQUIRE(answers("ZZPG1;", "?;"));
    REQUIRE(answers("ZZPO1;", "?;"));

    // The receive audio counters, eight to a page
    REQUIRE(
        answers("ZZPA;", "ZZPA 0 0000 0000 0000 0000 0000 0000 0000 0000;"));
    REQUIRE(
        answers("ZZPA1;", "ZZPA 1 0000 0000 0000 0000 0000 0000 0000 0000;"));
    REQUIRE(answers("ZZPA2;", "ZZPA 2 0000;"));
    REQUIRE(answers("ZZPA3;", "?;"));

    // Nothing followed
    REQUIRE(answers("ZZPF;", "ZZPF 0 0000 0000 0000;"));
    REQUIRE(answers("ZZPE;", "ZZPE 0000 0000 0000 0000 0000;"));
    REQUIRE(answers("ZZPF1;", "?;"));
    REQUIRE(answers("ZZPE1;", "?;"));
}

TEST_CASE("CAT debug reports M17 and the bit errors", "[cat][debug][m17]")
{
    REQUIRE(cat_init(&loopDev) == 0);
    cat_debugRtxInit();
    RtxThread rtx;

    // Nothing received: no link setup, the counters at zero
    REQUIRE(answers("ZZMS;", "ZZMS 0 - - 0 0 0 0;"));
    REQUIRE(answers("ZZMC;", "ZZMC 0000 0000 0000 0000 0000 0000 0000 0000;"));
    REQUIRE(answers("ZZMS1;", "?;"));
    REQUIRE(answers("ZZMC1;", "?;"));

    // No mode with a count of its errors runs
    REQUIRE(answers("ZZRB;", "?;"));
    REQUIRE(answers("ZZRB1;", "?;"));
}

TEST_CASE("CAT debug reports and tunes D-STAR", "[cat][debug][dstar]")
{
    REQUIRE(cat_init(&loopDev) == 0);
    cat_debugRtxInit();
    RtxThread rtx;

    // No D-STAR transmission: the fields are blank, the counters at zero
    REQUIRE(answers("ZZXS;", "ZZXS 0                       ;"));
    REQUIRE(answers("ZZXR;", "ZZXR                   000000;"));
    REQUIRE(
        answers("ZZXM;", "ZZXM 0 0000000000000000000000000000000000000000;"));
    REQUIRE(answers("ZZXC;", "ZZXC 0000 0000 0000 0000 0000 0000 0000 0000;"));
    REQUIRE(answers("ZZXS1;", "?;"));
    REQUIRE(answers("ZZRX;", "?;"));

    // The modem tuning, the level within 1 to 7FFF
    REQUIRE(answers("ZZXT;", "ZZXT 2AA8 0 0;"));
    REQUIRE(answers("ZZXT 2000 1 0;ZZXT;", "ZZXT 2000 1 0;"));
    REQUIRE(answers("ZZXT 0 0 0;", "?;"));
    REQUIRE(answers("ZZXT 8000 0 0;", "?;"));
    REQUIRE(answers("ZZXT 2000 2 0;", "?;"));
    REQUIRE(answers("ZZXT 2AA8 0 0;ZZXT;", "ZZXT 2AA8 0 0;"));
}

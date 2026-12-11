/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <pthread.h>
#include <thread>

#include "core/cat/CatAnswer.hpp"
#include "core/cat/CatParser.hpp"
#include "core/cat/cat.h"
#include "core/call_session.h"
#include "core/cps.h"
#include "protocols/M17/MessageSource.h"
#include "core/messages.h"
#include "core/state.h"
#include "interfaces/delays.h"
#include "rtx/rtx.h"

/**
 * Text collected from a parser, an answer or the CAT link, null-terminated.
 */
using Text = std::array<char, 256>;

static Text hostToRadio;
static size_t hostToRadioLen;
static size_t hostToRadioPos;
static Text radioToHost;
static size_t radioToHostLen;

/**
 * Loopback device: the radio reads what the host sent.
 */
static ssize_t loopRead(void *buf, size_t len)
{
    size_t count = std::min(len, hostToRadioLen - hostToRadioPos);

    memcpy(buf, &hostToRadio[hostToRadioPos], count);
    hostToRadioPos += count;
    return count;
}

/**
 * Loopback device: the radio's answers go to the host.
 */
static ssize_t loopWrite(const void *buf, size_t len)
{
    memcpy(&radioToHost[radioToHostLen], buf, len);
    radioToHostLen += len;
    return len;
}

static const struct chardev_ops loopDev = {
    .init = nullptr,
    .read = loopRead,
    .write = loopWrite,
};

/**
 * Send commands to the radio and collect its answers.
 *
 * @param cmds: commands as the host writes them.
 * @param now: current time in milliseconds.
 * @return answers.
 */
static Text cat(const char *cmds, const long long now = 1)
{
    hostToRadioLen = strlen(cmds);
    hostToRadioPos = 0;
    memcpy(hostToRadio.data(), cmds, hostToRadioLen);
    radioToHost = {};
    radioToHostLen = 0;

    while (hostToRadioPos < hostToRadioLen)
        cat_task(now);

    return radioToHost;
}

/**
 * Check the answers to commands.
 *
 * @param cmds: commands as the host writes them.
 * @param expected: answers the radio must send.
 * @return true if the radio sent exactly the expected answers.
 */
static bool answers(const char *cmds, const char *expected)
{
    return strcmp(cat(cmds).data(), expected) == 0;
}

/**
 * Feed text to a parser and collect the commands it completes, each followed
 * by '|'.
 *
 * @param parser: parser under test.
 * @param text: bytes received from the link.
 * @return completed commands.
 */
static Text parse(CatParser &parser, const char *text)
{
    Text out = {};
    size_t len = 0;

    for (size_t i = 0; text[i] != '\0'; i++) {
        if (parser.push(text[i]) == false)
            continue;

        memcpy(&out[len], parser.data(), parser.size());
        len += parser.size();
        out[len++] = '|';
    }

    return out;
}

/**
 * Get the text of an answer.
 *
 * @param answer: answer.
 * @return answer text.
 */
static Text textOf(const CatAnswer &answer)
{
    Text out = {};

    memcpy(out.data(), answer.data(), answer.size());
    return out;
}

TEST_CASE("CAT parser splits commands on ';'", "[cat][parser]")
{
    CatParser parser;

    SECTION("Commands, empty commands and line ends")
    {
        REQUIRE(strcmp(parse(parser, ";;FA;\r\nMD0;ID").data(), "FA|MD0|")
                == 0);

        // The unfinished command carries on with the next bytes
        REQUIRE(strcmp(parse(parser, ";").data(), "ID|") == 0);
    }

    SECTION("A control byte discards the command in progress")
    {
        REQUIRE(strcmp(parse(parser, "I\001D;").data(), "D|") == 0);
    }

    SECTION("An overlong command completes empty")
    {
        char text[64];
        memset(text, 'A', 40);
        strcpy(&text[40], ";ID;");

        REQUIRE(strcmp(parse(parser, text).data(), "|ID|") == 0);
    }
}

TEST_CASE("CAT answer builds fixed-width fields", "[cat][answer]")
{
    CatAnswer answer;

    SECTION("Text and zero-padded numbers")
    {
        answer.append("FA", 2);
        answer.appendNumber(145500000, 9);
        answer.append('X');
        answer.appendNumber(7, 3);
        answer.finish();

        REQUIRE(strcmp(textOf(answer).data(), "FA145500000X007;") == 0);
    }

    SECTION("Digits beyond the width and text past the length are dropped")
    {
        answer.appendNumber(1234, 2);
        answer.append("ABCDEF", 3);
        answer.finish();

        REQUIRE(strcmp(textOf(answer).data(), "34ABC;") == 0);
    }

    SECTION("Hexadecimal numbers")
    {
        answer.appendNumber(0x3F, 4, 16);
        answer.appendNumber(0xABC, 2, 16);
        answer.finish();

        REQUIRE(strcmp(textOf(answer).data(), "003FBC;") == 0);
    }

    SECTION("A full answer still ends with ';'")
    {
        for (int i = 0; i < 100; i++)
            answer.append('A');
        answer.finish();

        REQUIRE(answer.size() == 49);
        REQUIRE(answer.data()[48] == ';');
    }
}

/**
 * Start CAT on the loopback, with a 145.500 MHz FM simplex channel.
 */
static void setUp()
{
    REQUIRE(cat_init(&loopDev) == 0);

    state.pttDisable = false;
    state.channel = channel_t();
    state.channel.mode = OPMODE_FM;
    state.channel.bandwidth = BW_25;
    state.channel.power = 1000;
    state.channel.rx_frequency = 145500000;
    state.channel.tx_frequency = 145500000;
}

TEST_CASE("CAT reads, silent sets and errors", "[cat][commands]")
{
    setUp();

    REQUIRE(answers("ID;", "ID0999;"));
    REQUIRE(answers("AI;AI0;", "AI0;"));
    REQUIRE(answers("AI1;", "?;"));
    REQUIRE(answers("PS;PS1;", "PS1;"));
    REQUIRE(answers("PS0;", "?;"));
    REQUIRE(answers("FA;", "FA145500000;"));
    REQUIRE(answers("IF;", "IF000145500000+000000400000;"));
    REQUIRE(answers("XX;", "?;"));
    REQUIRE(answers("F;", "?;"));
    REQUIRE(answers("FA1;", "?;"));
    REQUIRE(answers("ID1;", "?;"));
    REQUIRE(answers("ZV;", "ZV" GIT_VERSION ";"));
    REQUIRE(answers("ZR;", "ZR000;"));
}

TEST_CASE("CAT frequency, repeater shift and offset", "[cat][commands]")
{
    setUp();

    SECTION("FA keeps the shift, OS and EX set it")
    {
        REQUIRE(answers("FA146940000;", ""));
        REQUIRE(state.channel.tx_frequency == 146940000);
        REQUIRE(answers("OS02;OS0;", "OS02;"));
        REQUIRE(state.channel.tx_frequency == 146340000);
        REQUIRE(answers("EX082;", "EX0820600;"));

        // The offset follows the frequency
        REQUIRE(answers("FA146760000;", ""));
        REQUIRE(state.channel.tx_frequency == 146160000);

        // Hamlib sends four digits of kHz for every band
        REQUIRE(answers("EX0820500;", ""));
        REQUIRE(state.channel.tx_frequency == 146260000);
        REQUIRE(answers("ZO;", "ZO000500000;"));
        REQUIRE(answers("ZO1234567;OS01;", ""));
        REQUIRE(state.channel.tx_frequency == 146760000 + 1234567);

        // One offset for every band, five digits in the 430 MHz menu
        REQUIRE(answers("FA446000000;", ""));
        REQUIRE(state.channel.tx_frequency == 446000000 + 1234567);
        REQUIRE(answers("EX083;EX080;", "EX08301234;EX0801234;"));

        // A simplex channel keeps the offset for the next OS
        REQUIRE(answers("OS00;ZO;", "ZO001234567;"));
        REQUIRE(answers("EX0805000;OS02;", ""));
        REQUIRE(state.channel.tx_frequency == 441000000);

        REQUIRE(answers("EX0820600;", ""));
    }

    SECTION("FB sets the TX frequency, out-of-band frequencies are refused")
    {
        REQUIRE(answers("FB146000000;FB;", "FB146000000;"));
        REQUIRE(answers("OS0;", "OS01;"));
        REQUIRE(answers("FA050000000;", "?;"));
        REQUIRE(answers("FB050000000;", "?;"));
        REQUIRE(state.channel.tx_frequency == 146000000);

        // A shift that would leave the band
        REQUIRE(answers("FA136100000;OS00;OS02;", "?;"));
        REQUIRE(state.channel.tx_frequency == 136100000);
        REQUIRE(answers("OS03;EX084;", "?;?;"));
    }

    SECTION("CAT tunes the VFO")
    {
        // A frequency change on a memory channel goes to VFO mode
        state.tuner_mode = CH;
        REQUIRE(answers("FA146520000;", ""));
        REQUIRE(state.tuner_mode == VFO);
        REQUIRE(state.vfo_channel.rx_frequency == 146520000);

        // In VFO mode the VFO copy follows other changes too
        REQUIRE(answers("PC002;", ""));
        REQUIRE(state.vfo_channel.power == 2000);

        // On a memory channel other changes stay on the channel
        state.tuner_mode = CH;
        REQUIRE(answers("PC003;", ""));
        REQUIRE(state.tuner_mode == CH);
        REQUIRE(state.vfo_channel.power == 2000);

        // An offset on a simplex channel only sets what OS applies next
        REQUIRE(answers("ZO000700000;ZO;", "ZO000700000;"));
        REQUIRE(state.tuner_mode == CH);
        REQUIRE(answers("ZO000600000;", ""));
        state.tuner_mode = VFO;
    }

    SECTION("What Hamlib's FT-991 backend sends around a frequency set")
    {
        REQUIRE(answers("EX0321;EX032;", "EX0321;"));
        REQUIRE(answers("BS15;FA146520000;FT2;FT3;FT;", "FT0;"));
        REQUIRE(state.channel.rx_frequency == 146520000);
        REQUIRE(answers("BS;", "?;"));
    }
}

TEST_CASE("CAT mode and tones", "[cat][commands]")
{
    setUp();

    SECTION("MD, NA and SH")
    {
        REQUIRE(answers("MD0;", "MD04;"));
        REQUIRE(answers("MD0B;NA0;", "NA01;"));
        REQUIRE(state.channel.bandwidth == BW_12_5);
        REQUIRE(answers("MD04;NA00;SH0;", "SH000;"));
        REQUIRE(state.channel.bandwidth == BW_25);
        REQUIRE(answers("MD02;", "?;"));
    }

    SECTION("CN and CT, with OpenRTX's own tone index")
    {
        REQUIRE(answers("CN00012;CT01;CN00;CT0;", "CN00012;CT01;"));
        REQUIRE(state.channel.fm.txTone == CTCSS_100_0);
        REQUIRE(state.channel.fm.rxToneEn == 1);

        REQUIRE(answers("CN00049;CT02;", ""));
        REQUIRE(state.channel.fm.txTone == CTCSS_254_1);
        REQUIRE(state.channel.fm.rxToneEn == 0);
        REQUIRE(answers("IF;", "IF000145500000+000000402000;"));
        REQUIRE(answers("CN00050;CN01;CT03;", "?;?;?;"));
    }

    SECTION("M17 lives only in the OpenRTX commands")
    {
        REQUIRE(answers("ZM;ZM02;ZM;", "ZM00;ZM02;"));
        REQUIRE(state.channel.mode == OPMODE_M17);
        REQUIRE(answers("MD0;NA0;IF;CN00;CT0;", "?;?;?;?;?;"));
        REQUIRE(answers("FA;", "FA145500000;"));

        // A Yaesu mode switches back to FM
        REQUIRE(answers("MD0B;ZM;", "ZM01;"));
        REQUIRE(state.channel.mode == OPMODE_FM);
    }
}

TEST_CASE("CAT power and levels", "[cat][commands]")
{
    setUp();

    REQUIRE(answers("PC002;PC;", "PC002;"));
    REQUIRE(state.channel.power == 2000);
    REQUIRE(answers("PC000;PC101;", "?;?;"));
    REQUIRE(answers("ZP000500;ZP;PC;", "ZP000500;PC001;"));
    REQUIRE(answers("ZP0;", "?;"));

    REQUIRE(answers("SQ0060;SQ0;", "SQ0060;"));
    REQUIRE(state.channel.sqlLevel == 9);
    REQUIRE(answers("SQ0101;", "?;"));

    // The volume follows the knob: read only
    state.volume = 128;
    REQUIRE(answers("AG0;", "AG0128;"));
    REQUIRE(answers("AG;AG1;AG0100;", "?;?;?;"));

    state.rssi = -73;
    REQUIRE(answers("SM0;", "SM0130;"));
    state.rssi = -127;
    REQUIRE(answers("SM0;", "SM0000;"));
    state.rssi = -20;
    REQUIRE(answers("SM0;", "SM0172;"));
}

TEST_CASE("CAT M17 settings", "[cat][commands]")
{
    setUp();

    REQUIRE(answers("ZCab1cd;ZC;", "ZCAB1CD;"));
    REQUIRE(strcmp(state.settings.callsign, "AB1CD") == 0);
    REQUIRE(answers("ZCa*b;ZC0123456789;", "?;?;"));

    REQUIRE(answers("ZDm17-m17 c;ZD;", "ZDM17-M17 C;"));
    REQUIRE(answers("ZDALL;ZD;", "ZDALL;"));
    REQUIRE(state.channel.m17_dest[0] == '\0');

    REQUIRE(answers("ZN05;ZN;", "ZN05;"));
    REQUIRE(state.channel.m17_can == 5);
    REQUIRE(answers("ZN16;", "?;"));
}

TEST_CASE("CAT transmit timeout", "[cat][commands]")
{
    setUp();

    REQUIRE(answers("ZL045;ZL;", "ZL045;"));
    REQUIRE(state.settings.tx_timeout == 3);
    REQUIRE(answers("ZL000;ZL;", "ZL000;"));
    REQUIRE(state.settings.tx_timeout == 0);
    REQUIRE(answers("ZL600;ZL;", "ZL600;"));

    // Not a step, past the longest, short
    REQUIRE(answers("ZL050;", "?;"));
    REQUIRE(answers("ZL615;", "?;"));
    REQUIRE(answers("ZL45;", "?;"));
    REQUIRE(state.settings.tx_timeout == TX_TIMEOUT_MAX);
}

TEST_CASE("CAT DMR, P25 and D-STAR settings", "[cat][commands]")
{
    setUp();

    SECTION("ZM selects DMR, P25 and D-STAR")
    {
        REQUIRE(answers("ZM03;ZM;", "ZM03;"));
        REQUIRE(state.channel.mode == OPMODE_DMR);
        REQUIRE(answers("ZM04;ZM;", "ZM04;"));
        REQUIRE(state.channel.mode == OPMODE_P25);
        REQUIRE(answers("ZM05;ZM;", "ZM05;"));
        REQUIRE(state.channel.mode == OPMODE_DSTAR);
        REQUIRE(answers("ZM06;ZM;", "ZM06;"));
        REQUIRE(state.channel.mode == OPMODE_TETRA);
        REQUIRE(answers("ZM07;", "?;"));
    }

    SECTION("ZG carries the D-STAR routing in one record")
    {
        strcpy(state.settings.dstar_ur, "CQCQCQ");
        strcpy(state.settings.dstar_rpt1, "DIRECT");
        strcpy(state.settings.dstar_rpt2, "DIRECT");
        state.settings.dstar_suffix[0] = '\0';
        REQUIRE(answers("ZG;", "ZGCQCQCQ  DIRECT  DIRECT      ;"));
        REQUIRE(answers("ZGcqcqcq  W1ABC  BW1ABC  GRTX ;ZG;",
                        "ZGCQCQCQ  W1ABC  BW1ABC  GRTX ;"));
        REQUIRE(strcmp(state.settings.dstar_ur, "CQCQCQ") == 0);
        REQUIRE(strcmp(state.settings.dstar_rpt1, "W1ABC  B") == 0);
        REQUIRE(strcmp(state.settings.dstar_rpt2, "W1ABC  G") == 0);
        REQUIRE(strcmp(state.settings.dstar_suffix, "RTX") == 0);

        // A short record, a character out of the routing set
        REQUIRE(answers("ZGCQCQCQ  DIRECT  DIRECT  ;", "?;"));
        REQUIRE(answers("ZGCQCQ-Q  DIRECT  DIRECT      ;", "?;"));
    }

    SECTION("ZQ carries the D-STAR text message")
    {
        strcpy(state.settings.dstar_message, "OpenRTX");
        REQUIRE(answers("ZQ;", "ZQOpenRTX             ;"));
        REQUIRE(answers("ZQHello from OpenRTX;ZQ;", "ZQHello from OpenRTX  ;"));
        REQUIRE(strcmp(state.settings.dstar_message, "Hello from OpenRTX")
                == 0);
        REQUIRE(answers("ZQ ;ZQ;", "ZQ                    ;"));
        REQUIRE(state.settings.dstar_message[0] == '\0');
        REQUIRE(answers("ZQ123456789012345678901;", "?;"));
    }

    SECTION("ZA carries the TETRA settings in one record")
    {
        REQUIRE(answers("ZA0000100100005000090109999010;ZA;",
                        "ZA0000100100005000090109999010;"));
        REQUIRE(state.settings.tetra_issi == 1001);
        REQUIRE(state.settings.tetra_dstId == 5000);
        REQUIRE(state.settings.tetra_mcc == 901);
        REQUIRE(state.settings.tetra_mnc == 9999);
        REQUIRE(state.settings.tetra_direct == 0);
        REQUIRE(state.settings.tetra_private_call == 1);
        REQUIRE(state.settings.tetra_rx_all == 0);

        REQUIRE(answers("ZA1677721400000001102316383101;ZA;",
                        "ZA1677721400000001102316383101;"));
        REQUIRE(state.settings.tetra_issi == TETRA_SSI_MAX);
        REQUIRE(state.settings.tetra_direct == 1);
        REQUIRE(state.settings.tetra_rx_all == 1);

        // The broadcast identity, no destination, a country code of 0 and
        // of 1024, a network code of 16384, a flag of 2, a short record
        REQUIRE(answers("ZA1677721500005000090109999010;", "?;"));
        REQUIRE(answers("ZA0000100100000000090109999010;", "?;"));
        REQUIRE(answers("ZA0000100100005000000009999010;", "?;"));
        REQUIRE(answers("ZA0000100100005000102409999010;", "?;"));
        REQUIRE(answers("ZA0000100100005000090116384010;", "?;"));
        REQUIRE(answers("ZA0000100100005000090109999012;", "?;"));
        REQUIRE(answers("ZA000010010000500009010999901;", "?;"));
        REQUIRE(state.settings.tetra_issi == TETRA_SSI_MAX);
    }

    SECTION("ZJ carries the TETRA scan list, an entry at a time")
    {
        REQUIRE(answers("ZJ1;ZJ4;", "ZJ100000000;ZJ400000000;"));
        REQUIRE(answers("ZJ100006000;ZJ316777214;ZJ1;ZJ2;ZJ3;",
                        "ZJ100006000;ZJ200000000;ZJ316777214;"));
        REQUIRE(state.settings.tetra_scan[0] == 6000);
        REQUIRE(state.settings.tetra_scan[1] == 0);
        REQUIRE(state.settings.tetra_scan[2] == TETRA_SSI_MAX);

        // An entry cleared, then no entry, entries 0 and 5, the broadcast
        // identity, a short group
        REQUIRE(answers("ZJ100000000;ZJ1;", "ZJ100000000;"));
        REQUIRE(answers("ZJ;", "?;"));
        REQUIRE(answers("ZJ0;", "?;"));
        REQUIRE(answers("ZJ5;", "?;"));
        REQUIRE(answers("ZJ316777215;", "?;"));
        REQUIRE(answers("ZJ30000600;", "?;"));
        REQUIRE(state.settings.tetra_scan[2] == TETRA_SSI_MAX);
    }

    SECTION("ZE carries the DMR settings in one record")
    {
        REQUIRE(answers("ZE0310612300000091011100;ZE;",
                        "ZE0310612300000091011100;"));
        REQUIRE(state.settings.dmr_id == 3106123);
        REQUIRE(state.settings.dmr_talkgroup == 91);
        REQUIRE(state.settings.dmr_colorcode == 1);
        REQUIRE(state.settings.dmr_timeslot == 0);
        REQUIRE(state.settings.dmr_private_call == 1);
        REQUIRE(state.settings.dmr_rx_promisc == 0);
        REQUIRE(state.settings.dmr_alias_off == 1);

        REQUIRE(answers("ZE0310612300000091011101;ZE;",
                        "ZE0310612300000091011101;"));
        REQUIRE(state.settings.dmr_alias_off == 0);

        // A record without the talker alias flag leaves the setting alone
        REQUIRE(answers("ZE031061230000009202210;ZE;",
                        "ZE0310612300000092022101;"));
        REQUIRE(state.settings.dmr_talkgroup == 92);
        REQUIRE(state.settings.dmr_alias_off == 0);

        // Colour code 16, timeslot 3, a flag of 2, a short record, an ID too
        // large
        REQUIRE(answers("ZE0310612300000091161101;", "?;"));
        REQUIRE(answers("ZE0310612300000091013101;", "?;"));
        REQUIRE(answers("ZE0310612300000091011201;", "?;"));
        REQUIRE(answers("ZE0310612300000091011102;", "?;"));
        REQUIRE(answers("ZE03106123000000910111;", "?;"));
        REQUIRE(answers("ZE1677721600000091011101;", "?;"));
    }

    SECTION("ZK carries the P25 trunking settings")
    {
        REQUIRE(answers("ZK21;ZK;", "ZK21;"));
        REQUIRE(state.settings.p25_trunk == P25_TRUNK_FOLLOW);
        REQUIRE(state.settings.p25_net_time_off == 0);
        REQUIRE(answers("ZK10;ZK;", "ZK10;"));
        REQUIRE(state.settings.p25_trunk == P25_TRUNK_MONITOR);
        REQUIRE(state.settings.p25_net_time_off == 1);

        // A mode of 3, a flag of 2, a short record
        REQUIRE(answers("ZK31;", "?;"));
        REQUIRE(answers("ZK02;", "?;"));
        REQUIRE(answers("ZK0;", "?;"));
    }

    SECTION("ZF carries the P25 settings in one record")
    {
        REQUIRE(answers("ZF0310612300000001F7E10;ZF;",
                        "ZF0310612300000001F7E100;"));
        REQUIRE(state.settings.p25_srcId == 3106123);
        REQUIRE(state.settings.p25_dstId == 1);
        REQUIRE(state.settings.p25_nac == 0xF7E);
        REQUIRE(state.settings.p25_dst_check == 1);

        // A talkgroup above 16 bits or of 0, a unit ID above 9,999,999
        REQUIRE(answers("ZF0310612300065536F7E10;", "?;"));
        REQUIRE(answers("ZF0310612300000000F7E10;", "?;"));
        REQUIRE(answers("ZF1000000000000001F7E10;", "?;"));
        REQUIRE(answers("ZF0999999900065535F7E10;ZF;",
                        "ZF0999999900065535F7E100;"));

        // A unit-to-unit call is a private call session, on a P25 channel
        REQUIRE(answers("ZF0310612309999999F7E11;", "?;"));
        state.channel.mode = OPMODE_P25;
        REQUIRE(answers("ZF0310612309999999F7E11;ZF;",
                        "ZF0310612309999999F7E110;"));
        REQUIRE(callSession_active(&state.call));
        REQUIRE(strcmp(state.call.peer, "9999999") == 0);
        REQUIRE(state.settings.p25_dstId == 65535);
        REQUIRE(answers("ZF0310612310000000F7E11;", "?;"));
        REQUIRE(answers("ZF0310612300000000F7E11;", "?;"));
        // ... not to our own unit, nor without a unit ID of ours
        REQUIRE(answers("ZF0310612303106123F7E11;", "?;"));
        REQUIRE(answers("ZF0000000009999999F7E11;", "?;"));

        // The record of hosts that predate the unit-to-unit flag, as the
        // acceptance tests send it: a group call, which ends the session
        REQUIRE(
            answers("ZF03106123000001012930;ZF;", "ZF0310612300000101293000;"));
        REQUIRE_FALSE(callSession_active(&state.call));
        REQUIRE(state.settings.p25_dstId == 101);
        REQUIRE(state.settings.p25_nac == 0x293);
        REQUIRE(state.settings.p25_dst_check == 0);
        // ... and only to a talkgroup
        REQUIRE(answers("ZF0310612300065536F7E1;", "?;"));

        // The receive modulation, CQPSK then C4FM; a record without it
        // leaves it as it is
        REQUIRE(answers("ZF0310612300000001F7E101;ZF;",
                        "ZF0310612300000001F7E101;"));
        REQUIRE(state.settings.p25_mod == P25_MOD_CQPSK);
        REQUIRE(answers("ZF0310612300000001F7E10;ZF;",
                        "ZF0310612300000001F7E101;"));
        REQUIRE(answers("ZF0310612300000001F7E100;ZF;",
                        "ZF0310612300000001F7E100;"));
        REQUIRE(state.settings.p25_mod == P25_MOD_C4FM);
        REQUIRE(answers("ZF0310612300000001F7E102;", "?;"));

        // A lower-case or non-hex NAC, a flag of 2, a short record
        REQUIRE(answers("ZF0310612300000001f7e10;", "?;"));
        REQUIRE(answers("ZF0310612300000001G7E10;", "?;"));
        REQUIRE(answers("ZF0310612300000001F7E20;", "?;"));
        REQUIRE(answers("ZF0310612300000001F7E12;", "?;"));
        REQUIRE(answers("ZF0310612300000001F7E2;", "?;"));
        REQUIRE(answers("ZF0310612300000001F7E;", "?;"));
    }
}

TEST_CASE("CAT holds the PTT for at most two minutes", "[cat][commands]")
{
    static constexpr long long TX_TIMEOUT_MS = 120000;

    setUp();

    // Keyed long enough ago that 1 s of the limit is left
    long long keyed = getTick() - TX_TIMEOUT_MS + 1000;
    REQUIRE(answers("TX;", "TX0;"));
    REQUIRE(strcmp(cat("TX1;TX;", keyed).data(), "TX1;") == 0);
    REQUIRE(rtx_pttActive());

    // Keying again does not extend the limit
    REQUIRE(strcmp(cat("TX1;", getTick()).data(), "") == 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    REQUIRE_FALSE(rtx_pttActive());
    REQUIRE(answers("TX;", "TX0;"));

    REQUIRE(strcmp(cat("TX1;", getTick()).data(), "") == 0);
    REQUIRE(rtx_pttActive());
    REQUIRE(answers("TX0;", ""));
    REQUIRE_FALSE(rtx_pttActive());
    REQUIRE(answers("TX2;", "?;"));

    // Refused where the radio's own PTT is (a menu, an RX-only channel), as
    // the rtx module has it configured
    static pthread_mutex_t rtxMutex = PTHREAD_MUTEX_INITIALIZER;
    rtx_init(&rtxMutex);
    rtxStatus_t cfg = *rtx_getStatus();
    cfg.pttDisable = 1;
    rtx_configure(&cfg);
    rtx_task();

    REQUIRE(answers("TX1;", "?;"));
    REQUIRE_FALSE(rtx_pttActive());

    cfg.pttDisable = 0;
    rtx_configure(&cfg);
    rtx_task();
    rtx_terminate();
}

TEST_CASE("CAT refuses the bootloader without CONFIG_BOOTLOADER_ENTRY",
          "[cat][commands]")
{
    setUp();

    REQUIRE(answers("ZB;ZB0;ZB1;", "?;?;?;"));
}

/**
 * Run CAT commands while another thread serves the calls CAT hands to the UI
 * thread, which owns the message inbox.
 *
 * @param cmds: commands.
 * @return what the radio answered.
 */
static Text catWithUi(const char *cmds)
{
    std::atomic<bool> running(true);
    std::thread ui([&running]() {
        while (running) {
            cat_messagesService();
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    });

    Text out = cat(cmds);
    running = false;
    ui.join();
    return out;
}

/**
 * Check what the radio answers with its UI thread served.
 *
 * @param cmds: commands.
 * @param expected: expected answers.
 * @return true if the answers match.
 */
static bool uiAnswers(const char *cmds, const char *expected)
{
    return strcmp(catWithUi(cmds).data(), expected) == 0;
}

/**
 * Start CAT and an empty M17 message inbox.
 */
static void setUpInbox()
{
    static pthread_mutex_t rtxMutex = PTHREAD_MUTEX_INITIALIZER;

    setUp();
    rtx_init(&rtxMutex);
    messages_init();
    REQUIRE(messages_registerSource(&m17_sms_src) == 0);
    state.channel.mode = OPMODE_M17;
    strcpy(state.settings.callsign, "N0CALL");
    messages_task(OPMODE_M17);
    REQUIRE(messages_canCompose(OPMODE_M17));
    REQUIRE(uiAnswers("ZW0;", ""));
}

/**
 * Stop the inbox and the rtx module started by setUpInbox().
 */
static void tearDownInbox()
{
    messages_terminate();
    rtx_terminate();
}

/**
 * File a received message in the inbox.
 *
 * @param from: sender.
 * @param text: message text.
 * @return sequence number of the message.
 */
static uint32_t receive(const char *from, const char *text)
{
    struct message msg = {};
    msg.body = text;
    msg.bodyLen = strlen(text);
    msg.mode = OPMODE_M17;
    msg.direction = MSG_DIR_RX;
    msg.status = MSG_STATUS_RECEIVED;
    msg.unread = 1;
    strcpy(msg.sender, from);
    strcpy(msg.recipient, "N0CALL");

    int32_t sequence = messages_store(&msg);
    REQUIRE(sequence > 0);
    return sequence;
}

/**
 * Build a command or an answer from a format string.
 *
 * @param format: printf format.
 * @param a: first number.
 * @param b: second number.
 * @return formatted text.
 */
static Text text(const char *format, const unsigned int a,
                 const unsigned int b = 0)
{
    Text out = {};
    snprintf(out.data(), out.size(), format, a, b);
    return out;
}

TEST_CASE("CAT lists and reads the messages of the inbox", "[cat][messages]")
{
    setUpInbox();

    REQUIRE(uiAnswers("ZI;", "ZI000000;"));
    REQUIRE(uiAnswers("ZH000;", "?;"));

    uint32_t first = receive("OAT1", "Hello");
    uint32_t second = receive("W1AW-7", "Two; lines\nand more than sixteen");
    REQUIRE(uiAnswers("ZI;", "ZI002002;"));

    // Newest first: sequence, received, unread, length, sender, recipient
    Text expected = text("ZH000%010u001032W1AW-7   N0CALL   ;", second);
    REQUIRE(uiAnswers("ZH000;", expected.data()));
    expected = text("ZH001%010u001005OAT1     N0CALL   ;", first);
    REQUIRE(uiAnswers("ZH001;", expected.data()));
    REQUIRE(uiAnswers("ZH002;ZH;ZH1;ZH00A;", "?;?;?;?;"));

    // Text in hexadecimal, sixteen bytes from the offset asked for
    Text cmd = text("ZT%010u000;", first);
    expected = text("ZT%010u00048656C6C6F;", first);
    REQUIRE(uiAnswers(cmd.data(), expected.data()));
    cmd = text("ZT%010u000;", second);
    expected = text("ZT%010u00054776F3B206C696E65730A616E64206D;", second);
    REQUIRE(uiAnswers(cmd.data(), expected.data()));
    cmd = text("ZT%010u016;", second);
    expected = text("ZT%010u0166F7265207468616E207369787465656E;", second);
    REQUIRE(uiAnswers(cmd.data(), expected.data()));

    // Past the end there is nothing; an unknown message is an error
    cmd = text("ZT%010u032;", second);
    expected = text("ZT%010u032;", second);
    REQUIRE(uiAnswers(cmd.data(), expected.data()));
    cmd = text("ZT%010u000;", second + 100);
    REQUIRE(uiAnswers(cmd.data(), "?;"));
    REQUIRE(uiAnswers("ZT;ZT0000000001;ZT99999999990000;", "?;?;?;"));

    tearDownInbox();
}

TEST_CASE("CAT deletes a message by its sequence number", "[cat][messages]")
{
    setUpInbox();

    uint32_t first = receive("OAT1", "Hello");
    uint32_t second = receive("OAT2", "World");

    Text cmd = text("ZX%010u;ZI;", first);
    REQUIRE(uiAnswers(cmd.data(), "ZI001001;"));
    Text expected = text("ZH000%010u001005OAT2     N0CALL   ;", second);
    REQUIRE(uiAnswers("ZH000;", expected.data()));

    // Gone for good, and nothing else with it
    cmd = text("ZX%010u;ZX;ZX1;ZI;", first);
    REQUIRE(uiAnswers(cmd.data(), "?;?;?;ZI001001;"));

    tearDownInbox();
}

TEST_CASE("CAT builds the draft of a message", "[cat][messages]")
{
    setUpInbox();

    REQUIRE(uiAnswers("ZW;", "ZW000;"));
    REQUIRE(uiAnswers("ZW148656C6C6F;ZW;", "ZW005;"));
    REQUIRE(uiAnswers("ZW13B0A;ZW;", "ZW007;"));

    // Odd digits, no digits, not hexadecimal, a NUL: refused, draft as it was
    REQUIRE(uiAnswers("ZW1486;ZW1;ZW1ZZ;ZW14800;ZW2;ZW01;ZW;",
                      "?;?;?;?;?;?;ZW007;"));

    REQUIRE(uiAnswers("ZW0;ZW;", "ZW000;"));

    tearDownInbox();
}

TEST_CASE("CAT sends the draft, as a new message or as a reply",
          "[cat][messages]")
{
    setUpInbox();

    uint32_t received = receive("OAT1", "Hello");

    // Nothing to send without a draft, and nobody to send it to
    Text reply = text("ZY%010u;", received);
    REQUIRE(uiAnswers("ZSOAT1;", "?;"));
    REQUIRE(uiAnswers(reply.data(), "?;"));
    REQUIRE(uiAnswers("ZW148656C6C6F;ZS;ZS0123456789;", "?;?;"));

    // No operating mode is running in this test, so the transmission can
    // not start: the message is kept as failed, and the draft stays
    REQUIRE(uiAnswers("ZSoat2;", "?;"));
    REQUIRE(uiAnswers("ZI;ZW;", "ZI002001;ZW005;"));
    const struct message *sent = messages_get(0);
    REQUIRE(sent->direction == MSG_DIR_TX);
    REQUIRE(sent->status == MSG_STATUS_FAILED);
    REQUIRE(strcmp(sent->sender, "N0CALL") == 0);
    REQUIRE(strcmp(sent->recipient, "OAT2") == 0);
    REQUIRE(strcmp(sent->body, "Hello") == 0);

    // The broadcast goes out under the address the protocol gives it
    REQUIRE(uiAnswers("ZSALL;", "?;"));
    REQUIRE(
        strcmp(messages_get(0)->recipient, messages_broadcastAddr(OPMODE_M17))
        == 0);

    // A reply goes to the sender of the message it answers
    REQUIRE(uiAnswers(reply.data(), "?;"));
    REQUIRE(strcmp(messages_get(0)->recipient, "OAT1") == 0);

    // Only a received message can be answered
    reply = text("ZY%010u;", messages_get(0)->sequence);
    size_t count = messages_count();
    REQUIRE(uiAnswers(reply.data(), "?;"));
    REQUIRE(uiAnswers("ZY0000099999;ZY;ZY1;", "?;?;?;"));
    REQUIRE(messages_count() == count);

    // In a mode without messages there is no inbox to send from
    state.channel.mode = OPMODE_FM;
    REQUIRE(uiAnswers("ZSOAT1;", "?;"));
    REQUIRE(messages_count() == count);

    tearDownInbox();
}

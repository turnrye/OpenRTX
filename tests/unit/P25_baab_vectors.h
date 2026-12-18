/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * P25 Phase 1 transmitter test vectors of TIA-102.BAAB-B ("Project 25
 * Common Air Interface Conformance Test", 2005, reaffirmed 2013), Annex B,
 * printed pages 69-122 and 135-136: the subscriber cases (Case 1) of
 * sections B.1 (network access code), B.2 (status symbols), B.3 (voice
 * header), B.4 (LDU1), B.5 (LDU2) and B.6 (silent audio), and the voice
 * receiver stimulus of B.10.
 *
 * Each vector is a data unit as the radio sends it, frame sync first, as
 * its hex digits read left to right in the Annex; status symbols and null
 * bits included. The fields that produced it follow it: the status symbol
 * of each 72-bit microslot as a digit, and the voice frames as the eight
 * IMBE vectors u_0 to u_7 of each of the nine frames of an LDU.
 */

#ifndef P25_BAAB_VECTORS_H
#define P25_BAAB_VECTORS_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstdint>
#include "protocols/P25/modem/Nid.hpp"

/**
 * One data unit of Annex B and the fields it carries.
 */
struct BaabVector {
    const char *name;          ///< Section, data unit and what varies.
    const uint16_t (*imbe)[8]; ///< u_0 to u_7 of nine frames, or none.
    const char *ssym;          ///< Status symbol of each microslot.
    const char *hex;           ///< The data unit, in hex.
    uint32_t src;              ///< Source ID.
    uint32_t dst;              ///< Destination ID of a unit-to-unit call.
    uint16_t kid;              ///< Key ID.
    uint16_t tgid;             ///< Talkgroup ID.
    uint16_t nac;              ///< Network access code.
    uint8_t duid;              ///< Data unit ID.
    uint8_t lcf;               ///< Link control format.
    uint8_t mfid;              ///< Manufacturer ID.
    uint8_t algid;             ///< Algorithm ID.
    uint8_t mi[9];             ///< Message indicator.
    uint8_t lsd[2];            ///< Low speed data octets.
    bool emergency;            ///< Emergency bit.
    uint8_t section;           ///< Annex B section, B.n.
};

// The 1011 Hz test tone and silence frames of BAAB-B 4.6; the LSB of u_7
// alternates from frame to frame, starting with 0 or 1 as the name says.
static constexpr uint16_t TONE_U7_01[9][8] = {
    { 0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C, 0x00 },
    { 0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C, 0x01 },
    { 0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C, 0x00 },
    { 0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C, 0x01 },
    { 0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C, 0x00 },
    { 0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C, 0x01 },
    { 0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C, 0x00 },
    { 0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C, 0x01 },
    { 0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C, 0x00 },
};

static constexpr uint16_t TONE_U7_10[9][8] = {
    { 0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C, 0x01 },
    { 0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C, 0x00 },
    { 0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C, 0x01 },
    { 0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C, 0x00 },
    { 0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C, 0x01 },
    { 0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C, 0x00 },
    { 0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C, 0x01 },
    { 0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C, 0x00 },
    { 0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C, 0x01 },
};

static constexpr uint16_t SILENCE_U7_01[9][8] = {
    { 0x040, 0xCFD, 0x7BF, 0xB7D, 0x793, 0x6CF, 0x33C, 0x44 },
    { 0x040, 0xCFD, 0x7BF, 0xB7D, 0x793, 0x6CF, 0x33C, 0x45 },
    { 0x040, 0xCFD, 0x7BF, 0xB7D, 0x793, 0x6CF, 0x33C, 0x44 },
    { 0x040, 0xCFD, 0x7BF, 0xB7D, 0x793, 0x6CF, 0x33C, 0x45 },
    { 0x040, 0xCFD, 0x7BF, 0xB7D, 0x793, 0x6CF, 0x33C, 0x44 },
    { 0x040, 0xCFD, 0x7BF, 0xB7D, 0x793, 0x6CF, 0x33C, 0x45 },
    { 0x040, 0xCFD, 0x7BF, 0xB7D, 0x793, 0x6CF, 0x33C, 0x44 },
    { 0x040, 0xCFD, 0x7BF, 0xB7D, 0x793, 0x6CF, 0x33C, 0x45 },
    { 0x040, 0xCFD, 0x7BF, 0xB7D, 0x793, 0x6CF, 0x33C, 0x44 },
};

static constexpr uint16_t SILENCE_U7_10[9][8] = {
    { 0x040, 0xCFD, 0x7BF, 0xB7D, 0x793, 0x6CF, 0x33C, 0x45 },
    { 0x040, 0xCFD, 0x7BF, 0xB7D, 0x793, 0x6CF, 0x33C, 0x44 },
    { 0x040, 0xCFD, 0x7BF, 0xB7D, 0x793, 0x6CF, 0x33C, 0x45 },
    { 0x040, 0xCFD, 0x7BF, 0xB7D, 0x793, 0x6CF, 0x33C, 0x44 },
    { 0x040, 0xCFD, 0x7BF, 0xB7D, 0x793, 0x6CF, 0x33C, 0x45 },
    { 0x040, 0xCFD, 0x7BF, 0xB7D, 0x793, 0x6CF, 0x33C, 0x44 },
    { 0x040, 0xCFD, 0x7BF, 0xB7D, 0x793, 0x6CF, 0x33C, 0x45 },
    { 0x040, 0xCFD, 0x7BF, 0xB7D, 0x793, 0x6CF, 0x33C, 0x44 },
    { 0x040, 0xCFD, 0x7BF, 0xB7D, 0x793, 0x6CF, 0x33C, 0x45 },
};

static const struct BaabVector BAAB_VECTORS[] = {
    {
        "B.1 TDU NAC 023", // name
        nullptr,           // imbe
        "00",              // ssym
        // hex
        "5575f5ff77ff0233383b1526d5c600000000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0000,                                                   // tgid
        0x023,                                                    // nac
        P25::Nid::DUID_TDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        1,                                                        // section
    },
    {
        "B.1 TDU NAC 031", // name
        nullptr,           // imbe
        "00",              // ssym
        // hex
        "5575f5ff77ff0313747c1aa8976f00000000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0000,                                                   // tgid
        0x031,                                                    // nac
        P25::Nid::DUID_TDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        1,                                                        // section
    },
    {
        "B.1 TDU NAC 032", // name
        nullptr,           // imbe
        "00",              // ssym
        // hex
        "5575f5ff77ff032324dfaca61ef400000000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0000,                                                   // tgid
        0x032,                                                    // nac
        P25::Nid::DUID_TDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        1,                                                        // section
    },
    {
        "B.1 TDU NAC 043", // name
        nullptr,           // imbe
        "00",              // ssym
        // hex
        "5575f5ff77ff0433dc27ec397c5c00000000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0000,                                                   // tgid
        0x043,                                                    // nac
        P25::Nid::DUID_TDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        1,                                                        // section
    },
    {
        "B.1 TDU NAC 114", // name
        nullptr,           // imbe
        "00",              // ssym
        // hex
        "5575f5ff77ff11439094a1d6f7ba80000000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0000,                                                   // tgid
        0x114,                                                    // nac
        P25::Nid::DUID_TDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        1,                                                        // section
    },
    {
        "B.1 TDU NAC 205", // name
        nullptr,           // imbe
        "00",              // ssym
        // hex
        "5575f5ff77ff2053587842ff9b9b00000000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0000,                                                   // tgid
        0x205,                                                    // nac
        P25::Nid::DUID_TDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        1,                                                        // section
    },
    {
        "B.1 TDU NAC 40b", // name
        nullptr,           // imbe
        "00",              // ssym
        // hex
        "5575f5ff77ff40b3d824f46202c200000000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0000,                                                   // tgid
        0x40B,                                                    // nac
        P25::Nid::DUID_TDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        1,                                                        // section
    },
    {
        "B.1 TDU NAC 411", // name
        nullptr,           // imbe
        "00",              // ssym
        // hex
        "5575f5ff77ff411380a111d119b680000000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0000,                                                   // tgid
        0x411,                                                    // nac
        P25::Nid::DUID_TDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        1,                                                        // section
    },
    {
        "B.1 TDU NAC 464", // name
        nullptr,           // imbe
        "00",              // ssym
        // hex
        "5575f5ff77ff4643bcdce6a7993a80000000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0000,                                                   // tgid
        0x464,                                                    // nac
        P25::Nid::DUID_TDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        1,                                                        // section
    },
    {
        "B.1 TDU NAC 516", // name
        nullptr,           // imbe
        "00",              // ssym
        // hex
        "5575f5ff77ff51635880d9aeef0700000000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0000,                                                   // tgid
        0x516,                                                    // nac
        P25::Nid::DUID_TDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        1,                                                        // section
    },
    {
        "B.1 TDU NAC 585", // name
        nullptr,           // imbe
        "00",              // ssym
        // hex
        "5575f5ff77ff5853cc419de1d56a80000000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0000,                                                   // tgid
        0x585,                                                    // nac
        P25::Nid::DUID_TDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        1,                                                        // section
    },
    {
        "B.1 TDU NAC 811", // name
        nullptr,           // imbe
        "00",              // ssym
        // hex
        "5575f5ff77ff8113e41370aabed380000000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0000,                                                   // tgid
        0x811,                                                    // nac
        P25::Nid::DUID_TDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        1,                                                        // section
    },
    {
        "B.2 HDU TGID 0001 MI 00 SS 0", // name
        nullptr,                        // imbe
        "00000000000",                  // ssym
        // hex
        "5575f5ff77ff29300cced77e007080000000000000000000000000000000000000"
        "00000000000000000000000837180000000000000000000000018eb5e094527c2a"
        "23540d9f347cf1d41e421ea2358bfc312a5e37184a9651b830a4f80c754c751000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        2,                                                        // section
    },
    {
        "B.2 LDU1 LCF 00 E 0 TGID 0001 SRC 000001 DST 000001 SS 0", // name
        TONE_U7_01,                                                 // imbe
        "000000000000000000000000",                                 // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e6de5d548ade38928490d"
        "433c08f86e46113fc1629624d83ba141c2d2ba3890a124350cf02f86e46044ff05"
        "8a589d8394c8fb0235a4e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        2,                                                        // section
    },
    {
        "B.2 LDU2 LSD 00 00 SS 0",  // name
        TONE_U7_10,                 // imbe
        "000000000000000000000000", // ssym
        // hex
        "5575f5ff77ff293ab8a4efb09a8ace24a1240d433c0be1b91844fcc162962760ec"
        "e24a1090d433c0be1b91844cfc162962760e4000000000038928490d433c02f86e"
        "46113fc1629489d83b00000000003824a124350cf02f86e41844ff058a589d8390"
        "0000000000e24a1240d433c0be1b91844ff0162962760ee0e0000000038928490d"
        "433c08f86e46113fc1629624d839ae8b48b6493890a124350cf02f86e46044ff05"
        "8a589d83b9a8f4f1fd60e24a12435033c0be1b91844ff0582962760e400000000c"
        "8928490d433c0be1b846113fc162962760ec",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU2,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        2,                                                        // section
    },
    {
        "B.2 TDU SS 0", // name
        nullptr,        // imbe
        "00",           // ssym
        // hex
        "5575f5ff77ff2933385ddca33b5b80000000",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_TDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        2,                                                        // section
    },
    {
        "B.2 HDU TGID 0001 MI 80 SS 2", // name
        nullptr,                        // imbe
        "22222222222",                  // ssym
        // hex
        "5575f5ff77ff29300eced77e0070a06cd002000000000000000002000000000000"
        "00000200000000000000000a37180000000000000200000000018ebd5f5a952c78"
        "86c5446f05aa949f03da104a97fccae3b9bfebc59316abae7a54b10a4faa235002",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        2,                                                        // section
    },
    {
        "B.2 LDU1 LCF 00 E 0 TGID 0001 SRC 000001 DST 000001 SS 2", // name
        TONE_U7_01,                                                 // imbe
        "222222222222222222222222",                                 // ssym
        // hex
        "5575f5ff77ff2935567bcb194d0dce24a1260d433c0be1b91844fec162962760e4"
        "e24a1290d433c0be1b91844efc162962760ec000020000038928490d433e02f86e"
        "46113fc1629689d839000000001c3a24a124350cf02f86e61844ff058a589d83b2"
        "0000000070e24a1242d433c0be1b91844ff2162962760e6de5d54aade38928490d"
        "433c0af86e46113fc1629626d83ba141c2d2ba3892a124350cf02f86e46244ff05"
        "8a589d8394cafb0235a4e24a12435233c0be1b91844ff05a2962760ec00000000e"
        "8928490d433c0be1ba46113fc162962760e6",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        2,                                                        // section
    },
    {
        "B.2 LDU2 LSD 00 00 SS 2",  // name
        TONE_U7_10,                 // imbe
        "222222222222222222222222", // ssym
        // hex
        "5575f5ff77ff293abaa4efb09a8ace24a1260d433c0be1b91844fec162962760ec"
        "e24a1290d433c0be1b91844efc162962760e4000020000038928490d433e02f86e"
        "46113fc1629689d83b00000000003a24a124350cf02f86e61844ff058a589d8392"
        "0000000000e24a1242d433c0be1b91844ff2162962760ee0e0000200038928490d"
        "433c0af86e46113fc1629626d839ae8b48b6493892a124350cf02f86e46244ff05"
        "8a589d83b9aaf4f1fd60e24a12435233c0be1b91844ff05a2962760e400000000e"
        "8928490d433c0be1ba46113fc162962760ee",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU2,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        2,                                                        // section
    },
    {
        "B.2 TDU SS 2", // name
        nullptr,        // imbe
        "22",           // ssym
        // hex
        "5575f5ff77ff29333a5ddca33b5b80000002",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_TDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        2,                                                        // section
    },
    {
        "B.3 HDU TGID 0001 MI 00", // name
        nullptr,                   // imbe
        "00000000000",             // ssym
        // hex
        "5575f5ff77ff29300cced77e007080000000000000000000000000000000000000"
        "00000000000000000000000837180000000000000000000000018eb5e094527c2a"
        "23540d9f347cf1d41e421ea2358bfc312a5e37184a9651b830a4f80c754c751000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        3,                                                        // section
    },
    {
        "B.3 HDU TGID 0002 MI 00", // name
        nullptr,                   // imbe
        "00000000000",             // ssym
        // hex
        "5575f5ff77ff29300cced77e007080000000000000000000000000000000000000"
        "000000000000000000000008371800000000000000000000000293ecd1fccd1fec"
        "19c952c4000008dc63da107b42f68408789ac19c710da93c82371837ee9f5e3000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0002,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        3,                                                        // section
    },
    {
        "B.3 HDU TGID 0004 MI 00", // name
        nullptr,                   // imbe
        "00000000000",             // ssym
        // hex
        "5575f5ff77ff29300cced77e007080000000000000000000000000000000000000"
        "0000000000000000000000083718000000000000000000000004a97e21b0faf160"
        "6cd31d4654b07908781b35ed080c745a2c2f2c9400001a787f2c9446e339087000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0004,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        3,                                                        // section
    },
    {
        "B.3 HDU TGID 0008 MI 00", // name
        nullptr,                   // imbe
        "00000000000",             // ssym
        // hex
        "5575f5ff77ff29300cced77e007080000000000000000000000000000000000000"
        "0000000000000000000000083718000000000000000000000008dc6ba2889316b8"
        "86c77376c19c18ea1f6842c19cf0bcbe8548ee6fe21b3f30b90367a4f836603000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0008,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        3,                                                        // section
    },
    {
        "B.3 HDU TGID 0010 MI 00", // name
        nullptr,                   // imbe
        "00000000000",             // ssym
        // hex
        "5575f5ff77ff29300cced77e007080000000000000000000000000000000000000"
        "00000000000000000000000837180000000000000000000000103670a4f840d9c8"
        "dc6fccbbebc45964a1ed08bc130638b7b42357d62f04f6600d782569e7e8b0b000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0010,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        3,                                                        // section
    },
    {
        "B.3 HDU TGID 0020 MI 00", // name
        nullptr,                   // imbe
        "00000000000",             // ssym
        // hex
        "5575f5ff77ff29300cced77e007080000000000000000000000000000000000000"
        "00000000000000000000000837180000000000000000000000206cd65928ee6e6b"
        "adee21b1a79cdbf74c16a863a9e218c5446c0000ba28a4c469964afccb949f0000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0020,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        3,                                                        // section
    },
    {
        "B.3 HDU TGID 0040 MI 00", // name
        nullptr,                   // imbe
        "00000000000",             // ssym
        // hex
        "5575f5ff77ff29300cced77e007080000000000000000000000000000000000000"
        "0000000000000000000000083718000000000000000000063ac0000254b4237183"
        "1d5fccba06cc6a235063acdfba710c6254b72c9469e7f57c58ee6f4a9667d8f000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0040,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        3,                                                        // section
    },
    {
        "B.3 HDU TGID 0080 MI 00", // name
        nullptr,                   // imbe
        "00000000000",             // ssym
        // hex
        "5575f5ff77ff29300cced77e007080000000000000000000000000000000000000"
        "00000000000000000000000837180000000000000000000a4f800003da102f04fd"
        "a10e21b265643ebc5f0beca4f80a4ceee6e4ee6f31d462fccebadebc124a4f8000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0080,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        3,                                                        // section
    },
    {
        "B.3 HDU TGID 0100 MI 00", // name
        nullptr,                   // imbe
        "00000000000",             // ssym
        // hex
        "5575f5ff77ff29300cced77e007080000000000000000000000000000000000000"
        "000000000000000000000008371800000000000000000012a5c00000c75437ee82"
        "93ed980ea234560ce149f04a97faf05710db57d681b34c74462ff35833932b2000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0100,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        3,                                                        // section
    },
    {
        "B.3 HDU TGID 0200 MI 00", // name
        nullptr,                   // imbe
        "00000000000",             // ssym
        // hex
        "5575f5ff77ff29300cced77e007080000000000000000000000000000000000000"
        "00000000000000000000000837180000000000000000002371800006fdd0063aff"
        "32ea88d72c940527cd3cf58ea1149cc46e300000ee6e5328cb05aa9f63e1e26000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0200,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        3,                                                        // section
    },
    {
        "B.3 HDU TGID 0400 MI 00", // name
        nullptr,                   // imbe
        "00000000000",             // ssym
        // hex
        "5575f5ff77ff29300cced77e007080000000000000000000000000000000000000"
        "000000000000000000000008371800000000000000000040d9c0000aeb78659286"
        "3a94a964293ca37185446e06cdc168a2f04e93e037eead94dd49f018ea463a9000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0400,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        3,                                                        // section
    },
    {
        "B.3 HDU TGID 0800 MI 00", // name
        nullptr,                   // imbe
        "00000000000",             // ssym
        // hex
        "5575f5ff77ff29300cced77e007080000000000000000000000000000000000000"
        "000000000000000000000008371800000000000000000081b34000023718a4f837"
        "ee88789a1e24ac19c527c132b26590afccbb886c8bfcd2a465f5e31ed08bc13000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0800,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        3,                                                        // section
    },
    {
        "B.3 HDU TGID 1000 MI 00", // name
        nullptr,                   // imbe
        "00000000000",             // ssym
        // hex
        "5575f5ff77ff29300cced77e007080000000000000000000000000000000000000"
        "00000000000000000000000837180000000000000018eb000000000cb25063a850"
        "3679f63cc75062ff3cd1fcdfba4a949d5f59f5e346e30bc04c952d58339f5e3000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x1000,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        3,                                                        // section
    },
    {
        "B.3 HDU TGID 2000 MI 00", // name
        nullptr,                   // imbe
        "00000000000",             // ssym
        // hex
        "5575f5ff77ff29300cced77e007080000000000000000000000000000000000000"
        "000000000000000000000008371800000000000000293e000000000e8548aeb79b"
        "f742371bda102e8a26fdd0a4f87b40800001782569e7ddcc7654b19f63f9087000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x2000,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        3,                                                        // section
    },
    {
        "B.3 HDU TGID 4000 MI 00", // name
        nullptr,                   // imbe
        "00000000000",             // ssym
        // hex
        "5575f5ff77ff29300cced77e007080000000000000000000000000000000000000"
        "0000000000000000000000083718000000000000004a97000000000a88d43b9bcd"
        "fba5446dc434b6603237184a9718e89a4f807b4231d471d407ebc518ea76603000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x4000,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        3,                                                        // section
    },
    {
        "B.3 HDU TGID 8000 MI 00", // name
        nullptr,                   // imbe
        "00000000000",             // ssym
        // hex
        "5575f5ff77ff29300cced77e007080000000000000000000000000000000000000"
        "0000000000000000000000083718000000000000008dc6000000000293e01ed0a1"
        "e26bc125dcdc463a9ba2898ea1d9803e21b27d8f81b36a20d48dc61ed0a8b0b000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x8000,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        3,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 000001 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e6de5d548ade38928490d"
        "433c08f86e46113fc1629624d83ba141c2d2ba3890a124350cf02f86e46044ff05"
        "8a589d8394c8fb0235a4e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0002 SRC 000001 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d83900000000233824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e511849c05c138928490d"
        "433c08f86e46113fc1629624d83b6e66a16cef3890a124350cf02f86e46044ff05"
        "8a589d839848e52495d4e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0002,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0004 SRC 000001 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d83900000000473824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e6a63bccc3d338928490d"
        "433c08f86e46113fc1629624d83bfb2ba668783890a124350cf02f86e46044ff05"
        "8a589d839190deeba558e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0004,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0008 SRC 000001 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000008b3824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e5fe4cac0bcf38928490d"
        "433c08f86e46113fc1629624d83bdef1f849563890a124350cf02f86e46044ff05"
        "8a589d8392d0aeb58444e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0008,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0010 SRC 000001 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000010d3824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e767a66fc7ec38928490d"
        "433c08f86e46113fc1629624d83b9545b4bb1f3890a124350cf02f86e46044ff05"
        "8a589d8394444c897668e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0010,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0020 SRC 000001 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000020e3824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e67678a987ab38928490d"
        "433c08f86e46113fc1629624d83b072e1defab3890a124350cf02f86e46044ff05"
        "8a589d83995483b2025ce24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0020,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0040 SRC 000001 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d83900000070003824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e48bedfccee138928490d"
        "433c08f86e46113fc1629624d83b1e1dd0fd4a3890a124350cf02f86e46044ff05"
        "8a589d83992425d56434e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0040,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0080 SRC 000001 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d8390000008c003824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e586eacf0da538928490d"
        "433c08f86e46113fc1629624d83b191e255b3c3890a124350cf02f86e46044ff05"
        "8a589d839330528a86e4e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0080,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0100 SRC 000001 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d8390000011c003824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e788e22a4b1f38928490d"
        "433c08f86e46113fc1629624d83b11d86e53ec3890a124350cf02f86e46044ff05"
        "8a589d8397f8b8744340e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0100,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0200 SRC 000001 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d8390000022c003824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e7b7f3e3064938928490d"
        "433c08f86e46113fc1629624d83b0014a8b6493890a124350cf02f86e46044ff05"
        "8a589d839e50668b4848e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0200,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0400 SRC 000001 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d83900000434003824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e7d3d131ccef38928490d"
        "433c08f86e46113fc1629624d83b22ccc5290d3890a124350cf02f86e46044ff05"
        "8a589d839d9cd1367eace24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0400,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0800 SRC 000001 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d83900000838003824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e71f9255499a38928490d"
        "433c08f86e46113fc1629624d83b61bcfedfb73890a124350cf02f86e46044ff05"
        "8a589d839a14b78f3330e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0800,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 1000 SRC 000001 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d8390001c000003824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e788927a8ede38928490d"
        "433c08f86e46113fc1629624d83b1e28584a2d3890a124350cf02f86e46044ff05"
        "8a589d839e205d60e8b4e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x1000,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 2000 SRC 000001 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d83900023000003824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e7b711c3cdc138928490d"
        "433c08f86e46113fc1629624d83b1937b4b9c13890a124350cf02f86e46044ff05"
        "8a589d839d10a1631f3ce24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x2000,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 4000 SRC 000001 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d83900047000003824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e7d31e3203d338928490d"
        "433c08f86e46113fc1629624d83b11c97dee313890a124350cf02f86e46044ff05"
        "8a589d839b0855a55000e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x4000,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 8000 SRC 000001 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d8390008b000003824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e71f07130bcf38928490d"
        "433c08f86e46113fc1629624d83b00367fb1e23890a124350cf02f86e46044ff05"
        "8a589d839704b0a99edce24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x8000,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 1 TGID 0001 SRC 000001 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec0000008c0038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e6ba559e094a38928490d"
        "433c08f86e46113fc1629624d83bc0cd0aea0e3890a124350cf02f86e46044ff05"
        "8a589d839f3cc831fe50e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        true,                                                     // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 000002 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "000000008ce24a1240d433c0be1b91844ff0162962760e65561a0ca8538928490d"
        "433c08f86e46113fc1629624d83b83a5561b033890a124350cf02f86e46044ff05"
        "8a589d839528e222db78e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000002,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 000004 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "000000011ce24a1240d433c0be1b91844ff0162962760e758190b422d38928490d"
        "433c08f86e46113fc1629624d83bc0ee1fb0643890a124350cf02f86e46044ff05"
        "8a589d839694d1212618e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000004,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 000008 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "000000022ce24a1240d433c0be1b91844ff0162962760e556eade0b6738928490d"
        "433c08f86e46113fc1629624d83b43788c7e993890a124350cf02f86e46044ff05"
        "8a589d839190b0a76c7ce24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000008,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 000010 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "0000000434e24a1240d433c0be1b91844ff0162962760e569073441e238928490d"
        "433c08f86e46113fc1629624d83b4c94abf7443890a124350cf02f86e46044ff05"
        "8a589d839fb0706ba838e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000010,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 000020 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "0000000838e24a1240d433c0be1b91844ff0162962760e50dd12304d038928490d"
        "433c08f86e46113fc1629624d83b558f34c8ef3890a124350cf02f86e46044ff05"
        "8a589d839340fc33c08ce24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000020,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 000040 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "000001c000e24a1240d433c0be1b91844ff0162962760e6fd9da749fe38928490d"
        "433c08f86e46113fc1629624d83bcf0f3d126a3890a124350cf02f86e46044ff05"
        "8a589d8392d0b0b67edce24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000040,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 000080 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "0000023000e24a1240d433c0be1b91844ff0162962760e612edc58cf338928490d"
        "433c08f86e46113fc1629624d83b5a794956a63890a124350cf02f86e46044ff05"
        "8a589d83992470497d10e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000080,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 000100 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "0000047000e24a1240d433c0be1b91844ff0162962760e7d30fc20efd38928490d"
        "433c08f86e46113fc1629624d83b7f9691e3203890a124350cf02f86e46044ff05"
        "8a589d839e50fc344a98e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000100,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 000200 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "000008b000e24a1240d433c0be1b91844ff0162962760e45bc0ccc2c238928490d"
        "433c08f86e46113fc1629624d83b340b4000233890a124350cf02f86e46044ff05"
        "8a589d8390fceacd05a4e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000200,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 000400 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "000010d000e24a1240d433c0be1b91844ff0162962760e7675590c6a638928490d"
        "433c08f86e46113fc1629624d83ba671f3be123890a124350cf02f86e46044ff05"
        "8a589d839d10c0fcfb78e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000400,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 000800 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "000020e000e24a1240d433c0be1b91844ff0162962760e5327068466a38928490d"
        "433c08f86e46113fc1629624d83b8b4644ba493890a124350cf02f86e46044ff05"
        "8a589d839668925dd618e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000800,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 001000 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "0007000000e24a1240d433c0be1b91844ff0162962760e6e1788cc02338928490d"
        "433c08f86e46113fc1629624d83b3308b696c23890a124350cf02f86e46044ff05"
        "8a589d8398b4705a5a14e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x001000,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 002000 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "0008c00000e24a1240d433c0be1b91844ff0162962760e6312a10c75838928490d"
        "433c08f86e46113fc1629624d83baeb7beafec3890a124350cf02f86e46044ff05"
        "8a589d839d60fc12e4b8e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x002000,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 004000 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "0011c00000e24a1240d433c0be1b91844ff0162962760e7948b68458638928490d"
        "433c08f86e46113fc1629624d83b9a8a8e51a53890a124350cf02f86e46044ff05"
        "8a589d8396e4eac23954e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x004000,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 008000 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "0022c00000e24a1240d433c0be1b91844ff0162962760e4d0c7db841c38928490d"
        "433c08f86e46113fc1629624d83bf3f3cfc1113890a124350cf02f86e46044ff05"
        "8a589d83911cc0e2d22ce24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x008000,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 010000 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "0043400000e24a1240d433c0be1b91844ff0162962760e66a5d7ec33c38928490d"
        "433c08f86e46113fc1629624d83b22c23cf0783890a124350cf02f86e46044ff05"
        "8a589d839eac92612444e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x010000,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 020000 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "0083800000e24a1240d433c0be1b91844ff0162962760e73c61b78d4a38928490d"
        "433c08f86e46113fc1629624d83b8c631aeaba3890a124350cf02f86e46044ff05"
        "8a589d83916c332768c4e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x020000,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 040000 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "1c00000000e24a1240d433c0be1b91844ff0162962760e6e1c0fccfec38928490d"
        "433c08f86e46113fc1629624d83bc83ab838cc3890a124350cf02f86e46044ff05"
        "8a589d839b84c8285000e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x040000,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 080000 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "2300000000e24a1240d433c0be1b91844ff0162962760e63155b3c0ef38928490d"
        "433c08f86e46113fc1629624d83b5290d343d33890a124350cf02f86e46044ff05"
        "8a589d839b7883b58070e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x080000,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 100000 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "4700000000e24a1240d433c0be1b91844ff0162962760e794706dcade38928490d"
        "433c08f86e46113fc1629624d83b6e478529c13890a124350cf02f86e46044ff05"
        "8a589d839ae811cf30fce24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x100000,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 200000 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "8b00000000e24a1240d433c0be1b91844ff0162962760e4d03bd1068538928490d"
        "433c08f86e46113fc1629624d83b16e999a9dd3890a124350cf02f86e46044ff05"
        "8a589d8399d83cf881e0e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x200000,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 400000 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b4"
        "0d00000000e24a1240d433c0be1b91844ff0162962760e66aa9aa4a2d38928490d"
        "433c08f86e46113fc1629624d83be5367071fe3890a124350cf02f86e46044ff05"
        "8a589d839fc0669563cce24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x400000,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 00 E 0 TGID 0001 SRC 800000 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b8"
        "0e00000000e24a1240d433c0be1b91844ff0162962760e73c849fcb6738928490d"
        "433c08f86e46113fc1629624d83b08c8b331b93890a124350cf02f86e46044ff05"
        "8a589d8393ccd60cc7f8e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x800000,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 03 E 0 TGID 0001 SRC 000001 DST 000001", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec00c0c0000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e575fb2e057538928490d"
        "433c08f86e46113fc1629624d83b11f8884bcf3890a124350cf02f86e46044ff05"
        "8a589d8398c4b8703cf0e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x03,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 03 E 0 TGID 0001 SRC 000001 DST 010000", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec00c0c0000038928490d433c02f86e"
        "46113fc1629489d8390010d000003824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e5329268444738928490d"
        "433c08f86e46113fc1629624d83b92720193033890a124350cf02f86e46044ff05"
        "8a589d8393cc3403fae8e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x010000,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x03,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 03 E 0 TGID 0001 SRC 000001 DST 020000", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec00c0c0000038928490d433c02f86e"
        "46113fc1629489d8390020e000003824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e631f3ea480038928490d"
        "433c08f86e46113fc1629624d83bd10b48b41c3890a124350cf02f86e46044ff05"
        "8a589d8392a0b0b3c08ce24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x020000,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x03,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 03 E 0 TGID 0001 SRC 000001 DST 040000", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec00c0c0000038928490d433c02f86e"
        "46113fc1629489d83907000000003824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e5b9fb14884738928490d"
        "433c08f86e46113fc1629624d83b61a85071323890a124350cf02f86e46044ff05"
        "8a589d83995444788954e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x040000,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x03,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 03 E 0 TGID 0001 SRC 000001 DST 080000", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec00c0c0000038928490d433c02f86e"
        "46113fc1629489d83908c00000003824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e73c22d1040038928490d"
        "433c08f86e46113fc1629624d83b3cff0b08473890a124350cf02f86e46044ff05"
        "8a589d83977452864788e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x080000,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x03,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 03 E 0 TGID 0001 SRC 000001 DST 100000", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec00c0c0000038928490d433c02f86e"
        "46113fc1629489d83911c00000003824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e60e9d9b848b38928490d"
        "433c08f86e46113fc1629624d83b84911d62a63890a124350cf02f86e46044ff05"
        "8a589d839b8478b94ae8e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x100000,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x03,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 03 E 0 TGID 0001 SRC 000001 DST 200000", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec00c0c0000038928490d433c02f86e"
        "46113fc1629489d83922c00000003824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e464eacf0d8638928490d"
        "433c08f86e46113fc1629624d83bfb0ef1e3583890a124350cf02f86e46044ff05"
        "8a589d8392d02a04708ce24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x200000,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x03,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 03 E 0 TGID 0001 SRC 000001 DST 400000", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec00c0c0000038928490d433c02f86e"
        "46113fc1629489d83943400000003824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e49700274b8838928490d"
        "433c08f86e46113fc1629624d83b00303838b43890a124350cf02f86e46044ff05"
        "8a589d83908c8b7d34c8e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x400000,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x03,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.4 LDU1 LCF 03 E 0 TGID 0001 SRC 000001 DST 800000", // name
        TONE_U7_01,                                            // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec00c0c0000038928490d433c02f86e"
        "46113fc1629489d83983800000003824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e575def443b738928490d"
        "433c08f86e46113fc1629624d83bfc0f3b7b443890a124350cf02f86e46044ff05"
        "8a589d839434c7cccc7ce24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x800000,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x03,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        4,                                                        // section
    },
    {
        "B.5 LDU2 LSD 40 41",       // name
        TONE_U7_10,                 // imbe
        "000000000000000000000000", // ssym
        // hex
        "5575f5ff77ff293ab8a4efb09a8ace24a1240d433c0be1b91844fcc162962760ec"
        "e24a1090d433c0be1b91844cfc162962760e4000000000038928490d433c02f86e"
        "46113fc1629489d83b00000000003824a124350cf02f86e41844ff058a589d8390"
        "0000000000e24a1240d433c0be1b91844ff0162962760ee0e0000000038928490d"
        "433c08f86e46113fc1629624d839ae8b48b6493890a124350cf02f86e46044ff05"
        "8a589d83b9a8f4f1fd60e24a12435033c0be1b91844ff0582962760e5009d0478c"
        "8928490d433c0be1b846113fc162962760ec",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0000,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU2,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x40, 0x41 },                                           // lsd
        false,                                                    // emergency
        5,                                                        // section
    },
    {
        "B.5 LDU2 LSD 42 44",       // name
        TONE_U7_10,                 // imbe
        "000000000000000000000000", // ssym
        // hex
        "5575f5ff77ff293ab8a4efb09a8ace24a1240d433c0be1b91844fcc162962760ec"
        "e24a1090d433c0be1b91844cfc162962760e4000000000038928490d433c02f86e"
        "46113fc1629489d83b00000000003824a124350cf02f86e41844ff058a589d8390"
        "0000000000e24a1240d433c0be1b91844ff0162962760ee0e0000000038928490d"
        "433c08f86e46113fc1629624d839ae8b48b6493890a124350cf02f86e46044ff05"
        "8a589d83b9a8f4f1fd60e24a12435033c0be1b91844ff0582962760e50955130cc"
        "8928490d433c0be1b846113fc162962760ec",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0000,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU2,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x42, 0x44 },                                           // lsd
        false,                                                    // emergency
        5,                                                        // section
    },
    {
        "B.5 LDU2 LSD 48 50",       // name
        TONE_U7_10,                 // imbe
        "000000000000000000000000", // ssym
        // hex
        "5575f5ff77ff293ab8a4efb09a8ace24a1240d433c0be1b91844fcc162962760ec"
        "e24a1090d433c0be1b91844cfc162962760e4000000000038928490d433c02f86e"
        "46113fc1629489d83b00000000003824a124350cf02f86e41844ff058a589d8390"
        "0000000000e24a1240d433c0be1b91844ff0162962760ee0e0000000038928490d"
        "433c08f86e46113fc1629624d839ae8b48b6493890a124350cf02f86e46044ff05"
        "8a589d83b9a8f4f1fd60e24a12435033c0be1b91844ff0582962760e5235943f0c"
        "8928490d433c0be1b846113fc162962760ec",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0000,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU2,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x48, 0x50 },                                           // lsd
        false,                                                    // emergency
        5,                                                        // section
    },
    {
        "B.5 LDU2 LSD 70 80",       // name
        TONE_U7_10,                 // imbe
        "000000000000000000000000", // ssym
        // hex
        "5575f5ff77ff293ab8a4efb09a8ace24a1240d433c0be1b91844fcc162962760ec"
        "e24a1090d433c0be1b91844cfc162962760e4000000000038928490d433c02f86e"
        "46113fc1629489d83b00000000003824a124350cf02f86e41844ff058a589d8390"
        "0000000000e24a1240d433c0be1b91844ff0162962760ee0e0000000038928490d"
        "433c08f86e46113fc1629624d839ae8b48b6493890a124350cf02f86e46044ff05"
        "8a589d83b9a8f4f1fd60e24a12435033c0be1b91844ff0582962760e5c1ce0138c"
        "8928490d433c0be1b846113fc162962760ec",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0000,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU2,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x70, 0x80 },                                           // lsd
        false,                                                    // emergency
        5,                                                        // section
    },
    {
        "B.6 LDU1 LCF 00 E 0 TGID 0001 SRC 000001 DST 000001", // name
        SILENCE_U7_01,                                         // imbe
        "000000000000000000000000",                            // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0ddb10ba14de2e8269363d981f98f88ec62b8011"
        "b10ba05de2e8269363d981f86f88ec62b801800000000006c42e85de2e809a4d8f"
        "6607e6f88ec48ae004000000001c6c10ba1778ba09a4d8f4981f9be23b18ae0060"
        "0000000071b10ba174e2e8269363d981f9bc88ec62b8012de5d548ade6c42e85de"
        "2e82684d8f6607e6f88ec628e006a141c2d2ba6c40ba1778ba09a4d8f6601f9be2"
        "3b18ae0044c8fb0235a5b10ba17788e8269363d981f9be20ec62b8018000000018"
        "c42e85de2e8269363c6607e6f88ec62b8010",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        6,                                                        // section
    },
    {
        "B.6 LDU2 LSD 40 40",       // name
        SILENCE_U7_10,              // imbe
        "000000000000000000000000", // ssym
        // hex
        "5575f5ff77ff293ab8a4efb09a8adb10ba14de2e8269363d981f98f88ec62b8019"
        "b10ba05de2e8269363d981f86f88ec62b801000000000006c42e85de2e809a4d8f"
        "6607e6f88ec48ae00600000000006c10ba1778ba09a4d8f4981f9be23b18ae0040"
        "0000000001b10ba174e2e8269363d981f9bc88ec62b801a0e000000006c42e85de"
        "2e82684d8f6607e6f88ec628e004ae8b48b6496c40ba1778ba09a4d8f6601f9be2"
        "3b18ae0069a8f4f1fd61b10ba17788e8269363d981f9be20ec62b8011009d009d8"
        "c42e85de2e8269363c6607e6f88ec62b8018",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU2,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x40, 0x40 },                                           // lsd
        false,                                                    // emergency
        6,                                                        // section
    },
    {
        "B.10 HDU TGID 0001 MI 00", // name
        nullptr,                    // imbe
        "00000000000",              // ssym
        // hex
        "5575f5ff77ff29300cced77e007080000000000000000000000000000000000000"
        "00000000000000000000000837180000000000000000000000018eb5e094527c2a"
        "23540d9f347cf1d41e421ea2358bfc312a5e37184a9651b830a4f80c754c751000",
        0x000000,                                                 // src
        0x000000,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_HDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        10,                                                       // section
    },
    {
        "B.10 LDU1 LCF 00 E 0 TGID 0001 SRC 000001 DST 000001", // name
        TONE_U7_01,                                             // imbe
        "000000000000000000000000",                             // ssym
        // hex
        "5575f5ff77ff2935547bcb194d0dce24a1240d433c0be1b91844fcc162962760e4"
        "e24a1090d433c0be1b91844cfc162962760ec000000000038928490d433c02f86e"
        "46113fc1629489d839000000001c3824a124350cf02f86e41844ff058a589d83b0"
        "0000000070e24a1240d433c0be1b91844ff0162962760e6de5d548ade38928490d"
        "433c08f86e46113fc1629624d83ba141c2d2ba3890a124350cf02f86e46044ff05"
        "8a589d8394c8fb0235a4e24a12435033c0be1b91844ff0582962760ec00000000c"
        "8928490d433c0be1b846113fc162962760e4",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU1,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x00, 0x00 },                                           // lsd
        false,                                                    // emergency
        10,                                                       // section
    },
    {
        "B.10 LDU2 LSD 40 41",      // name
        TONE_U7_10,                 // imbe
        "000000000000000000000000", // ssym
        // hex
        "5575f5ff77ff293ab8a4efb09a8ace24a1240d433c0be1b91844fcc162962760ec"
        "e24a1090d433c0be1b91844cfc162962760e4000000000038928490d433c02f86e"
        "46113fc1629489d83b00000000003824a124350cf02f86e41844ff058a589d8390"
        "0000000000e24a1240d433c0be1b91844ff0162962760ee0e0000000038928490d"
        "433c08f86e46113fc1629624d839ae8b48b6493890a124350cf02f86e46044ff05"
        "8a589d83b9a8f4f1fd60e24a12435033c0be1b91844ff0582962760e5009d0478c"
        "8928490d433c0be1b846113fc162962760ec",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_LDU2,                                      // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x40, 0x41 },                                           // lsd
        false,                                                    // emergency
        10,                                                       // section
    },
    {
        "B.10 TDU", // name
        nullptr,    // imbe
        "00",       // ssym
        // hex
        "5575f5ff77ff2933385ddca33b5b80000000",
        0x000001,                                                 // src
        0x000001,                                                 // dst
        0x0000,                                                   // kid
        0x0001,                                                   // tgid
        0x293,                                                    // nac
        P25::Nid::DUID_TDU,                                       // duid
        0x00,                                                     // lcf
        0x00,                                                     // mfid
        0x80,                                                     // algid
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, // mi
        { 0x40, 0x41 },                                           // lsd
        false,                                                    // emergency
        10,                                                       // section
    },
};

#endif // P25_BAAB_VECTORS_H

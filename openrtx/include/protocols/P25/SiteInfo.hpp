/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_SITE_INFO_H
#define P25_SITE_INFO_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "protocols/P25/Tsbk.hpp"
#include <array>
#include <cstddef>
#include <cstdint>

namespace P25
{

/// Secondary control channels a site keeps.
static constexpr size_t SITE_ALTERNATES = 4;

/**
 * What a control channel tells about its site: the identity of the system
 * and the site, the control channels and the network time.
 */
struct SiteInfo {
    std::array<uint16_t, SITE_ALTERNATES> alternates; ///< Secondary CCs.
    Tsbk::Sync time;          ///< Last network time, if time.valid.
    uint32_t wacn;            ///< WACN, from the network status.
    uint16_t sysId;           ///< System ID.
    uint16_t nac;             ///< NAC of the control channel.
    uint16_t channel;         ///< Control channel, from the site status.
    uint8_t rfss;             ///< RFSS ID.
    uint8_t site;             ///< Site ID.
    uint8_t lra;              ///< Location registration area.
    uint8_t ssc;              ///< System service class.
    uint8_t alternateCount;   ///< Secondary CCs known.
    uint8_t networkKnown : 1; ///< A network status came.
    uint8_t siteKnown    : 1; ///< An RFSS status came.
    uint8_t _reserved    : 6;
};

} // namespace P25

#endif // P25_SITE_INFO_H

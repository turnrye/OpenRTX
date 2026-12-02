/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/modem/DSP.hpp"
#include "hwconfig.h"

#ifdef CONFIG_P25

Fir<float, std::tuple_size<decltype(P25::rx_filter_24k)>::value>
    P25::rxf_24k(P25::rx_filter_24k);

#endif /* CONFIG_P25 */

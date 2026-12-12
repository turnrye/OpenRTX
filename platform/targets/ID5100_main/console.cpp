/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The [DATA] port (SCI5, 38400 8N1) of the ID-5100 main unit:
 *
 * - Stock updater: the bytes 34 84 00 hand over to the boot block's loader
 *   (0xFFFFC7AE) from the receive interrupt, as the stock firmware does, so
 *   the PC update tool can always reflash the radio.
 */
#include <cstdint>
#include "console.h"
#include "hwconfig.h"
#include "sci_rx610.h"

namespace
{

constexpr uintptr_t BOOT_LOADER_CORE = 0xFFFFC7AE;

uint32_t window; // last three bytes, for the updater sequence

} // namespace

/**
 * SCI5 receive hook: the stock updater sequence, from the interrupt. 34 84 00
 * hands this CPU to Icom's loader.
 */
extern "C" void sci_rxHook(int ch, uint8_t c)
{
    if (ch != UPDATE_SCI)
        return;

    window = ((window << 8) | c) & 0xFFFFFFu;
    if (window == 0x348400u) {
        asm volatile("clrpsw i" ::: "memory");
        sci_putc(UPDATE_SCI, 0xAA);
        reinterpret_cast<void (*)()>(BOOT_LOADER_CORE)();
        for (;;)
            ;
    }
}

void console_init()
{
    sci_init(UPDATE_SCI, SCI_BRR_38400, SCI_SEMR_38400);
}

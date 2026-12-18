/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The app-valid marker Icom's boot block checks at 0x17FF0 before it starts
 * an application (nine bytes, the text below and its terminator), and the
 * address of the application's vector table at 0x17FFC. Without the marker
 * the boot block stays in its update loader: a flasher writes this page
 * last.
 */
#include <stdint.h>

extern void (*const h8s_vectors[])(void);

struct appSignature {
    char marker[9];
    uint8_t pad[3];
    void (*const *vectors)(void);
};

__attribute__((section(".signature"), used))
const struct appSignature app_signature = {
    "Icom Inc",
    { 0xFF, 0xFF, 0xFF },
    h8s_vectors,
};

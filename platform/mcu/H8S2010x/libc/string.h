/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The part of <string.h> a freestanding H8S build uses (libc_mini.c): the
 * toolchain has GCC and libgcc only, no C library.
 */
#ifndef H8S_LIBC_STRING_H
#define H8S_LIBC_STRING_H

#include <stddef.h>

void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
char *strncpy(char *dst, const char *src, size_t n);

#endif /* H8S_LIBC_STRING_H */

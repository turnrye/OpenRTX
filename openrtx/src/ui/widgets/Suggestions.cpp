/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "widgets/Suggestions.hpp"
#include "base/UiText.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>

namespace ortxui
{

constexpr size_t Suggestions::VALUE_LEN;
constexpr size_t Suggestions::LABEL_LEN;
constexpr uint8_t Suggestions::CAPACITY;

/**
 * Compare a character case-insensitively.
 *
 * @param a: character.
 * @param b: character.
 * @return true if they are the same letter or character.
 */
static bool sameChar(char a, char b)
{
    return toupper(static_cast<unsigned char>(a))
        == toupper(static_cast<unsigned char>(b));
}

/**
 * Check whether a string starts with a text, case ignored.
 *
 * @param s: string.
 * @param t: text.
 * @param len: length of the text.
 * @return true if it does.
 */
static bool startsWith(const char *s, const char *t, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if ((s[i] == '\0') || !sameChar(s[i], t[i]))
            return false;
    }
    return true;
}

/**
 * Check whether a string contains a text, case ignored.
 *
 * @param s: string.
 * @param t: text.
 * @param len: length of the text.
 * @return true if it does.
 */
static bool contains(const char *s, const char *t, size_t len)
{
    for (; *s != '\0'; s++) {
        if (startsWith(s, t, len))
            return true;
    }
    return false;
}

/**
 * Copy a string into a buffer, cut to fit between two characters.
 *
 * @param dst: buffer.
 * @param cap: buffer size.
 * @param src: string, or nullptr for an empty one.
 */
static void copyText(char *dst, size_t cap, const char *src)
{
    if (src == nullptr)
        src = "";

    size_t n = strnlen(src, cap - 1);
    if (src[n] != '\0') {
        /* Do not keep the first bytes of a cut UTF-8 character. */
        while ((n > 0) && ((static_cast<uint8_t>(src[n]) & 0xC0u) == 0x80u))
            n--;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

Suggestions::Suggestions()
{
    clear();
}

void Suggestions::clear()
{
    count = 0;
    shownCount = 0;
    rowText[0] = '\0';
}

bool Suggestions::add(const char *value, const char *label, Kind kind)
{
    if ((value == nullptr) || (value[0] == '\0'))
        return false;

    const size_t len = strnlen(value, VALUE_LEN - 1);
    for (uint8_t i = 0; i < count; i++) {
        Entry &e = entries[i];
        if ((e.kind != kind) || (strlen(e.value) != len)
            || !startsWith(e.value, value, len))
            continue;

        if ((e.label[0] == '\0') && (label != nullptr))
            copyText(e.label, sizeof(e.label), label);
        return false;
    }

    if (count == CAPACITY)
        return false;

    Entry &e = entries[count];
    copyText(e.value, sizeof(e.value), value);
    copyText(e.label, sizeof(e.label), label);
    e.kind = kind;
    visible[shownCount++] = count++;
    return true;
}

bool Suggestions::matches(const Entry &e, const char *typed, size_t len)
{
    return startsWith(e.value, typed, len) || contains(e.label, typed, len);
}

void Suggestions::filter(const char *typed)
{
    if (typed == nullptr)
        typed = "";

    /* A text field pads with blanks: they are not part of the text. */
    while (*typed == ' ')
        typed++;
    size_t len = strlen(typed);
    while ((len > 0) && (typed[len - 1] == ' '))
        len--;

    shownCount = 0;
    for (uint8_t i = 0; i < count; i++) {
        if ((len == 0) || matches(entries[i], typed, len))
            visible[shownCount++] = i;
    }
}

const Suggestions::Entry *Suggestions::shown(uint16_t row) const
{
    if (row >= shownCount)
        return nullptr;
    return &entries[visible[row]];
}

void Suggestions::rowAt(uint16_t index, ListItem &out) const
{
    const Entry *e = shown(index);
    if (e == nullptr)
        return;

    const char *prefix = "";
    if (e->kind == Kind::Group)
        prefix = STR(talkgroupShort).str();
    else if (e->kind == Kind::Individual)
        prefix = STR(idShort).str();

    sniprintf(rowText, sizeof(rowText), "%s%s%s%s", prefix, e->value,
              (e->label[0] != '\0') ? "  " : "", e->label);
    out.label = UiText(rowText);
}

} // namespace ortxui

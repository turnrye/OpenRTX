/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * CAT commands of the D-STAR settings: routing and text message. The
 * callsign is ZC's, shared with the other digital modes.
 */

#include "core/cat/commands.hpp"
#include <array>
#include <cerrno>
#include <cstring>

// Characters of a D-STAR callsign field, and of the suffix
static constexpr size_t CALL_CHARS = 8;
static constexpr size_t SUFFIX_CHARS = 4;

// Characters of the text message
static constexpr size_t MESSAGE_CHARS = 20;

// Characters of a ZG record: UR, RPT1, RPT2, suffix
static constexpr size_t ROUTE_CHARS = (3 * CALL_CHARS) + SUFFIX_CHARS;

/**
 * The routing of the D-STAR settings, as ZG carries it.
 */
struct Route {
    std::array<char, CALL_CHARS + 1> ur;
    std::array<char, CALL_CHARS + 1> rpt1;
    std::array<char, CALL_CHARS + 1> rpt2;
    std::array<char, SUFFIX_CHARS + 1> suffix;
};

/**
 * Append a field, padded with spaces to its width.
 *
 * @param answer: answer to append to.
 * @param text: field, null-terminated.
 * @param width: width of the field.
 */
static void appendPadded(CatAnswer &answer, const char *text,
                         const size_t width)
{
    const size_t len = strnlen(text, width);

    answer.append(text, len);
    for (size_t i = len; i < width; i++)
        answer.append(' ');
}

/**
 * Take a field of a ZG record: upper-cased, its trailing spaces dropped.
 * A D-STAR routing field holds letters, digits, spaces and '/'.
 *
 * @param text: field text, width characters.
 * @param width: width of the field.
 * @param out: field, null-terminated, width + 1 bytes.
 * @return true if the field is valid.
 */
static bool parseField(const char *text, const size_t width, char *out)
{
    size_t len = width;
    while ((len > 0) && (text[len - 1] == ' '))
        len--;

    for (size_t i = 0; i < len; i++) {
        char c = text[i];
        if ((c >= 'a') && (c <= 'z'))
            c = static_cast<char>(c - 'a' + 'A');

        const bool valid = ((c >= 'A') && (c <= 'Z'))
                        || ((c >= '0') && (c <= '9')) || (c == ' ')
                        || (c == '/');
        if (valid == false)
            return false;

        out[i] = c;
    }

    out[len] = '\0';
    return true;
}

int cat_cmdZG(const CatRequest &req, CatAnswer &answer)
{
    Route route;

    if (req.len == 0) {
        route = cat_lockState([](const state_t &s) {
            Route r;
            strncpy(r.ur.data(), s.settings.dstar_ur, r.ur.size());
            strncpy(r.rpt1.data(), s.settings.dstar_rpt1, r.rpt1.size());
            strncpy(r.rpt2.data(), s.settings.dstar_rpt2, r.rpt2.size());
            strncpy(r.suffix.data(), s.settings.dstar_suffix, r.suffix.size());
            return r;
        });

        answer.append("ZG", 2);
        appendPadded(answer, route.ur.data(), CALL_CHARS);
        appendPadded(answer, route.rpt1.data(), CALL_CHARS);
        appendPadded(answer, route.rpt2.data(), CALL_CHARS);
        appendPadded(answer, route.suffix.data(), SUFFIX_CHARS);
        return 0;
    }

    const char *text = req.args;
    bool valid = (req.len == ROUTE_CHARS)
              && parseField(text, CALL_CHARS, route.ur.data())
              && parseField(text + CALL_CHARS, CALL_CHARS, route.rpt1.data())
              && parseField(text + (2 * CALL_CHARS), CALL_CHARS,
                            route.rpt2.data())
              && parseField(text + (3 * CALL_CHARS), SUFFIX_CHARS,
                            route.suffix.data());
    if (valid == false)
        return -EINVAL;

    cat_editSettings([&route](struct settings &st) {
        strcpy(st.dstar_ur, route.ur.data());
        strcpy(st.dstar_rpt1, route.rpt1.data());
        strcpy(st.dstar_rpt2, route.rpt2.data());
        strcpy(st.dstar_suffix, route.suffix.data());
    });
    return 0;
}

int cat_cmdZQ(const CatRequest &req, CatAnswer &answer)
{
    std::array<char, MESSAGE_CHARS + 1> message;

    if (req.len == 0) {
        message = cat_lockState([](const state_t &s) {
            std::array<char, MESSAGE_CHARS + 1> m;
            strncpy(m.data(), s.settings.dstar_message, m.size());
            return m;
        });

        answer.append("ZQ", 2);
        appendPadded(answer, message.data(), MESSAGE_CHARS);
        return 0;
    }

    if (req.len > MESSAGE_CHARS)
        return -EINVAL;

    // Printable ASCII: the slow data carries seven bits a character
    size_t len = req.len;
    while ((len > 0) && (req.args[len - 1] == ' '))
        len--;

    for (size_t i = 0; i < len; i++) {
        const char c = req.args[i];
        if ((c < ' ') || (c > '~'))
            return -EINVAL;

        message[i] = c;
    }
    message[len] = '\0';

    cat_editSettings([&message](struct settings &st) {
        strcpy(st.dstar_message, message.data());
    });
    return 0;
}

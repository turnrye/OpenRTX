/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "widgets/ListModel.hpp"
#include "widgets/Suggestions.hpp"

using namespace ortxui;

using Kind = Suggestions::Kind;

/**
 * Get the value of a shown row.
 *
 * @param s: suggestions.
 * @param row: row.
 * @return the value, or "" past the last row.
 */
static const char *valueAt(const Suggestions &s, uint16_t row)
{
    const Suggestions::Entry *e = s.shown(row);
    return (e != nullptr) ? e->value : "";
}

/**
 * Get the text of a shown row.
 *
 * @param s: suggestions.
 * @param row: row.
 * @return the text, valid until the next call.
 */
static const char *rowText(const Suggestions &s, uint16_t row)
{
    ListItem it;
    s.rowAt(row, it);
    return it.label.str();
}

TEST_CASE("Suggestions keep the order they were added in", "[ui][suggestions]")
{
    Suggestions s;
    REQUIRE(s.add("W1AW", nullptr, Kind::Plain));
    REQUIRE(s.add("ALL", nullptr, Kind::Plain));
    REQUIRE(s.add("N0CALL", "Bob", Kind::Plain));

    REQUIRE(s.size() == 3);
    REQUIRE(s.rowCount() == 3);
    REQUIRE(strcmp(valueAt(s, 0), "W1AW") == 0);
    REQUIRE(strcmp(valueAt(s, 1), "ALL") == 0);
    REQUIRE(strcmp(valueAt(s, 2), "N0CALL") == 0);
    REQUIRE(s.shown(3) == nullptr);
}

TEST_CASE("A value is offered once", "[ui][suggestions]")
{
    Suggestions s;
    REQUIRE(s.add("W1AW", nullptr, Kind::Plain));

    SECTION("Case is ignored, and the first label stays")
    {
        REQUIRE_FALSE(s.add("w1aw", "Hiram", Kind::Plain));
        REQUIRE_FALSE(s.add("W1AW", "Other", Kind::Plain));
        REQUIRE(s.size() == 1);
        REQUIRE(strcmp(s.shown(0)->label, "Hiram") == 0);
    }

    SECTION("A talkgroup and an ID with the same number are both offered")
    {
        REQUIRE(s.add("91", nullptr, Kind::Group));
        REQUIRE(s.add("91", nullptr, Kind::Individual));
        REQUIRE(s.size() == 3);
    }

    SECTION("A longer value is another value")
    {
        REQUIRE(s.add("W1AWX", nullptr, Kind::Plain));
        REQUIRE(s.size() == 2);
    }

    SECTION("Empty values are not offered")
    {
        REQUIRE_FALSE(s.add("", "Nobody", Kind::Plain));
        REQUIRE_FALSE(s.add(nullptr, "Nobody", Kind::Plain));
        REQUIRE(s.size() == 1);
    }
}

TEST_CASE("Suggestions stop at their capacity", "[ui][suggestions]")
{
    Suggestions s;
    char value[8];
    for (uint8_t i = 0; i < Suggestions::CAPACITY; i++) {
        snprintf(value, sizeof(value), "%u", static_cast<unsigned>(i + 1));
        REQUIRE(s.add(value, nullptr, Kind::Group));
    }

    REQUIRE_FALSE(s.add("999", nullptr, Kind::Group));
    REQUIRE(s.size() == Suggestions::CAPACITY);
}

TEST_CASE("Typed text keeps the suggestions starting with it",
          "[ui][suggestions]")
{
    Suggestions s;
    s.add("W1AW", nullptr, Kind::Plain);
    s.add("N0CALL", "Bob", Kind::Plain);
    s.add("W2XYZ", nullptr, Kind::Plain);
    s.add("ECHO", "Reflector echo", Kind::Plain);

    SECTION("A prefix of the value, case ignored")
    {
        s.filter("w");
        REQUIRE(s.rowCount() == 2);
        REQUIRE(strcmp(valueAt(s, 0), "W1AW") == 0);
        REQUIRE(strcmp(valueAt(s, 1), "W2XYZ") == 0);
    }

    SECTION("Any part of the label")
    {
        s.filter("echo");
        REQUIRE(s.rowCount() == 1);
        REQUIRE(strcmp(valueAt(s, 0), "ECHO") == 0);

        s.filter("bob");
        REQUIRE(s.rowCount() == 1);
        REQUIRE(strcmp(valueAt(s, 0), "N0CALL") == 0);
    }

    SECTION("Not the middle of the value")
    {
        s.filter("1AW");
        REQUIRE(s.rowCount() == 0);
    }

    SECTION("Blanks the field pads with are ignored")
    {
        s.filter(" W2 ");
        REQUIRE(s.rowCount() == 1);
        REQUIRE(strcmp(valueAt(s, 0), "W2XYZ") == 0);
    }

    SECTION("Empty text, or none, shows every suggestion")
    {
        s.filter("W2");
        s.filter(" ");
        REQUIRE(s.rowCount() == 4);
        s.filter("W2");
        s.filter(nullptr);
        REQUIRE(s.rowCount() == 4);
    }

    SECTION("Text matching nothing shows nothing")
    {
        s.filter("Q");
        REQUIRE(s.rowCount() == 0);
        REQUIRE(s.shown(0) == nullptr);
    }
}

TEST_CASE("A suggestion row shows its kind, value and label",
          "[ui][suggestions]")
{
    Suggestions s;
    s.add("W1AW", nullptr, Kind::Plain);
    s.add("91", "Worldwide", Kind::Group);
    s.add("3100001", "Alice", Kind::Individual);

    REQUIRE(strcmp(rowText(s, 0), "W1AW") == 0);
    REQUIRE(strcmp(rowText(s, 1), "TG91  Worldwide") == 0);
    REQUIRE(strcmp(rowText(s, 2), "ID3100001  Alice") == 0);
}

TEST_CASE("A long label is cut between two characters", "[ui][suggestions]")
{
    /* Fifteen ASCII characters, then a two-byte one across the limit. */
    Suggestions s;
    s.add("1", "ABCDEFGHIJKLMNO\xC3\xA9", Kind::Individual);
    REQUIRE(strcmp(s.shown(0)->label, "ABCDEFGHIJKLMNO") == 0);
}

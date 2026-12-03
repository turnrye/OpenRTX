/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_SUGGESTIONS_HPP
#define ORTX_UI_SUGGESTIONS_HPP

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include "widgets/ListModel.hpp"

namespace ortxui
{

/**
 * Values offered for a text field, in the order they were added, and the
 * ones matching what was typed. The table is bounded and filled once, when
 * the field opens; filtering only rewrites an index, so typing allocates
 * nothing.
 *
 * An entry matches the typed text, case ignored and surrounding blanks
 * dropped, when its value starts with it or its label contains it: typing
 * the start of a callsign or ID finds it, and typing part of a name or alias
 * finds that too. Empty text matches everything.
 *
 * As a ListModel each match is a row, the value then the label, a group
 * value marked "TG" and an individual one "ID".
 */
class Suggestions : public ListModel
{
public:
    /** What a value addresses. */
    enum class Kind : uint8_t {
        Plain,      ///< A callsign, shown as is
        Group,      ///< A talkgroup
        Individual, ///< One radio's ID
    };

    /** Longest value, with the NUL: a callsign or an eight-digit ID. */
    static constexpr size_t VALUE_LEN = 10;

    /** Longest label kept, with the NUL. */
    static constexpr size_t LABEL_LEN = 17;

    /** Most entries kept. */
    static constexpr uint8_t CAPACITY = 32;

    /** One value offered. */
    struct Entry {
        char value[VALUE_LEN]; ///< Text the field takes
        char label[LABEL_LEN]; ///< Name or alias shown beside it, or empty
        Kind kind;             ///< What the value addresses
    };

    /** Constructor. */
    Suggestions();

    /** Destructor. */
    ~Suggestions() = default;

    /** Drop every entry. */
    void clear();

    /**
     * Offer a value after those already offered, and show it. A value offered
     * already, case ignored, with the same kind is not added again; if it has
     * no label yet it takes this one.
     *
     * @param value: value, cut to VALUE_LEN - 1 characters.
     * @param label: name or alias, cut to fit, or nullptr.
     * @param kind: what the value addresses.
     * @return false if the value is empty, offered already, or the table is
     * full.
     */
    bool add(const char *value, const char *label, Kind kind);

    /**
     * Show only the entries matching a text.
     *
     * @param typed: text typed, or nullptr to show every entry.
     */
    void filter(const char *typed);

    /**
     * Get the number of entries offered.
     *
     * @return the number of entries.
     */
    uint8_t size() const
    {
        return count;
    }

    /**
     * Get a shown entry.
     *
     * @param row: row, from 0.
     * @return the entry, or nullptr past the last row.
     */
    const Entry *shown(uint16_t row) const;

    /**
     * Get the number of entries shown.
     *
     * @return the number of rows.
     */
    uint16_t rowCount() const override
    {
        return shownCount;
    }

    /**
     * Fill a row with an entry's value and label.
     *
     * @param index: row.
     * @param out: the row; its label points at a buffer valid until the next
     * call.
     */
    void rowAt(uint16_t index, ListItem &out) const override;

    /** Every row is one label. */
    bool plainRows() const override
    {
        return true;
    }

private:
    /**
     * Check whether an entry matches a text.
     *
     * @param e: entry.
     * @param typed: text, without surrounding blanks.
     * @param len: length of the text, not 0.
     * @return true for a prefix of the value or a part of the label.
     */
    static bool matches(const Entry &e, const char *typed, size_t len);

    /** Longest row text: a prefix, the value, a gap and the label. */
    static constexpr size_t ROW_LEN = 4 + VALUE_LEN + 2 + LABEL_LEN;

    std::array<Entry, CAPACITY> entries;   ///< Entries, in the order added
    std::array<uint8_t, CAPACITY> visible; ///< Entry of each row
    mutable char rowText[ROW_LEN];         ///< Text of the last row read
    uint8_t count;                         ///< Entries offered
    uint8_t shownCount;                    ///< Entries shown
};

} // namespace ortxui

#endif /* ORTX_UI_SUGGESTIONS_HPP */

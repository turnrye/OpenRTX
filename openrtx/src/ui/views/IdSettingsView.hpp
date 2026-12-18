/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_IDSETTINGSVIEW_HPP
#define ORTX_UI_IDSETTINGSVIEW_HPP

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>
#include "views/SettingsListView.hpp"
#include "widgets/TextInput.hpp"

namespace ortxui
{

/**
 * A settings list whose Custom rows are numbers typed on the keypad: DMR and
 * P25 IDs, talkgroups and codes. The view says which rows those are and
 * where their values live; this class edits them in place.
 */
class IdSettingsView : public SettingsListView
{
public:
    /** Constructor. */
    IdSettingsView() = default;

    /** Destructor. */
    ~IdSettingsView() = default;

protected:
    /** A number a Custom row edits. */
    struct IdField {
        uint32_t value; ///< Current value
        uint32_t min;   ///< Smallest value accepted
        uint32_t max;   ///< Largest value accepted
        uint8_t base;   ///< 10, or 16 for a code shown in hex
        uint8_t digits; ///< Digits shown for a hex code, 0 for any
    };

    /**
     * Describe the number a Custom row edits.
     *
     * @param row: Custom row.
     * @param f: filled with the row's number.
     */
    virtual void idField(uint8_t row, IdField &f) const = 0;

    /**
     * Store a number typed in a Custom row.
     *
     * @param row: Custom row.
     * @param value: number, at most the row's max.
     */
    virtual void storeId(uint8_t row, uint32_t value) = 0;

private:
    /** Load the row's number into the editor. */
    void onBeginEdit(uint8_t row) override;

    /** Drive the number editor. */
    bool onEditEvent(const Event &e) override;

    /** Render the number, bracketed at the cursor while it is edited. */
    void refreshCustom(uint8_t row, bool speak) override;

    /** Keep the number being edited. */
    void saveCustom(EditBlob<CUSTOM_EDIT> &e) const override;

    /** Reopen the edit kept by saveCustom(). */
    void restoreCustom(const EditBlob<CUSTOM_EDIT> &e) override;

    /**
     * Bind the editor to idBuf for a row.
     *
     * @param row: Custom row.
     */
    void bindId(uint8_t row);

    /**
     * Format a row's number as shown.
     *
     * @param row: Custom row.
     * @param out: output buffer.
     * @param cap: output buffer size.
     */
    void formatId(uint8_t row, char *out, size_t cap) const;

    /** Longest number: eight digits, a 24-bit ID. */
    static constexpr size_t ID_DIGITS = 8;

    /** A number edit kept while the view is destroyed. */
    struct IdEdit {
        char text[ID_DIGITS + 1]; ///< Digits being edited
        uint8_t cursor;           ///< Cursor position
    };

    char idBuf[ID_DIGITS + 1] = {}; ///< Number being edited
    TextInput idInput;              ///< Field editing idBuf
};

} // namespace ortxui

#endif /* ORTX_UI_IDSETTINGSVIEW_HPP */

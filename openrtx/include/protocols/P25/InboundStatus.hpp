/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_INBOUND_STATUS_H
#define P25_INBOUND_STATUS_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>

namespace P25
{

/**
 * The state of a repeater's inbound channel, read from the status symbols of
 * the data units it transmits: what a subscriber checks before keying up
 * politely (TIA-102.BAAD-B 2.6 and 4.1).
 *
 * A status symbol is the dibit after every 70 bits of a data unit
 * (TIA-102.BAAA-B 7.4, table 16). A repeater sends "inbound busy" while it
 * hears a subscriber and "inbound idle" otherwise; "unknown" carries no
 * information. Each received unit is judged by the majority of its busy
 * and idle symbols, so one corrupted symbol does not flip the state. A busy
 * channel turns idle by itself once no unit has confirmed it for HOLD_MS:
 * without carrier or frame sync the channel counts as idle.
 */
class InboundStatus
{
public:
    /**
     * Status symbol values, first bit transmitted as the most significant.
     */
    enum Symbol : uint8_t {
        UNKNOWN_TALKAROUND = 0x0, ///< Unknown, sent in talk-around.
        INBOUND_BUSY = 0x1,       ///< Inbound channel busy, repeater only.
        UNKNOWN_INBOUND = 0x2,    ///< Unknown, sent to or by a repeater.
        INBOUND_IDLE = 0x3,       ///< Inbound channel idle, repeater only.
    };

    /**
     * Constructor.
     */
    InboundStatus();

    /**
     * Destructor.
     */
    ~InboundStatus();

    /**
     * Forget the channel state: the channel counts as idle.
     */
    void reset();

    /**
     * Read the status symbols of a received data unit.
     *
     * @param unit: the unit bits, frame sync first, status symbols in place.
     * @param bits: length of the unit in bits.
     * @param now: time of reception, in milliseconds.
     */
    void update(const uint8_t *unit, size_t bits, uint32_t now);

    /**
     * Tell whether the inbound channel is busy.
     *
     * @param now: current time, in milliseconds.
     * @return true if the last unit to tell said busy, no longer than
     * HOLD_MS ago.
     */
    bool busy(uint32_t now) const;

    /**
     * Read one status symbol of a data unit.
     *
     * @param unit: the unit bits, frame sync first.
     * @param index: index of the status symbol, 0 for the first one.
     * @return the status symbol.
     */
    static Symbol symbol(const uint8_t *unit, size_t index);

    /**
     * Set every status symbol of a data unit to the same value, as a
     * subscriber sends them.
     *
     * @param unit: the unit bits, frame sync first.
     * @param bits: length of the unit in bits.
     * @param value: the status symbol to send.
     */
    static void fill(uint8_t *unit, size_t bits, Symbol value);

private:
    /// Time a busy unit holds the channel busy: three LDUs of 180 ms, so
    /// that two units lost in a row do not open the channel.
    static constexpr uint32_t HOLD_MS = 540;

    uint32_t busySince; ///< Reception time of the last busy unit.
    bool busyState;     ///< The last unit to tell said busy.
};

} // namespace P25

#endif // P25_INBOUND_STATUS_H

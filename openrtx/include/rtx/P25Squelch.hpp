/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25SQUELCH_H
#define P25SQUELCH_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstdint>

/**
 * Squelch of a P25 subscriber: which received calls are played, in one of
 * the three modes a subscriber shall support, Normal, Selective and Monitor
 * (TIA-102.BAAD-B 6.1.1.3 for group calls, 6.4.1.3 for unit-to-unit calls),
 * and a fourth for a private call session. Encrypted voice stays muted in
 * every mode, as Monitor allows.
 */
class P25Squelch
{
public:
    /**
     * Squelch modes.
     */
    enum Mode : uint8_t {
        MODE_NORMAL,    ///< Our NAC, any destination.
        MODE_SELECTIVE, ///< Our NAC, to one of our talkgroups or our ID.
        MODE_MONITOR,   ///< Any NAC, any destination.
        MODE_PRIVATE,   ///< Our NAC, to our ID, or an emergency group call.
    };

    /// Receive NAC that accepts any NAC.
    static constexpr uint16_t NAC_ANY = 0xF7E;

    /**
     * Constructor.
     */
    P25Squelch();

    /**
     * Destructor.
     */
    ~P25Squelch();

    /**
     * Set the squelch mode and what the radio answers to.
     *
     * @param mode: squelch mode.
     * @param nac: receive NAC, NAC_ANY to accept any.
     * @param unitId: our unit ID.
     * @param talkgroup: our talkgroup.
     */
    void configure(const Mode mode, const uint16_t nac, const uint32_t unitId,
                   const uint32_t talkgroup);

    /**
     * Check the NAC of a received data unit.
     *
     * @param nac: received NAC.
     * @return true if the unit is to be received.
     */
    bool nacPasses(const uint16_t nac) const;

    /**
     * Check the destination of a received call, from its link control.
     *
     * @param unitToUnit: the call is a unit-to-unit call, not a group call.
     * @param dst: destination unit ID or talkgroup.
     * @param emergency: the call is an emergency call, which a subscriber
     * shall indicate (TIA-102.BAAD-B 6.2.1.2): it plays through a private
     * call session.
     * @return true if the call is to be played.
     */
    bool callPasses(const bool unitToUnit, const uint32_t dst,
                    const bool emergency = false) const;

private:
    /// Talkgroup every unit is a member of (TIA-102.BAAD-B 6.3).
    static constexpr uint32_t TGID_ALL_CALL = 0xFFFF;

    uint32_t unitId;    ///< Our unit ID.
    uint32_t talkgroup; ///< Our talkgroup.
    uint16_t nac;       ///< Receive NAC.
    Mode mode;          ///< Squelch mode.
};

#endif // P25SQUELCH_H

/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_BURST_H
#define DMR_BURST_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * A received DMR burst, as a baseband hands it to the layers above: what the
 * burst was and what of its signalling the baseband decoded. This is where
 * the baseband ends. A chip such as the HR_C6000 does the physical layer and
 * the forward error correction of the data link layer in silicon; a software
 * modem would do them in code. Either way the layers above see the same
 * bursts, so the call control, the services and their tests are shared by
 * every DMR radio.
 *
 * The protocol layer is written in C, as the baseband interface and the
 * driver code feeding it are.
 */

/**
 * Data types of a data or control burst, carried in its slot type: ETSI TS
 * 102 361-1, 9.3.6, table 9.22. Values 11 to 15 are reserved.
 */
enum dmrDataType {
    DMR_DATA_PI_HEADER = 0x00,    ///< Privacy indicator header.
    DMR_DATA_VOICE_HEADER = 0x01, ///< Voice link control header.
    DMR_DATA_TERMINATOR = 0x02,   ///< Terminator with link control.
    DMR_DATA_CSBK = 0x03,         ///< Control signalling block.
    DMR_DATA_MBC_HEADER = 0x04,   ///< Multi block control header.
    DMR_DATA_MBC_CONTINUE = 0x05, ///< Multi block control continuation.
    DMR_DATA_HEADER = 0x06,       ///< Data header.
    DMR_DATA_RATE_HALF = 0x07,    ///< Rate 1/2 data.
    DMR_DATA_RATE_3_4 = 0x08,     ///< Rate 3/4 data.
    DMR_DATA_IDLE = 0x09,         ///< Idle burst.
    DMR_DATA_RATE_1 = 0x0A,       ///< Rate 1 data.
};

/**
 * Kinds of received burst, by what they carry in their centre.
 */
enum dmrBurstKind {
    DMR_BURST_DATA,        ///< Data or control burst: slot type with a CC.
    DMR_BURST_VOICE_SYNC,  ///< Voice frame A: sync in place of the CC.
    DMR_BURST_VOICE,       ///< Voice frames B to F: the EMB has a CC.
    DMR_BURST_EMBEDDED_LC, ///< A superframe's embedded LC, completed.
};

/**
 * Tell whether a kind of burst carries a colour code to be checked. Voice
 * frame A carries the voice sync where the others carry the embedded
 * signalling with the colour code, so it has none; an embedded link control
 * is put together from several bursts, so it has none of its own.
 *
 * @param kind: kind of burst.
 * @return true if the burst has a colour code.
 */
static inline bool dmr_burstHasColorCode(const enum dmrBurstKind kind)
{
    return (kind == DMR_BURST_DATA) || (kind == DMR_BURST_VOICE);
}

/**
 * Who sent the sync of a burst: ETSI TS 102 361-1, 9.1.1, table 9.2.
 */
enum dmrSyncSource {
    DMR_SYNC_UNKNOWN,    ///< The baseband does not tell.
    DMR_SYNC_BS,         ///< A repeater, base station sourced.
    DMR_SYNC_MS,         ///< A radio, mobile station sourced.
    DMR_SYNC_DIRECT_TS1, ///< A radio in direct mode, timeslot 1.
    DMR_SYNC_DIRECT_TS2, ///< A radio in direct mode, timeslot 2.
};

/** Colour code of a burst the baseband read no colour code with. */
#define DMR_CC_UNKNOWN 0xFF

/** Timeslot of a burst the baseband cannot place. */
#define DMR_SLOT_UNKNOWN 0

/**
 * Length of the link control a burst carries: the 72 information bits of a
 * full link control. The parity protecting them on air is the baseband's
 * business and does not cross over.
 */
#define DMR_BURST_LC_LENGTH 9

/**
 * Longest content a burst carries: the 192 bits of a rate 1 data block.
 */
#define DMR_BURST_DATA_LENGTH 24

/**
 * Voice frames in the payload of a voice burst: the 216-bit vocoder socket of
 * ETSI TS 102 361-1 holds three 72-bit frames.
 */
#define DMR_BURST_VOICE_FRAMES 3

/**
 * A received burst. Every burst the baseband recognises is handed over: those
 * that came before it locked to a transmission and those that failed its
 * check too, flagged. The layers above decide what to ignore.
 *
 * The content is what the baseband decoded, error correction and checksum
 * removed: the link control of a voice header, a terminator or an embedded
 * link control, DMR_BURST_LC_LENGTH octets; the block of a CSBK or a data
 * burst. A burst whose content the baseband does not hand over has none.
 */
struct dmrBurst {
    enum dmrBurstKind kind;              ///< What the burst carries.
    enum dmrDataType dataType;           ///< Data type, for a data burst.
    enum dmrSyncSource sync;             ///< Who sent the burst's sync.
    uint8_t data[DMR_BURST_DATA_LENGTH]; ///< Decoded content.
    uint8_t length;                      ///< Octets of content, 0 if none.
    uint8_t colorCode;                   ///< Colour code, or DMR_CC_UNKNOWN.
    uint8_t slot;                        ///< Timeslot, 1 or 2, or unknown.
    bool crcOk;                          ///< It passed the baseband's check.
    bool locked;                         ///< The baseband was locked to a
                                         ///< transmission when it came.
};

/**
 * Longest content of a data or control burst to transmit: a rate 3/4 block.
 */
#define DMR_DATA_BURST_LENGTH 18

/**
 * A data or control burst to transmit, as the layers above build it for the
 * baseband: what it carries, error correction and checksum left to the
 * baseband, but for the message CRC of a packet's last block.
 */
struct dmrDataBurst {
    uint8_t octets[DMR_DATA_BURST_LENGTH]; ///< Content, by data type.
    uint8_t dataType;                      ///< An enum dmrDataType.
};

/**
 * What the layer above asks of the baseband once it has taken a burst.
 */
enum dmrRxAction {
    DMR_RX_NONE,   ///< Nothing.
    DMR_RX_FOLLOW, ///< A new call: get the voice decode ready for it.
    DMR_RX_END,    ///< The call ended on its terminator: stop following it.
    DMR_RX_PLAY,   ///< Voice of the call: hand its payload over to play.
};

/**
 * Why a call being received ended.
 */
enum dmrCallEnd {
    DMR_END_TERMINATOR,      ///< Its terminator came.
    DMR_END_TIMEOUT,         ///< Its bursts stopped coming.
    DMR_END_NO_VOICE_SYNC,   ///< The baseband lost its voice sync.
    DMR_END_CARRIER_LOST,    ///< The baseband lost the transmission.
    DMR_END_CHANNEL_CHANGED, ///< The radio moved to another channel.
    DMR_END_TRANSMITTING,    ///< The radio started transmitting.
};

#ifdef __cplusplus
}
#endif

#endif /* DMR_BURST_H */

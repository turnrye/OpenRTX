/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * SPDX-FileCopyrightText: Copyright 2015-2025 Jonathan Naylor G4KLX
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_BURST_FIELDS_H
#define DMR_BURST_FIELDS_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>

/*
 * The fields of a DMR burst, ETSI TS 102 361-1 clause 6 (V2.5.1, pages 33
 * to 36), for the software baseband: the sync or the EMB and embedded
 * signalling in the centre, the slot type around the sync of a data burst,
 * the voice payload of a voice burst, and the CACH before a repeater's
 * burst. Ported from MMDVMHost (DMRSlotType.cpp, DMREMB.cpp,
 * DMREmbeddedData.cpp), GPL-2.0-or-later. Bursts are BURST_BYTES octets.
 */

namespace DMR
{

/**
 * Write the 48-bit sync in the centre of a burst.
 *
 * @param burst: the burst.
 * @param sync: the sync pattern, its first bit in bit 47.
 */
void setSync(uint8_t *burst, const uint64_t sync);

/**
 * Read the 48 bits in the centre of a burst.
 *
 * @param burst: the burst.
 * @return the bits, the first in bit 47.
 */
uint64_t getSync(const uint8_t *burst);

/**
 * Write the slot type of a data burst, with its Golay (20,8) code.
 *
 * @param burst: the burst.
 * @param colorCode: colour code, 0 to 15.
 * @param dataType: data type, an enum dmrDataType.
 */
void setSlotType(uint8_t *burst, const uint8_t colorCode,
                 const uint8_t dataType);

/**
 * Read the slot type of a data burst.
 *
 * @param burst: the burst.
 * @param colorCode: colour code read.
 * @param dataType: data type read.
 * @return bits corrected, or -EBADMSG past the reach of the code.
 */
int getSlotType(const uint8_t *burst, uint8_t *colorCode, uint8_t *dataType);

/**
 * The EMB of a voice burst B to F.
 */
struct Emb {
    uint8_t colorCode; ///< Colour code, 0 to 15.
    uint8_t lcss;      ///< Link control start and stop, an enum Lcss.
    bool pi;           ///< Privacy indicator.
};

/**
 * Write the EMB of a voice burst, with its quadratic residue (16,7) code.
 *
 * @param burst: the burst.
 * @param emb: the EMB.
 */
void setEmb(uint8_t *burst, const struct Emb &emb);

/**
 * Read the EMB of a voice burst.
 *
 * @param burst: the burst.
 * @param emb: the EMB read.
 * @return bits corrected, or -EBADMSG past the reach of the code.
 */
int getEmb(const uint8_t *burst, struct Emb &emb);

/**
 * Write the 32 bits of embedded signalling of a voice burst B to F.
 *
 * @param burst: the burst.
 * @param fragment: EMBEDDED_BYTES octets.
 */
void setEmbedded(uint8_t *burst, const uint8_t *fragment);

/**
 * Read the 32 bits of embedded signalling of a voice burst B to F.
 *
 * @param burst: the burst.
 * @param fragment: EMBEDDED_BYTES octets.
 */
void getEmbedded(const uint8_t *burst, uint8_t *fragment);

/**
 * Write the 216 bits of voice payload of a voice burst, around its centre.
 *
 * @param burst: the burst.
 * @param payload: VOICE_BYTES octets.
 */
void setVoice(uint8_t *burst, const uint8_t *payload);

/**
 * Read the 216 bits of voice payload of a voice burst.
 *
 * @param burst: the burst.
 * @param payload: VOICE_BYTES octets.
 */
void getVoice(const uint8_t *burst, uint8_t *payload);

/**
 * The TACT of a CACH, which tells a repeater's timeslots apart.
 */
struct Tact {
    uint8_t slot; ///< Timeslot of the burst that follows: 0 is TS1.
    uint8_t lcss; ///< Link control start and stop of the short LC.
    bool busy;    ///< AT: the inbound timeslot is in use.
};

/**
 * Write the TACT of a CACH, leaving its payload bits clear.
 *
 * @param cach: the CACH, 3 octets.
 * @param tact: the TACT.
 */
void setTact(uint8_t *cach, const struct Tact &tact);

/**
 * Read the TACT of a CACH, an error corrected.
 *
 * @param cach: the CACH, 3 octets.
 * @param tact: the TACT read.
 */
void getTact(const uint8_t *cach, struct Tact &tact);

/**
 * Build a voice burst of a superframe, ETSI TS 102 361-1 clause 9.1.2: burst
 * A with the voice sync, B to E with an EMB and a fragment of the embedded
 * link control in turn, F with an EMB and the null embedded message.
 *
 * @param burst: the burst, BURST_BYTES octets.
 * @param index: burst of the superframe, 0 for A to 5 for F.
 * @param colorCode: colour code, 0 to 15.
 * @param voiceSync: voice sync of the source, MS_VOICE_SYNC from a radio.
 * @param embedded: the embedded link control as embeddedLcEncode() codes
 * it, 16 octets.
 * @param payload: the voice payload, VOICE_BYTES octets.
 */
void buildVoiceBurst(uint8_t *burst, const size_t index,
                     const uint8_t colorCode, const uint64_t voiceSync,
                     const uint8_t *embedded, const uint8_t *payload);

} // namespace DMR

#endif // DMR_BURST_FIELDS_H

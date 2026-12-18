/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The ID-5100's main is OpenRTX's first big-endian CPU (the RX610 runs big-
 * endian data). This check encodes a fixed M17 transmission with OpenRTX's
 * frame code and decodes it back: its CRC-32 must equal the one a little-
 * endian host computes (tests/unit/id5100_m17_bits.cpp), so the bits on the
 * air are the same, and the decode must give back every field.
 */
#ifndef ID5100_M17_BITS_H
#define ID5100_M17_BITS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What came back. */
struct m17BitsResult {
    uint32_t crc;          /* CRC-32 (zlib) of the frames' 48 bytes each */
    uint16_t type;         /* the decoded LSF's TYPE field */
    bool lsfOk;            /* the LSF decoded with a good CRC and the fields */
    bool gnssOk;           /* its GNSS metadata bytes as encoded */
    uint8_t streamsOk;     /* stream frames back with number and payload */
    bool eosOk;            /* the last one carries the end of stream bit */
    bool lichOk;           /* the LSF rebuilt from the stream frames' LICH */
    bool softLsfOk;        /* the LSF back from graded soft bits (DSP's) */
    uint8_t softStreamsOk; /* the stream frames so, payload accepted */
    uint8_t lsf[30];       /* the LSF's bytes before coding */
    uint32_t frameCrc[7];  /* CRC-32 of each frame, LSF first */
};

/** The frames encoded: preamble-less LSF, then the stream frames. */
#define M17_BITS_STREAMS 6

/**
 * Encode the transmission and decode it back.
 *
 * @param r: filled with the results.
 */
void m17Bits_run(struct m17BitsResult *r);

#ifdef __cplusplus
}
#endif

#endif /* ID5100_M17_BITS_H */

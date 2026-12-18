/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_DUMP_H
#define DMR_DUMP_H

#include <stdbool.h>
#include <stdint.h>
#include "protocols/DMR/VoiceFrame.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * A copy of the AMBE+2 voice frames the DMR mode hands to playback, for a
 * debug console to print, so that a radio without an AMBE+2 vocoder can have
 * its calls decoded elsewhere. The frames are kept in a ring of
 * DMR_DUMP_FRAMES; one thread writes (the baseband's), one reads (the
 * console's), which also starts and stops it. The frames are the 72 bits on
 * air, FEC and all. The ring comes from the heap on dmrDump_start() and goes
 * back on dmrDump_stop(): nothing is kept, and no memory taken, outside.
 */

/** Frames the ring holds: 256 frames, 5.12 s of speech, 2304 bytes. */
#define DMR_DUMP_FRAMES 256

/**
 * Start keeping frames: allocate the ring, if it is not there yet. From the
 * reader's thread.
 *
 * @return true if the ring is there, false if the heap had no room for it.
 */
bool dmrDump_start(void);

/**
 * Stop keeping frames and free the ring. From the reader's thread. The frame
 * count goes on from where it was.
 */
void dmrDump_stop(void);

/**
 * @return true while the ring is there (dmrDump_start(), until dmrDump_stop()).
 */
bool dmrDump_started(void);

/**
 * Mark the start of a call: dmrDump_read() starts from the next frame.
 */
void dmrDump_callStart(void);

/**
 * Keep the voice frames of one burst, if dmrDump_start() ran.
 *
 * @param frames: the burst's frames, DMR_VOICE_FRAME_LENGTH bytes each.
 * @param count: how many.
 */
void dmrDump_frames(const uint8_t *frames, unsigned count);

/**
 * @return the number of frames kept since boot, the index the next frame
 * will have.
 */
uint32_t dmrDump_count(void);

/**
 * @return the index of the first frame of the last call started.
 */
uint32_t dmrDump_callFirst(void);

/**
 * Read frame index, if the ring still holds it.
 *
 * @param index: the frame's index, below dmrDump_count().
 * @param frame: destination, DMR_VOICE_FRAME_LENGTH bytes.
 * @return true if the frame was read, false if it is overwritten already or
 * not kept yet.
 */
bool dmrDump_read(uint32_t index, uint8_t frame[DMR_VOICE_FRAME_LENGTH]);

#ifdef __cplusplus
}
#endif

#endif /* DMR_DUMP_H */

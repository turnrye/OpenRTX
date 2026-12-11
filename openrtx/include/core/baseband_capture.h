/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef BASEBAND_CAPTURE_H
#define BASEBAND_CAPTURE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Recording of the baseband the receiver of a soft modem is given, for the
 * calibration of a radio and for analysis off the radio. One recording at a
 * time, on the heap: it takes memory only once asked for, and is freed when
 * the operating mode changes. Every function is called from the RTX thread.
 */

/**
 * Longest recording, in samples: two seconds at 48 kHz.
 */
#define BASEBAND_CAPTURE_MAX 96000

/**
 * Start a recording of the samples received from now on, replacing the one
 * kept.
 *
 * @param samples: samples to record, BASEBAND_CAPTURE_MAX at most.
 * @return 0 on success, -EINVAL for a bad length, -ENOMEM if the heap cannot
 * hold it.
 */
int basebandCapture_start(const size_t samples);

/**
 * Record received samples, up to the length asked for. Called by the
 * baseband input of every soft modem.
 *
 * @param samples: samples received.
 * @param count: number of samples.
 */
void basebandCapture_record(const int16_t *samples, const size_t count);

/**
 * Note the sample rate of the baseband received, which a recording keeps.
 *
 * @param rate: sample rate, in Hz.
 */
void basebandCapture_setRate(const uint32_t rate);

/**
 * Read a part of the recording.
 *
 * @param offset: first sample to read.
 * @param out: samples read.
 * @param count: number of samples to read.
 * @return samples read: fewer than asked for past what is recorded so far.
 */
size_t basebandCapture_read(const size_t offset, int16_t *out,
                            const size_t count);

/**
 * Tell how far the recording is.
 *
 * @param wanted: the length asked for, 0 when there is no recording.
 * @param rate: sample rate of the samples recorded, 0 before any.
 * @return samples recorded so far.
 */
size_t basebandCapture_status(size_t *wanted, uint32_t *rate);

/**
 * Drop the recording and free its memory.
 */
void basebandCapture_free();

#ifdef __cplusplus
}
#endif

#endif // BASEBAND_CAPTURE_H

/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_LCROTATION_H
#define DMR_LCROTATION_H

#include <stdint.h>
#include <stdbool.h>
#include "protocols/DMR/LinkControl.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Most link controls that take turns with the voice link control: the talker
 * alias header and its three blocks, and GPS Info.
 */
#define DMR_LC_ROTATION_SIZE 5

/**
 * The full link controls a voice transmission sends in the embedded signalling
 * of its superframes, one per superframe.
 *
 * In-band data, a talker alias or a position, may take at most every other
 * superframe, ETSI TS 102 361-2 clause 5.4.1 (page 54): the rest carry the
 * voice link control, for late entry. So the superframes alternate, starting
 * with the voice link control, and the in-band link controls take turns in
 * the order they were added: with a two-block alias and a position the
 * superframes carry voice, header, voice, block 1, voice, GPS Info, then over
 * again.
 */
struct dmrLcRotation {
    uint8_t voice[DMR_LC_LENGTH];                        ///< Voice call LC.
    uint8_t inband[DMR_LC_ROTATION_SIZE][DMR_LC_LENGTH]; ///< In-band data LCs.
    uint8_t count;   ///< In-band link controls held.
    uint8_t next;    ///< The in-band link control sent next.
    bool inbandTurn; ///< The next superframe is an in-band one.
};

/**
 * Start the link controls of a new transmission, with the voice link control
 * only.
 *
 * @param rot: rotation.
 * @param voiceLc: the call's link control, DMR_LC_LENGTH bytes.
 */
void dmrLcRotation_reset(struct dmrLcRotation *rot, const uint8_t *voiceLc);

/**
 * Add an in-band link control to take turns with the voice one.
 *
 * @param rot: rotation.
 * @param lc: the link control, DMR_LC_LENGTH bytes.
 * @return 0 on success, -ENOSPC if DMR_LC_ROTATION_SIZE are held already.
 */
int dmrLcRotation_add(struct dmrLcRotation *rot, const uint8_t *lc);

/**
 * Get the link control of the next superframe, and move on.
 *
 * @param rot: rotation.
 * @return the link control, DMR_LC_LENGTH bytes, valid until the rotation is
 * reset.
 */
const uint8_t *dmrLcRotation_next(struct dmrLcRotation *rot);

#ifdef __cplusplus
}
#endif

#endif /* DMR_LCROTATION_H */

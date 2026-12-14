/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef UI_STATS_H
#define UI_STATS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Timing of the UI loop, for targets measuring it (CONFIG_UI_STATS). The UI
 * marks where each stage begins and ends; the target times and reports them.
 * Without CONFIG_UI_STATS the marks compile to nothing.
 */

/** Stages of one UI loop pass. */
enum uiStage {
    UI_STAGE_INPUT, ///< Input read and the event handled (ui_updateFSM)
    UI_STAGE_SYNC,  ///< Active view updated from the radio state
    UI_STAGE_PAINT, ///< Dirty rows drawn into the framebuffer
    UI_STAGE_FLUSH, ///< Drawn rows sent to the display
    UI_STAGE_NUM
};

#ifdef CONFIG_UI_STATS

/**
 * Mark the start of a stage.
 *
 * @param stage: stage starting.
 */
void uiStats_begin(enum uiStage stage);

/**
 * Mark the end of a stage.
 *
 * @param stage: stage ending.
 * @param rows: rows flushed, for UI_STAGE_FLUSH.
 */
void uiStats_end(enum uiStage stage, uint16_t rows);

/** Mark an input event handed to the active view. */
void uiStats_event(void);

#else

static inline void uiStats_begin(enum uiStage stage)
{
    (void)stage;
}

static inline void uiStats_end(enum uiStage stage, uint16_t rows)
{
    (void)stage;
    (void)rows;
}

static inline void uiStats_event(void)
{
}

#endif

#ifdef __cplusplus
}
#endif

#endif /* UI_STATS_H */

/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main: console tools for the SUB CPU link (bench milestone M0,
 * radio-re docs/sub-cpu-study.md). Read-only towards the SUB's firmware:
 * nothing here enters its loader or keys the transmitter.
 */
#ifndef SUB_DIAG_H
#define SUB_DIAG_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Start recording the frames sent to the SUB (the `sub trace` ring).
 */
void subDiag_init(void);

/**
 * The `sub` console command:
 *   sub hello          read the SUB's version (frame FC 1E 02 FE, then its reply)
 *   sub raw <hex...>   send one stock frame (FC idx data.. FE or FB 01 FE)
 *   sub sync           send the radio's whole register image again
 *   sub trace [n]      the last n frames sent (default 16), oldest first
 *   sub rate [kbit|0]  show or set the link's pace (0 = default)
 *   sub pins           port H levels, direction and output latch
 *
 * @param args: text after "sub", may be empty.
 * @param put: console output.
 */
void subDiag_cmd(char *args, void (*put)(const char *));

#ifdef __cplusplus
}
#endif

#endif /* SUB_DIAG_H */

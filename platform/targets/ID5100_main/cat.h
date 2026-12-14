/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ID5100_CAT_H
#define ID5100_CAT_H

#include <cstddef>

/**
 * Run one CAT command on the [DATA] port, in the FT-991A cut-out that
 * OpenRTX's CAT uses: two letters, fixed-width parameters, the ';' already
 * stripped. A set is silent, a read answers, an error answers "?;".
 *
 * The commands reach the radio driver directly (the same surface as the text
 * console's a/b/sql commands), so they tune the main unit without going
 * through the head: whatever the head shows last wins its next RTX_CONFIG.
 *
 * @param line: the command text, ';' stripped, '\0'-terminated.
 * @return true if the line was a CAT command (even if its parameters were
 * wrong), false if it does not look like CAT at all.
 */
bool catRun(char *line, size_t len);

#endif /* ID5100_CAT_H */

/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The console's subfw: the SUB CPU's update session on [DATA]
 * (sub_update.md). console.cpp hands it its command and its lines.
 */
#ifndef CONSOLE_SUBFW_H
#define CONSOLE_SUBFW_H

/**
 * subfw check | subfw probe | subfw CCCCCCCC | subfw relay.
 *
 * @param args: what follows "subfw ".
 */
void subFw_cmd(char *args);

/**
 * @return true while a session is open.
 */
bool subFw_active();

/**
 * @return true while the session takes W/END/ABORT lines.
 */
bool subFw_takesLines();

/**
 * One session line.
 */
void subFw_line(char *l);

/**
 * A slice of the session's waits, from console_poll().
 */
void subFw_step();

#endif /* CONSOLE_SUBFW_H */

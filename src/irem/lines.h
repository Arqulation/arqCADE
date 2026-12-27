/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef ARQCADE_IREM_LINES_H
#define ARQCADE_IREM_LINES_H

// Has the lines from `from` to `to` drawn, all of them once: in strips on several threads in Fast, if there are enough of them (see strips.h, also for
// what draw may do)
void iremLines(void (*draw)(int from, int to), int from, int to);

#endif

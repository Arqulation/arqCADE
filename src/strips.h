/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// A picture that is drawn whole, from memories that nothing changes meanwhile, in strips on several processors at once. It is there when
// arcStrips returns, so nothing is shown later than it would be, and it is the same picture.

#ifndef ARQCADE_STRIPS_H
#define ARQCADE_STRIPS_H

#include <stdbool.h>

// Calls draw for the lines from 0 to height, all of them once: with (0, height) on this thread in Exact and Balanced, and for some lines at a time
// on several threads in Fast. So draw may write only those lines (and what is its own), and may only read what it shares with the others.
void arcStrips(void (*draw)(int top, int bottom), int height);
void arcStripsStop(void);  // the threads end; the next arcStrips starts them again

#endif

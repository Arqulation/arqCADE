/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// A vector monitor: it has no dots, only a beam that the board moves from place to place, lit or not. The board puts where the beam goes in a
// list; what the list holds when it is shown is the picture, at whatever size the player asks for.

#ifndef ARQCADE_VECTOR_H
#define ARQCADE_VECTOR_H

#include "board.h"

enum { ARC_VECTOR_POINTS = 20000 };                     // the most that a list can hold
struct ArcVectorArea { int left, right, top, bottom; };  // MAME's visible area for the board: the first and the last, of each
enum { ARC_VECTOR_FLIP_X = 1, ARC_VECTOR_FLIP_Y = 2 };   // for a board whose monitor is wired the other way round

// When a board is loaded: sets arcOutput's size and shape. `most`: the points that a list of this board's can have; `kept`: whether the list
// stays from one frame to the next, so that it belongs in the state (false where the board makes it anew for every picture).
void arcVectorLoad(const struct ArcVectorArea* area, unsigned most, bool kept, unsigned flip);
void arcVectorClear(void);                               // the list is empty, and the beam at 0, 0
// The beam goes to x, y, in 65536ths of the area's units from its left and top edge, with a light of this color (RRGGBB) and brightness, up to
// 255: 0 for unlit. A lit step to where the beam already is makes a dot.
void arcVectorAdd(int32_t x, int32_t y, uint32_t color, int brightness);
void arcVectorShow(void);                                // draws what is in the list. At every frame's end
void arcVectorFree(void);                                // (arcUnload does it)

#endif

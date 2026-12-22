/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The screen that asks which version of a game to play, for a file that holds several (a merged set).

#ifndef ARQCADE_PICKER_H
#define ARQCADE_PICKER_H

#include "sets.h"

#include <stdint.h>

enum { PICKER_WIDTH = 384, PICKER_HEIGHT = 224, PICKER_MOST = 128, PICKER_SOUND = 800 };
enum { PICKER_UP = 1, PICKER_DOWN = 2, PICKER_LEFT = 4, PICKER_RIGHT = 8, PICKER_CHOOSE = 16 };

extern uint32_t pickerPicture[PICKER_WIDTH * PICKER_HEIGHT];

void pickerStart(const struct ArcSet* const* sets, int count);
// A frame with what is held: the picture is drawn, and the version returned once one is chosen (NULL until then).
const struct ArcSet* pickerFrame(uint32_t held);
// The one chosen didn't load: it is marked, and the list goes on.
void pickerRefused(const struct ArcSet* set);

#endif

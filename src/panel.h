/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What a cabinet has beside its screen, lamps and digits, as a strip under the picture where the player sees it. Lengths are in 320ths of the
// picture's width, from the strip's upper left corner, whatever way the screen is turned and whatever shape its dots have.
//
// At the end of every frame: if (arcPanelOpen(...)) { what is on it } arcPanelShow(). Only for boards that draw every dot of every picture.

#ifndef ARQCADE_PANEL_H
#define ARQCADE_PANEL_H

#include "board.h"

enum { ARC_PANEL_SHOWN = 64 };  // the most that `shown` can be

// Room for a strip of this height and color. False if there is nothing to draw: the player doesn't want one, or it's as it was the last time, for
// `shown` is what the board draws from.
bool arcPanelOpen(double height, uint32_t color, const void* shown, size_t size);
void arcPanelBox(double x, double y, double width, double height, uint32_t color);
void arcPanelDisc(double x, double y, double across, uint32_t color);                        // x, y: its middle
void arcPanelDigit(double x, double y, double height, uint8_t segments, uint32_t color);     // 5/8 as wide: from bit 0 on the top, right, right, bottom, left, left, middle
void arcPanelText(double x, double y, double height, const char* text, uint32_t color);      // each letter 6/8 as wide
void arcPanelShow(void);

void arcPanelAway(void);  // the picture alone again. arcRunFrame does it before every frame
void arcPanelFree(void);  // (arcUnload does it)

#endif

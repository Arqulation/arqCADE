/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// High scores kept from one session to the next, as MAME's hiscore plugin keeps them (after arqNEO's hiscore.c): hiscore.dat in the system
// folder, or in its folder fbneo, says where a game keeps its table in the main processor's memory, and the table is written to <game>.hi in the
// save folder, in MAME's own format.

#pragma once

#include <stdbool.h>

// Whether the table that was saved is back in the game's memory. It belongs into a save state, as run-ahead goes back to one every frame
extern bool scoresBack;

// Reads hiscore.dat for a set and remembers where its .hi file goes. Without an entry for the set, or one outside the main memory, high scores stay off
void scoresStart(const char* systemFolder, const char* saveFolder, const char* gamePath, const char* setName);
// After each frame: once the game has written its own table, puts back the one saved
void scoresFrame(void);
// At a reset: waits for the game's own table again
void scoresReset(void);
// Writes the table, if the game got as far as writing its own, and forgets the set
void scoresStop(void);

/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The sounds of Model Racing's football board, by the parts of its schematic: a tone, a whistle, the crowd, two kicks, a ball that is stopped, one that
// is saved, and a tackle.

#ifndef ARQCADE_DRIBLESOUND_H
#define ARQCADE_DRIBLESOUND_H

#include <stdbool.h>
#include <stdint.h>

enum { DRIBLE_SAMPLES = 805 };  // to a frame

bool dribleSoundLoad(int64_t ticks);  // how many ticks a frame has
void dribleSoundPower(void);
void dribleSoundMode(void);
void dribleSoundTo(int64_t now);      // from the frame's start
// What the board's ports have, after dribleSoundTo. sounds: from bit 0 the crowd's three gates, a kick, the whistle, the other kick, the tackle (as it
// falls) and the stopped ball (0 fills its capacitor); tone: where its counter starts; lines: bit 6 the saved ball (0 fills it too), bit 4 silence
void dribleSoundPins(uint8_t sounds, uint8_t tone, uint8_t lines);
void dribleSoundFrame(int32_t* sums);  // the frame's samples, for arcSoundFinish

#endif

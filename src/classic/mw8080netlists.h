/* Copyright (c) Colin Douglas Howell
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * After MAME's midw8080/nl_gunfight.cpp and nl_280zzzap.cpp (CC0-1.0), which have the schematics. */

// The sound boards of gunfight, 280zzzap and lagunar by their parts, a step of the circuits for each sample that comes out (mw8080netlists.c).

#ifndef ARQCADE_MW8080NETLISTS_H
#define ARQCADE_MW8080NETLISTS_H

#include "../nodal.h"

#include <stdbool.h>
#include <stdint.h>

enum GunSwitch { GUN_LEFT_SHOT = 1, GUN_RIGHT_SHOT = 2, GUN_LEFT_HIT = 4, GUN_RIGHT_HIT = 8, GUN_SOUNDS = 4 };
struct GunSound {                    // part of a board's state
	struct ArcNodalState noise, bang[GUN_SOUNDS], side[2];
	double heard[2];                 // V, what came out last
	uint32_t random;
	uint8_t switches, going, spare[2];  // going: the bangs that haven't died away, and from bit 4 the sides
};
bool gunSoundMake(double rate);
void gunSoundPower(struct GunSound* s);
void gunSoundRun(struct GunSound* s, unsigned samples, int32_t* sums);  // adds pairs in 1/256 of a 16-bit sample
void gunSoundLoaded(struct GunSound* s);

enum RaceLine { RACE_BOOM = 1, RACE_ENGINE_OFF = 2, RACE_SKID = 4, RACE_CRASHED = 8 };         // of the second port
enum RaceDrive { RACE_PEDAL = 0x0F, RACE_HIGH = 0x10, RACE_LOW = 0x20 };                         // of the first
struct RaceSound {                   // voltages across capacitors, named by the schematic's numbers, but for what a filter's stage has
	double smooth[2], skid[2], crash[3], boom[3];
	double c13, c16, c18, c19, c20, c21, c23, c24;
	double wave[3];                  // the outputs of the three triangle-wave oscillators
	uint32_t random;
	uint8_t rising;                  // a bit for each of those
	uint8_t drive, lines, spare;
};
bool raceSoundMake(double rate, bool isLaguna);
void raceSoundPower(struct RaceSound* s);
void raceSoundRun(struct RaceSound* s, unsigned samples, int32_t* sums);
void raceSoundLoaded(struct RaceSound* s);

#endif

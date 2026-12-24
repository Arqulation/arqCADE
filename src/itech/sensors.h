/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's itech/itech8_m.cpp (BSD-3-Clause). */

// The cabinets of slikshot and its kin have a real ball: it is shot at the screen and rolls under it, through four beams of light. A Z80 counts how
// long each stays broken, and the board's program works out from that where the ball went through and how fast. Nobody knows where the beams are, so
// what they see is worked out backwards here, as in MAME: from the shot that a trackball or a mouse makes, to counts that the program's own sums turn
// into that shot again.
//
// stratabs has a trackball, whose two wheels the Z80 watches at the same pins.

#ifndef ARQCADE_ITECH_SENSORS_H
#define ARQCADE_ITECH_SENSORS_H

#include <stdbool.h>
#include <stdint.h>

enum { SENSORS = 4, SENSORS_KEPT = 15 };
struct Sensors {                          // part of a board's state
	int32_t ball;                         // where it lies, across
	int32_t speed;                        // how far the hand has moved in the last pictures
	uint16_t left[SENSORS];               // for how many looks of the Z80 each beam stays as it is
	int16_t turn[2];                      // of the trackball: quarters of a count that its wheels still have to go
	int8_t across[SENSORS_KEPT], down[SENSORS_KEPT];  // the hand's last movements
	uint8_t next;                         // the place for the coming one
	uint8_t waits;                        // the ball lies there and can be shot
	uint8_t wheel[2];                     // where the trackball's wheels stand: 0 to 3
	uint8_t control;                      // what the main program has set: its bits 4 and 5 are the Z80's reset, and that it may send
	uint8_t sent, maySend;                // what the Z80 has sent, and that it may send the next
};

void sensorsPower(struct Sensors* s);
void sensorsLook(struct Sensors* s, int across, int down);   // the hand's movement since the last picture
uint8_t sensorsRead(struct Sensors* s);                      // the Z80's pins
void sensorsRoll(struct Sensors* s, int right, int up);      // the trackball turns
uint8_t sensorsWheels(struct Sensors* s);                    // the Z80's pins with that
void sensorsLoaded(struct Sensors* s);

#endif

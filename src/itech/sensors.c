/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's itech/itech8_m.cpp (BSD-3-Clause). */

#include "sensors.h"

#include <stdlib.h>
#include <string.h>

enum { ENOUGH = 50 };                     // a movement of so much is a shot
enum { QUARTERS = 4, MOST_TURNS = 63 };   // to a count of a wheel, and as many as the Z80's seven bits can say to either side

void sensorsPower(struct Sensors* s) {
	memset(s, 0, sizeof(*s));
}

static int within(int value, int least, int most) {
	return value < least ? least : value > most ? most : value;
}

// --- From a shot to what the beams see ---

// Constants of the program's own sums
#define DOWN_SCALE 0x31C28u
#define SIDE_SCALE 0x30F2Eu
#define DOWN_PART 0xFBD3u
#define ACROSS_SCALE 0x58F8Cu
#define PLACE_SCALE 0x4A574Bu
#define THIRD_SCALE 0x16553u
enum { PLACE_ADD = 0x16, PLACE_PART = 0xE6, MIDDLE = 0x7A };

static uint32_t over(uint32_t a, uint32_t b) {
	return b ? a / b : 0;
}

static uint32_t downPart(uint32_t down) {
	return (uint32_t) ((uint64_t) down * DOWN_PART >> 16);
}

// The speed across that the program finds for the first two of its three numbers
static uint8_t programAcross(uint16_t first, uint16_t second) {
	uint32_t const side = over(SIDE_SCALE, second), down = downPart(over(DOWN_SCALE, first));
	bool const back = side < down;
	uint32_t const speed = (uint32_t) ((uint64_t) (back ? down - side : side - down) * ACROSS_SCALE >> 16);
	return (uint8_t) (back ? speed : 0u - speed);
}

static void shoot(struct Sensors* s, uint8_t place, int8_t across, uint8_t down) {
	for (unsigned i = 0; i < SENSORS; i++) {
		if (s->left[i]) {                 // the last one is still on its way
			return;
		}
	}
	// The program's three numbers
	uint16_t const first = (uint16_t) over(DOWN_SCALE, down);
	uint32_t const part = downPart(down), side = ((uint32_t) abs(across) << 16) / ACROSS_SCALE;
	uint16_t second = (uint16_t) over(SIDE_SCALE, part + side);
	uint16_t const other = (uint16_t) over(SIDE_SCALE, part - side);
	uint8_t const wanted = (uint8_t) across;
	if (abs(wanted - programAcross(first, other)) < abs(wanted - programAcross(first, second))) {
		second = other;
	}
	int const off = (place << 8) / PLACE_PART + PLACE_ADD - MIDDLE;
	bool const right = off >= 0;
	uint64_t const scaled = ((uint64_t) (unsigned) abs(off) << 32) / PLACE_SCALE << 16;
	uint32_t const slope = over(SIDE_SCALE, second);
	uint16_t const third = slope ? (uint16_t) (scaled / slope >> 16) : 0;
	// And the times that make them
	uint16_t const from = right ? first : second, rest = right ? second : first;
	bool const possible = third <= from;  // (else only the first beam sees anything, and the program makes of that what it can)
	uint16_t const middle = (uint16_t) (possible ? from - third : 0), difference = (uint16_t) (possible ? rest - middle : 0);
	uint16_t const shorter = (uint16_t) (((uint64_t) middle << 16) / THIRD_SCALE);
	s->left[0] = right ? 0 : third, s->left[1] = right ? third : 0;
	s->left[2] = right ? shorter : (uint16_t) (shorter + difference), s->left[3] = right ? (uint16_t) (shorter + difference) : shorter;
}

void sensorsLook(struct Sensors* s, int across, int down) {
	int sums[2] = { 0, 0 };
	s->across[s->next] = (int8_t) across, s->down[s->next] = (int8_t) down;
	s->next = (uint8_t) ((s->next + 1) % SENSORS_KEPT);
	s->ball = within(s->ball + s->across[(s->next + 1) % SENSORS_KEPT], -0x80, 0x80);
	for (unsigned i = 1; i < SENSORS_KEPT; i++) {
		sums[0] += s->across[(s->next + i) % SENSORS_KEPT], sums[1] += s->down[(s->next + i) % SENSORS_KEPT];
	}
	if (sums[1] < s->speed && s->speed > ENOUGH && s->waits) {  // the hand is at its fastest: it lets go
		shoot(s, (uint8_t) within(0x60 + (s->ball * 3 >> 3), 0x30, 0x90), (int8_t) within(sums[0], -0x7F, 0x7F), (uint8_t) within(s->speed - ENOUGH, 0x10, 0x7F));
		s->waits = 0;
	}
	s->speed = sums[1];
	if (!s->waits) {
		memset(s->across, 0, sizeof(s->across));
		memset(s->down, 0, sizeof(s->down));
	}
}

uint8_t sensorsRead(struct Sensors* s) {
	uint8_t pins = 0;
	for (unsigned i = 0; i < SENSORS; i++) {
		if (s->left[i]) {
			pins |= (uint8_t) (1u << i);
			s->left[i]--;
		}
	}
	return (uint8_t) ((pins ? pins : 3) | s->maySend << 7);
}

// --- The trackball ---

void sensorsRoll(struct Sensors* s, int right, int up) {
	s->turn[0] = (int16_t) within(s->turn[0] + right * QUARTERS, -MOST_TURNS * QUARTERS, MOST_TURNS * QUARTERS);
	s->turn[1] = (int16_t) within(s->turn[1] + up * QUARTERS, -MOST_TURNS * QUARTERS, MOST_TURNS * QUARTERS);
}

// Two pins to a wheel, a quarter of a turn apart: the Z80 counts when the first one rises, and looks at the second to know which way. A wheel goes on by
// a quarter from one look to the next, so that it misses none.
uint8_t sensorsWheels(struct Sensors* s) {
	static uint8_t const pins[QUARTERS] = { 0, 1, 3, 2 };
	for (unsigned i = 0; i < 2; i++) {
		int const way = s->turn[i] > 0 ? 1 : s->turn[i] < 0 ? -1 : 0;
		s->turn[i] = (int16_t) (s->turn[i] - way);
		s->wheel[i] = (uint8_t) ((s->wheel[i] + (i ? way : -way)) & 3);  // (to the right is backwards)
	}
	return (uint8_t) (pins[s->wheel[0]] | pins[s->wheel[1]] << 2 | s->maySend << 7);
}

void sensorsLoaded(struct Sensors* s) {
	s->next %= SENSORS_KEPT;
	s->wheel[0] &= 3, s->wheel[1] &= 3, s->waits &= 1, s->maySend &= 1;
	s->ball = within(s->ball, -0x80, 0x80);
	s->turn[0] = (int16_t) within(s->turn[0], -MOST_TURNS * QUARTERS, MOST_TURNS * QUARTERS);
	s->turn[1] = (int16_t) within(s->turn[1], -MOST_TURNS * QUARTERS, MOST_TURNS * QUARTERS);
}

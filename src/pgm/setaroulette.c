/* Copyright (c) Aaron Giles
 * Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/seta.cpp and devices/machine/ticket.cpp (BSD-3-Clause), and its layout/setaroul.lay (CC0-1.0) for the table. */

#include "setaroulette.h"
#include "../board.h"
#include "../panel.h"

#include <string.h>

enum { HOPPER_MILLIS = 150, SENSOR_MILLIS = 80, COLUMNS = 26, ROWS = 8, LAST_NUMBERS = 24, HIGH = 112, SHOWN = 0x80, PAYS = 1, CALLS = 2 };
enum { CLOTH = 0x0F6400, GOLD = 0xFFE885, INK = 0x000000, RED = 0xB50000, BLACK = 0x0F0F0F, EDGE = 0x0A4000, LIT = 0xFFFFFF };

static const uint32_t *switches[5], *coins, *slot, *door, *aim[2], *touch;
static int64_t hopperTicks, sensorTicks;

// The fields with words on them. Lengths are in 240ths of the picture's width, as MAME's layout has them.
static const struct Field { uint8_t column, row, x, y; const char* text; uint32_t color, ink; } words[] = {
	{ 0x00, 0, 0, 10, "PAY", INK, GOLD }, { 0x04, 0, 38, 10, "19-36", GOLD, INK }, { 0x0C, 0, 102, 10, "ODD", GOLD, INK },
	{ 0x14, 0, 166, 10, "RED", RED, GOLD }, { 0x19, 0, 206, 10, "ALL", INK, GOLD },
	{ 0x04, 7, 38, 74, "1-12", GOLD, INK }, { 0x0C, 7, 102, 74, "13-24", GOLD, INK }, { 0x14, 7, 166, 74, "25-36", GOLD, INK },
	{ 0x18, 7, 206, 74, "CANCEL", INK, GOLD },
	{ 0x05, 7, 38, 90, "1-18", GOLD, INK }, { 0x0D, 7, 102, 90, "EVEN", GOLD, INK }, { 0x15, 7, 166, 90, "BLACK", BLACK, GOLD },
	{ 0x19, 7, 206, 90, "REPEAT", INK, GOLD },
};
enum { FIELDS = sizeof(words) / sizeof(words[0]), WORDS_WIDE = 34, WORDS_HIGH = 11, NUMBERS_LEFT = 16, NUMBERS_TOP = 23, STEP = 8 };

static double units(double n) {
	return n * 4 / 3;                      // (the panel's are 320ths)
}

void setaRouletteLoad(uint64_t base) {
	static const char* const names[5] = { "DSW1-A", "DSW1-B", "DSW2-A", "DSW2-B", "DSW3" };
	for (unsigned i = 0; i < 5; i++) {
		switches[i] = arcPort(names[i]);
	}
	coins = arcPort("COIN"), slot = arcPort("COIN1"), door = arcPort("DOOR");
	aim[0] = arcPort("TABLE_X"), aim[1] = arcPort("TABLE_Y"), touch = arcPort("TABLE");
	hopperTicks = (int64_t) (base * HOPPER_MILLIS / 1000), sensorTicks = (int64_t) (base * SENSOR_MILLIS / 1000);
	arcPanelNeeded();
}

void setaRoulettePower(struct SetaRoulette* r) {
	memset(r, 0, sizeof(*r));
}

// Which field is at a place on the table, in 240ths: its column from 1 on, or 0 for none
static unsigned fieldAt(double x, double y, uint8_t* row) {
	for (unsigned i = 0; i < FIELDS; i++) {
		if (x >= words[i].x - 1 && x < words[i].x + WORDS_WIDE + 1 && y >= words[i].y - 1 && y < words[i].y + WORDS_HIGH + 2) {
			*row = words[i].row;
			return words[i].column + 1u;
		}
	}
	int const down = (int) ((y - NUMBERS_TOP + STEP / 2) / STEP);
	int across = (int) ((x - NUMBERS_LEFT + STEP / 2) / STEP);
	if (y < NUMBERS_TOP + STEP / 2 || down < 1 || down > ROWS - 2) {
		return 0;
	}
	*row = (uint8_t) down;
	if (across <= 0) {                     // the 0 is one field, as high as the others together
		*row = 3;
		return 1;
	}
	if (across > LAST_NUMBERS) {           // and the ends of the three rows are the last column's
		across = COLUMNS - 1;
	}
	return (unsigned) across + 1;
}

void setaRouletteTouch(struct SetaRoulette* r) {
	double x, y;
	bool const coin = *slot & 1;
	if (coin && !r->coinHeld && !r->falling) {
		r->falling = 1, r->coin = 0;
	}
	r->coinHeld = coin;
	r->touched = 0;
	if (*touch & 1 && arcPanelAt((int) (*aim[0] & 0xFFFF) - 32767, (int) (*aim[1] & 0xFFFF) - 32767, units(HIGH), &x, &y)) {
		r->touched = (uint8_t) fieldAt(x * 3 / 4, y * 3 / 4, &r->row);
	}
}

// A coin passes the first sensor for 160 ms, and the second from 80 ms to 240 ms after it fell
static unsigned sensors(const struct SetaRoulette* r, int64_t ticks) {
	int64_t const since = ticks - r->coin;
	return !r->falling ? 3 : (since <= 2 * sensorTicks ? 0 : 2) | (since > sensorTicks && since < 3 * sensorTicks ? 0 : 1);
}

uint16_t setaRouletteRead(const struct SetaRoulette* r, unsigned word, int64_t ticks) {
	enum { FROM_PORT = 0x3E, HOPPER = 1 };
	switch (word) {
	case 0: case 1: case 2: case 3: return (uint16_t) *switches[word];
	case 4: return (uint16_t) ((*coins & FROM_PORT) | (arcTicketOut(&r->hopper, ticks, hopperTicks) ? 0 : HOPPER) | sensors(r, ticks) << 6);
	case 5: return (uint16_t) *door;
	case 8: return r->touched && r->touched - 1 == r->column ? (uint16_t) (0xFF & ~(1u << r->row)) : 0xFF;
	case 12: return (uint16_t) *switches[4];
	default: return 0;
	}
}

void setaRouletteWrite(struct SetaRoulette* r, unsigned word, uint16_t data, uint16_t mask, int64_t ticks) {
	enum { LOCKED = 0x40, MOTOR = 0x80 };
	if (!(mask & 0xFF)) {
		return;
	}
	if (word == 0) {
		r->pay = (uint8_t) data;
		arcTicketMotor(&r->hopper, ticks, hopperTicks, (data & (LOCKED | MOTOR)) == MOTOR);
	} else if (word == 4) {
		r->lamps = (uint8_t) data;
	} else if (word == 8) {
		r->column = (uint8_t) data;
	}
}

static void label(double x, double y, double width, double height, const char* text, uint32_t color, uint32_t ink) {
	enum { LETTERS = 8 };                  // high; six are the width of one
	arcPanelBox(units(x), units(y), units(width), units(height), color);
	double const wide = 6.0 * (double) strlen(text) - 1;
	arcPanelText(units(x + (width - wide) / 2), units(y + (height - LETTERS) / 2 + 0.5), units(LETTERS), text, ink);
}

static bool isRed(unsigned n) {
	return n < 11 || (n > 18 && n < 29) ? n & 1 : !(n & 1);
}

static void table(const struct SetaRoulette* r) {
	enum { CELL = 16, TOP = 26 };
	for (unsigned i = 0; i < FIELDS; i++) {
		bool const lit = i == 0 && r->lamps & PAYS;
		label(words[i].x + (i ? 0 : 1), words[i].y, WORDS_WIDE - (i ? 0 : 1), WORDS_HIGH, words[i].text, lit ? LIT : words[i].color, lit ? INK : words[i].ink);
	}
	label(8, TOP, CELL - 1, 3 * CELL - 1, "0", EDGE, GOLD);
	for (unsigned n = 1; n <= 36; n++) {   // three rows, the 3 above the 2 and the 1
		char const text[3] = { (char) (n > 9 ? '0' + n / 10 : '0' + n), (char) (n > 9 ? '0' + n % 10 : 0), 0 };
		label(8 + CELL * ((n - 1) / 3 + 1), TOP + CELL * (2 - (n - 1) % 3), CELL - 1, CELL - 1, text, isRed(n) ? RED : BLACK, GOLD);
	}
	for (unsigned i = 0; i < 3; i++) {
		label(8 + CELL * 13, TOP + CELL * i, CELL + 6, CELL - 1, "2-1", EDGE, GOLD);
	}
	if (r->lamps & CALLS) {
		label(4, 95, 30, WORDS_HIGH, "CALL", RED, LIT);
	}
}

void setaRouletteShow(const struct SetaRoulette* r, uint32_t behind) {
	uint8_t const shown = r->lamps & (PAYS | CALLS);
	for (int i = 0; !(r->lamps & SHOWN) && i < arcOutput.width * arcOutput.height; i++) {
		arcPicture[i] = behind;
	}
	if (arcPanelOpen(units(HIGH), CLOTH, &shown, sizeof(shown))) {
		table(r);
	}
	arcPanelShow();
}

void setaRouletteFrame(struct SetaRoulette* r, uint64_t ticks) {
	arcTicketFrame(&r->hopper, (int64_t) ticks);
	if (r->falling) {
		r->coin -= (int64_t) ticks;
		r->falling = -r->coin <= 3 * sensorTicks;
	}
}

void setaRouletteLoaded(struct SetaRoulette* r) {
	arcTicketLoaded(&r->hopper);
	r->falling &= 1, r->coinHeld &= 1, r->row &= ROWS - 1;
	r->coin = r->coin > 0 || r->coin < -4 * sensorTicks ? 0 : r->coin;
	r->touched = r->touched > COLUMNS ? 0 : r->touched;
}

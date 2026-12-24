/* Copyright (c) hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/tc8830f.cpp (BSD-3-Clause). */

#include "tc8830f.h"

enum { COMMAND = 0, START = 2, STOP = 3, SET_START = 4, SET_STOP = 5, SET_RATE = 6, SAY = 7 };
enum { LAST_NIBBLE = 5, FIRST_BYTE = 0x100, STEP_MOST = 0x2000, STEP_LESS = 8, RATES = 4 };

static uint32_t address(const struct Tc8830fRom* rom, unsigned at) {  // out of the list at the ROM's start
	const uint8_t* const from = rom->data + (at & 0xFF);
	return (from[0] | (uint32_t) from[1] << 8 | (uint32_t) from[2] << 16) & (rom->size - 1);
}

static void still(struct Tc8830f* c) {
	c->bit = 0, c->past = 0, c->step = 1, c->level = 0, c->wait = 0;
}

void tc8830fReset(struct Tc8830f* c, const struct Tc8830fRom* rom) {
	still(c);
	c->playing = 0, c->at = FIRST_BYTE, c->nibble = COMMAND;
	tc8830fWrite(c, rom, 1);
	tc8830fWrite(c, rom, SET_RATE);
	tc8830fWrite(c, rom, 0);
}

static void part(uint32_t* of, unsigned nibble, uint8_t data) {
	*of = (*of & ~(UINT32_C(15) << 4 * nibble)) | (uint32_t) data << 4 * nibble;
}

void tc8830fWrite(struct Tc8830f* c, const struct Tc8830fRom* rom, uint8_t data) {
	data &= 15;
	if (c->nibble == COMMAND) {
		c->command = data;
		c->playing = data == START ? 1 : data == STOP ? 0 : c->playing;
		c->nibble = data >= SET_START && data <= SAY;
		return;
	}
	bool done = false;
	switch (c->command) {
	case SET_START:
		part(&c->at, c->nibble, data);
		if ((done = c->nibble == LAST_NIBBLE)) {
			c->at &= rom->size - 1, c->bit = 0;
		}
		break;
	case SET_STOP:
		part(&c->stop, c->nibble, data);
		if ((done = c->nibble == LAST_NIBBLE)) {
			c->stop &= rom->size - 1;
		}
		break;
	case SET_RATE:
		c->rate = data & 3, done = true;
		break;
	default:
		c->phrase = c->nibble == 1 ? (c->phrase & 0x30) | data : (uint8_t) ((c->phrase & 15) | (data << 4 & 0x30));
		if ((done = c->nibble == 2)) {
			c->at = address(rom, c->phrase * 4u), c->stop = address(rom, c->phrase * 4u + 4);
			still(c);
			c->playing = 1;
		}
		break;
	}
	c->nibble = done ? COMMAND : c->nibble + 1;
}

// Three equal bits in a row double the step, others make it smaller
static void next(struct Tc8830f* c, const struct Tc8830fRom* rom) {
	bool const up = rom->data[c->at & (rom->size - 1)] >> c->bit & 1;
	c->bit = (c->bit + 1) & 7;
	if (!c->bit) {
		c->at = (c->at + 1) & (rom->size - 1);
		c->playing = c->at != c->stop;
	}
	if ((c->past & 7) == 7 || !(c->past & 7)) {
		c->step = c->step < STEP_MOST ? c->step * 2 : c->step;
	} else {
		c->step = c->step > STEP_LESS ? c->step - STEP_LESS : 1;
	}
	int32_t const level = c->level + (up ? c->step : -c->step);
	c->level = level > INT16_MAX ? INT16_MAX : level < INT16_MIN ? INT16_MIN : level;
	c->past = (uint8_t) (c->past << 1 | up);
}

int32_t tc8830fStep(struct Tc8830f* c, const struct Tc8830fRom* rom) {
	if (++c->wait >= RATES - c->rate) {
		c->wait = 0;
		if (c->playing) {
			next(c, rom);
		}
	}
	return c->playing ? c->level : 0;
}

void tc8830fLoaded(struct Tc8830f* c) {
	c->bit &= 7, c->rate &= RATES - 1;
	c->step = c->step < 1 || c->step > STEP_MOST ? 1 : c->step;
	c->nibble = c->nibble > LAST_NIBBLE ? COMMAND : c->nibble;
}

/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) David Haywood, Luca Elia, Sebastien Volpe
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/kaneko_calc3.cpp and kaneko_toybox.cpp (BSD-3-Clause). */

#include "kanguard.h"
#include "calc3keys.h"
#include "toyboxkeys.h"

#include <string.h>

enum { SETTINGS = 64, WORDS = KANGUARD_RAM / 2, BASE = 0x200000, TOYBOX_SIZE = 0x20000, TOYBOX_LIST = 0x10000 };

static uint16_t setting(const struct Eeprom* e, unsigned i) {
	return (uint16_t) (e->data[2 * i] << 8 | e->data[2 * i + 1]);
}

static void settingSet(struct Eeprom* e, unsigned i, uint16_t data) {
	e->data[2 * i] = (uint8_t) (data >> 8), e->data[2 * i + 1] = (uint8_t) data;
}

static uint16_t swapped(uint16_t x) {
	return (uint16_t) (x << 8 | x >> 8);
}

static void put(uint16_t* ram, uint32_t at, uint8_t data) {
	uint16_t* const word = ram + (at / 2) % WORDS;
	*word = at & 1 ? (*word & 0xFF00) | data : (uint16_t) ((*word & 0x00FF) | data << 8);
}

// --- The TOYBOX ---

static void toyboxRun(const struct KanGuardWiring* w, uint16_t* ram, struct Eeprom* settings) {
	uint16_t const what = ram[0x10 / 2], to = ram[0x12 / 2] / 2, which = ram[0x14 / 2];
	switch (what >> 8) {
	case 0x02:
		for (unsigned i = 0; i < SETTINGS; i++) {
			ram[(to + i) % WORDS] = swapped(setting(settings, i));
		}
		break;
	case 0x42:
		for (unsigned i = 0; i < SETTINGS; i++) {
			settingSet(settings, i, swapped(ram[(to + i) % WORDS]));
		}
		break;
	case 0x03:
		ram[to] = (uint16_t) *w->port;
		break;
	case 0x04: {
		// A list says where a part begins and how long it is; what its first and last words mean isn't known.
		const uint8_t* const list = w->data + TOYBOX_LIST;
		const uint8_t* const entry = list + (which & 63) * 8;
		uint16_t const from = (uint16_t) (entry[2] | entry[3] << 8), length = (uint16_t) (entry[4] | entry[5] << 8);
		for (uint32_t i = 0; i < length && from + i < TOYBOX_SIZE - TOYBOX_LIST; i++) {
			// (both are counted as the data ROM's 16 bits are wired)
			put(ram, (ram[0x12 / 2] + i) ^ 1, list[from + i]);
		}
		break;
	}
	default: break;
	}
}

// --- The CALC3 ---

static uint8_t turned(uint8_t x, unsigned bits) {
	return (uint8_t) (x << (bits & 7) | x >> (8 - (bits & 7)));
}

// What is added to every second byte of a part that brings its own key, besides that: found out from the parts themselves
static uint8_t moreA(unsigned i) {
	static const uint8_t more[] = { 0x14, 0xF0, 0xF8, 0xD2, 0xBE, 0xFC, 0xAC, 0x86, 0x64, 0x08, 0x0C, 0x74, 0xD6, 0x6A, 0x24, 0x12, 0x1A, 0x72, 0xBA, 0x48, 0x76, 0x66,
		0x4A, 0x7C, 0x5C, 0x82, 0x0A, 0x86, 0x82, 0x02, 0xE6 };
	return i < sizeof(more) ? more[i] : 0;
}

static uint8_t moreB(unsigned i) {
	static const uint8_t more[] = { 0x2F, 0x04, 0xD1, 0x69, 0xAD, 0xEB, 0x10, 0x95, 0xB0, 0x2F, 0x0A, 0x83, 0x7D, 0x4E, 0x2A, 0x07, 0x89, 0x52, 0xCA, 0x41, 0xF1, 0x4F,
		0xAF, 0x1C, 0x01, 0xE9, 0x89, 0xD2, 0xAF, 0xCD };
	return i < sizeof(more) ? more[i] : 0;
}

struct Part {
	const uint8_t *from, *own;       // its bytes, and the key in front of them, if it has one
	const uint8_t* key;
	unsigned length, ownLength;
	uint8_t mode, shift, takes, turns;
};

static uint8_t ownDecoded(const struct Part* p, unsigned i) {
	unsigned const k = i % p->ownLength;
	uint8_t x = p->from[i];
	if (p->takes == 3 && p->turns == 0) {
		return (uint8_t) (x - p->own[k] - (k & 1 ? 0 : moreA(k / 2)));
	}
	bool const second = i / p->ownLength & 1;
	if ((k & 1) != second) {
		return turned((uint8_t) (x - p->own[k]), p->shift);
	}
	uint8_t const by = second ? moreB(k / 2) : (uint8_t) (p->own[k] + moreA(k / 2));
	return turned((uint8_t) (p->takes == 2 ? x + by : x - by), 8u - p->shift);
}

static uint8_t decoded(const struct Part* p, unsigned i) {
	if (p->ownLength) {
		return ownDecoded(p, i);
	}
	uint8_t x = p->from[i];
	uint8_t const by = p->key ? p->key[i % CALC3_KEY] : 0;
	bool const odd = i & 1;
	if (p->takes) {
		x = (uint8_t) (p->takes == 3 || (p->takes == 1) != odd ? x - by : x + by);
	}
	return turned(x, p->turns == 2 || (p->turns != 1 && odd) ? p->shift : 8u - p->shift);
}

// The ROM is a chain of parts, each with where its length is, a mode, how it is scrambled and the key's number
static bool partFind(const struct KanGuardWiring* w, unsigned n, struct Part* p) {
	const uint8_t *at = w->data + 1, *const end = w->data + w->size;
	if (n > w->data[0]) {
		return false;
	}
	for (;; n--) {
		if (at + 4 >= end || at + at[0] + 3 > end) {
			return false;
		}
		unsigned const length = at[at[0] + 1] | at[at[0] + 2] << 8;
		const uint8_t* const from = at + at[0] + 3;
		if (!n) {
			*p = (struct Part) { .from = from, .own = at + 4, .length = from + length <= end ? length : 0, .ownLength = at[0] > 3 ? at[0] - 3u : 0, .mode = at[1],
				.shift = at[2] >> 4, .takes = at[2] & 3, .turns = at[2] >> 2 & 3 };
			for (unsigned i = 0; i < sizeof(calc3Keys) / sizeof(calc3Keys[0]); i++) {
				p->key = calc3Keys[i].number == at[3] ? calc3Keys[i].bytes : p->key;
			}
			return true;
		}
		at = from + length;
	}
}

static unsigned partPut(struct KanGuard* g, const struct KanGuardWiring* w, unsigned n, uint16_t* ram, struct Eeprom* settings) {
	enum { RESTART = 6, SAVE = 8, RESTART_AT = 0x202000 };
	struct Part part = { 0 };
	if (!partFind(w, n, &part)) {
		return 0;
	}
	if (!part.length) {
		// An empty part is a command. (Where the next ones go after the first of these isn't known: this place suits the programs.)
		if (part.mode == RESTART) {
			g->stack = RESTART_AT;
		} else if (part.mode == SAVE) {
			for (unsigned i = 0; i < SETTINGS; i++) {
				settingSet(settings, i, ram[(g->settings / 2 + i) % WORDS]);
			}
		}
		return 0;
	}
	for (unsigned i = 0; i < part.length; i++) {
		uint8_t const x = decoded(&part, i);
		if (i < 2) {
			g->header = i ? (g->header & 0xFF00) | x : (uint16_t) ((g->header & 0x00FF) | x << 8);
		} else {
			put(ram, g->stack - BASE - 2 + i, x);
		}
	}
	return part.length;
}

static void commandRun(struct KanGuard* g, const struct KanGuardWiring* w, uint16_t* ram, struct Eeprom* settings) {
	uint16_t* const command = ram + g->command / 2;
	uint16_t const what = *command;
	if (what == 0xFF) {
		*command = 0;
		g->switches = ram[1], g->settings = ram[2], g->command = ram[3];
		g->stack = (uint32_t) ram[6] << 16 | ram[7];
		ram[ram[5] / 2] = w->sum;
		for (unsigned i = 0; i < SETTINGS; i++) {
			ram[(g->settings / 2 + i) % WORDS] = setting(settings, i);
		}
		return;
	}
	*command = 0;
	for (unsigned i = 0; i < what; i++) {
		uint16_t const a = ram[(g->command / 2 + 1 + 2 * i) % WORDS], b = ram[(g->command / 2 + 2 + 2 * i) % WORDS];
		unsigned const length = partPut(g, w, a >> 8, ram, settings);
		if (length) {
			// The caller hears the part's first two bytes and where the rest of it is.
			put(ram, b, (uint8_t) (g->header >> 8)), put(ram, b + 1u, (uint8_t) g->header);
			uint32_t const at = (uint32_t) (b + (int8_t) a);
			for (unsigned k = 0; k < 4; k++) {
				put(ram, at + k, (uint8_t) (g->stack >> (24 - 8 * k)));
			}
			g->stack += (length + 3) & ~1u;
		}
	}
}

// --- Either ---

bool kanGuardLoad(struct KanGuardWiring* w) {
	struct ArcMemory* const data = arcMemory(w->kind == KANGUARD_CALC3 ? "calc3_rom" : "mcudata");
	if (!data || data->size < TOYBOX_SIZE) {
		return false;
	}
	w->data = data->data, w->size = data->size, w->port = arcPort("DSW1");
	w->sum = 0;
	for (uint32_t i = 0; i < TOYBOX_SIZE; i++) {
		if (w->kind == KANGUARD_CALC3) {
			w->sum += w->data[i];
		} else {
			w->data[i] += toyboxKeys[w->kind == TOYBOX_LATER][(i ^ 1) & 0xFF];
		}
	}
	return true;
}

void kanGuardPower(struct KanGuard* g) {
	memset(g, 0, sizeof(*g));
}

void kanGuardLoaded(struct KanGuard* g) {
	g->seen &= 15;
}

void kanGuardWrite(struct KanGuard* g, const struct KanGuardWiring* w, unsigned n, uint16_t data, uint16_t mask, uint16_t* ram, struct Eeprom* settings) {
	if (w->kind == KANGUARD_CALC3) {
		g->seen |= (uint8_t) (1u << n);
		return;
	}
	g->asked[n] = (uint16_t) ((g->asked[n] & ~mask) | (data & mask));
	if ((g->asked[0] & g->asked[1] & g->asked[2] & g->asked[3]) == 0xFFFF) {
		memset(g->asked, 0, sizeof(g->asked));
		toyboxRun(w, ram, settings);
	}
}

void kanGuardFrame(struct KanGuard* g, const struct KanGuardWiring* w, uint16_t* ram, struct Eeprom* settings) {
	if (w->kind != KANGUARD_CALC3 || g->seen != 15) {
		return;
	}
	if (g->switches) {
		put(ram, g->switches, (uint8_t) ~*w->port);
	}
	if (ram[g->command / 2]) {
		commandRun(g, w, ram, settings);
	}
}

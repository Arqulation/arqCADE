/* Copyright (c) Angelo Salese
 * Copyright (c) David Haywood
 * Copyright (c) Pierpaolo Prazzoli
 * Copyright (c) Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/vamphalf.cpp and vamphalf_prot.cpp (BSD-3-Clause). */

// Korean boards of 1999 to 2002, most of them F2 System's and Semicom's: a Hyperstone E1-16 or E1-32 and FPGAs that draw 16x16 sprites, of which each strip of
// 16 lines has a list of its own. Sound is a YM2151 and one or two MSM6295s, all driven by the program, or a QS1000. The ports are elsewhere on every board.

#include "vamphalf.h"
#include "../e132.h"
#include "../eeprom.h"
#include "dots.h"
#include "qsside.h"
#include "side.h"

#include <stdio.h>
#include <string.h>

enum {
	MOST_WIDE = 384, MOST_HIGH = 236, SPRITE = 16, LISTED = 256, STRIPS = 16, STRIP = 0x400,  // words
	RAM = 0x400000, SPRITES = 0x40000, DRAWN = 0x8800, COLORS = 0x8000, BLOCK = 0x100, WINDOW = 0x20000, BACKUP = 0x8000,
	PORTS = 0x2000, VOICES = 0x20000, SEEDS = 16,
};
enum { SPRITES_AT = 0x40000000, COLORS_AT = 0x80000000, TURN_AT = 0xE0000000, COINS_AT = 0x80210000, PLAYERS_AT = 0x80220000 };
enum What {                                  // is at a port
	NOTHING, PLAYERS, COINS, SETTINGS, TURN,
	OKI, OKI_SECOND, MUSIC, MUSIC_DATA, BANK, LATCH,
	GUARD, GUARD_SET,                        // Semicom's
	SEEDS_16, SEEDS_8, SEEDS_WORDS, SEEDS_BITS,  // an FPGA that answers when it is given the right numbers
	BACKUP_BANK, BACKUP_FROM,
};
enum Sound { MUSIC_USUAL, MUSIC_SLOWER, MUSIC_UNICO, TALKS };
enum Turns { TURNS_NEVER = 0, TURNS_1 = 1, TURNS_80 = 0x80, TURNS_MAPPED = 0x8000 };  // by which bit; the last one's isn't at a port
struct Screen {
	uint32_t ticks;                          // a second
	uint16_t dot, line, lines;               // the ticks of a dot, the dots of a line and the lines of a frame
	uint16_t left, width, top, height;
};
static const struct Screen usual = { 28000000 / 4, 1, 448, 264, 31, 320, 16, 236 };
static const struct Screen slower = { 14318181, 2, 448, 264, 31, 320, 16, 236 };
static const struct Screen golden = { 27000000 / 4, 1, 448, 264, 31, 320, 16, 236 };
static const struct Screen wide = { 32000000 / 4, 1, 512, 264, 64, 384, 16, 224 };
static const struct Machine {
	const char* name;
	enum E132Kind kind;
	uint32_t hertz;
	const struct Screen* screen;
	enum Sound sound;
	uint16_t turns;
	uint8_t shift;                           // where a chip's eight bits are in a port's
	uint8_t select, beat, bit;               // which bits the EEPROM's lines are
	uint8_t color;                           // where the color is in a sprite's third word
	uint8_t asks;                            // the interrupt at the blank
	struct {
		uint16_t at;
		uint8_t what;
	} ports[14];
} machines[] = {
#define SMALL(name, screen, sound, turns, color) #name, E132_16T, 50000000, &screen, sound, turns, 0, 2, 1, 0, color, E132_INT2
#define LARGE(name, screen, sound, shift, select, beat, bit, asks) #name, E132_32T, 50000000, &screen, sound, TURNS_1, shift, select, beat, bit, 0, asks
	{ SMALL(vamphalf, usual, MUSIC_USUAL, TURNS_80, 0),
		{ { 0x030, OKI }, { 0x050, MUSIC }, { 0x051, MUSIC_DATA }, { 0x070, SETTINGS }, { 0x090, TURN }, { 0x180, COINS }, { 0x181, PLAYERS }, { 0x182, SETTINGS } } },
	{ SMALL(misncrft, usual, TALKS, TURNS_1, 0),
		{ { 0x040, TURN }, { 0x080, PLAYERS }, { 0x090, COINS }, { 0x0D0, SEEDS_16 }, { 0x0F0, SETTINGS }, { 0x100, LATCH }, { 0x160, SETTINGS }, { 0x161, SETTINGS },
			{ 0x1A0, SEEDS_8 } } },
	{ SMALL(coolmini, usual, MUSIC_USUAL, TURNS_1, 0),
		{ { 0x080, TURN }, { 0x0C0, COINS }, { 0x0C1, PLAYERS }, { 0x0C2, SETTINGS }, { 0x130, OKI }, { 0x150, MUSIC }, { 0x151, MUSIC_DATA }, { 0x1F0, SETTINGS } } },
	{ SMALL(mrkicker, usual, MUSIC_USUAL, TURNS_1, 0),
		{ { 0x000, BANK }, { 0x080, TURN }, { 0x0C0, COINS }, { 0x0C1, PLAYERS }, { 0x0C2, SETTINGS }, { 0x130, OKI }, { 0x150, MUSIC }, { 0x151, MUSIC_DATA },
			{ 0x1F0, SETTINGS } } },
	{ SMALL(suplup, slower, MUSIC_SLOWER, TURNS_NEVER, 8),
		{ { 0x008, SETTINGS }, { 0x010, PLAYERS }, { 0x018, COINS }, { 0x020, OKI }, { 0x030, MUSIC }, { 0x031, MUSIC_DATA }, { 0x040, SETTINGS } } },
	{ SMALL(jmpbreak, usual, MUSIC_USUAL, TURNS_MAPPED, 0),
		{ { 0x090, PLAYERS }, { 0x0A0, SETTINGS }, { 0x0B0, SETTINGS }, { 0x110, OKI }, { 0x150, COINS }, { 0x1A0, MUSIC }, { 0x1A1, MUSIC_DATA } } },
	{ SMALL(newxpang, usual, MUSIC_USUAL, TURNS_MAPPED, 0),
		{ { 0x020, OKI }, { 0x030, MUSIC }, { 0x031, MUSIC_DATA }, { 0x060, SETTINGS }, { 0x0A0, COINS }, { 0x0F0, SETTINGS }, { 0x140, PLAYERS } } },
	{ SMALL(mrdig, usual, MUSIC_USUAL, TURNS_MAPPED, 0),
		{ { 0x020, OKI }, { 0x030, MUSIC }, { 0x031, MUSIC_DATA }, { 0x060, SETTINGS }, { 0x0A0, COINS }, { 0x0F0, SETTINGS }, { 0x140, PLAYERS } } },
	{ SMALL(worldadv, usual, MUSIC_USUAL, TURNS_MAPPED, 0),
		{ { 0x060, SETTINGS }, { 0x0A0, PLAYERS }, { 0x0D0, COINS }, { 0x160, SEEDS_BITS }, { 0x190, OKI }, { 0x1C0, MUSIC }, { 0x1C1, MUSIC_DATA }, { 0x1E0, SETTINGS } } },
	{ SMALL(solitaire, usual, MUSIC_USUAL, TURNS_NEVER, 0),
		{ { 0x000, SETTINGS }, { 0x030, PLAYERS }, { 0x050, OKI }, { 0x110, COINS }, { 0x160, MUSIC }, { 0x161, MUSIC_DATA }, { 0x1A0, SETTINGS } } },
	{ SMALL(boonggab, usual, MUSIC_USUAL, TURNS_1, 0),
		{ { 0x030, SETTINGS }, { 0x0C0, TURN }, { 0x100, COINS }, { 0x101, PLAYERS }, { 0x102, SETTINGS }, { 0x180, BANK }, { 0x1C0, OKI }, { 0x1D0, MUSIC },
			{ 0x1D1, MUSIC_DATA } } },
	{ LARGE(wyvernwg, usual, TALKS, 0, 2, 1, 0, E132_INT2),
		{ { 0x0600, GUARD }, { 0x0800, TURN }, { 0x0A00, PLAYERS }, { 0x0C00, COINS }, { 0x1500, LATCH }, { 0x1800, SEEDS_WORDS }, { 0x1C00, SETTINGS }, { 0x1F00, SETTINGS } } },
	{ LARGE(finalgdr, usual, MUSIC_USUAL, 8, 12, 13, 14, E132_INT2),
		{ { 0x0900, GUARD }, { 0x0A00, BACKUP_BANK }, { 0x0B00, BACKUP_FROM }, { 0x0C00, MUSIC }, { 0x0C01, MUSIC_DATA }, { 0x0D00, OKI }, { 0x0E00, PLAYERS },
			{ 0x0F00, COINS }, { 0x1100, SETTINGS }, { 0x1800, SETTINGS }, { 0x1810, GUARD_SET }, { 0x1828, BANK } } },
	{ LARGE(mrkickera, usual, MUSIC_USUAL, 8, 12, 13, 14, E132_INT2),
		{ { 0x0900, SETTINGS }, { 0x1000, SETTINGS }, { 0x1010, GUARD_SET }, { 0x1028, BANK }, { 0x1900, GUARD }, { 0x1C00, MUSIC }, { 0x1C01, MUSIC_DATA }, { 0x1D00, OKI },
			{ 0x1E00, PLAYERS }, { 0x1F00, COINS } } },
	{ LARGE(yorijori, golden, TALKS, 8, 14, 13, 12, E132_INT3),
		{ { 0x0900, GUARD }, { 0x0D00, PLAYERS }, { 0x0E00, LATCH }, { 0x0F00, COINS }, { 0x1100, SETTINGS }, { 0x1800, SETTINGS }, { 0x1810, GUARD_SET } } },
	{ "aoh", E132_32X, 80000000, &wide, MUSIC_UNICO, TURNS_NEVER, 8, 2, 1, 0, 0, E132_INT2,
		{ { 0x0120, SETTINGS }, { 0x0188, OKI_SECOND }, { 0x0190, MUSIC }, { 0x0191, MUSIC_DATA }, { 0x0198, OKI }, { 0x01A0, BANK } } },
#undef SMALL
#undef LARGE
};
// Where a set's program has its variables, for the comparison with MAME
static const struct {
	const char* init;
	uint32_t at;
} windows[] = {
	{ "vamphalf", 0x40000 }, { "vamphalfr1", 0x40000 }, { "vamphafk", 0x40000 }, { "misncrft", 0x60000 }, { "coolmini", 0xC0000 }, { "coolminii", 0xC0000 },
	{ "mrkicker", 0x60000 }, { "suplup", 0x100000 }, { "luplup", 0x100000 }, { "luplup29", 0x100000 }, { "luplup10", 0x100000 }, { "puzlbang", 0x100000 },
	{ "wyvernwg", 0xA0000 }, { "finalgdr", 0x50000 }, { "mrkickera", 0x60000 }, { "dquizgo2", 0xC0000 }, { "dtfamily", 0xC0000 }, { "toyland", 0x70000 },
	{ "jmpbreak", 0x80000 }, { "jmpbreaka", 0xD0000 }, { "poosho", 0xC0000 }, { "newxpang", 0x60000 }, { "worldadv", 0xC0000 }, { "mrdig", 0xD0000 },
	{ "solitaire", 0x50000 }, { "aoh", 0x280000 }, { "boonggab", 0xE0000 },
};

static struct {
	const struct Machine* machine;
	const uint8_t* sprites;
	uint32_t count;                          // of them
	uint32_t frame;                          // its ticks
	const uint32_t *players, *coins, *sensors;
	uint8_t what[PORTS];
	uint8_t banked;                          // the MSM6295 whose upper half is a bank; 2: neither
	bool hits;                               // boonggab
} hw;
static struct {
	struct E132 cpu;
	struct ArcClock clock;
	uint16_t sprite[SPRITES / 2];
	uint16_t color[COLORS];
	uint64_t bits;                           // the seeds of worldadv's FPGA,
	uint16_t seed[SEEDS];                    // and the others'
	uint8_t seeds, answer, answered, armed;
	uint8_t word, turn;                      // Semicom's: which of two words, and the bit
	uint8_t turned, late, bank, backupBank;
	uint8_t spare[2];
} board;
static struct {
	struct Eeprom chip;
	uint8_t backup[BACKUP];                  // (behind the EEPROM's 128 bytes)
} kept;
static uint16_t ram[RAM / 2];
static struct E132Bus bus;
static struct {
	uint16_t from[COLORS];
	uint32_t to[COLORS];
	bool made;
} looks;

static uint32_t now(void) {
	return (uint32_t) arcTicks(&board.clock, e132Now());
}

// --- The chips that guard the programs ---

// Semicom's gives the bits of one of two words, from the eighth down to the first
static uint32_t guardRead(void) {
	uint8_t const words[2] = { 2, hw.machine->shift ? 3 : 1 };
	board.turn = (uint8_t) (board.turn - 1);
	return board.turn < 8 ? (uint32_t) (words[board.word] >> board.turn & 1) << (hw.machine->shift ? 15 : 0) : 0;
}

static void guardSet(uint32_t data) {
	board.word = hw.machine->shift ? data != 0x41C6 && data != 0x446B : data & 1;
	board.turn = 8;
}

// What the FPGAs answer to numbers that programs send now and then, some of them after a quarter of an hour or later, as it was worked out from the programs. What
// lies behind it isn't known: an answer to any others is wrong
static const struct { uint8_t seed[8], answer; } bytes8[] = {
	{ { 0x80, 0x6B, 0x4B, 0xFB, 0xE3, 0xFB, 0x55, 0xF6 }, 0xF0 }, { { 0xDF, 0x7C, 0x1D, 0xE1, 0x87, 0x01, 0xBE, 0x31 }, 0xE0 },
	{ { 0x57, 0x73, 0x0E, 0x47, 0x67, 0x67, 0x87, 0x58 }, 0xA0 }, { { 0x89, 0x3C, 0x59, 0xEA, 0x57, 0x12, 0x7B, 0xD2 }, 0x00 },
	{ { 0xA1, 0xD8, 0x3C, 0x54, 0x54, 0x2F, 0x36, 0xAF }, 0x80 }, { { 0x5F, 0xD8, 0x98, 0x8E, 0x1F, 0x3F, 0x37, 0xEE }, 0x20 },
	{ { 0xDA, 0x03, 0x78, 0x99, 0xCD, 0xE2, 0x1B, 0x77 }, 0x90 },
};
static const struct { uint8_t seed[SEEDS], answer; } bytes16[] = {
	{ { 0x4D, 0x4D, 0xFA, 0xBE, 0xA6, 0x5A, 0xA4, 0x86, 0x8E, 0xDC, 0x09, 0x2D, 0x4E, 0xEF, 0x56, 0xE1 }, 0xA0 },
	{ { 0xD9, 0xD9, 0x8F, 0x5F, 0x3F, 0xB6, 0xEE, 0xC3, 0xF8, 0x4D, 0x0D, 0xEA, 0xBE, 0xA6, 0xDA, 0x64 }, 0xC0 },
};
static const struct { uint16_t seed[SEEDS]; uint8_t answer; } words16[] = {
	{ { 0x53DC, 0x2704, 0x5664, 0x0DAA, 0x421E, 0x3EAC, 0x4D1C, 0x2F5A, 0x20DA, 0x2FE4, 0x69AC, 0x161A, 0x261E, 0x525E, 0x6512, 0x7E70 }, 0x00 },
	{ { 0x167E, 0x2781, 0x446A, 0x794A, 0x15FA, 0x59E2, 0x1CFA, 0x3F55, 0x0FF7, 0x0ABD, 0x31DE, 0x237C, 0x2F1C, 0x7DE1, 0x4487, 0x6200 }, 0x08 },
	{ { 0x5920, 0x27FE, 0x3272, 0x64EC, 0x69D6, 0x7518, 0x6CD9, 0x4F4F, 0x7F13, 0x6594, 0x7A12, 0x30DC, 0x381B, 0x2963, 0x23FC, 0x4592 }, 0x0F },
	{ { 0x1BC2, 0x287D, 0x2078, 0x508E, 0x3DB4, 0x104D, 0x3CB6, 0x5F49, 0x6E2E, 0x406D, 0x4246, 0x3E3D, 0x4118, 0x54E4, 0x0371, 0x2925 }, 0x0D },
	{ { 0x5E66, 0x28FA, 0x0E7E, 0x3C2E, 0x1190, 0x2B83, 0x0C95, 0x6F43, 0x5D4A, 0x1B44, 0x0A78, 0x4B9D, 0x4A17, 0x0066, 0x62E4, 0x0CB5 }, 0x0E },
	{ { 0x2108, 0x2979, 0x7C84, 0x27D0, 0x656D, 0x46B8, 0x5C72, 0x7F3C, 0x4C69, 0x761D, 0x52AC, 0x58FD, 0x5315, 0x2BE9, 0x4259, 0x7047 }, 0x0E },
	{ { 0x63AA, 0x29F6, 0x6A8C, 0x1372, 0x3949, 0x61EC, 0x2C51, 0x0F36, 0x3B85, 0x50F4, 0x1ADF, 0x665E, 0x5C14, 0x576B, 0x21CF, 0x53D8 }, 0x0C },
	{ { 0x264E, 0x2A75, 0x5892, 0x7F12, 0x0D25, 0x7D23, 0x7C2E, 0x1F30, 0x2AA0, 0x2BCD, 0x6313, 0x73BE, 0x6513, 0x02ED, 0x0142, 0x3768 }, 0x0A },
	{ { 0x68F0, 0x2AF2, 0x4698, 0x6AB4, 0x6101, 0x1857, 0x4C0D, 0x2F2A, 0x19BC, 0x06A4, 0x2B47, 0x011F, 0x6E10, 0x2E6E, 0x60B7, 0x1AFA }, 0x0C },
	{ { 0x2B92, 0x2B6F, 0x349E, 0x5656, 0x34DF, 0x338D, 0x1BEB, 0x3F25, 0x08D9, 0x617D, 0x7379, 0x0E7F, 0x770F, 0x59F0, 0x402A, 0x7E8A }, 0x07 },
	{ { 0x6E36, 0x2BEC, 0x22A6, 0x41F7, 0x08BA, 0x4EC2, 0x6BC8, 0x4F1F, 0x77F7, 0x3C54, 0x3BAD, 0x1BE1, 0x000D, 0x0573, 0x1FA1, 0x621D }, 0x03 },
};
static const struct { uint64_t seed; uint8_t answer; } bits33[] = {
	{ 0x18C97F6D7, 0xA7 }, { 0x0BAA9EDF7, 0x6D }, { 0x038F839BF, 0x20 }, { 0x110037F0F, 0x58 }, { 0x10AACE5BD, 0x55 }, { 0x0F8CECC8F, 0x74 }, { 0x19678B311, 0xF5 },
};
#define ROWS(table) (sizeof(table) / sizeof((table)[0]))

static uint8_t answerTo(enum What kind) {
	unsigned const rows = kind == SEEDS_8 ? ROWS(bytes8) : kind == SEEDS_16 ? ROWS(bytes16) : ROWS(words16), count = kind == SEEDS_8 ? 8 : SEEDS;
	for (unsigned i = 0; i < rows; i++) {
		bool same = true;
		for (unsigned k = 0; k < count; k++) {
			same &= board.seed[k] == (kind == SEEDS_8 ? bytes8[i].seed[k] : kind == SEEDS_16 ? bytes16[i].seed[k] : words16[i].seed[k]);
		}
		if (same) {
			return kind == SEEDS_8 ? bytes8[i].answer : kind == SEEDS_16 ? bytes16[i].answer : words16[i].answer;
		}
	}
	return 0;
}

static void seedsWrite(enum What kind, uint16_t data) {
	if (kind == SEEDS_BITS) {                // (the other ones know the end by FFFF, this one by the count)
		if (data == 0xFFFF) {
			board.seeds = 0, board.bits = 0;
			return;
		}
		board.bits = board.bits << 1 | (data & 1);
		if (++board.seeds == 33) {
			board.armed = 1, board.answered = 0;
			for (unsigned i = 0; i < ROWS(bits33); i++) {
				board.answer = bits33[i].seed == board.bits ? bits33[i].answer : board.answer;
			}
		}
	} else if (data == 0xFFFF) {
		board.answer = board.armed ? answerTo(kind) : board.answer;
		memset(board.seed, 0, sizeof(board.seed));
		board.seeds = board.answered = board.armed = 0;
	} else {
		board.seed[board.seeds % SEEDS] = kind == SEEDS_WORDS ? data : data & 0xFF;
		board.seeds++, board.armed = 1;
	}
}

static uint32_t seedsRead(enum What kind) {
	if (kind == SEEDS_WORDS) {
		return board.answer * 0x10001u;
	}
	if (kind == SEEDS_BITS && !board.armed) {
		return 0;
	}
	bool const one = board.answered < 8 && board.answer >> (7 - board.answered) & 1;
	board.answered += board.answered < 8;
	board.armed = kind == SEEDS_BITS ? board.answered < 8 : board.armed;
	return one ? 0xFFFF : 0;
}

// --- The ports ---

static int32_t microseconds(uint32_t ticks) {
	return (int32_t) ((uint64_t) ticks * 1000000 / hw.machine->screen->ticks);
}

static bool settingsOut(void) {
	return eepromOut(&kept.chip, microseconds(now()));
}

static void settingsSet(uint32_t data) {
	const struct Machine* const m = hw.machine;
	int32_t const at = microseconds(now());
	eepromSet(&kept.chip, data >> m->select & 1, data >> m->beat & 1, data >> m->bit & 1, at);
	if (kept.chip.busy > at + 1) {
		kept.chip.busy = at + 1;             // (some programs wait for it by counting, for which this processor is too fast: it has no waits for the memories)
	}
}

static uint32_t voicePlace(unsigned n, uint32_t at) {
	return n == hw.banked && at >= VOICES ? board.bank * VOICES + at % VOICES : at;
}

static uint32_t players(void) {
	uint32_t const now = *hw.players;
	if (!hw.hits) {
		return now;
	}
	uint32_t const sensor = *hw.sensors & 0x7F;  // how far the figure was pushed in: one of seven
	unsigned const depth = sensor && !(sensor & (sensor - 1)) ? 7 - (unsigned) __builtin_ctz(sensor) - 1 : 7;
	return (now & ~0x3800u) | depth << 11;
}

static uint32_t in(uint32_t port) {
	uint8_t const what = hw.what[port % PORTS], shift = hw.machine->shift;
	switch (what) {
	case PLAYERS: e132Steady(); return players();
	case COINS: e132Steady(); return *hw.coins;
	case SETTINGS: return settingsOut();
	case OKI: case OKI_SECOND: return (uint32_t) sideOkiRead(now(), what - OKI) << shift;
	case MUSIC: case MUSIC_DATA: return (uint32_t) sideChipRead(now(), 0, what - MUSIC) << shift;
	case GUARD: return guardRead();
	case SEEDS_16: case SEEDS_8: case SEEDS_WORDS: case SEEDS_BITS: return seedsRead(what);
	case BACKUP_FROM: return (uint32_t) kept.backup[board.backupBank * 0x80 + port % 0x80] << 24;
	default: return 0;
	}
}

static void out(uint32_t port, uint32_t data) {
	uint8_t const what = hw.what[port % PORTS], shift = hw.machine->shift;
	switch (what) {
	case SETTINGS: settingsSet(data); break;
	case TURN: board.turned = (data & hw.machine->turns) != 0; break;
	case OKI: case OKI_SECOND: sideOkiWrite(now(), what - OKI, (uint8_t) (data >> shift)); break;
	case MUSIC: case MUSIC_DATA: sideChipWrite(now(), 0, what - MUSIC, (uint8_t) (data >> shift)); break;
	case BANK:
		sideOkiTo(now(), hw.banked);
		board.bank = hw.machine->kind == E132_32T ? data >> 8 & 3 : data & (hw.hits ? 7 : 3);
		break;
	case LATCH: qsSideCommand(now(), (uint8_t) (data >> shift)); break;
	case GUARD: case GUARD_SET: guardSet(data); break;
	case SEEDS_16: case SEEDS_8: case SEEDS_WORDS: case SEEDS_BITS: seedsWrite(what, (uint16_t) data); break;
	case BACKUP_BANK: board.backupBank = (uint8_t) (data >> 24); break;
	case BACKUP_FROM: kept.backup[board.backupBank * 0x80 + port % 0x80] = (uint8_t) (data >> 24); break;
	default: break;
	}
}

// Where MAME shortens these programs' waiting for the blank: the rounds that they count there, their random numbers, are fewer then. For the comparison with it only
static const struct {
	const char* init;
	uint32_t at, pc;
} waiting[] = {
	{ "misncrft", 0x741E8, 0xFF5A }, { "misncrft", 0x72E2C, 0xECD6 }, { "wyvernwg", 0xB4CC4, 0x10766 }, { "wyvernwg", 0xB56F4, 0x10766 }, { "wyvernwg", 0xB74F0, 0x10766 },
	{ "poosho", 0xC8B58, 0xA8C78 },
};

static uint16_t ramRead(uint32_t address) {
	for (size_t i = 0; i < ROWS(waiting); i++) {
		if (address == waiting[i].at && e132Pc() == waiting[i].pc && !strcmp(arcGame.set->init, waiting[i].init)) {
			enum { FCR = 26, INT2_OFF = 1 << 29 };
			int64_t const left = arcCycles(&board.clock, hw.frame) - e132Now();
			e132Wait(board.cpu.global[FCR] & INT2_OFF ? 50 : left > 0 ? (unsigned) left : 0);
		}
	}
	return ram[address / 2];
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	uint32_t both = 0;
	if (address < sizeof(ram)) {
		return ramRead(address);
	}
	if (hw.machine->sound == MUSIC_UNICO && address >> 2 == COINS_AT >> 2) {
		both = (*hw.coins & ~0x10u) | (settingsOut() ? 0x10 : 0);
	} else if (hw.machine->sound == MUSIC_UNICO && address >> 2 == PLAYERS_AT >> 2) {
		both = *hw.players;
	}
	return (uint16_t) (address & 2 ? both : both >> 16);
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	(void) mask;
	if (hw.machine->turns == TURNS_MAPPED && address >> 2 == TURN_AT >> 2) {
		board.turned = data >> 15;
	}
}

static void taken(unsigned line) {
	e132Line(&board.cpu, line, false);
}

// --- The picture ---

// The dots before their colors are looked up, with room for the parts of sprites that lie beside it
static uint16_t shown[MOST_HIGH][SPRITE + MOST_WIDE + SPRITE];

static void spriteDraw(const uint16_t* s, int first, int end) {  // on these lines of the picture
	const struct Machine* const m = hw.machine;
	const struct Screen* const screen = m->screen;
	bool const unico = m->sound == MUSIC_UNICO;
	bool const across = (unico ? s[0] >> 10 & 1 : s[0] >> 15) != board.turned, down = (unico ? 0 : s[0] >> 14 & 1) != board.turned;
	int const top = (board.turned ? s[0] & 0xFF : 256 - (s[0] & 0xFF)) - screen->top - (board.turned ? 4 : 0);
	int const left = (board.turned ? 366 - (s[3] & 0x1FF) : s[3] & 0x1FF) - screen->left;
	if (top >= end || top + SPRITE <= first || left <= -SPRITE || left >= screen->width) {
		return;
	}
	uint32_t const tile = s[1] | (unico ? (s[0] & 0x300u) << 8 : hw.hits ? (s[2] & 0x100u) << 8 : 0);
	const uint8_t* const dots = hw.sprites + (size_t) (tile % hw.count) * SPRITE * SPRITE;
	uint16_t const color = (uint16_t) ((s[2] >> m->color & 0x7F) << 8);
	int const last = top + SPRITE < end ? top + SPRITE : end;
	for (int y = top > first ? top : first; y < last; y++) {
		const uint8_t* const from = dots + SPRITE * (down ? SPRITE - 1 - (y - top) : y - top);
		uint16_t* const to = shown[y] + SPRITE + left;
		for (unsigned half = 0; half < 2; half++) {
			Dots const d = dotsTurned(from + 8 * (half ^ across), across);
			dotsStore(to + 8 * half, dotsPick((Dots) (d != 0), d + color, dotsLoad(to + 8 * half)));
		}
	}
}

static void colorsMake(void) {
	for (unsigned at = 0; at < COLORS; at += BLOCK) {
		if (looks.made && !memcmp(looks.from + at, board.color + at, BLOCK * sizeof(board.color[0]))) {
			continue;
		}
		memcpy(looks.from + at, board.color + at, BLOCK * sizeof(board.color[0]));
		for (unsigned i = at; i < at + BLOCK; i++) {
			unsigned const w = looks.from[i], red = w >> 10 & 31, green = w >> 5 & 31, blue = w & 31;
			looks.to[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
		}
	}
	looks.made = true;
}

static void draw(void) {
	const struct Screen* const screen = hw.machine->screen;
	int const top = screen->top + (board.turned ? 4 : 0), high = screen->height;
	memset(shown, 0, sizeof(shown));
	for (int strip = 0; strip < STRIPS; strip++) {
		int const first = strip * SPRITE - top, end = first + SPRITE;
		const uint16_t* const list = board.sprite + (board.turned ? strip : STRIPS - strip) * STRIP;
		for (unsigned n = 0; n < LISTED && end > 0 && first < high; n++) {
			if (hw.machine->sound == MUSIC_UNICO || !(list[4 * n] & 0x100)) {
				spriteDraw(list + 4 * n, first > 0 ? first : 0, end < high ? end : high);
			}
		}
	}
	colorsMake();
	for (int y = 0; y < high; y++) {
		for (unsigned x = 0; x < screen->width; x++) {
			arcPicture[(unsigned) y * screen->width + x] = looks.to[shown[y][SPRITE + x]];
		}
	}
}

// --- Loading ---

static bool memoriesLoad(void) {
	const struct Machine* const m = hw.machine;
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const sprites = arcMemory("gfx");
	if (!program || program->size < 0x100000 || program->size & (program->size - 1) || !sprites || sprites->size < SPRITE * SPRITE) {
		return false;
	}
	// (MAME has the banks of the QS1000's program 7F00h apart on these boards alone, so that all but the first are wrong)
	if (m->sound == TALKS && !qsSideLoad(m->screen->ticks, arcMameLike ? 0x7F00 : 0x10000, true)) {
		return false;
	}
	if (!strcmp(m->name, "yorijori") && arcMameLike) {
		program->data[0x8FF0] = 3, program->data[0x8FF1] = 0;  // (a call that waits, which it can't get back from there)
	}
	if (!strcmp(m->name, "solitaire")) {     // its chips are the other way round
		for (uint32_t i = 0; i + 4 <= sprites->size; i += 4) {
			uint8_t* const four = sprites->data + i;
			uint8_t const held[4] = { four[0], four[1], four[2], four[3] };
			four[0] = held[3], four[1] = held[2], four[2] = held[1], four[3] = held[0];
		}
	}
	hw.sprites = sprites->data, hw.count = sprites->size / (SPRITE * SPRITE);
	arcWordsToHost(program->data, program->size);
	e132Map(&bus, 0u - program->size, UINT32_MAX, program->data, NULL);
	return true;
}

static void stateLoaded(void) {
	const struct Screen* const screen = hw.machine->screen;
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = screen->ticks;
	board.clock.rest %= screen->ticks;
	board.word &= 1, board.turned &= 1, board.late &= 1, board.bank &= 7;
	e132Loaded(&board.cpu);
	eepromLoaded(&kept.chip);
	sideLoaded();
	if (hw.machine->sound == TALKS) {
		qsSideLoaded();
	}
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	enum { FIRST = 28000000, SECOND = 14318181, THIRD = 32000000 };
	struct Side side = { .stereo = true, .both = true };
	memset(&hw, 0, sizeof(hw));
	memset(&bus, 0, sizeof(bus));
	for (size_t i = 0; i < ROWS(machines); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	const struct Machine* const m = hw.machine;
	const struct ArcMemory *const voices = arcMemory("oki1"), *const more = arcMemory("oki2");
	hw.hits = m && !strcmp(m->name, "boonggab");
	hw.banked = more ? 1 : voices && voices->size > 2 * VOICES ? 0 : 2;
	if (m) {
		side.ticks = m->screen->ticks, side.place = voicePlace;
	}
	if (m && m->sound == TALKS) {
		side.rate = QS_SIDE_RATE;
	} else if (m) {
		uint32_t const music = m->sound == MUSIC_USUAL ? FIRST / 8 : SECOND / 4, first = m->sound == MUSIC_USUAL ? FIRST / 16 : m->sound == MUSIC_SLOWER ? SECOND / 8 : THIRD / 8;
		side.chip = SIDE_2151, side.chips = 1, side.chipHertz = music, side.gain = 1.0;
		side.oki[0] = (struct SideOki) { "oki1", first, true, 1.0 };
		if (more) {
			side.oki[1] = (struct SideOki) { "oki2", THIRD / 32, true, 1.0 };
		}
	}
	if (!m || !memoriesLoad() || !sideLoad(&side)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (size_t i = 0; i < ROWS(m->ports); i++) {
		hw.what[m->ports[i].at] = m->ports[i].what ? m->ports[i].what : hw.what[m->ports[i].at];
		if (m->ports[i].what == BACKUP_FROM) {
			memset(hw.what + m->ports[i].at, BACKUP_FROM, 0x80);
		}
	}
	hw.players = arcPort("P1_P2"), hw.coins = arcPort("SYSTEM"), hw.sensors = arcPort("PHOTO_SENSORS");
	hw.frame = (uint32_t) m->screen->dot * m->screen->line * m->screen->lines;
	uint32_t const memory = m->sound == MUSIC_UNICO ? RAM : RAM / 2;
	bus.kind = m->kind, bus.in = in, bus.out = out, bus.acknowledge = taken, bus.readOther = readOther, bus.writeOther = writeOther;
	e132Map(&bus, 0, memory - 1, ram, ram);
	for (size_t i = 0; arcMameLike && i < ROWS(waiting); i++) {
		if (!strcmp(arcGame.set->init, waiting[i].init)) {
			uint32_t const page = waiting[i].at & ~0xFFFFu;
			e132Map(&bus, page, page + 0xFFFF, NULL, ram + page / 2);
		}
	}
	e132Map(&bus, SPRITES_AT, SPRITES_AT + (SPRITES - 1), board.sprite, board.sprite);
	e132Map(&bus, COLORS_AT, COLORS_AT + (2 * COLORS - 1), board.color, board.color);
	arcOutput.width = m->screen->width, arcOutput.height = m->screen->height, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) m->screen->ticks / hw.frame;

	const struct ArcMemory* const first = arcMemory("eeprom");
	memset(kept.chip.data, 0xFF, sizeof(kept.chip.data));
	memset(kept.backup, 0, sizeof(kept.backup));
	if (first && first->size == sizeof(kept.chip.data)) {
		memcpy(kept.chip.data, first->data, first->size);
	}
	bool const both = hw.what[0x0A00] == BACKUP_BANK;
	arcKept = (struct ArcKept) { kept.chip.data, sizeof(kept.chip.data) + (both ? BACKUP : 0) };
	uint32_t window = 0;
	for (size_t i = 0; i < ROWS(windows); i++) {
		window = strcmp(arcGame.set->init, windows[i].init) ? window : windows[i].at;
	}
	arcWork = (struct ArcWork) { (uint8_t*) ram, memory, 0 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) ram + window, WINDOW, window };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.sprite, DRAWN, SPRITES_AT };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), COLORS_AT };
	arcStatePart(ram, memory, NULL);
	arcStatePart(&kept, sizeof(kept), NULL);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	const struct Machine* const m = hw.machine;
	memset(&board, 0, sizeof(board));
	memset(ram, 0, sizeof(ram));
	board.turn = 8, board.answer = 0xFF, board.backupBank = 1;
	arcClockSet(&board.clock, (uint64_t) m->hertz * arcCpuPercent / 100, m->screen->ticks);
	eepromPower(&kept.chip, EEPROM_WORDS);
	sidePower();
	if (m->sound == TALKS) {
		qsSidePower();
	}
	e132Power(&board.cpu, &bus);
	board.late = arcMameLike;                // (its screens start at a blank that nobody is told of)
}

static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100;
	if (!board.late) {
		e132Line(&board.cpu, hw.machine->asks, true);
	}
	board.late = 0;
	e132Run(&board.cpu, &bus, arcCycles(&board.clock, hw.frame));
	unsigned const n = sideFrame(hw.frame, sums);
	if (hw.machine->sound == TALKS) {
		qsSideFrame(hw.frame, sums, n);
	}
	draw();
	arcSoundFinish(sums, n);
	eepromFrame(&kept.chip, microseconds(hw.frame));
	e132Frame(&board.cpu, arcClockFrame(&board.clock, hw.frame));
}

static void mode(void) {
}

const struct ArcBoard vamphalfBoard = { "Boards with an E1-16 and strips of sprites", load, unload, power, frame, mode };

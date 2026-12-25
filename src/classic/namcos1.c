/* Copyright (c) Ernesto Corvi, Alex W. Jackson
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/namcos1.cpp, namcos1_m.cpp, namcos1_v.cpp and c117.cpp (BSD-3-Clause). */

// Namco's System 1: two 6809s behind the C117, which gives each of them eight windows of 8 KiB into 8 MiB, a third one for the YM2151 and the CUS30, and a
// 63701 that reads the switches and plays recorded sounds on two converters. Most games ask a chip of their own for numbers.

#include "namcos1.h"
#include "namcosprites.h"
#include "namcovideo.h"
#include "turns.h"
#include "../cpu6801.h"
#include "../cpu6809.h"
#include "../dac.h"
#include "../tiles.h"
#include "../wsg8.h"
#include "../ym2151.h"

#include <stdio.h>
#include <string.h>

enum { MAIN, SECOND, SOUND, OTHER, CPUS };
enum {
	DOTS = 6144000, LINE = 384, LINES = 264, FRAME = LINE * LINES, WIDTH = 288, HEIGHT = 224, COLUMN = 73, SEEN = 16,  // the first column and line seen
	UNITS = 5, FRAME_UNITS = FRAME * UNITS, CYCLE = 4 * UNITS, CYCLES = FRAME / 4,                   // units (turns.h) to a dot
	FM_HERTZ = 3579545,
	SAMPLE = DOTS / WSG8_RATE, SAMPLES = FRAME / SAMPLE,                                            // dots to a sample
	SLICE = DOTS / 38400 * UNITS, MIXED = DOTS / 50 * UNITS,         // MAME: the longest turn, and when it mixes its sound
	PATIENCE = 182,                                                  // the dog's: blanks in three seconds
	SPACE = 0x800000, WINDOW = 0x2000, WINDOWS = 8, LAST = WINDOWS - 1, ROM = 0x400000, ROM_AT = SPACE - ROM,
	RAM = 0x8000, SHARED = 0x800, SOUND_RAM = 0x2000, SOUND_BANK = 0x4000, VOICE_BANK = 0x8000, VOICES = 24,
};
enum KeyKind { NO_KEY, DIVIDES, DIVIDES_LONG, ANSWERS };             // what a game's own chip does
static const struct Key {
	char init[10];
	uint8_t kind;
	uint16_t number;                   // which it answers with
	int8_t itself, noise, from, swapped, low, high;  // where the last kind has that number, a random one, what is given to it, and what it does with that
} keys[] = {
	{ "dspirit", DIVIDES, 0x36, -1, -1, -1, -1, -1, -1 }, { "wldcourt", DIVIDES, 0x35, -1, -1, -1, -1, -1, -1 },
	{ "blazer", DIVIDES, 0x13, -1, -1, -1, -1, -1, -1 }, { "puzlclub", DIVIDES, 0x35, -1, -1, -1, -1, -1, -1 },
	{ "pacmania", DIVIDES_LONG, 0x12, -1, -1, -1, -1, -1, -1 }, { "alice", DIVIDES_LONG, 0x25, -1, -1, -1, -1, -1, -1 },
	{ "galaga88", DIVIDES_LONG, 0x31, -1, -1, -1, -1, -1, -1 }, { "ws", DIVIDES_LONG, 0x07, -1, -1, -1, -1, -1, -1 },
	{ "bakutotu", DIVIDES_LONG, 0x22, -1, -1, -1, -1, -1, -1 },
	{ "splatter", ANSWERS, 181, 3, 4, -1, -1, -1, -1 }, { "rompers", ANSWERS, 182, 7, -1, -1, -1, -1, -1 }, { "blastoff", ANSWERS, 183, 0, 7, 3, 5, -1, -1 },
	{ "ws89", ANSWERS, 184, 2, -1, -1, -1, -1, -1 }, { "tankfrce", ANSWERS, 185, 5, -1, 1, -1, 2, -1 }, { "tankfrc4", ANSWERS, 185, 5, -1, 1, -1, 2, -1 },
	{ "dangseed", ANSWERS, 308, 6, -1, 5, -1, 0, 4 }, { "pistoldm", ANSWERS, 309, 1, 2, 0, -1, 4, -1 }, { "ws90", ANSWERS, 310, 4, -1, 7, -1, 3, -1 },
	{ "soukobdx", ANSWERS, 311, 2, 3, 0, -1, 4, -1 },
};
enum Pads { PLAIN, DIALS, FIRMNESS, FOUR };                          // DIALS: quester's; FIRMNESS: berabohm's buttons; FOUR: sticks one after the other
enum Event { FREE_IRQ, FREE_FIRQ = FREE_IRQ + 2, FREE_SOUND = FREE_FIRQ + 2, FREE_OTHER, CALL_SECOND, HOLD, RELEASE, FM };  // the first two for each 6809

static struct {
	struct Arc6809 cpus[3];
	struct Arc6801 other;
	int64_t at[CPUS];              // the same clocks, as if they ran at their own pace
	struct Later later;
	struct Wsg8 wsg;
	struct Ym2151 fm;
	struct ArcClock fmClock;
	struct ArcDac dac;
	struct NamcoC116 colors;
	struct NamcoC123 maps;
	struct NamcoSprites sprites;
	int64_t mixes;                 // when MAME's sound comes next
	uint64_t mixedPart;            // (what is left of the time to it below a unit)
	uint32_t windows[2][WINDOWS];
	uint32_t random, above;        // MAME's own number; the upper half of what the key divides
	uint16_t quotient, rest;
	uint8_t key[8];
	uint8_t ram[RAM], pad[SHARED], shared[SHARED], soundRam[SOUND_RAM], kept[SHARED];
	uint8_t soundBank, voice, patch, releases, kicks, kicked, quiet, late;
	uint8_t levels[2], loud[2];    // of the converters
	uint8_t strobe, strobes, turn, stored[2], spare[7];
} board;
static struct {
	const uint8_t *rom, *sound, *voices;
	const struct Key* key;
	enum Pads pads;
	const uint32_t *controls[2], *switches, *coins, *dials[2], *in[4];
	struct NamcoC123View maps;
	struct NamcoSpritesView sprites;
	int64_t hair;
	struct Turns turns;
	struct Wsg8Wiring waves;
} hw;
static struct Arc6809Bus buses[3];
static struct Arc6801Bus otherBus;
static struct ArcStream voices, tones, recordings;
static unsigned running;           // which processor

static int64_t units(void) {       // when the instruction began
	return running == OTHER ? board.other.clock * CYCLE : running == SOUND ? board.cpus[SOUND].clock * CYCLE
		: board.cpus[running].clock * CYCLE * 100 / arcCpuPercent;
}

static int64_t now(void) {
	int64_t const at = units();
	return at < 0 ? 0 : at > FRAME_UNITS ? FRAME_UNITS : at;
}

static void late(unsigned what) {  // it happens once the others have come as far
	laterAdd(&board.later, units(), what, 0);
	if (running == OTHER) {
		arc6801Stop();
	} else {
		arc6809Stop();
	}
}

// --- Sound ---

static void voicesTo(int64_t at) {
	wsg8To(&board.wsg, &hw.waves, at / (UNITS * SAMPLE), &voices);
}

static uint8_t voicesRead(uint16_t at) {
	voicesTo(now());
	return wsg8Read(&board.wsg, &hw.waves, at);
}

static void voicesWrite(uint16_t at, uint8_t data) {
	if (wsg8Heard(&hw.waves, at & 0x3FF)) {
		voicesTo(now());
	}
	wsg8Write(&board.wsg, &hw.waves, at, data);
}

static int64_t fmCycles(int64_t at) {
	return arcCycles(&board.fmClock, (uint64_t) at);
}

static int64_t fmAt(void) {                             // when it next asks for an interrupt
	int64_t const at = ym2151Next(&board.fm);
	return at == INT64_MAX ? at : (int64_t) arcTicks(&board.fmClock, at);
}

static void fmAsks(int64_t at) {
	ym2151To(&board.fm, fmCycles(at), &tones);
	board.cpus[SOUND].firq = ym2151Irq(&board.fm, fmCycles(at));
}

static uint8_t soundRead(uint16_t at) {
	switch (at >> 12) {
	case 4: return at < 0x4002 ? ym2151Read(&board.fm, 1, fmCycles(now())) : 0;
	case 5: return voicesRead(at);
	default: return 0;
	}
}

static void soundBankSet(void) {
	arc6809Map(&buses[SOUND], 0x0000, SOUND_BANK - 1, hw.sound + board.soundBank * SOUND_BANK, NULL);
}

static void kick(unsigned which);
static void soundWrite(uint16_t at, uint8_t data) {
	if (at >> 12 == 5) {
		voicesWrite(at, data);
	} else if (at >> 1 == 0x4000 >> 1) {
		int64_t const cycles = fmCycles(now());
		ym2151To(&board.fm, cycles, &tones);
		ym2151Write(&board.fm, at & 1, data);
		if (ym2151Irq(&board.fm, cycles) != board.cpus[SOUND].firq) {
			late(FM);
		}
	} else if (at >> 1 == 0xC000 >> 1) {
		board.soundBank = data >> 4 & 7;
		soundBankSet();
	} else if (at == 0xD001) {
		kick(SOUND);
	} else if (at == 0xE000) {
		late(FREE_SOUND);
	}
}

// --- The games' own chips ---

static uint8_t keyRead(uint32_t at) {
	const struct Key* const k = hw.key;
	at &= 0x1FFF;
	switch (k ? k->kind : NO_KEY) {
	case DIVIDES: {
		unsigned const by = board.key[0], what = (unsigned) board.key[1] << 8 | board.key[2], q = by ? what / by : 0xFFFF;
		return at == 0 ? (uint8_t) (by ? what % by : 0) : at == 1 ? (uint8_t) (q >> 8) : at == 2 ? (uint8_t) q : at == 3 ? (uint8_t) k->number : 0;
	}
	case DIVIDES_LONG:
		board.above = 0;
		return at < 2 ? (uint8_t) (board.rest >> (at ? 0 : 8)) : at < 4 ? (uint8_t) (board.quotient >> (at & 1 ? 0 : 8)) : at == 4 ? (uint8_t) k->number : 0;
	case ANSWERS: {
		int const what = at >> 4 & 7;
		unsigned const given = k->from < 0 ? 0 : board.key[k->from];
		if (what == k->itself) {
			return (uint8_t) k->number;
		}
		if (what == k->noise) {
			board.random = 1664525 * board.random + 1013904223;
			return (uint8_t) (board.random >> 16);
		}
		return (uint8_t) (what == k->swapped ? given << 4 | given >> 4 : what == k->low ? at << 4 | (given & 15) : what == k->high ? at << 4 | given >> 4 : 0);
	}
	default: return 0;
	}
}

static void keyWrite(uint32_t at, uint8_t data) {
	at &= 0x1FFF;
	switch (hw.key ? hw.key->kind : NO_KEY) {
	case DIVIDES:
		if (at < 4) {
			board.key[at] = data;
		}
		break;
	case DIVIDES_LONG:
		if (at < 5) {
			board.key[at] = data;
		}
		if (at == 3) {
			uint32_t const by = (uint32_t) board.key[0] << 8 | board.key[1], low = (uint32_t) board.key[2] << 8 | board.key[3], what = board.above << 16 | low;
			board.quotient = (uint16_t) (by ? what / by : 0xFFFF), board.rest = (uint16_t) (by ? what % by : 0);
			board.above = low;
		}
		break;
	case ANSWERS: board.key[at >> 4 & 7] = data; break;
	default: break;
	}
}

// --- The C117, and the space behind it ---

static uint32_t behind(uint16_t at) {
	return board.windows[running][at >> 13] + (at & (WINDOW - 1));
}

static void windowSet(unsigned cpu, unsigned window) {
	uint32_t const from = board.windows[cpu][window];
	uint16_t const start = (uint16_t) (window * WINDOW);
	for (unsigned i = 0; i < WINDOW; i += 0x100) {
		uint32_t const at = from + i;
		const uint8_t* read = NULL;
		uint8_t* write = NULL;
		if (at >= ROM_AT) {
			read = hw.rom + (at - ROM_AT);
		} else if (at >> 15 == 0x300000 >> 15) {
			read = write = board.ram + (at & (RAM - 1));
		} else if (at >> 15 == 0x2F0000 >> 15) {
			read = write = (uint8_t*) board.maps.ram + (at & 0x7FFF);
		} else if (at >> 15 == 0x2E0000 >> 15 && namcoC116IsRam(at)) {
			read = write = board.colors.ram + (at & (NAMCO_C116_RAM - 1));
		} else if (at >> 11 == 0x2FC000 >> 11) {
			read = write = board.pad + (at & (SHARED - 1));
		} else if (at >> 11 == 0x2FC800 >> 11) {
			read = write = board.sprites.ram + (at & (NAMCO_SPRITES_RAM - 1));
			write = (at & 0x700) == 0x700 ? NULL : write;
		} else if (at >> 12 == 0x2FF000 >> 12) {
			read = write = board.shared + (at & (SHARED - 1));
		}
		arc6809Map(&buses[cpu], start + i, start + i + 0xFF, read, window == LAST ? NULL : write);
	}
}

static uint8_t spaceRead(uint16_t address) {
	uint32_t const at = behind(address);
	switch (at >> 12) {
	case 0x2E1: case 0x2E3: case 0x2E5: case 0x2E7: return namcoC116Read(&board.colors, at);
	case 0x2F8: case 0x2F9: return keyRead(at);
	case 0x2FD: return (uint8_t) board.maps.control[at & (NAMCO_C123_CONTROLS - 1)];
	case 0x2FE: return voicesRead((uint16_t) at);
	default: return 0;
	}
}

static void kick(unsigned which) {                      // (once the others run, all three have to)
	board.kicks |= (uint8_t) (1 << which);
	if (board.kicks == 7 || !board.releases) {
		board.kicks = 0, board.quiet = 0, board.kicked = 1;
	}
}

static void registerWrite(uint16_t at, uint8_t data) {
	unsigned const what = at >> 9 & 15;
	if (what < WINDOWS) {
		uint32_t* const w = &board.windows[running][what];
		*w = at & 1 ? (*w & 0x600000) | (uint32_t) data * WINDOW : (*w & 0x1FE000) | (uint32_t) (data & 3) * 0x200000;
		windowSet(running, what);
		return;
	}
	switch (what) {
	case 8:
		if (running == MAIN) {
			board.patch = (data & 1) != board.releases ? 0 : board.patch;
			board.releases = data & 1;
			late(data & 1 ? RELEASE : HOLD);
		}
		break;
	case 9: kick(running); break;
	case 11: late(FREE_IRQ + running); break;
	case 12: late(FREE_FIRQ + running); break;
	case 13:
		if (running == MAIN) {
			late(CALL_SECOND);
		}
		break;
	case 14:
		if (running == MAIN) {
			board.windows[SECOND][LAST] = 0x600000 | (uint32_t) data * WINDOW;
			windowSet(SECOND, LAST);
		}
		break;
	default: break;
	}
}

static void spaceWrite(uint16_t address, uint8_t data) {
	if (address >= 0xE000) {
		registerWrite(address, data);
		return;
	}
	uint32_t const at = behind(address);
	switch (at >> 12) {
	case 0x2E1: case 0x2E3: case 0x2E5: case 0x2E7: namcoC116Write(&board.colors, at, data); break;
	case 0x2F8: case 0x2F9: keyWrite(at, data); break;
	case 0x2FC: namcoSpritesWrite(&board.sprites, at & (NAMCO_SPRITES_RAM - 1), data); break;  // (its last page)
	case 0x2FD: board.maps.control[at & (NAMCO_C123_CONTROLS - 1)] = data; break;
	case 0x2FE: voicesWrite((uint16_t) at, data); break;
	default: break;
	}
}

// --- The 63701's bus ---

static uint8_t dialsRead(unsigned second) {              // quester: half a dial at a time, one after the other
	uint32_t const dial = *hw.dials[board.strobe >> 5 & 1];
	uint8_t value = (uint8_t) (*hw.controls[second] & 0x90);
	if (second) {
		value |= (uint8_t) ((board.strobe & 0x20) | (dial >> 4 & 15));
		board.strobe ^= board.strobe & 0x40 ? 0 : 0x20;
	} else {
		value |= (uint8_t) ((board.strobe & 0x40) | (dial & 15));
		board.strobe ^= 0x40;
	}
	return value;
}

static uint8_t firmnessRead(unsigned second) {           // berabohm: how hard each of four buttons is pressed. Here a button of its own for each of three ways
	if (!second) {
		uint32_t const pressed = *hw.in[board.turn & 3];
		return board.turn == 4 ? (uint8_t) *hw.controls[0] : pressed & 1 ? 0x7F : pressed & 2 ? 0x48 : pressed & 4 ? 0x40 : (uint8_t) pressed;
	}
	if (++board.strobes > 4) {
		board.strobes = 0, board.strobe ^= 0x40;
		board.turn = board.strobe ? board.turn : (uint8_t) ((board.turn + 1) % 5);
	}
	return (uint8_t) ((*hw.controls[1] & 0x8F) | (board.turn == 3 ? 0x10 : 0) | board.strobe);
}

static uint8_t fourRead(unsigned second) {               // faceoff, tankfrc4: four sticks, two at a time
	if (!second) {
		return (uint8_t) ((*hw.controls[0] & 0x80) | board.stored[0]);
	}
	uint8_t const value = (uint8_t) (*hw.controls[1] & 0x80);
	if (++board.strobes <= 8) {
		return (uint8_t) (value | 0x40 | board.stored[1]);
	}
	board.strobes = 0;
	uint8_t const turn = board.turn;
	switch (turn) {
	case 0: board.stored[0] = *hw.in[0] & 0x1F, board.stored[1] = (uint8_t) ((*hw.in[3] & 7) << 3); break;
	case 3: board.stored[0] = *hw.in[2] & 0x1F; break;
	case 4: board.stored[0] = *hw.in[1] & 0x1F, board.stored[1] = *hw.in[3] & 0x18; break;
	default: board.stored[0] = board.stored[1] = 0x1F; break;
	}
	board.turn = (turn + 1) & 7;
	return value | turn;
}

static uint8_t otherRead(uint16_t at) {
	if (at >> 2 == 0x1000 >> 2) {                        // half the switches, the other way round
		unsigned const half = *hw.switches >> (at & 2 ? 4 : 0);
		return (uint8_t) (0xF0 | (half & 1) << 3 | (half & 2) << 1 | (half >> 1 & 2) | (half >> 3 & 1));
	}
	if (at >> 1 != 0x1400 >> 1) {
		return 0;
	}
	switch (hw.pads) {
	case DIALS: return dialsRead(at & 1);
	case FIRMNESS: return firmnessRead(at & 1);
	case FOUR: return fourRead(at & 1);
	default: return (uint8_t) *hw.controls[at & 1];
	}
}

static void voiceSet(void) {
	for (unsigned i = 0; i < VOICE_BANK >> 8; i++) {
		otherBus.pages[0x40 + i] = hw.voices + board.voice * VOICE_BANK + (i << 8);
	}
}

static void recordedTo(int64_t at) {
	arcDacTo(&board.dac, SAMPLE, at / UNITS, &recordings);
}

static void levelsSet(void) {                            // (both reach the speakers half as loud)
	int const level = ((board.levels[0] - 128) * (board.loud[0] + 1) + (board.levels[1] - 128) * (board.loud[1] + 1)) * 32;
	arcDacLevels(&board.dac, (int16_t) level, (int16_t) level);
}

static void otherWrite(uint16_t at, uint8_t data) {
	static const uint8_t banks[6] = { 0xF8, 0xF4, 0xEC, 0xDC, 0xBC, 0x7C };
	if (at == 0xC000) {                                  // (MAME: it says that it is there, and nothing may take that away)
		if (board.patch != 0xA6) {
			board.patch = board.shared[0] = data;
		}
	} else if (at >> 11 == 0xC000 >> 11) {
		board.shared[at & (SHARED - 1)] = data;
	} else if (at >> 11 == 0xC800 >> 11) {
		board.kept[at & (SHARED - 1)] = data;
	} else if (at == 0xD000 || at == 0xD400) {
		recordedTo(now());
		board.levels[at >> 10 & 1] = data;
		levelsSet();
	} else if (at == 0xD800) {
		unsigned bank = 0;
		for (unsigned i = 0; i < 6; i++) {
			bank = (data & 0xFC) == banks[i] ? 4 * i : bank;
		}
		board.voice = (uint8_t) (bank + ((data & 0xFC) == banks[0] ? (data ^ 2) & 3 : data & 3));
		voiceSet();
	} else if (at == 0xF000) {
		late(FREE_OTHER);
	}
}

static uint8_t portIn(unsigned which) {
	return which ? 0xFF : (uint8_t) *hw.coins;
}

static void portOut(unsigned which, uint8_t data, uint8_t driven) {
	if (which == 0) {
		arcCoinLocks(3, data & driven & 1 ? 0 : 3);
	} else if (which == 1) {
		recordedTo(now());
		board.loud[0] = (uint8_t) ((data & 1) | (data >> 1 & 2)), board.loud[1] = (uint8_t) ((data >> 3 & 1) | (data >> 3 & 2));
		levelsSet();
	}
}

// --- The picture ---

static uint16_t dots[WIDTH * HEIGHT];
static uint8_t layers[WIDTH * HEIGHT];                  // which layer each dot is of
static struct ArcCanvas canvas = { dots, WIDTH, HEIGHT, 0, 0, 0, 0 };

static uint32_t tileOf(uint16_t code) {
	return code & 0x3FFF;
}

static uint32_t shapeOf(uint32_t tile, unsigned bank) {
	return (tile & 0xFF) | bank << 8;
}

static void show(void) {
	static uint32_t colors[NAMCO_C116_COLORS + 1];
	arcCanvasStart(&canvas, NAMCO_C116_BLACK);
	if (namcoC116Window(&board.colors, &canvas, COLUMN, SEEN)) {
		memset(layers, 0, sizeof(layers));
		for (unsigned layer = 0; layer < 8; layer++) {
			namcoC123Draw(&canvas, layers, (uint8_t) layer, &board.maps, &hw.maps, layer, namcoSpritesTurned(&board.sprites));
		}
		namcoSpritesDraw(&canvas, layers, &board.sprites, &hw.sprites);
	}
	namcoC116Colors(&board.colors, colors);
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Turns ---

enum { BLANK_ENDS = 40 };
static const uint8_t scenes[3] = { 24, BLANK_ENDS, 0 };  // MAME: its screen's line 0, and the blank's end
static unsigned scene;

static int64_t sceneAt(void) {
	return scenes[scene] ? scenes[scene] * (int64_t) LINE * UNITS - hw.hair : INT64_MAX;
}

static int64_t next(void) {
	int64_t const times[4] = { laterNext(&board.later), sceneAt(), fmAt(), board.mixes };
	int64_t first = times[0];
	for (unsigned i = 1; i < 4; i++) {
		first = times[i] < first ? times[i] : first;
	}
	return first;
}

static void hold(bool held) {
	for (unsigned i = SECOND; i <= SOUND; i++) {
		if (board.cpus[i].held && !held) {
			arc6809Reset(&board.cpus[i], &buses[i]);
		}
		board.cpus[i].held = held;
	}
	if (board.other.held && !held) {
		arc6801Reset(&board.other, &otherBus);
	}
	board.other.held = held;
}

static void take(unsigned what, int64_t at) {
	switch (what) {
	case FREE_IRQ + MAIN: case FREE_IRQ + SECOND: board.cpus[what - FREE_IRQ].irq = 0; break;
	case FREE_FIRQ + MAIN: case FREE_FIRQ + SECOND: board.cpus[what - FREE_FIRQ].firq = 0; break;
	case FREE_SOUND: board.cpus[SOUND].irq = 0; break;
	case FREE_OTHER: arc6801Line(&board.other, false); break;
	case CALL_SECOND: board.cpus[SECOND].firq = 1; break;
	case FM: fmAsks(at < 0 ? 0 : at); break;
	default: hold(what == HOLD); break;
	}
}

static void happen(int64_t until) {
	struct LaterOne one;
	for (int64_t at = next(); at <= until; at = next()) {
		if (laterTake(&board.later, at, &one)) {
			take(one.what, at);
		} else if (sceneAt() <= at) {
			if (scenes[scene] == BLANK_ENDS) {
				board.cpus[SOUND].irq = 1;
				arc6801Line(&board.other, true);
			}
			scene++;
		} else if (fmAt() <= at) {
			fmAsks(at);
		} else {
			board.mixes += turnsMixed(DOTS * (int64_t) UNITS, &board.mixedPart);
		}
	}
}

static void run6809(unsigned which, int64_t until, unsigned percent) {
	running = which;
	struct Arc6809* const cpu = &board.cpus[which];
	arc6809Run(cpu, &buses[which], (until * percent + 99) / 100);
	board.at[which] = percent == 100 ? cpu->clock : (cpu->clock * 100 + percent - 1) / percent;
}

static void runMain(int64_t until) {
	run6809(MAIN, until, arcCpuPercent);
}

static void runSecond(int64_t until) {
	run6809(SECOND, until, arcCpuPercent);
}

static void runSound(int64_t until) {                   // (the music and the recorded sounds keep their own time)
	run6809(SOUND, until, 100);
}

static void runOther(int64_t until) {
	running = OTHER;
	arc6801Run(&board.other, &otherBus, until);
	board.at[OTHER] = board.other.clock;
}

// --- The board ---

static void fmClockSet(void) {
	board.fmClock.hertz = FM_HERTZ, board.fmClock.base = (uint64_t) DOTS * UNITS;
}

static void mapSet(void) {
	for (unsigned i = 0; i < 2 * WINDOWS; i++) {
		board.windows[i / WINDOWS][i % WINDOWS] &= SPACE - WINDOW;
		windowSet(i / WINDOWS, i % WINDOWS);
	}
	soundBankSet();
	voiceSet();
}

static void loadedState(void) {
	for (unsigned i = 0; i < 3; i++) {
		arc6809Loaded(&board.cpus[i]);
		board.at[i] = board.cpus[i].clock;
	}
	arc6801Loaded(&board.other);
	board.at[OTHER] = board.other.clock;
	laterLoaded(&board.later);
	wsg8Loaded(&board.wsg);
	ym2151Loaded(&board.fm);
	fmClockSet();
	board.fmClock.rest %= board.fmClock.base;
	arcDacLoaded(&board.dac, SAMPLE);
	arcStreamLoaded(&voices);
	arcStreamLoaded(&tones);
	arcStreamLoaded(&recordings);
	board.mixes = board.mixes < 0 || board.mixes > MIXED ? MIXED : board.mixes;
	board.mixedPart &= UINT32_MAX;
	board.soundBank &= 7, board.voice = board.voice < VOICES ? board.voice : 0, board.releases &= 1, board.kicks &= 7, board.kicked &= 1, board.late &= 1;
	board.loud[0] &= 3, board.loud[1] &= 3, board.turn &= 7, board.strobe &= 0x60;
	mapSet();
}

static void unload(void) {
	arcTilesFree(&hw.sprites.tiles);
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	memset(&hw, 0, sizeof(hw));
	memset(buses, 0, sizeof(buses));
	memset(&otherBus, 0, sizeof(otherBus));
	struct ArcMemory* const rom = arcMemory("mainrom");
	const struct ArcMemory *const sound = arcMemory("audiocpu"), *const inside = arcMemory("mcu"), *const said = arcMemory("voice");
	const struct ArcMemory *const tiles = arcMemory("c123tmap"), *const masks = arcMemory("c123tmap:mask"), *const shapes = arcMemory("sprite");
	bool fine = rom && rom->size >= ROM && sound && sound->size >= 8 * SOUND_BANK && inside && said && said->size >= VOICES * VOICE_BANK;
	fine = fine && tiles && tiles->size >= 64 && masks && masks->size >= 8 && shapes && shapes->size >= 512;
	if (fine) {
		struct ArcLayout s = { .width = 32, .height = 32, .planes = 4, .count = shapes->size / 512, .step = 4096, .plane = { 0, 1, 2, 3 } };
		for (unsigned i = 0; i < 32; i++) {
			s.x[i] = (i & 15) * 4 + (i >> 4) * 1024, s.y[i] = (i & 15) * 64 + (i >> 4) * 2048;
		}
		fine = arcTilesLoad(&hw.sprites.tiles, shapes, &s);
	}
	if (!fine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		unload();
		return false;
	}
	for (uint32_t i = 0x380000; i < ROM; i += 0x20000) {   // (each two halves of the last ROM are the other way round)
		for (uint32_t k = i; k < i + 0x10000; k++) {
			uint8_t const t = rom->data[k];
			rom->data[k] = rom->data[k + 0x10000], rom->data[k + 0x10000] = t;
		}
	}
	hw.rom = rom->data, hw.sound = sound->data, hw.voices = said->data;
	for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		hw.key = strcmp(set->init, keys[i].init) ? hw.key : &keys[i];
	}
	hw.pads = !strcmp(set->machine, "quester") ? DIALS : !strcmp(set->init, "berabohm") ? FIRMNESS
		: !strcmp(set->init, "faceoff") || !strcmp(set->init, "tankfrc4") ? FOUR : PLAIN;
	static const char* const names[4] = { "IN0", "IN1", "IN2", "IN3" };
	for (unsigned i = 0; i < 4; i++) {
		hw.in[i] = arcPort(names[i]);
	}
	hw.controls[0] = arcPort("CONTROL0"), hw.controls[1] = arcPort("CONTROL1"), hw.switches = arcPort("DIPSW"), hw.coins = arcPort("COIN");
	hw.dials[0] = arcPort("PADDLE0"), hw.dials[1] = arcPort("PADDLE1");

	buses[MAIN].readOther = buses[SECOND].readOther = spaceRead, buses[MAIN].writeOther = buses[SECOND].writeOther = spaceWrite;
	buses[SOUND].readOther = soundRead, buses[SOUND].writeOther = soundWrite;
	arc6809Map(&buses[SOUND], 0x7000, 0x77FF, board.shared, board.shared);
	arc6809Map(&buses[SOUND], 0x7800, 0x7FFF, board.shared, board.shared);
	arc6809Map(&buses[SOUND], 0x8000, 0x9FFF, board.soundRam, board.soundRam);
	arc6809Map(&buses[SOUND], 0xC000, 0xFFFF, hw.sound, NULL);
	otherBus.kind = ARC_63701, otherBus.program = inside->data, otherBus.size = inside->size;
	otherBus.read = otherRead, otherBus.write = otherWrite, otherBus.in = portIn, otherBus.out = portOut;
	for (unsigned i = 0; i < SHARED >> 8; i++) {
		otherBus.pages[0xC0 + i] = board.shared + (i << 8), otherBus.pages[0xC8 + i] = board.kept + (i << 8);
	}
	hw.maps = (struct NamcoC123View) { tiles->data, masks->data, tiles->size / 64, masks->size / 8, tileOf, tileOf, 0x800, true, true };
	hw.sprites.tile = shapeOf, hw.sprites.shadow = 0x800, hw.sprites.column = COLUMN, hw.sprites.line = SEEN;
	hw.waves = (struct Wsg8Wiring) { .sides = true, .slow = true };
	hw.hair = arcMameLike;
	static void (*const runs[CPUS])(int64_t) = { runMain, runSecond, runSound, runOther };
	const uint8_t* const helds[CPUS] = { NULL, &board.cpus[SECOND].held, &board.cpus[SOUND].held, &board.other.held };
	for (unsigned i = 0; i < CPUS; i++) {
		hw.turns.cpus[i] = (struct TurnsCpu) { runs[i], &board.at[i], CYCLE, helds[i], 0 };
	}
	hw.turns.count = CPUS, hw.turns.longest = SLICE, hw.turns.next = next, hw.turns.happen = happen;

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) DOTS / FRAME, arcOutput.soundRate = WSG8_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcKept = (struct ArcKept) { board.kept, SHARED };
	arcWork = (struct ArcWork) { board.ram, RAM, 0x300000 };
	arcWatched[0] = (struct ArcWork) { board.shared, SHARED, 0x2FF000 };
	arcWatched[1] = (struct ArcWork) { board.pad, SHARED, 0x2FC000 };
	arcWatched[2] = (struct ArcWork) { board.sprites.ram, NAMCO_SPRITES_RAM, 0x2FC800 };
	arcWatched[3] = (struct ArcWork) { board.kept, SHARED, 0xC800 };
	arcWatched[4] = arcWork;
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.maps.ram, 0x8000, 0x2F0000 };
	arcStatePart(&board, sizeof(board), loadedState);
	arcStreamPart(&voices);
	arcStreamPart(&tones);
	arcStreamPart(&recordings);
	const struct ArcMemory* const first = arcMemory("nvram");
	memset(board.kept, 0, SHARED);
	if (first) {
		memcpy(board.kept, first->data, first->size < SHARED ? first->size : SHARED);
	}
	return true;
}

static void start(void) {                                // what a reset does, the dog's as well
	board.windows[MAIN][0] = board.windows[MAIN][1] = board.windows[SECOND][0] = 0x0180 * WINDOW;
	board.windows[MAIN][LAST] = board.windows[SECOND][LAST] = 0x03FF * WINDOW;
	mapSet();
	board.releases = board.kicks = board.patch = 0, board.quiet = board.kicked = 0;
	memset(board.key, 0, sizeof(board.key));
	board.quotient = board.rest = 0, board.above = 0;
	board.cpus[SECOND].held = board.cpus[SOUND].held = 1, board.other.held = 1;
}

static void power(void) {
	static uint8_t before[SHARED];
	memcpy(before, board.kept, SHARED);
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, before, SHARED);
	fmClockSet();
	mapSet();
	start();
	for (unsigned i = 0; i < 3; i++) {
		running = i;
		arc6809Power(&board.cpus[i], &buses[i]);
	}
	running = OTHER;
	arc6801Power(&board.other, &otherBus);
	hold(true);
	wsg8Power(&board.wsg);
	ym2151Power(&board.fm);
	arcDacPower(&board.dac);
	board.levels[0] = board.levels[1] = 128, board.loud[0] = board.loud[1] = 3;
	levelsSet();
	arcStreamSet(&voices, WSG8_RATE, arcOutput.soundRate, 0.5);
	arcStreamSet(&tones, (double) FM_HERTZ / YM2151_SAMPLE, arcOutput.soundRate, 0.5);
	arcStreamSet(&recordings, WSG8_RATE, arcOutput.soundRate, 1.0);
	board.mixes = MIXED, board.random = 0x9D14ABD7;
	board.late = arcMameLike;                            // (MAME's screens start at a blank that nobody is told of)
}

static void blank(void) {
	if (board.kicked && ++board.quiet >= PATIENCE) {
		start();
		running = MAIN;
		arc6809Reset(&board.cpus[MAIN], &buses[MAIN]);
		ym2151Reset(&board.fm);
		return;
	}
	namcoSpritesBlank(&board.sprites);
	board.cpus[MAIN].irq = board.cpus[SECOND].irq = 1;
}

static void frame(void) {
	if (!board.late) {
		blank();
	}
	int64_t const from = board.late ? 0 : -hw.hair;
	board.late = 0, scene = 0;
	turnsRun(&hw.turns, from, FRAME_UNITS - hw.hair);
	voicesTo(FRAME_UNITS);
	ym2151To(&board.fm, fmCycles(FRAME_UNITS), &tones);
	recordedTo(FRAME_UNITS);
	show();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&voices, sums, SAMPLES);
	arcStreamMix(&tones, sums, SAMPLES);
	arcStreamMix(&recordings, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);

	wsg8Frame(&board.wsg, SAMPLES);
	ym2151Frame(&board.fm, arcClockFrame(&board.fmClock, FRAME_UNITS));
	arcDacFrame(&board.dac, FRAME);
	board.cpus[MAIN].clock -= (int64_t) CYCLES * arcCpuPercent / 100;
	board.cpus[SECOND].clock -= (int64_t) CYCLES * arcCpuPercent / 100;
	board.cpus[SOUND].clock -= CYCLES;
	arc6801Frame(&board.other, CYCLES);
	for (unsigned i = 0; i < CPUS; i++) {
		board.at[i] -= CYCLES;
	}
	laterFrame(&board.later, FRAME_UNITS);
	board.mixes -= FRAME_UNITS;
}

static void mode(void) {
}

const struct ArcBoard namcos1Board = { "Namco's System 1", load, unload, power, frame, mode };

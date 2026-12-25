/* Copyright (c) Phil Stroffolino, Jarek Burczynski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/lkage.cpp (BSD-3-Clause) and taito/msisaac.cpp (GPL-2.0-or-later). */

// Taito's boards of 1984 and 1985 with three maps of characters and up to 32 sprites of one or two times sixteen lines: two Z80s, the
// second for the sound, which is two YM2203s or, on the first of them, that of tones.h. A 68705 guards them; copies have a chip that
// answers a few questions as it would, and one board's was never read out.

#include "lkage.h"
#include "tones.h"
#include "../taitoguard.h"
#include "../ym2203.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, LINES_ALL = 256, TICKS_FRAME = BASE_HERTZ / 60,  // (its authors' guess)
	SOUND_HERTZ = 4000000, SOUND_RATE = SOUND_HERTZ / YM2203_PSG, GUARD_HERTZ = 3000000 / 4,
	RAM = 0x800, COLORS = 0x400, MAP = 0x400, VIDEO = 3 * MAP, SPRITES = 0x80, CHARACTERS = 0x800, DOTS = 64, DATA = 0x4000,
	WATCHDOG = 128,  // blanks
	PICTURE = 256,
};
enum Port { SWITCH_1, SWITCH_2, SWITCH_3, SYSTEM, P1, P2, PORTS };
enum Register { LOOK, CHOICE, SHOWN, SCROLL = 4, REGISTERS = 10 };  // which characters; whose colors and what is over what; what is shown; and how far each map is scrolled
struct Machine {
	const char* name;
	uint32_t hertz;                      // its first Z80's
	enum { GUARDED, COPY, LOST } guard;  // (the last: the 68705 that was never read out)
	bool tones;                          // the sound is that of tones.h
	int8_t spriteX[2];                   // where a sprite is, either way round
	uint8_t shifts[3];                   // how far to the right each map starts
	uint16_t left, top, width, height;
};
static const struct Machine machines[] = {
	{ "lkage", 6000000, GUARDED, false, { -14, -14 }, { 1, 3, 5 }, 16, 16, 240, 224 },
	{ "lkagem", 6000000, GUARDED, true, { 8, -4 }, { 1, 3, 5 }, 16, 16, 240, 224 },
	{ "lkagebl", 6000000, COPY, false, { -14, -14 }, { 1, 3, 5 }, 16, 16, 240, 224 },
	{ "msisaac", 4000000, LOST, true, { 0, 0 }, { 9, 13, 11 }, 0, 8, 256, 240 },
};

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, guardClock;
	struct Ym2203 opn[2];
	struct Tones tones;
	struct TaitoGuard guard;
	uint8_t ram[RAM], colors[2 * COLORS], video[VIDEO];
	uint8_t sprites[SPRITES], soundRam[RAM];
	uint8_t registers[REGISTERS];
	uint8_t from[2];                 // where in its other memory the program reads
	uint8_t asked, facing;           // what the program asked the chip that is in the guard's place; and a direction it keeps
	uint8_t toSound, toFull, nmiOn, nmiWas;
	uint8_t quiet, late;             // blanks since the program last said that it runs
	uint8_t spare[6];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* data;             // what the program reads through its ports
	uint8_t* dots;                   // the characters', a byte each
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct TaitoGuardWiring wiring;
static struct TonesWiring tones;
static struct ArcStream fm[2], psg[2];

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void guardTo(uint64_t ticks) {
	if (hw.machine->guard == GUARDED) {
		taitoGuardRun(arcCycles(&board.guardClock, ticks));
	}
}

static void soundTo(uint64_t ticks) {
	if (hw.machine->tones) {
		tonesTo(ticks);
	} else {
		arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
	}
}

// --- The first Z80 ---

// What the program expects of a chip whose own program isn't known: a copy's, and that of the board whose guard was never read out
static uint8_t answer(void) {
	static const uint8_t copied[][2] = { { 0x01, 0x00 }, { 0x90, 0xD3 }, { 0xA6, 0xCD }, { 0x34, 0xB3 }, { 0x48, 0xFF } };
	static const uint8_t lost[][2] = { { 0x5F, 0xCA }, { 0x40, 0x00 }, { 0x41, 0x00 }, { 0x42, 0x00 }, { 0x07, 0x45 } };
	bool const copy = hw.machine->guard == COPY;
	if (!copy && board.asked == 2) {  // the way the stick points, or did last
		static const int8_t ways[16] = { -1, 2, 6, -1, 0, 1, 7, 0, 4, 3, 5, 4, -1, 2, 6, -1 };
		int8_t const way = ways[input(P1) >> 2 & 15];
		return board.facing = way < 0 ? board.facing : (uint8_t) way;
	}
	for (unsigned i = 0; i < 5; i++) {
		const uint8_t* const pair = copy ? copied[i] : lost[i];
		if (pair[0] == board.asked) {
			return pair[1];
		}
	}
	return board.asked;
}

static uint8_t guardRead(void) {
	guardTo(nowTicks());
	return hw.machine->guard == GUARDED ? taitoGuardRead() : answer();
}

static void guardWrite(uint8_t data) {
	guardTo(nowTicks());
	if (hw.machine->guard == GUARDED) {
		taitoGuardWrite(data);
	} else {
		board.asked = data;
	}
}

static uint8_t guardFlags(void) {
	guardTo(nowTicks());
	return hw.machine->guard != GUARDED ? 3 : (uint8_t) ((board.guard.toFull ? 0 : 1) | (board.guard.fromFull ? 2 : 0));
}

static void soundAsk(void) {  // its NMI is for a byte that waits, once it has said that it wants to be told
	bool const now = board.nmiOn && board.toFull;
	board.sound.nmi |= now && !board.nmiWas;
	board.nmiWas = now;
}

static uint8_t readOther(uint16_t at) {
	bool const second = hw.machine->tones, lost = hw.machine->guard == LOST;  // (those with the first sound have the guard elsewhere)
	switch (at) {
	case 0xF000: case 0xF001: case 0xF002: case 0xF003: return lost ? 0 : board.registers[at & 3];
	case 0xF061: return lost ? 0 : 0xFF;
	case 0xF062: return second ? 0 : guardRead();
	case 0xF080: case 0xF081: case 0xF082: case 0xF083: case 0xF084: return input(SWITCH_1 + (at & 7));
	case 0xF086: return lost ? 0 : input(P2);
	case 0xF087: return second ? 0 : guardFlags();
	case 0xF0A0: return second && !lost ? hw.data[(board.from[1] & 0x3F) << 8 | board.from[0]] : 0;
	case 0xF0A3:
		board.quiet = 0;
		return 0;
	case 0xF0C0: case 0xF0C1: case 0xF0C2: case 0xF0C3: case 0xF0C4: case 0xF0C5: return lost ? 0 : board.registers[SCROLL + (at & 7)];
	case 0xF0E0: return second ? guardRead() : 0;
	case 0xF0E1: return second ? guardFlags() : 0;
	default: return lost && at >= 0xF100 && at < 0xF100 + SPRITES ? board.sprites[at & 0x7F] : 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	bool const second = hw.machine->tones, lost = hw.machine->guard == LOST;
	switch (at) {
	case 0xF000: case 0xF001: case 0xF002: case 0xF003:
		board.registers[at & 3] = data;
		break;
	case 0xF060:
		soundTo(nowTicks());
		if (second) {
			tonesWrite(data);
		} else {
			board.toSound = data, board.toFull = 1;
			soundAsk();
		}
		break;
	case 0xF062:
		if (!second) {
			guardWrite(data);
		}
		break;
	case 0xF0A0: case 0xF0A1:
		board.from[at & 1] = data;
		break;
	case 0xF0A3:
		board.quiet = 0;
		break;
	case 0xF0C0: case 0xF0C1: case 0xF0C2: case 0xF0C3: case 0xF0C4: case 0xF0C5:
		board.registers[SCROLL + (at & 7)] = data;
		break;
	case 0xF0E0:
		if (second) {
			guardWrite(data);
		}
		break;
	default:
		if (at < 0xF100 || at >= 0xF100 + SPRITES) {
			break;
		}
		unsigned const n = at & 0x7F;
		if (lost || n < (second ? 0x40 : 0x60)) {
			board.sprites[n] = data;
		} else if (second && n >= 0x60) {
			board.sprites[n - 0x20] = data;
		}
	}
}

static uint8_t dataIn(uint16_t port) {
	return hw.data && !hw.machine->tones && port >= 0x4000 && port < 0x4000 + DATA ? hw.data[port - 0x4000] : 0;
}

static void nothingOut(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The second, with YM2203s ---

static void chipsTo(int64_t clock) {
	ym2203To(&board.opn[0], clock, &fm[0], &psg[0]);
	ym2203To(&board.opn[1], clock, &fm[1], &psg[1]);
}

static void chipPins(void) {  // (the second's isn't wired)
	board.sound.irq = ym2203Irq(&board.opn[0]);
	board.sound.event = ym2203Next(&board.opn[0]);
}

static uint8_t soundRead(uint16_t at) {
	if ((at & 0xFFFE) == 0x9000 || (at & 0xFFFE) == 0xA000) {
		int64_t const now = arcZ80Now();
		chipsTo(now);
		uint8_t const data = ym2203Read(&board.opn[at >> 13 & 1], at & 1, now);
		chipPins();
		return data;
	}
	if (at == 0xB000) {
		board.toFull = 0;
		soundAsk();
		return board.toSound;
	}
	return 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if ((at & 0xFFFE) == 0x9000 || (at & 0xFFFE) == 0xA000) {
		int64_t const now = arcZ80Now();
		chipsTo(now);
		ym2203Write(&board.opn[at >> 13 & 1], at & 1, data, now);
		chipPins();
	} else if (at == 0xB001 || at == 0xB002) {
		board.nmiOn = at & 1;
		soundAsk();
	}
}

static void soundEvent(int64_t now) {
	chipsTo(now);
	chipPins();
}

// --- The picture ---

static uint16_t picture[PICTURE][PICTURE];
static uint8_t over[PICTURE][PICTURE];   // what is in front there: UNDER_SOME only of the sprites that ask for it
enum { UNDER_SOME = 1, UNDER_ALL = 2, TAKEN = 4 };

static void layer(unsigned n, unsigned bank, bool solid, uint8_t mark) {
	const struct Machine* const m = hw.machine;
	bool const lost = m->guard == LOST, turnX = !lost && !(board.registers[SHOWN] & 1), turnY = !lost && !(board.registers[SHOWN] & 2);
	const uint8_t *const map = board.video + n * MAP, *const scroll = board.registers + SCROLL + 2 * n;
	uint16_t const color = (uint16_t) ((n + 1) * 0x100 | (lost ? 0 : board.registers[CHOICE] & 0xF0));
	unsigned const from = turnX ? 249 - m->shifts[n] + scroll[0] : m->shifts[n] + scroll[0];
	for (unsigned y = m->top; y < (unsigned) m->top + m->height; y++) {
		unsigned const row = ((turnY ? 255 - y : y) + scroll[1]) & 255;
		const uint8_t* const codes = map + (row >> 3) * 32;
		uint8_t line[256];
		for (unsigned column = 0; column < 32; column++) {
			memcpy(line + column * 8, hw.dots + ((bank * 0x100 + codes[column]) * 8 + (row & 7)) * 8, 8);
		}
		for (unsigned x = m->left; x < (unsigned) m->left + m->width; x++) {
			uint8_t const dot = line[(turnX ? from - x : from + x) & 255];
			if (dot || solid) {
				picture[y][x] = color | dot;
				over[y][x] |= mark;
			}
		}
	}
}

static void sprites(void) {  // the first in the list is in front, and keeps the others out even where a character covers it
	const struct Machine* const m = hw.machine;
	bool const lost = m->guard == LOST, turnX = !lost && !(board.registers[SHOWN] & 1), turnY = !lost && !(board.registers[SHOWN] & 2);
	for (unsigned i = 0; i < (lost ? SPRITES : 0x60); i += 4) {
		const uint8_t* const s = board.sprites + i;
		unsigned const look = s[2], tall = look >> 3 & 1, number = s[3] | (look & 4) << 6;
		int const lines = tall ? 32 : 16;
		bool const flipX = (look & 1) ^ turnX, flipY = (look >> 1 & 1) ^ turnY;
		int const x = (turnX ? 256 - s[0] + m->spriteX[1] : s[0] + m->spriteX[0]) & 255, y = turnY ? s[1] - 1 : 255 - lines - s[1];
		uint16_t const color = (uint16_t) (look & (lost ? 0xF0 : 0x70));
		uint8_t const under = lost || !(look & 0x80) ? UNDER_ALL : UNDER_ALL | UNDER_SOME;
		for (int j = 0; j < lines; j++) {
			if (y + j < m->top || y + j >= m->top + m->height) {
				continue;
			}
			unsigned const row = (unsigned) (flipY ? 15 - (j & 15) : j & 15), code = number ^ (tall && !flipY) ^ (unsigned) (j >> 4);
			const uint8_t* const dots = hw.dots + (code * 4 + (row >> 3) * 2) * DOTS + (row & 7) * 8;
			for (int k = 0; k < 16 && x + k < PICTURE; k++) {
				unsigned const n = (unsigned) (flipX ? 15 - k : k);
				uint8_t const dot = dots[(n >> 3) * DOTS + (n & 7)];
				uint8_t* const mark = &over[y + j][x + k];
				if (dot && !(*mark & TAKEN)) {
					picture[y + j][x + k] = *mark & under ? picture[y + j][x + k] : color | dot;
					*mark |= TAKEN;
				}
			}
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	const struct Machine* const m = hw.machine;
	const uint8_t* const r = board.registers;
	memset(over, 0, sizeof(over));
	if (m->guard == LOST) {
		layer(2, 5, true, 0);
		layer(1, r[LOOK] & 8 ? 4 : 0, false, 0);
		layer(0, 0, false, UNDER_ALL);
		sprites();
	} else {
		uint16_t const none = (uint16_t) (0x300 | (r[CHOICE] & 0xF0));
		for (unsigned y = m->top; y < (unsigned) m->top + m->height; y++) {
			for (unsigned x = m->left; x < (unsigned) m->left + m->width; x++) {
				picture[y][x] = none;
			}
		}
		if (r[SHOWN] & 0x40) {
			layer(2, r[CHOICE] & 8 ? 5 : 1, true, 0);
		}
		if (r[SHOWN] & 0x20) {
			layer(1, r[LOOK] & 4 ? 1 : 0, false, r[CHOICE] & 2 ? UNDER_SOME : UNDER_ALL);
		}
		if (r[SHOWN] & 0x10) {
			layer(0, r[LOOK] & 2 ? 4 : 0, false, UNDER_ALL);
		}
		if (r[SHOWN] & 0x80) {
			sprites();
		}
	}
	uint32_t colors[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		uint8_t const low = board.colors[2 * i], high = board.colors[2 * i + 1];
		colors[i] = (high & 15u) * 0x110000 | (low >> 4) * 0x1100u | (low & 15u) * 0x11;
	}
	for (unsigned y = 0; y < m->height; y++) {
		for (unsigned x = 0; x < m->width; x++) {
			arcPicture[y * m->width + x] = colors[picture[m->top + y][m->left + x]];
		}
	}
}

// --- The board ---

static void clocksSet(void) {
	arcClockSet(&board.clock, hw.machine->hertz, BASE_HERTZ);
	arcClockSet(&board.soundClock, SOUND_HERTZ, BASE_HERTZ);
	arcClockSet(&board.guardClock, GUARD_HERTZ, BASE_HERTZ);
}

static void stateLoaded(void) {
	uint64_t const rests[3] = { board.clock.rest, board.soundClock.rest, board.guardClock.rest };
	clocksSet();
	board.clock.rest = rests[0] % BASE_HERTZ, board.soundClock.rest = rests[1] % BASE_HERTZ, board.guardClock.rest = rests[2] % BASE_HERTZ;
	arcZ80Loaded(&board.cpu);
	board.toFull &= 1, board.nmiOn &= 1, board.nmiWas &= 1, board.facing &= 7, board.late &= 1;
	if (hw.machine->tones) {
		tonesLoaded();
	} else {
		arcZ80Loaded(&board.sound);
		for (unsigned i = 0; i < 2; i++) {
			ym2203Loaded(&board.opn[i]);
			arcStreamLoaded(&fm[i]);
			arcStreamLoaded(&psg[i]);
		}
		chipPins();
	}
	if (hw.machine->guard == GUARDED) {
		taitoGuardLoaded();
	}
}

// A character's dots from four parts of a ROM, each with a bit of them; order: which part has which, from the highest
static void characterDots(uint8_t* to, const struct ArcMemory* from, const uint8_t order[4]) {
	size_t const part = from->size / 4;
	for (size_t i = 0; i < part; i++) {
		for (unsigned x = 0; x < 8; x++) {
			unsigned dot = 0;
			for (unsigned p = 0; p < 4; p++) {
				dot = dot << 1 | (from->data[order[p] * part + i] >> x & 1);
			}
			to[i * 8 + x] = (uint8_t) dot;
		}
	}
}

static bool load(char* problem, size_t size) {
	static const struct TonesWiring wired = {
		.places = {
			{ 0x8000, 2, TONES_PSG, 0 }, { 0x8002, 2, TONES_PSG, 1 }, { 0x8010, 14, TONES_OKI, 0 }, { 0x8020, 1, TONES_BOTH, 0 },
			{ 0xC000, 1, TONES_LATCH, 0 }, { 0xC001, 1, TONES_NMI_ON, 0 }, { 0xC002, 1, TONES_NMI_OFF, 0 },
		},
		.programEnd = 0x3FFF, .ram = 0x4000, .psgs = 2, .blanks = true,
	};
	const struct ArcSet* const set = arcGame.set;
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, set->machine) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	bool const lost = m && m->guard == LOST;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const data = arcMemory("data");
	const struct ArcMemory *const tiles = arcMemory(lost ? "gfx1" : "gfx"), *const more = lost ? arcMemory("gfx2") : NULL;
	const struct ArcMemory* const guard = m && m->guard == GUARDED ? arcMemory("bmcu:mcu") : NULL;
	if (!m || !program || program->size < 0xE000 || !sound || sound->size < 0x10000 || !tiles || tiles->size != (lost ? 0x8000 : 0x10000)
			|| (lost ? !more || more->size != 0x8000 : !data || data->size < DATA) || (m->guard == GUARDED && (!guard || guard->size < 0x800))) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	static const char* const tags[2][PORTS] = { { "DSW1", "DSW2", "DSW3", "SYSTEM", "P1", "P2" }, { "DSW1", "DSW2", "DSW3", "IN0", "IN1", "IN2" } };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[lost][i]);
	}
	hw.data = data ? data->data : NULL;
	hw.dots = malloc(CHARACTERS * DOTS);
	if (!hw.dots) {
		snprintf(problem, size, "Out of memory");
		return false;
	}
	static const uint8_t orders[2][4] = { { 1, 0, 3, 2 }, { 0, 1, 2, 3 } };
	characterDots(hw.dots, tiles, orders[lost]);
	if (lost) {
		characterDots(hw.dots + CHARACTERS / 2 * DOTS, more, orders[1]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = dataIn, bus.out = nothingOut, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0xDFFF, program->data, NULL);
	arcZ80Map(&bus, 0xE000, 0xE7FF, board.ram, board.ram);
	arcZ80Map(&bus, 0xE800, 0xEFFF, board.colors, board.colors);
	arcZ80Map(&bus, 0xF400, 0xFFFF, board.video, board.video);
	if (m->tones) {
		tones = wired;
		tones.yamaha = tones.portLoud = !lost, tones.psgLoud = lost ? 0.15 : 0.20;
		tonesWire(&board.tones, &tones, sound->data, BASE_HERTZ);
	} else {
		memset(&soundBus, 0, sizeof(soundBus));
		soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.event = soundEvent;
		arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound->data, NULL);
		arcZ80Map(&soundBus, 0x8000, 0x87FF, board.soundRam, board.soundRam);
		arcZ80Map(&soundBus, 0xE000, 0xEFFF, sound->data + 0xE000, NULL);
		for (unsigned i = 0; i < 2; i++) {
			arcStreamPart(&fm[i]);
			arcStreamPart(&psg[i]);
		}
	}
	if (m->guard == GUARDED) {
		wiring = (struct TaitoGuardWiring) { .program = guard->data };
		taitoGuardWire(&board.guard, &wiring);
	}

	arcOutput.width = m->width, arcOutput.height = m->height;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = m->tones ? TONES_RATE : SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.video, sizeof(board.video), 0xF400 };
	arcWatched[2] = (struct ArcWork) { board.colors, sizeof(board.colors), 0xE800 };
	arcWatched[3] = (struct ArcWork) { board.sprites, sizeof(board.sprites), 0xF100 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	free(hw.dots);
	memset(&hw, 0, sizeof(hw));
}

// Its reset button's part: the watchdog's too
static void reset(void) {
	arcZ80Reset(&board.cpu);
	board.cpu.irq = 0, board.quiet = 0, board.asked = 0, board.facing = 0;
	if (hw.machine->tones) {
		tonesPower();
	} else {
		arcZ80Reset(&board.sound);
		for (unsigned i = 0; i < 2; i++) {
			ym2203Reset(&board.opn[i]);
		}
		board.nmiOn = 0;
		soundAsk();
		chipPins();
	}
	if (hw.machine->guard == GUARDED) {
		taitoGuardPower();
	}
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	for (unsigned i = 0; i < 2; i++) {
		ym2203Power(&board.opn[i]);
		arcStreamSet(&fm[i], (double) SOUND_HERTZ / YM2203_FM, SOUND_RATE, 0.40);
		arcStreamSet(&psg[i], SOUND_RATE, SOUND_RATE, 0.15);
	}
	if (hw.machine->guard != LOST) {
		memset(board.video, 0xFF, sizeof(board.video));
	}
	reset();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	const struct Machine* const m = hw.machine;
	if (!board.late) {
		if (m->guard != LOST && ++board.quiet >= WATCHDOG) {
			reset();
		}
		board.cpu.irq = 1;
		if (m->tones) {
			tonesAsk();
		}
	}
	board.late = 0;
	board.cpu.vector = board.sound.vector = 0xFF;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	guardTo(TICKS_FRAME);
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (m->tones) {
		arcSoundFinish(sums, tonesFrame(TICKS_FRAME, sums));
	} else {
		soundTo(TICKS_FRAME);
		chipsTo(arcCycles(&board.soundClock, TICKS_FRAME));
		unsigned const n = psg[0].count - 1;
		memset(sums, 0, 2 * n * sizeof(sums[0]));
		for (unsigned i = 0; i < 2; i++) {
			arcStreamMix(&fm[i], sums, n);
			arcStreamMix(&psg[i], sums, n);
		}
		arcSoundFinish(sums, n);
	}
	show();
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const sound = arcClockFrame(&board.soundClock, TICKS_FRAME), guard = arcClockFrame(&board.guardClock, TICKS_FRAME);
	if (!m->tones) {
		arcZ80Frame(&board.sound, sound);
		ym2203Frame(&board.opn[0], sound);
		ym2203Frame(&board.opn[1], sound);
	}
	if (m->guard == GUARDED) {
		board.guard.cpu.clock -= guard;
	}
}

static void mode(void) {
}

const struct ArcBoard lkageBoard = { "Taito's boards of 1984 and 1985 with three maps", load, unload, power, frame, mode };

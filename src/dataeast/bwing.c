/* Copyright (c) Acho A. Tang, Alex W. Jackson
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/bwing.cpp (BSD-3-Clause). */

// A board of 1984: two 6809s that share a memory, and Data East's CPU16 for the sound. It has two maps of 64 by 64 large tiles, whose dots the
// program writes into RAM, sprites that go behind the front one or not, and letters over all of it.

#include "bwing.h"

#include <stdio.h>
#include <string.h>

#include "../cpu6502.h"
#include "../cpu6809.h"
#include "../dac.h"
#include "../psg.h"
#include "../tiles.h"
#include "../slices.h"

enum {
	BASE = 12000000, DOTS_HERTZ = BASE / 2, TICKS_LINE = 768, LINES = 272, TICKS_FRAME = TICKS_LINE * LINES, BLANK = TICKS_LINE * (LINES - 240),
	CPU_HERTZ = BASE / 8, WIDTH = 256, TOP = 8, HEIGHT = 240, CYCLES_SAMPLE = 32, SOUND_RATE = CPU_HERTZ / CYCLES_SAMPLE,
	NMI_CYCLES = CPU_HERTZ / 1000,
	PICTURES = 0x6000, PLANE = 0x2000, TILES = 256, TILE = 16, SPRITE_BYTES = 0x200, HUES = 0x40, LETTERS = 0x400, MAP = 0x1000,
};
enum Port { DSW0, DSW1, IN0, IN1, IN2, IN3, PORTS };
enum { NO_BACK = 1, NO_FRONT = 2, TURNED = 0x20 };       // of the last register

static struct {
	struct Arc6809 main, sub;
	struct Arc6502 sound;
	struct ArcClock clock, soundClock, stepClock;
	struct Psg psg[2];
	struct ArcDac dac;
	uint8_t shared[0x800], ram[0x800], letters[LETTERS], more[0x400], sprites[SPRITE_BYTES], subRam[0x800], soundRam[0x200];
	uint8_t pictures[PICTURES], maps[2][MAP];            // the front map, and the back one
	uint8_t hueRam[2][HUES];
	uint32_t hues[HUES];
	uint8_t registers[8], latch, noNmi;
	uint8_t coins, tilt, begun;
	uint8_t spare[3];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles letters, sprites;
} hw;
static struct Arc6809Bus bus, subBus;
static struct Arc6502Bus soundBus;
static struct PsgWiring wiring;
static struct ArcStream notes[2], spoken;
static uint8_t tiles[TILES][TILE * TILE];                // out of the RAM: the front's, then the back's
static bool stale[TILES];

// --- The sound ---

static void soundTo(uint64_t ticks) {
	arc6502Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static uint8_t soundRead(uint16_t a) {
	return a == 0xA000 ? board.latch : 0;
}

static void psgPut(unsigned n, uint8_t data) {
	psgTo(&board.psg[n], &wiring, arcCycles(&board.stepClock, arcTicks(&board.soundClock, board.sound.clock)), &notes[n]);
	psgWrite(&board.psg[n], &wiring, data);
}

static void soundWrite(uint16_t a, uint8_t data) {
	switch (a) {
	case 0x0200:
		arcDacTo(&board.dac, CYCLES_SAMPLE, board.sound.clock, &spoken);
		arcDacWrite(&board.dac, data);
		break;
	case 0x2000: case 0x6000: psgPut(a >> 14, data); break;
	case 0x4000: case 0x8000: psgAddress(&board.psg[a >> 15], data); break;
	case 0xD000: board.noNmi = data >> 7; break;
	default: break;                                      // (1000: the NMI is seen to)
	}
}

static uint8_t soundIn(unsigned port) {
	return !port && arcTicks(&board.soundClock, board.sound.clock) < BLANK ? 0xFF : 0;
}

static void soundOut(unsigned port, uint8_t data) {      // (to a chip that nobody knows anything of)
	(void) port, (void) data;
}

static void soundEvent(int64_t now) {
	(void) now;
	board.sound.cpu.nmi = board.sound.cpu.nmi || !board.noNmi;
	board.sound.event += NMI_CYCLES;
}

static void soundTaken(void) {
	board.sound.cpu.irq = 0;
}

// --- The 6809s ---

static void windowMap(void) {
	unsigned const which = board.registers[7] >> 6;
	if (!which) {
		arc6809Map(&bus, 0x2000, 0x2FFF, board.maps[0], board.maps[0]);
		arc6809Map(&bus, 0x3000, 0x3FFF, board.maps[1], board.maps[1]);
	} else {
		arc6809Map(&bus, 0x2000, 0x3FFF, board.pictures + (which - 1) * PLANE, NULL);
	}
}

static uint8_t mainRead(uint16_t a) {
	if (a >= 0x1A00 && a < 0x1A80) {
		return board.hueRam[a >> 6 & 1][a & 63];
	} else if (a >= 0x1B00 && a < 0x1B05) {
		uint8_t const data = (uint8_t) *hw.port[a & 7];
		int64_t const cycle = board.main.clock + 4;  // (it reads the blank bit in the fifth cycle of its LDA)
		bool const blank = !isOver(&board.clock, cycle + 1, BLANK, DOTS_HERTZ) || isThere(&board.clock, cycle, TICKS_FRAME, DOTS_HERTZ);
		return (a & 7) == IN2 ? (uint8_t) ((data & 0x7F) | (blank ? 0x80 : 0)) : data;
	}
	return 0;
}

static void control(unsigned which, uint8_t data) {
	switch (which) {
	case 0: board.sub.irq = 1; break;
	case 1: board.main.irq = 0; break;
	case 2: board.main.firq = 0; break;
	case 5:
		if (data == 0x80) {
			arc6809Nmi(&board.sub);
		} else {
			soundTo(arcTicks(&board.clock, board.main.clock));
			board.latch = data, board.sound.cpu.irq = 1;
		}
		break;
	default: break;                                      // (3: the NMI is seen to; 4: which half of the sprites' memory is shown)
	}
}

static void hueWrite(unsigned n, uint8_t data) {
	board.hueRam[0][n] = data & 0x77, board.hueRam[1][n] = board.registers[6] & 7;
	uint32_t const red = ~data & 7, green = ~data >> 4 & 7, blue = ~board.registers[6] & 7;
	board.hues[n] = (red << 5 | red << 2 | red >> 1) << 16 | (green << 5 | green << 2 | green >> 1) << 8 | (blue << 5 | blue << 2 | blue >> 1);
}

static void mainWrite(uint16_t a, uint8_t data) {
	if (a >= 0x2000 && a < 0x4000) {
		unsigned const at = a & 0x1FFF;
		board.pictures[((board.registers[7] >> 6) - 1) * PLANE + at] = data;
		stale[at >> 5] = true;
	} else if (a >= 0x1A00 && a < 0x1A40) {
		hueWrite(a & 63, data);
	} else if (a >= 0x1B00 && a < 0x1B08) {
		board.registers[a & 7] = data;
		if ((a & 7) == 7) {
			windowMap();
		}
	} else if (a >= 0x1C00 && a < 0x1C08) {
		control(a & 7, data);
	}
}

static uint8_t subRead(uint16_t a) {
	(void) a;
	return 0;
}

static void subWrite(uint16_t a, uint8_t data) {
	(void) data;
	if (a == 0x1800) {
		board.main.irq = 1;
	} else if (a == 0x1802) {
		board.sub.irq = 0;
	}
}

// --- The picture: as it is with the cabinet's own player, and at the end all of it is turned for the other ---

static uint8_t dots[HEIGHT][WIDTH], level[HEIGHT][WIDTH];
enum { IN_FRONT = 1, LETTER = 2, TAKEN = 4 };

static void tilesMake(void) {
	for (unsigned i = 0; i < TILES; i++) {
		if (!stale[i]) {
			continue;
		}
		stale[i] = false;
		const uint8_t* const from = board.pictures + i * 32;
		for (unsigned at = 0; at < TILE * TILE; at++) {
			unsigned const x = at & 15, byte = (at >> 4) + (x & 8) * 2, bit = x & 7;
			tiles[i][at] = (uint8_t) ((from[2 * PLANE + byte] >> bit & 1) << 2 | (from[PLANE + byte] >> bit & 1) << 1 | (from[byte] >> bit & 1));
		}
	}
}

// A line of one of the maps, which are upside down
static void mapLine(unsigned y, bool front, unsigned scrollX, unsigned scrollY) {
	unsigned const row = 255 - (y + TOP) + scrollY, colors = front ? 0x10 : 0x30;
	for (unsigned x = 0; x < WIDTH;) {
		unsigned const across = x + scrollX, column = across >> 4;
		unsigned const at = (row >> 4 & 15) | (column & 15) << 4 | (row & 0x300) | (column & 0x30) << 6;
		uint8_t const what = board.maps[!front][at];
		const uint8_t* const from = tiles[(front ? 0 : 128) + (what & 127)] + (row & 15) * TILE;
		for (unsigned dot = across & 15; dot < TILE && x < WIDTH; dot++, x++) {
			if (!front || from[dot]) {
				dots[y][x] = (uint8_t) (colors + (what >> 7) * 8 + from[dot]), level[y][x] = front;
			}
		}
	}
}

static void lettersLine(unsigned y) {
	unsigned const row = 255 - (y + TOP);
	for (unsigned x = 0; x < WIDTH; x++) {
		uint8_t const dot = hw.letters.dots[(board.letters[(x >> 3) * 32 + (row >> 3)] % hw.letters.count) * 64 + (row & 7) * 8 + (x & 7)];
		if (dot) {
			dots[y][x] = dot, level[y][x] |= LETTER;
		}
	}
}

static void spritesDraw(bool turned) {
	for (int i = SPRITE_BYTES - 4; i >= 0; i -= 4) {
		const uint8_t* const s = board.sprites + i;
		uint8_t const how = s[0];
		if (!(how & 1)) {
			continue;
		}
		bool const high = how & 0x10, front = how & 8;
		int const left = s[3] - (how << 2 & 0x100), top = s[2] - (how << 1 & 0x100) - (high && turned ? TILE : 0) - TOP, lines = high ? 2 * TILE : TILE;
		const uint8_t* const from = hw.sprites.dots + ((s[1] | (how << 3 & 0x100u)) % hw.sprites.count) * TILE * TILE;
		uint8_t const hidden = front ? LETTER | TAKEN : LETTER | TAKEN | IN_FRONT;
		for (int line = 0; line < lines; line++) {
			int const y = top + line, down = line * TILE / lines;
			if (y < 0 || y >= HEIGHT) {
				continue;
			}
			const uint8_t* const row = from + (how & 2 ? down : TILE - 1 - down) * TILE;
			for (int dot = 0; dot < TILE; dot++) {
				int const x = left + dot;
				uint8_t const data = row[how & 4 ? TILE - 1 - dot : dot];
				if (x >= 0 && x < WIDTH && data) {
					dots[y][x] = level[y][x] & hidden ? dots[y][x] : (uint8_t) (0x20 + (front ? 8 : 0) + data);
					level[y][x] |= TAKEN;
				}
			}
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	const uint8_t* const r = board.registers;
	bool const turned = r[7] & TURNED;
	unsigned const shift = turned ? 0x3F8 : 8;
	tilesMake();
	for (unsigned y = 0; y < HEIGHT; y++) {
		memset(level[y], 0, WIDTH);
		if (r[7] & NO_BACK) {
			memset(dots[y], 0x30, WIDTH);
		} else {
			mapLine(y, false, (r[1] << 2 & 0x300) + r[2] + shift, (r[1] << 4 & 0x300) + r[3]);
		}
		if (!(r[7] & NO_FRONT)) {
			mapLine(y, true, (r[1] << 6 & 0x300) + r[4] + shift, (r[1] << 8 & 0x300) + r[5]);
		}
		lettersLine(y);
	}
	spritesDraw(turned);
	const uint8_t* from = turned ? &dots[HEIGHT - 1][WIDTH - 1] : &dots[0][0];
	for (unsigned i = 0; i < HEIGHT * WIDTH; i++, from += turned ? -1 : 1) {
		arcPicture[i] = board.hues[*from & (HUES - 1)];
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100;
	board.soundClock.hertz = CPU_HERTZ, board.stepClock.hertz = CPU_HERTZ / PSG_CLOCKS;
	board.clock.base = board.soundClock.base = board.stepClock.base = BASE;
}

static void stateLoaded(void) {
	arc6809Loaded(&board.main);
	arc6809Loaded(&board.sub);
	arc6502Loaded(&board.sound);
	board.sound.event = board.sound.event < 0 || board.sound.event > 100000 ? 0 : board.sound.event;
	clocksSet();
	board.clock.rest %= BASE, board.soundClock.rest %= BASE, board.stepClock.rest %= BASE;
	for (unsigned n = 0; n < 2; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	arcDacLoaded(&board.dac, CYCLES_SAMPLE);
	arcStreamLoaded(&spoken);
	windowMap();
	memset(stale, 1, sizeof(stale));
}

static void unload(void) {
	arcTilesFree(&hw.letters);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	const struct ArcMemory *const chars = arcMemory("chars"), *const sprites = arcMemory("sprites");
	if (!chars || !sprites || chars->size < 0x1000 || sprites->size < 0xC000) {
		return false;
	}
	uint32_t const half = (uint32_t) chars->size / 2, third = (uint32_t) sprites->size / 3;
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 2, .count = half / 8, .step = 64, .plane = { 0, half * 8 } };
	struct ArcLayout s = { .width = TILE, .height = TILE, .planes = 3, .count = third / 32, .step = 256, .plane = { 2 * third * 8, third * 8, 0 } };
	for (unsigned i = 0; i < TILE; i++) {
		if (i < 8) {
			l.x[i] = 7 - i, l.y[i] = i * 8;
		}
		s.x[i] = i < 8 ? 7 - i : 128 + 15 - i, s.y[i] = i * 8;
	}
	return arcTilesLoad(&hw.letters, chars, &l) && arcTilesLoad(&hw.sprites, sprites, &s);
}

static void busesMake(const uint8_t* program, const uint8_t* sub, const uint8_t* sound) {
	memset(&bus, 0, sizeof(bus));
	memset(&subBus, 0, sizeof(subBus));
	memset(&soundBus, 0, sizeof(soundBus));
	bus.readOther = mainRead, bus.writeOther = mainWrite, subBus.readOther = subRead, subBus.writeOther = subWrite;
	arc6809Map(&bus, 0x0000, 0x07FF, board.shared, board.shared);
	arc6809Map(&bus, 0x0800, 0x0FFF, board.ram, board.ram);
	arc6809Map(&bus, 0x1000, 0x13FF, board.letters, board.letters);
	arc6809Map(&bus, 0x1400, 0x17FF, board.more, board.more);
	arc6809Map(&bus, 0x1800, 0x19FF, board.sprites, board.sprites);
	arc6809Map(&bus, 0x4000, 0xFFFF, program + 0x4000, NULL);
	windowMap();
	arc6809Map(&subBus, 0x0000, 0x07FF, board.shared, board.shared);
	arc6809Map(&subBus, 0x0800, 0x0FFF, board.subRam, board.subRam);
	arc6809Map(&subBus, 0xA000, 0xFFFF, sub + 0xA000, NULL);
	soundBus.kind = ARC_DECO_CPU16;
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut;
	soundBus.event = soundEvent, soundBus.acknowledge = soundTaken;
	arc6502Map(&soundBus, 0x0000, 0x01FF, board.soundRam, board.soundRam);
	arc6502Map(&soundBus, 0xE000, 0xFFFF, sound, NULL);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW0", "DSW1", "IN0", "IN1", "IN2", "IN3" };
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sub = arcMemory("subcpu");
	struct ArcMemory* const sound = arcMemory("audiocpu");
	if (strcmp(arcGame.set->machine, "bwing") || !program || program->size < 0x10000 || !sub || sub->size < 0x10000 || !sound || sound->size < 0x2000 || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < 0x2000; i++) {              // (that program's bytes have their halves the other way round)
		sound->data[i] = (uint8_t) (sound->data[i] >> 4 | sound->data[i] << 4);
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	busesMake(program->data, sub->data, sound->data);
	wiring = (struct PsgWiring) { .steps = CYCLES_SAMPLE / PSG_CLOCKS };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.shared, sizeof(board.shared), 0 };
	arcWatched[1] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x800 };
	arcWatched[2] = (struct ArcWork) { board.letters, sizeof(board.letters), 0x1000 };
	arcWatched[3] = (struct ArcWork) { board.sprites, sizeof(board.sprites), 0x1800 };
	arcWatched[4] = (struct ArcWork) { board.maps[0], MAP, 0 };
	arcWatched[5] = (struct ArcWork) { board.maps[1], MAP, 0 };
	arcWatched[6] = (struct ArcWork) { board.pictures, PICTURES, 0 };
	arcWatched[7] = (struct ArcWork) { board.hueRam[0], HUES, 0x1A00 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	arcStreamPart(&spoken);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	windowMap();
	arc6809Power(&board.main, &bus);
	arc6809Power(&board.sub, &subBus);
	arc6502Power(&board.sound, &soundBus);
	board.sound.event = NMI_CYCLES;
	for (unsigned n = 0; n < 2; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], SOUND_RATE, SOUND_RATE, 0.5 * 0.5);
	}
	arcDacPower(&board.dac);
	arcStreamSet(&spoken, SOUND_RATE, SOUND_RATE, 0.1);
	memset(stale, 1, sizeof(stale));
}

static void buttonsLook(void) {
	uint8_t const coins = *hw.port[IN2] & 3, tilt = *hw.port[IN3] & 1;
	if (board.begun && board.coins & ~coins) {
		arc6809Nmi(&board.main);
	}
	if (board.begun && tilt != board.tilt) {
		board.main.firq = tilt;
	}
	board.coins = coins, board.tilt = tilt, board.begun = 1;
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	buttonsLook();
	for (unsigned line = 1; line <= LINES; line++) {
		int64_t const end = cyclesBefore(&board.clock, line * TICKS_LINE, DOTS_HERTZ);
		arc6809Run(&board.main, &bus, end);
		arc6809Run(&board.sub, &subBus, end);
	}
	soundTo(TICKS_FRAME);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcDacTo(&board.dac, CYCLES_SAMPLE, arcCycles(&board.soundClock, TICKS_FRAME), &spoken);
	unsigned n = spoken.count;
	for (unsigned i = 0; i < 2; i++) {
		psgTo(&board.psg[i], &wiring, arcCycles(&board.stepClock, TICKS_FRAME), &notes[i]);
		n = n < notes[i].count ? n : notes[i].count;
	}
	memset(sums, 0, 2 * --n * sizeof(sums[0]));
	arcStreamMix(&notes[0], sums, n);
	arcStreamMix(&notes[1], sums, n);
	arcStreamMix(&spoken, sums, n);
	arcSoundFinish(sums, n);
	int64_t const cycles = arcClockFrame(&board.clock, TICKS_FRAME), sound = arcClockFrame(&board.soundClock, TICKS_FRAME);
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	board.main.clock -= cycles, board.sub.clock -= cycles;
	arc6502Frame(&board.sound, sound);
	arcDacFrame(&board.dac, sound);
	psgFrame(&board.psg[0], steps);
	psgFrame(&board.psg[1], steps);
}

static void mode(void) {
}

const struct ArcBoard bwingBoard = { "Data East's board of 1984 with two 6809s", load, unload, power, frame, mode };

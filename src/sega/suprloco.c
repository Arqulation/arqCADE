/* Copyright (c) Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/suprloco.cpp (BSD-3-Clause). */

// Sega's board of 1982 for its railway game (834-5137), between VIC Dual and System 1: an encrypted Z80, a map of characters whose every row scrolls by
// itself, and objects of any size that are read from ROM until a dot says that a row is over. A second Z80 plays two SN76489As.

#include "suprloco.h"
#include "../ppi.h"
#include "../sn.h"
#include "../tiles.h"
#include "segacrpt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 12000000, CPU_HERTZ = 4000000, TICKS_FRAME = BASE_HERTZ / 60, CALLS = 4,  // (the frame's rate is MAME's guess)
	SPAN = 256, SIDE = 8, WIDTH = SPAN - 2 * SIDE, HEIGHT = 224, ROWS = HEIGHT / 8, MIX_HERTZ = 62500,
	OBJECTS = 0x20, OBJECT = 16, MAP = 0x800, SCROLL = 0x7E0, RAM = 0x800, CODE = 0x8000, OBJECT_ROM = 0x8000, COLORS = 0x300, CODES = 0x400,
};
enum { TURNED = 0x80, PURPLE = 0x20 };  // of the 8255's port B
enum Port { SYSTEM, P1, P2, DSW1, DSW2, PORTS };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, noiseClock[2];
	struct Sn noise[2];
	struct ArcPpi ppi;
	uint8_t ram[RAM], map[MAP], objects[OBJECTS * OBJECT], soundRam[RAM];
	uint8_t control, soundLine;
	uint8_t calls;                         // how many of a frame's interrupts the sound's Z80 has had
	uint8_t late;
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* objects;
	uint8_t* opcodes;
	struct ArcTiles characters;
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream noises[2];

static uint64_t now(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The sound ---

static void noisesTo(uint64_t ticks) {
	for (unsigned n = 0; n < 2; n++) {
		snTo(&board.noise[n], n ? 2 : 4, arcCycles(&board.noiseClock[n], ticks), &noises[n]);
	}
}

// Its Z80 is called 240 times a second.
static void soundTo(uint64_t ticks) {
	while (board.calls < CALLS && ticks >= board.calls * (uint64_t) (TICKS_FRAME / CALLS)) {
		arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, board.calls * (uint64_t) (TICKS_FRAME / CALLS)));
		board.calls++, board.sound.irq = 1;
	}
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void soundCalled(void) {
	bool const line = !(arcPpiPins(&board.ppi, 2, 0xFF) & 0x80);
	board.sound.nmi |= line && !board.soundLine, board.soundLine = line;
}

static uint8_t soundRead(uint16_t at) {
	if (at != 0xE000) {
		return 0;
	}
	arcPpiTaken(&board.ppi, 0);
	soundCalled();
	return arcPpiPins(&board.ppi, 0, 0xFF);
}

static void soundWrite(uint16_t at, uint8_t data) {
	if ((at & 0xFFFC) == 0xA000 || (at & 0xFFFC) == 0xC000) {
		noisesTo(arcTicks(&board.soundClock, arcZ80Now()));
		snWrite(&board.noise[at < 0xC000 ? 0 : 1], data);
	}
}

static uint8_t nothing(uint16_t port) {
	(void) port;
	return 0;
}

static void nowhere(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

static void soundAcknowledge(void) {
	board.sound.irq = 0;
}

// --- The main bus ---

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0xC800: return (uint8_t) *hw.port[SYSTEM];
	case 0xD000: return (uint8_t) *hw.port[P1];
	case 0xD800: return (uint8_t) *hw.port[P2];
	case 0xE000: return (uint8_t) *hw.port[DSW1];
	case 0xE001: return (uint8_t) *hw.port[DSW2];
	case 0xE800: case 0xE801: case 0xE802: case 0xE803:
		soundTo(now());
		return arcPpiRead(&board.ppi, at & 3, at == 0xE802 ? 0xFF : 0);
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if ((at & 0xFFFC) == 0xE800) {
		soundTo(now());
		arcPpiWrite(&board.ppi, at & 3, data);
		soundCalled();
		board.control = arcPpiPins(&board.ppi, 1, 0);
	}
}

// --- The picture ---

static void characters(struct ArcCanvas* canvas, bool front) {
	bool const turned = board.control & TURNED;
	for (int row = 0; row < ROWS; row++) {
		unsigned const from = (unsigned) (board.map[SCROLL + row] + (turned ? SIDE : -SIDE)) & (SPAN - 1);
		unsigned column = from >> 3;
		for (int x = -(int) (from & 7); x < SPAN; x += 8, column++) {
			const uint8_t* const cell = board.map + (row * 32 + (int) (column & 31)) * 2;
			if ((cell[1] >> 5 & 1) == front) {
				uint16_t pens[16];
				for (unsigned i = 0; i < 16; i++) {
					pens[i] = (uint16_t) ((cell[1] >> 2 & 7) * 16 + i);
				}
				arcDraw(canvas, &hw.characters, cell[0] | (cell[1] & 3u) << 8, pens, turned, turned, turned ? SPAN - 8 - x : x, turned ? HEIGHT - 8 - row * 8 : row * 8);
			}
		}
	}
}

static void object(struct ArcCanvas* canvas, const uint8_t* o) {
	bool const turned = board.control & TURNED;
	unsigned const color = 0x100u + (o[3] & 3) * 16 + (board.control & PURPLE ? 0x100 : 0);
	unsigned at = o[6] | (unsigned) o[7] << 8;
	unsigned const skip = o[4] | (unsigned) o[5] << 8;
	for (int row = 0; row < o[1] - o[0]; row++) {
		int const y = turned ? SPAN - 1 - o[1] + row : o[0] + 1 + row;
		at = (at + skip) & 0xFFFF;
		bool const back = at & 0x8000;     // (an address with its highest bit set goes backwards)
		unsigned from = at;
		for (int x = o[2]; x < SPAN; x += 2, from += back ? ~0u : 1u) {
			uint8_t const pair = hw.objects[from & (OBJECT_ROM - 1)];
			unsigned const dots[2] = { back ? pair & 15u : pair >> 4, back ? pair >> 4 : pair & 15u };
			unsigned const drawn = dots[0] == 15 ? 0 : dots[1] == 15 ? 1 : 2;
			for (unsigned i = 0; i < drawn; i++) {
				int const place = turned ? SPAN - 1 - x - (int) i : x + (int) i;
				if (dots[i] && place >= 0 && place < SPAN && y >= 0 && y < HEIGHT) {
					canvas->dots[y * SPAN + place] = (uint16_t) (color + dots[i]);
				}
			}
			if (drawn < 2) {
				break;
			}
		}
	}
}

static void show(void) {
	static uint16_t dots[SPAN * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = SPAN, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	characters(&canvas, false);
	for (unsigned n = 0; n < OBJECTS; n++) {
		if (board.objects[n * OBJECT + 2] != 0xFF) {
			object(&canvas, board.objects + n * OBJECT);
		}
	}
	characters(&canvas, true);
	arcCanvasShow(&canvas, SIDE, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = CPU_HERTZ;
	board.noiseClock[0].hertz = 4000000 / SN_CLOCKS, board.noiseClock[1].hertz = 2000000 / SN_CLOCKS;
	board.clock.base = board.soundClock.base = board.noiseClock[0].base = board.noiseClock[1].base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	board.clock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ;
	for (unsigned n = 0; n < 2; n++) {
		board.noiseClock[n].rest %= BASE_HERTZ;
		snLoaded(&board.noise[n]);
		arcStreamLoaded(&noises[n]);
	}
	clocksSet();
	board.calls %= CALLS + 1, board.soundLine &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	free(hw.opcodes);
	memset(&hw, 0, sizeof(hw));
}

// (The resistors are guessed to be as on other boards of the time.)
static void colorsLoad(const uint8_t* prom) {
	for (unsigned i = 0; i < 0x200; i++) {
		unsigned const red = (prom[i] & 1u) * 0x21 + (prom[i] >> 1 & 1u) * 0x47 + (prom[i] >> 2 & 1u) * 0x97;
		unsigned const green = (prom[i] >> 3 & 1u) * 0x21 + (prom[i] >> 4 & 1u) * 0x47 + (prom[i] >> 5 & 1u) * 0x97;
		unsigned const blue = (prom[i] >> 6 & 1u) * 0x47 + (prom[i] >> 7) * 0x97u;
		hw.colors[i] = red << 16 | green << 8 | blue;
		if (i >= 0x100) {  // the objects' red parts blink: how the board does that isn't known
			hw.colors[i + 0x100] = red << 16 | green << 8 | ((i & 15) == 9 ? 0xFF : blue);
		}
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "SYSTEM", "P1", "P2", "DSW1", "DSW2" };
	static struct ArcLayout const layout = { 8, 8, 3, CODES, 64, { 0, 0x10000, 0x20000 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const tiles = arcMemory("chars");
	const struct ArcMemory *const objects = arcMemory("sprites"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	hw.opcodes = malloc(CODE);
	if (!hw.opcodes || !program || program->size < 0xC000 || !sound || sound->size < CODE || !objects || objects->size < OBJECT_ROM || !proms || proms->size < 0x600
			|| !tiles || tiles->size < 0x6000 || !arcTilesLoad(&hw.characters, tiles, &layout) || !segacrptDecrypt(5015, program->data, hw.opcodes, CODE)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.objects = objects->data;
	colorsLoad(proms->data);
	for (unsigned i = 0; i < CODES * 64u; i++) {  // a PROM gives each eight characters their eight colors of sixteen
		hw.characters.dots[i] = proms->data[0x200 + (i / 64 >> 3) * 8 + hw.characters.dots[i]] & 15;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0xBFFF, program->data, NULL);
	for (unsigned page = 0; page < CODE >> 8; page++) {
		bus.fetch[page] = hw.opcodes + (page << 8);
	}
	arcZ80Map(&bus, 0xC000, 0xC000 + sizeof(board.objects) - 1, board.objects, board.objects);
	arcZ80Map(&bus, 0xF000, 0xF7FF, board.map, board.map);
	arcZ80Map(&bus, 0xF800, 0xFFFF, board.ram, board.ram);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothing, soundBus.out = nowhere, soundBus.acknowledge = soundAcknowledge;
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x8000, 0x87FF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = MIX_HERTZ;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xF800 };
	arcWatched[1] = (struct ArcWork) { board.objects, sizeof(board.objects), 0xC000 };
	arcWatched[2] = (struct ArcWork) { board.map, 0x700, 0xF000 };
	arcWatched[3] = (struct ArcWork) { board.map + SCROLL, MAP - SCROLL, 0xF000 + SCROLL };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noises[0]);
	arcStreamPart(&noises[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	for (unsigned n = 0; n < 2; n++) {
		snPower(&board.noise[n]);
		arcStreamSet(&noises[n], MIX_HERTZ, MIX_HERTZ, 1.0);
	}
	arcPpiReset(&board.ppi);
	soundCalled();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	board.calls = board.late;
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	soundTo(TICKS_FRAME);
	noisesTo(TICKS_FRAME);
	unsigned const n = noises[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&noises[0], sums, n);
	arcStreamMix(&noises[1], sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	for (unsigned i = 0; i < 2; i++) {
		snFrame(&board.noise[i], arcClockFrame(&board.noiseClock[i], TICKS_FRAME));
	}
}

static void mode(void) {
}

const struct ArcBoard suprlocoBoard = { "Sega's 834-5137", load, unload, power, frame, mode };

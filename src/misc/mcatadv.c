/* Copyright (c) Paul Priest, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/mcatadv.cpp (BSD-3-Clause). */

// Wintechno's and Face's boards of 1993: a 68000 at 16 MHz, two of NEC's 038s (pgm/tile038.h), objects of any size out of one stream of dots, and a
// Z80 with a YM2610

#include "mcatadv.h"
#include "../pgm/tile038.h"
#include "../tiles.h"
#include "../ym2610.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, BASE_HERTZ = 48000000, TICKS_FRAME = BASE_HERTZ / FRAMES, TICKS_CPU = 3, TICKS_SOUND = 12, TICKS_CHIP = 6, CHIP_HERTZ = 8000000,
	WIDTH = 320, HEIGHT = 224, LAYERS = 2, RAM = 0x10000, LAYER_RAM = 0x2000, SHADES = 0x3000, COLORS = 0x1000, BACKGROUND = 0x3F0,
	OBJECT_RAM = 0x10000, OBJECTS = 0x4000, ACROSS = 0x184, DOWN = 0x1F1, SOUND_RAM = 0x2000, BANK = 0x4000, WATCH = 180,
};
enum Port { P1, P2, DSW1, DSW2, PORTS };

static struct {
	struct Arc68k cpu;
	struct ArcZ80 sound;
	struct ArcClock clock, soundClock, chipClock;
	struct Ym2610 chip;
	struct Tile038 layer[LAYERS];
	uint16_t ram[RAM / 2], shades[SHADES / 2], objects[OBJECT_RAM / 2];
	uint16_t shown[2 * OBJECTS / 2];               // the objects, as they were a blank ago: two lists
	uint16_t regs[8];                              // where the objects' corner is, and which list is shown
	uint16_t list;                                 // that one, a blank ago
	uint8_t soundRam[SOUND_RAM];
	uint8_t bank, command, waiting, answer;
	uint8_t watch, late;                           // blanks until the watchdog starts it all anew
} board;
static struct {
	bool later;                                    // Face's, whose Z80 has the chip on its ports
	const uint32_t* port[PORTS];
	const struct ArcMemory *program, *dots;
	struct ArcTiles tiles[LAYERS];
	struct Tile038Of layer[LAYERS];
	struct Ym2610Rom samples;
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream fm, psg;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The sound ---

static void chipTo(uint64_t ticks) {
	ym2610To(&board.chip, &hw.samples, arcCycles(&board.chipClock, ticks), &fm, &psg);
}

static void chipPins(void) {
	int64_t const next = ym2610Next(&board.chip);
	board.sound.irq = ym2610Irq(&board.chip);
	board.sound.event = next == INT64_MAX ? INT64_MAX : arcCycleFrom(&board.soundClock, arcTicks(&board.chipClock, next));
}

static void soundEvent(int64_t clock) {
	chipTo(arcTicks(&board.soundClock, clock));
	chipPins();
}

static uint8_t chipRead(unsigned port) {
	uint64_t const ticks = arcTicks(&board.soundClock, arcZ80Now());
	chipTo(ticks);
	uint8_t const data = ym2610Read(&board.chip, port, arcCycles(&board.chipClock, ticks));
	chipPins();
	return data;
}

static void chipWrite(unsigned port, uint8_t data) {
	uint64_t const ticks = arcTicks(&board.soundClock, arcZ80Now());
	chipTo(ticks);
	ym2610Write(&board.chip, port, data, arcCycles(&board.chipClock, ticks));
	chipPins();
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void bankSet(void) {                        // the first board's window is twice as large as a bank
	const struct ArcMemory* const rom = arcMemory("soundcpu");
	uint32_t const at = board.bank * BANK % rom->size;
	if (hw.later) {
		arcZ80Map(&soundBus, 0x8000, 0xBFFF, rom->data + at, NULL);
	} else {
		arcZ80Map(&soundBus, 0x4000, 0x7FFF, rom->data + at, NULL);
		arcZ80Map(&soundBus, 0x8000, 0xBFFF, rom->data + (at + BANK) % rom->size, NULL);
	}
}

static uint8_t soundRead(uint16_t at) {
	return !hw.later && (at & 0xFFFC) == 0xE000 ? chipRead(at & 3) : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (!hw.later && (at & 0xFFFC) == 0xE000) {
		chipWrite(at & 3, data);
	} else if (!hw.later && at == 0xF000) {
		board.bank = data;
		bankSet();
	}
}

static uint8_t soundIn(uint16_t port) {
	port &= 0xFF;
	if (port == 0x80) {
		board.waiting = 0;
		return board.command;
	}
	return hw.later && (port & 0xFC) == 4 ? chipRead(port & 3) : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port == 0x80) {
		board.answer = data;
	} else if (hw.later && port < 4) {
		chipWrite(port, data);
	} else if (hw.later && port == 0x40) {
		board.bank = data;
		bankSet();
	}
}

// --- The 68000's bus ---

static uint16_t readOther(uint32_t at, uint16_t mask) {
	at &= 0xFFFFFE;
	if ((at & 0xEFFFF8) == 0x200000) {
		return (at & 6) < 6 ? board.layer[at >> 20 & 1].regs[at >> 1 & 3] : 0;
	} else if ((at & 0xFFFFF0) == 0xB00000) {
		return board.regs[at >> 1 & 7];
	}
	switch (at) {
	case 0x800000: return (uint16_t) *hw.port[P1];
	case 0x800002: return (uint16_t) *hw.port[P2];
	case 0xA00000: return (uint16_t) *hw.port[DSW1];
	case 0xA00002: return (uint16_t) *hw.port[DSW2];
	case 0xB0001E:
		board.watch = WATCH;
		return 0xC00;
	case 0xC00000:
		if (!(mask & 0xFF)) {
			return 0;
		}
		soundTo(now());
		return board.answer;
	default: return 0;
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	uint16_t* to = NULL;
	if ((at & 0xEFFFF8) == 0x200000 && (at & 6) < 6) {
		to = &board.layer[at >> 20 & 1].regs[at >> 1 & 3];
	} else if ((at & 0xFFFFF0) == 0xB00000) {
		to = &board.regs[at >> 1 & 7];
	} else if (at == 0xB00018) {
		board.watch = WATCH;
	} else if (at == 0xC00000) {
		soundTo(now());
		board.command = (uint8_t) (mask & 0xFF ? data : data >> 8);  // (a byte is on both halves of the bus)
		board.sound.nmi |= !board.waiting, board.waiting = 1;
	}
	if (to) {
		*to = (uint16_t) ((*to & ~mask) | (data & mask));
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The picture ---

static int signedOf(unsigned word) {               // ten bits
	return (int) (word & 0x3FF) - (int) (word & 0x200) * 2;
}

// One object: its dots follow each other in lines as wide as it is, two to a byte. Where one has been, no other is seen, even if a tile hides it.
static void objectDraw(const uint16_t* o, uint16_t (*dots)[WIDTH], uint8_t (*marks)[WIDTH + 2 * TILE038_MARGIN]) {
	enum { TAKEN = 0x80 };
	int const wide = (o[2] >> 12) * 16, high = (o[3] >> 12) * 16, left = signedOf(o[2]) - (board.regs[0] - ACROSS), top = signedOf(o[3]) - (board.regs[1] - DOWN);
	bool const flipX = o[0] & 0x80, flipY = o[0] & 0x40;
	unsigned const pens = (o[0] >> 8 & 0x3F) << 4, front = o[0] >> 14;
	if (o[3] == o[0]) {                            // (a memory test runs)
		return;
	}
	for (int line = 0; line < high; line++) {
		int const y = top + (flipY ? high - 1 - line : line);
		if (y < 0 || y >= HEIGHT) {
			continue;
		}
		uint32_t const from = o[1] * 256u + (uint32_t) (line * wide);
		uint8_t* const mark = marks[y] + TILE038_MARGIN;
		for (int i = 0; i < wide; i++) {
			int const x = left + (flipX ? wide - 1 - i : i);
			if (x < 0 || x >= WIDTH || mark[x] & TAKEN) {
				continue;
			}
			uint32_t const at = from + (uint32_t) i;
			unsigned const dot = hw.dots->data[(at >> 1) & (hw.dots->size - 1)] >> (at & 1) * 4 & 15;
			if (dot) {
				dots[y][x] = mark[x] <= front ? (uint16_t) (pens | dot) : dots[y][x];
				mark[x] |= TAKEN;
			}
		}
	}
}

static void show(void) {
	static uint16_t dots[HEIGHT][WIDTH];
	static uint8_t marks[HEIGHT][WIDTH + 2 * TILE038_MARGIN];
	uint32_t colors[COLORS];
	memset(marks, 0, sizeof(marks));
	for (unsigned n = 0; n < LAYERS; n++) {
		for (unsigned i = 0; i < 64; i++) {
			hw.layer[n].pens[i] = (uint16_t) (((board.layer[n].regs[2] & 15u) * 0x400 + i * 16) & (COLORS - 1));
		}
	}
	for (int y = 0; y < HEIGHT; y++) {
		uint16_t room[WIDTH + 2 * TILE038_MARGIN], *const line = room + TILE038_MARGIN;
		for (int x = 0; x < WIDTH; x++) {
			line[x] = BACKGROUND;
		}
		for (unsigned n = 0; n < LAYERS; n++) {
			if (tile038Seen(&board.layer[n])) {
				tile038Line(&board.layer[n], &hw.layer[n], 0, 0, y, line, marks[y] + TILE038_MARGIN);
			}
		}
		memcpy(dots[y], line, sizeof(dots[y]));
	}
	const uint16_t* const list = board.shown + (board.list == 1 ? OBJECTS / 2 : 0);
	for (int at = OBJECTS / 2 - 4; at >= 0; at -= 4) {
		objectDraw(list + at, dots, marks);
	}
	for (unsigned i = 0; i < COLORS; i++) {        // (green, red and blue, five bits each)
		unsigned const raw = board.shades[i], g = raw >> 10 & 31, r = raw >> 5 & 31, b = raw & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	for (int y = 0; y < HEIGHT; y++) {
		for (int x = 0; x < WIDTH; x++) {
			arcPicture[y * arcOutput.width + x] = colors[dots[y][x]];
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rests[3] = { board.clock.rest, board.soundClock.rest, board.chipClock.rest };
	arcClockSet(&board.clock, 1, TICKS_CPU);
	arcClockSet(&board.soundClock, 1, TICKS_SOUND);
	arcClockSet(&board.chipClock, 1, TICKS_CHIP);
	board.clock.rest = rests[0] % TICKS_CPU, board.soundClock.rest = rests[1] % TICKS_SOUND, board.chipClock.rest = rests[2] % TICKS_CHIP;
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	ym2610Loaded(&board.chip);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
	board.waiting &= 1, board.late &= 1, board.watch = board.watch <= WATCH ? board.watch : WATCH;
	bankSet();
	chipPins();
}

static void unload(void) {
	arcTilesFree(&hw.tiles[0]);
	arcTilesFree(&hw.tiles[1]);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char *const tags[PORTS] = { "P1", "P2", "DSW1", "DSW2" }, *const layers[LAYERS] = { "bg0", "bg1" };
	static struct ArcLayout const layout = { 8, 8, 4, 0, 256, { 0, 1, 2, 3 }, { 0, 4, 8, 12, 16, 20, 24, 28 }, { 0, 32, 64, 96, 128, 160, 192, 224 } };
	const struct ArcMemory *const sound = arcMemory("soundcpu"), *const samples = arcMemory("ymsnd:adpcma");
	memset(&hw, 0, sizeof(hw));
	hw.program = arcMemory("maincpu"), hw.dots = arcMemory("sprdata"), hw.later = !strcmp(arcGame.set->machine, "nost");
	if (!hw.program || hw.program->size < 0x100000 || !hw.dots || hw.dots->size & (hw.dots->size - 1) || !hw.dots->size || !sound || sound->size < 0x8000 || !samples
			|| !samples->size || !arcTilesLoad(&hw.tiles[0], arcMemory(layers[0]), &layout) || !arcTilesLoad(&hw.tiles[1], arcMemory(layers[1]), &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned n = 0; n < LAYERS; n++) {
		hw.layer[n] = (struct Tile038Of) {
			.dots = hw.tiles[n].dots, .tiles = hw.tiles[n].count, .x = { { -0x194, -0x194 }, { -0x1AD, -0x1AD } }, .y = { -0x1DF, -0x320 },
			.wide = WIDTH, .high = HEIGHT, .left = 0, .width = WIDTH,
		};
	}
	hw.samples = (struct Ym2610Rom) { samples->data, samples->data, (uint32_t) samples->size, (uint32_t) samples->size };
	arcWordsToHost(hw.program->data, hw.program->size);

	memset(&bus, 0, sizeof(bus));
	memset(&soundBus, 0, sizeof(soundBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, 0x0FFFFF, hw.program->data, NULL);
	arc68kMap(&bus, 0x100000, 0x10FFFF, board.ram, board.ram);
	for (unsigned n = 0; n < LAYERS; n++) {
		arc68kMap(&bus, 0x400000 + n * 0x100000, 0x400000 + n * 0x100000 + LAYER_RAM - 1, board.layer[n].ram, board.layer[n].ram);
	}
	arc68kMap(&bus, 0x600000, 0x600000 + SHADES - 1, board.shades, board.shades);
	arc68kMap(&bus, 0x700000, 0x70FFFF, board.objects, board.objects);
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = soundEvent;
	arcZ80Map(&soundBus, 0x0000, hw.later ? 0x7FFF : 0x3FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0xC000, 0xDFFF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) CHIP_HERTZ / YM2610_FM;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, RAM, 0x100000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.layer[0].ram, LAYER_RAM, 0x400000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.layer[1].ram, LAYER_RAM, 0x500000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.objects, 2 * OBJECTS, 0x700000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.shades, 2 * COLORS, 0x600000 };
	arcWatched[5] = (struct ArcWork) { board.soundRam, SOUND_RAM, 0xC000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&psg);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68kPower(&board.cpu, &bus);
	arcZ80Power(&board.sound);
	ym2610Power(&board.chip, false);
	arcStreamSet(&fm, arcOutput.soundRate, arcOutput.soundRate, 1.0);  // (each side at half, and both on one speaker)
	arcStreamSet(&psg, (double) CHIP_HERTZ / YM2610_PSG, arcOutput.soundRate, (hw.later ? 0.6 : 1.0) * 2 / 3);
	board.bank = 1, board.watch = WATCH;
	bankSet();
	chipPins();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void restart(void) {                        // by the watchdog
	arc68kReset(&board.cpu, &bus);
	arcZ80Reset(&board.sound);
	ym2610Power(&board.chip, false);
	board.waiting = 0, board.watch = WATCH;
	arc68kIrq(&board.cpu, 0);
	chipPins();
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (!board.late) {
		if (!--board.watch) {
			restart();
		}
		memcpy(board.shown, board.objects, sizeof(board.shown));
		board.list = board.regs[2];
		arc68kIrq(&board.cpu, 1);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	show();
	chipTo(TICKS_FRAME);
	unsigned const n = fm.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	for (unsigned i = 0; i < n; i++) {
		sums[2 * i] = sums[2 * i + 1] = (sums[2 * i] + sums[2 * i + 1]) / 2;
	}
	arcStreamMix(&psg, sums, n);
	arcSoundFinish(sums, n);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	ym2610Frame(&board.chip, arcClockFrame(&board.chipClock, TICKS_FRAME));
	chipPins();
}

static void mode(void) {
}

const struct ArcBoard mcatadvBoard = { "Wintechno's and Face's boards", load, unload, power, frame, mode };

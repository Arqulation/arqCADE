/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/bloodbro_ms.cpp (BSD-3-Clause). */

// Gaelco's modular system with a copy of Seibu's game of 1990: a 68000, three maps, 256 objects, and a Z80 with two YM2203s and an MSM5205, whose clock
// is the only thing that interrupts it

#include "bloodbrom.h"
#include "../dac.h"
#include "../msm5205.h"
#include "../tiles.h"
#include "../ym2203.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS_FRAME = 1000000, FRAMES = 60, BASE_HERTZ = TICKS_FRAME * FRAMES, CPU_HERTZ = 11059200, SOUND_HERTZ = 3000000, CHIP_HERTZ = 2000000,
	VCK = SOUND_HERTZ / 375000 * 96,                       // the Z80's cycles between two nibbles
	WIDTH = 256, HEIGHT = 224, TOP = 16, COLORS = 0x400, SCROLL_X = 0, SCROLL_Y = 1,
	PROGRAM = 0x80000, RAM = 0x8000, OBJECTS = 0x800, FRONT = 0x400, SOUND_RAM = 0x800,  // words, but for the first and the last
	REAR_AT = 0xC000 / 2, TEXT_AT = 0xD800 / 2,            // where two of the maps are in the RAM
	CLEAR = 15, EXTRA = 240 + 16,
};
enum Port { IN0, IN1, DSW, PORTS };

static struct {
	struct Arc68k cpu;
	struct ArcZ80 sound;
	struct ArcClock clock, soundClock, chipClock;
	struct Ym2203 opn[2];
	struct ArcDac dac;
	struct Msm5205 msm;
	int64_t vck;                                           // when the next nibble is due
	uint16_t ram[RAM], more[OBJECTS * 2], front[FRONT], shades[2][0x200], scroll[2];
	uint8_t soundRam[2][SOUND_RAM];
	uint8_t latch[2];
	uint8_t nibble, quiet, bank;                           // for the MSM5205; it is in reset; the half of the program's upper part that is seen
	uint8_t late;
	uint8_t spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* program;
	struct ArcTiles rear, front, text, objects;
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream fm[2], tones[2], said;

// --- The sound ---

static int64_t chipsTo(uint64_t ticks) {
	int64_t const clock = arcCycles(&board.chipClock, ticks);
	for (unsigned i = 0; i < 2; i++) {
		ym2203To(&board.opn[i], clock, &fm[i], &tones[i]);
	}
	return clock;
}

static uint64_t soundNow(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void soundEvent(int64_t now) {
	arcDacTo(&board.dac, SSG_SAMPLE, now, &said);
	int level = 0;
	if (board.quiet) {
		msm5205Reset(&board.msm);
	} else {
		level = msm5205Next(&board.msm, board.nibble) * 8;
	}
	arcDacLevels(&board.dac, (int16_t) level, (int16_t) level);
	board.sound.irq = 1;
	board.vck += VCK;
	board.sound.event = board.vck;
}

static void soundTaken(void) {
	board.sound.irq = 0;
}

static void bankMap(void) {
	arcZ80Map(&soundBus, 0x8000, 0xBFFF, hw.program + 0x8000 + board.bank * 0x4000u, NULL);
}

static uint8_t soundRead(uint16_t at) {
	if (at >= 0xE008 && at < 0xE00C) {
		return ym2203Read(&board.opn[at >> 1 & 1], at & 1, chipsTo(soundNow()));
	}
	return at >= 0xDFFE && at < 0xE000 ? board.latch[~at & 1] : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at == 0x8000) {
		board.bank = data >> 7, board.quiet = data >> 4 & 1, board.nibble = data & 15;
		bankMap();
	} else if (at >= 0xE000 && at < 0xE004 && !board.bank) {  // (what it writes there with the other half in place nobody knows)
		ym2203Write(&board.opn[at >> 1 & 1], at & 1, data, chipsTo(soundNow()));
	} else if (at == 0xDFFE) {
		board.latch[0] = board.latch[1] = 0;
	}
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

// --- The 68000's bus ---

static uint16_t* wordOf(uint32_t at) {                     // what of its memories is shorter than a page of the bus: a word of it, or NULL
	return at >= 0x100000 && at < 0x100800 ? &board.shades[at >> 10 & 1][at >> 1 & 0x1FF] : at >= 0x100800 && at < 0x102000 ? &board.more[(at - 0x100800) / 2] : NULL;
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	const uint16_t* const from = wordOf(at & 0xFFFFFE);
	(void) mask;
	switch (at & 0xFFFFFE) {
	case 0x0E0000: return (uint16_t) *hw.port[DSW];
	case 0x0E0002: return (uint16_t) *hw.port[IN0];
	case 0x0E0004: return (uint16_t) *hw.port[IN1];
	default: return from ? *from : 0;
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	uint16_t* to = wordOf(at);
	to = at >= 0x18D000 && at < 0x18D800 ? &board.front[(at - 0x18D000) / 2] : at >= 0x18D800 && at < 0x18D804 ? &board.scroll[(at - 0x18D800) / 2] : to;
	if (to) {
		*to = (uint16_t) ((*to & ~mask) | (data & mask));
	} else if (at == 0x0E000E) {
		soundTo(arcTicks(&board.clock, arc68kNow()));
		board.latch[1] = mask & 0xFF00 ? (uint8_t) (data >> 8) : board.latch[1];
		board.latch[0] = mask & 0xFF ? (uint8_t) data : board.latch[0];
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The picture ---

static struct ArcCell cellOf(uint16_t data, unsigned color, int clear) {
	static uint16_t pens[16];
	for (int i = 0; i < 16; i++) {
		pens[i] = i == clear ? ARC_CLEAR : (uint16_t) (color + (data >> 12) * 16u + (unsigned) i);
	}
	return (struct ArcCell) { data & 0xFFF, pens, false, false };
}

static struct ArcCell rearCell(unsigned column, unsigned row) {
	return cellOf(board.ram[REAR_AT + row * 32 + column], 0x300, -1);
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cellOf(board.front[row * 32 + column], 0x200, CLEAR);
}

static struct ArcCell textCell(unsigned column, unsigned row) {
	return cellOf(board.ram[TEXT_AT + row * 32 + column], 0x000, CLEAR);
}

static void objectsDraw(struct ArcCanvas* canvas) {
	enum { SPRITES = 0x200 };
	for (int i = SPRITES - 2; i >= 0; i -= 2) {
		const uint16_t* const o = board.more + OBJECTS / 2 + i;
		unsigned const more = o[SPRITES];
		uint16_t pens[16];
		for (unsigned pen = 0; pen < 16; pen++) {
			pens[pen] = pen == CLEAR ? ARC_CLEAR : (uint16_t) (0x100 | (more >> 8 & 15) << 4 | pen);
		}
		arcDraw(canvas, &hw.objects, o[0] >> 8 | (o[1] & 0x1Fu) << 8, pens, o[1] & 0x20, more & 0x4000, (int) (o[1] >> 8 | (more & 0x8000) >> 7) - EXTRA, 0xFF - (o[0] & 0xFF) - 16 - TOP);
	}
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.rear, 32, 16, 0, TOP, false, false, rearCell);
	arcMap(&canvas, &hw.front, 32, 16, 0, (unsigned) ((int8_t) board.scroll[SCROLL_Y] + 1 + TOP) & 0xFF, false, false, frontCell);
	objectsDraw(&canvas);
	arcMap(&canvas, &hw.text, 32, 32, 0, TOP, false, false, textCell);
	for (unsigned i = 0; i < COLORS; i++) {                // (each color's low byte is in the one memory and its high byte in the other)
		unsigned const shift = i & 1 ? 0 : 8, raw = (board.shades[0][i / 2] >> shift & 0xFF) | (board.shades[1][i / 2] >> shift & 0xFF) << 8;
		colors[i] = (raw & 15) * 0x110000 | (raw >> 4 & 15) * 0x1100 | (raw >> 8 & 15) * 0x11;
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
	arcClockRate(&board.soundClock, SOUND_HERTZ, BASE_HERTZ);
	arcClockRate(&board.chipClock, CHIP_HERTZ, BASE_HERTZ);
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	for (unsigned i = 0; i < 2; i++) {
		ym2203Loaded(&board.opn[i]);
		arcStreamLoaded(&fm[i]);
		arcStreamLoaded(&tones[i]);
	}
	msm5205Loaded(&board.msm);
	arcDacLoaded(&board.dac, SSG_SAMPLE);
	arcStreamLoaded(&said);
	board.vck = board.vck < -ARC_Z80_LATE || board.vck > VCK ? VCK : board.vck;
	board.sound.event = board.vck;
	board.bank &= 1, board.quiet &= 1, board.nibble &= 15, board.late &= 1;
	bankMap();
}

static void unload(void) {
	arcTilesFree(&hw.rear);
	arcTilesFree(&hw.front);
	arcTilesFree(&hw.text);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

// The maps' large tiles have two of their address lines in other places than the objects'.
static bool mapOrder(const struct ArcMemory* from) {
	static uint8_t in[0x80000];
	if (!from || from->size != sizeof(in)) {
		return false;
	}
	memcpy(in, from->data, sizeof(in));
	for (uint32_t i = 0; i < sizeof(in); i++) {
		from->data[(i & 0xF801F) | (i & 0x1FE0) << 2 | (i & 0x6000) >> 8] = in[i];
	}
	return true;
}

static bool tilesLoad(void) {
	struct ArcLayout small = { 8, 8, 4, 0x1000, 64, { 0xC0000, 0x80000, 0x40000, 0 }, { 0 }, { 0 } }, large = { 16, 16, 4, 0, 1024, { 0, 8, 16, 24 }, { 0 }, { 0 } };
	const struct ArcMemory *const front = arcMemory("gfx1"), *const rear = arcMemory("gfx2"), *const text = arcMemory("gfx3");
	for (unsigned i = 0; i < 16; i++) {
		small.x[i & 7] = i & 7, small.y[i & 7] = (i & 7) * 8;
		large.x[i] = (i & 7) + (i & 8) * 64, large.y[i] = i * 32;
	}
	return mapOrder(front) && mapOrder(rear) && text && text->size == 0x20000 && arcTilesLoad(&hw.front, front, &large) && arcTilesLoad(&hw.rear, rear, &large)
		&& arcTilesLoad(&hw.text, text, &small) && arcTilesLoad(&hw.objects, arcMemory("sprites"), &large);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "DSW" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < PROGRAM || !sound || sound->size < 0x10000 || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.program = sound->data;
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, PROGRAM - 1, program->data, NULL);
	arc68kMap(&bus, 0x080000, 0x08FFFF, board.ram, board.ram);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothing, soundBus.out = nowhere;
	soundBus.event = soundEvent, soundBus.acknowledge = soundTaken;
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0xC000, 0xC7FF, board.soundRam[0], board.soundRam[0]);
	arcZ80Map(&soundBus, 0xD000, 0xD7FF, board.soundRam[1], board.soundRam[1]);
	bankMap();

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) CHIP_HERTZ / SSG_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), 2 * RAM, 0x080000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.front, 2 * FRONT, 0x18D000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (board.more + OBJECTS / 2), OBJECTS, 0x101000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.shades, sizeof(board.shades), 0x100000 };
	arcWatched[4] = (struct ArcWork) { board.soundRam[0], SOUND_RAM, 0xC000 };
	arcWatched[5] = (struct ArcWork) { board.soundRam[1], SOUND_RAM, 0xD000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned i = 0; i < 2; i++) {
		arcStreamPart(&fm[i]);
		arcStreamPart(&tones[i]);
	}
	arcStreamPart(&said);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.sound);
	board.sound.vector = 0xFF;
	for (unsigned i = 0; i < 2; i++) {
		ym2203Power(&board.opn[i]);
		arcStreamSet(&fm[i], (double) CHIP_HERTZ / YM2203_FM, arcOutput.soundRate, 0.75);
		arcStreamSet(&tones[i], arcOutput.soundRate, arcOutput.soundRate, 0.75);
	}
	msm5205Reset(&board.msm);
	arcDacPower(&board.dac);
	arcStreamSet(&said, (double) SOUND_HERTZ / SSG_SAMPLE, arcOutput.soundRate, 0.75);
	board.vck = board.sound.event = VCK;
	bankMap();
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;                              // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, 4);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	show();
	chipsTo(TICKS_FRAME);
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS_FRAME), chips = arcClockFrame(&board.chipClock, TICKS_FRAME);
	arcDacTo(&board.dac, SSG_SAMPLE, passed, &said);
	unsigned const n = tones[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < 2; i++) {
		arcStreamMix(&fm[i], sums, n);
		arcStreamMix(&tones[i], sums, n);
		ym2203Frame(&board.opn[i], chips);
	}
	arcStreamMix(&said, sums, n);
	arcSoundFinish(sums, n);
	arcDacFrame(&board.dac, passed);
	arcZ80Frame(&board.sound, passed);
	board.vck -= passed;
	board.sound.event = board.vck;
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard bloodbromBoard = { "Gaelco's modular system with a copy of 1990", load, unload, power, frame, mode };

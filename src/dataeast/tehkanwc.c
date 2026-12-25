/* Copyright (c) Ernesto Corvi, Roberto Fresca
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tecmo/tehkanwc.cpp (BSD-3-Clause). */

// Tehkan's board of 1985 with three Z80s: two share what makes the picture, a map of wide tiles, letters behind or before the sprites, and 256 sprites;
// the third has two YM2149s, whose ports count through the ROM of an MSM5205's voices. The players have trackballs.

#include "tehkanwc.h"

#include <stdio.h>
#include <string.h>

#include "../msm5205.h"
#include "../psg.h"
#include "../tiles.h"
#include "../slices.h"

enum {
	CRYSTAL = 18432000, DOTS_HERTZ = CRYSTAL / 3, HERTZ = CRYSTAL / 4, PSG_HERTZ = CRYSTAL / 12, LINES = 264, TICKS_LINE = 384 * 3, TICKS_FRAME = LINES * TICKS_LINE,
	WIDTH = 256, HEIGHT = 224, TOP = 16, SIDE = 256,
	OWN_RAM = 0x800, SUB_RAM = 0x4800, SHARED = 0x800, LETTERS = 0x400, PALETTE = 0x800, HUES = 0x300, MAP = 0x800, OBJECTS = 0x400, SOUND_RAM = 0x800,
	PSGS = 2, PSG_STEPS = 4, VOICE_TICKS = CRYSTAL / 8000, VOICE_ROM = 0x8000, GROUPS = 16, PENS = 16,
};
enum Port { SYSTEM, BUTTONS_1, BUTTONS_2, SWITCHES_1, SWITCHES_2, SWITCHES_3, BALLS, PORTS = BALLS + 4 };
enum { MAIN, SUB, CPUS };

static struct {
	struct ArcZ80 cpu[CPUS], sound;
	struct ArcClock clock, soundClock, stepClock;
	struct Psg psg[PSGS];
	struct Msm5205 msm;
	int64_t voiceAt;            // when it takes its next half byte, in the crystal's ticks
	uint8_t ram[OWN_RAM], subRam[SUB_RAM], shared[SHARED], letters[LETTERS], looks[LETTERS], palette[PALETTE], map[MAP], objects[OBJECTS], soundRam[SOUND_RAM];
	uint8_t ballFrom[4];        // where the program has set each of the trackballs' counters to 0
	uint8_t across[2], down, turnedX, turnedY;
	uint8_t latch, answer;
	uint8_t voiceLower, voiceSilent;
	uint16_t voicePlace;
	uint8_t late;
} board;
static struct {
	const uint32_t* port[PORTS];
	const struct ArcMemory* voice;
	struct ArcTiles letters, tiles, sprites;
	bool behind;                // the letters that the sprites cover are drawn now, not the others
} hw;
static struct ArcZ80Bus bus[CPUS], soundBus;
static struct ArcStream notes[PSGS], voice;
static struct PsgWiring wiring;
static uint16_t dots[SIDE * SIDE], pens[3][GROUPS][PENS];
enum { LETTER_PENS, SPRITE_PENS, MAP_PENS };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The picture ---

static struct ArcCell letterCell(unsigned column, unsigned row) {
	static const uint16_t nothing[PENS] = { ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR,
		ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR };
	enum { BEHIND = 0x20 };
	unsigned const at = row * 32 + column;
	uint8_t const look = board.looks[at];
	return (struct ArcCell) { .tile = board.letters[at] | (look & 0x10u) << 4, .pens = hw.behind == !(look & BEHIND) ? nothing : pens[LETTER_PENS][look & 15],
		.flipX = look & 0x40, .flipY = look & 0x80 };
}

static struct ArcCell mapCell(unsigned column, unsigned row) {
	const uint8_t* const at = board.map + 2 * (row * 32 + column);
	return (struct ArcCell) { .tile = at[0] | (at[1] & 0x30u) << 4, .pens = pens[MAP_PENS][at[1] & 15], .flipX = at[1] & 0x40, .flipY = at[1] & 0x80 };
}

static void show(void) {
	static uint32_t hues[HUES];
	struct ArcCanvas canvas = { .dots = dots, .width = SIDE, .height = SIDE, .right = SIDE, .top = TOP, .bottom = TOP + HEIGHT };
	arcMap(&canvas, &hw.tiles, 32, 32, board.across[0] | board.across[1] << 8, board.down, false, false, mapCell);
	hw.behind = true;
	arcMap(&canvas, &hw.letters, 32, 32, 0, 0, false, false, letterCell);
	for (const uint8_t* s = board.objects; s < board.objects + OBJECTS; s += 4) {
		arcDraw(&canvas, &hw.sprites, s[0] | (s[1] & 8u) << 5, pens[SPRITE_PENS][s[1] & 7], s[1] & 0x40, s[1] & 0x80, s[2] + ((s[1] & 0x20) << 3) - 128, s[3]);
	}
	hw.behind = false;
	arcMap(&canvas, &hw.letters, 32, 32, 0, 0, false, false, letterCell);
	for (unsigned i = 0; i < HUES; i++) {
		uint8_t const blue = board.palette[2 * i] & 15, two = board.palette[2 * i + 1];
		hues[i] = ((two & 15u) << 16 | (two >> 4u) << 8 | blue) * 17;
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		const uint16_t* const from = dots + (board.turnedY ? SIDE - 1 - TOP - y : TOP + y) * SIDE;
		for (unsigned x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = hues[from[board.turnedX ? WIDTH - 1 - x : x]];
		}
	}
}

// --- The sound ---

static void psgsTo(uint64_t ticks) {
	for (unsigned n = 0; n < PSGS; n++) {
		psgTo(&board.psg[n], &wiring, arcCycles(&board.stepClock, ticks), &notes[n]);
	}
}

// The chip's clock goes on while it is silent, and the counter with it.
static void voiceTo(uint64_t ticks) {
	for (; board.voiceAt <= (int64_t) ticks; board.voiceAt += VOICE_TICKS) {
		uint8_t const data = hw.voice->data[board.voicePlace & (VOICE_ROM - 1)];
		unsigned const half = board.voiceLower ? data & 15 : data >> 4;
		int level = 0;
		board.voicePlace = (uint16_t) (board.voicePlace + board.voiceLower);
		board.voiceLower ^= 1;
		if (board.voiceSilent) {
			msm5205Reset(&board.msm);
		} else {
			level = msm5205Next(&board.msm, half);
		}
		arcStreamAdd(&voice, level, level);
	}
}

static uint64_t soundTicks(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

static uint8_t placeRead(unsigned port) {      // the second chip's ports
	return (uint8_t) (board.voicePlace >> 8 * port);
}

static void placeWrite(unsigned port, uint8_t data) {  // the first one's
	board.voicePlace = (uint16_t) ((board.voicePlace & 0xFF00 >> 8 * port) | data << 8 * port);
}

static uint8_t soundRead(uint16_t a) {
	return a == 0xC000 ? board.latch : 0;
}

static void soundWrite(uint16_t a, uint8_t data) {
	if (a == 0xC000) {
		board.answer = data;
	} else if (a == 0x8001) {
		voiceTo(soundTicks());
		board.voiceSilent = !data;
	}
}

static struct PsgWiring wiringOf(unsigned n) {
	struct PsgWiring w = wiring;
	w.out = n ? NULL : placeWrite, w.in = n ? placeRead : NULL;
	return w;
}

static uint8_t soundIn(uint16_t port) {
	unsigned const n = port >> 1 & 1;
	if ((port & 0xFF) > 2 || port & 1) {
		return 0;
	}
	uint64_t const now = soundTicks();
	struct PsgWiring const w = wiringOf(n);
	voiceTo(now);
	psgTo(&board.psg[n], &w, arcCycles(&board.stepClock, now), &notes[n]);
	return psgRead(&board.psg[n], &w);
}

static void soundOut(uint16_t port, uint8_t data) {
	unsigned const n = port >> 1 & 1;
	if ((port & 0xFF) > 3) {
		return;
	}
	if (port & 1) {
		psgAddress(&board.psg[n], data);
		return;
	}
	uint64_t const now = soundTicks();
	struct PsgWiring const w = wiringOf(n);
	voiceTo(now);
	psgTo(&board.psg[n], &w, arcCycles(&board.stepClock, now), &notes[n]);
	psgWrite(&board.psg[n], &w, data);
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The two others' buses ---

static uint8_t ballRead(unsigned n) {
	return (uint8_t) (*hw.port[BALLS + n] - board.ballFrom[n]);
}

static uint8_t mainRead(uint16_t a) {
	enum { NO_PALETTE = 0xDA00 };       // one byte that isn't what was written: teedoff looks for it
	if (a >> 8 == NO_PALETTE >> 8) {
		return a == NO_PALETTE ? 0x80 : board.palette[a - 0xD800];
	}
	switch (a) {
	case 0xF800: case 0xF801: return ballRead(a & 1);
	case 0xF810: case 0xF811: return ballRead(2 + (a & 1));
	case 0xF802: case 0xF806: return (uint8_t) *hw.port[SYSTEM];
	case 0xF803: return (uint8_t) *hw.port[BUTTONS_1];
	case 0xF813: return (uint8_t) *hw.port[BUTTONS_2];
	case 0xF820:
		soundTo(nowTicks());
		return board.answer;
	case 0xF840: return (uint8_t) *hw.port[SWITCHES_2];
	case 0xF850: return (uint8_t) *hw.port[SWITCHES_3];
	case 0xF870: return (uint8_t) *hw.port[SWITCHES_1];
	default: return 0;
	}
}

static void bothWrite(uint16_t a, uint8_t data) {
	switch (a) {
	case 0xEC00: case 0xEC01: board.across[a & 1] = data; break;
	case 0xEC02: board.down = data; break;
	default: break;
	}
}

static void hold(struct ArcZ80* cpu, bool held) {  // in reset
	if (!cpu->held && held) {
		arcZ80Reset(cpu);
	}
	cpu->held = held;
}

static void mainWrite(uint16_t a, uint8_t data) {
	switch (a) {
	case 0xF800: case 0xF801: board.ballFrom[a & 1] = (uint8_t) (*hw.port[BALLS + (a & 1)] + data); break;
	case 0xF810: case 0xF811: board.ballFrom[2 + (a & 1)] = (uint8_t) (*hw.port[BALLS + 2 + (a & 1)] + data); break;
	case 0xF820:
		soundTo(nowTicks());
		board.latch = data, board.sound.nmi = 1;
		break;
	case 0xF840: hold(&board.cpu[SUB], !data); break;
	case 0xF850:
		soundTo(nowTicks());
		hold(&board.sound, !data);
		voiceTo(nowTicks());
		board.voiceSilent = !data;
		break;
	case 0xF860: board.turnedX = (data & 0x40) != 0; break;
	case 0xF870: board.turnedY = (data & 0x40) != 0; break;
	default: bothWrite(a, data); break;
	}
}

static uint8_t nothing(uint16_t a) {
	(void) a;
	return 0;
}

static void mainTaken(void) {
	board.cpu[MAIN].irq = 0;
}
static void subTaken(void) {
	board.cpu[SUB].irq = 0;
}
static void soundTaken(void) {
	board.sound.irq = 0;
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const letters = arcMemory("gfx1"), *const sprites = arcMemory("gfx2"), *const tiles = arcMemory("gfx3");
	if (!letters || !sprites || !tiles) {
		return false;
	}
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .step = 32 * 8, .count = (uint32_t) (letters->size / 32), .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 16; i++) {        // (a byte's two dots are the other way round)
		l.x[i] = (i % 8 ^ 1) * 4 + i / 8 * 256, l.y[i] = i % 8 * 32 + i / 8 * 512;
	}
	bool good = arcTilesLoad(&hw.letters, letters, &l);
	l.width = 16, l.step = 64 * 8, l.count = (uint32_t) (tiles->size / 64);
	good = good && arcTilesLoad(&hw.tiles, tiles, &l);
	l.height = 16, l.step = 128 * 8, l.count = (uint32_t) (sprites->size / 128);
	return good && arcTilesLoad(&hw.sprites, sprites, &l);
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = CRYSTAL;
	board.soundClock.hertz = HERTZ, board.soundClock.base = CRYSTAL;
	board.stepClock.hertz = PSG_HERTZ / PSG_CLOCKS, board.stepClock.base = CRYSTAL;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu[MAIN]);
	arcZ80Loaded(&board.cpu[SUB]);
	arcZ80Loaded(&board.sound);
	msm5205Loaded(&board.msm);
	clocksSet();
	board.clock.rest %= CRYSTAL, board.soundClock.rest %= CRYSTAL, board.stepClock.rest %= CRYSTAL;
	board.voiceAt = board.voiceAt < 0 || board.voiceAt > VOICE_TICKS ? 0 : board.voiceAt;
	board.voiceLower &= 1;
	for (unsigned n = 0; n < PSGS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	arcStreamLoaded(&voice);
}

static void unload(void) {
	arcTilesFree(&hw.letters);
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "SYSTEM", "P1BUT", "P2BUT", "DSW1", "DSW2", "DSW3", "P1X", "P1Y", "P2X", "P2Y" };
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sub = arcMemory("sub"), *const sound = arcMemory("audiocpu");
	hw.voice = arcMemory("adpcm");
	if (!program || program->size < 0xC000 || !sub || sub->size < 0x8000 || !sound || sound->size < 0x4000 || !hw.voice || hw.voice->size < VOICE_ROM || !tilesLoad()) {
		unload();
		snprintf(problem, size, "the set lacks a ROM");
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < GROUPS * PENS; i++) {
		unsigned const group = i / PENS, pen = i % PENS;
		pens[LETTER_PENS][group][pen] = pen ? (uint16_t) i : ARC_CLEAR;
		pens[SPRITE_PENS][group][pen] = pen ? (uint16_t) (0x100 + i % 0x80) : ARC_CLEAR;
		pens[MAP_PENS][group][pen] = (uint16_t) (0x200 + i);
	}
	wiring = (struct PsgWiring) { .yamaha = strcmp(arcGame.set->machine, "tehkanwcb") != 0, .steps = PSG_STEPS };
	memset(bus, 0, sizeof(bus));
	const struct {
		uint16_t at;
		uint32_t size;
		uint8_t* data;
	} ram[] = { { 0xC800, SHARED, board.shared }, { 0xD000, LETTERS, board.letters }, { 0xD400, LETTERS, board.looks }, { 0xD800, PALETTE, board.palette },
		{ 0xE000, MAP, board.map }, { 0xE800, OBJECTS, board.objects } };
	for (unsigned i = 0; i < sizeof(ram) / sizeof(ram[0]); i++) {
		arcZ80Map(&bus[MAIN], ram[i].at, (uint16_t) (ram[i].at + ram[i].size - 1), ram[i].data, ram[i].data);
		arcZ80Map(&bus[SUB], ram[i].at, (uint16_t) (ram[i].at + ram[i].size - 1), ram[i].data, ram[i].data);
		arcWatched[1 + i] = (struct ArcWork) { ram[i].data, ram[i].size, ram[i].at };
	}
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, OWN_RAM, 0xC000 };
	bus[MAIN].read[0xDA] = NULL;
	bus[MAIN].readOther = mainRead, bus[MAIN].writeOther = mainWrite, bus[MAIN].acknowledge = mainTaken;
	bus[SUB].readOther = nothing, bus[SUB].writeOther = bothWrite, bus[SUB].acknowledge = subTaken;
	arcZ80Map(&bus[MAIN], 0x0000, 0xBFFF, program->data, NULL);
	arcZ80Map(&bus[MAIN], 0xC000, 0xC7FF, board.ram, board.ram);
	arcZ80Map(&bus[SUB], 0x0000, 0x7FFF, sub->data, NULL);
	arcZ80Map(&bus[SUB], 0x8000, 0xC7FF, board.subRam, board.subRam);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.acknowledge = soundTaken;
	arcZ80Map(&soundBus, 0x0000, 0x3FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x4000, 0x47FF, board.soundRam, board.soundRam);
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) CRYSTAL / TICKS_FRAME, arcOutput.soundRate = (double) PSG_HERTZ / PSG_CLOCKS / PSG_STEPS;
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	arcStreamPart(&voice);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu[MAIN]);
	arcZ80Power(&board.cpu[SUB]);
	arcZ80Power(&board.sound);
	board.cpu[MAIN].event = board.cpu[SUB].event = board.sound.event = INT64_MAX;
	msm5205Reset(&board.msm);
	board.voiceAt = VOICE_TICKS;
	for (unsigned n = 0; n < PSGS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], arcOutput.soundRate, arcOutput.soundRate, 0.25 * 0.5);
	}
	arcStreamSet(&voice, (double) CRYSTAL / VOICE_TICKS, arcOutput.soundRate, 8 * 0.45);
	board.late = arcMameLike;  // (MAME's counter of lines starts with the first picture, after the blank that it begins in)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		board.cpu[MAIN].irq = board.cpu[SUB].irq = board.sound.irq = 1;
	}
	board.late = 0;
	for (unsigned i = 1; i <= LINES; i++) {
		uint64_t const to = (uint64_t) i * TICKS_LINE;
		arcZ80Run(&board.cpu[MAIN], &bus[MAIN], cyclesBefore(&board.clock, to, DOTS_HERTZ));
		arcZ80Run(&board.cpu[SUB], &bus[SUB], cyclesBefore(&board.clock, to, DOTS_HERTZ));
		soundTo(to);
	}
	show();
	voiceTo(TICKS_FRAME);
	psgsTo(TICKS_FRAME);
	unsigned n = notes[0].count < notes[1].count ? notes[0].count : notes[1].count;
	static int32_t sums[2 * ARC_SOUND_MAX];
	n -= n != 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes[0], sums, n);
	arcStreamMix(&notes[1], sums, n);
	arcStreamMix(&voice, sums, n);
	arcSoundFinish(sums, n);
	board.voiceAt -= TICKS_FRAME;
	int64_t const cycles = arcClockFrame(&board.clock, TICKS_FRAME), steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	arcZ80Frame(&board.cpu[MAIN], cycles);
	arcZ80Frame(&board.cpu[SUB], cycles);
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	psgFrame(&board.psg[0], steps);
	psgFrame(&board.psg[1], steps);
}

static void mode(void) {
}

const struct ArcBoard tehkanwcBoard = { "Tehkan's board of 1985 with three Z80s", load, unload, power, frame, mode };

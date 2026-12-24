/* Copyright (c) Chris Hardy
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nintendo/spacefb.cpp (BSD-3-Clause). */

// Nintendo's board of 1980 with a Z80, sprites and shots over stars, and no map. An 8035 plays through a converter. Its shots and explosions are
// circuits, which are played from recordings here.

#include "blank.h"
#include "spacefb.h"
#include "../cpu8048.h"
#include "../dac.h"
#include "../samples.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS = 10080000, LINE = 640, LINES = 256, FRAME = LINE * LINES,  // ticks: dots of the stars. The picture's blank comes first
	MAIN_HERTZ = 3000000, SOUND_HERTZ = 400000, DAC_PART = 8, SOUNDS = 780, SOUND_RATE = 48000,
	WIDTH = 512, HEIGHT = 224, TOP = 16, BLANK = 32, SECOND_INTERRUPT = 144,  // lines from the blank's start
	LIST = 0x400, RAM = 0x800, OBJECTS = 128, OBJECT_PENS = 64, STAR_PENS = 64, NO_STAR = 0,
	TURNED = 0x01, SECOND_LIST = 0x20, SECOND_COLORS = 0x40, STARS_OFF = 0x80, BACK_BLUE = 0x10,
	SHOT = 0x20, OBJECT = 0x40, SHOT_COLOR = 0xFF0000, ENEMY_HIT = 0, SHOOTS = 1, EXPLODES = 2, HUMS = 3,
};

static struct {
	struct ArcZ80 cpu;
	struct Arc8048 sound;
	struct ArcClock clock, soundClock;
	struct ArcDac dac;
	struct ArcSamples recorded;
	uint8_t ram[RAM], list[LIST];
	uint8_t ports[2];          // what the picture is told
	uint8_t command;           // to the sound processor and the circuits
	uint8_t second;            // the interrupt in mid-picture has been
	uint16_t drawn;            // lines of the picture that are drawn
	uint8_t late;
	uint8_t spare;
} board;
static struct {
	bool noBlue;               // the copy's board doesn't have the line that makes the sky blue
	const uint8_t *rom, *soundRom, *proms, *objects, *shots;
	const uint32_t* in[4];
	uint8_t stars[WIDTH * HEIGHT];
	uint8_t levels[2][256];    // of red and green, and of blue
} hw;
static struct ArcZ80Bus bus;
static struct Arc8048Bus soundBus;
static struct ArcStream tones, recordings;
static bool running;

static uint64_t now(void) {                // of an output, which is on the bus 3 cycles before its instruction ends
	return running && arcZ80Now() > 3 ? arcTicks(&board.clock, arcZ80Now() - 3) : 0;
}

// --- Picture ---

static void starsLoad(void) {              // a shift register that comes round once a frame, so that they stand still
	uint32_t noise = 0x18F89;
	for (int at = -(WIDTH * TOP - 1); at < WIDTH * HEIGHT; at++) {
		uint32_t const seen = noise & 0x1C0FF;
		if (at >= 0) {
			hw.stars[at] = seen == 0x0C0B7 || seen == 0x0C0BB || seen == 0x0C0D7 || seen == 0x0C0DB ? noise >> 8 & 63 : NO_STAR;
		}
		noise = (noise << 1 | ((~noise >> 16 ^ noise >> 4) & 1)) & 0x1FFFF;
	}
}

static void starColors(uint32_t* colors) {
	uint8_t const lines = board.ports[1];
	for (unsigned i = 0; i < STAR_PENS; i++) {
		unsigned const green = (i & lines >> 1 & 1) << 1 | (i >> 1 & 1) << 2, blue = (i >> 2 & lines >> 2 & 1) | ((i >> 3 | lines >> 4) & 1) << 1;
		unsigned const red = (i >> 5 & lines & 1) << 1 | ((i >> 4 | lines >> 3) & 1) << 2;
		colors[i] = lines & STARS_OFF ? 0 : (uint32_t) hw.levels[0][red] << 16 | (uint32_t) hw.levels[0][green] << 8 | hw.levels[1][blue];
	}
}

static void objectColors(uint32_t* colors) {
	static const uint8_t fades[4] = { 2, 3, 5, 8 };    // twice what each of them is divided by
	for (unsigned i = 0; i < OBJECT_PENS; i++) {
		uint8_t const bits = hw.proms[(board.ports[0] & SECOND_COLORS) >> 2 | (i & 15)], fade = fades[i >> 4];
		unsigned const red = hw.levels[0][bits & 7], green = hw.levels[0][bits >> 3 & 7], blue = hw.levels[1][bits >> 6];
		colors[i] = (uint32_t) ((4 * red + fade) / (2 * fade)) << 16 | (uint32_t) ((4 * green + fade) / (2 * fade)) << 8 | (4 * blue + fade) / (2 * fade);
	}
}

// One sprite or shot, whose dots are two of the stars' wide. A sprite's dots without a color clear what is behind them
static void objectDraw(uint32_t (*canvas)[WIDTH / 2], const uint8_t* o, const uint32_t* colors, unsigned from, unsigned until) {
	bool const isShot = o[0x300] & SHOT, turned = board.ports[0] & TURNED;
	unsigned const code = isShot ? o[0x200] & 0x3Fu : ~o[0x200] & 0xFFu, side = isShot ? 4 : 8;
	const uint32_t* const pens = colors + ((~o[0x300] & 15) << 2);
	for (unsigned n = 0; n < side; n++) {
		uint8_t const line = (uint8_t) (~o[0x100] - 2 + n), y = turned ? (uint8_t) ~line : line;
		if (y < from || y >= until) {
			continue;
		}
		const uint8_t* const dots = isShot ? hw.shots + code * 4 + n : hw.objects + code * 8 + (n ^ 7);
		for (unsigned i = 0; i < side; i++) {
			uint8_t const across = (uint8_t) (o[0] + i - (isShot ? 0 : 3)), x = turned ? (uint8_t) ~across : across;
			unsigned const dot = isShot ? dots[0] >> i & 1u : (dots[0] >> i & 1u) << 1 | (dots[0x800] >> i & 1u);
			if (dot || !isShot) {
				canvas[y - TOP][x] = !dot ? 0 : 0xFF000000 | (isShot ? SHOT_COLOR : pens[dot]);
			}
		}
	}
}

static void drawTo(unsigned line) {        // the lines above that one, counted from the blank's start
	static uint32_t canvas[HEIGHT][WIDTH / 2];         // no color, or one with its highest byte set
	unsigned const from = board.drawn, until = line < BLANK ? 0 : line - BLANK > HEIGHT ? HEIGHT : line - BLANK, edge = arcMameLike;
	if (until <= from) {
		return;
	}
	uint32_t stars[STAR_PENS], objects[OBJECT_PENS];
	starColors(stars);
	objectColors(objects);
	memset(canvas[from], 0, (until - from) * sizeof(canvas[0]));
	const uint8_t* const list = board.list + (board.ports[0] & SECOND_LIST ? OBJECTS : 0);
	for (unsigned i = 0; i < OBJECTS; i++) {
		if (list[i + 0x300] & (SHOT | OBJECT)) {       // (MAME leaves out the first and the last line of what it draws)
			objectDraw(canvas, list + i, objects, from + TOP + edge, until + TOP - edge);
		}
	}
	for (unsigned y = from; y < until; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			uint32_t const color = canvas[y][x / 2];
			arcPicture[y * WIDTH + x] = color ? color & 0xFFFFFF : stars[hw.stars[y * WIDTH + x]];
		}
	}
	board.drawn = (uint16_t) until;
}

// --- Sound ---

static void soundTo(uint64_t ticks) {
	arc8048Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void soundOut(unsigned port, uint8_t data) {
	if (port == 1) {
		arcDacTo(&board.dac, DAC_PART, board.sound.clock, &tones);
		arcDacWrite(&board.dac, data);
	}
}

static uint8_t soundIn(unsigned port) {
	return port == 2 ? (uint8_t) ((board.command & 0x18) << 1) : 0xFF;
}

static bool soundTest(unsigned n) {
	return board.command >> (n ? 2 : 5) & 1;
}

static void commandWrite(uint8_t data) {
	uint8_t const falls = board.command & ~data, rises = data & ~board.command;
	soundTo(now());
	board.sound.irq = !(data & 2);
	if (falls & 0x01) {
		arcSampleStart(&board.recorded, 0, ENEMY_HIT, false);
	}
	if (falls & 0x40) {
		arcSampleStart(&board.recorded, 1, SHOOTS, false);
	}
	if (rises & 0x80) {
		arcSampleStart(&board.recorded, 2, HUMS, false);
	} else if (falls & 0x80) {
		arcSampleStart(&board.recorded, 2, EXPLODES, true);
	}
	board.command = data;
}

// --- The processor ---

static uint8_t readOther(uint16_t at) {
	(void) at;
	return 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t portIn(uint16_t port) {
	return port & 4 ? 0 : (uint8_t) *hw.in[port & 3];
}

static void portOut(uint16_t port, uint8_t data) {
	switch (port & 3) {
	case 0: case 2:
		drawTo((unsigned) (now() / LINE) + 1);
		board.ports[port >> 1 & 1] = port & 2 && hw.noBlue ? data & ~BACK_BLUE : data;
		break;
	case 1: commandWrite(data); break;
	default: break;
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

static void event(int64_t cycles) {
	(void) cycles;
	board.cpu.irq = 1, board.cpu.vector = 0xCF;
	board.second = 1, board.cpu.event = INT64_MAX;
}

// --- The board ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = TICKS;
	board.soundClock.hertz = SOUND_HERTZ, board.soundClock.base = TICKS;
}

static void eventSet(void) {
	board.cpu.event = board.second ? INT64_MAX : blankCycles(&board.clock, SECOND_INTERRUPT * LINE, TICKS);
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.soundClock.rest %= board.soundClock.base;
	arcZ80Loaded(&board.cpu);
	arc8048Loaded(&board.sound);
	arcDacLoaded(&board.dac, DAC_PART);
	arcStreamLoaded(&tones);
	arcStreamLoaded(&recordings);
	board.second &= 1, board.late &= 1, board.drawn = board.drawn > HEIGHT ? 0 : board.drawn;
}

static void unload(void) {
	arcSamplesFree();
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	static const char* const tags[5] = { "maincpu", "audiocpu", "proms", "sprites", "bullets" }, *const ports[4] = { "P1", "P2", "SYSTEM", "DSW" };
	static const uint16_t sizes[5] = { 0x4000, 0x400, 0x20, 0x1000, 0x100 };
	const struct ArcMemory* m[5];
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < 5; i++) {
		m[i] = arcMemory(tags[i]);
		if (!m[i] || m[i]->size < sizes[i]) {
			snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
			return false;
		}
	}
	hw.rom = m[0]->data, hw.soundRom = m[1]->data, hw.proms = m[2]->data, hw.objects = m[3]->data, hw.shots = m[4]->data;
	for (unsigned i = 0; i < 4; i++) {
		hw.in[i] = arcPort(ports[i]);
	}
	hw.noBlue = !strcmp(set->machine, "spacedem");
	struct ArcWire const wires[2] = { { 3, { 1000, 470, 220 }, 470, 0 }, { 2, { 470, 220 }, 470, 0 } };
	arcWires(wires, 2, hw.levels);
	starsLoad();
	static const char* const names[] = { "ekilled", "shipfire", "explode1", "explode2", NULL };
	arcSamplesLoad("spacefb", names, problem, size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.event = event, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x3FFF, hw.rom, NULL);
	for (unsigned at = 0; at < 0x4000; at += LIST) {
		arcZ80Map(&bus, (uint16_t) (0x8000 + at), (uint16_t) (0x83FF + at), board.list, board.list);
	}
	for (unsigned at = 0; at < 0x4000; at += 0x1000) {
		arcZ80Map(&bus, (uint16_t) (0xC000 + at), (uint16_t) (0xC7FF + at), board.ram, board.ram);
	}
	soundBus = (struct Arc8048Bus) { hw.soundRom, 0x3FF, 0x3F, soundIn, soundOut, NULL, NULL, soundTest, NULL };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) TICKS / FRAME, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram, RAM, 0xC000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.list, LIST, 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&tones);
	arcStreamPart(&recordings);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arc8048Power(&board.sound);
	board.sound.irq = 1;
	arcDacPower(&board.dac);
	arcSamplesPower(&board.recorded);
	arcStreamSet(&tones, (double) SOUND_HERTZ / DAC_PART, arcOutput.soundRate, 0.25);
	arcStreamSet(&recordings, SOUND_RATE, arcOutput.soundRate, 1.0);
	board.late = arcMameLike;              // (MAME's screens start at a blank that nobody is told of)
}

static void frame(void) {
	clocksSet();
	if (!board.late) {
		board.cpu.irq = 1, board.cpu.vector = 0xD7;
	}
	board.late = 0, board.second = 0, board.drawn = 0;
	eventSet();
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	running = true;
	arcZ80Run(&board.cpu, &bus, blankCycles(&board.clock, FRAME, TICKS));
	running = false;
	soundTo(FRAME);
	arcDacTo(&board.dac, DAC_PART, arcCycles(&board.soundClock, FRAME), &tones);
	drawTo(LINES);

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&tones, sums, SOUNDS);
	arcSamplesTo(&board.recorded, SOUNDS, SOUND_RATE, &recordings);
	arcStreamMix(&recordings, sums, SOUNDS);
	arcSoundFinish(sums, SOUNDS);
	arcClockFrame(&board.clock, FRAME);
	int64_t const sounds = arcClockFrame(&board.soundClock, FRAME);
	arcZ80Frame(&board.cpu, cycles);
	arc8048Frame(&board.sound, sounds);
	arcDacFrame(&board.dac, sounds);
}

static void mode(void) {
}

const struct ArcBoard spacefbBoard = { "Nintendo's board of 1980 with stars", load, unload, power, frame, mode };

/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/rallyx.cpp, rallyx_v.cpp and shared/timeplt_a.cpp (BSD-3-Clause). */

// Namco's radar board of 1980 and the one that Konami made of it: a map that scrolls both ways beside a small one that doesn't, sprites, and shots that
// change what they are over to the colors' other half. Namco's has the sound chip of its maze board and an explosion; Konami's a second Z80 with
// two PSGs, switched filters after them, and some stars.

#include "blank.h"
#include "rallyx.h"
#include "../filter.h"
#include "../psg.h"
#include "../samples.h"
#include "../tiles.h"
#include "../wsg.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

enum {
	TICKS = 6144000, LINE = 384, FRAME = LINE * 264, WIDTH = 288, HEIGHT = 224, TOP = 16,  // ticks: dots. The picture's blank comes first
	SOUNDS = 792, SOUND_RATE = 48000, PATIENCE = 182, SIDE = 224,  // three seconds; SIDE: where the small map begins
	AUDIO_HERTZ = 14318181 / 8, TURN = 5120, PSG_STEPS = 4, PSGS = 2, WAYS = 4,
	VIDEO = 0x1000, WORK = 0x800, AUDIO_RAM = 0x400, UPPER = 0x800, BIG = 0x400, SHOTS = 32,
	STARS = 1000, COLORS = 32, STAR_COLORS = 64, PENS = 0x144, SHOT_PENS = 0x100, STAR_PENS = 0x104,
	BEHIND = 1, TAKEN = 2,
};
enum Kind { NAMCO, JUNGLER, LOCOMOTN };

static struct {
	struct ArcZ80 cpu, audio;
	struct ArcClock clock, audioClock, stepClock;
	struct Wsg wsg;
	struct Psg psg[PSGS];
	struct ArcPole filter[PSGS][3];
	struct ArcSamples recorded;
	uint32_t past;             // the second processor's cycles before this frame, modulo TURN
	uint8_t video[VIDEO], work[WORK], audioRam[AUDIO_RAM], shots[16];
	uint8_t caps[PSGS];        // the filters' switches, two bits a channel
	uint8_t scrollX, scrollY, vector, latch, asks, line, turned, starry, muted, trigger, bang, kicked, quiet, late;
} board;
static struct {
	enum Kind kind;
	unsigned width, firstSprite;
	const uint32_t* in[4];
	const uint8_t* waves;
	struct ArcTiles tiles, sprites, shots;
	uint8_t color[PENS];       // a pen's
	uint32_t colors[COLORS + STAR_COLORS];
	struct { uint16_t x; uint8_t y, color; } stars[STARS];
	unsigned starCount;
	struct ArcPoleOf poles[WAYS];
} hw;
static struct ArcZ80Bus bus, audioBus;
static struct ArcStream notes, others, recordings;
static bool audioRuns;

static uint64_t now(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Picture: as it is at the blank ---

static uint16_t pens[WIDTH * HEIGHT];
static uint8_t marks[WIDTH * HEIGHT];

static void mapsDraw(void) {
	unsigned const moved = hw.kind == NAMCO ? 3 : 0;
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < hw.width; x++) {
			unsigned const u = board.turned ? hw.width - 1 - x : x, v = board.turned ? 255 - TOP - y : y + TOP;
			bool const small = u >= SIDE;
			unsigned const across = small ? u & 63 : (u - moved + board.scrollX) & 0xFF, down = small ? v : (v + board.scrollY) & 0xFF;
			unsigned const at = (down >> 3) * 32 + (across >> 3) + (small ? 0 : BIG);
			uint8_t const attr = board.video[at + UPPER];
			unsigned tile = board.video[at], sub = (down & 7) * 8, dot = across & 7;
			if (hw.kind == LOCOMOTN) {
				tile = (tile & 0x7F) + 2 * (attr & 0x40u) + 2 * (tile & 0x80);
				sub = attr & 0x80 ? 56 - sub : sub, dot = attr & 0x80 ? 7 - dot : dot;
			} else {
				sub = attr & 0x80 ? 56 - sub : sub, dot = attr & 0x40 ? dot : 7 - dot;
			}
			pens[y * WIDTH + x] = (uint16_t) ((attr & 0x3F) * 4 + hw.tiles.dots[tile % hw.tiles.count * 64 + sub + dot]);
			marks[y * WIDTH + x] = hw.kind != JUNGLER && attr & 0x20 ? BEHIND : 0;
		}
	}
}

static void spritesDraw(void) {                       // the first of them that has a dot somewhere keeps the others out, though a tile may hide it
	for (unsigned n = 0x20; n > hw.firstSprite; ) {
		n -= 2;
		const uint8_t *const low = &board.video[n], *const high = &board.video[UPPER + n];
		int const left = low[1] + (high[1] & 0x80) * 2, top = 241 - high[0] - TOP;
		bool const turnX = low[0] & (hw.kind == LOCOMOTN ? 2 : 1), turnY = low[0] & 2;
		unsigned const tile = hw.kind == LOCOMOTN ? (low[0] >> 2 & 0x1F) | (low[0] & 1) << 5 | (low[0] >> 1 & 0x40) : low[0] >> 2;
		const uint8_t* const dots = &hw.sprites.dots[tile % hw.sprites.count * 256];
		for (int y = 0; y < 16; y++) {
			for (int x = 0; x < 16; x++) {
				int const u = left + x, v = top + y;
				unsigned const pen = (high[1] & 0x3Fu) * 4 + dots[(turnY ? 15 - y : y) * 16 + (turnX ? 15 - x : x)];
				if (u < 0 || u >= (int) hw.width || v < 0 || v >= HEIGHT || !hw.color[pen]) {
					continue;
				}
				uint8_t* const mark = &marks[v * WIDTH + u];
				if (!*mark) {
					pens[v * WIDTH + u] = (uint16_t) pen;
				}
				*mark |= TAKEN;
			}
		}
	}
}

// The shots, before the sprites with their own colors; and once more after them, where they turn what is there over to the colors' other half
static void shotsDraw(bool again, uint32_t* colors) {
	for (unsigned n = hw.firstSprite; n < SHOTS; n++) {
		uint8_t const what = board.shots[n & 15];
		bool const namco = hw.kind == NAMCO;
		int const left = board.video[0x20 + n] + (~what & (namco ? 1 : 8)) * (namco ? 0x100 : 0x20) - (namco && board.turned ? 3 : 0);
		int const top = (hw.kind == LOCOMOTN ? 252 : 253) - board.video[UPPER + 0x20 + n] - TOP;
		const uint8_t* const dots = &hw.shots.dots[((namco ? what >> 1 & 7 : what & 7) ^ 7) * 16];
		for (int y = 0; y < 4; y++) {
			for (int x = 0; x < 4; x++) {
				int const u = left + x, v = top + y;
				uint8_t const dot = dots[y * 4 + x];
				if (dot == 3 || u < 0 || u >= (int) hw.width || v < 0 || v >= HEIGHT) {
					continue;
				}
				uint16_t* const pen = &pens[v * WIDTH + u];
				if (!again) {
					*pen = SHOT_PENS + dot;
				} else if (!arcMameLike) {
					colors[v * WIDTH + u] = hw.colors[hw.color[*pen] | 0x10];
				} else if (*pen < 0x10) {             // (MAME turns pens over, not their colors, and what has a higher one gets darker)
					*pen |= 0x10, colors[v * WIDTH + u] = hw.colors[hw.color[*pen]];
				} else if (*pen >= 0x20 && *pen < PENS) {
					uint32_t const color = hw.colors[hw.color[*pen]];
					colors[v * WIDTH + u] = (color >> 16) * 3 / 5 << 16 | (color >> 8 & 0xFF) * 3 / 5 << 8 | (color & 0xFF) * 3 / 5;
					*pen += PENS;
				}
			}
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t colors[WIDTH * HEIGHT];
	mapsDraw();
	shotsDraw(false, colors);
	spritesDraw();
	for (unsigned at = 0; at < WIDTH * HEIGHT; at++) {
		colors[at] = hw.colors[hw.color[pens[at]]];
	}
	shotsDraw(true, colors);
	for (unsigned i = 0; board.starry && i < hw.starCount; i++) {
		unsigned x = hw.stars[i].x, y = hw.stars[i].y;
		if (!((y ^ x >> 3) & 1) || y < TOP || y >= TOP + HEIGHT || x >= hw.width) {
			continue;
		}
		x = board.turned ? (255 - x) & 0x1FF : x, y = board.turned ? 255 - y : y;
		unsigned const at = (y - TOP) * WIDTH + x;
		if (x < hw.width && !hw.color[pens[at] % PENS]) {
			colors[at] = hw.colors[COLORS + hw.stars[i].color];
		}
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		memcpy(&arcPicture[y * hw.width], &colors[y * WIDTH], hw.width * sizeof(*colors));
	}
}

// --- Sound ---

static int32_t through(void* of, const int32_t level[3]) {
	unsigned const n = (unsigned) (uintptr_t) of;
	int32_t sum = 0;
	for (unsigned c = 0; c < 3; c++) {
		sum += arcPole(&board.filter[n][c], &hw.poles[board.caps[n] >> 2 * c & 3], level[c]);
	}
	return board.muted ? 0 : sum;
}

static uint8_t psgIn(unsigned port) {                  // the command, and the time that the program waits by
	static const uint8_t timer[10] = { 0x00, 0x10, 0x20, 0x30, 0x40, 0x90, 0xA0, 0xB0, 0xA0, 0xD0 };
	return port ? timer[(board.past + (uint64_t) arcZ80Now()) / 512 % 10] : board.latch;
}

static const struct PsgWiring wiring[PSGS] = { { .steps = PSG_STEPS, .in = psgIn }, { .steps = PSG_STEPS } };

static void psgUpTo(unsigned n, uint64_t ticks) {
	psgToThrough(&board.psg[n], &wiring[n], arcCycles(&board.stepClock, ticks), n ? &others : &notes, through, (void*) (uintptr_t) n);
}

static uint64_t audioNow(void) {
	return arcTicks(&board.audioClock, arcZ80Now());
}

static uint8_t audioRead(uint16_t at) {
	return (at >> 12) == 4 ? psgRead(&board.psg[0], &wiring[0]) : (at >> 12) == 6 ? psgRead(&board.psg[1], &wiring[1]) : 0;
}

static void audioWrite(uint16_t at, uint8_t data) {
	unsigned const n = at >> 13 & 1;
	switch (at >> 12) {
	case 3:
		for (unsigned i = 0; i < PSGS; i++) {
			psgUpTo(i, audioNow());
		}
		board.caps[1] = at & 0x3F, board.caps[0] = at >> 6 & 0x3F;
		break;
	case 4: case 6:
		psgUpTo(n, audioNow());
		psgWrite(&board.psg[n], &wiring[n], data);
		break;
	case 5: case 7: psgAddress(&board.psg[n], data); break;
	default: break;
	}
}

static void audioTaken(void) {
	board.audio.irq = 0;
}

static void audioTo(uint64_t ticks) {
	if (hw.kind != NAMCO && !audioRuns) {
		audioRuns = true;
		arcZ80Run(&board.audio, &audioBus, arcCycles(&board.audioClock, ticks));
		audioRuns = false;
	}
}

static void wsgUpTo(uint64_t ticks) {
	wsgTo(&board.wsg, hw.waves, arcCycles(&board.stepClock, ticks), &notes);
}

// --- The first processor ---

static uint8_t readOther(uint16_t at) {
	return at == 0xA000 || at == 0xA080 || at == 0xA100 || (at == 0xA180 && hw.kind != NAMCO) ? (uint8_t) *hw.in[at >> 7 & 3] : 0;
}

static void latchWrite(unsigned which, uint8_t on) {
	bool const namco = hw.kind == NAMCO;
	switch (which) {
	case 0:
		if (namco) {
			if (on && !board.bang) {
				arcSamplesTo(&board.recorded, (unsigned) (now() * SOUNDS / FRAME), SOUND_RATE, &recordings);
				arcSampleStart(&board.recorded, 0, 0, false);
			}
			board.bang = on;
		} else {
			audioTo(now());
			board.audio.irq |= on && !board.trigger;
			board.trigger = on;
		}
		break;
	case 1:
		board.asks = on;
		if (!on) {
			board.line = 0, board.cpu.irq = 0;
		}
		break;
	case 2:
		if (namco) {
			wsgUpTo(now());
			wsgOn(&board.wsg, on);
		} else {
			audioTo(now());
			for (unsigned n = 0; n < PSGS; n++) {
				psgUpTo(n, now());
			}
			board.muted = on;
		}
		break;
	case 3: board.turned = on; break;
	case 6:
		if (namco) {
			arcCoinLocks(1, !on);
		}
		break;
	case 7: board.starry = on && !namco; break;
	default: break;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	bool const namco = hw.kind == NAMCO;
	if (at == 0xA080) {
		board.kicked = 1, board.quiet = 0;
	} else if (at >= 0xA000 && at < (namco ? 0xA010 : 0xA100)) {
		board.shots[at & 15] = data;
	} else if (at == 0xA100 && !namco) {
		audioTo(now());
		board.latch = data;
	} else if (at >= 0xA100 && at < 0xA120 && namco) {
		wsgUpTo(now());
		wsgWrite(&board.wsg, at & 0x1F, data);
	} else if (at == 0xA130) {
		board.scrollX = data;
	} else if (at == 0xA140) {
		board.scrollY = data;
	} else if (at >= 0xA180 && at < 0xA188) {
		latchWrite(at & 7, data & 1);
	}
}

static void out(uint16_t port, uint8_t data) {
	if (!(port & 0xFF)) {
		board.vector = data;
		board.cpu.vector = data;
	}
}

// --- The board ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) TICKS / 2 * arcCpuPercent / 100, board.clock.base = TICKS;
	board.audioClock.hertz = AUDIO_HERTZ, board.audioClock.base = TICKS;
	bool const namco = hw.kind == NAMCO;                // a step of the WSG's, or of the PSGs'
	board.stepClock.hertz = namco ? WSG_HERTZ : AUDIO_HERTZ, board.stepClock.base = namco ? TICKS : TICKS * PSG_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.audioClock.rest %= board.audioClock.base, board.stepClock.rest %= board.stepClock.base;
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.audio);
	board.cpu.event = board.audio.event = INT64_MAX;
	wsgLoaded(&board.wsg);
	for (unsigned n = 0; n < PSGS; n++) {
		psgLoaded(&board.psg[n]);
		board.caps[n] &= 0x3F;
	}
	arcStreamLoaded(&notes);
	arcStreamLoaded(&others);
	arcStreamLoaded(&recordings);
	board.past %= TURN;
	board.asks &= 1, board.line &= 1, board.turned &= 1, board.starry &= 1, board.muted &= 1, board.trigger &= 1, board.bang &= 1, board.kicked &= 1,
		board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	arcTilesFree(&hw.shots);
	arcSamplesFree();
}

static void colorsLoad(const uint8_t* proms) {
	uint32_t const down = hw.kind == NAMCO ? 0 : 1000;
	struct ArcWire const wires[3] = { { 3, { 1000, 470, 220 }, down, 0 }, { 2, { 470, 220 }, 1000, 0 }, { 2, { 150, 100 }, 0, 0 } };
	uint8_t levels[3][256];
	arcWires(wires, hw.kind == NAMCO ? 2 : 3, levels);
	for (unsigned i = 0; i < COLORS; i++) {
		hw.colors[i] = (uint32_t) levels[0][proms[i] & 7] << 16 | (uint32_t) levels[0][proms[i] >> 3 & 7] << 8 | levels[1][proms[i] >> 6];
	}
	for (unsigned i = 0; i < STAR_COLORS && hw.kind != NAMCO; i++) {
		hw.colors[COLORS + i] = (uint32_t) levels[2][i & 3] << 16 | (uint32_t) levels[2][i >> 2 & 3] << 8 | levels[2][i >> 4];
	}
	for (unsigned i = 0; i < PENS; i++) {
		hw.color[i] = (uint8_t) (i < SHOT_PENS ? proms[0x20 + i] & 15 : i < STAR_PENS ? 0x10 + (i & 15) : COLORS + i - STAR_PENS);
	}
}

static void starsMake(void) {
	uint32_t shift = 0;
	for (unsigned at = 0; at < 256 * WIDTH; at++) {
		shift <<= 1, shift |= (~shift >> 17 ^ shift >> 5) & 1;  // (the bits after the shift)
		uint8_t const color = (uint8_t) (~shift >> 8 & 0x3F);
		if (!(shift >> 16 & 1) && (shift & 0xFE) == 0xFE && color && hw.starCount < STARS) {
			hw.stars[hw.starCount].x = at % WIDTH, hw.stars[hw.starCount].y = (uint8_t) (at / WIDTH), hw.stars[hw.starCount++].color = color;
		}
	}
}

static bool tilesLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("gfx1"), *const shots = arcMemory("gfx2");
	if (!tiles || !shots) {
		return false;
	}
	bool const namco = hw.kind == NAMCO;
	struct ArcLayout small = { .width = 8, .height = 8, .planes = 2, .count = tiles->size / 16, .step = 128, .plane = { 0, 4 } };
	struct ArcLayout large = { .width = 16, .height = 16, .planes = 2, .count = tiles->size / 64, .step = 512, .plane = { 0, 4 } };
	struct ArcLayout shot = { .width = 4, .height = 4, .planes = 2, .count = 8, .step = 128, .plane = { 6, 7 } };
	static const uint8_t columns[2][4] = { { 8, 16, 24, 0 }, { 8, 0, 24, 16 } };  // where four dots of a sprite's line are, in bytes
	if (!namco) {
		small.plane[0] = large.plane[0] = 4, small.plane[1] = large.plane[1] = 0;
	}
	for (unsigned i = 0; i < 16; i++) {
		small.x[i & 7] = (i & 7) < 4 ? 64 + (i & 3) : i & 3, small.y[i & 7] = 8 * (i & 7);
		large.x[i] = columns[!namco][i >> 2] * 8u + (i & 3), large.y[i] = 8 * (i & 7) + (i >> 3) * 256;
		shot.x[i & 3] = 8 * (i & 3), shot.y[i & 3] = 32 * (i & 3);
	}
	return arcTilesLoad(&hw.tiles, tiles, &small) && arcTilesLoad(&hw.sprites, tiles, &large) && arcTilesLoad(&hw.shots, shots, &shot);
}

static void polesMake(void) {                         // 1,000 ohms, 5,100 to ground, and .22 and .047 microfarads, each with a switch
	double const rate = (double) AUDIO_HERTZ / PSG_CLOCKS / PSG_STEPS, ohms = 1000.0 * 5100 / 6100;
	for (unsigned caps = 0; caps < WAYS; caps++) {
		double const farads = (caps & 1 ? 220e-9 : 0) + (caps & 2 ? 47e-9 : 0), part = farads > 0 ? 1 - exp(-1 / (ohms * farads * rate)) : 1;
		int32_t const b0 = (int32_t) lround(part * (1 << 28));
		hw.poles[caps] = (struct ArcPoleOf) { b0, 0, (1 << 28) - b0 };
	}
}

static bool load(char* problem, size_t size) {
	static const char* const names[] = { "bang", NULL };
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const audio = arcMemory("timeplt_audio:tpsound"), *const proms = arcMemory("proms");
	const struct ArcMemory* const waves = arcMemory("namco");
	memset(&hw, 0, sizeof(hw));
	hw.kind = !strcmp(set->machine, "rallyx") ? NAMCO : !strcmp(set->machine, "jungler") ? JUNGLER : LOCOMOTN;
	bool const namco = hw.kind == NAMCO, wide = namco || hw.kind == JUNGLER || !strcmp(set->machine, "tactcian");
	hw.width = wide ? WIDTH : 256, hw.firstSprite = strcmp(set->machine, "commsega") ? 0x14 : 0;
	if (!program || program->size < (namco ? 0x4000 : 0x8000) || !proms || proms->size < 0x120 || (namco ? !waves || waves->size < 0x100 : !audio || audio->size < 0x2000)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	if (!tilesLoad()) {
		unload();
		snprintf(problem, size, "Something of this set's picture (%s) is missing", set->machine);
		return false;
	}
	colorsLoad(proms->data);
	hw.waves = namco ? waves->data : NULL;
	hw.in[0] = arcPort("P1"), hw.in[1] = arcPort("P2"), hw.in[2] = arcPort(namco ? "DSW" : "DSW1"), hw.in[3] = arcPort("DSW2");
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arcZ80Map(&bus, 0x0000, namco ? 0x3FFF : 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x8FFF, board.video, board.video);
	arcZ80Map(&bus, 0x9800, 0x9FFF, board.work, board.work);
	memset(&audioBus, 0, sizeof(audioBus));
	if (namco) {
		bus.out = out;
		arcSamplesLoad("rallyx", names, problem, size);
	} else {
		starsMake();
		polesMake();
		audioBus.readOther = audioRead, audioBus.writeOther = audioWrite, audioBus.acknowledge = audioTaken;
		arcZ80Map(&audioBus, 0x0000, 0x1FFF, audio->data, NULL);
		for (unsigned at = 0x2000; at < 0x3000; at += AUDIO_RAM) {
			arcZ80Map(&audioBus, at, at + AUDIO_RAM - 1, board.audioRam, board.audioRam);
		}
	}

	arcOutput.width = hw.width, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) TICKS / FRAME, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.work, WORK, 0x9800 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.video, VIDEO, 0x8000 };
	arcWatched[2] = (struct ArcWork) { board.shots, sizeof(board.shots), 0xA000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	arcStreamPart(&others);
	arcStreamPart(&recordings);
	return true;
}

static void reset(void) {                             // its memories stay as they are
	arcZ80Reset(&board.cpu);
	arcZ80Reset(&board.audio);
	board.quiet = 0;
	for (unsigned i = 0; i < 8; i++) {
		latchWrite(i, 0);
	}
	board.latch = 0;
	for (unsigned n = 0; n < PSGS; n++) {
		for (unsigned i = 0; i < 14; i++) {
			psgAddress(&board.psg[n], (uint8_t) i);
			psgWrite(&board.psg[n], &wiring[n], 0);
		}
	}
}

static void power(void) {
	bool const namco = hw.kind == NAMCO;
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.audio);
	board.audio.vector = 0xFF;
	wsgPower(&board.wsg);
	arcSamplesPower(&board.recorded);
	double const rate = namco ? (double) WSG_HERTZ / WSG_STEPS : (double) AUDIO_HERTZ / PSG_CLOCKS / PSG_STEPS;
	arcStreamSet(&notes, rate, arcOutput.soundRate, namco ? 1.0 : 0.6);
	arcStreamSet(&others, rate, arcOutput.soundRate, 0.6);
	arcStreamSet(&recordings, SOUND_RATE, arcOutput.soundRate, 1.0);
	for (unsigned n = 0; n < PSGS; n++) {
		psgPower(&board.psg[n]);
	}
	reset();
	board.late = arcMameLike;                         // (MAME's screens start at a blank that nobody is told of)
}

static void frame(void) {
	bool const namco = hw.kind == NAMCO;
	clocksSet();
	if (!board.late) {
		if (board.kicked && ++board.quiet >= PATIENCE) {
			reset();
		}
		if (board.asks) {
			board.cpu.irq |= namco, board.cpu.nmi |= !namco && !board.line;
			board.line = 1;
		}
	}
	board.late = 0;
	int64_t const cycles = arcCycles(&board.clock, FRAME), sounds = arcCycles(&board.audioClock, FRAME), steps = arcCycles(&board.stepClock, FRAME);
	arcZ80Run(&board.cpu, &bus, blankCycles(&board.clock, FRAME, TICKS));
	show();

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	if (namco) {
		wsgUpTo(FRAME);
		arcSamplesTo(&board.recorded, SOUNDS, SOUND_RATE, &recordings);
		arcStreamMix(&recordings, sums, SOUNDS);
		wsgFrame(&board.wsg, steps);
	} else {
		audioTo(FRAME);
		for (unsigned n = 0; n < PSGS; n++) {
			psgUpTo(n, FRAME);
			psgFrame(&board.psg[n], steps);
		}
		arcStreamMix(&others, sums, SOUNDS);
	}
	arcStreamMix(&notes, sums, SOUNDS);
	arcSoundFinish(sums, SOUNDS);
	arcClockFrame(&board.clock, FRAME);
	arcClockFrame(&board.stepClock, FRAME);
	arcZ80Frame(&board.cpu, cycles);
	if (!namco) {
		arcClockFrame(&board.audioClock, FRAME);
		arcZ80Frame(&board.audio, sounds);
		board.past = (uint32_t) ((board.past + (uint64_t) sounds) % TURN);
	}
}

static void mode(void) {
}

const struct ArcBoard rallyxBoard = { "Namco's radar board of 1980 and Konami's after it", load, unload, power, frame, mode };

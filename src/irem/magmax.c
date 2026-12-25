/* Copyright (c) Takahiro Nogi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/magmax.cpp (BSD-3-Clause). */

// Nichibutsu's board of 1985 with a 68000: letters, 64 sprites, and a background that comes out of ROMs alone. Its upper half is a plain seen from
// above, whose every line a ROM stretches; its lower half is flat, and some of its colors cover the sprites. A Z80 has three AY-3-8910s, whose nine
// channels go to four amplifiers, each with a filter of its own and a switch that makes it half as loud.

#include "magmax.h"
#include "../filter.h"
#include "../psg.h"
#include "ncbcolors.h"

#include <stdio.h>
#include <string.h>

enum {
	LINE = 1000, LINES = 256, HERTZ = 60 * LINES * LINE,  // (60 Hz and 256 lines are MAME's guess)
	TICKS_FRAME = LINE * LINES, BLANK = 240, TOP = 16, WIDTH = 256, HEIGHT = 224,
	MAIN_HERTZ = 8000000, SOUND_HERTZ = 2500000, PSG_HERTZ = 1250000 / PSG_CLOCKS,
	PSGS = 3, PSG_STEPS = 3, AMPS = 4,
	PROGRAM = 0x14000, WORK = 0x800, TEXT = 0x400, LIST = 0x100, SOUND_RAM = 0x800,  // the RAMs of the 68000 in words
	SCENERY = 0x10000, STRETCH = 0, MAP = 0x4000, GRAPHICS = 0x8000, PLACES = 0x100,
	PENS_BODY = 0x10, PENS_SCENERY = 0x20,
};
#define PSG_RATE ((double) PSG_HERTZ / PSG_STEPS)
enum Port { PLAYER1, PLAYER2, SYSTEM, SWITCHES, PORTS };
enum View { TURNED = 4, BODY_BANK = 0x30, NO_SCENERY = 0x40 };  // bits of the picture's register

static struct {
	struct Arc68k cpu;
	struct ArcZ80 sound;
	struct ArcClock clock, soundClock, psgClock;
	struct Psg psg[PSGS];
	struct ArcPair round[2];                 // the first two amplifiers' filters, and the others'
	struct ArcPole last[2];
	int64_t rest;
	uint16_t work[WORK], text[TEXT], list[LIST];
	uint16_t view, across, down;
	uint8_t latch, flop, clear, loud;        // what the 68000 said; a flip-flop that the picture's lines set, and what an AY's port holds it at; the switches
	uint8_t late;
	uint8_t spare[5];
	uint8_t soundRam[SOUND_RAM];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* scenery;
	uint16_t places[PLACES];                 // for 64 dots of the background each: which part of its map, of its graphics and of its colors
	struct ArcTiles letters, bodies;
	uint32_t colors[NCB_COLORS];
	uint16_t letterPens[16], bodyPens[16][16];
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcStream tones;

// --- Drawing ---

enum { PLACE_MAP = 0x1F, PLACE_GRAPHICS = 0x20, PLACE_COLORS = 6 };  // bits of a place: the third is where its colors begin

// A line of the background as it comes out of the ROMs. Those colors of the flat half that cover the sprites are marked.
static void sceneryLine(unsigned y, uint16_t to[WIDTH]) {
	enum { COVERS = 0x8000 };
	unsigned const at = (board.down & 0xFF) + y, flat = at & 0x100;
	const uint8_t* const stretch = hw.scenery + STRETCH + ((at & 0x1FE) << 6);
	for (unsigned x = 0; x < WIDTH; x++) {
		unsigned across = (board.across & 0x3FFFu) + x;
		if (!flat) {
			across += x & 0x80 ? 0xFFu - stretch[x ^ 0xFF] : stretch[x] - 0xFFu;
		}
		unsigned const place = hw.places[across >> 6 & 0xFF];
		unsigned const tile = hw.scenery[MAP | flat << 5 | (place & PLACE_MAP) << 8 | (at & 0xF8) | (across >> 3 & 7)];
		unsigned const pair = hw.scenery[GRAPHICS + ((place & PLACE_GRAPHICS ? 0x4000 : 0) | flat << 5 | tile << 5 | (at & 7) << 2 | (across >> 1 & 3))];
		unsigned const dot = across & 1 ? pair >> 4 : pair & 15;
		to[x] = (uint16_t) (((PENS_SCENERY + (flat >> 1) + (place >> PLACE_COLORS << 4) + dot) & 0xFF) | (flat && dot >= 12 ? COVERS : 0));
	}
}

static struct ArcCell textCell(unsigned column, unsigned row) {
	static const uint16_t none[16] = { [0 ... 15] = ARC_CLEAR };
	unsigned const letter = board.text[row * 32 + column] & 0xFF;
	return (struct ArcCell) { letter, letter ? hw.letterPens : none, false, false };
}

static void bodiesDraw(struct ArcCanvas* c) {
	bool const turned = board.view & TURNED;
	for (const uint16_t* s = board.list; s < board.list + LIST; s += 4) {
		unsigned const up = s[0] & 0xFF, code = s[1] & 0xFF, how = s[2];
		if (!up) {
			continue;
		}
		int const x = (s[3] & 0xFF) - 0x80 + (how & 1 ? 256 : 0), y = 239 - (int) up;
		arcDraw(c, &hw.bodies, code + (code & 0x80 ? (board.view & BODY_BANK) * 8u : 0), hw.bodyPens[how >> 4 & 15], !(how & 4) == turned, !(how & 8) == turned,
			turned ? 239 - x : x, (turned ? 239 - y : y) - TOP);
	}
}

static void draw(void) {
	static uint16_t scenery[HEIGHT][WIDTH];
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turned = board.view & TURNED, bare = board.view & NO_SCENERY;
	arcCanvasStart(&c, 0);
	for (unsigned y = 0; y < HEIGHT && !bare; y++) {
		uint16_t line[WIDTH];
		sceneryLine(TOP + y, line);
		uint16_t *const to = scenery[turned ? HEIGHT - 1 - y : y], *const shown = dots + (turned ? HEIGHT - 1 - y : y) * WIDTH;
		for (unsigned x = 0; x < WIDTH; x++) {
			uint16_t const dot = line[turned ? WIDTH - 1 - x : x];
			to[x] = dot, shown[x] = dot & 0xFF;
		}
	}
	bodiesDraw(&c);
	for (unsigned y = 0, i = 0; y < HEIGHT && !bare; y++) {
		for (unsigned x = 0; x < WIDTH; x++, i++) {
			if (scenery[y][x] & 0x8000) {
				dots[i] = scenery[y][x] & 0xFF;
			}
		}
	}
	arcMap(&c, &hw.letters, 32, 32, 0, TOP, turned, turned, textCell);
	arcCanvasShow(&c, 0, 0, hw.colors);
}

// --- Sound ---

enum { SAMPLES = PSG_HERTZ / PSG_STEPS / 60 + 8 };
static int32_t amps[SAMPLES][AMPS];          // what comes to each amplifier in the samples that are being made
static unsigned playing, sample, have;
static int32_t loudness[16];                 // of an AY-3-8910's channel at each level, up to 32,768

static void listen(const uint8_t level[3], unsigned steps) {
	static const uint8_t route[PSGS][3] = { { 0, 1, 1 }, { 1, 1, 2 }, { 2, 3, 3 } };
	while (steps) {
		unsigned const part = steps < PSG_STEPS - have ? steps : PSG_STEPS - have;
		for (unsigned i = 0; i < 3 && sample < SAMPLES; i++) {
			amps[sample][route[playing][i]] += loudness[level[i] & 15] * (int32_t) part;
		}
		steps -= part, have += part;
		if (have == PSG_STEPS) {
			have = 0, sample++;
		}
	}
}

static void tonesTo(uint64_t now) {
	static const struct ArcPairOf round[2] = { { 1033028, -489756104, 225452759 }, { 16704185, -320882447, 119263730 } };  // 1,073 and 4,939 Hz
	static const struct ArcPoleOf last = { 44067645, 44067645, 180300165 };                                          // 3,215 Hz
	static const int32_t gains[AMPS] = { 39610, 18004, -18004, -18004 };  // in 2^-16: these two turn the wave over
	int64_t const step = arcCycles(&board.psgClock, now);
	for (playing = 0; playing < PSGS; playing++) {
		sample = have = 0;
		psgLevels(&board.psg[playing], PSG_STEPS, step, listen);
	}
	unsigned const count = sample < SAMPLES ? sample : SAMPLES;
	for (unsigned i = 0; i < count; i++) {
		int64_t sum = 0;
		for (unsigned a = 0; a < AMPS; a++) {
			int32_t const in = amps[i][a] / PSG_STEPS, out = a < 2 ? arcPair(&board.round[a], &round[a], in) : arcPole(&board.last[a - 2], &last, in);
			sum += (int64_t) out * (board.loud >> a & 1 ? gains[a] : gains[a] / 2);
			amps[i][a] = 0;
		}
		int32_t const y = arcBlock(&board.rest, 1 << 14, (int32_t) (sum >> 16));
		arcStreamAdd(&tones, y, y);
	}
}

static void switches(unsigned port, uint8_t data) {
	if (port) {
		board.clear = data & 1, board.flop &= board.clear;
	} else {
		board.loud = data & 15;
	}
}

static const struct PsgWiring wirings[PSGS] = { { .out = switches }, { 0 }, { 0 } };

static uint64_t soundNow(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

static uint8_t soundRead(uint16_t address) {
	if (address >> 13 == 2) {
		board.sound.irq = 0;
	}
	return 0;
}

static void soundWrite(uint16_t address, uint8_t data) {
	(void) data;
	if ((address & 0x7FFF) >> 13 == 2) {
		board.sound.irq = 0;
	}
}

static uint8_t soundIn(uint16_t port) {
	return (port & 0xFF) == 6 ? (uint8_t) (board.latch << 1 | board.flop) : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF, n = at >> 1;
	if (n < PSGS && at & 1) {
		tonesTo(soundNow());
		psgWrite(&board.psg[n], &wirings[n], data);
	} else if (n < PSGS) {
		psgAddress(&board.psg[n], data);
	}
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The 68000's bus ---

static void put(uint16_t* word, uint16_t data, uint16_t mask) {
	*word = (uint16_t) ((*word & ~mask) | (data & mask));
}

static uint16_t* place(uint32_t address) {   // the RAMs that are smaller than a page
	return address >= 0x20000 && address < 0x20800 ? &board.text[address >> 1 & (TEXT - 1)]
		: address >= 0x28000 && address < 0x28200 ? &board.list[address >> 1 & (LIST - 1)] : NULL;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	const uint16_t* const word = place(address);
	(void) mask;
	return word ? *word : address >= 0x30000 && address < 0x30008 ? (uint16_t) *hw.port[address >> 1 & 3] : 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	uint16_t* const word = place(address);
	if (word) {
		put(word, data, mask);
		return;
	}
	switch (address & ~1u) {
	case 0x30010: put(&board.view, data, mask); break;
	case 0x30012: put(&board.across, data, mask); break;
	case 0x30014: put(&board.down, data, mask); break;
	case 0x3001C:
		if (mask & 0xFF) {
			soundTo(arcTicks(&board.clock, arc68kNow()));
			board.latch = (uint8_t) data, board.sound.irq = 1;
		}
		break;
	case 0x3001E: arc68kIrq(&board.cpu, 0); break;
	default: break;
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ, board.psgClock.hertz = PSG_HERTZ;
	board.clock.base = board.soundClock.base = board.psgClock.base = HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.soundClock.rest %= HERTZ, board.psgClock.rest %= HERTZ;
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	for (unsigned i = 0; i < PSGS; i++) {
		psgLoaded(&board.psg[i]);
		board.psg[i].at = board.psg[0].at;   // (they run together)
	}
	arcStreamLoaded(&tones);
	board.flop &= 1, board.clear &= 1, board.late &= 1, board.loud &= 15;
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static void loudnessSet(void) {
	int32_t levels[32];
	psgLevelsAt(levels, false, 1000);
	for (unsigned i = 0; i < 16; i++) {
		loudness[i] = (int32_t) ((int64_t) (levels[i] - levels[0]) * 32768 / (levels[15] - levels[0]));
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW" };
	static const uint8_t order[4] = { 1, 0, 3, 2 };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const scenery = arcMemory("user1");
	const struct ArcMemory *const places = arcMemory("user2"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (strcmp(arcGame.set->machine, "magmax") || !program || program->size < PROGRAM || !sound || sound->size < 0x4000 || !scenery || scenery->size < SCENERY
			|| !places || places->size < 2 * PLACES || !proms || proms->size < NCB_LOOKUP + 0x100 || !ncbTiles(&hw.letters, "chars", 8)
			|| !ncbBodies(&hw.bodies, "sprites", order)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcWordsToHost(program->data, program->size);
	hw.scenery = scenery->data;
	for (unsigned i = 0; i < PLACES; i++) {
		unsigned const both = (places->data[i] & 15u) << 4 | (places->data[PLACES + i] & 15);
		hw.places[i] = (uint16_t) ((both & PLACE_MAP) | (both & 0x10 ? PLACE_GRAPHICS : 0) | both >> 5 << PLACE_COLORS);
	}
	ncbColors(proms->data, hw.colors);
	for (unsigned i = 0; i < 256; i++) {
		unsigned const color = proms->data[NCB_LOOKUP + i] & 15;
		hw.bodyPens[i >> 4][i & 15] = color == 15 ? ARC_CLEAR : (uint16_t) (PENS_BODY | color);
		hw.letterPens[i & 15] = (i & 15) == 15 ? ARC_CLEAR : (uint16_t) (i & 15);
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc68kMap(&bus, 0x00000, PROGRAM - 1, program->data, NULL);
	arc68kMap(&bus, 0x18000, 0x18FFF, board.work, board.work);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut;
	for (unsigned half = 0; half < 0x10000; half += 0x8000) {  // (A15 isn't connected)
		arcZ80Map(&soundBus, half, half + 0x3FFF, sound->data, NULL);
		for (unsigned i = 0; i < 0x2000; i += SOUND_RAM) {
			arcZ80Map(&soundBus, half + 0x6000 + i, half + 0x6000 + i + SOUND_RAM - 1, board.soundRam, board.soundRam);
		}
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = PSG_RATE;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.work, sizeof(board.work), 0x18000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.text, sizeof(board.text), 0x20000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.list, sizeof(board.list), 0x28000 };
	loudnessSet();
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&tones);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	for (unsigned i = 0; i < PSGS; i++) {
		psgPower(&board.psg[i]);
	}
	arcZ80Power(&board.sound);
	board.sound.vector = 0xFF, board.sound.event = INT64_MAX;
	arc68kPower(&board.cpu, &bus);
	arcStreamSet(&tones, PSG_RATE, PSG_RATE, 0.5);
	board.late = arcMameLike;                // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static const uint16_t sets[2] = { LINES - BLANK + 64, LINES - BLANK + 192 };  // the lines at which the flip-flop is set, from the blank on
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, 1);
	}
	board.late = 0;
	for (unsigned i = 0; i < 2; i++) {
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, sets[i] * LINE));
		soundTo(sets[i] * LINE);
		board.flop = board.clear;
	}
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	draw();
	tonesTo(TICKS_FRAME);
	unsigned const n = tones.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&tones, sums, n);
	arcSoundFinish(sums, n);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	int64_t const steps = arcClockFrame(&board.psgClock, TICKS_FRAME);
	for (unsigned i = 0; i < PSGS; i++) {
		psgFrame(&board.psg[i], steps);
	}
}

static void mode(void) {
}

const struct ArcBoard magmaxBoard = { "Nichibutsu's board for magmax", load, unload, power, frame, mode };

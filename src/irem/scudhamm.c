/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/scudhamm.cpp and jaleco_zoomspr.cpp (BSD-3-Clause). */

// Jaleco's machines with an arm to wrestle with (armchmp2), a pad to hit with a hammer (scudhamm), and two flags to raise and to lower (captflag, and
// vscaptfl for two players): a 68000, two of the Mega System's maps (jalmaps.h) with the driving games' sprites between them (jalbodies.h), two MSM6295s,
// and a converter for the lever or the hammer's blow. Nothing stands in for the motors: the arm's force is only taken into account in what the converter
// says, and the flags' places in what their switches say.

#include "scudhamm.h"
#include "../adc0804.h"
#include "../simd.h"
#include "jalbodies.h"
#include "jalmaps.h"
#include "msm6295.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 6000000, SLOW_HERTZ = 6082560, LINE = 396, LINES = 256, TICKS_FRAME = LINES * LINE, TOP = 16, BLANK = 240, BLANKED = 32,  // ticks are dots; lines
	SLICES = 2, WIDTH = 256, HEIGHT = 224, LAYERS = 2,
	MAIN_HERTZ = 12000000, OKI_HERTZ = 2000000, OKI_STEP = 44,       // (three of the output's samples to one of the MSM6295's)
	CONVERSION = ADC0804_CLOCKS * 75 / 8,                            // ticks; its clock of 640 kHz is a guess of MAME's
	WORK = 0x8000, COLORS = 0x4000, SAMPLES = 0x40000,               // words, words, bytes
	FLAG_LINE = 50, SAMPLES_HALF = 0x20000, PRIZE_SECONDS = 2,       // captflag's second interrupt, its samples' banks, and its prizes' motor
};
enum Kind { HAMMER, LEVER, FLAGS };
enum Port { IN0, IN1, IN2, ARM, SWITCHES, PORTS };
static const uint16_t mapColors[LAYERS] = { 0xF00, 0x2700 };

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, okiClock;
	struct Msm6295 oki[2];
	int64_t okiAt, mixAt;            // the clocks up to which they have played, and up to which it has gone out
	struct Adc0804 adc;
	struct JalMap maps[LAYERS];
	uint16_t more[LAYERS][JAL_MAP];  // the upper halves of the maps' RAMs, that no map shows
	uint16_t work[WORK], palette[COLORS];
	int64_t prizing;                 // since when the prizes' motor runs, in ticks
	int32_t before;                  // where the lever was, or the hammer
	uint16_t motor;
	uint16_t pulls[2];               // what the motors of the left and the right flag are told
	uint8_t flag[2];                 // and how high they are, 0 to 3
	uint8_t bank[2];                 // of the samples
	uint8_t asks, odd, late, prizes, spare[4];
	uint16_t keeps[16];              // (with a battery)
} board;
static struct {
	enum Kind kind;
	bool arm, two;                   // armchmp2; vscaptfl
	bool slow;                       // MAME's pictures of captflag, of which it shows 30 a second
	uint32_t hertz;
	const uint32_t* port[PORTS];
	struct JalMapWires maps[LAYERS];
	struct JalBodyWires bodies;
	const struct ArcMemory* samples[2];
} hw;
static struct Arc68kBus bus;
static struct ArcStream spoken[2];
static uint32_t hues[2 * COLORS];    // and those in the shadow
static uint16_t dots[LINES][WIDTH];

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static uint16_t input(enum Port port) {
	return (uint16_t) *hw.port[port];
}

static void put(uint16_t* word, uint16_t data, uint16_t mask) {
	*word = (uint16_t) ((*word & ~mask) | (data & mask));
}

// --- The picture ---

static void hueSet(unsigned at) {
	unsigned const c = board.palette[at];
	unsigned const red = (c >> 11 & 30) | (c >> 3 & 1), green = (c >> 7 & 30) | (c >> 2 & 1), blue = (c >> 3 & 30) | (c >> 1 & 1);
	unsigned const r = red << 3 | red >> 2, g = green << 3 | green >> 2, b = blue << 3 | blue >> 2;
	hues[at] = r << 16 | g << 8 | b;
	hues[at + COLORS] = r * 3 / 5 << 16 | g * 3 / 5 << 8 | b * 3 / 5;
}

static void mapDraw(unsigned l) {
	uint16_t row[WIDTH];
	for (unsigned y = TOP; y < TOP + HEIGHT; y++) {
		jalMapLine(&board.maps[l], &hw.maps[l], y, row, WIDTH);
		for (unsigned x = 0; x < WIDTH; x += 8) {
			Dots const dot = dotsLoad(row + x);
			dotsStore(dots[y] + x, dotsPick((Dots) ((dot & 15) != JAL_CLEAR), dot + (uint16_t) mapColors[l], dotsLoad(dots[y] + x)));
		}
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	memset(dots, 0, sizeof(dots));
	mapDraw(0);
	jalBodies(dots[0], TOP, TOP + HEIGHT, board.work + 0x4000, &hw.bodies, 0, 7);
	mapDraw(1);
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = hues[dots[y + TOP][x]];
		}
	}
}

// --- The converter ---

static uint8_t level(void) {         // how far it has moved since the last time: with the motor's force, or down
	int32_t const at = input(hw.arm ? ARM : IN1);
	if (!hw.arm && (at ^ board.before) & 0x4000) {     // (the pad's counter has gone once round)
		board.before += at < board.before ? -0x8000 : 0x8000;
	}
	int32_t const moved = at - board.before;
	board.before = at;
	return (uint8_t) (hw.arm ? ~(board.motor + moved) : moved < 0 ? 0 : moved > 0xFF ? 0xFF : moved);
}

static void convertTo(int64_t ticks) {
	if (board.adc.busy && ticks >= board.adc.done) {
		adc0804To(&board.adc, ticks, level());
	}
}

// --- The sound ---

static inline uint8_t okiByte(const struct ArcMemory* m, uint32_t at) {
	return at < m->size ? m->data[at] : 0;
}
static inline uint32_t okiAt(ptrdiff_t chip, uint32_t at) {
	return hw.kind != FLAGS ? at + board.bank[chip] * SAMPLES : at < SAMPLES_HALF ? at : at - SAMPLES_HALF + board.bank[chip] * SAMPLES_HALF;
}
#define MSM6295_NAME(x) scudOki##x
#define MSM6295_BUS const struct ArcMemory
#define MSM6295_ROM(m, s, a) okiByte((m), okiAt((s) - board.oki, (a)))
#include "msm6295.inc"

static void okiTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.okiClock, ticks), each = scudOkiDivider(&board.oki[0]);
	for (; board.okiAt + each <= until; board.okiAt += each) {
		for (unsigned i = 0; i < 2; i++) {
			int32_t loud = 0;
			if (!scudOkiRun(hw.samples[i], &board.oki[i], &loud, 1)) {
				loud = 0;
			}
			arcStreamAdd(&spoken[i], loud, loud);
		}
	}
}

// --- The 68000's bus ---

static void askSet(void) {
	arc68kIrq(&board.cpu, board.asks & 1 << 4 ? 4 : board.asks & 1 << 3 ? 3 : board.asks & 1 << 2 ? 2 : 0);
}

static void ask(int which) {         // it is kept until the 68000 takes it
	board.asks |= (uint8_t) (1 << which);
	askSet();
}

static void taken(int which) {
	board.asks &= (uint8_t) ~(1 << which);
	askSet();
}

static int okiOf(unsigned at) {      // which MSM6295 is at a port, or -1
	unsigned const from = hw.arm ? at & ~2u : at;  // (the arm's board has each at two places)
	return from == 0x14 ? 0 : from == 0x18 ? 1 : -1;
}

static uint16_t flagPorts(unsigned at) {
	static const uint8_t places[4] = { 1, 0, 2, 3 };   // the switches that a flag's arm closes
	unsigned const flags = places[board.flag[0]] | (unsigned) places[board.flag[1]] << 2;
	bool const fallen = board.prizes && (((int64_t) nowTicks() - board.prizing) / (PRIZE_SECONDS * (int64_t) hw.hertz) & 1);
	switch (at) {
	case 0x00: return input(IN2);
	case 0x08: return (uint16_t) ((input(IN0) & ~0x4000) | (fallen ? 0x4000 : 0));
	case 0x40: return hw.two ? input(SWITCHES) : (uint16_t) ((input(SWITCHES) & ~0xCF) | flags);
	case 0x44: return hw.two ? (uint16_t) ((input(IN1) & ~0xCF) | flags) : 0;
	default: return at >= 0x60 && at < 0x80 ? board.keeps[(at - 0x60) >> 1] : 0;
	}
}

static void flagPull(unsigned side, uint16_t data, uint16_t mask) {
	put(&board.pulls[side], data, mask);
	unsigned const pull = board.pulls[side], speed = pull >> 8;
	if (pull & 1 << 4) {                               // (MAME's reading of what the program sends)
		int const up = pull & 1 ? 1 : speed == 0xF5 ? 2 : speed == 0x01 ? -2 : speed >= 0xFB ? -1 : 1;
		int const to = board.flag[side] + (pull & 1 << 5 ? -up : up);
		board.flag[side] = (uint8_t) (to < 0 ? 0 : to > 3 ? 3 : to);
	}
}

static void flagWrite(unsigned at, uint16_t data, uint16_t mask) {
	unsigned const motors = hw.two ? 0x4C : 0x44;      // the left one's, and the right one's 4 above it
	if (at == 0 && mask & 0x00FF) {
		okiTo(nowTicks());
		board.bank[0] = (data + 1) & 7, board.bank[1] = ((data >> 4) + 1) & 7;
	} else if (at == 0x08 && mask & 0xFF00) {
		board.prizing = board.prizes ? board.prizing : (int64_t) nowTicks();
		board.prizes = data >> 12 & 1;
	} else if (at == motors || at == motors + 4) {
		flagPull(at != motors, data, mask);
	} else if (at >= 0x60 && at < 0x80) {
		put(&board.keeps[(at - 0x60) >> 1], data, mask);
	}
}

static uint16_t portRead(unsigned at) {
	int const chip = okiOf(at);
	if (chip >= 0) {
		okiTo(nowTicks());
		return scudOkiRead(&board.oki[chip]);
	} else if (hw.kind == FLAGS) {
		return flagPorts(at);
	} else if (at == (hw.arm ? 0x0Cu : 0x40u)) {
		convertTo((int64_t) nowTicks());
		return adc0804Read(&board.adc);
	} else if (hw.arm) {
		unsigned const lever = input(ARM) & 0xFF;     // its three switches: at both ends and around the middle
		unsigned const closed = (lever < 0x40 ? 1u : 0) | (lever > 0xC0 ? 2u : 0) | (lever > 0x60 && lever < 0xA0 ? 4u : 0);
		return at == 0x00 ? input(IN2) : at == 0x04 ? input(SWITCHES) : at == 0x08 ? (uint16_t) ((input(IN0) | 7) & ~closed) : at == 0x10 ? 0x11 : 0;
	}
	return at == 0x08 ? input(IN0) : at == 0x50 ? board.motor : at == 0x5C ? input(IN2) : 0;
}

static void portWrite(unsigned at, uint16_t data, uint16_t mask) {
	int const chip = okiOf(at);
	bool const low = mask & 0x00FF;
	if (chip >= 0) {
		if (low) {
			okiTo(nowTicks());
			scudOkiWrite(hw.samples[chip], &board.oki[chip], (uint8_t) data);
		}
	} else if (hw.kind == FLAGS) {
		flagWrite(at, data, mask);
	} else if (at == 0 && low) {
		okiTo(nowTicks());
		board.bank[0] = data & 3, board.bank[1] = data >> 4 & 3;
	} else if (at == (hw.arm ? 0x0Cu : 0x40u) && low) {
		int64_t const now = (int64_t) nowTicks();
		convertTo(now);
		adc0804Start(&board.adc, now, CONVERSION);
	} else if (at == (hw.arm ? 0x10u : 0x50u)) {
		convertTo((int64_t) nowTicks());
		put(&board.motor, data, mask);
	}                                                  // (the others are for lamps and coin counters)
}

static uint16_t* scroll(unsigned at) {
	unsigned const l = at < 6 ? 0 : at >= 0x100 && at < 0x106 ? 1 : LAYERS;
	return l < LAYERS ? &board.maps[l].scroll[at >> 1 & 3] : NULL;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	return address >> 8 == 0x1000 ? portRead(address & 0xFE) : 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	unsigned const page = address >> 12;
	if (page == 0x82) {
		uint16_t* const s = scroll(address & 0xFFE);
		if (s) {
			put(s, data, mask);
		}
	} else if (page >= 0xB8 && page < 0xC0) {
		unsigned const color = address >> 1 & (COLORS - 1);
		put(&board.palette[color], data, mask);
		hueSet(color);
	} else if (address >> 8 == 0x1000) {
		portWrite(address & 0xFE, data, mask);
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.okiClock.hertz = OKI_HERTZ;
	board.clock.base = board.okiClock.base = hw.hertz;
	board.clock.rest %= hw.hertz, board.okiClock.rest %= hw.hertz;
}

static void stateLoaded(void) {
	clocksSet();
	board.asks &= 0x1C, board.odd &= 1, board.late &= 1, board.adc.busy &= 1, board.prizes &= 1;
	board.prizing = board.prizing <= 2 * TICKS_FRAME && board.prizing > -(INT64_C(1) << 50) ? board.prizing : 0;
	board.adc.done = board.adc.done >= 0 && board.adc.done <= CONVERSION ? board.adc.done : 0;
	board.okiAt = board.okiAt <= 0 && board.okiAt > -165 ? board.okiAt : 0;
	board.mixAt = board.mixAt <= 0 && board.mixAt > -OKI_STEP ? board.mixAt : 0;
	for (unsigned i = 0; i < 2; i++) {
		scudOkiLoaded(&board.oki[i]);
		board.bank[i] &= hw.kind == FLAGS ? 7 : 3, board.flag[i] &= 3;
		arcStreamLoaded(&spoken[i]);
	}
	arc68kLoaded(&board.cpu);
	askSet();
	for (unsigned i = 0; i < COLORS; i++) {
		hueSet(i);
	}
}

static void unload(void) {
	arcTilesFree(&hw.bodies.tiles);
	for (unsigned l = 0; l < LAYERS; l++) {
		arcTilesFree(&hw.maps[l].tiles);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char *const tags[PORTS] = { "IN0", "IN1", "IN2", "ARM", "DSW" }, *const flagTags[PORTS] = { "BUTTONS", "BUTTONS2", "SW1_2", "", "SW01" };
	unload();
	hw.kind = !strcmp(arcGame.set->machine, "armchmp2") ? LEVER : !strcmp(arcGame.set->machine, "captflag") ? FLAGS : HAMMER;
	hw.arm = hw.kind == LEVER, hw.two = !strcmp(arcGame.set->init, "vscaptfl");
	hw.slow = hw.kind == FLAGS && arcMameLike, hw.hertz = hw.slow ? SLOW_HERTZ : HERTZ;
	if (hw.kind == HAMMER && strcmp(arcGame.set->machine, "scudhamm")) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	struct ArcMemory* const program = (struct ArcMemory*) arcMemory("maincpu");
	hw.samples[0] = arcMemory("oki1"), hw.samples[1] = arcMemory("oki2");
	bool const good = program && program->size >= 0x80000 && hw.samples[0] && hw.samples[1] && jalMapLoad(&hw.maps[0], "scroll0", 1, 4)
		&& jalMapLoad(&hw.maps[1], "scroll1", 1, 4) && jalBodiesLoad(&hw.bodies, 0x1800, 128, false);
	if (!good) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	arcWordsToHost(program->data, program->size);
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(hw.kind == FLAGS ? flagTags[i] : tags[i]);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arc68kMap(&bus, 0x000000, 0x07FFFF, program->data, NULL);
	for (uint32_t l = 0, at = 0xA0000; l < LAYERS; l++, at += 0x10000) {
		arc68kMap(&bus, at, at + 0x3FFF, board.maps[l].ram, board.maps[l].ram);
		if (hw.kind != HAMMER) {
			arc68kMap(&bus, at + 0x4000, at + 0x7FFF, board.more[l], board.more[l]);
		}
	}
	arc68kMap(&bus, 0x0B8000, 0x0BFFFF, board.palette, NULL);
	arc68kMap(&bus, 0x0F0000, 0x0FFFFF, board.work, board.work);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) hw.hertz / (hw.slow ? 2 * TICKS_FRAME : TICKS_FRAME), arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = (double) OKI_HERTZ / OKI_STEP;
	arcWork = (struct ArcWork) { ARC_BIG(board.work), sizeof(board.work), 0xF0000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.maps[0].ram, sizeof(board.maps[0].ram), 0xA0000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.maps[1].ram, sizeof(board.maps[1].ram), 0xB0000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.palette, sizeof(board.palette), 0xB8000 };
	if (hw.kind == FLAGS) {
		memset(board.keeps, 0, sizeof(board.keeps));
		arcKept = (struct ArcKept) { (uint8_t*) board.keeps, sizeof(board.keeps) };
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&spoken[0]), arcStreamPart(&spoken[1]);
	return true;
}

static void power(void) {
	uint16_t kept[16];
	memcpy(kept, board.keeps, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memcpy(board.keeps, kept, sizeof(kept));
	board.late = arcMameLike;
	board.bank[0] = board.bank[1] = hw.kind == FLAGS;
	clocksSet();
	for (unsigned l = 0; l < LAYERS; l++) {
		jalMapPower(&board.maps[l]);
	}
	for (unsigned i = 0; i < 2; i++) {
		scudOkiPower(&board.oki[i], true);
		arcStreamSet(&spoken[i], (double) OKI_HERTZ / scudOkiDivider(&board.oki[i]), arcOutput.soundRate, 0.5 * 16);
	}
	board.before = input(hw.arm ? ARM : IN1);
	arc68kPower(&board.cpu, &bus);
	for (unsigned i = 0; i < COLORS; i++) {
		hueSet(i);
	}
}

// --- Running ---

static void soundOut(uint32_t length) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	okiTo(length);
	unsigned const n = (unsigned) ((arcCycles(&board.okiClock, length) - board.mixAt) / OKI_STEP);
	board.mixAt += n * OKI_STEP;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&spoken[0], sums, n), arcStreamMix(&spoken[1], sums, n);
	arcSoundFinish(sums, n);
}

static void flagsFrame(void) {                         // from one blank's start, when the last picture is made, to the next one's
	unsigned const step = hw.slow ? 2 * LINE : LINE;   // (its program makes one at every second blank, as scudhamm's does)
	uint32_t const length = LINES * step;
	clocksSet();
	for (unsigned line = 0; line < LINES; line++) {
		if (!board.odd && line == 0 && !board.late) {
			ask(2);
		} else if (!board.odd && line == LINES - BLANK + FLAG_LINE) {
			ask(3);
		}
		for (unsigned i = 1; i <= SLICES; i++) {
			arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, line * step + i * step / SLICES));
		}
	}
	board.late = 0, board.odd = !hw.slow && !board.odd;
	draw();
	soundOut(length);
	board.prizing = board.prizes ? board.prizing - length : 0;
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, length));
	int64_t const passed = arcClockFrame(&board.okiClock, length);
	board.okiAt -= passed, board.mixAt -= passed;
}

static void frame(void) {                              // from the blank's end, when the picture is made, to the next one's
	uint32_t const length = board.late ? BLANKED * LINE : TICKS_FRAME;  // (MAME's screens start with a blank, that nobody is told of)
	if (hw.kind == FLAGS) {
		flagsFrame();
		return;
	}
	clocksSet();
	for (unsigned line = board.late ? BLANK : TOP; line < BLANK + BLANKED; line++) {
		uint64_t const start = length - (BLANK + BLANKED - line) * LINE;
		if (!board.odd && !board.late && (line == BLANK || line == TOP)) {  // (every second frame: first 2, then 4)
			ask(line == BLANK ? 4 : 2);
		}
		for (unsigned i = 1; i <= SLICES; i++) {
			arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, start + i * LINE / SLICES));
		}
	}
	board.odd ^= !board.late, board.late = 0;
	draw();
	soundOut(length);
	convertTo(length);
	board.adc.done = board.adc.busy ? board.adc.done - length : 0;
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, length));
	int64_t const passed = arcClockFrame(&board.okiClock, length);
	board.okiAt -= passed, board.mixAt -= passed;
}

static void mode(void) {
}

const struct ArcBoard scudhammBoard = { .name = "scudhamm", .load = load, .unload = unload, .power = power, .frame = frame, .mode = mode };

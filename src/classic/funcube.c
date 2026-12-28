/* Copyright (c) Luca Elia, David Haywood, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/funcube.cpp, funcube_touchscreen.cpp (BSD-3-Clause). */

// Namco's boards for touch panels that pay out: a TMP68301 or, on the later ones, a ColdFire, with the DX-101 for the picture and an MSM9810 for the sound.
// An H8/3007 has the panel, the coins and the lamps, and shares a small memory with the first.

#include "funcube.h"
#include "../coldfire.h"
#include "../h83007.h"
#include "../msm9810.h"
#include "../tmp68301.h"
#include "../x1020.h"

#include <stdio.h>
#include <string.h>

enum {
	RATE = 60, SOUND_RATE = 48000, LINES = 512, DOTS = 512, TICKS_DOT = 10, TICKS_LINE = DOTS * TICKS_DOT, TICKS_FRAME = LINES * TICKS_LINE,
	TICKS_SECOND = RATE * TICKS_FRAME, TICKS_BLANK = TICKS_SECOND / 400,  // (2,500 us: MAME's guess)
	WIDTH = 320, HEIGHT = 240, SLICES = 128, DOG_SECONDS = 3,
	SHARED = 0x180, PANEL_BITS = 9600, PANEL_LOOKS = 200, PANEL_BYTES = 4, FRAME_BITS = 10, SUB_HERTZ = 14745600, SOUND_HERTZ = 4096000,
	COIN_CYCLES = SUB_HERTZ / 100, PANEL_SERIAL = 1,
};
enum { VIDEO = 0x800000, VIDEO_COLORS = 0x840000, VIDEO_REGS = 0x860000, SHARED_AT = 0xC00000, SHARED_SPACE = 2 * SHARED, SUB_SHARED = 0x200000 };
enum { PIN_BLANK, PIN_LINE, BLANK_LEVEL = 1 };
enum { MEDAL_FRAMES = 20 };               // from one medal the hopper pays to the next
#define NEVER INT64_MAX

static struct {
	struct Arc68k cpu;                // the first board's,
	struct Tmp68301 own;
	struct Coldfire fire;             // and the others'
	struct H83007 sub;
	struct ArcClock clock, subClock, soundClock, mixClock;
	struct Msm9810 voices;
	struct X1020 video;
	int64_t subFrom;                  // the H8's clock at the frame's start
	int64_t coinFrom;                 // and when a coin fell in; 0: none does
	int64_t line, blank, dog;         // when the DX-101 asks, the blank ends and the watchdog resets the board, or NEVER; in ticks
	int64_t looks, bit;               // when the panel is looked at next, and when its next bit is on its line
	uint32_t frames;
	uint16_t colors[0x8000];
	uint8_t shared[SHARED];
	uint8_t outputs, touched;
	uint8_t message[PANEL_BYTES], bits;  // what the panel says, and how many of its bits are out
	uint8_t replan, late;
	uint8_t medal;                    // one is passing the hopper's eye
	uint8_t spare[6];
} board;
static uint16_t memory[0x8000];
static struct {
	bool later;                       // a ColdFire's
	struct X1020Rom tiles;
	struct Msm9810Rom samples;
	const uint32_t *debug, *switches, *battery, *touch, *touchX, *touchY;
} hw;
static uint16_t picture[HEIGHT][X1020_WIDTH];
static int drawn;
static uint32_t shades[0x8000];
static struct Arc68kBus bus;
static struct ColdfireBus fireBus;
static struct H83007Bus subBus;
static struct ArcStream voices;

static uint64_t now(void) {
	return arcTicks(&board.clock, hw.later ? coldfireNow() : arc68kNow());
}
static void stop(void) {
	board.replan = 1;
	if (!hw.later) {
		arc68kStop();
	}
}

// --- Sound ---

static void soundTo(uint64_t ticks) {
	msm9810To(&board.voices, &hw.samples, arcCycles(&board.soundClock, ticks), &voices);
}
static void soundWrite(unsigned reg, uint8_t data) {
	soundTo(now());
	if (reg) {
		msm9810Data(&board.voices, data);
	} else {
		msm9810Command(&board.voices, &hw.samples, data);
	}
}
static uint8_t soundRead(void) {
	soundTo(now());
	return msm9810Read(&board.voices);
}

// --- The picture ---

static void pictureTo(int line) {
	if (line > drawn) {
		x1020Draw(&board.video, &hw.tiles, drawn, line, WIDTH + 1, picture);
		drawn = line;
	}
}
static void pictureShow(void) {
	if (arcPictureSkipped) {
		return;
	}
	unsigned const first = hw.later ? 0 : 1;
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = shades[board.colors[picture[y][x + first] & 0x7FFF] & 0x7FFF];
		}
	}
}
static unsigned lineAt(uint64_t ticks) {
	return (unsigned) (HEIGHT + (ticks + TICKS_DOT / 2) / TICKS_LINE) % LINES;
}
static void linePlan(uint64_t ticks) {  // (as seta2.c's)
	unsigned const line = board.video.regs[X1020_LINE] % LINES;
	uint64_t const dot = (ticks + TICKS_DOT / 2) % TICKS_LINE / TICKS_DOT;
	uint64_t at = (uint64_t) ((line + LINES - HEIGHT) % LINES) * TICKS_LINE + (line == lineAt(ticks) ? (dot + DOTS / 2) * TICKS_DOT : 0);
	while (at <= ticks + TICKS_DOT / 2) {
		at += TICKS_FRAME;
	}
	board.line = (int64_t) at;
}
static void videoWrite(unsigned reg, uint16_t data, uint16_t mask) {
	uint64_t const ticks = now();
	x1020Write(&board.video, reg, data, mask);
	if (reg == X1020_ASKS && !hw.later) {
		linePlan(ticks);
		stop();
	}
}

// --- What both kinds have at the same or at other places ---

static void dogKicked(void) {
	board.dog = (int64_t) now() + (int64_t) DOG_SECONDS * TICKS_SECOND;
}
static uint16_t debugRead(void) {  // (a lever moves a mark in the tests, a step every third picture)
	return (uint16_t) (*hw.debug | (board.frames % 3 ? 0 : 0x3F));
}
static uint8_t batteryPin(void) {
	return (uint8_t) *hw.battery;
}

// --- The TMP68301's bus ---

static struct Tmp68301Port const port = { NULL, NULL };

static void asks(void) {
	arc68kIrq(&board.cpu, tmp68301Level(&board.own));
}
static int vector(int level) {
	(void) level;
	int const n = tmp68301Vector(&board.own);
	if ((n & 0x1F) == PIN_LINE) {  // (it stays on until it is taken)
		tmp68301Pin(&board.own, PIN_LINE, false);
	}
	asks();
	return n;
}
static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	if (at >= TMP68301_AT) {
		tmp68301To(&board.own, arc68kNow());
		uint16_t const data = tmp68301Read(&board.own, &port, at, arc68kNow());
		asks();
		return data;
	} else if (at - VIDEO_REGS < 2 * X1020_REGS) {
		return board.video.regs[(at - VIDEO_REGS) / 2];
	} else if (at - SHARED_AT < SHARED_SPACE) {
		return board.shared[(at - SHARED_AT) / 2];
	}
	switch (at) {
	case 0x400002: return debugRead();
	case 0x400006: dogKicked(); return 0;
	case 0x500000: return soundRead();
	}
	return 0;
}
static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at >= TMP68301_AT) {
		tmp68301To(&board.own, arc68kNow());
		tmp68301Write(&board.own, &port, at, data, mask, arc68kNow());
		asks();
		stop();
	} else if (at - VIDEO_REGS < 2 * X1020_REGS) {
		videoWrite((at - VIDEO_REGS) / 2, data, mask);
	} else if (mask & 0xFF) {
		if (at - SHARED_AT < SHARED_SPACE) {
			subBus.changes += board.shared[(at - SHARED_AT) / 2] != (uint8_t) data;
			board.shared[(at - SHARED_AT) / 2] = (uint8_t) data;
		} else if ((at & ~2u) == 0x500000) {
			soundWrite(at >> 1 & 1, (uint8_t) data);
		}
	}
}

// --- The ColdFire's ---

static uint32_t fireRead(uint32_t at, uint32_t mask) {
	if (at - VIDEO_REGS < 2 * X1020_REGS) {
		unsigned const reg = (at - VIDEO_REGS) / 2;
		return (uint32_t) board.video.regs[reg] << 16 | board.video.regs[reg + 1];
	} else if (at - SHARED_AT < SHARED_SPACE) {
		unsigned const to = (at - SHARED_AT) / 2;
		return (uint32_t) board.shared[to] << 16 | board.shared[to + 1];
	}
	switch (at) {
	case 0x500000: return debugRead();
	case 0x500004: dogKicked(); return 0;
	case 0x600000: return mask & 0xFF0000 ? (uint32_t) soundRead() << 16 : 0;
	}
	return 0;
}
static void fireWrite(uint32_t at, uint32_t data, uint32_t mask) {
	if (at - VIDEO_REGS < 2 * X1020_REGS) {
		unsigned const reg = (at - VIDEO_REGS) / 2;
		if (mask >> 16) {
			videoWrite(reg, (uint16_t) (data >> 16), (uint16_t) (mask >> 16));
		}
		if (mask & 0xFFFF) {
			videoWrite(reg + 1, (uint16_t) data, (uint16_t) mask);
		}
		return;
	}
	for (unsigned half = 0; half < 2; half++) {
		unsigned const shift = half ? 0 : 16;
		if (mask >> shift & 0xFF) {
			uint8_t const byte = (uint8_t) (data >> shift);
			if (at - SHARED_AT < SHARED_SPACE) {
				subBus.changes += board.shared[(at - SHARED_AT) / 2 + half] != byte;
				board.shared[(at - SHARED_AT) / 2 + half] = byte;
			} else if (at == 0x600000) {
				soundWrite(half, byte);
			}
		}
	}
}

// --- The H8's ---

static uint8_t subRead(uint32_t at) {
	return at - SUB_SHARED < SHARED ? board.shared[at - SUB_SHARED] : 0;
}
static void subWrite(uint32_t at, uint8_t data) {
	if (at - SUB_SHARED < SHARED) {
		board.shared[at - SUB_SHARED] = data;
	}
}
static uint8_t coinsRead(void) {  // a coin passes two eyes
	uint8_t const data = (uint8_t) *hw.switches;
	uint8_t first = 1, second = 1;
	if (board.coinFrom) {
		int64_t const since = board.sub.clock - board.coinFrom;
		if (since < COIN_CYCLES / 2) {
			first = 0;
		} else if (since < COIN_CYCLES) {
			second = 0;
		} else {
			board.coinFrom = 0;
		}
	} else if (!(data & 1)) {
		board.coinFrom = board.sub.clock;
	}
	uint8_t const hopper = arcMameLike ? !(board.outputs & 1) && !(board.frames % MEDAL_FRAMES) : board.medal;
	return (uint8_t) ((data & ~7) | hopper << 2 | second << 1 | first);
}
static uint8_t subIn(enum H83007Port n) {
	switch (n) {
	case H83007_P4: return !hw.later && *hw.battery ? 0x40 : 0;
	case H83007_P7: return coinsRead();
	case H83007_PA: return board.outputs;
	default: return 0xFF;
	}
}
static bool subStill(enum H83007Port n) {
	return n != H83007_P7 || (!board.coinFrom && *hw.switches & 1);  // (a coin that passes is timed)
}
static void subOut(enum H83007Port n, uint8_t data) {
	if (n == H83007_PA) {
		board.outputs = data;
	}
}

// The panel says at 9600 baud when a finger comes, where it is, and when it goes
static void panelLook(void) {
	uint8_t const touched = *hw.touch & 1;
	if (touched != board.touched) {
		board.touched = touched;
		board.message[0] = touched ? 0xFE : 0xFD;
		board.message[1] = (uint8_t) *hw.touchX, board.message[2] = (uint8_t) *hw.touchY;
		board.message[3] = 0xFF;
		board.bits = 0;
		board.bit = board.looks + TICKS_SECOND / PANEL_BITS;
	}
	board.looks += TICKS_SECOND / PANEL_LOOKS;
}
static void panelBit(void) {
	unsigned const at = board.bits % FRAME_BITS;
	bool const level = !at ? false : at == FRAME_BITS - 1 ? true : board.message[board.bits / FRAME_BITS] >> (at - 1) & 1;
	h83007Line(&board.sub, PANEL_SERIAL, level);
	board.bit = ++board.bits < PANEL_BYTES * FRAME_BITS ? board.bit + TICKS_SECOND / PANEL_BITS : NEVER;
}
static void subTo(int64_t ticks) {
	for (;;) {
		int64_t const next = board.looks < board.bit ? board.looks : board.bit;
		int64_t const to = next < ticks ? next : ticks;
		h83007Run(&board.sub, &subBus, board.subFrom + arcCycles(&board.subClock, (uint64_t) to));
		if (next > ticks) {
			return;
		} else if (board.bit <= board.looks) {
			panelBit();
		} else {
			panelLook();
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	enum { CRYSTAL = 50000000, PARTS = 3, LATER_CRYSTAL = 25447000 };
	uint64_t const hertz = hw.later ? LATER_CRYSTAL : CRYSTAL, parts = (uint64_t) TICKS_SECOND * (hw.later ? 1 : PARTS);
	arcClockRate(&board.clock, hertz * arcCpuPercent, parts * 100);
	arcClockRate(&board.subClock, SUB_HERTZ, TICKS_SECOND);
	arcClockRate(&board.soundClock, SOUND_HERTZ / MSM9810_STEP, TICKS_SECOND);
	arcClockRate(&board.mixClock, SOUND_RATE, TICKS_SECOND);
}
static void stateLoaded(void) {
	enum { LONGEST = DOG_SECONDS + 1 };
	clocksSet();
	if (hw.later) {
		coldfireLoaded(&board.fire);
	} else {
		arc68kLoaded(&board.cpu);
		tmp68301Loaded(&board.own);
	}
	msm9810Loaded(&board.voices);
	arcStreamLoaded(&voices);
	int64_t* const times[] = { &board.line, &board.blank, &board.dog, &board.bit };
	for (unsigned i = 0; i < sizeof(times) / sizeof(times[0]); i++) {
		*times[i] = *times[i] >= 0 && *times[i] <= (int64_t) LONGEST * TICKS_SECOND ? *times[i] : NEVER;
	}
	board.looks = board.looks < 0 || board.looks > TICKS_FRAME ? 0 : board.looks;
	if (board.bits >= PANEL_BYTES * FRAME_BITS) {    // (all are out)
		board.bits = PANEL_BYTES * FRAME_BITS, board.bit = NEVER;
	}
	board.late &= 1, board.medal &= 1, board.replan = 0;
}
static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}
static void mapMake(struct ArcMemory* program) {
	memset(&bus, 0, sizeof(bus));
	memset(&fireBus, 0, sizeof(fireBus));
	uint16_t* const ram = board.video.ram;
	uint32_t const last = (uint32_t) program->size - 1;
	if (hw.later) {
		fireBus.readOther = fireRead, fireBus.writeOther = fireWrite, fireBus.pins = batteryPin;
		coldfireMap(&fireBus, 0, last, program->data, NULL);
		coldfireMap(&fireBus, 0x200000, 0x20FFFF, memory, memory);
		coldfireMap(&fireBus, VIDEO, VIDEO + X1020_RAM - 1, ram, ram);
		coldfireMap(&fireBus, VIDEO_COLORS, VIDEO_COLORS + 0xFFFF, board.colors, board.colors);
	} else {
		bus.readOther = readOther, bus.writeOther = writeOther, bus.vector = vector;
		arc68kMap(&bus, 0, last, program->data, NULL);
		arc68kMap(&bus, 0x200000, 0x20FFFF, memory, memory);
		arc68kMap(&bus, VIDEO, VIDEO + X1020_RAM - 1, ram, ram);
		arc68kMap(&bus, VIDEO_COLORS, VIDEO_COLORS + 0xFFFF, board.colors, board.colors);
	}
}

// Without what the programs ask of a small processor for their protection, which nobody has read
static void guardLeft(uint16_t* program) {
	static const struct { const char* init; uint32_t at, data; } changes[] = {
		{ "funcube2", 0x00A5C, 0x4E713E3C }, { "funcube2", 0x00A74, 0x4E713E3C }, { "funcube2", 0x00A8C, 0x4E7141F9 },
		{ "funcube3", 0x008BC, 0x4A804E71 }, { "funcube3", 0x19F0C, 0x4E714E71 }, { "funcube3", 0x19FB8, 0x4E714E71 },
	};
	for (unsigned i = 0; i < sizeof(changes) / sizeof(changes[0]); i++) {
		if (!strcmp(arcGame.set->init, changes[i].init)) {
			program[changes[i].at / 2] = (uint16_t) (changes[i].data >> 16);
			program[changes[i].at / 2 + 1] = (uint16_t) changes[i].data;
		}
	}
}

static bool load(char* problem, size_t size) {
	struct ArcMemory *const program = arcMemory("maincpu"), *const sub = arcMemory("sub"), *const tiles = arcMemory("video"), *const samples = arcMemory("oki");
	memset(&hw, 0, sizeof(hw));
	hw.later = !strcmp(arcGame.set->machine, "funcube2");
	if (!program || program->size != 0x80000 || !sub || sub->size != 0x20000 || !tiles || !tiles->size || !samples || !samples->size
			|| (!hw.later && strcmp(arcGame.set->machine, "funcube"))) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcWordsToHost(program->data, program->size);
	guardLeft((uint16_t*) (void*) program->data);
	x1020Load(&hw.tiles, tiles->data, tiles->size);
	hw.samples = (struct Msm9810Rom) { samples->data, (uint32_t) samples->size };
	subBus = (struct H83007Bus) { sub->data, (uint32_t) sub->size - 1, subRead, subWrite, subIn, subOut, subStill, 0 };
	hw.debug = arcPort("DEBUG"), hw.switches = arcPort("SWITCH"), hw.battery = arcPort("BATTERY");
	hw.touch = arcPort("TOUCH_BTN"), hw.touchX = arcPort("TOUCH_X"), hw.touchY = arcPort("TOUCH_Y");
	for (unsigned i = 0; i < sizeof(shades) / sizeof(shades[0]); i++) {
		unsigned const r = i >> 10, g = i >> 5 & 31, b = i & 31;
		shades[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	mapMake(program);
	memset(board.shared, 0, sizeof(board.shared));
	arcKept = (struct ArcKept) { board.shared, sizeof(board.shared) };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = RATE;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(memory), sizeof(memory), 0x200000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video.ram, sizeof(board.video.ram), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.video.regs, sizeof(board.video.regs), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(memory, sizeof(memory), NULL);
	arcStreamPart(&voices);
	return true;
}

// --- Running ---

static void power(void) {
	uint8_t shared[SHARED];
	memcpy(shared, board.shared, sizeof(shared));
	memset(&board, 0, sizeof(board));
	memcpy(board.shared, shared, sizeof(shared));
	memset(memory, 0, sizeof(memory));
	clocksSet();
	x1020Power(&board.video);
	msm9810Power(&board.voices);
	arcStreamSet(&voices, (double) SOUND_HERTZ / MSM9810_STEP, SOUND_RATE, 0.8 * MSM9810_LEVEL);
	h83007Power(&board.sub);
	tmp68301Power(&board.own);
	if (hw.later) {
		coldfirePower(&board.fire, &fireBus);
	} else {
		arc68kPower(&board.cpu, &bus);
	}
	board.line = board.blank = board.dog = board.bit = NEVER;
	board.looks = TICKS_SECOND / PANEL_LOOKS;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void restart(void) {
	board.dog = NEVER;
	if (hw.later) {
		coldfireReset(&board.fire, &fireBus);
	} else {
		tmp68301Reset(&board.own);
		arc68kReset(&board.cpu, &bus);
	}
}

static int64_t sooner(int64_t a, int64_t b) {
	return a < b ? a : b;
}
static void firstTo(int64_t ticks) {
	int64_t const until = arcCycles(&board.clock, (uint64_t) ticks);
	if (hw.later) {
		coldfireRun(&board.fire, &fireBus, until);
		return;
	}
	while (board.cpu.clock < until) {
		arc68kRun(&board.cpu, &bus, sooner(until, tmp68301Next(&board.own)));
		tmp68301To(&board.own, board.cpu.clock);
		asks();
		if (board.replan) {  // (the chip's line may be sooner than `ticks` now)
			return;
		}
	}
}
static void blankSet(bool on) {
	if (hw.later) {
		coldfirePin(&board.fire, BLANK_LEVEL, on);
	} else {
		tmp68301Pin(&board.own, PIN_BLANK, on);
		asks();
	}
}

static void run(void) {
	for (unsigned slice = 1; slice <= SLICES; slice++) {
		int64_t const end = (int64_t) TICKS_FRAME / SLICES * slice;
		for (;;) {
			int64_t const next = sooner(sooner(end, board.line), sooner(board.blank, board.dog));
			board.replan = 0;
			firstTo(next);
			if (!hw.later && board.replan && board.cpu.clock < arcCycles(&board.clock, (uint64_t) next)) {
				continue;
			}
			if (board.blank <= next) {
				board.blank = NEVER;
				blankSet(false);
			}
			if (board.line <= next) {
				unsigned const at = lineAt((uint64_t) board.line);
				board.line = NEVER;
				if (board.video.regs[X1020_ASKS] & 1) {
					pictureTo(at < HEIGHT ? (int) at : 0);
					tmp68301Pin(&board.own, PIN_LINE, true);
					asks();
				}
			}
			if (board.dog <= next) {
				restart();
			}
			if (next == end) {
				break;
			}
		}
		subTo(end);
	}
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	board.frames++;
	subBus.changes++;
	board.medal = !(board.outputs & 1) && !(board.frames % MEDAL_FRAMES);   // (it goes on past the eye when the motor stops)
	if (!board.late) {
		board.blank = TICKS_BLANK;
		blankSet(true);
	}
	board.late = 0;
	run();
	pictureTo(HEIGHT);
	pictureShow();

	unsigned const samples = (unsigned) arcClockFrame(&board.mixClock, TICKS_FRAME);
	soundTo(TICKS_FRAME);
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&voices, sums, samples);
	arcSoundFinish(sums, samples);
	msm9810Frame(&board.voices, arcClockFrame(&board.soundClock, TICKS_FRAME));
	int64_t* const times[] = { &board.line, &board.blank, &board.dog, &board.bit };
	for (unsigned i = 0; i < sizeof(times) / sizeof(times[0]); i++) {
		*times[i] -= *times[i] == NEVER ? 0 : TICKS_FRAME;
	}
	board.looks -= TICKS_FRAME;
	board.subFrom += arcClockFrame(&board.subClock, TICKS_FRAME);
	int64_t const cycles = arcClockFrame(&board.clock, TICKS_FRAME);
	if (hw.later) {
		coldfireFrame(&board.fire, cycles);
	} else {
		arc68kFrame(&board.cpu, cycles);
		tmp68301Frame(&board.own, cycles);
	}
}

static void mode(void) {
}

const struct ArcBoard funcubeBoard = { "Namco's boards with a touch panel", load, unload, power, frame, mode };

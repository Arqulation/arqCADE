/* Copyright (c) Ville Laitinen, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sunelectronics/kangaroo.cpp (BSD-3-Clause). */

// Sun Electronics' board of 1981 and 1982 (TVG-1): two Z80s, two pictures of eight colors in RAM that a copier fills out of ROMs, and an
// AY-3-8910. The rear picture scrolls; the second half of each of its wide dots can be darker. kangaroo has an MB8841 as well, that starts the
// program and answers it.

#include "kangaroo.h"
#include "../mb88xx.h"
#include "../psg.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 10000000, CPU_HERTZ = HERTZ / 4, SOUND_HERTZ = HERTZ / 8,  // a tick is a dot
	LINE = 640, LINES = 260, BLANK = 248, TICKS_FRAME = LINE * LINES,
	STEPS = 3,                                        // of the AY-3-8910, to a sample
	WIDTH = 512, HEIGHT = 240, TOP = 8,
	WORK = 0x400, VIDEO = 0x4000, HALF = 0x2000,
};
enum Port { PLAYERS0, PLAYERS1, PLAYERS2, SWITCHES, PORTS };
enum Register { FROM = 0, TO = 2, SIZE = 4, START, SCROLL_Y, SCROLL_X, PLANES, CONTROL, SHADES, REGISTERS };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, stepClock, mcuClock;
	struct Psg psg;
	struct Mb88 mcu;
	uint32_t video[VIDEO];                            // four dots each, of eight bits: the rear picture's color in the lower four, the front one's above
	uint8_t work[WORK], soundWork[WORK];
	uint16_t protectionAt;                            // where the MB8841 reads its ROM
	uint8_t registers[REGISTERS];
	uint8_t command;
	uint8_t asked, answers[4];                        // what the program told the MB8841, and what its ports have
	uint8_t late;
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *sound, *blits, *protection;
	bool mcu, copy;
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream noise;
static int drawn;                                     // the lines that are, since the last blank

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Drawing ---

static void drawTo(int end) {
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t const shown[8] = { 0x000000, 0x0000FF, 0x00FF00, 0x00FFFF, 0xFF0000, 0xFF00FF, 0xFFFF00, 0xFFFFFF };
	end = end < HEIGHT ? end : HEIGHT;
	const uint8_t* const r = board.registers;
	unsigned const rearShade = (r[SHADES] & 0x28) >> 3 | 8, frontShade = (r[SHADES] & 7) | 8;
	unsigned const rearTurned = r[CONTROL] & 0x20 ? 0xFF : 0, frontTurned = r[CONTROL] & 0x10 ? 0xFF : 0;
	bool const rearOn = r[CONTROL] & 8, frontOn = r[CONTROL] & 4, rearFirst = !(r[CONTROL] & 2), frontFirst = !(r[CONTROL] & 1);
	for (; drawn < end; drawn++) {
		uint32_t* const to = arcPicture + drawn * WIDTH;
		unsigned const y = (unsigned) (TOP + drawn);
		const uint32_t* const rear = board.video + ((r[SCROLL_Y] + (y ^ rearTurned)) & 0xFF);
		const uint32_t* const front = board.video + (y ^ frontTurned);
		for (unsigned x = 0; x < WIDTH / 2; x++) {
			unsigned const rearX = (r[SCROLL_X] + (x ^ rearTurned)) & 0xFF, frontX = x ^ frontTurned;
			unsigned one = rear[rearX / 4 * 256] >> rearX % 4 * 8 & 15, two = front[frontX / 4 * 256] >> frontX % 4 * 8 >> 4 & 15;
			bool const showOne = rearOn && (rearFirst || !two), showTwo = frontOn && (frontFirst || !one);
			one = showOne ? one : 0, two = showTwo ? two : 0;
			to[2 * x] = shown[(one | two) & 7];
			// (8 is a dot at its full brightness)
			to[2 * x + 1] = shown[((one & (one & 8 ? 15 : rearShade)) | (two & (two & 8 ? 15 : frontShade))) & 7];
		}
	}
}

// A line is read as it begins: whatever changes now is seen from the next one on
static void changes(void) {
	drawTo((int) (nowTicks() / LINE) - (LINES - BLANK) - TOP + 1);
}

// Four dots at once: `data` has the lower bits of their colors in its lower half
static void dotsWrite(unsigned at, unsigned data, unsigned planes) {
	uint32_t spread = 0;
	for (unsigned i = 0; i < 4; i++) {
		spread |= ((data >> i & 1u) * 0x55 | (data >> i >> 4 & 1u) * 0xAAu) << 8 * i;
	}
	uint32_t const mask = (planes & 8 ? 0x30303030u : 0) | (planes & 4 ? 0xC0C0C0C0u : 0) | (planes & 2 ? 0x03030303u : 0) | (planes & 1 ? 0x0C0C0C0Cu : 0);
	board.video[at] = (board.video[at] & ~mask) | (spread & mask);
}

static void copy(void) {
	const uint8_t* const r = board.registers;
	unsigned from = r[FROM] | (unsigned) r[FROM + 1] << 8, to = r[TO] | (unsigned) r[TO + 1] << 8, planes = r[PLANES];
	// Both halves of a picture's color are written, whichever of them is asked for
	planes |= (planes & 0x0C ? 0x0C : 0) | (planes & 3 ? 3 : 0);
	for (unsigned y = 0; y <= r[START]; y++, to += 256) {
		for (unsigned x = 0; x <= r[SIZE]; x++, from++) {
			unsigned const at = (to + x) & (VIDEO - 1);
			dotsWrite(at, hw.blits[from & (HALF - 1)], planes & 5);
			dotsWrite(at, hw.blits[HALF + (from & (HALF - 1))], planes & 0x0A);
		}
	}
}

// --- The MB8841 ---

static uint8_t mcuReads(void) {
	unsigned data = 15;
	data &= board.answers[2] & 1 ? board.asked : 15u;
	data &= board.answers[3] & 1 ? 15u : hw.protection[board.protectionAt];
	return (uint8_t) data;
}

static uint8_t mcuIn(unsigned port) {
	return board.answers[port & 3];
}

static void mcuOut(unsigned port, uint8_t data) {
	unsigned const before = board.answers[3];
	board.answers[port & 3] = data;
	board.protectionAt = (uint16_t) ((board.protectionAt & 0xFF) | (board.answers[3] & 2) << 7);
	board.cpu.nmi |= (board.answers[3] & ~before) >> 3 & 1;
}

static void mcuAddress(uint8_t data, bool upper) {
	(void) upper;
	board.protectionAt = (board.protectionAt & 0x100) | data;
}

static struct Mb88Bus mcuBus = { .mask = 0x7FF, .k = mcuReads, .in = mcuIn, .out = mcuOut, .o = mcuAddress };

static void mcuTo(uint64_t ticks) {
	if (hw.mcu) {
		mb88Run(&board.mcu, &mcuBus, arcCycles(&board.mcuClock, ticks));
	}
}

// --- The Z80s' buses ---

static void bankSet(void) {
	arcZ80Map(&bus, 0xC000, 0xDFFF, hw.blits + (board.registers[PLANES] & 5 ? 0 : HALF), NULL);
}

static uint8_t readOther(uint16_t address) {
	switch (address >> 8) {
	case 0xE4: case 0xE5: case 0xE6: case 0xE7: return (uint8_t) *hw.port[SWITCHES];
	case 0xEC: case 0xED: case 0xEE: return (uint8_t) *hw.port[(address >> 8) - 0xEC];
	case 0xEF: mcuTo(nowTicks()); return board.answers[0];
	default: return 0;
	}
}

static void writeOther(uint16_t address, uint8_t data) {
	unsigned const at = address & 15;
	if ((address & 0xC000) == 0x8000) {
		changes();
		dotsWrite(address & (VIDEO - 1), data, board.registers[PLANES]);
	} else if ((address & 0xFC00) == 0xE800 && at < REGISTERS) {
		changes();
		board.registers[at] = data;
		if (at == START) {
			copy();
		} else if (at == PLANES) {
			bankSet();
		}
	} else if (address >> 8 == 0xEC) {
		arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, nowTicks()));
		board.command = data;
	} else if (address >> 8 == 0xEF) {
		mcuTo(nowTicks());
		board.asked = data;
	} else if (hw.copy && (address & 0xE000) == 0xC000) {
		board.cpu.nmi |= 1;                           // (what starts the copy's program: MAME's guess)
	}
}

static uint8_t nothingIn(uint16_t port) {
	(void) port;
	return 0;
}

static void nowhere(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void taken(void) {
	board.cpu.irq = 0;
}

static struct PsgWiring const wiring = { .steps = STEPS };

// The second Z80's ports are its memory again
static uint8_t soundRead(uint16_t address) {
	switch (address >> 12) {
	case 0: return hw.sound[address];
	case 4: return board.soundWork[address & (WORK - 1)];
	case 6: return board.command;
	default: return 0;
	}
}

static void soundWrite(uint16_t address, uint8_t data) {
	if (address >> 12 == 7) {
		psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, arcTicks(&board.soundClock, arcZ80Now())), &noise);
		psgWrite(&board.psg, &wiring, data);
	} else if (address >> 12 == 8) {
		psgAddress(&board.psg, data);
	} else if (address >> 12 == 4) {
		board.soundWork[address & (WORK - 1)] = data;
	}
}

static void soundTaken(void) {
	board.sound.irq = 0;
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.soundClock.hertz = CPU_HERTZ, board.soundClock.base = HERTZ;
	board.stepClock.hertz = SOUND_HERTZ, board.stepClock.base = (uint64_t) HERTZ * PSG_CLOCKS;
	board.mcuClock.hertz = CPU_HERTZ, board.mcuClock.base = (uint64_t) HERTZ * MB88_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	struct ArcClock* const clocks[] = { &board.clock, &board.soundClock, &board.stepClock, &board.mcuClock };
	for (unsigned i = 0; i < sizeof(clocks) / sizeof(clocks[0]); i++) {
		clocks[i]->rest %= clocks[i]->base;
	}
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.sound), mb88Loaded(&board.mcu);
	psgLoaded(&board.psg), arcStreamLoaded(&noise);
	board.protectionAt &= 0x1FF, board.late &= 1;
	for (unsigned i = 0; i < 4; i++) {
		board.answers[i] &= 15;
	}
	bankSet();
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "DSW0" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const blits = arcMemory("blitter"),
		*const mcu = arcMemory("mcu"), *const protection = arcMemory("prot");
	memset(&hw, 0, sizeof(hw));
	hw.mcu = !strcmp(arcGame.set->machine, "kangaroo"), hw.copy = !strcmp(arcGame.set->machine, "kangaroob");
	if (!program || program->size < 0x6000 || !sound || sound->size < 0x1000 || !blits || blits->size < 2 * HALF
			|| (hw.mcu && (!mcu || mcu->size < 0x800 || !protection || protection->size < 0x200))) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.sound = sound->data, hw.blits = blits->data, hw.protection = hw.mcu ? protection->data : NULL;
	mcuBus.program = hw.mcu ? mcu->data : NULL;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(&bus, 0, sizeof(bus)), memset(&soundBus, 0, sizeof(soundBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothingIn, bus.out = nowhere, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x5FFF, program->data, NULL);
	arcZ80Map(&bus, 0xE000, 0xE3FF, board.work, board.work);
	bankSet();
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundRead, soundBus.out = soundWrite, soundBus.acknowledge = soundTaken;
	arcZ80Map(&soundBus, 0x0000, 0x0FFF, sound->data, NULL);
	for (unsigned at = 0x4000; at < 0x5000; at += WORK) {
		arcZ80Map(&soundBus, (uint16_t) at, (uint16_t) (at + WORK - 1), board.soundWork, board.soundWork);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = (double) SOUND_HERTZ / PSG_CLOCKS / STEPS;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xE000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video, sizeof(board.video), 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noise);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.sound), mb88Power(&board.mcu);
	board.cpu.event = board.sound.event = INT64_MAX, board.cpu.vector = board.sound.vector = 0xFF;
	psgPower(&board.psg);
	arcStreamSet(&noise, arcOutput.soundRate, arcOutput.soundRate, 0.50 * 0.5);
	bankSet();
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	board.cpu.irq |= !board.late, board.sound.irq |= !board.late;
	board.late = 0;
	for (unsigned line = 1; line <= LINES; line++) {
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, line * LINE));
		arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, line * LINE));
		mcuTo(line * LINE);
	}
	drawTo(HEIGHT);

	psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, TICKS_FRAME), &noise);
	unsigned const n = noise.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&noise, sums, n);
	arcSoundFinish(sums, n);
	psgFrame(&board.psg, arcClockFrame(&board.stepClock, TICKS_FRAME));
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	int64_t const cycles = arcClockFrame(&board.mcuClock, TICKS_FRAME);
	board.mcu.clock -= hw.mcu ? cycles : 0;
}

static void mode(void) {
}

const struct ArcBoard kangarooBoard = { "Sun Electronics' fnkyfish and kangaroo", load, unload, power, frame, mode };

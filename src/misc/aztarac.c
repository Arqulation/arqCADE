/* Copyright (c) Mathis Rosenhauer
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's alliedleisure/aztarac.cpp (BSD-3-Clause). */

// Centuri's board of 1983 with a color vector monitor: a 68000 that has the vectors' memory drawn when it says so, and a Z80 with four AY-3-8910s

#include "aztarac.h"
#include "../psg.h"
#include "../vector.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 8000000, CPU_HERTZ = 8000000, FRAMES = 40, TICKS_FRAME = BASE_HERTZ / FRAMES, TICKS_ASK = BASE_HERTZ / 100,
	TICKS_SOUND = 4, CYCLES_STEP = 8, TICKS_STEP = TICKS_SOUND * CYCLES_STEP, STEPS_SAMPLE = 5, SAMPLES = TICKS_FRAME / TICKS_STEP / STEPS_SAMPLE,
	RAM = 0x2000, VECTORS = 0x3000, PLACES = 0x800, SOUND_RAM = 0x800, KEPT = 0x100, CHIPS = 4, WATCH = 3 * FRAMES,
	MIDDLE = 511, HALFWAY = 383,                   // of the picture
};
enum Port { STICKZ, STICKY, DIAL, INPUTS, PORTS };
enum Status { READ = 0x01, TIME = 0x10, SAID = 0x20 };

static struct {
	struct Arc68k cpu;
	struct ArcZ80 sound;
	struct ArcClock clock;
	struct Psg psg[CHIPS];
	int32_t ask;                                   // when the sound's next timed interrupt comes, in ticks
	uint8_t command, status;
	uint8_t late;
	uint8_t watch;                                 // blanks until the watchdog starts it anew, or 0 for one that sleeps
	uint16_t ram[RAM / 2], vectors[3][PLACES];     // vectors: what (color and light, or a list's place), x, y
	uint8_t soundRam[SOUND_RAM];
	uint8_t live[KEPT];                            // the X2212's RAM, of four bits
} board;
static uint8_t kept[KEPT];                          // and its EEPROM
static struct {
	const uint32_t* port[PORTS];
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct PsgWiring const wiring = { .steps = STEPS_SAMPLE };
static struct ArcStream notes[CHIPS];

// --- The sound ---

static void soundTo(int64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, ticks / TICKS_SOUND);
}

static uint8_t soundRead(uint16_t at) {
	if (at == 0x8800) {
		board.status = (uint8_t) ((board.status | READ) & ~SAID);
		return board.command;
	} else if ((at & 0xFFF8) == 0x8C00) {
		return psgRead(&board.psg[at >> 1 & 3], &wiring);
	}
	return at == 0x9000 ? board.status & (uint8_t) ~READ : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if ((at & 0xFFF8) == 0x8C00) {
		unsigned const n = at >> 1 & 3;
		if (at & 1) {
			psgAddress(&board.psg[n], data);
		} else {
			psgTo(&board.psg[n], &wiring, arcZ80Now() / CYCLES_STEP, &notes[n]);
			psgWrite(&board.psg[n], &wiring, data);
		}
	} else if (at == 0x9000) {
		board.status &= (uint8_t) ~TIME;
	}
}

static uint8_t soundIn(uint16_t port) {
	(void) port;
	return 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void taken(void) {
	board.sound.irq = 0;
}

// --- The picture ---

struct Vector { int x, y; unsigned count, what; };

static struct Vector vectorAt(unsigned place) {
	unsigned const x = board.vectors[1][place % PLACES] & 0x3FF, y = board.vectors[2][place % PLACES] & 0x3FF;
	return (struct Vector) { (int) (x ^ 0x200) - 0x200, (int) (y ^ 0x200) - 0x200, y, board.vectors[0][place % PLACES] };
}

static void beamTo(int x, int y, unsigned what) {
	uint32_t const color = (what >> 4 & 3) * 0x550000 | (what >> 2 & 3) * 0x5500 | (what & 3) * 0x55;
	arcVectorAdd((MIDDLE + x) * 65536, (HALFWAY - y) * 65536, color, (int) (what >> 8));
}

// The first list has the objects: each is a place, and where its shape is.
static void draw(void) {
	arcVectorClear();
	for (unsigned object = 0; object < PLACES; object++) {
		struct Vector const o = vectorAt(object);
		if (o.what & 0x4000) {
			break;
		} else if (o.what & 0x2000) {
			continue;
		}
		unsigned const shape = o.what >> 1;
		struct Vector const first = vectorAt(shape);
		beamTo(o.x, o.y, 0);
		for (unsigned i = 1; i <= first.count + 1; i++) {
			struct Vector const v = vectorAt(shape + i);
			// A shape has a color of its own for every line, or one for all of them.
			beamTo(o.x + v.x, o.y + v.y, !(first.what & 0xFF00) ? v.what : v.what & 0xFF00 ? first.what : 0);
		}
	}
}

// --- The 68000's bus ---

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	if (at >= 0x022000 && at < 0x022200) {
		return board.live[at >> 1 & (KEPT - 1)];
	}
	switch (at) {
	case 0x027000: return (uint16_t) ((*hw.port[STICKZ] - 15) << 8 | ((*hw.port[STICKY] - 15) & 0xFF));
	case 0x027004: return (uint16_t) *hw.port[INPUTS];
	case 0x027008:
		if (!arcMameLike) {                    // (MAME's 68000 sees it as it was when the Z80 last ran)
			soundTo((int64_t) arcTicks(&board.clock, arc68kNow()));
		}
		return board.status & READ;
	case 0x02700C: return (uint16_t) *hw.port[DIAL];
	case 0x02700E: board.watch = WATCH; return 0;
	default: return 0;
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at == 0x021000) {
		memcpy(kept, board.live, KEPT);
	} else if (!(mask & 0xFF)) {
		return;
	} else if (at >= 0x022000 && at < 0x022200) {
		board.live[at >> 1 & (KEPT - 1)] = data & 15;
	} else if (at == 0x027008) {
		board.status ^= arcMameLike ? READ | SAID : 0;
		soundTo((int64_t) arcTicks(&board.clock, arc68kNow()));
		board.status ^= arcMameLike ? 0 : READ | SAID;
		board.command = (uint8_t) data;
		board.sound.irq |= (board.status & SAID) != 0;
	} else if (at == 0xFFB000) {
		arc68kIrq(&board.cpu, 0);
		if (data & 0xFF) {                         // (the light of all of it)
			draw();
		}
	}
}

// The 68000 finds the vector's number in its RAM, where it asks for it.
static int vectorOf(int level) {
	return board.ram[(0x1FF0 | level << 1) >> 1] & 0xFF;
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rest = board.clock.rest;
	arcClockSet(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
	board.clock.rest = rest % board.clock.base;
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	board.ask = board.ask < 0 || board.ask > TICKS_ASK ? TICKS_ASK : board.ask;
	board.watch = board.watch <= WATCH ? board.watch : WATCH;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "STICKZ", "STICKY", "DIAL", "INPUTS" };
	static struct ArcVectorArea const area = { 0, 1023, 0, 767 };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0xC000 || !sound || sound->size < 0x2000) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	arcWordsToHost(program->data, program->size);
	memset(kept, 0xFF, sizeof(kept));
	arcKept.data = kept, arcKept.size = sizeof(kept);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.vector = vectorOf;
	arc68kMap(&bus, 0x000000, 0x00BFFF, program->data, NULL);
	arc68kMap(&bus, 0xFF8000, 0xFF8000 + VECTORS - 1, board.vectors, board.vectors);
	arc68kMap(&bus, 0xFFE000, 0xFFFFFF, board.ram, board.ram);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.acknowledge = taken;
	arcZ80Map(&soundBus, 0x0000, 0x1FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x8000, 0x8000 + SOUND_RAM - 1, board.soundRam, board.soundRam);

	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = FRAMES * SAMPLES;
	arcVectorLoad(&area, ARC_VECTOR_POINTS, true, 0);
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, RAM, 0xFFE000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.vectors, VECTORS, 0xFF8000 };
	arcWatched[2] = (struct ArcWork) { board.soundRam, SOUND_RAM, 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned n = 0; n < CHIPS; n++) {
		arcStreamPart(&notes[n]);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	memcpy(board.live, kept, KEPT);
	arc68kPower(&board.cpu, &bus);
	arcZ80Power(&board.sound);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], arcOutput.soundRate, arcOutput.soundRate, 0.15 * 0.5);
	}
	arcVectorClear();
	board.ask = TICKS_ASK;
	board.late = arcMameLike;                      // (MAME's screens start at a blank that nobody is told of)
}

static void restart(void) {                        // by the watchdog
	memcpy(board.live, kept, KEPT);
	arc68kReset(&board.cpu, &bus);
	arcZ80Reset(&board.sound);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgPower(&board.psg[n]);
	}
	board.sound.irq = 0;
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	clocksSet();
	if (board.watch && !--board.watch) {
		restart();
	}
	if (!board.late) {
		arc68kIrq(&board.cpu, 4);
	}
	board.late = 0;
	for (int32_t at = 0; at < TICKS_FRAME;) {
		at = board.ask < TICKS_FRAME ? board.ask : TICKS_FRAME;
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) at));
		soundTo(at);
		if (at == board.ask) {
			board.ask += TICKS_ASK;
			board.status ^= TIME;
			board.sound.irq |= (board.status & TIME) != 0;
		}
	}
	board.ask -= TICKS_FRAME;
	arcVectorShow();
	memset(sums, 0, sizeof(sums));
	for (unsigned n = 0; n < CHIPS; n++) {
		psgTo(&board.psg[n], &wiring, TICKS_FRAME / TICKS_STEP, &notes[n]);
		arcStreamMix(&notes[n], sums, SAMPLES);
		psgFrame(&board.psg[n], TICKS_FRAME / TICKS_STEP);
	}
	arcSoundFinish(sums, SAMPLES);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, TICKS_FRAME / TICKS_SOUND);
}

static void mode(void) {
}

const struct ArcBoard aztaracBoard = { "Centuri's vector board", load, unload, power, frame, mode };

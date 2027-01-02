/* Copyright (c) Mathis Rosenhauer
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cinematronics/cchasm.cpp (BSD-3-Clause). */

// Cinematronics and GCE's vector board of 1983: a 68000 with a 6840, a processor that draws the lines of a list in its RAM, and a Z80 with a CTC, two
// AY-3-8910s and two outputs of the CTC that are heard as they are

#include "cchasm.h"
#include "../dac.h"
#include "../psg.h"
#include "../ptm6840.h"
#include "../vector.h"
#include "../z80ctc.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 8000000, FRAMES = 40, TICKS_FRAME = HERTZ / FRAMES, TICKS_TIMER = 10, TICKS_BEAM = 4, BEAM_PARTS = 3,  // ticks: the 68000's cycles; a step of the beam
	SOUND_HERTZ = 3584229, PSG_HERTZ = 1818182, STEPS_SAMPLE = 4, CYCLES_SAMPLE = 64, SLICE = 400,                 // is 4/3 of one
	RAM = 0x5000, LIST_AT = 0xB00, SOUND_RAM = 0x400, MIDDLE = 512, HALFWAY = 384, NEVER = INT32_MAX, LEVEL = 16384,
};
enum Port { DSW, IN1, IN2, IN3, PORTS };
enum Flag { TO_MAIN = 0x40, TO_SOUND = 0x80 };                                     // the second latch of each way holds something
enum Ask { LATCH = 1, DRAWN = 2, TIMER = 4 };
enum Order { HALT, JUMP, COLOR, SCALE_Y, PLACE_Y, SCALE_X, PLACE_X, LENGTH };
enum { DRAW = 0x37, SEEN = 0xF7 };
enum { COINS = 0x70 };

static struct {
	struct Arc68k cpu;
	struct ArcZ80 sound;
	struct ArcClock clock, soundClock, stepClock;
	struct Ptm6840 timer;
	struct Z80Ctc ctc;
	struct Psg psg[2];
	struct ArcDac dac;
	int32_t drawn;                       // when the list will have been, in ticks from the frame's start
	uint8_t asks;                        // who asks for an interrupt: one bit each
	uint8_t toSound[2], toMain[2];       // the latches
	uint8_t flags, coin, coins;          // flags: of the latches; coin: one fell and the Z80 hasn't said that it knows; coins: the switches as they were
	uint8_t high;                        // the two outputs of the CTC after their dividers by 2
	uint8_t spare[3];
	uint16_t ram[RAM / 2];
	uint8_t soundRam[2][SOUND_RAM];
} board;
static struct {
	const uint32_t* port[PORTS];
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct PsgWiring const wiring = { .steps = STEPS_SAMPLE };
static struct ArcStream notes[2], tones;

static void asksLook(void) {
	arc68kIrq(&board.cpu, board.asks & TIMER ? 4 : board.asks & DRAWN ? 2 : board.asks & LATCH ? 1 : 0);
}

static void ask(unsigned who, bool on) {
	board.asks = (uint8_t) (on ? board.asks | who : board.asks & ~who);
	asksLook();
}

// --- The sound ---

static void toneTo(unsigned channel, bool high, int64_t now) {
	if (channel && high) {
		arcDacTo(&board.dac, CYCLES_SAMPLE, now, &tones);
		board.high ^= (uint8_t) (1u << (channel - 1));
		int16_t const level = (int16_t) (((board.high & 1) + (board.high >> 1)) * LEVEL - (board.high == 3));
		arcDacLevels(&board.dac, level, level);
	}
}

static void ctcAsks(void) {
	int const vector = z80CtcAsks(&board.ctc);
	board.sound.irq = vector >= 0;
	board.sound.vector = vector >= 0 ? (uint8_t) vector : board.sound.vector;
	board.sound.event = z80CtcNext(&board.ctc);
}

static void soundEvent(int64_t cycle) {
	z80CtcTo(&board.ctc, cycle, toneTo);
	ctcAsks();
}

static void soundTaken(void) {
	z80CtcTaken(&board.ctc);
	ctcAsks();
}

static void soundReturned(void) {
	z80CtcReturned(&board.ctc);
	ctcAsks();
}

static void ctcLine(unsigned channel, bool high, int64_t now) {
	z80CtcTo(&board.ctc, now, toneTo);
	z80CtcLine(&board.ctc, channel, high, now, toneTo);
	ctcAsks();
}

static uint8_t soundIn(uint16_t port) {
	z80CtcTo(&board.ctc, arcZ80Now(), toneTo);
	return z80CtcRead(&board.ctc, port & 3, arcZ80Now());
}

static void soundOut(uint16_t port, uint8_t data) {
	z80CtcTo(&board.ctc, arcZ80Now(), toneTo);
	z80CtcWrite(&board.ctc, port & 3, data, arcZ80Now());
	ctcAsks();
}

static void psgToTicks(unsigned n, uint64_t ticks) {
	psgTo(&board.psg[n], &wiring, arcCycles(&board.stepClock, ticks), &notes[n]);
}

static uint8_t soundRead(uint16_t at) {
	switch (at & 0xF061) {
	case 0x6000: return (uint8_t) (board.flags | board.coin << 3 | (*hw.port[IN3] >> 4 & 7));
	case 0x6001: return psgRead(&board.psg[0], &wiring);
	case 0x6021: return psgRead(&board.psg[1], &wiring);
	case 0x6040: return board.toSound[0];
	case 0x6041:
		board.flags &= (uint8_t) ~TO_SOUND;
		ctcLine(2, false, arcZ80Now());
		return board.toSound[1];
	default: return 0;
	}
}

static void soundWrite(uint16_t at, uint8_t data) {
	unsigned const n = at >> 5 & 1;
	switch (at & 0xF061) {
	case 0x6000: case 0x6020: psgAddress(&board.psg[n], data); break;
	case 0x6001: case 0x6021:
		psgToTicks(n, arcTicks(&board.soundClock, arcZ80Now()));
		psgWrite(&board.psg[n], &wiring, data);
		break;
	case 0x6040: board.toMain[0] = data; break;
	case 0x6041:
		board.flags |= TO_MAIN, board.toMain[1] = data;
		ask(LATCH, true);
		break;
	case 0x6061:
		if (board.coin) {
			board.coin = 0;
			ctcLine(0, false, arcZ80Now());
		}
		break;
	default: break;
	}
}

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The picture ---

static int32_t signedOf(unsigned data) {
	return (int32_t) (data ^ 0x800) - 0x800;
}

// The list's words have an order in their highest four bits. Places and scales stay until the next order of their kind.
static void draw(void) {
	int32_t x = 0, y = 0, scaleX = 0, scaleY = 0, length = 1;
	uint32_t color = 0;
	bool moved = false, goes = true;
	unsigned place = 0;
	arcVectorClear();
	for (unsigned orders = 0; goes && orders < ARC_VECTOR_POINTS; orders++) {
		unsigned const order = board.ram[place] >> 12, data = board.ram[place] & 0xFFF;
		int32_t const value = signedOf(data);
		place = (place + 1) % (RAM / 2);
		switch (order) {
		case JUMP: place = data >= LIST_AT ? data - LIST_AT : 0; break;
		case COLOR: color = ((~data >> 8 & 15) << 16 | (~data >> 4 & 15) << 8 | (~data & 15)) * 0x11; break;
		case SCALE_Y: scaleY = value * 32; break;
		case PLACE_Y: y = (HALFWAY + value) * 65536, moved = true; break;
		case SCALE_X: scaleX = value * 32; break;
		case PLACE_X: x = (MIDDLE - value) * 65536, moved = true; break;
		case LENGTH:
			if (moved) {
				arcVectorAdd(x, y, 0, 0);
			}
			x = (int32_t) ((uint32_t) x - (uint32_t) value * (uint32_t) scaleX), y = (int32_t) ((uint32_t) y + (uint32_t) value * (uint32_t) scaleY);
			length += value < 0 ? -value : value;
			moved = !color;
			if (color) {
				arcVectorAdd(x, y, color, 0xFF);
			}
			break;
		default: goes = false; break;    // (HALT, and those that it hasn't got)
		}
	}
	board.drawn = (int32_t) now() + length * TICKS_BEAM / BEAM_PARTS;
}

// --- The 68000's bus ---

static uint16_t readOther(uint32_t at, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at >= 0x040000 && at < 0x040010 && mask & 0xFF) {
		int64_t const t = (int64_t) now();
		ptm6840To(&board.timer, TICKS_TIMER, t);
		uint8_t const data = ptm6840Read(&board.timer, at >> 1 & 7, TICKS_TIMER, t);
		ask(TIMER, board.timer.asks);
		return data;
	} else if (at == 0x060000) {
		return (uint16_t) *hw.port[DSW];
	} else if (at >= 0xF80000 && at < 0xF80100) {
		soundTo(now());
		switch (at >> 1 & 15) {
		case 0: return (uint16_t) (board.toMain[0] << 8);
		case 1: board.flags &= (uint8_t) ~TO_MAIN; return (uint16_t) (board.toMain[1] << 8);
		case 2: return (uint16_t) ((board.flags | (*hw.port[IN3] & 7) | 8) << 8);
		case 5: return (uint16_t) (*hw.port[IN2] << 8);
		case 8: return (uint16_t) (*hw.port[IN1] << 8);
		default: return 0xFF00;
		}
	}
	return 0;
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at >= 0x040000 && at < 0x040010 && mask & 0xFF) {
		int64_t const t = (int64_t) now();
		unsigned const n = at >> 1 & 7;
		ptm6840To(&board.timer, TICKS_TIMER, t);
		// (The pin of the second counter's own clock has the chip's: it counts the same either way.)
		ptm6840Write(&board.timer, n, (uint8_t) (n == 1 ? data | 2 : data), TICKS_TIMER, t);
		ask(TIMER, board.timer.asks);
		arc68kStop();
	} else if (at == 0x050000 && mask & 0xFF00) {
		if (data >> 8 == DRAW) {
			draw();
			arc68kStop();
		} else if (data >> 8 == SEEN) {
			ask(DRAWN, false);
		}
	} else if (at >= 0xF80000 && at < 0xF80100 && mask & 0xFF00 && (at >> 1 & 15) < 2) {
		soundTo(now());
		board.toSound[at >> 1 & 1] = (uint8_t) (data >> 8);
		if (at >> 1 & 1) {
			board.flags |= TO_SOUND;
			ctcLine(2, true, board.sound.clock);
			board.sound.nmi |= 1;
		}
	}
}

static void taken(int level) {
	if (level == 1) {
		ask(LATCH, false);
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) arcCpuPercent, 100);
	arcClockRate(&board.soundClock, SOUND_HERTZ, HERTZ);
	arcClockRate(&board.stepClock, PSG_HERTZ, (uint64_t) HERTZ * PSG_CLOCKS);
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	ptm6840Loaded(&board.timer);
	z80CtcLoaded(&board.ctc);
	arcDacLoaded(&board.dac, CYCLES_SAMPLE);
	arcStreamLoaded(&tones);
	for (unsigned n = 0; n < 2; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	board.coin &= 1, board.high &= 3;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW", "IN1", "IN2", "IN3" };
	static struct ArcVectorArea const area = { 0, 1023, 0, 767 };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x10000 || !sound || sound->size < 0x1000) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arc68kMap(&bus, 0x000000, 0x00FFFF, program->data, NULL);
	arc68kMap(&bus, 0xFFB000, 0xFFFFFF, board.ram, board.ram);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut;
	soundBus.event = soundEvent, soundBus.acknowledge = soundTaken, soundBus.returned = soundReturned;
	arcZ80Map(&soundBus, 0x0000, 0x0FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x4000, 0x43FF, board.soundRam[0], board.soundRam[0]);
	arcZ80Map(&soundBus, 0x5000, 0x53FF, board.soundRam[1], board.soundRam[1]);

	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) PSG_HERTZ / PSG_CLOCKS / STEPS_SAMPLE;
	arcVectorLoad(&area, ARC_VECTOR_POINTS, true, 0);
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), RAM, 0xFFB000 };
	arcWatched[1] = (struct ArcWork) { board.soundRam[0], SOUND_RAM, 0x4000 };
	arcWatched[2] = (struct ArcWork) { board.soundRam[1], SOUND_RAM, 0x5000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	arcStreamPart(&tones);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68kPower(&board.cpu, &bus);
	arcZ80Power(&board.sound);
	ptm6840Reset(&board.timer);
	z80CtcPower(&board.ctc);
	ctcAsks();
	arcDacPower(&board.dac);
	for (unsigned n = 0; n < 2; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], arcOutput.soundRate, arcOutput.soundRate, 0.15 * 0.5);
	}
	arcStreamSet(&tones, (double) SOUND_HERTZ / CYCLES_SAMPLE, arcOutput.soundRate, 0.375 * 32768 / LEVEL);
	arcVectorClear();
	board.drawn = NEVER, board.coins = COINS;
}

static int32_t sooner(int64_t a, int64_t b) {
	return (int32_t) (a < b ? a : b);
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	uint8_t const coins = *hw.port[IN3] & COINS;
	clocksSet();
	if (board.coins & ~coins && !board.coin) {
		board.coin = 1;
		ctcLine(0, true, board.sound.clock);
	}
	board.coins = coins;
	for (int32_t at = 0; at < TICKS_FRAME;) {
		int32_t const next = sooner(sooner(at + SLICE, TICKS_FRAME), sooner(board.drawn, ptm6840Next(&board.timer)));
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) (next > at ? next : at)));
		int32_t const got = (int32_t) arcTicks(&board.clock, board.cpu.clock);   // (it stops early where a program changes what is next)
		at = got < next ? got : next > at ? next : at;
		soundTo((uint64_t) at);
		ptm6840To(&board.timer, TICKS_TIMER, at);
		ask(TIMER, board.timer.asks);
		if (at >= board.drawn) {
			board.drawn = NEVER;
			ask(DRAWN, true);
		}
	}
	board.drawn -= board.drawn == NEVER ? 0 : TICKS_FRAME;
	arcVectorShow();
	psgToTicks(0, TICKS_FRAME);
	psgToTicks(1, TICKS_FRAME);
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME), cycles = arcClockFrame(&board.soundClock, TICKS_FRAME);
	z80CtcTo(&board.ctc, cycles, toneTo);
	arcDacTo(&board.dac, CYCLES_SAMPLE, cycles, &tones);
	unsigned const n = notes[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes[0], sums, n);
	arcStreamMix(&notes[1], sums, n);
	arcStreamMix(&tones, sums, n);
	arcSoundFinish(sums, n);
	psgFrame(&board.psg[0], steps);
	psgFrame(&board.psg[1], steps);
	arcDacFrame(&board.dac, cycles);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, cycles);
	z80CtcFrame(&board.ctc, cycles);
	ptm6840Frame(&board.timer, TICKS_FRAME);
	ctcAsks();
}

static void mode(void) {
}

const struct ArcBoard cchasmBoard = { "Cinematronics and GCE's vector board", load, unload, power, frame, mode };

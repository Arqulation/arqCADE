/* Copyright (c) Aaron Giles, Zsolt Vasvari, Derrick Renaud, Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/qix.cpp, qix_m.cpp, qix_v.cpp and qix_a.cpp (BSD-3-Clause). */

// Taito America's board of 1981: a picture of 256 by 256 dots of a byte each, which a 6809 of its own draws while the beam shows them; a
// second 6809 with the game, that shares 1 KB with the first, and each can interrupt the other; and a 6802 that plays samples into a DAC,
// louder or softer on either side. Everything that comes in or goes out does so by 6821s. Later boards have a 68705 that counts the coins,
// one has its instructions scrambled, and one more ROM for the picture's processor. Another maker's has two SN76489s for the 6802.

#include "qix.h"
#include "../cpu6801.h"
#include "../cpu6805.h"
#include "../cpu6809.h"
#include "../dac.h"
#include "../pia.h"
#include "../sn.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 20000000, CPU_HERTZ = BASE_HERTZ / 16, OTHER_HERTZ = 21300000 / 16, GUARD_HERTZ = 1000000, SOUND_HERTZ = 7372800 / 8,
	CHARACTER = 32, SYNC = 16,         // ticks, and lines: the 68A45's
	SLICE = 64,                        // four of the 6809s' cycles
	STEPS = 20, SOUND_RATE = SOUND_HERTZ / STEPS, NOISE_STEPS = 2,
	WIDTH = 256, HEIGHT = 256, SIZE = 0x400,
};
enum Kind { PLAIN, GUARDED, SCRAMBLED, LARGE, LARGE_PLAIN, OTHER };
enum Chip { CONTROLS, SPARE, SECOND, TO_SOUND, SOUND, CHIPS };
enum Port { P1, P2, COIN, SPARE_IN, IN0, ACROSS, DOWN, ACROSS_2, DOWN_2, PORTS };
enum { AT = 0, MASK = 1, LATCH = 2 };                        // the registers at 9400
enum { WIDE = 0, SHOWN = 1, SYNC_ACROSS = 2, ROWS = 4, MORE = 5, ROWS_SHOWN = 6, SYNC_DOWN = 7, HIGH = 9, START = 12 };  // the 68A45's

static struct {
	struct Arc6809 cpu, painter;
	struct Arc6801 sound;
	struct Arc6805 guard;
	struct ArcClock clock, soundClock, guardClock, noiseClock;
	struct Pia pia[CHIPS];
	struct ArcDac dac;
	struct Sn noise[2];
	int32_t zero, end;                   // when the 68A45's picture under way began, and when the next blank does
	uint32_t ready[2];                   // when the SN76489s have taken what they were given
	uint16_t drawn;                      // the lines done
	uint16_t origin;                     // where in the RAM this picture starts, as the 68A45 counts: 32 to a row of characters
	uint8_t shared[SIZE], ram[SIZE], kept[SIZE], palette[SIZE];
	uint8_t dots[0x10000];
	uint8_t latch[4];                    // 9400: the address for a byte of the picture, and which of its bits to change
	uint8_t bank, romBank;
	uint8_t crt, crtRegisters[32];
	uint8_t running, blind;              // the 68A45 has been told what to do, and hasn't been through a picture yet
	uint8_t fromGuard, control;          // the 68705's port A, and what the main 6809 last told it by the third 6821
	uint8_t level;                       // the DAC's
	uint8_t spare[2];
} board;
// What the 68A45's registers make of a picture
struct Shape {
	int line, lines, whole;              // ticks, lines and ticks
	int shown, sync;                     // the first line that isn't, and the first of the sync's
};
static const struct Shape before = { 41 * CHARACTER, 273, 273 * 41 * CHARACTER, 256, 273 };  // until they do: what MAME has, and many a program asks for
static struct Shape shape;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *painting;
	enum Kind kind;
	bool guarded, large;
	uint8_t opcodes[2][0x6000];          // the scrambled programs' first bytes
	double louder[16];
} hw;
static struct Arc6809Bus bus, painterBus;
static struct Arc6801Bus soundBus;
static struct Arc6805Bus guardBus;
static struct PiaBus wires[CHIPS];
static struct ArcStream voice, noises[2];
static uint32_t colors[SIZE];

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, board.cpu.clock);
}

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

// --- The 68705 ---

static void guardTo(uint64_t ticks) {
	arc6805Run(&board.guard, &guardBus, arcCycles(&board.guardClock, ticks));
}

static uint8_t guardIn(unsigned port) {
	uint8_t const coins = input(COIN);
	switch (port) {
	case 0: return board.pia[CONTROLS].latch[1] & board.pia[CONTROLS].direction[1];
	case 1: return (coins & 0x0F) | (coins & 0x80) >> 3;
	default: return (board.control & 8) | (coins >> 4 & 7);
	}
}

static void guardOut(unsigned port, uint8_t data, uint8_t driven) {
	if (port == 0) {
		board.fromGuard = data;
	} else if (port == 1) {
		arcCoinLocks(1, !(data & driven & 0x40));
	}
}

// --- The 6821s ---

static uint8_t controlsIn(unsigned port) {
	return port == 0 ? input(P1) : hw.guarded ? board.fromGuard : input(COIN);
}

static uint8_t spareIn(unsigned port) {
	return input(port == 0 ? SPARE_IN : IN0);
}

static uint8_t secondIn(unsigned port) {
	return port == 0 ? input(P2) : 0;
}

static void secondOut(unsigned port, uint8_t data, uint8_t driven) {
	if (port == 1 && hw.guarded) {
		board.control = data & driven;
		arc6805Line(&board.guard, board.control & 4);
	} else if (port == 1) {
		arcCoinLocks(1, !(data & driven & 4));
	}
}

static uint8_t toSoundIn(unsigned port) {
	return port == 0 ? piaPins(&board.pia[SOUND], 0) : 0;
}

static uint8_t soundIn(unsigned port) {
	return port == 0 ? piaPins(&board.pia[TO_SOUND], 0) : 0;
}

static void levelSet(int64_t cycle) {
	uint8_t const louder = piaPins(&board.pia[TO_SOUND], 1);
	int const level = (board.level - 128) * 128;
	arcDacTo(&board.dac, STEPS, cycle, &voice);
	arcDacLevels(&board.dac, (int16_t) (level * hw.louder[louder >> 4]), (int16_t) (level * hw.louder[louder & 15]));
}

static void toSoundOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) data, (void) driven;
	if (port == 1) {
		levelSet(arcCycles(&board.soundClock, nowTicks()));
	}
}

static void soundOut(unsigned port, uint8_t data, uint8_t driven) {
	if (port == 1) {
		board.level = data & driven;
		levelSet(board.sound.clock);
	}
}

static void toSoundLine(unsigned port, bool high) {
	if (port == 0) {
		piaFirst(&board.pia[SOUND], &wires[SOUND], 0, high);
	}
}

static void soundLine(unsigned port, bool high) {
	if (port == 0) {
		piaFirst(&board.pia[TO_SOUND], &wires[TO_SOUND], 0, high);
	}
}

static void toSoundAsks(void) {
	board.cpu.irq = piaAsks(&board.pia[TO_SOUND], 0) || piaAsks(&board.pia[TO_SOUND], 1);
}

static void soundAsks(void) {
	arc6801Line(&board.sound, piaAsks(&board.pia[SOUND], 0) || piaAsks(&board.pia[SOUND], 1));
}

// The other maker's board: a trackball for each player, and an SN76489 on port B of either of these two, which takes what is there as CB2 falls
static uint8_t ball(enum Port n) {
	return input(n + (piaLine(&board.pia[TO_SOUND], 1) ? ACROSS_2 - ACROSS : 0));
}

static uint8_t ballDown(unsigned port) {
	return port == 0 ? ball(DOWN) : 0;
}

static uint8_t ballAcross(unsigned port) {
	return port == 0 ? ball(ACROSS) : 0;
}

static uint8_t otherIn(unsigned port) {
	return port == 0 ? input(P2) : 0;
}

static void otherOut(unsigned port, uint8_t data, uint8_t driven) {
	if (port == 1) {
		arcCoinLocks(1, !((data | (~driven & 0x0F)) & 0x40));
	}
}

static void noiseWrite(unsigned n, bool high) {
	if (!high) {
		uint64_t const now = nowTicks();
		snTo(&board.noise[n], NOISE_STEPS, arcCycles(&board.noiseClock, now), &noises[n]);
		snWrite(&board.noise[n], board.pia[SPARE + n].latch[1] & board.pia[SPARE + n].direction[1]);
		board.ready[n] = (uint32_t) now + 2 * SN_CLOCKS * (BASE_HERTZ / OTHER_HERTZ);
		piaFirst(&board.pia[SPARE + n], &wires[SPARE + n], 1, false);
	}
}

static void firstNoiseLine(unsigned port, bool high) {
	if (port == 1) {
		noiseWrite(0, high);
	}
}

static void secondNoiseLine(unsigned port, bool high) {
	if (port == 1) {
		noiseWrite(1, high);
	}
}

// --- The main 6809's bus ---

static uint8_t mainRead(uint16_t at) {
	at &= 0x1FFF;  // (the later board has all this 8000 lower)
	switch (at >> 10) {
	case 3:
		*(at & 1 ? &board.cpu.firq : &board.painter.firq) = !(at & 1);
		return 0;
	case 4: return piaRead(&board.pia[TO_SOUND], &wires[TO_SOUND], at & 3);
	case 5:
		if (hw.guarded) {
			guardTo(nowTicks());
		}
		return piaRead(&board.pia[CONTROLS], &wires[CONTROLS], at & 3);
	case 6: return piaRead(&board.pia[SPARE], &wires[SPARE], at & 3);
	case 7: return piaRead(&board.pia[SECOND], &wires[SECOND], at & 3);
	default: return 0;
	}
}

static uint8_t mainReadOther(uint16_t at) {
	return at >> 13 == (hw.large ? 0 : 4) ? mainRead(at) : 0;
}

static void mainWriteOther(uint16_t at, uint8_t data) {
	if (at >> 13 != (hw.large ? 0u : 4u)) {
		return;
	}
	switch (at >> 10 & 7) {
	case 3:
		*(at & 1 ? &board.cpu.firq : &board.painter.firq) = !(at & 1);
		break;
	case 4:
		piaWrite(&board.pia[TO_SOUND], &wires[TO_SOUND], at & 3, data);
		break;
	case 5: case 7:
		if (hw.guarded) {
			guardTo(nowTicks());
		}
		unsigned const n = (at >> 10 & 7) == 5 ? CONTROLS : SECOND;
		piaWrite(&board.pia[n], &wires[n], at & 3, data);
		break;
	case 6:
		piaWrite(&board.pia[SPARE], &wires[SPARE], at & 3, data);
		break;
	default:
		break;
	}
}

// --- The picture ---

static bool shapeSet(void) {  // false for registers that make none
	const uint8_t* const r = board.crtRegisters;
	int const high = (r[HIGH] & 31) + 1, across = r[WIDE] + 1;
	struct Shape s = { .line = across * CHARACTER, .lines = ((r[ROWS] & 127) + 1) * high + (r[MORE] & 31), .shown = (r[ROWS_SHOWN] & 127) * high,
		.sync = (r[SYNC_DOWN] & 127) * high };
	s.whole = s.line * s.lines;
	if (!r[SHOWN] || r[SHOWN] > across || r[SYNC_ACROSS] > across || !s.shown || s.shown > s.lines || s.sync > s.lines || s.whole < before.whole / 4) {
		return false;
	}
	shape = s;
	return true;
}

static int64_t painterNow(void) {
	return (int64_t) arcTicks(&board.clock, board.painter.clock + 4);  // (a store writes in its last cycle)
}

static int lineAt(int64_t ticks) {
	int64_t const in = (ticks - board.zero) % shape.whole;
	return (int) ((in < 0 ? in + shape.whole : in) / shape.line);
}

// The next blank's start: a frame of ours ends there, but for one that would be much shorter or longer than any board's.
static int32_t blankAfter(int64_t ticks) {
	enum { LEAST = 40000, MOST = 1400000 };
	int64_t at = board.zero + (int64_t) shape.shown * shape.line;
	ticks = ticks > LEAST ? ticks : LEAST;
	at += at > ticks ? 0 : ((ticks - at) / shape.whole + 1) * shape.whole;
	return (int32_t) (at < MOST ? at : MOST);
}

static unsigned rowOf(unsigned line) {  // of 256 dots, in the picture's RAM
	return ((board.origin + line / 8 * 32) >> 5 & 31) << 3 | (line & 7);
}

static void drawTo(int line) {
	const uint32_t* const pens = colors + board.bank * 256;
	unsigned const turned = piaLine(&board.pia[TO_SOUND], 1) ? 0xFFFF : 0;
	for (; board.drawn < line && board.drawn < HEIGHT; board.drawn++) {
		uint32_t* const to = arcPicture + (size_t) board.drawn * WIDTH;
		unsigned const row = rowOf(board.drawn) << 8;
		for (unsigned x = 0; x < WIDTH; x++) {
			to[x] = pens[board.dots[(row | x) ^ turned]];
		}
	}
}

static void beam(void) {  // Before something changes that is seen: the line that the beam is in has begun as it was
	if (board.running) {
		int const line = lineAt(painterNow());
		if (line < shape.shown && line >= board.drawn) {
			drawTo(line + 1);
		}
	}
}

static void put(unsigned at, uint8_t data) {
	uint8_t const mask = hw.kind == OTHER ? board.latch[MASK] : 0xFF;
	beam();
	board.dots[at] = (uint8_t) ((board.dots[at] & ~mask) | (data & mask));
}

static void colorSet(unsigned i) {
	static const uint8_t levels[4][4] = { { 0x00, 0x12, 0x24, 0x49 }, { 0x12, 0x24, 0x49, 0x92 }, { 0x5B, 0x6D, 0x92, 0xDB }, { 0x7F, 0x91, 0xB6, 0xFF } };
	unsigned const c = board.palette[i];
	colors[i] = (uint32_t) levels[c >> 6][c & 3] << 16 | (uint32_t) levels[c >> 4 & 3][c & 3] << 8 | levels[c >> 2 & 3][c & 3];
}

static void painterBankSet(void) {
	if (hw.large) {
		arc6809Map(&painterBus, 0xA000, 0xBFFF, hw.painting + (board.romBank ? 0x10000 : 0xA000), NULL);
	}
}

static void crtWrite(uint8_t data) {
	int64_t const now = (int64_t) arcTicks(&board.clock, board.painter.clock);
	struct Shape const was = shape;
	int const line = lineAt(now);
	board.crtRegisters[board.crt & 31] = data;
	if (!shapeSet()) {
		return;
	}
	if (!board.running) {  // It begins with a picture's first line, though it tells of none in that one.
		board.running = board.blind = 1, board.drawn = 0;
		board.zero = (int32_t) now;
	} else {               // (the line under way stays as long as it was to be)
		board.zero += (line + 1) * (was.line - shape.line);
	}
	board.end = blankAfter(now);
}

static uint8_t painterReadOther(uint16_t at) {
	if (at < 0x8000) {
		return board.dots[(board.latch[LATCH] & 0x80) << 8 | at];
	}
	switch (at >> 10 & 7) {
	case 3:
		*(at & 1 ? &board.painter.firq : &board.cpu.firq) = !(at & 1);
		return 0;
	case 5: return at & 3 ? 0 : board.dots[board.latch[LATCH] << 8 | board.latch[LATCH + 1]];
	case 6: {
		int const line = lineAt(painterNow());
		return board.running && !board.blind ? (uint8_t) rowOf((unsigned) (line < shape.shown ? line : shape.shown - 1)) : 0;
	}
	default: return 0;
	}
}

static void painterWriteOther(uint16_t at, uint8_t data) {
	if (at < 0x8000) {
		put((board.latch[LATCH] & 0x80u) << 8 | at, data);
		return;
	}
	switch (at >> 10 & 7) {
	case 2:
		if (board.bank != (data & 3)) {
			beam();
			board.bank = data & 3;
		}
		if (hw.large && at & 1 && board.romBank != (data >> 2 & 1)) {
			board.romBank = data >> 2 & 1;
			painterBankSet();
		}
		break;
	case 3:
		*(at & 1 ? &board.painter.firq : &board.cpu.firq) = !(at & 1);
		break;
	case 4:
		at &= SIZE - 1;
		if (board.palette[at] != data) {
			beam();
			board.palette[at] = data;
			colorSet(at);
		}
		break;
	case 5:
		if ((at & 3) == AT) {
			put(board.latch[LATCH] << 8 | board.latch[LATCH + 1], data);
		} else {
			board.latch[at & 3] = data;
		}
		break;
	case 7:
		if (at & 1) {
			crtWrite(data);
		} else {
			board.crt = data;
		}
		break;
	default:
		break;
	}
}

// --- The 6802's bus ---

static uint8_t soundRead(uint16_t at) {
	return at >> 14 == 1 ? piaRead(&board.pia[SOUND], &wires[SOUND], at & 3) : 0;  // (another 6821 is for a speech chip that no board has)
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at >> 14 == 1) {
		piaWrite(&board.pia[SOUND], &wires[SOUND], at & 3, data);
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) (hw.kind == OTHER ? OTHER_HERTZ : CPU_HERTZ) * arcCpuPercent / 100;
	board.soundClock.hertz = SOUND_HERTZ, board.guardClock.hertz = GUARD_HERTZ, board.noiseClock.hertz = OTHER_HERTZ;
	board.clock.base = board.soundClock.base = board.guardClock.base = BASE_HERTZ;
	board.noiseClock.base = (uint64_t) BASE_HERTZ * SN_CLOCKS;
}

static void stateLoaded(void) {
	arc6809Loaded(&board.cpu);
	arc6809Loaded(&board.painter);
	if (hw.kind != OTHER) {
		arc6801Loaded(&board.sound);
	}
	if (hw.guarded) {
		arc6805Loaded(&board.guard);
	}
	for (unsigned i = 0; i < CHIPS; i++) {
		piaLoaded(&board.pia[i]);
	}
	board.clock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ, board.guardClock.rest %= BASE_HERTZ;
	board.noiseClock.rest %= (uint64_t) BASE_HERTZ * SN_CLOCKS;
	clocksSet();
	arcDacLoaded(&board.dac, STEPS);
	arcStreamLoaded(&voice);
	for (unsigned i = 0; i < 2; i++) {
		snLoaded(&board.noise[i]);
		arcStreamLoaded(&noises[i]);
	}
	board.bank &= 3, board.romBank &= 1, board.running &= 1, board.blind &= 1;
	shape = before;
	if (board.running) {
		shapeSet();
	}
	board.zero %= shape.whole;
	painterBankSet();
	for (unsigned i = 0; i < SIZE; i++) {
		colorSet(i);
	}
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

// --- The scrambled board ---

#include "kramkeys.inc"

static unsigned half(unsigned way, unsigned key, unsigned from) {  // how four bits come out, by two of the address
	static const uint8_t places[4][4] = { { 0, 1, 2, 3 }, { 1, 2, 3, 0 }, { 2, 3, 0, 1 }, { 1, 0, 3, 2 } };  // (the lowest first)
	unsigned to = 0;
	for (unsigned i = 0; i < 4; i++) {
		to |= (from >> places[way][i] & 1) << i;
	}
	key ^= 2;
	if (way == 3) {
		key = (key & 1) << 3 | (key & 4) | (key >> 2 & 2) | (key >> 1 & 1);
	}
	return to ^ key;
}

static uint8_t unscramble(unsigned at, uint8_t from) {
	unsigned const way[2] = { (at >> 1 & 1) << 1 | (at >> 5 & 1), (at >> 7 & 1) << 1 | (at >> 3 & 1) };
	unsigned const place = (at & 0x7F00) >> 4 | (at >> 6 & 1) << 3 | (at >> 4 & 1) << 2 | (at >> 2 & 1) << 1 | (at & 1);
	unsigned key[2] = { 0, 0 };
	for (unsigned i = 0; i < 2; i++) {
		if (way[i] == 0 || way[i] == 3) {
			char const k = keys[i][place >> 7][place & 127];
			if (k == '?') {
				return 0x63;
			}
			key[i] = (unsigned) (k <= '9' ? k - '0' : k - 'A' + 10);
		}
	}
	unsigned const a = half(way[0], key[0], (from & 0x10) >> 1 | (from & 7)), b = half(way[1], key[1], (from & 0xE0) >> 4 | (from & 8) >> 3);
	return (uint8_t) ((b & 14) << 4 | (a & 8) << 1 | (b & 1) << 3 | (a & 7));
}

static void rateFind(void);

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "COIN", "SPARE", "IN0", "AN0", "AN1", "AN2", "AN3" };
	static const struct { const char* machine; enum Kind kind; } machines[] = { { "qix", PLAIN }, { "mcu", GUARDED }, { "kram3", SCRAMBLED }, { "zookeep", LARGE },
		{ "zookeepbl", LARGE_PLAIN }, { "slither", OTHER } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const painting = arcMemory("videocpu"), *const sound = arcMemory("audiocpu"), *const guard = arcMemory("mcu");
	unsigned n = 0;
	memset(&hw, 0, sizeof(hw));
	while (n < sizeof(machines) / sizeof(machines[0]) && strcmp(machines[n].machine, arcGame.set->machine)) {
		n++;
	}
	bool good = n < sizeof(machines) / sizeof(machines[0]);
	if (good) {
		hw.kind = machines[n].kind;
		hw.guarded = hw.kind == GUARDED || hw.kind == LARGE, hw.large = hw.kind == LARGE || hw.kind == LARGE_PLAIN;
		good = program && program->size >= 0x10000 && painting && painting->size >= (hw.large ? 0x12000u : 0x10000u) && (hw.kind == OTHER || (sound && sound->size >= 0x10000))
			&& (!hw.guarded || (guard && guard->size >= 0x800));
	}
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 16; i++) {  // Resistors to ground behind one of 10 kilohms, of which none is as loud as it gets
		static const double ohms[4] = { 22250, 10250, 5850, 3550 };
		double all = 0;
		for (unsigned k = 0; k < 4; k++) {
			all += i >> k & 1 ? 1 / ohms[k] : 0;
		}
		hw.louder[i] = i ? 1 / all / (1 / all + 10000) : 1;
	}
	hw.program = program->data, hw.painting = painting->data;

	memset(&bus, 0, sizeof(bus));
	bus.readOther = mainReadOther, bus.writeOther = mainWriteOther;
	unsigned const low = hw.large ? 0 : 0x8000;
	arc6809Map(&bus, low, low + 0x3FF, board.shared, board.shared);
	arc6809Map(&bus, low + 0x400, low + 0x7FF, board.ram, board.ram);
	arc6809Map(&bus, hw.large ? 0x8000 : 0xA000, 0xFFFF, program->data + (hw.large ? 0x8000 : 0xA000), NULL);
	memset(&painterBus, 0, sizeof(painterBus));
	painterBus.readOther = painterReadOther, painterBus.writeOther = painterWriteOther;
	arc6809Map(&painterBus, 0x8000, 0x83FF, board.shared, board.shared);
	arc6809Map(&painterBus, 0x8400, 0x87FF, board.kept, board.kept);
	arc6809Map(&painterBus, 0x9000, 0x93FF, board.palette, NULL);
	arc6809Map(&painterBus, 0xA000, 0xFFFF, painting->data + 0xA000, NULL);
	if (hw.kind == SCRAMBLED) {
		for (unsigned i = 0; i < 0x6000; i++) {
			hw.opcodes[0][i] = unscramble(0xA000 + i, program->data[0xA000 + i]);
			hw.opcodes[1][i] = unscramble(0xA000 + i, painting->data[0xA000 + i]);
		}
		for (unsigned page = 0xA0; page < 0x100; page++) {
			bus.opcodes[page] = hw.opcodes[0] + ((page - 0xA0) << 8), painterBus.opcodes[page] = hw.opcodes[1] + ((page - 0xA0) << 8);
		}
	}
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.kind = ARC_6802, soundBus.read = soundRead, soundBus.write = soundWrite;
	for (unsigned page = 0xD0; page < 0x100 && hw.kind != OTHER; page++) {
		soundBus.pages[page] = sound->data + (page << 8);
	}
	guardBus = (struct Arc6805Bus) { hw.guarded ? guard->data : NULL, false, guardIn, guardOut };
	memset(wires, 0, sizeof(wires));
	wires[CONTROLS] = (struct PiaBus) { .in = controlsIn, .open = true };
	if (hw.kind == OTHER) {
		wires[SPARE] = (struct PiaBus) { .in = ballDown, .line = firstNoiseLine, .open = true };
		wires[SECOND] = (struct PiaBus) { .in = ballAcross, .line = secondNoiseLine, .open = true };
		wires[TO_SOUND] = (struct PiaBus) { .in = otherIn, .out = otherOut, .asks = toSoundAsks };
	} else {
		wires[SPARE] = (struct PiaBus) { .in = spareIn, .open = true };
		wires[SECOND] = (struct PiaBus) { .in = secondIn, .out = secondOut, .open = true };
		wires[TO_SOUND] = (struct PiaBus) { toSoundIn, toSoundOut, toSoundLine, toSoundAsks, false };
		wires[SOUND] = (struct PiaBus) { soundIn, soundOut, soundLine, soundAsks, false };
	}
	painterBankSet();

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.soundRate = hw.kind == OTHER ? (double) OTHER_HERTZ / SN_CLOCKS / NOISE_STEPS : SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcKept = (struct ArcKept) { board.kept, sizeof(board.kept) };
	arcWork = arcWatched[0] = (struct ArcWork) { board.shared, sizeof(board.shared), low };
	arcWatched[1] = (struct ArcWork) { board.ram, sizeof(board.ram), low + 0x400 };
	arcWatched[2] = (struct ArcWork) { board.kept, sizeof(board.kept), 0x8400 };
	arcWatched[3] = (struct ArcWork) { board.palette, sizeof(board.palette), 0x9000 };
	arcWatched[4] = (struct ArcWork) { board.dots, sizeof(board.dots), 0 };
	rateFind();
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (hw.kind == OTHER) {
		arcStreamPart(&noises[0]);
		arcStreamPart(&noises[1]);
	} else {
		arcStreamPart(&voice);
	}
	return true;
}

// --- Running ---

static void power(void) {
	static uint8_t kept[sizeof(board.kept)];
	memcpy(kept, board.kept, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, kept, sizeof(kept));
	clocksSet();
	for (unsigned i = 0; i < SIZE; i++) {
		colorSet(i);
	}
	for (unsigned i = 0; i < CHIPS; i++) {
		piaPower(&board.pia[i]);
	}
	board.level = 128;
	arcDacPower(&board.dac);
	board.dac.slow = 6;  // (1 uF into 1.5 kilohms: it is 69 samples)
	double const rate = arcOutput.soundRate;
	arcStreamSet(&voice, rate, rate, 1.0);
	for (unsigned i = 0; i < 2; i++) {
		snPower(&board.noise[i]);
		arcStreamSet(&noises[i], rate, rate, 0.50);
	}
	board.crtRegisters[WIDE] = 0xFF, board.crtRegisters[ROWS] = 0x7F, board.crtRegisters[HIGH] = 0x1F;  // (as MAME has them)
	shape = before;
	board.zero = -shape.shown * shape.line;
	arcCoinLocks(1, hw.kind != OTHER);
	painterBankSet();
	arc6809Power(&board.cpu, &bus);
	arc6809Power(&board.painter, &painterBus);
	if (hw.kind != OTHER) {
		arc6801Power(&board.sound, &soundBus);
	}
	if (hw.guarded) {
		arc6805Power(&board.guard, &guardBus);
	}
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned n;
	clocksSet();
	board.drawn = 0;
	board.end = blankAfter(0);
	uint32_t at = 0;
	while (at < (uint32_t) board.end) {
		at = at + SLICE < (uint32_t) board.end ? at + SLICE : (uint32_t) board.end;
		int64_t const until = arcCycles(&board.clock, at);
		arc6809Run(&board.cpu, &bus, until);
		arc6809Run(&board.painter, &painterBus, until);
		if (hw.kind != OTHER) {
			arc6801Run(&board.sound, &soundBus, arcCycles(&board.soundClock, at));
		} else {
			for (unsigned i = 0; i < 2; i++) {
				if (board.ready[i] && at >= board.ready[i]) {
					board.ready[i] = 0;
					piaFirst(&board.pia[SPARE + i], &wires[SPARE + i], 1, true);
				}
			}
		}
		if ((int64_t) at >= (int64_t) board.zero + shape.whole) {
			board.zero += shape.whole, board.blind = 0;
			board.origin = (uint16_t) (board.crtRegisters[START] << 8 | board.crtRegisters[START + 1]);
		}
		int const line = lineAt(at);
		piaFirst(&board.pia[TO_SOUND], &wires[TO_SOUND], 1, board.running && line >= shape.sync && line < shape.sync + SYNC);
	}
	uint32_t const ticks = at;
	if (board.running) {
		arcOutput.height = shape.shown < HEIGHT ? shape.shown : HEIGHT;
		drawTo(shape.shown);
	} else {
		memset(arcPicture, 0, WIDTH * HEIGHT * sizeof(arcPicture[0]));
	}
	board.zero -= (int32_t) ticks;

	int64_t const passed = arcCycles(&board.clock, ticks);
	if (hw.kind == OTHER) {
		int64_t const steps = arcCycles(&board.noiseClock, ticks);
		for (unsigned i = 0; i < 2; i++) {
			snTo(&board.noise[i], NOISE_STEPS, steps, &noises[i]);
			snFrame(&board.noise[i], steps);
			board.ready[i] = board.ready[i] > ticks ? board.ready[i] - ticks : board.ready[i] != 0;
		}
		arcClockFrame(&board.noiseClock, ticks);
		n = noises[0].count - 1;
		memset(sums, 0, 2 * n * sizeof(sums[0]));
		arcStreamMix(&noises[0], sums, n);
		arcStreamMix(&noises[1], sums, n);
	} else {
		int64_t const cycles = arcCycles(&board.soundClock, ticks);
		arcDacTo(&board.dac, STEPS, cycles, &voice);
		arcDacFrame(&board.dac, cycles);
		arcClockFrame(&board.soundClock, ticks);
		arc6801Frame(&board.sound, cycles);
		n = voice.count - 1;
		memset(sums, 0, 2 * n * sizeof(sums[0]));
		arcStreamMix(&voice, sums, n);
	}
	arcSoundFinish(sums, n);
	if (hw.guarded) {
		guardTo(ticks);
		board.guard.clock -= arcClockFrame(&board.guardClock, ticks);
	}
	arcClockFrame(&board.clock, ticks);
	board.cpu.clock -= passed, board.painter.clock -= passed;
}

// How often a second its blank comes is known when the program has told the 68A45, which it does at its start.
static void rateFind(void) {
	enum { MOST = 300 };
	arcOutput.frameRate = (double) BASE_HERTZ / before.whole;
	power();
	for (unsigned i = 0; i < MOST && !board.running; i++) {
		frame();
	}
	if (board.running) {
		frame();
		arcOutput.frameRate = (double) BASE_HERTZ / shape.whole;
	}
	memset(&board, 0, sizeof(board));
}

static void mode(void) {
}

const struct ArcBoard qixBoard = { "Taito America's board of 1981 with a painter of its own", load, unload, power, frame, mode };

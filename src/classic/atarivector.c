/* Copyright (c) Brad Oliver, Bernd Wiebelt, Allard van der Bas, Nicola Salmoria, Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/bwidow.cpp, bwidow_a.cpp, tempest.cpp, bzone.cpp, bzone_a.cpp and redbaron.cpp (BSD-3-Clause). */

// Atari's boards with a 6502 and the analog vector generator. What is where differs from one to the next: a list of places says it. Most have one
// or two POKEYs and 64 bytes that stay without power, some the math box.

#include "atarivector.h"
#include "atarivectorcircuits.h"
#include "avgdvg.h"
#include "mathbox.h"
#include "../cpu6502.h"
#include "../discrete/node.h"
#include "../er2055.h"
#include "../pokey.h"
#include "../psg.h"

#include <stdio.h>
#include <string.h>

enum { HERTZ = AVG_HERTZ / 8, WAKE = 4096 * 12 / 8, MOST_LINES = 4, SOUNDS = 48000, PSG_STEPS = 1000000 / 8 };
#define NEVER INT64_MAX

enum What {
	NOTHING, SWITCHES, IN3, IN4, DSW0, DSW1, DSW2, PAIRS, BOTH_STICKS, IN_1808, IN_1809, ANALOG, ANALOG_WHICH,
	POKEY_1, POKEY_2, PSG, GO, STOP, DOG, ACKNOWLEDGE, DOG_AND_ACKNOWLEDGE, KEPT, KEPT_DATA, KEPT_CONTROL, MATH_STATUS, MATH_LOW, MATH_HIGH, MATH,
	SPACDUEL_COINS, TEMPEST_COINS, TEMPEST_LAMPS, COLORS, TANK_SOUNDS, PLANE_SOUNDS,
};
struct Place {
	uint16_t from, to;
	uint8_t reads, writes;
};

static const struct Place bwidowPlaces[] = {
	{ 0x6000, 0x67FF, POKEY_1, POKEY_1 }, { 0x6800, 0x6FFF, POKEY_2, POKEY_2 }, { 0x7000, 0x7000, KEPT, 0 }, { 0x7800, 0x7800, SWITCHES, 0 },
	{ 0x8000, 0x8000, IN3, 0 }, { 0x8800, 0x8800, IN4, 0 }, { 0x8840, 0x8840, 0, GO }, { 0x8880, 0x8880, 0, STOP }, { 0x88C0, 0x88C0, 0, ACKNOWLEDGE },
	{ 0x8900, 0x8900, 0, KEPT_CONTROL }, { 0x8940, 0x897F, 0, KEPT_DATA }, { 0, 0, 0, 0 },
};
static const struct Place bwidowpPlaces[] = {
	{ 0x0800, 0x080F, POKEY_1, POKEY_1 }, { 0x0810, 0x081F, POKEY_2, POKEY_2 }, { 0x1000, 0x1000, BOTH_STICKS, 0 }, { 0x1800, 0x1800, SWITCHES, 0 },
	{ 0x2000, 0x2000, 0, GO }, { 0x2800, 0x2800, 0, STOP }, { 0x3000, 0x3000, 0, DOG }, { 0x6000, 0x6000, 0, ACKNOWLEDGE }, { 0x8000, 0x803F, 0, KEPT_DATA },
	{ 0x8800, 0x8800, 0, KEPT_CONTROL }, { 0x9000, 0x9000, KEPT, 0 }, { 0, 0, 0, 0 },
};
static const struct Place spacduelPlaces[] = {
	{ 0x0800, 0x0800, SWITCHES, 0 }, { 0x0900, 0x0907, PAIRS, 0 }, { 0x0A00, 0x0A00, KEPT, 0 }, { 0x0C00, 0x0C00, 0, SPACDUEL_COINS }, { 0x0C80, 0x0C80, 0, GO },
	{ 0x0D80, 0x0D80, 0, STOP }, { 0x0E00, 0x0E00, 0, ACKNOWLEDGE }, { 0x0E80, 0x0E80, 0, KEPT_CONTROL }, { 0x0F00, 0x0F3F, 0, KEPT_DATA },
	{ 0x1000, 0x13FF, POKEY_1, POKEY_1 }, { 0x1400, 0x17FF, POKEY_2, POKEY_2 }, { 0, 0, 0, 0 },
};
static const struct Place tempestPlaces[] = {
	{ 0x0800, 0x080F, 0, COLORS }, { 0x0C00, 0x0C00, SWITCHES, 0 }, { 0x0D00, 0x0D00, DSW1, 0 }, { 0x0E00, 0x0E00, DSW2, 0 }, { 0x4000, 0x4000, 0, TEMPEST_COINS },
	{ 0x4800, 0x4800, 0, GO }, { 0x5000, 0x5000, 0, DOG_AND_ACKNOWLEDGE }, { 0x5800, 0x5800, 0, STOP }, { 0x6000, 0x603F, 0, KEPT_DATA },
	{ 0x6040, 0x6040, MATH_STATUS, KEPT_CONTROL }, { 0x6050, 0x6050, KEPT, 0 }, { 0x6060, 0x6060, MATH_LOW, 0 }, { 0x6070, 0x6070, MATH_HIGH, 0 },
	{ 0x6080, 0x609F, 0, MATH }, { 0x60C0, 0x60CF, POKEY_1, POKEY_1 }, { 0x60D0, 0x60DF, POKEY_2, POKEY_2 }, { 0x60E0, 0x60E0, 0, TEMPEST_LAMPS }, { 0, 0, 0, 0 },
};
#define TANKS { 0x0800, 0x0800, SWITCHES, 0 }, { 0x0A00, 0x0A00, DSW0, 0 }, { 0x0C00, 0x0C00, DSW1, 0 }, { 0x1200, 0x1200, 0, GO }, \
	{ 0x1400, 0x1400, 0, DOG }, { 0x1600, 0x1600, 0, STOP }, { 0x1800, 0x1800, MATH_STATUS, 0 }, { 0x1860, 0x187F, 0, MATH }
static const struct Place bzonePlaces[] = {
	TANKS, { 0x1810, 0x1810, MATH_LOW, 0 }, { 0x1818, 0x1818, MATH_HIGH, 0 }, { 0x1820, 0x182F, POKEY_1, POKEY_1 }, { 0x1840, 0x1840, 0, TANK_SOUNDS },
	{ 0, 0, 0, 0 },
};
static const struct Place bradleyPlaces[] = {
	TANKS, { 0x1808, 0x1808, IN_1808, 0 }, { 0x1809, 0x1809, IN_1809, 0 }, { 0x180A, 0x180A, ANALOG, 0 }, { 0x1810, 0x1810, MATH_LOW, 0 },
	{ 0x1818, 0x1818, MATH_HIGH, 0 }, { 0x1820, 0x182F, POKEY_1, POKEY_1 }, { 0x1840, 0x1840, 0, TANK_SOUNDS }, { 0x1848, 0x1850, 0, ANALOG_WHICH }, { 0, 0, 0, 0 },
};
static const struct Place dsrtwarsPlaces[] = {
	TANKS, { 0x1810, 0x1810, MATH_LOW, 0 }, { 0x1818, 0x1818, MATH_HIGH, 0 }, { 0x1820, 0x1821, 0, PSG }, { 0x1828, 0x1828, IN3, 0 }, { 0, 0, 0, 0 },
};
static const struct Place redbaronPlaces[] = {
	TANKS, { 0x1802, 0x1802, IN4, 0 }, { 0x1804, 0x1804, MATH_LOW, 0 }, { 0x1806, 0x1806, MATH_HIGH, 0 }, { 0x1808, 0x1808, 0, PLANE_SOUNDS },
	{ 0x180C, 0x180C, 0, KEPT_CONTROL }, { 0x1810, 0x181F, POKEY_1, POKEY_1 }, { 0x1820, 0x185F, KEPT, KEPT_DATA }, { 0, 0, 0, 0 },
};

enum Sound { AMPLIFIED, FILTERED, TEMPEST, TANK, PLANE, BOOTLEG };
struct Machine {
	const char* name;
	const struct Place* places;
	enum AvgKind beam;
	enum Sound sound;
	uint8_t wakes;                 // WAKEs to a frame; 0: a frame is a sixtieth of a second
	bool nmi, isHalf;              // of its interrupt; and it sees only 15 lines of addresses
	uint16_t ram, list, listSize;  // memory: how much from 0 on, and where the vectors are
	uint16_t rom, rom2;            // the first address of each of two stretches; the first ends where the places' last one begins (see romMap)
	uint16_t romEnd;
	uint16_t wide, high;
	int patience;                  // the watchdog's, in ticks; 0: none
	bool kicked;                   // it only begins with the first kick
};
static const struct Machine machines[] = {
	{ "bwidow", bwidowPlaces, AVG_ANALOG, AMPLIFIED, 4, false, false, 0x800, 0x2000, 0x800, 0x2800, 0x9000, 0x5FFF, 480, 440, 0, false },
	{ "bwidowp", bwidowpPlaces, AVG_ANALOG, AMPLIFIED, 4, false, false, 0x800, 0x4000, 0x800, 0x4800, 0xA000, 0x6FFF, 480, 440, 3 * HERTZ, true },
	{ "gravitar", bwidowPlaces, AVG_ANALOG, FILTERED, 4, false, false, 0x800, 0x2000, 0x800, 0x2800, 0x9000, 0x5FFF, 420, 400, 0, false },
	{ "lunarbat", spacduelPlaces, AVG_ANALOG, FILTERED, 4, false, false, 0x400, 0x2000, 0x800, 0x2800, 0x4000, 0x3FFF, 500, 440, 0, false },
	{ "spacduel", spacduelPlaces, AVG_ANALOG, FILTERED, 4, false, false, 0x400, 0x2000, 0x800, 0x2800, 0x4000, 0x3FFF, 540, 400, 0, false },
	{ "tempest", tempestPlaces, AVG_SIDEWAYS, TEMPEST, 0, false, false, 0x800, 0x2000, 0x1000, 0x9000, 0xF000, 0xDFFF, 580, 570, 4096 * 256 / 8, false },
	{ "bzone", bzonePlaces, AVG_WINDOW, TANK, 6, true, true, 0x400, 0x2000, 0x1000, 0x3000, 0x3000, 0x7FFF, 580, 400, 3 * HERTZ, true },
	{ "bradley", bradleyPlaces, AVG_WINDOW, TANK, 6, true, true, 0x800, 0x2000, 0x1000, 0x3000, 0x3000, 0x7FFF, 580, 400, 3 * HERTZ, true },
	{ "dsrtwars", dsrtwarsPlaces, AVG_WINDOW, BOOTLEG, 6, true, false, 0x400, 0x2000, 0x1000, 0x3000, 0xF800, 0x7FFF, 580, 400, 3 * HERTZ, true },
	{ "redbaron", redbaronPlaces, AVG_WINDOW, PLANE, 4, true, true, 0x400, 0x2000, 0x1000, 0x3000, 0x3000, 0x7FFF, 520, 400, 3 * HERTZ, true },
};

// The plane's shots, crashes and squealing: numbers that count down 48,000 times a second. (On the board: a noise register, transistors that
// capacitors open and close, and a 555.)
struct Plane {
	int64_t at;                    // the samples made so far, from the frame's start
	int32_t noiseIn, crashIn, shotIn, squealIn, offIn, onIn;
	int32_t shot, squeal;          // how high the capacitors' levels are
	uint32_t noise;
	uint8_t sounds, crash, isHigh, spare;
};

static struct {
	struct Arc6502 cpu;
	struct ArcClock clock, soundClock;  // the second: of the plane's POKEY, whose crystal is its own, or of the bootleg's PSG
	struct Avg avg;
	struct Pokey pokey[2];
	struct PokeySound pokeySound[2];
	struct Er2055 kept;
	struct MathBox math;
	struct Psg psg;
	struct ArcClock planeClock;
	struct Plane plane;
	int64_t wake, dog;             // when these come, in ticks from the frame's start
	uint64_t before;               // ticks before this frame, of which the program sees a clock
	uint8_t ram[0x800], list[0x1000], colors[16];
	uint8_t last, second, analog, late, spare[4];
} board;

static struct {
	const struct Machine* m;
	int64_t frame;                 // ticks
	unsigned samples, pokeys;
	const uint8_t* rom;
	const uint32_t *in0, *in3, *in4, *switches[3], *cabinet, *in1808, *in1809, *stick[3], *knob[2], *buttons[2], *inKnob, *inButtons;
	struct ArcPortLine lines[MOST_LINES];
	unsigned lineCount;
	struct PokeyWiring pokey[2];
	struct ArcStream* circuit;
	int16_t loud[0x8000], crash[16];
} hw;
static struct Arc6502Bus bus;
static struct ArcStream voices[2], effects;

// --- Time ---

static int64_t ticksNow(void) {   // of the access that the processor is at
	return arcTicks(&board.clock, board.cpu.clock - 1);
}

static int64_t nextEvent(void) {
	int64_t next = board.wake < board.dog ? board.wake : board.dog;
	int64_t const beam = avgNext(&board.avg);
	return beam != NEVER && beam / 8 < next ? beam / 8 : next;
}

static void eventSet(void) {
	board.cpu.event = arcCycles(&board.clock, nextEvent());
}

// --- Sound ---

static void planeTo(int64_t until) {
	struct Plane* const p = &board.plane;
	for (; p->at < until; p->at++) {
		int32_t sum = 0;
		for (p->noiseIn -= 12000; p->noiseIn <= 0; p->noiseIn += SOUNDS) {
			p->noise = p->noise << 1 | !((p->noise ^ p->noise >> 14) & 1);
		}
		for (p->crashIn -= 330; p->crashIn <= 0; p->crashIn += SOUNDS) {
			p->crash = p->noise & 1 ? p->sounds >> 4 : 0;
		}
		sum += hw.crash[p->crash] * 35 / 100;
		if (!(p->sounds & 4)) {
			p->shot = 32767;
		} else if (!(p->noise & 0x8000) && p->shot > 0) {
			for (p->shotIn -= 1003890; p->shotIn <= 0 && p->shot; p->shotIn += SOUNDS) {  // 32767 levels in 32.64 ms
				p->shot--;
			}
			sum += hw.loud[p->shot] * 35 / 100;
		}
		if (!(p->sounds & 2)) {
			p->squeal = 0;
		} else {
			if (p->squeal < 32767) {
				for (p->squealIn -= 32210; p->squealIn <= 0 && p->squeal < 32767; p->squealIn += SOUNDS) {  // and in 1.01728 s
					p->squeal++;
				}
			}
			if (p->isHigh) {
				for (p->offIn -= 2268 - 1134 * p->squeal / 32767; p->offIn <= 0; p->offIn += SOUNDS) {
					p->isHigh = 0;
				}
			} else {
				for (p->onIn -= 1134; p->onIn <= 0; p->onIn += SOUNDS) {
					p->isHigh = 1;
				}
			}
		}
		sum += p->isHigh ? 32767 * 40 / 100 : 0;
		arcStreamAdd(&effects, sum, sum);
	}
}

static uint8_t psgSwitches(unsigned port) {
	return port ? 0 : (uint8_t) *hw.in3;
}
static const struct PsgWiring psgWiring = { .steps = 32, .in = psgSwitches };

static void soundTo(uint64_t ticks) {        // all chips up to a time
	int64_t const cycle = hw.m->sound == PLANE ? arcCycles(&board.soundClock, (int64_t) ticks) : (int64_t) ticks;
	for (unsigned n = 0; n < hw.pokeys; n++) {
		pokeyTo(&board.pokey[n], &board.pokeySound[n], &hw.pokey[n], cycle, &voices[n]);
	}
	if (hw.m->sound == PLANE) {
		planeTo(arcCycles(&board.planeClock, (int64_t) ticks));
	} else if (hw.m->sound == BOOTLEG) {
		psgTo(&board.psg, &psgWiring, arcCycles(&board.soundClock, (int64_t) ticks), &voices[0]);
	}
}

static uint8_t pokeyAll0(void) {
	return hw.m->sound == PLANE ? (uint8_t) *hw.stick[board.second ? 0 : 1] : hw.m->sound == TANK ? (uint8_t) *hw.in3 : (uint8_t) *hw.switches[0];
}
static uint8_t pokeyAll1(void) {
	return (uint8_t) *hw.switches[1];
}
static uint8_t pokeyPot0(unsigned n) {       // tempest's switches are on lines that count
	unsigned const data = (*hw.inKnob & 0xF0) | (*hw.knob[board.second] & 0x0F);
	return data >> n & 1 ? 0 : 228;
}
static uint8_t pokeyPot1(unsigned n) {
	unsigned const data = (*hw.inButtons & 0xE7) | (*hw.buttons[board.second] & 3) << 3;
	return data >> n & 1 ? 0 : 228;
}

// --- Memory ---

static uint8_t switchesNow(void) {           // and what the board itself has on their port
	uint8_t data = (uint8_t) *hw.in0;
	for (unsigned i = 0; i < hw.lineCount; i++) {
		bool const isClock = !strcmp(hw.lines[i].name, "clock_r");
		bool const high = isClock ? (board.before + (uint64_t) ticksNow()) & 0x100 : avgDone(&board.avg);
		data = (uint8_t) (high != hw.lines[i].low ? data | hw.lines[i].mask : data & ~hw.lines[i].mask);
	}
	return data;
}

static uint8_t pairsNow(unsigned which) {    // spacduel's switches, two at a time
	static const uint8_t first[6] = { 0x08, 0x08, 0x01, 0x01, 0x10, 0x10 }, second[5] = { 0x04, 0x04, 0x02, 0x02, 0x20 };
	uint32_t const one = *hw.in3, two = *hw.in4, options = *hw.switches[2];
	switch (which) {
	case 5: return (uint8_t) ((two & 0x10) << 3 | (options & 1 ? 0 : 0x40));
	case 6: return (uint8_t) ((one & 0x40) << 1 | (options & 2 ? 0 : 0x40));
	case 7: return (uint8_t) (*hw.cabinet | (options & 4 ? 0 : 0x40));
	default: {
		uint32_t const from = which == 1 || which == 3 ? two : one;
		return (uint8_t) ((from & first[which] ? 0x80 : 0) | (from & second[which] ? 0x40 : 0));
	}
	}
}

static const struct Place* placeOf(unsigned at, bool isRead) {
	const struct Place* p = hw.m->places;
	while (p->to && (at < p->from || at > p->to || !(isRead ? p->reads : p->writes))) {
		p++;
	}
	return p;
}

static uint8_t readOther(uint16_t address) {
	unsigned const at = hw.m->isHalf ? address & 0x7FFF : address;
	unsigned const what = placeOf(at, true)->reads;
	switch (what) {
	case SWITCHES: return switchesNow();
	case IN3: return (uint8_t) *hw.in3;
	case IN4: return (uint8_t) *hw.in4;
	case DSW0: case DSW1: case DSW2: return (uint8_t) *hw.switches[what - DSW0];
	case PAIRS: return pairsNow(at & 7);
	case BOTH_STICKS: return (uint8_t) ((*hw.in4 & 15) | (*hw.in3 & 15) << 4);
	case IN_1808: return (uint8_t) *hw.in1808;
	case IN_1809: return (uint8_t) *hw.in1809;
	case ANALOG: return board.analog;
	case POKEY_1: case POKEY_2:
		soundTo((uint64_t) ticksNow());
		return pokeyBoardRead(&board.pokey[what - POKEY_1], &hw.pokey[what - POKEY_1], at & 15);
	case KEPT: return er2055Read(&board.kept);
	case MATH_LOW: return (uint8_t) board.math.result;
	case MATH_HIGH: return (uint8_t) ((uint16_t) board.math.result >> 8);
	default: return 0;
	}
}

static void keptControl(uint8_t data) {
	er2055Control(&board.kept, data >> 3 & 1, true, !(data >> 2 & 1), data >> 1 & 1);
	er2055Clock(&board.kept, data & 1);
}

static void writeOther(uint16_t address, uint8_t data) {
	unsigned const at = hw.m->isHalf ? address & 0x7FFF : address;
	const struct Place* const place = placeOf(at, false);
	int64_t const now = ticksNow();
	switch (place->writes) {
	case POKEY_1: case POKEY_2:
		soundTo((uint64_t) now);
		pokeyBoardWrite(&board.pokey[place->writes - POKEY_1], &hw.pokey[place->writes - POKEY_1], at & 15, data);
		break;
	case PSG:
		soundTo((uint64_t) now);
		if (at & 1) {
			psgAddress(&board.psg, data);
		} else {
			psgWrite(&board.psg, &psgWiring, data);
		}
		break;
	case GO:
		avgGo(&board.avg, now * 8);
		eventSet();
		break;
	case STOP:
		avgReset(&board.avg);
		eventSet();
		break;
	case DOG_AND_ACKNOWLEDGE: case DOG:
		board.dog = hw.m->patience ? now + hw.m->patience : NEVER;
		eventSet();
		if (place->writes == DOG) {
			break;
		}
		// fall through
	case ACKNOWLEDGE: board.cpu.cpu.irq = 0; break;
	case KEPT_DATA:
		er2055Address(&board.kept, (hw.m->sound == PLANE ? at ^ 0x20 : at) & 0x3F);
		er2055Data(&board.kept, data);
		break;
	case KEPT_CONTROL: keptControl(data); break;
	case MATH: mathBoxGo(&board.math, at & 31, data); break;
	case ANALOG_WHICH:
		if (at - place->from < 3) {
			board.analog = (uint8_t) *hw.stick[at - place->from];
		}
		break;
	case SPACDUEL_COINS:
		if (data != board.last) {
			board.last = data;
			board.avg.flipX = !(data >> 6 & 1), board.avg.flipY = !(data >> 7);
			arcCoinLocks(7, data >> 3 & 1 ? 0 : 7);
		}
		break;
	case TEMPEST_COINS: board.avg.flipX = data >> 3 & 1, board.avg.flipY = data >> 4 & 1; break;
	case TEMPEST_LAMPS: board.second = data >> 2 & 1; break;
	case COLORS: board.colors[at & 15] = data; break;
	case TANK_SOUNDS: arcDiscreteWrite((uint64_t) now, BZ_INPUT, data); break;
	case PLANE_SOUNDS:
		board.second = data & 1;
		if (data != board.plane.sounds) {
			soundTo((uint64_t) now);
			board.plane.sounds = data;
		}
		break;
	default: break;
	}
}

static uint16_t listRead(unsigned at) {      // for the vector generator, which sees what the processor does there
	unsigned const from = hw.m->list + at;
	const uint8_t* const page = bus.read[from >> 8];
	return page ? page[from & 0xFF] : 0;
}

// --- The board ---

static void reset(int64_t now) {
	arc6502Reset(&board.cpu, &bus);
	board.cpu.cpu.irq = 0;
	avgReset(&board.avg);
	mathBoxReset(&board.math);
	keptControl(0);
	board.wake = now + WAKE;
	board.dog = hw.m->patience && !hw.m->kicked ? now + hw.m->patience : NEVER;
}

static void event(int64_t cycle) {
	int64_t const until = arcTicks(&board.clock, cycle);
	for (int64_t at = nextEvent(); at <= until; at = nextEvent()) {
		pokeySlice(hw.m->sound == PLANE ? arcCycles(&board.soundClock, at) : at);
		if (board.dog <= at) {
			if (hw.circuit) {
				arcDiscreteTo((uint64_t) at);
				arcDiscreteReset();
			}
			reset(at);
		} else if (board.wake <= at) {
			board.wake += WAKE;
			if (!hw.m->nmi) {
				board.cpu.cpu.irq = 1;
				arc6502Seen(&board.cpu);
			} else if (*hw.in0 & 0x10) {     // not while the test switch is on
				board.cpu.cpu.nmi = true;
				arc6502Seen(&board.cpu);
			}
		} else {
			avgTo(&board.avg, at * 8 + 7);
		}
	}
	eventSet();
}

static void stateLoaded(void) {
	arc6502Loaded(&board.cpu);
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.soundClock.hertz = hw.m->sound == PLANE ? 1500000 : PSG_STEPS, board.soundClock.base = HERTZ;
	board.planeClock.hertz = SOUNDS, board.planeClock.base = HERTZ;
	avgLoaded(&board.avg);
	er2055Loaded(&board.kept);
	for (unsigned n = 0; n < hw.pokeys; n++) {
		pokeyBoardLoaded(&board.pokey[n], &board.pokeySound[n]);
	}
	if (hw.m->sound == BOOTLEG) {
		psgLoaded(&board.psg);
	}
	board.plane.at = 0;
	board.plane.crash &= 15, board.plane.shot &= 0x7FFF, board.plane.squeal &= 0x7FFF;
	board.second &= 1, board.late &= 1;
	board.wake = board.wake < -WAKE || board.wake > 2 * WAKE ? WAKE : board.wake;
	board.dog = board.dog < -WAKE || !hw.m->patience ? NEVER : board.dog;
	eventSet();
}

static void unload(void) {
	arcVectorFree();
	memset(&hw, 0, sizeof(hw));
}

static void planeLoad(void) {
	for (unsigned i = 0; i < 0x8000; i++) {
		hw.loud[0x7FFF - i] = (int16_t) (0x7FFF / arcExp(i / 4096.0));
	}
	for (unsigned i = 0; i < 16; i++) {        // four resistors, each to the supply or to ground
		static const double ohms[4] = { 8200, 3900, 2200, 1000 };
		double toGround = 1.0 / (5600 + 680), toSupply = 1 / 6e12;
		for (unsigned k = 0; k < 4; k++) {
			*(i >> k & 1 ? &toSupply : &toGround) += 1 / ohms[k];
		}
		double const r0 = 1 / toGround, r1 = 1 / toSupply;
		hw.crash[i] = (int16_t) (32767 * r0 / (r0 + r1));
	}
}

static bool soundLoad(char* problem, size_t size) {
	enum Sound const s = hw.m->sound;
	hw.pokeys = s == AMPLIFIED || s == FILTERED || s == TEMPEST ? 2 : s == BOOTLEG ? 0 : 1;
	for (unsigned n = 0; n < hw.pokeys; n++) {
		struct PokeyWiring* const w = &hw.pokey[n];
		switch (s) {
		case AMPLIFIED: pokeyWire(w, POKEY_AMPLIFIED, 1e3, 0, 5.0, HERTZ); break;
		case FILTERED: pokeyWire(w, POKEY_AMPLIFIED, 1e3, n ? 0 : 0.22e-6, 5.0, HERTZ); break;
		case PLANE: pokeyWire(w, POKEY_LINEAR, 0, 0, 5.0, 1500000); break;
		default: pokeyWire(w, POKEY_PULLED, 10e3, 0.015e-6, 5.0, HERTZ); break;
		}
		w->coupled = s == TEMPEST || s == PLANE;
		if (s == TEMPEST) {
			w->pot = n ? pokeyPot1 : pokeyPot0;
		} else {
			w->all = n ? pokeyAll1 : pokeyAll0;
		}
	}
	arcStreamPart(&voices[0]);
	arcStreamPart(&voices[1]);
	arcStreamPart(&effects);
	if (s == PLANE) {
		planeLoad();
	}
	if (s == AMPLIFIED || s == FILTERED || s == TANK) {
		enum AtariVectorCircuit const which = s == AMPLIFIED ? CIRCUIT_BWIDOW : s == FILTERED ? CIRCUIT_GRAVITAR : CIRCUIT_TANKS;
		if (!arcDiscreteLoad(atariVectorCircuit(which), HERTZ, soundTo, problem, size)) {
			return false;
		}
		hw.circuit = arcDiscreteOutput(0, arcOutput.soundRate, 1.0);
		for (unsigned n = 0; n < hw.pokeys; n++) {
			arcDiscreteStream(n, &voices[n], (double) HERTZ / POKEY_SAMPLE, 32768.0 / POKEY_FULL);
		}
	}
	return true;
}

static void romMap(void) {
	const struct Machine* const m = hw.m;
	unsigned const last = m->isHalf ? 0x7FFF : 0xFFFF;
	for (unsigned half = 0; half < 0x10000; half += m->isHalf ? 0x8000 : 0x10000) {
		arc6502Map(&bus, half, half + m->ram - 1, board.ram, board.ram);
		arc6502Map(&bus, half + m->list, half + m->list + m->listSize - 1, board.list, board.list);
		arc6502Map(&bus, half + m->rom, half + m->romEnd, hw.rom + m->rom, NULL);
		if (m->rom2 != m->rom) {
			arc6502Map(&bus, half + m->rom2, half + last, hw.rom + (m->sound == BOOTLEG ? 0x8000 : m->rom2), NULL);
		}
	}
	if (m->sound == TEMPEST) {
		arc6502Map(&bus, 0x3000, 0x3FFF, arcMemory("vectorrom")->data, NULL);
	}
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.m = strcmp(machines[i].name, arcGame.set->machine) ? hw.m : &machines[i];
	}
	const struct ArcMemory* const rom = arcMemory("maincpu");
	const struct ArcMemory* const steps = arcMemory("avg:prom");
	const struct ArcMemory* const vectors = arcMemory("vectorrom");
	if (!hw.m || !rom || rom->size < (hw.m->isHalf ? 0x8000u : hw.m->sound == BOOTLEG ? 0x8800u : 0x10000u) || !steps || steps->size < 0x100
			|| (hw.m->sound == TEMPEST && (!vectors || vectors->size < 0x1000))) {
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	hw.rom = rom->data;
	hw.in0 = arcPort("IN0"), hw.in3 = arcPort("IN3"), hw.in4 = arcPort("IN4"), hw.cabinet = arcPort("CABINET");
	hw.switches[0] = arcPort("DSW0"), hw.switches[1] = arcPort("DSW1"), hw.switches[2] = arcPort("DSW2");
	hw.in1808 = arcPort("1808"), hw.in1809 = arcPort("1809");
	hw.knob[0] = arcPort("KNOBP1"), hw.knob[1] = arcPort("KNOBP2"), hw.buttons[0] = arcPort("BUTTONSP1"), hw.buttons[1] = arcPort("BUTTONSP2");
	hw.inKnob = arcPort("IN1_DSW0"), hw.inButtons = arcPort("IN2");
	bool const isPlane = hw.m->sound == PLANE;
	hw.stick[0] = arcPort(isPlane ? "FAKE1" : "AN0"), hw.stick[1] = arcPort(isPlane ? "FAKE2" : "AN1"), hw.stick[2] = arcPort("AN2");
	hw.lineCount = arcPortLines("IN0", hw.lines, MOST_LINES);

	hw.frame = hw.m->wakes ? WAKE * hw.m->wakes : HERTZ / 60;
	arcOutput.frameRate = (double) HERTZ / (double) hw.frame;
	hw.samples = (unsigned) (SOUNDS / arcOutput.frameRate + 0.5);
	arcOutput.soundRate = hw.samples * arcOutput.frameRate;
	struct AvgWiring wiring = { .kind = hw.m->beam, .read = listRead, .steps = steps->data, .colors = board.colors, .area = { 0, hw.m->wide, 0, hw.m->high } };
	avgLoad(&wiring);

	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6502, bus.readOther = readOther, bus.writeOther = writeOther, bus.event = event;
	romMap();

	arcWork = (struct ArcWork) { board.ram, hw.m->ram, 0 };
	arcWatched[0] = (struct ArcWork) { board.ram, 0x400, 0 };
	arcWatched[1] = (struct ArcWork) { hw.m->ram > 0x400 ? board.ram + 0x400 : NULL, hw.m->ram > 0x400 ? 0x400 : 0, 0x400 };
	arcWatched[2] = (struct ArcWork) { board.list, 0x800, hw.m->list };
	arcWatched[3] = (struct ArcWork) { hw.m->listSize > 0x800 ? board.list + 0x800 : NULL, hw.m->listSize > 0x800 ? 0x800 : 0, hw.m->list + 0x800u };
	arcStatePart(&board, sizeof(board), stateLoaded);
	er2055Blank(&board.kept);
	if (hw.m->sound != TANK && hw.m->sound != BOOTLEG) {
		arcKept.data = board.kept.bytes, arcKept.size = ER2055_SIZE;
	}
	if (!soundLoad(problem, size)) {
		unload();
		return false;
	}
	return true;
}

static void power(void) {
	struct Er2055 const kept = board.kept;
	memset(&board, 0, sizeof(board));
	board.kept = kept;
	er2055Power(&board.kept);
	arcClockSet(&board.clock, (uint64_t) HERTZ * arcCpuPercent / 100, HERTZ);
	arcClockSet(&board.soundClock, hw.m->sound == PLANE ? 1500000 : PSG_STEPS, HERTZ);
	arcClockSet(&board.planeClock, SOUNDS, HERTZ);
	avgPower(&board.avg);
	for (unsigned n = 0; n < 2; n++) {
		pokeyPower(&board.pokey[n], &board.pokeySound[n]);
	}
	psgPower(&board.psg);
	double const pokeyRate = (hw.m->sound == PLANE ? 1500000.0 : HERTZ) / POKEY_SAMPLE;
	double const rate = hw.m->sound == BOOTLEG ? PSG_STEPS : pokeyRate;
	double const loud = hw.m->sound == BOOTLEG ? 0.85 : 32768.0 / POKEY_FULL * (hw.m->sound == TEMPEST ? 0.5 : 1.0);
	arcStreamSet(&voices[0], rate, arcOutput.soundRate, loud);
	arcStreamSet(&voices[1], rate, arcOutput.soundRate, loud);
	arcStreamSet(&effects, SOUNDS, arcOutput.soundRate, 0.5);
	if (hw.circuit) {
		arcDiscretePower();
	}
	arc6502Power(&board.cpu, &bus);
	reset(0);
	eventSet();
	board.late = arcMameLike;
}

static void frame(void) {
	int64_t const cycles = arcCycles(&board.clock, hw.frame);
	arc6502Run(&board.cpu, &bus, cycles);
	arcVectorShow();

	static int32_t sums[2 * ARC_SOUND_MAX];
	memset(sums, 0, 2 * hw.samples * sizeof(sums[0]));
	soundTo((uint64_t) hw.frame);
	if (hw.circuit) {
		arcDiscreteFrame((uint64_t) hw.frame);
		arcStreamMix(hw.circuit, sums, hw.samples);
	} else {
		arcStreamMix(&voices[0], sums, hw.samples);
		if (hw.pokeys > 1) {
			arcStreamMix(&voices[1], sums, hw.samples);
		}
		if (hw.m->sound == PLANE) {
			arcStreamMix(&effects, sums, hw.samples);
		}
	}
	arcSoundFinish(sums, hw.samples);

	arc6502Frame(&board.cpu, cycles);
	int64_t const pokeyCycles = hw.m->sound == PLANE ? arcClockFrame(&board.soundClock, hw.frame) : hw.frame;
	for (unsigned n = 0; n < hw.pokeys; n++) {
		pokeyBoardFrame(&board.pokeySound[n], pokeyCycles);
	}
	if (hw.m->sound == PLANE) {
		board.plane.at -= arcClockFrame(&board.planeClock, hw.frame);
	} else if (hw.m->sound == BOOTLEG) {
		psgFrame(&board.psg, arcClockFrame(&board.soundClock, hw.frame));
	}
	arcClockFrame(&board.clock, hw.frame);
	board.wake -= hw.frame;
	board.dog -= board.dog != NEVER ? hw.frame : 0;
	avgFrame(&board.avg, hw.frame * 8);
	board.before += (uint64_t) hw.frame;
	eventSet();
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard atariVectorBoard = { "Atari's color vector boards", load, unload, power, frame, mode };

/* Copyright (c) Ernesto Corvi, Juergen Buchmueller, Alex Pasadyn, Aaron Giles, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/polepos.cpp (BSD-3-Clause). */

// Namco's racing board of 1982 and 1983: a Z80, and two Z8002s that work out the road and what is on it. The picture's memory is 16 bits wide, and the Z80
// sees its lower halves. The switches, the wheel, the speech and the noise go through the custom chips of four bits that galaga's boards have
// (namcocustom.h). Some copies have only one of those, and one kind a fourth processor for the speech.

#include "galagacircuits.h"
#include "namcocustom.h"
#include "polepos.h"
#include "turns.h"
#include "../adc0804.h"
#include "../tms5220.h"
#include "../z8002.h"

#include <stdio.h>
#include <string.h>

enum { MAIN, SUB1, SUB2, TALKS, CPUS };
enum {
	DOTS = 6144000, FRAME = POLEPOS_LINE * POLEPOS_LINES, UNITS = 4,  // units (turns.h) to a dot
	FRAME_UNITS = FRAME * UNITS, LINE_UNITS = POLEPOS_LINE * UNITS, CYCLE = 2 * UNITS, CYCLES = FRAME / 2, SMALL_CYCLES = FRAME_UNITS / NAMCO_CYCLE,
	SOUNDS = FRAME / (POLEPOS_STEP * POLEPOS_STEPS), MIXED = DOTS / 50 * UNITS,
	ACCESS = 3,                                                      // cycles from the beginning of the Z80's access to its end
	BLANK_LINE = 240, PATIENCE = 16,                                 // the line at which a frame begins here; the dog's blanks
	CONVERTS = ADC0804_CLOCKS * 16 * UNITS, TALK_UP = 25, TALK_DOWN = 256,  // the speech chip's clocks to so many dots
	KEPT = 0x800, NOISES = 4,
};
enum { LATE_CLEAR, LATE_HOLD, LATE_SUB, LATE_NVI };                 // what happens later: see happen()
enum { ON_IRQ, ON_CUSTOMS, ON_SOUND, ON_PEDAL, ON_SUB1, ON_SUB2, ON_START, ON_LETTERS };  // the latch's eight

static struct {
	struct ArcZ80 cpu, talks;
	struct Z8002 subs[2];
	int64_t at[CPUS];              // the same clocks, as if they ran at their own pace
	struct Later later;
	struct PoleposVideo video;
	struct PoleposSound sound;
	struct Tms5220 speaks;
	struct Adc0804 pedal;
	int64_t mixes;                 // when MAME's sound comes next
	uint8_t kept[KEPT], ram[0x400], talkRam[0x100];
	int16_t turns;                 // how far the wheel turned that the 53XX hasn't been told of
	uint16_t product;              // the chip that multiplies
	uint8_t wheel, rightwards;
	uint8_t latch, blanksOn;       // blanksOn: the Z8002s are told of the blank
	uint8_t quiet, late, begun;
	uint8_t factor, told;          // the multiplier's; what the fourth processor was told
	uint8_t spare[7];
} board;
static struct Namco customs;
static struct {
	bool copy, talks, multiplies;
	unsigned chips;
	const uint8_t *waves, *engine, *speech;
	uint32_t speechSize;
	const uint32_t *in, *switchesA, *switchesB, *brake, *gas, *steer;
	struct ArcStream* noises[NOISES];
	int64_t hair;
	struct Turns turns;
} hw;
static struct ArcZ80Bus bus, talkBus;
static struct Z8002Bus subBus[2];
static struct ArcStream spoken;
static const struct Tms5220Wiring speaksWiring = { .kind = TI_5220 };
static unsigned running, line;     // which of the Z8002s; the next line, from the blank on

// --- Time ---

static int64_t units(void) {       // when the Z80's access began
	return (arcZ80Now() - ACCESS) * CYCLE * 100 / arcCpuPercent;
}

static void late(unsigned what, uint8_t data) {  // the others have to come as far first
	laterAdd(&board.later, units(), what, data);
	arcZ80Stop();
}

static int64_t least(int64_t a, int64_t b) {
	return a < b ? a : b;
}

static int64_t lineAt(void) {
	return line < POLEPOS_LINES ? line * (int64_t) LINE_UNITS - hw.hair : INT64_MAX;
}

static int64_t next(void) {
	int64_t const first = least(least(laterNext(&board.later), namcoNext()), least(lineAt(), board.mixes));
	return board.pedal.busy ? least(first, board.pedal.done) : first;
}

// --- Sound ---

static void soundTo(void) {
	int64_t const dots = units() / UNITS;
	poleposSoundTo(&board.sound, hw.waves, hw.engine, dots < 0 ? 0 : dots);
}

static void customOut(unsigned chip, unsigned port, uint8_t data) {
	int64_t const dots = customs.chips[chip].cpu.clock * NAMCO_CYCLE / UNITS;
	if (chip == 1 || chip == 3) {                                        // (the 51XX's: coin counters)
		arcDiscreteWrite(dots < 0 ? 0 : (uint64_t) dots, chip == 3 ? NODE_RELATIVE(NAMCO_54XX_DATA, (int) port) : NAMCO_52XX_DATA, data);
	}
}

static uint8_t speech(uint16_t address) {
	return address < hw.speechSize ? hw.speech[address] : 0xFF;
}

static void speaksTo(int64_t dots) {
	tms5220To(&board.speaks, &speaksWiring, dots * TALK_UP / TALK_DOWN, &spoken);
}

static int64_t talkDots(void) {
	int64_t const dots = arcZ80Now() * 2 * 100 / arcCpuPercent;
	return dots < 0 ? 0 : dots;
}

// --- What the custom chips see ---

static uint8_t coins(void) {                                             // and the lever, and the game's own start
	return (uint8_t) (*hw.in & ~4u) | (board.latch >> ON_START & 1 ? 4 : 0);
}

static uint8_t turned(void) {                                            // one of the wheel's steps at a time
	uint8_t const now = (uint8_t) *hw.steer;
	board.turns = (int16_t) (board.turns + (int8_t) (now - board.wheel) * 2);
	board.wheel = now;
	if (board.turns) {
		board.rightwards = board.turns > 0;
		board.turns = (int16_t) (board.turns + (board.turns > 0 ? -1 : 1));
	}
	return board.turns & 1;
}

static uint8_t customIn(unsigned chip, unsigned port) {
	if (port == NAMCO_K) {
		return 0;
	}
	if (chip == 0) {
		if (hw.copy) {
			return port == 3 ? (uint8_t) *hw.in >> 4 : 0;
		}
		return (uint8_t) ((port < 2 ? (uint8_t) *hw.switchesB : coins()) >> (port & 1 ? 4 : 0)) & 15;
	}
	switch (port) {
	case 0: return turned();
	case 1: return board.rightwards;
	default: return (uint8_t) (*hw.switchesA >> (port & 1 ? 4 : 0)) & 15;
	}
}

static void customNmi(unsigned which, bool on) {
	(void) which;
	board.cpu.nmi |= on;
}

// --- The Z80's bus ---

static uint8_t pedal(void) {
	return (uint8_t) *(board.latch >> ON_PEDAL & 1 ? hw.gas : hw.brake);
}

static void latchSet(unsigned which, bool on, bool now) {  // now: at a reset, when nobody is running
	uint8_t const bit = (uint8_t) (1 << which);
	if (!(board.latch & bit) == !on) {
		return;
	}
	if (which == ON_SOUND || which == ON_PEDAL) {
		int64_t const at = now ? 0 : units();
		if (!now) {
			soundTo();
		}
		adc0804To(&board.pedal, at, pedal());
	}
	board.latch ^= bit;
	switch (which) {
	case ON_IRQ:
		if (!on && !now) {
			late(LATE_CLEAR, 0);
		}
		break;
	case ON_CUSTOMS:
		if (!now) {
			late(LATE_HOLD, !on);
		}
		break;
	case ON_SOUND: poleposSoundOn(&board.sound, on); break;
	case ON_SUB1: case ON_SUB2:
		if (!now) {
			late(LATE_SUB, (uint8_t) ((which - ON_SUB1) << 1 | !on));
		}
		break;
	case ON_LETTERS: board.video.whole = on; break;
	default: break;
	}
}

static uint8_t mainRead(uint16_t at) {
	if (at >= 0x4000 && at < 0x5800) {
		return (uint8_t) board.video.ram[at - 0x4000];
	}
	switch (at >> 12) {
	case 0x8:
		at &= 0x3FF;
		return at < 0x3C0 ? board.ram[at] : board.sound.registers[at & 0x3F];
	case 0x9: return at & 0x100 ? namcoControlRead(0) : namcoRead(0);
	case 0xA: {
		if (at & 0x300) {
			return 0xFF;
		}
		int64_t const now = units();
		adc0804To(&board.pedal, now, pedal());
		unsigned const beam = (unsigned) (BLANK_LINE + (now < 0 ? 0 : now) / LINE_UNITS) % POLEPOS_LINES;
		return (uint8_t) (0xFF ^ (beam >= 128 ? 2 : 0) ^ (board.pedal.ready ? 8 : 0));
	}
	default: return 0xFF;
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at >= 0x4000 && at < 0x5800) {
		uint16_t* const word = &board.video.ram[at - 0x4000];
		*word = (uint16_t) ((*word & 0xFF00) | data);
		return;
	}
	switch (at >> 12) {
	case 0x8:
		at &= 0x3FF;
		if (at < 0x3C0) {
			board.ram[at] = data;
		} else if (board.sound.registers[at & 0x3F] != data) {
			soundTo();
			poleposSoundWrite(&board.sound, at, data);
		}
		break;
	case 0x9:
		(at & 0x100 ? namcoControl : namcoWrite)(0, data, units());
		arcZ80Stop();
		break;
	case 0xA:
		switch (at >> 8 & 3) {
		case 0: latchSet(at & 7, data & 1, false); break;
		case 1: board.quiet = 0; break;
		case 2:
			soundTo();
			board.sound.low = data & 62, board.sound.runs = data & 1;
			break;
		default:
			soundTo();
			board.sound.high = data & 63;
			break;
		}
		break;
	default: break;
	}
}

static uint8_t mainIn(uint16_t port) {
	switch (port & 0xFF) {
	case 0:
		adc0804To(&board.pedal, units(), pedal());
		return adc0804Read(&board.pedal);
	case 2: return hw.copy ? (uint8_t) *hw.steer : 0xFF;
	case 3: return hw.copy ? (uint8_t) *hw.in : 0xFF;
	case 4: return hw.copy ? (uint8_t) *hw.switchesA : 0xFF;
	case 5: return hw.copy ? (uint8_t) *hw.switchesB : 0xFF;
	default: return 0xFF;
	}
}

static void mainOut(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0:
		adc0804To(&board.pedal, units(), pedal());
		adc0804Start(&board.pedal, units(), CONVERTS);
		arcZ80Stop();
		break;
	case 3:
		if (hw.copy) {
			soundTo();
			board.sound.level = data & 15;
		}
		break;
	case 5:
		if (hw.talks) {
			board.told = data | 0xFC;
			board.talks.nmi = 1;
			arcZ80Stop();
		}
		break;
	default: break;
	}
}

// --- The copies' fourth processor ---

static uint8_t talkRead(uint16_t at) {
	return at == 0x4000 ? board.told : 0xFF;                             // (6000: that it has read it)
}

static uint8_t talkIn(uint16_t port) {
	if (port & 0xFF) {
		return 0xFF;
	}
	speaksTo(talkDots());
	return tms5220Read(&board.speaks);
}

static void talkOut(uint16_t port, uint8_t data) {
	if (!(port & 0xFF)) {
		speaksTo(talkDots());
		tms5220Write(&board.speaks, &speaksWiring, data);
	}
}

// --- The Z8002s' bus ---

static uint16_t subRead(uint16_t at, uint16_t mask) {                    // polepos2: a chip that multiplies, in the place of a ROM
	(void) mask;
	if (!hw.multiplies || running || at < 0x4000 || at > 0x5FFF) {
		return 0xFFFF;
	}
	unsigned const place = at >> 1 & 0x1FF;
	uint8_t const byte = (uint8_t) (board.product >> (place >> 8 ? 8 : 0));
	if (place < 0x100) {
		board.factor = (uint8_t) place;
	} else {
		board.product = (uint16_t) ((int8_t) board.factor * (int) (place & 0xFF));
	}
	return (uint16_t) (byte << 8 | byte);
}

static void subWrite(uint16_t at, uint16_t data, uint16_t mask) {
	if (at >= 0x6000 && at < 0x8000) {
		board.blanksOn = data & 1;
		if (!(data & 1)) {
			laterAdd(&board.later, z8002Now() * CYCLE * 100 / arcCpuPercent, LATE_NVI, (uint8_t) running);
			z8002Stop();
		}
	} else if ((at & 0xC700) == 0xC000) {
		board.video.across = (uint16_t) ((board.video.across & ~mask) | (data & mask));
	} else if ((at & 0xC700) == 0xC100) {
		board.video.down = (uint16_t) ((board.video.down & ~mask) | (data & mask));
	}
}

// --- Turns ---

static int64_t paced(int64_t until) {
	return (until * arcCpuPercent + 99) / 100;
}
static int64_t own(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}

static void run0(int64_t until) {
	arcZ80Run(&board.cpu, &bus, paced(until));
	board.at[MAIN] = own(board.cpu.clock);
}
static void subRun(unsigned n, int64_t until) {
	running = n;
	z8002Run(&board.subs[n], &subBus[n], paced(until));
	board.at[SUB1 + n] = own(board.subs[n].clock);
}
static void run1(int64_t until) { subRun(0, until); }
static void run2(int64_t until) { subRun(1, until); }
static void run3(int64_t until) {
	arcZ80Run(&board.talks, &talkBus, paced(until));
	board.at[TALKS] = own(board.talks.clock);
}
static void small0(int64_t until) { namcoRun(0, until); }
static void small1(int64_t until) { namcoRun(1, until); }
static void small2(int64_t until) { namcoRun(2, until); }
static void small3(int64_t until) { namcoRun(3, until); }

static void customsHold(bool held) {
	for (unsigned i = 0; i < hw.chips && !hw.copy; i++) {
		namcoReset(i, held);
	}
}

static void subHold(unsigned n, bool held) {
	struct Z8002* const p = &board.subs[n & 1];
	if (p->held && !held) {
		z8002Reset(p);
	}
	p->held = held;
}

static void lineBegins(void) {
	unsigned const beam = (BLANK_LINE + line++) % POLEPOS_LINES;
	if (beam == POLEPOS_TOP && board.begun) {
		namcoBlank(false);
	} else if ((beam == 64 || beam == 192) && board.latch >> ON_IRQ & 1) {
		board.cpu.irq = 1;
	}
}

static void happen(int64_t until) {
	struct LaterOne one;
	for (int64_t at = next(); at <= until; at = next()) {
		if (laterTake(&board.later, at, &one)) {
			if (one.what >= NAMCO_LATER) {
				namcoLate(&one);
			} else if (one.what == LATE_CLEAR) {
				board.cpu.irq = 0;
			} else if (one.what == LATE_HOLD) {
				customsHold(one.data);
			} else if (one.what == LATE_SUB) {
				subHold(one.data >> 1, one.data & 1);
			} else {
				z8002Nvi(&board.subs[one.data & 1], 0);
			}
		} else if (namcoNext() <= at) {
			namcoBeat(at);
		} else if (lineAt() <= at) {
			lineBegins();
		} else if (board.pedal.busy && board.pedal.done <= at) {
			adc0804To(&board.pedal, at, pedal());
		} else {
			board.mixes += MIXED;
		}
	}
}

// --- The board ---

static void loadedState(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.talks);
	z8002Loaded(&board.subs[0]);
	z8002Loaded(&board.subs[1]);
	board.at[MAIN] = board.cpu.clock, board.at[TALKS] = board.talks.clock;
	board.at[SUB1] = board.subs[0].clock, board.at[SUB2] = board.subs[1].clock;
	laterLoaded(&board.later);
	namcoLoaded();
	poleposSoundLoaded(&board.sound);
	tms5220Loaded(&board.speaks, &speaksWiring);
	arcStreamLoaded(&spoken);
	board.pedal.busy &= 1, board.pedal.ready &= 1;
	board.pedal.done = board.pedal.done < 0 ? 0 : board.pedal.done;
	board.video.whole &= 1, board.rightwards &= 1, board.blanksOn &= 1, board.late &= 1, board.begun &= 1;
	board.mixes = board.mixes < 0 || board.mixes > MIXED ? MIXED : board.mixes;
}

static void unload(void) {
	poleposVideoFree();
	namcoFree();
}

static void turnsLay(void) {
	static void (*const smalls[4])(int64_t) = { small0, small1, small2, small3 };
	struct Turns* const t = &hw.turns;
	t->cpus[t->count++] = (struct TurnsCpu) { run0, &board.at[MAIN], CYCLE, &board.cpu.held, 0 };
	t->cpus[t->count++] = (struct TurnsCpu) { run1, &board.at[SUB1], CYCLE, &board.subs[0].held, 0 };
	t->cpus[t->count++] = (struct TurnsCpu) { run2, &board.at[SUB2], CYCLE, &board.subs[1].held, 0 };
	for (unsigned i = 0; i < hw.chips; i++) {
		t->cpus[t->count++] = (struct TurnsCpu) { smalls[i], &customs.chips[i].cpu.clock, NAMCO_CYCLE, &customs.chips[i].cpu.held, 0 };
	}
	if (hw.talks) {
		t->cpus[t->count++] = (struct TurnsCpu) { run3, &board.at[TALKS], CYCLE, &board.talks.held, 0 };
	}
	t->longest = LINE_UNITS, t->next = next, t->happen = happen;
}

static bool customsLoad(char* problem, size_t size) {
	struct NamcoWiring w = { .in = customIn, .out = customOut, .speech = speech, .pulled = true, .nmi = customNmi, .later = &board.later, .hair = arcMameLike };
	static const uint8_t kinds[4] = { NAMCO_51XX, NAMCO_52XX, NAMCO_53XX, NAMCO_54XX }, lines[4] = { 1, 3, 2, 4 };
	hw.chips = hw.copy ? 1 : 4;
	memcpy(w.kinds, kinds, hw.chips);
	memcpy(w.lines[0], lines, hw.chips);
	w.clocks[0] = w.clocks[1] = 128 * UNITS;
	return namcoLoad(&w, &customs, problem, size);
}

static bool load(char* problem, size_t size) {
	static const char* const programs[2] = { "sub1", "sub2" };
	const char* const machine = arcGame.set->machine;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const waves = arcMemory("namco"), *const engine = arcMemory("engine");
	const struct ArcMemory *const talk = arcMemory("52xx"), *const other = arcMemory("soundz80bl");
	memset(&hw, 0, sizeof(hw));
	hw.talks = !strcmp(machine, "polepos2bi"), hw.copy = hw.talks || !strcmp(machine, "topracern"), hw.multiplies = !strcmp(machine, "polepos2");
	bool fine = program && program->size >= 0x3000 && waves && waves->size >= 0x100 && engine && engine->size >= 0x4000 && (!hw.talks || (other && other->size >= 0x2000));
	memset(&bus, 0, sizeof(bus)), memset(&talkBus, 0, sizeof(talkBus)), memset(subBus, 0, sizeof(subBus));
	for (unsigned i = 0; i < 2; i++) {
		const struct ArcMemory* const m = arcMemory(programs[i]);
		fine = fine && m && m->size >= 0x8000;
		if (fine) {
			arcWordsToHost(m->data, 0x8000);
			z8002Map(&subBus[i], 0x0000, 0x7FFF, m->data, NULL);
			z8002Map(&subBus[i], 0x8000, 0xAFFF, board.video.ram, board.video.ram);
			subBus[i].readOther = subRead, subBus[i].writeOther = subWrite;
		}
	}
	if (!fine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	if (hw.multiplies) {
		z8002Map(&subBus[0], 0x4000, 0x5FFF, NULL, NULL);
	}
	hw.waves = waves->data, hw.engine = engine->data, hw.speech = talk ? talk->data : NULL, hw.speechSize = talk ? (uint32_t) talk->size : 0;
	hw.in = arcPort("IN0"), hw.switchesA = arcPort("DSWA"), hw.switchesB = arcPort("DSWB");
	hw.brake = arcPort("BRAKE"), hw.gas = arcPort("ACCEL"), hw.steer = arcPort("STEER");

	arcZ80Map(&bus, 0x0000, 0x2FFF, program->data, NULL);
	arcZ80Map(&bus, 0x3000, 0x37FF, board.kept, board.kept);
	arcZ80Map(&bus, 0x3800, 0x3FFF, board.kept, board.kept);
	for (unsigned i = 0; i < 4; i++) {
		uint16_t const from = (uint16_t) (0x8000 + i * 0x400);
		arcZ80Map(&bus, from, from + 0x2FF, board.ram, board.ram);
	}
	bus.readOther = mainRead, bus.writeOther = mainWrite, bus.in = mainIn, bus.out = mainOut;
	if (hw.talks) {
		arcZ80Map(&talkBus, 0x0000, 0x1FFF, other->data, NULL);
		arcZ80Map(&talkBus, 0x2700, 0x27FF, board.talkRam, board.talkRam);
		talkBus.readOther = talkRead, talkBus.in = talkIn, talkBus.out = talkOut;
	}
	if (!poleposVideoLoad(&board.video, problem, size)) {
		return false;
	}
	if (!customsLoad(problem, size)) {
		unload();
		return false;
	}
	turnsLay();
	arcOutput.width = POLEPOS_WIDTH, arcOutput.height = POLEPOS_HEIGHT;
	arcOutput.frameRate = (double) DOTS / FRAME, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	if (!hw.copy) {
		if (!arcDiscreteLoad(poleposCircuit, DOTS, NULL, problem, size)) {
			unload();
			return false;
		}
		for (unsigned i = 0; i < NOISES; i++) {
			hw.noises[i] = arcDiscreteOutput(i, arcOutput.soundRate, 0.90 * 2);  // (before and behind the player)
		}
	}
	memset(board.kept, 0xFF, sizeof(board.kept));
	arcKept.data = board.kept, arcKept.size = KEPT;
	arcWork = (struct ArcWork) { board.kept, KEPT, 0x3000 };
	arcWatched[0] = (struct ArcWork) { board.kept, KEPT, 0x3000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) &board.video.ram[POLEPOS_SPRITES], 0x1000, 0x8000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) &board.video.ram[POLEPOS_ROAD], 0x800, 0x9000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) &board.video.ram[POLEPOS_TEXT], 0x800, 0x9800 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) &board.video.ram[POLEPOS_VIEW], 0x1000, 0xA000 };
	arcWatched[5] = (struct ArcWork) { board.ram, 0x3C0, 0x8000 };
	arcStatePart(&board, sizeof(board), loadedState);
	arcStatePart(&customs, sizeof(customs), NULL);
	poleposSoundLoad();
	arcStreamPart(&spoken);
	return true;
}

static void reset(void) {                  // its memories stay as they are
	arcZ80Reset(&board.cpu);
	arcZ80Reset(&board.talks);
	board.cpu.irq = 0;
	for (unsigned i = 0; i < 8; i++) {
		latchSet(i, false, true);
	}
	poleposSoundOn(&board.sound, false);
	for (unsigned i = 0; i < 2; i++) {
		z8002Reset(&board.subs[i]);
		board.subs[i].held = 1;
	}
	for (unsigned i = 0; i < hw.chips; i++) {
		namcoReset(i, true);
		namcoReset(i, !hw.copy);
	}
	memset(board.sound.filters, 0, sizeof(board.sound.filters));
	memset(&board.later, 0, sizeof(board.later));
	namcoQuiet();
	board.quiet = 0;
}

static void power(void) {
	uint8_t bytes[KEPT];
	memcpy(bytes, board.kept, KEPT);       // what stays without power
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, bytes, KEPT);
	hw.hair = arcMameLike;
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.talks);
	z8002Power(&board.subs[0]);
	z8002Power(&board.subs[1]);
	namcoPower();
	tms5220Power(&board.speaks);
	poleposSoundPower(&board.sound, arcOutput.soundRate, hw.copy);
	arcStreamSet(&spoken, 600000.0 / TMS5220_CLOCKS, arcOutput.soundRate, 0.80);
	if (!hw.copy) {
		arcDiscretePower();
	}
	board.mixes = MIXED;
	reset();
	board.late = arcMameLike;              // (MAME's screens start at a blank that nobody is told of)
}

static void blank(void) {
	board.begun = 1;
	if (++board.quiet >= PATIENCE) {
		reset();
		return;
	}
	if (board.blanksOn) {
		z8002Nvi(&board.subs[0], 1);
		z8002Nvi(&board.subs[1], 1);
	}
	namcoBlank(true);
}

static void frame(void) {
	line = 1;
	if (!board.late) {
		blank();
	}
	int64_t const from = board.late ? 0 : -hw.hair;
	board.late = 0;
	turnsRun(&hw.turns, from, FRAME_UNITS - hw.hair);
	if (!arcPictureSkipped) {
		poleposVideoShow();
	}

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	poleposSoundTo(&board.sound, hw.waves, hw.engine, FRAME);
	poleposSoundMix(sums, SOUNDS);
	if (!hw.copy) {
		arcDiscreteFrame(FRAME);
		for (unsigned i = 0; i < NOISES; i++) {
			arcStreamMix(hw.noises[i], sums, SOUNDS);
		}
	}
	if (hw.talks) {
		speaksTo(FRAME);
		arcStreamMix(&spoken, sums, SOUNDS);
		tms5220Frame(&board.speaks, (int64_t) FRAME * TALK_UP / TALK_DOWN);
	}
	arcSoundFinish(sums, SOUNDS);

	poleposSoundFrame(&board.sound, FRAME);
	int64_t const cycles = (int64_t) CYCLES * arcCpuPercent / 100;
	arcZ80Frame(&board.cpu, cycles);
	arcZ80Frame(&board.talks, hw.talks ? cycles : 0);
	z8002Frame(&board.subs[0], cycles);
	z8002Frame(&board.subs[1], cycles);
	for (unsigned i = 0; i < (hw.talks ? CPUS : CPUS - 1u); i++) {
		board.at[i] -= CYCLES;
	}
	namcoFrame(FRAME_UNITS, SMALL_CYCLES);
	laterFrame(&board.later, FRAME_UNITS);
	board.mixes -= FRAME_UNITS;
	board.pedal.done -= board.pedal.busy ? FRAME_UNITS : 0;
}

static void mode(void) {
}

const struct ArcBoard poleposBoard = { "Namco's racing board with two Z8002s", load, unload, power, frame, mode };

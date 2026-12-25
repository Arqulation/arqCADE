/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/galaga.cpp, galaga_v.cpp, bosco.cpp, xevious.cpp, xevious_m.cpp and digdug.cpp (BSD-3-Clause). */

// Namco's boards of 1981 to 1984 with three Z80s: bosco's, galaga's, xevious' and digdug's. The three share all memory but their programs. The second
// draws what moves, the third plays three voices through waves in a PROM (src/wsg.h). Coins, sticks, switches, noise and speech go through custom chips
// that are small processors themselves (namcocustom.h). Copies have a fourth Z80 in their place.

#include "galaga.h"
#include "galagacircuits.h"
#include "galagavideo.h"
#include "namcocustom.h"
#include "turns.h"
#include "../er2055.h"
#include "../samples.h"
#include "../wsg.h"

#include <stdio.h>
#include <string.h>

enum { MAIN, SUB, THIRD, FOURTH, CPUS };
enum {
	DOTS = 6144000, FRAME = GALAGA_LINE * GALAGA_LINES, UNITS = 4,  // units (turns.h) to a dot
	FRAME_UNITS = FRAME * UNITS, LINE_UNITS = GALAGA_LINE * UNITS, CYCLE = 2 * UNITS, CYCLES = FRAME / 2, SMALL_CYCLES = FRAME_UNITS / NAMCO_CYCLE,
	SOUNDS = 792, STEP = 64,                                         // dots to one of the voices' steps
	SLICE = DOTS / 6000 * UNITS, MIXED = DOTS / 50 * UNITS,          // MAME: the longest turn, and when it mixes its sound
	ACCESS = 3,                                                      // cycles from the beginning of an access to its end
	BLANKS = 8, PATIENCE = 182,                                      // the dog's: blanks, or three seconds
	ASKS = 4080,                                                     // units between the calls of battles' fourth processor: 166 us
};
enum { LATE_CLEAR, LATE_HOLD, LATE_VIDEO_HOLD };                    // what happens later: an interrupt's line, and the resets of two latches
enum { SWITCH_MAIN = 1, SWITCH_SUB = 2, SWITCH_QUIET = 4, SWITCH_GO = 8 };  // the latch: which interrupts come through, and who may run

static struct {
	struct ArcZ80 cpu[CPUS];
	int64_t at[CPUS];              // the same clocks, as if they ran at their own pace
	struct Later later;
	struct GalagaVideo video;
	struct Wsg wsg;
	struct Er2055 kept;
	struct ArcSamples recorded;
	int64_t mixes, ticks;          // when MAME's sound comes next, and the 52XX's outer clock (in millionths of a unit)
	uint64_t mixedPart;            // (what is left of the time to it below a unit)
	int64_t asks;                  // when battles' two processors are called next
	uint8_t ownRam[0x100];         // the fourth's
	uint8_t switches, quiet, kicked, late, begun;
	uint8_t scan[2];               // xevious: where its map of the land is asked
	uint8_t order, orderBefore, orders, passed, played;  // battles: what goes between the first and the fourth
	uint8_t spare[4];
} board;
static struct Namco customs;
static struct {
	enum GalagaKind kind;
	bool copy, battles, bee, fourth;  // copy: other logic than the custom chips; bee: more characters; fourth: a fourth Z80
	unsigned chips, last;          // last: of the Z80s that the first latch holds in reset
	const uint8_t *waves, *speech, *land;
	uint32_t speechSize;
	const uint32_t* in[4];         // IN0, IN1, DSWA, DSWB
	struct ArcStream* circuit;
	int64_t hair;
	struct Turns turns;
	uint8_t heldBy[NAMCO_CHIPS];   // which latch holds each custom chip in reset: 1 the first, 2 bosco's second, 0 none
} hw;
static struct ArcZ80Bus bus[CPUS];
static struct ArcStream voices, recordings;
static unsigned running;           // which Z80
static unsigned scene;             // which of the frame's events is next

// --- Time ---

static uint64_t now(void) {        // in dots, for the sound
	return (uint64_t) arcZ80Now() * 2 * 100 / arcCpuPercent;
}

static int64_t units(void) {       // when the access began
	return (arcZ80Now() - ACCESS) * CYCLE * 100 / arcCpuPercent;
}

static void late(unsigned what, uint8_t data) {  // the others have to come as far first
	laterAdd(&board.later, units(), what, data);
	arcZ80Stop();
}

static const struct Scene { uint8_t line, what; } scenes[2][5] = {
	{ { 40, 1 }, { 104, 2 }, { 232, 2 }, { 0, 0 }, { 0, 0 } },   // from the blank on: it ends; twice a frame, the third's NMI
	{ { 24, 0 }, { 40, 1 }, { 88, 2 }, { 216, 2 }, { 0, 0 } },   // bosco's picture begins at its line 16
};

static int64_t sceneAt(void) {
	const struct Scene* const s = &scenes[hw.kind == KIND_BOSCO][scene];
	return s->line ? s->line * (int64_t) LINE_UNITS - hw.hair : INT64_MAX;
}

static int64_t least(int64_t a, int64_t b) {
	return a < b ? a : b;
}

static int64_t tickAt(void) {
	return board.ticks == INT64_MAX ? INT64_MAX : (board.ticks + 999999) / 1000000;
}

static int64_t next(void) {
	int64_t const first = least(least(laterNext(&board.later), namcoNext()), least(sceneAt(), board.mixes));
	return least(first, least(tickAt(), board.asks));
}

// --- Sound ---

static void soundTo(uint64_t dots) {
	wsgTo(&board.wsg, hw.waves, (int64_t) (dots / STEP), &voices);
}

static void customOut(unsigned chip, unsigned port, uint8_t data) {
	int64_t const dots = customs.chips[chip].cpu.clock * NAMCO_CYCLE / UNITS;
	uint64_t const at = dots < 0 ? 0 : (uint64_t) dots;
	if (hw.circuit && chip == hw.chips - 1) {                            // the 54XX is the last one, bosco's 52XX before it
		arcDiscreteWrite(at, NODE_RELATIVE(NAMCO_54XX_DATA, (int) port), data);
	} else if (hw.speech && chip == hw.chips - 2) {
		arcDiscreteWrite(at, NAMCO_52XX_DATA, data);
	}                                                                    // (the 51XX's: lamps and coin counters)
}

static uint8_t speech(uint16_t address) {                                // four chips, each of which has an address line for itself
	unsigned const chip = !(address & 0x1000) ? 0 : !(address & 0x2000) ? 1 : !(address & 0x4000) ? 2 : 3, at = (address & 0xFFF) | chip << 12;
	return at < hw.speechSize && (chip < 3 || !(address & 0x8000)) ? hw.speech[at] : 0xFF;
}

// --- What the custom chips see ---

static uint8_t customIn(unsigned chip, unsigned port) {
	if (port == NAMCO_K) {                                               // the 53XX's
		return board.switches >> 4 & 0x0E;
	}
	bool const switches = hw.kind == KIND_DIGDUG && chip == 1;
	return (uint8_t) (*hw.in[(switches ? 2 : 0) + (port >> 1)] >> (port & 1 ? 4 : 0)) & 15;
}

static void customNmi(unsigned which, bool on) {
	struct ArcZ80* const cpu = &board.cpu[which ? SUB : MAIN];
	if (on && !cpu->held) {
		cpu->nmi = 1;
	}
}

// --- The latches ---

static void hold(uint8_t latch, bool held) {
	for (unsigned i = 0; i < hw.chips; i++) {
		if (hw.heldBy[i] == latch) {
			namcoReset(i, held);
		}
	}
	if (latch == 1) {
		for (unsigned i = SUB; i <= hw.last; i++) {
			if (board.cpu[i].held && !held) {
				arcZ80Reset(&board.cpu[i]);
			}
			board.cpu[i].held = held;
		}
	}
}

static void switchWrite(unsigned which, bool on) {
	uint8_t const bit = (uint8_t) (1 << (which & 7));
	if (!(board.switches & bit) == !on) {
		return;
	}
	board.switches ^= bit;
	if (bit & (SWITCH_MAIN | SWITCH_SUB) && !on) {
		late(LATE_CLEAR, bit == SWITCH_SUB);
	} else if (bit == SWITCH_GO) {
		late(LATE_HOLD, !on);
	}
}

static void videoLatched(void) {
	uint8_t const latch = board.video.latch;
	board.video.flipped = hw.kind == KIND_BOSCO ? !(latch & 1) : latch >> 7;
}

static void videoLatchWrite(unsigned which, bool on) {
	uint8_t const bit = (uint8_t) (1 << (which & 7));
	if (!(board.video.latch & bit) == !on) {
		return;
	}
	board.video.latch ^= bit;
	videoLatched();
	if (hw.kind == KIND_BOSCO && bit == 0x80) {
		late(LATE_VIDEO_HOLD, !on);
	}
}

// --- battles: a fourth Z80 instead of the custom chips ---

static void orderWrite(uint8_t data) {
	board.order = data, board.orders = 0;
	board.asks = data == 0x10 ? INT64_MAX : units() + ASKS;
	if (board.asks < next()) {
		arcZ80Stop();
	}
}

static void ask(void) {
	board.asks += ASKS;
	board.orderBefore = board.order;
	board.cpu[FOURTH].nmi = 1;
	board.cpu[MAIN].nmi |= !(board.order & 0x10) || board.orders;
	board.orders++;
}

static uint8_t fourthRead(uint16_t at) {
	if (!hw.battles) {
		return (at & 0xFF80) == 0x1000 ? board.ownRam[at & 0x7F] : 0;
	}
	uint32_t const in0 = ~*hw.in[0], in1 = ~*hw.in[1];
	uint8_t const order = arcZ80Pc() == 0xAE ? board.order : board.orderBefore;
	switch (at) {
	case 0x4000: return (uint8_t) ((in1 >> 2 & 1) << 7 | (in1 >> 3 & 1) << 6 | (in1 >> 1 & 1) << 5 | (in1 & 1) << 4 | (in1 >> 6 & 1) << 3 | (in1 >> 7 & 1) << 2 | (in1 >> 5 & 1) << 1 | (in1 >> 4 & 1));
	case 0x4001: return in0 & 15;
	case 0x4002: return (uint8_t) (0xF0 | (in0 >> 4 & 15));
	case 0x4003: return in1 & 15;
	case 0x6000: return (uint8_t) ((order & 0x10) << 3 | (arcZ80Pc() == 0xAE ? 0 : 0x60) | (order & 15));
	case 0x7000: return board.passed;
	default: return 0;
	}
}

static void fourthWrite(uint16_t at, uint8_t data) {
	if (!hw.battles) {
		board.ownRam[at & 0x7F] = (at & 0xFF80) == 0x1000 ? data : board.ownRam[at & 0x7F];
		return;
	}
	switch (at) {
	case 0x5000:
		if (!board.played && data == 0xFF) {
			arcSampleStart(&board.recorded, 0, 1, false);
		}
		board.played = data;
		break;
	case 0x6000: board.order = data; break;
	case 0x7000: board.passed = data; break;
	default: break;
	}
}

// --- The three processors' bus ---

static uint8_t landRead(unsigned second) {  // xevious: what is at a place of its large map, by way of two tables
	unsigned const at = (board.scan[1] & 0x7E) << 6 | board.scan[0] >> 1;
	unsigned const block = (at & 1 ? (hw.land[at >> 1] & 0xF0u) << 4 : (hw.land[at >> 1] & 0x0Fu) << 8) | hw.land[0x1000 + at];
	unsigned const part = ((block & 0x1FF) << 2 | (board.scan[1] & 1) << 1 | (board.scan[0] & 1)) ^ (block >> 10 & 1) ^ (block >> 8 & 2);
	uint8_t const data = hw.land[0x3000 + (part | second << 11)];
	return second ? data : (uint8_t) ((data & 0x3F) | (data >> 1 & 0x40) | (data << 1 & 0x80)) ^ (uint8_t) ((block >> 4 & 0x40) | (block >> 2 & 0x80));
}

static uint8_t readOther(uint16_t at) {
	if (running == FOURTH) {
		return fourthRead(at);
	}
	switch (at >> 8) {
	case 0x68:
		if (at < 0x6808 && hw.kind != KIND_DIGDUG) {
			return (uint8_t) ((*hw.in[3] >> (at & 7) & 1) | (*hw.in[2] >> (at & 7) & 1) << 1);
		}
		return 0;
	case 0x70: return hw.battles ? at < 0x7010 ? board.passed : 0 : namcoRead(0);
	case 0x71: return at != 0x7100 ? 0 : hw.battles ? board.order : namcoControlRead(0);
	case 0x90: return hw.kind == KIND_BOSCO ? namcoRead(1) : 0;
	case 0x91: return hw.kind == KIND_BOSCO && at == 0x9100 ? namcoControlRead(1) : 0;
	case 0xB8: return hw.kind == KIND_DIGDUG && at < 0xB840 ? er2055Read(&board.kept) : 0;
	default: return hw.kind == KIND_XEVIOUS && at >= 0xF000 ? landRead(at & 1) : 0;
	}
}

static void boscoWrite(uint16_t at, uint8_t data) {
	switch (at >> 4) {
	case 0x980: board.video.radar[at & 15] = data; break;
	case 0x981: board.video.scroll[0] = at & 15 ? board.video.scroll[0] : data; break;
	case 0x982: board.video.scroll[2] = at & 15 ? board.video.scroll[2] : data; break;
	case 0x983: board.video.control = at & 15 ? board.video.control : data; break;
	case 0x984: board.video.cleared &= (at & 15) != 0; break;
	case 0x987:
		if (at < 0x9878) {
			videoLatchWrite(at, data & 1);
		}
		break;
	default: break;
	}
}

static void digdugKeep(uint16_t at, uint8_t data) {
	if (at < 0xB840) {
		er2055Address(&board.kept, at & 0x3F);
		er2055Data(&board.kept, data);
	} else if (at == 0xB840) {
		er2055Control(&board.kept, data >> 3 & 1, true, !(data >> 1 & 1), data >> 2 & 1);
		er2055Clock(&board.kept, data & 1);
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (running == FOURTH) {
		fourthWrite(at, data);
		return;
	}
	if (at < 0x4000) {
		board.video.bank = hw.bee && running == MAIN && !(at & 7) ? data & 1 : board.video.bank;
		return;
	}
	switch (at >> 8) {
	case 0x68:
		if (at < 0x6820) {
			soundTo(now());
			wsgWrite(&board.wsg, at & 31, data);
		} else if (at < 0x6828) {
			switchWrite(at & 7, data & 1);
		} else if (at == 0x6830) {
			board.quiet = 0, board.kicked = 1;
		}
		break;
	case 0x70:
		if (hw.battles) {
			board.passed = at < 0x7010 ? data : board.passed;
		} else {
			namcoWrite(0, data, units());
			arcZ80Stop();
		}
		break;
	case 0x71:
		if (at == 0x7100 && hw.battles) {
			orderWrite(data);
		} else if (at == 0x7100) {
			namcoControl(0, data, units());
			arcZ80Stop();
		}
		break;
	case 0x90: case 0x91:
		if (hw.kind == KIND_BOSCO && at <= 0x9100) {
			(at < 0x9100 ? namcoWrite : namcoControl)(1, data, units());
			arcZ80Stop();
		}
		break;
	case 0x98:
		if (hw.kind == KIND_BOSCO) {
			boscoWrite(at, data);
		}
		break;
	case 0xA0:
		if (at < 0xA008 && (hw.kind == KIND_GALAGA || hw.kind == KIND_DIGDUG)) {
			videoLatchWrite(at, data & 1);
		}
		break;
	case 0xB8:
		if (hw.kind == KIND_DIGDUG) {
			digdugKeep(at, data);
		}
		break;
	case 0xD0:
		if (hw.kind == KIND_XEVIOUS && at < 0xD080) {
			unsigned const which = at >> 4 & 7;
			if (which < 4) {                                             // the land across, the characters across, then both down
				board.video.scroll[which] = (uint16_t) ((at & 1) << 8 | data);
			} else if (which == 7) {
				board.video.flipped = data & 1;
			}
		}
		break;
	default:
		if (hw.kind == KIND_XEVIOUS && at >= 0xF000) {
			board.scan[at & 1] = data;
		}
		break;
	}
}

static void fourthTaken(void) {
	board.cpu[FOURTH].irq = 0;
}

// --- Turns ---

static void zRun(unsigned n, int64_t until) {
	running = n;
	arcZ80Run(&board.cpu[n], &bus[n], (until * arcCpuPercent + 99) / 100);
	board.at[n] = arcCpuPercent == 100 ? board.cpu[n].clock : (board.cpu[n].clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}

static void run0(int64_t until) { zRun(MAIN, until); }
static void run1(int64_t until) { zRun(SUB, until); }
static void run2(int64_t until) { zRun(THIRD, until); }
static void run3(int64_t until) { zRun(FOURTH, until); }
static void small0(int64_t until) { namcoRun(0, until); }
static void small1(int64_t until) { namcoRun(1, until); }
static void small2(int64_t until) { namcoRun(2, until); }
static void small3(int64_t until) { namcoRun(3, until); }
static void small4(int64_t until) { namcoRun(4, until); }

static void happen(int64_t until) {
	struct LaterOne one;
	for (int64_t at = next(); at <= until; at = next()) {
		if (laterTake(&board.later, at, &one)) {
			if (one.what >= NAMCO_LATER) {
				namcoLate(&one);
			} else if (one.what == LATE_CLEAR) {
				board.cpu[one.data & 1].irq = 0;
			} else {
				hold(one.what == LATE_HOLD ? 1 : 2, one.data);
			}
		} else if (namcoNext() <= at) {
			namcoBeat(at);
		} else if (sceneAt() <= at) {
			uint8_t const what = scenes[hw.kind == KIND_BOSCO][scene++].what;
			if (what == 1 && board.begun) {
				galagaVideoBlankEnds();
				namcoBlank(false);
			} else if (what == 2 && !(board.switches & SWITCH_QUIET) && !board.cpu[THIRD].held) {
				board.cpu[THIRD].nmi = 1;
			}
		} else if (tickAt() <= at) {
			board.ticks += 4242456576;                                   // a 555 with 33 k, 10 k and 4.7 nF: 172,626 ns
			namcoTick();
		} else if (board.asks <= at) {
			ask();
		} else {
			board.mixes += turnsMixed(DOTS * (int64_t) UNITS, &board.mixedPart);
		}
	}
}

// --- The board ---

static void loadedState(void) {
	for (unsigned i = 0; i < CPUS; i++) {
		arcZ80Loaded(&board.cpu[i]);
		board.at[i] = board.cpu[i].clock;
	}
	laterLoaded(&board.later);
	namcoLoaded();
	wsgLoaded(&board.wsg);
	er2055Loaded(&board.kept);
	galagaVideoLoaded();
	arcStreamLoaded(&voices);
	arcStreamLoaded(&recordings);
	board.begun &= 1, board.late &= 1, board.kicked &= 1;
	board.mixes = board.mixes < 0 || board.mixes > MIXED ? MIXED : board.mixes;
	board.mixedPart &= UINT32_MAX;
	board.ticks = hw.speech ? board.ticks < 0 || board.ticks > 5000000000 ? 0 : board.ticks : INT64_MAX;
	board.asks = board.asks < 0 ? 0 : board.asks;
}

static void unload(void) {
	galagaVideoFree();
	namcoFree();
	arcSamplesFree();
}

static void charsSwap(void) {                                            // galaga's upper characters are stored turned round
	struct ArcMemory* const m = arcMemory("gfx1");
	for (uint32_t i = 0; i + 8 < m->size; i++) {
		if ((i & 0x808) == 0x800) {
			uint8_t const t = m->data[i];
			m->data[i] = m->data[i + 8], m->data[i + 8] = t;
		}
	}
}

static uint8_t mixed(uint8_t data, const uint8_t* from) {                // which bit each of the new ones is, from the highest on
	uint8_t out = 0;
	for (unsigned i = 0; i < 8; i++) {
		out = (uint8_t) (out << 1 | (data >> from[i] & 1));
	}
	return out;
}

static void xeviousSwap(bool copy) {
	static const uint8_t shapes[8] = { 1, 3, 5, 7, 0, 2, 4, 6 }, maps[8] = { 3, 7, 5, 1, 2, 6, 4, 0 };
	uint8_t *const dots = arcMemory("gfx3")->data, *const land = arcMemory("gfx4")->data;
	for (unsigned i = 0; i < 0x2000 && copy; i++) {
		dots[0x5000 + i] = mixed(dots[0x5000 + i], shapes);
	}
	for (unsigned i = 0; i < 0x1000 && copy; i++) {
		land[i] = mixed(land[i], maps);
	}
	for (unsigned i = 0; i < 0x2000; i++) {                              // one ROM has the third plane of two sets of shapes
		dots[0x7000 + i] = dots[0x5000 + i] >> 4;
	}
}

static void customsLay(struct NamcoWiring* w) {
	static const struct { uint8_t kinds[NAMCO_CHIPS], lines[NAMCO_BUSES][NAMCO_LINES], heldBy[NAMCO_CHIPS]; } lays[] = {
		[KIND_GALAGA] = { { NAMCO_51XX, NAMCO_54XX }, { { 1, 0, 0, 2 } }, { 1, 1 } },
		[KIND_BOSCO] = { { NAMCO_50XX, NAMCO_50XX, NAMCO_51XX, NAMCO_52XX, NAMCO_54XX }, { { 3, 0, 1, 5 }, { 2, 4 } }, { 1, 2, 1, 2, 1 } },
		[KIND_XEVIOUS] = { { NAMCO_50XX, NAMCO_51XX, NAMCO_54XX }, { { 2, 0, 1, 3 } }, { 1, 1, 1 } },
		[KIND_DIGDUG] = { { NAMCO_51XX, NAMCO_53XX }, { { 1, 2 } }, { 1, 1 } },
	};
	memcpy(w->kinds, lays[hw.kind].kinds, sizeof(w->kinds));
	memcpy(w->lines, lays[hw.kind].lines, sizeof(w->lines));
	memcpy(hw.heldBy, lays[hw.kind].heldBy, sizeof(hw.heldBy));
	if (hw.copy) {                                                       // only the 51XX, which nothing resets
		memset(w->kinds, 0, sizeof(w->kinds)), memset(w->lines, 0, sizeof(w->lines)), memset(hw.heldBy, 0, sizeof(hw.heldBy));
		w->kinds[0] = NAMCO_51XX, w->lines[0][0] = 1;
	}
	for (hw.chips = 0; hw.chips < NAMCO_CHIPS && w->kinds[hw.chips]; hw.chips++) {
	}
	w->clocks[0] = 128 * UNITS, w->clocks[1] = 1024 * UNITS;
}

static void turnsLay(void) {
	static void (*const zRuns[CPUS])(int64_t) = { run0, run1, run2, run3 };
	static void (*const smalls[NAMCO_CHIPS])(int64_t) = { small0, small1, small2, small3, small4 };
	struct Turns* const t = &hw.turns;
	for (unsigned i = 0; i < CPUS - 1; i++) {
		t->cpus[t->count++] = (struct TurnsCpu) { zRuns[i], &board.at[i], CYCLE, &board.cpu[i].held, 0 };
	}
	for (unsigned i = 0; i < hw.chips; i++) {
		t->cpus[t->count++] = (struct TurnsCpu) { smalls[i], &customs.chips[i].cpu.clock, NAMCO_CYCLE, &customs.chips[i].cpu.held, 0 };
	}
	if (hw.fourth) {
		t->cpus[t->count++] = (struct TurnsCpu) { run3, &board.at[FOURTH], CYCLE, &board.cpu[FOURTH].held, 0 };
	}
	t->longest = SLICE, t->next = next, t->happen = happen;
}

static void map(uint16_t from, uint16_t to) {
	for (unsigned i = 0; i < CPUS - 1; i++) {
		arcZ80Map(&bus[i], from, to, board.video.ram + from - GALAGA_FROM, board.video.ram + from - GALAGA_FROM);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const programs[CPUS] = { "maincpu", "sub", "sub2", "sub3" };
	static const char* const ports[4] = { "IN0", "IN1", "DSWA", "DSWB" };
	static const char* const names[] = { "explo1", "explo2", NULL };
	const char* const machine = arcGame.set->machine;
	const struct ArcMemory *const waves = arcMemory("namco"), *const talk = arcMemory("52xx"), *const land = arcMemory("gfx4");
	memset(&hw, 0, sizeof(hw));
	hw.battles = !strcmp(machine, "battles"), hw.bee = !strcmp(machine, "gatsbee"), hw.copy = hw.battles || !strcmp(machine, "galagab");
	hw.kind = !strcmp(machine, "bosco") ? KIND_BOSCO : !strcmp(machine, "xevious") || hw.battles ? KIND_XEVIOUS
		: !strcmp(machine, "digdug") || !strcmp(machine, "dzigzag") ? KIND_DIGDUG : KIND_GALAGA;
	hw.last = hw.copy && !hw.battles ? FOURTH : THIRD;
	bool fine = waves && waves->size >= 0x100 && (hw.kind != KIND_XEVIOUS || (land && land->size >= 0x4000 && arcMemory("gfx3") && arcMemory("gfx3")->size >= 0xA000));
	memset(bus, 0, sizeof(bus));
	for (unsigned i = 0; i < CPUS; i++) {
		const struct ArcMemory* const m = arcMemory(programs[i]);
		bus[i].readOther = readOther, bus[i].writeOther = writeOther;
		if (m && m->size >= 0x4000) {
			arcZ80Map(&bus[i], 0x0000, i == FOURTH ? 0x0FFF : 0x3FFF, m->data, NULL);
			hw.fourth = i == FOURTH && !hw.bee;                          // (gatsbee's is on its board, but MAME has it not)
		} else {
			fine = fine && i == FOURTH && !hw.battles;
		}
	}
	if (!fine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	for (unsigned i = 0; i < 4; i++) {
		hw.in[i] = arcPort(ports[i]);
	}
	hw.waves = waves->data, hw.land = hw.kind == KIND_XEVIOUS ? land->data : NULL;
	hw.speech = hw.kind == KIND_BOSCO && talk ? talk->data : NULL, hw.speechSize = hw.speech ? talk->size : 0;
	if (hw.kind == KIND_GALAGA) {
		charsSwap();
	} else if (hw.kind == KIND_XEVIOUS) {
		xeviousSwap(!strcmp(arcGame.set->init, "xevios"));
	}
	static const uint16_t rams[4][5][2] = {
		[KIND_GALAGA] = { { 0x8000, 0x8BFF }, { 0x9000, 0x93FF }, { 0x9800, 0x9BFF } }, [KIND_BOSCO] = { { 0x7800, 0x8FFF } },
		[KIND_XEVIOUS] = { { 0x7800, 0x87FF }, { 0x9000, 0x97FF }, { 0xA000, 0xA7FF }, { 0xB000, 0xCFFF } },
		[KIND_DIGDUG] = { { 0x8000, 0x8BFF }, { 0x9000, 0x93FF }, { 0x9800, 0x9BFF } },
	};
	for (unsigned i = 0; i < 5 && rams[hw.kind][i][0]; i++) {
		map(rams[hw.kind][i][0], rams[hw.kind][i][1]);
	}
	if (hw.battles) {
		arcZ80Map(&bus[FOURTH], 0x8000, 0x80FF, board.ownRam, board.ownRam);
	}
	bus[FOURTH].acknowledge = fourthTaken;

	struct NamcoWiring w = { .in = customIn, .out = customOut, .speech = speech, .nmi = customNmi, .later = &board.later, .hair = arcMameLike };
	customsLay(&w);
	if (!galagaVideoLoad(hw.kind, &board.video, problem, size) || !namcoLoad(&w, &customs, problem, size)) {
		unload();
		return false;
	}
	turnsLay();
	arcOutput.width = GALAGA_WIDTH, arcOutput.height = GALAGA_HEIGHT;
	arcOutput.frameRate = (double) DOTS / FRAME, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	if (hw.kind != KIND_DIGDUG && !hw.copy) {
		if (!arcDiscreteLoad(galagaCircuit(hw.speech != NULL), DOTS, NULL, problem, size)) {
			unload();
			return false;
		}
		hw.circuit = arcDiscreteOutput(0, arcOutput.soundRate, 0.90);
	}
	if (hw.battles) {
		arcSamplesLoad("battles", names, problem, size);
	}
	static const uint16_t watched[4][8] = {
		[KIND_GALAGA] = { 0x8000, 0x8800, 0x9000, 0x9800 }, [KIND_BOSCO] = { 0x7800, 0x8000, 0x8800 },
		[KIND_XEVIOUS] = { 0x7800, 0x8000, 0x9000, 0xA000, 0xB000, 0xB800, 0xC000, 0xC800 }, [KIND_DIGDUG] = { 0x8000, 0x8800, 0x9000, 0x9800 },
	};
	static uint8_t nothing[0x800];
	arcWork = (struct ArcWork) { board.video.ram, GALAGA_RAM, GALAGA_FROM };
	for (unsigned i = 0; i < 8; i++) {
		unsigned const at = watched[hw.kind][i];
		arcWatched[i] = at ? (struct ArcWork) { board.video.ram + at - GALAGA_FROM, 0x800, at } : (struct ArcWork) { nothing, 0x800, 0 };
	}
	if (hw.kind == KIND_DIGDUG) {
		er2055Blank(&board.kept);
		arcKept.data = board.kept.bytes, arcKept.size = ER2055_SIZE;
	}
	arcStatePart(&board, sizeof(board), loadedState);
	arcStatePart(&customs, sizeof(customs), NULL);
	arcStreamPart(&voices);
	arcStreamPart(&recordings);
	return true;
}

static void reset(void) {                  // its memories stay as they are
	for (unsigned i = 0; i < CPUS; i++) {
		arcZ80Reset(&board.cpu[i]);
	}
	board.switches = 0, board.video.latch = 0;
	board.cpu[MAIN].irq = board.cpu[SUB].irq = 0;
	videoLatched();
	for (unsigned i = 0; i < hw.chips; i++) {
		namcoReset(i, true);
		namcoReset(i, hw.heldBy[i] != 0);
	}
	hold(1, true);
	board.cpu[FOURTH].held = hw.last == FOURTH;
	memset(&board.later, 0, sizeof(board.later));
	namcoQuiet();
	galagaVideoReset();
	board.quiet = board.kicked = 0;
	board.order = board.orderBefore = board.orders = board.passed = board.played = 0;
	board.asks = INT64_MAX;
}

static void power(void) {
	uint8_t bytes[ER2055_SIZE];
	memcpy(bytes, board.kept.bytes, sizeof(bytes));  // what stays without power
	memset(&board, 0, sizeof(board));
	memcpy(board.kept.bytes, bytes, sizeof(bytes));
	er2055Power(&board.kept);
	hw.hair = arcMameLike;
	galagaVideoColors();
	for (unsigned i = 0; i < CPUS; i++) {
		arcZ80Power(&board.cpu[i]);
	}
	namcoPower();
	wsgPower(&board.wsg);
	wsgOn(&board.wsg, true);
	arcSamplesPower(&board.recorded);
	arcStreamSet(&voices, (double) DOTS / STEP / WSG_STEPS, arcOutput.soundRate, 0.90 * 10.0 / 16.0);
	arcStreamSet(&recordings, SOUNDS * arcOutput.frameRate, arcOutput.soundRate, 0.80);
	if (hw.circuit) {
		arcDiscretePower();
	}
	board.video.cleared = 1;
	board.mixes = MIXED, board.ticks = hw.speech ? 4242456576 : INT64_MAX;
	reset();
	board.late = arcMameLike;              // (MAME's screens start at a blank that nobody is told of)
}

static void blank(void) {
	board.begun = 1;
	if ((hw.kind != KIND_DIGDUG || board.kicked) && ++board.quiet >= (hw.kind == KIND_DIGDUG ? PATIENCE : BLANKS)) {
		reset();
		return;
	}
	board.cpu[MAIN].irq |= board.switches & 1;
	board.cpu[SUB].irq |= board.switches >> 1 & 1;
	board.cpu[FOURTH].irq = hw.battles;
	namcoBlank(true);
}

static void frame(void) {
	scene = 0;
	if (!board.late) {
		blank();
	}
	int64_t const from = board.late ? 0 : -hw.hair;
	board.late = 0;
	turnsRun(&hw.turns, from, FRAME_UNITS - hw.hair);
	soundTo(FRAME);
	galagaVideoShow();

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&voices, sums, SOUNDS);
	if (hw.circuit) {
		arcDiscreteFrame(FRAME);
		arcStreamMix(hw.circuit, sums, SOUNDS);
	}
	arcSamplesTo(&board.recorded, SOUNDS, (unsigned) (SOUNDS * arcOutput.frameRate), &recordings);
	arcStreamMix(&recordings, sums, SOUNDS);
	arcSoundFinish(sums, SOUNDS);

	wsgFrame(&board.wsg, FRAME / STEP);
	for (unsigned i = 0; i < (hw.fourth ? CPUS : CPUS - 1u); i++) {
		arcZ80Frame(&board.cpu[i], (int64_t) CYCLES * arcCpuPercent / 100);
		board.at[i] -= CYCLES;
	}
	namcoFrame(FRAME_UNITS, SMALL_CYCLES);
	laterFrame(&board.later, FRAME_UNITS);
	board.mixes -= FRAME_UNITS;
	board.ticks -= board.ticks == INT64_MAX ? 0 : (int64_t) FRAME_UNITS * 1000000;
	board.asks -= board.asks == INT64_MAX ? 0 : FRAME_UNITS;
}

static void mode(void) {
}

const struct ArcBoard galagaBoard = { "Namco's boards of three Z80s, of 1981 to 1984", load, unload, power, frame, mode };

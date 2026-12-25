/* Copyright (c) Olivier Galibert, David Haywood, Vas Crabb
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/taito_l.cpp and shared/taito68705.cpp (BSD-3-Clause). */

// Taito's L System: one, two or three Z80s, the first of them inside the chip that makes the picture (tc0090lvc.c). Alone it has a YM2203
// that the cabinet's switches are on, and on one game a 68705 beside it. A second shares some RAM with it, and has the YM2203, or
// talks to a third that has the sound. A processor that is behind catches up when the other touches what they share.

#include "l.h"
#include "../cpu6805.h"
#include "../ppi.h"
#include "../ym2203.h"
#include "taitosound.h"
#include "tc0090lvc.h"

#include <stdio.h>
#include <string.h>

enum { BASE_HERTZ = 48000000, TICKS_FRAME = BASE_HERTZ / 60, MAIN_HERTZ = 6665280, SECOND_HERTZ = 4000000, GUARD_HERTZ = 3579545 };
// The chip's interrupts, from the blank: at line 240, at line 0, and at line 120 of the next picture
enum { LINES = 256, ASK_1 = TICKS_FRAME / LINES * 16, ASK_0 = TICKS_FRAME / LINES * 136 };
enum { RAM = 0x2000, SHARED = 0x2000, PAIRED = 0x800, BANK = 0x4000 };
enum Port { DSWA, DSWB, IN0, IN1, IN2, ACROSS, DOWN, PORTS };
struct Machine {
	const char* name;
	enum { ALONE, ALONE_PPI, ALONE_BALL, ALONE_GUARD, PAIR, PAIR_NMI, THREE_2610, THREE_LOW, THREE_HIGH } kind;
	uint32_t fmHertz;
	double psgGain;
};
static const struct Machine machines[] = {
	{ "plotting", ALONE, MAIN_HERTZ / 2, 0.2 },
	{ "puzznic", ALONE_GUARD, MAIN_HERTZ / 2, 0.2 },
	{ "puzznici", ALONE, MAIN_HERTZ / 2, 0.2 },
	{ "horshoes", ALONE_BALL, MAIN_HERTZ / 2, 0.2 },
	{ "palamed", ALONE_PPI, MAIN_HERTZ / 2, 0.2 },
	{ "cachat", ALONE_PPI, MAIN_HERTZ / 2, 0.2 },
	{ "kurikint", PAIR, 3000000, 0.2 },
	{ "evilston", PAIR_NMI, 3000000, 0.25 },
	{ "raimais", THREE_2610, 8000000, 0.75 },
	{ "fhawk", THREE_HIGH, 3000000, 0.2 },
	{ "champwr", THREE_LOW, 3000000, 0.2 },
};

// The latches between the first Z80 and the 68705
struct Guard {
	uint8_t toIt, fromIt;        // what each was last given
	uint8_t toFull, fromFull;    // and whether it is still to be read
	uint8_t reads;               // the 68705 has the first latch on its port A
	uint8_t a, c;                // what it puts on its ports A and C
	uint8_t spare;
};
static struct {
	struct ArcZ80 cpu, second;
	struct ArcClock clock, secondClock, fmClock, guardClock;
	struct Tc0090 chip;
	struct Ym2203 opn;
	struct Arc6805 guardCpu;
	struct Guard guard;
	struct ArcPpi ppi;
	uint8_t ram[RAM], shared[SHARED], secondRam[RAM];
	uint8_t level, asks;         // the chip's interrupt that was asked for last, and whether it waits
	uint8_t late, coins, ioPort, bank;
	uint8_t nmi;                 // the paired RAM's request to the second Z80
	uint8_t more;                // the tiles' bank
	uint16_t start[2];           // the ball's counts when they were last set to 0
	uint8_t spare[4];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t *program, *secondProgram;
	uint32_t size, secondSize;
	struct Tc0090Rom rom;
	bool hasOpn, hasSecond, hasSound;
} hw;
static struct ArcZ80Bus bus, secondBus;
static struct Arc6805Bus guardBus;
static struct ArcStream fm, psg;

// --- What time it is for each, and those that catch up ---

static uint64_t mainTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static uint64_t secondTicks(void) {
	return arcTicks(&board.secondClock, arcZ80Now());
}

static void secondTo(uint64_t ticks) {
	if (hw.hasSecond) {
		arcZ80Run(&board.second, &secondBus, arcCycles(&board.secondClock, ticks));
	}
}

static void guardTo(uint64_t ticks) {
	arc6805Run(&board.guardCpu, &guardBus, arcCycles(&board.guardClock, ticks));
}

static int64_t fmTo(uint64_t ticks) {
	int64_t const now = arcCycles(&board.fmClock, ticks);
	ym2203To(&board.opn, now, &fm, &psg);
	return now;
}

// --- The chip's interrupts ---

static void interrupts(void) {
	board.cpu.irq = board.asks;
	board.cpu.vector = board.chip.vector[board.level];
}

static void ask(unsigned level) {
	// (MAME's guard: one game turns them on before it is ready for the chip's vectors. What the chip does then isn't known.)
	if (board.cpu.cpu.im == 2 && (board.chip.enable >> level & 1)) {
		board.level = (uint8_t) level, board.asks = 1;
		interrupts();
	}
}

static void acknowledge(void) {
	board.asks = 0;
	interrupts();
}

static void secondAcknowledge(void) {
	board.second.irq = 0;
}

static void bankSet(void) {
	arcZ80Map(&bus, 0x6000, 0x7FFF, hw.program + (((uint32_t) board.chip.bank << 13) & (hw.size - 1)), NULL);
}

static uint8_t chipRead(uint16_t at) {
	unsigned const n = at & 15;
	if (at < 0xFF00) {
		return board.chip.regs[at & 255];
	}
	return n < 3 ? board.chip.vector[n] : n == 3 ? board.chip.enable : n < 8 ? board.chip.window[n - 4] : n == 8 ? board.chip.bank : 0;
}

static void chipWrite(uint16_t at, uint8_t data) {
	unsigned const n = at & 15;
	if (at < 0xFF00) {
		board.chip.regs[at & 255] = data;
	} else if (n < 3) {
		board.chip.vector[n] = data;
		interrupts();
	} else if (n == 3) {
		board.chip.enable = data;
		board.asks &= data >> board.level & 1;
		interrupts();
	} else if (n < 8) {
		board.chip.window[n - 4] = data;
		tc0090Windows(&board.chip, &bus);
	} else if (n == 8) {
		board.chip.bank = data;
		bankSet();
	}
}

// --- The parts around them ---

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

// Taito's chip for the cabinet's switches
static uint8_t ioRead(unsigned n) {
	return n < 4 ? input(DSWA + n) : n == 4 ? board.coins : n == 7 ? input(IN2) : 0xFF;
}

static void ioWrite(unsigned n, uint8_t data) {
	if (n == 4) {
		board.coins = data;
		arcCoinLocks(3, ~data);  // (and two coin counters)
	}
}

static uint8_t ioPairRead(unsigned n) {
	return n ? board.ioPort : ioRead(board.ioPort);
}

static void ioPairWrite(unsigned n, uint8_t data) {
	if (n) {
		board.ioPort = data;
	} else {
		ioWrite(board.ioPort, data);
	}
}

static uint8_t opnRead(unsigned port, uint64_t ticks, unsigned set) {
	unsigned const reg = board.opn.address;
	if ((port & 1) && (reg & 0xFE) == 0x0E && !hw.hasSecond) {
		return hw.machine->kind == ALONE_PPI ? input(DSWA + (reg & 1)) : input((reg & 1 ? IN0 : DSWA) + set);
	}
	int64_t const now = fmTo(ticks);
	return ym2203Read(&board.opn, port & 1, now);
}

static void opnWrite(unsigned port, uint64_t ticks, uint8_t data) {
	int64_t const now = fmTo(ticks);
	ym2203Write(&board.opn, port & 1, data, now);
}

// Two axes of 12 bits, counted from where the program last set them to 0
static uint8_t ballRead(unsigned n) {
	unsigned const count = (*hw.port[ACROSS + (n >> 1)] - board.start[n >> 1]) & 0xFFF;
	return (uint8_t) (n & 1 ? count >> 8 : count);
}

static uint8_t guardIn(unsigned port) {
	const struct Guard* const g = &board.guard;
	return port == 0 ? (g->reads ? g->toIt : 0xFF) : port == 2 ? (uint8_t) (0xFC | (g->toFull ? 1 : 0) | (g->fromFull ? 0 : 2)) : 0xFF;
}

static void guardOut(unsigned port, uint8_t data, uint8_t driven) {
	struct Guard* const g = &board.guard;
	(void) driven;
	if (port == 0) {
		g->a = data;
	} else if (port == 2) {
		uint8_t const pins = g->a & (g->reads ? g->toIt : 0xFF);
		g->reads = !(data & 4);
		if (data & ~g->c & 4) {
			g->toFull = 0;
			arc6805Line(&board.guardCpu, false);
		}
		if (!(data & 8)) {
			g->fromFull = 1;
			g->fromIt = g->c & 8 ? pins : g->fromIt;
		}
		g->c = data;
	}
}

// --- The first Z80's bus, where it isn't memory of its own ---

static uint8_t sharedRead(unsigned at) {
	secondTo(mainTicks());
	return board.shared[at];
}

static void sharedWrite(unsigned at, uint8_t data) {
	secondTo(mainTicks());
	board.shared[at] = data;
	if (hw.machine->kind == PAIR_NMI && at == PAIRED - 2) {
		board.second.nmi |= !board.nmi;
		board.nmi = 1;
	}
}

static uint8_t readOther(uint16_t at) {
	if (at >= 0xFE00) {
		return chipRead(at);
	}
	switch (hw.machine->kind) {
	case THREE_HIGH:
		return at >= 0x8000 && at < 0xA000 ? sharedRead(at - 0x8000) : 0;
	case THREE_LOW:
		return at >= 0xA000 && at < 0xC000 ? sharedRead(at - 0xA000) : 0;
	case THREE_2610:
		if (at >= 0x8000 && at < 0x8800) {
			return sharedRead(at - 0x8000);
		} else if (at == 0x8800 || at == 0x8801) {
			return ioPairRead(at & 1);
		} else if (at == 0x8C01) {
			taitoSoundTo(mainTicks());
			return taitoSoundRead();
		}
		return 0;
	case PAIR: case PAIR_NMI:
		if (at >= 0xA000 && at < 0xA800) {
			return sharedRead(at - 0xA000);
		} else if (at >= 0xA800 && at < (hw.machine->kind == PAIR ? 0xA802 : 0xA808)) {
			return hw.machine->kind == PAIR ? ioPairRead(at & 1) : ioRead(at & 7);
		}
		return 0;
	default:
		break;
	}
	if (at >= 0xA000 && at < 0xA004) {
		return opnRead(at & 1, mainTicks(), at >> 1 & 1);
	} else if (hw.machine->kind == ALONE_PPI && at >= 0xA800 && at < 0xA804) {
		return arcPpiRead(&board.ppi, at & 3, (at & 3) < 3 ? input(IN0 + (at & 3)) : 0xFF);
	} else if (hw.machine->kind == ALONE_BALL && at >= 0xA800 && at < 0xA810 && !(at & 3)) {
		return ballRead(at >> 2 & 3);
	} else if (hw.machine->kind == ALONE_BALL && (at == 0xA802 || at == 0xA803)) {
		board.start[at & 1] = (uint16_t) (*hw.port[ACROSS + (at & 1)] & 0xFFF);
		return 0;
	} else if (hw.machine->kind == ALONE_GUARD && at == 0xB800) {
		guardTo(mainTicks());
		board.guard.fromFull = 0;
		return board.guard.fromIt;
	}
	return at == 0xB801 ? 1 : 0;  // (what the second address says isn't known; the copies without a 68705 say the same)
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xFE00) {
		chipWrite(at, data);
		return;
	} else if (at < 0x8000 || at >= 0xC000) {
		return;
	}
	switch (hw.machine->kind) {
	case THREE_HIGH:
		if (at < 0xA000) {
			sharedWrite(at - 0x8000, data);
		}
		return;
	case THREE_LOW:
		if (at >= 0xA000) {
			sharedWrite(at - 0xA000, data);
		}
		return;
	case THREE_2610:
		if (at < 0x8800) {
			sharedWrite(at - 0x8000, data);
		} else if (at == 0x8800 || at == 0x8801) {
			ioPairWrite(at & 1, data);
		} else if (at == 0x8C00 || at == 0x8C01) {
			taitoSoundTo(mainTicks());
			(at & 1 ? taitoSoundWrite : taitoSoundPort)(data);
		}
		return;
	case PAIR: case PAIR_NMI:
		if (at >= 0xA000 && at < 0xA800) {
			sharedWrite(at - 0xA000, data);
		} else if (at >= 0xA800 && at < (hw.machine->kind == PAIR ? 0xA802 : 0xA808)) {
			(hw.machine->kind == PAIR ? ioPairWrite : ioWrite)(at & (hw.machine->kind == PAIR ? 1 : 7), data);
		}
		return;
	default:
		break;
	}
	if (at >= 0xA000 && at < 0xA004) {
		opnWrite(at & 1, mainTicks(), data);
	} else if (hw.machine->kind == ALONE_PPI && at >= 0xA800 && at < 0xA804) {
		arcPpiWrite(&board.ppi, at & 3, data);
	} else if (hw.machine->kind == ALONE_BALL && at == 0xB802) {
		board.more = data;
	} else if (hw.machine->kind == ALONE_GUARD && at == 0xB800) {
		guardTo(mainTicks());
		board.guard.toIt = data, board.guard.toFull = 1;
		arc6805Line(&board.guardCpu, true);
	}
}

// --- The second's ---

static void secondBankSet(void) {
	arcZ80Map(&secondBus, 0x8000, 0xBFFF, hw.secondProgram + board.bank % (hw.secondSize / BANK) * BANK, NULL);
}

// The two boards whose second Z80 has the switches and the sound
static uint8_t secondRead(uint16_t at) {
	uint16_t const io = hw.machine->kind == THREE_HIGH ? 0xD000 : 0xE000, link = hw.machine->kind == THREE_HIGH ? 0xC800 : 0xE800;
	if (at >= io && at < io + 8) {
		return ioRead(at & 7);
	} else if (at == link + 1) {
		taitoSoundTo(secondTicks());
		return taitoSoundRead();
	}
	return hw.machine->kind == THREE_LOW && at == 0xF000 ? board.bank : 0;
}

static void secondWrite(uint16_t at, uint8_t data) {
	uint16_t const io = hw.machine->kind == THREE_HIGH ? 0xD000 : 0xE000, link = hw.machine->kind == THREE_HIGH ? 0xC800 : 0xE800;
	if (at >= io && at < io + 8) {
		ioWrite(at & 7, data);
	} else if (at == link || at == link + 1) {
		taitoSoundTo(secondTicks());
		(at & 1 ? taitoSoundWrite : taitoSoundPort)(data);
	} else if (at == (hw.machine->kind == THREE_HIGH ? 0xC000 : 0xF000)) {
		board.bank = data & 15;
		secondBankSet();
	}
}

// The others', whose second has the YM2203, or only its RAM
static uint8_t pairRead(uint16_t at) {
	if (at >= 0xE700 && at < 0xE800) {
		board.nmi = at == 0xE000 + PAIRED - 2 ? 0 : board.nmi;
		return board.shared[at - 0xE000];
	}
	return hw.hasOpn && (at == 0xE800 || at == 0xE801) ? opnRead(at & 1, secondTicks(), 0) : 0;
}

static void pairWrite(uint16_t at, uint8_t data) {
	if (at >= 0xE700 && at < 0xE800) {
		board.shared[at - 0xE000] = data;
	} else if (hw.hasOpn && (at == 0xE800 || at == 0xE801)) {
		opnWrite(at & 1, secondTicks(), data);
	}
}

// --- Loading ---

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.second);
	board.clock.rest %= BASE_HERTZ, board.secondClock.rest %= BASE_HERTZ, board.fmClock.rest %= BASE_HERTZ;
	board.guardClock.rest %= (uint64_t) BASE_HERTZ * 4;
	board.clock.hertz = MAIN_HERTZ, board.secondClock.hertz = SECOND_HERTZ, board.fmClock.hertz = hw.machine->fmHertz, board.guardClock.hertz = GUARD_HERTZ;
	board.clock.base = board.secondClock.base = board.fmClock.base = BASE_HERTZ, board.guardClock.base = (uint64_t) BASE_HERTZ * 4;
	if (hw.machine->kind == ALONE_GUARD) {
		arc6805Loaded(&board.guardCpu);
	}
	if (hw.hasOpn) {
		ym2203Loaded(&board.opn);
		arcStreamLoaded(&fm);
		arcStreamLoaded(&psg);
	}
	if (hw.hasSound) {
		taitoSoundLoaded();
	}
	board.level = board.level > 2 ? 0 : board.level, board.asks &= 1, board.late &= 1, board.bank &= 15;
	bankSet();
	tc0090Windows(&board.chip, &bus);
	if (hw.machine->kind == THREE_LOW || hw.machine->kind == THREE_HIGH) {
		secondBankSet();
	}
	interrupts();
}

static bool sounds(char* problem, size_t size) {
	const struct Machine* const m = hw.machine;
	const struct ArcMemory* const program = arcMemory("audiocpu");
	const struct ArcMemory* const samples = arcMemory(m->kind == THREE_LOW ? "adpcm" : "ymsnd:adpcma");
	const struct ArcMemory* const others = arcMemory("ymsnd:adpcmb");
	bool const opnb = m->kind == THREE_2610;
	if (!program || program->size < 0x8000 || (!samples && m->kind != THREE_HIGH)) {
		snprintf(problem, size, "This set has no sound ROMs that arqCADE knows");
		return false;
	}
	struct TaitoSoundRom rom = { .kind = opnb ? TAITO_2610 : m->kind == THREE_LOW ? TAITO_2203 : TAITO_2203_HIGH, .program = program->data,
		.programSize = (uint32_t) program->size, .one = opnb, .banks = 4, .firstBank = opnb ? 0 : 1, .z80Hertz = SECOND_HERTZ, .fmHertz = m->fmHertz,
		.fmGain = opnb ? 1.0 : 0.8, .psgGain = m->psgGain };
	if (opnb) {
		const struct ArcMemory* const b = others ? others : samples;
		rom.samples = (struct Ym2610Rom) { .a = samples->data, .b = b->data, .aSize = (uint32_t) samples->size, .bSize = (uint32_t) b->size };
	} else if (samples) {
		rom.speech = samples->data, rom.speechSize = (uint32_t) samples->size, rom.speakers = 1, rom.speechGain = 0.8;
	}
	arcOutput.soundRate = taitoSoundRate(&rom);
	taitoSoundLoad(&rom, BASE_HERTZ);
	return true;
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const tiles = arcMemory("maincpu:gfx");
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !program || program->size < 0x8000 || (program->size & (program->size - 1)) || !tiles || tiles->size < 32) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	const struct Machine* const m = hw.machine;
	hw.hasSecond = m->kind >= PAIR, hw.hasSound = m->kind >= THREE_2610, hw.hasOpn = !hw.hasSound;
	const struct ArcMemory* const second = !hw.hasSecond ? NULL : arcMemory(hw.hasSound ? "slave" : "audiocpu");
	const struct ArcMemory* const guard = m->kind == ALONE_GUARD ? arcMemory("mcu:mcu") : NULL;
	if ((hw.hasSecond && (!second || second->size < 0xC000)) || (m->kind == ALONE_GUARD && (!guard || guard->size < 0x800))) {
		snprintf(problem, size, "This set's other processor has no program that arqCADE knows");
		return false;
	}
	static const char* const tags[PORTS] = { "DSWA", "DSWB", "IN0", "IN1", "IN2", "AN0", "AN1" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	if (hw.hasSound && !sounds(problem, size)) {
		return false;
	}
	for (size_t i = 0; !strcmp(set->init, "plottinga") && i < program->size; i++) {  // (its data lines are the other way around)
		uint8_t b = program->data[i];
		b = (uint8_t) (b << 4 | b >> 4), b = (uint8_t) ((b & 0x33) << 2 | (b >> 2 & 0x33));
		program->data[i] = (uint8_t) ((b & 0x55) << 1 | (b >> 1 & 0x55));
	}
	tc0090Rom(&hw.rom, tiles->data, (uint32_t) tiles->size);
	hw.program = program->data, hw.size = (uint32_t) program->size;

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x5FFF, program->data, NULL);
	uint16_t const own = m->kind == THREE_HIGH || m->kind == THREE_2610 ? 0xA000 : 0x8000;
	arcZ80Map(&bus, own, own + RAM - 1, board.ram, board.ram);
	if (hw.hasSecond) {
		hw.secondProgram = second->data, hw.secondSize = (uint32_t) second->size;
		memset(&secondBus, 0, sizeof(secondBus));
		secondBus.acknowledge = secondAcknowledge;
		if (m->kind == THREE_HIGH || m->kind == THREE_LOW) {
			uint16_t const at = m->kind == THREE_HIGH ? 0xE000 : 0xC000;
			secondBus.readOther = secondRead, secondBus.writeOther = secondWrite;
			arcZ80Map(&secondBus, 0x0000, 0x7FFF, second->data, NULL);
			arcZ80Map(&secondBus, at, at + SHARED - 1, board.shared, board.shared);
		} else {
			secondBus.readOther = pairRead, secondBus.writeOther = pairWrite;
			arcZ80Map(&secondBus, 0x0000, m->kind == PAIR ? 0x7FFF : 0xBFFF, second->data, NULL);
			arcZ80Map(&secondBus, 0xC000, 0xDFFF, board.secondRam, board.secondRam);
			arcZ80Map(&secondBus, 0xE000, 0xE6FF, board.shared, board.shared);
			if (m->kind == PAIR_NMI) {
				arcZ80Map(&secondBus, 0xF000, 0xF7FF, second->data, NULL);
			}
		}
	}
	if (guard) {
		guardBus = (struct Arc6805Bus) { guard->data, false, guardIn, guardOut };
	}

	arcOutput.width = TC0090_WIDTH, arcOutput.height = TC0090_HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.aspect = 4.0 / 3.0;
	if (hw.hasOpn) {
		arcOutput.soundRate = (double) m->fmHertz / YM2203_PSG;
		arcStreamPart(&fm);
		arcStreamPart(&psg);
	}
	arcWork = arcWatched[0] = m->kind == THREE_HIGH ? (struct ArcWork) { board.shared, sizeof(board.shared), 0x8000 }
		: (struct ArcWork) { board.ram, sizeof(board.ram), own };
	arcWatched[1] = (struct ArcWork) { board.chip.video, sizeof(board.chip.video), 0x10000 };
	arcWatched[2] = (struct ArcWork) { board.chip.color, sizeof(board.chip.color), 0x80000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static void clockSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100;
}

static void power(void) {
	const struct Machine* const m = hw.machine;
	memset(&board, 0, sizeof(board));
	arcClockSet(&board.clock, MAIN_HERTZ, BASE_HERTZ);
	arcClockSet(&board.secondClock, SECOND_HERTZ, BASE_HERTZ);
	arcClockSet(&board.fmClock, m->fmHertz, BASE_HERTZ);
	arcClockSet(&board.guardClock, GUARD_HERTZ, (uint64_t) BASE_HERTZ * 4);
	clockSet();
	tc0090Power(&board.chip);
	bankSet();
	tc0090Windows(&board.chip, &bus);
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.second);
	arcPpiReset(&board.ppi);
	if (m->kind == THREE_LOW || m->kind == THREE_HIGH) {
		secondBankSet();
	}
	if (m->kind == ALONE_GUARD) {
		board.guard = (struct Guard) { .toIt = 0xFF, .fromIt = 0xFF, .a = 0xFF, .c = 0xFF };
		arc6805Power(&board.guardCpu, &guardBus);
	}
	if (hw.hasOpn) {
		double const rate = (double) m->fmHertz / YM2203_PSG;
		ym2203Power(&board.opn);
		arcStreamSet(&fm, (double) m->fmHertz / YM2203_FM, rate, 0.8);
		arcStreamSet(&psg, rate, rate, m->psgGain);
	} else {
		taitoSoundPower();
	}
	interrupts();
	board.late = arcMameLike;  // (its screens of this kind start at a blank that nobody is told of)
}

static uint32_t five(unsigned high, unsigned low) {
	unsigned const x = (high & 15) << 1 | (low & 1);
	return x << 3 | x >> 2;
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint16_t picture[TC0090_HEIGHT][TC0090_WIDTH];
	uint32_t shown[TC0090_COLORS + 1];
	for (unsigned i = 0; i < TC0090_COLORS; i++) {
		unsigned const c = board.chip.color[2 * i] | (unsigned) board.chip.color[2 * i + 1] << 8;
		shown[i] = five(c, c >> 12) << 16 | five(c >> 4, c >> 13) << 8 | five(c >> 8, c >> 14);
	}
	shown[TC0090_BLACK] = 0;
	tc0090Draw(&board.chip, &hw.rom, (unsigned) board.more << 12, picture);
	uint32_t* to = arcPicture;
	for (unsigned y = 0; y < TC0090_HEIGHT; y++) {
		for (unsigned x = 0; x < TC0090_WIDTH; x++) {
			*to++ = shown[picture[y][x]];
		}
	}
}

static void runTo(uint64_t ticks) {
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, ticks));
	secondTo(ticks);
	if (hw.hasSound) {
		taitoSoundTo(ticks);
	}
}

static void frame(void) {
	clockSet();
	if (!board.late) {
		ask(2);
		board.second.irq = hw.hasSecond;
	}
	board.late = 0;
	runTo(ASK_1);
	ask(1);
	runTo(ASK_0);
	ask(0);
	runTo(TICKS_FRAME);
	show();
	tc0090Blank(&board.chip);

	static int32_t sums[2 * ARC_SOUND_MAX];
	if (hw.hasOpn) {
		fmTo(TICKS_FRAME);
		unsigned const n = psg.count - 1;
		memset(sums, 0, 2 * n * sizeof(sums[0]));
		arcStreamMix(&fm, sums, n);
		arcStreamMix(&psg, sums, n);
		ym2203Frame(&board.opn, arcClockFrame(&board.fmClock, TICKS_FRAME));
		arcSoundFinish(sums, n);
	} else {
		arcSoundFinish(sums, taitoSoundFrame(TICKS_FRAME, sums));
	}
	if (hw.machine->kind == ALONE_GUARD) {
		guardTo(TICKS_FRAME);
		board.guardCpu.clock -= arcClockFrame(&board.guardClock, TICKS_FRAME);
	}
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	if (hw.hasSecond) {
		arcZ80Frame(&board.second, arcClockFrame(&board.secondClock, TICKS_FRAME));
	}
}

static void mode(void) {
}

const struct ArcBoard lBoard = { "Taito L System", load, unload, power, frame, mode };

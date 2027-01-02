/* Copyright (c) David Haywood, ElSemi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/pgm.cpp, pgmprot_igs025_igs012.cpp, pgmprot_igs025_igs022.cpp and pgmprot_igs025_igs028.cpp (BSD-3-Clause). */

// IGS's board of 1997 that takes games on cartridges: a 68000 at 20 MHz, the 023 for the picture (igs023.c), a Z80 whose program and data are 64 KB of RAM
// that the 68000 fills, and an ICS2115 with samples of the board's own and of the game. A calendar and the main RAM have a battery.
//
// The chips of the cartridges that keep the games from being copied are in pgmprot.c, and the ARM of the later ones in igs027.c. Some of the last games
// have all this on one board, without the slot and its BIOS.

#include "pgm.h"
#include "../ics2115.h"
#include "../v3021.h"
#include "igs023.h"
#include "igs027.h"
#include "pgmprot.h"

#include <stdio.h>
#include <string.h>

enum {
	CPU_HERTZ = 20000000, ICS_HERTZ = 33868800, ICS_EACH = 4, Z80_HERTZ = ICS_HERTZ / ICS_EACH,  // time is counted in the 68000's cycles
	TICKS_LINE = 640 * 2, LINES = 264, TICKS_FRAME = TICKS_LINE * LINES, BLANK_LINES = LINES - IGS023_HIGH,  // (the picture has 10 MHz to a dot)
	SOUND_RATE = 48000, WORK_WORDS = 0x10000, SOUND_RAM = 0x10000,
	BLANK_LEVEL = 6, TIMER_LEVEL = 4, TICKS_TIMER = 62 * TICKS_LINE,
};
#define ICS_GAIN 0.1

struct Machine {
	const char* name;
	uint8_t prot, cipher;
	uint32_t ciphered;                // how much of the program is, from 100000 on
	uint32_t romLast;                 // the game's ROM, from 100000 on
	uint32_t protFirst, protLast;     // where the chip's two addresses are
	uint32_t shared;                  // and the RAM it shares, 16 KB
	enum Igs027 arm;
	uint32_t armHertz;
};
static const struct Machine machines[] = {
	{ "pgm", .romLast = 0x3FFFFF },
	{ "pgm_asic3", .prot = PGM_ASIC3, .romLast = 0x3FFFFF, .protFirst = 0xC04000, .protLast = 0xC0400F },
	{ "pgm_012_025_drgw2", .prot = PGM_025_012, .cipher = PGM_DRGW2, .ciphered = 0x80000, .romLast = 0x1FFFFF, .protFirst = 0xD80000, .protLast = 0xD80003 },
	{ "pgm_022_025_killbld", .prot = PGM_025_022, .cipher = PGM_KILLBLD, .ciphered = 0x200000, .romLast = 0x2FFFFF, .protFirst = 0xD40000, .protLast = 0xD40003, .shared = 0x300000 },
	{ "pgm_022_025_dw3", .prot = PGM_025_022, .cipher = PGM_DRGW3, .ciphered = 0x100000, .romLast = 0x2FFFFF, .protFirst = 0xDA5610, .protLast = 0xDA5613, .shared = 0x300000 },
	{ "pgm_028_025_ol", .prot = PGM_025_028, .romLast = 0x3FFFFF, .protFirst = 0xDCB400, .protLast = 0xDCB403, .shared = 0x400000 },
	{ "pgm_arm_type1", .romLast = 0x4EFFFF, .arm = IGS027_E, .armHertz = 20000000 },
	{ "pgm_arm_type1_sim", .romLast = 0x4EFFFF, .arm = IGS027_ALIKE },
	{ "pgm_arm_type1_cave", .romLast = 0x3FFFFF, .arm = IGS027_ALIKE },
	{ "pgm_arm_type2", .romLast = 0x5FFFFF, .arm = IGS027_F, .armHertz = 20000000 },
	{ "pgm_arm_type2_22m", .romLast = 0x5FFFFF, .arm = IGS027_F, .armHertz = 22000000 },
	{ "pgm_arm_type3_22m", .romLast = 0x1FFFFF, .arm = IGS027_G, .armHertz = 22000000 },
	{ "pgm_arm_type3_24m", .romLast = 0x1FFFFF, .arm = IGS027_G, .armHertz = 24000000 },
	{ "pgm_arm_type3_33m", .romLast = 0x1FFFFF, .arm = IGS027_G, .armHertz = 33000000 },
	{ "pgm_arm_type3_33_8688m", .romLast = 0x1FFFFF, .arm = IGS027_G, .armHertz = 33868800 },
};

static struct {
	struct Arc68k cpu;
	struct ArcZ80 z80;
	struct ArcClock clock, soundClock;
	struct Ics2115 ics;
	struct Igs023 video;
	struct V3021 calendar;
	struct PgmProtState prot;
	uint8_t soundRam[SOUND_RAM];
	uint32_t soundRest;               // of a sample, at a frame's end
	uint32_t timer;                   // when the 023 next asks for level 4
	uint8_t latch[3];                 // between the two processors
	uint8_t asks;                     // a bit for each of the 68000's levels
	uint8_t late;
	uint8_t spare[7];
} board;
static uint16_t work[WORK_WORDS];     // (has a battery, so is apart)
static struct {
	const struct Machine* machine;
	struct Igs023Of picture;
	struct Ics2115Rom samples;
	struct PgmProtOf prot;
	const uint8_t* rom;
	uint32_t romLast;                 // the last byte of the 68000's program
	const uint32_t *players[2], *service, *dips, *region;
	bool noPictureIrq;
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream ics;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void interrupts(void) {
	arc68kIrq(&board.cpu, board.asks ? 31 - __builtin_clz(board.asks) : 0);
}

static void acknowledge(int level) {
	board.asks &= (uint8_t) ~(1u << level);
	interrupts();
}

// The 023 asks for level 6 at each blank and for level 4 every 62 lines, each only while a bit of its control register is set. Programs clear the bit and set
// it again to take the request back. MAME asks for both once a picture, whatever the register says, except for two cartridges that never want level 4.
static void ask(int level, unsigned enabled) {
	if (arcMameLike || board.video.control & enabled) {
		board.asks |= (uint8_t) (1u << level);
		interrupts();
	}
}

static void controlWritten(void) {
	if (!arcMameLike) {
		board.asks &= (uint8_t) ((board.video.control & IGS023_BLANK ? 1u << BLANK_LEVEL : 0) | (board.video.control & IGS023_LINES ? 1u << TIMER_LEVEL : 0));
		interrupts();
	}
}

// --- The Z80 and the ICS2115 ---

static double icsRate(void) {
	return (double) ICS_HERTZ / ics2115Each(&board.ics);
}

static void icsPins(int64_t now) {
	int64_t const next = ics2115Next(&board.ics), event = next == INT64_MAX ? INT64_MAX : (next + ICS_EACH - 1) / ICS_EACH;
	board.z80.irq = ics2115Irq(&board.ics);
	board.z80.event = event <= now ? now + 1 : event;
}

static void icsTo(int64_t now) {
	ics2115To(&board.ics, &hw.samples, now * ICS_EACH, &ics);
}

static void soundEvent(int64_t now) {
	icsTo(now);
	icsPins(now);
}

static uint8_t soundIn(uint16_t port) {
	uint8_t data;
	switch (port >> 8) {
	case 0x80:
		if (port & 0xFC) {
			return 0;
		}
		icsTo(arcZ80Now());
		data = ics2115Read(&board.ics, port);
		icsPins(arcZ80Now());
		return data;
	case 0x81: return board.latch[2];
	case 0x82: return board.latch[0];
	case 0x84: return board.latch[1];
	default: return 0;
	}
}

static void soundOut(uint16_t port, uint8_t data) {
	switch (port >> 8) {
	case 0x80:
		if (!(port & 0xFC)) {
			unsigned const each = ics2115Each(&board.ics);
			icsTo(arcZ80Now());
			ics2115Write(&board.ics, port, data, arcZ80Now() * ICS_EACH);
			if (ics2115Each(&board.ics) != each) {
				arcStreamRate(&ics, icsRate(), SOUND_RATE);
			}
			icsPins(arcZ80Now());
		}
		break;
	case 0x81:
		board.latch[2] = data;
		break;
	case 0x82:
		board.latch[0] = data;
		break;
	case 0x84:
		board.latch[1] = data;
		break;
	default:
		break;
	}
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.z80, &soundBus, arcCycles(&board.soundClock, ticks));
}

// 5050 lets the Z80 begin with what is in its RAM. Before the program is changed another word stops it.
static void soundControl(uint16_t data) {
	soundTo(nowTicks());
	if (data == 0x5050) {
		int64_t const now = board.z80.clock;
		icsTo(now);
		ics2115Reset(&board.ics);
		arcStreamRate(&ics, icsRate(), SOUND_RATE);
		arcZ80Reset(&board.z80);
		icsPins(now);
		board.z80.held = 0;
	} else {
		board.z80.held = 1;
	}
}

// --- The 68000's bus, where it isn't memory ---

static uint16_t read(uint32_t address, uint16_t mask) {
	const struct Machine* const m = hw.machine;
	if (address >= 0xC10000 && address <= 0xC1FFFF) {
		soundTo(nowTicks());
		const uint8_t* const at = board.soundRam + (address & 0xFFFE);
		return (uint16_t) (at[0] << 8 | at[1]);
	}
	if (m->prot && address >= m->protFirst && address <= m->protLast) {
		return pgmProtRead(&board.prot, &hw.prot, address != m->protFirst);
	}
	if (m->arm && igs027Has(address)) {
		return igs027Read(address, mask, nowTicks());
	}
	if (address >= 0xB01000 && address <= 0xB0FFFF) {
		return igs023Read(&board.video, address & 0xFFFE, (unsigned) (nowTicks() / TICKS_LINE + IGS023_HIGH) % LINES);
	}
	switch (address) {
	case 0xC00002: case 0xC00004: case 0xC0000C:
		if (!(mask & 0xFF)) {
			return 0;
		}
		soundTo(nowTicks());
		return board.latch[address == 0xC00002 ? 0 : address == 0xC00004 ? 1 : 2];
	case 0xC00006: return mask & 0xFF ? v3021Read(&board.calendar) : 0;
	case 0xC08000: return (uint16_t) *hw.players[0];
	case 0xC08002: return (uint16_t) *hw.players[1];
	case 0xC08004: return (uint16_t) *hw.service;
	case 0xC08006: return (uint16_t) *hw.dips;
	default: return address <= hw.romLast && hw.romLast > m->romLast ? ((const uint16_t*) (const void*) hw.rom)[address / 2] : 0;
	}
}

static void write(uint32_t address, uint16_t data, uint16_t mask) {
	const struct Machine* const m = hw.machine;
	if (address >= 0xC10000 && address <= 0xC1FFFF) {
		uint8_t* const at = board.soundRam + (address & 0xFFFE);
		soundTo(nowTicks());
		at[0] = mask & 0xFF00 ? (uint8_t) (data >> 8) : at[0], at[1] = mask & 0xFF ? (uint8_t) data : at[1];
		return;
	}
	if (m->prot && address >= m->protFirst && address <= m->protLast) {
		pgmProtWrite(&board.prot, &hw.prot, address != m->protFirst, data);
		return;
	}
	if (m->arm && igs027Has(address)) {
		igs027Write(address, data, mask, nowTicks());
		return;
	}
	if (address >= 0xB01000 && address <= 0xB0FFFF) {
		igs023Write(&board.video, address & 0xFFFE, data, mask);
		controlWritten();
		return;
	}
	switch (address) {
	case 0xC00002: case 0xC00004: case 0xC0000C:
		if (mask & 0xFF) {
			soundTo(nowTicks());
			board.latch[address == 0xC00002 ? 0 : address == 0xC00004 ? 1 : 2] = (uint8_t) data;
			board.z80.nmi |= address == 0xC00002 && !board.z80.held;
		}
		break;
	case 0xC00006:
		if (mask & 0xFF) {
			v3021Write(&board.calendar, data & 1);
		}
		break;
	case 0xC00008:
		soundControl(data);
		break;
	default:  // (C0000A asks for the Z80's bus and gives it back; C08006 has the coin counters)
		break;
	}
}

static void busMap(uint8_t* program) {
	const struct Machine* const m = hw.machine;
	struct Igs023* const v = &board.video;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = read, bus.writeOther = write, bus.acknowledge = acknowledge;
	if (m->arm) {
		igs027Map(&bus, program, hw.romLast);
	} else {
		arc68kMap(&bus, 0x000000, m->romLast, program, NULL);
	}
	for (uint32_t at = 0x800000; at < 0x900000; at += 0x20000) {
		arc68kMap(&bus, at, at + 0x1FFFF, work, work);
	}
	for (uint32_t at = 0x900000; at < 0xA00000; at += 0x8000) {
		for (uint32_t again = 0; again < 0x4000; again += 0x1000) {
			arc68kMap(&bus, at + again, at + again + 0xFFF, v->back, v->back);
		}
		arc68kMap(&bus, at + 0x4000, at + 0x5FFF, v->text, v->text);
		arc68kMap(&bus, at + 0x6000, at + 0x6FFF, v->text, v->text);
		arc68kMap(&bus, at + 0x7000, at + 0x7FFF, v->rows, v->rows);
	}
	arc68kMap(&bus, 0xA00000, 0xA01FFF, v->colors, v->colors);
	arc68kMap(&bus, 0xB00000, 0xB00FFF, v->sprites, v->sprites);
	if (m->shared) {
		arc68kMap(&bus, m->shared, m->shared + sizeof(board.prot.ram) - 1, board.prot.ram, board.prot.ram);
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, CPU_HERTZ);
	arcClockRate(&board.soundClock, Z80_HERTZ, CPU_HERTZ);
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.z80);
	ics2115Loaded(&board.ics);
	igs023Loaded(&board.video);
	v3021Loaded(&board.calendar);
	pgmProtLoaded(&board.prot);
	board.timer %= TICKS_TIMER;
	if (hw.machine->arm) {
		igs027Loaded();
	}
	arcStreamLoaded(&ics);
	arcStreamRate(&ics, icsRate(), SOUND_RATE);
	board.asks &= 0x7F, board.late &= 1;
	board.soundRest %= CPU_HERTZ;
}

// What the chips tell the program of its region, and by what it knows them
static void protRegion(const uint8_t* program, uint32_t size) {
	struct PgmProtOf* const p = &hw.prot;
	const struct Machine* const m = hw.machine;
	bool const few = m->cipher == PGM_KILLBLD;
	uint8_t const chosen = (uint8_t) *hw.region;
	p->kind = m->prot;
	p->region = few ? (uint8_t) (chosen - 0x16) : chosen;
	if (p->kind == PGM_ASIC3 || p->kind == PGM_FREE) {
		return;
	}
	bool found = p->kind != PGM_025_012 && pgmProtTable(p, program, size, few);
	for (unsigned region = 1; region < 12 && !found; region++) {  // (some programs were made for one region)
		p->region = (uint8_t) region;
		found = pgmProtTable(p, program, size, few);
	}
	unsigned const region = few ? p->region + 0x16u : p->region;
	p->id = p->kind == PGM_025_012 ? region * 0x01010101 : (few ? 0x89911400 : p->kind == PGM_025_028 ? 0x00900000 : 0x00060000) | region;
}

// Three routines of these programs aren't where they are called: they lie in the RAM, and the 012 has them at addresses in the ROM. As in MAME the
// calls are led to the RAM instead.
static void callsLead(uint8_t* program, uint32_t size) {
	static const uint8_t call[4] = { 0x4E, 0x90, 0x20, 0x7C }, after[4] = { 0x22, 0x4B, 0x20, 0x3C };
	for (uint32_t i = 0x100000; i + 12 <= size; i += 2) {
		if (!memcmp(program + i, call, 4) && !memcmp(program + i + 8, after, 4)) {
			program[i + 1] = 0x93;  // JSR (A3), not (A0)
		}
	}
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.machine;
	}
	if (!hw.machine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	const struct Machine* const m = hw.machine;
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const tiles = arcMemory("igs023"), *const colors = arcMemory("igs023:sprcol"), *const masks = arcMemory("igs023:sprmask"), *const samples = arcMemory("ics");
	const struct ArcMemory* const own = arcMemory(m->prot == PGM_025_028 ? "igs028" : "igs022");
	if (!program || program->size <= m->romLast || !tiles || !colors || !masks || !samples || (m->shared && (!own || own->size < 0x10000))) {
		snprintf(problem, size, "A memory of this set is missing");
		return false;
	}
	hw.romLast = program->size > 0x600000 && m->romLast >= 0x4EFFFF ? (uint32_t) program->size - 1 : m->romLast;  // (altered games with more than 4 MB)
	hw.rom = program->data;
	hw.picture = (struct Igs023Of) { tiles->data, colors->data, masks->data, tiles->size, colors->size, masks->size };
	hw.samples = (struct Ics2115Rom) { samples->data, samples->size };
	hw.prot.rom = own ? own->data : NULL;
	hw.players[0] = arcPort("P1P2"), hw.players[1] = arcPort("P3P4"), hw.service = arcPort("Service"), hw.dips = arcPort("DSW"), hw.region = arcPort("Region");
	if (m->arm) {
		if (!igs027Load(m->arm, m->armHertz, CPU_HERTZ, program->data, (uint32_t) program->size, problem, size)) {
			return false;
		}
		hw.noPictureIrq = !igs027PictureIrq();
	}
	pgmProtDecrypt(program->data + 0x100000, m->ciphered, m->cipher);
	protRegion(program->data, program->size);
	if (m->prot == PGM_025_012) {
		callsLead(program->data, program->size);
	}
	arcWordsToHost(program->data, program->size);
	busMap(program->data);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = soundEvent;
	arcZ80Map(&soundBus, 0x0000, 0xFFFF, board.soundRam, board.soundRam);

	arcOutput.width = IGS023_WIDE, arcOutput.height = IGS023_HIGH;
	arcOutput.frameRate = (double) CPU_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(work), sizeof(work), 0x800000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video.back, sizeof(board.video.back), 0x900000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video.text, sizeof(board.video.text), 0x904000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.video.rows, sizeof(board.video.rows), 0x907000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.video.colors, 0x1400, 0xA00000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.video.sprites, sizeof(board.video.sprites), 0xB00000 };
	arcWatched[6] = m->arm == IGS027_F ? igs027Shared(sizeof(board.prot.ram)) : (struct ArcWork) { (uint8_t*) board.prot.ram, sizeof(board.prot.ram), m->shared };

	const struct ArcMemory* const kept = arcMemory("sram");
	memset(work, 0, sizeof(work));
	if (kept && kept->size == sizeof(work)) {
		for (uint32_t i = 0; i < sizeof(work) / 2; i++) {  // (these files have a word's low byte first, unlike the programs)
			((uint16_t*) work)[i] = (uint16_t) (kept->data[2 * i] | kept->data[2 * i + 1] << 8);
		}
	}
	arcKept = (struct ArcKept) { (uint8_t*) work, sizeof(work) };
	arcStreamPart(&ics);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	ics2115Power(&board.ics);
	arcStreamSet(&ics, icsRate(), SOUND_RATE, ICS_GAIN);
	v3021Power(&board.calendar, arcTime());
	pgmProtPower(&board.prot, &hw.prot);
	if (hw.machine->arm) {
		igs027Power();
	}
	arcZ80Power(&board.z80);
	board.z80.held = 1;
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void soundFrame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	uint64_t const due = (uint64_t) TICKS_FRAME * SOUND_RATE + board.soundRest;
	unsigned const n = (unsigned) (due / CPU_HERTZ);
	board.soundRest = (uint32_t) (due % CPU_HERTZ);
	icsTo(arcCycles(&board.soundClock, TICKS_FRAME));
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&ics, sums, n);
	for (unsigned i = 0; i < n; i++) {  // (one speaker)
		sums[2 * i] = sums[2 * i + 1] = sums[2 * i] + sums[2 * i + 1];
	}
	arcSoundFinish(sums, n);
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		igs023Blank(&board.video, work);
		ask(BLANK_LEVEL, IGS023_BLANK);
	}
	board.late = 0;
	if (arcMameLike) {
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, BLANK_LINES * TICKS_LINE));
		if (!hw.noPictureIrq) {
			ask(TIMER_LEVEL, IGS023_LINES);
		}
	} else {
		for (; board.timer < TICKS_FRAME; board.timer += TICKS_TIMER) {
			arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, board.timer));
			ask(TIMER_LEVEL, IGS023_LINES);
		}
		board.timer -= TICKS_FRAME;
	}
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	if (hw.machine->arm) {
		igs027Frame(TICKS_FRAME);
	}
	if (!arcPictureSkipped) {
		igs023Draw(&board.video, &hw.picture, arcPicture);
	}
	soundFrame();

	v3021Run(&board.calendar, TICKS_FRAME, CPU_HERTZ);
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS_FRAME);
	ics2115Frame(&board.ics, passed * ICS_EACH);
	arcZ80Frame(&board.z80, passed);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard pgmBoard = { "IGS's PGM", load, unload, power, frame, mode };

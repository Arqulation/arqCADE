/* Copyright (c) David Haywood, ElSemi, Xing Xing
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/pgmprot_igs027a_type1.cpp, pgmprot_igs027a_type2.cpp and pgmprot_igs027a_type3.cpp (BSD-3-Clause). */

#include "igs027.h"
#include "../cpuarm.h"
#include "igs027key.h"
#include "igs027order.h"
#include "igs027sim.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { INNER_SIZE = 0x4000, SMALL_SIZE = 0x400, SHARED_SIZE = 0x10000, RAM_SIZE = 0x40000, RAM_SIZE_F = 0x10000, SHARED_WORDS_E = 0x20, OWN_REGION = 0xFF };
enum Wires { WIRES_PLAIN, WIRES_KOVLSQH2, WIRES_KOVQHSGS, WIRES_KOVGSYX, WIRES_HAPPY6, WIRES_BYTES, WIRES_KOVASSGE,
	WIRES_PROGRAM, WIRES_PICTURES, WIRES_TILES };  // (the last three: kovqhsgs's, but of the program alone; not of the program; nor of the sprites)
enum Inner { INNER_WHOLE, INNER_NONE, INNER_PART, INNER_PART_SVG };  // how much of the chip's ROM could be read out

struct Cartridge {
	const char* init;        // MAME's name for it
	bool bySet;              // no, the set's: MAME has it as another's cartridge, with which it doesn't start
	const char* key;         // whose cipher it has (igs027key.c), if any
	uint32_t regionAt;       // F: the instruction that tells the 68000 its region; G: where the ROM inside has it
	enum Wires wires;
	enum Inner inner;
	uint32_t latch;          // E: where the 68000 has the latch, if not at 500000
	enum Igs027Numbers numbers;  // the chip's for its orders: where they aren't kovsh's that chip's ROM stands in for its own
	bool oneIrq;             // the 68000 has no use for the picture's second interrupt
	enum Igs027Game game;    // and for the chips without a dumped ROM
	uint32_t orders;         // where the 68000 has them
	bool shares;             // and whether it reads the RAM at 4F0000
	uint16_t sumBranch;      // where the ROM inside goes on only if the sum of the one beside it is right, for a set with another sum: it always goes on
};
static const struct Cartridge cartridges[] = {
	{ .init = "photoy2k", .key = "photoy2k" },
	{ .init = "kovsh", .key = "kovsh" },
	{ .init = "kovqhsgs", .wires = WIRES_KOVQHSGS },
	{ .init = "kovfyzq4in1", .wires = WIRES_PICTURES },
	{ .init = "kovqhsgsd", .wires = WIRES_TILES },
	{ .init = "kovshbl" },                                     // (its program isn't ciphered)
	{ .init = "kovlsqho", .numbers = IGS027_KOVSHP, .wires = WIRES_KOVQHSGS },
	{ .init = "kovassgn", .numbers = IGS027_KOVSHP, .wires = WIRES_PROGRAM },
	{ .init = "kovassge", .numbers = IGS027_KOVSHP, .wires = WIRES_KOVASSGE },
	{ .init = "kovshp", .key = "kovshp", .numbers = IGS027_KOVSHP },
	{ .init = "kovshxas", .numbers = IGS027_KOVSHP },
	{ .init = "kovlsqh2", .numbers = IGS027_LSQH, .wires = WIRES_KOVLSQH2, .latch = 0x600000 },
	{ .init = "kov2", .key = "kov2", .regionAt = 0x190 },
	{ .init = "kov2p", .key = "kov2p", .regionAt = 0x1B0 },
	{ .init = "kov2pfwll", .key = "kov2p", .regionAt = 0x1B0, .sumBranch = 0x26C },
	{ .init = "martmast", .key = "mm", .regionAt = 0x170 },
	{ .init = "dw2001", .key = "mm" },
	{ .init = "dwpc101j", .key = "mm" },
	{ .init = "dwpc", .key = "dwpc" },
	{ .init = "ddp2", .key = "ddp2" },
	{ .init = "dmnfrnt", .key = "dfront", .inner = INNER_NONE },
	{ .init = "theglad", .key = "theglad", .inner = INNER_PART, .regionAt = 0x3316 },
	{ .init = "theglada", .key = "theglad", .inner = INNER_PART, .regionAt = 0x3316 },
	{ .init = "happy6", .key = "happy6", .inner = INNER_PART, .regionAt = 0x3586, .wires = WIRES_HAPPY6 },
	{ .init = "svg", .key = "svg", .inner = INNER_PART_SVG, .regionAt = 0x3C3E },
	{ .init = "svgpcb", .key = "svgpcb", .inner = INNER_PART, .regionAt = 0x3A8E },
	{ .init = "killbldp", .key = "killbldp" },
	{ .init = "ddp3", .key = "py2k2", .game = SIM_DDP3, .orders = 0x500000 },
	{ .init = "ket", .key = "ket", .game = SIM_DDP3, .orders = 0x400000 },
	{ .init = "ketmatsuri", .game = SIM_DDP3, .orders = 0x400000 },
	{ .init = "espgal", .key = "espgal", .game = SIM_DDP3, .orders = 0x400000 },
	{ .init = "kov", .key = "kov", .game = SIM_KOV, .orders = 0x500000, .shares = true },
	{ .init = "kovboot", .game = SIM_KOV, .orders = 0x500000, .shares = true },
	{ .init = "oldsplus", .key = "oldsplus", .game = SIM_OLDSPLUS, .orders = 0x500000, .shares = true },
	{ .init = "pstar", .key = "pstar", .game = SIM_PSTARS, .orders = 0x500000, .shares = true },
	{ .init = "puzzli2", .key = "puzzli2", .game = SIM_PUZZLI2, .orders = 0x500000, .shares = true, .oneIrq = true },
	{ .init = "py2k2", .key = "py2k2", .game = SIM_PY2K2, .orders = 0x500000, .shares = true },
	{ .init = "pgm3in1", .key = "pgm3in1", .game = SIM_PY2K2, .orders = 0x500000, .shares = true, .oneIrq = true },
	{ .init = "kovlsjb", .bySet = true, .numbers = IGS027_LSJB, .wires = WIRES_KOVLSQH2, .latch = 0x600000 },
	{ .init = "kovlsjba", .bySet = true, .numbers = IGS027_LSJBA, .wires = WIRES_KOVLSQH2, .latch = 0x600000 },
	{ .init = "kovgsyx", .bySet = true, .numbers = IGS027_GSYX, .wires = WIRES_KOVGSYX, .latch = 0xD80000 },
	{ .init = "kovbl", .bySet = true, .wires = WIRES_BYTES, .game = SIM_KOV, .orders = 0x500000, .shares = true },
	{ .init = "kovplusbl", .bySet = true, .wires = WIRES_BYTES, .game = SIM_KOV, .orders = 0x500000, .shares = true },
};

static struct {
	struct ArcArm arm;
	struct ArcClock clock;
	struct Igs027Sim sim;
	uint32_t fromHost, toHost;  // the latch's two sides
	uint32_t count;             // E: goes up with each look
	uint32_t key[0x100];        // F: lies over the program ROM
	uint8_t small[SMALL_SIZE], table[SMALL_SIZE];
	uint8_t bank;               // G: which half of the shared RAM the ARM has
	uint8_t ends;               // E: the last order has no answer but that it is done
	uint8_t spare[6];
} chip;
static uint8_t shared[2][SHARED_SIZE], ram[RAM_SIZE];
static struct {
	enum Igs027 kind;
	const struct Cartridge* cartridge;
	uint32_t hertz, ticks, latch;
	uint8_t* inner;             // the chip's ROM
	uint8_t* outer;             // the cartridge's
	uint32_t outerSize;
	const uint32_t *region, *hack;
	uint32_t keyed[0x100];      // F: what lies over the ROM as it is in memory now
	uint8_t innerRegion[2];     // G: what the ROM itself has as its region
} hw;
static struct ArcArmBus bus;

static uint8_t regionWanted(void) {
	return (uint8_t) *hw.hack;
}

// --- The ARM's bus, where it isn't memory ---

static void combine(uint32_t* to, uint32_t data, uint32_t mask) {
	*to = (*to & ~mask) | (data & mask);
}

static uint32_t longAt(const uint8_t* p) {
	return p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
}

static void longTo(uint8_t* p, uint32_t data, uint32_t mask) {
	for (unsigned i = 0; i < 4; i++) {
		if (mask >> 8 * i & 0xFF) {
			p[i] = (uint8_t) (data >> 8 * i);
		}
	}
}

static uint32_t readE(uint32_t address, uint32_t mask) {
	(void) mask;
	if (address == 0x4000000C) {
		return chip.count++;
	}
	arcArmSteady();
	if (address == 0x40000000) {
		return chip.fromHost;
	}
	return address >= 0x50800000 && address < 0x50800000 + 4 * SHARED_WORDS_E ? longAt(shared[0] + (address & 0x7F)) : 0;  // (also at 08100000: no ROM)
}

static void writeE(uint32_t address, uint32_t data, uint32_t mask) {
	if (address == 0x40000000) {
		combine(&chip.toHost, data, mask);
		chip.fromHost &= ~mask;
	} else if (address >= 0x50800000 && address < 0x50800000 + 4 * SHARED_WORDS_E) {
		longTo(shared[0] + (address & 0x7F), data, mask);
	}
}

// The second kind's program ROM is xored with a table that the ROM inside writes at its start: each longword's two high bytes with one of 256 numbers.
static void outerKeyed(void) {
	uint32_t change[0x100], any = 0;
	for (unsigned i = 0; i < 0x100; i++) {
		change[i] = hw.keyed[i] ^ chip.key[i];
		any |= change[i];
		hw.keyed[i] = chip.key[i];
	}
	for (uint32_t i = 0; any && i + 4 <= hw.outerSize; i += 4) {
		longTo(hw.outer + i, longAt(hw.outer + i) ^ change[i >> 2 & 0xFF], 0xFFFFFFFF);
	}
	arcArmMap(&bus, 0x08000000, hw.outer, NULL, hw.outerSize);
}

static uint32_t readF(uint32_t address, uint32_t mask) {
	(void) mask;
	if (address >> 24 == 0x08 && (address & 0xFFFFFF) < hw.outerSize) {
		outerKeyed();
		return longAt(hw.outer + (address & 0xFFFFFF));
	}
	arcArmSteady();
	if (address == 0x38000000) {
		chip.arm.fiq = 0;
		return chip.fromHost;
	}
	return 0;
}

static void writeF(uint32_t address, uint32_t data, uint32_t mask) {
	if (address == 0x38000000) {
		combine(&chip.toHost, data, mask);
	} else if (address >= 0x48000000 && address < 0x48000000 + SHARED_SIZE) {  // (only while another region than the chip's own is wanted)
		data = address == 0x48000138 && arcArmPc() == hw.cartridge->regionAt ? (data & 0xFFFF0000) | regionWanted() : data;
		longTo(shared[0] + (address & 0xFFFF), data, mask);
	} else if (address >= 0x50000000 && address < 0x50000000 + SMALL_SIZE && (mask & 0xFF)) {
		chip.key[address >> 2 & 0xFF] = (data & 0xFF) * 0x01000100;
		arcArmMap(&bus, 0x08000000, NULL, NULL, 0);  // until it is read again
	}
}

static void bankMap(void) {
	arcArmMap(&bus, 0x38000000, shared[chip.bank], shared[chip.bank], SHARED_SIZE);
}

static uint32_t readG(uint32_t address, uint32_t mask) {
	(void) mask;
	arcArmSteady();
	return address == 0x48000000 ? chip.fromHost : 0;
}

static void writeG(uint32_t address, uint32_t data, uint32_t mask) {
	if (address == 0x48000000) {
		combine(&chip.toHost, data, mask);
	} else if (address == 0x40000018) {
		chip.bank = data & 1;
		bankMap();
	}
}

static void busMap(void) {
	memset(&bus, 0, sizeof(bus));
	arcArmMap(&bus, 0x00000000, hw.inner, NULL, INNER_SIZE);
	arcArmMap(&bus, 0x10000000, chip.small, chip.small, SMALL_SIZE);
	switch (hw.kind) {
	case IGS027_E:
		bus.readOther = readE, bus.writeOther = writeE;
		arcArmMap(&bus, 0x50000000, chip.table, chip.table, SMALL_SIZE);
		break;
	case IGS027_F:
		bus.readOther = readF, bus.writeOther = writeF;
		arcArmMap(&bus, 0x18000000, ram, ram, RAM_SIZE_F);
		arcArmMap(&bus, 0x48000000, shared[0], hw.cartridge->regionAt && regionWanted() != OWN_REGION ? NULL : shared[0], SHARED_SIZE);
		break;
	case IGS027_G:
		bus.readOther = readG, bus.writeOther = writeG;
		bus.fiqPulse = true;
		arcArmMap(&bus, 0x08000000, hw.outer, NULL, hw.outerSize);
		arcArmMap(&bus, 0x18000000, ram, ram, RAM_SIZE);
		arcArmMap(&bus, 0x50000000, chip.table, chip.table, SMALL_SIZE);
		bankMap();
		break;
	default:
		break;
	}
}

// --- The 68000's side ---

bool igs027PictureIrq(void) {
	return !hw.cartridge->oneIrq;
}

void igs027To(uint64_t now) {
	if (hw.kind != IGS027_ALIKE) {
		arcArmRun(&chip.arm, &bus, arcCycles(&chip.clock, now));
	}
}

void igs027Frame(uint64_t ticks) {
	if (hw.kind != IGS027_ALIKE) {
		igs027To(ticks);
		arcArmFrame(&chip.arm, arcClockFrame(&chip.clock, ticks));
	}
}

bool igs027Has(uint32_t address) {
	switch (hw.kind) {
	case IGS027_E: return (address >= 0x4F0000 && address < 0x4F0040) || (address >= hw.latch && address < hw.latch + 4);
	case IGS027_F: return address >= 0xD00000 && address < 0xD10002;
	case IGS027_G: return (address >= 0x500000 && address < 0x510000) || address == 0x5C0000 || address == 0x5C0300;
	default: return (address >= hw.cartridge->orders && address < hw.cartridge->orders + 6) || (hw.cartridge->shares && address >= 0x4F0000 && address < 0x4F0040);
	}
}

// Where the RAM that both have is the 68000's word
static uint8_t* sharedAt(uint32_t address) {
	return hw.kind == IGS027_E ? shared[0] + (address & 0x3E) * 2 : hw.kind == IGS027_F ? shared[0] + (address & 0xFFFE) : shared[chip.bank ^ 1] + (address & 0xFFFE);
}

static bool isShared(uint32_t address) {
	return hw.kind == IGS027_E ? address < hw.latch : hw.kind == IGS027_F ? address < 0xD10000 : address < 0x510000;
}

// The latch's upper half carries a key and, with the key in it, the order's number or the answer's upper byte.
static uint16_t orderGiven(uint16_t data) {
	uint8_t const key = (uint8_t) (data >> 8), order = igs027Order(hw.cartridge->numbers, (uint8_t) data ^ key);
	chip.ends = igs027OrderEnds(order);
	return (uint16_t) (key << 8 | (order ^ key));
}

static uint16_t answerAbove(void) {
	uint16_t const answer = (uint16_t) (chip.toHost >> 16);
	uint8_t const done = igs027OrderDone(IGS027_KOVSH);
	return chip.ends && ((answer ^ answer >> 8) & 0xFF) == done ? answer ^ done ^ igs027OrderDone(hw.cartridge->numbers) : answer;
}

uint16_t igs027Read(uint32_t address, uint16_t mask, uint64_t now) {
	(void) mask;
	if (hw.kind == IGS027_ALIKE) {
		return address >= 0x4F0000 && address < 0x4F0040 && hw.cartridge->shares ? igs027SimShared(&chip.sim, hw.cartridge->game, address >> 1 & 0x1F, (uint8_t) *hw.region)
			: igs027SimRead(&chip.sim, address >> 1 & 3);
	}
	igs027To(now);
	if (isShared(address)) {
		const uint8_t* const p = sharedAt(address);
		return hw.kind == IGS027_E && address == 0x4F0008 && regionWanted() != OWN_REGION ? regionWanted() : (uint16_t) (p[0] | p[1] << 8);
	}
	return address == 0x5C0000 ? 0 : (uint16_t) (hw.kind == IGS027_E && address == hw.latch + 2 ? answerAbove() : chip.toHost);
}

void igs027Write(uint32_t address, uint16_t data, uint16_t mask, uint64_t now) {
	if (hw.kind == IGS027_ALIKE) {
		if (address >= hw.cartridge->orders && address < hw.cartridge->orders + 6) {
			igs027SimWrite(&chip.sim, hw.cartridge->game, address >> 1 & 3, data, (uint8_t) *hw.region);
		}
		return;
	}
	igs027To(now);
	if (isShared(address)) {
		uint8_t* const p = sharedAt(address);
		p[0] = mask & 0xFF ? (uint8_t) data : p[0], p[1] = mask & 0xFF00 ? (uint8_t) (data >> 8) : p[1];
	} else if (hw.kind == IGS027_E) {
		bool const high = address == hw.latch + 2;
		data = high ? orderGiven(data) : data;
		chip.fromHost = high ? (chip.fromHost & 0xFFFF) | (uint32_t) data << 16 : (chip.fromHost & 0xFFFF0000) | data;
	} else if (address == 0x5C0000) {
		chip.arm.fiq = 1;
	} else {
		combine(&chip.fromHost, data, mask);
		chip.arm.fiq |= hw.kind == IGS027_F;
	}
}

// The copies whose latch lies elsewhere have all 4 MB of their program from 100000 on, and don't use the RAM. On kovgsyx address line 22 chooses the last of
// them whatever the two below it say, so it is there four times, and the program calls its routines at all of these places.
void igs027Map(struct Arc68kBus* b, const uint8_t* program, uint32_t last) {
	arc68kMap(b, 0x000000, hw.cartridge->latch ? 0x4FFFFF : last, program, NULL);
	if (last >= 0x500000 && (hw.kind == IGS027_E || hw.kind == IGS027_ALIKE)) {  // (a longer program goes on around what it has of the chip)
		arc68kMap(b, 0x4F0000, 0x4F003F, NULL, NULL);
		arc68kMap(b, 0x500000, 0x500005, NULL, NULL);
	}
	// The ROM's last megabyte is there again behind what the 68000 has of the chip: programs of others call routines there.
	bool const again = last < 0x500000 && (hw.kind == IGS027_E || hw.cartridge->orders == 0x500000) && !hw.cartridge->latch;
	for (uint32_t at = 0x500000; (again || hw.cartridge->wires == WIRES_KOVGSYX) && at < 0x800000; at += 0x100000) {
		uint32_t const from = again && at == 0x500000 ? 0x1000 : 0;
		arc68kMap(b, at + from, at + 0xFFFFF, program + 0x400000 + from, NULL);
	}
}

struct ArcWork igs027Shared(uint32_t size) {
	return (struct ArcWork) { hw.kind == IGS027_F ? shared[0] : NULL, hw.kind == IGS027_F ? size : 0, 0xD00000 };
}

// --- Loading ---

// Puts each unit of size bytes where the wires lead it: from lists, for the bits of its new place from the highest down, the bits of its old one.
static bool rewire(uint8_t* data, uint32_t size, unsigned unit, const uint8_t* from) {
	uint8_t* const old = malloc(size);
	unsigned bits = 0;
	if (!old) {
		return false;
	}
	memcpy(old, data, size);
	while (unit << bits < size) {
		bits++;
	}
	for (uint32_t i = 0; i < size / unit; i++) {
		uint32_t to = 0;
		for (unsigned bit = 0; bit < bits; bit++) {
			to = to << 1 | (i >> from[bit] & 1);
		}
		memcpy(data + to * unit, old + i * unit, unit);
	}
	free(old);
	return true;
}

static bool regionLong(const char* tag, uint32_t from, uint32_t size, uint8_t** data) {
	struct ArcMemory* const m = arcMemory(tag);
	*data = m && m->size >= from + size ? m->data + from : NULL;
	return *data != NULL;
}

// The copies of kovshp by others have the ROMs' address and data wires in an order of their own.
static bool wiresKovlsqh2(bool sprites) {
	enum { SIZE = 0x800000, SAMPLES = 0x400000 };
	static const uint8_t tiles[] = { 9, 8, 21, 18, 0, 1, 2, 3, 16, 15, 14, 13, 12, 11, 10, 19, 20, 17, 7, 6, 5, 4 }, bits[] = { 1, 14, 8, 7, 0, 15, 6, 9, 13, 2, 5, 10, 12, 3, 4, 11 };
	static const uint8_t blocks[] = { 10, 9, 22, 19, 18, 20, 21, 17, 16, 15, 14, 13, 12, 11, 8, 7, 6, 5, 4, 3, 2, 1, 0 };
	uint8_t* data;
	if (!regionLong("igs023", 0x180000, SIZE, &data) || !rewire(data, SIZE, 2, tiles)) {
		return false;
	}
	for (uint32_t i = 0; i < SIZE; i += 2) {
		unsigned const word = data[i] | data[i + 1] << 8;
		unsigned turned = 0;
		for (unsigned bit = 0; bit < 16; bit++) {
			turned = turned << 1 | (word >> bits[bit] & 1);
		}
		data[i] = (uint8_t) turned, data[i + 1] = (uint8_t) (turned >> 8);
	}
	for (unsigned i = 0; sprites && i < 8; i++) {
		if (!regionLong(i < 6 ? "igs023:sprcol" : "igs023:sprmask", (i < 6 ? i : i - 6) * SIZE, SIZE, &data) || !rewire(data, SIZE, 1, blocks)) {
			return false;
		}
	}
	if (!regionLong("ics", 0x400000, 2 * SAMPLES, &data)) {
		return false;
	}
	for (uint32_t i = 1; i < SAMPLES; i += 2) {
		data[i] = data[i + SAMPLES];
	}
	memcpy(data + SAMPLES, data, SAMPLES);
	return true;
}

static bool wiresHappy6(void) {
	static const uint8_t blocks[] = { 10, 9, 22, 21, 20, 19, 18, 17, 16, 15, 14, 13, 12, 11, 8, 7, 6, 5, 4, 3, 2, 1, 0 };   // of 200 hex bytes
	static const uint8_t banks[] = { 22, 21, 20, 17, 16, 19, 18, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 };    // and of 10000
	static const struct {
		const char* tag;
		uint32_t from;
	} roms[] = { { "igs023", 0x180000 }, { "igs023:sprcol", 0 }, { "igs023:sprcol", 0x800000 }, { "igs023:sprmask", 0 }, { "ics", 0x400000 } };
	for (unsigned i = 0; i < sizeof(roms) / sizeof(roms[0]); i++) {
		uint8_t* data;
		if (!regionLong(roms[i].tag, roms[i].from, 0x800000, &data) || !rewire(data, 0x800000, 1, blocks) || !rewire(data, 0x800000, 1, banks)) {
			return false;
		}
	}
	return true;
}

// Their programs' ROMs too, and one has its last megabyte twice. How kovgsyx's is wired isn't in MAME: it was found by how often each word comes in it and in
// kovqhsgs's, by the words after each call, and by what lies before the places that are called.
static bool wiresProgram(uint8_t* program, uint32_t size, enum Wires wires) {
	enum { SIZE = 0x400000, MEGABYTE = 0x100000 };
	static const struct {
		uint8_t place[21], word[16];
	} ways[] = {
		[WIRES_KOVLSQH2] = { { 20, 19, 16, 15, 14, 13, 12, 11, 10, 9, 8, 0, 1, 2, 3, 4, 5, 6, 18, 17, 7 }, { 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 } },
		[WIRES_KOVQHSGS] = { { 20, 19, 18, 17, 16, 15, 14, 13, 12, 11, 10, 9, 8, 6, 7, 5, 4, 3, 2, 1, 0 }, { 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 4, 5, 3, 2, 1, 0 } },
		[WIRES_KOVGSYX] = { { 20, 19, 18, 8, 17, 9, 7, 10, 6, 11, 5, 12, 4, 13, 3, 14, 2, 15, 0, 16, 1 }, { 15, 0, 10, 12, 3, 4, 11, 5, 2, 13, 9, 6, 1, 14, 8, 7 } },
	};
	if (size < MEGABYTE + SIZE || !rewire(program + MEGABYTE, SIZE, 2, ways[wires].place)) {
		return false;
	}
	for (uint32_t i = MEGABYTE; i < MEGABYTE + SIZE; i += 2) {
		unsigned const word = program[i] << 8 | program[i + 1];
		unsigned turned = 0;
		for (unsigned bit = 0; bit < 16; bit++) {
			turned = turned << 1 | (word >> ways[wires].word[bit] & 1);
		}
		program[i] = (uint8_t) (turned >> 8), program[i + 1] = (uint8_t) turned;
	}
	if (wires == WIRES_KOVGSYX) {
		uint8_t first[256];  // (its megabytes lie as the address lines have them: the one at 400000 comes first)
		for (uint32_t i = 0; i < MEGABYTE; i += sizeof(first)) {
			memcpy(first, program + MEGABYTE + i, sizeof(first));
			memmove(program + MEGABYTE + i, program + 2 * MEGABYTE + i, sizeof(first));
			memmove(program + 2 * MEGABYTE + i, program + 3 * MEGABYTE + i, sizeof(first));
			memmove(program + 3 * MEGABYTE + i, program + 4 * MEGABYTE + i, sizeof(first));
			memcpy(program + 4 * MEGABYTE + i, first, sizeof(first));
		}
	}
	return true;
}

// Another's are crossed and turned by a chip on the cartridge, the last megabyte by rules of its own. They aren't in MAME: they come from setting how often
// each word is in this ROM beside kovassgn's, and then the places of the words that are there once.
static bool wiresKovassge(uint8_t* program, uint32_t size) {
	enum { SIZE = 0x400000, MEGABYTE = 0x100000, PLACES = 10, WORDS = 1 << PLACES };
	static const struct {
		uint8_t word[16], place[PLACES];                       // for each bit, from the lowest up, where it is in the ROM
		uint16_t turned, moved;                                // and which of the ROM's are the other way round
	} ways[2] = {
		{ { 9, 8, 14, 1, 6, 3, 13, 0, 12, 10, 15, 5, 2, 11, 7, 4 }, { 8, 5, 1, 7, 6, 9, 2, 4, 3, 0 }, 0x43DF, 0x0F9 },
		{ { 3, 8, 11, 1, 5, 12, 9, 14, 6, 2, 13, 15, 0, 7, 4, 10 }, { 1, 6, 7, 8, 2, 4, 9, 0, 5, 3 }, 0x2191, 0x14F },
	};
	if (size < MEGABYTE + SIZE) {
		return false;
	}
	for (uint32_t block = 0; block < SIZE; block += 2 * WORDS) {
		uint8_t old[2 * WORDS];
		uint8_t* const at = program + MEGABYTE + block;
		unsigned const way = block >= 3 * MEGABYTE;
		memcpy(old, at, sizeof(old));
		for (unsigned i = 0; i < WORDS; i++) {
			unsigned const word = (unsigned) (old[2 * i] << 8 | old[2 * i + 1]) ^ ways[way].turned, from = i ^ ways[way].moved;
			unsigned data = 0, to = 0;
			for (unsigned bit = 0; bit < 16; bit++) {
				data |= (word >> ways[way].word[bit] & 1) << bit;
			}
			for (unsigned bit = 0; bit < PLACES; bit++) {
				to |= (from >> ways[way].place[bit] & 1) << bit;
			}
			at[2 * to] = (uint8_t) (data >> 8), at[2 * to + 1] = (uint8_t) data;
		}
	}
	return true;
}

// These copies' programs lie in their ROMs as the 68000 reads them, not with the two bytes of each word the other way round.
static void bytesTurn(uint8_t* program, uint32_t size) {
	for (uint32_t i = 0; i + 1 < size; i += 2) {
		uint8_t const first = program[i];
		program[i] = program[i + 1], program[i + 1] = first;
	}
}

static void innerPut(uint32_t at, const uint32_t* code, unsigned n) {
	for (unsigned i = 0; i < n; i++) {
		longTo(hw.inner + at + 4 * i, code[i], 0xFFFFFFFF);
	}
}

// The third kind's ROM can't be read out by the ARM's program below 188 hex. MAME's authors wrote what must be there after killbldp's, whose ROM is whole.
static void innerMissing(bool svg) {
	enum { MISSING = 0x188, HERE = 0xEAFFFFFE };
	static const uint32_t start[] = {  // from 30 on: a stack for each mode, and two registers of the chip that nobody knows
		0xE3A000D2, 0xE121F000, 0xE3A04001, 0xE2844B06, 0xE3A00CFA, 0xE080D804, 0xE3A000D1, 0xE121F000, 0xE3A00CF6, 0xE080D804, 0xE3A000D7, 0xE121F000, 0xE3A00CFF,
		0xE080D804, 0xE3A000DB, 0xE121F000, 0xE1C44140, 0xE3A00CFE, 0xE080D804, 0xE3A000D3, 0xE121F000, 0xE3A04A01, 0xE3A00B01, 0xE080D804, 0xE3A05A0F, 0xE3A00008,
		0xE0808805, 0xE3A00010, 0xE5C80000, 0xE1A07805, 0xE3A06A01, 0xE3A00012, 0xE2800A02, 0xE0806806, 0xE5876000, 0xE3A000D3, 0xE121F000, 0xE3A04001, 0xE2844B06,
		0xE3A00CF2, 0xE080D804, 0xE3A00013, 0xE121F000, 0xEA000028,
	};
	static const uint32_t routines[] = {
		0xE52DE004, 0xE3A000D3, 0xE121F000, 0xE49DE004, 0xE12FFF1E,  // E8: interrupts off
		0xE52DE004, 0xE3A00013, 0xE121F000, 0xE49DE004, 0xE12FFF1E,  // FC: and on
		0xE3A000D1, 0xE121F000, 0xE59FD0B8, 0xE3A000D3, 0xE121F000, 0xE59FD0B0, 0xE59F10B8, 0xE3A00000, 0xE5810000,  // 110: the program from its start again
	};
	static const uint32_t reset = 0xEA00000A, again[2] = { 0xE3A0F302, 0xE59FF0B0 }, back = 0xE12FFF1E, last = 0xE59F105C;
	uint32_t const fiq[] = { 0xE59FF000, svg ? 0x08000038 : 0x08000010, svg ? 0x08000038 : 0x08000010 };
	for (uint32_t i = 0; i < MISSING; i += 4) {
		longTo(hw.inner + i, HERE, 0xFFFFFFFF);
	}
	innerPut(0x000, &reset, 1);
	innerPut(0x01C, fiq, 3);
	innerPut(0x030, start, sizeof(start) / sizeof(start[0]));
	innerPut(0x0E8, routines, sizeof(routines) / sizeof(routines[0]));
	innerPut(0x134, &again[svg], 1);
	innerPut(0x150, &back, 1);
	innerPut(0x184, &last, 1);
}

// dmnfrnt's ROM is missing altogether, but its program outside doesn't need it: only its start.
static void innerNone(void) {
	static const uint32_t start[] = { 0xE59FD088, 0xE3A00680, 0xE12FFF10 }, stack = 0x10000400;
	for (uint32_t i = 0; i < INNER_SIZE; i += 4) {
		longTo(hw.inner + i, 0xE12FFF1E, 0xFFFFFFFF);  // (returns)
	}
	innerPut(0x00, start, 3);
	innerPut(0x90, &stack, 1);
}

// theglad100's own ROM isn't known. Its program calls the ROM inside through a table, which is written anew for the other versions' ROM.
static bool innerOther(void) {
	enum { TABLE = 0x82078 };
	static const uint16_t routines[] = {
		0x00FC, 0x00E8, 0x0110, 0x0150, 0x0194, 0x06C8, 0x071C, 0x0728, 0x0734, 0x0740, 0x0784, 0x0794, 0x07FC, 0x0840, 0x086C, 0x0988, 0x0A54, 0x0AA8, 0x0AD4, 0x0EB8,
		0x0EF8, 0x0F2C, 0x0F3C, 0x0F78, 0x0FA8, 0x0FD8, 0x1028, 0x1038, 0x1048, 0x1058, 0x1068, 0x1070, 0x1090, 0x10B0, 0x10D4, 0x1100, 0x113C, 0x1198, 0x1234, 0x1258,
		0x127C, 0x12A8, 0x12E4, 0x1368, 0x142C, 0x0B10, 0x0B54, 0x0B74, 0x0C08, 0x0C90, 0x0D18, 0x0D90, 0x1570, 0x1600, 0x1640, 0x1694, 0x1730, 0x176C, 0x17AC, 0x17D8,
		0x18C4, 0x18E0, 0x1904, 0x1930, 0x19D8, 0x1A38, 0x1950, 0x1970, 0x1990, 0x19B8, 0x19C8, 0x1A9C, 0x1AC4, 0x1AE8, 0x1B20, 0x1B48, 0x1B70, 0x1B8C, 0x1BB4, 0x1BD8,
		0x1BFC, 0x1C10, 0x1C24, 0x1CA0, 0x1D5C, 0x1D7C, 0x1D8C, 0x1DAC, 0x1DCC, 0x1DE0, 0x1DF4, 0x1E1C, 0x1E2C, 0x1E60, 0x1E94, 0x1EA4, 0x1ECC, 0x1ED8, 0x1EE4, 0x1F14,
		0x1F44, 0x1FB4, 0x1FC4, 0x2040, 0x20BC, 0x2140, 0x21C4, 0x2240, 0x22BC, 0x2340, 0x23C4, 0x23D0, 0x2400, 0x2430, 0x244C, 0x245C, 0x246C, 0x2FCC, 0x3000, 0x3028,
		0x3050, 0x30A4, 0x30F8, 0x3120, 0x249C, 0x24C0, 0x27BC, 0x2B40, 0x2BF4, 0x2CD8, 0x2E2C,
	};
	for (unsigned i = 0; i < sizeof(routines) / sizeof(routines[0]); i++) {
		longTo(hw.outer + TABLE + 4 * i, routines[i], 0xFFFF);
	}
	return true;
}

void igs027Loaded(void) {
	if (hw.kind == IGS027_ALIKE) {
		igs027SimLoaded(&chip.sim);
		return;
	}
	arcClockRate(&chip.clock, hw.hertz, hw.ticks);
	chip.bank &= 1, chip.ends &= 1;
	busMap();
	arcArmLoaded(&chip.arm, &bus);
}

bool igs027Load(enum Igs027 kind, uint32_t hertz, uint32_t ticks, uint8_t* program, uint32_t programSize, char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	hw.kind = kind, hw.hertz = hertz, hw.ticks = ticks;
	hw.region = arcPort("Region"), hw.hack = arcPort("RegionHack");
	for (unsigned i = 0; i < sizeof(cartridges) / sizeof(cartridges[0]); i++) {
		hw.cartridge = !strcmp(cartridges[i].init, cartridges[i].bySet ? arcGame.wiredAs->name : arcGame.set->init) ? &cartridges[i] : hw.cartridge;
	}
	const struct Cartridge* const c = hw.cartridge;
	if (!c || (kind == IGS027_ALIKE) != (c->orders != 0)) {
		snprintf(problem, size, "arqCADE doesn't know this set's cartridge (%s) yet", arcGame.set->init);
		return false;
	}
	hw.latch = c->latch ? c->latch : 0x500000;
	bool const own = kind == IGS027_F || kind == IGS027_G;  // whether it has a program outside of the chip
	struct ArcMemory *const inner = arcMemory("prot"), *const outer = arcMemory("user1");
	bool fine = (kind == IGS027_ALIKE || (inner && inner->size >= INNER_SIZE)) && (!own || outer);
	if (fine) {
		hw.inner = inner ? inner->data : NULL;
		hw.outer = own ? outer->data : NULL, hw.outerSize = own ? (uint32_t) (outer->size < 0x800000 ? outer->size : 0x800000) : 0;
		hw.outerSize = kind == IGS027_F && hw.outerSize > 0x400000 ? 0x400000 : hw.outerSize;
		uint32_t const from = strcmp(c->init, "ket") && strcmp(c->init, "espgal") ? 0x100000 : 0;  // (these have no BIOS before their program, and the cipher over all)
		switch (c->wires) {
		case WIRES_PLAIN: break;
		case WIRES_HAPPY6: fine = wiresHappy6(); break;
		case WIRES_BYTES: bytesTurn(program + 0x100000, programSize - 0x100000); break;
		case WIRES_KOVASSGE: fine = wiresKovassge(program, programSize); break;
		case WIRES_PROGRAM: fine = wiresProgram(program, programSize, WIRES_KOVQHSGS); break;
		case WIRES_PICTURES: case WIRES_TILES: fine = wiresKovlsqh2(c->wires == WIRES_PICTURES); break;
		default: fine = wiresProgram(program, programSize, c->wires) && wiresKovlsqh2(true); break;
		}
		fine = fine && (!c->key || igs027Decrypt(c->key, own ? outer->data : program + from, own ? (uint32_t) outer->size : programSize - from, own));
	}
	if (!fine) {
		snprintf(problem, size, "A memory of this set is missing");
		return false;
	}
	if (kind == IGS027_G) {
		if (c->inner == INNER_NONE) {
			innerNone();
		} else if (c->inner != INNER_WHOLE) {
			innerMissing(c->inner == INNER_PART_SVG);
		}
		if (!strcmp(c->init, "theglada") && outer->size >= 0x82300) {
			innerOther();
		}
		memcpy(hw.innerRegion, hw.inner + c->regionAt, 2);
	}
	if (c->sumBranch) {
		hw.inner[c->sumBranch + 3] = 0xEA;  // (BEQ becomes B)
	}
	if (!strcmp(c->init, "dwpc")) {
		hw.inner[0x3C8] = 0x01;  // (only the Japanese ROM is known; this lets it run the Chinese program)
	}
	arcStatePart(&chip, sizeof(chip), NULL);
	if (own) {
		arcStatePart(shared, kind == IGS027_G ? sizeof(shared) : SHARED_SIZE, NULL);
		arcStatePart(ram, kind == IGS027_G ? RAM_SIZE : RAM_SIZE_F, NULL);
	} else if (kind == IGS027_E) {
		arcStatePart(shared, 4 * SHARED_WORDS_E, NULL);
	}
	return true;
}

void igs027Power(void) {
	const struct Cartridge* const c = hw.cartridge;
	memset(&chip, 0, sizeof(chip));
	memset(shared, 0, sizeof(shared));
	memset(ram, 0, sizeof(ram));
	igs027SimPower(&chip.sim);
	if (hw.kind == IGS027_ALIKE) {
		return;
	}
	arcClockSet(&chip.clock, hw.hertz, hw.ticks);
	chip.count = 1;
	if (hw.kind == IGS027_G && c->regionAt) {
		bool const other = regionWanted() != OWN_REGION;
		hw.inner[c->regionAt] = other ? regionWanted() : hw.innerRegion[0], hw.inner[c->regionAt + 1] = other ? 0 : hw.innerRegion[1];
	}
	if (c->inner == INNER_NONE) {  // what its ROM would have left there: the region, in both halves
		chip.bank = 1;
		shared[0][0x158] = shared[1][0x158] = 5;
	}
	busMap();
	arcArmPower(&chip.arm, &bus);
}

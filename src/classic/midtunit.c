/* Copyright (c) Alex Pasadyn, Zsolt Vasvari, Ernesto Corvi, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's williams/midtunit.cpp, midtunit_v.cpp and midtunit_m.cpp (BSD-3-Clause). */

// The T unit of 1992 to 1994, whose pictures midtvideo.c makes. The first of these boards have the sound of the Y unit's last games (ADPCM), the last one
// has an ADSP-2105 (DCS). A PLD answers with numbers that each game knows.

#include "midtvideo.h"
#include "midwaydcs.h"
#include "williamssound.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum { VIDEO = 0x80000, RAM = 0x40000, KEPT = 0x2000, HASTE = 4444 };  // HASTE: cycles that MAME takes from a processor that reads an answer too early
enum { GUARD_CHAIN, GUARD_TABLE, GUARD_LISTS, GUARD_SHIFT };  // how a set's PLD answers

static const uint8_t chain[] = {                       // each number is followed by the next one
	0x13, 0x27, 0x0F, 0x1F, 0x3E, 0x3D, 0x3B, 0x37, 0x2E, 0x1C, 0x38, 0x31, 0x22, 0x05, 0x0A, 0x15, 0x2B, 0x16, 0x2D, 0x1A, 0x34, 0x28, 0x10, 0x21,
	0x03, 0x06, 0x0C, 0x19, 0x32, 0x24, 0x09, 0x13, 0x27, 0x0F, 0x1F, 0x3E, 0x3D, 0x3B, 0x37, 0x2E, 0x1C, 0x38, 0x31, 0x22, 0x05, 0x0A, 0x15, 0x2B,
	0x16, 0x2D, 0x1A, 0x34, 0x28, 0x10, 0x21, 0x03, 0xFF,
};
static const uint32_t firstTable[64] = {               // (nbajam: twice the same)
	0x21283B3B, 0x2439383B, 0x31283B3B, 0x302B3938, 0x31283B3B, 0x302B3938, 0x232F2F2F, 0x26383B3B,
	0x21283B3B, 0x2439383B, 0x312A1224, 0x302B1120, 0x312A1224, 0x302B1120, 0x232D283B, 0x26383B3B,
	0x2B3B3B3B, 0x2E2E2E2E, 0x39383B1B, 0x383B3B1B, 0x3B3B3B1B, 0x3A3A3A1A, 0x2B3B3B3B, 0x2E2E2E2E,
	0x2B39383B, 0x2E2E2E2E, 0x393A1A18, 0x383B1B1B, 0x3B3B1B1B, 0x3A3A1A18, 0x2B39383B, 0x2E2E2E2E,
	0x01202B3B, 0x0431283B, 0x11202B3B, 0x1021283B, 0x11202B3B, 0x1021283B, 0x03273B3B, 0x06302B39,
	0x09302B39, 0x0C232F2F, 0x19322E06, 0x18312A12, 0x19322E06, 0x18312A12, 0x0B31283B, 0x0E26383B,
	0x03273B3B, 0x06302B39, 0x11202B3B, 0x1021283B, 0x13273938, 0x12243938, 0x03273B3B, 0x06302B39,
	0x0B31283B, 0x0E26383B, 0x19322E06, 0x18312A12, 0x1B332F05, 0x1A302B11, 0x0B31283B, 0x0E26383B,
};
static const uint32_t secondTable[128] = {             // (nbajamte)
	0x00000000, 0x04081020, 0x08102000, 0x0C183122, 0x10200000, 0x14281020, 0x18312204, 0x1C393326,
	0x20000001, 0x24081021, 0x28102000, 0x2C183122, 0x30200001, 0x34281021, 0x38312204, 0x3C393326,
	0x00000102, 0x04081122, 0x08102102, 0x0C183122, 0x10200000, 0x14281020, 0x18312204, 0x1C393326,
	0x20000103, 0x24081123, 0x28102102, 0x2C183122, 0x30200001, 0x34281021, 0x38312204, 0x3C393326,
	0x00010204, 0x04091224, 0x08112204, 0x0C193326, 0x10210204, 0x14291224, 0x18312204, 0x1C393326,
	0x20000001, 0x24081021, 0x28102000, 0x2C183122, 0x30200001, 0x34281021, 0x38312204, 0x3C393326,
	0x00010306, 0x04091326, 0x08112306, 0x0C193326, 0x10210204, 0x14291224, 0x18312204, 0x1C393326,
	0x20000103, 0x24081123, 0x28102102, 0x2C183122, 0x30200001, 0x34281021, 0x38312204, 0x3C393326,
	0x00000000, 0x01201028, 0x02213018, 0x03012030, 0x04223138, 0x05022110, 0x06030120, 0x07231108,
	0x08042231, 0x09243219, 0x0A251229, 0x0B050201, 0x0C261309, 0x0D060321, 0x0E072311, 0x0F273339,
	0x10080422, 0x1128140A, 0x1229343A, 0x13092412, 0x142A351A, 0x150A2532, 0x160B0502, 0x172B152A,
	0x180C2613, 0x192C363B, 0x1A2D160B, 0x1B0D0623, 0x1C2E172B, 0x1D0E0703, 0x1E0F2733, 0x1F2F371B,
	0x20100804, 0x2130182C, 0x2231381C, 0x23112834, 0x2432393C, 0x25122914, 0x26130924, 0x2733190C,
	0x28142A35, 0x29343A1D, 0x2A351A2D, 0x2B150A05, 0x2C361B0D, 0x2D160B25, 0x2E172B15, 0x2F373B3D,
	0x30180C26, 0x31381C0E, 0x32393C3E, 0x33192C16, 0x343A3D1E, 0x351A2D36, 0x361B0D06, 0x373B1D2E,
	0x381C2E17, 0x393C3E3F, 0x3A3D1E0F, 0x3B1D0E27, 0x3C3E1F2F, 0x3D1E0F07, 0x3E1F2F37, 0x3F3F3F1F,
};
// jdreddp: a write to one of five places starts the list that belongs to it
static const uint8_t list0[] = {
	0x14, 0x2A, 0x15, 0x0A, 0x25, 0x32, 0x39, 0x1C, 0x2E, 0x37, 0x3B, 0x1D, 0x2E, 0x37, 0x1B, 0x0D, 0x26, 0x33, 0x39, 0x3C, 0x1E, 0x2F, 0x37, 0x3B,
	0x3D, 0x3E, 0x3F, 0x1F, 0x2F, 0x17, 0x0B, 0x25, 0x32, 0x19, 0x0C, 0x26, 0x33, 0x19, 0x2C, 0x16, 0x2B, 0x15, 0x0A, 0x05, 0x22, 0x00,
}, list1[] = { 0x28 }, list2[] = { 0x04, 0x08 }, list3[] = {
	0x14, 0x2A, 0x14, 0x2A, 0x35, 0x2A, 0x35, 0x1A, 0x35, 0x1A, 0x2D, 0x1A, 0x2D, 0x36, 0x2D, 0x36, 0x1B, 0x36, 0x1B, 0x36, 0x2C, 0x36, 0x2C, 0x18,
	0x2C, 0x18, 0x31, 0x18, 0x31, 0x22, 0x31, 0x22, 0x04, 0x22, 0x04, 0x08, 0x04, 0x08, 0x10, 0x08, 0x10, 0x20, 0x10, 0x20, 0x00, 0x20, 0x00, 0x00,
	0x00, 0x00, 0x01, 0x00, 0x01, 0x02, 0x01, 0x02, 0x05, 0x02, 0x05, 0x0B, 0x05, 0x0B, 0x16, 0x0B, 0x16, 0x2C, 0x16, 0x2C, 0x18, 0x2C, 0x18, 0x31,
	0x18, 0x31, 0x22, 0x31, 0x22, 0x04, 0x22, 0x04, 0x08, 0x04, 0x08, 0x10, 0x08, 0x10, 0x20, 0x10, 0x20, 0x00, 0x00,
}, list4[] = { 0x3A, 0x1D, 0x2E, 0x37, 0x00, 0x00, 0x2C, 0x1C, 0x39, 0x33, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
static const struct { uint16_t at; uint8_t size; const uint8_t* list; } lists[] = {
	{ 0x1074, sizeof(list0), list0 }, { 0x1324, sizeof(list1), list1 }, { 0x7654, sizeof(list2), list2 }, { 0x7776, sizeof(list3), list3 }, { 0x8002, sizeof(list4), list4 },
};
enum { LISTS = sizeof(lists) / sizeof(lists[0]) };

static const struct Init {                             // what differs from set to set, by the name of MAME's function
	const char* name;
	uint8_t guard;
	bool turbo;                                        // one word of its program reads as chance
	bool noDog;                                        // its watchdog would bite: it is off
	uint16_t first, last;                              // the RAM that is hidden in the sound program
	uint32_t from[2], to[2];                           // where the PLD answers
	const uint32_t* table;
	unsigned size;
} inits[] = {
	{ "mktunit", GUARD_CHAIN, false, false, 0xFB9C, 0xFBC6, { 0x01B00000 }, { 0x01B6FFFF }, NULL, 0 },
	{ "mkturbo", GUARD_CHAIN, true, false, 0xFB9C, 0xFBC6, { 0x01B00000 }, { 0x01B6FFFF }, NULL, 0 },
	{ "nbajam", GUARD_TABLE, false, false, 0xFBAA, 0xFBD4, { 0x01B14020 }, { 0x01B2503F }, firstTable, 64 },
	{ "nbajamte", GUARD_TABLE, false, false, 0xFBEC, 0xFC16, { 0x01B15F40, 0x01B95F40 }, { 0x01B37F5F, 0x01BB7F5F }, secondTable, 128 },
	{ "jdreddp", GUARD_LISTS, false, true, 0xFBCF, 0xFBF9, { 0x01B00000 }, { 0x01BFFFFF }, NULL, 0 },
	{ "mk2", GUARD_SHIFT, false, false, 0, 0, { 1 }, { 0 }, NULL, 0 },
};

static struct {
	uint16_t kept[KEPT];
	uint16_t queue[5];                                 // what the PLD answers next
	uint8_t at;                                        // in it, or in its list
	uint8_t list;                                      // the list, from 1 on
	uint8_t waits;                                     // how often the game still sees that its command isn't taken
	uint8_t held;                                      // the sound board, as the game has it
	uint16_t shift;                                    // what mk2's PLD was given
} board;
static struct {
	const struct Init* init;
	bool isDcs;
	const uint16_t* program;
	const uint32_t* ports[4];
} hw;

// --- The PLD ---

static bool isGuard(uint32_t at) {
	return (at >= hw.init->from[0] && at <= hw.init->to[0]) || (hw.init->to[1] && at >= hw.init->from[1] && at <= hw.init->to[1]);
}

static uint16_t guardRead(void) {
	switch (hw.init->guard) {
	case GUARD_CHAIN: {
		board.at = board.at < sizeof(chain) ? board.at : 0;
		return (uint16_t) (chain[board.at++] << 9);
	}
	case GUARD_TABLE: {
		uint16_t const data = board.queue[board.at];
		board.at += board.at < 4;
		return data;
	}
	default:
		return board.list && board.at < lists[board.list - 1].size ? (uint16_t) (lists[board.list - 1].list[board.at++] << 9) : 0xFFFF;
	}
}

static void guardWrite(uint32_t at, uint16_t data) {
	switch (hw.init->guard) {
	case GUARD_CHAIN:
		board.at = 0;
		for (unsigned i = 0; i < sizeof(chain); i++) {
			if (chain[i] == (data >> 9 & 0x3F)) {
				board.at = (uint8_t) i;
				break;
			}
		}
		break;
	case GUARD_TABLE: {
		uint32_t const start = hw.init->to[1] && at >= hw.init->from[1] ? hw.init->from[1] : hw.init->from[0];
		uint32_t const answer = hw.init->table[(at - start) >> 10 & (hw.init->size - 1)];
		board.queue[0] = data;
		for (unsigned i = 0; i < 4; i++) {
			board.queue[i + 1] = (uint16_t) ((answer >> (24 - 8 * i) & 0xFF) << 9);
		}
		board.at = 0;
		break;
	}
	default:
		for (unsigned i = 0; i < LISTS; i++) {
			if (lists[i].at == (at - hw.init->from[0]) >> 4) {
				board.list = (uint8_t) (i + 1), board.at = 0;
			}
		}
		break;
	}
}

// --- Memory ---

static uint16_t romRead(uint32_t at) {                 // two halves, the first of which has banks on the board with the larger ROM; the last third is the first again
	uint32_t const n = (at - 0x02000000) >> 3 & 0x7FFFFE;
	return midTRomRead(n + (n < 0x400000 && midTVideo.bank ? 0x800000 : 0));
}

static uint16_t shiftRead(uint32_t at) {               // mk2's PLD
	switch (at >> 4) {
	case 0x01A190E: case 0x01A190F: case 0x01A3D0C: case 0x01A3D0D: case 0x01A3D0E: case 0x01A3D0F: return board.shift;
	case 0x01A191C: case 0x01A191D: return board.shift >> 1;
	case 0x01D9D1E: case 0x01D9D1F: case 0x01DEF92: case 0x01DEF93: return 2;
	default: return 0;
	}
}

static void controlWrite(uint16_t data) {
	midTVideo.upper = !(data >> 5 & 1);
	midTVideo.bank = hw.isDcs && data >> 7 & 1;
}

static uint16_t soundRead(uint32_t at) {
	if (!hw.isDcs) {                                   // (the state is a stand-in, MAME's too)
		bool const waits = at < 0x01D00020 && board.waits;
		board.waits -= waits;
		return !waits && (at < 0x01D00020 || (at >= 0x01D01020 && at < 0x01D01040)) ? 0xFFFF : 0;
	}
	if (at < 0x01D00020) {
		return dcsControl() >> 4;
	} else if (at >= 0x01D01020 && at < 0x01D01040) {
		if (arcMameLike && dcsControl() & DCS_OUTPUT_EMPTY) {
			mid.main.clock += HASTE;
			midStop();
		}
		return dcsRead() & 0xFF;
	}
	return shiftRead(at);
}

static void soundWrite(uint16_t data) {
	bool const held = !(data & 0x100);
	if (held != board.held || hw.isDcs) {
		board.held = held;
		(hw.isDcs ? dcsHold : williamsHold)(held, midNow());
	}
	(hw.isDcs ? dcsWrite : williamsWrite)(data & 0xFF, midNow());
	midStop();
	board.waits = 128;
}

static uint16_t memoryRead(uint32_t at) {
	if (at < 0x00400000) {
		return midTVideoRead(at);
	}
	if (at >= 0x02000000 && at < 0x08000000) {
		return romRead(at);
	}
	switch (at >> 20) {
	case 0x016: return at < 0x01600040 ? (uint16_t) *hw.ports[at >> 4 & 3] : 0;
	case 0x01A:
		return at >= 0x01A80000 && at < 0x01A80100 ? midTBlitRead(at >> 4 & 15) : shiftRead(at);
	case 0x01B: return isGuard(at) ? guardRead() : 0;
	case 0x01D: return soundRead(at);
	default:
		if (at >= 0xFF800000) {
			return hw.init->turbo && at >> 4 == 0xFFFFF40 ? midChance() : hw.program[(at - 0xFF800000) >> 4];
		}
		return 0;
	}
}

static void memoryWrite(uint32_t at, uint16_t data) {
	if (at < 0x00400000) {
		midTVideoWrite(at, data);
		return;
	}
	switch (at >> 20) {
	case 0x00F:
		if (hw.isDcs && (at >> 5 == 0x00F20C60 >> 5 || at >> 5 == 0x00F42820 >> 5)) {
			board.shift = data;
		}
		break;
	case 0x018:
		if (at < 0x01880000) {
			mid.colors[at >> 4 & (MID_COLORS - 1)] = data;
		}
		break;
	case 0x01A:
		if (at >= 0x01A80000 && at < 0x01A80100) {
			midTBlitWrite(at >> 4 & 15, data);
		}
		break;
	case 0x01B:
		if (isGuard(at)) {
			guardWrite(at, data);
			break;
		}
		if (at < 0x01B00020) {
			controlWrite(data);
		}
		break;
	case 0x01F:
		if (at < 0x01F00020) {
			controlWrite(data);
		}
		break;
	case 0x01D:
		if (at >= 0x01D81060 && at < 0x01D81080 && !hw.init->noDog) {
			midKick();
		} else if (at >= 0x01D01030 && at < 0x01D01040) {
			soundWrite(data);
		}
		break;
	default:
		break;
	}
}

// --- The boards ---

static void loaded(void) {
	board.at = hw.init->guard == GUARD_TABLE && board.at > 4 ? 0 : board.at;
	board.list = board.list > LISTS ? 0 : board.list, board.held &= 1;
}

static void power(void) {
	memset(board.queue, 0, sizeof(board) - offsetof(__typeof__(board), queue));
	midTVideoPower();
}

static void reset(void) {
	board.held = 0;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[4] = { "IN0", "IN1", "IN2", "DSW" };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(inits) / sizeof(inits[0]); i++) {
		hw.init = strcmp(arcGame.set->init, inits[i].name) ? hw.init : &inits[i];
	}
	if (!hw.init) {
		snprintf(problem, size, "arqCADE doesn't know this set's board.");
		return false;
	}
	hw.isDcs = !strcmp(arcGame.set->machine, "mk2");
	hw.program = (const uint16_t*) (const void*) arcMemory("maincpu")->data;
	for (unsigned i = 0; i < 4; i++) {
		hw.ports[i] = arcPort(tags[i]);
	}
	arc34010Map(&midBus, 0x01000000, 0x013FFFFF, midRam, midRam);
	arc34010Map(&midBus, 0x01400000, 0x0141FFFF, board.kept, board.kept);
	arc34010Map(&midBus, 0x01800000, 0x0187FFFF, mid.colors, NULL);
	arc34010Map(&midBus, 0x1F800000, 0x1FFFFFFF, hw.program, NULL);
	if (hw.init->turbo) {
		midBus.read[0xFFFFF400 >> ARC_34010_PAGE] = NULL;
	}
	struct WilliamsWiring const wiring = { WILLIAMS_ADPCM, "adpcm", MID_SECOND, 1.0, hw.init->first, hw.init->last, false };
	struct DcsWiring const dcs = { DCS_2K, MID_SECOND, 1.0, NULL };
	if (!midTVideoLoad(hw.isDcs, problem, size) || !(hw.isDcs ? dcsLoad(&dcs, problem, size) : williamsLoad(&wiring, problem, size))) {
		return false;
	}
	arcStatePart(&board, sizeof(board), NULL);
	arcKept.data = (uint8_t*) board.kept, arcKept.size = sizeof(board.kept);
	arcWatched[1] = (struct ArcWork) { (uint8_t*) mid.colors, sizeof(mid.colors), 0 };
	return true;
}

static const struct MidSound williams = { williamsPower, williamsReset, williamsCpus, williamsNext, williamsHappen, williamsMix, williamsFrame, &williamsFineUntil };
static const struct MidSound dcs = { dcsPower, dcsReset, dcsCpus, dcsNext, dcsHappen, dcsMix, dcsFrame, &dcsFineUntil };
#define MACHINE(name_, sound_, unload_) { .name = name_, .program = "maincpu", .cycle = 192, .dot = 150, .clockDots = 2, .dots = 506, .left = 100, .right = 500, \
	.lines = 289, .top = 20, .bottom = 274, .video = VIDEO, .ram = RAM, .command = MID_T_COMMAND, .sound = &sound_, .read = memoryRead, .write = memoryWrite, \
	.line = midTLineDraw, .load = load, .unload = unload_, .power = power, .reset = reset, .loaded = loaded }
const struct MidMachine midTunitAdpcm = MACHINE("tunit_adpcm", williams, williamsUnload), midMk2 = MACHINE("mk2", dcs, NULL);

/* Copyright (c) David Haywood, ElSemi, Olivier Galibert, iq_132
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/igs022.cpp, igs025.cpp, igs028.cpp, pgmprot_igs025_igs012.cpp, pgmprot_igs025_igs022.cpp, pgmprot_igs025_igs028.cpp and
 * pgmprot_orlegend.cpp (BSD-3-Clause). */

#include "pgmprot.h"

#include <string.h>

static inline unsigned bit(unsigned v, unsigned n) {
	return v >> n & 1;
}

static uint8_t reversed(unsigned v) {
	uint8_t out = 0;
	for (unsigned i = 0; i < 8; i++) {
		out |= (uint8_t) (bit(v, i) << (7 - i));
	}
	return out;
}

// --- The programs' ciphers, and the 025's tables ---

static unsigned mask(enum PgmCipher how, uint32_t i) {  // what is mixed into word i
	switch (how) {
	case PGM_DRGW2:
		return ((i & 0x20890) == 0 || ((i & 0x20000) && (i & 0x1500) != 0x1400) ? 0x0002 : 0)
			| (((i & 0x20400) == 0 && (i & 0x2010) != 0x2010) || ((i & 0x20000) && (i & 0x148) != 0x140) ? 0x0400 : 0);
	case PGM_KILLBLD:
		return ((i & 0x6D00) == 0x0400 || (i & 0x6C80) == 0x0880 ? 0x0008 : 0) | ((i & 0x7500) == 0x2400 || (i & 0x7600) == 0x3200 ? 0x1000 : 0);
	case PGM_DRGW3:
		return ((i & 0x5460) == 0x1400 || (i & 0x5450) == 0x1040 ? 0x0100 : 0) | ((i & 0x5E00) == 0x1C00 || (i & 0x5580) == 0x1100 ? 0x0040 : 0);
	default:
		return 0;
	}
}

void pgmProtDecrypt(uint8_t* program, uint32_t size, enum PgmCipher how) {
	for (uint32_t i = 0; how != PGM_PLAIN && i < size / 2; i++) {
		unsigned const m = mask(how, i);
		program[2 * i] ^= (uint8_t) (m >> 8), program[2 * i + 1] ^= (uint8_t) m;
	}
}

// Bytes 9 to 16 of each region's table, to find it by
enum { MARK_AT = 9, MARK = 8, REGIONS = 12 };
static const uint64_t marks[REGIONS] = {
	0, 0xEEE3F6BE8135E3FB, 0x22FD8ED3C83167C0, 0x55180DE8292D0485, 0x6F328BFD8929A04A, 0xA24C2313E9253D0F, 0xD566A1284A21C0D3, 0xEF80203DAA365D98,
};
static const uint64_t marksFew[REGIONS] = {
	0xE526344C8C90EEED, 0x0027B261D38C8BB2, 0x3341317634880F77, 0x665BC88B9484AB3C, 0, 0, 0, 0, 0, 0, 0x9A12701F1E81DA9D, 0xB42CEE347E7D5E62,
};

static const uint8_t* textIn(const uint8_t* program, uint32_t size, const char* text) {
	size_t const length = strlen(text);
	for (uint32_t i = 0; i + PGMPROT_TABLE < size; i++) {
		if (program[i] == (uint8_t) text[0] && !memcmp(program + i, text, length)) {
			return program + i;
		}
	}
	return NULL;
}

bool pgmProtTable(struct PgmProtOf* of, const uint8_t* program, uint32_t size, bool few) {
	const uint8_t* text = textIn(program, size, "COPYRIGHT BY IGS.TH");
	uint64_t const mark = of->region < REGIONS ? (few ? marksFew : marks)[of->region] : 0;
	uint8_t bytes[MARK];
	text = text ? text : textIn(program, size, "(C) Copyright 1998 By");
	memset(of->table, 0, sizeof(of->table));
	if (!text || !mark) {
		return false;
	}
	for (unsigned i = 0; i < MARK; i++) {
		bytes[i] = (uint8_t) (mark >> 8 * (MARK - 1 - i)) ^ text[MARK_AT + i];
	}
	for (uint32_t i = 0; i + PGMPROT_TABLE <= size; i++) {
		if (program[i + MARK_AT] == bytes[0] && !memcmp(program + i + MARK_AT, bytes, MARK)) {
			for (unsigned k = 0; k < PGMPROT_TABLE; k++) {
				of->table[k] = program[i + k] ^ text[k];
			}
			return true;
		}
	}
	return false;
}

// --- ROMs that are copied to the shared RAM ---

enum Mix { MIX_NONE, MIX_LESS, MIX_MORE, MIX_XOR, MIX_NAME, MIX_BYTES, MIX_NIBBLES };

static inline unsigned romWord(const uint8_t* rom, uint32_t at) {
	at = at * 2 & 0xFFFE;
	return rom[at] | (unsigned) rom[at + 1] << 8;
}

// source: in words. The table that is mixed in is 256 bytes of the ROM, read from byte `offset` on, which may be an odd one.
static void blockCopy(struct PgmProtState* p, const uint8_t* rom, uint32_t table, uint16_t source, uint32_t to, uint16_t words, uint8_t offset, enum Mix how) {
	static const char name[] = "IGS ";
	for (uint32_t i = 0; i < words; i++) {
		unsigned word = romWord(rom, (uint32_t) source + i);
		unsigned const at = table + ((i * 2 + offset) & 0xFF), other = rom[at] | (unsigned) rom[at + 1] << 8;
		switch (how) {
		case MIX_LESS: word -= other; break;
		case MIX_MORE: word += other; break;
		case MIX_XOR: word ^= other; break;
		case MIX_NAME: word -= (unsigned) name[i >> 8 & 3] << 8 | (unsigned) name[i & 3]; break;
		case MIX_BYTES: word = word << 8 | word >> 8; break;
		case MIX_NIBBLES: word = (word & 0xF0F0) >> 4 | (word & 0x0F0F) << 4; break;
		default: break;
		}
		p->ram[(to + i) & (PGMPROT_RAM - 1)] = (uint16_t) word;
	}
}

// --- The 022 ---

enum { AT_COMMAND = 0x200 / 2, AT_DONE = 0x202 / 2, AT_PUSHED = 0x288 / 2, AT_POPPED = 0x28C / 2, AT_COPY = 0x290 / 2, AT_NUMBERS = 0x298 / 2, AT_VERSION = 0x2A2 / 2 };

static void copy022(struct PgmProtState* p, const struct PgmProtOf* of, uint16_t source, uint16_t to, uint16_t words, uint16_t mode) {
	static const uint8_t how[8] = { MIX_NONE, MIX_LESS, MIX_MORE, MIX_XOR, MIX_NAME, MIX_BYTES, MIX_NIBBLES, 0xFF };
	if ((mode & 7) != 7) {  // (what 7 does isn't known, and no game asks for it)
		blockCopy(p, of->rom, 0, source >> 1, to, words, (uint8_t) (mode >> 8), how[mode & 7]);
	}
}

static uint32_t pairAt(const struct PgmProtState* p, unsigned at) {
	return (uint32_t) p->ram[at] << 16 | p->ram[at + 1];
}

static void pairPut(struct PgmProtState* p, unsigned at, uint32_t value) {
	p->ram[at] = (uint16_t) (value >> 16), p->ram[at + 1] = (uint16_t) value;
}

static void push(struct PgmProtState* p, uint32_t value) {
	p->stackAt += p->stackAt < PGMPROT_STACK - 1;
	p->stack[p->stackAt] = value;
}

static uint32_t pop(struct PgmProtState* p) {
	uint32_t const value = p->stack[p->stackAt];
	p->stackAt -= p->stackAt > 0;
	return value;
}

static uint32_t numberAt(struct PgmProtState* p, unsigned n) {
	return n < PGMPROT_REGISTERS ? p->registers[n] : n == 0x400 ? pop(p) : 0;
}

static void numberPut(struct PgmProtState* p, unsigned n, uint32_t value) {
	if (n < PGMPROT_REGISTERS) {
		p->registers[n] = value;
	} else if (n == 0x300) {
		push(p, value);
	}
}

static void calculate(struct PgmProtState* p) {
	enum { ADD, LESS, FROM = 6, SET = 9, GET };
	uint32_t const from = pairAt(p, AT_NUMBERS), to = pairAt(p, AT_NUMBERS + 2);
	unsigned const kind = to & 0xFFFF;
	if (kind == ADD || kind == LESS || kind == FROM) {
		uint32_t const a = numberAt(p, from >> 16), b = numberAt(p, from & 0xFFFF);
		numberPut(p, to >> 16, kind == ADD ? a + b : kind == LESS ? a - b : b - a);
	} else if (kind == SET) {
		numberPut(p, to >> 16, from);
	} else if (kind == GET) {
		pairPut(p, AT_NUMBERS + 2, from >> 16 < PGMPROT_REGISTERS ? p->registers[from >> 16] : 0);
	}
}

static void command022(struct PgmProtState* p, const struct PgmProtOf* of) {
	switch (p->ram[AT_COMMAND]) {
	case 0x12:
		push(p, pairAt(p, AT_PUSHED));
		p->ram[AT_DONE] = 0x23;
		break;
	case 0x2D:  // (these two are only answered: what they do isn't known)
		p->ram[AT_DONE] = 0x3C;
		break;
	case 0x5A:
		p->ram[AT_DONE] = 0x4B;
		break;
	case 0x45:
		pairPut(p, AT_POPPED, pop(p));
		p->ram[AT_DONE] = 0x56;
		break;
	case 0x4F:
		copy022(p, of, p->ram[AT_COPY], p->ram[AT_COPY + 1], p->ram[AT_COPY + 2], p->ram[AT_COPY + 3]);
		p->ram[AT_DONE] = 0x5E;
		break;
	case 0x6D:
		calculate(p);
		p->ram[AT_DONE] = 0x7C;
		break;
	default:
		break;
	}
}

// --- The 028 ---

static unsigned numberPlace(uint16_t n) {  // where in the shared RAM the 028 has a number
	static const uint16_t places[12] = { 0x2A00, 0x307E, 0x2E00, 0x3090, 0x309A, 0x2A00, 0x30A4, 0x3000, 0x2E00, 0x306E, 0x2A00, 0x3044 };
	unsigned const kind = n & 0xFF, place = kind < 12 ? places[kind] : 0;
	return (place + (place == 0x2A00 || place == 0x2E00 ? (n >> 8) * 4u : 0)) / 2 & (PGMPROT_RAM - 1);
}

static uint32_t number028(const struct PgmProtState* p, uint16_t n) {
	unsigned const at = numberPlace(n);
	return (uint32_t) p->ram[at] << 16 | p->ram[(at + 1) & (PGMPROT_RAM - 1)];
}

static void number028Put(struct PgmProtState* p, uint16_t n, uint32_t value) {
	unsigned const at = numberPlace(n);
	p->ram[at] = (uint16_t) (value >> 16), p->ram[(at + 1) & (PGMPROT_RAM - 1)] = (uint16_t) value;
}

static void calculate028(struct PgmProtState* p) {
	uint16_t const a = p->ram[0x3050 / 2], b = p->ram[0x3082 / 2], c = p->ram[0x3054 / 2], kind = p->ram[0x3088 / 2];
	if (b == 2) {
		number028Put(p, a, number028(p, a) + 0x10000);
	}
	switch (kind) {
	case 0x0: number028Put(p, c, number028(p, b) ^ number028(p, a)); break;
	case 0x1: number028Put(p, b, number028(p, a) + 0x10000); break;
	case 0x2: number028Put(p, a, number028(p, b) + number028(p, c)); break;
	case 0x6: number028Put(p, c, number028(p, b) & number028(p, a)); break;
	case 0x7: number028Put(p, c, number028(p, a)); break;
	case 0xD: number028Put(p, a, number028(p, c)); break;
	case 0xE: number028Put(p, c, number028(p, c) + 0x10000); break;
	default: break;
	}
}

static void command028(struct PgmProtState* p, const struct PgmProtOf* of) {
	static const uint8_t how[8] = { MIX_LESS, MIX_NIBBLES, MIX_XOR, 0xFF, 0xFF, MIX_BYTES, MIX_MORE, 0xFF };
	uint16_t const mode = p->ram[0x303E / 2];
	if (p->ram[0x3026 / 2] == 0x12) {
		if (!(mode & 8) && how[mode & 7] != 0xFF) {
			blockCopy(p, of->rom, 0x100, p->ram[0x306A / 2] >> 1, p->ram[0x3084 / 2] & 0x1FFF, p->ram[0x30A2 / 2] & 0x1FFF, (uint8_t) (mode >> 8), how[mode & 7]);
		}
	} else if (p->ram[0x3026 / 2] == 0x64) {
		calculate028(p);
	}
}

static void execute(struct PgmProtState* p, const struct PgmProtOf* of) {
	if (of->rom && of->kind == PGM_025_022) {
		command022(p, of);
	} else if (of->rom && of->kind == PGM_025_028) {
		command028(p, of);
	}
}

// --- The 025 ---

static uint8_t held(uint16_t hold) {  // the eight bits of it that are read, in another order
	return (uint8_t) (bit(hold, 5) << 7 | bit(hold, 2) << 6 | bit(hold, 9) << 5 | bit(hold, 7) << 4 | bit(hold, 10) << 3 | bit(hold, 13) << 2 | bit(hold, 12) << 1 | bit(hold, 15));
}

static void take(struct PgmProtState* p, unsigned n, uint8_t given) {
	unsigned const old = p->hold;
	p->counter++;
	p->hold = (uint16_t) ((old << 1 | old >> 15) ^ 0x2BAD ^ bit(given, n) ^ bit(old, 7) ^ (bit(old, 13) ^ 1) << 4 ^ bit(old, 3) << 11 ^ (p->mix & ~0x0408u) << 1);
}

static void mixNext(struct PgmProtState* p, const struct PgmProtOf* of) {
	p->mixAt = p->mixAt < PGMPROT_TABLE - 1 ? p->mixAt + 1 : 0;
	uint8_t const byte = of->table[p->mixAt];
	p->mix = (uint16_t) (p->mixAt & 1 ? (p->mix & 0x00FF) | byte << 8 : (p->mix & 0xFF00) | byte);
}

static uint16_t read025(struct PgmProtState* p, const struct PgmProtOf* of) {
	switch (p->reg) {
	case 0x00: return reversed((p->swap + 1u) & 0x7F);
	case 0x01: return p->given & 0x7F;
	case 0x02: return p->answer | 0x80;
	case 0x03: return p->answer3;
	case 0x05: return (uint16_t) (0x3F00 | (p->counter >= 1 && p->counter <= 4 ? of->id >> 8 * (p->counter - 1) & 0xFF : held(p->hold)));
	case 0x40:
		mixNext(p, of);
		return 0;
	default: return 0;
	}
}

static void write025(struct PgmProtState* p, const struct PgmProtOf* of, uint16_t value) {
	if (p->reg >= 0x20 && p->reg <= 0x27) {
		take(p, p->reg & 15, (uint8_t) value);
	} else if (of->kind == PGM_025_012) {
		return;  // (the first program writes others too, before it begins)
	} else if (p->reg == 0) {
		p->given = value;
	} else if (of->kind == PGM_025_022) {
		if (p->reg == 1 && value == 2) {
			execute(p, of);
		} else if (p->reg == 2 && value == 1) {
			execute(p, of);
			p->given++;
		} else if (p->reg == 3) {
			p->swap = value;
		}
	} else if (p->reg == 2) {
		p->answer = (uint8_t) ((value & 3) << 6 | (value & 4) << 3 | (value & 8) << 1);
	} else if (p->reg == 3) {
		execute(p, of);
		p->answer3 = ((value >> 4) + 1) & 3;
	} else if (p->reg == 4) {
		p->counter = value;
	}
}

// --- ASIC 3 ---

static uint16_t readAsic3(const struct PgmProtState* p, const struct PgmProtOf* of) {
	static const uint8_t name[0x15] = {  // from 20 on: its maker's name, and the bytes the program compares the rest with
		0x49, 0x47, 0x53, 0x00, 0x41, 0x41, 0x7F, 0x41, 0x41, 0x00, 0x3E, 0x41, 0x49, 0xF9, 0x0A, 0x00, 0x26, 0x49, 0x49, 0x49, 0x32,
	};
	switch (p->reg) {
	case 0: return (uint16_t) ((p->latch[0] & 0xF7) | (of->region << 3 & 0x08));
	case 1: return p->latch[1];
	case 2: return (uint16_t) ((p->latch[2] & 0x7F) | (of->region << 6 & 0x80));
	case 3: return held(p->hold);
	default: return p->reg >= 0x20 && p->reg < 0x20 + sizeof(name) ? name[p->reg - 0x20] : 0;
	}
}

static void takeAsic3(struct PgmProtState* p, unsigned region, unsigned n, uint16_t given) {
	static const uint8_t wires[5][5] = {  // for each region: two bits of the old value, and where three bits go
		{ 10, 8, 1, 6, 14 }, { 10, 8, 1, 6, 14 }, { 10, 8, 4, 6, 12 }, { 7, 6, 4, 6, 12 }, { 7, 6, 3, 8, 14 },
	};
	unsigned const old = p->hold, x = p->looks;
	unsigned hold = (old << 1 | old >> 15) ^ 0x2BAD ^ bit(given, n) ^ bit(x, 2) << 10 ^ bit(old, 5);
	if (region < 5) {
		const uint8_t* const w = wires[region];
		hold ^= bit(old, w[0]) ^ bit(old, w[1]) ^ bit(x, 0) << w[2] ^ bit(x, 1) << w[3] ^ bit(x, 3) << w[4];
	}
	p->hold = (uint16_t) hold;
}

static void writeAsic3(struct PgmProtState* p, const struct PgmProtOf* of, uint16_t value) {
	if (p->reg < 3) {
		p->latch[p->reg] = (uint8_t) (value << 1);
	} else if (p->reg == 0x40) {
		p->mix = (uint16_t) (p->mix << 8 | value);
	} else if (p->reg == 0x48) {
		p->looks = (p->mix & 0x0090 ? 0 : 1) | (p->mix & 0x0006 ? 0 : 2) | (p->mix & 0x9000 ? 0 : 4) | (p->mix & 0x0A00 ? 0 : 8);
	} else if (p->reg >= 0x80 && p->reg <= 0x87) {
		takeAsic3(p, of->region, p->reg & 7, value);
	} else if (p->reg == 0xA0) {
		p->hold = 0;
	}
}

// ---

uint16_t pgmProtRead(struct PgmProtState* p, const struct PgmProtOf* of, bool data) {
	return of->kind == PGM_ASIC3 ? readAsic3(p, of) : data ? read025(p, of) : 0;
}

void pgmProtWrite(struct PgmProtState* p, const struct PgmProtOf* of, bool data, uint16_t value) {
	if (!data) {
		p->reg = value;
	} else if (of->kind == PGM_ASIC3) {
		writeAsic3(p, of, value);
	} else {
		write025(p, of, value);
	}
}

void pgmProtPower(struct PgmProtState* p, const struct PgmProtOf* of) {
	memset(p, 0, sizeof(*p));
	if (of->kind == PGM_025_022 && of->rom) {  // it begins with a block of its own choice, and shows its ROM's version
		for (unsigned i = 0; i < PGMPROT_RAM; i++) {
			p->ram[i] = 0xA55A;
		}
		unsigned const mode = romWord(of->rom, 0x106 / 2);
		copy022(p, of, (uint16_t) romWord(of->rom, 0x100 / 2), (uint16_t) romWord(of->rom, 0x102 / 2), (uint16_t) romWord(of->rom, 0x104 / 2), (uint16_t) (mode << 8 | mode >> 8));
		p->ram[AT_VERSION] = (uint16_t) romWord(of->rom, 0x114 / 2);
	} else if (of->kind == PGM_025_028) {
		p->ram[0x1000 / 2] = 'G' << 8 | 'I', p->ram[0x1002 / 2] = '.' << 8 | 'S', p->ram[0x1004 / 2] = '8' << 8 | '2';
		p->ram[0x3064 / 2] = 0xB315;  // (a sum, it seems)
	}
}

void pgmProtLoaded(struct PgmProtState* p) {
	p->stackAt %= PGMPROT_STACK;
	p->mixAt %= PGMPROT_TABLE;
}

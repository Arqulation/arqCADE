/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/t11/t11.cpp and t11ops.hxx (BSD-3-Clause). */

#include "cput11.h"

#include <string.h>

enum { C = 1, V = 2, Z = 4, N = 8, PRIORITY = 0xE0 };  // the PSW
enum { SP = 6, PC = 7 };
enum { TIMEOUT = 4, ILLEGAL = 8, BREAKPOINT = 12, IOT = 16, EMT = 24, TRAP = 28 };  // vectors
enum { WORD = 0xFFFF };

// An instruction's cycles: fetching it and its source, by the way that this is given, and then its target
static const uint8_t from[8] = { 9, 15, 15, 21, 18, 24, 24, 30 };
static const uint8_t changed[8] = { 3, 12, 12, 18, 15, 21, 21, 27 }, looked[8] = { 3, 9, 9, 15, 12, 18, 18, 24 };
static const uint8_t jumps[8] = { 48, 15, 18, 18, 18, 21, 21, 27 };

// --- Its memory ---

static inline uint16_t readWord(const struct ArcT11Bus* b, uint16_t at) {
	const uint8_t* const page = b->read[at >> 8];
	at &= 0xFFFE;
	return page ? (uint16_t) (page[at & 0xFE] | page[(at & 0xFE) + 1] << 8) : b->readOther ? b->readOther(at, WORD) : WORD;
}

static inline uint8_t readByte(const struct ArcT11Bus* b, uint16_t at) {
	const uint8_t* const page = b->read[at >> 8];
	if (page) {
		return page[at & 0xFF];
	}
	uint16_t const word = b->readOther ? b->readOther(at & 0xFFFE, at & 1 ? 0xFF00 : 0x00FF) : WORD;
	return (uint8_t) (at & 1 ? word >> 8 : word);
}

static inline void writeWord(const struct ArcT11Bus* b, uint16_t at, uint16_t data) {
	uint8_t* const page = b->write[at >> 8];
	at &= 0xFFFE;
	if (page) {
		page[at & 0xFE] = (uint8_t) data, page[(at & 0xFE) + 1] = (uint8_t) (data >> 8);
	} else if (b->writeOther) {
		b->writeOther(at, data, WORD);
	}
}

static inline void writeByte(const struct ArcT11Bus* b, uint16_t at, uint8_t data) {
	uint8_t* const page = b->write[at >> 8];
	if (page) {
		page[at & 0xFF] = data;
	} else if (b->writeOther) {
		b->writeOther(at & 0xFFFE, (uint16_t) (data | data << 8), at & 1 ? 0xFF00 : 0x00FF);
	}
}

static inline uint16_t next(struct ArcT11* p, const struct ArcT11Bus* b) {
	uint16_t const word = readWord(b, p->r[PC]);
	p->r[PC] = (uint16_t) (p->r[PC] + 2);
	return word;
}

static void push(struct ArcT11* p, const struct ArcT11Bus* b, uint16_t data) {
	p->r[SP] = (uint16_t) (p->r[SP] - 2);
	writeWord(b, p->r[SP], data);
}

static uint16_t pop(struct ArcT11* p, const struct ArcT11Bus* b) {
	uint16_t const data = readWord(b, p->r[SP]);
	p->r[SP] = (uint16_t) (p->r[SP] + 2);
	return data;
}

static void trap(struct ArcT11* p, const struct ArcT11Bus* b, uint16_t vector) {
	p->clock += 48;
	push(p, b, p->psw);
	push(p, b, p->r[PC]);
	p->r[PC] = readWord(b, vector), p->psw = readWord(b, vector + 2) & 0xFF;
}

// --- Where an instruction's numbers are ---

struct Place { uint16_t at; uint8_t way, r, bytes; };  // in memory, or if the way is 0 a register

static struct Place placeOf(struct ArcT11* p, const struct ArcT11Bus* b, unsigned code, bool bytes) {
	struct Place place = { 0, code >> 3 & 7, code & 7, bytes };
	uint16_t* const r = &p->r[place.r];
	uint16_t const by = place.way & 1 || !bytes || place.r >= SP ? 2 : 1;
	uint16_t apart;
	switch (place.way) {
	case 1: place.at = *r; break;
	case 2: case 3:
		place.at = *r;
		*r = (uint16_t) (*r + by);
		break;
	case 4: case 5: place.at = *r = (uint16_t) (*r - by); break;
	case 6: case 7:
		apart = next(p, b);                    // (which, if it is the PC that it is added to, has gone on by then)
		place.at = (uint16_t) (apart + *r);
		break;
	default: break;
	}
	if (place.way & 1 && place.way != 1) {     // the odd ones but the first: what is there is the address
		place.at = readWord(b, place.at);
	}
	return place;
}

static inline unsigned get(const struct ArcT11* p, const struct ArcT11Bus* b, struct Place place) {
	if (!place.way) {
		return place.bytes ? p->r[place.r] & 0xFF : p->r[place.r];
	}
	return place.bytes ? readByte(b, place.at) : readWord(b, place.at);
}

static inline void put(struct ArcT11* p, const struct ArcT11Bus* b, struct Place place, unsigned data) {
	if (!place.way) {
		p->r[place.r] = (uint16_t) (place.bytes ? (p->r[place.r] & 0xFF00) | (data & 0xFF) : data);
	} else if (place.bytes) {
		writeByte(b, place.at, (uint8_t) data);
	} else {
		writeWord(b, place.at, (uint16_t) data);
	}
}

// --- The flags ---

static inline void flags(struct ArcT11* p, unsigned which, unsigned set) {
	p->psw = (uint16_t) ((p->psw & ~which) | set);
}

static inline unsigned signs(unsigned data, bool bytes) {  // N and Z
	return bytes ? (data >> 4 & N) | (data & 0xFF ? 0 : Z) : (data >> 12 & N) | (data & 0xFFFF ? 0 : Z);
}

static inline unsigned carries(unsigned a, unsigned with, unsigned result, bool bytes) {  // V and C of a sum or a difference
	unsigned const over = a ^ with ^ result ^ result >> 1;
	return bytes ? (over >> 6 & V) | (result >> 8 & C) : (over >> 14 & V) | (result >> 16 & C);
}

// --- The instructions ---

static void branch(struct ArcT11* p, unsigned code) {
	unsigned const f = p->psw;
	bool const less = (f >> 2 ^ f) & V;        // N isn't V
	bool taken;
	switch ((code >> 8 & 7) | (code >> 12 & 8)) {
	case 1: taken = true; break;
	case 2: taken = !(f & Z); break;
	case 3: taken = f & Z; break;
	case 4: taken = !less; break;
	case 5: taken = less; break;
	case 6: taken = !(f & Z) && !less; break;
	case 7: taken = f & Z || less; break;
	case 8: taken = !(f & N); break;
	case 9: taken = f & N; break;
	case 10: taken = !(f & (C | Z)); break;
	case 11: taken = f & (C | Z); break;
	case 12: taken = !(f & V); break;
	case 13: taken = f & V; break;
	case 14: taken = !(f & C); break;
	default: taken = f & C; break;
	}
	p->clock += 12;
	if (taken) {
		p->r[PC] = (uint16_t) (p->r[PC] + 2 * (int8_t) code);
	}
}

// Those with one number, a word or a byte: 0050 to 0063, 0067 and 0003 (octal)
static void single(struct ArcT11* p, const struct ArcT11Bus* b, unsigned code) {
	bool const bytes = code & 0x8000;
	unsigned const what = code >> 6 & 0x1FF, top = bytes ? 0x80 : 0x8000, carry = p->psw & C;
	p->clock += from[0] + (what == 057 ? looked : changed)[code >> 3 & 7];
	struct Place const place = placeOf(p, b, code, bytes);
	unsigned const was = get(p, b, place);     // (CLR and SXT read it too)
	unsigned is = 0, set = 0;
	switch (what) {
	case 003: is = (was >> 8 | was << 8) & 0xFFFF; break;  // SWAB
	case 050: break;                           // CLR
	case 051: is = ~was, set = C; break;       // COM
	case 052: is = was + 1, set = (was == top - 1 ? V : 0) | carry; break;  // INC
	case 053: is = was - 1, set = (was == top ? V : 0) | carry; break;      // DEC
	case 054: is = 0 - was, set = (was == top ? V : 0) | (was ? C : 0); break;  // NEG
	case 055: is = was + carry, set = carries(was, carry, is, bytes); break;    // ADC
	case 056: is = was - carry, set = carries(was, carry, is, bytes); break;    // SBC
	case 057: is = was; break;                 // TST
	case 060: is = was >> 1 | (carry ? top : 0), set = was & 1; break;          // ROR
	case 061: is = was << 1 | carry, set = was & top ? C : 0; break;            // ROL
	case 062: is = was >> 1 | (was & top), set = was & 1; break;                // ASR
	case 063: is = was << 1, set = was & top ? C : 0; break;                    // ASL
	default: is = p->psw & N ? 0xFFFF : 0, set = (p->psw & N) | carry; break;   // SXT
	}
	set |= what == 067 ? is ? 0 : Z : signs(is, bytes || what == 003);
	if (what >= 060 && what <= 063) {          // V: N isn't C
		set |= (set >> 2 ^ set << 1) & V;
	}
	flags(p, N | Z | V | C, set);
	if (what != 057) {
		put(p, b, place, is);
	}
}

// Those with a source and a target: 01 to 06 and 11 to 16
static void pair(struct ArcT11* p, const struct ArcT11Bus* b, unsigned code) {
	unsigned const what = code >> 12 & 7;
	bool const bytes = code & 0x8000 && what != 6, looks = what == 2 || what == 3;
	p->clock += from[code >> 9 & 7] + (looks ? looked : changed)[code >> 3 & 7];
	unsigned const with = get(p, b, placeOf(p, b, code >> 6, bytes));
	struct Place place = placeOf(p, b, code, bytes);
	if (what == 1) {                           // MOV; into a register, MOVB fills its upper byte with the sign
		flags(p, N | Z | V, signs(with, bytes));
		if (place.way) {
			(void) get(p, b, place);           // (it reads what it writes over)
			put(p, b, place, with);
		} else {
			p->r[place.r] = (uint16_t) (bytes ? (int8_t) with : (int) with);
		}
		return;
	}
	unsigned const was = get(p, b, place);
	unsigned is;
	switch (what) {
	case 2:                                    // CMP
		is = with - was;
		flags(p, N | Z | V | C, signs(is, bytes) | carries(was, with, is, bytes));
		return;
	case 3: is = was & with; break;            // BIT
	case 4: is = was & ~with; break;           // BIC
	case 5: is = was | with; break;            // BIS
	default:                                   // ADD, SUB
		is = code & 0x8000 ? was - with : was + with;
		flags(p, N | Z | V | C, signs(is, false) | carries(was, with, is, false));
		put(p, b, place, is);
		return;
	}
	flags(p, N | Z | V, signs(is, bytes));
	if (!looks) {
		put(p, b, place, is);
	}
}

static void jump(struct ArcT11* p, const struct ArcT11Bus* b, unsigned code) {  // JMP, JSR
	bool const calls = code & 0x0800;
	if (!(code & 070)) {
		trap(p, b, TIMEOUT);                   // (to a register)
		return;
	}
	p->clock += jumps[code >> 3 & 7] + (calls ? 12 : 0);
	uint16_t const to = placeOf(p, b, code, false).at;
	if (calls) {
		uint16_t* const link = &p->r[code >> 6 & 7];
		push(p, b, *link);
		*link = p->r[PC];
	}
	p->r[PC] = to;
}

static void special(struct ArcT11* p, const struct ArcT11Bus* b, unsigned code) {  // 000000 to 000007
	switch (code) {
	case 0:                                    // HALT
		p->clock += 48;
		push(p, b, p->psw);
		push(p, b, p->r[PC]);
		p->r[PC] = (uint16_t) (p->start + 4), p->psw = PRIORITY;
		break;
	case 1: p->clock += 12, p->waits = 1; break;  // WAIT
	case 2: case 6:                            // RTI, RTT
		p->clock += code == 2 ? 24 : 33;
		p->r[PC] = pop(p, b);
		p->psw = pop(p, b) & 0xFF;
		break;
	case 3: trap(p, b, BREAKPOINT); break;
	case 4: trap(p, b, IOT); break;
	case 5:                                    // RESET
		p->clock += 110;
		if (b->reset) {
			b->reset();
		}
		break;
	default:                                   // MFPT: which PDP-11 it is
		p->clock += 12;
		p->r[0] = (uint16_t) ((p->r[0] & 0xFF00) | 4);
		break;
	}
}

static void one(struct ArcT11* p, const struct ArcT11Bus* b) {
	unsigned const code = next(p, b), group = code >> 12 & 7, high = code >> 6 & 0x1FF;
	uint16_t* const r = &p->r[code >> 6 & 7];
	struct Place place;
	if (group && group < 7) {
		pair(p, b, code);
	} else if (group) {
		if ((code >> 9) == 074) {              // XOR
			p->clock += from[0] + changed[code >> 3 & 7];
			unsigned const with = *r;
			place = placeOf(p, b, code, false);
			unsigned const is = get(p, b, place) ^ with;
			flags(p, N | Z | V, signs(is, false));
			put(p, b, place, is);
		} else if ((code >> 9) == 077) {       // SOB
			p->clock += 18;
			*r = (uint16_t) (*r - 1);
			p->r[PC] = (uint16_t) (p->r[PC] - (*r ? 2 * (code & 077) : 0));
		} else {
			trap(p, b, ILLEGAL);
		}
	} else if (!(code & 0x0800) && (code & 0x8700)) {
		branch(p, code);
	} else if ((code & 0xFE00) == 0x8800) {    // EMT, TRAP
		trap(p, b, code & 0x0100 ? TRAP : EMT);
	} else if (!(code & 0x8000) && high >= 040 && high < 050) {
		jump(p, b, code);                      // JSR
	} else if ((high >= 050 && high < 064) || code >> 6 == 067 || code >> 6 == 003) {
		single(p, b, code);
	} else if (code >> 6 == 01064) {           // MTPS
		p->clock += from[0] + 12 + looked[code >> 3 & 7];
		p->psw = (uint16_t) ((p->psw & ~0xEFu) | (get(p, b, placeOf(p, b, code, true)) & 0xEF));
	} else if (code >> 6 == 01067) {           // MFPS
		unsigned const is = p->psw & 0xFF;
		p->clock += from[0] + changed[code >> 3 & 7];
		flags(p, N | Z | V, signs(is, true));
		place = placeOf(p, b, code, true);
		if (place.way) {
			put(p, b, place, is);
		} else {
			p->r[place.r] = (uint16_t) (int8_t) is;
		}
	} else if (code >> 6 == 1) {
		jump(p, b, code);
	} else if (code >> 3 == 020) {             // RTS
		p->clock += 21;
		p->r[PC] = p->r[code & 7];
		p->r[code & 7] = pop(p, b);
	} else if (code >> 5 == 5) {               // the flags one by one: cleared or set
		p->clock += 18;
		flags(p, code & 15, code & 020 ? code & 15 : 0);
	} else if (code < 8) {
		special(p, b, code);
	} else {
		trap(p, b, ILLEGAL);
	}
}

// --- Running ---

static bool interrupted(struct ArcT11* p, const struct ArcT11Bus* b) {
	static const uint8_t priorities[16] = { 0, 4, 4, 4, 5, 5, 5, 5, 6, 6, 6, 6, 7, 7, 7, 7 };
	static const uint8_t vectors[16] = { 0, 070, 064, 060, 0134, 0130, 0124, 0120, 0114, 0110, 0104, 0100, 0154, 0150, 0144, 0140 };
	if (priorities[p->lines & 15] << 5 <= (p->psw & PRIORITY)) {
		return false;
	}
	uint8_t const given = b->acknowledge ? b->acknowledge(p->lines) : 0, vector = p->vectored ? given & 0xFC : vectors[p->lines & 15];
	uint16_t const to = readWord(b, vector), psw = readWord(b, vector + 2) & 0xFF;
	push(p, b, p->psw);
	push(p, b, p->r[PC]);
	p->r[PC] = to, p->psw = psw;
	p->clock += 114;
	p->waits = 0;
	return true;
}

void arcT11Run(struct ArcT11* p, const struct ArcT11Bus* b, int64_t until) {
	while (p->clock < until) {
		if (p->clock >= p->event) {
			b->event(p->clock);
		}
		if (!p->held && p->lines && interrupted(p, b)) {
			continue;
		}
		if (p->held || p->waits) {
			p->clock = p->event < until ? (p->event > p->clock ? p->event : p->clock + 1) : until;
			continue;
		}
		one(p, b);
	}
}

void arcT11Map(struct ArcT11Bus* b, uint16_t start, uint16_t end, const void* read, void* write) {
	for (unsigned page = start >> 8; page <= end >> 8; page++) {
		size_t const at = (page - (start >> 8)) << 8;
		b->read[page] = read ? (const uint8_t*) read + at : NULL;
		b->write[page] = write ? (uint8_t*) write + at : NULL;
	}
}

void arcT11Reset(struct ArcT11* p) {
	p->r[SP] = 0376, p->r[PC] = p->start;
	p->psw = PRIORITY;
	p->waits = 0;
}

void arcT11Power(struct ArcT11* p, uint16_t mode) {
	static uint16_t const starts[8] = { 0xC000, 0x8000, 0x4000, 0x2000, 0x1000, 0x0000, 0xF600, 0xF400 };
	memset(p, 0, sizeof(*p));
	p->event = INT64_MAX;
	p->start = starts[mode >> 13];
	arcT11Reset(p);
}

void arcT11Frame(struct ArcT11* p, int64_t cycles) {
	p->clock -= cycles;
	p->event -= p->event == INT64_MAX ? 0 : cycles;
}

void arcT11Loaded(struct ArcT11* p) {
	p->lines &= 15, p->psw &= 0xFF;
	p->vectored = p->vectored != 0, p->held = p->held != 0, p->waits = p->waits != 0;
	p->clock = p->clock < 0 || p->clock > 1000000 ? 0 : p->clock;
}

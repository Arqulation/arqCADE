/* Copyright (c) Alex Pasadyn, Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After Texas Instruments' user's guides of the TMS34010 and TMS34020 and MAME's cpu/tms34010 (BSD-3-Clause), whose cycles these are, and
 * whose way of drawing: a rectangle is all there at once, and its time passes afterwards. MAME leaves out the plane mask, the window mode
 * that gives up instead of cutting, and some of the 34020's instructions, and so does this. */

#include "cpu34010.h"

#include <stddef.h>
#include <string.h>

#define INLINE static inline __attribute__((always_inline))

// The status register: four flags, whether a drawing instruction was interrupted, whether interrupts are let through; the rest are the
// sizes of the two fields, five bits each, and whether they have signs
#define NEGATIVE 0x80000000u
#define CARRY    0x40000000u
#define ZERO     0x20000000u
#define OVER     0x10000000u
#define DRAWING  0x02000000u
#define ENABLED  0x00200000u
#define FLAGS    0xF0000000u
enum { AFTER_RESET = 0x10 };

// Its vectors, one of 32 bits for each trap down from the top
#define VECTOR(n) (0xFFFFFFE0u - ((uint32_t) (n) << 5))
enum { VECTOR_RESET = 0, VECTOR_INT1 = 1, VECTOR_INT2 = 2, VECTOR_NMI = 8, VECTOR_HOST = 9, VECTOR_LINE = 10, VECTOR_WINDOW = 11, VECTOR_ILLEGAL = 30 };

// The registers that instructions use without naming them: B14 to B0, and the stack pointer, which is in both files
enum { SP = 15, TEMP, PATTERN, INC2, INC1, COUNT, COLOR1, COLOR0, DYDX, WEND, WSTART, OFFSET, DPTCH, DADDR, SPTCH, SADDR };
enum { SOURCE, TARGET, MASK };

// The registers at C0000000 as a 34010 has them, and the 34020's further ones
enum { HESYNC, HEBLNK, HSBLNK, HTOTAL, VESYNC, VEBLNK, VSBLNK, VTOTAL, DPYCTL, DPYSTRT, DPYINT, CONTROL, HSTDATA, HSTADRL, HSTADRH, HSTCTLL,
	HSTCTLH, INTENB, INTPEND, CONVSP, CONVDP, PSIZE, PMASK, CONVMP = 24, CONTROL2, CONFIG, DPYTAP, HCOUNT, VCOUNT, DPYADR, REFCNT,
	DPYSTL, DPYSTH, DPYNXL, DPYNXH, DINCL, DINCH };
enum { SHIFTS = 0x0800, INVERTED = 0x0400, MASTER = 0x2000, SHOWN = 0x8000 };     // in DPYCTL
enum { CLEAR = 0x0020, RIGHT_FIRST = 0x0100, BOTTOM_FIRST = 0x0200 };            // in CONTROL
enum { HALT = 0x8000, NMI = 0x0100, NMI_SAVES_NOT = 0x0200, READ_STEPS = 0x1000, WRITE_STEPS = 0x0800 };  // in HSTCTLH
enum { TO_HOST = 0x80, FROM_HOST = 0x08 };                                       // in HSTCTLL
enum { INT1 = 0x0002, INT2 = 0x0004, HOST = 0x0200, LINE = 0x0400, WINDOW = 0x0800 };  // in INTPEND and INTENB

// Where a chip has a register: the 34020's have the picture's in another order
INLINE unsigned place(const struct Arc34010Bus* b, unsigned n) {
	static const uint8_t moved[8] = { 1, 3, 5, 7, 0, 2, 4, 6 };
	return !b->is34020 ? n : n < 8 ? moved[n] : n == HCOUNT ? VCOUNT : n == VCOUNT ? HCOUNT : n;
}
INLINE unsigned picture(const struct Arc34010* p, const struct Arc34010Bus* b, unsigned n) {
	return p->io[place(b, n)];
}

INLINE int xOf(uint32_t v) {
	return (int16_t) v;
}
INLINE int yOf(uint32_t v) {
	return (int16_t) (v >> 16);
}
INLINE uint32_t xy(int x, int y) {
	return (uint32_t) (x & 0xFFFF) | (uint32_t) (y & 0xFFFF) << 16;
}

INLINE void flag(struct Arc34010* p, uint32_t which, bool on) {
	p->st = (p->st & ~which) | (on ? which : 0);
}

// --- Its own registers ---

// The refresh counter, the monitor's place in its line and what interrupts wait are worked out as they are read.
static uint16_t registerRead(const struct Arc34010* p, const struct Arc34010Bus* b, unsigned n) {
	if (n == place(b, HCOUNT)) {
		int64_t const ticks = (int64_t) b->videoTicks, total = (int64_t) picture(p, b, HTOTAL) + 1, line = total * ticks;
		int64_t const left = p->due - (int64_t) arcTicks(b->clock, p->clock), in = ((line - left) % line + line) % line;
		int64_t const count = (2 * in * b->dots + ticks) / (2 * ticks) % (total * b->dots) / b->dots + picture(p, b, HEBLNK);
		return (uint16_t) (count > total ? count - total : count);
	} else if (n == REFCNT) {
		uint64_t const all = (uint64_t) (p->past + p->clock);
		unsigned const rate = p->io[CONFIG] >> 8 & 7;
		return b->is34020 ? (uint16_t) (rate && rate < 6 ? all / rate : p->io[n]) : (uint16_t) (all >> 4 & 0xFFFC);
	} else if (n == INTPEND && !b->is34020 && p->io[VCOUNT] + 1 == p->io[DPYINT]) {
		// A program that waits for the display interrupt here while it also has a handler for it would never see it: as MAME does, it can be
		// seen for the last 0.6 microseconds before it comes.
		int64_t const left = p->due - (int64_t) arcTicks(b->clock, p->clock);
		return left * 1666666 < (int64_t) b->clock->base ? p->io[n] | LINE : p->io[n];
	}
	return p->io[n];
}

static uint32_t pitchOf(uint16_t data, bool is34020) {  // the registers have 31 - log2 of it, the 34020's may have two that are added
	uint32_t const first = 1u << (~data & 31);
	return !is34020 ? first : !(data & 31) ? 0 : data & 0x1F00 ? first + (1u << (~(data >> 8) & 31)) : first;
}

static void registerWrite(struct Arc34010* p, const struct Arc34010Bus* b, unsigned n, uint16_t data, bool fromHost) {
	uint16_t const before = p->io[n];
	p->io[n] = data;
	switch (n) {
	case CONTROL: case CONTROL2:
		if (b->is34020) {
			p->io[CONTROL] = p->io[CONTROL2] = data;
		}
		break;
	case PSIZE:
		p->dot = data == 2 ? 1 : data == 4 ? 2 : data == 8 ? 3 : data == 16 ? 4 : data == 32 && b->is34020 ? 5 : 0;
		break;
	case CONVSP: case CONVDP:
		p->pitch[n - CONVSP] = pitchOf(data, b->is34020);
		break;
	case CONVMP:
		p->pitch[MASK] = pitchOf(data, b->is34020);
		break;
	case HSTCTLH:
		p->asks = 1;
		if (data & HALT && !fromHost) {
			arc34010Stop(p);
		}
		break;
	case HSTCTLL:  // each side can set the other's interrupt and clear its own, and has three bits for a message
		p->io[n] = fromHost ? (uint16_t) ((((before & 0xFFF8) | (data & 7)) & (data | ~TO_HOST)) | (data & FROM_HOST))
			: (uint16_t) ((((before & 0xFF8F) | (data & 0x70)) | (data & TO_HOST)) & (data | ~FROM_HOST));
		if ((before ^ p->io[n]) & TO_HOST && b->host) {
			b->host(p->io[n] & TO_HOST);
		}
		if ((before ^ p->io[n]) & FROM_HOST) {
			p->io[INTPEND] = p->io[n] & FROM_HOST ? p->io[INTPEND] | HOST : p->io[INTPEND] & ~HOST;
			p->asks = 1;
		}
		break;
	case INTENB:
		p->asks = 1;
		break;
	case INTPEND:  // only these two are the program's to clear
		p->io[n] = before & (data | ~(LINE | WINDOW));
		break;
	default:
		p->steady = data != before && (n == place(b, HEBLNK) || n == place(b, HSBLNK)) ? 0 : p->steady;
		break;
	}
}

// --- Memory ---

static uint16_t otherRead(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t at) {
	return at - 0xC0000000u < (b->is34020 ? 0x400 : 0x200) ? registerRead(p, b, at >> 4 & 63) : b->readOther ? b->readOther(at) : 0xFFFF;
}

static void otherWrite(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t at, uint16_t data) {
	if (at - 0xC0000000u < (b->is34020 ? 0x400 : 0x200)) {
		registerWrite(p, b, at >> 4 & 63, data, false);
	} else if (b->writeOther) {
		b->writeOther(at, data);
	}
}

INLINE uint16_t wordRead(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t at) {
	const uint16_t* const page = b->read[at >> ARC_34010_PAGE];
	return page ? page[at >> 4 & 0xFFF] : otherRead(p, b, at & ~15u);
}

INLINE void wordWrite(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t at, uint16_t data) {
	uint16_t* const page = b->write[at >> ARC_34010_PAGE];
	if (page) {
		page[at >> 4 & 0xFFF] = data;
	} else {
		otherWrite(p, b, at & ~15u, data);
	}
}

INLINE uint32_t fieldRead(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t at, unsigned size) {
	unsigned const first = at & 15;
	uint64_t all = wordRead(p, b, at);
	if (first + size > 16) {
		all |= (uint64_t) wordRead(p, b, at + 16) << 16;
	}
	if (first + size > 32) {
		all |= (uint64_t) wordRead(p, b, at + 32) << 32;
	}
	return (uint32_t) (all >> first) & 0xFFFFFFFFu >> (32 - size);
}

INLINE void fieldWrite(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t at, unsigned size, uint32_t data) {
	unsigned const first = at & 15;
	uint64_t mask = (uint64_t) (0xFFFFFFFFu >> (32 - size)) << first, value = (uint64_t) data << first;
	for (; mask; mask >>= 16, value >>= 16, at += 16) {
		uint16_t const part = (uint16_t) mask;
		wordWrite(p, b, at, (uint16_t) (part == 0xFFFF ? value : (wordRead(p, b, at) & ~part) | (value & part)));
	}
}

static uint32_t longRead(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t at) {
	return fieldRead(p, b, at, 32);
}

static void longWrite(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t at, uint32_t data) {
	fieldWrite(p, b, at, 32, data);
}

static void push(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t data) {
	p->r[SP] -= 32;
	longWrite(p, b, p->r[SP], data);
}

static uint32_t pop(struct Arc34010* p, const struct Arc34010Bus* b) {
	uint32_t const data = longRead(p, b, p->r[SP]);
	p->r[SP] += 32;
	return data;
}

INLINE uint16_t next(struct Arc34010* p, const struct Arc34010Bus* b) {
	uint16_t const word = wordRead(p, b, p->pc);
	p->pc += 16;
	return word;
}
INLINE uint32_t nextSigned(struct Arc34010* p, const struct Arc34010Bus* b) {
	return (uint32_t) (int32_t) (int16_t) next(p, b);
}
INLINE uint32_t nextLong(struct Arc34010* p, const struct Arc34010Bus* b) {
	uint32_t const low = next(p, b);
	return low | (uint32_t) next(p, b) << 16;
}

// The two fields whose sizes the program has set
INLINE unsigned sizeOf(const struct Arc34010* p, unsigned field) {
	unsigned const size = p->st >> (field ? 6 : 0) & 31;
	return size ? size : 32;
}

static uint32_t load(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t at, unsigned field) {
	unsigned const size = sizeOf(p, field), rest = 32 - size;
	uint32_t const v = fieldRead(p, b, at, size);
	return p->st >> (field ? 11 : 5) & 1 ? (uint32_t) ((int32_t) (v << rest) >> rest) : v;
}

static void store(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t at, unsigned field, uint32_t data) {
	fieldWrite(p, b, at, sizeOf(p, field), data);
}

static uint32_t byteLoad(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t at) {
	return (uint32_t) (int32_t) (int8_t) fieldRead(p, b, at, 8);
}

static void byteStore(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t at, uint32_t data) {
	fieldWrite(p, b, at, 8, data);
}

// --- Interrupts ---

static void enter(struct Arc34010* p, const struct Arc34010Bus* b, unsigned vector, bool saves) {
	if (saves) {
		push(p, b, p->pc);
		push(p, b, p->st);
	}
	p->st = AFTER_RESET;
	p->pc = longRead(p, b, VECTOR(vector)) & ~15u;
	p->clock += 16;
}

static void interrupt(struct Arc34010* p, const struct Arc34010Bus* b) {
	p->asks = 0;
	if (p->io[HSTCTLH] & NMI) {
		p->io[HSTCTLH] &= (uint16_t) ~NMI;
		enter(p, b, VECTOR_NMI, !(p->io[HSTCTLH] & NMI_SAVES_NOT));
		return;
	}
	unsigned const asked = p->io[INTPEND] & p->io[INTENB];
	if (!(p->st & ENABLED) || !(asked & (HOST | LINE | WINDOW | INT1 | INT2))) {
		return;
	} else if (!(asked & (HOST | LINE | WINDOW)) && b->acknowledge) {
		b->acknowledge(asked & INT1 ? ARC_34010_INT1 : ARC_34010_INT2);
	}
	enter(p, b, asked & HOST ? VECTOR_HOST : asked & LINE ? VECTOR_LINE : asked & WINDOW ? VECTOR_WINDOW : asked & INT1 ? VECTOR_INT1 : VECTOR_INT2, true);
}

void arc34010Irq(struct Arc34010* p, unsigned line, bool high) {
	uint16_t const bit = line == ARC_34010_INT1 ? INT1 : INT2;
	p->io[INTPEND] = (uint16_t) (high ? p->io[INTPEND] | bit : p->io[INTPEND] & ~bit);
	p->asks = 1;
}

static void statusSet(struct Arc34010* p, uint32_t to) {
	p->st = to, p->asks = 1;
}

// --- Dots ---

INLINE uint32_t pitchIs(const struct Arc34010* p, unsigned which) {  // 0 in the register of a 34020: it is no power of two
	return p->pitch[which] ? p->pitch[which] : p->r[which == SOURCE ? SPTCH : DPTCH];
}

INLINE uint32_t linear(const struct Arc34010* p, uint32_t v, unsigned which) {  // the address of an XY place
	return (uint32_t) yOf(v) * pitchIs(p, which) + ((uint32_t) xOf(v) << p->dot) + p->r[OFFSET];
}

// A new dot on an old one, both alone in the lowest bits; most has all bits of a dot. Up to 15 this can also be done to dots side by side.
INLINE uint32_t operate(unsigned how, uint32_t new, uint32_t old, uint32_t most) {
	switch (how) {
	case 1: return new & old;
	case 2: return new & ~old;
	case 3: return 0;
	case 4: return (new | ~old) & most;
	case 5: return ~(new ^ old) & most;
	case 6: return ~old & most;
	case 7: return ~(new | old) & most;
	case 8: return new | old;
	case 9: return old;
	case 10: return new ^ old;
	case 11: return ~new & old;
	case 12: return most;
	case 13: return (~new | old) & most;
	case 14: return ~(new & old) & most;
	case 15: return ~new & most;
	case 16: return (old + new) & most;
	case 17: return new > most - old ? most : old + new;
	case 18: return (old - new) & most;
	case 19: return old > new ? old - new : 0;
	case 20: return old > new ? old : new;
	case 21: return old > new ? new : old;
	default: return new;
	}
}

INLINE uint32_t mostOf(unsigned dot) {
	return 0xFFFFFFFFu >> (32 - (1u << dot));
}

// A row of the picture's memory into the chip's shift register, and back
static void rowIn(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t at) {
	if (b->rowRead) {
		b->rowRead(at, p->row);
	}
}

static void rowOut(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t at) {
	if (b->rowWrite) {
		b->rowWrite(at, p->row);
	}
}

static uint32_t dotRead(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t at) {
	if (p->io[DPYCTL] & SHIFTS) {
		rowIn(p, b, at);
		return p->row[0];
	}
	at &= ~((1u << p->dot) - 1);
	return p->dot == 5 ? longRead(p, b, at) : wordRead(p, b, at) >> (at & 15) & mostOf(p->dot);
}

static void dotWrite(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t at, uint32_t data) {
	if (p->io[DPYCTL] & SHIFTS) {
		rowOut(p, b, at);
		return;
	}
	unsigned const how = p->io[CONTROL] >> 10 & 31;
	uint32_t const most = mostOf(p->dot);
	at &= ~((1u << p->dot) - 1);
	uint32_t const old = how || p->dot < 4 ? (p->dot == 5 ? longRead(p, b, at) : wordRead(p, b, at)) : 0;
	uint32_t const to = operate(how, data & most, old >> (at & 15) & most, most);
	if (!to && p->io[CONTROL] & CLEAR) {
		return;
	} else if (p->dot == 5) {
		longWrite(p, b, at, to);
	} else {
		wordWrite(p, b, at, (uint16_t) ((old & ~(most << (at & 15))) | to << (at & 15)));
	}
}

// Whether the window keeps a dot from being drawn. In mode 1 none is: the program only wants to know.
static bool windowKeeps(struct Arc34010* p, uint32_t at) {
	unsigned const mode = p->io[CONTROL] >> 6 & 3;
	if (!mode) {
		return false;
	}
	int const x = xOf(at), y = yOf(at);
	bool const out = x < xOf(p->r[WSTART]) || x > xOf(p->r[WEND]) || y < yOf(p->r[WSTART]) || y > yOf(p->r[WEND]);
	flag(p, OVER, out);
	return out || mode == 1;
}

// A dot of a line for each time it runs: until the last it goes back to itself.
static void lineDraw(struct Arc34010* p, const struct Arc34010Bus* b, unsigned op) {
	uint32_t* const r = p->r;
	if (!(p->st & DRAWING)) {
		p->st |= DRAWING;
		r[TEMP] = op >> 7 & 1;
	}
	if ((int32_t) r[COUNT] <= 0) {
		p->st &= ~DRAWING;
		return;
	}
	r[COUNT]--;
	int const x = xOf(r[DADDR]), y = yOf(r[DADDR]), along = 2 * xOf(r[DYDX]), across = 2 * yOf(r[DYDX]);
	if ((p->io[CONTROL] >> 6 & 3) != 3
			|| (x >= xOf(r[WSTART]) && x <= xOf(r[WEND]) && y >= yOf(r[WSTART]) && y <= yOf(r[WEND]))) {
		dotWrite(p, b, linear(p, r[DADDR], TARGET), r[COLOR1]);
	}
	bool const both = (int32_t) r[SADDR] >= (int32_t) r[TEMP];
	uint32_t const step = r[both ? INC1 : INC2];
	r[SADDR] += (uint32_t) (both ? across - along : across);
	r[DADDR] = xy(x + xOf(step), y + yOf(step));
	p->clock += 2;
	p->pc -= 16;
}

// --- Rectangles ---

enum { COPY, BACK, SPREAD, FILL };
struct Area {
	uint32_t from, to;            // its first dots
	uint32_t fromStep, toStep;    // from row to row
	unsigned width, height;
	unsigned how;                 // the raster operation
	bool clear;                   // dots that come out as 0 leave what is there
	bool rows;                    // words stand for whole rows of video memory, which go through its shift registers
};
static const uint8_t operationTime[32] = { 2, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 6, 5, 5, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2 };

INLINE uint16_t areaRead(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t at, bool rows) {
	if (rows) {
		rowIn(p, b, at & ~15u);
		return p->row[0];
	}
	return wordRead(p, b, at);
}

INLINE void areaWrite(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t at, uint16_t data, bool rows) {
	if (rows) {
		rowOut(p, b, at & ~15u);
	} else {
		wordWrite(p, b, at, data);
	}
}

INLINE unsigned wordsOf(uint32_t at, unsigned bits) {  // that a row of so many bits has a part in
	return ((at & 15) + bits + 15) >> 4;
}

// A word of new dots on the word that is there, of which mask is drawn on
INLINE uint16_t merge(unsigned how, bool clear, unsigned size, uint16_t new, uint16_t old, uint16_t mask) {
	uint32_t const most = 0xFFFFu >> (16 - size);
	uint32_t all = 0;
	if (how < 16) {
		all = operate(how, new, old, 0xFFFF);
	} else {
		for (unsigned i = 0; i < 16; i += size) {
			all |= operate(how, new >> i & most, old >> i & most, most) << i;
		}
	}
	if (clear) {  // a bit for each dot that isn't 0, and all of its dot's from it
		uint32_t set = all;
		for (unsigned i = size >> 1; i; i >>= 1) {
			set |= set >> i;
		}
		mask &= (uint16_t) ((set & 0xFFFFu / most) * most);
	}
	return (uint16_t) ((old & ~mask) | (all & mask));
}

// A row from left to right; gives the words that it moved. A word is only written when the first dot of the next one has been read, which
// rectangles that overlap can tell.
INLINE unsigned copyRow(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t from, uint32_t to, unsigned width, unsigned size, unsigned how, bool clear) {
	bool const needs = how || clear;
	unsigned const bits = width * size, first = to & 15, words = wordsOf(to, bits), last = ((first + bits - 1) & 15) + 1;
	uint32_t source = (from & ~15u) + 16, at = to & ~15u;
	uint64_t window = (uint64_t) wordRead(p, b, from) << 32;  // the last two words of the source, from bit 16 on
	uint16_t made = 0;
	int bit = (int) (from & 15) - (int) first, got = 0;       // the source's bit for the word's first, and the last of its words that was read
	for (unsigned k = 0; k < words; k++, bit += 16, at += 16) {
		unsigned const begin = k ? 0 : first, end = k + 1 < words ? 16 : last;
		uint16_t const mask = (uint16_t) (0xFFFFu << begin & 0xFFFFu >> (16 - end));
		if (got < (bit + (int) (begin + size) - 1) >> 4) {
			window = window >> 16 | (uint64_t) wordRead(p, b, source) << 32, source += 16, got++;
		}
		uint16_t const old = needs || mask != 0xFFFF ? wordRead(p, b, at) : 0;
		if (k) {
			wordWrite(p, b, at - 16, made);
		}
		if (got < (bit + (int) end - 1) >> 4) {
			window = window >> 16 | (uint64_t) wordRead(p, b, source) << 32, source += 16, got++;
		}
		made = merge(how, clear, size, (uint16_t) (window >> (bit + 32 - 16 * got)), old, mask);
	}
	wordWrite(p, b, at - 16, made);
	return (unsigned) got + 1 + words + (needs ? words : first != 0) + (last != 16);
}

// The same for rows of video memory: here every word that is read or written moves a whole row, so that their order is all there is to it.
static unsigned copyShifts(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t from, uint32_t to, unsigned width, unsigned size, bool needs) {
	unsigned s = from & 15, t = to & 15, moves = 1;
	from &= ~15u, to &= ~15u;
	areaRead(p, b, from, true);
	if (needs || t) {
		areaRead(p, b, to, true), moves++;
	}
	for (; width; width--) {
		if (s + size > 16) {
			from += 16, s -= 16;
			areaRead(p, b, from, true), moves++;
		}
		s += size;
		if (needs && t + size > 16) {
			areaRead(p, b, to + 16, true), moves++;
		}
		t += size;
		if (t > 16) {
			areaWrite(p, b, to, 0, true), moves++;
			to += 16, t -= 16;
		}
	}
	if (t != 16) {
		areaRead(p, b, to, true), moves++;
	}
	areaWrite(p, b, to, 0, true);
	return moves + 1;
}

INLINE uint32_t copyArea(struct Arc34010* p, const struct Arc34010Bus* b, const struct Area* a, unsigned size, unsigned how, bool clear) {
	uint32_t moves = 0;
	for (unsigned y = 0; y < a->height; y++) {
		uint32_t const from = a->from + y * a->fromStep, to = a->to + y * a->toStep;
		moves += a->rows ? copyShifts(p, b, from, to, a->width, size, how || clear) : copyRow(p, b, from, to, a->width, size, how, clear);
	}
	return moves * 2 + a->width * a->height * (operationTime[how] - 2 + (clear ? 2 : 0));
}

// A row from right to left: from and to are where it ends.
INLINE uint32_t backArea(struct Arc34010* p, const struct Arc34010Bus* b, const struct Area* a, unsigned size, unsigned how, bool clear) {
	uint32_t const most = 0xFFFFu >> (16 - size);
	uint32_t time = 0;
	for (unsigned y = 0; y < a->height; y++) {
		uint32_t from = a->from + y * a->fromStep, to = a->to + y * a->toStep;
		unsigned const words = wordsOf(to - a->width * size, a->width * size);
		uint16_t source = areaRead(p, b, from - 1, a->rows);
		bool fresh = true;
		for (unsigned left = a->width; left;) {
			uint32_t const at = (to - 1) & ~15u;
			unsigned const end = to - at, dots = left < end / size ? left : end / size;
			uint16_t const mask = (uint16_t) (0xFFFFu << (end - dots * size) & 0xFFFFu >> (16 - end));
			uint16_t const old = how || clear || mask != 0xFFFF ? areaRead(p, b, at, a->rows) : 0;
			uint32_t new = 0;
			for (unsigned n = 0; n < dots; n++) {
				if (!(from & 15) && !fresh) {
					source = areaRead(p, b, from - 1, a->rows);
				}
				from -= size, to -= size, fresh = false;
				new |= (source >> (from & 15) & most) << (to & 15);
			}
			areaWrite(p, b, at, merge(how, clear, size, (uint16_t) new, old, mask), a->rows);
			left -= dots;
		}
		time += words * (operationTime[how] + (clear ? 2u : 0) + 2) + 2;
	}
	return time;
}

// One bit of the source for each dot chooses between two colors.
INLINE uint32_t spreadArea(struct Arc34010* p, const struct Arc34010Bus* b, const struct Area* a, unsigned size, unsigned how, bool clear) {
	uint32_t const most = 0xFFFFu >> (16 - size);
	uint16_t const on = (uint16_t) p->r[COLOR1], off = (uint16_t) p->r[COLOR0];
	unsigned const bits = a->width * size, usual = wordsOf(a->to, bits);
	for (unsigned y = 0; y < a->height; y++) {
		uint32_t from = a->from + y * a->fromStep, at = a->to + y * a->toStep;
		unsigned const first = at & 15, words = wordsOf(at, bits), last = ((first + bits - 1) & 15) + 1;
		uint16_t source = areaRead(p, b, from, a->rows);
		at &= ~15u;
		for (unsigned k = 0; k < words; k++, at += 16) {
			unsigned const begin = k ? 0 : first, end = k + 1 < words ? 16 : last;
			uint16_t const mask = (uint16_t) (0xFFFFu << begin & 0xFFFFu >> (16 - end));
			uint16_t const old = how || clear || mask != 0xFFFF ? areaRead(p, b, at, a->rows) : 0;
			uint32_t chosen = 0;
			for (unsigned i = begin; i < end; i += size) {
				chosen |= source >> (from++ & 15) & 1 ? most << i : 0;
				if (!(from & 15)) {  // (at once, before the target is written)
					source = areaRead(p, b, from, a->rows);
				}
			}
			areaWrite(p, b, at, merge(how, clear, size, (uint16_t) ((on & chosen) | (off & ~chosen)), old, mask), a->rows);
		}
	}
	return (usual * (operationTime[how] + (clear ? 2u : 0)) + usual * size / 16 * 2) * a->height + 2;
}

INLINE uint32_t fillArea(struct Arc34010* p, const struct Arc34010Bus* b, const struct Area* a, unsigned size, unsigned how, bool clear) {
	uint16_t const color = (uint16_t) p->r[COLOR1];
	unsigned const bits = a->width * size;
	uint32_t all = 0;
	for (unsigned y = 0; y < a->height; y++) {
		uint32_t at = a->to + y * a->toStep;
		unsigned const first = at & 15, words = wordsOf(at, bits), last = ((first + bits - 1) & 15) + 1;
		at &= ~15u;
		for (unsigned k = 0; k < words; k++, at += 16) {
			uint16_t const mask = (uint16_t) (0xFFFFu << (k ? 0 : first) & 0xFFFFu >> (k + 1 < words ? 0 : 16 - last));
			uint16_t const old = !(how || clear || mask != 0xFFFF) ? 0 : a->rows ? p->row[0] : wordRead(p, b, at);
			areaWrite(p, b, at, merge(how, clear, size, color, old, mask), a->rows);
		}
		all += words;
	}
	return all * (operationTime[how] + (clear ? 2u : 0)) + 2;
}

// Dots of 32 bits, which only a 34020 has, one by one
static uint32_t wideArea(struct Arc34010* p, const struct Arc34010Bus* b, const struct Area* a, unsigned kind) {
	uint32_t const step = kind == BACK ? 0u - 32 : 32;
	for (unsigned y = 0; y < a->height; y++) {
		uint32_t from = a->from + y * a->fromStep - (kind == BACK ? 32 : 0), to = a->to + y * a->toStep - (kind == BACK ? 32 : 0);
		for (unsigned x = 0; x < a->width; x++, to += step) {
			uint32_t const new = kind == FILL ? p->r[COLOR1] : kind != SPREAD ? longRead(p, b, from) : wordRead(p, b, from) >> (from & 15) & 1 ? p->r[COLOR1] : p->r[COLOR0];
			uint32_t const dot = operate(a->how, new, a->how ? longRead(p, b, to) : 0, 0xFFFFFFFF);
			from += kind == SPREAD ? 1 : step;
			if (dot || !a->clear) {
				longWrite(p, b, to, dot);
			}
		}
	}
	return (2 * a->width * (operationTime[a->how] + (a->clear ? 2u : 0) + 2) + 2) * a->height;
}

// Each of the four once for every size of dot and, of the operations, for the two that nearly all drawing uses
#define SIZES(what, how, clear) switch (p->dot) { \
	case 0: return what(p, b, a, 1, how, clear); \
	case 1: return what(p, b, a, 2, how, clear); \
	case 2: return what(p, b, a, 4, how, clear); \
	case 3: return what(p, b, a, 8, how, clear); \
	default: return what(p, b, a, 16, how, clear); \
	}
#define KIND(name, what) static uint32_t name(struct Arc34010* p, const struct Arc34010Bus* b, const struct Area* a) { \
	if (a->how) { SIZES(what, a->how, a->clear) } else if (a->clear) { SIZES(what, 0, true) } else { SIZES(what, 0, false) } \
}
KIND(copyDraw, copyArea)
KIND(backDraw, backArea)
KIND(spreadDraw, spreadArea)
KIND(fillDraw, fillArea)

// Cuts a rectangle at the window; gives the cycles that takes. step: the source's bits a dot.
static int32_t windowCut(struct Arc34010* p, uint32_t* from, unsigned step, uint32_t* to, int* width, int* height) {
	unsigned const mode = p->io[CONTROL] >> 6 & 3;
	if (!mode) {
		return 0;
	}
	int const x = xOf(*to), y = yOf(*to), right = x + *width - 1, bottom = y + *height - 1;
	int const x0 = xOf(p->r[WSTART]) > x ? xOf(p->r[WSTART]) : x, y0 = yOf(p->r[WSTART]) > y ? yOf(p->r[WSTART]) : y;
	int const x1 = xOf(p->r[WEND]) < right ? xOf(p->r[WEND]) : right, y1 = yOf(p->r[WEND]) < bottom ? yOf(p->r[WEND]) : bottom;
	bool const moved = x0 != x || y0 != y, smaller = x1 - x0 + 1 != *width || y1 - y0 + 1 != *height;
	*from += (uint32_t) (x0 - x) * step + (uint32_t) (y0 - y) * pitchIs(p, SOURCE);
	*to = xy(x0, y0), *width = x1 - x0 + 1, *height = y1 - y0 + 1;
	flag(p, OVER, mode == 1 || moved || x1 != right || y1 != bottom);
	return 3 + (smaller ? (moved ? 11 : 3) : moved ? 7 : 0);
}

// PIXBLT and FILL. The whole rectangle is drawn as the instruction starts; then it goes back to itself until its time is over, so that
// interrupts can come in between.
static void rectangle(struct Arc34010* p, const struct Arc34010Bus* b, unsigned op) {
	uint32_t* const r = p->r;
	bool const fills = (op & 0xC0) == 0xC0, spreads = (op & 0xC0) == 0x80, fromXy = (op & 0xC0) == 0x40, toXy = op & 0x20;
	if (!(p->st & DRAWING)) {
		unsigned const control = p->io[CONTROL], size = 1u << p->dot;
		bool const back = control & RIGHT_FIRST && !fills && !spreads, up = control & BOTTOM_FIRST && !fills && !spreads;
		uint32_t from = fromXy ? linear(p, r[SADDR], SOURCE) : r[SADDR], to = r[DADDR];
		int width = xOf(r[DYDX]), height = yOf(r[DYDX]);
		from &= back ? ~(size - 1) : ~0u;
		p->busy = fills || spreads ? 4 : fromXy ? 9 : 7;
		if (toXy) {
			p->busy += 2 + fromXy + windowCut(p, &from, spreads ? 1 : size, &to, &width, &height);
		}
		if (width <= 0 || height <= 0) {
			return;
		} else if (toXy && (control >> 6 & 3) == 1) {  // the program asked for what would be drawn
			flag(p, OVER, false);
			r[DADDR] = to, r[DYDX] = xy(width, height);
			p->io[INTPEND] |= WINDOW, p->asks = 1;
			return;
		}
		to = (toXy ? linear(p, to, TARGET) : to) & ~(size - 1);
		if (fromXy || toXy) {
			unsigned const across = back ? (unsigned) width * size : 0, down = up ? (unsigned) height - 1 : 0;
			from += across + down * pitchIs(p, SOURCE), to += across + down * pitchIs(p, TARGET);
		}
		struct Area const area = { from, to, up ? 0 - r[SPTCH] : r[SPTCH], up ? 0 - r[DPTCH] : r[DPTCH], (unsigned) width, (unsigned) height,
			control >> 10 & 31, control & CLEAR, p->io[DPYCTL] & SHIFTS };
		p->st |= DRAWING;
		p->busy += (int32_t) (p->dot == 5 ? wideArea(p, b, &area, fills ? FILL : spreads ? SPREAD : back ? BACK : COPY)
			: fills ? fillDraw(p, b, &area) : spreads ? spreadDraw(p, b, &area) : back ? backDraw(p, b, &area) : copyDraw(p, b, &area));
	}
	int64_t const left = p->until - p->clock;
	if (p->busy > left) {
		p->busy -= (int32_t) left;
		p->clock += left;
		p->pc -= 16;
		return;
	}
	p->clock += p->busy;
	p->st &= ~DRAWING;
	uint32_t const rows = (uint32_t) yOf(r[DYDX]);
	if (!fills) {
		r[SADDR] = fromXy ? xy(xOf(r[SADDR]), yOf(r[SADDR]) + yOf(r[DYDX])) : r[SADDR] + rows * r[SPTCH];
	}
	r[DADDR] = toXy ? xy(xOf(r[DADDR]), yOf(r[DADDR]) + yOf(r[DYDX])) : r[DADDR] + rows * r[DPTCH];
}

// --- Numbers ---

INLINE uint32_t signAndZero(uint32_t v) {
	return (v & NEGATIVE) | (v ? 0 : ZERO);
}

INLINE uint32_t sum(struct Arc34010* p, uint32_t a, uint32_t v, unsigned carry) {
	uint64_t const all = (uint64_t) a + v + carry;
	uint32_t const to = (uint32_t) all;
	p->st = (p->st & ~FLAGS) | signAndZero(to) | (all >> 32 ? CARRY : 0) | ((~(a ^ v) & (a ^ to)) >> 3 & OVER);
	return to;
}

INLINE uint32_t difference(struct Arc34010* p, uint32_t a, uint32_t v, unsigned borrow) {
	uint64_t const all = (uint64_t) a - v - borrow;
	uint32_t const to = (uint32_t) all;
	p->st = (p->st & ~FLAGS) | signAndZero(to) | (all >> 32 ? CARRY : 0) | (((a ^ v) & (a ^ to)) >> 3 & OVER);
	return to;
}

INLINE void zeroSet(struct Arc34010* p, uint32_t* d, uint32_t to) {  // logic only tells of zero
	*d = to;
	p->st = (p->st & ~ZERO) | (to ? 0 : ZERO);
}

INLINE void moved(struct Arc34010* p, uint32_t* d, uint32_t to) {
	*d = to;
	p->st = (p->st & ~(NEGATIVE | ZERO | OVER)) | signAndZero(to);
}

static void divide(struct Arc34010* p, unsigned op, uint32_t* d, uint32_t by, bool isSigned) {
	uint32_t* const low = op & 0x10 ? d - 1 : d + 1;  // an even register has the upper half of 64 bits, and the next the lower
	bool const wide = !(op & 1);
	p->clock += !isSigned ? 37 : wide ? 40 : 39;
	flag(p, isSigned ? NEGATIVE | ZERO | OVER : ZERO | OVER, false);
	if (!by) {
		p->st |= OVER;
	} else if (isSigned) {
		int64_t const all = wide ? (int64_t) ((uint64_t) *d << 32 | *low) : (int32_t) *d, over = (int32_t) by;
		if (over == -1 && all == INT64_MIN) {
			p->st |= OVER;
			return;
		}
		int64_t const to = all / over, rest = all % over;
		if (wide && to != (int32_t) to) {
			p->st |= OVER;
			return;
		} else if (wide) {
			*low = (uint32_t) rest;
		}
		*d = (uint32_t) to;
		p->st |= signAndZero(*d);
	} else {
		uint64_t const all = wide ? (uint64_t) *d << 32 | *low : *d, to = all / by;
		if (to >> 32) {
			p->st |= OVER;
			return;
		} else if (wide) {
			*low = (uint32_t) (all % by);
		}
		*d = (uint32_t) to;
		p->st |= *d ? 0 : ZERO;
	}
}

static void modulo(struct Arc34010* p, uint32_t* d, uint32_t by, bool isSigned) {
	p->clock += isSigned ? 40 : 35;
	flag(p, isSigned ? NEGATIVE | ZERO | OVER : ZERO | OVER, false);
	if (!by) {
		p->st |= OVER;
	} else if (isSigned) {
		*d = (uint32_t) ((int64_t) (int32_t) *d % (int32_t) by);
		p->st |= signAndZero(*d);
	} else {
		*d %= by;
		p->st |= *d ? 0 : ZERO;
	}
}

static void multiply(struct Arc34010* p, unsigned op, uint32_t* d, uint32_t by, bool isSigned) {  // by: as many of its bits as field 1 has
	unsigned const rest = 32 - sizeOf(p, 1);
	uint32_t* const low = op & 1 ? d : op & 0x10 ? d - 1 : d + 1;  // an odd register only gets the lower half
	uint64_t const all = isSigned ? (uint64_t) ((int64_t) ((int32_t) (by << rest) >> rest) * (int32_t) *d) : (uint64_t) (by << rest >> rest) * *d;
	p->clock += isSigned ? 20 : 21;
	flag(p, ZERO, !all);
	if (isSigned) {
		flag(p, NEGATIVE, all >> 63);
	}
	*d = (uint32_t) (all >> 32);
	*low = (uint32_t) all;
}

// Shifts by 0 to 31 bits
static void leftTo(struct Arc34010* p, uint32_t* d, unsigned by, bool isSigned) {  // SLA, SLL
	uint32_t const v = *d, to = v << by;
	uint32_t const lost = by ? 0xFFFFFFFFu << (31 - by) & ~NEGATIVE : 0;  // bits that have to be as the sign is
	p->clock += isSigned ? 3 : 1;
	*d = to;
	p->st = (p->st & ~(isSigned ? FLAGS : CARRY | ZERO)) | (by && v >> (32 - by) & 1 ? CARRY : 0) | (to ? 0 : ZERO);
	if (isSigned) {
		p->st |= (to & NEGATIVE) | ((v & NEGATIVE ? ~v : v) & lost ? OVER : 0);
	}
}

static void rightTo(struct Arc34010* p, uint32_t* d, unsigned by, bool isSigned) {  // SRA, SRL
	uint32_t const v = *d, to = isSigned ? (uint32_t) ((int32_t) v >> by) : v >> by;
	p->clock += 1;
	*d = to;
	p->st = (p->st & ~(CARRY | ZERO | (isSigned ? NEGATIVE : 0))) | (by && v >> (by - 1) & 1 ? CARRY : 0) | (to ? 0 : ZERO) | (isSigned ? to & NEGATIVE : 0);
}

static void rotate(struct Arc34010* p, uint32_t* d, unsigned by) {
	uint32_t const v = *d, to = by ? v << by | v >> (32 - by) : v;
	p->clock += 1;
	*d = to;
	p->st = (p->st & ~(CARRY | ZERO)) | (by && to & 1 ? CARRY : 0) | (to ? 0 : ZERO);
}

// --- Jumps ---

static bool holds(uint32_t st, unsigned condition) {
	bool const n = st & NEGATIVE, c = st & CARRY, z = st & ZERO, v = st & OVER;
	switch (condition) {
	case 0: return true;
	case 1: return !n && !z;
	case 2: return c || z;
	case 3: return !c && !z;
	case 4: return n != v;
	case 5: return n == v;
	case 6: return n != v || z;
	case 7: return n == v && !z;
	case 8: return c;
	case 9: return !c;
	case 10: return z;
	case 11: return !z;
	case 12: return v;
	case 13: return !v;
	case 14: return n;
	default: return !n;
	}
}

INLINE void jump(struct Arc34010* p, uint32_t to) {
	p->pc = to & ~15u;
}

static void jumpIf(struct Arc34010* p, const struct Arc34010Bus* b, unsigned op) {
	bool const taken = holds(p->st, op >> 8 & 15);
	if (!(op & 0xFF)) {  // the distance follows, in words
		uint32_t const by = nextSigned(p, b) << 4;
		p->pc += taken ? by : 0;
		p->clock += taken ? 3 : 2;
	} else if ((op & 0xFF) == 0x80) {  // the address follows
		uint32_t const to = nextLong(p, b);
		p->clock += taken ? 3 : 4;
		if (taken) {
			jump(p, to);
		}
	} else {
		p->pc += taken ? (uint32_t) (int32_t) (int8_t) op << 4 : 0;
		p->clock += taken ? 2 : 1;
	}
}

static void loop(struct Arc34010* p, const struct Arc34010Bus* b, uint32_t* d, bool counts) {
	uint32_t const by = nextSigned(p, b) << 4;
	bool const taken = counts && --*d;
	p->pc += taken ? by : 0;
	p->clock += taken ? 3 : 2;
}

static void illegal(struct Arc34010* p, const struct Arc34010Bus* b) {
	enter(p, b, VECTOR_ILLEGAL, true);
}

// --- The 34020's own ---

static void blockMove(struct Arc34010* p, const struct Arc34010Bus* b) {  // BLMOVE; it can be interrupted after each word
	uint32_t* const r = p->r;
	while (r[DYDX] >= 16 && p->clock < p->until) {
		fieldWrite(p, b, r[DADDR], 16, fieldRead(p, b, r[SADDR], 16));
		r[SADDR] += 16, r[DADDR] += 16, r[DYDX] -= 16;
		p->clock += 2;
	}
	if (r[DYDX] && r[DYDX] < 16 && p->clock < p->until) {
		fieldWrite(p, b, r[DADDR], r[DYDX], fieldRead(p, b, r[SADDR], r[DYDX]));
		r[SADDR] += r[DYDX], r[DADDR] += r[DYDX], r[DYDX] = 0;
		p->clock += 2;
	}
	p->pc -= r[DYDX] ? 16 : 0;
}

static void clip(struct Arc34010* p) {
	uint32_t* const r = p->r;
	int const x = xOf(r[DADDR]), y = yOf(r[DADDR]), width = xOf(r[DYDX]), height = yOf(r[DYDX]);
	int const left = xOf(r[WSTART]), top = yOf(r[WSTART]), right = xOf(r[WEND]), bottom = yOf(r[WEND]);
	p->clock += 3;
	if (left >= x + width && right <= x && top >= y + height && bottom <= y) {
		p->st |= ZERO | OVER;
		return;
	}
	bool const cut = left > x || right < x + width - 1 || top > y || bottom < y + height - 1;
	r[DADDR] = xy(left > x ? left : x, top > y ? top : y);
	r[DYDX] = xy(right < x + width - 1 ? right - x : width, bottom < y + height - 1 ? bottom - y : height);
	flag(p, ZERO, false);
	flag(p, OVER, cut);
}

static void repeatDot(struct Arc34010* p, uint32_t* d) {  // RPIX: fills a register with its lowest dot
	static const uint8_t time[6] = { 8, 7, 6, 5, 4, 2 };
	uint32_t v = *d & mostOf(p->dot);
	for (unsigned i = 1u << p->dot; i < 32; i <<= 1) {
		v |= v << i;
	}
	*d = v;
	p->clock += time[p->dot];
}

static void pitchTake(struct Arc34010* p) {  // SETCDP: whether the target's pitch is a power of two, or two of them
	uint32_t const pitch = p->r[DPTCH];
	int const ones = pitch & 1 ? 0 : __builtin_popcount(pitch);
	p->pitch[TARGET] = ones == 1 || ones == 2 ? pitch : 0;
	p->io[CONVDP] = ones == 1 ? (uint16_t) __builtin_clz(pitch) : ones == 2 ? (uint16_t) (__builtin_clz(pitch) << 8 | (31 - __builtin_ctz(pitch))) : 0;
	p->clock += ones == 1 ? 4 : ones == 2 ? 6 : 3;
}

// What the 34020 has where the 34010 has nothing; false for what is illegal here too. MAME's does nothing for those that no game has been
// seen to use, and so does this.
static bool newer(struct Arc34010* p, const struct Arc34010Bus* b, unsigned op, uint32_t* s, uint32_t* d) {
	bool const second = op & 0x10;
	if (op >= 0x3400 && op < 0x3800) {  // CMPK
		difference(p, *d, op >> 5 & 31 ? op >> 5 & 31 : 32, 0);
		p->clock += 1;
		return true;
	} else if (op >= 0x7A00 && op < 0x7C00) {  // RMO
		uint32_t const v = *s;
		zeroSet(p, d, v);
		*d = v ? (uint32_t) __builtin_ctz(v) : 0;
		p->clock += 1;
		return true;
	} else if ((op >= 0x7E00 && op < 0x8000) || (op >= 0xD800 && op < 0xD880) || (op >= 0xEA00 && op < 0xEC00)) {
		return true;
	}
	switch (op >> 5) {
	case 0x0040 >> 5: case 0x0080 >> 5: case 0x0600 >> 5: case 0x0800 >> 5: case 0x0860 >> 5: case 0x0A00 >> 5:
		return !second;
	case 0x00E0 >> 5:
		if (second) {
			blockMove(p, b);
		}
		return second;
	case 0x0240 >> 5: case 0x02E0 >> 5: case 0x0840 >> 5: case 0x0A20 >> 5: case 0x0A40 >> 5: case 0x0AA0 >> 5: case 0x0AC0 >> 5: case 0x0E00 >> 5:
	case 0x0EE0 >> 5:
		return second;
	case 0x0260 >> 5:
		if (second) {
			pitchTake(p);
		}
		return second;
	case 0x0280 >> 5:
		repeatDot(p, d);
		return true;
	case 0x02A0 >> 5: case 0x02C0 >> 5: case 0x0620 >> 5: case 0x0640 >> 5: case 0x0660 >> 5: case 0x0680 >> 5: case 0x06A0 >> 5: case 0x06C0 >> 5:
	case 0x06E0 >> 5: case 0x0820 >> 5: case 0x0A60 >> 5:
		return true;
	case 0x08E0 >> 5:
		if (second) {
			clip(p);
		}
		return second;
	case 0x0A80 >> 5:  // CVDXYL
		if (second) {
			int const ones = __builtin_popcount(p->r[DPTCH]);
			*d = (uint32_t) yOf(*d) * p->r[DPTCH] + ((uint32_t) xOf(*d) << p->dot) + p->r[OFFSET];
			p->clock += ones == 1 ? 2 : ones == 2 ? 3 : 14;
		}
		return true;
	case 0x0C00 >> 5: {  // ADDXYI
		uint32_t const v = nextLong(p, b);
		int const x = (int16_t) (xOf(*d) + xOf(v)), y = (int16_t) (yOf(*d) + yOf(v));
		*d = xy(x, y);
		p->st = (p->st & ~FLAGS) | (x ? 0 : NEGATIVE) | (y ? 0 : ZERO) | (y < 0 ? CARRY : 0) | (x < 0 ? OVER : 0);
		p->clock += 1;
		return true;
	}
	default:
		return false;
	}
}

// --- Instructions ---

// Those below 1000, by their upper eleven bits. Where an instruction has no register to choose, only the first file's code has it.
static void small(struct Arc34010* p, const struct Arc34010Bus* b, unsigned op, uint32_t* s, uint32_t* d) {
	bool const second = op & 0x10;
	uint32_t const st = p->st;
	switch (op >> 5) {
	case 0x0020 >> 5:  // REV
		*d = 8;
		p->clock += 1;
		return;
	case 0x0100 >> 5:  // EMU
		if (!second) {
			p->clock += 6;
			return;
		}
		break;
	case 0x0120 >> 5: {  // EXGPC
		uint32_t const to = *d;
		*d = p->pc;
		jump(p, to);
		p->clock += 2;
		return;
	}
	case 0x0140 >> 5:  // GETPC
		*d = p->pc;
		p->clock += 1;
		return;
	case 0x0160 >> 5:  // JUMP
		jump(p, *d);
		p->clock += 2;
		return;
	case 0x0180 >> 5:  // GETST
		*d = st;
		p->clock += 1;
		return;
	case 0x01A0 >> 5:  // PUTST
		statusSet(p, *d);
		p->clock += 3;
		return;
	case 0x01C0 >> 5:  // POPST
		if (!second) {
			statusSet(p, pop(p, b));
			p->clock += 8;
			return;
		}
		break;
	case 0x01E0 >> 5:  // PUSHST
		if (!second) {
			push(p, b, st);
			p->clock += 2;
			return;
		}
		break;
	case 0x0300 >> 5:  // NOP
		if (!second) {
			p->clock += 1;
			return;
		}
		break;
	case 0x0320 >> 5:  // CLRC
		if (!second) {
			p->st &= ~CARRY;
			p->clock += 1;
			return;
		}
		break;
	case 0x0340 >> 5:  // MOVB @from,@to
		if (!second) {
			uint32_t const from = nextLong(p, b), to = nextLong(p, b);
			byteStore(p, b, to, byteLoad(p, b, from));
			p->clock += 6;
			return;
		}
		break;
	case 0x0360 >> 5:  // DINT
		if (!second) {
			p->st &= ~ENABLED;
			p->clock += 3;
			return;
		}
		break;
	case 0x0380 >> 5: {  // ABS: the flags are the negative's
		uint32_t const v = 0 - *d;
		*d = (int32_t) v > 0 ? v : *d;
		p->st = (st & ~(NEGATIVE | ZERO | OVER)) | signAndZero(v) | (v == NEGATIVE ? OVER : 0);
		p->clock += 1;
		return;
	}
	case 0x03A0 >> 5:  // NEG
		*d = difference(p, 0, *d, 0);
		p->clock += 1;
		return;
	case 0x03C0 >> 5:  // NEGB
		*d = difference(p, 0, *d, st >> 30 & 1);
		p->clock += 1;
		return;
	case 0x03E0 >> 5:  // NOT
		zeroSet(p, d, ~*d);
		p->clock += 1;
		return;
	case 0x0500 >> 5: case 0x0700 >> 5: {  // SEXT
		unsigned const rest = 32 - sizeOf(p, op >> 9 & 1);
		*d = (uint32_t) ((int32_t) (*d << rest) >> rest);
		p->st = (st & ~(NEGATIVE | ZERO)) | signAndZero(*d);
		p->clock += 3;
		return;
	}
	case 0x0520 >> 5: case 0x0720 >> 5: {  // ZEXT
		unsigned const rest = 32 - sizeOf(p, op >> 9 & 1);
		zeroSet(p, d, *d << rest >> rest);
		p->clock += 1;
		return;
	}
	case 0x0540 >> 5: case 0x0560 >> 5:  // SETF
		p->st = (st & ~0x3Fu) | (op & 0x3F);
		p->clock += 1;
		return;
	case 0x0740 >> 5: case 0x0760 >> 5:
		p->st = (st & ~0xFC0u) | (op & 0x3F) << 6;
		p->clock += 2;
		return;
	case 0x0580 >> 5: case 0x0780 >> 5:  // MOVE Rs,@to
		store(p, b, nextLong(p, b), op >> 9 & 1, *d);
		p->clock += 3;
		return;
	case 0x05A0 >> 5: case 0x07A0 >> 5:  // MOVE @from,Rd
		moved(p, d, load(p, b, nextLong(p, b), op >> 9 & 1));
		p->clock += 5;
		return;
	case 0x05C0 >> 5: case 0x07C0 >> 5:  // MOVE @from,@to
		if (!second) {
			uint32_t const from = nextLong(p, b), to = nextLong(p, b);
			store(p, b, to, op >> 9 & 1, load(p, b, from, op >> 9 & 1));
			p->clock += 7;
			return;
		}
		break;
	case 0x05E0 >> 5:  // MOVB Rs,@to
		byteStore(p, b, nextLong(p, b), *d);
		p->clock += 1;
		return;
	case 0x07E0 >> 5:  // MOVB @from,Rd
		moved(p, d, byteLoad(p, b, nextLong(p, b)));
		p->clock += 5;
		return;
	case 0x0900 >> 5:  // TRAP
		enter(p, b, op & 31, op & 31);
		return;
	case 0x0920 >> 5:  // CALL
		push(p, b, p->pc);
		jump(p, *d);
		p->clock += 3;
		return;
	case 0x0940 >> 5:  // RETI
		if (!second) {
			uint32_t const to = pop(p, b);
			jump(p, pop(p, b));
			statusSet(p, to);
			p->clock += 11;
			return;
		}
		break;
	case 0x0960 >> 5:  // RETS
		jump(p, pop(p, b));
		p->r[SP] += (op & 31) << 4;
		p->clock += 7;
		return;
	case 0x0980 >> 5: {  // MMTM: the first register's bit is the highest
		unsigned list = next(p, b);
		p->clock += 2;
		if (b->is34020) {
			flag(p, NEGATIVE, !(*d & NEGATIVE));
		}
		for (unsigned n = 0; n < 16; n++, list <<= 1) {
			if (list & 0x8000) {
				*d -= 32;
				longWrite(p, b, *d, p->r[second ? 30 - n : n]);
				p->clock += 4;
			}
		}
		return;
	}
	case 0x09A0 >> 5: {  // MMFM: the last register's bit is the highest
		unsigned list = next(p, b);
		p->clock += 3;
		for (unsigned n = 16; n--; list <<= 1) {
			if (list & 0x8000) {
				p->r[second ? 30 - n : n] = longRead(p, b, *d);
				*d += 32;
				p->clock += 4;
			}
		}
		return;
	}
	case 0x09C0 >> 5:  // MOVI
		moved(p, d, nextSigned(p, b));
		p->clock += 2;
		return;
	case 0x09E0 >> 5:
		moved(p, d, nextLong(p, b));
		p->clock += 3;
		return;
	case 0x0B00 >> 5:  // ADDI
		*d = sum(p, *d, nextSigned(p, b), 0);
		p->clock += 2;
		return;
	case 0x0B20 >> 5:
		*d = sum(p, *d, nextLong(p, b), 0);
		p->clock += 3;
		return;
	case 0x0B40 >> 5:  // CMPI; it and SUBI have the number's bits inverted
		difference(p, *d, ~nextSigned(p, b), 0);
		p->clock += 2;
		return;
	case 0x0B60 >> 5:
		difference(p, *d, ~nextLong(p, b), 0);
		p->clock += 3;
		return;
	case 0x0B80 >> 5:  // ANDI: these too
		zeroSet(p, d, *d & ~nextLong(p, b));
		p->clock += 3;
		return;
	case 0x0BA0 >> 5:  // ORI
		zeroSet(p, d, *d | nextLong(p, b));
		p->clock += 3;
		return;
	case 0x0BC0 >> 5:  // XORI
		zeroSet(p, d, *d ^ nextLong(p, b));
		p->clock += 3;
		return;
	case 0x0BE0 >> 5:  // SUBI
		*d = difference(p, *d, ~nextSigned(p, b), 0);
		p->clock += 2;
		return;
	case 0x0D00 >> 5:
		*d = difference(p, *d, ~nextLong(p, b), 0);
		p->clock += 3;
		return;
	case 0x0D20 >> 5:  // CALLR
		if (second) {
			uint32_t const by = nextSigned(p, b) << 4;
			push(p, b, p->pc);
			p->pc += by;
			p->clock += 3;
			return;
		}
		break;
	case 0x0D40 >> 5:  // CALLA
		if (second) {
			uint32_t const to = nextLong(p, b);
			push(p, b, p->pc);
			jump(p, to);
			p->clock += 4;
			return;
		}
		break;
	case 0x0D60 >> 5:  // EINT
		if (!second) {
			statusSet(p, st | ENABLED);
			p->clock += 3;
			return;
		}
		break;
	case 0x0D80 >> 5:  // DSJ, DSJEQ, DSJNE
		loop(p, b, d, true);
		return;
	case 0x0DA0 >> 5:
		loop(p, b, d, st & ZERO);
		return;
	case 0x0DC0 >> 5:
		loop(p, b, d, !(st & ZERO));
		return;
	case 0x0DE0 >> 5:  // SETC
		if (!second) {
			p->st |= CARRY;
			p->clock += 1;
			return;
		}
		break;
	case 0x0F00 >> 5: case 0x0F20 >> 5: case 0x0F40 >> 5: case 0x0F60 >> 5: case 0x0F80 >> 5: case 0x0FA0 >> 5: case 0x0FC0 >> 5: case 0x0FE0 >> 5:
		if (!second) {
			rectangle(p, b, op);
			return;
		}
		break;
	default: {
		if (b->is34020 && newer(p, b, op, s, d)) {
			return;
		}
		unsigned const group = op >> 8;
		if (b->is34020 || group == 2 || group == 4 || group == 8 || group == 10 || group == 12 || group == 14) {
			illegal(p, b);
			return;
		}
		p->clock += 1;
		return;
	}
	}
	if (b->is34020) {
		illegal(p, b);
	} else {
		p->clock += 1;  // a code that Texas Instruments has kept for later
	}
}

INLINE void step(struct Arc34010* p, const struct Arc34010Bus* b) {
	unsigned const op = next(p, b), k = op >> 5 & 31, field = op >> 9 & 1;
	uint32_t* const d = &p->r[op & 0x10 ? 30 - (op & 15) : op & 15];
	uint32_t* const s = &p->r[op & 0x10 ? 30 - (k & 15) : k & 15];
	switch (op >> 9) {
	case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:
		small(p, b, op, s, d);
		break;
	case 0x08: case 0x09:  // ADDK
		*d = sum(p, *d, k ? k : 32, 0);
		p->clock += 1;
		break;
	case 0x0A: case 0x0B:  // SUBK
		*d = difference(p, *d, k ? k : 32, 0);
		p->clock += 1;
		break;
	case 0x0C: case 0x0D:  // MOVK
		*d = k ? k : 32;
		p->clock += 1;
		break;
	case 0x0E: case 0x0F:  // BTST; the number's bits are inverted
		flag(p, ZERO, !(*d >> (31 - k) & 1));
		p->clock += 1;
		break;
	case 0x10: case 0x11:
		leftTo(p, d, k, true);
		break;
	case 0x12: case 0x13:
		leftTo(p, d, k, false);
		break;
	case 0x14: case 0x15:  // to the right the number is negative
		rightTo(p, d, (0 - k) & 31, true);
		break;
	case 0x16: case 0x17:
		rightTo(p, d, (0 - k) & 31, false);
		break;
	case 0x18: case 0x19:
		rotate(p, d, k);
		break;
	case 0x1C: case 0x1D: case 0x1E: case 0x1F:  // DSJS
		if (--*d) {
			p->pc += op & 0x400 ? 0 - (k << 4) : k << 4;
			p->clock += 2;
		} else {
			p->clock += 3;
		}
		break;
	case 0x20:
		*d = sum(p, *d, *s, 0);
		p->clock += 1;
		break;
	case 0x21:
		*d = sum(p, *d, *s, p->st >> 30 & 1);
		p->clock += 1;
		break;
	case 0x22:
		*d = difference(p, *d, *s, 0);
		p->clock += 1;
		break;
	case 0x23:
		*d = difference(p, *d, *s, p->st >> 30 & 1);
		p->clock += 1;
		break;
	case 0x24:
		difference(p, *d, *s, 0);
		p->clock += 1;
		break;
	case 0x25:
		flag(p, ZERO, !(*d >> (*s & 31) & 1));
		p->clock += 2;
		break;
	case 0x26:  // MOVE Rs,Rd
		moved(p, d, *s);
		p->clock += 1;
		break;
	case 0x27:  // to the other file: the bit tells the source's
		moved(p, &p->r[op & 0x10 ? op & 15 : 30 - (op & 15)], *s);
		p->clock += 1;
		break;
	case 0x28:
		zeroSet(p, d, *d & *s);
		p->clock += 1;
		break;
	case 0x29:
		zeroSet(p, d, *d & ~*s);
		p->clock += 1;
		break;
	case 0x2A:
		zeroSet(p, d, *d | *s);
		p->clock += 1;
		break;
	case 0x2B:
		zeroSet(p, d, *d ^ *s);
		p->clock += 1;
		break;
	case 0x2C: case 0x2D:
		divide(p, op, d, *s, op >> 9 == 0x2C);
		break;
	case 0x2E: case 0x2F:
		multiply(p, op, d, *s, op >> 9 == 0x2E);
		break;
	case 0x30: case 0x31:
		leftTo(p, d, *s & 31, op >> 9 == 0x30);
		break;
	case 0x32: case 0x33:
		rightTo(p, d, (0 - *s) & 31, op >> 9 == 0x32);
		break;
	case 0x34:
		rotate(p, d, *s & 31);
		break;
	case 0x35: {  // LMO
		uint32_t const v = *s;
		zeroSet(p, d, v);
		*d = v ? (uint32_t) __builtin_clz(v) : 0;
		p->clock += 1;
		break;
	}
	case 0x36: case 0x37:
		modulo(p, d, *s, op >> 9 == 0x36);
		break;

	case 0x40: case 0x41:  // MOVE Rs,*Rd
		store(p, b, *d, field, *s);
		p->clock += 1;
		break;
	case 0x42: case 0x43:  // MOVE *Rs,Rd
		moved(p, d, load(p, b, *s, field));
		p->clock += 3;
		break;
	case 0x44: case 0x45:  // MOVE *Rs,*Rd
		store(p, b, *d, field, load(p, b, *s, field));
		p->clock += 3;
		break;
	case 0x46:  // MOVB Rs,*Rd
		byteStore(p, b, *d, *s);
		p->clock += 1;
		break;
	case 0x47:  // MOVB *Rs,Rd
		moved(p, d, byteLoad(p, b, *s));
		p->clock += 3;
		break;
	case 0x48: case 0x49:  // MOVE Rs,*Rd+
		store(p, b, *d, field, *s);
		*d += sizeOf(p, field);
		p->clock += 1;
		break;
	case 0x4A: case 0x4B: {  // MOVE *Rs+,Rd
		uint32_t const v = load(p, b, *s, field);
		*s += sizeOf(p, field);
		moved(p, d, v);
		p->clock += 3;
		break;
	}
	case 0x4C: case 0x4D: {  // MOVE *Rs+,*Rd+
		uint32_t const v = load(p, b, *s, field);
		*s += sizeOf(p, field);
		store(p, b, *d, field, v);
		*d += sizeOf(p, field);
		p->clock += 4;
		break;
	}
	case 0x4E:  // MOVB *Rs,*Rd
		byteStore(p, b, *d, byteLoad(p, b, *s));
		p->clock += 3;
		break;
	case 0x50: case 0x51:  // MOVE Rs,-*Rd
		*d -= sizeOf(p, field);
		store(p, b, *d, field, *s);
		p->clock += 2;
		break;
	case 0x52: case 0x53:  // MOVE -*Rs,Rd
		*s -= sizeOf(p, field);
		moved(p, d, load(p, b, *s, field));
		p->clock += 4;
		break;
	case 0x54: case 0x55: {  // MOVE -*Rs,-*Rd
		*s -= sizeOf(p, field);
		uint32_t const v = load(p, b, *s, field);
		*d -= sizeOf(p, field);
		store(p, b, *d, field, v);
		p->clock += 4;
		break;
	}
	case 0x56: {  // MOVB Rs,*Rd(offset)
		uint32_t const to = nextSigned(p, b);
		byteStore(p, b, *d + to, *s);
		p->clock += 3;
		break;
	}
	case 0x57: {  // MOVB *Rs(offset),Rd
		uint32_t const from = nextSigned(p, b);
		moved(p, d, byteLoad(p, b, *s + from));
		p->clock += 5;
		break;
	}
	case 0x58: case 0x59: {  // MOVE Rs,*Rd(offset)
		uint32_t const to = nextSigned(p, b);
		store(p, b, *d + to, field, *s);
		p->clock += 3;
		break;
	}
	case 0x5A: case 0x5B: {  // MOVE *Rs(offset),Rd
		uint32_t const from = nextSigned(p, b);
		moved(p, d, load(p, b, *s + from, field));
		p->clock += 5;
		break;
	}
	case 0x5C: case 0x5D: {  // MOVE *Rs(offset),*Rd(offset)
		uint32_t const from = nextSigned(p, b), to = nextSigned(p, b);
		store(p, b, *d + to, field, load(p, b, *s + from, field));
		p->clock += 5;
		break;
	}
	case 0x5E: {  // MOVB *Rs(offset),*Rd(offset)
		uint32_t const from = nextSigned(p, b), to = nextSigned(p, b);
		byteStore(p, b, *d + to, byteLoad(p, b, *s + from));
		p->clock += 5;
		break;
	}
	case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66: case 0x67:
		jumpIf(p, b, op);
		break;
	case 0x68: case 0x69: {  // MOVE *Rs(offset),*Rd+
		uint32_t const from = nextSigned(p, b);
		store(p, b, *d, field, load(p, b, *s + from, field));
		*d += sizeOf(p, field);
		p->clock += 5;
		break;
	}
	case 0x6A: case 0x6B:
		if ((op & 0x1E0) == 0x100) {  // EXGF
			unsigned const by = field ? 6 : 0;
			uint32_t const v = p->st >> by & 0x3F;
			p->st = (p->st & ~(0x3Fu << by)) | (*d & 0x3F) << by;
			*d = v;
			p->clock += 1;
		} else if (!(op & 0x1E0)) {  // MOVE @from,*Rd+
			store(p, b, *d, field, load(p, b, nextLong(p, b), field));
			*d += sizeOf(p, field);
			p->clock += 5;
		} else if (b->is34020) {
			illegal(p, b);
		} else {
			p->clock += 1;
		}
		break;
	case 0x6F:
		if ((op & 0x170) == 0x110) {
			lineDraw(p, b, op);
		} else if (b->is34020 || op < 0xDF00) {
			illegal(p, b);
		} else {
			p->clock += 1;
		}
		break;
	case 0x70: {  // ADDXY: X and Y by themselves
		int const x = (int16_t) (xOf(*d) + xOf(*s)), y = (int16_t) (yOf(*d) + yOf(*s));
		*d = xy(x, y);
		p->st = (p->st & ~FLAGS) | (x ? 0 : NEGATIVE) | (y ? 0 : ZERO) | (y < 0 ? CARRY : 0) | (x < 0 ? OVER : 0);
		p->clock += 1;
		break;
	}
	case 0x71: {  // SUBXY
		int const x = xOf(*d) - xOf(*s), y = yOf(*d) - yOf(*s);
		*d = xy(x, y);
		p->st = (p->st & ~FLAGS) | (x ? 0 : NEGATIVE) | (y ? 0 : ZERO) | (y < 0 ? CARRY : 0) | (x < 0 ? OVER : 0);
		p->clock += 1;
		break;
	}
	case 0x72: {  // CMPXY: the signs are those of what is left of 16 bits
		int const x = (int16_t) (xOf(*d) - xOf(*s)), y = (int16_t) (yOf(*d) - yOf(*s));
		p->st = (p->st & ~FLAGS) | (x ? 0 : NEGATIVE) | (y ? 0 : ZERO) | (y < 0 ? CARRY : 0) | (x < 0 ? OVER : 0);
		p->clock += 1;
		break;
	}
	case 0x73: {  // CPW: on which sides of the window a place is
		int const x = xOf(*s), y = yOf(*s);
		uint32_t const* const r = p->r;
		*d = (x < xOf(r[WSTART]) ? 0x20 : 0) | (x > xOf(r[WEND]) ? 0x40 : 0) | (y < yOf(r[WSTART]) ? 0x80 : 0) | (y > yOf(r[WEND]) ? 0x100 : 0);
		flag(p, OVER, *d);
		p->clock += 1;
		break;
	}
	case 0x74:  // CVXYL
		*d = linear(p, *s, TARGET);
		p->clock += 3;
		break;
	case 0x76:  // MOVX
		*d = (*d & 0xFFFF0000u) | (*s & 0xFFFF);
		p->clock += 1;
		break;
	case 0x77:  // MOVY
		*d = (*s & 0xFFFF0000u) | (*d & 0xFFFF);
		p->clock += 1;
		break;
	case 0x78:  // PIXT Rs,*Rd.XY
		if (!windowKeeps(p, *d)) {
			dotWrite(p, b, linear(p, *d, TARGET), *s);
		}
		p->clock += 4;
		break;
	case 0x79: {  // PIXT *Rs.XY,Rd
		uint32_t const v = dotRead(p, b, linear(p, *s, SOURCE));
		*d = v;
		flag(p, OVER, v);
		p->clock += 6;
		break;
	}
	case 0x7A:  // PIXT *Rs.XY,*Rd.XY
		if (!windowKeeps(p, *d)) {
			dotWrite(p, b, linear(p, *d, TARGET), dotRead(p, b, linear(p, *s, SOURCE)));
		}
		p->clock += 7;
		break;
	case 0x7B:  // DRAV
		if (!windowKeeps(p, *d)) {
			dotWrite(p, b, linear(p, *d, TARGET), p->r[COLOR1]);
		}
		*d = xy(xOf(*d) + xOf(*s), yOf(*d) + yOf(*s));
		p->clock += 4;
		break;
	case 0x7C:  // PIXT Rs,*Rd
		dotWrite(p, b, *d, *s);
		p->clock += 2;
		break;
	case 0x7D: {  // PIXT *Rs,Rd
		uint32_t const v = dotRead(p, b, *s);
		*d = v;
		flag(p, OVER, v);
		p->clock += 4;
		break;
	}
	case 0x7E:  // PIXT *Rs,*Rd
		dotWrite(p, b, *d, dotRead(p, b, *s));
		p->clock += 4;
		break;
	case 0x4F: case 0x5F: case 0x7F:
		illegal(p, b);
		break;
	default:
		if (b->is34020 && newer(p, b, op, s, d)) {
			break;
		} else if (b->is34020 || op >> 9 != 0x75) {
			illegal(p, b);
		} else {
			p->clock += 1;
		}
		break;
	}
}

// --- Running ---

static void start(struct Arc34010* p, const struct Arc34010Bus* b) {
	p->pc = longRead(p, b, VECTOR(VECTOR_RESET)) & ~15u;
}

void arc34010Run(struct Arc34010* p, const struct Arc34010Bus* b, int64_t until) {
	if (p->clock >= until) {
		return;
	}
	p->until = until;
	if (p->io[HSTCTLH] & HALT) {
		p->clock = until;
		return;
	} else if (p->waits) {
		p->waits = 0;
		start(p, b);
	}
	if (p->asks) {
		interrupt(p, b);
	}
	do {
		step(p, b);
		if (p->asks) {
			if (p->io[HSTCTLH] & HALT) {
				p->clock = p->clock < p->until ? p->until : p->clock;
				break;
			}
			interrupt(p, b);
		}
	} while (p->clock < p->until);
}

void arc34010Reset(struct Arc34010* p, const struct Arc34010Bus* b) {
	memset(p->r, 0, sizeof(p->r));
	memset(p->pitch, 0, sizeof(p->pitch));
	memset(p->io, 0, sizeof(p->io));
	memset(p->row, 0, sizeof(p->row));
	p->busy = 0, p->dot = 0, p->steady = 0, p->waits = b->halted;
	p->st = AFTER_RESET, p->asks = 1;
	arc34010Stop(p);
	if (b->halted) {
		p->io[HSTCTLH] = HALT;
	}
	start(p, b);
}

void arc34010Power(struct Arc34010* p, const struct Arc34010Bus* b) {
	memset(p, 0, sizeof(*p));
	arc34010Reset(p, b);
}

void arc34010Frame(struct Arc34010* p, int64_t cycles, int64_t ticks) {
	p->clock -= cycles, p->past += cycles, p->due -= ticks, p->until = 0;
}

void arc34010Loaded(struct Arc34010* p, const struct Arc34010Bus* b) {
	p->pc &= ~15u;
	p->dot = p->dot > (b->is34020 ? 5 : 4) ? 0 : p->dot;
	p->busy = p->busy < 0 ? 0 : p->busy;
	p->line &= 0xFFFF;
	p->asks = p->asks != 0, p->waits = p->waits != 0;
	p->until = 0;
}

void arc34010Map(struct Arc34010Bus* b, uint32_t start, uint32_t end, const void* read, void* write) {
	const uint16_t* from = read;
	uint16_t* to = write;
	for (uint32_t i = start >> ARC_34010_PAGE; i <= end >> ARC_34010_PAGE; i++) {
		b->read[i] = from, b->write[i] = to;
		from += from ? 1 << (ARC_34010_PAGE - 4) : 0, to += to ? 1 << (ARC_34010_PAGE - 4) : 0;
	}
}

// --- The other processor's side ---

static uint32_t hostAddress(const struct Arc34010* p) {
	return (uint32_t) p->io[HSTADRH] << 16 | p->io[HSTADRL];
}

static void hostStep(struct Arc34010* p, uint16_t when) {
	uint32_t const at = hostAddress(p) + (p->io[HSTCTLH] & when ? 16 : 0);
	p->io[HSTADRH] = (uint16_t) (at >> 16), p->io[HSTADRL] = (uint16_t) at;
}

uint16_t arc34010HostRead(struct Arc34010* p, const struct Arc34010Bus* b, unsigned n) {
	switch (n) {
	case ARC_34010_LOW: return p->io[HSTADRL];
	case ARC_34010_HIGH: return p->io[HSTADRH];
	case ARC_34010_DATA: {
		uint16_t const data = wordRead(p, b, hostAddress(p));
		hostStep(p, READ_STEPS);
		return data;
	}
	default: return (uint16_t) ((p->io[HSTCTLH] & 0xFF00) | (p->io[HSTCTLL] & 0xFF));
	}
}

void arc34010HostWrite(struct Arc34010* p, const struct Arc34010Bus* b, unsigned n, uint16_t data, uint16_t mask) {
	switch (n) {
	case ARC_34010_LOW:
		p->io[HSTADRL] = data;
		break;
	case ARC_34010_HIGH:
		p->io[HSTADRH] = data;
		break;
	case ARC_34010_DATA:
		wordWrite(p, b, hostAddress(p), data);
		hostStep(p, WRITE_STEPS);
		break;
	default:
		if (mask & 0xFF00) {
			registerWrite(p, b, HSTCTLH, data & 0xFF00, true);
		}
		if (mask & 0x00FF) {
			registerWrite(p, b, HSTCTLL, data & 0x00FF, true);
		}
		break;
	}
}

// --- The picture ---

void arc34010ScreenSet(struct Arc34010Screen* s, int64_t line, int dots, int left, int right, int lines, int top, int bottom) {
	s->line = line, s->dots = dots, s->lines = lines;
	s->left = left, s->right = right - 1, s->top = top, s->bottom = bottom - 1;
}

void arc34010ScreenLoaded(struct Arc34010Screen* s, const struct Arc34010Screen* usual) {
	if (s->line < 1 || s->line > 1 << 30 || s->dots < 1 || s->dots > 1 << 20 || s->lines < 1 || s->lines > 1 << 16 || s->bottom < 0 || s->bottom > s->lines
			|| s->top < 0 || s->top > s->bottom || s->left < 0 || s->left > s->right || s->right > s->dots) {
		*s = *usual;
	}
}

// When a line starts next, counted like now from the last blank's start, which is the line after the last that is seen
static int64_t lineTime(const struct Arc34010Screen* s, int line, int64_t now) {
	int64_t const at = (line + 2 * (int64_t) s->lines - (s->bottom + 1)) % s->lines * s->line, half = s->line / (2 * (int64_t) s->dots);
	int64_t const frame = s->line * s->lines, blank = now >= frame ? now : 0;  // (a picture that has become shorter than what has passed of it ends now)
	return blank + (at <= now - blank + half ? at + frame : at);
}

void arc34010LineLook(const struct Arc34010* p, const struct Arc34010Bus* b, struct Arc34010Line* line) {
	line->line = (int) picture(p, b, VCOUNT);
	line->left = (int) picture(p, b, HEBLNK) * b->dots, line->right = (int) picture(p, b, HSBLNK) * b->dots;
	line->top = (int) picture(p, b, VEBLNK), line->bottom = (int) picture(p, b, VSBLNK);
	line->on = p->io[DPYCTL] & SHOWN;
	if (b->is34020) {
		unsigned const part = p->io[DINCL] & 31;
		line->row = p->io[DPYNXH], line->column = p->io[DPYNXL] & 0xFFE0;
		line->repeat = part ? (uint16_t) ((p->io[DPYNXL] & 31) / part) : 0;
	} else {
		unsigned const at = p->io[DPYCTL] & INVERTED ? p->io[DPYADR] : p->io[DPYADR] ^ 0xFFFC;
		line->row = (uint16_t) (at >> 4), line->column = (uint16_t) ((at & 0x7C) << 4 | (p->io[DPYTAP] & 0x3FFF));
		line->repeat = (p->io[DPYSTRT] - p->io[DPYADR]) & 3;
	}
}

// The monitor follows what the registers say when a picture's last line has been counted. Games that close the picture like a curtain
// move the blank's sides: as in MAME, those alone only count when they have stayed for some pictures.
static void screenFollow(struct Arc34010* p, const struct Arc34010Bus* b, struct Arc34010Screen* s) {
	int const across = (int) picture(p, b, HTOTAL), down = (int) picture(p, b, VTOTAL);
	struct Arc34010Screen to;
	arc34010ScreenSet(&to, (int64_t) (across + 1) * b->videoTicks, (across + 1) * b->dots, (int) picture(p, b, HEBLNK) * b->dots,
		(int) picture(p, b, HSBLNK) * b->dots, down + 1, (int) picture(p, b, VEBLNK), (int) picture(p, b, VSBLNK));
	if (across && down && to.left < to.right && to.right <= to.dots && to.top < to.bottom && to.bottom <= to.lines) {
		if (to.dots != s->dots || to.lines != s->lines || to.top != s->top || to.bottom != s->bottom
				|| (p->steady > 2 && (to.left != s->left || to.right != s->right))) {
			*s = to;
		}
		p->steady++;
	}
}

void arc34010LineStart(struct Arc34010* p, const struct Arc34010Bus* b, struct Arc34010Screen* s, int64_t now) {
	bool const master = b->is34020 || p->io[DPYCTL] & MASTER;
	int const top = (int) picture(p, b, VEBLNK), bottom = (int) picture(p, b, VSBLNK);
	int last = (int) picture(p, b, VTOTAL), line = p->line;
	if (!master) {  // it follows another's picture
		last = last < s->lines - 1 ? last : s->lines - 1;
		line = (int) ((s->bottom + 1 + (now + s->line / (2 * (int64_t) s->dots)) / s->line) % s->lines);
	}
	p->io[place(b, VCOUNT)] = (uint16_t) line;
	if (p->io[DPYCTL] & SHOWN && line == p->io[DPYINT]) {
		p->io[INTPEND] |= LINE, p->asks = 1;
	}
	if (line == bottom && b->is34020) {
		p->io[DPYNXL] = p->io[DPYSTL] & 0xFFE0, p->io[DPYNXH] = p->io[DPYSTH];
	} else if (line == bottom) {
		p->io[DPYADR] = p->io[DPYSTRT];
	}
	if (line == last && master && b->draw) {
		screenFollow(p, b, s);
	}
	if (line >= s->top && line <= s->bottom && b->draw) {
		struct Arc34010Line look;
		arc34010LineLook(p, b, &look);
		b->draw(&look);
	}
	if (line >= top && line < bottom && b->is34020) {  // its increment has 5 bits for parts of a row
		uint32_t const by = (uint32_t) p->io[DINCH] << 16 | p->io[DINCL];
		uint32_t at = (uint32_t) p->io[DPYNXH] << 16 | p->io[DPYNXL];
		at = (at & ~31u) | ((at + by) & 31);
		at += at & 31 ? 0 : by & ~31u;
		p->io[DPYNXL] = (uint16_t) at, p->io[DPYNXH] = (uint16_t) (at >> 16);
	} else if (line >= top && line < bottom) {  // the two lowest bits count how often a row is still to be repeated
		unsigned const at = p->io[DPYADR];
		p->io[DPYADR] = (uint16_t) (at & 3 ? at - 1 : ((at - (p->io[DPYCTL] & 0x3FC)) & 0xFFFC) | (p->io[DPYSTRT] & 3));
	}
	p->line = line + 1 > last ? 0 : line + 1;
	p->due = lineTime(s, p->line, now);
}

int64_t arc34010Picture(struct Arc34010* p, const struct Arc34010Bus* b, struct Arc34010Screen* s, void (*runTo)(int64_t ticks)) {
	int64_t now = 0;
	while (p->due < s->line * s->lines) {
		now = p->due > now ? p->due : now;
		runTo(now);
		arc34010LineStart(p, b, s, now);
	}
	now = s->line * s->lines > now ? s->line * s->lines : now;
	runTo(now);
	return now;
}

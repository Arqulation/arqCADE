/* Copyright (c) Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME 0.289's devices/cpu/tms57002/tms57002.cpp, tms57kdec.cpp and tmsinstr.lst (BSD-3-Clause); see LICENSES/BSD-3-Clause-MAME.txt. */

#include "tms57002.h"

#include <string.h>

enum {  // st0
	INCS = 0x000001, WORD = 0x004000, SEL = 0x008000, SIZE = 0x030000, SIZE_256K = 0x010000, SIZE_1M = 0x020000,
	ST0_RESET = 0x003FEF,
	// st1
	AOV = 0x000001, SFAI = 0x000002, SFAO = 0x000004, AOVM = 0x000008, MOVM = 0x000020, MOV = 0x000040,
	SFMA = 7, SFMO = 11, RND = 15, CRM = 18,  // (where these begin)
	DBP = 0x100000,
	ST1_RESET = AOV | SFAI | SFAO | AOVM | MOVM | MOV | 3 << SFMA | 3 << SFMO | 7 << RND | 3 << CRM | DBP
};
enum {  // sti
	PLOAD = 0x01, CLOAD = 0x02, IDLE = 0x04, READS = 0x08, WRITES = 0x10, BRANCH = 0x20, HOST = 0x40, UPDATE = 0x80,
	VALUE = 0x100,                           // the next bytes of a coefficient's change are its value
	LOADS = 0x600, LOADS_ST0 = 0x000, LOADS_ST1 = 0x200, LOADS_PROGRAM = 0x400
};
#define TOP INT64_C(0x00007FFFFFFFFFFF)
#define BOTTOM (-TOP - 1)
#define SIGN INT64_C(0x8000000000000)

static inline int64_t left(int64_t value, unsigned by) {
	return (int64_t) ((uint64_t) value << by);
}

// --- The other processor's side ---

void tms57002Power(struct Tms57002* p) {
	memset(p, 0, sizeof(*p));
	p->sti = IDLE;
}

static void reset(struct Tms57002* p) {
	p->sti = (p->sti & (PLOAD | CLOAD | VALUE)) | LOADS_ST0 | IDLE;
	p->pc = p->ca = p->hostAt = p->id = p->ba0 = p->ba1 = p->updateAt = p->repeats = p->repeatsNext = p->updateHead = p->updateTail = 0;
	p->st0 &= ~(uint32_t) ST0_RESET;
	p->st1 &= ~(uint32_t) ST1_RESET;
	p->xba = p->xoa = 0;
}

void tms57002Hold(struct Tms57002* p, bool held) {
	if (held && !p->held) {
		reset(p);
	}
	p->held = held;
}

void tms57002Pload(struct Tms57002* p, bool high) {
	if (!high && !(p->sti & PLOAD)) {
		p->hostAt = p->pc = p->ca = 0;
		p->sti = (p->sti & ~(uint32_t) LOADS) | LOADS_ST0;
	}
	p->sti = high ? p->sti & ~(uint32_t) PLOAD : p->sti | PLOAD;
}

void tms57002Cload(struct Tms57002* p, bool high) {
	if (!high && !(p->sti & CLOAD)) {
		p->hostAt = 0;
	}
	p->sti = high ? p->sti & ~(uint32_t) CLOAD : p->sti | CLOAD;
}

static uint32_t word(const struct Tms57002* p) {
	return (uint32_t) p->host[0] << 24 | (uint32_t) p->host[1] << 16 | (uint32_t) p->host[2] << 8 | p->host[3];
}

void tms57002Write(struct Tms57002* p, uint8_t data) {
	switch (p->sti & (PLOAD | CLOAD)) {
	case 0:
		p->hostAt = 0;
		p->sti &= ~(uint32_t) VALUE;
		break;
	case PLOAD:
		p->host[p->hostAt++ & 3] = data;
		if (p->hostAt >= 3) {
			uint32_t const value = word(p) >> 8;
			p->hostAt = 0;
			if ((p->sti & LOADS) == LOADS_ST0) {
				p->st0 = value;
				p->sti = (p->sti & ~(uint32_t) LOADS) | LOADS_ST1;
			} else if ((p->sti & LOADS) == LOADS_ST1) {
				p->st1 = value;
				p->sti = (p->sti & ~(uint32_t) LOADS) | LOADS_PROGRAM;
			} else {
				p->program[p->pc++] = value;
			}
		}
		break;
	case CLOAD:
		if (!(p->sti & VALUE)) {
			p->updateAt = data;
			p->hostAt = 0;
			p->sti |= VALUE;
			break;
		}
		p->host[p->hostAt++ & 3] = data;
		if (p->hostAt >= 4) {
			p->sti &= ~(uint32_t) VALUE;
			p->updates[p->updateHead] = word(p);
			p->updateHead = (p->updateHead + 1) % TMS57002_UPDATES;
			p->hostAt = 1;
		}
		break;
	default:
		p->host[p->hostAt++ & 3] = data;
		if (p->hostAt >= 4) {
			p->hostAt = 0;
			p->c[p->ca++] = word(p);
		}
		break;
	}
}

uint8_t tms57002Read(struct Tms57002* p) {
	if (!(p->sti & HOST)) {
		return 0xFF;
	}
	uint8_t const data = p->host[p->hostAt & 3];
	p->hostAt = (p->hostAt + 1) & 3;
	if (!p->hostAt) {
		p->sti &= ~(uint32_t) HOST;
	}
	return data;
}

bool tms57002Dready(const struct Tms57002* p) {
	return !(p->sti & HOST);
}

bool tms57002Pc0(const struct Tms57002* p) {
	return p->pc != 0;
}

bool tms57002Empty(const struct Tms57002* p) {
	return p->updateHead == p->updateTail;
}

// --- The memory outside ---

static void memoryStart(struct Tms57002* p, uint32_t offset, uint32_t what) {
	p->xoa = offset;
	uint32_t const mask = (p->st0 & SIZE) == SIZE_256K ? 0x3FFFF : (p->st0 & SIZE) == SIZE_1M ? 0xFFFFF : (p->st0 & SIZE) ? 0 : 0xFFFF;
	p->xAddress = ((p->xoa + p->xba) << ((p->st0 & WORD ? 2 : 1) + !(p->st0 & SEL))) & mask;
	p->sti |= what;
}

static void memoryStep(struct Tms57002* p, uint8_t* memory, uint32_t size) {  // a byte, or four bits, with each instruction
	bool const isByte = p->st0 & SEL, isWord = p->st0 & WORD;
	uint32_t const at = p->xAddress;
	unsigned const shift = isByte ? 16 - ((at & (isWord ? 3 : 1)) << 3) : 20 - ((at & (isWord ? 7 : 3)) << 2);
	uint32_t const mask = isByte ? 0xFF : 0xF;
	uint8_t* m = &memory[at & (size - 1)];
	bool const isLast = (shift & 31) == (isWord ? 0 : 8);
	if (p->sti & READS) {
		p->xrdNext = (p->xrdNext & ~(mask << (shift & 31))) | (*m & mask) << (shift & 31);
		if (isLast) {
			p->xrdNext &= isWord ? 0xFFFFFFFF : 0xFFFF00;
			p->xrd = p->xrdNext;
		}
	} else {
		*m = (uint8_t) (p->xwr >> (shift & 31) & mask);
	}
	if (isLast) {
		p->sti &= ~(uint32_t) (p->sti & READS ? READS : WRITES);
	}
	p->xAddress = isLast ? 0 : at + 1;
}

// --- The instructions ---

struct Step {       // one of them, while it runs
	uint32_t opcode;
	bool nextC, nextD;  // ca and id go on after it
};

static unsigned atC(struct Tms57002* p, struct Step* s) {
	if (s->opcode & 0x400) {
		if (s->opcode & 0x100) {
			return s->opcode & 0xFF;
		}
		s->nextC |= s->opcode >> 7 & 1;
	} else {
		s->nextC |= s->opcode >> 9 & 1;
	}
	return p->ca;
}

static uint32_t* atD(struct Tms57002* p, struct Step* s) {
	unsigned at = p->id;
	if (!(s->opcode & 0x400)) {
		if (s->opcode & 0x100) {
			at = s->opcode & 0xFF;
		} else {
			s->nextD |= s->opcode >> 7 & 1;
		}
	} else {
		s->nextD |= s->opcode >> 9 & 1;
	}
	return p->st1 & DBP ? &p->d1[(at + p->ba1) & 0x1F] : &p->d0[(at + p->ba0) & 0xFF];
}

static uint32_t getC(struct Tms57002* p, struct Step* s) {
	unsigned const at = atC(p, s);
	if (p->updateHead != p->updateTail && p->updateAt == at) {
		p->sti |= UPDATE;
	}
	if (p->sti & UPDATE) {  // the change is made as the program comes to the coefficient, and those after it follow
		p->c[at] = p->updates[p->updateTail];
		p->updateTail = (p->updateTail + 1) % TMS57002_UPDATES;
		if (p->updateHead == p->updateTail) {
			p->sti &= ~(uint32_t) UPDATE;
		}
		return p->c[at];
	}
	unsigned const half = p->st1 >> CRM & 3;
	return half == 1 ? p->c[at] & 0xFFFF0000 : half == 2 ? p->c[at] << 16 : p->c[at];
}

static inline uint32_t getD(struct Tms57002* p, struct Step* s) {
	return *atD(p, s) << 8;
}

static inline uint32_t halved(const struct Tms57002* p, uint32_t d) {
	return p->st1 & SFAI ? (uint32_t) ((int32_t) d >> 1) : d;
}

static inline uint32_t getA(const struct Tms57002* p) {
	return p->st1 & SFAO ? p->aacc << 7 : p->aacc;
}

static void setA(struct Tms57002* p, int64_t r) {
	if (r < INT32_MIN || r > INT32_MAX) {
		p->st1 |= AOV;
		if (p->st1 & AOVM) {
			r = r < 0 ? INT32_MIN : INT32_MAX;
		}
	}
	p->aacc = (uint32_t) r;
}

static inline bool isOver(int64_t m, unsigned bits) {  // the bits from there to the 52nd aren't all the same
	int64_t const mask = (INT64_C(1) << 52) - (INT64_C(1) << bits);
	return (m & mask) && (m & mask) != mask;
}

static int64_t limited(struct Tms57002* p, int64_t m, bool over) {
	if (over) {
		p->st1 |= MOV;
		if (p->st1 & MOVM) {
			return m & SIGN ? BOTTOM : TOP;
		}
	}
	return m;
}

static int64_t getM(struct Tms57002* p) {  // the sum as it goes out: shifted, rounded, and limited
	static uint8_t const kept[8] = { 0, 32, 24, 30, 16 };
	unsigned const shift = p->st1 >> SFMO & 3, bits = kept[p->st1 >> RND & 7];
	int64_t m = p->maccRead;
	bool over = shift < 3 && isOver(m, 47 - 2 * shift);
	m = shift < 3 ? left(m, 2 * shift) : m >> 8;
	if (bits) {
		m = (int64_t) ((uint64_t) m + (UINT64_C(1) << (47 - bits))) & -(INT64_C(1) << (48 - bits));
	}
	over |= isOver(m, 47);
	return limited(p, m, over);
}

static int64_t getMPlain(struct Tms57002* p) {
	unsigned const shift = p->st1 >> SFMO & 3;
	return limited(p, p->maccRead, shift < 3 && isOver(p->maccRead, 47 - 2 * shift));
}

static inline int64_t sum(const struct Tms57002* p) {
	unsigned const shift = p->st1 >> SFMA & 3;
	return shift < 3 ? left(p->macc, 2 * shift) : p->macc >> 16;
}

static inline int64_t product(struct Tms57002* p, uint32_t c, int64_t by, unsigned shift) {
	p->creg = c;
	return (int64_t) (int32_t) c * by >> shift;
}

static inline int64_t signed24(uint32_t d) {
	return (int32_t) (d << 8) >> 8;
}

static inline int64_t add(int64_t a, int64_t b) {
	return (int64_t) ((uint64_t) a + (uint64_t) b);
}

static void moveBefore(struct Tms57002* p, struct Step* s) {
	unsigned const op = s->opcode >> 11 & 0x7F;
	switch (op) {
	case 0x01: p->c[atC(p, s)] = getA(p); break;                                       // sacc
	case 0x02: *atD(p, s) = getA(p) >> 8; break;                                       // sacd
	case 0x03: *atD(p, s) = (uint32_t) (getM(p) >> 24) & 0xFFFFFF; break;              // smhd
	case 0x05: p->c[atC(p, s)] = (uint32_t) (getM(p) >> 16); break;                    // smhc
	case 0x06: *atD(p, s) = (uint32_t) (getMPlain(p) >> 24) & 0xFFFF00; break;         // slmh
	case 0x07: *atD(p, s) = (uint32_t) (getMPlain(p) >> 8) & 0xFFFFFF; break;          // slml
	case 0x08: p->ca = (uint8_t) (getA(p) >> 24); break;                               // lcaa
	case 0x09: p->id = (uint8_t) (getA(p) >> 24); break;                               // lira
	case 0x0F: *atD(p, s) = p->xrd; break;                                             // srbd
	case 0x10: case 0x11: case 0x12: case 0x13: *atD(p, s) = p->in[op & 3]; break;     // dis
	case 0x20: case 0x21: case 0x22: case 0x23: p->out[op & 3] = (uint32_t) (getM(p) >> 24) & 0xFFFFFF; break;  // domh
	case 0x31:                                                                         // lpc
		if (p->sti & HOST) {
			atC(p, s);
		} else {
			uint32_t const c = getC(p, s);
			for (unsigned i = 0; i < 4; i++) {
				p->host[i] = (uint8_t) (c >> (24 - 8 * i));
			}
			p->hostAt = 0;
			p->sti |= HOST;
		}
		break;
	case 0x38: p->st1 &= ~(uint32_t) AOV; break;                                       // raov
	default: break;  // (0e refreshes the memory outside; those left, which no program here has, aren't known well enough)
	}
}

static void calculate(struct Tms57002* p, struct Step* s) {
	uint32_t c, d;
	switch (s->opcode >> 18) {
	case 0x01:  // abs
		p->aacc = getA(p);
		if ((int32_t) p->aacc < 0) {
			p->aacc = 0 - p->aacc;
			p->st1 |= (int32_t) p->aacc < 0 ? AOV : 0;
		}
		break;
	case 0x02: setA(p, -(int64_t) (int32_t) getA(p)); break;  // neg
	case 0x03: setA(p, (int64_t) (int32_t) getD(p, s) + (int32_t) getA(p)); break;  // add
	case 0x04: setA(p, (int64_t) (int32_t) getC(p, s) + (int32_t) getA(p)); break;
	case 0x05: d = halved(p, getD(p, s)); setA(p, (int32_t) d + (getM(p) >> 16)); break;
	case 0x06: c = getC(p, s); setA(p, (int32_t) c + (getM(p) >> 16)); break;
	case 0x07: d = getD(p, s); setA(p, (int64_t) (int32_t) d + (int32_t) getC(p, s)); break;
	case 0x09: setA(p, (int64_t) (int32_t) getD(p, s) - (int32_t) getA(p)); break;  // sub
	case 0x0A: setA(p, (int64_t) (int32_t) getC(p, s) - (int32_t) getA(p)); break;
	case 0x0B: d = halved(p, getD(p, s)); setA(p, (int32_t) d - (getM(p) >> 16)); break;
	case 0x0C: c = getC(p, s); setA(p, (int32_t) c - (getM(p) >> 16)); break;
	case 0x0D: d = getD(p, s); setA(p, (int64_t) (int32_t) d - (int32_t) getC(p, s)); break;
	case 0x10: p->aacc = 0; break;  // zacc
	case 0x11: p->aacc = halved(p, getD(p, s)); break;  // lacd
	case 0x12: p->aacc = getC(p, s); break;  // lacc
	case 0x13: p->aacc = ~p->aacc; break;  // cmpl
	case 0x14: p->aacc &= halved(p, getD(p, s)); break;  // and
	case 0x15: p->aacc &= getC(p, s); break;
	case 0x16: d = halved(p, getD(p, s)); p->aacc = getC(p, s) & d; break;
	case 0x17: p->aacc |= halved(p, getD(p, s)); break;  // or
	case 0x18: p->aacc |= getC(p, s); break;
	case 0x19: d = halved(p, getD(p, s)); p->aacc = getC(p, s) | d; break;
	case 0x1A: p->aacc ^= halved(p, getD(p, s)); break;  // xor
	case 0x1B: p->aacc ^= getC(p, s); break;
	case 0x1C: d = halved(p, getD(p, s)); p->aacc = getC(p, s) ^ d; break;
	case 0x21: d = *atD(p, s); p->macc = product(p, getC(p, s), signed24(d), 7); break;  // mpy
	case 0x22: p->macc = product(p, getC(p, s), (int32_t) getA(p), 15); break;
	case 0x23: p->macc = product(p, p->creg, signed24(*atD(p, s)), 7); break;
	case 0x24: d = *atD(p, s); p->macc = add(sum(p), product(p, getC(p, s), signed24(d), 7)); break;  // mac
	case 0x25: d = *atD(p, s); p->macc = add(sum(p), product(p, getA(p), signed24(d), 7)); break;
	case 0x26: p->macc = add(sum(p), product(p, getC(p, s), (int32_t) getA(p), 15)); break;
	case 0x28: c = getC(p, s); p->macc = product(p, c, *atD(p, s), 7); break;  // mpyu
	case 0x29: d = *atD(p, s); p->macc = add(sum(p), product(p, getC(p, s), d, 7)); break;  // macu
	case 0x2A: d = *atD(p, s); p->macc = add(sum(p), product(p, getA(p), d, 7)); break;
	case 0x2E: p->macc = add(sum(p), product(p, getC(p, s), (int32_t) getA(p), 14)); break;  // macs
	case 0x30: p->maccWrite = p->macc = 0; break;  // zmac
	case 0x31: p->maccWrite = p->macc = left((int32_t) getD(p, s), 16); break;  // lmhd
	case 0x32: p->maccWrite = p->macc = (p->macc & ~INT64_C(0xFFFFFF)) | *atD(p, s); break;  // lmld
	case 0x33: p->maccWrite = p->macc = left((int32_t) getC(p, s), 16); break;  // lmhc
	case 0x34: p->macc = (p->macc & SIGN) | (left(p->macc, 1) & (SIGN - 1)); break;  // sfml
	case 0x35: p->macc = (p->macc & SIGN) | (p->macc >> 1 & (SIGN - 1)); break;  // sfmr
	case 0x38:  // wre
		d = *atD(p, s);
		if (p->sti & (READS | WRITES)) {
			atC(p, s);
		} else {
			p->xwr = d;
			memoryStart(p, getC(p, s), WRITES);
		}
		break;
	case 0x39:  // rde
		if (p->sti & (READS | WRITES)) {
			atC(p, s);
		} else {
			memoryStart(p, getC(p, s), READS);
		}
		break;
	default: break;
	}
}

static void setModes(struct Tms57002* p, unsigned at, uint32_t width, uint32_t value) {
	p->st1 = (p->st1 & ~(width << at)) | value << at;
}

static void modesAfter(struct Tms57002* p, unsigned op) {
	switch (op) {
	case 0x3A: p->st1 &= ~(uint32_t) MOV; break;
	case 0x3C: p->st1 &= ~(uint32_t) AOVM; break;
	case 0x3D: p->st1 |= AOVM; break;
	case 0x40: p->st1 &= ~(uint32_t) MOVM; break;
	case 0x41: p->st1 |= MOVM; break;
	case 0x44: p->st1 &= ~(uint32_t) DBP; break;
	case 0x45: p->st1 |= DBP; break;
	case 0x48: case 0x49: case 0x4A: case 0x4B: setModes(p, CRM, 3, op & 3); break;
	case 0x50: p->st1 &= ~(uint32_t) SFAO; break;
	case 0x51: p->st1 |= SFAO; break;
	case 0x54: p->st1 &= ~(uint32_t) SFAI; break;
	case 0x55: p->st1 |= SFAI; break;
	case 0x58: case 0x59: case 0x5A: case 0x5B: setModes(p, SFMA, 3, op & 3); break;
	case 0x60: case 0x61: case 0x62: case 0x63: setModes(p, SFMO, 3, op & 3); break;
	case 0x68: case 0x69: case 0x6A: case 0x6B: case 0x6C: case 0x6D: case 0x6E: case 0x6F: setModes(p, RND, 7, op & 7); break;
	default: break;
	}
}

static void control(struct Tms57002* p, uint32_t opcode) {
	uint8_t const to = (uint8_t) opcode;
	bool goes = false;
	switch (opcode >> 11 & 0x7F) {
	case 0x08: p->sti |= IDLE; break;
	case 0x10: p->repeatsNext = to; break;
	case 0x18: p->ca = to; break;
	case 0x20: p->id = to; break;
	case 0x40: p->ca = (int32_t) p->aacc >= 0 ? to : p->ca; break;
	case 0x48: goes = true; break;
	case 0x50: goes = (int32_t) p->aacc > 0; break;
	case 0x58: goes = (int32_t) p->aacc < 0; break;
	case 0x60: goes = p->aacc != 0; break;
	case 0x78:
		goes = p->st1 & AOV;
		p->st1 &= ~(uint32_t) AOV;
		break;
	default: break;
	}
	if (goes) {
		p->pc = to;
		p->sti |= BRANCH;
	}
}

static void run(struct Tms57002* p, uint8_t* memory, uint32_t size, unsigned steps) {
	for (; steps && !(p->sti & (IDLE | PLOAD)); steps--) {
		struct Step s = { .opcode = p->program[p->pc] };
		if (p->sti & (READS | WRITES)) {
			memoryStep(p, memory, size);
		}
		p->maccRead = p->maccWrite;
		p->maccWrite = p->macc;
		if ((s.opcode & 0xFC0000) == 0xFC0000) {
			control(p, s.opcode);
		} else {
			moveBefore(p, &s);
			calculate(p, &s);
			modesAfter(p, s.opcode >> 11 & 0x7F);
			p->ca = (uint8_t) (p->ca + s.nextC);
			p->id = (uint8_t) (p->id + s.nextD);
		}
		if (p->repeats) {
			p->repeats--;
		} else if (p->sti & BRANCH) {
			p->sti &= ~(uint32_t) BRANCH;
		} else {
			p->pc++;
		}
		if (p->repeatsNext) {
			p->repeats = p->repeatsNext;
			p->repeatsNext = 0;
		}
	}
}

void tms57002Sample(struct Tms57002* p, uint8_t* memory, uint32_t size, unsigned steps, const int32_t in[4], int32_t out[4]) {
	for (unsigned i = 0; i < 4; i++) {
		out[i] = (int32_t) (p->out[i] << 8) >> 8;
		p->in[i] = (uint32_t) in[i] & 0xFFFFFF;
	}
	if (p->held || (p->sti & PLOAD)) {
		return;
	}
	p->pc = p->ca = p->id = 0;
	if (!(p->st0 & INCS)) {
		p->ba0--;
		p->ba1++;
	}
	p->xba = (p->xba - 1) & 0x7FFFF;
	p->st1 &= ~(uint32_t) (AOV | MOV);
	p->sti &= ~(uint32_t) IDLE;
	run(p, memory, size, steps);
}

void tms57002Loaded(struct Tms57002* p) {
	p->updateHead %= TMS57002_UPDATES;
	p->updateTail %= TMS57002_UPDATES;
	p->hostAt &= 3;
	p->held = p->held != 0;
}

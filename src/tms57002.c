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

static bool isNew = true;  // a program may have changed since it was last worked out ahead (planned())

static inline int64_t left(int64_t value, unsigned by) {
	return (int64_t) ((uint64_t) value << by);
}

// --- The other processor's side ---

void tms57002Power(struct Tms57002* p) {
	memset(p, 0, sizeof(*p));
	p->sti = IDLE;
	isNew = true;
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
				isNew = true;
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

static uint32_t memoryMask(uint32_t st0) {
	return (st0 & SIZE) == SIZE_256K ? 0x3FFFF : (st0 & SIZE) == SIZE_1M ? 0xFFFFF : (st0 & SIZE) ? 0 : 0xFFFF;
}

static unsigned memoryUp(uint32_t st0) {
	return (st0 & WORD ? 2 : 1) + !(st0 & SEL);
}

static void memoryStart(struct Tms57002* p, uint32_t offset, uint32_t what) {
	p->xoa = offset;
	p->xAddress = ((p->xoa + p->xba) << memoryUp(p->st0)) & memoryMask(p->st0);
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

// --- The same, worked out ahead ---

// A program runs from its start for each sample, and as long as it neither jumps nor repeats, where each instruction finds its coefficient and its
// word, the modes it has, and when the memory outside is done are always the same. So they are worked out once, as a list of what is left to do; what
// the list can't hold, run() goes on with from there. The last instruction is always left to run(), which then leaves everything as it would have.

enum Kind {
	DONE, SMHD, SMHC, SLMH, SLML, SRBD, DIS, DOMH,
	MPY, MAC, MPYU, MACU, ZMAC, LMHD, LMHC, WRE, RDE, SFML, SFMR,
	MAC_MAC, MPY_MAC, MAC_SMHD  // (two in one: the second stays in the list)
};
struct Planned {
	uint8_t kind, c, d;
	uint8_t bank;     // the word's: 0 for d0, 1 for d1
	uint8_t up, down; // the sum's shifts, or the product's
	uint8_t half;     // the coefficient's part
	uint8_t which;    // the sum going out: how it is shifted and rounded (bits 0-4), whether it is limited, and whether it is as the last instruction found it; or the port
};
enum { OUT_SAVED = 0x80, OUT_LIMITED = 0x40, MODES = 0xFFFFFF & ~(AOV | MOV), PLANNED = 256 * 4 + 1 };

static struct Plan {     // the last program's: not part of the state
	const struct Tms57002* of;
	uint32_t st0, st1, program[256];
	unsigned steps, count;      // the instructions it has
	uint32_t st1After;
	uint8_t ca, id;
	bool isSaved;
	unsigned up;                // how a place in the memory outside becomes an address
	uint32_t mask;
	struct Planned list[PLANNED];
} plan;

static unsigned memorySteps(uint32_t st0) {
	return (st0 & WORD ? 3 : 2) << !(st0 & SEL);
}

static void planMake(const struct Tms57002* p, unsigned steps) {
	static uint8_t const sumUp[4] = { 0, 2, 4, 0 }, sumDown[4] = { 0, 0, 0, 16 };
	struct Tms57002 at = { .st1 = p->st1 & MODES };  // only ca, id and the modes are used
	struct Planned* to = plan.list;
	unsigned count = 0, busy = 0;
	bool isSaved = true;
	struct Planned reading = { .kind = DONE };  // what the memory gives when it is done
	struct { struct Planned* to; unsigned count; uint32_t st1; uint8_t ca, id; bool isSaved; } sure = { to, 0, at.st1, 0, 0, true };
	for (; count + 1 < steps && count < 255; count++) {
		if (!busy) {  // (never stop while the memory is at work)
			sure.to = to, sure.count = count, sure.st1 = at.st1, sure.ca = at.ca, sure.id = at.id, sure.isSaved = isSaved;
		}
		uint32_t const opcode = p->program[count];
		unsigned const move = opcode >> 11 & 0x7F, calculation = opcode >> 18;
		if (busy && !--busy && reading.kind != DONE) {
			*to++ = reading;
			reading.kind = DONE;
		}
		if (calculation == 0x3F) {
			if (move == 0x18) {
				at.ca = (uint8_t) opcode;
			} else if (move == 0x20) {
				at.id = (uint8_t) opcode;
			} else {
				break;
			}
			isSaved = false;
			continue;
		}
		struct Step s = { .opcode = opcode };
		struct Planned one = { .bank = at.st1 & DBP ? 1 : 0, .half = at.st1 >> CRM & 3 };
		struct Step unused = s;
		one.c = (uint8_t) atC(&at, &unused);
		one.d = !(opcode & 0x400) && (opcode & 0x100) ? (uint8_t) opcode : at.id;
		struct Planned before = one, then = one;
		before.which = (uint8_t) ((at.st1 >> SFMO & 3) << 3 | (at.st1 >> RND & 7) | (isSaved ? OUT_SAVED : 0) | (at.st1 & MOVM ? OUT_LIMITED : 0));
		switch (move) {
		case 0x03: before.kind = SMHD; atD(&at, &s); break;
		case 0x05:
			if (busy) {
				goto end;
			}
			before.kind = SMHC; atC(&at, &s);
			break;
		case 0x06: before.kind = SLMH; atD(&at, &s); break;
		case 0x07: before.kind = SLML; atD(&at, &s); break;
		case 0x0F: before.kind = SRBD; atD(&at, &s); break;
		case 0x10: case 0x11: case 0x12: case 0x13: before.kind = DIS; before.which = move & 3; atD(&at, &s); break;
		case 0x20: case 0x21: case 0x22: case 0x23: before.kind = DOMH; before.d = move & 3; break;
		case 0x01: case 0x02: case 0x08: case 0x09: case 0x31: case 0x38: case 0x3A: goto end;
		default: break;
		}
		unsigned const sumAt = at.st1 >> SFMA & 3;
		bool isNext = false;  // the sum from before it is what the next one sends out
		then.up = sumUp[sumAt], then.down = sumDown[sumAt];
		switch (calculation) {
		case 0x00: break;
		case 0x21: then.kind = MPY; isNext = true; break;
		case 0x24: then.kind = MAC; isNext = true; break;
		case 0x28: then.kind = MPYU; isNext = true; break;
		case 0x29: then.kind = MACU; isNext = true; break;
		case 0x30: then.kind = ZMAC; break;
		case 0x31: then.kind = LMHD; atD(&at, &s); break;
		case 0x33: then.kind = LMHC; atC(&at, &s); break;
		case 0x34: then.kind = SFML; isNext = true; break;
		case 0x35: then.kind = SFMR; isNext = true; break;
		case 0x38: atD(&at, &s); then.kind = WRE; break;
		case 0x39: then.kind = RDE; break;
		default: goto end;
		}
		if (isNext && then.kind != SFML && then.kind != SFMR) {
			atD(&at, &s), atC(&at, &s);
		}
		if (calculation == 0x38 || calculation == 0x39) {
			atC(&at, &s);
			if (busy) {
				then.kind = DONE;
			} else {
				// Nobody sees the memory or the address in between, so that a write is made at once, and a read when it is done. (Its
				// coefficient must still be there then.)
				busy = memorySteps(p->st0);
				if (calculation == 0x39) {
					reading = then;
					then.kind = DONE;
				}
			}
		}
		if (before.kind != DONE) {
			*to++ = before;
		}
		if (then.kind != DONE) {
			*to++ = then;
		}
		isSaved = isNext;
		modesAfter(&at, move);
		at.ca = (uint8_t) (at.ca + s.nextC);
		at.id = (uint8_t) (at.id + s.nextD);
	}
end:
	if (!busy && (count + 1 >= steps || count >= 255)) {
		sure.to = to, sure.count = count, sure.st1 = at.st1, sure.ca = at.ca, sure.id = at.id, sure.isSaved = isSaved;
	}
	sure.to->kind = DONE;
	for (struct Planned* o = plan.list; o->kind != DONE; o++) {
		unsigned const next = o[1].kind;
		unsigned const both = o->kind == MPY && next == MAC ? MPY_MAC : o->kind == MAC && next == MAC ? MAC_MAC : o->kind == MAC && next == SMHD ? MAC_SMHD : DONE;
		if (both != DONE) {
			o->kind = (uint8_t) both;
			o++;
		}
	}
	plan.up = memoryUp(p->st0), plan.mask = memoryMask(p->st0);
	plan.count = sure.count, plan.st1After = sure.st1, plan.ca = sure.ca, plan.id = sure.id, plan.isSaved = sure.isSaved;
	plan.st0 = p->st0, plan.st1 = p->st1 & MODES, plan.steps = steps;
	memcpy(plan.program, p->program, sizeof(plan.program));
}

static inline uint32_t coefficient(const struct Tms57002* p, const struct Planned* o) {
	uint32_t const c = p->c[o->c];
	return o->half == 1 ? c & 0xFFFF0000 : o->half == 2 ? c << 16 : c;
}

static inline uint32_t* wordAt(struct Tms57002* p, const struct Planned* o) {
	return o->bank ? &p->d1[(o->d + p->ba1) & 0x1F] : &p->d0[(o->d + p->ba0) & 0xFF];
}

static inline int64_t goingOut(struct Tms57002* p, const struct Planned* o, int64_t macc, int64_t saved, bool isPlain) {  // getM()'s and getMPlain()'s
	static struct { int64_t over, add, mask; uint8_t up, down; } const ways[32] = {
#define WAY(SHIFT, BITS) { (SHIFT) < 3 ? (INT64_C(1) << 52) - (INT64_C(1) << (47 - 2 * ((SHIFT) & 3))) : 0, (BITS) ? INT64_C(1) << (47 - (BITS)) : 0, \
	(BITS) ? -(INT64_C(1) << (48 - (BITS))) : -1, (SHIFT) < 3 ? 2 * (SHIFT) : 0, (SHIFT) < 3 ? 0 : 8 }
#define WAYS(SHIFT) WAY(SHIFT, 0), WAY(SHIFT, 32), WAY(SHIFT, 24), WAY(SHIFT, 30), WAY(SHIFT, 16), WAY(SHIFT, 0), WAY(SHIFT, 0), WAY(SHIFT, 0)
		WAYS(0), WAYS(1), WAYS(2), WAYS(3)
#undef WAYS
#undef WAY
	};
	int64_t m = o->which & OUT_SAVED ? saved : macc;
	unsigned const way = o->which & 31;
	int64_t const high = m & ways[way].over;
	bool over = high && high != ways[way].over;
	if (!isPlain) {
		m = (int64_t) ((uint64_t) (left(m, ways[way].up) >> ways[way].down) + (uint64_t) ways[way].add) & ways[way].mask;
		over |= isOver(m, 47);
	}
	if (over) {
		p->st1 |= MOV;
		if (o->which & OUT_LIMITED) {
			return m & SIGN ? BOTTOM : TOP;
		}
	}
	return m;
}

static inline int64_t productOf(const struct Tms57002* p, const struct Planned* o, uint32_t* creg, uint32_t word) {
	*creg = coefficient(p, o);
	return (int64_t) (int32_t) *creg * signed24(word) >> 7;
}

static inline int64_t sumOf(const struct Planned* o, int64_t macc) {
	return left(macc, o->up) >> o->down;
}

static void planWrite(struct Tms57002* p, const struct Planned* o, uint8_t* memory, uint32_t size) {
	p->xwr = *wordAt(p, o);
	if ((p->st0 & (SEL | WORD)) == (SEL | WORD)) {  // three bytes
		p->xoa = coefficient(p, o);
		uint8_t* const m = &memory[((p->xoa + p->xba) << plan.up) & plan.mask & (size - 1)];
		m[0] = (uint8_t) (p->xwr >> 16), m[1] = (uint8_t) (p->xwr >> 8), m[2] = (uint8_t) p->xwr;
		p->xAddress = 0;
		return;
	}
	memoryStart(p, coefficient(p, o), WRITES);
	while (p->sti & WRITES) {
		memoryStep(p, memory, size);
	}
}

static void planRead(struct Tms57002* p, const struct Planned* o, uint8_t* memory, uint32_t size) {
	if ((p->st0 & (SEL | WORD)) == (SEL | WORD)) {
		p->xoa = coefficient(p, o);
		const uint8_t* const m = &memory[((p->xoa + p->xba) << plan.up) & plan.mask & (size - 1)];
		p->xrd = p->xrdNext = (p->xrdNext & 0xFF000000) | (uint32_t) m[0] << 16 | (uint32_t) m[1] << 8 | m[2];
		p->xAddress = 0;
		return;
	}
	memoryStart(p, coefficient(p, o), READS);
	while (p->sti & READS) {
		memoryStep(p, memory, size);
	}
}

// Each step jumps to the next one by itself, which lets the processor guess where it goes from where it is.
static void planRun(struct Tms57002* p, uint8_t* memory, uint32_t size) {
	static const void* const steps[] = { &&done, &&smhd, &&smhc, &&slmh, &&slml, &&srbd, &&dis, &&domh, &&mpy, &&mac, &&mpyu, &&macu, &&zmac, &&lmhd, &&lmhc,
		&&wre, &&rde, &&sfml, &&sfmr, &&macMac, &&mpyMac, &&macSmhd };
	int64_t macc = p->macc, saved = p->maccWrite;
	uint32_t creg = p->creg;
	const struct Planned* o = plan.list;
#define NEXT goto *steps[(++o)->kind]
	goto *steps[o->kind];
mpyMac:
	macc = productOf(p, o, &creg, *wordAt(p, o));
	o++;
	goto mac;
macMac:
	macc = add(sumOf(o, macc), productOf(p, o, &creg, *wordAt(p, o)));
	o++;
mac:
	saved = macc;
	macc = add(sumOf(o, macc), productOf(p, o, &creg, *wordAt(p, o)));
	NEXT;
macSmhd:
	saved = macc;
	macc = add(sumOf(o, macc), productOf(p, o, &creg, *wordAt(p, o)));
	o++;
smhd:
	*wordAt(p, o) = (uint32_t) (goingOut(p, o, macc, saved, false) >> 24) & 0xFFFFFF;
	NEXT;
smhc:
	p->c[o->c] = (uint32_t) (goingOut(p, o, macc, saved, false) >> 16);
	NEXT;
slmh:
	*wordAt(p, o) = (uint32_t) (goingOut(p, o, macc, saved, true) >> 24) & 0xFFFF00;
	NEXT;
slml:
	*wordAt(p, o) = (uint32_t) (goingOut(p, o, macc, saved, true) >> 8) & 0xFFFFFF;
	NEXT;
srbd:
	*wordAt(p, o) = p->xrd;
	NEXT;
dis:
	*wordAt(p, o) = p->in[o->which];
	NEXT;
domh:
	p->out[o->d] = (uint32_t) (goingOut(p, o, macc, saved, false) >> 24) & 0xFFFFFF;
	NEXT;
mpy:
	saved = macc;
	macc = productOf(p, o, &creg, *wordAt(p, o));
	NEXT;
mpyu:
	saved = macc;
	creg = coefficient(p, o);
	macc = (int64_t) (int32_t) creg * (int64_t) *wordAt(p, o) >> 7;
	NEXT;
macu:
	saved = macc;
	creg = coefficient(p, o);
	macc = add(sumOf(o, macc), (int64_t) (int32_t) creg * (int64_t) *wordAt(p, o) >> 7);
	NEXT;
zmac:
	macc = 0;
	NEXT;
lmhd:
	macc = left((int32_t) (*wordAt(p, o) << 8), 16);
	NEXT;
lmhc:
	macc = left((int32_t) coefficient(p, o), 16);
	NEXT;
sfml:
	saved = macc;
	macc = (macc & SIGN) | (left(macc, 1) & (SIGN - 1));
	NEXT;
sfmr:
	saved = macc;
	macc = (macc & SIGN) | (macc >> 1 & (SIGN - 1));
	NEXT;
wre:
	planWrite(p, o, memory, size);
	NEXT;
rde:
	planRead(p, o, memory, size);
	NEXT;
done:
	p->macc = macc, p->maccWrite = plan.isSaved ? saved : macc, p->creg = creg;
	p->st1 = (p->st1 & (AOV | MOV | ~(uint32_t) 0xFFFFFF)) | plan.st1After;
	p->ca = plan.ca, p->id = plan.id, p->pc = (uint8_t) plan.count;
#undef NEXT
}

static unsigned planned(struct Tms57002* p, uint8_t* memory, uint32_t size, unsigned steps) {  // gives the instructions it has done
	if (p->updateHead != p->updateTail || p->sti & (READS | WRITES | BRANCH | UPDATE) || p->repeats || p->repeatsNext) {
		return 0;
	}
	bool const isSame = plan.st0 == p->st0 && plan.st1 == (p->st1 & MODES) && plan.steps == steps;
	if (!isSame || ((isNew || plan.of != p) && memcmp(plan.program, p->program, sizeof(plan.program)) != 0)) {
		planMake(p, steps);
	}
	plan.of = p;
	isNew = false;
	if (plan.count) {
		planRun(p, memory, size);
	}
	return plan.count;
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
	run(p, memory, size, steps - planned(p, memory, size, steps));
}

void tms57002Loaded(struct Tms57002* p) {
	p->updateHead %= TMS57002_UPDATES;
	p->updateTail %= TMS57002_UPDATES;
	p->hostAt &= 3;
	p->held = p->held != 0;
	isNew = true;
}

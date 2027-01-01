/* Copyright (c) Juergen Buchmueller, Ernesto Corvi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/z8000/z8000.cpp, z8000.h and z8000cpu.h (BSD-3-Clause). */

#include "z8002.h"
#include "board.h"
#include "z8002dab.inc"

#include <string.h>

// Registers by their numbers. (Every host is little endian, and the lower numbered half of a longer one is its upper half.)
#define RB(n) z->r.b[(((n) & 7) << 1 | ((n) & 8) >> 3) ^ 7]
#define RW(n) z->r.w[(n) ^ 3]
#define RL(n) z->r.l[(n) >> 1 ^ 1]
#define RQ(n) z->r.q[(n) >> 2]
#define SP 15

enum { ASKED_TRAP = 1, ASKED_EPU = 2, ASKED_SYSCALL = 4, ASKED_NMI = 8, ASKED_RESET = 16, ASKED_VI = 32, ASKED_NVI = 64 };
enum { AT_EPU = 0x04, AT_TRAP = 0x08, AT_SYSCALL = 0x0C, AT_NMI = 0x14, AT_NVI = 0x18, AT_VI = 0x1C, AT_VECTORS = 0x1E };  // in the table

#define Z8000_TRAP ASKED_TRAP
#define Z8000_EPU ASKED_EPU
#define Z8000_SYSCALL ASKED_SYSCALL

#define F_SEG 0x8000
#define F_S_N 0x4000
#define F_EPU 0x2000
#define F_VIE 0x1000
#define F_NVIE 0x0800
#define F_C 0x0080
#define F_Z 0x0040
#define F_S 0x0020
#define F_PV 0x0010
#define F_DA 0x0008
#define F_H 0x0004

#define OP0 0
#define OP1 1
#define OP2 2
#define NIB0 12
#define NIB1 8
#define NIB2 4
#define NIB3 0
#define S08 0x80
#define S16 0x8000
#define S32 0x80000000

#define GET_C ((z->fcw >> 7) & 1)
#define GET_Z ((z->fcw >> 6) & 1)
#define GET_S ((z->fcw >> 5) & 1)
#define GET_PV ((z->fcw >> 4) & 1)
#define GET_DA ((z->fcw >> 3) & 1)
#define GET_H ((z->fcw >> 2) & 1)
#define CLEAR(bits) z->fcw = (uint16_t) (z->fcw & ~(bits))
#define CLR_C CLEAR(F_C)
#define CLR_Z CLEAR(F_Z)
#define CLR_S CLEAR(F_S)
#define CLR_V CLEAR(F_PV)
#define CLR_DA CLEAR(F_DA)
#define CLR_CZS CLEAR(F_C | F_Z | F_S)
#define CLR_CZSV CLEAR(F_C | F_Z | F_S | F_PV)
#define CLR_CZSVH CLEAR(F_C | F_Z | F_S | F_PV | F_H)
#define CLR_ZS CLEAR(F_Z | F_S)
#define CLR_ZSV CLEAR(F_Z | F_S | F_PV)
#define CLR_ZSP CLEAR(F_Z | F_S | F_PV)
#define SET_C z->fcw |= F_C
#define SET_Z z->fcw |= F_Z
#define SET_S z->fcw |= F_S
#define SET_V z->fcw |= F_PV
#define SET_DA z->fcw |= F_DA
#define SET_H z->fcw |= F_H
#define SET_SC z->fcw |= F_C | F_S

#define CC0 (0)
#define CC1 (GET_PV ^ GET_S)
#define CC2 (GET_Z | (GET_PV ^ GET_S))
#define CC3 (GET_Z | GET_C)
#define CC4 GET_PV
#define CC5 GET_S
#define CC6 GET_Z
#define CC7 GET_C
#define CC8 (1)
#define CC9 !(GET_PV ^ GET_S)
#define CCA !(GET_Z | (GET_PV ^ GET_S))
#define CCB !(GET_Z | GET_C)
#define CCC !GET_PV
#define CCD !GET_S
#define CCE !GET_Z
#define CCF !GET_C

#define PART(o, s) (word(o) >> (s) & 15)
#define GET_BIT(o) uint16_t bit = (uint16_t) (1 << (word(o) & 15))
#define GET_CCC(o, s) uint8_t cc = PART(o, s)
#define GET_DST(o, s) uint8_t dst = PART(o, s)
#define GET_SRC(o, s) uint8_t src = PART(o, s)
#define GET_IDX(o, s) uint8_t idx = PART(o, s)
#define GET_CNT(o, s) int8_t cnt = PART(o, s)
#define GET_IMM4(o, s) uint8_t imm4 = PART(o, s)
#define GET_I4M1(o, s) uint8_t i4p1 = PART(o, s) + 1
#define GET_IMM1(o, s) uint8_t imm1 = word(o) >> (s) & 2
#define GET_IMM2(o, s) uint8_t imm2 = word(o) >> (s) & 3
#define GET_IMM3(o, s) uint8_t imm3 = word(o) >> (s) & 7
#define GET_IMM8(o) uint8_t imm8 = (uint8_t) word(o)
#define GET_IMM16(o) uint16_t imm16 = word(o)
#define GET_IDX16(o) uint32_t idx16 = word(o)
#define GET_IMM32 uint32_t imm32 = word(1); imm32 = (imm32 << 16) + word(2)
#define GET_DSP7 uint8_t dsp7 = word(0) & 127
#define GET_DSP8 int8_t dsp8 = (int8_t) word(0)
#define GET_DSP16 uint16_t tmp16 = word(1); uint32_t dsp16 = addr_add(z->pc, (uint32_t) (int16_t) tmp16)
#define GET_ADDR(o) uint32_t addr = word(o)
#define GET_ADDR_RAW(o) uint32_t addr = word(o)
#define CHECK_PRIVILEGED_INSTR() if (!(z->fcw & F_S_N)) { z->asked |= ASKED_TRAP; return; }
#define CHECK_EXT_INSTR() if (!(z->fcw & F_EPU)) { z->asked |= ASKED_EPU; return; }

static struct Z8002* z;
static const struct Z8002Bus* bus;
static int64_t until_;
static int took;                       // the cycles of this instruction
static uint16_t words[4];              // it, as far as it has been read
static unsigned have;                  // how many of them
static uint8_t zsp[256];               // the flags of a byte: zero, sign and parity

// --- Its memory ---

static inline uint16_t memRead(uint16_t address, uint16_t mask) {
	const uint8_t* const page = bus->read[address >> Z8002_PAGE];
	if (page) {
		uint16_t data;
		memcpy(&data, page + (address & ((1 << Z8002_PAGE) - 2)), 2);
		return data;
	}
	return bus->readOther ? bus->readOther(address & 0xFFFE, mask) : 0xFFFF;
}

static inline void memWrite(uint16_t address, uint16_t data, uint16_t mask) {
	uint8_t* const page = bus->write[address >> Z8002_PAGE];
	if (page) {
		unsigned const at = address & ((1 << Z8002_PAGE) - 2);
		if (mask == 0xFFFF) {
			memcpy(page + at, &data, 2);
		} else {
			page[at | (mask == 0xFF00)] = (uint8_t) data;  // (both halves are the same)
		}
	} else if (bus->writeOther) {
		bus->writeOther(address & 0xFFFE, data, mask);
	}
}

static inline uint32_t addr_add(uint32_t address, uint32_t more) {
	return (address + more) & 0xFFFF;
}
static inline uint32_t addr_sub(uint32_t address, uint32_t less) {
	return (address - less) & 0xFFFF;
}
static inline uint16_t half(uint32_t address) {
	return address & 1 ? 0x00FF : 0xFF00;
}
static inline uint8_t RDMEM_B(uint32_t address) {
	return (uint8_t) (memRead((uint16_t) address, half(address)) >> (address & 1 ? 0 : 8));
}
static inline uint16_t RDMEM_W(uint32_t address) {
	return memRead((uint16_t) address, 0xFFFF);
}
static inline uint32_t RDMEM_L(uint32_t address) {
	uint32_t const upper = memRead((uint16_t) address, 0xFFFF);
	return upper << 16 | memRead((uint16_t) (address + 2), 0xFFFF);
}
static inline void WRMEM_B(uint32_t address, uint8_t data) {
	memWrite((uint16_t) address, (uint16_t) (data << 8 | data), half(address));
}
static inline void WRMEM_W(uint32_t address, uint16_t data) {
	memWrite((uint16_t) address, data, 0xFFFF);
}
static inline void WRMEM_L(uint32_t address, uint32_t data) {
	memWrite((uint16_t) address, (uint16_t) (data >> 16), 0xFFFF);
	memWrite((uint16_t) (address + 2), (uint16_t) data, 0xFFFF);
}

static uint16_t turned(uint16_t data) {
	return (uint16_t) (data << 8 | data >> 8);
}
// (special: SIN and SOUT, which no board tells from the others)
static uint8_t RDPORT_B(int special, uint16_t port) {
	(void) special;
	return bus->in ? (uint8_t) (bus->in(port & 0xFFFE, half(port)) >> (port & 1 ? 0 : 8)) : 0xFF;
}
static uint16_t RDPORT_W(int special, uint16_t port) {
	(void) special;
	uint16_t const data = bus->in ? bus->in(port & 0xFFFE, 0xFFFF) : 0xFFFF;
	return port & 1 ? turned(data) : data;
}
static void WRPORT_B(int special, uint16_t port, uint8_t data) {
	(void) special;
	if (bus->out) {
		bus->out(port & 0xFFFE, (uint16_t) (data << 8 | data), half(port));
	}
}
static void WRPORT_W(int special, uint16_t port, uint16_t data) {
	(void) special;
	if (bus->out) {
		bus->out(port & 0xFFFE, port & 1 ? turned(data) : data, 0xFFFF);
	}
}

static inline uint16_t word(unsigned n) {  // of this instruction; they are asked for in order
	if (n >= have) {
		words[n] = memRead(z->pc, 0xFFFF);
		z->pc = (uint16_t) (z->pc + 2), have = n + 1;
	}
	return words[n];
}

static inline uint32_t addr_from_reg(unsigned n) { return RW(n); }
static inline void addr_to_reg(unsigned n, uint32_t address) { RW(n) = (uint16_t) address; }
static inline void add_to_addr_reg(unsigned n, uint16_t more) { RW(n) = (uint16_t) (RW(n) + more); }
static inline void sub_from_addr_reg(unsigned n, uint16_t less) { RW(n) = (uint16_t) (RW(n) - less); }
static inline void set_pc(uint32_t address) { z->pc = (uint16_t) address; }
static inline uint8_t RDIR_B(unsigned n) { return RDMEM_B(RW(n)); }
static inline uint16_t RDIR_W(unsigned n) { return RDMEM_W(RW(n)); }
static inline uint32_t RDIR_L(unsigned n) { return RDMEM_L(RW(n)); }
static inline void WRIR_B(unsigned n, uint8_t data) { WRMEM_B(RW(n), data); }
static inline void WRIR_W(unsigned n, uint16_t data) { WRMEM_W(RW(n), data); }
static inline void WRIR_L(unsigned n, uint32_t data) { WRMEM_L(RW(n), data); }
static inline uint8_t RDBX_B(unsigned n, uint16_t more) { return RDMEM_B(addr_add(RW(n), more)); }
static inline uint16_t RDBX_W(unsigned n, uint16_t more) { return RDMEM_W(addr_add(RW(n), more)); }
static inline uint32_t RDBX_L(unsigned n, uint16_t more) { return RDMEM_L(addr_add(RW(n), more)); }
static inline void WRBX_B(unsigned n, uint16_t more, uint8_t data) { WRMEM_B(addr_add(RW(n), more), data); }
static inline void WRBX_W(unsigned n, uint16_t more, uint16_t data) { WRMEM_W(addr_add(RW(n), more), data); }
static inline void WRBX_L(unsigned n, uint16_t more, uint32_t data) { WRMEM_L(addr_add(RW(n), more), data); }

static void PUSHW(unsigned n, uint16_t data) {
	RW(n) = (uint16_t) ((RW(n) & ~1) - 2);
	WRIR_W(n, data);
}
static uint16_t POPW(unsigned n) {
	uint16_t const data = RDIR_W(n);
	RW(n) = (uint16_t) ((RW(n) & ~1) + 2);
	return data;
}
static void PUSHL(unsigned n, uint32_t data) {
	RW(n) = (uint16_t) ((RW(n) & ~1) - 4);
	WRIR_L(n, data);
}
static uint32_t POPL(unsigned n) {
	uint32_t const data = RDIR_L(n);
	RW(n) = (uint16_t) ((RW(n) & ~1) + 4);
	return data;
}

static void CHANGE_FCW(uint16_t fcw) {
	if ((fcw ^ z->fcw) & F_S_N) {      // each mode has its own stack pointer
		uint16_t const other = z->nsp;
		z->nsp = RW(SP), RW(SP) = other;
	}
	fcw &= 0x7FFF;
	z->asked |= (uint8_t) (!(z->fcw & F_NVIE) && fcw & F_NVIE && z->nvi ? ASKED_NVI : 0);
	z->asked |= (uint8_t) (!(z->fcw & F_VIE) && fcw & F_VIE && z->vi ? ASKED_VI : 0);
	z->fcw = fcw;
}

// --- Its instructions ---

// (They are MAME's, which narrow without saying so)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wsign-compare"
#include "z8002ops.inc"
#pragma GCC diagnostic pop

static const struct Kind {
	uint16_t from, to, every;
	uint16_t cycles;
	void (*run)(void);
} kinds[] = {
#include "z8002table.inc"
};
static uint16_t kindOf[0x10000];
static bool ready;

static void tables(void) {
	for (unsigned i = 0; i < 256; i++) {
		zsp[i] = (uint8_t) ((i ? 0 : F_Z) | (i & 128 ? F_S : 0) | (__builtin_parity(i) ? 0 : F_PV));
	}
	for (unsigned k = 0; k < sizeof(kinds) / sizeof(kinds[0]); k++) {
		for (uint32_t i = kinds[k].from; i <= kinds[k].to; i += kinds[k].every) {
			kindOf[i] = (uint16_t) k;
		}
	}
	ready = true;
}

// --- Running ---

static void enter(uint8_t what, unsigned at, uint16_t tag) {
	uint16_t const fcw = z->fcw, table = z->psap;
	CHANGE_FCW(fcw | F_S_N);
	PUSHW(SP, z->pc);
	PUSHW(SP, fcw);
	PUSHW(SP, tag);
	z->pc = at == AT_VI ? RDMEM_W(table + AT_VECTORS + 2u * (tag & 255)) : RDMEM_W(table + at + 2);
	z->asked = (uint8_t) (z->asked & ~what);
	CHANGE_FCW(RDMEM_W(table + at));
}

static void interrupts(void) {             // (they take no time)
	if (z->asked & ASKED_RESET) {
		z->pc = RDMEM_W(4);
		z->asked &= ASKED_NVI | ASKED_VI;
		CHANGE_FCW(RDMEM_W(2));
	} else if (z->asked & ASKED_EPU) {
		enter(ASKED_EPU, AT_EPU, words[0]);
	} else if (z->asked & ASKED_TRAP) {
		enter(ASKED_TRAP, AT_TRAP, words[0]);
	} else if (z->asked & ASKED_SYSCALL) {
		enter(ASKED_SYSCALL, AT_SYSCALL, words[0]);
	} else if (z->asked & ASKED_NMI) {
		z->halted = 0;
		enter(ASKED_NMI, AT_NMI, 0xFFFF);
	} else if (z->asked & ASKED_VI && z->fcw & F_VIE) {
		z->halted = 0;
		enter(ASKED_VI, AT_VI, 0xFFFF);
	} else if (z->asked & ASKED_NVI && z->fcw & F_NVIE) {
		z->halted = 0;
		enter(ASKED_NVI, AT_NVI, 0xFFFF);
	}
}

void z8002Run(struct Z8002* p, const struct Z8002Bus* b, int64_t until) {
	z = p, bus = b, until_ = until;
	if (p->held) {
		p->clock = p->clock < until ? until : p->clock;
		return;
	}
	while (p->clock < until_) {
		if (p->asked) {
			interrupts();
		}
		if (p->halted) {
			p->clock = until_;
			break;
		}
		have = 0;
		const struct Kind* const k = &kinds[kindOf[word(0)]];
		took = k->cycles;
		k->run();
		p->clock += took;
	}
}

int64_t z8002Now(void) {
	return z->clock + took;
}

void z8002Stop(void) {
	until_ = z->clock;
}

void z8002Nvi(struct Z8002* p, int on) {
	p->nvi = on != 0;
	if (on && p->fcw & F_NVIE) {
		p->asked |= ASKED_NVI;
	} else if (!on && !(p->fcw & F_NVIE)) {
		p->asked = (uint8_t) (p->asked & ~ASKED_NVI);
	}
}

void z8002Vi(struct Z8002* p, int on) {
	p->vi = on != 0;
	if (on && p->fcw & F_VIE) {
		p->asked |= ASKED_VI;
	} else if (!on && !(p->fcw & F_VIE)) {
		p->asked = (uint8_t) (p->asked & ~ASKED_VI);
	}
}

void z8002Nmi(struct Z8002* p) {
	p->asked |= ASKED_NMI;
}

static void byteAt(void* at, uint32_t address, uint8_t* data, bool write) {
	struct Z8002Bus* const b = at;
	uint16_t const place = (uint16_t) address;
	unsigned const in = (place & ((1 << Z8002_PAGE) - 1)) ^ 1, shift = place & 1 ? 0 : 8;
	if (write && b->write[place >> Z8002_PAGE]) {
		b->write[place >> Z8002_PAGE][in] = *data;
	} else if (write && b->writeOther) {
		b->writeOther(place & 0xFFFE, (uint16_t) (*data << 8 | *data), half(place));
	} else if (!write) {
		*data = b->read[place >> Z8002_PAGE] ? b->read[place >> Z8002_PAGE][in]
			: b->readOther ? (uint8_t) (b->readOther(place & 0xFFFE, half(place)) >> shift) : 0xFF;
	}
}

void z8002Map(struct Z8002Bus* b, uint16_t start, uint16_t end, const void* read, void* write) {
	arcPagesOf(b->write, Z8002_PAGE, Z8002_PAGES, b, byteAt);
	for (unsigned page = start >> Z8002_PAGE; page <= (unsigned) end >> Z8002_PAGE; page++) {
		size_t const at = (size_t) (page - (start >> Z8002_PAGE)) << Z8002_PAGE;
		b->read[page] = read ? (const uint8_t*) read + at : NULL;
		b->write[page] = write ? (uint8_t*) write + at : NULL;
	}
}

void z8002Power(struct Z8002* p) {
	if (!ready) {
		tables();
	}
	memset(p, 0, sizeof(*p));
	z8002Reset(p);
}

void z8002Reset(struct Z8002* p) {
	p->asked |= ASKED_RESET;
	p->refresh &= 0x7FFF;
	p->halted = 0;
}

void z8002Frame(struct Z8002* p, int64_t cycles) {
	p->clock -= cycles;
}

void z8002Loaded(struct Z8002* p) {
	p->nvi &= 1, p->vi &= 1, p->halted &= 1, p->held &= 1, p->asked &= 127;
	memset(p->spare, 0, sizeof(p->spare));
}

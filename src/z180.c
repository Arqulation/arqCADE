/* Copyright (c) Juergen Buchmueller
 * Copyright (c) AJR
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/z180/z180.cpp and hd647180x.cpp (BSD-3-Clause), and Hitachi's HD647180X hardware manual (U94, 1988). */

#include "z180.h"

#include <string.h>

enum { SAR0 = 0x20, DAR0 = 0x23, BCR0 = 0x26, DSTAT = 0x30, DMODE = 0x31 };  // its registers for the DMA's channel 0: three bytes, three and two
enum { DE1 = 0x80, DE0 = 0x40, DWE1 = 0x20, DWE0 = 0x10, DIE = 0x0C, DME = 0x01, BURST = 0x02 };  // DSTAT's bits, and one of DMODE's
enum { CNTLA = 0x00, CNTLB = 0x02, STAT = 0x04, RDR = 0x08, TMDR0 = 0x0C, RLDR0 = 0x0E, TCR = 0x10, TMDR1 = 0x14, RLDR1 = 0x16, FRC = 0x18, CCR = 0x1F };  // for the serial ports
                              // and the timers, and the Z8S180's clock
enum { IL = 0x33, ITC = 0x34, DCNTL = 0x32, RCR = 0x36, CBR = 0x38, BBR = 0x39, CBAR = 0x3A, OMCR = 0x3E, IOCR = 0x3F };  // its registers
enum { CCSR = 0x50, RMCR = 0x51, ODRA = 0x60, IDRG = 0x66, DDRA = 0x70, PORTS = 6, PORT_D = 3, PORT_E = 4, PORT_G = 6 };  // the HD647180X's

static struct Z80 cpu;
static struct ArcZ180* self;
static const struct ArcZ180Bus* bus;
static int64_t clock_;
static unsigned steps, waits;  // the Z80's states of an instruction, and the waits it had
static unsigned accesses;      // and its machine cycles on the bus

// --- Its timers ---

// Each counts down every 20 states, and once more past 0, which loads it anew and sets its flag.
static void timersCount(void) {
	uint8_t* const io = self->io;
	for (unsigned n = 0; n < 2; n++) {
		if (io[TCR] >> n & 1) {
			uint8_t *const count = &io[n ? TMDR1 : TMDR0], *const anew = &io[n ? RLDR1 : RLDR0];
			if (!(count[0] | count[1])) {
				count[0] = anew[0], count[1] = anew[1];
				io[TCR] |= (uint8_t) (0x40 << n);
			} else if (!count[0]--) {
				count[1]--;
			}
		}
		if (io[TCR] >> (6 + n) & io[TCR] >> (4 + n) & 1 && cpu.iff1 && !cpu.ei) {
			self->calls |= (uint8_t) (1 << n);
		}
	}
}

static void spend(unsigned states) {
	clock_ += bus->fast && !(self->io[CCR] & 0x80) ? 2 * states : states;
	for (states += self->phase; states >= 10; states -= 10) {
		if (!(--self->io[FRC] & 1)) {
			timersCount();
		}
	}
	self->phase = (uint8_t) states;
}

static void timerSeen(unsigned n) {      // its flag goes when both its control and its count have been read
	if (self->seen >> n & 1) {
		self->io[TCR] &= (uint8_t) ~(0x40 << n);
	}
	self->seen ^= (uint8_t) (1 << n);
}

// --- Its memory ---

static void pagesSet(struct ArcZ180* p) {
	unsigned const bank = p->io[CBAR] & 15, common = p->io[CBAR] >> 4;
	for (unsigned page = 0; page < 16; page++) {
		p->pages[page] = (page + (page < bank ? 0 : page >= common ? p->io[CBR] : p->io[BBR])) << 12 & 0xFF000;
	}
}

static inline bool inside(uint32_t at) {  // the HD647180X's RAM
	return (at & 0xFFE00) == ((uint32_t) (self->io[RMCR] >> 4) << 16 | 0xFE00);
}

static inline uint8_t placeRead(uint32_t at) {
	if (bus->rom) {
		if (at < 0x4000) {
			return bus->rom[at];
		} else if (inside(at)) {
			return self->ram[at & 511];
		}
	}
	const uint8_t* const page = bus->read[at >> 12];
	return page ? page[at & 0xFFF] : bus->readOther ? bus->readOther(at) : 0xFF;
}

static inline void placeWrite(uint32_t at, uint8_t data) {
	if (bus->rom && inside(at)) {
		self->ram[at & 511] = data;
		return;
	}
	uint8_t* const page = bus->write[at >> 12];
	if (page) {
		page[at & 0xFFF] = data;
	} else if (bus->writeOther) {
		bus->writeOther(at, data);
	}
}

static inline uint8_t busRead(uint16_t address) {
	waits += self->io[DCNTL] >> 6, accesses++;
	return placeRead(self->pages[address >> 12] | (address & 0xFFF));
}

static inline void busWrite(uint16_t address, uint8_t data) {
	waits += self->io[DCNTL] >> 6, accesses++;
	placeWrite(self->pages[address >> 12] | (address & 0xFFF), data);
}

// --- The DMA's channel 0, from memory to memory ---

static inline bool dmaRuns(void) {
	const uint8_t* const io = self->io;
	return (io[DSTAT] & (DE0 | DME)) == (DE0 | DME) && (io[DMODE] & 0x0C) != 0x0C && (io[DMODE] & 0x30) != 0x30 && (io[DMODE] & 0x28) != 0x28;
}

// So many bytes at the most; gives the states they take
static unsigned dma(unsigned most) {
	uint8_t* const io = self->io;
	uint32_t from = io[SAR0] | (uint32_t) io[SAR0 + 1] << 8 | (uint32_t) (io[SAR0 + 2] & 15) << 16;
	uint32_t to = io[DAR0] | (uint32_t) io[DAR0 + 1] << 8 | (uint32_t) (io[DAR0 + 2] & 15) << 16;
	unsigned left = io[BCR0] | (unsigned) io[BCR0 + 1] << 8, n = 0;
	static int8_t const ways[4] = { 1, -1, 0, 0 };
	int const fromBy = ways[io[DMODE] >> 2 & 3], toBy = ways[io[DMODE] >> 4 & 3];
	left = left ? left : 0x10000;
	for (; n < most && left; n++, left--) {
		placeWrite(to, placeRead(from));
		from = (from + (uint32_t) fromBy) & 0xFFFFF, to = (to + (uint32_t) toBy) & 0xFFFFF;
	}
	for (unsigned i = 0; i < 3; i++) {
		io[SAR0 + i] = (uint8_t) (from >> 8 * i), io[DAR0 + i] = (uint8_t) (to >> 8 * i);
	}
	io[BCR0] = (uint8_t) left, io[BCR0 + 1] = (uint8_t) (left >> 8);
	io[DSTAT] &= left ? 0xFF : (uint8_t) ~DE0;
	return n * (6 + 2 * (io[DCNTL] >> 6));
}

// --- Its registers ---

static uint8_t pins(unsigned port) {
	return bus->pins ? bus->pins(port) : 0xFF;
}

static uint8_t ownRead(unsigned port) {
	const uint8_t* const io = self->io;
	uint8_t data;
	switch (port) {
	case CNTLA: case CNTLA + 1: case CNTLB + 1: case STAT: case STAT + 1: case RDR: case RDR + 1: case RLDR0: case RLDR0 + 1: case RLDR1: case RLDR1 + 1:
	case FRC:
		return io[port];
	case CNTLB:
		return (uint8_t) ((io[CNTLB] & 0xDF) | (bus->alone ? 0x20 : 0));
	case CCR:
		return bus->fast ? io[CCR] : 0xFF;
	case TMDR0: case TMDR1:
		data = io[port];
		self->high[port == TMDR1] = io[port + 1];
		timerSeen(port == TMDR1);
		return data;
	case TMDR0 + 1: case TMDR1 + 1:
		data = self->high[port == TMDR1 + 1];
		timerSeen(port == TMDR1 + 1);
		return data;
	case TCR:
		data = io[TCR];
		timerSeen(0), timerSeen(1);
		return data;
	case IL:
		return io[IL] & 0xE0;
	case ITC:
		return io[ITC] | 0x38;
	case DCNTL: case CBR: case BBR: case CBAR: case SAR0: case SAR0 + 1: case DAR0: case DAR0 + 1: case BCR0: case BCR0 + 1:
		return io[port];
	case SAR0 + 2: case DAR0 + 2:
		return io[port] & 15;
	case DSTAT:
		return io[DSTAT] | DWE1 | DWE0 | 0x02;
	case DMODE:
		return io[DMODE] | 0xC1;
	case RCR:
		return io[RCR] | 0x3C;
	case OMCR: case IOCR:
		return io[port] | (bus->rom && port == IOCR ? 0x5F : 0x1F);
	default:
		break;
	}
	if (bus->rom && port >= ODRA && port < ODRA + PORTS) {
		unsigned const n = port - ODRA;
		uint8_t const drives = io[DDRA + n], latch = n == PORT_D ? 0xFF : n == PORT_E ? io[port] | 0x0F : io[port];
		return (uint8_t) ((latch & drives) | (drives != 0xFF ? pins(n) & ~drives : 0));
	} else if (bus->rom && port == IDRG) {
		return pins(PORT_G) | 0xC0;
	} else if (bus->rom && (port == CCSR || port == RMCR)) {
		return io[port] | (port == CCSR ? 0x40 : 0x0F);
	}
	return 0xFF;
}

static void ownWrite(unsigned port, uint8_t data) {
	uint8_t* const io = self->io;
	uint8_t const before = io[port];
	if (port == ITC) {
		io[ITC] = (uint8_t) ((io[ITC] & 0x40) | (data & 0x87 & (io[ITC] | 0x7F)));  // (TRAP can only be cleared)
		return;
	} else if (port == IDRG && bus->rom) {
		return;
	} else if (port == DSTAT) {            // (a channel is only started or stopped with its other bit low; starting one lets both run)
		uint8_t const which = (uint8_t) ((data & DWE1 ? 0 : DE1) | (data & DWE0 ? 0 : DE0));
		io[DSTAT] = (uint8_t) ((before & ~(which | DIE)) | (data & (which | DIE)) | (data & which ? DME : 0));
		return;
	}
	switch (port) {
	case CNTLA: case CNTLA + 1:
		io[port] = data & 0xE7;
		return;
	case STAT: case STAT + 1:                // (what is sent is gone at once)
		io[port] = (uint8_t) (0x02 | (data & 0x09));
		return;
	case RDR: case RDR + 1: case FRC:
		return;
	case TCR:                                // (the flags stay; MAME: one that starts is at its end)
		for (unsigned n = 0; n < 2 && arcMameLike; n++) {
			if (data & ~before & 1 << n) {
				io[n ? TMDR1 : TMDR0] = io[(n ? TMDR1 : TMDR0) + 1] = 0;
			}
		}
		io[TCR] = (uint8_t) ((before & 0xC0) | (data & 0x3F));
		return;
	default:
		break;
	}
	io[port] = data;
	if (port == CBR || port == BBR || port == CBAR) {
		pagesSet(self);
	} else if (bus->rom && bus->drives && port >= ODRA && port < ODRA + PORTS) {
		uint8_t const drives = io[port - ODRA + DDRA];
		if ((data ^ before) & drives) {
			bus->drives(port - ODRA, data | (uint8_t) ~drives, drives);
		}
	} else if (bus->rom && bus->drives && port >= DDRA && port < DDRA + PORTS && data & ~before) {
		bus->drives(port - DDRA, io[port - DDRA + ODRA] | (uint8_t) ~data, data);
	}
}

// Those of its own are at the first 64 ports, or 128, of the 65,536, or where the last of them says.
static inline bool own(uint16_t port) {
	return !((port ^ (self->io[IOCR] & (bus->rom ? 0x80 : 0xC0))) & (bus->rom ? 0xFF80 : 0xFFC0));
}

static void outerWaits(void) {
	unsigned const n = self->io[DCNTL] >> 4 & 3;
	waits += arcMameLike && !n ? 0 : n + 1;  // (one always, by the manual)
}

static uint8_t busIn(uint16_t port) {
	accesses++;
	if (own(port)) {
		return ownRead(port & (bus->rom ? 0x7F : 0x3F));
	}
	outerWaits();
	return bus->in ? bus->in(port) : 0xFF;
}

static void busOut(uint16_t port, uint8_t data) {
	accesses++;
	if (own(port)) {
		ownWrite(port & (bus->rom ? 0x7F : 0x3F), data);
		return;
	}
	outerWaits();
	if (bus->out) {
		bus->out(port, data);
	}
}

#define z80 cpu
#define Z80_STEP(n) (steps += (unsigned) (n))
#define Z80_READ(address) busRead((address))
#define Z80_FETCH(address) busRead((address))
#define Z80_WRITE(address, data) busWrite((address), (data))
#define Z80_IN(address) busIn((address))
#define Z80_OUT(address, data) busOut((address), (data))
#include "z80.inc"

// --- Its states ---

// The manual's, appendix B, without waits: where a condition decides, those of the shorter way
static const uint8_t plain[256] = {
	3, 9, 7, 4, 4, 4, 6, 3, 4, 7, 6, 4, 4, 4, 6, 3, 7, 9, 7, 4, 4, 4, 6, 3, 8, 7, 6, 4, 4, 4, 6, 3,
	6, 9, 16, 4, 4, 4, 6, 4, 6, 7, 15, 4, 4, 4, 6, 3, 6, 9, 13, 4, 10, 10, 9, 3, 6, 7, 12, 4, 4, 4, 6, 3,
	4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 6, 4,
	4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 6, 4, 7, 7, 7, 7, 7, 7, 3, 7, 4, 4, 4, 4, 4, 4, 6, 4,
	4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 6, 4,
	4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 6, 4,
	5, 9, 6, 9, 6, 11, 6, 11, 5, 9, 6, 0, 6, 16, 6, 11, 5, 9, 6, 10, 6, 11, 6, 11, 5, 3, 6, 9, 6, 0, 6, 11,
	5, 9, 6, 16, 6, 11, 6, 11, 5, 3, 6, 3, 6, 0, 6, 11, 5, 9, 6, 3, 6, 11, 6, 11, 5, 4, 6, 3, 6, 0, 6, 11,
};

// After ED
static unsigned statesED(uint8_t code) {
	static const uint8_t row[16] = { 9, 10, 10, 19, 6, 12, 6, 6, 9, 10, 10, 18, 17, 12, 6, 6 };  // from 40 to 7F
	if (code < 0x40) {
		switch (code & 7) {
		case 0:
			return 12;
		case 1:
			return 13;
		case 4:
			return arcMameLike ? code == 0x2C ? 10 : 9 : code == 0x34 ? 10 : 7;
		default:
			return 6;
		}
	} else if (code < 0x80) {
		switch (code) {
		case 0x4D:
			return arcMameLike ? 12 : 22;
		case 0x64:
			return arcMameLike ? 6 : 9;
		case 0x67: case 0x6F:
			return 16;
		case 0x74:
			return 12;
		case 0x76:
			return 8;
		default:
			return row[code & 15];
		}
	} else if (code >= 0xA0 && code < 0xC0 && !(code & 4)) {
		return 12;
	}
	return (code & 0xE7) == 0x83 && !arcMameLike ? 14 : 6;
}

// After DD or FD
static unsigned statesIndexed(uint8_t code) {
	switch (code) {
	case 0x09: case 0x19: case 0x29: case 0x39:
		return 10;
	case 0x21: case 0xE1:
		return 12;
	case 0x22: case 0xE3:
		return 19;
	case 0x2A: case 0x34: case 0x35:
		return 18;
	case 0x23: case 0x2B: case 0xF9:
		return 7;
	case 0x36:
		return 15;
	case 0xE5:
		return 14;
	case 0xE9:
		return 6;
	default:
		break;
	}
	bool const loads = code >= 0x40 && code < 0x80, sums = code >= 0x80 && code < 0xC0;
	if (code >= 0x70 && code < 0x78 && code != 0x76) {
		return 15;
	} else if ((loads || sums) && (code & 7) == 6 && code != 0x76) {
		return 14;
	}
	return plain[code] + 3u;  // (not in the manual: a prefix that changes nothing)
}

static unsigned statesOf(uint16_t at) {
	unsigned const kept = waits;
	uint8_t const code = busRead(at);
	unsigned states = plain[code];
	if (code == 0xCB) {
		uint8_t const bits = busRead((uint16_t) (at + 1));
		bool const memory = (bits & 7) == 6, tests = bits >> 6 == 1;
		states = tests ? memory ? 9 : 6 : memory ? 13 : 7;
	} else if (code == 0xED) {
		states = statesED(busRead((uint16_t) (at + 1)));
	} else if (code == 0xDD || code == 0xFD) {
		uint8_t const next = busRead((uint16_t) (at + 1));
		states = next == 0xCB ? busRead((uint16_t) (at + 3)) >> 6 == 1 ? 15 : 19 : statesIndexed(next);
	}
	waits = kept, accesses = 0;
	return states;
}

// How many more if the condition was true, or the instruction repeats: `apart` is how far on it ended from where it is
static unsigned further(uint8_t code, uint16_t apart) {
	if (code == 0x10 || (code & 0xE7) == 0x20) {
		return apart != 2 ? 2 : 0;
	} else if ((code & 0xC7) == 0xC0) {
		return apart != 1 ? 5 : 0;
	} else if ((code & 0xC7) == 0xC4) {
		return apart != 3 ? 10 : 0;
	} else if ((code & 0xC7) == 0xC2) {
		return apart != 3 && !arcMameLike ? 3 : 0;
	}
	return code == 0xED && !apart ? arcMameLike ? 4 : 2 : 0;
}

// --- The instructions that a Z80 doesn't have ---

static uint8_t* registerOf(unsigned n) {
	uint8_t* const all[8] = { &cpu.bc.byte.hi, &cpu.bc.byte.lo, &cpu.de.byte.hi, &cpu.de.byte.lo, &cpu.hl.byte.hi, &cpu.hl.byte.lo, NULL, &cpu.af.byte.hi };
	return all[n & 7];
}

static void testing(uint8_t data) {
	aluAND(cpu.af.byte.hi, data);
}

// True if it was one of them
static bool added(uint16_t at) {
	uint8_t const code = busRead((uint16_t) (at + 1));
	uint8_t* const r = registerOf(code >> 3);
	if (code < 0x40 && (code & 7) <= 1) {  // IN0, OUT0
		uint8_t const port = busRead((uint16_t) (at + 2));
		cpu.pc = (uint16_t) (at + 3);
		if (code & 1) {
			busOut(port, r ? *r : 0);
		} else {
			uint8_t const data = aluIN(busIn(port));
			if (r) {
				*r = data;
			}
		}
	} else if (code < 0x40 && (code & 7) == 4) {  // TST
		cpu.pc = (uint16_t) (at + 2);
		testing(r ? *r : busRead(cpu.hl.word));
	} else if (code == 0x64 || code == 0x74) {  // TST with a number, TSTIO
		uint8_t const with = busRead((uint16_t) (at + 2));
		cpu.pc = (uint16_t) (at + 3);
		if (code == 0x64) {
			testing(with);
		} else {
			aluAND(busIn(cpu.bc.byte.lo), with);
		}
	} else if ((code & 0xCF) == 0x4C) {  // MLT
		uint16_t* const pair = code == 0x4C ? &cpu.bc.word : code == 0x5C ? &cpu.de.word : code == 0x6C ? &cpu.hl.word : &cpu.sp;
		cpu.pc = (uint16_t) (at + 2);
		*pair = (uint16_t) ((*pair & 0xFF) * (*pair >> 8));
	} else if (code == 0x76) {  // SLP
		cpu.pc = at;
		self->sleeps = 1;
	} else if ((code & 0xE7) == 0x83) {  // OTIM, OTDM, OTIMR, OTDMR
		int const by = code & 8 ? -1 : 1;
		uint8_t const data = busRead(cpu.hl.word);
		cpu.pc = (uint16_t) (at + 2);
		cpu.bc.byte.hi--;
		busOut(cpu.bc.byte.lo, data);
		cpu.hl.word = (uint16_t) (cpu.hl.word + by), cpu.bc.byte.lo = (uint8_t) (cpu.bc.byte.lo + by);
		cpu.zf = !cpu.bc.byte.hi;
		if (arcMameLike) {
			cpu.cf = cpu.sf = cpu.hf = cpu.pf = 0, cpu.nf = 1;
		} else {
			cpu.nf = data >> 7;
			if (code & 0x10) {
				cpu.cf = cpu.sf = cpu.hf = 0, cpu.pf = 1;  // (B is 0 when it ends)
			} else {
				cpu.sf = cpu.bc.byte.hi >> 7, cpu.pf = zparity(cpu.bc.byte.hi), cpu.hf = (cpu.bc.byte.hi & 15) == 15, cpu.cf = cpu.bc.byte.hi == 0xFF;
			}
		}
		if (code & 0x10 && cpu.bc.byte.hi) {
			cpu.pc = at;
		}
	} else {
		return false;
	}
	cpu.ei = cpu.p = cpu.q = 0;
	cpu.ir.byte.lo = (uint8_t) ((cpu.ir.byte.lo & 0x80) | ((cpu.ir.byte.lo + 2) & 0x7F));
	return true;
}

// --- Running ---

static void wakes(void) {
	if (self->sleeps) {
		self->sleeps = 0;
		cpu.pc = (uint16_t) (cpu.pc + 2);
	}
}

// /INT1, /INT2 and the timers go through a table, wherever I and IL say.
static void vectored(unsigned n) {
	uint16_t const at = (uint16_t) (cpu.ir.byte.hi << 8 | (self->io[IL] & 0xE0) | (n - 1) * 2);
	wakes();
	cpu.halt = 0, cpu.iff1 = cpu.iff2 = 0;
	zpush(cpu.pc);
	cpu.pc = (uint16_t) (busRead(at) | busRead((uint16_t) (at + 1)) << 8);
	spend((arcMameLike ? 16 : 18) + waits);
}

static bool interrupted(void) {
	waits = 0;
	if (self->nmi) {
		self->nmi = 0;
		self->io[DSTAT] &= (uint8_t) ~DME;
		wakes();
		z80Nmi();
		spend(11 + waits);
		return true;
	}
	bool const open = cpu.iff1 && !cpu.ei;
	if (open && self->irq[0] && self->io[ITC] & 1) {
		wakes();
		unsigned const mode = cpu.im;
		z80Irq(self->vector);
		spend((arcMameLike ? mode == 2 ? 16 : 9 : mode == 2 ? 18 : 11) + waits);
		if (bus->acknowledge) {
			bus->acknowledge();
		}
		return true;
	}
	for (unsigned n = 1; n < 3; n++) {
		if (open && self->irq[n] && self->io[ITC] >> n & 1) {
			vectored(n);
			return true;
		}
	}
	for (unsigned n = 0; n < 2; n++) {         // (MAME: from when a timer counts next on, and then in any case)
		uint8_t const control = self->io[TCR];
		if (arcMameLike ? self->calls >> n & 1 : open && control >> (6 + n) & control >> (4 + n) & 1) {
			self->calls &= (uint8_t) ~(1 << n);
			vectored(3 + n);
			return true;
		}
	}
	return false;
}

void arcZ180Run(struct ArcZ180* p, const struct ArcZ180Bus* b, int64_t until) {
	if (p->clock >= until) {
		return;
	}
	// Another may be in the middle of an access that has to see what this one has done by then.
	struct ArcZ180* const outer = self;
	const struct ArcZ180Bus* const outerBus = bus;
	struct Z80 const outerCpu = cpu;
	int64_t const outerClock = clock_;
	unsigned const outerSteps = steps, outerWaits_ = waits;
	self = p, bus = b;
	cpu = p->cpu, clock_ = p->clock;
	while (clock_ < until) {
		if (clock_ >= p->event) {
			bus->event(clock_);
		}
		if (p->held) {
			clock_ = p->event < until ? (p->event > clock_ ? p->event : clock_ + 1) : until;
			continue;
		}
		bool const copies = dmaRuns();
		if (copies && p->io[DMODE] & BURST) {  // (the processor has to wait until it is through)
			spend(dma((unsigned) (until - clock_) / 6 + 1));
			continue;
		}
		if (interrupted()) {
			continue;
		}
		if (cpu.halt || p->sleeps) {
			cpu.ei = 0;
			cpu.ir.byte.lo = (uint8_t) ((cpu.ir.byte.lo & 0x80) | ((cpu.ir.byte.lo + 1) & 0x7F));
			spend(3);
			continue;
		}
		uint16_t const at = cpu.pc;
		waits = accesses = 0;
		unsigned const states = statesOf(at);
		uint8_t const code = busRead(at);
		if (code != 0xED || !added(at)) {
			waits = accesses = 0;
			z80Instruction();
		}
		spend(states + further(code, (uint16_t) (cpu.pc - at)) + waits);
		if (copies && dmaRuns()) {             // a byte after each of its machine cycles; MAME: after each instruction
			spend(dma(arcMameLike ? 1 : accesses));
		}
	}
	p->cpu = cpu, p->clock = clock_;
	self = outer;
	if (outer) {
		bus = outerBus, cpu = outerCpu, clock_ = outerClock, steps = outerSteps, waits = outerWaits_;
	}
}

int64_t arcZ180Now(void) {
	return clock_;
}

void arcZ180Map(struct ArcZ180Bus* b, uint32_t start, uint32_t end, const void* read, void* write) {
	for (uint32_t page = start >> 12; page <= end >> 12; page++) {
		size_t const at = (size_t) (page - (start >> 12)) << 12;
		b->read[page] = read ? (const uint8_t*) read + at : NULL;
		b->write[page] = write ? (uint8_t*) write + at : NULL;
	}
}

void arcZ180Reset(struct ArcZ180* p) {
	struct Z80 const outer = cpu;  // (which may be one that is running)
	z80Power(MOSFET_CMOS);
	cpu.af.word = 0x0040;
	z80UnpackFlags();
	cpu.ix.word = cpu.iy.word = 0xFFFF;
	cpu.sp = 0;
	p->cpu = cpu;
	cpu = outer;
	p->nmi = p->sleeps = p->phase = p->seen = p->calls = 0;
	memset(p->io, 0, sizeof(p->io));
	p->io[DCNTL] = 0xF0, p->io[ITC] = 0x01, p->io[RCR] = 0xC0, p->io[CBAR] = 0xF0, p->io[OMCR] = 0xE0, p->io[CCSR] = 0x2C;
	p->io[CNTLB] = p->io[CNTLB + 1] = 0x07, p->io[STAT] = p->io[STAT + 1] = 0x02;
	memset(&p->io[TMDR0], 0xFF, 4), memset(&p->io[TMDR1], 0xFF, 5);  // (the free counter's too)
	p->high[0] = p->high[1] = 0xFF;
	pagesSet(p);
}

void arcZ180Power(struct ArcZ180* p) {
	memset(p, 0, sizeof(*p));
	p->event = INT64_MAX;
	p->vector = 0xFF;
	arcZ180Reset(p);
}

void arcZ180Frame(struct ArcZ180* p, int64_t states) {
	p->clock -= states;
	p->event -= p->event == INT64_MAX ? 0 : states;
}

void arcZ180Loaded(struct ArcZ180* p) {
	cpu = p->cpu;
	z80Loaded();
	p->cpu = cpu;
	for (unsigned n = 0; n < 3; n++) {
		p->irq[n] = p->irq[n] != 0;
	}
	p->nmi = p->nmi != 0, p->held = p->held != 0, p->sleeps = p->sleeps != 0;
	p->clock = p->clock < 0 || p->clock > 100000 ? 0 : p->clock;
	p->phase %= 10, p->seen &= 3, p->calls &= 3;
	pagesSet(p);
}

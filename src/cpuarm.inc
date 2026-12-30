/* Copyright (c) Steve Ellenoff, R. Belmont, Ryan Holtz
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// The ARM7TDMI and the ARM946E-S as boards' processors: cpuarm.c and cpuarm9.c include this, with ARM(name) for what the shared processor's files call
// themselves, BOARDS(name) for the functions of cpuarm.h, and the switches of arqulators/cpu/arm/arm.h.

#include "cpuarm.h"

#include "armjit.h"
#include "board.h"

#include <string.h>

enum {
	SLOTS = 4096,
	NEAR = 64,                 // a jump back by no more than this may be a loop that waits
	THUMB_TAKES = 3,
	CONTROL_KEPT = 0x000FF085, CONTROL_ONES = 0x78,  // the ARM946E-S's control register: the bits that can be written, and those that are ones
};

static struct ArcArm* self;
static struct ArcArmBus* bus;
static int64_t clock_, until_;
static bool rough;             // instructions take what MAME gives them
static uint32_t here;          // the instruction that runs
static bool turned;            // it jumped back a little
#define COMPILES (ARM_V5TE && ARM_JIT)
#if COMPILES
static uint8_t noCode[ARM_MAP];
uint8_t* armCode = noCode;
bool armJitOn = true;
static bool look;              // it is somewhere that compiled code may begin
#endif
static bool stored, asked;     // since the last such jump: memory got another value, or a board's function was asked whose answer may change

static inline uint32_t load(const uint8_t* p, int size) {
	return size == 4 ? p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24 : size == 2 ? p[0] | (uint32_t) p[1] << 8 : p[0];
}

static __attribute__((noinline)) uint32_t readOther(uint32_t address, int size) {
	unsigned const shift = (address & 3) * 8;
	uint32_t const mask = (size == 4 ? 0xFFFFFFFF : size == 2 ? 0xFFFFu : 0xFFu) << shift;
	bool const before = asked;
	asked = true;
	uint32_t const value = bus->readOther ? (bus->readOther(address & ~3u, mask) & mask) >> shift : 0;
	asked |= before;
	return value;
}

static inline uint32_t memoryRead(uint32_t address, int size) {  // aligned
	const struct ArcArmArea* const a = &bus->area[address >> 24];
	uint32_t const at = address & 0xFFFFFF;
	return at < a->size ? load(a->read + at, size) : readOther(address, size);
}

// What isn't aligned comes turned round, as an ARM7TDMI's bus gives it. (An ARM946E-S has a halfword from the address below instead.)
static uint32_t dataRead(uint32_t address, int size) {
	uint32_t const value = memoryRead(address & ~(uint32_t) (size - 1), size);
	unsigned const turn = size == 4 ? (address & 3) * 8 : size == 2 && !ARM_V5TE ? (address & 1) * 8 : 0;
	return turn ? value >> turn | value << (32 - turn) : value;
}

static void dataWrite(uint32_t address, uint32_t value, int size) {
	address &= ~(uint32_t) (size - 1);
	const struct ArcArmArea* const a = &bus->area[address >> 24];
	uint32_t const at = address & 0xFFFFFF;
	if (at < a->writes) {
		uint8_t* const p = a->write + at;
		stored |= load(p, size) != (size == 4 ? value : size == 2 ? value & 0xFFFF : value & 0xFF);
		p[0] = (uint8_t) value;
		if (size > 1) {
			p[1] = (uint8_t) (value >> 8);
		}
		if (size > 2) {
			p[2] = (uint8_t) (value >> 16), p[3] = (uint8_t) (value >> 24);
		}
#if COMPILES
		if (__builtin_expect(armCode[armCodeAt(address)], 0)) {
			armJitWritten(address, (unsigned) size);
		}
#endif
	} else if (bus->writeOther) {
		unsigned const shift = (address & 3) * 8;
		uint32_t const mask = size == 4 ? 0xFFFFFFFF : size == 2 ? 0xFFFFu : 0xFFu;
		stored = true;
		bus->writeOther(address & ~3u, (value & mask) << shift, mask << shift);
	}
}

static uint32_t cpuRead(struct ArcArmCpu* c, uint32_t address, int size, bool seq) {
	(void) c, (void) seq;
	clock_++;
	return dataRead(address, size);
}

static void cpuWrite(struct ArcArmCpu* c, uint32_t address, uint32_t value, int size, bool seq) {
	(void) c, (void) seq;
	clock_++;
	dataWrite(address, value, size);
}

static inline uint32_t fetch(struct ArcArmCpu* c, uint32_t address, bool thumb) {
	clock_++;
	c->fetchSeq = true;
	return memoryRead(address & (thumb ? ~1u : ~3u), thumb ? 2 : 4);
}

static inline void jumped(uint32_t to) {
	turned = here - to <= NEAR;
#if COMPILES
	look = true;
#endif
}

#if ARM_COPROCESSOR
// The system coprocessor. Its protection unit and caches change nothing that a program sees; the memories beside the core are left out: the programs
// that run here have none of them switched on.
static bool systemRead(uint32_t opcode, uint32_t* value) {
	bool const first = !(opcode & 0xEF);  // (opcode 2 and the second register both 0)
	*value = (opcode >> 8 & 15) != 15 ? 0 : (opcode >> 16 & 15) == 1 && first ? self->control : (opcode >> 16 & 15) ? 0
		: (opcode >> 5 & 7) == 1 ? 0x0F0D2112 : (opcode >> 5 & 7) == 2 ? 0x00140180 : 0x41059461;  // its caches' sizes, the memories' beside it, its name
	return (opcode >> 8 & 15) == 15;
}

static bool systemWrite(uint32_t opcode, uint32_t value) {
	unsigned const what = (opcode >> 16 & 15) << 8 | (opcode & 15) << 4 | (opcode >> 5 & 7);
	if (what == 0x100) {
		self->control = (value & CONTROL_KEPT) | CONTROL_ONES;
	} else if (what == 0x704 || what == 0x782) {
		self->waiting = 1;
		until_ = clock_;
	}
	return (opcode >> 8 & 15) == 15;
}
#endif

#define ARM_CTX struct ArcArmCpu*
#define ARM_CPU_TYPE struct ArcArmCpu
#define ARM_CPU(c) (c)
#define ARM_READ cpuRead
#define ARM_WRITE cpuWrite
#define ARM_FETCH fetch
#define ARM_IDLE(c) ((void) clock_++)
#define ARM_CODE16(c, address) memoryRead((address) & ~1u, 2)
#define ARM_CODE32(c, address) memoryRead((address) & ~3u, 4)
#define ARM_JUMPED(c, pc) jumped(pc)
#define ARM_FETCH_NEEDED(c, pc, thumb) true
#define ARM_BLOCK_ADDRESS(c, address) ((address) & ~3u)
#define ARM_IRQ_TAKEN(c, pc) ((void) 0)
#define ARM_CP_READ(c, opcode, value) systemRead(opcode, value)
#define ARM_CP_WRITE(c, opcode, value) systemWrite(opcode, value)
#define ARM_VECTOR_BASE(c) (self->control & 1 << 13 ? 0xFFFF0000 : 0)
#define ARM_INTERWORK(c) (!(self->control & 1 << 15))
#include "arm-psr.inc"
#include "arm-flags.inc"
#include "arm-decode.inc"
#include "arm-step.inc"
static struct Inst decoded[SLOTS];  // instructions that were decoded before, by their address

// What MAME lets an instruction take whose condition is met
static int roughly(const struct ArcArmCpu* c, const struct Inst* in) {
	uint32_t by = c->r[in->rs];
	switch (in->kind) {
	case I_ALU:
		return 1 + !in->op2.isImm + 2 * (in->rd == 15);
	case I_MEM:
		return in->size == 8 ? 3 : in->load ? 3 + 2 * (in->rd == 15) : 2;
	case I_BLOCK:
		return __builtin_popcount(in->list) + (in->load ? 2 + 2 * (in->list >> 15) : 1);
	case I_MUL:
	case I_MULL:
		by = by >> 31 && (in->kind == I_MUL || in->signedMul) ? 0 - by : by;
		return 1 + (in->kind == I_MULL) + in->accumulate + (by < 0x100 ? 1 : by < 0x10000 ? 2 : by < 0x1000000 ? 3 : 4);
	case I_SWP:
		return 4;
	case I_MRS:
	case I_MSR:
		return 1;
	default:
		return 3;
	}
}

// Runs one instruction, or takes an interrupt and runs the first of its handler.
static inline void step(struct ArcArm* p) {
	struct ArcArmCpu* const c = &p->cpu;
	int64_t const began = clock_;
	if (__builtin_expect(p->irq, 0) && !c->irqMasked) {
		ARM(takeIrq)(c);
	}
	bool const thumb = c->cpsr & PSR_T;
	uint32_t const width = thumb ? 2 : 4, opcode = c->prefetch[0];
	c->irqMasked = c->cpsr & PSR_I;  // (as it is before the instruction it decides whether an interrupt is taken after it)
	c->prefetch[0] = c->prefetch[1];
	c->r[15] += width;
	c->prefetch[1] = fetch(c, c->r[15], thumb);
	here = c->r[15] - 2 * width;
	struct Inst* const in = &decoded[here >> 1 & (SLOTS - 1)];
	if (__builtin_expect(in->address != here || in->opcode != opcode || in->thumb != thumb, 0)) {
		if (thumb) {
			ARM(decodeThumb)(in, here, (uint16_t) opcode);
		} else {
			ARM(decodeArm)(in, here, opcode);
		}
	}
	bool const met = in->cond == COND_AL || ARM(passes)(c->cpsr, in->cond);
	int const takes = !rough ? 0 : thumb ? THUMB_TAKES : met ? roughly(c, in) : 1;
	if (met) {
		ARM(stepExecute)(c, in);
	}
	clock_ = rough ? began + takes : clock_;
}

// A short loop that came round with nothing stored, nothing asked of the board that may change, and all registers as they were, will do the same until
// something happens: as many whole turns of it are passed over as there is time for.
static struct { uint32_t to, r[18]; int64_t clock; bool known; } loop;

static __attribute__((noinline)) void passOver(const struct ArcArmCpu* c) {
	_Static_assert(offsetof(struct ArcArmCpu, spsr) == 17 * sizeof(uint32_t), "the registers and both status registers lie together");
	uint32_t const to = c->r[15];
	turned = false;
	if (loop.to != to || stored || asked) {
		loop.known = stored = asked = false;
		loop.to = to;
		return;
	}
	if (loop.known && !memcmp(loop.r, c->r, sizeof(loop.r)) && until_ > clock_) {
		int64_t const once = clock_ - loop.clock;
		clock_ += (until_ - clock_) / once * once;
#if COMPILES
		armJitWaited((to - (c->cpsr & PSR_T ? 2 : 4)) | (c->cpsr & PSR_T ? 1 : 0));
#endif
	}
	memcpy(loop.r, c->r, sizeof(loop.r));
	loop.clock = clock_, loop.known = true;
}

#if COMPILES
// --- For compiled code ---

int64_t armLimit(void) {
	return until_;
}

bool armDue(void) {
	return (self->irq && !(self->cpu.cpsr & PSR_I)) || (self->fiq && !(self->cpu.cpsr & PSR_F));
}

uint32_t armLoad(uint32_t address, int size, uint32_t pc, int64_t clock) {
	here = pc, clock_ = clock;
	return dataRead(address, size);
}

void armStore(uint32_t address, uint32_t data, int size, uint32_t pc, int64_t clock) {
	here = pc, clock_ = clock;
	dataWrite(address, data, size);
}

uint32_t armOpcode(uint32_t pc, bool thumb) {
	return memoryRead(pc & (thumb ? ~1u : ~3u), thumb ? 2 : 4);
}

int armTakes(const struct Inst* in) {
	static const struct ArcArmCpu none;
	return in->thumb ? THUMB_TAKES : roughly(&none, in);
}

bool armExecute(const struct Inst* in, int64_t* clock) {
	struct ArcArmCpu* const c = &self->cpu;
	uint32_t const width = in->thumb ? 2 : 4, behind = in->address + 2 * width, state = c->cpsr & 0xFF;
	c->irqMasked = c->cpsr & PSR_I;
	c->r[15] = behind;
	c->prefetch[0] = armOpcode(in->address + width, in->thumb), c->prefetch[1] = armOpcode(behind, in->thumb);
	c->fetchSeq = true;
	here = in->address, turned = false;
	clock_ = *clock + 1;
	int const takes = in->thumb ? THUMB_TAKES : roughly(c, in);
	ARM(stepExecute)(c, in);
	clock_ = *clock += takes;
	return !turned && c->r[15] == behind && (c->cpsr & 0xFF) == state && in->kind != I_COPROC;
}
#endif

static void enter(struct ArcArm* p, struct ArcArmBus* b) {
	self = p, bus = b;
	clock_ = p->clock;
	rough = ARM_V5TE || arcMameLike;
	loop.to = 1, loop.known = false;  // (others may have changed what a loop looks at)
}

static void leave(void) {
	self->clock = clock_;
	self->cpu.fetchSeq = true;     // (this bus doesn't ask, so that the state is the same however it was reached)
	self = NULL;
}

// The fast interrupt comes at 1C, and masks both.
static void takeFiq(struct ArcArmCpu* c) {
	uint32_t const width = c->cpsr & PSR_T ? 2 : 4;
	int64_t const began = clock_;
	fetch(c, c->r[15] + width, width == 2);
	ARM(stepException)(c, MODE_FIQ, 0x1C, c->r[15] - width + 4);
	c->cpsr |= PSR_F;
	clock_ = rough ? began : clock_;
}

void BOARDS(Reset)(struct ArcArm* p, struct ArcArmBus* b) {
	enter(p, b);
	struct ArcArmCpu* const c = &p->cpu;
	memset(c, 0, sizeof(*c));
	p->control = CONTROL_ONES;
	p->waiting = 0;
	c->mode = MODE_SUPERVISOR;
	c->cpsr = MODE_SUPERVISOR | PSR_I | PSR_F;
	ARM(stepReload)(c);
	leave();
}

void BOARDS(Power)(struct ArcArm* p, struct ArcArmBus* b) {
	memset(p, 0, sizeof(*p));
	for (unsigned i = 0; i < SLOTS; i++) {
		decoded[i].address = 1;  // (which no instruction has)
	}
#if COMPILES
	armJitForget();
#endif
	BOARDS(Reset)(p, b);
	p->clock = 0;
}

void BOARDS(Run)(struct ArcArm* p, struct ArcArmBus* b, int64_t until) {
	if (p->clock >= until) {
		return;
	}
	if (p->held || (p->waiting && !p->irq && !p->fiq)) {
		p->clock = until;
		return;
	}
	enter(p, b);
	p->waiting = 0;
	until_ = until;
#if COMPILES
	look = true;
#endif
	while (clock_ < until_) {
		if (__builtin_expect(p->fiq, 0) && !(p->cpu.cpsr & PSR_F)) {
			takeFiq(&p->cpu);
			p->fiq = !bus->fiqPulse;
		}
#if COMPILES
		if (look) {
			bool ran = false;
			p->clock = clock_;
			look = armJitRun(p, b, &ran);
			clock_ = p->clock;
			if (ran) {
				stored = asked = true, turned = loop.known = false;
				continue;
			}
		}
#endif
		step(p);
		if (__builtin_expect(turned, 0)) {
			passOver(&p->cpu);
		}
	}
	clock_ = p->waiting && !p->irq && !p->fiq && clock_ < until ? until : clock_;
	leave();
}

int64_t BOARDS(Now)(void) {
	return clock_;
}

uint32_t BOARDS(Pc)(void) {
	return here;
}

void BOARDS(Stop)(void) {
	until_ = clock_;
}

void BOARDS(Steady)(void) {
	asked = false;  // (readOther puts back what was asked before)
}

void BOARDS(Frame)(struct ArcArm* p, int64_t cycles) {
	p->clock -= cycles;
}

void BOARDS(Loaded)(struct ArcArm* p, struct ArcArmBus* b) {
	p->clock = p->clock < 0 || p->clock > 100000 ? 0 : p->clock;
	p->irq = p->irq != 0, p->fiq = p->fiq != 0, p->held = p->held != 0, p->waiting = p->waiting != 0;
	p->control = (p->control & CONTROL_KEPT) | CONTROL_ONES;
	enter(p, b);
	ARM(Loaded)(&p->cpu);
#if COMPILES
	armJitLoaded();
#endif
	leave();
}

void BOARDS(Mapped)(void) {
#if COMPILES
	armJitLoaded();
#endif
}

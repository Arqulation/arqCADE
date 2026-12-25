/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Every board's 68000s, on one compiled copy of Arqulators' (cpu/m68k). The one that runs is kept in `cpu`,
// where the compiler can reach it directly; running another swaps the registers.

#include "board.h"

#include <setjmp.h>
#include <string.h>

static struct M68000 cpu;
static struct Arc68k* self;
static struct Arc68kBus* bus;
static const uint8_t* const* data_;     // the pages that data is read from now, and the program
static const uint8_t* const* program_;
static uint8_t* const* write_;          // and those that data is written to
static int64_t clock_, until_;
static bool stopped;
static uint16_t last;  // the last word on the data bus, what a read that nothing answers gives
static jmp_buf fault;

// A program that waits goes round a short loop that only reads memory. Nothing else runs while a processor does, so that once a round has left everything
// as it was, without a write and without asking the board, all further ones up to the end of the run do too: they are skipped.
static struct {
	struct M68000 cpu;  // at the branch back, a round ago,
	int64_t clock;      // and when that was
	uint32_t at;        // where that branch is
	bool whole;         // cpu and clock are of this loop
	bool busy;          // something was written or asked since
} turn;
enum { NOWHERE = 1 };

// MAME's 68000 can stop for the other devices between two bus cycles of an instruction, where this one always finishes it. Beside MAME (in the MAME-like
// mode) what the last instruction of a run writes after the run's end is therefore put off until the next run: it shows where a program writes while the
// picture is drawn. The instructions that may be the last find no pages to write to, so that nothing has to be looked at for the others.
static uint8_t* const none[ARC_68K_PAGES];
static int64_t end_;                                             // the run's end
enum { BUS = 4, LONGEST = 256, PUTS = sizeof(self->put) / sizeof(self->put[0]) };  // the cycles of an access, and more than any instruction takes

static inline uint16_t pageRead(const uint8_t* const* pages, unsigned upper, unsigned lower, uint32_t address) {
	const uint8_t* const page = pages[address >> ARC_68K_PAGE];
	uint16_t data;
	if (__builtin_expect(page != NULL, 1)) {
		memcpy(&data, page + (address & ((1 << ARC_68K_PAGE) - 2)), 2);
	} else {
		self->bus = last, turn.busy = true;
		data = bus->readOther ? bus->readOther(address & ~1u, (uint16_t) ((upper ? 0xFF00 : 0) | (lower ? 0x00FF : 0))) : 0xFFFF;
	}
	return last = data;
}

static inline uint16_t programRead(uint32_t address) {
	if (__builtin_expect(program_[address >> ARC_68K_PAGE] == NULL, 0) && bus->encrypted && bus->opcodes) {
		bus->fetch[address >> ARC_68K_PAGE] = bus->opcodes(address >> ARC_68K_PAGE);
	}
	return pageRead(program_, 1, 1, address);
}

static inline uint16_t busRead(unsigned upper, unsigned lower, uint32_t address) {
	return pageRead(data_, upper, lower, address);
}

static inline void pageWrite(uint8_t* page, unsigned upper, unsigned lower, uint32_t address, uint16_t data) {
	uint8_t* const at = page + (address & ((1 << ARC_68K_PAGE) - 2));
	if (upper & lower) {
		memcpy(at, &data, 2);
	} else {
		uint16_t word;
		memcpy(&word, at, 2);
		word = (uint16_t) (upper ? (word & 0x00FF) | (data & 0xFF00) : (word & 0xFF00) | (data & 0x00FF));
		memcpy(at, &word, 2);
	}
}

static void otherWrite(unsigned upper, unsigned lower, uint32_t address, uint16_t data) {
	if (write_ == none) {
		if (clock_ - BUS >= end_ && self->puts < PUTS) {
			self->put[self->puts++] = (struct Arc68kPut) { address | (uint32_t) upper << 31 | (uint32_t) lower << 30, data, (uint16_t) (clock_ - BUS - end_) };
			return;
		}
		uint8_t* const page = bus->write[address >> ARC_68K_PAGE];
		if (page) {
			pageWrite(page, upper, lower, address, data);
			return;
		}
	}
	if (bus->writeOther) {
		bus->writeOther(address & ~1u, data, (uint16_t) ((upper ? 0xFF00 : 0) | (lower ? 0x00FF : 0)));
	}
}

static inline void busWrite(unsigned upper, unsigned lower, uint32_t address, uint16_t data) {
	uint8_t* const page = write_[address >> ARC_68K_PAGE];
	last = data, turn.busy = true;
	if (__builtin_expect(page != NULL, 1)) {
		pageWrite(page, upper, lower, address, data);
	} else {
		otherWrite(upper, lower, address, data);
	}
}

// An autovectored interrupt's acknowledge is a 6800 bus cycle (Motorola's M68000 User's Manual, 5.1.4 and
// appendix B): the 68000 waits for its E clock, which is low for 6 of its cycles and high for 4, to fall, then
// takes a whole period of it. (In MAME it falls when the cycles since the start can be divided by 10, and what follows
// is five cycles.)
static inline void acknowledge(int level) {
	if (bus->vector) {
		clock_ += 4;  // (whatever asked for it answers at once, with a vector's number)
		return;
	}
	unsigned const e = (unsigned) ((clock_ + self->phase) % 10);
	clock_ += arcMameLike ? (10 - e) % 10 + 9 : (15 - e) % 10 + 10;
	if (bus->acknowledge) {
		bus->acknowledge(level);
	}
}

#define m68k cpu
#define M68K_IDLE(clocks) (clock_ += (clocks))
#define M68K_WAIT(clocks) (clock_ += (clocks))
#define M68K_READ(upper, lower, address, data) busRead((upper), (lower), (address) & 0xFFFFFF)
#define M68K_WRITE(upper, lower, address, data) busWrite((upper), (lower), (address) & 0xFFFFFF, (data))
#define M68K_FETCH(address) programRead(address)
#define M68K_LOCKABLE 1
#define M68K_ADDRESS_ERROR() longjmp(fault, 1)
#define M68K_SPLIT
#define M68K_IACK(level) acknowledge((int) (level))
#define M68K_FRAME(vector) do { if (bus->isTen) { m_push(Word, (vector) << 2); } } while (0)
#define M68K_VECTORS (bus->isTen ? self->vectors : 0)
#include "m68k.inc"

// --- The MC68010 ---
//
// It is the 68000 with a word more in an exception's frame, a register that says where the vectors are, a few instructions more, and other times
// for some (Motorola's M68000 Family User's Manual, section 9; the manual only gives the longest time for multiplications and divisions: theirs are
// MAME's). Its loop mode, in which a DBcc behind one short instruction stops fetching both, isn't here: such loops take as long as in MAME.

enum { TEN_OWN = 64, TEN_CLR = TEN_OWN, TEN_FROM_SR, TEN_FROM_CCR, TEN_MOVEC, TEN_MOVES, TEN_RTD, TEN_RTE, TEN_MULTIPLY, TEN_DIVIDE, TEN_BCC, TEN_DBCC,
	TEN_SCC };
enum { TEN_INTERRUPT = 46, VECTOR_FORMAT = 14, LONG_FRAME = 29 * 2 };  // (an interrupt's cycles; the frame of an address error)
static int8_t tenOf[65536];      // what an opcode is to it: how many cycles more than the 68000 it takes, or one of the above
static int64_t begun_, waited_;  // when the instruction began, and how long the board has held it up

static bool tenTakes(int kind, unsigned mode, unsigned reg) {  // whether this may be the operand of such an opcode
	bool const isMemory = mode >= 2 && (mode < 7 || reg < 2);
	switch (kind) {
	case TEN_CLR: case TEN_MOVES: return isMemory;
	case TEN_SCC: return !mode;
	case TEN_MULTIPLY: case TEN_DIVIDE: return mode != 1 && (mode < 7 || reg < 5);
	default: return !mode || isMemory;
	}
}

static void tenTable(void) {
	static const struct { uint16_t value, mask; int8_t kind; } rules[] = {
		{ 0x0080, 0xFFF8, -2 }, { 0x0480, 0xFFF8, -2 }, { 0x0680, 0xFFF8, -2 }, { 0x0A80, 0xFFF8, -2 }, { 0x0C80, 0xFFF8, -2 },  // long words in a register
		{ 0xD180, 0xF1F8, -2 }, { 0x9180, 0xF1F8, -2 }, { 0xB180, 0xF1F8, -2 },
		{ 0x003C, 0xFFFF, -4 }, { 0x007C, 0xFFFF, -4 }, { 0x023C, 0xFFFF, -4 }, { 0x027C, 0xFFFF, -4 }, { 0x0A3C, 0xFFFF, -4 }, { 0x0A7C, 0xFFFF, -4 },
		{ 0x5048, 0xF1F8, -4 }, { 0x5148, 0xF1F8, -4 }, { 0x4E60, 0xFFF0, 2 },
		{ 0x4200, 0xFFC0, TEN_CLR }, { 0x4240, 0xFFC0, TEN_CLR }, { 0x4280, 0xFFC0, TEN_CLR },
		{ 0x40C0, 0xFFC0, TEN_FROM_SR }, { 0x42C0, 0xFFC0, TEN_FROM_CCR }, { 0x4E7A, 0xFFFE, TEN_MOVEC },
		{ 0x0E00, 0xFFC0, TEN_MOVES }, { 0x0E40, 0xFFC0, TEN_MOVES }, { 0x0E80, 0xFFC0, TEN_MOVES }, { 0x4E74, 0xFFFF, TEN_RTD }, { 0x4E73, 0xFFFF, TEN_RTE },
		{ 0xC0C0, 0xF1C0, TEN_MULTIPLY }, { 0xC1C0, 0xF1C0, TEN_MULTIPLY }, { 0x80C0, 0xF1C0, TEN_DIVIDE }, { 0x81C0, 0xF1C0, TEN_DIVIDE },
		{ 0x50C8, 0xF0F8, TEN_DBCC }, { 0x50C0, 0xF0C0, TEN_SCC },
	};
	for (unsigned op = 0; op < 65536; op++) {
		unsigned const mode = op >> 3 & 7, reg = op & 7;
		for (unsigned i = 0; i < sizeof(rules) / sizeof(rules[0]); i++) {
			if ((op & rules[i].mask) == rules[i].value && (rules[i].mask & 0x38 || tenTakes(rules[i].kind, mode, reg))) {
				tenOf[op] = rules[i].kind;
			}
		}
		if ((op & 0xF1C0) == 0x0180 && tenTakes(TEN_CLR, mode, reg)) {
			tenOf[op] = 2;                                  // BCLR in memory, the bit's number in a register
		} else if ((op & 0xF1C0) == 0x4180 && tenTakes(TEN_DIVIDE, mode, reg)) {
			tenOf[op] = -2;                                 // CHK
		} else if ((op & 0xF1C0) == 0x2100 && (mode < 7 || reg < 5)) {
			tenOf[op] = 2;                                  // a long word pushed
		} else if (op >> 12 == 6 && (op >> 8 & 15) > 1) {
			tenOf[op] = TEN_BCC;
		}
	}
}

// The time that a word's operand takes, by its mode (7's five kinds as 7 to 11)
static const uint8_t tenOperand[12] = { 0, 0, 4, 4, 6, 8, 10, 8, 12, 8, 10, 4 };

static void tenWrite(struct M68kEa* to, unsigned size, uint32_t data) {  // without the 68000's read before it
	m_fetch(size, to);
	if (to->mode == AddressRegisterIndirectWithPreDecrement) {
		m_idle(2);
	}
	m_prefetch();
	m_writeEa(size, 0, to, data);
}

static void tenControl(bool isWrite) {                   // MOVEC
	uint16_t const word = cpu.r.irc;
	uint32_t* const reg = word & 0x8000 ? &cpu.r.a[word >> 12 & 7] : &cpu.r.d[word >> 12 & 7];
	unsigned const which = word & 0xFFF;
	if (!m_supervisor()) {
		return;
	}
	if (which > 1 && which != 0x800 && which != 0x801) {
		m_exception(Exception_Illegal, Vector_IllegalInstruction, 0);
		return;
	}
	if (!isWrite) {
		*reg = which < 2 ? self->codes[which] : which == 0x800 ? cpu.r.sp : self->vectors;
	} else if (which < 2) {
		self->codes[which] = *reg & 7;
	} else if (which == 0x800) {
		cpu.r.sp = *reg;
	} else {
		self->vectors = *reg;
	}
	m_idle(isWrite ? 2 : 4);
	m_prefetch();
	m_prefetch();
}

static void tenSpace(struct M68kEa* ea, unsigned size) {  // MOVES: on our boards all function codes reach the same memory
	if (!m_supervisor()) {
		return;
	}
	uint32_t const word = m_extension(Word);
	uint32_t* const reg = word & 0x8000 ? &cpu.r.a[word >> 12 & 7] : &cpu.r.d[word >> 12 & 7];
	m_idle(6);
	if (word & 0x800) {
		tenWrite(ea, size, *reg);
		return;
	}
	uint32_t const data = m_readEa(size, 0, 0, ea);
	*reg = word & 0x8000 ? (uint32_t) m_sign(size, data) : (*reg & ~m_mask(size)) | data;
	m_prefetch();
}

static void tenReturn(void) {                            // RTE
	if (!m_supervisor()) {
		return;
	}
	uint32_t const stack = cpu.r.a[7], status = m_pop(Word), pc = m_pop(Long), format = m_pop(Word) >> 12;
	if (format && format != 8) {
		cpu.r.a[7] = stack;
		m_exception(Exception_Illegal, VECTOR_FORMAT, 0);
		return;
	}
	cpu.r.a[7] += format ? LONG_FRAME - 8 : 0;
	cpu.r.pc = pc;
	m_writeSR(status);
	m_prefetch();
	m_prefetch();
}

static void tenOwn(uint16_t op, int kind) {
	struct M68kEa ea = m_ea(op >> 3 & 7, op & 7);
	unsigned const size = op >> 6 & 3;
	cpu.r.ird = op;
	switch (kind) {
	case TEN_CLR:
		tenWrite(&ea, size, 0);
		cpu.r.c = cpu.r.v = cpu.r.n = 0, cpu.r.z = 1;
		break;
	case TEN_FROM_SR:
		if (m_supervisor()) {
			tenWrite(&ea, Word, m_readSR());
		}
		break;
	case TEN_FROM_CCR: tenWrite(&ea, Word, m_readCCR()); break;
	case TEN_MOVEC: tenControl(op & 1); break;
	case TEN_MOVES: tenSpace(&ea, size); break;
	case TEN_RTD: {
		uint32_t const more = (uint32_t) (int16_t) cpu.r.irc;
		cpu.r.pc = m_pop(Long);
		cpu.r.a[7] += more;
		m_prefetch();
		m_prefetch();
		break;
	}
	case TEN_RTE: tenReturn(); break;
	case TEN_MULTIPLY:
		m68kInstruction();
		clock_ = begun_ + waited_ + tenOperand[ea.mode] + (op & 0x100 ? 32 : 30);
		break;
	case TEN_DIVIDE: {
		uint32_t const pc = cpu.r.pc;
		m68kInstruction();
		if (cpu.r.pc - pc <= 6 && (!cpu.r.v || arcMameLike)) {  // (not one by zero, nor one whose result is too large, which it sees at once)
			clock_ = begun_ + waited_ + tenOperand[ea.mode] + (op & 0x100 ? 122 : 108);
		}
		break;
	}
	case TEN_BCC: {
		bool const isTaken = m_condition(op >> 8);
		m68kInstruction();
		clock_ -= isTaken ? 0 : 2;
		break;
	}
	case TEN_DBCC: {
		bool const isDone = m_condition(op >> 8), isLast = !(cpu.r.d[op & 7] & 0xFFFF);
		m68kInstruction();
		clock_ += isDone ? -2 : isLast ? 2 : 0;
		break;
	}
	default: {                                           // Scc
		bool const isTrue = m_condition(op >> 8);
		m68kInstruction();
		clock_ -= isTrue ? 2 : 0;
		break;
	}
	}
}

static void tenRun(void) {
	while (clock_ < until_) {
		begun_ = clock_, waited_ = 0;
		if (__builtin_expect(self->irq > cpu.r.i || self->unmasked, 0) && !cpu.r.halt) {
			int const level = self->unmasked ? 7 : self->irq;
			self->unmasked = 0;
			m68kInterrupt(bus->vector ? (uint32_t) bus->vector(level) : Vector_Level1 + (uint32_t) level - 1, (uint32_t) level);
			clock_ = arcMameLike ? begun_ + TEN_INTERRUPT : clock_ - 2;
			continue;
		}
		if (cpu.r.stop || cpu.r.halt) {
			clock_ = until_;
			break;
		}
		if (__builtin_expect(bus->resets != NULL, 0) && cpu.r.ir == 0x4E70 && cpu.r.s) {
			bus->resets();
		}
		uint16_t const op = cpu.r.ir;
		int const kind = tenOf[op];
		if (__builtin_expect(cpu.r.fault, 0)) {
			m68kInstruction();
		} else if (kind < TEN_OWN) {
			m68kInstruction();
			clock_ += kind;
		} else {
			tenOwn(op, kind);
		}
	}
}

void arc68kMap(struct Arc68kBus* b, uint32_t start, uint32_t end, const void* read, void* write) {
	arcPagesOf(b->write, ARC_68K_PAGE, ARC_68K_PAGES);
	for (uint32_t page = start >> ARC_68K_PAGE; page <= end >> ARC_68K_PAGE; page++) {
		size_t const at = (size_t) (page - (start >> ARC_68K_PAGE)) << ARC_68K_PAGE;
		b->read[page] = read ? (const uint8_t*) read + at : NULL;
		b->write[page] = write ? (uint8_t*) write + at : NULL;
	}
}

void arc68kEncrypted(struct Arc68kBus* b, const void* opcodes, uint32_t size) {
	b->encrypted = true;
	memcpy(b->fetch, b->read, sizeof(b->fetch));
	for (uint32_t page = 0; page < size >> ARC_68K_PAGE; page++) {
		b->fetch[page] = (const uint8_t*) opcodes + ((size_t) page << ARC_68K_PAGE);
	}
}

static void enter(struct Arc68k* p, struct Arc68kBus* b) {
	self = p, bus = b;
	data_ = b->read, program_ = b->encrypted ? b->fetch : b->read, write_ = b->write;
	cpu = p->cpu, clock_ = p->clock, last = p->bus;
}

static void leave(void) {
	self->cpu = cpu, self->clock = clock_, self->bus = last;
}

void arc68kPower(struct Arc68k* p, struct Arc68kBus* b) {
	memset(p, 0, sizeof(*p));
	if (b->isTen && !tenOf[0x4E73]) {
		tenTable();
	}
	enter(p, b);
	m68kPower();
	leave();
	arc68kReset(p, b);
}

void arc68kReset(struct Arc68k* p, struct Arc68kBus* b) {
	enter(p, b);
	p->puts = 0;
	if (!cpu.r.s) {
		uint32_t const user = cpu.r.a[7];
		cpu.r.a[7] = cpu.r.sp;
		cpu.r.sp = user;
	}
	cpu.r.s = 1, cpu.r.t = 0, cpu.r.i = 7;
	p->vectors = 0, p->codes[0] = p->codes[1] = 0;
	cpu.r.stop = cpu.r.reset = cpu.r.fault = cpu.r.faulting = cpu.r.halt = false;
	// (The reset's vectors are read as the program is, all the others as data.)
	cpu.r.a[7] = (uint32_t) programRead(0) << 16 | programRead(2);
	cpu.r.pc = (uint32_t) programRead(4) << 16 | programRead(6);
	clock_ += arcMameLike ? 26 : 40;  // (the manual's table 8-14: 40 cycles to the first instruction; in MAME they are 34, with the two that follow)
	if (!setjmp(fault)) {
		m_prefetch();
		m_prefetch();
	}
	leave();
}

// Whether an instruction's operand is relative to the program counter. The processor reads such an operand as it does
// the program (its function code says so), which is what a chip that decrypts the program goes by. (Lines A and F and
// the instructions without an operand there read nothing but their exceptions' vectors.)
static inline bool readsProgram(uint16_t opcode) {
	return (opcode & 0x3E) == 0x3A && 0x7B3F >> (opcode >> 12) & 1;
}

// An instruction of an FD1094, whose key some change as they run: returning from an interrupt before it fetches anything,
// and comparing D0 with a long word that ends in ffff between that word and what comes next, both words of which are
// read again here with the new key.
static void keyedInstruction(void) {
	bool const compare = cpu.r.ir == 0x0C80;
	uint16_t const word = cpu.r.irc;
	if (compare && programRead(cpu.r.pc & 0xFFFFFE) == 0xFFFF) {
		m68kInstruction();
		bus->key(word);
		cpu.r.ir = programRead((cpu.r.pc - 4) & 0xFFFFFE);
		cpu.r.irc = programRead((cpu.r.pc - 2) & 0xFFFFFE);
		return;
	}
	if (cpu.r.ir == 0x4E73 && cpu.r.s) {
		bus->key(ARC_68K_KEY_RETURN);
	}
	m68kInstruction();
}

static inline void instruction(void) {
	if (__builtin_expect(bus->resets != NULL, 0) && cpu.r.ir == 0x4E70 && cpu.r.s) {
		bus->resets();
	}
	if (__builtin_expect(bus->key != NULL, 0)) {
		keyedInstruction();  // (it won't run an instruction that reads its program as data)
	} else if (__builtin_expect(bus->encrypted, 0)) {
		data_ = readsProgram(cpu.r.ir) ? bus->fetch : bus->read;
		m68kInstruction();
		data_ = bus->read;
	} else {
		m68kInstruction();
	}
}

static inline bool branchesBack(void) {
	return cpu.r.ir >> 12 == 6 && (cpu.r.ir & 0xFF ? cpu.r.ir & 0x80 : cpu.r.irc & 0x8000);
}

static void turnEnds(void) {
	if (turn.at != cpu.r.pc || turn.busy) {
		turn.at = cpu.r.pc, turn.whole = turn.busy = false;
	} else if (turn.whole && !memcmp(&turn.cpu, &cpu, sizeof(cpu))) {
		int64_t const length = clock_ - turn.clock;
		clock_ += (until_ - 1 - clock_) / length * length;
		turn.whole = false;
	} else {
		memcpy(&turn.cpu, &cpu, sizeof(cpu));
		turn.clock = clock_, turn.whole = true;
	}
}

static inline uint8_t past(int64_t clock, int64_t until) {
	return (uint8_t) (clock - until < 255 ? clock - until : 255);
}

enum { TRAP = 0x4E40 };  // (an interrupt ends as this instruction does)

// Up to when an instruction still sees an interrupt, in cycles before its end; what comes later waits for the next one. The processor looks at its lines
// at the start of an instruction's last bus cycle, or of its last two cycles where it ends without the bus. As MAME's stops for the other devices only after
// a bus cycle, what has come since the one before that isn't seen either. (Only to compare with MAME: the MAME-like mode.)
static unsigned blind(unsigned op, unsigned took) {
	enum { BUS = 4, TWO = 2 };
	static const uint8_t reach[12] = { 0, 0, 4, 4, 6, 8, 10, 8, 12, 8, 10, 4 };  // what it takes to fetch a word by each mode, those of mode 7 last
	unsigned const mode = op >> 3 & 7, how = mode < 7 ? mode : 7 + (op & 7) % 5, size = op >> 6 & 7;
	bool const registers = mode < 2, constant = how == 11;
	unsigned const alone = took > BUS ? took - BUS : BUS;  // one fetch, and the rest without the bus
	unsigned const operand = registers ? alone : constant ? took - 3 * BUS : TWO;  // of a long word, where what is done with it comes after the last fetch
	switch (op >> 12) {
	case 0x0:
		if (op & 0x100) {
			return mode ? BUS : alone;
		} else if (mode) {
			return BUS;
		}
		return op >> 8 == 8 ? took - 2 * BUS : size == 2 ? took - 3 * BUS : BUS;
	case 0x4:
		if ((op & 0xF9F8) == 0x4080 || (op & 0xFFF8) == 0x40C0 || (op & 0xFFF8) == 0x4800) {
			return TWO;
		}
		return ((op & 0xF1C0) == 0x41C0 && (how == 6 || how == 10)) || (op & 0xFFF0) == 0x4E40 ? BUS + TWO : BUS;
	case 0x5:
		return registers && (size & 3) != 3 ? alone : (op & 0xF8) == 0xC0 ? alone : BUS;
	case 0x6:
		return (op & 0xFF) && took == 2 * BUS ? took : BUS;  // (a short branch that isn't taken)
	case 0x8:
		return size == 2 ? operand : size == 3 || size == 7 ? took - reach[how] : size == 4 && !mode ? alone : BUS;
	case 0x9: case 0xD:
		return size == 2 ? operand : size == 7 ? (registers || constant ? BUS : TWO) : size == 6 && !mode ? alone : BUS;
	case 0xB:
		return size == 2 ? operand : size == 3 || size == 7 ? TWO : size == 6 && !mode ? alone : BUS;
	case 0xC:
		return size == 2 ? operand : size == 3 || size == 7 ? took - BUS - reach[how] : (size == 4 && !mode) || (size == 5 && registers) || (size == 6 && mode == 1) ? alone : BUS;
	case 0xE:
		return (size & 3) == 3 ? BUS : alone;
	case 0xA: case 0xF:
		return BUS + TWO;
	default:
		return BUS;
	}
}

// What its last instruction had yet to write when the run before ended
static void putRest(struct Arc68k* p, struct Arc68kBus* b, int64_t until) {
	enter(p, b);
	uint16_t const data = last;
	int64_t at = clock_;
	unsigned n = 0;
	for (; n < p->puts && at - p->put[n].early < until; n++) {
		const struct Arc68kPut* const w = &p->put[n];
		int64_t const now = clock_ = at - w->early + BUS;
		busWrite(w->address >> 31, w->address >> 30 & 1, w->address & 0xFFFFFF, w->data);
		at += clock_ - now;  // (what the board made it wait)
	}
	p->puts -= n;
	memmove(p->put, p->put + n, p->puts * sizeof(p->put[0]));
	clock_ = at, last = data;
	leave();
	self = NULL;
}

void arc68kRun(struct Arc68k* p, struct Arc68kBus* b, int64_t until) {
	if (__builtin_expect(p->puts, 0)) {
		putRest(p, b, until);
	}
	if (p->clock >= until) {
		p->over = past(p->clock, until);
		return;
	}
	if (p->held) {
		p->clock = until;
		return;
	}
	enter(p, b);
	bool const beside = arcMameLike;
	until_ = beside ? until - LONGEST : until, end_ = until, stopped = false, turn.at = NOWHERE;
	setjmp(fault);  // an address error comes back here, its exception due before the next instruction
	int64_t before = clock_;
	data_ = bus->read;
	if (bus->isTen) {
		until_ = until;
		tenRun();
		leave();
		self = NULL;
		return;
	}
	if (beside && !stopped && clock_ >= until_) {
		until_ = until, write_ = none;
	}
	if (__builtin_expect(self->later, 0)) {
		self->later = 0;
		instruction();
	}
	for (;;) {
		while (clock_ < until_) {
			before = clock_;
			if (__builtin_expect(self->irq > cpu.r.i || self->unmasked, 0) && !cpu.r.halt) {
				int const level = self->unmasked ? 7 : self->irq;
				self->unmasked = 0;
				if (bus->key) {
					bus->key(ARC_68K_KEY_INTERRUPT);
				}
				m68kInterrupt(bus->vector ? (uint32_t) bus->vector(level) : Vector_Level1 + (uint32_t) level - 1, (uint32_t) level);
				cpu.r.ird = TRAP;
				continue;
			}
			if (cpu.r.stop || cpu.r.halt) {
				clock_ = until_;
				break;
			}
			if (__builtin_expect(branchesBack() && !bus->key, 0)) {  // (an FD1094's key may change in a round)
				turnEnds();
				before = clock_;
			}
			instruction();
		}
		if (!beside || stopped || write_ == none) {
			break;
		}
		until_ = until, write_ = none;
	}
	self->over = past(clock_, until_), self->took = past(clock_, before);
	for (unsigned i = 0; i < self->puts; i++) {
		self->put[i].early = (uint16_t) (clock_ - end_ - self->put[i].early);
	}
	leave();
	self = NULL;
}

uint32_t arc68kPc(void) {
	return cpu.r.pc;
}

// (In MAME an access is made at the start of its bus cycle, and here at its end; and its 68010 counts an instruction's cycles behind it.)
int64_t arc68kNow(void) {
	if (!arcMameLike) {
		return clock_;
	}
	return bus && bus->isTen ? begun_ : clock_ >= BUS ? clock_ - BUS : clock_;
}

void arc68kStop(void) {
	until_ = clock_, stopped = true;
}

void arc68kWait(unsigned cycles) {
	clock_ += cycles, waited_ += cycles;
}

void arc68kIrq(struct Arc68k* p, int level) {
	if (level != p->irq) {
		p->later = arcMameLike && p != self && level > p->irq && p->over < blind(p->cpu.r.ird, p->took) && !p->cpu.r.stop && !p->cpu.r.halt;
	}
	p->unmasked |= level == 7 && p->irq != 7;
	p->irq = level;
}

void arc68kFrame(struct Arc68k* p, int64_t cycles) {
	p->clock -= cycles;
	p->phase = (uint32_t) ((p->phase + cycles) % 10);
}

void arc68kLoaded(struct Arc68k* p) {
	cpu = p->cpu;
	m68kLoaded();
	p->cpu = cpu;
	p->phase %= 10;
	p->irq &= 7, p->unmasked &= 1, p->later &= 1, p->puts = p->puts <= PUTS ? p->puts : 0;
	p->codes[0] &= 7, p->codes[1] &= 7;
	p->clock = p->clock < -2 || p->clock > 100000 ? 0 : p->clock;  // (it may stop two cycles before a frame's end: slices.h)
}

uint8_t arc68kByteRead(struct Arc68kBus* b, uint32_t address) {
	const uint8_t* const page = b->read[address >> ARC_68K_PAGE];
	uint16_t word;
	if (page) {
		memcpy(&word, page + (address & ((1 << ARC_68K_PAGE) - 2)), 2);
	} else {
		word = b->readOther ? b->readOther(address & ~1u, address & 1 ? 0x00FF : 0xFF00) : 0xFFFF;
	}
	return (uint8_t) (address & 1 ? word : word >> 8);
}

void arc68kByteWrite(struct Arc68kBus* b, uint32_t address, uint8_t data) {
	uint8_t* const page = b->write[address >> ARC_68K_PAGE];
	if (page) {
		uint8_t* const at = page + (address & ((1 << ARC_68K_PAGE) - 2));
		uint16_t word;
		memcpy(&word, at, 2);
		word = (uint16_t) (address & 1 ? (word & 0xFF00) | data : (word & 0x00FF) | data << 8);
		memcpy(at, &word, 2);
	} else if (b->writeOther) {
		b->writeOther(address & ~1u, (uint16_t) (data << 8 | data), address & 1 ? 0x00FF : 0xFF00);
	}
}

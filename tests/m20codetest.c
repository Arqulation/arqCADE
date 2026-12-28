/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What m20code.h says of each instruction, against the processor itself: every opcode, with random words behind it. Where it goes on, its clocks and its
// bus cycles have to be the same. m20codetest [TURNS]

#include "../src/m20code.h"
#include "m68020.h"

#include <stdio.h>
#include <stdlib.h>

static struct M68020 cpu;
static uint8_t memory[0x10000];
static unsigned idle, cycles, traps;
static uint32_t number = 1;
static uint32_t any(void) {
	number ^= number << 13, number ^= number >> 17, number ^= number << 5;
	return number;
}
static uint32_t read(unsigned size, uint32_t a) {
	(void) size;
	cycles++, traps += (a & ~0x3FFu) == 0x7000;
	return (any() & 0xFFFF) & (size == 1 ? 0xFF : 0xFFFF);
}
static uint32_t fetch(uint32_t a) {
	uint16_t w[2];
	memcpy(w, memory + (a & 0xFFFC), 4);
	return (uint32_t) w[0] << 16 | w[1];
}
#define m68020 cpu
#define M68020_IDLE(clocks) ((void) (idle += (unsigned) (clocks)))
#define M68020_READ(size, address) read((unsigned) (size), (address))
#define M68020_WRITE(size, address, data) ((void) (size), (void) (address), (void) (data), (void) cycles++)
#define M68020_FETCH(address) fetch(address)
#define M68020_LEVEL() 0u
#define M68020_ACKNOWLEDGE(level) (level)
#include "m68020.inc"

int main(int argc, char** argv) {
	unsigned const turns = argc > 1 ? (unsigned) atoi(argv[1]) : 20;
	unsigned long known = 0, steps = 0, wrong = 0;
	m68020Power();
	for (unsigned turn = 0; turn < turns; turn++) {
		for (uint32_t op = 0; op < 0x10000; op++) {
			uint32_t const pc = 0x1000 + (turn & 1) * 2;
			for (unsigned n = 0; n < 12; n++) {
				uint16_t const w = (uint16_t) (n ? any() & (any() & 1 ? 0xFFFE : 0xFEFE) : op);
				memcpy(memory + pc + n * 2, &w, 2);
			}
			struct M20Inst i;
			m20cDecode(memory + pc, pc, &i);
			if (i.kind == M20C_OTHER) {
				continue;
			}
			for (unsigned n = 0; n < 16; n++) {
				cpu.r[n] = n < 8 ? any() : (any() & 0x3FFC) + 0x8000;
			}
			cpu.n = any(), cpu.z = any() & 1, cpu.v = any(), cpu.c = any() & 1, cpu.x = any() & 1;
			cpu.s = 1, cpu.m = 0, cpu.i = 7, cpu.t1 = cpu.t0 = cpu.stopped = cpu.halted = cpu.slow = cpu.faulting = 0;
			cpu.vbr = 0x7000, cpu.pc = pc, cpu.held = 1;
			uint32_t const count = cpu.r[i.b.kind == M20C_REG ? i.b.reg & 15 : 0] & 0xFFFF;
			struct M68020 const before = cpu;
			idle = cycles = traps = 0;
			cpu.ir = (uint16_t) op;
			m68020Instruction();
			if (traps && (i.kind == M20C_STEP || i.kind >= M20C_BCC)) {
				continue;                    // a division by nothing, or a jump to an odd address
			}
			known++;
			uint32_t const next = pc + i.length;
			bool good;
			if (i.kind == M20C_STEP) {
				good = cpu.pc == next, steps++;
			} else {
				unsigned clocks = i.clocks;
				uint32_t to = next;
				cpu.n = before.n, cpu.z = before.z, cpu.v = before.v, cpu.c = before.c;
				if (i.kind == M20C_BCC) {
					bool const goes = m20_condition(i.cond);
					clocks += goes ? i.more : 0, to = goes ? i.to : to;
				} else if (i.kind == M20C_DBCC) {
					bool const stays = m20_condition(i.cond);
					clocks += !stays && !count ? i.more : 0, to = !stays && count ? i.to : to;
				} else if (i.kind == M20C_BRA || i.kind == M20C_BSR) {
					to = i.to;
				} else if (i.kind == M20C_JMP || i.kind == M20C_JSR || i.kind == M20C_RTS) {
					to = cpu.pc;
				}
				good = to == cpu.pc && clocks == idle && m20cCycles(&i) == cycles;
				if (!good && wrong < 40) {
					printf("%04X kind %u: to %X, is %X; clocks %u, are %u; cycles %u, are %u\n", op, i.kind, to, cpu.pc, clocks, idle, m20cCycles(&i), cycles);
				}
			}
			if (!good && i.kind == M20C_STEP && wrong < 40) {
				printf("%04X, a step: length %u, goes to %X\n", op, i.length, cpu.pc - pc);
			}
			wrong += !good;
		}
	}
	printf("m20code: %lu instructions, %lu of them only by length; %lu wrong\n", known, steps, wrong);
	return wrong != 0;
}

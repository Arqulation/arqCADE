/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The R4600 by itself: small programs whose results its manual tells

#include "r4600.h"

#include <stdio.h>
#include <string.h>

enum { MEMORY = 0x20000, PROGRAM = 0x1000, DATA = 0x4000, VECTOR = 0x180 };
enum { A0 = 4, T0 = 8, T1, T2, T3, S0 = 16, K0 = 26, RA = 31 };
enum { TO_SYSTEM = 0x40800000, FROM_SYSTEM = 0x40000000, ERET = 0x42000018, TLBWI = 0x42000002, SYSCALL = 0x0C };
enum { C_INDEX, C_LOW0 = 2, C_LOW1, C_BAD = 8, C_HIGH = 10, C_COMPARE, C_STATUS, C_CAUSE, C_EPC };

static uint32_t memory[MEMORY / 4];
static struct R4600Bus bus;
static struct R4600 cpu;
static int checks, failures;

static void equal(unsigned long long is, unsigned long long should, const char* what, int line) {
	checks++;
	if (is != should) {
		failures++;
		printf("line %d: %s is %llx, not %llx\n", line, what, is, should);
	}
}
#define EQUAL(is, should) equal((unsigned long long) (is), (unsigned long long) (should), #is, __LINE__)

static uint32_t farRead(uint32_t at, uint32_t mask) {
	(void) at, (void) mask;
	return 0xFFFFFFFF;
}
static void farWrite(uint32_t at, uint32_t data, uint32_t mask) {
	(void) at, (void) data, (void) mask;
}

static uint32_t imm(unsigned op, unsigned rs, unsigned rt, int with) {
	return op << 26 | rs << 21 | rt << 16 | (uint16_t) with;
}
static uint32_t reg(unsigned what, unsigned rs, unsigned rt, unsigned rd) {
	return rs << 21 | rt << 16 | rd << 11 | what;
}
static uint32_t toSystem(unsigned rt, unsigned to) {
	return TO_SYSTEM | rt << 16 | to << 11;
}

static void begin(const uint32_t* program, unsigned words) {
	r4600Power(&cpu);
	cpu.cop0[C_STATUS] = 0x34000000;
	cpu.pc = 0x80000000 + PROGRAM, cpu.next = cpu.pc + 4;
	memset(memory, 0, sizeof(memory));
	memcpy(&memory[PROGRAM / 4], program, words * 4);
}
#define BEGIN(...) do { uint32_t const program[] = { __VA_ARGS__ }; begin(program, sizeof(program) / 4); } while (0)

static void unaligned(void) {
	for (unsigned off = 0; off < 8; off++) {
		BEGIN(imm(0x26, A0, T0, 0), imm(0x22, A0, T0, 3), imm(0x1B, A0, T1, 0), imm(0x1A, A0, T1, 7),
			imm(0x2E, A0, T2, 32), imm(0x2A, A0, T2, 35), imm(0x2D, A0, T3, 64), imm(0x2C, A0, T3, 71));
		uint8_t* const data = (uint8_t*) memory + DATA;
		uint8_t should[128];
		for (unsigned i = 0; i < 128; i++) {
			data[i] = should[i] = (uint8_t) (0x91 + 7 * i);
		}
		cpu.r[A0] = 0xFFFFFFFF80000000 + DATA + off;
		cpu.r[T2] = 0x1122334455667788, cpu.r[T3] = 0x99AABBCCDDEEFF10;
		int32_t word;
		uint64_t two;
		memcpy(&word, data + off, 4), memcpy(&two, data + off, 8);
		uint32_t const half = (uint32_t) cpu.r[T2];
		memcpy(should + 32 + off, &half, 4), memcpy(should + 64 + off, &cpu.r[T3], 8);
		r4600Run(&cpu, &bus, 8);
		EQUAL(cpu.r[T0], (int64_t) word);
		EQUAL(cpu.r[T1], two);
		EQUAL(memcmp(data, should, 128), 0);
		EQUAL(cpu.clock, 8);
	}
}

static void products(void) {
	uint64_t seed = 88172645463325252;
	for (unsigned i = 0; i < 2000; i++) {
		uint64_t pair[2];
		for (unsigned k = 0; k < 2; k++) {
			seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
			pair[k] = i % 5 == k ? (uint64_t) (int64_t) (int32_t) seed : i % 7 == k ? UINT64_MAX : seed;
		}
		BEGIN(reg(0x1C, T0, T1, 0), reg(0x10, 0, 0, T2), reg(0x12, 0, 0, T3), reg(0x1D, T0, T1, 0), reg(0x10, 0, 0, S0));
		cpu.r[T0] = pair[0], cpu.r[T1] = pair[1];
		r4600Run(&cpu, &bus, 17);
		__extension__ typedef __int128 Wide;
		__extension__ typedef unsigned __int128 Whole;
		Wide const product = (Wide) (int64_t) pair[0] * (int64_t) pair[1];
		Whole const whole = (Whole) pair[0] * pair[1];
		EQUAL(cpu.r[T2], (uint64_t) (product >> 64));
		EQUAL(cpu.r[T3], (uint64_t) product);
		EQUAL(cpu.r[S0], (uint64_t) (whole >> 64));
	}
	BEGIN(reg(0x1A, T0, T1, 0), reg(0x12, 0, 0, T2), reg(0x10, 0, 0, T3));
	cpu.r[T0] = 0xFFFFFFFF80000000, cpu.r[T1] = UINT64_MAX;
	r4600Run(&cpu, &bus, 37);
	EQUAL(cpu.r[T2], 0xFFFFFFFF80000000);
	EQUAL(cpu.r[T3], 0);
	EQUAL(cpu.clock, 37);
}

static void traps(void) {
	BEGIN(imm(0x04, 0, 0, 3), SYSCALL);                // in the slot of a jump that is taken
	r4600Run(&cpu, &bus, 2);
	EQUAL(cpu.pc, 0x80000000 + VECTOR);
	EQUAL(cpu.cop0[C_EPC], 0xFFFFFFFF80000000 + PROGRAM);
	EQUAL(cpu.cop0[C_CAUSE], 0x80000020);
	BEGIN(imm(0x05, 0, 0, 3), SYSCALL);                // and of one that isn't
	r4600Run(&cpu, &bus, 2);
	EQUAL(cpu.cop0[C_EPC], 0xFFFFFFFF80000004 + PROGRAM);
	EQUAL(cpu.cop0[C_CAUSE], 0x20);
	BEGIN(reg(0x20, T0, T0, T1));                      // ADD
	cpu.r[T0] = 0x7FFFFFFF, cpu.r[T1] = 5;
	r4600Run(&cpu, &bus, 1);
	EQUAL(cpu.cop0[C_CAUSE], 12 << 2);
	EQUAL(cpu.r[T1], 5);
	BEGIN(reg(0x21, T0, T0, T1));                      // ADDU
	cpu.r[T0] = 0x7FFFFFFF;
	r4600Run(&cpu, &bus, 1);
	EQUAL(cpu.r[T1], 0xFFFFFFFFFFFFFFFE);
	BEGIN(imm(0x23, A0, T0, 2));                       // a word that isn't on its place
	cpu.r[A0] = 0xFFFFFFFF80000000 + DATA;
	r4600Run(&cpu, &bus, 1);
	EQUAL(cpu.cop0[C_CAUSE], 4 << 2);
	EQUAL(cpu.cop0[C_BAD], 0xFFFFFFFF80000002 + DATA);
	BEGIN(imm(0x14, 0, T0, 2), imm(0x0D, 0, T1, 7), imm(0x0D, 0, T2, 8));  // BEQL that isn't taken leaves its slot out
	cpu.r[T0] = 1;
	r4600Run(&cpu, &bus, 2);
	EQUAL(cpu.r[T1], 0);
	EQUAL(cpu.r[T2], 8);
}

static void pages(void) {
	BEGIN(imm(0x23, A0, T0, 8), toSystem(T1, C_HIGH), toSystem(T2, C_LOW0), toSystem(T3, C_LOW1), toSystem(0, C_INDEX), TLBWI, imm(0x23, A0, T0, 8), imm(0x2B, A0, T0, 0x1008));
	cpu.r[A0] = 0x00400000;
	r4600Run(&cpu, &bus, 1);
	EQUAL(cpu.pc, 0x80000000);                         // no page: its own vector
	EQUAL(cpu.cop0[C_CAUSE], 2 << 2);
	cpu.cop0[C_STATUS] = 0x34000000;
	cpu.pc = 0x80000004 + PROGRAM, cpu.next = cpu.pc + 4;
	cpu.r[T1] = 0x00400000, cpu.r[T2] = DATA >> 6 | 3, cpu.r[T3] = (DATA + 0x1000) >> 6 | 3;
	memory[DATA / 4 + 2] = 0x12345678;
	r4600Run(&cpu, &bus, 7);
	EQUAL(cpu.r[T0], 0x12345678);
	r4600Run(&cpu, &bus, 8);                           // the second page of the pair can't be written to
	EQUAL(cpu.cop0[C_CAUSE], 1 << 2);
	EQUAL(cpu.cop0[C_BAD], 0x00401008);
	EQUAL(cpu.pc, 0x80000000 + VECTOR);
}

// A program that waits for its timer, in one go and in small steps: loops are left out in the one and never in the other
static void waits(bool onlyJumps) {
	struct R4600 whole;
	for (int step = 0; step < 6; step++) {
		static const int steps[6] = { 100000, 1, 3, 7, 11, 64 };
		BEGIN(toSystem(T0, C_COMPARE), imm(0x0D, 0, T1, 0), imm(0x23, A0, T1, 0), 0, onlyJumps ? imm(0x04, 0, 0, -1) : imm(0x04, T1, 0, -3), 0,
			imm(0x09, T2, T2, 1), imm(0x2B, A0, 0, 0), imm(0x04, 0, 0, -7), 0);
		uint32_t const handler[] = { imm(0x23, A0, K0, 4), imm(0x09, K0, K0, 1000), toSystem(K0, C_COMPARE), imm(0x2B, A0, K0, 4), imm(0x2B, A0, K0, 0), ERET };
		memcpy(&memory[VECTOR / 4], handler, sizeof(handler));
		cpu.cop0[C_STATUS] = 0x34008001;
		cpu.r[A0] = 0xFFFFFFFF80000000 + DATA, cpu.r[T0] = 1000;
		memory[DATA / 4 + 1] = 1000;
		while (cpu.clock < 100000) {
			int64_t const to = cpu.clock + steps[step];
			r4600Run(&cpu, &bus, to < 100000 ? to : 100000);
		}
		if (!step) {
			whole = cpu;
			EQUAL(cpu.r[T2], onlyJumps ? 0 : 49);
			EQUAL(memory[DATA / 4 + 1], 50000);
		} else {
			EQUAL(cpu.clock, whole.clock);
			EQUAL(cpu.pc, whole.pc);
			EQUAL(memcmp(cpu.r, whole.r, sizeof(cpu.r)), 0);
			EQUAL(cpu.cop0[C_EPC], whole.cop0[C_EPC]);
		}
	}
}

static uint32_t floating(unsigned format, unsigned what, unsigned ft, unsigned fs, unsigned fd) {
	return 0x44000000 | format << 21 | ft << 16 | fs << 11 | fd << 6 | what;
}
static void numbers(void) {
	BEGIN(floating(17, 0x03, 2, 1, 3), floating(17, 0x20, 0, 3, 4), floating(17, 0x0D, 0, 1, 5), floating(17, 0x0F, 0, 1, 6), floating(17, 0x3C, 2, 1, 0),
		0x44000000 | 2 << 21 | T0 << 16 | 31 << 11, floating(17, 0x04, 0, 1, 7), floating(20, 0x21, 0, 5, 8));
	cpu.cop0[C_STATUS] = 0x34000000;
	double const from[2] = { -10.5, 4.0 };
	memcpy(&cpu.f[1], from, 16);
	r4600Run(&cpu, &bus, 8);
	double third, eighth;
	float fourth;
	memcpy(&third, &cpu.f[3], 8), memcpy(&fourth, &cpu.f[4], 4), memcpy(&eighth, &cpu.f[8], 8);
	EQUAL(third == -2.625, 1);
	EQUAL(fourth == -2.625f, 1);
	EQUAL((uint32_t) cpu.f[5], (uint32_t) -10);
	EQUAL((uint32_t) cpu.f[6], (uint32_t) -11);
	EQUAL(cpu.r[T0], 1 << 23);
	EQUAL(cpu.f[7], 0x7FF7FFFFFFFFFFFF);
	EQUAL(eighth == -10.0, 1);
}

int main(void) {
	bus.readOther = farRead, bus.writeOther = farWrite;
	r4600Map(&bus, 0, MEMORY - 1, memory, memory, memory);
	unaligned();
	products();
	traps();
	pages();
	waits(false);
	waits(true);
	numbers();
	printf("%d checks, %d failed\n", checks, failures);
	return failures != 0;
}

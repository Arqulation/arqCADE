/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "es5510jit-internal.h"

bool es5510JitOn = true;
unsigned es5510JitAfter = 32;

#if ES5510_JIT

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(COMPILE_AFTER == 32, "as es5510JitAfter starts");

static struct {
	struct Block blocks[BLOCKS];
	struct Block* now;            // the one for the program and the mode as they were
	unsigned changed;             // what the program's number was
	unsigned same;                // samples since
	uint64_t time;
	bool ready, killed, stats;
	uint64_t compiled, revived, runs, exact, carried;
} jit;

// --- Helpers ---

uint64_t es5510HelpOperate(uint32_t op, uint32_t a, uint32_t b) {
	unsigned flags = op >> 8;
	uint32_t const v = (uint32_t) es5510Operate(op & 15, (int32_t) a, (int32_t) b, &flags) & WORD;
	return v | (uint64_t) (flags & FLAGS) << 32;
}

uint64_t es5510HelpWrap(uint32_t at, uint32_t length) {
	return at % length;
}

// --- The blocks ---

static bool begin(void) {
	if (!jit.ready && !jit.killed) {
		const char* const set = getenv("ARQCADE_JIT");
		uint8_t* code = NULL;
		jit.stats = getenv("ARQCADE_JITSTATS") != NULL;
		jit.killed = (set && !strcmp(set, "0")) || !es5510BackendInit(&code);
		for (unsigned i = 0; i < BLOCKS && !jit.killed; i++) {
			jit.blocks[i].hot = code + i * (size_t) (HOT_ROOM + COLD_ROOM), jit.blocks[i].cold = jit.blocks[i].hot + HOT_ROOM;
		}
		jit.ready = !jit.killed;
	}
	return jit.ready;
}

static bool sameMode(const struct Mode* a, const struct Mode* b) {
	return !memcmp(a, b, sizeof(*a));
}

static struct Block* find(const struct Es5510* e, const struct Mode* mode) {
	for (unsigned i = 0; i < BLOCKS; i++) {
		struct Block* const b = &jit.blocks[i];
		if (b->valid && sameMode(&b->mode, mode) && !memcmp(b->program, e->program, (mode->end + 1) * sizeof(e->program[0]))) {
			return b;
		}
	}
	return NULL;
}

static struct Block* compile(const struct Es5510* e, const struct Step* step, const struct Mode* mode) {
	struct Block* b = &jit.blocks[0];
	for (unsigned i = 0; i < BLOCKS; i++) {   // a free one, or the one that wasn't used for the longest time
		struct Block* const one = &jit.blocks[i];
		if (!one->valid || (b->valid && one->used < b->used)) {
			b = one;
		}
	}
	memcpy(b->program, e->program, sizeof(b->program));
	b->mode = *mode, b->valid = true;
	b->failed = !es5510BackendCompile(b, step);
	jit.compiled++;
	return b;
}

// Whether what waits from the last sample is what the program itself leaves
static bool isCarried(const struct Es5510* e, const struct Step* step, unsigned end) {
	const struct Step* const s = &step[end];
	return e->op == s->op && e->to == s->to && e->toKind == s->toKind && e->product == s->product && e->productKind == s->productKind && e->adds == s->adds
		&& e->updates == (!s->skips || s->op == CMP) && e->multiplies <= 1 && (s->skips || e->multiplies) && e->writes == (e->multiplies || s->op == CMP)
		&& e->ram[0].kind == es5510CycleOf(s) && e->ram[1].kind == es5510CycleOf(s - 1);
}

bool es5510JitRun(struct Es5510* e, const struct Step* step, unsigned end, unsigned changed) {
	if (!es5510JitOn || end < SHORTEST || !begin()) {
		return false;
	}
	struct Mode const mode = { .memoryShift = e->memoryShift, .productShift = e->productShift, .outs = e->outs, .end = (uint8_t) end };
	if (changed != jit.changed) {
		jit.changed = changed, jit.same = 0, jit.now = NULL;
	}
	if (!jit.now || !sameMode(&jit.now->mode, &mode)) {
		struct Block* b = find(e, &mode);
		jit.revived += b && !jit.now;
		if (!b && ++jit.same > es5510JitAfter) {
			b = compile(e, step, &mode);
		}
		if (!b) {
			jit.exact++;
			return false;
		}
		jit.now = b;
		b->used = ++jit.time;
	}
	if (jit.now->failed || !isCarried(e, step, end)) {
		jit.carried++;
		return false;
	}
	jit.runs++;
	jit.now->code(e);
	return true;
}

static __attribute__((destructor)) void report(void) {
	if (jit.stats) {
		fprintf(stderr, "es5510 jit: compiled %llu, back %llu; samples: compiled %llu, exact %llu, exact for what waited %llu\n", (unsigned long long) jit.compiled,
			(unsigned long long) jit.revived, (unsigned long long) jit.runs, (unsigned long long) jit.exact, (unsigned long long) jit.carried);
	}
}

#endif

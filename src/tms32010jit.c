/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "tms32010jit-internal.h"

bool tms32010JitOn = true;

#if TMS32010_JIT

#include "board.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct Jit* jit;
static bool killed;

static void flush(struct Jit* j) {
	size_t const size = (size_t) (j->codeEnd - j->start);
	j->hot = j->start, j->hotEnd = j->cold = j->start + size / 8 * 3 / 64 * 64, j->coldEnd = j->codeEnd;
	j->linkCount = j->blockCount = 0, j->inside = WORDS;
	memset(j->at, 0, sizeof(j->at)), memset(j->hits, 0, sizeof(j->hits));
	j->flushes++;
}

static struct Jit* begin(void) {
	if (!jit && !killed) {
		const char *const set = getenv("ARQCADE_JIT"), *const small = getenv("ARQCADE_JITSMALL");
		killed = set && !strcmp(set, "0");
		jit = killed ? NULL : calloc(1, sizeof(*jit));
		if (jit && !tms32010BackendInit(jit, small ? SMALL_CODE : CODE_SIZE)) {
			free(jit);
			jit = NULL;
		}
		killed = !jit;
		if (jit) {
			jit->stats = getenv("ARQCADE_JITSTATS") != NULL, jit->changed = true;
			flush(jit);
		}
	}
	return jit;
}

void tms32010JitForget(void) {
	if (jit) {
		jit->changed = true;
	}
}

static bool sameBus(const struct Tms32010Bus* a, const struct Tms32010Bus* b) {
	return a->program == b->program && a->words == b->words && a->in == b->in && a->out == b->out && a->bio == b->bio;
}

// --- The program ---

// Whether the exact processor has to do it: what is rare, and what changes in ways that only show as it runs
static bool isExact(const struct Jit* j, unsigned op) {
	unsigned const upper = op >> 8;
	bool const points = op & 0x80, store = upper == 0x69 || upper == 0x6B;
	if (upper == 0x7F) {
		unsigned const which = op & 0x1F;
		return which == 0x0C || which == 0x1C || which == 0x1D;
	}
	if (upper == 0x64 || upper == 0x67 || upper == 0x6F || upper == 0x7B || upper == 0x7C || upper == 0x7D || (store && points)) {
		return true;
	}
	bool const operand = op < 0x7000 ? upper != 0x68 && upper != 0x6E : upper >= 0x78 && upper <= 0x7A;
	return operand && points && j->bus.words < 256;
}

static bool isBranch(unsigned op) {
	return op >= 0xF400 && op >> 8 != 0xF7;
}

static bool returnsOrCalls(unsigned op) {
	return op >> 8 == 0x7F && ((op & 0x1F) == 0x0C || (op & 0x1F) == 0x0D);
}

static uint8_t modeAfter(uint8_t mode, unsigned op) {
	unsigned const upper = op >> 8;
	bool const operand = op < 0x7000 ? upper != 0x6E : upper >= 0x78 && upper <= 0x7A;
	// (Of those with an operand, some numbers stand for nothing)
	bool const nothing = (op >> 12 == 3 && (upper & 15) >= 2 && (upper & 15) >> 1 != 4) || (op >> 12 == 5 && !(upper & 8) && upper & 7);
	if (operand && !nothing && (op & 0x88) == 0x80) {
		mode = (uint8_t) ((mode & ~2u) | (op & 1) << 1);
	}
	if (upper == 0x6E) {
		mode = (uint8_t) ((mode & ~1u) | (op & 1));
	} else if (upper == 0x7F && (op & 0x1E) == 0x0A) {
		mode = (uint8_t) ((mode & ~4u) | (op & 1) << 2);
	}
	return mode;
}

static unsigned decode(const struct Jit* j, unsigned pc, uint8_t mode, struct Inst* in) {
	unsigned count = 0, cycles = 0;
	while (count < MAX_INSTS) {
		unsigned const op = j->program[pc];
		if (isExact(j, op)) {
			break;
		}
		struct Inst* const i = &in[count++];
		*i = (struct Inst) { .pc = (uint16_t) pc, .op = (uint16_t) op, .mode = mode, .before = (uint8_t) cycles, .cost = 1 };
		pc = (pc + 1) & (WORDS - 1), i->next = (uint16_t) pc;
		bool const returns = op >> 8 == 0x7F && (op & 0x1F) == 0x0D;
		i->cost = op >> 12 == 4 || isBranch(op) || returns ? 2 : 1;
		i->puts = op >> 8 == 0x6D || op >> 13 == 4 || (op >> 8 == 0x7F && (op & 0x1F) == 2);
		cycles += i->cost, mode = i->after = modeAfter(mode, op);
		if (isBranch(op)) {
			i->to = j->program[pc], i->next = (uint16_t) (pc + 1);
			break;
		}
		if (returns) {
			break;
		}
	}
	return count;
}

// --- The blocks ---

static bool room(const struct Jit* j) {
	return j->hotEnd - j->hot >= HOT_ROOM && j->coldEnd - j->cold >= COLD_ROOM && j->linkCount + 2 * MAX_INSTS + 4 <= LINKS && j->blockCount < BLOCKS;
}

static struct Block* compile(struct Jit* j, unsigned pc, unsigned mode, bool* flushed) {
	struct Inst in[MAX_INSTS];
	unsigned const count = decode(j, pc, (uint8_t) mode, in);
	if (!room(j)) {
		flush(j);
		*flushed = true;
	}
	struct Block* const b = &j->blocks[j->blockCount++];
	*b = (struct Block) { .pc = (uint16_t) pc, .mode = (uint8_t) mode };
	if (count) {                               // else the exact processor has its first instruction
		tms32010BackendCompile(j, b, in, count, false);
		j->compiled++;
	}
	j->at[mode][pc] = b;
	return b;
}

static void careful(struct Jit* j, struct Block* b) {
	struct Inst in[MAX_INSTS];
	unsigned const count = decode(j, b->pc, b->mode, in);
	if (!room(j)) {
		flush(j);
		return;
	}
	tms32010BackendCompile(j, b, in, count, true);
	tms32010BackendLink(b->late, b->twin);
	j->carefuls++;
}

bool tms32010JitRun(struct Tms32010* p, const struct Tms32010Bus* b, int64_t until) {
	enum { LONGEST = 1 << 30 };
	struct Jit* const j = tms32010JitOn && !arcMameLike && b->mask == WORDS - 1 && !b->table && b->words <= 256 ? begin() : NULL;
	if (!j) {
		return false;
	}
	if (j->changed || !sameBus(&j->bus, b)) {
		if (!sameBus(&j->bus, b) || memcmp(j->copy, b->program, sizeof(j->copy))) {
			j->bus = *b, j->program = b->program;
			memcpy(j->copy, b->program, sizeof(j->copy));
			flush(j);
		}
		j->changed = false;
	}
	struct Link* from = NULL;                  // the one that compiled code left by
	while (p->clock < until && !p->stops && !p->asks) {
		if (p->pc >= WORDS) {
			return false;
		}
		unsigned const mode = modeOf(p->status);
		struct Block* block = j->at[mode][p->pc];
		if (!block) {
			if (p->pc == j->inside) {
				unsigned const op = j->program[p->pc];
				j->inside = isBranch(op) || returnsOrCalls(op) ? WORDS : (p->pc + 1u) & (WORDS - 1);
				j->exact++;
				return false;
			}
			if (++j->hits[mode][p->pc] < COMPILE_AFTER) {
				return false;
			}
			bool flushed = false;
			block = compile(j, p->pc, mode, &flushed);
			from = flushed ? NULL : from;
		}
		if (!block->entry) {
			j->exact++;
			return false;
		}
		if (from) {
			tms32010BackendLink(from->site, block->entry);
		}
		int64_t const left = until - p->clock;
		uint32_t const time = left > LONGEST ? LONGEST : (uint32_t) left;
		j->end = p->clock + time, j->entries++;
		uint32_t const n = j->enter(p, block->entry, time);
		from = n ? &j->links[n - 1] : NULL;
		if (from) {
			p->pc = from->pc;
			if (from->kind == LATE) {
				careful(j, from->from);
			}
			j->inside = from->kind == LEFT ? from->pc : WORDS;
			from = from->kind == NEXT ? from : NULL;
		}
	}
	return true;
}

static __attribute__((destructor)) void report(void) {
	if (jit && jit->stats) {
		fprintf(stderr, "tms32010 jit: %llu blocks, %llu careful, %llu flushes; entered %llu times, %llu instructions left to the exact processor\n",
			(unsigned long long) jit->compiled, (unsigned long long) jit->carefuls, (unsigned long long) jit->flushes, (unsigned long long) jit->entries,
			(unsigned long long) jit->exact);
	}
}

#endif

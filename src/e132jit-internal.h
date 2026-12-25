/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What the Hyperstone recompiler's front end (e132jit.c) and its backend (e132jit-a64.c) share

#ifndef ARQCADE_E132JIT_INTERNAL_H
#define ARQCADE_E132JIT_INTERNAL_H

#include "e132jit.h"

#include <stddef.h>

#if E132_JIT

enum {
	MAX_INSTS = 48,
	MAX_WORST = 160,           // cycles that a block may take at most, so that events don't fall inside so often
	LOOKUP_BITS = 16,
	HASH = 1 << 12,
	PAGES = 1 << 12,           // of 1 KiB, as far as the map goes until it starts again
	CODE_SIZE = 16 << 20,
	STUBS = 8192,
	STRETCH = 1 << 20,         // of which the first three eighths are blocks' bodies, and the rest their cold code
	STRETCHES = CODE_SIZE / STRETCH - 1,
	SMALL_STRETCH = 88 << 10,  // these are to test by
	SMALL_STRETCHES = 3,
	HOT_ROOM = 24 << 10,
	COLD_ROOM = 48 << 10,
	CAREFUL_AFTER = 3,         // events in a block before it gets its careful copy
	COMPILE_AFTER = 2,
	IDLE_SAMPLE = 7,           // one event in this many is looked at (odd, as a frame may have two or four, always in the same order)
	IDLE_NOMINATE = 2,         // of those, in a loop in a row
	IDLE_GIVE_UP = 256,        // rounds without anything passed over
	IDLE_FAR = 96,             // the longest way back that the exact processor looks at
	IDLE_WINDOW = 1024,        // entries into compiled code within which a loop has to be met again: some games enter it only a dozen times a frame
};

// The status register: the flags are apart while compiled code runs, and the rest is in its place but for the last instruction's length and P
#define SR_C 0x00000001u
#define SR_Z 0x00000002u
#define SR_N 0x00000004u
#define SR_V 0x00000008u
#define SR_FLAGS 15u
#define SR_L 0x00008000u
#define SR_P 0x00020000u
#define SR_S 0x00040000u
#define SR_LENGTH 0x00180000u
#define SR_ODD 0x00010030u     // H, M and T: only the exact processor knows what they do
enum { LENGTH_AT = 19, AFTER_SLOT = 1 << 8, AFTER_BLOCKED = 1 << 9, AFTER_UNKNOWN = 4 };

enum Kind { K_MOV, K_ADD, K_SUB, K_CMP, K_AND, K_ANDN, K_OR, K_XOR, K_NOT, K_TEST, K_SHR, K_SAR, K_SHL, K_SHR2, K_SAR2, K_MUL, K_MULU, K_MULS, K_WIDE, K_ZEROS,
	K_SET, K_LOAD, K_STORE, K_STEP, K_FRAME, K_BRANCH, K_DELAYED, K_CALL, K_RETURN, K_END };
enum Access { A_BYTE, A_SBYTE, A_HALF, A_SHALF, A_WORD, A_TWO };
enum { G_SP = 18, G_LOCAL = 32, G_ZERO = 254, G_NONE = 255 };  // registers: the global ones, the local ones where they are now, and none
enum { ALWAYS = 0 };                                            // (as the flags of a condition)

struct Inst {
	uint32_t pc, imm;
	uint8_t kind, len;
	uint8_t d, a, b;           // the result's register, and the operands'; b is G_NONE for imm. A load's or a store's: d the first of them, a the address
	uint8_t access, moves;     // moves: the address goes on by this many bytes... or by imm, where it is `behind`
	bool behind, checked;      // checked: a number that is too large is an error
	uint8_t flags;             // of a condition; `not`: none of them
	bool not;
	uint8_t frame, newFrame;   // where the local registers are, and will be
	uint8_t slot;              // a delayed branch's: which of `slots`
	uint16_t cost, most;       // the cycles it takes on going on, at least and at most
	uint16_t rest;             // the most cycles from its end to the last instruction's start
};

struct Block;
struct Link {
	uint8_t* site;
	uint8_t* stub;
	uint32_t pc, mode;
	struct Block* from;
	struct Block* to;
	struct Link* next;         // of those into the same block
	uint32_t number;
};
struct Block {
	uint32_t pc, mode, size;   // size: of the program, in bytes
	bool valid, careful, idle;
	uint8_t fires;
	uint32_t backTo, backAt;   // the way back it ends in, if any (backTo is odd if not); backAt is behind the branch
	uint32_t hits, hitRound;
	struct Block* twin;        // its careful copy, or the block it is a copy of: they come and go together
	uint8_t* entry;
	uint8_t* late;             // where it goes when something is due inside of it: to its twin, once it has one
	struct Link* incoming;
	struct Link* out;
	unsigned outs;
	struct Block* hashNext;    // valid or not
	struct Block* stretchNext;
	uint8_t stretch;           // where its code is
	uint32_t length;           // of its code
	const uint8_t* source;     // where the program is
	uint8_t* bytes;            // and what it was
};

struct Lookup {
	uint32_t pc, mode;
	void* code;
};

// Compiled code reaches these from the map's start, by small negative offsets
struct Head {
	struct E132* cpu;
	const uint16_t** read;     // the bus's tables, those to write by behind it
	struct Lookup* lookup;
	const struct E132Over* over;
	int64_t limit;             // as it was when room was worked out
	int32_t room;              // the cycles to it
	uint32_t flags;            // as the host has them
	uint32_t pc;
	uint32_t after;            // the last instruction's length, and AFTER_…
	uint32_t delayed;          // with AFTER_SLOT: where the branch before goes
	uint32_t link;             // the link that compiled code left by, plus one
	uint32_t info;             // a helper's: cycles not taken from room yet, and those the block needs after it << 16
	uint32_t back;             // cycles that are taken from room later on; the length before << 16, the frame there will be << 20, and in a slot 1 << 31
	uint32_t raw;              // left with everything in place already
	uint8_t wrote;             // something was stored
	uint32_t leaves;           // what the board did changed something that the block counts on
	uint32_t data[2];          // what is stored outside of the memories
};

struct Jit {
	struct Head h __attribute__((aligned(64)));
	uint8_t map[E132_MAP];
	struct E132* p;
	struct E132Bus* bus;
	struct Lookup lookup[1 << LOOKUP_BITS];
	uint8_t* code;
	uint8_t* start;            // past the stubs
	uint8_t* hot;
	uint8_t* hotEnd;
	uint8_t* cold;
	uint8_t* coldEnd;
	struct Block* hash[HASH];
	struct Block* in[STRETCHES];  // by stretch, valid or not
	uint32_t live[STRETCHES];     // bytes of code in use there
	unsigned stretch, stretches, used;
	uint32_t stretchSize;
	const struct Block* pinned;   // it gets a careful copy now
	struct PageNode {
		struct Block* block;
		struct PageNode* next;
	}* pages[PAGES];
	uint8_t compiledFrom[0x10000];  // by 64 KiB of the processor's addresses
	struct Link** links;          // by number
	uint32_t linkCount, linkCap, linkSpare;
	uint8_t seen[1 << LOOKUP_BITS];
	uint32_t next;                // where the exact processor gets to without a branch
	uint32_t round;
	uint32_t idle[64];            // ways back whose loops look like waiting ones, and those that weren't
	uint32_t notIdle[64];
	uint16_t idleRounds[64];
	uint32_t inner;               // the size of the memory inside less 1
	uint8_t scale;
	bool mameLike, killed, remapped, ready, failed, stats;
	void (*enter)(void* map, void* code);
	uint64_t compiled, carefuls, revived, kills, reclaims, flushes, entries, exits[4], ends[K_END + 1], skips, steps[256], writes, refused[6];
};

#define HEAD(field) ((int) offsetof(struct Head, field) - (int) offsetof(struct Jit, map))

static inline uint32_t lookupAt(uint32_t pc, uint32_t mode) {
	return (pc >> 1 ^ pc >> 15 ^ mode << 6) & ((1u << LOOKUP_BITS) - 1);
}
static inline uint32_t modeOf(const struct Jit* j, uint32_t frame) {
	return frame | (uint32_t) j->scale << 7;
}

struct Link* e132JitLink(struct Jit* j, struct Block* from, uint32_t pc, uint32_t mode, uint32_t* number);

// Helpers, called from compiled code. What isn't 0 says: leave
uint64_t e132HelpStep(uint32_t pc, uint32_t next);
uint64_t e132HelpWritten(const void* at, uint32_t size);
// (behind: the address behind the instruction, and the bytes << 32: a call has three arguments at most. h.leaves says whether to leave)
uint64_t e132HelpLoad(uint32_t at, uint64_t behind, uint32_t info);
uint64_t e132HelpStore(uint32_t at, uint64_t behind, uint32_t info);
uint64_t e132HelpAgain(uint32_t pc, uint32_t length);

bool e132BackendInit(struct Jit* j);
bool e132BackendCompile(struct Jit* j, struct Block* b, const struct Inst* in, unsigned count, const struct Inst* slots, unsigned most);
void e132BackendLink(uint8_t* site, const void* to);
uint32_t e132BackendFlags(uint32_t sr);     // to the host's
uint32_t e132BackendSr(uint32_t flags);     // and back

#endif
#endif

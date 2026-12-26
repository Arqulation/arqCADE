/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What the SH-3 recompiler's front end (sh3jit.c) and its backend (sh3jit-a64.c) share.

#ifndef ARQCADE_SH3JIT_INTERNAL_H
#define ARQCADE_SH3JIT_INTERNAL_H

#include "sh3jit.h"

#include <stddef.h>

#if SH3_JIT

enum {
	MAX_INSTS = 56,            // a block ends with a line of the cache, once the next one may not fit
	LINE = 16,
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
	IDLE_GIVE_UP = 256,        // times that the loop was met without anything passed over
	IDLE_FAR = 64,             // the longest way back that the exact processor looks at
	IDLE_WINDOW = 1024,        // entries into compiled code within which a loop has to be met again
	NO_CHECK = 0xFFFF,
	BLOCK_AT = 0x0C000000,     // area 3, as programs that use the cache have it: the rest of its places go by calls
	OUTSIDE = -1,              // a block whose program lies in the ROM
	SR_Q_AT = 8, SR_M_AT = 9,
	SH3_CCR = 0x1EC,           // in `low`: whether the cache is on
};

struct Inst {
	uint32_t pc, to;           // to: where a jump goes, if it's known now
	uint16_t op;
	uint8_t kind, cost;
	uint8_t slot;              // which of `slots` lies behind a delayed jump
};

struct Block;
struct Link {
	uint8_t* site;
	uint8_t* stub;
	uint32_t pc;
	uint32_t number;
	struct Block* from;
	struct Block* to;
	struct Link* next;         // of those into the same block
};
struct Block {
	uint32_t pc;
	int32_t at;                // where the program is in area 3, or OUTSIDE; from a longword on
	uint32_t size;             // of the program, in bytes: longwords
	const uint8_t* source;
	uint8_t* bytes;            // and what it was
	bool valid, careful;
	uint8_t fires;
	uint32_t backTo, backAt;   // the first short way back in it, if any (backTo is odd if not); backAt is behind the branch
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
};

struct Lookup {
	uint32_t pc, spare;
	void* code;
};

// Compiled code reaches these from the map's start, by small negative offsets
struct Head {
	struct ArcSh3* cpu;
	void* ram;
	struct Lookup* lookup;
	int64_t limit;             // as it was when room was worked out
	int32_t room;              // the clocks to it
	uint32_t pc;
	uint32_t inside;           // it left within a line
	uint32_t link;             // the link that compiled code left by, plus one
	uint32_t leaves;           // what a helper did changed something that the block counts on
	uint32_t data;             // what is stored outside of the fast way
	uint64_t kept;             // a register's place in a stub
};

struct Jit {
	struct Head h __attribute__((aligned(64)));
	uint8_t map[SH3_MAP];
	struct ArcSh3* p;
	const struct ArcSh3Bus* bus;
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
	struct Link** links;          // by number
	uint32_t linkCount, linkCap, linkSpare;
	uint8_t seen[1 << LOOKUP_BITS];
	uint32_t round;
	uint32_t idle[64];            // the starts of loops that look like waiting ones, and of those that weren't
	uint32_t notIdle[64];
	uint16_t idleRounds[64];
	unsigned ramBits;
	bool killed, remapped, ready, failed, stats;
	void (*enter)(void* map, void* code);
	uint64_t compiled, carefuls, revived, kills, reclaims, flushes, entries, exits[4], skips, ends[256], writes, refused, helped[4], went[8];
};

#define HEAD(field) ((int) offsetof(struct Head, field) - (int) offsetof(struct Jit, map))

static inline uint32_t lookupAt(uint32_t pc) {
	return (pc >> 1 ^ pc >> 15) & ((1u << LOOKUP_BITS) - 1);
}

struct Link* sh3JitLink(struct Jit* j, struct Block* from, uint32_t pc, uint32_t* number);

// Helpers, called from compiled code. info: the clocks not taken from room yet, and (above 16) those that the block still counts on, or NO_CHECK.
// h.leaves says whether to leave
uint32_t sh3HelpLoad(uint32_t address, uint64_t pcSize, uint32_t info);   // the program counter as the exact processor has it, and the bytes << 32
void sh3HelpStore(uint32_t address, uint64_t pcSize, uint32_t info);
void sh3HelpLine(uint32_t pc, uint32_t none, uint32_t info);
void sh3HelpPrefetch(uint32_t address, uint32_t none, uint32_t info);
uint32_t sh3HelpStatus(uint32_t sr, uint32_t none, uint32_t info);        // not 0: only the exact processor can do it
uint32_t sh3HelpWritten(uint32_t at, uint32_t size);

bool sh3BackendInit(struct Jit* j);
// check: the clocks from the start of the block to where it has to look around for the last time
bool sh3BackendCompile(struct Jit* j, struct Block* b, const struct Inst* in, unsigned count, const struct Inst* slots, uint32_t check);
void sh3BackendLink(uint8_t* site, const void* to);

#endif
#endif

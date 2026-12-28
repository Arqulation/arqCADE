/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What the M20 recompiler's front end (m20jit.c) and its backend (m20jit-a64.c) share.

#ifndef ARQCADE_M20JIT_INTERNAL_H
#define ARQCADE_M20JIT_INTERNAL_H

#include "m20jit.h"
#include "m20code.h"

#include <stddef.h>

#if M20_JIT

enum {
	MAX_INSTS = 32,
	LOOKUP_BITS = 15,
	HASH = 1 << 12,
	PAGES = 1 << 12,           // of 1 KiB, as far as the map goes until it starts again
	PAGE_BITS = 12,            // of the processor's memory
	PAGE = 1 << PAGE_BITS,
	MOST_PAGES = 1 << 20,
	ENDS = 1 << 12,            // pages at either end of what a processor reaches: memory is only there
	CODE_SIZE = 8 << 20,
	STUBS = 4096,
	STRETCH = 1 << 20,         // of which the first half is blocks' bodies, and the rest their cold code
	STRETCHES = CODE_SIZE / STRETCH - 1,
	SMALL_STRETCH = 72 << 10,  // these are to test by
	SMALL_STRETCHES = 3,
	HOT_ROOM = 24 << 10,
	COLD_ROOM = 24 << 10,
	CAREFUL_AFTER = 3,         // events in a block before it gets its careful copy
	COMPILE_AFTER = 2,
	SIDES = 2,                 // processors that take turns
	NEAR = 64,                 // the longest way back that cpum20.c looks at
	LOOPS = 1 << 10,
	GIVE_UP = 64,              // times that a loop was met without anything passed over
	PATCHED_AFTER = 2,         // times that a number in the program was changed before it is read as the program runs
	REWRITES = 1 << 8,
	NOWHERE = -1,              // no address that a program has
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
	uint32_t size;             // of the program, in bytes
	int32_t need;              // clocks that have to be left, and more, for all of its instructions to begin
	const uint8_t* source;
	uint8_t* bytes;            // and what it was
	struct Field {             // the numbers in its instructions that needn't be compiled in,
		uint16_t at;
		uint8_t bytes;
		bool live;             // and which aren't: they may change
	}* fields;
	unsigned fieldCount;
	bool valid, careful;
	bool inRam;                // it may be written to
	uint8_t fires;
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
	struct M68020* cpu;
	const uint8_t* const* read;
	uint8_t* const* write;
	struct Lookup* lookup;
	uint32_t pc;
	int32_t room;              // the clocks left
	uint32_t leaves;           // the last read by m20HelpLoad has changed what is to come
	uint32_t link;             // the number of the link that compiled code left by, or 0
};

struct Jit {
	struct Head h __attribute__((aligned(64)));
	uint8_t map[M20_MAP];
	struct M20Host host;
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
	struct Loop {
		uint32_t from, last;      // where it starts, and its jump back
		bool idle;                // it may only wait: it has no block
		uint8_t rounds;           // times met since anything was passed over
		uint16_t hits, need;      // runs that ended in it, and how many there have to be before it gets another chance
	} loops[LOOPS];               // by their starts
	struct Rewrite {
		const uint8_t* at;
		uint8_t count;
	} rewrites[REWRITES];         // of such numbers
	uint8_t kind[MOST_PAGES];     // of a page: 0 if not known yet, 1 for memory that's only read, 2 for what may be written to
	const struct Loop* waiting;   // the one that the processor itself is in
	bool killed, remapped, ready, failed, stats;
	void (*enter)(void* map, void* code);
	void* miss;                   // leaves, with the address in the backend's register for jumps: the code of a lookup's empty places
	uint64_t compiled, carefuls, revived, kills, reclaims, flushes, entries, exits[4], writes, patches, refused, waited, asked, stepped, steps[256];
};

#define HEAD(field) ((int) offsetof(struct Head, field) - (int) offsetof(struct Jit, map))

static inline uint32_t lookupAt(uint32_t pc) {
	return (pc ^ pc >> 14) & ((1u << LOOKUP_BITS) - 1);
}

struct Link* m20JitLink(struct Jit* j, struct Block* from, uint32_t pc, uint32_t* number);

// Helpers, called from compiled code
// The processor itself runs one instruction, which should take no more than `most` clocks. Not 0: leave, to PC. (behind: where it should go on, or NOWHERE
// for anywhere)
uint32_t m20HelpStep(uint32_t pc, uint32_t behind, uint32_t most);
uint32_t m20HelpLoad(uint32_t address, uint32_t size);
uint32_t m20HelpWritten(const uint8_t* at, uint32_t size);  // not 0: leave, as code that was compiled may have changed

int32_t m20Cost(const struct M20Inst* i);     // its clocks, if no longword is across two of the bus's,
int32_t m20Most(const struct M20Inst* i);     // and the most there can be, where it goes on behind itself
bool m20Whole(const struct M20Inst* i);       // is the processor itself to run it?
bool m20BackendInit(struct Jit* j);
bool m20BackendCompile(struct Jit* j, struct Block* b, const struct M20Inst* in, unsigned count);
void m20BackendLink(uint8_t* site, const void* to);

#endif
#endif

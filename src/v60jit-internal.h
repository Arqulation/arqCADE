/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What the V60 recompiler's front end (v60jit.c) and its backend (v60jit-a64.c) share.

#ifndef ARQCADE_V60JIT_INTERNAL_H
#define ARQCADE_V60JIT_INTERNAL_H

#include "v60jit.h"
#include "v60code.h"

#include <stddef.h>

#if V60_JIT

enum {
	STEP = 8,                  // the clocks of an instruction
	MAX_INSTS = 32,
	LOOKUP_BITS = 15,
	HASH = 1 << 12,
	PAGES = 1 << 12,           // of 1 KiB, as far as the map goes until it starts again
	PAGE_BITS = 12,            // of the processor's memory
	PAGE = 1 << PAGE_BITS,
	MOST_PAGES = 1 << 14,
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
	NEAR = 64,                 // the longest way back that cpuv60.c looks at
	LOOPS = 1 << 10,
	GIVE_UP = 64,              // times that a loop was met without anything passed over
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
	const uint8_t* source;
	uint8_t* bytes;            // and what it was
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
	struct V60* cpu;
	const uint8_t* const* read;
	uint8_t* const* write;
	struct Lookup* lookup;
	uint32_t pc;
	uint32_t leaves;           // by the last access that a helper made: the run was ended, or an interrupt can be taken
	uint32_t link;             // the number of the link that compiled code left by, or 0
};

struct Jit {
	struct Head h __attribute__((aligned(64)));
	uint8_t map[V60_MAP];
	struct V60Host host;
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
	uint8_t kind[MOST_PAGES];     // of a page: 0 if not known yet, 1 for memory that's only read, 2 for what may be written to
	bool killed, remapped, ready, failed, stats;
	void (*enter)(void* map, void* code);
	void* miss;                   // leaves, with the address in the backend's register for jumps: the code of a lookup's empty places
	uint64_t compiled, carefuls, revived, kills, reclaims, flushes, entries, exits[4], writes, refused, waited, stepped, asked, steps[256];
};

#define HEAD(field) ((int) offsetof(struct Head, field) - (int) offsetof(struct Jit, map))

static inline uint32_t lookupAt(uint32_t pc) {
	return (pc ^ pc >> 14) & ((1u << LOOKUP_BITS) - 1);
}

struct Link* v60JitLink(struct Jit* j, struct Block* from, uint32_t pc, uint32_t* number);

// Helpers, called from compiled code with icount as it is before the instruction
uint32_t v60HelpStep(uint32_t pc, uint32_t behind);  // the processor itself runs one instruction. Not 0: leave, to PC. (behind: where it should go on, or 1 for anywhere)
uint32_t v60HelpWritten(const uint8_t* at, uint32_t size);  // not 0: leave, as code that was compiled may have changed

bool v60BackendInit(struct Jit* j);
uint32_t v60HelpLoad(uint32_t address, uint32_t size);       // (these with icount as it is while the instruction runs)
void v60HelpStore(uint32_t address, uint32_t size, uint32_t data);
bool v60Whole(const struct Jit* j, const struct V60Inst* i);  // is the processor itself to run it?
bool v60BackendCompile(struct Jit* j, struct Block* b, const struct V60Inst* in, unsigned count);
void v60BackendLink(uint8_t* site, const void* to);

#endif
#endif

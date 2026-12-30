/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What the ARM recompiler's front end (armjit.c) and its backend (armjit-a64.c) share.

#ifndef ARQCADE_ARMJIT_INTERNAL_H
#define ARQCADE_ARMJIT_INTERNAL_H

#include "armjit.h"

#include "arm.h"

#include <stddef.h>

#if ARM_JIT

enum {
	MAX_INSTS = 48,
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
	MOST = 24,                 // clocks that an instruction can take
	MULTIPLY_MOST = 8,
	INTERWORK_OFF = 1 << 15,   // of the control register
};

struct Op {
	struct Inst in;
	uint8_t takes;             // clocks with its condition met; of a multiplication the least
	uint8_t most;
	bool native;               // not one for the exact processor
	bool flags;                // somebody looks at those that it sets
};

struct Block;
struct Link {
	uint8_t* site;
	uint8_t* stub;
	uint32_t key;
	uint32_t number;
	struct Block* from;
	struct Block* to;
	struct Link* next;         // of those into the same block
};
struct Block {
	uint32_t key;              // where it begins, and bit 0 for Thumb
	bool outside;              // its program lies where nothing is written
	uint32_t size, span;       // of the program, in bytes; and with the two instructions behind it, which the processor has fetched by then
	const uint8_t* source;
	uint8_t* bytes;            // and what it was
	bool valid, careful;
	uint8_t fires;
	uint32_t backTo, backAt;   // the first short way back in it, if any (backTo is 1 if not); backAt is the branch
	uint32_t hits, hitRound;
	struct Block* twin;        // its careful copy, or the block it is a copy of: they come and go together
	uint8_t* entry;
	uint8_t* late;             // where it goes when something is due inside of it: to its twin, once it has one
	struct Link* incoming;
	struct Link* out;
	unsigned outs;
	struct Op* ops;            // helpers look at them
	struct Block* hashNext;    // valid or not
	struct Block* stretchNext;
	uint8_t stretch;           // where its code is
	uint32_t length;           // of its code
};

struct Lookup {
	uint32_t key, spare;
	void* code;
};

// Compiled code reaches these from the map's start, by small negative offsets
struct Head {
	struct ArcArmCpu* cpu;
	const struct ArcArmBus* bus;
	struct Lookup* lookup;
	int64_t limit;             // as it was when room was worked out
	int32_t room;              // the clocks to it
	uint32_t key;              // where it left for
	uint32_t link;             // the link that compiled code left by, plus one
	uint32_t leaves;           // what a helper did changed something that the block counts on
	uint32_t data;             // what is stored outside of the fast way
	uint32_t n, z, c, v;       // the flags, each 0 or 1
	uint32_t whole;            // the processor's state is complete
	uint32_t old, prefetch[2]; // what it had fetched before the program changed
};

struct Jit {
	struct Head h __attribute__((aligned(64)));
	uint8_t map[ARM_MAP];
	struct ArcArm* p;
	const struct ArcArmBus* bus;
	struct Lookup lookup[1 << LOOKUP_BITS];
	uint8_t* code;
	uint8_t* start;            // past the stubs
	uint8_t* none;             // for a jump to where the lookup has no block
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
	bool killed, remapped, ready, failed, stats;
	void (*enter)(void* map, void* code);
	uint64_t compiled, carefuls, revived, kills, reclaims, flushes, entries, exits[4], skips, writes, refused, helped[3], executed[64];
};

#define HEAD(field) ((int) offsetof(struct Head, field) - (int) offsetof(struct Jit, map))

static inline uint32_t lookupAt(uint32_t key) {
	return (key >> 1 ^ key >> 15) & ((1u << LOOKUP_BITS) - 1);
}

struct Link* armJitLink(struct Jit* j, struct Block* from, uint32_t key, uint32_t* number);

// Helpers, called from compiled code. info: the clocks not taken from room yet, and (above 16) those that the block still counts on behind the instruction,
// or NO_CHECK. h.leaves says whether to leave
uint32_t armHelpLoad(uint32_t address, const struct Op* o, uint32_t info);
void armHelpStore(uint32_t address, const struct Op* o, uint32_t info);
void armHelpExecute(uint32_t none, const struct Op* o, uint32_t info);

bool armBackendInit(struct Jit* j);
bool armBackendCompile(struct Jit* j, struct Block* b, unsigned count);
void armBackendLink(uint8_t* site, const void* to);

#endif
#endif

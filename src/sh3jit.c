/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "sh3jit-internal.h"

#if SH3_JIT

#include "cpush3ops.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct Jit jit;                       // (one for the processor that runs: no board has two)

// --- Decoding ---

// Where the program's longwords are, and how many bytes there are from pc on. at: its place in area 3, or OUTSIDE
static const uint8_t* sourceOf(const struct Jit* j, uint32_t pc, uint32_t* room, int32_t* at) {
	uint32_t const physical = pc & 0x1FFFFFFF;
	*room = 0, *at = OUTSIDE;
	if (pc >= 0xE0000000 || pc >> 29 == 5 || pc & 1) {
		return NULL;                         // (without the cache each instruction is an access of its own)
	}
	if (physical - BLOCK_AT < j->bus->ramSize) {
		*at = (int32_t) (physical - BLOCK_AT);
		*room = j->bus->ramSize - (uint32_t) *at;
		return (const uint8_t*) j->bus->ram + *at;
	}
	if (physical >> 26 == 0) {
		uint32_t const in = physical & (j->bus->romSize - 1);
		*room = j->bus->romSize - in;
		return (const uint8_t*) j->bus->rom + in;
	}
	return NULL;
}

static uint16_t opAt(const uint8_t* source) {  // (longwords in the host's order)
	uint16_t op;
	memcpy(&op, (const uint8_t*) ((uintptr_t) source ^ 2), sizeof(op));
	return op;
}

static bool isCompiled(unsigned kind) {      // the rest is rare, or changes how the processor runs
	switch (kind) {
	case I_LDCL_SR: case I_TAS: case I_MACL: case I_MACW: case I_ANDB: case I_XORB: case I_ORB: case I_SLEEP: case I_RTE: case I_TRAPA: case I_ILLEGAL:
		return false;
	default:
		return true;
	}
}

static bool isJump(unsigned kind) {
	return kind > I_ILLEGAL;
}

static bool hasSlot(unsigned kind) {
	return isJump(kind) && kind != I_BT && kind != I_BF;
}

static bool ends(unsigned kind) {            // no going on behind it
	return hasSlot(kind) && kind != I_BTS && kind != I_BFS;
}

static bool fitsSlot(unsigned kind) {        // (what is relative to PC is so to the jump's target there)
	return isCompiled(kind) && !isJump(kind) && kind != I_MOVW_PC && kind != I_MOVL_PC && kind != I_MOVA && kind != I_LDC_SR;
}

static uint8_t costOf(unsigned kind) {       // when no jump is taken
	switch (kind) {
	case I_MULL: case I_DMULUL: case I_DMULSL: case I_STCL_BANK: return 2;
	case I_TSTB: return 3;
	case I_LDC_SR: return 5;
	default: return 1;
	}
}

static void decode(const uint8_t* source, uint32_t pc, struct Inst* i) {
	unsigned const op = opAt(source), kind = arcSh3Kind(op);
	*i = (struct Inst) { .pc = pc, .op = (uint16_t) op, .kind = (uint8_t) kind, .cost = costOf(kind), .to = 1 };
	if (kind == I_BRA || kind == I_BSR) {
		i->to = pc + 4 + (uint32_t) ((int32_t) (int16_t) (op << 4) >> 3);
	} else if (kind == I_BT || kind == I_BF || kind == I_BTS || kind == I_BFS) {
		i->to = pc + 4 + (uint32_t) (int8_t) op * 2;
	}
}

// --- Blocks ---

static struct Block** hashOf(struct Jit* j, uint32_t pc) {
	return &j->hash[lookupAt(pc) & (HASH - 1)];
}

struct Link* sh3JitLink(struct Jit* j, struct Block* from, uint32_t pc, uint32_t* number) {
	uint32_t n = j->linkSpare;
	if (n) {
		j->linkSpare = (uint32_t) (uintptr_t) j->links[n - 1];
	} else if (j->linkCount == j->linkCap) {
		uint32_t const cap = j->linkCap ? j->linkCap * 2 : 4096;
		struct Link** const more = realloc(j->links, cap * sizeof(*more));
		if (!more) {
			return NULL;
		}
		j->links = more, j->linkCap = cap;
	}
	struct Link* const l = &from->out[from->outs++];
	n = n ? n : ++j->linkCount;
	*l = (struct Link) { .pc = pc, .from = from, .number = n };
	j->links[n - 1] = l;
	*number = n;
	return l;
}

// A block's links' numbers are for others again: until then each spare one's place has the next's number
static void spareLinks(struct Jit* j, struct Block* b) {
	while (b->outs) {
		uint32_t const n = b->out[--b->outs].number;
		j->links[n - 1] = (struct Link*) (uintptr_t) j->linkSpare;
		j->linkSpare = n;
	}
}

static void freeBlock(struct Block* b) {
	free(b->out), free(b->bytes), free(b);
}

// What nothing finds: a place that belongs to another entry. (A program that has gone astray can jump to any address, odd ones too, and there is no code here.)
static struct Lookup nowhere(uint32_t n) {
	return (struct Lookup) { .pc = lookupAt(1) == n ? 3 : 1 };
}

static void setLookup(struct Jit* j, uint32_t pc, void* code) {
	struct Lookup* const l = &j->lookup[lookupAt(pc)];
	if (code) {
		*l = (struct Lookup) { .pc = pc, .code = code };
	} else if (l->pc == pc) {
		*l = nowhere(lookupAt(pc));
	}
}

static unsigned pageOf(uint32_t at) {
	return at >> 10 & (PAGES - 1);
}

#define EACH_PAGE(b, n) (unsigned n = pageOf((uint32_t) (b)->at), end_ = (pageOf((uint32_t) (b)->at + (b)->size - 1) + 1) & (PAGES - 1); n != end_; n = (n + 1) & (PAGES - 1))
#define EACH_BYTE(b, n) (unsigned n = sh3CodeAt((uint32_t) (b)->at), end_ = (sh3CodeAt((uint32_t) (b)->at + (b)->size - 1) + 1) & (SH3_MAP - 1); n != end_; n = (n + 1) & (SH3_MAP - 1))

static void markPages(struct Jit* j, const struct Block* b) {
	for EACH_BYTE(b, n) {
		j->map[n] = 1;
	}
}

static bool addPages(struct Jit* j, struct Block* b) {
	if (b->at == OUTSIDE) {
		return true;
	}
	for EACH_PAGE(b, n) {
		struct PageNode* const node = malloc(sizeof(*node));
		if (!node) {
			return false;
		}
		*node = (struct PageNode) { b, j->pages[n] };
		j->pages[n] = node;
	}
	markPages(j, b);
	return true;
}

static void dropPages(struct Jit* j, const struct Block* b) {
	for EACH_PAGE(b, n) {
		for (struct PageNode** at = &j->pages[n]; *at; at = &(*at)->next) {
			if ((*at)->block == b) {
				struct PageNode* const gone = *at;
				*at = gone->next;
				free(gone);
				break;
			}
		}
	}
	for EACH_BYTE(b, n) {
		j->map[n] = 0;
	}
	for EACH_PAGE(b, n) {
		for (const struct PageNode* node = j->pages[n]; node; node = node->next) {
			markPages(j, node->block);
		}
	}
}

static void removeBlock(struct Jit* j, struct Block* b) {
	if (!b->valid) {
		return;
	}
	b->valid = false;
	j->live[b->stretch] -= b->length;
	j->kills++;
	if (!b->careful) {
		setLookup(j, b->pc, NULL);
	}
	for (struct Link* l = b->incoming; l; l = l->next) {
		l->to = NULL;
		sh3BackendLink(l->site, l->stub);
	}
	b->incoming = NULL;
	for (unsigned n = 0; n < b->outs; n++) {
		struct Link* const l = &b->out[n];
		if (l->to) {
			struct Link** at = &l->to->incoming;
			while (*at && *at != l) {
				at = &(*at)->next;
			}
			if (*at) {
				*at = l->next;
			}
			l->to = NULL;
			sh3BackendLink(l->site, l->stub);
		}
	}
	if (!b->careful && b->at != OUTSIDE) {
		dropPages(j, b);
	}
	if (b->twin) {
		removeBlock(j, b->twin);
	}
}

// Lays a stretch out from its start: nothing in it may be in use
static void fill(struct Jit* j, unsigned n) {
	uint8_t* const base = j->start + (size_t) n * j->stretchSize;
	j->stretch = n;
	j->hot = base, j->hotEnd = base + j->stretchSize / 8 * 3;
	j->cold = j->hotEnd, j->coldEnd = base + j->stretchSize;
}

static void takeOff(struct Block** list, const struct Block* b, bool hash) {
	while (*list && *list != b) {
		list = hash ? &(*list)->hashNext : &(*list)->stretchNext;
	}
	if (*list) {
		*list = hash ? b->hashNext : b->stretchNext;
	}
}

// All blocks with code in a stretch go, each with its careful copy or the block it is a copy of, so nothing leads there
static void evict(struct Jit* j, unsigned n) {
	while (j->in[n]) {
		struct Block* const b = j->in[n];
		struct Block* const pair[2] = { b, b->twin };
		removeBlock(j, b);
		for (unsigned i = 0; i < 2; i++) {
			struct Block* const gone = pair[i];
			if (gone) {
				takeOff(&j->in[gone->stretch], gone, false);
				if (!gone->careful) {
					takeOff(hashOf(j, gone->pc), gone, true);
				}
				spareLinks(j, gone);
				freeBlock(gone);
			}
		}
	}
	j->reclaims++;
}

// Goes on in the next stretch, or, with all of them begun, in the one with the least code still in use. Not in the one just filled, nor where the
// block is that gets a careful copy.
static bool nextStretch(struct Jit* j) {
	if (j->used < j->stretches) {
		fill(j, j->used++);
		return true;
	}
	int least = -1;
	for (unsigned n = 0; n < j->stretches; n++) {
		if (n != j->stretch && !(j->pinned && n == j->pinned->stretch) && (least < 0 || j->live[n] < j->live[least])) {
			least = (int) n;
		}
	}
	if (least < 0) {
		return false;
	}
	evict(j, (unsigned) least);
	fill(j, (unsigned) least);
	return true;
}

static void flush(struct Jit* j) {
	for (unsigned n = 0; n < STRETCHES; n++) {
		for (struct Block* b = j->in[n], *next; b; b = next) {
			next = b->stretchNext;
			freeBlock(b);
		}
		j->in[n] = NULL, j->live[n] = 0;
	}
	memset(j->hash, 0, sizeof(j->hash));
	for (unsigned p = 0; p < PAGES; p++) {
		for (struct PageNode* n = j->pages[p], *next; n; n = next) {
			next = n->next;
			free(n);
		}
		j->pages[p] = NULL;
	}
	memset(j->map, 0, sizeof(j->map));
	for (unsigned n = 0; n < 1u << LOOKUP_BITS; n++) {
		j->lookup[n] = nowhere(n);
	}
	j->linkCount = j->linkSpare = 0;
	j->used = 1;
	j->killed = true;
	fill(j, 0);
	j->flushes++;
}

static bool among(const uint32_t* list, uint32_t pc) {
	return list[pc >> 1 & 63] == pc;
}

static struct Block* compile(struct Jit* j, uint32_t pc, bool careful) {
	uint32_t room;
	int32_t place;
	const uint8_t* const source = sourceOf(j, pc, &room, &place);
	if (!source || among(j->idle, pc)) {
		return NULL;
	}
	unsigned const lead = pc & 2;            // (blocks are kept from a longword on)
	// The same code as before, come back
	for (struct Block* b = *hashOf(j, pc); b && !careful; b = b->hashNext) {
		if (b->pc == pc && !b->valid && b->source == source - lead && !memcmp(b->bytes, b->source, b->size)) {
			b->valid = true;
			j->live[b->stretch] += b->length;
			if (b->twin) {
				b->twin->valid = true;
				j->live[b->twin->stretch] += b->twin->length;
			}
			b->fires = 0;
			if (!addPages(j, b)) {
				return NULL;
			}
			setLookup(j, pc, b->entry);
			j->revived++;
			return b;
		}
	}
	struct Inst in[MAX_INSTS], slots[MAX_INSTS];
	uint32_t past = 0, check = 0, at = 0, backTo = 1, backAt = 0, size;
	unsigned count = 0, delays = 0;
	for (;;) {
		struct Inst* const i = &in[count];
		if (count && !((pc + at) & (LINE - 1))) {
			if (count + LINE / 2 > MAX_INSTS || backTo == pc || room - at < 2 * LINE) {
				break;                       // (a loop's own block is no longer than it has to be)
			}
			check = past;
		}
		if (room - at < 4) {
			return NULL;
		}
		decode(source + at, pc + at, i);
		if (!isCompiled(i->kind)) {
			break;
		}
		if (hasSlot(i->kind)) {
			struct Inst* const s = &slots[delays];
			decode(source + at + 2, pc + at + 2, s);
			if (!fitsSlot(s->kind)) {
				break;
			}
			i->slot = (uint8_t) delays++;
		}
		if (!(i->to & 1) && i->to <= i->pc && i->pc + 4 - i->to <= IDLE_FAR && backTo & 1) {
			backTo = i->to, backAt = i->pc + 2;
		}
		past += i->cost, at += 2, count++;
		if (ends(i->kind)) {
			break;
		}
	}
	if (!count) {
		return NULL;
	}
	size = (lead + at + (hasSlot(in[count - 1].kind) ? 2 : 0) + 3) & ~3u;
	struct Block* const b = calloc(1, sizeof(*b));
	if (!b) {
		return NULL;
	}
	b->pc = pc, b->size = size, b->source = source - lead, b->at = place == OUTSIDE ? OUTSIDE : place - (int32_t) lead;
	b->careful = careful, b->backTo = backTo, b->backAt = backAt;
	b->bytes = malloc(size);
	b->out = calloc(count + 2, sizeof(*b->out));
	if (!b->bytes || !b->out) {
		freeBlock(b);
		return NULL;
	}
	memcpy(b->bytes, b->source, size);
	for (unsigned tries = 0; ; tries++) {
		const uint8_t* const hot = j->hot;
		const uint8_t* const cold = j->cold;
		if (j->hotEnd - hot >= HOT_ROOM && j->coldEnd - cold >= COLD_ROOM && sh3BackendCompile(j, b, in, count, slots, check)) {
			b->length = (uint32_t) ((j->hot - hot) + (j->cold - cold));
			break;
		}
		spareLinks(j, b);
		uint64_t const reclaims = j->reclaims;
		bool const more = !tries && nextStretch(j);
		j->killed |= reclaims != j->reclaims;  // a link that the caller has may be gone
		if (!more) {
			freeBlock(b);
			return NULL;
		}
	}
	b->valid = true;
	b->stretch = (uint8_t) j->stretch;
	j->live[b->stretch] += b->length;
	b->stretchNext = j->in[b->stretch], j->in[b->stretch] = b;
	j->compiled++;
	if (careful) {
		j->carefuls++;
		return b;
	}
	b->hashNext = *hashOf(j, pc), *hashOf(j, pc) = b;
	if (!addPages(j, b)) {
		removeBlock(j, b);
		return NULL;
	}
	setLookup(j, pc, b->entry);
	return b;
}

static struct Block* find(struct Jit* j, uint32_t pc) {
	for (struct Block* b = *hashOf(j, pc); b; b = b->hashNext) {
		if (b->pc == pc && b->valid) {
			return b;
		}
	}
	return NULL;
}

// --- Changes to the program ---

void sh3JitWritten(uint32_t at, unsigned size) {
	struct Jit* const j = &jit;
	j->writes++;
	for (unsigned n = pageOf(at), end = (pageOf(at + size - 1) + 1) & (PAGES - 1); n != end; n = (n + 1) & (PAGES - 1)) {
		for (struct PageNode* node = j->pages[n]; node; ) {
			struct Block* const b = node->block;
			if (at < (uint32_t) b->at + b->size && at + size > (uint32_t) b->at && memcmp(b->bytes, b->source, b->size)) {
				removeBlock(j, b);
				j->killed = true;
				node = j->pages[n];          // (its copy, or another list's node, may have gone as well)
			} else {
				node = node->next;
			}
		}
	}
}

// Blocks whose program isn't what it was go
static void verify(struct Jit* j) {
	for (unsigned n = 0; n < j->used; n++) {
		for (struct Block* b = j->in[n]; b; b = b->stretchNext) {
			if (b->valid && !b->careful && memcmp(b->bytes, b->source, b->size)) {
				removeBlock(j, b);
			}
		}
	}
	j->remapped = false;
}

void sh3JitLoaded(void) {
	jit.remapped = true;
}

void sh3JitForget(void) {
	if (jit.ready) {
		flush(&jit);
	}
	jit.p = NULL;
}

// --- From compiled code ---

// How far compiled code may go at once, so that the clocks are a number of 32 bits
static int64_t limitOf(const struct ArcSh3* p) {
	int64_t const stop = sh3Limit(), far = p->clock + 0x20000000;
	return stop < far ? stop : far;
}

// (with the statistics) Where the most calls come from
static struct Place { uint32_t at; uint64_t count; } places[4096], data[4096];
static void counts(struct Place* list, uint32_t at) {
	struct Place* const l = &list[(at >> 1 ^ at >> 13) & 4095];
	l->count = l->at == at ? l->count + 1 : 1;
	l->at = at;
}
static void count(uint32_t pc) {
	counts(places, pc);
}
static void most(struct Place* list) {
	for (unsigned k = 0; k < 32; k++) {
		unsigned first = 0;
		for (unsigned n = 1; n < 4096; n++) {
			first = list[n].count > list[first].count ? n : first;
		}
		fprintf(stderr, " %X:%llu", list[first].at, (unsigned long long) list[first].count);
		list[first].count = 0;
	}
}

static inline int64_t clockAt(const struct Jit* j, uint32_t info) {
	return j->h.limit - j->h.room + (info & 0xFFFF);
}

static inline void inside(struct Jit* j, int64_t clock, uint32_t info) {
	j->p->clock = clock;
	int64_t const limit = limitOf(j->p);
	uint32_t const rest = info >> 16;
	j->h.leaves = j->killed || (rest != NO_CHECK && limit <= clock + (int64_t) rest);
	j->h.limit = limit > clock ? limit : clock;  // (the board may have ended the run, by a limit long ago; the clock is worked out from this one)
	j->h.room = (int32_t) (j->h.limit - clock + (info & 0xFFFF));
}

// (with the statistics) What the fast way didn't do
static void went(struct Jit* j, uint32_t address) {
	const uint32_t* const set = j->p->cache[address >> 4 & (ARC_SH3_SETS - 1)];
	unsigned way = 0;
	if ((address & 0x1FFFFFFF) - BLOCK_AT >= j->bus->ramSize) {
		bool const registers = address >= 0xE0000000 || (address & 0x1C000000) == 0x04000000;
		counts(data, registers ? address : address & ~0xFFFu);
		j->went[registers ? 7 : 6]++;
	} else if (address >> 29) {
		j->went[address >> 29 == 5 ? 5 : 0]++;
	} else {
		while (way < ARC_SH3_WAYS && set[way] >> 2 != address >> 4) {
			way++;
		}
		j->went[way]++;
	}
}

uint32_t sh3HelpLoad(uint32_t address, uint64_t pcSize, uint32_t info) {
	struct Jit* const j = &jit;
	int64_t clock = clockAt(j, info);
	if (j->stats) {
		j->helped[0]++;
		went(j, address);
		count((uint32_t) pcSize);
	}
	uint32_t const value = sh3Load(j->p, address, (int) (pcSize >> 32), (uint32_t) pcSize, &clock);
	inside(j, clock, info);
	return value;
}

void sh3HelpStore(uint32_t address, uint64_t pcSize, uint32_t info) {
	struct Jit* const j = &jit;
	int64_t clock = clockAt(j, info);
	if (j->stats) {
		j->helped[1]++;
		went(j, address);
		count((uint32_t) pcSize);
	}
	sh3Store(j->p, address, j->h.data, (int) (pcSize >> 32), (uint32_t) pcSize, &clock);
	inside(j, clock, info);
}

void sh3HelpLine(uint32_t pc, uint32_t none, uint32_t info) {
	struct Jit* const j = &jit;
	int64_t clock = clockAt(j, info);
	(void) none;
	j->helped[2]++;
	sh3Line(j->p, pc, &clock);
	inside(j, clock, info);
}

void sh3HelpPrefetch(uint32_t address, uint32_t none, uint32_t info) {
	struct Jit* const j = &jit;
	(void) none;
	j->helped[3]++;
	sh3Prefetch(j->p, address, clockAt(j, info));
}

uint32_t sh3HelpStatus(uint32_t sr, uint32_t none, uint32_t info) {
	struct Jit* const j = &jit;
	(void) none;
	if (!sh3Status(j->p, sr)) {
		return 1;
	}
	inside(j, clockAt(j, info), info);
	return 0;
}

uint32_t sh3HelpWritten(uint32_t at, uint32_t size) {
	sh3JitWritten(at, size);
	return jit.killed;
}

// --- Waiting loops: the exact processor's ---

bool sh3JitWorks(void) {
	return !jit.failed;
}

bool sh3JitWaits(uint32_t pc) {
	return among(jit.idle, pc);
}

void sh3JitWaited(uint32_t pc) {
	jit.idleRounds[pc >> 1 & 63] = 0;
	jit.skips++;
}

// An event came while the program was at pc: if that is in a loop time after time, it may only be waiting
static void nominate(struct Jit* j, uint32_t pc) {
	uint32_t room;
	int32_t at;
	if (!sourceOf(j, pc, &room, &at) || at == OUTSIDE) {
		return;
	}
	for (struct PageNode* n = j->pages[pageOf((uint32_t) at)]; n; n = n->next) {
		struct Block* const b = n->block;
		if (b->backTo & 1 || pc < b->backTo || pc > b->backAt || among(j->notIdle, b->backTo)) {
			continue;
		}
		if (j->round - b->hitRound > IDLE_WINDOW) {
			b->hits = 0;
		}
		b->hitRound = j->round;
		if (++b->hits >= IDLE_NOMINATE) {
			uint32_t const to = b->backTo;
			j->idle[to >> 1 & 63] = to;
			j->idleRounds[to >> 1 & 63] = 0;
			struct Block* const first = find(j, to);
			if (first) {
				removeBlock(j, first);
			}
			return;
		}
	}
}

// --- Running ---

static void stopped(int signal);

static bool begin(struct Jit* j, struct ArcSh3* p, const struct ArcSh3Bus* b) {
	if (!j->ready && !j->failed) {
		const char* const set = getenv("ARQCADE_JIT");
		const char* const small = getenv("ARQCADE_JITSMALL");  // to see code memory run out soon
		bool const tiny = small && *small == '1';
		j->stats = getenv("ARQCADE_JITSTATS") != NULL;
		if (j->stats) {
			signal(SIGTERM, stopped);
		}
		j->failed = (set && *set == '0') || !sh3BackendInit(j);
		j->stretchSize = tiny ? SMALL_STRETCH : STRETCH, j->stretches = tiny ? SMALL_STRETCHES : STRETCHES;
		j->ready = !j->failed;
	}
	if (!j->ready || b->ramSize & (b->ramSize - 1) || b->ramSize > 1u << 26 || b->ramSize < 1024) {
		return false;
	}
	j->p = p, j->bus = b, j->ramBits = (unsigned) __builtin_ctz(b->ramSize);
	j->h.cpu = p, j->h.ram = b->ram, j->h.lookup = j->lookup;
	for (unsigned n = 0; n < 64; n++) {
		j->idle[n] = j->notIdle[n] = 1;
	}
	flush(j);
	j->remapped = false;
	sh3Code = j->map;
	return true;
}

static struct Block* wanted(struct Jit* j, uint32_t pc) {
	struct Block* b = find(j, pc);
	uint8_t* const seen = &j->seen[lookupAt(pc)];
	if (!b && ++*seen >= COMPILE_AFTER) {
		*seen = COMPILE_AFTER;
		b = compile(j, pc, false);
	}
	return b;
}

bool sh3JitRun(struct ArcSh3* p, const struct ArcSh3Bus* bus, bool* within) {
	struct Jit* const j = &jit;
	if (!sh3JitOn || ((j->p != p || j->bus != bus || j->h.ram != bus->ram) && !begin(j, p, bus))) {
		return false;
	}
	if (p->clock >= sh3Limit()) {
		return false;                        // (the exact one leaves at once)
	}
	if (j->remapped) {
		verify(j);
	}
	if (among(j->idle, p->pc)) {
		unsigned const n = p->pc >> 1 & 63;
		if (++j->idleRounds[n] > IDLE_GIVE_UP) {
			j->idle[n] = 1, j->notIdle[n] = p->pc;  // it does something: compiled, as other loops are
		}
		return false;
	}
	const struct Lookup* const l = &j->lookup[lookupAt(p->pc)];
	void* code = l->pc == p->pc ? l->code : NULL;
	if (!code) {
		struct Block* const b = wanted(j, p->pc);
		if (!b) {
			j->refused++;
			if (j->stats) {
				count(p->pc | 1);
			}
			return false;
		}
		setLookup(j, p->pc, b->entry);
		code = b->entry;
	}
	j->round++;
	for (;;) {
		j->killed = false;
		j->h.limit = limitOf(p);
		j->h.room = (int32_t) (j->h.limit - p->clock);
		j->h.link = 0;
		j->entries++;
		j->enter(j->map, code);
		p->clock = j->h.limit - j->h.room;
		p->pc = j->h.pc;
		if (!j->h.link) {
			break;
		}
		// A way on that isn't linked yet
		struct Link* const way = j->links[j->h.link - 1];
		j->exits[0]++;
		struct Block* const to = wanted(j, way->pc);
		if (!to || j->killed) {
			break;                           // (the link may have gone)
		}
		if (!way->to) {
			way->to = to, way->next = to->incoming, to->incoming = way;
			sh3BackendLink(way->site, to->entry);
		}
		code = to->entry;
		if (p->clock >= sh3Limit()) {
			break;
		}
	}
	*within = j->h.inside && !j->h.link;
	if (*within) {
		if (j->stats) {
			uint32_t room;
			int32_t at;
			const uint8_t* const source = sourceOf(j, p->pc, &room, &at);
			j->ends[source ? arcSh3Kind(opAt(source)) : I_ILLEGAL]++;
		}
		return false;
	}
	if (sh3Limit() - p->clock > MAX_INSTS * 4) {
		return true;                         // nothing is due: a place without a block, which gets one or is run by the exact processor
	}
	if (++j->exits[1] % IDLE_SAMPLE == 0) {
		nominate(j, p->pc);
	}
	if (p->clock >= sh3Limit()) {
		return true;
	}
	// Something is due inside of the block here, which has no careful copy yet
	struct Block* const b = find(j, p->pc);
	if (b && !b->twin && ++b->fires >= CAREFUL_AFTER) {
		j->exits[2]++;
		j->pinned = b;
		struct Block* const twin = compile(j, p->pc, true);
		j->pinned = NULL;
		if (twin) {
			b->twin = twin, twin->twin = b;
			sh3BackendLink(b->late, twin->entry);
			return true;                     // to go into it
		}
	}
	j->exits[3]++;
	return false;
}

static __attribute__((destructor)) void report(void) {
	const struct Jit* const j = &jit;
	static const char* const names[] = {
		#define NAME(name) #name,
		INSTRUCTIONS(NAME) JUMPS(NAME)
	};
	if (!j->stats) {
		return;
	}
#define N(field) (unsigned long long) j->field
	fprintf(stderr, "jit: compiled %llu careful %llu back %llu gone %llu stretches emptied %llu flushed %llu; entered %llu, left unlinked %llu, for what is due %llu, for a careful copy"
		" %llu, inside %llu; loops passed over %llu, writes %llu, no block %llu; calls: loads %llu stores %llu lines %llu prefetches %llu\n", N(compiled), N(carefuls), N(revived),
		N(kills), N(reclaims), N(flushes), N(entries), N(exits[0]), N(exits[1]), N(exits[2]), N(exits[3]), N(skips), N(writes), N(refused), N(helped[0]), N(helped[1]),
		N(helped[2]), N(helped[3]));
#undef N
	fprintf(stderr, "jit: left within a line before:");
	for (unsigned n = 0; n < I_ALL; n++) {
		if (j->ends[n] > 100) {
			fprintf(stderr, " %s:%llu", names[n], (unsigned long long) j->ends[n]);
		}
	}
	fprintf(stderr, "\njit: loops that wait:");
	for (unsigned n = 0; n < 64; n++) {
		if (!(j->idle[n] & 1)) {
			fprintf(stderr, " %X", j->idle[n]);
		}
	}
	fprintf(stderr, "\njit: calls to area 3 by other addresses %llu, lines before %llu %llu %llu, missed %llu, area 3 past the cache %llu, other memory %llu, registers %llu", (unsigned long long) j->went[0],
		(unsigned long long) j->went[1], (unsigned long long) j->went[2], (unsigned long long) j->went[3], (unsigned long long) j->went[4], (unsigned long long) j->went[5],
		(unsigned long long) j->went[6], (unsigned long long) j->went[7]);
	fprintf(stderr, "\njit: most calls from, and (odd, 1 less) no block at:");
	most(places);
	fprintf(stderr, "\njit: most calls to registers and (by the 4 KiB) other memory:");
	most(data);
	fprintf(stderr, "\n");
}

static void stopped(int signal) {
	(void) signal;
	report();
	_exit(99);
}

#endif

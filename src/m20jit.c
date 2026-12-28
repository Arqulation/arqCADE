/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "m20jit-internal.h"

bool m20JitOn = true, m20PatchAll = false, m20Fresh = false;
static const uint8_t none[M20_MAP];
const uint8_t* m20Code = none;

#if M20_JIT

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static struct Jit jits[SIDES];
static struct Jit* now = &jits[0];           // the one of the processor that runs

// --- Decoding ---

static uint32_t reached(const struct Jit* j, uint32_t pc) {
	return pc & (UINT32_MAX >> (32 - j->host.reach));
}

// Where the program is in the host's memory, and how many bytes there are from pc on
static const uint8_t* sourceOf(const struct Jit* j, uint32_t pc, uint32_t* room) {
	uint32_t const at = reached(j, pc), page = at >> PAGE_BITS, in = at & (PAGE - 1);
	const uint8_t* const from = j->host.read[page];
	*room = 0;
	if (!from) {
		return NULL;
	}
	*room = PAGE - in;
	if (page + 1 < 1u << (j->host.reach - PAGE_BITS) && j->host.read[page + 1] == from + PAGE) {
		*room += PAGE;
	}
	return from + in;
}

static void forgetKinds(struct Jit* j) {
	unsigned const all = j->host.reach ? 1u << (j->host.reach - PAGE_BITS) : 0;
	memset(j->kind, 0, all < ENDS ? all : ENDS);
	if (all > ENDS) {
		memset(j->kind + all - ENDS, 0, ENDS);
	}
}

// May the processor write to what it reads at pc, there or anywhere else?
static bool changes(struct Jit* j, uint32_t pc) {
	uint32_t const page = reached(j, pc) >> PAGE_BITS;
	if (!j->kind[page]) {
		j->kind[page] = 1;
		unsigned const all = 1u << (j->host.reach - PAGE_BITS);
		for (unsigned n = 0; n < all; n++) {
			n = n == ENDS && all > 2 * ENDS ? all - ENDS : n;
			if (j->host.write[n] == j->host.read[page]) {
				j->kind[page] = 2;
				break;
			}
		}
	}
	return j->kind[page] == 2;
}

static bool ends(const struct M20Inst* i) {  // no going on behind it
	return i->kind >= M20C_BRA || i->kind == M20C_OTHER;
}

// --- Loops that may only wait ---

static struct Loop* loopAt(struct Jit* j, uint32_t pc) {
	return &j->loops[(pc ^ pc >> 10) & (LOOPS - 1)];
}

static bool waits(struct Jit* j, uint32_t pc) {
	const struct Loop* const l = loopAt(j, pc);
	return l->idle && l->from == pc;
}

// A jump at `last` goes a short way back, over nothing but what might be waiting
static void loopFound(struct Jit* j, uint32_t from, uint32_t last) {
	struct Loop* const l = loopAt(j, from);
	if (l->from != from) {
		*l = (struct Loop) { .from = from, .last = last, .idle = true, .need = 8 };
	}
}

// --- Blocks ---

static struct Block** hashOf(struct Jit* j, uint32_t pc) {
	return &j->hash[lookupAt(pc) & (HASH - 1)];
}

struct Link* m20JitLink(struct Jit* j, struct Block* from, uint32_t pc, uint32_t* number) {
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
	free(b->out), free(b->fields), free(b->bytes), free(b);
}

static void setLookup(struct Jit* j, uint32_t pc, void* code) {
	struct Lookup* const l = &j->lookup[lookupAt(pc)];
	if (code) {
		*l = (struct Lookup) { .pc = pc, .code = code };
	} else if (l->pc == pc) {
		*l = (struct Lookup) { .pc = (uint32_t) NOWHERE, .code = j->miss };    // nothing has this
	}
}

// (three bytes more to the front: a write that reaches into the next 64 bytes is only looked up where it begins)
static uintptr_t startOf(const struct Block* b) {
	return (uintptr_t) b->source - 3;
}

static uintptr_t endOf(const struct Block* b) {
	return (uintptr_t) b->source + b->size - 1;
}

static unsigned pageOf(uintptr_t at) {
	return at >> 10 & (PAGES - 1);
}

static unsigned mapOf(uintptr_t at) {
	return at >> M20_MAP_SHIFT & (M20_MAP - 1);
}

#define EACH_PAGE(b, n) (unsigned n = pageOf(startOf(b)), end_ = (pageOf(endOf(b)) + 1) & (PAGES - 1); n != end_; n = (n + 1) & (PAGES - 1))
#define EACH_BYTE(b, n) (unsigned n = mapOf(startOf(b)), end_ = (mapOf(endOf(b)) + 1) & (M20_MAP - 1); n != end_; n = (n + 1) & (M20_MAP - 1))

static void markPages(struct Jit* j, const struct Block* b) {
	for EACH_BYTE(b, n) {
		j->map[n] = 1;
	}
}

static bool addPages(struct Jit* j, struct Block* b) {
	if (!b->inRam) {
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
		m20BackendLink(l->site, l->stub);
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
			m20BackendLink(l->site, l->stub);
		}
	}
	if (!b->careful && b->inRam) {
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
	j->hot = base, j->hotEnd = base + j->stretchSize / 2;
	j->cold = j->hotEnd, j->coldEnd = base + j->stretchSize;
}

// Is the program at source what the block was compiled from? What it reads as it runs may differ
static bool same(const struct Block* b, const uint8_t* source) {
	unsigned from = 0;
	for (unsigned n = 0; n < b->fieldCount; n++) {
		const struct Field* const f = &b->fields[n];
		if (f->live) {
			if (memcmp(b->bytes + from, source + from, f->at - from)) {
				return false;
			}
			from = f->at + f->bytes;
		}
	}
	return !memcmp(b->bytes + from, source + from, b->size - from);
}

static struct Rewrite* rewriteOf(struct Jit* j, const uint8_t* at) {
	return &j->rewrites[((uintptr_t) at >> 1) & (REWRITES - 1)];
}

static bool isPatched(struct Jit* j, const uint8_t* at) {
	const struct Rewrite* const r = rewriteOf(j, at);
	return m20PatchAll || (r->at == at && r->count >= PATCHED_AFTER);
}

// Is it from before one of its numbers turned out to be changed time after time?
static bool isDated(struct Jit* j, const struct Block* b) {
	for (unsigned n = 0; n < b->fieldCount; n++) {
		if (!b->fields[n].live && isPatched(j, b->source + b->fields[n].at)) {
			return true;
		}
	}
	return false;
}

static void countRewrites(struct Jit* j, const struct Block* b, uintptr_t at, unsigned size) {
	for (unsigned n = 0; n < b->fieldCount; n++) {
		const struct Field* const f = &b->fields[n];
		const uint8_t* const p = b->source + f->at;
		if (!f->live && at < (uintptr_t) p + f->bytes && at + size > (uintptr_t) p) {
			struct Rewrite* const r = rewriteOf(j, p);
			if (r->at != p) {
				r->at = p, r->count = 0;
			}
			r->count += r->count < 255;
		}
	}
}

// Which of an instruction's numbers can be read as it runs
static bool mayPatch(const struct M20Inst* i, const struct M20Operand* o) {
	switch (i->kind) {
	case M20C_MOVE: case M20C_MOVEA: case M20C_ADD: case M20C_SUB: case M20C_AND: case M20C_OR: case M20C_EOR: case M20C_CMP: case M20C_ADDA: case M20C_SUBA:
	case M20C_CMPA: case M20C_TST: case M20C_CLR: case M20C_NEG: case M20C_NOT: case M20C_MULU: case M20C_MULS: case M20C_LEA: case M20C_PEA:
		return o->bytes;
	default: return false;
	}
}

static void addField(struct Jit* j, struct Block* b, const struct M20Inst* i, struct M20Operand* o) {
	if (!b->inRam || !mayPatch(i, o)) {
		return;
	}
	struct Field* const f = &b->fields[b->fieldCount];
	*f = (struct Field) { .at = (uint16_t) (i->pc - b->pc + o->field), .bytes = o->bytes };
	const struct Block* const parent = b->careful ? j->pinned : NULL;  // (the same ones: they come and go together)
	f->live = o->live = parent && b->fieldCount < parent->fieldCount ? parent->fields[b->fieldCount].live : isPatched(j, b->source + f->at);
	b->fieldCount++;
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
	forgetKinds(j);
	for (unsigned n = 0; n < 1u << LOOKUP_BITS; n++) {
		j->lookup[n] = (struct Lookup) { .pc = (uint32_t) NOWHERE, .code = j->miss };
	}
	j->linkCount = j->linkSpare = 0;
	j->used = 1;
	j->killed = true;
	fill(j, 0);
	j->flushes++;
}

static struct Block* compile(struct Jit* j, uint32_t pc, bool careful) {
	uint32_t room;
	const uint8_t* const source = sourceOf(j, pc, &room);
	if (!source || waits(j, pc)) {
		return NULL;
	}
	// The same code as before, come back
	for (struct Block* b = *hashOf(j, pc); b && !careful; b = b->hashNext) {
		if (b->pc == pc && !b->valid && b->source == source && same(b, source) && !isDated(j, b)) {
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
	struct M20Inst in[MAX_INSTS];
	unsigned count = 0;
	uint32_t at = 0;
	int32_t cost = 0, need = 0;
	while (count < MAX_INSTS && room - at >= M20C_LONGEST) {
		struct M20Inst* const i = &in[count++];
		m20cDecode(source + at, pc + at, i);
		at += i->kind == M20C_OTHER ? 2 : i->length;
		need = cost, cost += m20Most(i);
		if (cost > 3500 && !ends(i)) {       // (numbers in the code are less than 4096)
			break;
		}
		if ((i->kind == M20C_BCC || i->kind == M20C_DBCC || i->kind == M20C_BRA) && i->pc - i->to < NEAR) {
			loopFound(j, i->to, i->pc);
			if (i->to == pc && waits(j, pc)) {
				return NULL;
			}
		}
		if (ends(i)) {
			break;
		}
	}
	if (!count) {
		return NULL;
	}
	struct Block* const b = calloc(1, sizeof(*b));
	if (!b) {
		return NULL;
	}
	b->pc = pc, b->size = at, b->need = need, b->source = source, b->inRam = changes(j, pc) || changes(j, pc + at - 1), b->careful = careful;
	b->bytes = malloc(at);
	b->out = calloc(count + 2, sizeof(*b->out));
	b->fields = calloc(2 * count, sizeof(*b->fields));
	if (!b->bytes || !b->out || !b->fields) {
		freeBlock(b);
		return NULL;
	}
	memcpy(b->bytes, b->source, at);
	for (unsigned n = 0; n < count; n++) {
		addField(j, b, &in[n], &in[n].a);
		addField(j, b, &in[n], &in[n].b);
	}
	for (unsigned n = 0; n < b->fieldCount; n++) {
		j->patches += b->fields[n].live;
	}
	for (unsigned tries = 0; ; tries++) {
		const uint8_t* const hot = j->hot;
		const uint8_t* const cold = j->cold;
		if (j->hotEnd - hot >= HOT_ROOM && j->coldEnd - cold >= COLD_ROOM && m20BackendCompile(j, b, in, count)) {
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

static void written(struct Jit* j, uintptr_t at, unsigned size) {
	j->writes++;
	for (unsigned n = pageOf(at), end = (pageOf(at + size - 1) + 1) & (PAGES - 1); n != end; n = (n + 1) & (PAGES - 1)) {
		for (struct PageNode* node = j->pages[n]; node; ) {
			struct Block* const b = node->block;
			if (at < (uintptr_t) b->source + b->size && at + size > (uintptr_t) b->source && !same(b, b->source)) {
				countRewrites(j, b, at, size);
				removeBlock(j, b);
				j->killed = true;
				node = j->pages[n];          // (its copy, or another list's node, may have gone as well)
			} else {
				node = node->next;
			}
		}
	}
}

void m20JitWritten(const uint8_t* at, unsigned size) {
	for (unsigned side = 0; side < SIDES; side++) {
		if (jits[side].ready) {
			written(&jits[side], (uintptr_t) at, size);
		}
	}
}
// Blocks whose program isn't what it was go
static void verify(struct Jit* j) {
	for (unsigned n = 0; n < j->used; n++) {
		for (struct Block* b = j->in[n]; b; b = b->stretchNext) {
			uint32_t room;
			if (b->valid && !b->careful && (sourceOf(j, b->pc, &room) != b->source || room < b->size || !same(b, b->source))) {
				removeBlock(j, b);
			}
		}
	}
	forgetKinds(j);
	j->remapped = false;
}

void m20JitLoaded(void) {
	for (unsigned side = 0; side < SIDES; side++) {
		jits[side].remapped = true;
	}
}

void m20JitForget(void) {
	for (unsigned side = 0; side < SIDES; side++) {
		if (jits[side].ready) {
			flush(&jits[side]);
		}
		jits[side].host.id = NULL;
		memset(jits[side].rewrites, 0, sizeof(jits[side].rewrites));
	}
	m20Code = none;
}

// --- From compiled code ---

uint32_t m20HelpStep(uint32_t pc, uint32_t behind, uint32_t most) {
	struct Jit* const j = now;
	struct M68020* const cpu = j->host.cpu;
	int32_t const room = j->h.room;
	if (j->stats) {
		uint32_t left;
		const uint8_t* const source = sourceOf(j, pc, &left);
		j->steps[source ? source[1] : 0]++;  // (the first byte, as words are in the host's order)
	}
	j->stepped++;
	cpu->pc = pc, cpu->held = 1;
	bool leaves = false;
	j->h.room = j->host.step(room, &leaves);
	return leaves || j->killed || j->h.room <= 0 || room - j->h.room > (int32_t) most || (behind != (uint32_t) NOWHERE && cpu->pc != behind);
}

uint32_t m20HelpLoad(uint32_t address, uint32_t size) {
	struct Jit* const j = now;
	bool leaves = false;
	uint32_t const value = j->host.load(address, size, &j->h.room, &leaves);
	j->asked++;
	j->h.leaves = leaves || j->killed;
	if (j->h.leaves) {
		j->host.again(value);
	}
	return value;
}

uint32_t m20HelpWritten(const uint8_t* at, uint32_t size) {
	m20JitWritten(at, size);
	return now->killed;
}

// --- Waiting loops: the processor's own ---

bool m20JitWaits(uint32_t pc) {
	return waits(now, pc);
}

void m20JitWaited(uint32_t pc) {
	struct Loop* const l = loopAt(now, pc);
	if (l->from == pc) {
		l->rounds = 0;
	}
	now->waited++;
}

void m20JitBusy(uint32_t pc) {
	struct Loop* const l = loopAt(now, pc);
	if (l->from == pc) {
		l->idle = false, l->rounds = 0;
	}
}

// A run ended in compiled code at pc. If that is in a loop time after time, it may be waiting there now, though it didn't before
static void nominate(struct Jit* j, uint32_t pc) {
	for (uint32_t from = pc; from + NEAR >= pc && from <= pc; from--) {
		struct Loop* const l = loopAt(j, from);
		if (l->from == from && pc <= l->last && !l->idle) {
			if (++l->hits >= l->need) {
				l->hits = 0, l->rounds = 0, l->idle = true;
				l->need = l->need < 8192 ? l->need * 4 : l->need;
				struct Block* const first = find(j, from);
				if (first) {
					removeBlock(j, first);
				}
			}
			return;
		}
	}
}

// --- Running ---

static void stopped(int signal);

static bool begin(struct Jit* j, const struct M20Host* h) {
	if (!j->ready && !j->failed) {
		const char* const set = getenv("ARQCADE_JIT");
		const char* const small = getenv("ARQCADE_JITSMALL");  // to see code memory run out soon
		bool const tiny = small && *small == '1';
		j->stats = getenv("ARQCADE_JITSTATS") != NULL;
		if (j->stats) {
			signal(SIGTERM, stopped);
		}
		j->failed = (set && *set == '0') || !m20BackendInit(j);
		j->stretchSize = tiny ? SMALL_STRETCH : STRETCH, j->stretches = tiny ? SMALL_STRETCHES : STRETCHES;
		j->ready = !j->failed;
	}
	if (!j->ready || h->reach > 32) {
		return false;
	}
	j->host = *h;
	j->h.cpu = h->cpu, j->h.read = h->read, j->h.write = h->write, j->h.lookup = j->lookup;
	for (unsigned n = 0; n < LOOPS; n++) {
		j->loops[n] = (struct Loop) { .from = (uint32_t) NOWHERE };
	}
	memset(j->seen, 0, sizeof(j->seen));
	flush(j);
	j->remapped = false, j->waiting = NULL;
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

bool m20JitTurn(const struct M20Host* h) {
	struct Jit* j = now;
	if (!m20JitOn) {
		return false;
	}
	if (j->host.id != h->id) {
		j = &jits[0];
		for (unsigned side = 1; side < SIDES && j->host.id != h->id; side++) {
			if (jits[side].host.id == h->id || (j->host.id && !jits[side].host.id)) {
				j = &jits[side];
			}
		}
		if (j->host.id != h->id && !begin(j, h)) {
			return false;
		}
		now = j;
	}
	m20Code = j->map;
	return true;
}

bool m20JitRun(const struct M20Host* h, int32_t* room) {
	struct Jit* const j = now;
	struct M68020* const cpu = h->cpu;
	if (j->remapped) {
		verify(j);
	}
	uint32_t const pc = cpu->pc;
	if (waits(j, pc)) {
		struct Loop* const l = loopAt(j, pc);
		j->waiting = l;
		if (++l->rounds > GIVE_UP) {
			l->idle = false, l->rounds = 0, j->waiting = NULL;
		}
		return false;
	}
	if (j->waiting && j->waiting->idle && pc - j->waiting->from <= j->waiting->last - j->waiting->from) {
		return false;                        // (a way around something inside of it)
	}
	j->waiting = NULL;
	if (pc & 1) {
		return false;
	}
	const struct Lookup* const l = &j->lookup[lookupAt(pc)];
	void* code = l->pc == pc && l->code != j->miss ? l->code : NULL;
	if (!code) {
		struct Block* const b = wanted(j, pc);
		if (!b) {
			j->refused++;
			return false;
		}
		setLookup(j, pc, b->entry);
		code = b->entry;
	}
	int32_t const before = *room;
	j->h.room = before;
	for (;;) {
		j->killed = false;
		j->h.link = 0;
		j->entries++;
		j->enter(j->map, code);
		cpu->pc = j->h.pc, cpu->held = 1;
		if (!j->h.link) {
			break;
		}
		// A way on that isn't linked yet
		struct Link* const way = j->links[j->h.link - 1];
		j->exits[0]++;
		if (waits(j, way->pc)) {
			break;
		}
		struct Block* const to = wanted(j, way->pc);
		if (!to || j->killed) {
			break;                           // (the link may have gone)
		}
		if (!way->to) {
			way->to = to, way->next = to->incoming, to->incoming = way;
			m20BackendLink(way->site, to->entry);
		}
		code = to->entry;
		if (j->h.room <= 0) {
			break;
		}
	}
	*room = j->h.room;
	if (*room <= 0) {
		nominate(j, cpu->pc);
		return true;
	}
	// Does the run end inside of the block here, which has no careful copy yet?
	struct Block* const b = find(j, cpu->pc);
	if (!b || *room > b->need) {
		return *room != before || cpu->pc != pc;
	}
	j->exits[1]++;
	if (!b->twin && ++b->fires >= CAREFUL_AFTER) {
		j->exits[2]++;
		j->pinned = b;
		struct Block* const twin = compile(j, b->pc, true);
		j->pinned = NULL;
		if (twin) {
			b->twin = twin, twin->twin = b;
			m20BackendLink(b->late, twin->entry);
			return true;                     // to go into it
		}
	}
	return false;
}

static __attribute__((destructor)) void report(void) {
	for (unsigned side = 0; side < SIDES; side++) {
		const struct Jit* const j = &jits[side];
		if (!j->stats || !j->ready) {
			continue;
		}
#define N(field) (unsigned long long) j->field
		fprintf(stderr, "jit: compiled %llu careful %llu back %llu gone %llu stretches emptied %llu flushed %llu; entered %llu, left unlinked %llu, near a run's end %llu, for a careful copy"
			" %llu; waits passed over %llu, writes %llu, numbers read as it runs %llu, no block %llu, reads by the board %llu; by the processor itself %llu:", N(compiled), N(carefuls), N(revived), N(kills), N(reclaims), N(flushes),
			N(entries), N(exits[0]), N(exits[1]), N(exits[2]), N(waited), N(writes), N(patches), N(refused), N(asked), N(stepped));
		for (unsigned n = 0; n < 256; n++) {
			if (j->steps[n] > j->stepped / 100) {
				fprintf(stderr, " %02X:%llu", n, N(steps[n]));
			}
		}
#undef N
		fprintf(stderr, "\njit: loops that wait:");
		for (unsigned n = 0; n < LOOPS; n++) {
			if (j->loops[n].idle) {
				fprintf(stderr, " %X", j->loops[n].from);
			}
		}
		fprintf(stderr, "\n");
	}
}

static void stopped(int signal) {
	(void) signal;
	report();
	_exit(99);
}

#endif

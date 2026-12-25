/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "e132jit-internal.h"

#if E132_JIT

#include "board.h"

#include <stdio.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct Jit jit;                       // (one for the processor that runs: no board has two)

// --- Decoding ---

// Where the program is in the host's memory, and how many bytes there are from there on
static const uint8_t* sourceOf(const struct Jit* j, uint32_t pc, uint32_t* room) {
	const uint16_t* const page = j->bus->read[pc >> 16];
	if (page) {
		*room = 0x10000 - (pc & 0xFFFF);
		return (const uint8_t*) page + (pc & 0xFFFF);
	}
	if (pc >> 29 == 6) {
		*room = j->inner + 1 - (pc & j->inner);
		return (const uint8_t*) j->p->inner + (pc & j->inner);
	}
	*room = 0;
	return NULL;
}

static uint32_t half(const uint8_t* at, unsigned n) {
	uint16_t w;
	memcpy(&w, at + 2 * n, sizeof(w));
	return w;
}

static bool isSimple(unsigned kind) {        // may be behind a delayed branch
	return kind <= K_STORE;
}

// The kinds of the first instructions, two numbers' worth of register banks each
static uint8_t const pairs[32] = {
	K_STEP, K_RETURN, K_STEP, K_STEP, K_STEP, K_AND, K_ADD, K_STEP, K_CMP, K_MOV, K_ADD, K_STEP, K_TEST, K_ANDN, K_OR, K_XOR,
	K_STEP, K_NOT, K_SUB, K_STEP, K_STEP, K_AND, K_SUB, K_STEP, K_CMP, K_MOV, K_ADD, K_STEP, K_TEST, K_ANDN, K_OR, K_XOR,
};
enum { CALL, TRAP, DELAYED, FRAME, RETURN, SMALL, LARGE, SMALL_LONG, COSTS };
static const uint8_t costs[2][COSTS] = { { 2, 1, 1, 3, 4, 4, 5, 5 }, { 1, 2, 2, 1, 2, 3, 5, 4 } };  // (e132.c's)

// at: six bytes at least. An instruction that only the exact processor knows is K_STEP where the program goes on behind it, and else K_END
static void decode(const struct Jit* j, const uint8_t* at, uint32_t pc, unsigned frame, struct Inst* i) {
	static const uint32_t numbers[16] = { 16, 0, 0, 0, 32, 64, 128, 0x80000000, -8, -7, -6, -5, -4, -3, -2, -1 };
	static const uint8_t branches[6] = { SR_V, SR_Z, SR_C, SR_C | SR_Z, SR_N, SR_N | SR_Z };
	static const uint8_t conditions[8] = { 0, 0, SR_N | SR_Z, SR_N, SR_C | SR_Z, SR_C, SR_Z, SR_V };
	const uint8_t* const cost = costs[j->mameLike];
	uint32_t const op = half(at, 0), first = half(at, 1), second = half(at, 2);
	unsigned const code = op >> 8, dst = op >> 4 & 15, src = op & 15;
	bool const dg = !(op & 0x200), sg = !(op & 0x100);
#define LOCAL(n) ((uint8_t) (G_LOCAL + ((frame + (n)) & 63)))
	uint8_t const d = dg ? (uint8_t) dst : LOCAL(dst), s = sg ? (uint8_t) src : LOCAL(src);
	*i = (struct Inst) { .pc = pc, .kind = K_STEP, .len = 2, .d = d, .a = d, .b = s, .cost = 1, .frame = (uint8_t) frame, .newFrame = (uint8_t) frame };
	bool const special = dg && dst < 2, from = sg && src < 2;     // PC or SR
	if (code < 0x80) {
		unsigned const kind = pairs[code >> 2];
		bool const number = code >= 0x60, constant = code >> 2 >= 5 && code >> 2 <= 7;
		if (constant) {
			i->len = first & 0x8000 ? 6 : 4;
			i->imm = first & 0x8000 ? (first & 0x3FFF) << 16 | second | (first & 0x4000 ? 0xC0000000 : 0) : (first & 0x3FFF) | (first & 0x4000 ? 0xFFFFC000 : 0);
			i->a = s, i->b = G_NONE;
		} else if (number) {
			bool const big = code & 1;
			i->b = G_NONE;
			i->imm = big ? numbers[src] : src;
			if (big && src && src < 4) {
				i->len = src == 1 ? 6 : 4;
				i->imm = src == 1 ? first << 16 | second : src == 2 ? first : 0xFFFF0000 | first;
			}
			if (kind == K_TEST || kind == K_ANDN) {
				i->imm = big && src == 15 ? 0x7FFFFFFF : i->imm;
			}
			i->kind = (kind == K_TEST || kind == K_ADD) && !big && !src ? K_STEP : (uint8_t) kind;
		} else if (code >= 0x10 && code < 0x14) {
			i->len = first & 0x8000 ? 6 : 4;                        // XMx
		}
		i->kind = number ? i->kind : (uint8_t) kind;
		if (!number && kind == K_RETURN) {
			if (!dg || dst || from) {
				i->kind = special ? K_END : K_STEP;                 // (MOVD)
			} else {
				i->cost = cost[RETURN], i->a = s;
				i->d = sg ? (uint8_t) (src + 1) : LOCAL(src + 1);
				i->kind = sg && src == 15 ? K_END : K_RETURN;
			}
			return;
		}
		if (special && i->kind != K_CMP && i->kind != K_TEST) {
			i->kind = K_END;
		} else if ((special && !constant) || (!number && from)) {
			i->kind = K_STEP;
		}
		if (code >> 2 == 0x58 >> 2 && i->kind == K_SUB) {
			i->a = G_ZERO;                                          // NEG
		}
		return;
	}
	unsigned const shift = (op >> 4 & 16) | src;
	switch (code >> 2) {
	case 0x80 >> 2: case 0x84 >> 2:
		i->b = G_NONE, i->d = i->a = LOCAL(dst);
		if ((code & 3) < 2) {
			i->kind = code < 0x84 ? K_SHR2 : K_SAR2, i->imm = shift, i->cost = 2;
		} else if ((code & 3) == 3) {
			i->kind = code < 0x84 ? K_SHR : K_SAR, i->b = LOCAL(src);
		}
		return;
	case 0x88 >> 2:
		if (code == 0x8B) {
			i->kind = K_SHL, i->d = i->a = LOCAL(dst), i->b = LOCAL(src);
		}
		return;
	case 0x8C >> 2:
		if (code == 0x8E) {
			i->kind = K_ZEROS, i->d = LOCAL(dst), i->a = LOCAL(src), i->b = G_NONE, i->cost = 2;
		}
		return;
	case 0x90 >> 2: case 0x94 >> 2: case 0x98 >> 2: case 0x9C >> 2: {
		bool const load = code < 0x98, behind = code & 4;
		uint32_t x = (first & 0xFFF) | (first & 0x4000 ? 0xFFFFF000 : 0);
		i->len = 4;
		if (first & 0x8000) {
			i->len = 6, x = (first & 0xFFF) << 16 | second | (first & 0x4000 ? 0xF0000000 : 0);
		}
		unsigned const n = first >> 12 & 3;
		bool const two = n == 3 && (x & 3) == 1;
		i->kind = load && from ? K_END : K_STEP;
		if ((n == 3 && (x & 3) > 1) || (sg && (src < 2 ? load || src == 0 || two : two && src == 15)) || (behind && special)) {
			return;
		}
		if (!load && two && behind && (sg ? (uint8_t) (src + 1) : LOCAL(src + 1)) == d) {
			return;                                                 // (what is stored second has been moved on by then)
		}
		static const uint8_t loads[4] = { A_SBYTE, A_BYTE, A_HALF, A_WORD };
		i->kind = load ? K_LOAD : K_STORE;
		i->access = n == 2 && x & 1 && load ? A_SHALF : two ? A_TWO : n < 2 && !load ? A_BYTE : loads[n];
		i->checked = !load && (n == 0 || (n == 2 && x & 1));
		i->imm = n < 2 ? x : n == 2 ? x & ~1u : x & ~3u;
		i->d = !load && from ? G_ZERO : s, i->a = d, i->b = G_NONE;
		i->behind = behind;
		i->cost = two ? 2 : 1;
		if (special) {                                              // from where the program is, or from 0 on
			i->a = G_NONE;
			i->imm += dst == 0 ? pc + i->len : 0;
		}
		return;
	}
	case 0xA0 >> 2: case 0xA4 >> 2: case 0xA8 >> 2:
		i->kind = special ? K_END : code < 0xA4 ? K_SHR : code < 0xA8 ? K_SAR : K_SHL;
		i->b = G_NONE, i->imm = shift & 31;
		i->imm = (code & 1) * 16u + src;
		return;
	case 0xB0 >> 2: case 0xB4 >> 2: case 0xBC >> 2:
		if (from || special || (dg && dst == 15 && code < 0xB8)) {
			return;
		}
		i->kind = code < 0xB4 ? K_MULU : code < 0xB8 ? K_MULS : K_MUL;
		i->cost = code < 0xB4 ? 4 : code < 0xB8 ? cost[SMALL_LONG] : cost[SMALL];
		i->most = code < 0xB8 ? 6 : cost[LARGE];
		return;
	case 0xB8 >> 2: {
		bool const big = code & 1;
		if (special || (!src && !big)) {
			return;
		}
		i->b = G_NONE, i->imm = big ? 0xFFFFFFFF : 1;
		if (src == 2 || (src == 3 && !big)) {
			i->kind = K_MOV, i->access = 1, i->imm = src == 2 ? i->imm : 0;  // (access: the flags stay)
		} else if (src > 3) {
			i->kind = K_SET, i->flags = conditions[src >> 1], i->not = src & 1;
		}
		return;
	}
	case 0xCC >> 2:
		i->len = code == 0xCE ? 4 : 2;
		i->kind = code == 0xCE ? K_STEP : K_END;
		if (code == 0xCE && (first == 0x100 || first == 0x102 || first == 0x104 || first == 0x106 || first == 0x10A || first == 0x10E || first == 0x11A || first == 0x11E)) {
			i->kind = K_WIDE, i->imm = first;                       // (those with halves are rarer)
			i->d = 14, i->a = LOCAL(src), i->b = LOCAL(dst);
		}
		return;
	case 0xC0 >> 2: case 0xC4 >> 2: case 0xC8 >> 2:
		i->kind = K_END;
		return;
	case 0xD0 >> 2: case 0xD4 >> 2: case 0xD8 >> 2: case 0xDC >> 2: {
		bool const load = code < 0xD8, two = code & 2, moves = code & 4;
		i->kind = load && from ? K_END : K_STEP;
		if (sg && (src < 2 ? load || src == 0 || two : two && src == 15)) {
			return;
		}
		if (!load && two && moves && (sg ? (uint8_t) (src + 1) : LOCAL(src + 1)) == LOCAL(dst)) {
			return;
		}
		i->kind = load ? K_LOAD : K_STORE;
		i->access = two ? A_TWO : A_WORD;
		i->a = LOCAL(dst), i->d = from ? G_ZERO : s, i->b = G_NONE;
		i->moves = moves ? two ? 8 : 4 : 0;
		if (!load && moves && !two && i->d == i->a) {
			return;                                                 // (stores where it was)
		}
		i->cost = two ? 2 : 1;
		return;
	}
	default:
		if (code < 0xE0) {
			return;                                                 // not in use
		}
		break;
	}
	if (code == 0xED) {
		i->kind = K_FRAME;
		i->newFrame = (uint8_t) ((frame - src) & 127);
		i->imm = dst, i->cost = cost[FRAME];
		return;
	}
	if (code == 0xEE || code == 0xEF) {
		i->len = first & 0x8000 ? 6 : 4;
		i->imm = first & 0x8000 ? (first & 0x3FFF) << 16 | second | (first & 0x4000 ? 0xC0000000 : 0) : (first & 0x3FFF) | (first & 0x4000 ? 0xFFFFC000 : 0);
		i->imm &= ~1u;
		i->kind = K_CALL;
		i->imm += sg && !src ? pc + i->len : 0;                     // (from the program counter: a place known now)
		i->a = sg && src < 2 ? G_NONE : s;
		i->d = dst ? (uint8_t) dst : 16;
		i->newFrame = (uint8_t) ((frame + i->d) & 127);
		i->cost = cost[CALL];
		return;
	}
	if (code >= 0xFD) {
		i->kind = K_END;
		return;
	}
	bool const slow = code < 0xF0;
	unsigned const n = code & 15;
	i->len = op & 0x80 ? 4 : 2;
	i->imm = pc + i->len + (op & 0x80 ? (op & 0x7F) << 16 | (first & 0xFFFE) | (first & 1 ? 0xFF800000 : 0) : (op & 0x7E) | (op & 1 ? 0xFFFFFF80 : 0));
	i->kind = slow ? K_DELAYED : K_BRANCH;
	i->flags = n == 12 ? ALWAYS : branches[n >> 1], i->not = n & 1;
	i->cost = slow ? cost[DELAYED] : 2;       // (when it is taken)
#undef LOCAL
}

// --- Blocks ---

static struct Block** hashOf(struct Jit* j, uint32_t pc, uint32_t mode) {
	return &j->hash[lookupAt(pc, mode) & (HASH - 1)];
}

struct Link* e132JitLink(struct Jit* j, struct Block* from, uint32_t pc, uint32_t mode, uint32_t* number) {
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
	*l = (struct Link) { .pc = pc, .mode = mode, .from = from, .number = n };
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

static void setLookup(struct Jit* j, uint32_t pc, uint32_t mode, void* code) {
	struct Lookup* const l = &j->lookup[lookupAt(pc, mode)];
	if (code) {
		*l = (struct Lookup) { pc, mode, code };
	} else if (l->pc == pc && l->mode == mode) {
		*l = (struct Lookup) { .pc = 1, .mode = ~0u };   // nothing has these
	}
}

// The map's bytes and the pages' lists start again after 4 MiB, both at once
static unsigned pageOf(const uint8_t* at) {
	return (unsigned) ((uintptr_t) at >> 10) & (PAGES - 1);
}

#define EACH_PAGE(b, n) (unsigned n = pageOf((b)->source), end_ = (pageOf((b)->source + (b)->size - 1) + 1) & (PAGES - 1); n != end_; n = (n + 1) & (PAGES - 1))
#define EACH_BYTE(b, n) (unsigned n = e132CodeAt((b)->source), end_ = (e132CodeAt((b)->source + (b)->size - 1) + 1) & (E132_MAP - 1); n != end_; n = (n + 1) & (E132_MAP - 1))

static void markPages(struct Jit* j, const struct Block* b) {
	for EACH_BYTE(b, n) {
		j->map[n] = 1;
	}
}

static bool addPages(struct Jit* j, struct Block* b) {
	for EACH_PAGE(b, n) {
		struct PageNode* const node = malloc(sizeof(*node));
		if (!node) {
			return false;
		}
		*node = (struct PageNode) { b, j->pages[n] };
		j->pages[n] = node;
	}
	j->compiledFrom[b->pc >> 16] = 1;
	markPages(j, b);
	return true;
}

static void removeBlock(struct Jit* j, struct Block* b) {
	if (!b->valid) {
		return;
	}
	b->valid = false;
	j->live[b->stretch] -= b->length;
	j->kills++;
	if (!b->careful) {
		setLookup(j, b->pc, b->mode, NULL);
	}
	for (struct Link* l = b->incoming; l; l = l->next) {
		l->to = NULL;
		e132BackendLink(l->site, l->stub);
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
			e132BackendLink(l->site, l->stub);
		}
	}
	if (!b->careful) {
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
					takeOff(hashOf(j, gone->pc, gone->mode), gone, true);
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
	memset(j->compiledFrom, 0, sizeof(j->compiledFrom));
	for (unsigned n = 0; n < 1u << LOOKUP_BITS; n++) {
		j->lookup[n] = (struct Lookup) { .pc = 1, .mode = ~0u };
	}
	j->linkCount = j->linkSpare = 0;
	j->used = 1, j->next = 1;
	j->killed = true;
	fill(j, 0);
	j->flushes++;
}

static bool among(const uint32_t* list, uint32_t pc) {
	return list[pc >> 1 & 63] == pc;
}

static struct Block* compile(struct Jit* j, uint32_t pc, uint32_t mode, bool careful) {
	uint32_t room;
	const uint8_t* const source = sourceOf(j, pc, &room);
	if (!source) {
		return NULL;
	}
	// The same code as before, come back
	for (struct Block* b = *hashOf(j, pc, mode); b && !careful; b = b->hashNext) {
		if (b->pc == pc && b->mode == mode && !b->valid && b->source == source && b->size <= room && !memcmp(b->bytes, source, b->size)
			&& b->idle == among(j->idle, b->backAt)) {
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
			setLookup(j, pc, mode, b->entry);
			j->revived++;
			return b;
		}
	}
	struct Inst in[MAX_INSTS], slots[MAX_INSTS];
	uint32_t before[MAX_INSTS], most = 0, past = 0, at = 0;
	unsigned count = 0, delays = 0, frame = mode & 127;
	bool ended = false;
	while (count < MAX_INSTS && past <= MAX_WORST && room - at >= 6) {
		struct Inst* const i = &in[count];
		decode(j, source + at, pc + at, frame, i);
		if (i->kind == K_DELAYED) {
			// Together with the instruction behind it
			struct Inst* const s = &slots[delays];
			if (room - at < i->len + 6u) {
				break;
			}
			decode(j, source + at + i->len, pc + at + i->len, frame, s);
			if (!isSimple(s->kind) || (s->kind >= K_LOAD && s->a == G_NONE)) {
				break;
			}
			s->most = (uint16_t) (s->most << j->scale), s->cost = (uint16_t) (s->cost << j->scale);
			i->slot = (uint8_t) delays++;
		}
		if (i->kind == K_END) {
			break;
		}
		i->most = i->most ? i->most : i->cost;
		i->cost = (uint16_t) (i->cost << j->scale), i->most = (uint16_t) (i->most << j->scale);
		before[count++] = past;
		most = past > most ? past : most;
		if (i->kind == K_DELAYED && past + i->cost > most) {
			most = past + i->cost;
		}
		past += i->most, at += i->len, frame = i->newFrame;
		if (i->kind == K_CALL || i->kind == K_RETURN || ((i->kind == K_BRANCH || i->kind == K_DELAYED) && (i->flags == ALWAYS || i->imm <= i->pc))) {
			ended = true;
			break;
		}
	}
	if (!count) {
		return NULL;
	}
	for (unsigned n = 0; n < count; n++) {
		in[n].rest = n + 1 < count ? (uint16_t) (most - before[n + 1]) : 0;
	}
	struct Block* const b = calloc(1, sizeof(*b));
	if (!b) {
		return NULL;
	}
	const struct Inst* const last = &in[count - 1];
	b->pc = pc, b->mode = mode, b->size = at + (ended && last->kind == K_DELAYED ? slots[last->slot].len : 0);
	b->source = source, b->careful = careful, b->backTo = 1;
	if (ended && (last->kind == K_BRANCH || last->kind == K_DELAYED) && last->imm <= last->pc) {
		b->backTo = last->imm, b->backAt = last->pc + last->len;
		b->idle = among(j->idle, b->backAt);
	}
	b->bytes = malloc(b->size);
	b->out = calloc(count + 2, sizeof(*b->out));
	if (!b->bytes || !b->out) {
		freeBlock(b);
		return NULL;
	}
	memcpy(b->bytes, source, b->size);
	for (unsigned tries = 0; ; tries++) {
		const uint8_t* const hot = j->hot;
		const uint8_t* const cold = j->cold;
		if (j->hotEnd - hot >= HOT_ROOM && j->coldEnd - cold >= COLD_ROOM && e132BackendCompile(j, b, in, count, slots, most)) {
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
	j->ends[ended ? last->kind : K_END]++;
	if (careful) {
		j->carefuls++;
		return b;
	}
	b->hashNext = *hashOf(j, pc, mode), *hashOf(j, pc, mode) = b;
	if (!addPages(j, b)) {
		removeBlock(j, b);
		return NULL;
	}
	setLookup(j, pc, mode, b->entry);
	return b;
}

static struct Block* find(struct Jit* j, uint32_t pc, uint32_t mode) {
	for (struct Block* b = *hashOf(j, pc, mode); b; b = b->hashNext) {
		if (b->pc == pc && b->mode == mode && b->valid) {
			return b;
		}
	}
	return NULL;
}

// --- Changes to the program ---

void e132JitWritten(const void* at, unsigned size) {
	struct Jit* const j = &jit;
	const uint8_t* const first = at;
	j->writes++;
	for (unsigned n = pageOf(first), end = (pageOf(first + size - 1) + 1) & (PAGES - 1); n != end; n = (n + 1) & (PAGES - 1)) {
		for (struct PageNode* node = j->pages[n]; node; ) {
			struct Block* const b = node->block;
			if (first < b->source + b->size && first + size > b->source && memcmp(b->bytes, b->source, b->size)) {
				removeBlock(j, b);
				j->killed = true;
				node = j->pages[n];                 // (its copy, or another list's node, may have gone as well)
			} else {
				node = node->next;
			}
		}
	}
}

void e132JitMapped(uint32_t page) {
	jit.remapped |= jit.compiledFrom[page];
}

void e132JitNext(uint32_t pc) {
	jit.next = pc;
}

// Blocks whose program isn't what it was, or where it was, go
static void verify(struct Jit* j) {
	for (unsigned n = 0; n < j->used; n++) {
		for (struct Block* b = j->in[n]; b; b = b->stretchNext) {
			uint32_t room;
			if (b->valid && !b->careful && (sourceOf(j, b->pc, &room) != b->source || memcmp(b->bytes, b->source, b->size))) {
				removeBlock(j, b);
			}
		}
	}
	j->remapped = false;
}

void e132JitLoaded(void) {
	jit.remapped = true;
	jit.next = 1;
}

void e132JitForget(void) {
	if (jit.ready) {
		flush(&jit);
	}
	jit.p = NULL;
}

// --- From compiled code ---

static uint32_t srOf(const struct Jit* j, uint32_t length) {
	return (j->p->global[1] & ~(SR_FLAGS | SR_LENGTH)) | SR_P | e132BackendSr(j->h.flags) | length << LENGTH_AT;
}

// How far compiled code may go at once, so that the cycles are a number of 32 bits
static int64_t limitOf(const struct E132* p) {
	int64_t const stop = e132Limit(), far = p->clock + 0x20000000;
	return stop < far ? stop : far;
}

static void stopped(int signal);

// (with the statistics) Where the exact processor and the board are asked most
static struct { uint32_t pc; uint64_t count; } places[4096];
static void count(uint32_t pc) {
	unsigned const n = (pc >> 1 ^ pc >> 13) & 4095;
	places[n].count = places[n].pc == pc ? places[n].count + 1 : 1;
	places[n].pc = pc;
}

// One instruction by the exact processor. The rest of the registers are in place
uint64_t e132HelpStep(uint32_t pc, uint32_t next) {
	struct Jit* const j = &jit;
	struct E132* const p = j->p;
	uint32_t const back = j->h.back, length = back >> 16 & 7;
	bool const slot = back >> 31;
	p->clock = j->h.limit - j->h.room + (j->h.info & 0xFFFF);
	p->global[0] = pc, p->global[1] = srOf(j, length == AFTER_UNKNOWN ? j->h.after & 3 : length);
	p->slot = slot, p->blocked = slot;
	p->delayed = slot ? next : p->delayed;
	if (j->stats) {
		uint32_t room;
		const uint8_t* const at = sourceOf(j, pc, &room);
		j->steps[at ? half(at, 0) >> 8 : 0]++;
		count(pc);
	}
	e132One(p, j->bus);                      // (h.wrote stays: what the block stores may come later)
	uint32_t const sr = p->global[1];
	j->h.flags = e132BackendFlags(sr);
	int64_t const limit = limitOf(p);
	if (j->killed || j->remapped || p->global[0] != next || (sr & (SR_ODD | SR_P)) != SR_P || sr >> 25 != (back >> 20 & 127) || p->slot || p->down || p->scale != j->scale
		|| limit <= p->clock + (int64_t) (j->h.info >> 16)) {
		return 1;
	}
	j->h.limit = limit;
	j->h.room = (int32_t) (limit - p->clock + (back & 0xFFFF));
	return 0;
}

// The board reads or writes in the middle of a block: before and after it the time is set right, and so is what the time runs to
static inline struct E132* outside(struct Jit* j, uint32_t info) {
	struct E132* const p = j->p;
	p->clock = j->h.limit - j->h.room + (info & 0xFFFF);
	return p;
}

static inline void inside(struct Jit* j, uint32_t info) {
	struct E132* const p = j->p;
	int64_t const limit = limitOf(p);
	j->h.leaves = j->killed || j->remapped || p->down || p->scale != j->scale || limit <= p->clock + (int64_t) (info >> 16);
	j->h.limit = limit > p->clock ? limit : p->clock;  // (the board may have ended the run, by a limit long ago; the clock is worked out from this one)
	j->h.room = (int32_t) (j->h.limit - p->clock + (info & 0xFFFF));
}

uint64_t e132HelpLoad(uint32_t at, uint64_t behind, uint32_t info) {
	uint32_t const pc = (uint32_t) behind, size = (uint32_t) (behind >> 32);
	struct Jit* const j = &jit;
	struct E132* const p = outside(j, info);
	if (j->stats) {
		count(pc | 1);
	}
	uint64_t value = e132ReadOutside(p, pc, at, size > 4 ? 4 : size);
	if (size > 4) {
		value |= (uint64_t) e132ReadOutside(p, pc, (at & ~3u) + 4, 4) << 32;
	}
	inside(j, info);
	return value;
}

uint64_t e132HelpStore(uint32_t at, uint64_t behind, uint32_t info) {
	uint32_t const pc = (uint32_t) behind, size = (uint32_t) (behind >> 32);
	struct Jit* const j = &jit;
	if (e132WriteOver(at, j->h.data, size)) {
		j->h.leaves = 0;
		return 0;
	}
	struct E132* const p = outside(j, info);
	e132WriteOutside(p, pc, at, j->h.data[0], size > 4 ? 4 : size);
	if (size > 4) {
		e132WriteOutside(p, pc, (at & ~3u) + 4, j->h.data[1], 4);
	}
	inside(j, info);
	return 0;
}

uint64_t e132HelpWritten(const void* at, uint32_t size) {
	e132JitWritten(at, size);
	return jit.killed;
}

uint64_t e132HelpAgain(uint32_t pc, uint32_t length) {
	struct Jit* const j = &jit;
	struct E132* const p = j->p;
	uint32_t const pending = j->h.info & 0xFFFF;
	int64_t const before = j->h.limit - j->h.room + pending;
	p->clock = before;
	if (j->h.wrote) {
		e132Wrote();
		j->h.wrote = 0;
	}
	e132Again(p, pc, srOf(j, length == AFTER_UNKNOWN ? j->h.after & 3 : length));
	unsigned const n = pc >> 1 & 63;
	if (p->clock != before) {
		j->idleRounds[n] = 0;
		j->skips++;
	} else if (j->idle[n] == pc && ++j->idleRounds[n] > IDLE_GIVE_UP) {
		// It does something: compiled again, as other loops are
		j->idle[n] = 1, j->notIdle[n] = pc;
	}
	j->h.room = (int32_t) (j->h.limit - p->clock + pending);
	return 0;
}

// --- Running ---

// An event came while the program was at pc: if that is in a loop time after time, it may only be waiting
static void nominate(struct Jit* j, uint32_t pc) {
	uint32_t room;
	const uint8_t* const source = sourceOf(j, pc, &room);
	for (struct PageNode* n = source ? j->pages[pageOf(source)] : NULL; n; n = n->next) {
		struct Block* const b = n->block;
		if (b->backTo & 1 || pc < b->backTo || pc > b->backAt || b->backAt - b->backTo > IDLE_FAR || b->idle || among(j->notIdle, b->backAt)) {
			continue;
		}
		if (j->round - b->hitRound > IDLE_WINDOW) {
			b->hits = 0;
		}
		b->hitRound = j->round;
		if (++b->hits >= IDLE_NOMINATE) {
			j->idle[b->backAt >> 1 & 63] = b->backAt;
			j->idleRounds[b->backAt >> 1 & 63] = 0;
			removeBlock(j, b);
			return;
		}
	}
}

static bool begin(struct Jit* j, struct E132* p, struct E132Bus* b) {
	if (!j->ready && !j->failed) {
		const char* const set = getenv("ARQCADE_JIT");
		const char* const small = getenv("ARQCADE_JITSMALL");  // to see code memory run out soon
		bool const tiny = small && *small == '1';
		j->stats = getenv("ARQCADE_JITSTATS") != NULL;
		if (j->stats) {
			signal(SIGTERM, stopped);
		}
		j->failed = (set && *set == '0') || !e132BackendInit(j);
		j->stretchSize = tiny ? SMALL_STRETCH : STRETCH, j->stretches = tiny ? SMALL_STRETCHES : STRETCHES;
		j->ready = !j->failed;
	}
	if (!j->ready) {
		return false;
	}
	static const uint32_t sizes[] = { [E132_16T] = 0xFFF, [E132_32T] = 0xFFF, [E132_16X] = 0x1FFF, [E132_32X] = 0x1FFF, [E132_16XS] = 0x3FFF, [E132_32XS] = 0x3FFF };
	j->p = p, j->bus = b, j->mameLike = arcMameLike, j->inner = sizes[b->kind];
	j->h.cpu = p, j->h.read = b->read, j->h.over = &b->over, j->h.lookup = j->lookup;
	for (unsigned n = 0; n < 64; n++) {
		j->idle[n] = j->notIdle[n] = 1;
	}
	flush(j);
	j->remapped = false;
	e132Code = j->map;
	return true;
}

static bool plain(const struct E132* p) {
	return !p->slot && !p->down && (p->global[1] & (SR_ODD | SR_P)) == SR_P && p->scale < 4;
}

bool e132JitRun(struct E132* p, struct E132Bus* bus) {
	struct Jit* const j = &jit;
	if ((j->p != p || j->bus != bus || j->mameLike != arcMameLike) && !begin(j, p, bus)) {
		return false;
	}
	if (!plain(p) || p->global[0] & 1 || p->clock >= e132Limit()) {  // (the last: it looks around again behind the next instruction)
		j->refused[0]++;
		return false;
	}
	if (j->remapped) {
		verify(j);
	}
	j->scale = p->scale;
	uint32_t const pc = p->global[0], mode = modeOf(j, p->global[1] >> 25);
	const struct Lookup* const l = &j->lookup[lookupAt(pc, mode)];
	void* code = l->pc == pc && l->mode == mode ? l->code : NULL;
	if (!code) {
		struct Block* b = find(j, pc, mode);
		if (!b) {
			uint8_t* const seen = &j->seen[lookupAt(pc, mode)];
			if (j->next == pc || ++*seen < COMPILE_AFTER) {
				j->refused[j->next == pc ? 1 : 2]++;
				return false;
			}
			*seen = COMPILE_AFTER;
			b = compile(j, pc, mode, false);
			if (!b) {
				j->refused[3]++;
				return false;
			}
		}
		setLookup(j, pc, mode, b->entry);
		code = b->entry;
	}
	int64_t const clock = p->clock;
	j->round++;
	for (;;) {
		j->killed = false;
		j->h.limit = limitOf(p);
		j->h.room = (int32_t) (j->h.limit - p->clock);
		j->h.flags = e132BackendFlags(p->global[1]);
		j->h.after = p->global[1] >> LENGTH_AT & 3;
		j->h.link = j->h.raw = 0;
		j->entries++;
		j->enter(j->map, code);
		if (j->h.wrote) {
			e132Wrote();
			j->h.wrote = 0;
		}
		if (j->h.raw) {
			break;
		}
		p->clock = j->h.limit - j->h.room;
		p->global[0] = j->h.pc, p->global[1] = srOf(j, j->h.after & 3);
		p->slot = j->h.after / AFTER_SLOT & 1, p->blocked = j->h.after / AFTER_BLOCKED & 1;
		p->delayed = p->slot ? j->h.delayed : p->delayed;
		if (!j->h.link) {
			break;
		}
		// A way on that isn't linked yet
		struct Link* const way = j->links[j->h.link - 1];
		struct Block* to = find(j, way->pc, way->mode);
		j->exits[0]++;
		if (!to) {
			uint8_t* const seen = &j->seen[lookupAt(way->pc, way->mode)];
			if (++*seen < COMPILE_AFTER) {
				break;
			}
			*seen = COMPILE_AFTER;
			to = compile(j, way->pc, way->mode, false);
			if (!to || j->killed) {
				break;                                          // (the link may have gone)
			}
		}
		if (!way->to) {
			way->to = to, way->next = to->incoming, to->incoming = way;
			e132BackendLink(way->site, to->entry);
		}
		code = to->entry;
		if (p->clock >= e132Limit()) {
			break;
		}
	}
	// (From inside a block the exact processor goes on until a branch)
	uint32_t const now = p->global[0];
	bool const moved = p->clock != clock || now != pc;
	// Only where something is due in it, though: code may also have come to a place that has no block yet, which gets one like any other
	j->next = e132Limit() - p->clock <= (int64_t) (MAX_WORST * 2) << j->scale ? now : 1;
	if (++j->exits[1] % IDLE_SAMPLE == 0) {
		nominate(j, now);
	}
	if (j->h.raw || !plain(p) || p->clock >= e132Limit()) {
		j->next = j->h.raw ? 1 : j->next;
		return moved;
	}
	// Something is due inside of the block here, which has no careful copy yet
	uint32_t const here = modeOf(j, p->global[1] >> 25);
	struct Block* const b = find(j, now, here);
	if (b && !b->twin && e132Limit() - p->clock <= (int64_t) (MAX_WORST * 2) << j->scale && ++b->fires >= CAREFUL_AFTER) {
		j->exits[2]++;
		j->pinned = b;
		struct Block* const twin = compile(j, now, here, true);
		j->pinned = NULL;
		if (twin) {
			b->twin = twin, twin->twin = b;
			e132BackendLink(b->late, twin->entry);
			return true;                                        // to go into it
		}
	}
	j->exits[3]++;
	return moved;
}

static __attribute__((destructor)) void report(void) {
	const struct Jit* const j = &jit;
	if (!j->stats) {
		return;
	}
	fprintf(stderr, "jit: compiled %llu careful %llu back %llu gone %llu stretches emptied %llu flushed %llu; entered %llu, left unlinked %llu, for good %llu, for a careful copy %llu,"
		" inside %llu; rounds left out %llu, writes %llu; exact: odd %llu, inside a block %llu, new %llu, not compiled %llu\n",
		(unsigned long long) j->compiled, (unsigned long long) j->carefuls, (unsigned long long) j->revived, (unsigned long long) j->kills, (unsigned long long) j->reclaims,
		(unsigned long long) j->flushes, (unsigned long long) j->entries, (unsigned long long) j->exits[0], (unsigned long long) j->exits[1], (unsigned long long) j->exits[2],
		(unsigned long long) j->exits[3], (unsigned long long) j->skips, (unsigned long long) j->writes, (unsigned long long) j->refused[0], (unsigned long long) j->refused[1],
		(unsigned long long) j->refused[2], (unsigned long long) j->refused[3]);
	fprintf(stderr, "jit: by the exact processor:");
	for (unsigned n = 0; n < 256; n++) {
		if (j->steps[n] > 1000) {
			fprintf(stderr, " %02X:%llu", n, (unsigned long long) j->steps[n]);
		}
	}
	fprintf(stderr, "\njit: at %08X, clock %lld of %lld; most by the exact processor, and (odd, behind it) read from the board:", j->p ? j->p->global[0] : 0,
		j->p ? (long long) j->p->clock : 0, (long long) e132Limit());
	uint32_t busiest = 0;
	for (unsigned k = 0; k < 24; k++) {
		unsigned most = 0;
		for (unsigned n = 1; n < 4096; n++) {
			most = places[n].count > places[most].count ? n : most;
		}
		fprintf(stderr, " %X:%llu", places[most].pc, (unsigned long long) places[most].count);
		busiest = k ? busiest : places[most].pc & ~1u;
		places[most].count = 0;
	}
	fprintf(stderr, "\njit: from %X on:", busiest - 80);
	for (uint32_t pc = busiest - 80; j->p && pc != busiest + 80; pc += 2) {
		uint32_t room;
		const uint8_t* const at = sourceOf(j, pc, &room);
		fprintf(stderr, " %04X", at ? half(at, 0) : 0);
	}
	fprintf(stderr, "\n");
}

static void stopped(int signal) {
	(void) signal;
	report();
	_exit(99);
}

#endif

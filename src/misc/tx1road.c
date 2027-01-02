/* Copyright (c) Philip Bennett
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tatsumi/tx1_v.cpp (BSD-3-Clause), whose equations of the PALs these are. */

// Letters, a road and objects, over one or three screens side by side. The road is a strip of ROM for each line, put through PALs with the walls, the
// tunnel and the line's place in the distance; what these make of a dot's few bits is worked out once and kept.

#include "tx1parts.h"

#include <string.h>

#ifdef __aarch64__
#include <arm_neon.h>
#endif

enum { WIDE = TX1_WIDTH * TX1_SCREENS, KEPT = 4096, OBJECTS = 0x300 / 2, FRACTION = 16 };

static uint64_t spread[256];     // a byte's bits, the highest in the lowest byte
static uint8_t txRoad[4096][64];
static struct Kept { uint32_t key; uint8_t dot[16]; } kept[KEPT];
static struct Glint { uint8_t x, what; } glints[TX1_HEIGHT][TX1_WIDTH];  // where the water may sparkle
static uint16_t glintCount[TX1_HEIGHT];
static uint8_t letters[WIDE * TX1_HEIGHT], road[WIDE * TX1_HEIGHT], shapes[WIDE * TX1_HEIGHT];
static uint8_t letterPens[WIDE * TX1_HEIGHT];
static struct LetterColor { uint64_t none, one, two, both; } letterColors[64];  // the pen of a clear dot, and what the two bits of another one change of it
static uint64_t roadDots[256], dirtDots[2][2][256];  // dirtDots: by the line's place in the distance, and turned

static inline bool bit(uint32_t v, unsigned n) {
	return v >> n & 1;
}

static int leansUntil(const struct Tx1Video* v, unsigned screen) {  // the road's counter says so up to some dot of the line
	return bit(v->bank, 23) ? TX1_WIDTH : v->bank & 0x7F8000 ? 0 : 0x400 - (int) screen * 0x100 - (int) (v->bank >> 5 & 0x3FF);
}

// --- tx1's road: two of them, which can cross ---

enum TxKey { AT_START = 1, FAR6 = 2, FAR5 = 4, FAR4 = 8, FAR2 = 16, COLOR = 32, LEANS = 256, EDGE = 512, WALL = 1024, SIDE = 2048 };

static uint8_t txDot(unsigned key, unsigned dots) {
	bool const stl = key & AT_START, c6 = key & FAR6, c5 = key & FAR5, c4 = key & FAR4, c3 = key & FAR2, bank = key & LEANS, edge = key & EDGE;
	bool const wall = key & WALL, side = key & SIDE;
	bool const a0 = dots & 1, a1 = dots & 2, a2 = dots & 4, b0 = dots & 8, b1 = dots & 16, b2 = dots & 32;
	if (bank && !wall) {
		return 0x40;
	}
	bool const own = !bank && ((a2 && !b0) || (!a0 && b2) || !a1 || !a2 || !b1 || !b2);
	bool const first = stl && !bank, other = !stl && !bank && !c3;
	bool const d3 = (a2 && a1 && a0 && b2 && b1 && b0) || bank
		|| (first && !c6 && ((a1 && b1 && (!b0 || !a0 || !b2)) || (!a2 && a1 && b2) || (a2 && !b2 && b1)))
		|| (first && !c4 && a2 && b2 && (!b1 || !a1)) || (first && !c5 && ((!a2 && !a1) || (!b2 && !b1)))
		|| (other && !(a0 && a1 && a2 && b0 && b1 && b2));
	unsigned low = 0;
	if (!edge && own) {
		bool const d2 = stl && (!a2 || !b2), d1 = !stl || (!a2 && !a1) || (!b1 && !b2) || (a2 && !b1) || (b2 && !a1);
		bool const d0 = !stl || (!a2 && !a0 && b1) || (a1 && !b2 && !b0) || (!a2 && !a1 && !a0) || (!b2 && !b1 && !b0) || (a2 && a1 && !b0)
			|| (!a0 && b2 && b1) || (a2 && !b1 && !b0) || (!a1 && !a0 && b2) || (!a2 && !a0 && b2) || (a2 && !b2 && !b0);
		low = (unsigned) d2 << 2 | (unsigned) d1 << 1 | d0;
	} else if (!edge) {
		low = key / COLOR & 7;
	}
	return (uint8_t) (bank << 6 | wall << 5 | !(own && side) << 4 | d3 << 3 | low);
}

static void txStrips(const struct Tx1Look* look, unsigned line, uint16_t at, unsigned screen, unsigned shift, uint8_t* to) {  // to: with 8 more on both sides
	const uint8_t* const proms = look->proms + 0x1100;
	unsigned column = (at >> 3 & 0x7Fu) | (at & 0xFC00 ? 0x80u : 0) | ((at & 0xFC00) == 0xFC00 ? 0x100u : 0);
	to += 8 - (at & 7);
	for (int x = 0; x < TX1_WIDTH + 8; x += 8, column++) {
		unsigned const part = ((column >> 5) + screen) & 15;
		uint8_t const strip = part & 12 || part == 3 ? 0 : look->roadRom[part * 0x2000 + (line << 5 | (column & 31))];
		uint64_t const dots = spread[proms[strip]] | spread[proms[0x200 + strip]] << 1 | spread[proms[0x400 + strip]] << 2;
		uint64_t there;
		memcpy(&there, to + x, 8);
		there |= dots << shift;
		memcpy(to + x, &there, 8);
	}
}

static void txLine(struct Tx1Video* v, const struct Tx1Look* look, int y, unsigned* passed, uint8_t* to) {
	unsigned const page = (v->flags & 3u) << 8, line = v->down & 0x8000 ? 0x7Fu : ~(unsigned) v->down >> 7 & 0x7F;
	const uint16_t* const at = look->road;
	bool const tunnel = v->flags & 8, start = v->flags & 16, changes = v->flags & 32;
	uint8_t const far = (uint8_t) (look->proms[0x1700 + line] + v->stripes);
	for (unsigned i = 0; i < 5; i++) {
		*passed += y - 1 == at[(page + 6 - i) ^ 0x7F8];
	}
	if (!to) {
		return;
	}
	uint16_t const places = at[(page + 7) ^ 0x7F8], walls = at[(page + 1) ^ 0x7F8], edges = at[page ^ 0x7F8];
	bool const a8 = bit(places, 8), a9 = bit(places, 9), a10 = bit(places, 10), a11 = bit(places, 11), a12 = bit(places, 12), a13 = bit(places, 13);
	bool const a14 = bit(places, 14), a15 = bit(places, 15), v0 = bit(*passed, 0), v1 = bit(*passed, 1), v2 = bit(*passed, 2);
	bool const n = v2 != v0, m = (v2 && !v0) || (!v2 && v1), inside = (v2 && !v1 && !v0) || (!v2 && v1 && !v0) || (!v2 && !v1 && v0), before = !v2 && !v1 && v0;
	bool const clear = (!v1 && !v0) || v2, d = v1 && v0 && a11;
	bool const wall[3] = { (n && (!a10 || !a11)) || inside, (n && ((a9 && a8) || !a11)) || inside, (n && ((!a11 && !a10) || a9)) || inside };
	bool const edge[3] = { (m && (!a14 || !a15)) || before, (m && ((a13 && a12) || !a15)) || before, (m && ((!a15 && !a14) || a13)) || before };
	unsigned const key = (!start || v0 || !v2 || changes ? AT_START : 0u) | (bit(far, 6) ? FAR6 : 0u) | (bit(far, 5) ? FAR5 : 0u) | (bit(far, 4) ? FAR4 : 0u)
		| (bit(far, 2) ? FAR2 : 0u) | (v2 || !changes ? v->colors & 7u : v->colors >> 8 & 7u) * COLOR;
	int const ends[4] = { 255 - (walls >> 8), 255 - (walls & 0xFF), 255 - (edges >> 8), 255 - (edges & 0xFF) };
	for (unsigned s = 0; s < TX1_SCREENS; s++) {
		uint8_t both[TX1_WIDTH + 16] = { 0 }, *const dots = both + 8, *const out = to + s * TX1_WIDTH;
		txStrips(look, line, at[(0x80 + page + line) ^ 0x7FF], s, 0, both);
		txStrips(look, line, at[((v->flags & 4 ? 0u : 0x80u) + page + line) ^ 0x7FF], s, 3, both);
		int const leans = leansUntil(v, s);
		for (int x = 0; x < TX1_WIDTH;) {
			int until = leans > x && leans < TX1_WIDTH ? leans : TX1_WIDTH;
			for (unsigned i = 0; i < 4; i++) {
				until = ends[i] > x && ends[i] < until ? ends[i] : until;
			}
			bool const u = x >= ends[0], l = x >= ends[1], eu = x >= ends[2], el = x >= ends[3], bank = (x < leans) != (v->turned != 0);
			bool w, e, side;
			if (s == 0) {
				w = wall[0] || (n && (!l || (a8 && a9 && u))), e = edge[0] || (m && (!el || (a12 && a13 && eu)));
				side = clear || (d && a10 && ((!a8 && l) || (!a9 && l) || (!u && !l)));
			} else if (s == 1) {
				w = wall[1] || (n && ((!a10 && !l) || (a9 && u))), e = edge[1] || (m && ((!a14 && !el) || (a13 && eu)));
				side = clear || (d && ((!a8 && l && !u) || (!a8 && a10 && !u) || (!a9 && l) || (a10 && !a9)));
			} else {
				w = wall[2] || (n && ((!a11 && !l) || (a8 && u))), e = edge[2] || (m && ((!a15 && !el) || (a12 && eu)));
				side = clear || (v1 && v0 && a10 && !a9 && l && (!a8 || !u)) || (d && !a9 && (!u || !a8));
			}
			const uint8_t* const made = txRoad[key | (bank ? LEANS : 0u) | (tunnel && e ? EDGE : 0u) | (tunnel && w ? WALL : 0u) | (!tunnel || side ? SIDE : 0u)];
			for (; x < until; x++) {
				out[x] = made[dots[x]];
			}
		}
	}
}

// --- The later ones' road ---

enum Key {                       // what a line and a part of it bring to the equations
	K_NEAR = 1, K_COMMAND = 2, K_OUTSIDE = 32, K_FAR3 = 512, K_FAR4 = 1024, K_FAR5 = 2048, K_PASSED = 4096, K_LINE = 1 << 19, K_TUNNEL = 1 << 20,
	K_ANGLE = 1 << 21, K_MODE0 = 1 << 22, K_MODE1 = 1 << 23, K_M0 = 1 << 24, K_M1 = 1 << 25, K_LEANS = 1 << 26, K_TURNED = 1 << 27, K_OPEN = 1 << 28,
	K_WALL = 1 << 29, K_FILLED = 1 << 30,
};

static uint8_t laterDot(const struct Tx1Look* look, uint32_t key, unsigned dots) {
	bool const p0 = dots & 1, p1 = dots & 2, p2 = dots & 4, p3 = dots & 8, near = key & K_NEAR, m0 = key & K_M0, m1 = key & K_M1, bank = key & K_LEANS;
	bool const turned = key & K_TURNED, open = key & K_OPEN, wall = key & K_WALL, tunnel = key & K_TUNNEL, t0 = key & K_MODE0, t1 = key & K_MODE1;
	unsigned const command = key / K_COMMAND & 15, outside = key / K_OUTSIDE & 15, v = key / K_PASSED << 1;
	bool const v3 = bit(v, 3), v4 = bit(v, 4), v5 = bit(v, 5), v6 = bit(v, 6), v7 = bit(v, 7), none = !bit(v, 1) && !bit(v, 2);
	bool const s3 = key & K_FAR3, s4 = key & K_FAR4, s5 = key & K_FAR5, here = (!v5 && !v6) || v7 || !(key & K_LINE);
	bool const edge = (turned && !t1 && t0) || (!turned && t1 && !t0) || (turned ? (none || v4) && (!v6 || v7) : (none || v3) && (!v5 || v7));
	bool const line = here || (p1 && !p0 && t1 && !t0) || (p2 && t1 && t0), in = outside & 8 ? here : line;
	bool const seen = !tunnel || (!wall && (((p0 || p1) && (key & K_ANGLE) && bank) || edge || p2)), good = in && seen;
	if (!(p2 && !near) && bank && good) {
		return 0;
	}
	bool const bright = (!s3 || t0 || t1 || here)
		&& ((p2 && p1 && p0 && m1 && !m0) || (!p2 && p1 && p0 && !s4 && m0) || (p2 && p0 && !s5 && !m1 && !m0) || (p2 && !p1 && p0 && !s5 && !m1)
			|| (p2 && p1 && p0 && !s5 && !s4) || (p2 && p1 && p0 && !s4 && m1) || (!p2 && !p3 && !m0) || (!p1 && !p3 && m1) || (!p2 && !p1 && !p3)
			|| near || (!p0 && !p3) || !good);
	bool const c0 = (p2 && in && m1) || (good && near) || (!p0 && in) || !seen, c1 = good && ((p0 && !m0) || !p1 || near), c2 = good && (!p2 || near);
	bool const c3 = (!p2 && turned && seen) || (tunnel && !open) || (tunnel && (v5 || v6) && !v7 && !t0 && !t1 && p2 && seen);
	unsigned const row = !v6 && !line ? 15 : ~(good ? command : (outside & 7) | (unsigned) line << 3) & 15;
	return (uint8_t) (0x40 | bright << 4 | (look->proms[0x1500 + (row << 4 | (unsigned) c3 << 3 | (unsigned) c2 << 2 | (unsigned) c1 << 1 | c0)] & 15));
}

static const uint8_t* laterDots(const struct Tx1Look* look, uint32_t key) {
	struct Kept* const k = &kept[key * 2654435761u >> 20];
	if (k->key != (key | K_FILLED)) {
		k->key = key | K_FILLED;
		for (unsigned i = 0; i < 16; i++) {
			k->dot[i] = laterDot(look, key, i);
		}
	}
	return k->dot;
}

struct Strip { uint8_t dots[8]; bool turned; };

static uint8_t mirrored(unsigned v) {
	v = v >> 4 | v << 4, v = (v & 0xCC) >> 2 | (v & 0x33) << 2;
	return (uint8_t) ((v & 0xAA) >> 1 | (v & 0x55) << 1);
}

static void strip(const struct Tx1Look* look, unsigned screen, unsigned at, unsigned line, uint8_t far, struct Strip* to) {
	const uint8_t* const rom = look->roadRom;
	unsigned const place = (at & 0x780) + 128 + 256 * screen;
	bool const flip = !(place & 0x200), shown = !(place & 0x400) && !((place ^ at) & 0x800);
	uint64_t dots = 0;
	to->turned = !(shown ? flip : bit(at, 14));
	if (shown) {
		unsigned const column = ((place & 0x180) | (at & 0x78)) ^ (flip ? 0x1F8 : 0);
		unsigned const tar = (flip ? 0x80u : 0) | (rom[0x2000 | column << 4 | line] & 0x7F), dirt = rom[column << 4 | line];
		dots = roadDots[tar] | (far & 16 ? dirtDots[far >> 5 & 1][flip][dirt] : 0);
	}
	memcpy(to->dots, &dots, 8);
}

struct Wall { int end; bool a, b; };                       // where a wall's counter is through, and on which screen that is

// Whether one of the first two counters is past its wall on a screen, and whether one of the last two isn't
static bool past(const struct Wall* w, unsigned screen, int x) {
	bool const off = x >= w->end;
	return screen == 2 ? (off && w->a) || w->b : screen == 1 ? (w->a || off) && w->b : off && w->a && w->b;
}

static bool within(const struct Wall* w, unsigned screen, int x) {
	bool const on = x < w->end;
	return screen == 2 ? (!w->a || on) && !w->b : screen == 1 ? (on && !w->a) || !w->b : !w->a || on || !w->b;
}

static void laterLine(const struct Tx1Video* v, const struct Tx1Look* look, unsigned y, uint8_t* to) {
	const uint16_t* const lists = look->road + (v->flags & 2 ? 0x400 : 0x600);
	unsigned const line = v->down >> 7 & 0x7F, steep = (line >> 3 & 14) | (line >> 1 & 1);
	uint16_t const place = lists[~line & 0x7F];
	unsigned const start = (place & 0x8000u) >> 1 | ((place & 0xFC00) == 0xFC00 ? 0x800u : 0) | (place & 0xFC00 ? 0x400u : 0) | (place & 0x3FFu);
	uint8_t const far = (uint8_t) ((look->roadRom[0x4600 + line] + v->stripes) & 0x38);
	unsigned passed = 0;
	for (unsigned i = 1; i < 8; i++) {
		passed |= (unsigned) (lists[0xF0 + i] < y) << i;
	}
	bool const v1 = bit(passed, 1), v2 = bit(passed, 2), v3 = bit(passed, 3), v4 = bit(passed, 4), v5 = bit(passed, 5), v6 = bit(passed, 6), v7 = bit(passed, 7);
	bool const t0 = v->flags & 16, t1 = v->flags & 32, tunnel = v->flags & 8;
	unsigned const own = v7 ? v->colors : v->colors >> 8;
	uint32_t const key = ((v->down & 0x8000) || !(v->shift & 0x80) ? K_NEAR : 0u) | (own & 15) * K_COMMAND
		| ((v->colors >> 12 & 12u) | (v->colors >> 6 & 3u)) * K_OUTSIDE | (far & 8 ? K_FAR3 : 0u) | (far & 16 ? K_FAR4 : 0u) | (far & 32 ? K_FAR5 : 0u)
		| (passed >> 1) * K_PASSED | (v->flags & 4 ? K_LINE : 0u) | (tunnel ? K_TUNNEL : 0u) | (v->flags & 1 ? K_ANGLE : 0u)
		| (t0 ? K_MODE0 : 0u) | (t1 ? K_MODE1 : 0u) | (own & 16 ? K_M0 : 0u) | (own & 32 ? K_M1 : 0u);
	struct Wall w[4];
	for (unsigned i = 0; i < 4; i++) {
		uint16_t const word = lists[0xFC + i];
		unsigned const sum = v->wall + ((word & 0x8000u) >> 4 | (word & 0xFC00 ? 0x400u : 0) | (word & 0x3FFu)), high = sum >> 8;
		w[i] = (struct Wall) { high & 4 ? 0 : 256 - (int) (sum & 0xFF), (high & 5) && !(high & 8), (high & 6) && !(high & 8) };
	}
	for (unsigned i = 0; i < (unsigned) look->screens; i++) {
		unsigned const s = look->screens == 1 ? 1 : i;
		uint8_t* const out = to + i * TX1_WIDTH;
		int const leans = leansUntil(v, s);
		unsigned at = start;
		struct Strip now = { .turned = false };
		int from = -8;                                     // where that one begins
		for (int x = 0; x < TX1_WIDTH;) {                  // from one wall's edge to the next
			int until = leans > x && leans < TX1_WIDTH ? leans : TX1_WIDTH;
			for (unsigned e = 0; e < 4; e++) {
				until = w[e].end > x && w[e].end < until ? w[e].end : until;
			}
			bool const open = (!v1 && !v2) || (v2 && v7) || (v2 && past(&w[0], s, x) && within(&w[3], s, x));
			bool wall;
			if (look->junior) {
				wall = !tunnel ? !open : (v4 && !v6 && w[2].b && (x >= w[2].end || w[2].a)) || (v1 && (!v4 || !v3) && !t1 && !t0)
					|| (v3 && !v5 && ((x < w[1].end && !w[1].a) || !w[1].b));
			} else {
				bool const two = within(&w[2], s, x);
				bool const one = !tunnel || (v5 && v6) || (!v3 && v6) || (!v4 && v5) || (!v3 && !v4) || (past(&w[1], s, x) && (!v4 || v6 || two))
					|| ((v5 || !v3) && two);
				wall = !(one && ((v3 && v4) || t0 || t1 || !v1 || !tunnel) && open);
			}
			uint32_t const here = key | ((x < leans) != (v->turned != 0) ? K_LEANS : 0u) | (open ? K_OPEN : 0u) | (wall ? K_WALL : 0u);
			uint8_t made[2][16];
			bool isMade[2] = { false, false };
			while (x < until) {
				if (x == from + 8) {
					from = x - (int) (at & 7);
					strip(look, s, at, line, far, &now);
					at = (at + (unsigned) (from + 8 - x)) & 0x7FFF;
				}
				if (!isMade[now.turned]) {
					memcpy(made[now.turned], laterDots(look, here | (now.turned ? K_TURNED : 0u)), 16);
					isMade[now.turned] = true;
				}
				const uint8_t* const pens = made[now.turned];
				int const stop = from + 8 < until ? from + 8 : until;
#ifdef __aarch64__
				if (stop - x == 8) {
					vst1_u8(out + x, vqtbl1_u8(vld1q_u8(pens), vld1_u8(now.dots)));
					x = stop;
				}
#endif
				for (; x < stop; x++) {
					out[x] = pens[now.dots[x - from]];
				}
			}
		}
		for (unsigned x = 0; x < TX1_WIDTH; x++) {         // the road has this bit, but for where the water sparkles
			out[x] |= (out[x] & 0x40) >> 1;
		}
		for (unsigned g = glintCount[y]; g--;) {
			unsigned const what = glints[y][g].what;
			if (((v->flags >> 6 ^ what >> 4) & 1) && ((v->flags >> 7 ^ what >> 5) & 1) && steep < (what & 15)) {
				out[glints[y][g].x] &= 0xDF;
			}
		}
	}
}

static void laterNext(struct Tx1Video* v) {
	int const times = !(v->flags & 1) ? 0 : v->wallCount == 15 ? 2 : 1;
	v->wall = (uint8_t) (v->flags & 16 ? v->wall - times : v->wall + times);
	v->wallCount = v->wallCount == 15 ? 1 : v->wallCount + 1;
	v->down += v->downStep;
	uint8_t const before = v->shift;
	if (!(before & 0x80)) {
		v->shift = (uint8_t) (before << 1 | (before & 8 ? 0 : v->down >> 15));
	}
	if ((before & 8) && !(v->shift & 8)) {
		v->downStep = v->gas;
	}
}

// --- Letters ---

static void lettersDraw(const struct Tx1Video* v, const struct Tx1Look* look) {
	unsigned const columns = look->screens == 1 ? 64 : 128, width = (unsigned) look->screens * TX1_WIDTH;
	uint16_t const scroll = look->text[columns * 32 - 1];
	for (unsigned y = 0; y < TX1_HEIGHT; y++) {
		unsigned from = y, x = 0;
		if (look->later && y >= 64) {
			from = (y + ((scroll >> 10) | 0xC0u) + 1) & 0xFF;
			from |= from < 64 ? 0xC0 : 0;
		}
		if (from >= 64 && from < 128 && (look->later || v->locked)) {
			x = scroll & (columns * 8 - 1);
		}
		const uint16_t* const row = look->text + (from >> 3) * columns;
		uint8_t whole[WIDE + 8], pens[WIDE + 8];
		for (unsigned i = 0; i <= width / 8; i++) {
			uint16_t const word = row[((x >> 3) + i) & (columns - 1)];
			unsigned const tile = ((word & 0x3FFu) | (word & 0x8000u) >> 5) << 3 | (from & 7);
			uint64_t const one = spread[look->letters[0x4000 + tile]], two = spread[look->letters[tile]], ones = one * 255, twos = two * 255;
			uint64_t const eight = one | two << 1 | (uint64_t) ((word & 0xFC00u) >> 8) * 0x0101010101010101u;
			const struct LetterColor* const c = &letterColors[word >> 10];
			uint64_t const pen = c->none ^ (c->one & ones) ^ (c->two & twos) ^ (c->both & ones & twos);
			memcpy(whole + i * 8, &eight, 8), memcpy(pens + i * 8, &pen, 8);
		}
		memcpy(letters + y * width, whole + (x & 7), width), memcpy(letterPens + y * width, pens + (x & 7), width);
	}
}

// --- Objects: each a few lists of tiles in ROM, drawn smaller or larger ---

struct Tile { uint8_t one, two, over; bool flip, last, solid; const uint8_t* colors[2]; };

static struct Tile txTile(const struct Tx1Look* look, unsigned list, unsigned column, unsigned how, unsigned row) {
	unsigned const turn = !(how & 0x80) ? 0 : (list & 0xC00) == 0xC00 ? 15 : list & 0xE00 ? 7 : 3, at = (((list & ~0xFFu) << 2) + (column ^ turn)) & 0x3FFF;
	unsigned const word = (unsigned) look->map[at] << 8 | look->map[0x4000 + at];
	unsigned const tile = (word & 0xC3F) | (word & 0x1000 ? word & 0x3C0 : (how & 15) << 6) | (word & 0x2000 ? 0 : (how & 0x60) << 8) | (word & 0x400) << 2;
	const uint8_t* const dots = look->shapes + (tile & 0x800 ? 0x8000 : 0) + ((tile << 3 | row) & 0x3FFF);
	uint8_t const color = look->luts[0x2000 + ((tile & 0x3FF) | (tile & 0x7000) >> 2 | (tile & 0x800) << 2)];
	return (struct Tile) { dots[0], dots[0x4000], 0, (how >> 7 & 1) ^ !(word & 0x8000), word & 0x4000, color & 0x80,
		{ look->proms + 0xE00 + (color << 2 & 0x1FF), look->proms + 0xC00 + (color << 2 & 0x1FF) } };
}

static struct Tile laterTile(const struct Tx1Look* look, unsigned list, unsigned column, unsigned how, unsigned row) {
	unsigned const turn = !(how & 0x80) ? 0 : (list & 0x800) || !(list & 0x1000) ? 15 : !(list & 0x200) ? 7 : 3;
	unsigned const at = (((list & ~0xFFu) << 2) + (column ^ turn)) & 0x7FFF, word = (unsigned) look->map[0x8000 + at] << 8 | look->map[at];
	unsigned const two = (word & 0x1000 ? word : how << 6) & 0xC0;
	const uint8_t* const dots = look->shapes + ((how >> 3 & 2) | (word >> 13 & 1)) * 0x10000 + ((((word & ~0xC0u) | two) << 3 | row) & 0x7FFF);
	unsigned const color = look->luts[0x2000 + ((how & 16) << 9 | (word & 0x2000) >> 1 | (word & 0xF3F) | two)] | ((how & 3) << 10 ^ 0xC00) | (how & 0x60) << 3;
	unsigned const pens = (color << 1 & 0x600) | (color & 0x7F) << 2;
	return (struct Tile) { dots[0], dots[0x8000], color >> 6 & 0x30, (how >> 7 & 1) ^ !(word & 0x8000), word & 0x4000, color & 0x80,
		{ look->proms + 0xD00 + pens, look->proms + 0x500 + pens } };
}

static void shapesDraw(const struct Tx1Look* look) {
	unsigned const width = (unsigned) look->screens * TX1_WIDTH, mask = !look->later ? 0xFFF : look->screens == 1 ? 0x3FF : 0x7FF;
	memset(shapes, 0, width * TX1_HEIGHT);
	for (const uint16_t* o = look->objects; o < look->objects + OBJECTS && (o[0] & 0xFF00) != 0xFF00; o += 8) {
		unsigned const size = o[2] & 0xFF, code = o[0] & 0xFF, how = o[2] >> 8;
		uint16_t down = o[1];
		if (!size) {
			continue;
		}
		uint32_t const step = (128u << FRACTION) / size;
		for (unsigned y = (o[0] >> 8) + 1u; y < TX1_HEIGHT && !(down & 0x8000); y++, down = (uint16_t) (down + o[3])) {
			uint8_t const tiles = look->luts[code << 4 | (down >> 11 & 15)];
			if (tiles == 0xFF) {
				break;
			}
			unsigned const list = look->later ? (((unsigned) look->proms[0x1600 + code] << 8 | tiles) & 0x1FFF) | (code & 0xC0 ? 0x1000u : 0)
				: ((unsigned) look->proms[0x1000 + code] << 8 | tiles) & 0xFFF;
			uint32_t at = (list & 0xFF) << (FRACTION + 5);
			unsigned x = o[4] & mask;
			bool ended = false, last = false;
			uint8_t* const to = shapes + y * width;
			for (unsigned n = 0; n < 0x1000 && !last; n++) {
				unsigned const column = at >> (FRACTION + 3) & mask;
				struct Tile const t = look->later ? laterTile(look, list, column, how, down >> 8 & 7) : txTile(look, list, column, how, down >> 8 & 7);
				last = t.last && ended, ended = ended || t.last;
				do {
					unsigned const b = (at >> FRACTION & 7) ^ (t.flip ? 7 : 0), dot = (t.one >> b & 1u) << 1 | (t.two >> b & 1u);
					if (x < width && (dot || t.solid)) {
						to[x] = 0x40 | (~(t.over | t.colors[x & 1][dot]) & 0x3F);
					}
					x = (x + 1) & mask, at += step;
				} while ((at >> (FRACTION + 3) & mask) == column);
			}
		}
	}
}

// --- All of it ---

typedef uint8_t Sixteen __attribute__((vector_size(16)));

static inline Sixteen sixteen(const uint8_t* at) {
	Sixteen v;
	memcpy(&v, at, sizeof(v));
	return v;
}

static inline Sixteen either(Sixteen where, Sixteen one, Sixteen other) {
	return (one & where) | (other & ~where);
}

static void mixed(const struct Tx1Video* v, const struct Tx1Look* look, uint8_t* to) {
	unsigned const width = (unsigned) look->screens * TX1_WIDTH;
	Sixteen const none = { 0 }, open = none + (uint8_t) (v->sky & 0x80 ? 0xFF : 0);
	for (unsigned y = 0; y < TX1_HEIGHT; y++, to += width) {
		const uint8_t *const l = letters + y * width, *const p = letterPens + y * width, *const r = road + y * width, *const o = shapes + y * width;
		Sixteen const sky = none + (uint8_t) (0x80 | (((v->sky & 0x7F) + y) >> 2 & 0x3F));
		for (unsigned x = 0; x < width; x += 16) {         // letters, an object, the road, and what is behind it
			Sixteen const text = sixteen(l + x), pen = sixteen(p + x), lane = sixteen(r + x), shape = sixteen(o + x), clear = (Sixteen) ((text & 3) == 0);
			Sixteen const isLetter = (Sixteen) (text >= 0x80) & ~clear, isShape = (Sixteen) ((shape & 0x40) != 0);
			Sixteen under;
			if (look->later) {
				under = either((Sixteen) ((lane & 0x40) != 0), 0x40 | (lane & 0x3F), either(open & clear, sky, pen));
			} else {
				under = either((Sixteen) ((lane & 0x60) == 0x40), pen, 0xC0 | (lane & 0x3F));
			}
			Sixteen const dots = either(isLetter, pen, either(isShape, (shape & 0x3F) | (uint8_t) (look->later ? 0 : 0x80), under));
			memcpy(to + x, &dots, sizeof(dots));
		}
	}
}

void tx1Draw(struct Tx1Video* v, const struct Tx1Look* look, uint8_t* to) {
	unsigned const width = (unsigned) look->screens * TX1_WIDTH;
	unsigned passed = 0;
	if (!v->drawn) {                                       // (MAME's first picture of three screens comes before its parts are drawn)
		memset(letters, 0, sizeof(letters)), memset(letterPens, (uint8_t) letterColors[0].none, sizeof(letterPens)), memset(road, 0, sizeof(road)), memset(shapes, 0, sizeof(shapes));
		if (to) {
			mixed(v, look, to);
		}
		v->drawn = 1;
		return;
	}
	for (unsigned y = 0; y < TX1_HEIGHT; y++) {
		if (look->later) {
			if (to) {
				laterLine(v, look, y, road + y * width);
			}
			laterNext(v);
		} else {
			txLine(v, look, (int) y, &passed, to ? road + y * width : NULL);
			v->down += v->downStep;
		}
		v->bank = (v->bank + v->bankStep) & 0xFFFFFF;
	}
	if (to) {
		lettersDraw(v, look);
		shapesDraw(look);
		mixed(v, look, to);
	}
}

void tx1RoadWrite(struct Tx1Video* v, bool later, unsigned offset, uint16_t data) {
	bool const adds = offset & 2;
	unsigned const what = offset & 0xE0;
	if (later ? what == 0x00 : offset & 0x04) {
		v->bankStep = (v->bankStep & 0xFFFF0000) | data;
		v->bank &= adds ? 0xFFFFFFFF : 0xFFFF0000;
	}
	if (later ? what == 0x20 : offset & 0x08) {
		data &= 0xFF;
		v->bankStep = (v->bankStep & 0xFFFF) | (uint32_t) data << 16;
		v->turned = later ? data & 1 : data >> 1 & 1;
		v->bank &= adds ? 0xFFFFFFFF : 0xFFFF;
	}
	if (adds && (later ? what == 0x40 : !(offset & 0x10))) {
		v->bank = (v->bank + v->bankStep) & 0xFFFFFF;
	}
	if (later ? what == 0x60 : offset & 0x20) {
		v->downStep = data, v->shift = later ? 0 : v->shift;
		v->down = adds ? v->down : 0;
	}
	if (later ? what == 0x80 && adds : !(offset & 0x40)) {
		v->down += v->downStep;
	}
	if (!later) {
		return;
	}
	if (what == 0xA0) {
		v->wall = data >> 8, v->wallCount = 0;
	} else if (what == 0xE0) {
		v->flags = (uint8_t) data;
	}
	v->gas = data;
}

void tx1VideoLoad(const struct Tx1Look* look) {
	const uint8_t* const pens = look->proms + (look->later ? 0x400 : 0x900);
	for (unsigned i = 0; i < 256; i++) {
		uint8_t eight[8];
		for (unsigned n = 0; n < 8; n++) {
			eight[n] = i >> (7 - n) & 1;
		}
		memcpy(&spread[i], eight, 8);
	}
	for (unsigned i = 0; i < 64; i++) {
		uint64_t pen[4];
		for (unsigned n = 0; n < 4; n++) {
			unsigned const at = i << 2 | n;
			pen[n] = (uint8_t) (look->later ? 0xC0 + (at >> 2 & 0x30) + pens[at] : 0x40 | (at >> 2 & 0x30) | (pens[at] & 15)) * UINT64_C(0x0101010101010101);
		}
		letterColors[i] = (struct LetterColor) { pen[0], pen[0] ^ pen[1], pen[0] ^ pen[2], pen[0] ^ pen[1] ^ pen[2] ^ pen[3] };
	}
	for (unsigned i = 0; i < 256 && look->later; i++) {
		const uint8_t* const proms = look->roadRom + 0x4000;
		roadDots[i] = spread[proms[i]] | spread[proms[0x200 + i]] << 1 | spread[proms[0x400 + i]] << 2;
		for (unsigned far = 0; far < 2; far++) {
			uint8_t const d = (uint8_t) (proms[0x100 + i] & (proms[0x300 + i] ^ (far ? 0xFF : 0)));
			dirtDots[far][0][i] = spread[d] << 3, dirtDots[far][1][i] = spread[mirrored(d)] << 3;
		}
	}
	memset(kept, 0, sizeof(kept));
	for (unsigned i = 0; i < 4096 && !look->later; i++) {
		for (unsigned n = 0; n < 64; n++) {
			txRoad[i][n] = txDot(i, n);
		}
	}
	uint16_t series = 0;                                   // it begins anew with each picture
	for (unsigned y = 0; y < TX1_HEIGHT; y++) {
		glintCount[y] = 0;
		for (unsigned x = 0; x < TX1_WIDTH; x++) {
			if ((series & 0xA820) == 0x2820) {
				glints[y][glintCount[y]++] = (struct Glint) { (uint8_t) x, (uint8_t) ((series >> 8 & 15) | (series & 1) << 4 | (series & 8) << 2) };
			}
			series = (uint16_t) (series << 1 | (bit(series, 6) ^ !bit(series, 15)));
		}
	}
}

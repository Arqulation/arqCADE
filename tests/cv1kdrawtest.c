/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The CV1000's drawing chip: random rectangles, eight dots at a time as the chip's code draws them, and beside it dot by dot by the plain function. Small parts
// of its memory are used, so that rectangles often draw over what they read, and its edges and corners.

#include "../src/pgm/cv1kdraw.c"

#include <stdio.h>
#include <stdlib.h>

static uint16_t *fast, *slow;
static uint32_t rolled = 1;

static unsigned roll(unsigned most) {
	rolled = rolled * 1103515245 + 12345;
	return (rolled >> 8) % most;
}

static void slowly(const struct Rectangle* q, const struct Clip* c, const struct Blend* b) {
	for (int y = 0; y < q->height; y++) {
		for (int x = 0; x < q->width; x++) {
			int const toX = q->x + x, toY = q->y + y;
			if (toX < c->left || toX > c->right || toY < c->top || toY > c->bottom) {
				continue;
			}
			unsigned const fromX = (q->fromX + (unsigned) (q->flipX ? q->width - 1 - x : x)) & (CV1K_WIDE - 1);
			unsigned const fromY = (q->fromY + (unsigned) (q->flipY ? q->height - 1 - y : y)) & (CV1K_HIGH - 1);
			dotsPlain(slow + ((unsigned) toY & (CV1K_HIGH - 1)) * CV1K_WIDE + ((unsigned) toX & (CV1K_WIDE - 1)), slow + fromY * CV1K_WIDE + fromX, 1, 1, b,
				q->kind & WITH_TINT, q->kind & WITH_BLEND, false);
		}
	}
}

// Uploads from anywhere in a small memory, around its end as well, against one dot after the other
static bool uploadsSame(unsigned all) {
	enum { BYTES = 0x4000 };
	uint32_t* const ram = malloc(BYTES);
	bool same = ram;
	for (unsigned i = 0; ram && i < BYTES / 4; i++) {
		ram[i] = (uint32_t) roll(0x10000) << 16 | roll(0x10000);
	}
	for (unsigned n = 0; n < all && same; n++) {
		struct Cv1kDraw chip = { 0 };
		struct Cv1kMemory const m = { fast, ram, BYTES };
		struct List l = { .chip = &chip, .m = &m, .at = roll(BYTES) }, k = l;
		unsigned const toX = roll(2) ? roll(CV1K_WIDE) : CV1K_WIDE - 1 - roll(40), toY = roll(CV1K_HIGH), width = roll(roll(4) ? 40 : 600) + 1, height = roll(6) + 1;
		uint16_t const words[UPLOAD_WORDS - 1] = { 0, 0, 0, (uint16_t) toX, (uint16_t) toY, (uint16_t) (width - 1), (uint16_t) (height - 1) };
		for (unsigned i = 0; i < UPLOAD_WORDS - 1; i++) {
			uint32_t const at = (l.at + 2 * i) & (BYTES - 1);
			unsigned const shift = at & 2 ? 0 : 16;
			ram[at >> 2] = (ram[at >> 2] & ~(0xFFFFu << shift)) | (uint32_t) words[i] << shift;
		}
		upload(&l);
		k.at += 2 * (UPLOAD_WORDS - 1);
		for (unsigned y = 0; y < height; y++) {
			for (unsigned x = 0; x < width; x++) {
				slow[(size_t) ((toY + y) & (CV1K_HIGH - 1)) * CV1K_WIDE + ((toX + x) & (CV1K_WIDE - 1))] = wordNext(&k);
			}
			size_t const row = (size_t) ((toY + y) & (CV1K_HIGH - 1)) * CV1K_WIDE;
			same &= !memcmp(fast + row, slow + row, CV1K_WIDE * sizeof(uint16_t));
		}
		same &= l.at == k.at;
		if (!same) {
			printf("upload %u: %u by %u dots to %u, %u: apart\n", n, width, height, toX, toY);
		}
	}
	free(ram);
	return same;
}

int main(int argc, char** argv) {
	unsigned const all = argc > 1 ? (unsigned) atoi(argv[1]) : 60000;
	size_t const size = (size_t) CV1K_WIDE * CV1K_HIGH * sizeof(uint16_t);
	unsigned apart = 0;
	fast = malloc(size), slow = malloc(size);  // (exactly as large as the chip's: a sanitizer sees what goes beyond)
	if (!fast || !slow) {
		return 1;
	}
	for (size_t i = 0; i < size / sizeof(uint16_t); i++) {
		fast[i] = (uint16_t) (roll(0x10000));
	}
	memcpy(slow, fast, size);
	for (unsigned n = 0; n < all && apart < 5; n++) {
		static const uint16_t places[][2] = { { 0, 0 }, { CV1K_WIDE - 40, 0 }, { 0, CV1K_HIGH - 20 }, { CV1K_WIDE - 40, CV1K_HIGH - 20 }, { 1000, 700 } };
		const uint16_t *const from = places[roll(5)], *const to = roll(2) ? from : places[roll(5)];
		struct Rectangle const q = {
			.x = to[0] + (int) roll(60) - 10, .y = to[1] + (int) roll(20) - 5, .width = (int) roll(roll(4) ? 40 : 200) + 1, .height = (int) roll(12) + 1,
			.fromX = (from[0] + roll(60)) & (CV1K_WIDE - 1), .fromY = (from[1] + roll(20)) & (CV1K_HIGH - 1), .flipX = roll(2), .flipY = roll(2),
			.kind = roll(4)
		};
		struct Rectangle r = q;
		r.kind |= q.flipX ? WITH_FLIP : 0;
		struct Clip const c = roll(2) ? (struct Clip) { 0, CV1K_WIDE - 1, 0, CV1K_HIGH - 1 } : (struct Clip) { q.x + (int) roll(9), q.x + (int) roll(60), q.y, q.y + (int) roll(12) };
		unsigned const source = roll(8), destination = roll(8);
		struct Blend const b = { factorOf(source, roll(32)), factorOf(destination, roll(32)), { (uint16_t) roll(64), (uint16_t) roll(64), (uint16_t) roll(64) }, roll(2) ? 0xFFFF : 0 };
		rectangleDraw(fast, &r, &c, &b);
		slowly(&r, &c, &b);
		bool same = true;
		for (int y = q.y - 1; y <= q.y + q.height && same; y++) {
			size_t const row = (size_t) ((unsigned) y & (CV1K_HIGH - 1)) * CV1K_WIDE;
			same = !memcmp(fast + row, slow + row, CV1K_WIDE * sizeof(uint16_t));
		}
		if (!same) {
			printf("rectangle %u: %d by %d dots from %u, %u to %d, %d, kind %u, modes %u and %u: apart\n", n, q.width, q.height, q.fromX, q.fromY, q.x, q.y, r.kind, source, destination);
			memcpy(fast, slow, size);
			apart++;
		}
	}
	bool const uploads = uploadsSame(all / 4), same = !memcmp(fast, slow, size);  // (nor anything elsewhere)
	printf("%u rectangles: %s\n", all, apart || !same || !uploads ? "FAILED" : "passed");
	free(fast), free(slow);
	return apart || !same || !uploads;
}

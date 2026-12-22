/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// cpsvideotest: the CPS1's picture against small scenes whose dots are known, then against a plain dot at a
// time version of the same rules on random registers, RAM and ROM. Prints each failure, and fails if any.
#include "cpsvideo.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ROM = 0x80000 };
static uint16_t ram[CPSVIDEO_RAM / 2];
static uint8_t rom[ROM];
static struct CpsVideo v;
static unsigned checks, failures;

static void check(const char* what, long got, long want) {
	++checks;
	if (got != want) {
		++failures;
		printf("%s: %lx, not %lx\n", what, got, want);
	}
}
#define IS(got, want, what) check(what, (long) (got), (long) (want))

static const struct CpsVideoConfig plain = {
	.id = 0x32, .idValue = 0x401, .multX = 0, .multY = 2, .multLow = 4, .multHigh = 6,
	.layers = 0x26, .priority = { 0x28, 0x2A, 0x2C, 0x2E }, .palette = 0x30,
	.enable = { 2, 4, 8, 0x10, 0x20 },
	.range = { { 31, 0, 0, 0x1FFFF } }, .bank = { 0x2000 },
};

static void put(uint32_t address, uint16_t value) {
	ram[(address - 0x900000) / 2] = value;
}
static void A(unsigned reg, uint16_t value) { cpsVideoWriteA(&v, reg, value, 0xFFFF); }
static void B(unsigned reg, uint16_t value) { cpsVideoWriteB(&v, reg, value, 0xFFFF); }

// Sets a dot of the ROM: x is 0 to 15 in one of the CPS-A's addresses
static void ink(uint32_t address, unsigned x, unsigned pen) {
	for (unsigned plane = 0; plane < 4; ++plane) {
		uint8_t* at = &rom[address * 8 + (x >> 3) * 4 + plane];
		*at = (uint8_t) ((*at & ~(0x80 >> (x & 7))) | (pen >> plane & 1) << (7 - (x & 7)));
	}
}

static uint32_t picture[CPSVIDEO_HEIGHT][CPSVIDEO_WIDTH];
static void draw(void) {
	for (unsigned y = 0; y < CPSVIDEO_HEIGHT; ++y) {
		cpsVideoLine(&v, CPSVIDEO_FIRST + y, ram, rom, ROM, picture[y]);
	}
}

// Every color is its own number, so that the picture says which was used
static void begin(void) {
	memset(ram, 0, sizeof(ram));
	memset(rom, 0xFF, sizeof(rom));
	cpsVideoReset(&v, &plain);
	for (unsigned i = 0; i < CPSVIDEO_COLORS; ++i) {
		v.color[i] = i;
	}
	A(0x00, 0x9200), A(0x02, 0x9000), A(0x04, 0x9040), A(0x06, 0x9080), A(0x08, 0x9240), A(0x22, 0x0E);
	for (uint32_t at = 0x920000; at < 0x920800; at += 8) {
		put(at + 6, 0xFF00);
	}
	B(0x26, 0x12C0 | 0x3E);  // from the front: scroll 1, sprites, scroll 3, scroll 3
}

static void scenes(void) {
	begin();
	draw();
	IS(picture[0][0], 0xBFF, "nothing drawn");

	// Scroll 1: tile 0x21 at column 9, row 3 is dots 72 to 79 of lines 24 to 31, and an odd column's half
	begin();
	put(0x900000 + (9 << 7 | 3 << 2), 0x21), put(0x900002 + (9 << 7 | 3 << 2), 0x0005);
	ink(0x21 << 3 | 2, 8, 7), ink(0x21 << 3 | 2, 0, 3);
	draw();
	IS(picture[10][8], 0x257, "scroll 1's dot");
	IS(picture[10][9], 0xBFF, "scroll 1's clear dot");
	put(0x900002 + (9 << 7 | 3 << 2), 0x0065);
	draw();
	IS(picture[13][15], 0x257, "scroll 1's tile turned both ways");
	A(0x0C, 3), A(0x0E, 1024 - 2);
	draw();
	IS(picture[15][12], 0x257, "scroll 1 moved");

	// Scroll 2: tile 0x45 at column 5, row 2, dots 80 to 95 of lines 32 to 47
	begin();
	B(0x26, 0x2000 | 0x3E);
	put(0x904000 + (5 << 6 | 2 << 2), 0x45), put(0x904002 + (5 << 6 | 2 << 2), 0x001F);
	ink(0x45 << 4 | 1, 3, 1);
	draw();
	IS(picture[17][19], 0x5F1, "scroll 2's dot");
	put(0x924000 + 33 * 2, 10);
	A(0x22, 0x0F);
	draw();
	IS(picture[17][9], 0x5F1, "scroll 2's line moved by its row scroll");
	A(0x20, 1023);
	draw();
	IS(picture[17][19], 0x5F1, "the row scroll's start");
	A(0x22, 0x0A);
	draw();
	IS(picture[17][19], 0xBFF, "scroll 2 off in the CPS-A");

	// Scroll 3: tile 3 at column 3, row 1, dots 96 to 127 of lines 32 to 63
	begin();
	B(0x26, 0x3000 | 0x3E);
	put(0x908000 + (3 << 5 | 1 << 2), 3);
	ink(3 << 6 | 4 << 1 | 1, 2, 9);
	draw();
	IS(picture[20][50], 0x609, "scroll 3's dot");
	put(0x908002 + (3 << 5 | 1 << 2), 0x20);
	draw();
	IS(picture[20][32 + 31 - 18], 0x609, "scroll 3's tile turned");

	// Sprites: two by three blocks from 0x4E. The low digit wraps by itself.
	begin();
	put(0x920000, 100), put(0x920002, 50), put(0x920004, 0x4E), put(0x920006, 0x2201);
	ink(0x40 << 4, 0, 2), ink(0x6E << 4 | 15, 15, 4);
	cpsVideoStep(&v, CPSVIDEO_VBLANK, ram);
	IS(v.blocks, 9, "blocks of a sprite three by three");
	draw();
	IS(picture[34][36 + 32], 0x012, "a sprite's third block across");
	IS(picture[34 + 47][36 + 15], 0x014, "a sprite's last line");
	put(0x920006, 0x2221);
	cpsVideoStep(&v, CPSVIDEO_VBLANK, ram);
	draw();
	IS(picture[34][36 + 15], 0x012, "a sprite turned");
	put(0x920006, 0xF001), put(0x920006 + 8, 0xFE01), put(0x920006 + 16, 0x0001);
	cpsVideoStep(&v, CPSVIDEO_VBLANK, ram);
	IS(v.blocks, 256, "the most blocks");

	// The first sprite is in front, and one a dot off the left edge still shows
	begin();
	memset(rom, 0, sizeof(rom));
	put(0x920000, 49), put(0x920002, 16), put(0x920004, 0), put(0x920006, 1);
	put(0x920008, 40), put(0x92000A, 16), put(0x92000C, 0), put(0x92000E, 0x0102);
	cpsVideoStep(&v, CPSVIDEO_VBLANK, ram);
	B(0x26, 0x3E);
	draw();
	IS(picture[0][0], 0x010, "the first sprite in front");
	IS(picture[0][1], 0x020, "the second behind it");

	// Priority: scroll 1 right below the sprites, its group 2, pen 6 over them
	begin();
	B(0x26, 0x0400 | 0x3E);  // sprites, scroll 1
	for (uint32_t at = 0x900000; at < 0x904000; at += 4) {
		put(at, 1), put(at + 2, 0x0100);
	}
	for (unsigned x = 0; x < 16; ++x) {
		ink(1 << 3, x, 6), ink(5 << 4, x, 1);
	}
	put(0x920000, 64), put(0x920002, 16), put(0x920004, 5), put(0x920006, 0);
	cpsVideoStep(&v, CPSVIDEO_VBLANK, ram);
	draw();
	IS(picture[0][0], 0x001, "a sprite over scroll 1");
	B(0x2C, 1 << 6);
	draw();
	IS(picture[0][0], 0x206, "scroll 1's pen over a sprite");
	B(0x26, 0x0400 | 0x3C);
	draw();
	IS(picture[0][0], 0x001, "scroll 1 off in the CPS-B");

	// A star 5 dots into its 32, in the third column
	begin();
	rom[(2 << 8 | 16) * 8] = 0x65;
	draw();
	IS(picture[0][5], 0x830, "a star");
	for (unsigned i = 0; i < 16 * 15; ++i) {
		cpsVideoStep(&v, CPSVIDEO_VBLANK, ram);
	}
	draw();
	IS(picture[0][5], 0x83F, "a star's 16th color");
	rom[(2 << 8 | 16) * 8] = 0xE5;
	draw();
	IS(picture[0][5], 0x870, "a star with 15 colors");

	// The picture turned
	begin();
	put(0x900000 + (8 << 7 | 2 << 2), 0x21);
	ink(0x21 << 3, 0, 7);
	A(0x22, 0x800E);
	draw();
	IS(picture[223][383], 0x207, "the picture turned");

	// An address that the PAL enables no ROM for
	begin();
	put(0x900000 + (8 << 7 | 2 << 2), 0x21);
	ink(0x21 << 3, 0, 7);
	v.config.range[0].uses = CPSVIDEO_OBJ;
	draw();
	IS(picture[0][0], 0xBFF, "no ROM enabled");
}

static void registers(void) {
	begin();
	IS(cpsVideoReadB(&v, 0x32), 0x401, "the ID");
	B(0, 0x1234), B(2, 0xFEDC);
	IS(cpsVideoReadB(&v, 4), 0x1234 * 0xFEDC & 0xFFFF, "the product's low half");
	IS(cpsVideoReadB(&v, 6), (0x1234u * 0xFEDCu) >> 16, "the product's high half");
	IS(cpsVideoReadB(&v, 0x20), 0xFFFF, "no register");

	// A copy waits for the blank, and starts at the first page that is enabled
	put(0x910000, 0xF00F), put(0x910400, 0xFFFF), put(0x910800, 0x0F00);
	B(0x30, 0x0A);
	A(0x0A, 0x9100);
	cpsVideoStep(&v, 100, ram);
	IS(v.color[0x200], 0x200, "no copy while the picture is drawn");
	unsigned const taken = cpsVideoStep(&v, 250, ram);
	IS(taken, 0x1800 + 5, "a copy's time");
	IS(v.color[0x200], 0x0000FF, "the first page enabled gets the first page");
	IS(v.color[0x400], 0x400, "a page that isn't enabled");
	IS(v.color[0x600], 0x500000, "the page after it");
	IS(cpsVideoStep(&v, 251, ram), 5, "one copy for each write");
	A(0x0A, 0x9105);
	put(0x910000, 0xFFFF);
	IS(cpsVideoStep(&v, 250, ram), 0x405, "one section's time");
	IS(v.color[0x200], 0xFFFFFF, "one section");
}

// The same rules again, a dot at a time

static unsigned wordAt(uint32_t a) {
	a = (a - 0x900000) & 0xFFFFFF;
	return a < CPSVIDEO_RAM ? ram[a / 2] : 0xFFFF;
}

static unsigned penAt(unsigned use, uint32_t address, unsigned x) {
	const struct CpsVideoConfig* c = &v.config;
	for (unsigned i = 0; i < CPSVIDEO_RANGES && c->range[i].uses; ++i) {
		uint32_t const unit = address / 8;
		if (c->range[i].uses & use && unit >= c->range[i].start && unit <= c->range[i].end) {
			uint32_t at = 0;
			for (unsigned k = 0; k < c->range[i].bank; ++k) {
				at += c->bank[k];
			}
			at = (at + unit % c->bank[c->range[i].bank]) * 64 + address % 8 * 8 + x / 8 * 4;
			unsigned pen = 0;
			for (unsigned k = 0; k < 4; ++k) {
				pen |= (at < ROM ? rom[at + k] >> (7 - x % 8) & 1u : 1u) << k;
			}
			return pen;
		}
	}
	return 15;
}

static unsigned tileDot(unsigned n, unsigned dot, unsigned line, unsigned* group) {
	unsigned const size = 4u << n;
	unsigned x = dot + v.a[4 + n * 2], y = line + v.a[5 + n * 2];
	if (n == 2 && v.a[0x11] & 1) {
		x += wordAt(((v.a[4] & 0xFFF8u) << 8) + ((v.a[0x10] + line) % 1024) * 2) % 512;
	}
	unsigned const column = x / size % 64, row = y / size % 64;
	static const unsigned rows[] = { 0, 32, 16, 8 };
	uint32_t const entry = ((v.a[n] & 0xFFC0u) << 8) + (row / rows[n] * rows[n] * 64 + column * rows[n] + row % rows[n]) * 4;
	unsigned const tile = wordAt(entry), attribute = wordAt(entry + 2);
	x = attribute & 0x20 ? size - 1 - x % size : x % size;
	y = attribute & 0x40 ? size - 1 - y % size : y % size;
	*group = attribute >> 7 & 3;
	unsigned pen;
	if (n == 1) {
		pen = penAt(CPSVIDEO_SCROLL1, tile * 8 + y, x + column % 2 * 8);
	} else if (n == 2) {
		pen = penAt(CPSVIDEO_SCROLL2, tile * 16 + y, x);
	} else {
		pen = penAt(CPSVIDEO_SCROLL3, tile % 0x4000 * 64 + y * 2 + x / 16, x % 16);
	}
	return n * 0x200 + attribute % 32 * 16 + pen;
}

static unsigned spriteDot(unsigned dot, unsigned line) {
	for (unsigned n = 0; n < v.blocks; ++n) {
		unsigned x = (dot - v.block[n].x) & 511, y = (line - v.block[n].y) & 511;
		if (x > 15 || y > 15) {
			continue;
		}
		x = v.block[n].flip & 1 ? 15 - x : x;
		y = v.block[n].flip & 2 ? 15 - y : y;
		unsigned const pen = penAt(CPSVIDEO_OBJ, v.block[n].tile * 16u + y, x);
		if (pen != 15) {
			return v.block[n].color * 16u + pen;
		}
	}
	return 15;
}

static unsigned dotAt(unsigned dot, unsigned line) {
	if (v.a[0x11] & 0x8000) {
		dot = 511 - dot, line = 255 - line;
	}
	unsigned const layers = v.b[v.config.layers / 2];
	unsigned color[4], group[4] = { 0 };
	bool on[4];
	for (unsigned i = 0; i < 4; ++i) {  // from the front
		unsigned const n = layers >> (12 - i * 2) & 3;
		on[i] = !n || (layers & v.config.enable[n - 1] && (n == 1 || v.a[0x11] >> n & 1));
		color[i] = !on[i] ? 15 : n ? tileDot(n, dot, line, &group[i]) : spriteDot(dot, line);
	}
	for (unsigned i = 0; i < 4; ++i) {
		if (color[i] % 16 == 15) {
			continue;
		}
		bool const sprite = !(layers >> (12 - i * 2) & 3);
		if (sprite && i < 3 && on[i + 1] && layers >> (10 - i * 2) & 3 &&
		    v.b[v.config.priority[group[i + 1]] / 2] >> color[i + 1] % 16 & 1) {
			continue;
		}
		return color[i];
	}
	for (unsigned field = 0; field < 2; ++field) {
		if (!(layers & v.config.enable[3 + field])) {
			continue;
		}
		unsigned found = 0;
		for (unsigned column = 0; column < 16; ++column) {
			unsigned const y = (line + v.a[13 + field * 2]) & 511;
			unsigned star = 0;
			for (unsigned bit = 0; bit < 8; ++bit) {
				star = star * 2 + (penAt(CPSVIDEO_STARS, (y & 256) * 16 + column * 256 + y % 256, field * 8 + bit) & 1);
			}
			if (star % 32 != 15 && ((dot + v.a[12 + field * 2]) & 511) == column * 32 + star % 32) {
				found = 0x800 + field * 0x200 + star / 32 * 16 + (star & 128 ? v.star15 : v.star16);
			}
		}
		if (found) {
			return found;
		}
	}
	return 0xBFF;
}

static uint64_t seed = 88172645463325252u;
static unsigned any(void) {
	seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
	return (unsigned) (seed >> 20);
}

static void randomly(unsigned scenesWanted) {
	for (unsigned scene = 0; scene < scenesWanted; ++scene) {
		begin();
		for (unsigned i = 0; i < CPSVIDEO_RAM / 2; ++i) {
			ram[i] = (uint16_t) any();
		}
		for (unsigned i = 0; i < ROM; ++i) {
			rom[i] = (uint8_t) (any() | (any() & (any() & 1 ? 0xFF : 0)));
		}
		for (unsigned i = 0; i < 0x24; i += 2) {
			A(i, (uint16_t) (i < 12 ? 0x9000 + any() % 0x300 : any()));
		}
		A(0x22, (uint16_t) (any() & 0x800F));
		for (unsigned i = 0; i < 4; ++i) {
			B(plain.priority[i], (uint16_t) (any() & any()));
		}
		B(0x26, (uint16_t) (any() | (any() & 0x3E)));
		v.config.bank[0] = 0x1000, v.config.bank[1] = 0x400, v.config.bank[2] = 0x800, v.config.bank[3] = 0x1000;
		for (unsigned i = 0; i < 5; ++i) {
			uint32_t const start = any() % 0x4000;
			v.config.range[i].uses = (uint8_t) (1 + any() % 31), v.config.range[i].bank = any() & 3;
			v.config.range[i].start = i < 4 ? start : 0, v.config.range[i].end = i < 4 ? start + any() % 0x8000 : 0x1FFFF;
		}
		for (uint32_t at = 0x900006; at < 0x930000; at += 8) {  // mostly small sprites, some without an end
			put(at, (uint16_t) (wordAt(at) & (scene % 3 ? 0x33FF : 0x11FF)));
		}
		for (unsigned i = any() % 600; i--;) {
			cpsVideoStep(&v, CPSVIDEO_VBLANK, ram);
		}
		for (unsigned i = 0; i < CPSVIDEO_COLORS; ++i) {
			v.color[i] = i;
		}
		struct CpsVideo const before = v;
		for (unsigned n = 0; n < 24; ++n) {
			unsigned const line = CPSVIDEO_FIRST + any() % CPSVIDEO_HEIGHT;
			uint32_t out[CPSVIDEO_WIDTH];
			cpsVideoLine(&v, line, ram, rom, ROM, out);
			unsigned wrong = 0;
			for (unsigned x = 0; x < CPSVIDEO_WIDTH; ++x) {
				unsigned const want = dotAt(64 + x, line);
				wrong += out[x] != want;
				if (out[x] != want && wrong == 1) {
					printf("scene %u line %u dot %u: %x, not %x\n", scene, line, x, out[x], want);
				}
			}
			IS(wrong, 0, "random dots wrong");
		}
		IS(memcmp(&before, &v, sizeof(v)), 0, "drawing changes nothing");
	}
}

int main(int argc, char** argv) {
	unsigned const count = argc > 1 ? (unsigned) strtoul(argv[1], NULL, 0) : 60;
	scenes();
	registers();
	randomly(count);
	memset(&v, 0xFF, sizeof(v));  // a state from a bad file
	cpsVideoLoaded(&v, &plain);
	draw();
	cpsVideoStep(&v, CPSVIDEO_VBLANK, ram);
	draw();
	printf("%u checks, %u failed\n", checks, failures);
	return failures != 0;
}

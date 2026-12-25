/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Small chips by themselves, against their data sheets

#include "arcade.h"
#include "cpu8088.h"
#include "pit8253.h"
#include "ppi.h"
#include "s2636.h"
#include "strips.h"
#include "tiles.h"

#include <stdio.h>
#include <string.h>

static int checks, failures;
static void equal(long long is, long long should, const char* what, int line) {
	checks++;
	if (is != should) {
		failures++;
		printf("line %d: %s is %lld, not %lld\n", line, what, is, should);
	}
}
#define EQUAL(is, should) equal((is), (should), #is, __LINE__)

enum { LOW_BYTE = 0x10, HIGH_BYTE = 0x20, BOTH = 0x30, DECIMAL = 1 };
static struct Pit8253 pit;
static void set(unsigned counter, unsigned mode, unsigned bytes, unsigned count) {
	pit8253Power(&pit);
	pit8253Write(&pit, 3, (uint8_t) (counter << 6 | bytes | mode << 1));
	if (bytes & LOW_BYTE) {
		pit8253Write(&pit, counter, (uint8_t) count);
	}
	if (bytes & HIGH_BYTE) {
		pit8253Write(&pit, counter, (uint8_t) (count >> 8));
	}
}
static int64_t run(unsigned counter, int64_t clocks) {
	return pit8253Run(&pit, counter, clocks);
}

static void pit8253(void) {
	// Mode 0: low until one clock to load and four to count
	set(0, 0, LOW_BYTE, 4);
	EQUAL(run(0, 5), 0);
	EQUAL(run(0, 70000), 70000);
	set(0, 0, LOW_BYTE, 4);
	EQUAL(run(0, 3), 0);
	pit8253Gate(&pit, 0, false);
	EQUAL(run(0, 100), 0);
	pit8253Gate(&pit, 0, true);
	EQUAL(run(0, 2), 0);
	EQUAL(run(0, 7), 7);

	// Mode 1: a low of three clocks each time the gate opens, and the longer for one that comes before its end
	set(1, 1, LOW_BYTE, 3);
	EQUAL(run(1, 10), 10);
	pit8253Gate(&pit, 1, false);
	pit8253Gate(&pit, 1, true);
	EQUAL(run(1, 10), 7);
	pit8253Gate(&pit, 1, false);
	pit8253Gate(&pit, 1, true);
	EQUAL(run(1, 3), 1);
	pit8253Gate(&pit, 1, false);
	pit8253Gate(&pit, 1, true);
	EQUAL(run(1, 10), 6);

	// Mode 2: low for the last clock of each round
	set(2, 2, BOTH, 300);
	EQUAL(run(2, 1), 1);
	EQUAL(run(2, 299), 299);
	EQUAL(run(2, 1), 0);
	EQUAL(run(2, 3000), 2990);
	set(2, 6, LOW_BYTE, 10);
	EQUAL(run(2, 4), 4);
	pit8253Write(&pit, 3, 0x80);
	run(2, 2);
	EQUAL(pit8253Read(&pit, 2), 7);
	EQUAL(pit8253Read(&pit, 2), 5);

	// Mode 3: halves, the high one longer for an odd count, and a new count from the next half on
	set(0, 3, LOW_BYTE, 5);
	EQUAL(run(0, 1), 1);
	EQUAL(run(0, 5), 3);
	EQUAL(run(0, 5000), 3000);
	EQUAL(run(0, 1), 1);
	pit8253Write(&pit, 0, 20);
	EQUAL(run(0, 2), 2);
	EQUAL(run(0, 10), 0);
	EQUAL(run(0, 10), 10);
	pit8253Gate(&pit, 0, false);
	EQUAL(run(0, 50), 50);
	pit8253Gate(&pit, 0, true);
	EQUAL(run(0, 21), 11);
	set(0, 3, HIGH_BYTE, 0);
	EQUAL(run(0, 1 + 0x10000), 1 + 0x8000);

	// Modes 4 and 5: a low of one clock at the end
	set(1, 4, LOW_BYTE, 4);
	EQUAL(run(1, 5), 5);
	EQUAL(run(1, 1), 0);
	EQUAL(run(1, 1000), 1000);
	set(1, 5, LOW_BYTE, 4);
	EQUAL(run(1, 50), 50);
	pit8253Gate(&pit, 1, false);
	pit8253Gate(&pit, 1, true);
	EQUAL(run(1, 50), 49);

	// In decimal, both bytes, and read while it counts
	set(0, 2, BOTH | DECIMAL, 0x1234);
	run(0, 1 + 235);
	EQUAL(pit8253Read(&pit, 0), 0x99);
	EQUAL(pit8253Read(&pit, 0), 0x09);
	EQUAL(run(0, 998 + 1), 998);
}

// The 8255's mode 1: a port that is strobed in, and the lines of port C that go with it
static void ppi(void) {
	enum { A_IN_STROBED = 0xB0, B_IN_STROBED = 0x86, A_OUT_STROBED = 0xA0, STROBES_HIGH = 0xFF };
	struct ArcPpi p;
	memset(&p, 0, sizeof(p));
	arcPpiReset(&p);
	arcPpiWrite(&p, 3, A_IN_STROBED | B_IN_STROBED);
	EQUAL(arcPpiPins(&p, 2, STROBES_HIGH) & 0x2B, 0);  // nothing has come in, and nobody asks
	arcPpiStrobe(&p, 0, 0x5A);
	EQUAL(arcPpiPins(&p, 2, STROBES_HIGH) & 0x28, 0x20);  // IBF, but no INTR: it isn't allowed
	arcPpiWrite(&p, 3, 4 << 1 | 1);
	EQUAL(arcPpiPins(&p, 2, STROBES_HIGH) & 0x28, 0x28);
	arcPpiWrite(&p, 0, 0xFF);  // a program's write to an input changes nothing
	EQUAL(arcPpiTake(&p, 0), 0x5A);
	EQUAL(arcPpiPins(&p, 2, STROBES_HIGH) & 0x28, 0);
	arcPpiWrite(&p, 3, 2 << 1 | 1);
	arcPpiStrobe(&p, 1, 0xC3);
	EQUAL(arcPpiPins(&p, 2, STROBES_HIGH) & 0x03, 0x03);
	EQUAL(arcPpiTake(&p, 1), 0xC3);
	EQUAL(arcPpiPins(&p, 2, STROBES_HIGH) & 0x03, 0);

	// And one that goes out: /OBF is low until it has been taken
	arcPpiReset(&p);
	arcPpiWrite(&p, 3, A_OUT_STROBED);
	arcPpiWrite(&p, 3, 6 << 1 | 1);
	arcPpiWrite(&p, 0, 0x99);
	EQUAL(arcPpiPins(&p, 0, 0xFF), 0x99);
	EQUAL(arcPpiPins(&p, 2, STROBES_HIGH) & 0x88, 0);
	arcPpiTaken(&p, 0);
	EQUAL(arcPpiPins(&p, 2, STROBES_HIGH) & 0x88, 0x88);
}

// The S2636's first object: where it is, how large, and its color
static void s2636(void) {
	enum { WIDTH = 256, LINES = 60 };
	static uint8_t dots[LINES][WIDTH];
	static struct S2636Look const look = { 0, 0, 1, WIDTH };
	struct S2636 p;
	memset(&p, 0, sizeof(p));
	s2636Power(&p);
	for (unsigned i = 0; i < 10; i++) {
		s2636Write(&p, (uint8_t) i, 0x81);  // a dot at each side
	}
	s2636Write(&p, 0xC8, 0xAA), s2636Write(&p, 0xC9, 0xAA);  // no digits
	s2636Write(&p, 0x0A, 40), s2636Write(&p, 0x0B, 100), s2636Write(&p, 0x0C, 20), s2636Write(&p, 0x0D, 255);
	unsigned count[2] = { 0, 0 };
	for (unsigned large = 0; large < 2; large++) {
		s2636Write(&p, 0xC0, (uint8_t) large);
		s2636Blank(&p);
		memset(dots, 0, sizeof(dots));
		for (unsigned y = 0; y < LINES; y++) {
			s2636Line(&p, &look, dots[y]);
			for (unsigned x = 0; x < WIDTH; x++) {
				count[large] += (dots[y][x] & S2636_SOLID) != 0;
			}
		}
	}
	EQUAL(count[0], 10 * 2);
	EQUAL(count[1], 20 * 4);
}

// The 8088: a sum, a string moved, an interrupt taken after the instruction that STI delays it by, and what they take
static uint8_t memory[0x400 * 8];
static uint8_t given(void) {
	return 0x20;
}
static void cpu8088(void) {
	static uint8_t const program[] = {
		0xB8, 0x34, 0x12,        // MOV AX,1234
		0x05, 0xFF, 0x00,        // ADD AX,00FF
		0xBC, 0x00, 0x08,        // MOV SP,0800
		0xBE, 0x00, 0x04,        // MOV SI,0400
		0xBF, 0x10, 0x04,        // MOV DI,0410
		0xB9, 0x05, 0x00,        // MOV CX,5
		0xFC, 0xF3, 0xA4,        // CLD, REP MOVSB
		0xFB,                    // STI
		0x90,                    // NOP
		0x90,
		0xF4,                    // HLT
	};
	static uint8_t const service[] = { 0xB3, 0x77, 0xCF };  // MOV BL,77, IRET
	static struct Arc8088Bus bus;
	struct Arc8088 p;
	memset(memory, 0, sizeof(memory)), memset(&bus, 0, sizeof(bus));
	arc8088Map(&bus, 0, sizeof(memory) - 1, memory, memory);
	bus.acknowledge = given;
	arc8088Power(&p);
	EQUAL((p.segment[1] << 4) + p.pc, 0xFFFF0);
	p.segment[1] = 0, p.pc = 0x1000;
	memcpy(memory + 0x1000, program, sizeof(program)), memcpy(memory + 0x1800, service, sizeof(service)), memcpy(memory + 0x400, "arqCA", 5);
	memory[0x20 * 4 + 1] = 0x18;
	int64_t const start = p.clock;
	arc8088Run(&p, &bus, start + 1);
	EQUAL(p.clock - start, 4);
	EQUAL(p.r[0], 0x1234);
	arc8088Run(&p, &bus, start + 5);
	EQUAL(p.clock - start, 8);
	EQUAL(p.r[0], 0x1333);
	for (unsigned i = 0; i < 5; i++) {               // to the REP
		arc8088Run(&p, &bus, p.clock + 1);
	}
	EQUAL(p.clock - start, 8 + 4 * 4 + 2);
	EQUAL(p.pc, 0x1013);
	for (int64_t const from = p.clock; p.pc == 0x1013 && p.clock < from + 200;) {
		arc8088Run(&p, &bus, p.clock + 1);
	}
	EQUAL(p.pc, 0x1015);
	EQUAL(memcmp(memory + 0x410, "arqCA", 5), 0);
	EQUAL(p.r[1], 0);
	EQUAL(p.r[6], 0x405);
	p.irq = 1;
	arc8088Run(&p, &bus, p.clock + 1);               // STI
	EQUAL(p.pc, 0x1016);
	arc8088Run(&p, &bus, p.clock + 1);               // the NOP behind it still runs first
	EQUAL(p.pc, 0x1017);
	arc8088Run(&p, &bus, p.clock + 60);
	EQUAL(p.r[3] & 0xFF, 0x77);
	p.irq = 0;
	arc8088Run(&p, &bus, p.clock + 200);
	EQUAL(p.halted, 1);
	EQUAL(p.r[4], 0x800);
}

// arcDraw beside the same thing dot by dot, with pens of every kind
static uint32_t rolled = 1;
static unsigned roll(unsigned below) {
	rolled = rolled * 1103515245 + 12345;
	return (rolled >> 8) % below;
}
static void tileRows(void) {
	enum { WIDE = 96, HIGH = 48, TILES = 5, ROUNDS = 60000 };
	static uint16_t is[WIDE * HIGH], should[WIDE * HIGH];
	static uint8_t dots[TILES * 32 * 32];
	unsigned apart = 0;
	for (unsigned round = 0; round < ROUNDS; round++) {
		static const uint8_t widths[] = { 4, 8, 12, 16, 32 };
		unsigned const planes = 1 + roll(8), kind = roll(4);
		struct ArcTiles const t = { dots, TILES, widths[roll(5)], widths[roll(5)], roll(5) ? (uint8_t) planes : 0 };
		unsigned const added = roll(6) ? 0 : 0xFF;           // some bits more than the tiles were loaded with
		if (round % 16 == 0) {
			for (unsigned i = 0; i < sizeof(dots); i++) {
				dots[i] = (uint8_t) roll(256);
			}
		}
		static uint8_t used[sizeof(dots)];
		bool const clear = roll(3) == 0;
		for (unsigned i = 0; i < sizeof(dots); i++) {
			used[i] = clear && (i & 8) ? 0 : (uint8_t) (dots[i] & (((1u << planes) - 1) | added));
		}
		struct ArcTiles now = t;
		now.dots = used;
		uint16_t pens[256];
		unsigned const start = roll(3) ? roll(0x4000) : 0xFFFF - roll(300);
		for (unsigned i = 0; i < 256; i++) {
			pens[i] = kind < 2 ? (uint16_t) (start + i) : (uint16_t) (roll(9) ? roll(0x10000) : ARC_CLEAR);
		}
		pens[0] = kind == 1 || roll(4) == 0 ? ARC_CLEAR : pens[0];
		pens[kind == 0 && roll(4) == 0 ? 1 + roll(255) : 0] ^= roll(2);
		for (unsigned i = 0; i < WIDE * HIGH; i++) {
			is[i] = should[i] = (uint16_t) (i * 7);
		}
		struct ArcCanvas c = { is, WIDE, HIGH, (int) roll(20), (int) roll(20), WIDE - (int) roll(20), HIGH - (int) roll(20) };
		int const x = (int) roll(WIDE + 40) - 36, y = (int) roll(HIGH + 40) - 36;
		bool const flipX = roll(2), flipY = roll(2);
		uint32_t const tile = roll(2 * TILES);
		arcDraw(&c, &now, tile, pens, flipX, flipY, x, y);
		for (int j = 0; j < t.height; j++) {
			for (int i = 0; i < t.width; i++) {
				unsigned const dot = used[(tile % TILES) * t.width * t.height + (flipY ? t.height - 1 - j : j) * t.width + (flipX ? t.width - 1 - i : i)];
				if (x + i >= c.left && x + i < c.right && y + j >= c.top && y + j < c.bottom && pens[dot] != ARC_CLEAR) {
					should[(y + j) * WIDE + x + i] = pens[dot];
				}
			}
		}
		apart += memcmp(is, should, sizeof(is)) != 0;
	}
	equal(apart, 0, "tiles drawn otherwise than dot by dot", __LINE__);
}

// Every line of a picture drawn once, whoever draws it, and none after arcStrips has returned
static uint8_t drawnLines[512];
static unsigned outside;
static void drawLines(int top, int bottom) {
	for (int y = top; y < bottom; y++) {
		for (volatile int wait = 0; wait < 40; wait++) {
		}
		drawnLines[y]++;
	}
	outside += top < 0 || bottom > 512 || top >= bottom;
}
static void strips(void) {
	unsigned wrong = 0;
	for (unsigned mode = 0; mode < 3; mode++) {
		arcSetMode((int) mode, true);
		for (unsigned n = 0; n < 6000; n++) {
			int const height = 1 + (int) roll(512);
			memset(drawnLines, 0, sizeof(drawnLines));
			arcStrips(drawLines, height);
			for (int y = 0; y < 512; y++) {
				wrong += drawnLines[y] != (y < height);
			}
			if (n % 1000 == 999) {
				arcStripsStop();
			}
		}
	}
	arcSetMode(ARC_MODE_EXACT, false);
	equal(wrong + outside, 0, "lines not drawn once", __LINE__);
}

int main(void) {
	tileRows();
	strips();
	pit8253();
	ppi();
	s2636();
	cpu8088();
	printf("%d checks, %d failed\n", checks, failures);
	return failures != 0;
}

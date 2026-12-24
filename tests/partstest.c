/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Small chips by themselves, against their data sheets

#include "pit8253.h"

#include <stdio.h>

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

int main(void) {
	pit8253();
	printf("%d checks, %d failed\n", checks, failures);
	return failures != 0;
}

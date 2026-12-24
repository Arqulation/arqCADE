/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Recorded sounds: samplestest folder. A pack of WAV files of our own is read from the folder's "samples", and its sounds play,
// end, loop, wait and are cut as a board asks.

#include "madeset.h"
#include "samples.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int checks, failures;
#define CHECK(what) check((what), #what, __LINE__)
static void check(bool right, const char* what, int line) {
	checks++;
	if (!right) {
		failures++;
		printf("line %d: %s\n", line, what);
	}
}

static uint32_t put(uint8_t* p, uint32_t v, int bytes) {
	for (int i = 0; i < bytes; i++) {
		p[i] = (uint8_t) (v >> 8 * i);
	}
	return (uint32_t) bytes;
}

// 8 bits: 0x80 + i; 16 bits: 1000 * i; an odd chunk stands before the samples
static struct MadeFile wave(const char* name, unsigned rate, unsigned channels, unsigned bits, unsigned count) {
	uint32_t const bytes = count * channels * bits / 8;
	static uint32_t crc = 0x1234;
	uint8_t* const f = calloc(1, 64 + bytes);
	uint32_t at = 0;
	memcpy(f, "RIFF", 4), put(f + 4, 48 + bytes, 4), memcpy(f + 8, "WAVEfmt ", 8), at = 16;
	at += put(f + at, 16, 4), at += put(f + at, 1, 2), at += put(f + at, channels, 2), at += put(f + at, rate, 4);
	at += put(f + at, rate * channels * bits / 8, 4), at += put(f + at, channels * bits / 8, 2), at += put(f + at, bits, 2);
	memcpy(f + at, "LIST", 4), put(f + at + 4, 3, 4), at += 12;
	memcpy(f + at, "data", 4), put(f + at + 4, bytes, 4), at += 8;
	for (uint32_t i = 0; i < count * channels; i++) {
		at += put(f + at, bits == 8 ? 0x80 + i : 1000 * i, (int) bits / 8);
	}
	at += 4;  // (behind the samples, for the checksum)
	madeForge(f, at, ++crc);
	return (struct MadeFile) { crc, at, f, name };
}

static struct ArcStream out;
static struct ArcSamples samples;

static void run(unsigned n) {
	out.count = 0;
	arcSamplesTo(&samples, n, 8000, &out);
}

int main(int argc, char** argv) {
	if (argc != 2) {
		return 2;
	}
	mkdir(argv[1], 0755);
	if (chdir(argv[1])) {
		return 2;
	}
	mkdir("samples", 0755);
	struct MadeFile files[] = { wave("Low.wav", 8000, 1, 8, 5), wave("high.wav", 4000, 1, 16, 4), wave("both.wav", 8000, 2, 16, 2), wave("bad.wav", 8000, 3, 16, 2) };
	struct MadeFiles const made = { files, 4 };
	struct MadeZip zip;
	CHECK(madeZipOpen(&zip, "samples/pack.zip"));
	madeZipAdd(&zip, &made, "", NULL);
	madeZipClose(&zip);

	char problem[256] = "";
	static const char* const names[] = { "low", "high", "both", NULL }, * const more[] = { "low", "bad", "none", NULL };
	arcSamplesLoad("nopack", names, problem, sizeof(problem));
	CHECK(strstr(problem, "nopack.zip"));
	arcSamplesPower(&samples);
	arcSampleStart(&samples, 0, 0, true);
	CHECK(!arcSamplePlaying(&samples, 0));
	arcSamplesLoad("pack", more, problem, sizeof(problem));
	CHECK(!strncmp(problem, "2 of", 4));
	*problem = 0;
	arcSamplesLoad("pack", names, problem, sizeof(problem));
	CHECK(!*problem);

	// one, to its end
	arcSampleStart(&samples, 0, 0, false);
	CHECK(arcSamplePlaying(&samples, 0) && !arcSamplePlaying(&samples, 1));
	run(8);
	CHECK(out.count == 8 && out.left[0] == 0 && out.left[1] == 256 && out.left[4] == 1024 && out.right[4] == 1024 && !out.left[5] && !out.left[7]);
	CHECK(!arcSamplePlaying(&samples, 0));
	// at half the mix's rate, between two samples; the last one goes toward the first
	arcSampleStart(&samples, 3, 1, false);
	run(9);
	CHECK(out.left[0] == 0 && out.left[1] == 500 && out.left[2] == 1000 && out.left[6] == 3000 && out.left[7] == 1500 && !out.left[8]);
	// two channels in one, a loop, half as loud, together with another
	arcSampleStart(&samples, 1, 2, true);
	run(5);
	CHECK(out.left[0] == 500 && out.left[1] == 2500 && out.left[2] == 500 && out.left[3] == 2500);
	arcSampleStart(&samples, 1, 2, true);
	samples.channel[1].volume = 128;
	arcSampleStart(&samples, 2, 0, false);
	run(2);
	CHECK(out.left[0] == 250 && out.left[1] == 1250 + 256);
	// held and gone on with, then a state's copy goes the same way
	samples.channel[2].paused = true;
	run(1);
	CHECK(out.left[0] == 250);
	samples.channel[2].paused = false;
	struct ArcSamples const kept = samples;
	run(3);
	int32_t const first = out.left[0], third = out.left[2];
	samples = kept;
	run(1);
	CHECK(out.left[0] == first && first == 1250 + 512);
	run(2);
	CHECK(out.left[1] == third);
	arcSampleStop(&samples, 1);
	CHECK(!arcSamplePlaying(&samples, 1));
	// a part of a sound, faster than recorded; and one past the end
	arcSamplesPower(&samples);
	arcSamplePart(&samples, 0, 0, 1, 3, false);
	samples.channel[0].rate = 16000;
	run(3);
	CHECK(out.left[0] == 256 && out.left[1] == 768 && !out.left[2]);
	arcSamplePart(&samples, 0, 0, 9, 3, true);
	CHECK(!arcSamplePlaying(&samples, 0));
	// a state from elsewhere, past this pack's sounds
	arcSampleStart(&samples, 0, 0, true);
	samples.channel[0].count = 50;
	run(2);
	CHECK(!out.left[1] && !arcSamplePlaying(&samples, 0));

	arcSamplesFree();
	for (int i = 0; i < made.count; i++) {
		free(files[i].data);
	}
	printf("%d checks, %d failed\n", checks, failures);
	return failures > 0;
}

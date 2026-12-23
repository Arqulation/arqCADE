/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Packs a program of our own as one of the sets, for tests on its board:
//
//   mkset set out.zip [memory=file]...    (maincpu=main.bin gfx=gfx.bin ...; a memory not given is made up)
//
// For a board with a Kabuki, audiocpu's first 32 KB are encrypted for it, with the bytes at 0 and 0x38 taken as
// opcodes and the rest as data: the program there can be no more than jumps out of it. dl-1425=file adds QSound's chip.
//
// For a CPS2, key is any 20 bytes, of which the last 4 come out otherwise. maincpu is encrypted with it from 0x100 to where
// the last of the vectors, at 0xfc, says, and its first two vectors: what the 68000 reads as program.

#include "madeset.h"
#include "capcom/cps2crypt.h"
#include "capcom/kabuki.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
	const char* tag;
	uint8_t* data;
	uint32_t size;
} images[16];
static int imageCount;

static const uint8_t* image(const char* tag, uint32_t* size) {
	for (int i = 0; i < imageCount; i++) {
		if (!strcmp(images[i].tag, tag)) {
			*size = images[i].size;
			return images[i].data;
		}
	}
	return NULL;
}

static void encrypt(const struct KabukiKey* key, uint8_t* program) {
	for (uint32_t at = 0; at < 0x8000; at++) {
		for (unsigned v = 0; v < 256; v++) {
			uint8_t const from = (uint8_t) v;
			uint8_t opcode, data;
			kabukiDecode(key, &from, &opcode, &data, (uint16_t) at, 1);
			if ((at == 0 || at == 0x38 ? opcode : data) == program[at]) {
				program[at] = from;
				break;
			}
		}
	}
}

// The key's file as madeSet will make it
static bool forgeKey(const struct ArcSet* set, uint8_t* key) {
	for (unsigned r = 0; r < set->regions; r++) {
		const struct ArcRegion* const region = &arcRegions[set->firstRegion + r];
		if (!strcmp(arcTags[region->tag], "key") && region->count == 1 && arcRoms[region->first].size == 20) {
			madeForge(key, 20, arcRoms[region->first].crc);
			return true;
		}
	}
	return false;
}

static void encrypt2(const uint8_t key[20], uint8_t* program, uint32_t size) {
	uint32_t const end = (uint32_t) program[0xFC] << 24 | program[0xFD] << 16 | program[0xFE] << 8 | program[0xFF];
	uint32_t const words = (end <= size ? end : size) / 2;
	uint16_t* const from = malloc(words * 4 + 4);
	uint16_t* const to = from + words;
	for (uint32_t i = 0; i < words; i++) {
		from[i] = (uint16_t) (program[2 * i] << 8 | program[2 * i + 1]);
	}
	cps2Encrypt(key, from, to, words);
	for (uint32_t i = 0; i < words; i++) {
		if (i < 4 || i >= 0x80) {
			program[2 * i] = (uint8_t) (to[i] >> 8), program[2 * i + 1] = (uint8_t) to[i];
		}
	}
	free(from);
}

int main(int argc, char** argv) {
	const struct ArcSet* const set = argc > 2 ? arcSetNamed(argv[1]) : NULL;
	if (!set) {
		fputs("mkset set out.zip [memory=file]...\n", stderr);
		return 1;
	}
	for (int i = 3; i < argc && imageCount < 16; i++) {
		char* const equals = strchr(argv[i], '=');
		FILE* const f = equals ? fopen(equals + 1, "rb") : NULL;
		if (!f) {
			fprintf(stderr, "mkset: %s?\n", argv[i]);
			return 1;
		}
		*equals = 0;
		fseek(f, 0, SEEK_END);
		uint32_t const size = (uint32_t) ftell(f);
		rewind(f);
		images[imageCount].tag = argv[i], images[imageCount].size = size;
		images[imageCount].data = malloc(size + 1);
		if (fread(images[imageCount++].data, 1, size, f) != size) {
			return 1;
		}
		fclose(f);
	}
	struct MadeFiles files = { 0 };
	struct MadeZip zip;
	uint32_t size = 0;
	uint8_t* const program = (uint8_t*) image("audiocpu", &size);
	if (program && kabukiKey(set->init) && size >= 0x8000) {
		encrypt(kabukiKey(set->init), program);
	}
	uint8_t* const key = (uint8_t*) image("key", &size);
	if (key && size == 20 && forgeKey(set, key) && image("maincpu", &size)) {
		encrypt2(key, (uint8_t*) image("maincpu", &size), size);
	}
	madeSet(&files, set, image);
	uint8_t* const chip = (uint8_t*) image("dl-1425", &size);
	if (chip) {
		uint8_t* const copy = calloc(1, 0x6000);  // (the DSP's 4,096 words, then what a reader makes of the rest)
		memcpy(copy, chip, size < 0x2000 ? size : 0x2000);
		madeForge(copy, 0x6000, 0xD6CF5EF5);
		files.file = realloc(files.file, sizeof(*files.file) * (size_t) (files.count + 1));
		files.file[files.count++] = (struct MadeFile) { 0xD6CF5EF5, 0x6000, copy, "dl-1425.bin" };
	}
	if (!madeZipOpen(&zip, argv[2])) {
		perror(argv[2]);
		return 1;
	}
	madeZipAdd(&zip, &files, "", NULL);
	madeZipClose(&zip);
	printf("%s: %d files\n", argv[2], files.count);
	madeFree(&files);
	return 0;
}

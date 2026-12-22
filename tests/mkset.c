/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Packs a program of our own as one of the sets, for tests on its board:
//
//   mkset set out.zip [memory=file]...    (maincpu=main.bin gfx=gfx.bin ...; a memory not given is made up)

#include "madeset.h"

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
	madeSet(&files, set, image);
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

/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Made-up sets for tests. A CRC-32 can be given any value by choosing four bytes, so a file of our own can carry
// the checksum that a set's list asks for: sets are found and loaded as real ones are, with nothing of a game's in
// them.

#ifndef ARQCADE_MADESET_H
#define ARQCADE_MADESET_H

#include "sets.h"

#include <stdbool.h>
#include <stdint.h>

struct MadeFile {
	uint32_t crc, size;
	uint8_t* data;
	const char* name;    // in the zip, NULL for its checksum
};
struct MadeFiles {
	struct MadeFile* file;
	int count;
};

// The files of a set (added to those already there, each checksum once). Where image gives a memory's contents
// (by its tag; NULL to have it made up), the files are what puts them there, but for each file's last 4 bytes.
void madeSet(struct MadeFiles* f, const struct ArcSet* set, const uint8_t* (*image)(const char* tag, uint32_t* size));
// The last four of its bytes chosen to give it this checksum
void madeForge(uint8_t* data, uint32_t size, uint32_t crc);
void madeFree(struct MadeFiles* f);
bool madeHas(const struct MadeFiles* f, uint32_t crc);
// Writes them as a zip (stored), each in folder ("" for none), but those that except holds (or NULL)
struct MadeZip {
	void* out;
	uint32_t at;
	uint8_t* directory;
	uint32_t directorySize;
	int count;
};
// A disc image (an uncompressed CHD of one data track) for a CPS3: its files 10 and 30 are each MADE_DISC_FILE bytes long, and
// their bytes madeDiscByte's
enum { MADE_DISC_FILE = 8 * 2048 };
uint8_t madeDiscByte(char file, uint32_t at);
bool madeDisc(const char* path);

bool madeZipOpen(struct MadeZip* z, const char* path);
void madeZipAdd(struct MadeZip* z, const struct MadeFiles* f, const char* folder, const struct MadeFiles* except);
void madeZipClose(struct MadeZip* z);

#endif

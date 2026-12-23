/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "madeset.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t table[256];

static uint32_t forward(uint32_t state, const uint8_t* data, uint32_t size) {
	if (!table[1]) {
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;
			for (int k = 0; k < 8; k++) {
				c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
			}
			table[i] = c;
		}
	}
	for (uint32_t i = 0; i < size; i++) {
		state = state >> 8 ^ table[(state ^ data[i]) & 0xFF];
	}
	return state;
}

// The last four bytes that take the checksum's register from where the rest leaves it to where it has to end:
// each step's table entry is known by its top byte, so the steps can be walked back.
void madeForge(uint8_t* data, uint32_t size, uint32_t crc) {
	uint32_t const from = forward(~0u, data, size - 4);
	uint32_t to = ~crc;
	for (int i = 0; i < 4; i++) {
		uint32_t k = 0;
		while (table[k] >> 24 != to >> 24) {
			k++;
		}
		to = (to ^ table[k]) << 8 | k;
	}
	to ^= from;
	for (int i = 0; i < 4; i++) {
		data[size - 4 + (uint32_t) i] = (uint8_t) (to >> 8 * i);
	}
}

bool madeHas(const struct MadeFiles* f, uint32_t crc) {
	for (int i = 0; i < f->count; i++) {
		if (f->file[i].crc == crc) {
			return true;
		}
	}
	return false;
}

static uint8_t* gather(const struct ArcRegion* region, unsigned first, const uint8_t* image, uint32_t imageSize) {
	const struct ArcRom* const rom = &arcRoms[region->first + first];
	uint8_t* const data = malloc(rom->size < 4 ? 4 : rom->size);
	uint32_t random = rom->crc | 1;
	for (uint32_t i = 0; i < rom->size; i++) {
		random ^= random << 13, random ^= random >> 17, random ^= random << 5;
		data[i] = image ? 0xFF : (uint8_t) random;
	}
	uint32_t at = 0;
	for (unsigned i = first; image && i < region->count; i++) {
		const struct ArcRom* const r = &rom[i - first];
		if ((i > first && r->op == ARC_ROM_LOAD) || r->op == ARC_ROM_RELOAD || r->op == ARC_ROM_FILL || r->op == ARC_ROM_COPY) {
			break;
		}
		for (uint32_t k = 0; r->op != ARC_ROM_IGNORE && k < r->length && at + k < rom->size; k++) {
			uint32_t const flip = r->flags & ARC_ROM_SWAP ? r->group - 1u : 0;
			uint64_t const from = r->offset + (uint64_t) (k / r->group) * (r->group + r->skip) + ((k % r->group) ^ flip);
			data[at + k] = from < imageSize ? image[from] : 0xFF;
		}
		at += r->length;
	}
	madeForge(data, rom->size, rom->crc);
	return data;
}

void madeSet(struct MadeFiles* f, const struct ArcSet* set, const uint8_t* (*image)(const char*, uint32_t*)) {
	for (unsigned r = 0; r < set->regions; r++) {
		const struct ArcRegion* const region = &arcRegions[set->firstRegion + r];
		uint32_t size = 0;
		const uint8_t* const contents = image ? image(arcTags[region->tag], &size) : NULL;
		for (unsigned i = 0; i < region->count; i++) {
			const struct ArcRom* const rom = &arcRoms[region->first + i];
			if (rom->op != ARC_ROM_LOAD || rom->flags & ARC_ROM_NODUMP || madeHas(f, rom->crc)) {
				continue;
			}
			f->file = realloc(f->file, sizeof(*f->file) * (size_t) (f->count + 1));
			f->file[f->count++] = (struct MadeFile) { rom->crc, rom->size, gather(region, i, contents, size), NULL };
		}
	}
}

void madeFree(struct MadeFiles* f) {
	for (int i = 0; i < f->count; i++) {
		free(f->file[i].data);
	}
	free(f->file);
	memset(f, 0, sizeof(*f));
}

static void put(uint8_t** to, uint32_t v, int bytes) {
	for (; bytes--; v >>= 8) {
		*(*to)++ = (uint8_t) v;
	}
}

bool madeZipOpen(struct MadeZip* z, const char* path) {
	memset(z, 0, sizeof(*z));
	z->out = fopen(path, "wb");
	return z->out;
}

void madeZipAdd(struct MadeZip* z, const struct MadeFiles* f, const char* folder, const struct MadeFiles* except) {
	for (int i = 0; i < f->count; i++) {
		const struct MadeFile* const m = &f->file[i];
		if (except && madeHas(except, m->crc)) {
			continue;
		}
		char name[96], plain[16];
		snprintf(plain, sizeof(plain), "%08x.bin", m->crc);
		uint32_t const length = (uint32_t) snprintf(name, sizeof(name), "%s%s%s", folder, *folder ? "/" : "", m->name ? m->name : plain);
		uint8_t local[30], *l = local;
		put(&l, 0x04034B50, 4), put(&l, 10, 2), put(&l, 0, 4), put(&l, 0, 4), put(&l, m->crc, 4), put(&l, m->size, 4), put(&l, m->size, 4);
		put(&l, length, 2), put(&l, 0, 2);
		fwrite(local, 1, sizeof(local), z->out);
		fwrite(name, 1, length, z->out);
		fwrite(m->data, 1, m->size, z->out);
		z->directory = realloc(z->directory, z->directorySize + 46 + length);
		uint8_t* d = z->directory + z->directorySize;
		put(&d, 0x02014B50, 4), put(&d, 10, 2), put(&d, 10, 2), put(&d, 0, 4), put(&d, 0, 4), put(&d, m->crc, 4), put(&d, m->size, 4);
		put(&d, m->size, 4), put(&d, length, 2), put(&d, 0, 4), put(&d, 0, 4), put(&d, 0, 4), put(&d, z->at, 4);
		memcpy(d, name, length);
		z->directorySize += 46 + length;
		z->at += 30 + length + m->size;
		z->count++;
	}
}

void madeZipClose(struct MadeZip* z) {
	uint8_t end[22], *e = end;
	put(&e, 0x06054B50, 4), put(&e, 0, 4), put(&e, (uint32_t) z->count, 2), put(&e, (uint32_t) z->count, 2), put(&e, z->directorySize, 4);
	put(&e, z->at, 4), put(&e, 0, 2);
	fwrite(z->directory, 1, z->directorySize, z->out);
	fwrite(end, 1, sizeof(end), z->out);
	fclose(z->out);
	free(z->directory);
}

uint8_t madeDiscByte(char file, uint32_t at) {
	return (uint8_t) (at * 7 + (at >> 8) * 3 + (uint8_t) file);
}

static void big(uint8_t* to, uint64_t v, int bytes) {
	while (bytes--) {
		to[bytes] = (uint8_t) v, v >>= 8;
	}
}

static void entry(uint8_t** to, const char* name, uint8_t length, uint32_t sector, uint32_t size, uint8_t flags) {
	uint8_t* const e = *to;
	e[0] = (uint8_t) ((33 + length + 1) & ~1);
	for (int i = 0; i < 4; i++) {
		e[2 + i] = e[9 - i] = (uint8_t) (sector >> 8 * i);
		e[10 + i] = e[17 - i] = (uint8_t) (size >> 8 * i);
	}
	e[25] = flags, e[28] = 1, e[31] = 1, e[32] = length;
	memcpy(e + 33, name, length);
	*to += e[0];
}

bool madeDisc(const char* path) {
	enum { UNIT = 2352 + 96, HUNK = UNIT * 8, HUNKS = 6, SECTORS = HUNKS * 8, FILE_SECTORS = MADE_DISC_FILE / 2048, FOLDER = 20, FIRST = 24 };
	uint8_t* const all = calloc(HUNKS + 1, HUNK);
	if (!all) {
		return false;
	}
	memcpy(all, "MComprHD", 8);
	big(all + 8, 124, 4), big(all + 12, 5, 4);
	big(all + 32, (uint64_t) HUNKS * HUNK, 8), big(all + 40, 124, 8), big(all + 48, 256, 8), big(all + 56, HUNK, 4), big(all + 60, UNIT, 4);
	for (int i = 0; i < HUNKS; i++) {
		big(all + 124 + 4 * i, (uint64_t) i + 1, 4);
	}
	char track[128];
	int const length = snprintf(track, sizeof(track), "TRACK:1 TYPE:MODE1_RAW SUBTYPE:NONE FRAMES:%d PREGAP:0 PGTYPE:MODE1 PGSUB:NONE POSTGAP:0", SECTORS) + 1;
	memcpy(all + 256, "CHT2", 4), big(all + 260, 1u << 24 | (uint32_t) length, 4), memcpy(all + 272, track, (size_t) length);
	for (int n = 0; n < SECTORS; n++) {
		uint8_t* const sector = all + HUNK + n * UNIT;
		int const time = n + 150;
		memset(sector + 1, 0xFF, 10);
		sector[12] = (uint8_t) (time / 4500), sector[13] = (uint8_t) (time / 75 % 60 / 10 * 16 + time / 75 % 60 % 10);
		sector[14] = (uint8_t) (time % 75 / 10 * 16 + time % 75 % 10), sector[15] = 1;
		uint8_t* const data = sector + 16;
		uint8_t* to = data;
		if (n == 16) {
			memcpy(data, "\1CD001\1", 7);
			to = data + 156;
			entry(&to, "", 1, FOLDER, 2048, 2);
		} else if (n == 17) {
			memcpy(data, "\377CD001\1", 7);
		} else if (n == FOLDER) {
			entry(&to, "", 1, FOLDER, 2048, 2), entry(&to, "\1", 1, FOLDER, 2048, 2);
			entry(&to, "10;1", 4, FIRST, MADE_DISC_FILE, 0), entry(&to, "30;1", 4, FIRST + FILE_SECTORS, MADE_DISC_FILE, 0);
		} else if (n >= FIRST && n < FIRST + 2 * FILE_SECTORS) {
			bool const second = n >= FIRST + FILE_SECTORS;
			for (uint32_t i = 0; i < 2048; i++) {
				data[i] = madeDiscByte(second ? '3' : '1', (uint32_t) (n - FIRST) % FILE_SECTORS * 2048 + i);
			}
		}
	}
	FILE* const out = fopen(path, "wb");
	bool good = out && fwrite(all, HUNK, HUNKS + 1, out) == HUNKS + 1;
	good = (!out || !fclose(out)) && good;
	free(all);
	return good;
}

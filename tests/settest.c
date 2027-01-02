/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The set tables, and sets loaded however they are packed: made-up ones (madeset.h) as split, merged and non-merged
// zips. settest folder [all [part of] | set…]: the folder is for the zips. With all, every set is packed and run for some
// frames on whatever its made-up program does, which must do no harm (part 0 to of - 1 of them); with names, only these.

#include "arcade.h"
#include "board.h"
#include "capcom/cps3.h"
#include "madeset.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int checks, failures;
#define CHECK(what) check((what), #what, __LINE__)
static bool check(bool right, const char* what, int line) {
	checks++;
	if (!right) {
		failures++;
		printf("line %d: %s\n", line, what);
	}
	return right;
}

static const char* folder;
static char problem[1024];

static const char* at(const char* sub, const char* name) {
	static char paths[8][1024];
	static int next;
	char* const p = paths[next++ & 7];
	snprintf(p, 1024, "%s/%s", folder, sub);
	mkdir(p, 0777);
	snprintf(p, 1024, "%s/%s/%s.zip", folder, sub, name);
	return p;
}

static uint64_t gameHash(void) {
	uint64_t h = 0xCBF29CE484222325;
	for (int m = 0; m < arcGame.memories; m++) {
		for (uint32_t i = 0; i < arcGame.memory[m].size; i++) {
			h = (h ^ arcGame.memory[m].data[i]) * 0x100000001B3;
		}
	}
	return h;
}

static void one(const char* path, const struct MadeFiles* f, const struct MadeFiles* except) {
	struct MadeZip z;
	if (CHECK(madeZipOpen(&z, path))) {
		madeZipAdd(&z, f, "", except);
		madeZipClose(&z);
	}
}

// The chip of QSound's own that every set with it needs, as qsound.zip
static void qsoundZip(const char* sub) {
	struct MadeFiles f = { 0 };
	uint8_t* const data = malloc(0x6000);
	for (int i = 0; i < 0x6000; i++) {
		data[i] = (uint8_t) (i * 7 + (i >> 5));
	}
	f.file = malloc(sizeof(*f.file));
	f.file[f.count++] = (struct MadeFile) { 0xD6CF5EF5, 0x6000, data, "dl-1425.bin" };
	madeForge(data, 0x6000, 0xD6CF5EF5);
	one(at(sub, "qsound"), &f, NULL);
	madeFree(&f);
}

// The chips with a program inside, whose files players bring as MAME's players do: made up too
static void chipZips(const char* where) {
	static const struct { const char* zip; uint32_t crc, size; } chips[] = {
		{ "namco50", 0xA0ACBAF7, 0x800 }, { "namco51", 0xC2F57EF8, 0x400 }, { "namco52", 0x3257D11E, 0x400 }, { "namco53", 0xB326FECB, 0x400 },
		{ "namco54", 0xEE7357E0, 0x400 }, { "namcoc65", 0xA342A97E, 0x2000 }, { "namcoc68", 0xCA64550A, 0x8000 }, { "votrsc01", 0x528D1C57, 0x200 },
		{ "votrsc01a", 0xFC416227, 0x200 }, { "t5182", 0xD354C8FC, 0x2000 }, { "sente6vb", 0x4DD0A525, 0x2000 },
		{ "tms320c31", 0xBDDC2763, 0x4000 },
	};
	for (size_t i = 0; i < sizeof(chips) / sizeof(chips[0]); i++) {
		uint8_t* const data = calloc(1, chips[i].size);
		madeForge(data, chips[i].size, chips[i].crc);
		struct MadeFile file = { chips[i].crc, chips[i].size, data, NULL };
		struct MadeFiles const files = { &file, 1 };
		one(at(where, chips[i].zip), &files, NULL);
		free(data);
	}
}

static void tables(void) {
	for (int i = 0; i < arcSetCount; i++) {
		const struct ArcSet* const s = &arcSets[i];
		// (a clone's parent may have a parent itself, but no further: the set with the board's own program, as PGM's)
		int const board = s->parent >= 0 && s->parent < arcSetCount ? arcSets[s->parent].parent : -1;
		bool good = s->parent < arcSetCount && s->parent != i && board < arcSetCount && (board < 0 || arcSets[board].parent < 0) && s->board < ARC_BOARDS;
		good = good && *s->title && *s->name && arcSetNamed(s->name) == s;
		for (unsigned r = 0; good && r < s->regions; r++) {
			const struct ArcRegion* const region = &arcRegions[s->firstRegion + r];
			for (unsigned k = 0; k < region->count; k++) {
				const struct ArcRom* const rom = &arcRoms[region->first + k];
				uint64_t const end = rom->offset + (uint64_t) (rom->length + rom->group - 1u) / (rom->group ? rom->group : 1) * (rom->group + rom->skip);
				good = good && (rom->op == ARC_ROM_IGNORE || end <= region->size + (uint64_t) rom->skip);
				good = good && (rom->group || rom->op != ARC_ROM_LOAD);
			}
		}
		if (!good) {
			printf("set %s:\n", s->name);
		}
		CHECK(good);
	}
}

// A family's parent and a clone of it, in every way
static void family(const char* parentName, const char* cloneName) {
	const struct ArcSet *const parent = arcSetNamed(parentName), *const clone = arcSetNamed(cloneName);
	if (!CHECK(parent && clone && clone->parent == parent - arcSets)) {
		return;
	}
	struct MadeFiles ofParent = { 0 }, ofClone = { 0 };
	madeSet(&ofParent, parent, NULL);
	madeSet(&ofClone, clone, NULL);
	int shared = 0;
	for (int i = 0; i < ofClone.count; i++) {
		shared += madeHas(&ofParent, ofClone.file[i].crc);
	}
	CHECK(shared && shared < ofClone.count);

	// Non-merged: each by itself
	qsoundZip("full"), qsoundZip("split"), qsoundZip("merged"), qsoundZip("flat");
	one(at("full", parentName), &ofParent, NULL);
	one(at("full", cloneName), &ofClone, NULL);
	const struct ArcSet* found[64];
	int n = arcSetsIn(at("full", cloneName), NULL, found, 64);
	CHECK(n == 1 && found[0] == clone);
	CHECK(arcGameLoad(parent, at("full", parentName), NULL, problem, sizeof(problem)) && !*problem);
	uint64_t const parentHash = gameHash();
	CHECK(arcLoad(at("full", cloneName), "", NULL, problem, sizeof(problem)) && arcGame.set == clone && !*problem);
	CHECK(arcGameLoad(clone, at("full", cloneName), NULL, problem, sizeof(problem)));
	uint64_t const cloneHash = gameHash();
	CHECK(parentHash != cloneHash);

	// Split: the clone's zip has only what the parent's hasn't
	one(at("split", cloneName), &ofClone, &ofParent);
	unlink(at("split", parentName));
	CHECK(!arcGameLoad(clone, at("split", cloneName), NULL, problem, sizeof(problem)) && strstr(problem, parentName));
	CHECK(arcGameLoad(clone, at("split", cloneName), at("full", "") /* no folder: its name ends in .zip */, problem, sizeof(problem)) == false);
	char system[1024];
	snprintf(system, sizeof(system), "%s/full", folder);
	CHECK(arcGameLoad(clone, at("split", cloneName), system, problem, sizeof(problem)) && gameHash() == cloneHash);
	one(at("split", parentName), &ofParent, NULL);
	CHECK(arcGameLoad(clone, at("split", cloneName), NULL, problem, sizeof(problem)) && gameHash() == cloneHash);
	n = arcSetsIn(at("split", cloneName), NULL, found, 64);
	CHECK(n == 1 && found[0] == clone);
	n = arcSetsIn(at("split", parentName), NULL, found, 64);
	CHECK(n >= 1 && found[0] == parent);

	// Merged: all in the parent's zip, each clone's in a folder, or all together
	for (int flat = 0; flat < 2; flat++) {
		const char* const path = at(flat ? "flat" : "merged", parentName);
		struct MadeZip z;
		if (CHECK(madeZipOpen(&z, path))) {
			madeZipAdd(&z, &ofParent, "", NULL);
			madeZipAdd(&z, &ofClone, flat ? "" : cloneName, &ofParent);
			madeZipClose(&z);
		}
		n = arcSetsIn(path, NULL, found, 64);
		bool has = false;
		for (int i = 0; i < n; i++) {
			has |= found[i] == clone;
		}
		CHECK(n >= 2 && found[0] == parent && has);
		CHECK(arcGameLoad(clone, path, NULL, problem, sizeof(problem)) && gameHash() == cloneHash);
		CHECK(arcGameLoad(parent, path, NULL, problem, sizeof(problem)) && gameHash() == parentHash);
		CHECK(arcLoad(path, cloneName, NULL, problem, sizeof(problem)) && arcGame.set == clone);
		CHECK(arcLoad(path, "", NULL, problem, sizeof(problem)) && arcGame.set == parent);
		CHECK(!arcLoad(path, "nosuchset", NULL, problem, sizeof(problem)));
	}

	// A zip under another name still says what is in it
	one(at("full", "renamed"), &ofClone, NULL);
	n = arcSetsIn(at("full", "renamed"), NULL, found, 64);
	CHECK(n == 1 && found[0] == clone);
	// So does one with another set's name, be it a stranger's, its parent's or its clone's
	static const char* const others[] = { "1941", "dino", "ffightu" };
	for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
		CHECK(arcSetNamed(others[i]));
		one(at("wrong", others[i]), &ofClone, NULL);
		n = arcSetsIn(at("wrong", others[i]), NULL, found, 64);
		CHECK(n == 1 && found[0] == clone);
	}
	one(at("wrong", cloneName), &ofParent, NULL);
	n = arcSetsIn(at("wrong", cloneName), NULL, found, 64);
	CHECK(n >= 1 && found[0] == parent);
	// A clone's zip with only what its parent's hasn't, under another name: it is found, and its loading finds the parent's or asks for it
	qsoundZip("lone");
	one(at("lone", "renamed"), &ofClone, &ofParent);
	n = arcSetsIn(at("lone", "renamed"), NULL, found, 64);
	CHECK(n == 1 && found[0] == clone);
	CHECK(!arcLoad(at("lone", "renamed"), "", NULL, problem, sizeof(problem)) && strstr(problem, parentName) && strstr(problem, clone->title));
	one(at("lone", parentName), &ofParent, NULL);
	CHECK(arcLoad(at("lone", "renamed"), "", NULL, problem, sizeof(problem)) && arcGame.set == clone && !*problem);
	arcUnload();
	// One of its parent's files changed by somebody, under the listed name: that one is used, not the parent's beside it, and it is said
	for (int i = 0; i < ofClone.count; i++) {
		if (ofClone.file[i].crc != 0xF9A5CE83) {  // (its parent has it too; the lists hold no names, so this one's is written here)
			continue;
		}
		struct MadeFile const before = ofClone.file[i];
		uint8_t* const other = malloc(before.size);
		memcpy(other, before.data, before.size);
		other[0] ^= 0xFF;
		madeForge(other, before.size, 0x13572468);
		ofClone.file[i] = (struct MadeFile) { 0x13572468, before.size, other, "ff36.bin" };
		one(at("lone", "changed"), &ofClone, NULL);
		CHECK(arcLoad(at("lone", "changed"), "", NULL, problem, sizeof(problem)) && arcGame.set == clone && arcGame.renamed == 1 && strstr(problem, "by name"));
		arcUnload();
		ofClone.file[i] = before;
		// The same file with an IPS patch, in a zip of patches beside: three bytes, and five that are the same
		static uint8_t ips[] = { 'P', 'A', 'T', 'C', 'H', 0, 1, 0, 0, 3, 1, 2, 3, 0, 2, 0, 0, 0, 0, 5, 0xAB, 'E', 'O', 'F', 0, 0, 0, 0 };
		madeForge(ips, sizeof(ips), 0x24681357);
		struct MadeFile patch = { 0x24681357, sizeof(ips), ips, "FF36.BIN.ips" };
		struct MadeFiles const patches = { &patch, 1 };
		one(at("lone", "changed"), &ofClone, NULL);
		CHECK(arcLoad(at("lone", "changed"), clone->name, NULL, problem, sizeof(problem)) && !arcGame.patched);
		const struct ArcMemory* memory = arcMemory("maincpu");
		uint32_t const whole = memory->size;
		uint8_t* const plain = malloc(whole);
		memcpy(plain, memory->data, whole);
		arcUnload();
		char beside[64];
		snprintf(beside, sizeof(beside), "%s.patch", clone->name);
		one(at("lone", beside), &patches, NULL);
		CHECK(arcLoad(at("lone", "changed"), clone->name, NULL, problem, sizeof(problem)) && arcGame.patched == 1 && strstr(problem, "1 file patched"));
		memory = arcMemory("maincpu");
		unsigned differ = 0, run = 0;
		for (uint32_t k = 0; k < whole; k++) {
			differ += memory->data[k] != plain[k], run += memory->data[k] != plain[k] && memory->data[k] == 0xAB;
		}
		CHECK(differ >= 5 && differ <= 8 && run >= 4 && run <= 5);
		arcUnload();
		remove(at("lone", beside));
		free(plain);
		free(other);
	}
	// Nothing of any set's: none, but under a set's name that set, which says what is missing
	uint8_t nothing[64] = "nothing";
	struct MadeFile strange = { 0x12345678, sizeof(nothing), nothing, NULL };
	madeForge(nothing, sizeof(nothing), strange.crc);
	struct MadeFiles const only = { &strange, 1 };
	one(at("lone", "nothing"), &only, NULL);
	CHECK(!arcSetsIn(at("lone", "nothing"), NULL, found, 64));
	one(at("lone", cloneName), &only, NULL);
	CHECK(arcSetsIn(at("lone", cloneName), NULL, found, 64) == 1 && found[0] == clone);

	// A file missing: said, by its checksum
	uint32_t const lost = ofParent.file[0].crc;
	char number[16];
	snprintf(number, sizeof(number), "%08x", lost);
	struct MadeFiles without = { ofParent.file + 1, ofParent.count - 1 };
	one(at("full", parentName), &without, NULL);
	CHECK(!arcLoad(at("full", parentName), "", NULL, problem, sizeof(problem)) && strstr(problem, number));
	arcUnload();
	madeFree(&ofParent), madeFree(&ofClone);
}

// A file with the listed name and size but another checksum is taken, and that is said.
static void byName(void) {
	struct MadeFiles f = { 0 };
	madeSet(&f, arcSetNamed("sf2ce"), NULL);
	for (int i = 0; i < f.count; i++) {
		if (f.file[i].crc == 0x0aaa1a3a) {  // (the first of its program's)
			f.file[i].name = "s92e_23b.8f";
			f.file[i].crc = 0x12345678;
			madeForge(f.file[i].data, f.file[i].size, 0x12345678);
		}
	}
	one(at("full", "sf2ce"), &f, NULL);
	bool const loaded = arcLoad(at("full", "sf2ce"), "", NULL, problem, sizeof(problem));
	CHECK(loaded && arcGame.renamed == 1 && strstr(problem, "by name"));
	if (!loaded) {
		puts(problem);
	}
	arcUnload();
	madeFree(&f);
}

// The name of the disc a set needs, NULL for none
static const char* discOf(const struct ArcSet* set) {
	for (unsigned r = 0; r < set->regions; r++) {
		const struct ArcRegion* const region = &arcRegions[set->firstRegion + r];
		if (region->count && arcRoms[region->first].op == ARC_ROM_DISC) {
			return arcStrings[arcRoms[region->first].name];
		}
	}
	return NULL;
}

// What a CPS3's program flash holds of the disc: as the chips have it, so with the CPU's decryption undone
static bool installed(void) {
	for (uint32_t A = 0x06000000; A < 0x06000000 + MADE_DISC_FILE; A += 2) {
		uint32_t const at = A - 0x06000000;
		uint16_t const word = cps3Opcode(A, *(const uint16_t*) (arcSh2Fetch[A >> 16] + A));
		if (word != (madeDiscByte('1', at) << 8 | madeDiscByte('1', at + 1))) {
			return false;
		}
	}
	return true;
}

// Versions of a CPS3 game that share their one ROM file and differ in their disc, and versions that share a disc and
// differ in their ROM file: only those whose zip and disc are both here are offered.
static void discs(void) {
	const struct ArcSet *const first = arcSetNamed("sfiii3"), *const other = arcSetNamed("sfiii3r1"), *const clone = arcSetNamed("sfiii3u");
	if (!CHECK(first && other && clone && !strcmp(discOf(first), discOf(clone)) && strcmp(discOf(first), discOf(other)))) {
		return;
	}
	struct MadeFiles f = { 0 }, ofClone = { 0 };
	madeSet(&f, first, NULL), madeSet(&ofClone, clone, NULL);
	const struct ArcSet* found[64];
	char zip[1024], own[1024], disc[1024], otherDisc[1024];
	snprintf(zip, sizeof(zip), "%s", at("discs", "sfiii3"));
	snprintf(own, sizeof(own), "%s", at("discs", "sfiii3u"));
	snprintf(disc, sizeof(disc), "%s/discs/sfiii3", folder), mkdir(disc, 0777);
	snprintf(otherDisc, sizeof(otherDisc), "%s/discs/sfiii3r1", folder), mkdir(otherDisc, 0777);
	snprintf(disc, sizeof(disc), "%s/discs/sfiii3/%s.chd", folder, discOf(first));
	snprintf(otherDisc, sizeof(otherDisc), "%s/discs/sfiii3r1/%s.chd", folder, discOf(other));
	unlink(own), unlink(disc), unlink(otherDisc);
	one(zip, &f, NULL);

	// No disc: one set, and its loading names what's missing
	CHECK(arcSetsIn(zip, NULL, found, 64) == 1 && found[0] == first);
	CHECK(!arcLoad(zip, "", NULL, problem, sizeof(problem)) && strstr(problem, discOf(first)));
	// Its disc; the other's alone; both
	CHECK(madeDisc(disc) && arcSetsIn(zip, NULL, found, 64) == 1 && found[0] == first);
	CHECK(arcLoad(zip, "", NULL, problem, sizeof(problem)) && arcGame.set == first && installed());
	arcUnload();
	unlink(disc);
	CHECK(madeDisc(otherDisc) && arcSetsIn(zip, NULL, found, 64) == 1 && found[0] == other);
	CHECK(arcLoad(zip, "", NULL, problem, sizeof(problem)) && arcGame.set == other && installed());
	arcUnload();
	CHECK(madeDisc(disc) && arcSetsIn(zip, NULL, found, 64) == 2 && found[0] == first && found[1] == other);

	// The disc itself opened: the versions whose zips are here
	CHECK(arcSetsIn(disc, NULL, found, 64) == 1 && found[0] == first);
	CHECK(arcLoad(disc, "", NULL, problem, sizeof(problem)) && arcGame.set == first && installed());
	arcUnload();
	one(own, &ofClone, NULL);
	int const n = arcSetsIn(disc, NULL, found, 64);
	CHECK(n == 2 && found[0] == first && found[1] == clone);
	CHECK(arcLoad(disc, "sfiii3u", NULL, problem, sizeof(problem)) && arcGame.set == clone && installed());
	arcUnload();
	unlink(zip), unlink(own);
	CHECK(arcSetsIn(disc, NULL, found, 64) == 1 && !arcLoad(disc, "", NULL, problem, sizeof(problem)) && *problem);
	arcUnload();
	unlink(disc), unlink(otherDisc);
	madeFree(&f), madeFree(&ofClone);
}

static bool named(const char* name, char** names, int count) {
	for (int i = 0; i < count; i++) {
		if (!strcmp(name, names[i])) {
			return true;
		}
	}
	return !count;
}

static void every(int part, int of, char** names, int count) {
	qsoundZip("each");
	chipZips("each");
	int ran = 0, refused = 0;
	for (int i = part; i < arcSetCount; i += of) {
		if (!named(arcSets[i].name, names, count)) {
			continue;
		}
		struct MadeFiles f = { 0 };
		madeSet(&f, &arcSets[i], NULL);
		const char* const path = at("each", arcSets[i].name);
		one(path, &f, NULL);
		arcSetMode(i % 3, true);
		// (each part has a disc of its own: they may run at once)
		char image[4096] = "";
		const char* const disc = discOf(&arcSets[i]);
		if (disc) {
			CHECK(!arcLoad(path, "", NULL, problem, sizeof(problem)) && strstr(problem, disc));
			arcUnload();
			snprintf(image, sizeof(image), "%s", path);
			snprintf(strrchr(image, '/'), sizeof(image) - (size_t) (strrchr(image, '/') - image), "/%s.chd", disc);
			CHECK(madeDisc(image));
		}
		if (arcLoad(path, "", NULL, problem, sizeof(problem))) {
			CHECK(arcGame.set == &arcSets[i]);
			const char* unread;
			for (int k = 0; (unread = arcPortUnread(k)); k++) {
				printf("%s: nobody reads %s (%s)\n", arcSets[i].name, unread, arcSets[i].machine);
			}
			CHECK(!disc || arcSets[i].board != ARC_BOARD_CPS3 || installed());
			size_t const size = arcStateSize();
			uint8_t* const state = malloc(size);
			uint64_t hashes[2] = { 0 };
			size_t const lasting = arcSaveSize();  // what a battery keeps, to start from the same again
			uint8_t* const before = malloc(lasting + 1);
			memcpy(before, lasting ? arcSaveData() : before, lasting);
			for (int turn = 0; turn < 2; turn++) {
				for (int k = 0; k < 6; k++) {
					arcRunFrame();
				}
				for (int k = 0; k < arcOutput.width * arcOutput.height; k++) {
					hashes[turn] = hashes[turn] * 31 + arcPicture[k];
				}
				if (!turn) {
					memcpy(lasting ? arcSaveData() : before, before, lasting);
					arcPower();
				}
			}
			if (!CHECK(hashes[0] == hashes[1])) {
				puts(arcSets[i].name);
			}
			arcStateSave(state);
			CHECK(arcStateLoad(state, size));
			arcRunFrame();
			free(state), free(before);
			ran++;
		} else {
			// Known: boards that aren't written yet, a set whose program isn't whole anywhere, and those that need a chip's ROM or a hard disk beside them
			static const char* const reasons[] = { "has no board for this set", "can't run this set yet", "never read out", "needs its own ROM",
				"the program inside the chip", "isn't a hard disk's image" };
			bool right = false;
			for (size_t k = 0; k < sizeof(reasons) / sizeof(reasons[0]); k++) {
				right |= strstr(problem, reasons[k]) != NULL;
			}
			printf("%s: %s%s\n", arcSets[i].name, problem, right ? " (right)" : "");
			refused += !right;
		}
		unlink(path);
		if (disc) {
			unlink(image);
		}
		arcUnload();
		madeFree(&f);
	}
	printf("%d sets ran, %d refused\n", ran, refused);
	CHECK(!refused);
}

// Every set in every packing: each by itself (non-merged), a clone's zip without its parent's files beside the parent's (split), and
// one zip with every version's files, all together or each clone's in a folder (merged). Its memories come out the same, with nothing
// said to be missing. A set whose parent isn't one of ours: with half of its files in that one's zip.
static bool same(const struct ArcSet* set, const char* path, uint64_t hash, const char* how) {
	bool const good = arcGameLoad(set, path, NULL, problem, sizeof(problem)) && !*problem && gameHash() == hash;
	if (!CHECK(good)) {
		printf("%s, %s: %s\n", set->name, how, *problem ? problem : "other contents");
	}
	return good;
}

// A set that others share for its system program: some that have it for a parent are parents themselves
static bool isSystem(int set) {
	for (int i = 0; i < arcSetCount; i++) {
		if (arcSets[i].parent >= 0 && arcSets[arcSets[i].parent].parent == set) {
			return true;
		}
	}
	return false;
}

static void packed(int part, int of) {
	static bool systems[1 << 16];
	for (int i = 0; i < arcSetCount; i++) {
		systems[i] = arcSets[i].parent < 0 && isSystem(i);
	}
	static uint64_t hashes[4096];
	int families = 0, sets = 0, passed = 0;
	for (int r = 0, n = 0; r < arcSetCount; r++) {
		int const system = arcSets[r].parent >= 0 && systems[arcSets[r].parent] ? arcSets[r].parent : -1;
		if ((arcSets[r].parent >= 0 && system < 0) || n++ % of != part) {
			continue;
		}
		static int members[4096];
		int count = 0;
		for (int pass = 0; pass < 2; pass++) {  // the parent first
			for (int i = 0; i < arcSetCount; i++) {
				int up = i;
				while (up != r && arcSets[up].parent >= 0) {
					up = arcSets[up].parent;
				}
				if (up == r && (i == r || !systems[r]) && (i == r) == !pass && !discOf(&arcSets[i])) {
					members[count++] = i;
				}
			}
		}
		families++;
		struct MadeFiles every = { 0 }, shared = { 0 };  // shared: the system's, in its own zip beside the merged ones
		struct MadeZip apart;
		if (system >= 0) {
			madeSet(&shared, &arcSets[system], NULL);
			madeSet(&every, &arcSets[system], NULL);
			one(at("folders", arcSets[system].name), &shared, NULL), one(at("flat", arcSets[system].name), &shared, NULL);
		}
		char folders[1024], flat[1024];           // (at() soon gives its places to others)
		snprintf(folders, sizeof(folders), "%s", at("folders", arcSets[r].name));
		snprintf(flat, sizeof(flat), "%s", at("flat", arcSets[r].name));
		if (!CHECK(madeZipOpen(&apart, folders))) {
			continue;
		}
		for (int k = 0; k < count; k++) {
			const struct ArcSet* const set = &arcSets[members[k]];
			struct MadeFiles own = { 0 }, above = { 0 };
			madeSet(&own, set, NULL);
			for (int up = set->parent; up >= 0; up = arcSets[up].parent) {
				madeSet(&above, &arcSets[up], NULL);
			}
			char whole[1024], split[1024], beside[1024];
			snprintf(whole, sizeof(whole), "%s", at("whole", set->name));
			snprintf(split, sizeof(split), "%s", at("split", set->name));
			one(whole, &own, NULL);
			hashes[k] = arcGameLoad(set, whole, NULL, problem, sizeof(problem)) ? gameHash() : 0;
			passed += !hashes[k];
			if (!hashes[k] && !CHECK(strstr(problem, "never read out"))) {
				printf("%s, by itself: %s\n", set->name, problem);
			}
			if (hashes[k] && set->parent >= 0) {
				one(split, &own, &above);
				for (int up = set->parent; up >= 0; up = arcSets[up].parent) {  // (each with only what its own parent hasn't)
					struct MadeFiles its = { 0 }, over = { 0 };
					madeSet(&its, &arcSets[up], NULL);
					for (int next = arcSets[up].parent; next >= 0; next = arcSets[next].parent) {
						madeSet(&over, &arcSets[next], NULL);
					}
					one(at("split", arcSets[up].name), &its, &over);
					madeFree(&its), madeFree(&over);
				}
				same(set, split, hashes[k], "split");
				unlink(split);
				for (int up = set->parent; up >= 0; up = arcSets[up].parent) {
					unlink(at("split", arcSets[up].name));
				}
			} else if (hashes[k] && *set->lender && own.count > 1) {
				struct MadeFiles const half = { own.file, own.count / 2 };
				one(split, &own, &half);
				snprintf(beside, sizeof(beside), "%s", at("split", set->lender));
				one(beside, &half, NULL);
				same(set, split, hashes[k], "split");
				unlink(split), unlink(beside);
			}
			unlink(whole);
			madeZipAdd(&apart, &own, k ? set->name : "", &every);
			madeSet(&every, set, NULL);
			madeFree(&own), madeFree(&above);
			sets++;
		}
		madeZipClose(&apart);
		if (count > 1) {
			one(flat, &every, &shared);
			static const struct ArcSet* found[128];
			int const offered = arcSetsIn(flat, NULL, found, 128);
			for (int k = 0; k < count; k++) {
				const struct ArcSet* const set = &arcSets[members[k]];
				if (!hashes[k]) {
					continue;
				}
				same(set, folders, hashes[k], "merged, in folders");
				same(set, flat, hashes[k], "merged, together");
				bool is = false;
				for (int i = 0; i < offered; i++) {
					is |= found[i] == set;
				}
				if (!CHECK(is)) {
					printf("%s isn't offered from its merged zip\n", set->name);
				}
			}
			unlink(flat);
		}
		unlink(folders);
		arcGameUnload();
		madeFree(&every), madeFree(&shared);
	}
	printf("%d families, %d sets in every packing, %d of them never read out\n", families, sets, passed);
}

int main(int argc, char** argv) {
	folder = argc > 1 ? argv[1] : "settest";
	mkdir(folder, 0777);
	if (argc > 4 && !strcmp(argv[2], "packed")) {
		packed(atoi(argv[3]), atoi(argv[4]));
	} else if (argc > 2 && strcmp(argv[2], "all")) {
		every(0, 1, argv + 2, argc - 2);
	} else if (argc > 2) {
		every(argc > 4 ? atoi(argv[3]) : 0, argc > 4 ? atoi(argv[4]) : 1, NULL, 0);
	} else {
		tables();
		family("ffight", "ffightj");
		family("dino", "dinoj");
		byName();
		discs();
	}
	printf("%d checks, %d failed\n", checks, failures);
	return failures != 0;
}

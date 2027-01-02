/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// A set found in what the player has, however it was packed. Its files are looked for by checksum, first in
// the file opened, then in the zips of the sets it comes from beside it and in the system folder:
//   split       a clone's zip holds only what differs, and its parent's the rest
//   merged      the parent's zip holds every clone's files too, in folders or not
//   non-merged  each zip holds everything
// None of these is asked about: whatever a zip holds is what is found in it. A disc is a CHD in a folder with its set's name,
// or beside the zip; it can be opened itself, with the zips a folder up or beside it.

#include "archive.h"
#include "sets.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "sets.inc"

struct ArcGame arcGame;

enum { ARCHIVES = 8, CANDIDATES = 128 };
static struct ArcArchive archives[ARCHIVES];
static int archiveCount;
static char gamePath[4096], systemPath[4096];
static bool isRenamed;                 // the game's zip isn't called what its set is

static void folderOf(const char* path, char* folder, size_t size) {
	snprintf(folder, size, "%s", path);
	char* const slash = strrchr(folder, '/');
	if (slash == folder) {
		slash[1] = 0;
	} else if (slash) {
		*slash = 0;
	} else {
		*folder = 0;
	}
}

static void nameOf(const char* path, char* name, size_t size) {
	const char* const slash = strrchr(path, '/');
	snprintf(name, size, "%s", slash ? slash + 1 : path);
	char* const dot = strrchr(name, '.');
	if (dot) {
		*dot = 0;
	}
}

const struct ArcSet* arcSetNamed(const char* name) {
	for (int i = 0; i < arcSetCount; i++) {
		if (!strcasecmp(arcSets[i].name, name)) {
			return &arcSets[i];
		}
	}
	return NULL;
}

static bool lists(const struct ArcSet* set, uint32_t crc, uint32_t size) {
	for (unsigned r = 0; r < set->regions; r++) {
		const struct ArcRegion* const region = &arcRegions[set->firstRegion + r];
		for (unsigned i = 0; i < region->count; i++) {
			const struct ArcRom* const rom = &arcRoms[region->first + i];
			if (rom->op == ARC_ROM_LOAD && rom->crc == crc && rom->size == size) {
				return true;
			}
		}
	}
	return false;
}

// The system programs that several games' boards share are sets of their own, the games' parents, which have clones themselves.
// Nobody packs them with the games: their zip is beside them. The one that a set needs, NULL for none
static const struct ArcSet* systemOf(const struct ArcSet* set) {
	static int systems[16], count = -1;
	if (count < 0) {
		count = 0;
		for (int i = 0; i < arcSetCount; i++) {
			int const above = arcSets[i].parent >= 0 ? arcSets[arcSets[i].parent].parent : -1;
			bool known = above < 0;
			for (int k = 0; k < count && !known; k++) {
				known = systems[k] == above;
			}
			if (!known && count < (int) (sizeof(systems) / sizeof(systems[0]))) {
				systems[count++] = above;
			}
		}
	}
	int const own = (int) (set - arcSets);
	while (set->parent >= 0) {
		set = &arcSets[set->parent];
	}
	for (int k = 0; k < count; k++) {
		if (&arcSets[systems[k]] == set && systems[k] != own) {
			return set;
		}
	}
	return NULL;
}

// The set whose versions it and its clones are
static const struct ArcSet* original(const struct ArcSet* set) {
	const struct ArcSet* const system = systemOf(set);
	while (set->parent >= 0 && &arcSets[set->parent] != system) {
		set = &arcSets[set->parent];
	}
	return set;
}

// Whether every file a set needs is in the archives, by checksum, but for its system's
static bool complete(const struct ArcSet* set, const struct ArcArchive* a, int count) {
	const struct ArcSet* const system = systemOf(set);
	int files = 0;
	for (unsigned r = 0; r < set->regions; r++) {
		const struct ArcRegion* region = &arcRegions[set->firstRegion + r];
		for (unsigned i = 0; !region->optional && i < region->count; i++) {
			const struct ArcRom* rom = &arcRoms[region->first + i];
			if (rom->op != ARC_ROM_LOAD || rom->flags & ARC_ROM_NODUMP) {
				continue;
			}
			bool found = false;
			for (int k = 0; k < count && !found; k++) {
				found = arcArchiveFind(&a[k], rom->crc, rom->size);
			}
			if (!found && !(system && lists(system, rom->crc, rom->size))) {
				return false;
			}
			files += found;
		}
	}
	return files > 0;
}

static const char* discOf(const struct ArcSet* set) {
	for (unsigned r = 0; r < set->regions; r++) {
		const struct ArcRegion* const region = &arcRegions[set->firstRegion + r];
		if (region->count && arcRoms[region->first].op == ARC_ROM_DISC) {
			return arcStrings[arcRoms[region->first].name];
		}
	}
	return NULL;
}

static bool isDisc(const char* path) {
	const char* const dot = strrchr(path, '.');
	return dot && !strcasecmp(dot, ".chd");
}

static bool exists(const char* path) {
	FILE* const f = fopen(path, "rb");
	if (f) {
		fclose(f);
	}
	return f;
}

// A set's disc: in a folder of its own or of a set it comes from, or among the zips
static bool findDisc(const struct ArcSet* set, const char* disc, char* path, size_t size) {
	char folder[4096];
	folderOf(gamePath, folder, sizeof(folder));
	for (int pass = 0; pass < 2; pass++) {
		const char* const in = pass ? systemPath : folder;
		const char* const slash = *in ? "/" : "";
		if (pass && !*in) {
			break;
		}
		for (const struct ArcSet* s = set; s; s = s->parent >= 0 ? &arcSets[s->parent] : NULL) {
			if (snprintf(path, size, "%s%s%s/%s.chd", in, slash, s->name, disc) < (int) size && exists(path)) {
				return true;
			}
		}
		if (snprintf(path, size, "%s%s%s.chd", in, slash, disc) < (int) size && exists(path)) {
			return true;
		}
	}
	*path = 0;
	return false;
}

// Of the files a set needs, or only of its own, which its parent hasn't: how many there are, and how many of them the archive
// holds, by checksum or (byName) also by their listed name and size
struct Held { int all, here; };
static struct Held held(const struct ArcSet* set, const struct ArcArchive* a, bool ownOnly, bool byName) {
	struct Held h = { 0, 0 };
	for (unsigned r = 0; r < set->regions; r++) {
		const struct ArcRegion* const region = &arcRegions[set->firstRegion + r];
		for (unsigned i = 0; !region->optional && i < region->count; i++) {
			const struct ArcRom* const rom = &arcRoms[region->first + i];
			if (rom->op != ARC_ROM_LOAD || rom->flags & ARC_ROM_NODUMP || (ownOnly && set->parent >= 0 && lists(&arcSets[set->parent], rom->crc, rom->size))) {
				continue;
			}
			h.all++;
			h.here += arcArchiveFind(a, rom->crc, rom->size) || (byName && arcArchiveNamed(a, rom->name, rom->size));
		}
	}
	return h;
}

// Whether an archive with a set's name can be that set at all: it holds one of the files that only this set has, if there are any
static bool canBe(const struct ArcSet* set, const struct ArcArchive* a) {
	struct Held const own = held(set, a, true, true);
	return own.here || !own.all;
}

// The set that an archive under a strange name looks like, though not all of it is there: the one that knows the most of its files,
// and of several, the one that lacks the fewest of its own. NULL where most of the archive and most of the set have nothing to do with
// one another. Its loading finds the rest in its parent's zip, or says what is missing.
static const struct ArcSet* likely(const struct ArcArchive* a) {
	const struct ArcSet* best = NULL;
	int most = 0, lacks = 0;
	for (int i = 0; i < arcSetCount; i++) {
		struct Held const h = held(&arcSets[i], a, false, false);
		if (!h.here) {
			continue;
		}
		int known = 0;  // of the archive's files, those not needed too; once each, however often the set loads it
		for (int k = 0; k < a->count; k++) {
			known += lists(&arcSets[i], a->members[k].crc, a->members[k].size);
		}
		if (known < most || (known * 2 < a->count && h.here * 2 < h.all)) {
			continue;
		}
		struct Held const own = held(&arcSets[i], a, true, false);
		if (known > most || own.all - own.here < lacks) {
			best = &arcSets[i], most = known, lacks = own.all - own.here;
		}
	}
	return best;
}

static void openBeside(const char* name) {
	char folder[4096], path[4096 + 512];
	folderOf(gamePath, folder, sizeof(folder));
	if (archiveCount < ARCHIVES && (arcArchiveIn(folder, name, path, sizeof(path)) ||
			(*systemPath && arcArchiveIn(systemPath, name, path, sizeof(path)))) && strcmp(path, gamePath) &&
		arcArchiveOpen(&archives[archiveCount], path)) {
		archiveCount++;
	}
}

static void closeAll(void) {
	while (archiveCount) {
		arcArchiveClose(&archives[--archiveCount]);
	}
}

// The zips of a set whose disc was opened: a folder up from it, or else beside it. gamePath is left so that
// openBeside looks there.
static void openForDisc(const struct ArcSet* set, const char* path) {
	folderOf(path, gamePath, sizeof(gamePath));
	for (int pass = 0; pass < 2 && !archiveCount; pass++) {
		if (pass) {
			snprintf(gamePath, sizeof(gamePath), "%s", path);
		}
		for (const struct ArcSet* s = set; s; s = s->parent >= 0 ? &arcSets[s->parent] : NULL) {
			openBeside(s->name);
		}
	}
}

// Of the sets found, those that can be played: a set and its disc come in files of their own, and either may not be
// here. When none can, the first is left, for its loading to say what's missing.
static int playable(const char* path, const struct ArcSet** found, int count, const struct ArcSet** to, int most) {
	int kept = 0;
	for (int i = 0; i < count && kept < most; i++) {
		const char* const disc = discOf(found[i]);
		bool here = true;
		if (disc && isDisc(path)) {
			openForDisc(found[i], path);
			here = complete(found[i], archives, archiveCount);
			closeAll();
		} else if (disc) {
			char at[4096];
			here = findDisc(found[i], disc, at, sizeof(at));
		}
		if (here) {
			to[kept++] = found[i];
		}
	}
	if (!kept && count && most) {
		to[kept++] = found[0];
	}
	return kept;
}

int arcSetsIn(const char* path, const char* systemFolder, const struct ArcSet** to, int most) {
	const struct ArcSet* found[CANDIDATES];
	closeAll();
	snprintf(gamePath, sizeof(gamePath), "%s", path);
	snprintf(systemPath, sizeof(systemPath), "%s", systemFolder ? systemFolder : "");
	char name[256];
	nameOf(path, name, sizeof(name));
	const struct ArcSet* named = arcSetNamed(name);
	int count = 0;
	if (isDisc(path)) {  // the set its folder is called, then the others with this disc
		char folder[4096], in[256];
		folderOf(path, folder, sizeof(folder));
		nameOf(folder, in, sizeof(in));
		const struct ArcSet* const first = arcSetNamed(in);
		for (int pass = 0; pass < 2; pass++) {
			for (int i = 0; i < arcSetCount && count < CANDIDATES; i++) {
				const char* const disc = discOf(&arcSets[i]);
				if (disc && (&arcSets[i] == first) == !pass && !strcasecmp(disc, name)) {
					found[count++] = &arcSets[i];
				}
			}
		}
		return playable(path, found, count, to, most);
	}
	struct ArcArchive a;
	if (!arcArchiveOpen(&a, path)) {
		if (named) {
			found[count++] = named;
		}
		return playable(path, found, count, to, most);
	}
	// What is in it decides; its name does where several sets have the same files, or for a zip that holds several.
	const struct ArcSet* const called = named;
	if (named && !canBe(named, &a)) {
		named = NULL;
	}
	if (named) {
		found[count++] = named;
	}
	// A clone's own zip is that clone, whatever else it happens to complete.
	if (named && (original(named) != named || *named->lender)) {
		arcArchiveClose(&a);
		return playable(path, found, count, to, most);
	}
	for (int i = 0; i < arcSetCount && count < CANDIDATES; i++) {
		const struct ArcSet* const set = &arcSets[i];
		if (set != named && (!named || original(set) == original(named)) && complete(set, &a, 1)) {
			found[count++] = set;
		}
	}
	// (A zip named after a set but holding only other versions of it offers just those.)
	if (named && count > 1 && !complete(named, &a, 1)) {
		memmove(found, found + 1, sizeof(*found) * (size_t) --count);
	}
	if (!count) {
		const struct ArcSet* const like = likely(&a);
		if (like || called) {
			found[count++] = like ? like : called;
		}
	}
	arcArchiveClose(&a);
	return playable(path, found, count, to, most);
}

void arcGameUnload(void) {
	for (int i = 0; i < arcGame.memories; i++) {
		free(arcGame.memory[i].data);
	}
	memset(&arcGame, 0, sizeof(arcGame));
	closeAll();
}

struct ArcMemory* arcMemory(const char* tag) {
	for (int i = 0; i < arcGame.memories; i++) {
		if (!strcmp(arcTags[arcGame.memory[i].tag], tag)) {
			return &arcGame.memory[i];
		}
	}
	return NULL;
}

// A file by its checksum in any of the archives, or failing that by its name. in: the archive it's in. In a zip that isn't called
// what the set is, a file with the listed name that no list of the set's has is a change somebody made: it goes before the parent's.
static const struct ArcMember* find(uint32_t crc, uint32_t name, uint32_t size, struct ArcArchive** in, bool* byName) {
	if (archiveCount > 1 && isRenamed && !arcArchiveFind(&archives[0], crc, size)) {
		const struct ArcMember* const m = arcArchiveNamed(&archives[0], name, size);
		if (m && !lists(arcGame.set, m->crc, m->size)) {
			*in = &archives[0], *byName = true;
			return m;
		}
	}
	for (int pass = 0; pass < 2; pass++) {
		for (int k = 0; k < archiveCount; k++) {
			const struct ArcMember* const m = pass ? arcArchiveNamed(&archives[k], name, size) : arcArchiveFind(&archives[k], crc, size);
			if (m) {
				*in = &archives[k];
				*byName = pass;
				return m;
			}
		}
	}
	return NULL;
}

static void spread(struct ArcMemory* to, const struct ArcRom* rom, const uint8_t* from) {
	uint32_t const group = rom->group, stride = group + rom->skip, flip = rom->flags & ARC_ROM_SWAP ? group - 1 : 0;
	for (uint32_t i = 0; i < rom->length; i++) {
		uint64_t const at = rom->offset + (uint64_t) (i / group) * stride + ((i % group) ^ flip);
		if (at < to->size) {
			uint8_t* const byte = &to->data[at];
			*byte = rom->flags & ARC_ROM_HIGH ? (uint8_t) ((*byte & 0x0F) | from[i] << 4) : rom->flags & ARC_ROM_LOW ? (uint8_t) ((*byte & 0xF0) | (from[i] & 0x0F)) : rom->flags & ARC_ROM_XOR ? *byte ^ from[i] : from[i];
		}
	}
}

struct Missing {
	int count;
	char list[200];
	bool undumped;  // where the program starts was never dumped
};

static void miss(struct Missing* m, const struct ArcRom* rom) {
	size_t const n = strlen(m->list);
	m->count++;
	if (n + 24 < sizeof(m->list)) {
		snprintf(m->list + n, sizeof(m->list) - n, "%s%08x (%u KB)", n ? ", " : "", rom->crc, rom->size / 1024);
	} else if (n && m->list[n - 1] != '.') {
		snprintf(m->list + n, sizeof(m->list) - n, "...");
	}
}

// A memory filled from its list. False when there's no memory for it.
// An IPS patch for a file of the set: it is called like the file, with .ips behind, and is in one of the zips, or in one of its own beside the game's
// that is called like the set with .patch behind
static uint32_t patchName(uint32_t name) {
	uint32_t crc = ~name;                    // (the lists hold only the names' checksums, which go on from there)
	for (const char* c = ".ips"; *c; c++) {
		crc ^= (uint8_t) *c;
		for (int bit = 0; bit < 8; bit++) {
			crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320 : 0);
		}
	}
	return ~crc;
}

static bool patchOn(uint8_t* file, uint32_t size, const uint8_t* ips, uint32_t length) {
	if (length < 8 || memcmp(ips, "PATCH", 5)) {
		return false;
	}
	for (uint32_t at = 5; at + 5 <= length && memcmp(&ips[at], "EOF", 3);) {
		uint32_t const to = (uint32_t) ips[at] << 16 | ips[at + 1] << 8 | ips[at + 2];
		uint32_t count = (uint32_t) ips[at + 3] << 8 | ips[at + 4];
		bool const run = !count;             // one byte again and again
		at += 5;
		if (at + (run ? 3 : count) > length) {
			return false;
		}
		count = run ? (uint32_t) ips[at] << 8 | ips[at + 1] : count;
		for (uint32_t i = 0; i < count && to + i < size; i++) {
			file[to + i] = ips[at + (run ? 2 : i)];
		}
		at += run ? 3 : count;
	}
	return true;
}

static void patch(const struct ArcRom* rom, uint8_t* file) {
	uint32_t const name = patchName(rom->name);
	for (int k = 0; k < archiveCount; k++) {
		for (int i = 0; i < archives[k].count; i++) {
			const struct ArcMember* const m = &archives[k].members[i];
			uint8_t* const ips = m->name == name ? arcArchiveRead(&archives[k], m) : NULL;
			arcGame.patched += ips && patchOn(file, rom->size, ips, m->size);
			free(ips);
		}
	}
}

static bool fill(const struct ArcRegion* region, struct ArcMemory* to, struct Missing* missing) {
	to->tag = region->tag;
	to->size = region->size;
	size_t const whole = region->size ? region->size : 1;
	to->data = region->fill ? malloc(whole) : calloc(whole, 1);  // (zeros that no file is read into take up no memory)
	if (!to->data) {
		return false;
	}
	if (region->fill) {
		memset(to->data, region->fill, region->size);
	}
	uint8_t* file = NULL;
	uint32_t size = 0, at = 0;
	for (unsigned i = 0; i < region->count; i++) {
		const struct ArcRom* const rom = &arcRoms[region->first + i];
		if (rom->op == ARC_ROM_FILL) {
			for (uint32_t k = 0; k < rom->length && rom->offset + (uint64_t) k < to->size; k++) {
				to->data[rom->offset + k] = (uint8_t) rom->crc;
			}
			continue;
		}
		if (rom->op == ARC_ROM_COPY) {
			for (int m = 0; m <= arcGame.memories; m++) {  // (the last is this one, as far as it is filled)
				const struct ArcMemory* const from = &arcGame.memory[m];
				const char* const tag = arcTags[from->tag];
				if (arcNameCrc(tag, strlen(tag)) == rom->name && (uint64_t) rom->crc + rom->length <= from->size &&
					(uint64_t) rom->offset + rom->length <= to->size) {
					memmove(to->data + rom->offset, from->data + rom->crc, rom->length);
				}
			}
			continue;
		}
		if (rom->op == ARC_ROM_LOAD) {
			free(file);
			file = NULL;
			size = rom->size, at = 0;
			struct ArcArchive* in = NULL;
			bool byName = false;
			const struct ArcMember* const m = rom->flags & ARC_ROM_NODUMP ? NULL : find(rom->crc, rom->name, rom->size, &in, &byName);
			file = m ? arcArchiveRead(in, m) : NULL;
			if (!file) {
				if (!(rom->flags & ARC_ROM_NODUMP)) {
					miss(missing, rom);
				} else if (!strcmp(arcTags[region->tag], "maincpu") && rom->offset < 2) {
					missing->undumped = true;
				}
				continue;
			}
			arcGame.renamed += byName;
			patch(rom, file);
			arcGame.badDumps += (rom->flags & ARC_ROM_BADDUMP) != 0;
		}
		at = rom->op == ARC_ROM_RELOAD ? 0 : at;
		if (file && rom->op != ARC_ROM_IGNORE && at + (uint64_t) rom->length <= size) {
			spread(to, rom, file + at);
		}
		at += rom->length;
	}
	free(file);
	for (uint32_t i = 0; region->inverted && i < to->size; i++) {
		to->data[i] ^= 0xFF;
	}
	return true;
}

static bool fail(char* problem, size_t size, const char* format, ...) {
	va_list args;
	va_start(args, format);
	vsnprintf(problem, size, format, args);
	va_end(args);
	arcGameUnload();
	return false;
}

bool arcGameLoad(const struct ArcSet* set, const char* path, const char* systemFolder, char* problem, size_t size) {
	arcGameUnload();
	*problem = 0;
	snprintf(gamePath, sizeof(gamePath), "%s", path);
	snprintf(systemPath, sizeof(systemPath), "%s", systemFolder ? systemFolder : "");
	arcGame.set = set;
	arcGame.wiredAs = set;
	for (size_t i = 0; i < sizeof(altered) / sizeof(altered[0]); i++) {
		if (&arcSets[altered[i].set] == set) {
			arcGame.wiredAs = &arcSets[altered[i].like];
		}
	}
	char name[256];
	nameOf(path, name, sizeof(name));
	isRenamed = !isDisc(path) && !arcSetNamed(name);
	if (isDisc(path)) {
		snprintf(arcGame.disc, sizeof(arcGame.disc), "%s", path);
		openForDisc(set, path);
	} else if (arcArchiveOpen(&archives[0], path)) {
		archiveCount = 1;
	} else {
		return fail(problem, size, "the file couldn't be read as a zip or a 7z");
	}
	bool parentThere = (set->parent < 0 && !*set->lender) || (isDisc(path) && archiveCount);
	for (int p = set->parent; p >= 0 && !isDisc(path); p = arcSets[p].parent) {
		int const before = archiveCount;
		openBeside(arcSets[p].name);
		parentThere |= archiveCount > before;
	}
	if (*set->lender && !isDisc(path)) {
		int const before = archiveCount;
		openBeside(set->lender);
		parentThere |= archiveCount > before;
	}
	if (!isDisc(path)) {
		char patches[64];
		snprintf(patches, sizeof(patches), "%s.patch", set->name);
		openBeside(patches);
	}
	struct Missing missing = { 0 }, extra = { 0 };
	for (unsigned r = 0; r < set->regions; r++) {
		const struct ArcRegion* const region = &arcRegions[set->firstRegion + r];
		if (region->optional) {
			continue;
		}
		if (region->count && arcRoms[region->first].op == ARC_ROM_DISC) {
			const char* const disc = arcStrings[arcRoms[region->first].name];
			if (!*arcGame.disc && !findDisc(set, disc, arcGame.disc, sizeof(arcGame.disc))) {
				return fail(problem, size, "the disc of \"%s\" is missing: %s.chd, in a folder called %s beside the zip", set->title, disc, set->name);
			}
			continue;
		}
		if (arcGame.memories == ARC_MEMORIES || !fill(region, &arcGame.memory[arcGame.memories], &missing)) {
			return fail(problem, size, "out of memory");
		}
		arcGame.memories++;
	}
	(void) extra;
	if (missing.undumped) {
		return fail(problem, size, "\"%s\" can't run anywhere yet: the start of its program was never read out of a board", set->title);
	}
	if (missing.count) {
		return fail(problem, size, "%d of the files of \"%s\" %s missing (by checksum: %s)%s%s", missing.count, set->title,
			missing.count == 1 ? "is" : "are", missing.list, parentThere ? "" : "; its parent's zip isn't beside it: ",
			parentThere ? "" : set->parent < 0 ? set->lender : arcSets[set->parent].name);
	}
	if (arcGame.renamed) {
		snprintf(problem, size, "%d file%s found by name, with another checksum than listed", arcGame.renamed, arcGame.renamed == 1 ? "" : "s");
	}
	if (arcGame.patched) {
		size_t const said = strlen(problem);
		snprintf(problem + said, size - said, "%s%d file%s patched", said ? "; " : "", arcGame.patched, arcGame.patched == 1 ? "" : "s");
	}
	return true;
}

uint8_t* arcChipFile(const char* zip, uint32_t crc, uint32_t size) {
	for (int pass = 0; pass < 2; pass++) {
		for (int k = 0; k < archiveCount; k++) {
			const struct ArcMember* const m = arcArchiveFind(&archives[k], crc, size);
			if (m) {
				return arcArchiveRead(&archives[k], m);
			}
		}
		if (!pass) {
			openBeside(zip);
		}
	}
	return NULL;
}

bool arcSoundPack(const char* name, char* path, size_t size) {
	static const char* const others[] = { "", "/arqcade", "/fbneo", "/mame", "/mame2003-plus", "/mame2010", "/mame2003" };
	char folder[4096], in[4096 + 64];
	folderOf(gamePath, folder, sizeof(folder));
	snprintf(in, sizeof(in), "%s/samples", *folder ? folder : ".");
	if (arcArchiveIn(in, name, path, size)) {
		return true;
	}
	for (size_t i = 0; *systemPath && i < sizeof(others) / sizeof(others[0]); i++) {
		snprintf(in, sizeof(in), "%s%s/samples", systemPath, others[i]);
		if (arcArchiveIn(in, name, path, size)) {
			return true;
		}
	}
	return false;
}

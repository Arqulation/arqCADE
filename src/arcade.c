/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What every board shares above it: loading, the frame, save states and settings (src/board.h, src/arcade.h).

#include "archive.h"
#include "board.h"
#include "strips.h"
#include "waits.h"
#include "discrete/discrete.h"
#include "panel.h"
#include "samples.h"
#include "vector.h"

#include <stdio.h>
#include <string.h>

#define ARC_BOARD(name, board, files) extern const struct ArcBoard board;
#include "boards.inc"
#undef ARC_BOARD
#define ARC_BOARD(name, board, files) [ARC_BOARD_##name] = &board,
const struct ArcBoard* const arcBoards[ARC_BOARDS] = {
#include "boards.inc"
};
#undef ARC_BOARD

struct ArcOutput arcOutput;
uint32_t arcPicture[ARC_PICTURE];
bool arcPictureTouched = true;
bool arcPictureSkipped;
struct ArcKept arcKept;
struct ArcWork arcWork;
unsigned arcWorkTurn;
struct ArcWork arcWatched[ARC_WATCHED];
int arcMode = ARC_MODE_FAST;
bool arcWaitsRun;
bool arcThreads = true, arcMameLike, arcEvenRandom;
unsigned arcCpuPercent = 100;
int arcScreens;

static const struct ArcBoard* board;

enum { PARTS = 96 };
static struct {
	void* data;
	size_t size;
	void (*loaded)(void);
} parts[PARTS];
static int partCount;
static bool partsLost;

void arcStatePart(void* data, size_t size, void (*loaded)(void)) {
	if (partCount < PARTS) {
		parts[partCount].data = data;
		parts[partCount].size = size;
		parts[partCount++].loaded = loaded;
	} else {
		partsLost = true;
	}
}

void arcWordsToHost(uint8_t* data, size_t size) {
	for (size_t i = 0; i + 1 < size; i += 2) {
		uint16_t const word = (uint16_t) (data[i] << 8 | data[i + 1]);
		memcpy(data + i, &word, 2);
	}
}

void (*arcMemoriesReady)(void);

static struct Pages {
	uint8_t* const* write;
	uint32_t count;
	unsigned shift;
	void* bus;
	void (*byteAt)(void* bus, uint32_t address, uint8_t* data, bool write);
} tables[8];
static const struct Pages* mainPages;  // the main processor's

// The main memory's address, from the processor's own table of pages, for a board that doesn't give it
static void workFind(void) {
	uintptr_t const data = (uintptr_t) arcWork.data;
	uint32_t found = 0;
	bool any = false;
	mainPages = tables[0].write ? &tables[0] : NULL;
	for (size_t i = 0; data && i < sizeof(tables) / sizeof(tables[0]) && tables[i].write; i++) {
		const struct Pages* const t = &tables[i];
		uintptr_t const given = (uintptr_t) t->write[arcWork.address >> t->shift & (t->count - 1)];
		if (given && given + (arcWork.address & ((1u << t->shift) - 1)) == data) {
			mainPages = t;
			return;
		}
		for (uint32_t page = 0; page < t->count && !any; page++) {
			uintptr_t const at = (uintptr_t) t->write[page];
			if (at && at <= data && data < at + ((uintptr_t) 1 << t->shift)) {
				found = (page << t->shift) + (uint32_t) (data - at);
				mainPages = t;
				any = true;
			}
		}
	}
	if (any) {
		arcWork.address = found;
	}
}

bool arcLoad(const char* path, const char* name, const char* systemFolder, char* problem, size_t size) {
	arcUnload();
	const struct ArcSet* set = NULL;
	if (name && *name) {
		set = arcSetNamed(name);
		if (!set) {
			snprintf(problem, size, "arqCADE doesn't know a set called \"%s\"", name);
			return false;
		}
	} else if (!arcSetsIn(path, systemFolder, &set, 1)) {
		snprintf(problem, size, "neither the file's name nor what is in it is a set that arqCADE knows");
		return false;
	}
	if (!arcGameLoad(set, path, systemFolder, problem, size)) {
		return false;
	}
	board = arcBoards[set->board];
	partCount = 0;
	partsLost = false;
	memset(&arcOutput, 0, sizeof(arcOutput));
	arcOutput.rotate = set->rotate;
	arcPortsLoad(&arcInputs[set->inputs]);
	if (arcMemoriesReady) {
		arcMemoriesReady();
	}
	char why[512] = "";
	if (!board->load(why, sizeof(why))) {
		snprintf(problem, size, "%s", why);
		arcUnload();
		return false;
	}
	if (partsLost) {
		snprintf(problem, size, "the board's state has more than %d parts", PARTS);
		arcUnload();
		return false;
	}
	size_t const n = strlen(problem);
	if (*why) {
		snprintf(problem + n, size - n, "%s%s", n ? "; " : "", why);
	}
	board->mode();
	arcPower();
	workFind();
	return true;
}

void arcUnload(void) {
	if (board) {
		board->unload();
		board = NULL;
	}
	arcKept = (struct ArcKept) { NULL, 0 };
	arcWork = (struct ArcWork) { NULL, 0, 0 };
	arcWorkTurn = 0;
	memset(tables, 0, sizeof(tables));
	mainPages = NULL;
	memset(arcWatched, 0, sizeof(arcWatched));
	partCount = 0;
	arcSamplesFree();
	arcDiscreteFree();
	arcVectorFree();
	arcPanelFree();
	arcStripsStop();
	arcGameUnload();
}

void arcPower(void) {
	if (board) {
		size_t const dots = (size_t) arcOutput.width * (size_t) arcOutput.height, most = ARC_WIDTH_MAX * ARC_HEIGHT_MAX;
		memset(arcPicture, 0, (dots > most ? dots : most) * sizeof(arcPicture[0]));
		arcPictureTouched = true;
		arcCoinLocks(~0u, 0);
		board->power();
	}
}

void arcRunFrame(void) {
	if (board) {
		arcPortsUpdate();
		arcPanelAway();
		board->frame();
	}
}

void arcSetMode(int mode, bool threads) {
	arcMode = mode;
	arcThreads = threads;
	if (mode != ARC_MODE_FAST || !threads) {
		arcStripsStop();
	}
	if (board) {
		board->mode();
	}
}

void arcCpuSpeed(unsigned percent) {
	arcCpuPercent = percent < 25 ? 25 : percent > 400 ? 400 : percent;
}

void arcSetScreens(int which) {
	arcScreens = which;
	if (board) {
		board->mode();
	}
}

static int64_t startTime;

void arcSetTime(int64_t seconds) {
	startTime = seconds;
}

int64_t arcTime(void) {
	return startTime;
}

void arcLikeMame(bool on) {
	arcMameLike = on;
}
void arcSameRandom(bool on) {
	arcEvenRandom = on;
}

// A state: this header, then each part as it is, and what the board keeps.
struct Header {
	char magic[8];
	uint32_t version, set, size, spare;
};
enum { STATE_VERSION = 3 };

static struct Header header(void) {
	struct Header h = { "arqCADE", STATE_VERSION, arcGame.set ? arcNameCrc(arcGame.set->name, strlen(arcGame.set->name)) : 0, (uint32_t) arcStateSize(), 0 };
	return h;
}

size_t arcStateSize(void) {
	size_t size = board ? sizeof(struct Header) + arcKept.size : 0;
	for (int i = 0; i < partCount; i++) {
		size += parts[i].size;
	}
	return size;
}

void arcStateSave(void* data) {
	if (!board) {
		return;
	}
	uint8_t* to = data;
	struct Header const h = header();
	memcpy(to, &h, sizeof(h));
	to += sizeof(h);
	for (int i = 0; i < partCount; to += parts[i++].size) {
		if (parts[i].size) {
			memcpy(to, parts[i].data, parts[i].size);
		}
	}
	if (arcKept.size) {
		memcpy(to, arcKept.data, arcKept.size);
	}
}

void arcCodeChanged(void) {
	for (int i = 0; i < partCount; i++) {
		if (parts[i].loaded) {
			parts[i].loaded();
		}
	}
}

bool arcStateLoad(const void* data, size_t size) {
	struct Header const h = header();
	if (!board || size < arcStateSize() || memcmp(data, &h, sizeof(h))) {
		return false;
	}
	const uint8_t* from = (const uint8_t*) data + sizeof(h);
	for (int i = 0; i < partCount; from += parts[i++].size) {
		if (parts[i].size) {
			memcpy(parts[i].data, from, parts[i].size);
		}
	}
	if (arcKept.size) {
		memcpy(arcKept.data, from, arcKept.size);
	}
	arcCodeChanged();
	return true;
}

int arcStatePlace(size_t at, size_t* inside) {
	at -= at < sizeof(struct Header) ? at : sizeof(struct Header);
	int i = 0;
	for (; i < partCount && at >= parts[i].size; at -= parts[i++].size) {}
	*inside = at;
	return i;
}

uint8_t* arcSaveData(void) {
	return arcKept.data;
}

size_t arcSaveSize(void) {
	return arcKept.size;
}

void arcPagesOf(uint8_t* const* write, unsigned shift, uint32_t pages, void* bus, void (*byteAt)(void* bus, uint32_t address, uint8_t* data, bool write)) {
	for (size_t i = 0; i < sizeof(tables) / sizeof(tables[0]) && tables[i].write != write; i++) {
		if (!tables[i].write) {
			tables[i] = (struct Pages) { write, pages, shift, bus, byteAt };
			return;
		}
	}
}

uint8_t* arcWorkByte(uint32_t address) {
	uint32_t const at = address - arcWork.address;
	if (!arcWork.data) {
		return NULL;
	}
	if (at < arcWork.size) {
		return (at ^ arcWorkTurn) < arcWork.size ? &arcWork.data[at ^ arcWorkTurn] : NULL;
	}
	for (size_t i = 0; i < sizeof(tables) / sizeof(tables[0]) && tables[i].write; i++) {
		const struct Pages* const t = &tables[i];
		const uint8_t* const main = t->write[arcWork.address >> t->shift & (t->count - 1)];
		if (main && main >= arcWork.data && main < arcWork.data + arcWork.size) {
			uint8_t* const page = t->write[address >> t->shift & (t->count - 1)];
			return page ? &page[(address & ((1u << t->shift) - 1)) ^ arcWorkTurn] : NULL;
		}
	}
	return NULL;
}

static bool byteAt(uint32_t address, uint8_t* data, bool write) {
	uint8_t* const at = arcWorkByte(address);
	if (at) {
		*(write ? at : data) = write ? *data : *at;
		return true;
	}
	if (!mainPages || address >> mainPages->shift >= mainPages->count) {
		return false;
	}
	mainPages->byteAt(mainPages->bus, address, data, write);
	return true;
}

bool arcByteRead(uint32_t address, uint8_t* data) {
	return byteAt(address, data, false);
}

bool arcByteWrite(uint32_t address, uint8_t data) {
	return byteAt(address, &data, true);
}

uint8_t* arcWorkRam(size_t* size, uint32_t* address) {
	*size = arcWork.size;
	*address = arcWork.address;
	return arcWork.data;
}

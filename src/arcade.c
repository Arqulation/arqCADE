/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What every board shares above it: loading, the frame, save states and settings (src/board.h, src/arcade.h).

#include "archive.h"
#include "board.h"
#include "capcom/cps1.h"
#include "capcom/cps2.h"
#include "capcom/cps3.h"
#include "sega/s16a.h"
#include "sega/xboard.h"
#include "sega/yboard.h"
#include "sega/hangon.h"
#include "sega/outrun.h"
#include "sega/s18.h"
#include "sega/s24.h"
#include "sega/s32.h"
#include "sega/s16b.h"
#include "taito/b.h"
#include "taito/bublbobl.h"
#include "taito/l.h"
#include "taito/p0.h"
#include "taito/rastan.h"
#include "taito/h.h"
#include "taito/wide.h"
#include "taito/x.h"
#include "taito/z.h"
#include "taito/f2.h"
#include "taito/f3.h"

#include <stdio.h>
#include <string.h>

const struct ArcBoard* const arcBoards[ARC_BOARDS] = { [ARC_BOARD_CPS1] = &cps1Board, [ARC_BOARD_CPS2] = &cps2Board, [ARC_BOARD_CPS3] = &cps3Board,
	[ARC_BOARD_SYS16B] = &s16bBoard, [ARC_BOARD_SYS16A] = &s16aBoard,
	[ARC_BOARD_SYS18] = &s18Board, [ARC_BOARD_OUTRUN] = &outrunBoard, [ARC_BOARD_HANGON] = &hangonBoard,
	[ARC_BOARD_XBOARD] = &xBoard, [ARC_BOARD_YBOARD] = &yBoard, [ARC_BOARD_SYS24] = &s24Board, [ARC_BOARD_SYS32] = &s32Board,
	[ARC_BOARD_TAITOF2] = &f2Board, [ARC_BOARD_TAITOB] = &bBoard, [ARC_BOARD_RASTAN] = &rastanBoard,
	[ARC_BOARD_TAITOZ] = &zBoard, [ARC_BOARD_TAITOWIDE] = &wideBoard, [ARC_BOARD_TAITOH] = &hBoard,
	[ARC_BOARD_TAITOX] = &xBoardTaito, [ARC_BOARD_TAITOL] = &lBoard,
	[ARC_BOARD_TAITOP0] = &p0Board, [ARC_BOARD_BUBLBOBL] = &bublboblBoard, [ARC_BOARD_TAITOF3] = &f3Board };

struct ArcOutput arcOutput;
uint32_t arcPicture[ARC_WIDTH_MAX * ARC_HEIGHT_MAX];
struct ArcKept arcKept;
struct ArcWork arcWork;
struct ArcWork arcWatched[ARC_WATCHED];
int arcMode = ARC_MODE_FAST;
bool arcThreads = true, arcMameLike;
unsigned arcCpuPercent = 100;
int arcScreens;

static const struct ArcBoard* board;

enum { PARTS = 48 };
static struct {
	void* data;
	size_t size;
	void (*loaded)(void);
} parts[PARTS];
static int partCount;

void arcStatePart(void* data, size_t size, void (*loaded)(void)) {
	if (partCount < PARTS) {
		parts[partCount].data = data;
		parts[partCount].size = size;
		parts[partCount++].loaded = loaded;
	}
}

void arcWordsToHost(uint8_t* data, size_t size) {
	for (size_t i = 0; i + 1 < size; i += 2) {
		uint16_t const word = (uint16_t) (data[i] << 8 | data[i + 1]);
		memcpy(data + i, &word, 2);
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
	memset(&arcOutput, 0, sizeof(arcOutput));
	arcOutput.rotate = set->rotate;
	arcPortsLoad(&arcInputs[set->inputs]);
	char why[512] = "";
	if (!board->load(why, sizeof(why))) {
		snprintf(problem, size, "%s", why);
		arcUnload();
		return false;
	}
	size_t const n = strlen(problem);
	if (*why) {
		snprintf(problem + n, size - n, "%s%s", n ? "; " : "", why);
	}
	board->mode();
	arcPower();
	return true;
}

void arcUnload(void) {
	if (board) {
		board->unload();
		board = NULL;
	}
	arcKept = (struct ArcKept) { NULL, 0 };
	arcWork = (struct ArcWork) { NULL, 0, 0 };
	memset(arcWatched, 0, sizeof(arcWatched));
	partCount = 0;
	arcGameUnload();
}

void arcPower(void) {
	if (board) {
		memset(arcPicture, 0, sizeof(arcPicture));
		arcCoinLocks(~0u, 0);
		board->power();
	}
}

void arcRunFrame(void) {
	if (board) {
		arcPortsUpdate();
		board->frame();
	}
}

void arcSetMode(int mode, bool threads) {
	arcMode = mode;
	arcThreads = threads;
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
	for (int i = 0; i < partCount; i++) {
		if (parts[i].loaded) {
			parts[i].loaded();
		}
	}
	return true;
}

uint8_t* arcSaveData(void) {
	return arcKept.data;
}

size_t arcSaveSize(void) {
	return arcKept.size;
}

uint8_t* arcWorkRam(size_t* size, uint32_t* address) {
	*size = arcWork.size;
	*address = arcWork.address;
	return arcWork.data;
}

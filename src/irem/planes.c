/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "planes.h"

bool iremPlanes(struct ArcTiles* to, const char* tag, enum IremPlanes how) {
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from) {
		return false;
	}
	bool const tiles = how == IREM_TILES;
	uint32_t const plane = from->size / 4;
	struct ArcLayout l = { .width = tiles ? 8 : 16, .height = tiles ? 8 : 16, .planes = 4, .count = plane / (tiles ? 8 : 32), .step = tiles ? 64 : 256 };
	for (unsigned i = 0; i < 4; i++) {
		l.plane[i] = (3 - i) * plane * 8;
	}
	for (unsigned i = 0; i < l.width; i++) {
		l.x[i] = how == IREM_BODIES_LINES ? i : how == IREM_BODIES_SWAPPED ? i ^ 8 : i < 8 ? i : 128 + i - 8;
		l.y[i] = i * (how >= IREM_BODIES_LINES ? 16 : 8);
	}
	return arcTilesLoad(to, from, &l);
}

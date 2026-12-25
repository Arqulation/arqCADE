/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// scorestest FOLDER FRAMES SET.zip...: whether each game writes its table of high scores where FOLDER/hiscore.dat says, which shows that the main
// memory's bytes are found at the right places. Then a table with one byte changed has to be back after a new start.

#include "arcade.h"
#include "../libretro/scores.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int until(int frames) {
	for (int i = 0; i < frames; i++) {
		arcRunFrame();
		scoresFrame();
		if (scoresBack) {
			return i;
		}
	}
	return -1;
}

int main(int argc, char** argv) {
	int bad = 0;
	for (int i = 3; i < argc; i++) {
		static char problem[1024];
		if (!arcLoad(argv[i], "", argv[1], problem, sizeof(problem))) {
			printf("%s: not loaded\n", argv[i]);
			continue;
		}
		const char* const name = arcGame.set->name;
		char path[4096];
		snprintf(path, sizeof(path), "./%s.hi", name);
		remove(path);
		arcPower();
		scoresStart(argv[1], ".", name, name);
		int const first = until(atoi(argv[2]));
		scoresStop();
		FILE* f = fopen(path, "rb");
		static uint8_t table[1 << 20], again[1 << 20];
		size_t const size = f ? fread(table, 1, sizeof(table), f) : 0;
		if (f) {
			fclose(f);
		}
		bool same = false;
		if (size) {
			table[size / 2] ^= 1;
			f = fopen(path, "wb");
			fwrite(table, 1, size, f);
			fclose(f);
			arcPower();
			scoresStart(argv[1], ".", name, name);
			until(atoi(argv[2]));
			scoresStop();
			f = fopen(path, "rb");
			same = f && fread(again, 1, sizeof(again), f) == size && !memcmp(table, again, size);
			if (f) {
				fclose(f);
			}
		}
		remove(path);
		printf("%s: %s (%s), frame %d, %zu bytes%s\n", name, first >= 0 ? "table found" : "NOT FOUND", arcGame.set->machine, first, size, same ? ", back after a new start" : "");
		fflush(stdout);
		bad += first < 0 || !same;
		if (first < 0) {
			size_t ram;
			uint32_t at;
			arcWorkRam(&ram, &at);
			printf("%s: its main memory is %zX bytes from %X\n", name, ram, (unsigned) at);
		}
		arcUnload();
	}
	printf("%d of %d not right\n", bad, argc - 3);
	return bad != 0;
}

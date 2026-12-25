/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// skiptest FOLDER FRAMES SET.zip...: whether a frame that isn't drawn (arcPictureSkipped) leaves everything but the picture as a drawn one does: the
// state and the sound of that frame, and the picture, the state and the sound of the next one. Every fifth frame is tried.

#include "arcade.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t hashOf(uint64_t h, const void* data, size_t size) {
	const uint8_t* const at = data;
	for (size_t i = 0; i < size; i++) {
		h = (h ^ at[i]) * 0x100000001B3;
	}
	return h;
}

static uint8_t *from, *after;
static size_t size;

struct Seen {
	uint64_t picture, state, sound;
};

static struct Seen run(bool skip) {
	arcPictureSkipped = skip;
	arcRunFrame();
	arcPictureSkipped = false;
	arcStateSave(after);
	return (struct Seen) { hashOf(1, arcPicture, (size_t) arcOutput.width * (size_t) arcOutput.height * 4), hashOf(1, after, size),
		hashOf(1, arcSound, arcSoundCount * 4) };
}

int main(int argc, char** argv) {
	int bad = 0;
	for (int i = 3; i < argc; i++) {
		static char problem[1024];
		if (!arcLoad(argv[i], "", argv[1], problem, sizeof(problem))) {
			printf("%s: not loaded\n", argv[i]);
			bad++;
			continue;
		}
		arcPower();
		size = arcStateSize();
		from = realloc(from, size), after = realloc(after, size);
		int tried = 0, stateOff = 0, soundOff = 0, nextOff = 0, left = 0;
		for (int f = 0; f < atoi(argv[2]); f++) {
			if (f % 5 != 4) {
				arcRunFrame();
				continue;
			}
			arcStateSave(from);
			struct Seen const a = run(false), b = run(false);
			arcStateLoad(from, size);
			run(false);                                          // (so that the picture there isn't the one that is due)
			run(false);
			run(false);
			uint64_t const stale = hashOf(1, arcPicture, (size_t) arcOutput.width * (size_t) arcOutput.height * 4);
			arcStateLoad(from, size);
			struct Seen const c = run(true), d = run(false);
			tried++, stateOff += a.state != c.state, soundOff += a.sound != c.sound, left += c.picture == stale;
			nextOff += b.picture != d.picture || b.state != d.state || b.sound != d.sound;
			arcStateLoad(from, size);
			arcRunFrame();
		}
		bool const wrong = stateOff || soundOff || nextOff;
		printf("%s (%s): %d tried, %d left undrawn; other states %d, sounds %d, next frames %d: %s\n", arcGame.set->name, arcGame.set->machine, tried, left,
			stateOff, soundOff, nextOff, wrong ? "WRONG" : "right");
		fflush(stdout);
		bad += wrong;
		arcUnload();
	}
	printf("%d of %d not right\n", bad, argc - 3);
	return bad != 0;
}

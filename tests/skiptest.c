/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// skiptest FOLDER FRAMES SET.zip...: whether a frame that isn't drawn (arcPictureSkipped) leaves everything but the picture as a drawn one does: the
// state and the sound of that frame, and the picture, the state and the sound of the next one. Every fifth frame is tried, with a coin, a start
// and buttons at random meanwhile.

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

static uint8_t *from, *after, *kept;
static size_t size;

struct Seen {
	uint64_t picture, state, sound;
};

static void press(int f) {
	static uint32_t held, random = 1;
	random = f ? random * 1664525 + 1013904223 : 1;
	held = !f ? 0 : f % 8 ? held : random >> 8 & (ARC_UP | ARC_DOWN | ARC_LEFT | ARC_RIGHT | ARC_BUTTON1 | ARC_BUTTON1 << 1 | ARC_BUTTON1 << 2);
	memset(&arcInput, 0, sizeof(arcInput));
	int const at = f % 400;
	arcInput.player[0].buttons = at >= 200 && at < 206 ? ARC_COIN : at >= 260 && at < 266 ? ARC_START : f > 260 ? held : 0;
}

// Where in the program each part of a state is (linked with --wrap=arcStatePart)
static struct { const uint8_t* data; size_t size; } parts[256];
static unsigned partCount;
void __real_arcStatePart(void* data, size_t size, void (*loaded)(void));
void __wrap_arcStatePart(void* data, size_t size, void (*loaded)(void));
void __wrap_arcStatePart(void* data, size_t size, void (*loaded)(void)) {
	parts[partCount].data = data, parts[partCount++ % 256].size = size;
	__real_arcStatePart(data, size, loaded);
}
int main(int argc, char** argv);
static const char* placeOf(size_t at) {      // as an address beside main's, and how far into that part
	static char text[80];
	at -= 24;                                // (the header)
	for (unsigned i = 0; i < partCount && i < 256; at -= parts[i++].size) {
		if (at < parts[i].size) {
			snprintf(text, sizeof(text), "part %u at main%+lld, byte %zu", i, (long long) ((intptr_t) parts[i].data - (intptr_t) &main), at);
			return text;
		}
	}
	return "what is kept";
}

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
		partCount = 0;
		if (!arcLoad(argv[i], "", argv[1], problem, sizeof(problem))) {
			printf("%s: not loaded\n", argv[i]);
			bad++;
			continue;
		}
		arcPower();
		size = arcStateSize();
		from = realloc(from, size), after = realloc(after, size), kept = realloc(kept, size);
		int tried = 0, stateOff = 0, soundOff = 0, nextOff = 0, left = 0, keptOff = 0, changes = 0;
		for (int f = 0; f < atoi(argv[2]); f++) {
			press(f);
			if (f % 5 != 4) {
				arcRunFrame();
				continue;
			}
			arcStateSave(from);
			struct Seen const a = run(false), b = run(false);
			arcStateSave(kept);                                  // (of the frame after)
			arcStateLoad(from, size);
			arcStateSave(after);                                 // (loading puts right what no game can have, and nothing else)
			for (size_t at = 0; at < size && changes < 6; at++) {
				if (after[at] != from[at]) {
					printf("%s: frame %d, byte %zu (%s) is %02X when loaded, not %02X\n", arcGame.set->name, f, at, placeOf(at), after[at], from[at]);
					changes++;
				}
			}
			struct Seen const e = run(false), g = run(false);    // the same again from the state, drawn: whether that holds everything
			bool const unkept = e.state != a.state || e.sound != a.sound || e.picture != a.picture || g.state != b.state || g.sound != b.sound || g.picture != b.picture;
			if (unkept && !keptOff++) {
				arcStateSave(after);
				size_t at = 0;
				while (at < size && after[at] == kept[at]) {
					at++;
				}
				printf("%s: frame %d from a state isn't the same: first at byte %zu of %zu; picture %d, sound %d, next picture %d, sound %d\n", arcGame.set->name, f, at, size,
					e.picture != a.picture, e.sound != a.sound, g.picture != b.picture, g.sound != b.sound);
			}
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
		bool const wrong = stateOff || soundOff || nextOff || keptOff || changes;
		printf("%s (%s): %d tried, %d left undrawn; other states %d, sounds %d, next frames %d, from a state %d: %s\n", arcGame.set->name, arcGame.set->machine, tried, left,
			stateOff, soundOff, nextOff, keptOff, wrong ? "WRONG" : "right");
		fflush(stdout);
		bad += wrong;
		arcUnload();
	}
	printf("%d of %d not right\n", bad, argc - 3);
	return bad != 0;
}

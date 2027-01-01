/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// arcrun runs a set without a frontend:
//
//   arcrun [options] game.zip
//
//   -f n            runs n frames (0, the default, only loads the set)
//   -set name       plays this set of those the file holds
//   -system folder  where shared chips' files are, as qsound.zip
//   -list           names the sets the file could be, and stops
//   -info           prints each memory's size and CRC-32, the DIP switches and the buttons
//   -wires          prints where the buttons are wired to (port, bits, player, button) and ends: the comparison with MAME presses them there by it
//   -mode m         exact (the default), balanced, fast (its picture on a thread) or fast1 (Fast on one thread)
//   -clock n        the main processor at n percent of its clock
//   -screens n      of a cabinet with two: 0 both (the default), 1 the left one, 2 the right one
//   -mame           leaves out what MAME's board hasn't (docs/SOURCES.md), to compare with it
//   -time           prints how long the frames took
//   -ppm prefix     writes the last frame to prefix.ppm, or with -shots a,b,c those frames to prefix-FRAME.ppm
//   -raw file       writes every frame as MAME's script does (tools/mameframes.lua), 4 bytes a dot
//   -memory file    writes the 68000's RAM, the graphics RAM and the video chips' registers after every frame
//   -wav file       writes the sound
//   -hashes file    writes each frame's number and its picture's, its sound's and its work RAM's hashes
//   -state n        saves a state after frame n and plays on; at the end loads it, checks that saving it again
//                   gives the same bytes, and plays the same frames again: the pictures and sound must match
//   -statemode m    the mode those frames are played in the second time
//   -dip n=value    sets the nth DIP switch (-info numbers them)
//   -vector n[,w[,g]]  how large a vector monitor's picture is drawn: its lines, the beam's width (1) and its glow (0)
//   -date seconds  what the clock chips start at, counted from 1970 (without it, 0: the same at every run)
//   -kept file      what the board's battery keeps: read from the file before the start, if it is there and of the right size, and written to it at the end
//   -patch m:at=xx  puts bytes into a memory before the board takes it (maincpu:779=3e35), as kit/patches.txt has them
//   -press keys@from-to   holds inputs over frames from-to, counted from 1: up, down, left, right, start, coin,
//                   select, b1 to b10, with a colon and the player after them if not the first (b1:2), service,
//                   service2 to service4 (those that have names), test, turn=n for a dial, lx=n ly=n rx=n ry=n for the sticks (-32768 to 32767), lt=n rt=n for the
//                   triggers, l2 r2 for triggers that are only buttons, gx=n gy=n for where a gun points (-32767 to 32767 over the picture; it stays there), and
//                   key=n for a mahjong panel's key (sets.h), joined by +; reset: the machine starts again before the frame `from`,
//                   with what its battery keeps; dip=NAME/SETTING: a DIP switch by its names, with _ for each space, from the start
//                   whatever the frames say
//
// It prints hashes of the last picture, of all of them and of all the sound, and exits with 1 when a set doesn't load and 2 when a
// state doesn't replay the same.

#include "arcade.h"
#include "board.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct Press {
	long from, to;
	uint32_t buttons[ARC_PLAYERS];
	int16_t turn[ARC_PLAYERS];
	int16_t stick[ARC_PLAYERS][4], trigger[ARC_PLAYERS][2], aim[ARC_PLAYERS][2];
	uint8_t pressed[ARC_PLAYERS];
	bool aimed[ARC_PLAYERS];
	uint32_t keys;
	uint8_t service;
	bool test, reset;
};
enum { PRESSES = 256 };
enum { LAST = 60 };                      // -time: over how many frames in a row the slowest are looked for
static struct Press presses[PRESSES];
static int pressCount;
static const char* switched[16];
static int switchedCount;

static uint64_t hash(uint64_t h, const void* data, size_t size) {
	const uint8_t* const d = data;
	for (size_t i = 0; i < size; i++) {
		h = (h ^ d[i]) * UINT64_C(0x100000001B3);
	}
	return h;
}
#define HASH_START UINT64_C(0xCBF29CE484222325)

static uint64_t pictureHash(void) {
	return hash(HASH_START, arcPicture, (size_t) arcOutput.width * arcOutput.height * 4);
}

static bool parsePress(char* text) {
	static const char* const names[] = { "up", "down", "left", "right", "start", "coin", "select" };
	struct Press* const p = &presses[pressCount];
	char* const at = strchr(text, '@');
	if (pressCount == PRESSES || !at || sscanf(at + 1, "%ld-%ld", &p->from, &p->to) != 2) {
		return false;
	}
	*at = 0;
	for (char* key = strtok(text, "+"); key; key = strtok(NULL, "+")) {
		char* const colon = strchr(key, ':');
		int const player = colon ? atoi(colon + 1) - 1 : 0;
		if (colon) {
			*colon = 0;
		}
		if (player < 0 || player >= ARC_PLAYERS) {
			return false;
		}
		uint32_t bit = key[0] == 'b' && atoi(key + 1) > 0 ? (uint32_t) ARC_BUTTON1 << (atoi(key + 1) - 1) : 0;
		for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
			bit |= strcmp(key, names[i]) ? 0 : 1u << i;
		}
		p->buttons[player] |= bit;
		if (!strncmp(key, "turn=", 5)) {
			p->turn[player] = (int16_t) atoi(key + 5);
		} else if (strchr("lr", key[0]) && key[1] && strchr("xyt", key[1]) && key[2] == '=') {  // lx=, ly=, rx=, ry= (a stick), lt=, rt= (a trigger)
			int16_t const to = (int16_t) atoi(key + 3);
			*(key[1] == 't' ? &p->trigger[player][key[0] == 'r'] : &p->stick[player][2 * (key[0] == 'r') + (key[1] == 'y')]) = to;
		} else if (key[0] == 'g' && key[1] && strchr("xy", key[1]) && key[2] == '=') {
			p->aim[player][key[1] == 'y'] = (int16_t) atoi(key + 3);
			p->aimed[player] = true;
		} else if (!strncmp(key, "key=", 4)) {
			p->keys |= 1u << (atoi(key + 4) & 31);
		} else if (!strncmp(key, "service", 7) && (!key[7] || (key[7] > '1' && key[7] < '1' + ARC_SERVICES && !key[8]))) {
			p->service |= key[7] ? 1u << (key[7] - '1') : 1;
		} else if (!strcmp(key, "test")) {
			p->test = true;
		} else if (!strcmp(key, "l2") || !strcmp(key, "r2")) {
			p->pressed[player] |= key[0] == 'r' ? 2 : 1;
		} else if (!strncmp(key, "dip=", 4) && switchedCount < 16) {
			switched[switchedCount++] = key + 4;
		} else if (!strcmp(key, "reset")) {
			p->reset = true;
		} else if (!bit) {
			return false;
		}
	}
	pressCount++;
	return true;
}

static bool sameName(const char* name, const char* words, size_t length) {
	size_t i = 0;
	while (i < length && words[i] == (name[i] == ' ' ? '_' : name[i])) {
		i++;
	}
	return i == length && !name[i];
}

// NAME/SETTING, on every switch of that name
static void switchByName(const char* words) {
	size_t const name = strcspn(words, "/");
	bool found = false;
	for (int i = 0; i < arcSwitches(); i++) {
		const struct ArcField* const f = arcSwitch(i);
		for (int k = 0; words[name] && sameName(arcStrings[f->name], words, name) && k < f->settings; k++) {
			const struct ArcSetting* const s = &arcSettings[f->first + k];
			if (sameName(arcStrings[s->name], words + name + 1, strlen(words + name + 1))) {
				arcSwitchSet(i, s->value);
				found = true;
			}
		}
	}
	if (!found) {
		printf("no switch %s\n", words);
	}
}

static void play(long frame) {
	memset(&arcInput, 0, sizeof(arcInput));
	for (int i = 0; i < pressCount; i++) {
		const struct Press* const p = &presses[i];
		if (p->reset && frame == p->from) {
			arcPower();
		}
		if (frame >= p->from && frame <= p->to) {
			for (int k = 0; k < ARC_PLAYERS; k++) {
				arcInput.player[k].buttons |= p->buttons[k];
				arcInput.player[k].turn = (int16_t) (arcInput.player[k].turn + p->turn[k]);
				for (int i = 0; i < 4; i++) {
					arcInput.player[k].stick[i / 2][i % 2] = p->stick[k][i] ? p->stick[k][i] : arcInput.player[k].stick[i / 2][i % 2];
				}
				arcInput.player[k].trigger[0] |= p->trigger[k][0], arcInput.player[k].trigger[1] |= p->trigger[k][1];
				arcInput.player[k].pressed |= p->pressed[k];
				if (p->aimed[k]) {
					memcpy(arcInput.player[k].aim, p->aim[k], sizeof(p->aim[k]));
					arcInput.player[k].aimed = true;
				}
			}
			arcInput.keys |= p->keys;
			arcInput.service |= p->service;
			arcInput.test |= p->test;
		}
	}
	arcRunFrame();
}

static void writePicture(const char* path) {
	FILE* const f = fopen(path, "wb");
	if (!f) {
		perror(path);
		return;
	}
	fprintf(f, "P6\n%d %d\n255\n", arcOutput.width, arcOutput.height);
	for (int i = 0; i < arcOutput.width * arcOutput.height; i++) {
		uint8_t const rgb[3] = { (uint8_t) (arcPicture[i] >> 16), (uint8_t) (arcPicture[i] >> 8), (uint8_t) arcPicture[i] };
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
}

static void put(FILE* f, uint32_t v, int bytes) {
	for (; bytes--; v >>= 8) {
		fputc((int) (v & 0xFF), f);
	}
}

static void wavHeader(FILE* f, uint32_t pairs) {
	uint32_t const rate = (uint32_t) (arcOutput.soundRate + 0.5);
	rewind(f);
	fputs("RIFF", f), put(f, 36 + pairs * 4, 4), fputs("WAVEfmt ", f), put(f, 16, 4), put(f, 1, 2), put(f, 2, 2);
	put(f, rate, 4), put(f, rate * 4, 4), put(f, 4, 2), put(f, 16, 2), fputs("data", f), put(f, pairs * 4, 4);
}

static bool listed(const char* list, long frame) {
	for (const char* s = list; s && *s; s = strchr(s, ',') ? strchr(s, ',') + 1 : "") {
		if (atol(s) == frame) {
			return true;
		}
	}
	return false;
}

static void wires(void) {
	const struct ArcInputList* const list = &arcInputs[arcGame.set->inputs];
	for (unsigned i = 0; i < list->count; i++) {
		const struct ArcPort* const port = &arcPorts[list->first + i];
		for (unsigned k = 0; k < port->count; k++) {
			const struct ArcField* const f = &arcFields[port->first + k];
			if (f->kind == ARC_FIELD_BUTTON) {
				printf("%s %x %d b%d\n", arcStrings[port->tag], f->mask, f->player + 1, f->number);
			} else if (f->kind == ARC_FIELD_SERVICE) {
				printf(f->number > 1 ? "%s %x 1 service%d\n" : "%s %x 1 service\n", arcStrings[port->tag], f->mask, f->number);
			}
		}
	}
}

static void info(void) {
	for (int i = 0; i < arcGame.memories; i++) {
		const struct ArcMemory* const m = &arcGame.memory[i];
		uint32_t crc = ~0u;
		for (uint32_t k = 0; k < m->size; k++) {
			crc ^= m->data[k];
			for (int b = 0; b < 8; b++) {
				crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320 : 0);
			}
		}
		printf("memory %-12s %8x bytes, CRC %08x\n", arcTags[m->tag], m->size, ~crc);
	}
	for (int i = 0; i < arcSwitches(); i++) {
		const struct ArcField* const f = arcSwitch(i);
		printf("switch %2d %s:", i, arcStrings[f->name]);
		for (int k = 0; k < f->settings; k++) {
			const struct ArcSetting* const s = &arcSettings[f->first + k];
			printf("%s %s=%x%s", k ? "," : "", arcStrings[s->name], s->value, s->value == arcSwitchValue(i) ? "*" : "");
		}
		putchar('\n');
	}
	for (int p = 0; p < arcPlayers(); p++) {
		printf("player %d:", p + 1);
		for (int b = 1; b <= ARC_BUTTONS; b++) {
			if (arcButtonName(p, b)) {
				printf(" %d%s%s", b, *arcButtonName(p, b) ? " " : "", arcButtonName(p, b));
			}
		}
		putchar('\n');
	}
}

static bool setMode(const char* m) {
	static const char* const names[] = { "exact", "balanced", "fast", "fast1" };
	for (int i = 0; i < 4; i++) {
		if (!strcmp(m, names[i])) {
			arcSetMode(i > 2 ? 2 : i, i == 2);
			return true;
		}
	}
	return false;
}

// Every picture at one size ($KIT_SIZE, as 320x224) if there is one, as MAME's script has them: a board may change its own
static void writeRaw(FILE* f) {
	static const uint32_t black[ARC_WIDTH_MAX];
	int width = arcOutput.width, height = arcOutput.height;
	const char* const size = getenv("KIT_SIZE");
	if (size && (sscanf(size, "%dx%d", &width, &height) != 2 || width < 1 || width > ARC_WIDTH_MAX || height < 1)) {
		width = arcOutput.width, height = arcOutput.height;
	}
	int const there = width < arcOutput.width ? width : arcOutput.width;
	for (int y = 0; y < height; y++) {
		int const have = y < arcOutput.height ? there : 0;
		fwrite(arcPicture + (size_t) (have ? y : 0) * arcOutput.width, 4, (size_t) have, f);
		fwrite(black, 4, (size_t) (width - have), f);
	}
}

static char* patches[64];
static int patchCount;

static void patch(void) {
	for (int i = 0; i < patchCount; i++) {
		char region[32];
		unsigned at, byte;
		int n = 0;
		const struct ArcMemory* m = NULL;
		if (sscanf(patches[i], "%31[^:]:%x=%n", region, &at, &n) != 2 || !n || !(m = arcMemory(region))) {
			fprintf(stderr, "arcrun: no such place: %s\n", patches[i]);
			exit(1);
		}
		for (const char* b = patches[i] + n; sscanf(b, "%2x", &byte) == 1 && at < m->size; b += 2) {
			m->data[at++] = (uint8_t) byte;
		}
	}
}

// What a battery keeps, read from a file (false if it isn't there) or written to it
static bool keptFile(const char* path, bool write) {
	FILE* const f = arcKept.size ? fopen(path, write ? "wb" : "rb") : NULL;
	if (!f) {
		return false;
	}
	bool const good = write ? fwrite(arcKept.data, 1, arcKept.size, f) == arcKept.size : fread(arcKept.data, 1, arcKept.size, f) == arcKept.size;
	return !fclose(f) && good;
}

static int usage(const char* what) {
	fprintf(stderr, "arcrun: %s (tools/arcrun.c lists the options)\n", what);
	return 1;
}

int main(int argc, char** argv) {
	const char *path = NULL, *set = "", *folder = NULL, *ppm = NULL, *shots = NULL, *wav = NULL, *raw = NULL, *hashes = NULL, *memory = NULL, *stateMode = NULL, *battery = NULL;
	const char* mode = "exact";
	long frames = 0, stateAt = 0;
	bool list = false, showInfo = false, showWires = false, timed = false;
	char* dips[32];
	int dipCount = 0;
	for (int i = 1; i < argc; i++) {
		const char* const a = argv[i];
		const char* const next = i + 1 < argc ? argv[i + 1] : "";
		if (*a != '-') {
			path = a;
		} else if (!strcmp(a, "-list")) {
			list = true;
		} else if (!strcmp(a, "-info")) {
			showInfo = true;
		} else if (!strcmp(a, "-wires")) {
			showWires = true;
		} else if (!strcmp(a, "-time")) {
			timed = true;
		} else if (!strcmp(a, "-mame")) {
			arcLikeMame(true);
		} else if (!strcmp(a, "-even")) {
			arcSameRandom(true);
		} else if (!strcmp(a, "-press")) {
			if (!parsePress(argv[++i < argc ? i : argc - 1])) {
				return usage("-press can't be read");
			}
		} else {
			static const char* const names[] = { "-f", "-set", "-system", "-mode", "-clock", "-ppm", "-shots", "-wav", "-hashes", "-state", "-statemode", "-dip", "-raw", "-memory", "-screens", "-patch", "-vector", "-kept", "-date" };
			int k = 0;
			while (k < 19 && strcmp(a, names[k])) {
				k++;
			}
			if (k == 19 || ++i >= argc) {
				return usage(a);
			}
			switch (k) {
			case 0: frames = atol(next); break;
			case 1: set = next; break;
			case 2: folder = next; break;
			case 3: mode = next; break;
			case 4: arcCpuSpeed((unsigned) atoi(next)); break;
			case 18: arcSetTime(atoll(next)); break;
			case 5: ppm = next; break;
			case 6: shots = next; break;
			case 7: wav = next; break;
			case 8: hashes = next; break;
			case 9: stateAt = atol(next); break;
			case 10: stateMode = next; break;
			case 12: raw = next; break;
			case 13: memory = next; break;
			case 14: arcSetScreens(atoi(next)); break;
			case 17: battery = next; break;
			case 16: {
				int lines = 960;
				double width = 1, glow = 0;
				if (sscanf(next, "%d,%lf,%lf", &lines, &width, &glow) < 1) {
					return usage("-vector can't be read");
				}
				arcVectorLook(lines, width, glow);
				break;
			}
			case 15:
				if (patchCount < 64) {
					patches[patchCount++] = argv[i];
				}
				break;
			case 11:
				if (dipCount < 32) {
					dips[dipCount++] = argv[i];
				}
				break;
			}
		}
	}
	if (!path || !setMode(mode)) {
		return usage(path ? "no such mode" : "no game");
	}
	if (list) {
		static const struct ArcSet* found[64];
		int const n = arcSetsIn(path, folder, found, 64);
		for (int i = 0; i < n; i++) {
			printf("%-14s %s\n", found[i]->name, found[i]->title);
		}
		return n ? 0 : 1;
	}
	char problem[1024];
	arcMemoriesReady = patch;
	if (!arcLoad(path, set, folder, problem, sizeof(problem))) {
		fprintf(stderr, "arcrun: %s\n", problem);
		return 1;
	}
	printf("%s: %s, %s %u, on %s%s%s\n", arcGame.set->name, arcGame.set->title, arcGame.set->maker, arcGame.set->year, arcGame.set->machine,
		*problem ? "; " : "", problem);
	for (int i = 0; i < dipCount; i++) {
		const char* const equals = strchr(dips[i], '=');
		if (equals) {
			arcSwitchSet(atoi(dips[i]), (uint32_t) strtoul(equals + 1, NULL, 16));
		}
	}
	for (int i = 0; i < switchedCount; i++) {
		switchByName(switched[i]);
	}
	if (showInfo) {
		info();
	}
	if (showWires) {
		wires();
		return 0;
	}
	if (battery && keptFile(battery, false)) {
		arcPower();
	}
	FILE* const wavFile = wav ? fopen(wav, "wb") : NULL;
	FILE* const hashFile = hashes ? fopen(hashes, "w") : NULL;
	FILE* const rawFile = raw ? fopen(raw, "wb") : NULL;
	FILE* const memoryFile = memory ? fopen(memory, "wb") : NULL;
	if (wavFile) {
		wavHeader(wavFile, 0);
	}
	size_t const stateSize = arcStateSize();
	uint8_t* const state = malloc(stateSize ? stateSize : 1);
	uint8_t* const again = malloc(stateSize ? stateSize : 1);
	uint64_t* const kept = calloc((size_t) frames + 1, 2 * sizeof(uint64_t));
	if (!state || !again || !kept) {
		return usage("out of memory");
	}
	uint64_t sound = HASH_START, pictures = HASH_START;
	uint32_t pairs = 0;
	struct timespec from, to;
	double seconds = 0, last[LAST] = { 0 }, slowest = 0, sum = 0;  // of the frames; and of the slowest second or so
	long slowestFrom = 1;
	for (long f = 1; f <= frames; f++) {
		clock_gettime(CLOCK_MONOTONIC, &from);
		play(f);
		clock_gettime(CLOCK_MONOTONIC, &to);
		double const took = (double) (to.tv_sec - from.tv_sec) + (double) (to.tv_nsec - from.tv_nsec) * 1e-9;
		seconds += took, sum += took - last[f % LAST], last[f % LAST] = took;
		if (f >= LAST && sum > slowest) {
			slowest = sum, slowestFrom = f - LAST + 1;
		}
		pictures = hash(pictures, arcPicture, (size_t) arcOutput.width * arcOutput.height * 4);
		sound = hash(sound, arcSound, arcSoundCount * 4);
		pairs += arcSoundCount;
		if (stateAt || hashFile) {
			kept[2 * f] = pictureHash();
			kept[2 * f + 1] = hash(HASH_START, arcSound, arcSoundCount * 4);
		}
		if (hashFile) {
			size_t size;
			uint32_t address;
			const uint8_t* const ram = arcWorkRam(&size, &address);
			fprintf(hashFile, "%ld %016llx %016llx %016llx\n", f, (unsigned long long) kept[2 * f], (unsigned long long) kept[2 * f + 1],
				(unsigned long long) hash(HASH_START, ram, size));
		}
		if (rawFile) {
			writeRaw(rawFile);
		}
		for (int k = 0; memoryFile && k < ARC_WATCHED; k++) {
			const uint16_t* const word = (const uint16_t*) (const void*) arcWatched[k].data;
			for (size_t i = 0; i < arcWatched[k].size / 2; i++) {
				putc_unlocked(word[i] >> 8, memoryFile), putc_unlocked(word[i] & 0xFF, memoryFile);
			}
		}
		if (wavFile) {
			fwrite(arcSound, 4, arcSoundCount, wavFile);
		}
		if (ppm && (shots ? listed(shots, f) : f == frames)) {
			char name[4096];
			snprintf(name, sizeof(name), shots ? "%s-%ld.ppm" : "%s.ppm", ppm, f);
			writePicture(name);
		}
		if (f == stateAt) {
			arcStateSave(state);
		}
	}
	if (frames) {
		printf("%ld frames, the last %016llx, pictures %016llx, sound %016llx (%u pairs)\n", frames, (unsigned long long) pictureHash(),
			(unsigned long long) pictures, (unsigned long long) sound, pairs);
	}
	if (timed && frames) {
		printf("%.3f s, %.1f frames a second, %.1f times full speed\n", seconds, (double) frames / seconds, (double) frames / seconds / arcOutput.frameRate);
		if (frames >= LAST) {
			printf("the slowest %d frames from %ld on: %.4f ms a frame, %.1f times full speed\n", LAST, slowestFrom, slowest * 1000 / LAST,
				LAST / slowest / arcOutput.frameRate);
		}
	}
	if (wavFile) {
		wavHeader(wavFile, pairs);
		fclose(wavFile);
	}
	if (hashFile) {
		fclose(hashFile);
	}
	if (rawFile) {
		fclose(rawFile);
	}
	if (memoryFile) {
		fclose(memoryFile);
	}
	int result = 0;
	if (battery && !keptFile(battery, true)) {
		result = usage("what the battery keeps can't be written");
	}
	if (stateAt && stateAt <= frames) {
		if (stateMode) {
			setMode(stateMode);
		}
		if (!arcStateLoad(state, stateSize)) {
			puts("the state didn't load");
			return 2;
		}
		arcStateSave(again);
		if (memcmp(state, again, stateSize)) {
			printf("the state saved again isn't the same (part+byte:first/again):");
			int shown = 0;
			for (size_t at = 0; at < stateSize; at++) {
				if (state[at] != again[at] && shown++ < 24) {
					size_t inside;
					int const part = arcStatePlace(at, &inside);
					printf(" %d+%zu:%02x/%02x", part, inside, state[at], again[at]);
				}
			}
			printf(", %d bytes\n", shown);
			result = 2;
		}
		long wrong = 0, first = 0;
		for (long f = stateAt + 1; f <= frames; f++) {
			play(f);
			if (kept[2 * f] != pictureHash() || kept[2 * f + 1] != hash(HASH_START, arcSound, arcSoundCount * 4)) {
				first = wrong++ ? first : f;
			}
		}
		if (wrong) {
			printf("after the state %ld of %ld frames differ, the first %ld\n", wrong, frames - stateAt, first);
			result = 2;
		} else {
			printf("the state replays the same (%zu bytes, %ld frames)\n", stateSize, frames - stateAt);
		}
	}
	free(state), free(again), free(kept);
	arcUnload();
	return result;
}

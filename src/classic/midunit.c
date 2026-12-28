/* Copyright (c) Alex Pasadyn, Zsolt Vasvari, Ernesto Corvi, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's williams/midyunit.cpp, midyunit_v.cpp, midtunit.cpp and midtunit_v.cpp (BSD-3-Clause). */

#include "midunit.h"

#include "../simd.h"

#include <stdio.h>
#include <string.h>

enum { SOUND_RATE = 48000, SHOWN_WIDTH = 640, SHOWN_HEIGHT = 480 };
enum { NOTHING = 0xFFFF };                 // no color: black

struct MidState mid;
uint16_t midVideo[MID_VIDEO], midRam[MID_RAM];
struct Arc34010Bus midBus;
static struct {
	const struct MidMachine* m;
	struct Turns turns;
	struct ArcClock clock;             // of the processor, as the option for its speed has it
	int64_t past;                      // of the frame that is made
} hw;
static uint32_t shown[SHOWN_HEIGHT][SHOWN_WIDTH];  // numbers of colors beside MAME, the colors themselves else
static const struct MidMachine* const machines[] = {
	&midZunit, &midCvsd4Slow, &midCvsd4Fast, &midCvsd6Slow, &midAdpcm6Fast, &midAdpcm6Faster, &midTerm2, &midYawdim, &midYawdim2, &midTunitAdpcm, &midMk2, &midWunit,
	&midWunitMadeUp, &midXunit,
};

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : clock * 100 / arcCpuPercent;
}

int64_t midNow(void) {
	int64_t const at = paced(arc34010Now(&mid.main)) * hw.m->cycle - mid.early;
	return at > 0 ? at : 0;
}

void midStop(void) {
	arc34010Stop(&mid.main);
}

void midBlitClear(void) {
	arc34010Irq(&mid.main, ARC_34010_INT1, false);
	midStop();
}

void midBlit(int64_t dots) {           // 41 nanoseconds each
	mid.blitted = midNow() + (dots > 0 ? dots * 246 / 5 : 0);
	midStop();
}

void midKick(void) {
	mid.dog = midNow() + 3 * MID_SECOND;
}

uint16_t midChance(void) {
	mid.chance = 1664525 * mid.chance + 1013904223;
	return (uint16_t) (mid.chance >> 16);
}

// --- Turns ---

static void run(int64_t until) {
	arc34010Run(&mid.main, &midBus, (until * arcCpuPercent + 99) / 100);
	mid.at = paced(mid.main.clock);
}

static void reset(void) {
	arc34010Reset(&mid.main, &midBus);
	mid.dog = mid.blitted = MID_NEVER;
	hw.m->sound->reset();
	if (hw.m->reset) {
		hw.m->reset();
	}
}

static int64_t next(void) {
	int64_t const times[4] = { hw.m->sound->next(), mid.blitted, mid.dog, hw.m->next ? hw.m->next() : MID_NEVER };
	int64_t next = MID_NEVER;
	for (unsigned i = 0; i < 4; i++) {
		next = times[i] < next ? times[i] : next;
	}
	return next;
}

static void happen(int64_t now) {
	if (mid.blitted <= now) {
		mid.blitted = MID_NEVER;
		mid.blit[hw.m->command] &= 0x7FFF;
		arc34010Irq(&mid.main, ARC_34010_INT1, true);
	}
	if (hw.m->happen) {
		hw.m->happen(now);
	}
	hw.m->sound->happen(now);
	if (mid.dog <= now) {
		reset();
	}
}

static void runTo(int64_t until) {
	turnsRun(&hw.turns, hw.past, until);
	hw.past = until;
}

// --- The picture ---

static uint32_t colorOf(uint32_t number) {
	unsigned const word = number == NOTHING ? 0 : mid.colors[number & (MID_COLORS - 1)];
	uint32_t const r = word >> 10 & 31, g = word >> 5 & 31, b = word & 31;
	return (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
}

static void draw(const struct Arc34010Line* line) {
	enum { MOST = 1024 };
	uint16_t dots[MOST];
	int const y = line->line - mid.screen.top, left = line->left - mid.screen.left, count = line->on ? line->right - line->left : 0;
	if (count > 0 && count <= MOST) {
		hw.m->line(line, dots);
	}
	if (y < 0 || y >= SHOWN_HEIGHT) {
		return;
	}
	uint32_t* const to = shown[y];
	int const from = count > 0 && count <= MOST ? (left < 0 ? 0 : left < SHOWN_WIDTH ? left : SHOWN_WIDTH) : 0;
	int const end = count > 0 && count <= MOST && left + count > from ? (left + count < SHOWN_WIDTH ? left + count : SHOWN_WIDTH) : from;
	if (arcMameLike) {                             // (MAME gives a whole picture the colors that there are at its end)
		for (int x = 0; x < SHOWN_WIDTH; x++) {
			to[x] = x >= from && x < end ? dots[x - left] : NOTHING;
		}
		return;
	}
	memset(to, 0, (size_t) from * sizeof(*to));
	int x = from;
	for (; x + 8 <= end; x += 8) {
		const uint16_t* const eight = dots + (x - left);
		uint16_t words[8];
		for (unsigned i = 0; i < 8; i++) {
			words[i] = mid.colors[eight[i] & (MID_COLORS - 1)];
		}
		dotsColors(to + x, dotsLoad(words) & (Dots) (dotsLoad(eight) != NOTHING));
	}
	for (; x < end; x++) {
		to[x] = colorOf(dots[x - left]);
	}
	memset(to + end, 0, (size_t) (SHOWN_WIDTH - end) * sizeof(*to));
}

static void show(void) {
	int const width = mid.screen.right - mid.screen.left + 1, height = mid.screen.bottom - mid.screen.top + 1;
	arcOutput.width = width < SHOWN_WIDTH ? width : SHOWN_WIDTH, arcOutput.height = height < SHOWN_HEIGHT ? height : SHOWN_HEIGHT;
	int const across = arcOutput.width;
	uint32_t* to = arcPicture;
	for (int y = 0; y < arcOutput.height; y++, to += across) {
		const uint32_t* const from = shown[y];
		if (arcMameLike) {
			for (int x = 0; x < across; x++) {
				to[x] = colorOf(from[x]);
			}
		} else if (hw.m->mirrored) {
			for (int x = 0; x < across; x++) {
				to[x] = from[across - 1 - x];
			}
		} else if (across > 0) {
			memcpy(to, from, (size_t) across * sizeof(*to));
		}
	}
}

// --- The board ---

static void screenSet(struct Arc34010Screen* s) {
	const struct MidMachine* const m = hw.m;
	arc34010ScreenSet(s, (int64_t) m->dots * m->dot, m->dots, m->left, m->right, m->lines, m->top, m->bottom);
}

static void clocksSet(void) {
	hw.clock.hertz = arcCpuPercent, hw.clock.base = (uint64_t) hw.m->cycle * 100, hw.clock.rest = (uint64_t) mid.early * arcCpuPercent;
	mid.soundClock.hertz = SOUND_RATE, mid.soundClock.base = MID_SECOND;
}

static void loaded(void) {
	struct Arc34010Screen usual;
	screenSet(&usual);
	mid.early = mid.early < 0 || mid.early >= hw.m->cycle ? 0 : mid.early;
	mid.blitted = mid.blitted < 0 ? MID_NEVER : mid.blitted, mid.dog = mid.dog < 0 ? MID_NEVER : mid.dog;
	mid.soundClock.rest %= MID_SECOND;
	clocksSet();
	arc34010Loaded(&mid.main, &midBus);
	arc34010ScreenLoaded(&mid.screen, &usual);
	mid.at = paced(mid.main.clock);
	if (hw.m->loaded) {
		hw.m->loaded();
	}
}

static bool load(char* problem, size_t size) {
	hw.m = NULL;
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(machines[i]->name, arcGame.set->machine)) {
			hw.m = machines[i];
		}
	}
	const struct ArcMemory* const program = arcMemory(hw.m ? hw.m->program : "maincpu");
	if (!hw.m || program->size < 0x100000) {
		snprintf(problem, size, hw.m ? "Its program isn't there." : "arqCADE doesn't know this board.");
		hw.m = NULL;
		return false;
	}
	const struct MidMachine* const m = hw.m;
	memset(&midBus, 0, sizeof(midBus));
	midBus.readOther = m->read, midBus.writeOther = m->write, midBus.draw = draw;
	midBus.clock = &hw.clock, midBus.videoTicks = (uint32_t) m->dot * m->clockDots, midBus.dots = m->clockDots;
	arc34010Map(&midBus, 0xFF800000, 0xFFFFFFFF, program->data, NULL);
	arcOutput.width = m->right - m->left, arcOutput.height = m->bottom - m->top;
	arcOutput.frameRate = (double) MID_SECOND / ((double) m->dots * m->dot * m->lines);
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcStatePart(&mid, sizeof(mid), loaded);
	arcStatePart(midVideo, m->video * sizeof(midVideo[0]), NULL);
	arcStatePart(midRam, m->ram * sizeof(midRam[0]), NULL);
	arcWatched[0] = (struct ArcWork) { (uint8_t*) midRam, m->ram * sizeof(midRam[0]), 0 };
	return m->load(problem, size);
}

static void unload(void) {
	if (hw.m && hw.m->unload) {
		hw.m->unload();
	}
	hw.m = NULL;
}

static void power(void) {
	memset(&mid, 0, sizeof(mid));
	memset(midVideo, 0, sizeof(midVideo));
	memset(midRam, 0, sizeof(midRam));
	memset(shown, 0, sizeof(shown));
	mid.chance = 0x9D14ABD7;
	mid.dog = mid.blitted = MID_NEVER;
	mid.late = arcMameLike;
	clocksSet();
	screenSet(&mid.screen);
	if (hw.m->power) {
		hw.m->power();
	}
	arc34010Power(&mid.main, &midBus);
	hw.m->sound->power();
}

static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	hw.turns = (struct Turns) { .cpus = { { run, &mid.at, hw.m->cycle, NULL, (int32_t) mid.early } }, .longest = MID_SECOND / 60, .fine = MID_SECOND / 2000000,
		.fineUntil = hw.m->sound->fineUntil, .next = next, .happen = happen };
	hw.turns.count = 1 + hw.m->sound->cpus(&hw.turns.cpus[1]);
	hw.turns.count += hw.m->cpus ? hw.m->cpus(&hw.turns.cpus[hw.turns.count]) : 0;
	hw.past = 0;
	int64_t const units = arc34010Picture(&mid.main, &midBus, &mid.screen, runTo);
	show();

	int64_t const samples = arcClockFrame(&mid.soundClock, (uint64_t) units);
	unsigned const n = samples < ARC_SOUND_MAX ? (unsigned) samples : ARC_SOUND_MAX;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	hw.m->sound->mix(units, sums, n);
	arcSoundFinish(sums, n);

	int64_t const whole = units + mid.early;
	mid.early = whole % hw.m->cycle;
	arc34010Frame(&mid.main, whole / hw.m->cycle * arcCpuPercent / 100, units);
	mid.at = paced(mid.main.clock);
	mid.blitted -= mid.blitted == MID_NEVER ? 0 : units;
	mid.dog -= mid.dog == MID_NEVER ? 0 : units;
	if (hw.m->frame) {
		hw.m->frame(units);
	}
	hw.m->sound->frame(units);
	mid.late = 0;
}

static void mode(void) {
}

const struct ArcBoard midUnitBoard = { "Midway", load, unload, power, frame, mode };

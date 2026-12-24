/* Copyright (c) Zsolt Vasvari, Aaron Giles, R. Belmont, Jonathan Gevaryahu
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's stern/berzerk.cpp (BSD-3-Clause). */

#include "berzerk.h"
#include "../s14001a.h"
#include "../classic/exidysfx.h"
#include "../konami/small.h"

#include <string.h>

// A Z80 and a picture of one bit a dot, with a color for each four by four of them. What the program writes 2000h higher than the picture goes through
// two 74181s first, which join it, shifted and turned round as it likes, with what is there. The sounds are those of Exidy's circuit, and a chip speaks.
enum { HERTZ = 2500000, DOTS_HERTZ = 5000000, DOTS = 320, LINES = 262, WIDTH = 256, FIRST = 32, SEEN = 224, BLANK = FIRST + SEEN, SOUND_HERTZ = 48000 };
enum { MIDDLE = 128, NMI_EVERY = 32, NMI_AT = 16 };       // lines with interrupts
enum { VECTOR = 0xFC };
enum { MAIN };                                            // the processor
enum { P1, SYSTEM, P2, MONITOR, F3, F2, F6, F5, F4, SW2, P1_DIAL, P2_DIAL };  // ports
enum { IRQ_ON, NMI_ON, HOW, CARRIED, APART, COUNTS, WAYS = COUNTS + 2 };  // small.registers: the last two are the dials' counters and which way they went
enum { REVERSED = 0x08 };                                 // of HOW, in which bits 0 to 2 are places and 4 to 7 the 74181s' function
enum { KEPT = 0, KEPT_SIZE = 0x400, VIDEO = 0x400, VIDEO_SIZE = 0x2000, COLORS = 0x2400, COLORS_SIZE = 0x800, RAM_ALL = 0x2C00 };  // small.ram
enum { SFX, SPEECH };                                     // sound chips
enum { SPEECH_HERTZ = 312500, SPEECH_CLOCKS = 6, LOUDEST = 7 };  // a clock of the chip's takes 9 to 16 of these

static struct {
	struct ExidySfx sfx;
	struct S14001a speech;
	uint8_t divider, gone;                                // of its clock,
	uint8_t volume;
	uint8_t have;                                         // and how much there is of a sample
	int32_t sum;
} sound;
static struct {
	const uint8_t* words;
	bool dials;
} hw;

// --- The sound ---

static void sfxRun(struct ArcStream* to, int64_t clocks) {
	exidySfxTo(&sound.sfx, sound.sfx.at + clocks, to);
	exidySfxFrame(&sound.sfx, sound.sfx.at);
}

static void speechRun(struct ArcStream* to, int64_t clocks) {
	for (; clocks > 0; clocks--) {
		if (++sound.gone >= sound.divider) {
			sound.gone = 0;
			s14001aClock(&sound.speech, hw.words);
		}
		sound.sum += (sound.speech.heard - 7) * S14001A_LEVEL * sound.volume;
		if (++sound.have == SPEECH_CLOCKS) {
			int32_t const level = sound.sum / (SPEECH_CLOCKS * LOUDEST);
			arcStreamAdd(to, level, level);
			sound.have = 0, sound.sum = 0;
		}
	}
}

static void speechWrite(uint8_t data) {
	smallSoundTo(SPEECH);
	if (data >> 6 == 0) {
		s14001aWord(&sound.speech, data & 0x3F);
		s14001aStart(&sound.speech, true);
		s14001aStart(&sound.speech, false);
	} else if (data >> 6 == 1) {
		sound.volume = data >> 3 & 7, sound.divider = (uint8_t) (16 - (data & 7));
	}
}

static void soundWrite(unsigned at, uint8_t data) {
	if (at == 4) {
		speechWrite(data);
	} else {
		smallSoundTo(SFX);
		if (at == 6) {
			exidySfxControl(&sound.sfx, data >> 6, data);
		} else {
			exidySfxWrite(&sound.sfx, at, data);
		}
	}
}

static uint8_t soundRead(unsigned at) {
	if (at == 4) {
		smallSoundTo(SPEECH);
		return sound.speech.busy ? 0 : 0x40;
	} else if (at == 6) {
		return 0;
	}
	smallSoundTo(SFX);
	return exidySfxRead(&sound.sfx, at);
}

static const struct SmallChip chips[] = {
	[SFX] = { .kind = SMALL_S_OWN, .hertz = 3579545 / 2, .clocks = EXIDY_SFX_CLOCKS, .gain = 0.33, .run = sfxRun },
	[SPEECH] = { .kind = SMALL_S_OWN, .hertz = SPEECH_HERTZ, .clocks = SPEECH_CLOCKS, .gain = 0.5, .run = speechRun }, { .kind = SMALL_S_END },
};

// --- What the processor sees ---

static uint8_t turned(uint8_t bits) {
	uint8_t to = 0;
	for (unsigned i = 0; i < 8; i++) {
		to |= (uint8_t) ((bits >> i & 1) << (7 - i));
	}
	return to;
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at < 0x6000 || at > 0x7FFF) {
		return;
	}
	uint8_t* const to = &small.ram[VIDEO + (at & (VIDEO_SIZE - 1))];
	uint8_t const how = small.registers[HOW];
	uint8_t const shifted = (uint8_t) ((small.registers[CARRIED] << 8 | data) >> (how & 7)), a = how & REVERSED ? turned(shifted) : shifted, b = *to;
	small.registers[APART] &= !(a & b);
	// (A 74181's function, for logic, whose output is turned over)
	unsigned const first = ~(a | (how & 0x10 ? b : 0u) | (how & 0x20 ? ~(unsigned) b : 0)), second = ~(a & ((how & 0x40 ? ~(unsigned) b : 0) | (how & 0x80 ? b : 0u)));
	*to = (uint8_t) (first ^ second);
	small.registers[CARRIED] = data & 0x7F;
}

// A 74161 counts the bars that go by, and a flip-flop holds which way they went. (In MAME they go by once more each time that the program looks.)
static void dialMove(unsigned n) {
	int8_t const step = (int8_t) smallPort(P1_DIAL + n);
	small.registers[WAYS + n] = step < 0 ? 0 : step > 0 ? 0x10 : small.registers[WAYS + n];
	small.registers[COUNTS + n] = (uint8_t) ((small.registers[COUNTS + n] + (step < 0 ? -step : step)) & 15);
}

static uint8_t dialRead(unsigned n, uint8_t buttons) {
	if (arcMameLike) {
		dialMove(n);
	}
	return (uint8_t) (small.registers[COUNTS + n] | small.registers[WAYS + n] | (buttons & 0xE0));
}

static uint8_t mainIn(uint16_t port) {
	switch (port & 0xFF) {
	case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47: return soundRead(port & 7);
	case 0x48: return hw.dials ? dialRead(0, smallPort(P1)) : smallPort(P1);
	case 0x49: return smallPort(SYSTEM);
	case 0x4A: return hw.dials ? dialRead(1, smallPort(P2)) : smallPort(P2);
	case 0x4C: small.registers[NMI_ON] = 1; return 0;
	case 0x4D: small.registers[NMI_ON] = 0; return 0;
	case 0x4E: return (uint8_t) (!small.registers[APART] << 7 | (smallLine() < FIRST || smallLine() >= BLANK));
	default: break;
	}
	static const uint8_t others[] = { F3, F2, F6, F5, F4, SW2 };
	unsigned const at = port & 7;
	return (port & 0xE0) == 0x60 && at < sizeof(others) ? smallPort(others[at]) : 0;
}

static void mainOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port >= 0x40 && port < 0x48) {
		soundWrite(port & 7, data);
	} else if (port == 0x4B) {
		small.registers[HOW] = data, small.registers[CARRIED] = 0, small.registers[APART] = 1;
	} else if (port == 0x4C || port == 0x4D) {
		small.registers[NMI_ON] = port == 0x4C;
	} else if (port == 0x4F) {
		small.registers[IRQ_ON] = data & 1;
	}
}

static void line(unsigned n) {
	if ((n == MIDDLE || n == BLANK) && small.registers[IRQ_ON]) {
		smallIrqOnce(MAIN);
	}
	if (n < BLANK && n % NMI_EVERY == NMI_AT && small.registers[NMI_ON]) {
		smallNmi(MAIN, true);
		smallNmi(MAIN, false);
	}
	if (n == BLANK && hw.dials && !arcMameLike) {
		dialMove(0);
		dialMove(1);
	}
}

// --- The picture ---

static void show(struct KonamiPicture* p) {
	struct KonamiClip const c = konamiClip(p);
	for (int y = c.top; y < c.bottom; y++) {
		uint16_t* const to = p->dots + (y - p->top) * p->width - p->left;
		for (int x = c.left; x < c.right; x++) {
			uint8_t const both = small.ram[COLORS + y / 4 * 32 + x / 8];
			to[x] = small.ram[VIDEO + y * 32 + x / 8] << (x & 7) & 0x80 ? x & 4 ? both & 15 : both >> 4 : 0;
		}
	}
}

// Red, green and blue at half their brightness or, by the fourth bit, at all of it. A 270 ohm resistor holds each line up, and one of 750 ohms down while
// that bit is off. (One of the two monitors has 360 ohms beside those.)
static void colors(uint32_t* to) {
	enum { DIM = 108, DIM_OTHER = 82 };
	uint32_t const dim = smallPort(MONITOR) & 1 ? DIM_OTHER : DIM;
	for (unsigned i = 0; i < 16; i++) {
		uint32_t const level = i & 8 ? 0xFF : dim;
		to[i] = (i & 1 ? level << 16 : 0) | (i & 2 ? level << 8 : 0) | (i & 4 ? level : 0);
	}
}

// --- Loading ---

static void soundLoaded(void) {
	exidySfxLoaded(&sound.sfx);
	s14001aLoaded(&sound.speech);
	sound.divider = sound.divider < 9 || sound.divider > 16 ? 16 : sound.divider;
	sound.volume &= 7, sound.have %= SPEECH_CLOCKS;
	sound.sum = sound.have ? sound.sum : 0;
}

static bool boardLoad(void) {
	const struct ArcMemory* const words = arcMemory("speech");
	arcWatched[0] = (struct ArcWork) { small.ram + KEPT, KEPT_SIZE, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + VIDEO, VIDEO_SIZE, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + COLORS, COLORS_SIZE, 0 };
	arcKept = (struct ArcKept) { small.ram + KEPT, KEPT_SIZE };
	arcStatePart(&sound, sizeof(sound), soundLoaded);
	hw.words = words && words->size >= S14001A_ROM ? words->data : NULL;
	hw.dials = !strcmp(arcGame.set->init, "moonwarp");
	return hw.words != NULL;
}

static void videoMap(void) {
	smallMap(MAIN, 0x4000, 0x5FFF, small.ram + VIDEO, small.ram + VIDEO);
	smallMap(MAIN, 0x6000, 0x7FFF, small.ram + VIDEO, NULL);
	for (unsigned at = 0x8000; at < 0xC000; at += COLORS_SIZE) {
		smallMap(MAIN, at, at + COLORS_SIZE - 1, small.ram + COLORS, small.ram + COLORS);
	}
}

static bool berzerkLoad(void) {
	arcWork = (struct ArcWork) { small.ram + KEPT, KEPT_SIZE, 0x0800 };
	smallMap(MAIN, 0x0000, 0x07FF, smallRom(MAIN, 0, 0x800), NULL);
	smallMap(MAIN, 0x0800, 0x0BFF, small.ram + KEPT, small.ram + KEPT);
	smallMap(MAIN, 0x0C00, 0x0FFF, small.ram + KEPT, small.ram + KEPT);
	smallMap(MAIN, 0x1000, 0x3FFF, smallRom(MAIN, 0x1000, 0x3000), NULL);
	videoMap();
	return smallRom(MAIN, 0, 0x4000) && boardLoad();
}

static bool frenzyLoad(void) {
	arcWork = (struct ArcWork) { small.ram + KEPT, KEPT_SIZE, 0xF800 };
	smallMap(MAIN, 0x0000, 0x3FFF, smallRom(MAIN, 0, 0x4000), NULL);
	smallMap(MAIN, 0xC000, 0xCFFF, smallRom(MAIN, 0xC000, 0x1000), NULL);
	smallMap(MAIN, 0xF800, 0xFBFF, small.ram + KEPT, small.ram + KEPT);
	smallMap(MAIN, 0xFC00, 0xFFFF, small.ram + KEPT, small.ram + KEPT);
	videoMap();
	return smallRom(MAIN, 0, 0xD000) && boardLoad();
}

static void power(void) {
	memset(&sound, 0, sizeof(sound));
	exidySfxPower(&sound.sfx);
	s14001aPower(&sound.speech);
	sound.divider = 16;
}

static void reset(void) {
	small.z80[MAIN].vector = VECTOR;
	soundWrite(4, 0x40);
}

#define BOARD .hertz = DOTS_HERTZ, .dots = DOTS, .lines = LINES, .left = 0, .width = WIDTH, .first = FIRST, .seen = SEEN, .ram = RAM_ALL, .power = power, \
	.reset = reset, .line = line, .colors = colors, .show = show, .soundRate = SOUND_HERTZ, .chips = chips, \
	.ports = { "P1", "SYSTEM", "P2", "MONITOR_TYPE", "F3", "F2", "F6", "F5", "F4", "SW2", "P1_DIAL", "P2_DIAL" }, \
	.cpus = { { SMALL_Z80, HERTZ, "maincpu", NULL, mainWrite, mainIn, mainOut, false } }
static const struct SmallMachine machines[] = {
	{ .name = "berzerk", BOARD, .load = berzerkLoad },
	{ .name = "frenzy", BOARD, .load = frenzyLoad },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard berzerkBoard = { "Stern berzerk", load, smallUnload, smallPower, smallFrame, smallMode };

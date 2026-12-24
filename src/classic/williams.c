/* Copyright (c) Aaron Giles, Barry Rodewald, Jonathan Gevaryahu
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's williams/williams.cpp, williams_m.cpp, williams_v.cpp and williamsblitter.cpp, and shared/s11c_bg.cpp for the music (BSD-3-Clause). */

// Williams' boards of 1980 to 1987: a 6809 that draws into 48 KiB of dots, two to a byte and a column of the picture after the other, from its second
// board on with a chip that copies rectangles for it; a board of its own for the sound, a 6808 with a DAC, and speech out of single bits on some. The
// boards of 1983 and later have a row of tiles behind the dots, and 1,024 colors.

#include "williams.h"
#include "turns.h"
#include "../cpu6801.h"
#include "../cpu6809.h"
#include "../cvsd.h"
#include "../dac.h"
#include "../filter.h"
#include "../pia.h"
#include "../tiles.h"
#include "../ym2151.h"

#include <stdio.h>
#include <string.h>

enum { MAIN, SOUND, OTHER, MUSIC, CPUS };
enum { INPUTS, CONTROLS, VOICE, OTHER_VOICE, TUNES, PIAS };               // the PIAs; a board without a second sound board can have the fourth for inputs
enum {
	BEAM = 64, LINES = 260,                                           // the main processor's cycles in the 512 dots of a line, and the lines of a picture
	SECOND_LONG = 1000000, MIXED = SECOND_LONG / 50,                  // its cycles in a second, and in the time after which MAME mixes its sound
	ACCESS = 5,                                                       // the cycle of LDA and STA in which they get to the memory
	DOTS = 0xC000, WORK = 0x9000, KEPT = 0x400, MORE = 0x1000, TILES = 0x800, PAINTS = 0x800,
	SAMPLES = 800, STEPS = 16, TUNE_STEPS = 32, FM_HERTZ = 3579545, TUNE_HERTZ = 2000000,
	TICKET = 70000,                                                   // how long the ticket machine takes for half a ticket
	WIDEST = 316,
};
#define FOREVER INT64_MAX

enum Family { DEFENDER, FIRST, BLASTERS, SECOND };
enum Blits { NO_BLITS, FLAWED, MENDED };                                  // the first version of the chip has bit 2 of both sizes turned over
enum Wiring { PLAIN, MUXED, WIDE_STICK, KIT, STICK_AND_KEYS, HALVES, HALF };  // how the switches get to the first PIA
enum {
	SPEECH = 0x01, TWO_BOARDS = 0x02, SIDES = 0x04, FRONT_AND_REAR = 0x08, WHOLE = 0x10 /* bytes in the RAM that is kept */, NO_DOG = 0x20, GUARDED = 0x40,
	BALLS = 0x80, TICKETS = 0x100, DIALS = 0x200, RAM_ABOVE = 0x400, ALL_ASK = 0x800, FAST_ASK = 0x1000, GRADED = 0x2000, HAS_MUSIC = 0x4000,
	OPEN = 0x8000, RAW = 0x10000, GUN = 0x20000, WIRED_6802 = 0x40000,
};
static const struct Machine {
	const char* name;
	uint8_t family, blits, wiring;
	uint32_t flags;
	uint16_t clip;             // where the picture's part begins that the chip leaves alone while its window is on
	uint16_t left, width, top, height, lines;
} machines[] = {
	{ "defender", DEFENDER, NO_BLITS, PLAIN, 0, 0, 12, 292, 7, 240, LINES },
	{ "defender_6802snd", DEFENDER, NO_BLITS, PLAIN, WIRED_6802, 0, 12, 292, 7, 240, LINES },
	{ "nextcent", DEFENDER, NO_BLITS, PLAIN, 0, 0, 12, 292, 7, 240, LINES },
	{ "jin", DEFENDER, NO_BLITS, PLAIN, 0, 0, 0, WIDEST, 7, 240, LINES },
	{ "mayday", DEFENDER, NO_BLITS, PLAIN, GUARDED, 0, 12, 292, 7, 240, LINES },
	{ "williams_base", FIRST, NO_BLITS, PLAIN, 0, 0, 6, 292, 7, 240, LINES },
	{ "williams_b1", FIRST, FLAWED, PLAIN, DIALS, 0xC000, 6, 292, 7, 240, LINES },
	{ "joust", FIRST, FLAWED, MUXED, 0, 0xC000, 6, 292, 7, 240, LINES },
	{ "bubbles", FIRST, FLAWED, PLAIN, WHOLE, 0xC000, 6, 292, 7, 240, LINES },
	{ "splat", FIRST, MENDED, MUXED, 0, 0xC000, 6, 292, 7, 240, LINES },
	{ "sinistar_upright", FIRST, FLAWED, WIDE_STICK, SPEECH | RAM_ABOVE, 0x7400, 6, 292, 7, 240, LINES },
	{ "sinistar_cockpit", FIRST, FLAWED, WIDE_STICK, SPEECH | RAM_ABOVE | TWO_BOARDS | FRONT_AND_REAR, 0x7400, 6, 292, 7, 240, LINES },
	{ "playball", FIRST, FLAWED, PLAIN, SPEECH | RAW, 0xC000, 6, 292, 8, 232, LINES },
	{ "spdball", FIRST, FLAWED, PLAIN, BALLS, 0xC000, 6, 292, 7, 240, LINES },
	{ "alienar", FIRST, FLAWED, MUXED, NO_DOG, 0xC000, 6, 292, 7, 240, LINES },
	{ "lottofun", FIRST, FLAWED, PLAIN, TICKETS, 0xC000, 6, 292, 7, 240, LINES },
	{ "blastkit", BLASTERS, MENDED, KIT, 0, 0x9700, 6, 292, 7, 240, LINES },
	{ "blaster", BLASTERS, MENDED, STICK_AND_KEYS, TWO_BOARDS | SIDES, 0x9700, 6, 292, 7, 240, LINES },
	{ "mysticm", SECOND, MENDED, PLAIN, RAM_ABOVE | FAST_ASK | GRADED, 0x9000, 8, 276, 8, 240, 256 },
	{ "tshoot", SECOND, MENDED, HALVES, ALL_ASK | GUN, 0x9000, 8, 276, 8, 240, LINES },
	{ "inferno", SECOND, MENDED, HALVES, RAM_ABOVE | OPEN, 0x9000, 8, 276, 8, 240, LINES },
	{ "joust2", SECOND, MENDED, HALF, HAS_MUSIC, 0x9000, 8, 276, 8, 240, LINES },
};

static struct {
	struct Arc6809 main, music;
	struct Arc6801 sound[2];
	int64_t at[CPUS];                         // the same clocks; the main one's as if it ran at its own pace
	struct Later later;
	struct Pia pia[PIAS];
	struct ArcDac dac[2], speech, tune;       // of the sound boards, and of the music's
	struct ArcCvsd cvsd, voice;
	struct Ym2151 fm;
	struct ArcClock fmClock;
	struct ArcPole pole;
	struct ArcPair pair;
	int64_t wordsAt;                          // how far the music's speech is
	int64_t bark, mixes, ticket;              // when the watchdog bites, when MAME mixes its sound, and when the ticket machine moves on
	uint32_t line;                            // the next at which something happens, counted from the blank's start
	int32_t early;                            // how far the sound's first cycle lies before the frame's start
	uint32_t backdrop;                        // blaster's color behind everything
	int32_t wordsLevel;
	uint8_t ram[DOTS], more[MORE], kept[KEPT], tiles[TILES], paints[PAINTS], soundRam[2][0x80], musicRam[0x800];
	uint8_t pens[16], blit[8];
	uint8_t bank, sees, window, remap;        // sees: 1 while the ROM lies over the dots, 2 while the colors do too
	uint8_t control;                          // blaster's
	uint8_t command[2], answer, asked[2];     // to the sound boards, back from the later kind, and whether their PIAs ask
	uint8_t front, behind, behindBank;        // the later kind's choice of colors
	uint8_t bit, tuneBit, tuneBank, tuneData, tuneAsked, fmAsks;
	uint8_t motor, moved;                     // the ticket machine's
	uint8_t began, late;
	uint16_t scroll;
	uint8_t spare[2];
} board;

enum { IN0, IN1, IN2, IN3, IN4, INP1, INP2, INP1A, INP2A, STICK_X, STICK_Y, DIAL, GUN_X, GUN_Y, AN0, AN1, AN2, AN3, PORTS };
static struct {
	const struct Machine* m;
	struct Turns turns;
	int64_t frame;
	int32_t mainUnit, soundUnit;              // a cycle of each
	double soundHertz;
	unsigned bottom;
	const uint8_t *rom, *soundRom[2], *musicRom, *proms;
	uint32_t romSize;
	const uint32_t* in[PORTS];
	uint32_t colors[PAINTS / 2];              // the 256 that a board of the first kinds has, or what the later kind's RAM says
	uint8_t shades[3][0x100];
	uint8_t remapped[0x100];
	uint8_t dots[0x100][16][24];
	unsigned mask;                            // the tiles' number, less one
	uint8_t stops[LINES];
} hw;
static const uint32_t none = 0;               // a port that the cabinet hasn't got
static struct Arc6809Bus mainBus, musicBus;
static struct Arc6801Bus soundBus[2];
static struct ArcStream tones, others, speech, tune, words, notes;
static unsigned running = CPUS;               // who has its turn, CPUS for nobody

// --- Time ---

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}

static int64_t faster(int64_t until) {
	return (until * arcCpuPercent + 99) / 100;
}

static int64_t mainNow(void) {                        // while the main processor gets to something, in units
	return paced(board.main.clock + ACCESS) * hw.mainUnit;
}

static unsigned lineNow(void) {
	return (unsigned) (hw.bottom + paced(board.main.clock + ACCESS) / BEAM) % hw.m->lines;
}

static int64_t fmCycles(int64_t at) {
	return (int64_t) arcCycles(&board.fmClock, at > 0 ? (uint64_t) at : 0);
}

static int64_t fmAt(void) {                           // when the music's chip next asks for an interrupt
	int64_t const at = hw.m->flags & HAS_MUSIC ? ym2151Next(&board.fm) : FOREVER;
	return at == FOREVER ? at : (int64_t) arcTicks(&board.fmClock, (uint64_t) at);
}

static void stop(void) {                              // whoever runs: the others have to come to that time first
	if (running == MAIN || running == MUSIC) {
		arc6809Stop();
	} else if (running < CPUS) {
		arc6801Stop();
	}
}

enum Event { COMMAND, SOUND_LINE, TUNE_ANSWER };
static void later(enum Event what, uint8_t data) {
	int64_t const at = running == MAIN ? mainNow() : running == MUSIC ? board.music.clock + ACCESS : 0;
	laterAdd(&board.later, at, what, data);
	stop();
}

// --- The main processor's PIAs ---

static uint8_t place(unsigned axis) {                 // of a lever that knows 49 of them
	static const uint8_t codes[7] = { 0x0, 0x4, 0x6, 0x7, 0xB, 0x9, 0x8 };
	unsigned const at = (*hw.in[axis] & 0xFF) >> 4;
	return codes[at < 7 ? at : 6];
}

static uint8_t lever(void) {
	return (uint8_t) (place(STICK_X) << 4 | place(STICK_Y));
}

static uint8_t aimed(unsigned axis) {                 // the gun's place, in Gray's code
	unsigned const at = *hw.in[axis] & 0x3F;
	return (uint8_t) (at ^ at >> 1);
}

static uint8_t inputsIn(unsigned port) {
	const struct Pia* const p = &board.pia[INPUTS];
	uint8_t const own = (uint8_t) *hw.in[port ? IN1 : IN0];
	switch (hw.m->wiring) {
	case MUXED: {
		bool const first = piaLine(p, 1);
		uint8_t const low = (uint8_t) *hw.in[first ? INP1 : INP2], high = (uint8_t) *hw.in[first ? INP1A : INP2A];
		return port ? (own & 0xFC) | (high >> 2 & 3) : (uint8_t) ((own & 0x30) | (low & 0x0F) | high << 6);
	}
	case WIDE_STICK: return port ? own : lever();
	case KIT: return port ? own : piaLine(p, 1) ? lever() : (uint8_t) *hw.in[IN3];
	case STICK_AND_KEYS: {
		bool const second = piaLine(p, 1);
		return port ? (own & 0xF0) | (*hw.in[second ? INP2 : INP1] & 0x0F) : second ? (uint8_t) *hw.in[IN3] : lever();
	}
	case HALVES: {
		bool const second = piaLine(p, 0);
		uint8_t const seen = (uint8_t) *hw.in[second ? INP2 : INP1];
		return port ? own : hw.m->flags & GUN ? (seen & 0xC0) | aimed(second ? GUN_Y : GUN_X) : seen;
	}
	case HALF: return port ? own : (own & 0xF0) | (*hw.in[piaLine(p, 0) ? INP2 : INP1] & 0x0F);
	default: break;
	}
	if (hw.m->flags & DIALS && hw.in[DIAL] != &none) {
		unsigned const turned = *hw.in[DIAL];
		return port ? (own & 0xFC) | (turned & 3) : (uint8_t) ((own & 0xF3) | (turned & 0x0C));
	}
	return !port && hw.m->flags & TICKETS ? (own & 0x7F) | (uint8_t) (board.moved << 7) : own;
}

static void inputsOut(unsigned port, uint8_t data, uint8_t driven) {
	if (port && running == MAIN && hw.m->flags & TICKETS) {
		bool const on = !(data & driven & 0x80);
		if (on && !board.motor) {
			board.ticket = mainNow() + (int64_t) TICKET * hw.mainUnit, board.moved = 0;
		} else if (!on) {
			board.ticket = FOREVER;
		}
		board.motor = on;
	}
}

static void inputsLine(unsigned port, bool high) {
	if (!port && hw.m->flags & TICKETS) {
		arcCoinLocks(7, high ? 7 : 0);
	}
}

static void mainAsks(void) {
	const struct Pia* const p = board.pia;
	bool firq = false, irq = piaAsks(&p[CONTROLS], 0) || piaAsks(&p[CONTROLS], 1);
	if (hw.m->flags & (ALL_ASK | FAST_ASK)) {
		bool const first = piaAsks(&p[INPUTS], 0);
		firq = hw.m->flags & FAST_ASK && first;
		irq = irq || piaAsks(&p[INPUTS], 1) || (hw.m->flags & ALL_ASK && first);
	}
	if (irq != board.main.irq || firq != board.main.firq) {
		board.main.irq = irq, board.main.firq = firq;
		stop();
	}
}
static const struct PiaBus inputsBus = { inputsIn, inputsOut, inputsLine, mainAsks, false };

static const struct PiaBus voiceBus[2], tunesBus;

static uint8_t controlsIn(unsigned port) {
	return port ? board.answer : (uint8_t) *hw.in[IN2];
}

static void controlsOut(unsigned port, uint8_t data, uint8_t driven) {
	if (port && running == MAIN) {                 // (what it lets go of reads as zeros on the other side)
		if (hw.m->flags & HAS_MUSIC) {
			board.tuneData = data & driven;
		}
		later(COMMAND, data & driven);
	}
}

static void controlsLine(unsigned port, bool high) {
	if (hw.m->family == SECOND) {
		if (port) {
			piaFirst(&board.pia[VOICE], &voiceBus[0], 0, high);
		} else if (hw.m->flags & HAS_MUSIC) {
			piaFirst(&board.pia[TUNES], &tunesBus, 1, high);
		}
	}
}
static const struct PiaBus controlsBus = { controlsIn, controlsOut, controlsLine, mainAsks, false };

static uint8_t extraIn(unsigned port) {
	return (uint8_t) *hw.in[port ? IN4 : IN3];
}
static const struct PiaBus extraBus = { extraIn, NULL, NULL, NULL, false };

// --- The sound boards ---

static void commandTake(uint8_t data) {
	if (hw.m->family == SECOND) {
		board.command[0] = data;
		return;
	}
	for (unsigned i = 0; i < (hw.m->flags & TWO_BOARDS ? 2 : 1); i++) {
		uint8_t const sent = hw.m->flags & RAW ? data : !(hw.m->flags & SIDES) ? data | 0xC0 : i ? (uint8_t) ((data >> 1 & 0x40) | (data & 0x3F) | 0x80) : data | 0x80;
		board.command[i] = sent;
		piaFirst(&board.pia[VOICE + i], &voiceBus[i], 1, sent != 0xFF);
	}
}

static void tonesTo(unsigned which, int64_t step) {
	arcDacTo(&board.dac[which], STEPS, step, which ? &others : &tones);
}

static void voiceOut(unsigned which, unsigned port, uint8_t data, uint8_t driven) {
	if (port == (hw.m->family == SECOND)) {
		int16_t const level = (int16_t) (((port ? data & driven : data) - 128) * 256);
		tonesTo(which, board.sound[which].clock);
		arcDacLevels(&board.dac[which], hw.m->flags & SIDES && which ? 0 : level, hw.m->flags & SIDES && !which ? 0 : level);
	} else if (!port) {
		board.answer = data;
	}
}

static void musicReset(void);
static void voiceLine(unsigned which, unsigned port, bool high) {
	if (hw.m->family == SECOND) {
		if (!port) {
			piaFirst(&board.pia[CONTROLS], &controlsBus, 1, high);
		} else if (hw.m->flags & HAS_MUSIC && !high) {
			musicReset();
		}
	} else if (hw.m->flags & SPEECH && !which) {
		if (!port) {
			board.bit = high;
		} else {
			arcDacTo(&board.speech, STEPS, board.sound[0].clock, &speech);
			int16_t const level = (int16_t) (high ? arcCvsdRise(&board.cvsd, board.bit) : arcCvsdFall(&board.cvsd));
			arcDacLevels(&board.speech, level, level);
		}
	}
}

static void voiceAsks(unsigned which) {
	bool const asks = piaAsks(&board.pia[VOICE + which], 0) || piaAsks(&board.pia[VOICE + which], 1);
	if (asks != board.asked[which]) {
		board.asked[which] = asks;
		if (running == MAIN) {
			later(SOUND_LINE, (uint8_t) (which << 1 | asks));
		} else {
			arc6801Line(&board.sound[which], asks);
			stop();
		}
	}
}

static uint8_t voiceIn0(unsigned port) { return port == (hw.m->family != SECOND) ? board.command[0] : port ? 0 : 0xFF; }
static uint8_t voiceIn1(unsigned port) { return port ? board.command[1] : 0xFF; }
static void voiceOut0(unsigned port, uint8_t data, uint8_t driven) { voiceOut(0, port, data, driven); }
static void voiceOut1(unsigned port, uint8_t data, uint8_t driven) { voiceOut(1, port, data, driven); }
static void voiceLine0(unsigned port, bool high) { voiceLine(0, port, high); }
static void voiceLine1(unsigned port, bool high) { voiceLine(1, port, high); }
static void voiceAsks0(void) { voiceAsks(0); }
static void voiceAsks1(void) { voiceAsks(1); }
static const struct PiaBus voiceBus[2] = { { voiceIn0, voiceOut0, voiceLine0, voiceAsks0, false }, { voiceIn1, voiceOut1, voiceLine1, voiceAsks1, false } };
static const struct PiaBus openBus = { voiceIn0, voiceOut0, voiceLine0, voiceAsks0, true };

static const struct PiaBus* voiceBusOf(unsigned which) {
	return hw.m->flags & OPEN ? &openBus : &voiceBus[which];
}

static bool isSoundPia(uint16_t at) {
	return hw.m->family == SECOND ? (at & 0xE000) == 0x2000 : (at & 0x7FFC) == 0x400;
}

static uint8_t soundRead(uint16_t at) {
	unsigned const which = running == OTHER;
	return isSoundPia(at) ? piaRead(&board.pia[VOICE + which], voiceBusOf(which), at & 3)
		: at >= 0x80 && at < 0x100 && hw.m->family != DEFENDER ? board.soundRam[which][at & 0x7F] : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	unsigned const which = running == OTHER;
	if (isSoundPia(at)) {
		piaWrite(&board.pia[VOICE + which], voiceBusOf(which), at & 3, data);
	} else if (at >= 0x80 && at < 0x100) {
		board.soundRam[which][at & 0x7F] = data;
	}
}

// --- joust2's music board: a 6809, a YM2151, a DAC and another chip for speech ---

static void fmTo(int64_t cycles) {
	ym2151ToOne(&board.fm, cycles, &notes);
}

static void fmAsks(int64_t cycles) {
	bool const asks = ym2151Irq(&board.fm, cycles);
	if (asks != board.fmAsks) {
		board.fmAsks = asks;
		piaFirst(&board.pia[TUNES], &tunesBus, 0, !asks);
	}
}

static void wordsTo(int64_t clock) {                  // the speech goes through two filters
	struct ArcPoleOf const first = { 241884877, 0, 210651847 };
	struct ArcPairOf const second = { 6032822, -410543639, 166239473 };
	while (board.wordsAt + TUNE_STEPS <= clock) {
		int32_t const level = arcPair(&board.pair, &second, arcPole(&board.pole, &first, board.wordsLevel));
		arcStreamAdd(&words, level, level);
		board.wordsAt += TUNE_STEPS;
	}
}

static void wordsClock(bool high) {
	wordsTo(board.music.clock);
	board.wordsLevel = (high ? arcCvsdRise(&board.voice, board.tuneBit) : arcCvsdFall(&board.voice)) / 4;
}

static void tunesOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (!port) {
		arcDacTo(&board.tune, TUNE_STEPS, board.music.clock, &tune);
		arcDacWrite(&board.tune, data);
	}
}

static uint8_t tunesIn(unsigned port) {
	return port ? board.tuneData : 0xFF;
}

static void tunesLine(unsigned port, bool high) {
	if (port) {
		later(TUNE_ANSWER, high);
	} else if (!high) {
		int64_t const cycles = fmCycles(running == MUSIC ? board.music.clock : 0);
		fmTo(cycles);
		ym2151Reset(&board.fm);
		fmAsks(cycles);
	}
}

static void tunesAsk(void) {
	board.music.firq = piaAsks(&board.pia[TUNES], 0);
	bool const asks = piaAsks(&board.pia[TUNES], 1);
	if (asks && !board.tuneAsked) {
		arc6809Nmi(&board.music);
	}
	board.tuneAsked = asks;
}
static const struct PiaBus tunesBus = { tunesIn, tunesOut, tunesLine, tunesAsk, false };

static void musicMap(void) {
	arc6809Map(&musicBus, 0x8000, 0xFFFF, hw.musicRom + ((uint32_t) board.tuneBank << 15), NULL);
}

static void musicReset(void) {
	board.tuneBank = 0;
	musicMap();
	arc6809Reset(&board.music, &musicBus);
}

static uint8_t musicRead(uint16_t at) {
	switch (at >> 13) {
	case 1: return ym2151Read(&board.fm, at & 1, fmCycles(board.music.clock));
	case 2: return piaRead(&board.pia[TUNES], &tunesBus, at & 3);
	default: return 0;
	}
}

static void musicWrite(uint16_t at, uint8_t data) {
	switch (at >> 11) {
	case 4: case 5: case 6: case 7: {
		int64_t const cycles = fmCycles(board.music.clock);
		fmTo(cycles);
		ym2151Write(&board.fm, at & 1, data);
		fmAsks(cycles);
		break;
	}
	case 8: case 9: case 10: case 11: piaWrite(&board.pia[TUNES], &tunesBus, at & 3, data); break;
	case 12: wordsClock(true); break;
	case 13: wordsClock(false), board.tuneBit = data & 1; break;
	case 15:
		board.tuneBank = (uint8_t) ((data & 3) << 2 | (data >> 2 & 3));
		musicMap();
		break;
	}
}

// --- The main processor's memory ---

static void mapSet(void) {
	switch (hw.m->family) {
	case DEFENDER: {
		uint32_t const from = (board.bank - 1) * 0x1000u;
		bool const there = board.bank >= 1 && board.bank <= 9 && from + 0x1000 <= hw.romSize;
		arc6809Map(&mainBus, 0xC000, 0xCFFF, there ? hw.proms + from : NULL, NULL);
		break;
	}
	case FIRST:
		arc6809Map(&mainBus, 0, 0x8FFF, board.sees ? hw.rom : board.ram, board.ram);
		break;
	case BLASTERS:
		arc6809Map(&mainBus, 0, 0x3FFF, board.sees ? hw.rom + 0x10000 + board.bank * 0x4000u : board.ram, board.ram);
		arc6809Map(&mainBus, 0x4000, 0x8FFF, (board.sees ? hw.rom : board.ram) + 0x4000, board.ram + 0x4000);
		break;
	default:
		arc6809Map(&mainBus, 0, 0x7FFF, board.sees ? hw.rom + 0x10000 + board.bank * 0x8000u : board.ram, board.ram);
		arc6809Map(&mainBus, 0x8000, 0x87FF, board.sees > 1 ? board.paints : board.ram + 0x8000, board.sees > 1 ? NULL : board.ram + 0x8000);
		break;
	}
}

static void sees(uint8_t what, uint8_t bank) {
	if (board.sees != what || board.bank != bank) {
		board.sees = what, board.bank = bank;
		mapSet();
	}
}

static void paintSet(unsigned color) {                // of the later kind: four bits each of blue, green and red, and four for how bright they are
	unsigned const low = board.paints[2 * color], high = board.paints[2 * color + 1], bright = high & 0xF0;
	hw.colors[color] = (uint32_t) (hw.shades[0][bright | (low & 15)] << 16 | hw.shades[1][bright | low >> 4] << 8 | hw.shades[2][bright | (high & 15)]);
}

static void remapSet(void) {                          // blaster's chip can change the colors of what it copies
	const uint8_t* const to = hw.proms + (board.remap & 0x7F) * 16u;
	for (unsigned i = 0; i < 0x100; i++) {
		hw.remapped[i] = hw.m->family == BLASTERS ? (uint8_t) (to[i >> 4] << 4 | (to[i & 15] & 15)) : (uint8_t) i;
	}
}

static uint8_t mainRead(uint16_t at);
static void mainWrite(uint16_t at, uint8_t data);

static void blit(uint8_t control) {
	enum { FROM_ROWS = 0x01, TO_ROWS = 0x02, SLOW = 0x04, ONLY_FRONT = 0x08, SOLID = 0x10, SHIFTS = 0x20, NO_ODD = 0x40, NO_EVEN = 0x80 };
	unsigned const turned = hw.m->blits == FLAWED ? 4 : 0, wide = board.blit[6] ^ turned, high = board.blit[7] ^ turned;
	unsigned const width = wide ? wide : 1, height = high ? high : 1;
	uint16_t from = (uint16_t) (board.blit[2] << 8 | board.blit[3]), to = (uint16_t) (board.blit[4] << 8 | board.blit[5]);
	uint16_t const fromStep = control & FROM_ROWS ? 0x100 : 1, toStep = control & TO_ROWS ? 0x100 : 1;
	unsigned dots = 0;
	for (unsigned y = 0; y < height; y++) {
		uint16_t source = from, target = to;
		for (unsigned x = 0; x < width; x++) {
			const uint8_t* const page = mainBus.read[source >> 8];
			uint8_t pair = hw.remapped[page ? page[source & 0xFF] : mainRead(source)];
			if (control & SHIFTS) {
				dots = dots << 8 | pair;
				pair = (uint8_t) (dots >> 4);
			}
			uint8_t keeps = 0xFF;                 // the dots that stay as they are; one that isn't to be copied is, if it is clear and those are left out
			if (control & ONLY_FRONT && !(pair & 0xF0) ? control & NO_EVEN : !(control & NO_EVEN)) {
				keeps &= 0x0F;
			}
			if (control & ONLY_FRONT && !(pair & 0x0F) ? control & NO_ODD : !(control & NO_ODD)) {
				keeps &= 0xF0;
			}
			uint8_t const was = target < DOTS ? board.ram[target] : mainRead(target);
			uint8_t const is = (was & keeps) | ((control & SOLID ? board.blit[1] : pair) & (uint8_t) ~keeps);
			if (!board.window || target < hw.m->clip || target >= DOTS) {
				uint8_t* const place = mainBus.write[target >> 8];
				if (place) {
					place[target & 0xFF] = is;
				} else {
					mainWrite(target, is);
				}
			}
			source += fromStep, target += toStep;
		}
		to = control & TO_ROWS ? (to & 0xFF00) | (uint8_t) (to + 1) : (uint16_t) (to + width);
		from = control & FROM_ROWS ? (from & 0xFF00) | (uint8_t) (from + 1) : (uint16_t) (from + width);
	}
	unsigned const accesses = 2 * width * height, quarters = 4 + (control & SLOW ? 4 * (accesses + 2) : 2 * (accesses + 3));
	board.main.clock += (int64_t) ((quarters + 3) / 4) * arcCpuPercent / 100;  // (the processor stands still)
}

static void blitWrite(unsigned at, uint8_t data) {
	board.blit[at] = data;
	if (!at) {
		blit(data);
	}
}

static void dogFed(bool rightly) {
	if (rightly && !(hw.m->flags & NO_DOG)) {
		board.bark = mainNow() + 3 * (int64_t) SECOND_LONG * hw.mainUnit;
	}
}

static uint8_t beam(void) {
	unsigned const line = lineNow();
	return hw.m->family == SECOND ? (uint8_t) line : line < 0x100 ? line & 0xFC : 0xFC;
}

static uint8_t defenderRead(uint16_t at) {
	if (at < DOTS) {
		return at >> 1 == 0xA190 >> 1 ? board.ram[0xA193 + (at & 1)] : board.ram[at];
	} else if (at >= 0xD000 || board.bank) {
		return 0;
	}
	switch (at >> 10 & 3) {
	case 1: return board.kept[at & 0xFF];
	case 2: return beam();
	case 3: return at & 0x18 ? 0 : at & 4 ? piaRead(&board.pia[INPUTS], &inputsBus, at & 3) : piaRead(&board.pia[CONTROLS], &controlsBus, at & 3);
	default: return 0;
	}
}

static void defenderWrite(uint16_t at, uint8_t data) {
	if (at >= 0xD000) {
		if (at < 0xE000 && board.bank != (data & 15)) {
			board.bank = data & 15;
			mapSet();
		}
	} else if (at >= DOTS && !board.bank) {
		switch (at >> 10 & 3) {
		case 0:
			if (at == 0xC3FF) {
				dogFed(data == 0x39);
			} else if (!(at & 0x10)) {
				board.pens[at & 15] = data;
			}
			break;
		case 1: board.kept[at & 0xFF] = data | 0xF0; break;
		case 3:
			if (!(at & 0x18)) {
				piaWrite(&board.pia[at & 4 ? INPUTS : CONTROLS], at & 4 ? &inputsBus : &controlsBus, at & 3, data);
			}
			break;
		}
	}
}

static uint8_t mainRead(uint16_t at) {
	if (hw.m->family == DEFENDER) {
		return defenderRead(at);
	}
	bool const isSecond = hw.m->family == SECOND;
	switch (at >> 8) {
	case 0xC8:
		if (!isSecond) {
			switch (at & 0x0C) {
			case 0x04: return piaRead(&board.pia[INPUTS], &inputsBus, at & 3);
			case 0x0C: return piaRead(&board.pia[CONTROLS], &controlsBus, at & 3);
			case 0x08: return hw.m->flags & BALLS ? piaRead(&board.pia[OTHER_VOICE], &extraBus, at & 3) : 0;
			default: return hw.m->flags & BALLS && at < 0xC804 ? (uint8_t) *hw.in[AN0 + (at & 3)] : 0;
			}
		}
		return 0;
	case 0xC9:
		return !isSecond || (at & 0x88) != 0x80 ? 0 : at & 4 ? piaRead(&board.pia[INPUTS], &inputsBus, at & 3)
			: piaRead(&board.pia[CONTROLS], &controlsBus, at & 3);
	case 0xCB: return !isSecond || (at & 0xF0) == 0xE0 ? beam() : 0;
	case 0xCC: case 0xCD: case 0xCE: case 0xCF: return board.kept[at & 0x3FF];
	default: return 0;
	}
}

static void secondWrite(uint16_t at, uint8_t data) {
	if (at >= 0x8000 && at < 0x8800) {
		board.paints[at & 0x7FF] = data;
		paintSet((at & 0x7FF) >> 1);
	} else if (at >> 8 == 0xC8) {
		if (at & 0x80) {
			blitWrite(at & 7, data);
		} else {
			unsigned const how = data & 3;
			sees(!how ? 0 : how == 3 ? 2 : 1, !how ? board.bank : how == 3 ? data >> 1 & 2 : data >> 1 & 3);
		}
	} else if (at >> 8 == 0xC9) {
		if (!(at & 0x80)) {
			dogFed((data & 0x3F) == 0x14);
		} else if (!(at & 8)) {
			piaWrite(&board.pia[at & 4 ? INPUTS : CONTROLS], at & 4 ? &inputsBus : &controlsBus, at & 3, data);
		}
	} else if (at >> 8 == 0xCB) {
		switch (at >> 5 & 7) {
		case 0: board.front = data & 0x3F; break;
		case 1: board.behind = data; break;
		case 2: board.scroll = (uint16_t) ((board.scroll & ~0x00F) | (data & 0x80) >> 4 | (data & 7)); break;
		case 3: board.scroll = (uint16_t) ((board.scroll & 0x00F) | data << 4); break;
		case 5: board.window = data & 1; break;
		}
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (hw.m->family == DEFENDER) {
		defenderWrite(at, data);
		return;
	} else if (at >> 10 == 0xCC00 >> 10) {
		board.kept[at & 0x3FF] = hw.m->flags & WHOLE ? data : data | 0xF0;
		return;
	} else if (hw.m->family == SECOND) {
		secondWrite(at, data);
		return;
	}
	bool const isBlaster = hw.m->family == BLASTERS;
	switch (at >> 8) {
	case 0xC0: case 0xC1: case 0xC2: case 0xC3: board.pens[at & 15] = data; break;
	case 0xC8:
		switch (at & 0x0C) {
		case 0x04: piaWrite(&board.pia[INPUTS], &inputsBus, at & 3, data); break;
		case 0x0C: piaWrite(&board.pia[CONTROLS], &controlsBus, at & 3, data); break;
		case 0x08:
			if (hw.m->flags & BALLS) {
				piaWrite(&board.pia[OTHER_VOICE], &extraBus, at & 3, data);
			}
			break;
		}
		break;
	case 0xC9:
		switch (isBlaster ? at >> 6 & 3 : 0) {
		case 0:
			sees(data & 1, board.bank);
			board.window = isBlaster || hw.m->flags & RAM_ABOVE ? data >> 2 & 1 : 0;
			break;
		case 1: board.remap = data, remapSet(); break;
		case 2: sees(board.sees, data & 15); break;
		case 3: board.control = data; break;
		}
		break;
	case 0xCA:
		if (hw.m->blits != NO_BLITS) {
			blitWrite(at & 7, data);
		}
		break;
	case 0xCB: dogFed(at == 0xCBFF && data == 0x39); break;
	}
}

// --- The picture ---

static unsigned shaded(unsigned colors, unsigned upper, unsigned y) {  // mysticm changes its colors along the picture
	unsigned const a = 1 | (colors & 1) << 2 | (colors & 1) << 3, b = (y >> 6 & 3) | upper << 3;
	return (colors & 0x3E) | (a > b || (a == b && !(y & 0x20)));
}

static void lineSecond(unsigned y, uint32_t* to) {
	bool const isGraded = hw.m->flags & GRADED;
	unsigned const row = y >> 4, scroll = (board.scroll & 7u) + (board.scroll >> 3) * 6u;
	unsigned const behind = isGraded ? (shaded(board.behind, 0, row << 4) & 0x3F) << 4 : hw.m->flags & HAS_MUSIC ? (board.behind & 0x3Fu) << 4
		: (row >> 1 << 4) + ((board.behind & 0x38u) << 4);
	unsigned const front = (isGraded ? shaded(board.front, 1, y) : board.front) << 4;
	unsigned at = (hw.m->left + scroll + 3072 - 2) % 3072, column = at / 24, x = at % 24;
	const uint8_t* const from = board.ram + y;
	for (unsigned i = 0; i < hw.m->width;) {
		unsigned const tile = board.tiles[(column % 128) << 4 | row], flip = tile & ~hw.mask ? 23 : 0;
		const uint8_t* const dots = hw.dots[tile & hw.mask][y & 15];
		for (; x < 24 && i < hw.m->width; x++, i++) {
			uint8_t const pair = from[((hw.m->left + i) >> 1) << 8];
			unsigned const dot = i & 1 ? pair & 15 : pair >> 4;
			to[i] = hw.colors[(dot ? front | dot : behind + dots[flip ? flip - x : x]) & (PAINTS / 2 - 1)];
		}
		x = 0, column++;
	}
}

static void lineBlaster(unsigned y, uint32_t* to) {
	const uint8_t* const backdrops = &board.ram[0xBB00];
	uint8_t const control = board.control & board.ram[0xBC00 + y];
	if (y == hw.m->top || !(board.control & 1)) {
		board.backdrop = hw.colors[backdrops[0] ^ 0xFF];
	}
	if (control & 1) {
		board.backdrop = hw.colors[backdrops[y] ^ 0xFF];
	}
	uint32_t pens[16];
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = hw.colors[board.pens[i]];
	}
	pens[0] |= board.backdrop;
	uint8_t* const from = board.ram + y;
	for (unsigned i = 0; i < hw.m->width; i += 2) {
		uint8_t* const pair = &from[((hw.m->left + i) >> 1) << 8];
		to[i] = pens[*pair >> 4], to[i + 1] = pens[*pair & 15];
		if (control & 2) {
			*pair = 0;
		}
	}
}

static void lineDraw(unsigned y) {
	uint32_t* const to = arcPicture + (y - hw.m->top) * hw.m->width;
	if (hw.m->family == SECOND) {
		lineSecond(y, to);
	} else if (hw.m->family == BLASTERS) {
		lineBlaster(y, to);
	} else {
		uint32_t pens[16];
		for (unsigned i = 0; i < 16; i++) {
			pens[i] = hw.colors[board.pens[i]];
		}
		const uint8_t* from = board.ram + ((unsigned) hw.m->left >> 1 << 8) + y;
		for (unsigned i = 0; i < hw.m->width; i += 2, from += 0x100) {
			to[i] = pens[*from >> 4], to[i + 1] = pens[*from & 15];
		}
	}
}

// --- Turns ---

static int64_t lineAt(void) {
	return board.line < hw.m->lines ? (int64_t) board.line * BEAM * hw.mainUnit : FOREVER;
}

static void lineNext(void) {
	while (board.line < hw.m->lines && !hw.stops[board.line]) {
		board.line++;
	}
}

static void lineStarts(void) {
	unsigned const line = (hw.bottom + board.line) % hw.m->lines;
	bool const isEighth = !(line & 31) && line < 256, high = line >> 5 & 1;
	if (line >= hw.m->top && line < hw.bottom) {
		lineDraw(line);
	}
	if (hw.m->family == SECOND) {
		if (isEighth) {
			piaFirst(&board.pia[INPUTS], &inputsBus, 1, high);
			piaFirst(&board.pia[CONTROLS], &controlsBus, 0, high);
		}
		if (line == 8 || (line == 254 && board.began)) {
			piaFirst(&board.pia[INPUTS], &inputsBus, 0, line == 8);
			board.began = 1;
		}
	} else {
		if (isEighth) {
			piaFirst(&board.pia[CONTROLS], &controlsBus, 1, high);
		}
		if (!line || (line == 240 && board.began)) {
			piaFirst(&board.pia[CONTROLS], &controlsBus, 0, line);
			board.began = 1;
		}
	}
	board.line++;
	lineNext();
}

static int64_t next(void) {
	int64_t const times[] = { lineAt(), laterNext(&board.later), fmAt(), board.mixes, board.ticket, board.bark };
	int64_t first = times[0];
	for (unsigned i = 1; i < sizeof(times) / sizeof(times[0]); i++) {
		first = times[i] < first ? times[i] : first;
	}
	return first;
}

static void reset(void);
static void happen(int64_t until) {
	running = CPUS;
	for (int64_t at = next(); at <= until; at = next()) {
		struct LaterOne one;
		if (lineAt() <= at) {
			lineStarts();
		} else if (laterTake(&board.later, at, &one)) {
			switch (one.what) {
			case COMMAND: commandTake(one.data); break;
			case SOUND_LINE: arc6801Line(&board.sound[one.data >> 1 & 1], one.data & 1); break;
			case TUNE_ANSWER: piaFirst(&board.pia[VOICE], voiceBusOf(0), 1, one.data & 1); break;
			}
		} else if (fmAt() <= at) {
			int64_t const cycles = fmCycles(at);
			fmTo(cycles);
			fmAsks(cycles);
		} else if (board.mixes <= at) {
			board.mixes += (int64_t) MIXED * hw.mainUnit;
		} else if (board.ticket <= at) {
			board.moved ^= 1, board.ticket += (int64_t) TICKET * hw.mainUnit;
		} else {
			board.bark = FOREVER;
			reset();
		}
	}
}

static void runMain(int64_t until) {
	running = MAIN;
	arc6809Run(&board.main, &mainBus, faster(until));
	board.at[MAIN] = paced(board.main.clock);
	running = CPUS;
}

static void runSounds(unsigned which, int64_t until) {  // (the sound's processors keep their own time)
	running = SOUND + which;
	arc6801Run(&board.sound[which], &soundBus[which], until);
	board.at[SOUND + which] = board.sound[which].clock;
	running = CPUS;
}

static void runSound(int64_t until) {
	runSounds(0, until);
}

static void runOther(int64_t until) {
	runSounds(1, until);
}

static void runMusic(int64_t until) {
	running = MUSIC;
	arc6809Run(&board.music, &musicBus, until);
	board.at[MUSIC] = board.music.clock;
	running = CPUS;
}

// --- The board ---

static void clocksSet(void) {
	board.fmClock.hertz = FM_HERTZ, board.fmClock.base = TUNE_HERTZ;
}

static void loadedState(void) {
	clocksSet();
	arc6809Loaded(&board.main);
	arc6801Loaded(&board.sound[0]);
	if (hw.m->flags & TWO_BOARDS) {
		arc6801Loaded(&board.sound[1]);
	}
	if (hw.m->flags & HAS_MUSIC) {
		arc6809Loaded(&board.music);
		ym2151Loaded(&board.fm);
	}
	laterLoaded(&board.later);
	for (unsigned i = 0; i < PIAS; i++) {
		piaLoaded(&board.pia[i]);
	}
	for (unsigned i = 0; i < 2; i++) {
		arcDacLoaded(&board.dac[i], STEPS);
	}
	arcDacLoaded(&board.speech, STEPS);
	arcDacLoaded(&board.tune, TUNE_STEPS);
	arcCvsdLoaded(&board.cvsd);
	arcCvsdLoaded(&board.voice);
	board.early = board.early < 0 || board.early >= hw.soundUnit ? 0 : board.early;
	board.line = board.line > hw.m->lines ? hw.m->lines : board.line;
	board.bank &= hw.m->family == SECOND ? 3 : 15, board.sees &= 3, board.window &= 1, board.tuneBank &= 15;
	board.asked[0] &= 1, board.asked[1] &= 1, board.moved &= 1, board.motor &= 1, board.began &= 1, board.late &= 1;
	board.scroll &= 0xFFF;
	mapSet();
	remapSet();
	if (hw.m->family == SECOND) {
		for (unsigned i = 0; i < PAINTS / 2; i++) {
			paintSet(i);
		}
	}
	if (hw.m->flags & HAS_MUSIC) {
		musicMap();
	}
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

// The later kind's colors, as its author measured them: by how bright (rows) and by the color's four bits
static void shadesLoad(void) {
	static const float volts[0x100] = {
		0.001889f, 0.002456f, 0.003196f, 0.004384f, 0.005272f, 0.007672f, 0.011345f, 0.017759f, 0.018643f, 0.03103f, 0.051912f, 0.087251f, 0.1256f, 0.204967f, 0.331644f, 0.529628f,
		0.002524f, 0.003306f, 0.004371f, 0.006072f, 0.007386f, 0.010812f, 0.016096f, 0.02509f, 0.02687f, 0.043747f, 0.070899f, 0.114042f, 0.159992f, 0.250108f, 0.391104f, 0.607433f,
		0.003522f, 0.004666f, 0.006254f, 0.008766f, 0.010795f, 0.015856f, 0.023585f, 0.036228f, 0.039487f, 0.062206f, 0.096916f, 0.148811f, 0.20338f, 0.305447f, 0.462741f, 0.700199f,
		0.004941f, 0.006607f, 0.00895f, 0.012619f, 0.015683f, 0.022944f, 0.033832f, 0.050765f, 0.056018f, 0.085033f, 0.127452f, 0.187886f, 0.25112f, 0.364998f, 0.53879f, 0.797876f,
		0.006857f, 0.009233f, 0.012592f, 0.017771f, 0.022172f, 0.03212f, 0.046615f, 0.06811f, 0.075696f, 0.110906f, 0.160678f, 0.229149f, 0.300735f, 0.42593f, 0.61584f, 0.896241f,
		0.010113f, 0.01368f, 0.018726f, 0.02625f, 0.032735f, 0.046462f, 0.065809f, 0.092996f, 0.103803f, 0.146292f, 0.204648f, 0.282479f, 0.364084f, 0.502781f, 0.712244f, 1.018759f,
		0.015744f, 0.021251f, 0.028944f, 0.039945f, 0.049446f, 0.068127f, 0.093445f, 0.127285f, 0.14231f, 0.193004f, 0.261153f, 0.349656f, 0.443068f, 0.597642f, 0.830444f, 1.168267f,
		0.024223f, 0.032378f, 0.043467f, 0.058612f, 0.071646f, 0.09563f, 0.127147f, 0.167588f, 0.187237f, 0.246001f, 0.32398f, 0.423282f, 0.528958f, 0.699986f, 0.957283f, 1.328146f,
		0.03429f, 0.045182f, 0.059626f, 0.078588f, 0.094882f, 0.123449f, 0.160233f, 0.206173f, 0.230031f, 0.295596f, 0.382005f, 0.490617f, 0.607092f, 0.792615f, 1.071663f, 1.471949f,
		0.053106f, 0.068185f, 0.087712f, 0.112105f, 0.132967f, 0.167685f, 0.211656f, 0.265082f, 0.295044f, 0.369837f, 0.467993f, 0.58972f, 0.721623f, 0.927771f, 1.23799f, 1.680648f,
		0.083576f, 0.103924f, 0.129726f, 0.160516f, 0.186838f, 0.228722f, 0.281144f, 0.343382f, 0.381103f, 0.46708f, 0.5795f, 0.717377f, 0.86859f, 1.100548f, 1.449999f, 1.946101f,
		0.124032f, 0.149904f, 0.182177f, 0.219335f, 0.251408f, 0.300484f, 0.361692f, 0.433113f, 0.479348f, 0.577076f, 0.704911f, 0.860274f, 1.032601f, 1.292736f, 1.685276f, 2.240223f,
		0.175706f, 0.207011f, 0.245689f, 0.289706f, 0.327912f, 0.384501f, 0.455038f, 0.536297f, 0.592068f, 0.702442f, 0.847309f, 1.021943f, 1.217772f, 1.509243f, 1.949852f, 2.570528f,
		0.24927f, 0.287025f, 0.333877f, 0.385984f, 0.431717f, 0.497443f, 0.579727f, 0.673464f, 0.741572f, 0.868017f, 1.034559f, 1.234123f, 1.460333f, 1.79207f, 2.295118f, 3.001228f,
		0.357357f, 0.403448f, 0.460931f, 0.52375f, 0.579557f, 0.656404f, 0.754715f, 0.865436f, 0.950203f, 1.097887f, 1.293872f, 1.527752f, 1.795589f, 2.182008f, 2.770169f, 3.593798f,
		0.494255f, 0.549094f, 0.61884f, 0.693823f, 0.760527f, 0.851544f, 0.968276f, 1.098965f, 1.203912f, 1.377026f, 1.608183f, 1.882244f, 2.200036f, 2.652345f, 3.342626f, 4.215708f,
	};
	static const float gains[2][3] = { { 0.25f, 0.25f, 0.25f }, { 0.8f, 0.73f, 0.81f } }, offsets[2][3] = { { 0.0f, 0.0f, 0.0f }, { -0.27f, 0.0f, -0.22f } };  // the monitor's own setting
	unsigned const kind = hw.m->flags & GRADED ? 1 : 0;
	for (unsigned i = 0; i < 0x300; i++) {
		unsigned const gun = i >> 8;
		float level = volts[i & 0xFF] / 4.22f;
		level = level + offsets[kind][gun];
		level = level < 0.0f ? 0.0f : level;
		level = level * gains[kind][gun] / 0.25f;
		hw.shades[gun][i & 0xFF] = (uint8_t) ((level > 1.0f ? 1.0f : level) * 255.0f);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "IN3", "IN4", "INP1", "INP2", "INP1A", "INP2A", "49WAYX", "49WAYY", "DIAL", "GUNX", "GUNY", "AN0", "AN1", "AN2", "AN3" };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(machines[i].name, arcGame.set->machine)) {
			hw.m = &machines[i];
		}
	}
	const struct ArcMemory* const rom = arcMemory("maincpu");
	const struct ArcMemory* const sound = arcMemory("soundcpu");
	if (!hw.m || !rom || !sound) {
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	bool const isDefender = hw.m->family == DEFENDER, isSecond = hw.m->family == SECOND;
	const struct ArcMemory* const extra = arcMemory(isDefender ? "banked" : "proms");
	const struct ArcMemory* const second = arcMemory("soundcpu_b");
	const struct ArcMemory* const music = arcMemory("bg:cpu");
	uint32_t const least = isDefender ? 0x3000 : isSecond ? 0x30000 : hw.m->family == BLASTERS ? 0x50000 : 0x10000;
	if (rom->size < least || sound->size < 0x10000 || (hw.m->flags & TWO_BOARDS && (!second || second->size < 0x10000)) ||
			(hw.m->flags & HAS_MUSIC && (!music || music->size < 0x80000)) || (hw.m->family == BLASTERS && (!extra || extra->size < 0x800))) {
		snprintf(problem, size, "one of this set's ROMs is too small");
		return false;
	}
	hw.rom = rom->data, hw.soundRom[0] = sound->data, hw.soundRom[1] = second ? second->data : sound->data, hw.musicRom = music ? music->data : NULL;
	hw.proms = extra ? extra->data : hw.rom, hw.romSize = isDefender && extra ? extra->size : 0;
	for (unsigned i = 0; !strcmp(arcGame.set->init, "defndjeu") && i < rom->size + hw.romSize; i++) {  // copies whose bits 0 and 7 are crossed
		uint8_t* const at = i < rom->size ? &rom->data[i] : &extra->data[i - rom->size];
		*at = (uint8_t) ((*at & 0x7E) | *at << 7 | *at >> 7);
	}
	const uint32_t* const absent = arcPort("no such port");
	for (unsigned i = 0; i < PORTS; i++) {
		const uint32_t* const port = arcPort(tags[i]);
		hw.in[i] = port == absent ? &none : port;
	}

	// Time: in units of which each processor's cycle is a whole number
	if (isSecond) {
		hw.mainUnit = hw.soundUnit = 2, hw.soundHertz = SECOND_LONG;
	} else if (!strcmp(hw.m->name, "nextcent")) {
		hw.mainUnit = 39, hw.soundUnit = 50, hw.soundHertz = 780000;
	} else {
		hw.mainUnit = 715909, hw.soundUnit = 800000, hw.soundHertz = FM_HERTZ / 4.0;
	}
	hw.bottom = hw.m->top + hw.m->height;
	hw.frame = (int64_t) hw.m->lines * BEAM * hw.mainUnit;
	for (unsigned i = 0; i < hw.m->lines; i++) {
		unsigned const line = (hw.bottom + i) % hw.m->lines;
		hw.stops[i] = (line >= hw.m->top && line < hw.bottom) || !(line & 31) || line == 240 || (isSecond && (line == 8 || line == 254));
	}
	hw.turns = (struct Turns) {
		.cpus = {
			{ runMain, &board.at[MAIN], hw.mainUnit, NULL, 0 }, { runSound, &board.at[SOUND], hw.soundUnit, NULL, 0 },
			hw.m->flags & HAS_MUSIC ? (struct TurnsCpu) { runMusic, &board.at[MUSIC], 1, NULL, 0 }
				: (struct TurnsCpu) { runOther, &board.at[OTHER], hw.soundUnit, NULL, 0 },
		},
		.count = hw.m->flags & (HAS_MUSIC | TWO_BOARDS) ? 3 : 2, .longest = hw.frame, .next = next, .happen = happen,
	};

	// Memory
	memset(&mainBus, 0, sizeof(mainBus));
	mainBus.readOther = mainRead, mainBus.writeOther = mainWrite;
	arc6809Map(&mainBus, 0, DOTS - 1, board.ram, board.ram);
	if (hw.m->flags & GUARDED) {
		mainBus.read[0xA1] = NULL;
	}
	arc6809Map(&mainBus, 0xD000, 0xFFFF, isDefender ? hw.rom : hw.rom + 0xD000, NULL);
	if (hw.m->flags & RAM_ABOVE) {
		arc6809Map(&mainBus, 0xD000, 0xDFFF, board.more, board.more);
	}
	if (isSecond) {
		arc6809Map(&mainBus, 0xC000, 0xC7FF, board.tiles, board.tiles);
	}
	memset(&musicBus, 0, sizeof(musicBus));
	musicBus.readOther = musicRead, musicBus.writeOther = musicWrite;
	for (unsigned at = 0; at < 0x2000; at += 0x800) {
		arc6809Map(&musicBus, at, at + 0x7FF, board.musicRam, board.musicRam);
	}
	for (unsigned i = 0; i < 2; i++) {
		memset(&soundBus[i], 0, sizeof(soundBus[i]));
		soundBus[i].kind = ARC_6802, soundBus[i].read = soundRead, soundBus[i].write = soundWrite;
		for (unsigned page = isSecond ? 0xE0 : 0xB0; page < 0x100; page++) {
			soundBus[i].pages[page] = hw.soundRom[i] + (page << 8);
		}
	}

	// Colors and tiles
	if (isSecond) {
		const struct ArcMemory* const tiles = arcMemory("tiles");
		if (!tiles || tiles->size < 0x6000) {
			snprintf(problem, size, "this set has no tiles");
			return false;
		}
		uint32_t const third = tiles->size / 3, count = third / 64 > 0x100 ? 0x100 : third / 64;
		hw.mask = count - 1;
		for (uint32_t i = 0; i < count * 16 * 24; i++) {
			unsigned const x = i % 24;
			uint8_t const pair = tiles->data[x / 2 % 3 * third + i / 24 * 4 + x / 6];
			hw.dots[i / 24 / 16][i / 24 % 16][x] = x & 1 ? pair & 15 : pair >> 4;
		}
		shadesLoad();
	} else {
		static const struct ArcWire wires[2] = { { 3, { 1200, 560, 330 }, 0, 0 }, { 2, { 560, 330 }, 0, 0 } };
		uint8_t levels[2][256];
		arcWires(wires, 2, levels);
		for (unsigned i = 0; i < 0x100; i++) {
			hw.colors[i] = (uint32_t) (levels[0][i & 7] << 16 | levels[0][i >> 3 & 7] << 8 | levels[1][i >> 6]);
		}
	}

	arcOutput.width = hw.m->width, arcOutput.height = hw.m->height;
	arcOutput.frameRate = (double) SECOND_LONG / (hw.m->lines * BEAM), arcOutput.soundRate = SAMPLES * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram, DOTS, 0 };
	arcWatched[0] = (struct ArcWork) { board.ram + WORK, DOTS - WORK, WORK };
	arcWatched[1] = (struct ArcWork) { board.kept, KEPT, isDefender ? 0xC400 : 0xCC00 };
	arcKept.data = board.kept, arcKept.size = isDefender ? 0x100 : KEPT;
	arcStatePart(&board, sizeof(board), loadedState);
	arcStreamPart(&tones);
	arcStreamPart(&others);
	arcStreamPart(&speech);
	arcStreamPart(&tune);
	arcStreamPart(&words);
	arcStreamPart(&notes);
	return true;
}

static void reset(void) {                                // what the watchdog does as well
	board.bank = board.sees = 0;
	mapSet();
	memset(board.blit, 0, sizeof(board.blit));
	board.remap = 0;
	remapSet();
	arc6809Reset(&board.main, &mainBus);
	piaReset(&board.pia[INPUTS], &inputsBus);
	piaReset(&board.pia[CONTROLS], &controlsBus);
	piaReset(&board.pia[VOICE], voiceBusOf(0));
	arc6801Reset(&board.sound[0], &soundBus[0]);
	if (hw.m->flags & TWO_BOARDS) {
		piaReset(&board.pia[OTHER_VOICE], &voiceBus[1]);
		arc6801Reset(&board.sound[1], &soundBus[1]);
	} else if (hw.m->flags & BALLS) {
		piaReset(&board.pia[OTHER_VOICE], &extraBus);
	}
	if (hw.m->family == SECOND) {                     // (their second lines are high from here on, and lead to one another)
		piaFirst(&board.pia[CONTROLS], &controlsBus, 1, piaLine(&board.pia[VOICE], 0));
		if (hw.m->flags & HAS_MUSIC) {
			piaReset(&board.pia[TUNES], &tunesBus);
			piaFirst(&board.pia[TUNES], &tunesBus, 1, piaLine(&board.pia[CONTROLS], 0));
			musicReset();
		}
	}
	if (hw.m->flags & TICKETS) {
		arcCoinLocks(7, 7);
	}
}

static void power(void) {
	static uint8_t before[KEPT];
	memcpy(before, board.kept, KEPT);
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, before, KEPT);
	clocksSet();
	board.command[0] = hw.m->family == SECOND ? 0xFF : 0;
	board.bark = board.ticket = FOREVER, board.mixes = (int64_t) MIXED * hw.mainUnit;
	running = CPUS;
	for (unsigned i = 0; i < PIAS; i++) {
		piaPower(&board.pia[i]);
	}
	for (unsigned i = 0; i < 2; i++) {
		arcDacPower(&board.dac[i]);
	}
	arcDacPower(&board.speech);
	arcDacPower(&board.tune);
	arcCvsdPower(&board.cvsd);
	arcCvsdPower(&board.voice);
	ym2151Power(&board.fm);
	mapSet();
	remapSet();
	arc6809Power(&board.main, &mainBus);
	arc6801Power(&board.sound[0], &soundBus[0]);
	arc6801Power(&board.sound[1], &soundBus[1]);
	if (hw.m->flags & HAS_MUSIC) {
		musicMap();
		arc6809Power(&board.music, &musicBus);
	}
	reset();
	if (hw.m->family == SECOND) {
		for (unsigned i = 0; i < PAINTS / 2; i++) {
			paintSet(i);
		}
	}
	double const loud = hw.m->family == SECOND ? 0.25 : 0.125;  // (a DAC here goes from nothing up)
	arcStreamSet(&tones, hw.soundHertz / STEPS, arcOutput.soundRate, loud);
	arcStreamSet(&others, hw.soundHertz / STEPS, arcOutput.soundRate, loud);
	arcStreamSet(&speech, hw.soundHertz / STEPS, arcOutput.soundRate, 0.8);
	arcStreamSet(&tune, (double) TUNE_HERTZ / TUNE_STEPS, arcOutput.soundRate, 0.117);
	arcStreamSet(&words, (double) TUNE_HERTZ / TUNE_STEPS, arcOutput.soundRate, 0.936);
	arcStreamSet(&notes, (double) FM_HERTZ / YM2151_SAMPLE, arcOutput.soundRate, 0.234);
	board.late = arcMameLike;                            // (MAME's screens start at a blank that nobody is told of)
}

static void frame(void) {
	clocksSet();
	hw.turns.cpus[1].early = board.early;
	if (hw.m->flags & TWO_BOARDS) {
		hw.turns.cpus[2].early = board.early;
	}
	board.at[MAIN] = paced(board.main.clock);
	board.line = 0;
	lineNext();
	turnsRun(&hw.turns, 0, hw.frame);

	int64_t const whole = hw.frame + board.early, cycles = whole / hw.soundUnit;
	bool const isTwo = hw.m->flags & TWO_BOARDS, hasMusic = hw.m->flags & HAS_MUSIC, speaks = hw.m->flags & SPEECH;
	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	tonesTo(0, cycles);
	arcStreamMix(&tones, sums, SAMPLES);
	if (isTwo) {
		tonesTo(1, cycles);
		arcStreamMix(&others, sums, SAMPLES);
	}
	if (speaks) {
		arcDacTo(&board.speech, STEPS, cycles, &speech);
		arcStreamMix(&speech, sums, SAMPLES);
	}
	if (hasMusic) {
		fmTo(fmCycles(hw.frame));
		arcDacTo(&board.tune, TUNE_STEPS, hw.frame, &tune);
		wordsTo(hw.frame);
		arcStreamMix(&notes, sums, SAMPLES);
		arcStreamMix(&tune, sums, SAMPLES);
		arcStreamMix(&words, sums, SAMPLES);
	}
	arcSoundFinish(sums, SAMPLES);

	board.main.clock -= (int64_t) hw.m->lines * BEAM * arcCpuPercent / 100;
	arc6801Frame(&board.sound[0], cycles);
	arcDacFrame(&board.dac[0], cycles);
	board.at[SOUND] -= cycles;
	if (isTwo) {
		arc6801Frame(&board.sound[1], cycles);
		arcDacFrame(&board.dac[1], cycles);
		board.at[OTHER] -= cycles;
	}
	if (speaks) {
		arcDacFrame(&board.speech, cycles);
	}
	if (hasMusic) {
		ym2151Frame(&board.fm, arcClockFrame(&board.fmClock, (uint64_t) hw.frame));
		arcDacFrame(&board.tune, hw.frame);
		board.wordsAt -= hw.frame;
		board.music.clock -= hw.frame;
		board.at[MUSIC] -= hw.frame;
	}
	board.early = (int32_t) (whole % hw.soundUnit);
	laterFrame(&board.later, hw.frame);
	board.mixes -= hw.frame;
	board.bark -= board.bark == FOREVER ? 0 : hw.frame;
	board.ticket -= board.ticket == FOREVER ? 0 : hw.frame;
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard williamsBoard = { "Williams' boards of a 6809 and a bitmap", load, unload, power, frame, mode };

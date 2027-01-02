/* Copyright (c) Aaron Giles, Couriersud, Stephane Humbert, Robbbert, Nicola Salmoria, Norbert Kehrer, David Haywood, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's galaxian/galaxian.cpp, galaxold.cpp, galaxold_m.cpp, scobra.cpp, scramble.cpp, scramble_a.cpp, scramble_m.cpp, 119.cpp and
 * galaxian_rockclim.cpp (BSD-3-Clause), and dambustr.cpp (GPL-2.0-or-later). */

// Namco's space board of 1979, and the more than a hundred boards that others made of it: a Z80 (or whatever a copy was made for), the picture of
// galaxianvideo.c, and for the sound a few circuits, or Konami's board with a Z80 and two PSGs of its own, or something else again. What is at which
// address is in galaxianmaps.c, and which board has what in galaxiansets.c.

#include "blank.h"
#include "galaxian.h"
#include "galaxiancircuits.h"
#include "galaxianmaps.h"
#include "galaxianrom.h"
#include "galaxianspeech.h"
#include "galaxiansets.h"
#include "fields.h"
#include "galaxianvideo.h"
#include "konamifilter.h"
#include "../cpu2650.h"
#include "../cpu6502.h"
#include "../dac.h"
#include "../ppi.h"
#include "../psg.h"
#include "../sn.h"

#include <stdio.h>
#include <string.h>

enum { MAIN, SOUND, THIRD, SPACES };   // the processors
enum {
	TICKS = 18432000, LINE = 1152, SIDAM_TICKS = 12000000, SIDAM_LINE = 768, LINES = 264, FIRST = 240, BLANK_LINES = 40,
	SOUNDS = 792, SIDAM_SOUNDS = 811, SOUND_RATE = 48000,
	CHIPS = 3, VOICES = 2, PAGES = 256, BANKS = 3, BANKED = 64, GAMES = 10, GAME_SIZE = 0x4000, GAME_DOTS = 0x2000, KEPT = 0x400, SN_STEPS = 2,
	TURN = 5120,               // cycles of the sound processor until its clock begins again
	BLINK = 76640256,          // fifths of a tick: 0.8316 seconds
	PATIENCE = 8, LONG_PATIENCE = 20, OLD_PATIENCE = 182,  // blanks until the watchdog barks
	NMI_CYCLES = 1024, ASKS_LINES = 8,
	SWEEP = 8, PITCH_DIAL = 12,  // the sound circuits' eight switches, then the sweep's four bits, and the pitch
	VECTOR_2650 = 3, KONAMI_HERTZ = 1789750, OBJECT_COLUMNS = 0x40, MOST_RAM = 0x800,
};

enum Banking { BANKS_NONE, BANKS_ZIGZAG, BANKS_GMGALAX, BANKS_4, BANKS_8, BANKS_GUTTANGT, BANKS_4IN1, BANKS_DKINGJRV, BANKS_CAVELON, BANKS_HAREM, BANKS_TENSPOT };
enum Asks {                    // whose lines are among those of the ports
	ASKS_SAME, ASKS_CKONGS, ASKS_AZURIAN, ASKS_KINGBALL, ASKS_4IN1, ASKS_STRATGYX, ASKS_MOONWAR, ASKS_DARKPLNT, ASKS_GMGALAX, ASKS_PICTURE, ASKS_GUARD,
};

static struct {
	struct GalaxianVideo video;
	uint8_t ram[SPACES][GALAXIAN_RAM];
	struct ArcZ80 cpu[SPACES];
	struct Arc2650 small;
	struct Arc6502 six;
	struct ArcClock clock, soundClock, stepClock;
	struct Psg psg[CHIPS];
	struct KonamiFilter filter;
	struct Sn sn;
	struct ArcDac dac[VOICES];
	struct ArcPpi ppi[CHIPS];
	struct GalaxianSpeech speech;
	int64_t due;               // when the sound processor is asked again, in ticks (for boards that do it by the picture's lines)
	uint32_t past;             // the cycles that it ran in the frames before, modulo TURN
	uint32_t random, shift[2];
	uint16_t guard;            // what the protection was told
	uint8_t guardSays;
	uint8_t asks, asking;      // the blank's interrupt is let through; it has come, and the program hasn't taken it back
	uint8_t latch, passed;     // the sound command, and what the second processor hands on to the third
	uint8_t pending, control, nmiOn, silent;
	uint8_t edges[3];          // ports whose first bit asks another processor as it falls
	uint8_t bank[BANKS];
	uint8_t chosen, pressed;   // the game, of those that have several
	uint8_t held, off;         // what waits for the PSG; and whether the PSG hears nothing
	uint8_t kings, dip;        // kingball's sound command, and the switch that it looks at
	uint8_t player, way[2], count[2], last[2];  // moonwar's dials
	uint8_t key, keys;         // harem's serial key
	uint8_t quiet, kicked;     // blanks since the watchdog was last told that all is well
	uint8_t late;
	uint8_t sweep;             // how fast the sound circuits' background tone goes up and down
	uint8_t spare[4];
} board;

struct Found {
	const struct GalaxianArea* area;
	uint16_t offset;
};
struct Space {
	const struct GalaxianMap *map, *more;       // more: what a set adds, which counts first
	uint8_t *ram, *rom;
	uint32_t romSize;
	struct Found reads[PAGES], writes[PAGES];   // of the pages that one area has to itself
};

static struct {
	const struct GalaxianMachine* m;
	const struct GalaxianSound* sound;
	struct GalaxianLook look;
	struct Space space[SPACES], ports[SPACES], own;
	const uint8_t* bank[BANKS];
	struct { uint8_t page, fetch; uint16_t offset; } banked[BANKS][BANKED];
	uint8_t bankedPages[BANKS];
	const uint32_t* port[GALAXIAN_PORTS];
	uint8_t asked[GALAXIAN_PORTS];              // the lines of each that the board itself answers
	const uint32_t* more[GAMES];                // ports that it looks at for that
	enum Asks asks;
	enum Banking banks;
	uint8_t decoded[2 * GALAXIAN_DECODED];
	uint32_t ticks, line, frame, sounds;
	uint32_t mainHertz;
	unsigned patience, dacSteps[VOICES];
	bool third, filtered, blinks, takes, holds;
	struct ArcStream* circuit;                  // of the boards that make their sounds without a processor
} hw;

static struct ArcZ80Bus buses[SPACES];
static struct Arc2650Bus smallBus;
static struct Arc6502Bus sixBus;
static struct PsgWiring wiring[CHIPS];
static struct ArcStream tones[CHIPS], konami, voices[VOICES];
static bool running[SPACES];

// --- Time ---

static bool small(void) {
	return hw.m->flags & BOARD_2650;
}

static bool six(void) {
	return hw.m->flags & BOARD_6502;
}

static bool is(enum GalaxianSounds which) {
	return hw.m->sounds == which;
}

static uint64_t timeOf(unsigned which) {   // of the innermost processor that runs, in ticks from the frame's start
	return !running[which] ? 0 : which != MAIN ? arcTicks(&board.soundClock, arcZ80Now())
		: arcTicks(&board.clock, small() ? board.small.clock : six() ? board.six.clock : arcZ80Now());
}

static uint64_t writing(void) {            // when a write of the main processor's is seen. MAME's Z80 writes three cycles early: as an access begins
	return arcMameLike && !small() && !six() && running[MAIN] ? arcTicks(&board.clock, arcZ80Now() > 3 ? arcZ80Now() - 3 : 0) : timeOf(MAIN);
}

static int lineAt(uint64_t ticks) {
	int const line = FIRST + (int) (ticks / hw.line);
	return line >= LINES ? line - LINES : line;
}

static void blinkTo(uint64_t ticks) {
	while (hw.blinks && board.video.blinkAt <= (int64_t) ticks * 5) {
		board.video.blinkAt += BLINK, board.video.blink++;
	}
}

static void draw(void) {                   // the picture up to the beam, with the line that it is on
	uint64_t const ticks = writing();
	int const line = lineAt(ticks);
	blinkTo(ticks);
	if (line < FIRST) {
		galaxianVideoTo(line + 1);
	}
}

static void mainTo(uint64_t ticks) {
	int64_t const until = ticks < hw.frame || hw.m->flags & BOARD_RATED ? arcCycles(&board.clock, ticks) : blankCycles(&board.clock, ticks, hw.ticks);
	running[MAIN] = true;
	if (small()) {
		arc2650Run(&board.small, &smallBus, until);
	} else if (six()) {
		arc6502Run(&board.six, &sixBus, until);
	} else {
		arcZ80Run(&board.cpu[MAIN], &buses[MAIN], until);
	}
	running[MAIN] = false;
}

static void otherTo(unsigned which, uint64_t ticks) {
	if ((which == SOUND ? hw.sound->processor != 0 : hw.third) && !running[which]) {
		running[which] = true;
		arcZ80Run(&board.cpu[which], &buses[which], arcCycles(&board.soundClock, ticks));
		running[which] = false;
	}
}

// --- The sound chips ---

static void psgUpTo(unsigned n, uint64_t ticks) {
	int64_t const step = arcCycles(&board.stepClock, ticks);
	if (hw.filtered && n < KONAMI_PSGS) {
		konamiFilterTo(&board.filter, &board.psg[n], n, step);
	} else {
		psgTo(&board.psg[n], &wiring[n], step, &tones[n]);
	}
}

static void psgTell(unsigned which, unsigned n, bool data, uint8_t value) {
	if (data) {
		psgUpTo(n, timeOf(which));
		psgWrite(&board.psg[n], &wiring[n], value);
	} else {
		psgAddress(&board.psg[n], value);
	}
}

static struct Wire { uint8_t line, unless, chip, data; } const wires[3][6] = {   // which address lines select what
	{ { 0x10, 0, 1, 0 }, { 0x20, 0x10, 1, 1 }, { 0x40, 0, 0, 0 }, { 0x80, 0x40, 0, 1 } },                                      // Konami's
	{ { 0x40, 0, 0, 1 }, { 0x80, 0x40, 0, 0 } },                                                                               // frogger's
	{ { 0x04, 0, 2, 0 }, { 0x08, 0, 2, 1 }, { 0x10, 0, 1, 0 }, { 0x20, 0, 1, 1 }, { 0x40, 0, 0, 0 }, { 0x80, 0, 0, 1 } },      // scorpion's
};

static void dacTell(unsigned which, unsigned n, uint8_t data) {
	(void) which;
	arcDacTo(&board.dac[n], hw.dacSteps[n], arcZ80Now(), &voices[n]);
	arcDacWrite(&board.dac[n], data);
}

static void noise(unsigned which, uint8_t data) {  // a switch of the sound circuits
	static const int nodes[8] = { GAL_INP_FS1, GAL_INP_FS2, GAL_INP_FS3, GAL_INP_HIT, 0, GAL_INP_FIRE, GAL_INP_VOL1, GAL_INP_VOL2 };
	if (!hw.circuit) {
		return;
	}
	int64_t const now = (int64_t) timeOf(MAIN);
	if (which == PITCH_DIAL) {
		arcDiscreteWrite(now, GAL_INP_PITCH, data);
	} else if (which >= SWEEP) {
		uint8_t const bit = (uint8_t) (1 << (which & 3)), is = (uint8_t) (data & 1 ? board.sweep | bit : board.sweep & ~bit);
		if (is != board.sweep) {
			board.sweep = is;
			arcDiscreteWrite(now, GAL_INP_BG_DAC, is);
		}
	} else if (nodes[which & 7]) {
		arcDiscreteWrite(now, nodes[which & 7], data & 1);
	}
}

static uint8_t timer(bool crossed) {       // the sound board's clock, at which its program looks
	static const uint8_t older[10] = { 0x00, 0x10, 0x20, 0x30, 0x40, 0x90, 0xA0, 0xB0, 0xA0, 0xD0 };
	unsigned const cycles = (unsigned) ((board.past + (uint64_t) arcZ80Now()) % TURN);
	unsigned const half = cycles % (TURN / 2) * 8;
	uint8_t const is = hw.m->flags & BOARD_OLD ? older[cycles / 512]
		: (uint8_t) ((cycles >= TURN / 2) << 7 | (half >> 14 & 1) << 6 | (half >> 13 & 1) << 5 | (half >> 11 & 1) << 4 | 0x0E);
	return crossed ? (uint8_t) ((is & 0xD7) | (is >> 5 & 1) << 3 | (is >> 3 & 1) << 5) : is;
}

static uint8_t command(void) {             // the sound processor reads it
	board.pending = 0;
	board.cpu[SOUND].irq &= !hw.takes;
	return board.latch;
}

static void commandIs(uint8_t data) {
	otherTo(SOUND, timeOf(MAIN));
	board.latch = data;
	if (is(BOARD_JUNGSUB)) {
		board.cpu[SOUND].nmi |= !board.pending;
	} else if (is(BOARD_119)) {
		board.cpu[SOUND].irq = 1;
	}
	board.pending = 1;
}

static void controlIs(unsigned kind, uint8_t data) {
	otherTo(SOUND, timeOf(MAIN));
	if (kind || ((board.control & 8) && !(data & 8))) {
		board.cpu[SOUND].irq = 1;
	}
	board.control = data;
	board.silent = hw.sound->mutes && (data & 0x10);
}

static uint8_t portValue(unsigned n);

static uint8_t pinsIn(unsigned n, unsigned port) {
	switch (hw.sound->pins[n][port]) {
	case PINS_LATCH: case PINS_TAKEN: return command();
	case PINS_TIMER: return timer(false);
	case PINS_CROSSED: return timer(true);
	case PINS_SWITCHES: return portValue(5);
	default: return 0xFF;
	}
}

static uint8_t pinsIn0(unsigned port) {
	return pinsIn(0, port);
}

static uint8_t pinsIn1(unsigned port) {
	return pinsIn(1, port);
}

static bool falls(unsigned n, uint8_t data) {
	bool const fell = (board.edges[n] & 1) && !(data & 1);
	board.edges[n] = data;
	return fell;
}

static void pinsOut0(unsigned port, uint8_t data) {  // monsterz: the second processor asks the first
	if (port && is(BOARD_MONSTERZ) && falls(0, data)) {
		board.cpu[MAIN].irq = 1;
	} else if (is(PSG_MSHUTTLE)) {
		galaxianSpeechWrite(timeOf(MAIN), port ? PLAYER_AGAIN : PLAYER_FROM, data);
	}
}

static void pinsOut1(unsigned port, uint8_t data) {  // the second processor tells the third
	if (hw.third) {
		otherTo(THIRD, timeOf(SOUND));
		if (!port) {
			board.passed = data;
		} else if (falls(1, data)) {
			board.cpu[THIRD].irq = 1;
		}
	}
}

static void pinsOut2(unsigned port, uint8_t data) {
	if (is(BOARD_SCORPION) || is(BOARD_HAREM)) {
		galaxianSpeechWrite(timeOf(SOUND), port ? SPEECH_LINES : SPEECH_DATA, data);
	}
}

// --- What the boards themselves put on the ports' lines ---

static uint8_t dial(void) {                // moonwar: how many bars of the wheel have passed, and which way the last one went
	uint8_t const player = board.player;
	uint8_t const at = (uint8_t) *hw.more[player];
	int const moved = (int8_t) (at - board.last[player]);
	board.way[player] = moved < 0 ? 0 : moved ? 0x10 : board.way[player];
	board.count[player] = (uint8_t) ((board.count[player] + (moved < 0 ? -moved : moved)) & 0xF);
	board.last[player] = at;
	return board.count[player] | board.way[player];
}

static bool inBlank(void) {
	return timeOf(MAIN) < (uint64_t) BLANK_LINES * hw.line;
}

static uint8_t answer(unsigned n) {
	static const uint8_t places[64] = {    // darkplnt's wheel, by its place
		0x03, 0x02, 0x00, 0x01, 0x21, 0x20, 0x22, 0x23, 0x33, 0x32, 0x30, 0x31, 0x11, 0x10, 0x12, 0x13, 0x17, 0x16, 0x14, 0x15, 0x35, 0x34, 0x36, 0x37,
		0x3F, 0x3E, 0x3C, 0x3D, 0x1D, 0x1C, 0x1E, 0x1F, 0x1B, 0x1A, 0x18, 0x19, 0x39, 0x38, 0x3A, 0x3B, 0x2B, 0x2A, 0x28, 0x29, 0x09, 0x08, 0x0A, 0x0B,
		0x0F, 0x0E, 0x0C, 0x0D, 0x2D, 0x2C, 0x2E, 0x2F, 0x27, 0x26, 0x24, 0x25, 0x05, 0x04, 0x06, 0x07,
	};
	uint8_t const first = hw.more[0] ? (uint8_t) *hw.more[0] : 0;
	switch (hw.asks) {
	case ASKS_CKONGS: return n == 2 ? (uint8_t) (first << 1) : first;
	case ASKS_AZURIAN: return n == 1 ? (uint8_t) (first << 6) : (uint8_t) (first << 1);
	case ASKS_KINGBALL:
		if (!n) {
			return first >> (board.dip & 7) & 1 ? 0xFF : 0;
		}
		board.random = 1664525 * board.random + 1013904223;
		return board.random >> 16 & 1 ? 0xFF : 0;
	case ASKS_4IN1: return (uint8_t) *hw.more[board.chosen & 3];
	case ASKS_STRATGYX: return n == 2 ? (uint8_t) (*hw.port[4] << 1) : (uint8_t) (*hw.port[4] >> 2);
	case ASKS_MOONWAR: return dial();
	case ASKS_DARKPLNT: return (uint8_t) (places[first >> 2] << 2);
	case ASKS_GMGALAX: return (uint8_t) *hw.more[(board.chosen & 1) * 3 + n];
	case ASKS_PICTURE: return inBlank() ? 0 : 0xFF;
	case ASKS_GUARD: return board.guardSays & 0x80 ? 0xFF : 0;
	default: return first;
	}
}

static uint8_t portValue(unsigned n) {
	uint8_t const data = (uint8_t) *hw.port[n], asked = hw.asked[n];
	return asked ? (uint8_t) ((data & ~asked) | (answer(n) & asked)) : data;
}

// --- The programs' checks that they are on their own boards ---

static void guardTold(uint8_t data) {      // a chip that takes four bits at a time and answers by those before
	board.guard = (uint16_t) (board.guard << 4 | (data & 0xF));
	unsigned const one = board.guard >> 8 & 0xF, other = board.guard >> 4 & 0xF;
	switch (board.guard & 0xF) {
	case 0x6: board.guardSays ^= 0x80; break;
	case 0x9: board.guardSays = (uint8_t) ((one == 0xF ? 0xF : one + 1) << 4); break;
	case 0xA: board.guardSays = 0; break;
	case 0xB: board.guardSays = (uint8_t) ((other > one ? other - one : 0) << 4); break;
	case 0xF: board.guardSays = (uint8_t) ((one > other ? one - other : 0) << 4); break;
	default: break;
	}
}

static uint8_t ones(uint16_t of) {
	uint8_t n = 0;
	for (; of; of &= (uint16_t) (of - 1)) {
		n++;
	}
	return n;
}

static uint16_t mainPc(void) {
	return small() ? board.small.pc : arcZ80Pc();
}

static uint8_t guardSays(unsigned which, uint16_t offset) {
	static const struct { uint8_t which, says; uint16_t pc; } answers[] = {
		{ BY_SCRAMBLB1, 0x80, 0x01DA }, { BY_SCRAMBLB2, 0x90, 0x01CA }, { BY_DRIVFRCG, 1, 0x002E }, { BY_DRIVFRCG, 1, 0x0297 }, { BY_HEXPOOLA, 1, 0x0031 },
		{ BY_BULLSDRT, 1, 0x009B }, { BY_BULLSDRT, 1, 0x6B58 }, { BY_HNCHOLMS, 1, 0x002B }, { BY_HNCHOLMS, 1, 0x0A27 }, { BY_TRIPLEP1, 0xFF, 0x015A },
		{ BY_TRIPLEP1, 0x05, 0x0886 }, { BY_TRIPLEP2, 0x04, 0x015D }, { BY_CHECKMAJ, 0xF5, 0x0F15 }, { BY_CHECKMAJ, 0x7C, 0x0F8F }, { BY_CHECKMAJ, 0x7C, 0x10B3 },
		{ BY_CHECKMAJ, 0xAA, 0x10F1 }, { BY_CHECKMAJ, 0xAA, 0x1402 },
	};
	if (which == BY_JUMPBUG) {
		return offset == 0x114 ? 0x4F : offset == 0x118 ? 0xD3 : offset == 0x214 ? 0xCF : offset == 0x235 ? 0x02 : 0xFF;
	}
	uint16_t const pc = mainPc();
	for (unsigned i = 0; i < sizeof(answers) / sizeof(*answers); i++) {
		if (answers[i].which == which && answers[i].pc == pc) {
			return answers[i].says;
		}
	}
	return 0;
}

static uint8_t answerOfPpi(void) {         // what the second one's port C reads
	switch (hw.m->answer) {
	case ANSWER_SWITCHES: return portValue(3);
	case ANSWER_THEEND: return board.guardSays;
	case ANSWER_SCRAMMR: {
		uint16_t const pc = mainPc();
		return pc == 0x012E || pc == 0x01CA || pc == 0x0C3C ? 0x90 : pc == 0x0BF1 ? 0xA0 : 0;
	}
	case ANSWER_SCORPION: return ones(board.guard & 0xCE29);
	case ANSWER_RESCUEB: return 0xFC;
	default: return 0;
	}
}

// --- The PPIs ---

static void ppiOut(unsigned chip, unsigned port, uint8_t data) {
	if (chip == 1 && !port) {
		commandIs(data);
	} else if (chip == 1 && port == 1) {
		controlIs(0, data);
	} else if (chip == 1 && (hw.m->answer == ANSWER_THEEND || hw.m->answer == ANSWER_SCRAMMR)) {
		guardTold(data);
	} else if (chip == 1 && hw.m->answer == ANSWER_SCORPION) {
		board.guard = data & 0x20 ? board.guard : 0;
		board.guard = data & 0x10 ? board.guard : (uint16_t) (board.guard << 1 | (~ones(board.guard & 0xCE29) & 1));
	} else if (!chip && port == 2) {
		board.player = !(data & 0x10);
	} else if (chip == 2 && port == 2 && is(BOARD_MONSTERZ) && falls(2, data)) {
		board.cpu[SOUND].irq = 1;          // the third processor asks the second
	}
}

static void ppiAll(unsigned chip) {
	for (unsigned port = 0; port < 3; port++) {
		ppiOut(chip, port, arcPpiPins(&board.ppi[chip], port, 0xFF));
	}
}

static void ppiWrite(unsigned chip, unsigned at, uint8_t data) {
	static const uint8_t inputs[3] = { 0x10, 0x02, 0 };
	struct ArcPpi* const p = &board.ppi[chip];
	arcPpiWrite(p, at, data);
	if (at == 3 && (data & 0x80)) {
		ppiAll(chip);
	} else if (at >= 2) {
		ppiOut(chip, 2, arcPpiPins(p, 2, 0xFF));
	} else if (!(p->control & inputs[at])) {
		ppiOut(chip, at, data);
	}
}

static uint8_t ppiRead(unsigned chip, unsigned at) {
	uint8_t const outside = at == 3 ? 0 : !chip ? portValue(at) : chip == 1 ? (at == 2 ? answerOfPpi() : 0) : at ? 0 : board.passed;
	return arcPpiRead(&board.ppi[chip], at, outside);
}

static unsigned ppiRegister(unsigned way, uint16_t offset) {
	return way == 5 ? (offset >> 2 & 2) | (offset >> 1 & 1) : offset >> way & 3;
}

static struct { uint16_t line[2]; uint8_t shift, turned; } const ppiWires[4] = {  // both at once: the address lines that select each
	{ { 0x0100, 0x0200 }, 0, 0 }, { { 0x2000, 0x1000 }, 1, 0 }, { { 0x1000, 0x2000 }, 3, 0 }, { { 0x0100, 0x0200 }, 0, 1 },
};

static uint8_t turn(uint8_t data) {        // its bits the other way round
	data = (uint8_t) (data >> 4 | data << 4);
	data = (uint8_t) ((data >> 2 & 0x33) | (data & 0x33) << 2);
	return (uint8_t) ((data >> 1 & 0x55) | (data & 0x55) << 1);
}

// --- What is at an address ---

static struct Found look(const struct Space* s, uint16_t at, bool writes) {
	const struct GalaxianMap* map = s->more;
	const struct GalaxianArea* a = map ? galaxianArea(map, at, writes) : NULL;
	if (!a) {
		map = s->map, a = galaxianArea(map, at, writes);
	}
	return (struct Found) { a, a ? galaxianOffset(map, a, at) : at };
}

static uint8_t* memory(unsigned which, unsigned kind, unsigned from, uint16_t offset) {  // NULL for what has to be asked
	const struct Space* const s = &hw.space[which];
	uint32_t const at = (uint32_t) from + offset;
	switch (kind) {
	case ROM: return at < s->romSize ? s->rom + at : NULL;
	case DECODED: return at < sizeof(hw.decoded) ? hw.decoded + at : NULL;
	case RAM: return board.ram[which] + (at & (GALAXIAN_RAM - 1));
	case VIDEO: return board.video.codes + (at & 0x3FF);
	case OBJECT: return board.video.objects + (at & 0x3FF);
	case BANK: return from < BANKS && hw.bank[from] ? (uint8_t*) hw.bank[from] + offset : NULL;
	default: return NULL;
	}
}

// A page that is memory all through is read by the processor itself, and RAM is written so too. What is seen in the picture isn't.
static void spaceLay(unsigned which) {
	struct Space* const s = &hw.space[which];
	for (unsigned page = 0; page < PAGES; page++) {
		for (unsigned writes = 0; writes < 2; writes++) {
			struct Found const first = look(s, (uint16_t) (page << 8), writes);
			bool even = first.area != NULL, whole = true;
			for (unsigned i = 1; i < 0x100 && whole; i++) {
				struct Found const next = look(s, (uint16_t) (page << 8 | i), writes);
				whole = next.area == first.area, even = even && next.offset == first.offset + i;
			}
			(writes ? s->writes : s->reads)[page] = whole && even ? first : (struct Found) { NULL, 0 };
			unsigned const kind = whole && even ? writes ? first.area->writes : first.area->reads : NONE;
			unsigned const from = kind == NONE ? 0 : writes ? first.area->to : first.area->from;
			uint8_t* m = !writes || kind == RAM ? memory(which, kind, from, first.offset) : NULL;
			m = m && memory(which, kind, from, (uint16_t) (first.offset + 0xFF)) == m + 0xFF ? m : NULL;
			if (which == MAIN && small()) {
				if (page < PAGES / 2) {
					*(writes ? (const uint8_t**) &smallBus.write[page] : &smallBus.read[page]) = m;
				}
			} else if (which == MAIN && six()) {
				*(writes ? (const uint8_t**) &sixBus.write[page] : &sixBus.read[page]) = m;
			} else if (writes) {
				buses[which].write[page] = m;
			} else {
				buses[which].read[page] = m;
			}
			if (kind == BANK && from < BANKS && hw.bankedPages[from] < BANKED) {
				unsigned const n = hw.bankedPages[from]++;
				hw.banked[from][n].page = (uint8_t) page, hw.banked[from][n].fetch = 0, hw.banked[from][n].offset = first.offset;
			}
		}
	}
}

static void opcodesLay(void) {             // where opcodes are encrypted apart from data
	struct Space const s = { .map = &galaxianMaps[hw.m->opcodes] };
	for (unsigned page = 0; page < PAGES; page++) {
		struct Found const f = look(&s, (uint16_t) (page << 8), false);
		if (f.area) {
			buses[MAIN].fetch[page] = memory(MAIN, f.area->reads, f.area->from, f.offset);
			if (f.area->reads == BANK && f.area->from < BANKS && hw.bankedPages[f.area->from] < BANKED) {
				unsigned const n = hw.bankedPages[f.area->from]++;
				hw.banked[f.area->from][n].page = (uint8_t) page, hw.banked[f.area->from][n].fetch = 1, hw.banked[f.area->from][n].offset = f.offset;
			}
		}
	}
}

static void bankTo(unsigned n, const uint8_t* from) {
	hw.bank[n] = from;
	for (unsigned i = 0; i < hw.bankedPages[n]; i++) {
		*(hw.banked[n][i].fetch ? &buses[MAIN].fetch[hw.banked[n][i].page] : &buses[MAIN].read[hw.banked[n][i].page]) = from + hw.banked[n][i].offset;
	}
}

static void banksLay(void) {               // by the numbers in the state
	const uint8_t* const rom = hw.space[MAIN].rom;
	unsigned const n = board.bank[0];
	switch (hw.banks) {
	case BANKS_ZIGZAG: bankTo(0, rom + 0x2000 + 0x1000 * (n & 1)), bankTo(1, rom + 0x2000 + 0x1000 * (~n & 1)); break;
	case BANKS_GMGALAX: bankTo(0, rom + 0x4000 * (board.chosen & 1)); break;
	case BANKS_4: bankTo(0, rom + 0x4000 * (n & 3)); break;
	case BANKS_8: bankTo(0, rom + 0x4000 * (n & 7)); break;
	case BANKS_GUTTANGT: bankTo(0, rom + 0x2000 + 0x2000 * (n & 1)); break;
	case BANKS_4IN1: bankTo(0, rom + 0x10000 + 0x4000 * (board.chosen & 3)); break;
	case BANKS_DKINGJRV: bankTo(0, rom + (n & 1 ? 0x4000 : 0x8000)), bankTo(1, rom + (n & 1 ? 0x6000 : 0xA000)); break;
	case BANKS_CAVELON: bankTo(0, rom + 0x10000 * (n & 1)); break;
	case BANKS_HAREM: bankTo(0, hw.decoded + n % 3 * 0x2000), bankTo(2, hw.decoded + 0x6000 + n % 3 * 0x2000); break;
	case BANKS_TENSPOT: {
		char tag[16];
		snprintf(tag, sizeof(tag), "game_%u_cpu", board.chosen % GAMES);
		const struct ArcMemory* const game = arcMemory(tag);
		bankTo(0, game && game->size >= GAME_SIZE ? game->data : rom);
		break;
	}
	default: break;
	}
}

static bool banksLoad(void) {              // how they are chosen, and whether the ROM has them all
	static const struct { const char* machine; enum Banking how; uint32_t size; } kinds[] = {
		{ "zigzag", BANKS_ZIGZAG, 0x4000 }, { "gmgalax", BANKS_GMGALAX, 0x8000 }, { "fourplay", BANKS_4, 0x10000 }, { "videight", BANKS_8, 0x20000 },
		{ "guttangt", BANKS_GUTTANGT, 0x6000 }, { "_4in1", BANKS_4IN1, 0x20000 }, { "dkingjrv", BANKS_DKINGJRV, 0xC000 }, { "dingov", BANKS_DKINGJRV, 0xC000 },
		{ "junglekv", BANKS_DKINGJRV, 0xC000 }, { "cavelon", BANKS_CAVELON, 0x14000 }, { "harem", BANKS_HAREM, 0 }, { "tenspot", BANKS_TENSPOT, 0x4000 },
	};
	for (unsigned i = 0; i < sizeof(kinds) / sizeof(*kinds); i++) {
		if (!strcmp(hw.m->name, kinds[i].machine)) {
			hw.banks = kinds[i].how;
			return hw.space[MAIN].romSize >= kinds[i].size;
		}
	}
	return true;
}

static void gameTo(unsigned n) {           // tenspot: another of its games, with tiles and colors of its own
	char tag[16];
	board.chosen = (uint8_t) (n % GAMES);
	snprintf(tag, sizeof(tag), "game_%u_temp", board.chosen);
	const struct ArcMemory *const dots = arcMemory(tag), *const gfx1 = arcMemory("gfx1"), *const gfx2 = arcMemory("gfx2");
	snprintf(tag, sizeof(tag), "game_%u_prom", board.chosen);
	const struct ArcMemory* const prom = arcMemory(tag);
	if (dots && dots->size >= GAME_DOTS && gfx1 && gfx1->size >= GAME_DOTS && gfx2 && gfx2->size >= GAME_DOTS && prom) {
		memcpy(gfx1->data, dots->data, GAME_DOTS);
		memcpy(gfx2->data, dots->data, GAME_DOTS);
		galaxianVideoDots(gfx1, gfx2);
		galaxianVideoColors(prom->data, prom->size);
	}
	banksLay();
}

// --- Reading and writing ---

static uint8_t areaRead(unsigned which, const struct Space* s, struct Found f, uint16_t at);
static void areaWrite(unsigned which, const struct Space* s, struct Found f, uint16_t at, uint8_t data);

static uint8_t spaceRead(unsigned which, uint16_t at) {
	const struct Space* const s = &hw.space[which];
	struct Found f = s->reads[at >> 8];
	if (f.area) {
		f.offset = (uint16_t) (f.offset + (at & 0xFF));
	} else {
		f = look(s, at, false);
	}
	return areaRead(which, s, f, at);
}

static void spaceWrite(unsigned which, uint16_t at, uint8_t data) {
	const struct Space* const s = &hw.space[which];
	struct Found f = s->writes[at >> 8];
	if (f.area) {
		f.offset = (uint16_t) (f.offset + (at & 0xFF));
	} else {
		f = look(s, at, true);
	}
	areaWrite(which, s, f, at, data);
}

static uint8_t cavelonRead(uint16_t offset) {  // whatever is done from 8000 on turns the bank
	board.bank[0] ^= 1;
	banksLay();
	return (offset & 0xFFFC) == 0x100 ? ppiRead(0, offset & 3) : (offset & 0xFFFC) == 0x200 ? ppiRead(1, offset & 3) : 0xFF;
}

static uint8_t otherRead(unsigned which, unsigned what, uint16_t offset) {
	switch (what) {
	case IS_ROWS: return board.video.rows[offset & 0x1F];
	case IS_TEN_SWITCHES: return (uint8_t) *hw.more[board.chosen % GAMES];
	case IS_SHIFTER1: {
		uint32_t const s = board.shift[0] ^ 0x40050;
		return (uint8_t) ((s >> 7 & 1) << 7 | (s >> 18 & 1) << 6 | (s & 1) << 5 | (s >> 1 & 1) << 4 | (s >> 4 & 1) << 3
			| (s >> 6 & 1) << 2 | (s >> 5 & 1) << 1 | (s >> 3 & 1));
	}
	case IS_SHIFTER2: {
		uint32_t const s = board.shift[1] ^ 0x188;
		return (uint8_t) ((s >> 14 & 1) << 7 | (s >> 5 & 1) << 6 | (s >> 8 & 1) << 5 | (s >> 3 & 1) << 4 | (s >> 7 & 1) << 3
			| (s >> 4 & 1) << 2 | (s >> 2 & 1) << 1 | (s >> 1 & 1));
	}
	case IS_SFX: return offset & 4 ? ppiRead(2, offset & 3) : 0xFF;
	case IS_SUPERBIK: return board.held;
	case IS_LOWER: return spaceRead(which, (uint16_t) (0x1000 + offset));
	case IS_ROCK: return board.video.rock[offset & (GALAXIAN_ROCK - 1)];
	case IS_CAVELON: return cavelonRead(offset);
	case IS_COLUMN_BANKS: return offset < sizeof(board.video.columns) && hw.banks != BANKS_HAREM ? board.video.columns[offset] : board.video.harem;
	case IS_TALKER: return galaxianSpeechAnswer(timeOf(which));
	case IS_SBHOEI_BUSY: return galaxianSpeechAnswer(timeOf(which));
	default: return 0;
	}
}

static uint8_t areaRead(unsigned which, const struct Space* s, struct Found f, uint16_t at) {
	const struct GalaxianArea* const a = f.area;
	uint8_t const nothing = s->map->high ? 0xFF : 0;
	(void) at;
	if (!a) {
		return nothing;
	}
	const uint8_t* const m = memory(which, a->reads, a->from, f.offset);
	if (m) {
		return *m;
	}
	switch (a->reads) {
	case PORT: return portValue(a->from);
	case BITS: return portValue(a->from) >> (f.offset & 7) & 1;
	case WATCHDOG:
		board.quiet = 0, board.kicked = 1;
		return nothing;
	case PPI: return ppiRead(a->from & 0xF, ppiRegister(a->from >> 4, f.offset));
	case PPIS: {
		unsigned const way = a->from & 3, r = f.offset >> ppiWires[way].shift & 3;
		uint8_t data = 0xFF;
		for (unsigned chip = 0; chip < 2; chip++) {
			data &= f.offset & ppiWires[way].line[chip] ? ppiRead(chip, r) : 0xFF;
		}
		return ppiWires[way].turned ? turn(data) : data;
	}
	case PSG: return board.off ? 0xFF : psgRead(&board.psg[a->from], &wiring[a->from]);
	case PSGS: {
		uint8_t data = 0xFF;
		for (unsigned i = 0; i < 6; i++) {
			const struct Wire* const w = &wires[a->from % 3][i];
			data &= w->data && (f.offset & w->line) ? psgRead(&board.psg[w->chip], &wiring[w->chip]) : 0xFF;
		}
		return data;
	}
	case LATCH: return command();
	case TIMER: return timer(false);
	case GUARD: return guardSays(a->from, f.offset);
	case VALUE: return (uint8_t) a->from;
	case OTHER: return otherRead(which, a->from, f.offset);
	default: return nothing;
	}
}

static void tileBank(unsigned n, uint8_t data) {
	if (board.video.bank[n] != data) {
		draw();
		board.video.bank[n] = data;
	}
}

static void bankIs(unsigned n, uint8_t to) {
	board.bank[n] = to;
	banksLay();
}

static void manyBanks(unsigned what, uint16_t offset, uint8_t data) {  // fourplay's and videight's: a bank of the program and those of its tiles
	static const uint8_t tiles[8] = { 0, 10, 2, 8, 1, 9, 4, 11 }, third[8] = { 8, 12, 8, 14, 8, 13, 8, 15 };
	uint8_t* const bank = board.video.bank;
	draw();
	if (what == IS_FOURPLAY) {
		bank[4] = (uint8_t) (((bank[4] & (2 - offset)) | data << offset) & 3);
		bank[0] = bank[4] == 3;
		bankIs(0, bank[4]);
	} else if (what == IS_VIDEIGHT1) {
		if (offset == 2) {
			galaxianVideoStars(data & 1, lineAt(writing()), (int) (writing() % hw.line));
		} else {
			bank[4] = (uint8_t) (((bank[4] & (6 - offset)) | data << ((offset + 1) >> 1)) & 7);
			bank[0] = tiles[bank[4]];
			bankIs(0, bank[4]);
		}
	} else if (data < 2) {
		if (bank[4] == 3) {
			bank[3] = (uint8_t) (((bank[3] & ~(1u << offset)) | (unsigned) data << offset) & 7);
			bank[0] = third[bank[3]];
		} else if (offset == 2 && (bank[4] == 2 || bank[4] == 6)) {
			bank[0] = (uint8_t) (data + (bank[4] == 2 ? 2 : 4));
		}
	}
}

static void haremKey(uint8_t bit) {        // four bits that come one after another choose its bank
	board.key = (uint8_t) (board.key >> 1 | (bit & 1) << 3);
	if (++board.keys == 4) {
		bankIs(0, board.key == 9 ? 1 : board.key == 0xA ? 2 : 0);
		board.key = board.keys = 0;
	}
}

static void rockDraw(void) {
	if (!arcMameLike) {                    // (MAME has the lines above the beam's moved as well)
		draw();
	}
}

static void otherWrite(unsigned which, unsigned what, uint16_t offset, uint8_t data) {
	switch (what) {
	case IS_SN:
		snTo(&board.sn, SN_STEPS, arcCycles(&board.stepClock, timeOf(which)), &tones[0]);
		snWrite(&board.sn, data);
		break;
	case IS_ZIGZAG_PSG:                    // the address says it all
		if ((offset & 0x300) == 0x100) {
			board.held = (uint8_t) offset;
		} else if (!(offset & 0x300) && (offset & 1)) {
			psgTell(which, 0, !(offset & 2), board.held);
		}
		break;
	case IS_ZIGZAG_BANKS: case IS_GUTTANGT: bankIs(0, data & 1); break;
	case IS_DKINGJR: bankIs(0, data & 1); break;
	case IS_ROWS:
		draw();
		board.video.rows[offset & 0x1F] = data;
		break;
	case IS_SHUTTLE_PSG: board.off = data & 1; break;
	case IS_SAMPLE_START: galaxianSpeechWrite(timeOf(which), PLAYER_RUNS, data); break;
	case IS_SAMPLE_RATE: galaxianSpeechWrite(timeOf(which), PLAYER_RATE, data); break;
	case IS_SAMPLE_VOLUME: galaxianSpeechWrite(timeOf(which), PLAYER_VOLUME, data); break;
	case IS_SPEECH: case IS_SBHOEI: galaxianSpeechWrite(timeOf(which), SPEECH_WORD, data); break;
	case IS_SHUTTLE_ADDRESS: case IS_SHUTTLE_DATA:
		if (!board.off) {
			psgTell(which, 0, what == IS_SHUTTLE_DATA, data);
		}
		break;
	case IS_FOURPLAY: case IS_VIDEIGHT1: case IS_VIDEIGHT2: manyBanks(what, offset, data); break;
	case IS_SHIFTER1:
		otherTo(SOUND, timeOf(MAIN));
		board.shift[0] = board.shift[0] << 8 | data;
		break;
	case IS_SHIFTER2: board.shift[1] = board.shift[1] << 8 | data; break;
	case IS_KINGBALL1: board.kings = (uint8_t) ((board.kings & 0xFE) | (data & 1)); break;
	case IS_KINGBALL2:
		board.kings = (uint8_t) ((board.kings & 0xFD) | (data & 1) << 1);
		commandIs(board.kings | 0xF0);
		break;
	case IS_KINGBALL3: board.dip = data; break;
	case IS_DAC: dacTell(which, 0, is(BOARD_KINGBALL) ? data & 0xF0 : data); break;
	case IS_SFX:
		if (offset & 4) {
			ppiWrite(2, offset & 3, data);
		}
		if (offset & 0x10) {
			dacTell(which, 0, data);
		}
		break;
	case IS_BANKS: tileBank(0, data & 3), tileBank(1, data >> 2 & 3); break;
	case IS_BANK_0: case IS_BANK_1: board.video.bank[what == IS_BANK_1] = data; break;
	case IS_FOURIN1:
		board.chosen = data & 3;
		tileBank(0, board.chosen);
		banksLay();
		break;
	case IS_SUPERBIK: board.held = (uint8_t) (data << 4); break;
	case IS_COLUMN_BANKS:
		draw();
		*(offset < sizeof(board.video.columns) && hw.banks != BANKS_HAREM ? &board.video.columns[offset] : &board.video.harem) = data;
		break;
	case IS_LOWER: spaceWrite(which, (uint16_t) (0x1000 + offset), data); break;
	case IS_HAREM_BIT: board.held = data & 1; break;
	case IS_HAREM_CLK:
		if ((data & 1) && !board.pressed) {
			haremKey(board.held);
		}
		board.pressed = data & 1;
		break;
	case IS_HAREM_RST: board.key = board.keys = 0; break;
	case IS_DAM_COLORS: draw(), board.video.damColors = data; break;
	case IS_DAM_SPLIT: draw(), board.video.damSplit = data; break;
	case IS_K119:
		draw();
		board.video.k119 = data, board.video.flipX = data & 1, board.video.flipY = data >> 1 & 1;
		break;
	case IS_K119_NMI: board.nmiOn = data >> 6 & 1; break;
	case IS_ROCK:
		rockDraw();
		board.video.rock[offset & (GALAXIAN_ROCK - 1)] = data;
		break;
	case IS_ROCK_SCROLL: {
		uint16_t* const to = offset & 2 ? &board.video.rockY : &board.video.rockX;
		rockDraw();
		*to = (uint16_t) (offset & 1 ? (*to & 0xFF) | data << 8 : (*to & 0xFF00) | data);
		break;
	}
	case IS_COMMAND:
		commandIs(data);
		board.cpu[SOUND].nmi = 1;
		break;
	case IS_SHOT_COLOR: board.video.shotColor = data & 1; break;
	case IS_CAVELON:
		board.bank[0] ^= 1;
		banksLay();
		if ((offset & 0xFFFC) == 0x100 || (offset & 0xFFFC) == 0x200) {
			ppiWrite((offset & 0xFFFC) == 0x200, offset & 3, data);
		}
		break;
	default: break;
	}
}

static void areaWrite(unsigned which, const struct Space* s, struct Found f, uint16_t at, uint8_t data) {
	const struct GalaxianArea* const a = f.area;
	struct GalaxianVideo* const v = &board.video;
	(void) s, (void) at;
	if (!a) {
		return;
	}
	switch (a->writes) {
	case RAM: case VIDEO: case OBJECT:
		if (a->writes != RAM) {
			draw();
		}
		*memory(which, a->writes, a->to, f.offset) = data;
		break;
	case WATCHDOG: board.quiet = 0, board.kicked = 1; break;
	case PPI: ppiWrite(a->to & 0xF, ppiRegister(a->to >> 4, f.offset), data); break;
	case PPIS: {
		unsigned const way = a->to & 3, r = f.offset >> ppiWires[way].shift & 3;
		for (unsigned chip = 0; chip < 2; chip++) {
			if (f.offset & ppiWires[way].line[chip]) {
				ppiWrite(chip, r, ppiWires[way].turned ? turn(data) : data);
			}
		}
		break;
	}
	case PSG_DATA: case PSG_ADDRESS: psgTell(which, a->to, a->writes == PSG_DATA, data); break;
	case PSG_EVEN: case PSG_ODD: psgTell(which, a->to, (a->writes == PSG_EVEN) == (f.offset & 1), data); break;
	case PSGS:
		if (a->to == 3 && (f.offset & 4)) {  // monsterz' second DAC
			dacTell(which, 1, data);
		}
		for (unsigned i = 0; i < 6; i++) {
			const struct Wire* const w = &wires[a->to % 3][i];
			if ((f.offset & w->line) && !(f.offset & w->unless)) {
				psgTell(which, w->chip, w->data, data);
			}
		}
		break;
	case LATCH: commandIs(data); break;
	case CONTROL: controlIs(a->to, data); break;
	case FILTER:
		if (hw.filtered) {
			for (unsigned n = 0; n < hw.sound->psgs && n < KONAMI_PSGS; n++) {
				psgUpTo(n, timeOf(which));
			}
			board.filter.switches[0] = (uint8_t) (f.offset >> 6 & 0x3F), board.filter.switches[1] = (uint8_t) (f.offset & 0x3F);
		}
		break;
	case ASKS:
		board.asks = hw.m->flags & BOARD_OLD ? data != 0 : data & 1;
		if (!board.asks) {
			board.asking = 0;
			if (small()) {
				board.small.irq = 0;
			} else if (six()) {
				board.six.cpu.irq = 0;
			} else if (hw.m->flags & BOARD_INT) {
				board.cpu[MAIN].irq = 0;
			}
		}
		break;
	case STARS:
		draw();
		galaxianVideoStars(data & 1, lineAt(writing()), (int) (writing() % hw.line));
		break;
	case FLIP:
		draw();
		v->flipX = a->to & 1 ? data & 1 : v->flipX, v->flipY = a->to & 2 ? data & 1 : v->flipY;
		break;
	case TILE_BANK:
		if (f.offset + a->to < sizeof(v->bank)) {
			tileBank(f.offset + a->to, data);
		}
		break;
	case BACK:
		draw();
		v->back[a->to & 3] = data & 1;
		break;
	case LOCK: arcCoinLocks(0xF, data & 1 ? 0 : 0xF); break;
	case LFO: noise(SWEEP + (f.offset & 3), data); break;
	case NOISE: noise(a->to + (f.offset & 7), data); break;
	case PITCH: noise(PITCH_DIAL, data); break;
	case OTHER: otherWrite(which, a->to, f.offset, data); break;
	default: break;
	}
}

// --- The processors' sides ---

static uint8_t portsRead(const struct Space* s, unsigned which, uint16_t at) {
	return s->map ? areaRead(which, s, look(s, at, false), at) : 0xFF;
}

static void portsWrite(const struct Space* s, unsigned which, uint16_t at, uint8_t data) {
	if (s->map) {
		areaWrite(which, s, look(s, at, true), at, data);
	}
}

static uint8_t read0(uint16_t at) { return spaceRead(MAIN, at); }
static uint8_t read1(uint16_t at) { return spaceRead(SOUND, at); }
static uint8_t read2(uint16_t at) { return spaceRead(THIRD, at); }
static void write0(uint16_t at, uint8_t data) { spaceWrite(MAIN, at, data); }
static void write1(uint16_t at, uint8_t data) { spaceWrite(SOUND, at, data); }
static void write2(uint16_t at, uint8_t data) { spaceWrite(THIRD, at, data); }
static uint8_t in0(uint16_t at) { return portsRead(&hw.ports[MAIN], MAIN, at); }
static uint8_t in1(uint16_t at) { return portsRead(&hw.ports[SOUND], SOUND, at); }
static uint8_t in2(uint16_t at) { return portsRead(&hw.ports[THIRD], THIRD, at); }
static void out0(uint16_t at, uint8_t data) { portsWrite(&hw.ports[MAIN], MAIN, at, data); }
static void out1(uint16_t at, uint8_t data) { portsWrite(&hw.ports[SOUND], SOUND, at, data); }
static void out2(uint16_t at, uint8_t data) { portsWrite(&hw.ports[THIRD], THIRD, at, data); }

static uint8_t smallIn(uint8_t port) { return portsRead(&hw.ports[MAIN], MAIN, port); }
static void smallOut(uint8_t port, uint8_t data) { portsWrite(&hw.ports[MAIN], MAIN, port, data); }
static uint8_t smallOwnIn(unsigned which) { return portsRead(&hw.own, MAIN, (uint16_t) which); }
static void smallOwnOut(unsigned which, uint8_t data) { portsWrite(&hw.own, MAIN, (uint16_t) which, data); }

static bool smallSense(void) {
	return hw.m->flags & BOARD_SENSE_ASKS ? board.asking : hw.m->flags & BOARD_SENSE_BLANK ? inBlank() : !inBlank();
}

static void taken0(void) {                 // the processor has gone to its interrupt's routine
	if (small()) {
		board.small.irq = 0;
	} else if (!(hw.m->flags & BOARD_INT)) {
		board.cpu[MAIN].irq = 0;
	}
}

static void taken1(void) {
	board.cpu[SOUND].irq &= !hw.holds;
}

static void taken2(void) {
	board.cpu[THIRD].irq = 0;
}

static void soundEvent(int64_t at) {
	if (is(BOARD_119)) {
		board.cpu[SOUND].nmi |= board.nmiOn;
		board.cpu[SOUND].event += NMI_CYCLES;
	} else {
		board.cpu[SOUND].irq = 1;
		board.due += ASKS_LINES * hw.line;
		board.cpu[SOUND].event = arcCycles(&board.soundClock, (uint64_t) board.due);
	}
	(void) at;
}

// --- Starting ---

static void clocksSet(void) {
	uint32_t const psg = hw.sound->psg ? hw.sound->psg : KONAMI_HERTZ;
	bool const sn = is(SN_BMXSTUNTS) || is(SN_RACKNROL) || is(SN_HEXPOOLA);
	board.clock.hertz = (uint64_t) hw.mainHertz * arcCpuPercent / 100, board.clock.base = hw.ticks;
	board.soundClock.hertz = hw.sound->processor ? hw.sound->processor : KONAMI_HERTZ, board.soundClock.base = hw.ticks;
	board.stepClock.hertz = psg, board.stepClock.base = (uint64_t) hw.ticks * (sn ? SN_CLOCKS : PSG_CLOCKS);
}

static void reset(void) {                  // its memories stay as they are
	if (small()) {
		arc2650Reset(&board.small);
	} else if (six()) {
		arc6502Reset(&board.six, &sixBus);
	} else {
		arcZ80Reset(&board.cpu[MAIN]);
	}
	arcZ80Reset(&board.cpu[SOUND]);
	arcZ80Reset(&board.cpu[THIRD]);
	board.quiet = 0, board.nmiOn = 0;
	if (hw.m->flags & BOARD_OLD) {
		board.asks = board.asking = 0;
		board.small.irq = board.cpu[MAIN].irq = 0;
	}
	for (unsigned n = 0; n < hw.sound->psgs; n++) {
		for (unsigned i = 0; i < 14; i++) {
			psgAddress(&board.psg[n], (uint8_t) i);
			psgWrite(&board.psg[n], &wiring[n], 0);
		}
	}
	for (unsigned n = 0; n < CHIPS; n++) {
		arcPpiReset(&board.ppi[n]);
		ppiAll(n);
	}
}

static double psgRate(unsigned n) {
	return (double) hw.sound->psg / PSG_CLOCKS / wiring[n].steps;
}

static void power(void) {
	static uint8_t kept[KEPT];
	memcpy(kept, board.ram[MAIN] + KEPT, KEPT);
	memset(&board, 0, sizeof(board));
	if (arcKept.size) {
		memcpy(board.ram[MAIN] + KEPT, kept, KEPT);
	}
	clocksSet();
	for (unsigned i = 0; i < SPACES; i++) {
		arcZ80Power(&board.cpu[i]);
	}
	arc2650Power(&board.small);
	board.small.vector = VECTOR_2650;
	if (six()) {
		arc6502Power(&board.six, &sixBus);
	}
	for (unsigned n = 0; n < CHIPS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&tones[n], n < hw.sound->psgs ? psgRate(n) : hw.sound->psg ? (double) hw.sound->psg / SN_CLOCKS / SN_STEPS : SOUND_RATE, arcOutput.soundRate,
			hw.sound->psgs ? hw.sound->gain * 0.5 : hw.sound->gain);
	}
	snPower(&board.sn);
	arcStreamSet(&konami, (double) KONAMI_HERTZ / PSG_CLOCKS / KONAMI_STEPS, arcOutput.soundRate, 1.0);
	for (unsigned n = 0; n < VOICES; n++) {
		arcDacPower(&board.dac[n]);
		arcStreamSet(&voices[n], (double) board.soundClock.hertz / hw.dacSteps[n], arcOutput.soundRate, is(BOARD_KINGBALL) ? 0.53 : is(BOARD_119) ? 0.5 : 1.0);
	}
	board.random = 0x9D14ABD7;
	board.edges[0] = board.edges[2] = 0xFF;
	board.video.blinkAt = arcMameLike ? 0 : BLINK;  // (MAME's timer counts one step more, at the start)
	if (is(BOARD_CHECKMAJ)) {
		board.cpu[SOUND].event = 0;
	} else if (is(BOARD_119)) {
		board.cpu[SOUND].event = NMI_CYCLES;
	}
	galaxianVideoPower();
	if (galaxianSpeaks(hw.m->sounds)) {
		galaxianSpeechPower();
	}
	if (hw.circuit) {
		arcDiscretePower();
	}
	if (hw.banks == BANKS_TENSPOT) {
		gameTo(0);
	}
	banksLay();
	reset();
	board.late = arcMameLike;              // (MAME's screens start at a blank that nobody is told of)
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.soundClock.rest %= board.soundClock.base, board.stepClock.rest %= board.stepClock.base;
	for (unsigned i = 0; i < SPACES; i++) {
		arcZ80Loaded(&board.cpu[i]);
	}
	arc2650Loaded(&board.small);
	if (six()) {
		arc6502Loaded(&board.six);
		board.six.event = INT64_MAX;
	}
	for (unsigned n = 0; n < CHIPS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&tones[n]);
	}
	snLoaded(&board.sn);
	konamiFilterLoaded();
	arcStreamLoaded(&konami);
	for (unsigned n = 0; n < VOICES; n++) {
		arcDacLoaded(&board.dac[n], hw.dacSteps[n]);
		arcStreamLoaded(&voices[n]);
	}
	int64_t const longest = 2 * (int64_t) hw.frame;
	board.due = board.due < 0 || board.due > longest ? 0 : board.due;
	board.video.blinkAt = board.video.blinkAt < 0 || board.video.blinkAt > BLINK + 5 * longest ? BLINK : board.video.blinkAt;
	if (is(BOARD_CHECKMAJ)) {
		board.cpu[SOUND].event = arcCycles(&board.soundClock, (uint64_t) board.due);
	} else if (is(BOARD_119)) {
		board.cpu[SOUND].event = board.cpu[SOUND].event < 0 || board.cpu[SOUND].event > 2 * NMI_CYCLES ? 0 : board.cpu[SOUND].event;
	} else {
		board.cpu[SOUND].event = INT64_MAX;
	}
	board.cpu[MAIN].event = board.cpu[THIRD].event = board.small.event = INT64_MAX;
	board.past %= TURN;
	board.asks &= 1, board.asking &= 1, board.pending &= 1, board.nmiOn &= 1, board.silent &= 1, board.off &= 1, board.player &= 1, board.late &= 1;
	galaxianVideoLoaded();
	if (galaxianSpeaks(hw.m->sounds)) {
		galaxianSpeechLoaded();
	}
	if (hw.banks == BANKS_TENSPOT) {
		gameTo(board.chosen);
	} else {
		banksLay();
	}
}

static void unload(void) {
	galaxianVideoFree();
}

static void answersLoad(void) {
	static const struct { const char* machine; enum Asks asks; const char* tag; unsigned first, count; } kinds[] = {
		{ "gmgalax", ASKS_GMGALAX, "GMIN%u", 0, 3 }, { "kingball", ASKS_KINGBALL, "FAKE", 0, 1 }, { "_4in1", ASKS_4IN1, "FAKE%u", 1, 4 },
		{ "stratgyx", ASKS_STRATGYX, "IN4", 0, 1 }, { "moonwar", ASKS_MOONWAR, "P%u_DIAL", 1, 2 }, { "darkplnt", ASKS_DARKPLNT, "DIAL", 0, 1 },
		{ "_119", ASKS_PICTURE, "IN1", 0, 1 }, { "ckongs", ASKS_CKONGS, "COINAGE", 0, 1 }, { "tenspot", ASKS_SAME, "IN2_GAME%u", 0, GAMES },
	};
	char tag[16];
	hw.asks = hw.m->answer == ANSWER_THEEND || hw.m->answer == ANSWER_SCRAMMR ? ASKS_GUARD : !strcmp(arcGame.set->init, "azurian") ? ASKS_AZURIAN : ASKS_SAME;
	hw.more[0] = arcPort(hw.asks == ASKS_AZURIAN ? "FAKE" : fieldsAsked("LIVES", NULL) ? "LIVES" : "COINAGE");
	for (unsigned i = 0; i < sizeof(kinds) / sizeof(*kinds); i++) {
		if (!strcmp(hw.m->name, kinds[i].machine)) {
			hw.asks = kinds[i].asks;
			for (unsigned n = 0; n < kinds[i].count; n++) {
				snprintf(tag, sizeof(tag), kinds[i].tag, kinds[i].first + n);
				hw.more[n] = arcPort(tag);
			}
		}
	}
	for (unsigned n = 0; n < 3 && hw.asks == ASKS_GMGALAX; n++) {
		snprintf(tag, sizeof(tag), "GLIN%u", n);
		hw.more[3 + n] = arcPort(tag);
	}
	hw.more[GAMES - 1] = hw.asks == ASKS_GMGALAX ? arcPort("GAMESEL") : hw.more[GAMES - 1];
	for (unsigned n = 0; n < GALAXIAN_PORTS; n++) {
		hw.port[n] = arcPort(galaxianPorts[n]);
		fieldsAsked(galaxianPorts[n], &hw.asked[n]);
	}
}

static void watchLay(void) {
	const struct Space* const s = &hw.space[MAIN];
	uint32_t best = 0, most = 0, length = 0, last = 0, video = 0, objects = 0;
	for (uint32_t at = 0x10000; at--; ) {  // its longest stretch of RAM, and where the first of the others is
		struct Found const f = look(s, (uint16_t) at, false);
		unsigned const kind = f.area ? f.area->reads : NONE;
		video = kind == VIDEO ? at : video, objects = kind == OBJECT ? at : objects;
		uint32_t const place = kind == RAM ? (uint32_t) f.area->from + f.offset : 0;
		length = kind != RAM ? 0 : length && last == place + 1 ? length + 1 : 1;
		last = place;
		uint32_t const n = length < MOST_RAM ? length : MOST_RAM;
		best = n && n >= most ? at : best, most = n > most ? n : most;
	}
	struct Found const first = look(s, (uint16_t) best, false);
	uint8_t* const ram = most ? memory(MAIN, RAM, first.area->from, first.offset) : board.ram[MAIN];
	size_t const end = (size_t) (board.ram[MAIN] + GALAXIAN_RAM - ram);
	arcWork = (struct ArcWork) { ram, end < MOST_RAM ? end : MOST_RAM, best };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.video.codes, sizeof(board.video.codes), video };
	arcWatched[2] = (struct ArcWork) { board.video.objects, OBJECT_COLUMNS, objects };
	arcWatched[3] = (struct ArcWork) { board.video.objects + OBJECT_COLUMNS, sizeof(board.video.objects) - OBJECT_COLUMNS, objects + OBJECT_COLUMNS };
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const second = arcMemory("audiocpu"), *const third = arcMemory("audio2");
	uint8_t more, ports;
	memset(&hw, 0, sizeof(hw));
	hw.m = galaxianMachine(set->machine, arcGame.wiredAs->name);
	hw.sound = hw.m ? &galaxianSounds[hw.m->sounds] : NULL;
	hw.third = hw.m && (hw.m->sounds == BOARD_SFX || hw.m->sounds == BOARD_MONSTERZ);
	if (!hw.m || !program || (hw.sound->processor && !second) || (hw.third && !third) || !galaxianLook(hw.m, set->init, &hw.look, &more, &ports)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	galaxianRoms(set->init, hw.decoded);
	bool const sidam = hw.m->flags & BOARD_SIDAM;
	hw.ticks = sidam ? SIDAM_TICKS : TICKS, hw.line = sidam ? SIDAM_LINE : LINE, hw.frame = hw.line * LINES, hw.sounds = sidam ? SIDAM_SOUNDS : SOUNDS;
	hw.mainHertz = sidam ? SIDAM_TICKS / 4 : TICKS / 6 / (hw.m->flags & BOARD_QUARTER ? 4 : hw.m->flags & BOARD_HALF ? 2 : 1);
	hw.patience = hw.m->flags & BOARD_NO_DOG ? 0 : hw.m->flags & BOARD_LONG_DOG ? LONG_PATIENCE : hw.m->flags & BOARD_OLD ? OLD_PATIENCE : PATIENCE;
	hw.filtered = hw.sound->filtered || (is(BOARD_SCOBRA) && !arcMameLike);
	hw.takes = hw.sound->pins[0][0] == PINS_TAKEN || hw.sound->pins[1][0] == PINS_TAKEN || is(BOARD_119);
	hw.holds = !hw.takes;
	hw.blinks = (hw.m->flags & BOARD_BLINKS) || ((hw.m->flags & BOARD_OLD) && !arcMameLike);
	hw.dacSteps[0] = hw.dacSteps[1] = (hw.sound->processor ? hw.sound->processor : KONAMI_HERTZ) / SOUND_RATE;

	static const uint8_t thirds[2][2] = { { MAP_SFX_SAMPLE, MAP_SFX_SAMPLE_PORTMAP }, { MAP_MONSTERZ_SAMPLE, MAP_SFX_SAMPLE_PORTMAP } };
	const uint8_t* const own = thirds[is(BOARD_MONSTERZ)];
	const struct ArcMemory* const roms[SPACES] = { program, second, third };
	uint8_t const memories[SPACES] = { hw.m->map, hw.m->soundMap, hw.third ? own[0] : MAP_NONE };
	uint8_t const portMaps[SPACES] = { hw.m->ports, hw.m->soundPorts, hw.third ? own[1] : MAP_NONE };
	static uint8_t (*const reads[SPACES])(uint16_t) = { read0, read1, read2 };
	static uint8_t (*const ins[SPACES])(uint16_t) = { in0, in1, in2 };
	static void (*const writes[SPACES])(uint16_t, uint8_t) = { write0, write1, write2 };
	static void (*const outs[SPACES])(uint16_t, uint8_t) = { out0, out1, out2 };
	static void (*const takens[SPACES])(void) = { taken0, taken1, taken2 };
	memset(buses, 0, sizeof(buses));
	memset(&smallBus, 0, sizeof(smallBus));
	memset(&sixBus, 0, sizeof(sixBus));
	sixBus.readOther = read0, sixBus.writeOther = write0, sixBus.kind = ARC_6502;
	smallBus.readOther = read0, smallBus.writeOther = write0, smallBus.in = smallIn, smallBus.out = smallOut;
	smallBus.inOwn = smallOwnIn, smallBus.outOwn = smallOwnOut, smallBus.acknowledge = taken0, smallBus.sense = smallSense;
	for (unsigned i = 0; i < SPACES; i++) {
		struct Space* const s = &hw.space[i];
		buses[i].readOther = reads[i], buses[i].writeOther = writes[i], buses[i].in = ins[i], buses[i].out = outs[i], buses[i].acknowledge = takens[i];
		s->map = memories[i] ? &galaxianMaps[memories[i]] : NULL, s->more = !i && more ? &galaxianMaps[more] : NULL;
		s->ram = board.ram[i], s->rom = roms[i] ? roms[i]->data : NULL, s->romSize = roms[i] ? roms[i]->size : 0;
		hw.ports[i].map = portMaps[i] ? &galaxianMaps[portMaps[i]] : NULL;
		if (!i && ports) {
			hw.ports[i].more = hw.ports[i].map ? &galaxianMaps[ports] : NULL;
			hw.ports[i].map = hw.ports[i].map ? hw.ports[i].map : &galaxianMaps[ports];
		}
	}
	buses[SOUND].event = soundEvent;
	hw.own.map = hw.m->own ? &galaxianMaps[hw.m->own] : NULL;
	answersLoad();
	if (!banksLoad()) {
		snprintf(problem, size, "This set's program is shorter than its board's banks");
		return false;
	}
	banksLay();                                // (before the pages, so that these are known to be memory)
	for (unsigned i = 0; i < SPACES; i++) {
		if (hw.space[i].map) {
			spaceLay(i);
		}
	}
	if (hw.m->opcodes) {
		opcodesLay();
	}
	for (unsigned n = 0; n < CHIPS; n++) {
		wiring[n] = (struct PsgWiring) { .steps = hw.sound->psg < 1600000 ? 2 : 4 };
	}
	wiring[0].in = hw.sound->pins[0][0] || hw.sound->pins[0][1] ? pinsIn0 : NULL, wiring[0].out = pinsOut0;
	wiring[1].in = hw.sound->pins[1][0] || hw.sound->pins[1][1] ? pinsIn1 : NULL, wiring[1].out = pinsOut1;
	wiring[2].out = pinsOut2;
	konamiFilterLoad(&board.filter);

	bool const narrow = hw.m->flags & BOARD_NARROW;
	unsigned const wide = !arcMameLike || (hw.m->flags & BOARD_OLD) ? 1 : sidam ? 2 : 3, left = narrow ? 24 : 0, right = narrow ? 240 : 256;
	arcOutput.width = (int) ((right - left) * wide), arcOutput.height = GALAXIAN_HEIGHT;  // (MAME's stars and shots are parts of a dot wide)
	if (!galaxianVideoLoad(&hw.look, &board.video, wide, left, right)) {
		unload();
		snprintf(problem, size, "Something of this set's picture (%s) is missing", set->machine);
		return false;
	}
	arcOutput.frameRate = (double) hw.ticks / hw.frame;
	arcOutput.soundRate = hw.sounds * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	if (!strcmp(hw.m->name, "highroll")) {
		arcKept = (struct ArcKept) { board.ram[MAIN] + KEPT, KEPT };
		const struct ArcMemory* const first = arcMemory("nvram");  // (what it has when it is new)
		if (first) {
			memcpy(arcKept.data, first->data, first->size < KEPT ? first->size : KEPT);
		}
	}
	if (galaxianSpeaks(hw.m->sounds) && !galaxianSpeechLoad(&board.speech, hw.m->sounds, hw.ticks)) {
		unload();
		snprintf(problem, size, "What this set (%s) says is missing", set->name);
		return false;
	}
	watchLay();
	arcStatePart(&board, sizeof(board), stateLoaded);
	const struct ArcNodeEntry* const circuit = galaxianCircuit(hw.sound->noises);
	if (circuit) {
		if (!arcDiscreteLoad(circuit, hw.ticks, NULL, problem, size)) {
			unload();
			return false;
		}
		hw.circuit = arcDiscreteOutput(0, arcOutput.soundRate, 1.0);
	}
	for (unsigned n = 0; n < CHIPS; n++) {
		arcStreamPart(&tones[n]);
	}
	arcStreamPart(&konami);
	for (unsigned n = 0; n < VOICES; n++) {
		arcStreamPart(&voices[n]);
	}
	return true;
}

// --- A frame, from one blank to the next ---

static void games(void) {                  // boards with several games
	if (hw.asks == ASKS_GMGALAX) {
		uint8_t const now = *hw.more[GAMES - 1] & 1;
		if (now != board.chosen) {
			board.chosen = now;
			board.video.bank[0] = now, board.video.stars = 0;
			banksLay();
			arcZ80Reset(&board.cpu[MAIN]);
		}
	} else if (hw.banks == BANKS_TENSPOT) {
		uint8_t const now = *arcPort("FAKE_SELECT") & 1;
		if (now && !board.pressed) {
			gameTo(board.chosen + 1u);
		}
		if (now != board.pressed) {
			arcZ80Reset(&board.cpu[MAIN]);
		}
		board.pressed = now, board.cpu[MAIN].held = now;
	}
}

static void blank(void) {
	uint32_t const flags = hw.m->flags;
	if (hw.patience && (!(flags & BOARD_OLD) || board.kicked) && ++board.quiet >= hw.patience) {
		reset();
	}
	if (flags & BOARD_TAKEN) {
		if (small()) {
			board.small.irq = 1;
		} else {
			board.cpu[MAIN].irq = 1;
		}
	}
	if (board.asks && !board.asking && !(small() && (flags & BOARD_TAKEN))) {
		board.asking = 1;
		if (small()) {
			board.small.irq = 1;
		} else if (six()) {
			board.six.cpu.irq = 1;
		} else if (flags & BOARD_INT) {
			board.cpu[MAIN].irq = 1;
		} else {
			board.cpu[MAIN].nmi = 1;
		}
	}
	if (is(BOARD_CHECKMAN) || is(BOARD_JUNGSUB) || is(BOARD_DKINGJRV)) {
		board.cpu[SOUND].irq = 1;
	}
}

static void frame(void) {
	clocksSet();
	games();
	if (!board.late) {
		blank();
	}
	board.late = 0;
	if (hw.third) {
		for (unsigned line = 1; line <= LINES; line++) {
			mainTo(line * hw.line);
			otherTo(SOUND, line * hw.line);
			otherTo(THIRD, line * hw.line);
			if (line == BLANK_LINES) {
				galaxianVideoMoves();
			}
		}
	} else {
		mainTo(BLANK_LINES * hw.line);
		galaxianVideoMoves();
		mainTo(hw.frame);
		otherTo(SOUND, hw.frame);
	}
	blinkTo(hw.frame);
	galaxianVideoShow();

	static int32_t sums[2 * SIDAM_SOUNDS];
	int64_t const cycles = arcClockFrame(&board.clock, hw.frame), soundCycles = arcCycles(&board.soundClock, hw.frame), steps = arcCycles(&board.stepClock, hw.frame);
	memset(sums, 0, sizeof(sums));
	for (unsigned n = 0; n < hw.sound->psgs; n++) {
		psgUpTo(n, hw.frame);
		if (!hw.filtered || n >= KONAMI_PSGS) {
			arcStreamMix(&tones[n], sums, hw.sounds);
		}
		psgFrame(&board.psg[n], steps);
	}
	if (hw.filtered) {
		konamiFilterMix(&board.filter, &konami);
		arcStreamMix(&konami, sums, hw.sounds);
	}
	if (!hw.sound->psgs && hw.sound->psg) {
		snTo(&board.sn, SN_STEPS, steps, &tones[0]);
		arcStreamMix(&tones[0], sums, hw.sounds);
		snFrame(&board.sn, steps);
	}
	if (hw.circuit) {
		arcDiscreteFrame(hw.frame);
		arcStreamMix(hw.circuit, sums, hw.sounds);
	}
	for (unsigned n = 0; n < VOICES; n++) {
		if (is(BOARD_MONSTERZ) || (!n && (hw.third || is(BOARD_KINGBALL) || is(BOARD_119)))) {
			arcDacTo(&board.dac[n], hw.dacSteps[n], soundCycles, &voices[n]);
			arcStreamMix(&voices[n], sums, hw.sounds);
			arcDacFrame(&board.dac[n], soundCycles);
		}
	}
	if (galaxianSpeaks(hw.m->sounds)) {
		galaxianSpeechFrame(hw.frame, sums, hw.sounds);
	}
	if (board.silent) {
		memset(sums, 0, sizeof(sums));
	}
	arcSoundFinish(sums, hw.sounds);

	arcClockFrame(&board.soundClock, hw.frame);
	arcClockFrame(&board.stepClock, hw.frame);
	arcZ80Frame(&board.cpu[MAIN], small() || six() ? 0 : cycles);
	arc2650Frame(&board.small, small() ? cycles : 0);
	if (six()) {
		arc6502Frame(&board.six, cycles);
	}
	arcZ80Frame(&board.cpu[SOUND], hw.sound->processor ? soundCycles : 0);
	arcZ80Frame(&board.cpu[THIRD], hw.third ? soundCycles : 0);
	board.past = (uint32_t) ((board.past + (uint64_t) soundCycles) % TURN);
	board.due -= is(BOARD_CHECKMAJ) ? hw.frame : 0;
	board.video.blinkAt -= hw.blinks ? 5 * (int64_t) hw.frame : 0;
}

static void mode(void) {
}

const struct ArcBoard galaxianBoard = { "Namco's space board of 1979 and what was made of it", load, unload, power, frame, mode };

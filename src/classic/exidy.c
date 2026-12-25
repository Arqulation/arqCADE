/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's exidy/exidy.cpp and shared/exidysound.cpp (BSD-3-Clause). */

// Exidy's boards of 1979 to 1983: a 6502, one map of 32 x 32 characters drawn by the program, and two moving objects of 16 x 16 dots. Where an
// object touches the background or the other, the board interrupts the program while that dot is drawn. The first make their sounds with
// circuits that nobody has measured (recordings, here), a tone and one bit of the program's; the later ones have a board of their own for it with
// a second 6502 and, one of them, a Z80 that only speaks.

#include "exidy.h"
#include "exidysfx.h"
#include "turns.h"
#include "../cpu6502.h"
#include "../dac.h"
#include "../filter.h"
#include "../mc3417.h"
#include "../pia.h"
#include "../riot.h"
#include "../samples.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum { WIDTH = 256, HEIGHT = 256, LINE = 336, LINES = 280, BLANK = LINES - HEIGHT, DOTS = LINE * LINES, HITS = 128, SAMPLES = 800, OBJECT = 16 };
enum { STEPS = 4 };                    // the game's cycles to a sample of what it plays itself
#define FRAME_RATE (5644500.0 / DOTS)
#define NEVER INT64_MAX

enum Coins { NONE, FIRST_COINS, SECOND_COINS, COPIES_COINS };
static const struct Machine {
	const char* name;
	uint8_t sounds, voice;             // it has the board with a 6502 for its sound, and that with a Z80
	uint8_t asks, turned;              // the touches that interrupt: 4 an object the background, 8 the second object it, 10 both each other
	uint8_t two;                       // two bits to a dot of the background
	uint8_t coins;
	uint16_t characters;               // where they are
	uint16_t tone;                     // the thousands of samples a second of the tone's 32, at its highest
	uint8_t colors[3];                 // blue, green, red
} machines[] = {
	{ "sidetrac", 0, 0, 0x00, 0x00, 0, NONE, 0x4800, 525, { 0xB8, 0xDC, 0xF8 } }, { "targ", 0, 0, 0x00, 0x00, 0, FIRST_COINS, 0x4800, 125, { 0x6B, 0xEE, 0x54 } },
	{ "spectar", 0, 0, 0x00, 0x00, 0, FIRST_COINS, 0x4800, 525, { 0x61, 0xEE, 0xDA } }, { "rallys", 0, 0, 0x00, 0x00, 0, COPIES_COINS, 0x4800, 525, { 0x61, 0xEE, 0xDA } },
	{ "phantoma", 0, 0, 0x00, 0x00, 0, COPIES_COINS, 0x4800, 525, { 0x61, 0xEE, 0xDA } }, { "mtrap", 1, 1, 0x14, 0x00, 0, SECOND_COINS, 0x4800, 0, { 0 } },
	{ "venture", 1, 0, 0x04, 0x04, 0, SECOND_COINS, 0x4800, 0, { 0 } }, { "teetert", 1, 0, 0x0C, 0x0C, 0, SECOND_COINS, 0x4800, 0, { 0 } },
	{ "pepper2", 1, 0, 0x14, 0x04, 1, SECOND_COINS, 0x6000, 0, { 0 } }, { "fax", 1, 0, 0x04, 0x04, 1, SECOND_COINS, 0x6000, 0, { 0 } },
};

enum { GAME, SOUND, VOICE, CPUS };
enum { LATER_SOUND_ASKS, LATER_VOICE_HELD };
static struct {
	struct Arc6502 cpu, sound;
	struct ArcZ80 voice;
	struct Pia pias[2];                 // the game's and the sound's, which face each other
	struct Riot riot;
	struct ExidySfx sfx;
	struct Mc3417 speech;
	struct ArcPair smooth[2];
	struct ArcDac bit;
	struct ArcSamples samples;
	struct Later later;
	int64_t at[CPUS];                   // the processors' clocks, as if they ran at their own pace
	int64_t early[CPUS];                // how far their first cycles lie before the frame's start, in units
	int64_t voiceClock;                 // when the speech chip's clock changes
	int64_t strikes;                    // when the next NMI comes
	int64_t speechAt, toneAt;           // how far these have got, in the 8253's clocks and in the game's cycles
	int64_t level, step;                // the speech, on its way from one bit's to the next, and by how much with each sample; in 2^-16
	uint64_t phase;                     // the tone's, in 2^-32 of its samples
	uint32_t strikesRest, hits, hitNext;
	uint32_t hitAt[HITS];               // dots from the start of the blank
	uint8_t hitWhat[HITS];
	uint8_t from[2][2];                 // what the other PIA puts on each one's ports
	uint8_t ram[0x800], video[0x400], characters[0x1000];
	uint8_t colors[3], places[4], objects, shown;
	uint8_t seen;                       // what the program is told of the interrupt
	uint8_t bank;                       // of the ROM, or which of the PROM's notes
	uint8_t dial, command, clockHigh, speechBit, clocked, steps;
	uint8_t asked;                      // the sound's interrupt, as it was last sent there
	uint8_t last, second, pitch, sings, note;  // what the game wrote for the simple sounds, and the tone
	uint8_t held, late, spare[4];
} board;

static struct {
	const struct Machine* m;
	struct Turns turns;
	int64_t units, frame;
	int32_t unit[CPUS];
	const uint8_t* rom;
	uint32_t romSize;
	bool ownCharacters;                 // they are in its ROM
	const uint8_t* soundRom;
	const uint8_t* notes;               // the tones that the first one plays, from a PROM
	struct ArcTiles objects;
	const uint32_t *switches, *controls, *more[3], *source, *dial;
	int64_t voicePeriod;
} hw;
static struct Arc6502Bus bus, soundBus;
static struct ArcZ80Bus voiceBus;
static struct PiaBus pias[2];
static struct RiotBus riot;
static struct ArcStream effects, spoken, own, recorded;
static uint8_t dots[HEIGHT][WIDTH];     // the background: 0 where it is empty
static int running = -1;

// --- Time ---

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}

static int64_t cycleNow(unsigned n) {   // a 6502's access lies in the cycle that has just been counted
	int64_t const now = n == GAME ? paced(running == GAME ? board.cpu.clock - 1 : board.cpu.clock) : n == SOUND ? board.sound.clock - (running == SOUND)
		: running == VOICE ? arcZ80Now() : board.voice.clock;
	return now > 0 ? now : 0;
}

static int64_t unitsOf(unsigned n, int64_t cycle) {
	return cycle * hw.unit[n] - board.early[n];
}

static int64_t unitsNow(void) {
	return running < 0 ? 0 : unitsOf((unsigned) running, cycleNow((unsigned) running));
}

static int64_t cycleAt(unsigned n, int64_t at) {
	return (at + board.early[n]) / hw.unit[n];
}

// --- The sound board ---

static int64_t clocksNow(void) {        // of the 8253
	return cycleNow(SOUND) * 2;
}

static void sfxTo(void) {
	exidySfxTo(&board.sfx, clocksNow(), &effects);
}

static bool asksNow(void) {
	return riotAsks(&board.riot) || piaAsks(&board.pias[SOUND], 0);
}

static void soundAsks(void) {           // its interrupt, which gets there once it has come to the time of who caused it
	uint8_t const asks = asksNow();
	if (asks == board.asked) {
		return;
	}
	board.asked = asks;
	if (running == GAME || running == VOICE) {
		laterAdd(&board.later, unitsNow(), LATER_SOUND_ASKS, asks);
		arc6502Stop();
	} else {
		board.sound.cpu.irq = asks;
		if (running < 0) {
			arc6502Seen(&board.sound);
		}
	}
}

static void gameAsks(void) {
}

static uint8_t gamePort(unsigned port) {
	return board.from[GAME][port];
}

static uint8_t soundPort(unsigned port) {
	return board.from[SOUND][port];
}

static void gameGives(unsigned port, uint8_t data, uint8_t driven) {  // each one's port A faces the other's port B
	board.from[SOUND][!port] = port ? data & driven : data;
}

static void soundGives(unsigned port, uint8_t data, uint8_t driven) {
	board.from[GAME][!port] = port ? data & driven : data;
}

static void gameLine(unsigned port, bool high) {
	piaFirst(&board.pias[SOUND], &pias[SOUND], !port, high);
}

static void soundLine(unsigned port, bool high) {
	piaFirst(&board.pias[GAME], &pias[GAME], !port, high);
}

static void riotGives(unsigned port, uint8_t data) {
	if (!port && hw.m->voice) {          // what to say, and whether the voice's processor may run
		uint8_t const held = !(data & 0x10);
		board.command = data;
		if (held != board.held) {
			board.held = held;
			if (running == SOUND) {
				laterAdd(&board.later, unitsNow(), LATER_VOICE_HELD, held);
				arc6502Stop();
			} else {
				board.voice.held = held;
			}
		}
	}
}

static uint8_t soundRead(uint16_t address) {
	unsigned const at = address & 0x7FFF;
	switch (at >> 11) {
	case 0: return board.riot.ram[at & 0x7F];
	case 1: return riotRead(&board.riot, &riot, at & 0x1F, cycleNow(SOUND));
	case 2: return piaRead(&board.pias[SOUND], &pias[SOUND], at & 3);
	case 5:
		sfxTo();
		return exidySfxRead(&board.sfx, at & 7);
	default: return at >= 0x5800 ? hw.soundRom[at] : 0;
	}
}

static void soundWrite(uint16_t address, uint8_t data) {
	unsigned const at = address & 0x7FFF;
	switch (at >> 11) {
	case 0: board.riot.ram[at & 0x7F] = data; break;
	case 1: riotWrite(&board.riot, &riot, at & 0x1F, data, cycleNow(SOUND)); break;
	case 2: piaWrite(&board.pias[SOUND], &pias[SOUND], at & 3, data); break;
	case 3:
		sfxTo();
		pit8253Write(&board.sfx.pit, at & 3, data);
		break;
	case 5:
		sfxTo();
		exidySfxWrite(&board.sfx, at & 7, data);
		break;
	case 6:
		sfxTo();
		exidySfxControl(&board.sfx, at & 3, data);
		break;
	default: break;                      // (its filter is said to be moved from 2000; how is unknown)
	}
}

// --- The voice ---

static void speechTo(int64_t clocks) {
	static const struct ArcPairOf low = { 746598, -511608703, 244832355 };  // two of 2,864 Hz one after the other, each 1.8 times as loud
	for (; board.speechAt + EXIDY_SFX_CLOCKS <= clocks; board.speechAt += EXIDY_SFX_CLOCKS) {
		if (board.steps) {
			board.level += board.step;
			board.steps--;
		}
		int32_t const level = arcPair(&board.smooth[1], &low, arcPair(&board.smooth[0], &low, (int32_t) (board.level >> 16)));
		arcStreamAdd(&spoken, level, level);
	}
}

static void voiceClocks(int64_t at) {    // half a cycle of the speech chip's clock
	board.clockHigh ^= 1;
	if (!board.clockHigh) {
		enum { WAY = 14 };                // samples from one falling edge to the next
		speechTo(cycleAt(VOICE, at));
		int64_t const to = (int64_t) mc3417Clock(&board.speech, board.speechBit, false) << 16;
		board.step = (to - board.level) / WAY, board.steps = WAY;
	}
}

static uint8_t voiceIn(uint16_t port) {
	uint8_t data = 0xFF;
	if (!(port & 0x80)) {
		uint8_t const c = board.command;
		data = 0xF0 | (c & 8) | (c & 1) << 2 | (c & 4) >> 1 | (c & 2) >> 1;
	}
	return port & 0x40 ? data : (data & 0x7F) | (uint8_t) (board.clockHigh << 7);
}

static void voiceOut(uint16_t port, uint8_t data) {
	if (!(port & 0x10)) {
		board.speechBit = data & 1;
	}
	if (!(port & 0x20)) {
		riotPins(&board.riot, &riot, 1, (uint8_t) ((board.riot.pins[1] & ~1) | (data & 1)));
	}
}

// --- The simple sounds ---

static void ownTo(void) {                // the program's bit, and the tone
	static const int16_t wave[32] = {
		0x0F0F, 0x0F0F, 0x0F0F, 0x0606, 0x0606, 0x0909, 0x0909, 0x0606, 0x0606, 0x0909, 0x0606, 0x0D0D, 0x0F0F, 0x0F0F, 0x0D0D, 0x0000,
		-0x191A, -0x2122, -0x1E1F, -0x191A, -0x1314, -0x191A, -0x1819, -0x1819, -0x1819, -0x1314, -0x1314, -0x1314, -0x1819, -0x1E1F, -0x1E1F, -0x1819,
	};
	int64_t const now = cycleNow(GAME);
	uint64_t const step = board.sings ? ((uint64_t) hw.m->tone * 1000 << 32) / (0xFF - board.pitch) / (705562 / STEPS) : 0;
	for (; board.toneAt + STEPS <= now; board.toneAt += STEPS) {
		// The bit is 0.99 of the loudest, the tone a quarter of its wave
		int32_t const level = (board.last & 1 ? 32440 : 0) + (board.sings ? wave[board.phase >> 32 & 31] / 4 : 0);
		arcDacLevels(&board.bit, (int16_t) (level > 32767 ? 32767 : level), (int16_t) (level > 32767 ? 32767 : level));
		arcDacTo(&board.bit, STEPS, board.toneAt + STEPS, &own);
		board.phase += step;
	}
}

static void sing(uint8_t pitch) {
	board.pitch = pitch;
	board.sings = board.note && pitch != 0xFF && pitch != 0;
}

static void soundsFirst(uint8_t data) {
	uint8_t const up = data & ~board.last, down = ~data & board.last;
	ownTo();
	if (hw.notes && down & 0x80) {
		board.bank = 0;
	}
	if ((down & 0x02 && !arcSamplePlaying(&board.samples, 0)) || up & 0x02) {
		arcSampleStart(&board.samples, 0, 1, false);
	}
	if (up & 0x20) {
		arcSampleStart(&board.samples, 1, data & 0x40 ? 0 : 2, false);
	}
	if (data & 0x10) {
		arcSampleStop(&board.samples, 2);
	} else if ((data ^ board.last) & 0x08) {
		arcSampleStart(&board.samples, 2, data & 0x08 ? 3 : 4, true);
	}
	if (down & 0x80) {
		board.note = 0;
		sing(board.pitch);
	}
	if (up & 0x80) {
		board.note = 1;
	}
	board.last = data;
}

static void soundsSecond(uint8_t data) {
	ownTo();
	if (!hw.notes) {
		sing(data);
		return;
	}
	if (data & ~board.second & 1) {
		board.bank = (board.bank + 1) & 15;
		sing(hw.notes[(data & 2) << 3 | board.bank]);
	}
	board.second = data;
}

// --- The game ---

static uint8_t controls(void) {
	uint8_t data = (uint8_t) *hw.controls;
	if (hw.dial) {                          // a wheel's steps, one at a time: that it has moved, and which way
		uint8_t const place = (uint8_t) *hw.dial;
		data &= (uint8_t) ~0x44;
		if (place != board.dial) {
			bool const isUp = (uint8_t) (place - board.dial) < 0x80;
			board.dial += isUp ? 1 : 0xFF;
			data |= 0x40 | (isUp ? 0x04 : 0);
		}
	}
	return data;
}

static void tell(uint8_t touched, bool isBlank) {  // what the program will read about this interrupt
	uint8_t data = (uint8_t) *hw.source;
	if (hw.m->coins == FIRST_COINS || hw.m->coins == SECOND_COINS) {
		uint8_t const second = *hw.switches & 1;
		data |= (uint8_t) ((hw.m->coins == FIRST_COINS ? !second : second) << 5) | (uint8_t) ((~controls() >> 7 & 1) << 6);
	} else if (hw.m->coins == COPIES_COINS) {
		data |= controls() >> 7 << 6;
	}
	data = (uint8_t) ((data & ~0x1C) | ((touched ^ hw.m->turned) & hw.m->asks));
	board.seen = isBlank ? data & 0x7F : data | (hw.m->coins != NONE ? 0x80 : 0);
}

static uint8_t readOther(uint16_t at) {
	switch (at >> 8) {
	case 0x1A: case 0x1C: return at & 0xFF || hw.romSize <= 0x10000 ? 0 : (uint8_t) *hw.more[at >> 8 == 0x1A ? 2 : 1];
	case 0x51:
		switch (at & 3) {
		case 0: return (uint8_t) *hw.switches;
		case 1: return controls();
		case 3:
			board.cpu.cpu.irq = 0;
			arc6502Stop();
			return board.seen;
		default: return 0;
		}
	case 0x52:
		if (at == 0x5213) {
			return (uint8_t) *hw.more[0];
		}
		return hw.m->sounds && at < 0x5210 ? piaRead(&board.pias[GAME], &pias[GAME], at & 3) : 0;
	default: return 0;
	}
}

static void bankTo(uint8_t data) {
	board.bank = data & 0x1F;
	uint32_t const from = 0x10000 + board.bank * 0x2000u;
	arc6502Map(&bus, 0x2000, 0x3FFF, from + 0x2000 <= hw.romSize ? hw.rom + from : NULL, NULL);
}

static void writeOther(uint16_t at, uint8_t data) {
	bool const isCopy = hw.m->coins == COPIES_COINS;
	switch (at >> 8) {
	case 0x20:
		if (hw.romSize > 0x10000 && at == 0x2000) {
			bankTo(data);
		}
		break;
	case 0x50:
		if (!isCopy) {
			board.places[at >> 6 & 3] = data;
		} else if (at < 0x5002) {
			board.places[at & 1] = data;
		}
		break;
	case 0x51:
		if (!(at & 3)) {
			board.objects = data;
		} else if ((at & 3) == 1) {
			board.shown = data;
		}
		break;
	case 0x52:
		if (at >= 0x5210 && at < 0x5213) {
			board.colors[at & 3] = data;
		} else if (hw.m->sounds && at < 0x5210) {
			piaWrite(&board.pias[GAME], &pias[GAME], at & 3, data);
		} else if (at == 0x5200) {
			soundsFirst(data);
		} else if (at == 0x5201) {
			soundsSecond(data);
		}
		break;
	case 0x53:
		if (isCopy && at < 0x5302) {
			board.places[2 | (at & 1)] = data;
		}
		break;
	default: break;
	}
}

// --- The picture ---

static bool objectDot(const uint8_t* object, int x, int y) {
	return x >= 0 && x < OBJECT && y >= 0 && y < OBJECT && object[y * OBJECT + x];
}

static void touch(int x, int y, uint8_t what) {
	if (board.hits < HITS) {
		// MAME has the interrupt come where line and dot are the other way round
		unsigned const line = (unsigned) ((arcMameLike ? x : y) + BLANK) % LINES;
		uint32_t const at = (uint32_t) ((int) (line * LINE) + (arcMameLike ? y : x));
		unsigned i = board.hits++;
		for (; i > 0 && board.hitAt[i - 1] > at; i--) {
			board.hitAt[i] = board.hitAt[i - 1], board.hitWhat[i] = board.hitWhat[i - 1];
		}
		board.hitAt[i] = at, board.hitWhat[i] = what;
	}
}

static bool ground(int x, int y) {
	return x >= 0 && x < WIDTH && y >= 0 && y < HEIGHT && dots[y][x];
}

static void show(void) {
	static const uint8_t bits[8] = { 0, 7, 0, 6, 4, 3, 2, 1 };  // where each color is in the three latches
	uint32_t colors[8];
	for (unsigned i = 0; i < 8; i++) {
		colors[i] = (board.colors[2] >> bits[i] & 1 ? 0xFF0000u : 0) | (board.colors[1] >> bits[i] & 1 ? 0xFF00u : 0) | (board.colors[0] >> bits[i] & 1 ? 0xFFu : 0);
	}

	const uint8_t* const characters = hw.ownCharacters ? hw.rom + 0x4800 : board.characters;
	for (unsigned place = 0; place < sizeof(board.video); place++) {
		unsigned const code = board.video[place], x = (place & 31) * 8, y = place >> 5 << 3;
		uint8_t const first = hw.m->two ? 4 + (code >> 6 & 2) : 4 + (code >> 6);
		for (unsigned k = 0; k < 8; k++) {
			unsigned const line = characters[code << 3 | k], other = hw.m->two ? characters[0x800 | code << 3 | k] : 0;
			for (unsigned j = 0; j < 8; j++) {
				dots[y + k][x + j] = line << j & 0x80 ? (uint8_t) (first + (other << j >> 7 & 1)) : 0;
			}
		}
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = colors[dots[y][x]];
		}
	}

	bool const isFirst = !(board.shown & 0x80) || board.shown & 0x10 || !hw.m->asks;
	unsigned const codes[2] = { (board.objects & 15) + (board.shown & 0x20 ? 16 : 0), 32 + (board.objects >> 4) + (board.shown & 0x40 ? 16 : 0) };
	const uint8_t* objects[2];
	int x[2], y[2];
	for (unsigned i = 0; i < 2; i++) {
		objects[i] = hw.objects.dots + (size_t) (codes[i] % hw.objects.count) * OBJECT * OBJECT;
		x[i] = 232 - board.places[2 * i], y[i] = 240 - board.places[2 * i + 1];
	}
	for (unsigned i = 2; i-- > (isFirst ? 0u : 1u);) {
		int const top = !i && y[0] < 0 ? 0 : y[i];
		for (int k = 0; k < OBJECT; k++) {
			for (int j = 0; j < OBJECT; j++) {
				if (objects[i][k * OBJECT + j] && top + k >= 0 && top + k < HEIGHT && x[i] + j >= 0 && x[i] + j < WIDTH) {
					arcPicture[(top + k) * WIDTH + x[i] + j] = colors[i ? 3 : 1];
				}
			}
		}
	}

	// What touches what, for the coming picture's interrupts
	board.hits = board.hitNext = 0;
	for (int k = 0; k < OBJECT && hw.m->asks; k++) {
		for (int j = 0; j < OBJECT; j++) {
			if (isFirst && objects[0][k * OBJECT + j]) {
				uint8_t const what = (ground(x[0] + j, y[0] + k) ? 0x04 : 0) | (objectDot(objects[1], j - (x[1] - x[0]), k - (y[1] - y[0])) ? 0x10 : 0);
				if (what & hw.m->asks) {
					touch(x[0] + j, y[0] + k, what);
				}
			}
			if (objects[1][k * OBJECT + j] && hw.m->asks & 8 && ground(x[1] + j, y[1] + k)) {
				touch(x[1] + j, y[1] + k, 8);
			}
		}
	}
}

// --- Turns ---

static int64_t hitTime(void) {
	return board.hitNext < board.hits ? board.hitAt[board.hitNext] * hw.frame / DOTS : NEVER;
}

static int64_t riotTime(void) {
	return hw.m->sounds ? unitsOf(SOUND, board.riot.ends) : NEVER;  // (once it is through, too: MAME stops there every 256 clocks)
}

static int64_t next(void) {
	int64_t const times[] = { hitTime(), riotTime(), board.voiceClock, board.strikes, laterNext(&board.later) };
	int64_t first = times[0];
	for (unsigned i = 1; i < sizeof(times) / sizeof(times[0]); i++) {
		first = times[i] < first ? times[i] : first;
	}
	return first;
}

static void happen(int64_t now) {
	struct LaterOne one;
	for (int64_t at = next(); at <= now; at = next()) {
		if (laterTake(&board.later, at, &one)) {
			if (one.what == LATER_SOUND_ASKS) {
				board.sound.cpu.irq = one.data && asksNow();
				arc6502Seen(&board.sound);
			} else {
				if (board.voice.held && !one.data) {
					arcZ80Reset(&board.voice);
				}
				board.voice.held = one.data;
			}
		} else if (hitTime() <= at) {
			tell(board.hitWhat[board.hitNext], board.hitAt[board.hitNext] < BLANK * LINE);
			board.hitNext++;
			board.cpu.cpu.irq = 1;
			arc6502Seen(&board.cpu);
		} else if (riotTime() <= at) {
			riotTo(&board.riot, &riot, board.riot.ends);
		} else if (board.voiceClock <= at) {
			voiceClocks(at);
			board.voiceClock += hw.voicePeriod;
		} else {
			board.cpu.cpu.nmi = true;
			arc6502Seen(&board.cpu);
			board.strikes += hw.units / 600;
			board.strikesRest += (uint32_t) (hw.units % 600);
			board.strikes += board.strikesRest >= 600 ? 1 : 0;
			board.strikesRest -= board.strikesRest >= 600 ? 600 : 0;
		}
	}
}

static void runGame(int64_t until) {
	running = GAME;
	arc6502Run(&board.cpu, &bus, (until * arcCpuPercent + 99) / 100);
	running = -1;
	board.at[GAME] = paced(board.cpu.clock);
}

static void runSound(int64_t until) {
	running = SOUND;
	arc6502Run(&board.sound, &soundBus, until);
	running = -1;
	board.at[SOUND] = board.sound.clock;
}

static void runVoice(int64_t until) {
	running = VOICE;
	arcZ80Run(&board.voice, &voiceBus, until);
	running = -1;
	board.at[VOICE] = board.voice.clock;
}

// --- The board ---

static void mapSet(void) {
	if (hw.romSize > 0x10000) {
		bankTo(board.bank);
	}
}

static void stateLoaded(void) {
	arc6502Loaded(&board.cpu);
	board.phase &= (UINT64_C(32) << 32) - 1;
	board.late &= 1, board.note &= 1, board.sings &= 1;
	if (hw.m->sounds) {
		arc6502Loaded(&board.sound);
		piaLoaded(&board.pias[GAME]), piaLoaded(&board.pias[SOUND]);
		riotLoaded(&board.riot);
		exidySfxLoaded(&board.sfx);
	} else {
		arcDacLoaded(&board.bit, STEPS);
		board.bank &= 15;
		board.sings = board.sings && board.pitch != 0xFF && board.pitch != 0;
	}
	if (hw.m->voice) {
		arcZ80Loaded(&board.voice);
		mc3417Loaded(&board.speech);
		board.clockHigh &= 1, board.speechBit &= 1, board.held &= 1;
		board.voiceClock = board.voiceClock < 0 || board.voiceClock > hw.frame ? 0 : board.voiceClock;
	}
	laterLoaded(&board.later);
	board.hits = board.hits > HITS ? HITS : board.hits, board.hitNext = board.hitNext > board.hits ? board.hits : board.hitNext;
	for (unsigned n = 0; n < CPUS; n++) {
		board.early[n] = board.early[n] < 0 || (hw.unit[n] && board.early[n] >= hw.unit[n]) ? 0 : board.early[n];
	}
	board.strikes = board.strikes < 0 ? 0 : board.strikes;
	board.strikesRest %= 600;
	mapSet();
}

static void unload(void) {
	arcTilesFree(&hw.objects);
	arcSamplesFree();
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(machines[i].name, arcGame.set->machine)) {
			hw.m = &machines[i];
		}
	}
	const struct ArcMemory* const rom = arcMemory("maincpu");
	const struct ArcMemory* const soundRom = arcMemory("soundbd:audiocpu");
	const struct ArcMemory* const voiceRom = arcMemory("soundbd:cvsdcpu");
	const struct ArcMemory* const objects = arcMemory("gfx1");
	const struct ArcMemory* const notes = arcMemory("targ");
	if (!hw.m || !rom || rom->size < 0x10000 || !objects || (hw.m->sounds && (!soundRom || soundRom->size < 0x8000)) ||
		(hw.m->voice && (!voiceRom || voiceRom->size < 0x4000))) {
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	struct ArcLayout layout = { OBJECT, OBJECT, 1, objects->size / 32, 256, { 0 }, { 0 }, { 0 } };
	for (uint32_t i = 0; i < OBJECT; i++) {
		layout.x[i] = i < 8 ? i : 128 + (i & 7), layout.y[i] = 8 * i;
	}
	if (!arcTilesLoad(&hw.objects, objects, &layout) || !hw.objects.count) {
		snprintf(problem, size, "this set's objects are missing");
		unload();
		return false;
	}
	hw.rom = rom->data, hw.romSize = rom->size;
	hw.ownCharacters = !strcmp(hw.m->name, "sidetrac");
	hw.soundRom = soundRom ? soundRom->data : NULL;
	hw.notes = notes && notes->size >= 32 ? notes->data : NULL;
	hw.switches = arcPort("DSW"), hw.controls = arcPort("IN0"), hw.source = arcPort("INTSOURCE");
	hw.more[0] = arcPort("IN2"), hw.more[1] = arcPort("IN3"), hw.more[2] = arcPort("IN4");
	hw.dial = !strcmp(hw.m->name, "teetert") ? arcPort("DIAL") : NULL;

	// Time: units of which each processor's cycle has a whole number. MAME's processors run at whole numbers of cycles a second
	static const int32_t exact[CPUS] = { 1431818, 1128900, 564450 }, whole[CPUS] = { 894886, 705562, 352781 };
	hw.units = arcMameLike ? INT64_C(631397555932) : INT64_C(1010237087625);
	memcpy(hw.unit, arcMameLike ? whole : exact, sizeof(hw.unit));
	hw.frame = hw.units / 94075 * 1568 + hw.units % 94075 * 1568 / 94075;  // 94,080 dots of 5,644,500 a second
	hw.voicePeriod = (int64_t) ((double) hw.units * 0.693 * (2400 + 2 * 20000) * 2200e-12 / 2);

	// Memory
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6502, bus.readOther = readOther, bus.writeOther = writeOther;
	bool const isFax = hw.romSize > 0x10000;
	arc6502Map(&bus, 0, isFax ? 0x7FF : 0x3FF, board.ram, board.ram);
	if (!hw.m->sounds) {
		arc6502Map(&bus, 0x0800, 0x3FFF, hw.rom + 0x0800, NULL);
		arc6502Map(&bus, 0xFF00, 0xFFFF, hw.rom + 0x3F00, NULL);
		if (!strcmp(hw.m->name, "phantoma")) {
			arc6502Map(&bus, 0xF800, 0xFFFF, hw.rom + 0xF800, NULL);
		}
	} else {
		arc6502Map(&bus, 0x8000, 0xFFFF, hw.rom + 0x8000, NULL);
	}
	arc6502Map(&bus, 0x4000, 0x43FF, board.video, board.video);
	if (hw.m->characters == 0x4800) {
		arc6502Map(&bus, 0x4800, 0x4FFF, hw.ownCharacters ? hw.rom + 0x4800 : board.characters, hw.ownCharacters ? NULL : board.characters);
	} else {
		arc6502Map(&bus, 0x6000, 0x6FFF, board.characters, board.characters);
	}
	arc6502Map(&bus, 0x4400, 0x47FF, board.video, board.video);

	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.kind = ARC_6502, soundBus.readOther = soundRead, soundBus.writeOther = soundWrite;
	if (hw.m->sounds) {
		arc6502Map(&soundBus, 0x5800, 0x7FFF, hw.soundRom + 0x5800, NULL);
		arc6502Map(&soundBus, 0xD800, 0xFFFF, hw.soundRom + 0x5800, NULL);
	}
	pias[GAME] = (struct PiaBus) { .in = gamePort, .out = gameGives, .line = gameLine, .asks = gameAsks };
	pias[SOUND] = (struct PiaBus) { .in = soundPort, .out = soundGives, .line = soundLine, .asks = soundAsks };
	riot = (struct RiotBus) { .out = riotGives, .asks = soundAsks };
	memset(&voiceBus, 0, sizeof(voiceBus));
	voiceBus.in = voiceIn, voiceBus.out = voiceOut;
	for (unsigned at = 0; at < 0x10000 && hw.m->voice; at += 0x4000) {
		arcZ80Map(&voiceBus, (uint16_t) at, (uint16_t) (at + 0x3FFF), voiceRom->data, NULL);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAME_RATE, arcOutput.soundRate = SAMPLES * FRAME_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram, isFax ? 0x800 : 0x400, 0 };
	arcWatched[0] = (struct ArcWork) { board.ram, 0x400, 0 };
	arcWatched[1] = (struct ArcWork) { board.video, 0x400, 0x4000 };
	arcWatched[2] = (struct ArcWork) { hw.ownCharacters ? rom->data + 0x4800 : board.characters, 0x800, hw.m->characters };
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (hw.m->sounds) {
		arcStreamPart(&effects);
	} else {
		static const char* const names[] = { "expl", "shot", "sexpl", "spslow", "spfast", NULL };
		arcSamplesLoad("targ", names, problem, size);
		arcStreamPart(&own);
		arcStreamPart(&recorded);
	}
	if (hw.m->voice) {
		arcStreamPart(&spoken);
	}
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	memcpy(board.colors, hw.m->colors, sizeof(board.colors));
	board.voiceClock = board.strikes = NEVER;
	mapSet();
	if (hw.m->sounds) {
		// Both PIAs are reset one after the other, the game's first, and what the first told the second is lost by it
		for (unsigned i = 0; i < 2; i++) {
			piaPower(&board.pias[i]);
			piaReset(&board.pias[i], &(struct PiaBus) { .in = gamePort, .out = NULL, .line = NULL, .asks = NULL });
		}
		board.from[GAME][0] = board.from[GAME][1] = board.from[SOUND][0] = 0xFF;
		board.pias[GAME].first[1] = 1;
		riotPower(&board.riot);
		exidySfxPower(&board.sfx);
		arcStreamSet(&effects, EXIDY_SFX_HERTZ, arcOutput.soundRate, 0.5);
		riotReset(&board.riot, &riot);
		arc6502Power(&board.sound, &soundBus);
	} else {
		arcSamplesPower(&board.samples);
		arcDacPower(&board.bit);
		arcStreamSet(&own, 11289000.0 / 16 / STEPS, arcOutput.soundRate, 1.0);
		arcStreamSet(&recorded, arcOutput.soundRate, arcOutput.soundRate, 0.25);
	}
	if (hw.m->voice) {
		arcZ80Power(&board.voice);
		mc3417Power(&board.speech);
		board.held = board.voice.held = 0;
		board.command = 0xFF;
		board.voiceClock = hw.voicePeriod;
		arcStreamSet(&spoken, EXIDY_SFX_HERTZ, arcOutput.soundRate, 0.3086);
	}
	if (hw.dial) {
		board.strikes = hw.units / 600;
		board.strikesRest = (uint32_t) (hw.units % 600);
	}
	arc6502Power(&board.cpu, &bus);
	board.late = arcMameLike;                // (MAME's screens start at a blank that nobody is told of)
}

static void frame(void) {
	if (!board.late) {
		tell(0, true);
		board.cpu.cpu.irq = 1;
		arc6502Seen(&board.cpu);
	}
	hw.turns = (struct Turns) { .cpus = { { runGame, &board.at[GAME], hw.unit[GAME], NULL, (int32_t) board.early[GAME] },
		{ runSound, &board.at[SOUND], hw.unit[SOUND], NULL, (int32_t) board.early[SOUND] },
		{ runVoice, &board.at[VOICE], hw.unit[VOICE], &board.voice.held, (int32_t) board.early[VOICE] } },
		.count = hw.m->voice ? 3 : hw.m->sounds ? 2 : 1, .longest = hw.m->voice ? hw.units / 1920 : hw.m->sounds ? hw.units / 600 : hw.frame, .next = next, .happen = happen };
	turnsRun(&hw.turns, 0, hw.frame);
	show();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	int64_t cycles[CPUS] = { 0 };
	for (unsigned n = 0; n < hw.turns.count; n++) {
		cycles[n] = (hw.frame + board.early[n]) / hw.unit[n];
	}
	if (hw.m->sounds) {
		exidySfxTo(&board.sfx, 2 * cycles[SOUND], &effects);
		arcStreamMix(&effects, sums, SAMPLES);
	} else {
		ownTo();
		arcStreamMix(&own, sums, SAMPLES);
		arcSamplesTo(&board.samples, SAMPLES, (unsigned) arcOutput.soundRate, &recorded);
		arcStreamMix(&recorded, sums, SAMPLES);
	}
	if (hw.m->voice) {
		speechTo(cycles[VOICE]);
		arcStreamMix(&spoken, sums, SAMPLES);
	}
	arcSoundFinish(sums, SAMPLES);

	for (unsigned n = 0; n < hw.turns.count; n++) {
		board.early[n] = (hw.frame + board.early[n]) % hw.unit[n];
	}
	arc6502Frame(&board.cpu, cycles[GAME] * arcCpuPercent / 100);
	board.at[GAME] = paced(board.cpu.clock);
	if (hw.m->sounds) {
		arc6502Frame(&board.sound, cycles[SOUND]);
		board.at[SOUND] = board.sound.clock;
		riotFrame(&board.riot, cycles[SOUND]);
		exidySfxFrame(&board.sfx, 2 * cycles[SOUND]);
	} else {
		board.toneAt -= cycles[GAME];
		arcDacFrame(&board.bit, cycles[GAME]);
	}
	if (hw.m->voice) {
		arcZ80Frame(&board.voice, cycles[VOICE]);
		board.at[VOICE] = board.voice.clock;
		board.speechAt -= cycles[VOICE];
		board.voiceClock -= hw.frame;
	}
	laterFrame(&board.later, hw.frame);
	board.strikes -= board.strikes == NEVER ? 0 : hw.frame;
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard exidyBoard = { "Exidy's boards of 1979 to 1983", load, unload, power, frame, mode };

/* Copyright (c) Nicola Salmoria, Dan Boris
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's snk/snk6502.cpp, snk/snk6502_a.cpp and snk/snk6502_v.cpp (BSD-3-Clause). */

// SNK's 6502 boards of 1980 to 1982, which Rock-Ola had too: two maps of 8 by 8 dots, the front one's characters in RAM, and a 6845 for the timing. A circuit
// plays tunes out of a ROM on up to three voices, whose waves the program forms. SN76477s and single parts make the other noises, and an HD38880 speaks.
// Nobody has read out that chip's own ROM or measured most of the noises: they are played from recordings.

#include "snk6502.h"

#include <stdio.h>
#include <string.h>

#include "../cpu6502.h"
#include "../crtc6845.h"
#include "../discrete/discrete.h"
#include "../samples.h"
#include "../slices.h"
#include "../sn76477.h"
#include "../tiles.h"

enum {
	SIDE = 256, HEIGHT = 224, CELLS = 32, LETTERS = 256, PENS = 4, GROUPS = 8, HUES = 64, BACK = HUES,
	TICKS = 11289000 / 8, CHARACTER = 2,          // a tick is half a character of the 6845's
	MAME_CHARACTERS = 705562,                     // a second: MAME leaves out the half that is there too
	COLUMNS = 45, LINES = 262, SLICE = COLUMNS * CHARACTER,
	WAITS = 0x4000,                               // from there on the faster boards' reads take a cycle more
	RATE = 48000, VOICES = 3, WAVE = 16, TUNE = 0x800, ONE = 1 << 16, UPDATE_BITS = 20,
};
enum Area { FRONT = 0x400, REAR = 0x800, LOOKS = 0xC00, DOTS = 0x1000, RAM = 0x2000 };
enum Port { IN0, IN1, DSW, IN2, PORTS };
enum Effects { SASUKE, SATANSAT, VANGUARD, FANTASY };
struct Machine {
	const char* name;
	enum Effects effects;
	uint16_t registers;                           // where the 6845 is, and what follows it
	bool speaks;
	uint8_t up;                                   // the lines by which both maps lie higher
	uint32_t steps;                               // of a wave's 128th, at a note's highest pitch, in a second (some of these were measured)
	double beat;                                  // how long a tune's note takes
	double recorded;                              // the recordings' loudness
};
static const struct Machine machines[] = {
	{ "sasuke", SASUKE, 0x3000, false, 0, 35300, 0.693147180559945309 * 19000 * 1e-6, 0.12 },
	{ "satansat", SATANSAT, 0x3000, false, 0, 38000, 0.693147180559945309 * 37000 * 1e-6, 0.25 },
	{ "vanguard", VANGUARD, 0x3000, true, 0, 43000, 1 / 41.6, 0.25 },
	{ "fantasy", FANTASY, 0x2000, true, 0, 43000, 1 / 41.6, 0.5 },
	{ "nibbler", FANTASY, 0x2000, false, 0, 43000, 1 / 41.6, 0.5 },
	{ "pballoon", FANTASY, 0xB000, false, 16, 43000, 1 / 40.3, 0.5 },
};

struct Voice {
	uint32_t at, step;                            // how far it is in its wave and how fast it goes, in 1/65536 of a sixteenth
	uint16_t from, mask, note;                    // its tune in the ROM, and where it is in that
	uint8_t mute, spare;
	int16_t wave[WAVE];
};
static struct {
	struct Arc6502 cpu;
	struct ArcClock clock, soundClock, stepClock;
	struct Crtc6845 crtc;
	int32_t length, unseen;                       // of a picture, and of the blank in it
	int64_t updateAt, updated;                    // MAME's next update of its sounds, in parts of a tick, and the last one, in ticks
	int64_t played, recorded;                     // the samples that the voices and the recordings have given in this frame
	struct Voice voices[VOICES];
	int32_t beat;                                 // how much of a note has gone by, in 1/65536 of a sample
	struct ArcSamples records;
	struct Sn76477 noise;
	uint32_t address;                             // what the speech chip is to say
	uint8_t command, digits;
	uint8_t once;                                 // the first voice's tune ends, instead of beginning anew
	uint8_t last;                                 // written to the effects
	uint8_t scroll[2], back, bank, turned, asks, coins, coinLow, late, cycles;
	uint8_t ram[RAM];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	struct { uint8_t music, count; } answers[PORTS];
	const uint8_t *program, *tunes;
	struct ArcTiles rear;
	uint32_t hues[HUES + 1];
	uint32_t ticks;                               // a second
	uint32_t steps;                               // a sample, at a note's highest pitch
	int32_t beat;
	int64_t update;
	struct Sn76477Rates noise;
	struct ArcStream* bomb;
} hw;
static struct Arc6502Bus bus;
static struct ArcStream tones, records, noise;
static uint16_t dots[SIDE * HEIGHT];
static struct ArcCanvas canvas = { .dots = dots, .width = SIDE, .height = HEIGHT };
static uint16_t frontPens[GROUPS][PENS], rearPens[GROUPS][PENS];
static uint8_t letterDots[LETTERS * 64], seen[RAM - DOTS];
static const struct ArcTiles letters = { letterDots, LETTERS, 8, 8 };

// --- The voices ---

static void voiceStep(struct Voice* v) {
	unsigned const pitch = hw.tunes[v->from + v->note];
	v->step = v->mute ? v->step : pitch == 0xFF ? 0 : hw.steps / (256 - pitch);
}

static void beatNext(void) {
	for (unsigned n = 0; n < VOICES; n++) {
		board.voices[n].note = (uint16_t) (board.voices[n].note + 1) & board.voices[n].mask;
		voiceStep(&board.voices[n]);
	}
	board.voices[0].mute |= !board.voices[0].note && board.once;
}

static void voicesTo(int64_t sample) {
	for (unsigned n = 0; n < VOICES && board.played < sample; n++) {
		voiceStep(&board.voices[n]);
	}
	for (; board.played < sample; board.played++) {
		int32_t sum = 0;
		for (struct Voice* v = board.voices; v < board.voices + VOICES; v++) {
			if (!v->mute && v->step) {
				uint32_t const at = v->at + v->step;
				int32_t const part = at & (ONE - 1);
				sum += (v->wave[v->at >> 16 & (WAVE - 1)] * (ONE - part) + v->wave[at >> 16 & (WAVE - 1)] * part) >> 16;
				v->at = at;
			}
		}
		arcStreamAdd(&tones, sum, sum);
		board.beat += ONE;
		if (board.beat >= hw.beat) {
			beatNext();
			board.beat -= hw.beat;
		}
	}
}

static void voiceSet(unsigned n, bool on) {
	struct Voice* const v = &board.voices[n];
	v->note = on && !v->mute ? v->note : 0;
	v->mute = !on;
}

static void tuneSet(unsigned n, unsigned tune, uint16_t mask) {
	board.voices[n].from = (uint16_t) (n * TUNE + tune * 0x100), board.voices[n].mask = mask;
}

// A wave out of a counter's four bits: the program chooses how much each of them adds.
static void waveSet(unsigned n, const uint8_t* adds, int scale) {
	int const middle = (adds[0] + adds[1] + adds[2] + adds[3] + 1) / 2;
	for (int i = 0; i < WAVE; i++) {
		int const level = (i & 1 ? adds[0] : 0) + (i & 2 ? adds[1] : 0) + (i & 4 ? adds[2] : 0) + (i & 8 ? adds[3] : 0);
		board.voices[n].wave[i] = (int16_t) ((level - middle) * scale);
	}
}

static void waveOld(unsigned n, unsigned bits) {     // each of them adds as much as another, or nothing
	enum { SCALE = 65535 / 16 };
	waveSet(n, (const uint8_t[]) { bits & 1, bits >> 1 & 1, bits >> 2 & 1, bits >> 3 & 1 }, SCALE);
}

static void waveNew(unsigned n, unsigned bits) {
	enum { SCALE = 65535 / 160, FULL = 16 };
	uint8_t adds[4] = { 0, bits & 8 ? 8 : bits & 4 ? 4 : bits & 2, bits & 4 ? 8 : bits & 10 ? 4 : 0, bits & 3 ? 8 : bits & 4 ? 4 : bits & 8 ? 2 : 0 };
	adds[0] = adds[1] >> 1;
	bool const doubled = adds[0] + adds[1] + adds[2] + adds[3] < FULL;
	for (unsigned i = 0; i < 4; i++) {
		adds[i] = (uint8_t) (adds[i] << doubled);
	}
	waveSet(n, adds, SCALE);
}

// --- The noises and the speech ---

static const char* const oldRecords[] = { "hit", "boss_start", "shot", "boss_attack", NULL };
enum { SHOT, BURST, WORDS };
static const char* const vanguardRecords[] = {
	"fire", "explsion", "vg_voi-0", "vg_voi-1", "vg_voi-2", "vg_voi-3", "vg_voi-4", "vg_voi-5", "vg_voi-6", "vg_voi-7", "vg_voi-8", "vg_voi-9", "vg_voi-a",
	"vg_voi-b", "vg_voi-c", "vg_voi-d", "vg_voi-e", "vg_voi-f", NULL
};
static const char* const fantasyRecords[] = {
	"ft_voi-0", "ft_voi-1", "ft_voi-2", "ft_voi-3", "ft_voi-4", "ft_voi-5", "ft_voi-6", "ft_voi-7", "ft_voi-8", "ft_voi-9", "ft_voi-a", "ft_voi-b", NULL
};
enum { SENTENCES = 16, SPEECH = 0 };                  // the speech has the recordings' first channel
static const uint16_t sentences[2][SENTENCES] = {     // where each begins in the speech ROMs, by which the program calls it
	{ 0x4000, 0x4325, 0x44A2, 0x45B7, 0x46EE, 0x4838, 0x4984, 0x4B01, 0x4C38, 0x4DE6, 0x4F43, 0x5048, 0x5160, 0x5289, 0x539E, 0x54CE },
	{ 0x4000, 0x4297, 0x44B6, 0x4682, 0x4927, 0x4BE0, 0x4CC2, 0x4E36, 0x5000, 0x5163, 0x52C9, 0x53FD },
};

// The bomb of the later boards: a noise lets a voltage through that falls after each hit, into filters.
#define BOMB_FALLS NODE_01
#define BOMB_NOISE NODE_02
#define BOMB_GATE NODE_03
static const discrete_op_amp_filt_info bombFilter = { RES_K(10.5), 0, RES_K(33), 0, RES_K(470), CAP_U(.01), CAP_U(.01), 0, 0, 12, -12 };
DISCRETE_SOUND_START(bomb)
	DISCRETE_INPUT_LOGIC(BOMB_FALLS)
	DISCRETE_INPUT_STREAM(BOMB_NOISE, 0)
	DISCRETE_RCDISC2(NODE_10, BOMB_FALLS, 0, RES_K(10) + RES_K(33), DEFAULT_TTL_V_LOGIC_1 - 0.5, RES_K(1), CAP_U(1))
	DISCRETE_CLAMP(BOMB_GATE, BOMB_NOISE, 0, 1)
	DISCRETE_SWITCH(NODE_11, 1, BOMB_GATE, 0, NODE_10)
	DISCRETE_OP_AMP_FILTER(NODE_20, 1, NODE_11, 0, DISC_OP_AMP_FILTER_IS_BAND_PASS_1M, &bombFilter)
	DISCRETE_RCFILTER(NODE_21, NODE_20, RES_K(22), CAP_U(.01))
	DISCRETE_RCFILTER(NODE_22, NODE_21, RES_K(22) + RES_K(22), CAP_P(2200))
	DISCRETE_RCFILTER(NODE_23, NODE_22, RES_K(22) + RES_K(22) + RES_K(22), CAP_U(.001))
	DISCRETE_OUTPUT(NODE_23, 32760.0 / 12)
DISCRETE_SOUND_END

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, board.cpu.clock - arcMameLike);
}

static void noiseTo(uint64_t ticks) {
	sn76477To(&board.noise, &hw.noise, arcCycles(&board.stepClock, ticks), &noise);
}

static void recordsTo(int64_t sample) {
	if (sample > board.recorded) {
		arcSamplesTo(&board.records, (unsigned) (sample - board.recorded), RATE, &records);
		board.recorded = sample;
	}
}

// MAME brings the voices up to the present only a few thousand times a second. What is written counts from the last of these times on, and what is read is as
// it was then.
static uint64_t voicesTime(uint64_t ticks) {
	for (; board.updateAt >> UPDATE_BITS <= (int64_t) ticks; board.updateAt += hw.update) {
		board.updated = board.updateAt >> UPDATE_BITS;
	}
	return !arcMameLike ? ticks : board.updated > 0 ? (uint64_t) board.updated : 0;
}

static void sasukeWrite(unsigned at, uint8_t data) {
	if (at) {
		tuneSet(0, data >> 4 & 7, 0xFF);
		board.once = 1;
		waveOld(0, 4 | (data >> 1 & 3) | (data & 8));
		return;
	}
	for (unsigned i = 0; i < 4; i++) {
		if (~data & board.last & 1 << i) {
			arcSampleStart(&board.records, i, i, false);
		}
	}
	if ((data ^ board.last) & 0x80) {
		board.voices[0].note = 0;
		voiceSet(0, data & 0x80);
	}
	board.last = data;
}

static void satansatWrite(unsigned at, uint8_t data) {
	if (at) {
		tuneSet(0, data >> 1 & 7, 0xFF);
		tuneSet(1, data >> 4 & 6, 0x1FF);
		board.once = 1;
		if (data & 0x01) {
			voiceSet(0, true);
		}
		voiceSet(1, data & 0x10);
		return;
	}
	if (data & ~board.last & 0x04) {
		arcSampleStart(&board.records, 0, BURST, false);
	}
	if (data & 0x08) {
		voiceSet(0, false);
	}
	waveOld(0, 4 | (data >> 4 & 3) | (data >> 3 & 8));
	waveOld(1, 7 | (data >> 4 & 8));
	board.last = data;
}

static void vanguardWrite(unsigned at, uint8_t data) {
	enum { FIRST_NOISE = 1, SECOND_NOISE = 2 };       // the recordings' channels
	if (at == 1) {
		tuneSet(1, data & 7, 0xFF);
		voiceSet(1, data & 0x08);
	} else if (at) {
		waveNew(0, (data & 3) | (data & 4) << 1 | (data & 8) >> 1);
		waveNew(1, data >> 4);
	} else {
		tuneSet(0, data & 7, 0xFF);
		board.once = 1;
		if (data & ~board.last & 0x20) {
			arcSampleStart(&board.records, FIRST_NOISE, SHOT, false);
		} else if (~data & board.last & 0x20) {
			arcSampleStop(&board.records, FIRST_NOISE);
		}
		if (data & ~board.last & 0x80) {
			arcSampleStart(&board.records, SECOND_NOISE, BURST, false);
		}
		if (data & 0x18) {
			voiceSet(0, data & 0x10);
		}
		noiseTo(nowTicks());
		sn76477Off(&board.noise, !(data & 0x40));
		board.last = data;
	}
}

static void fantasyWrite(unsigned at, uint8_t data) {
	switch (at) {
	case 0:
		tuneSet(0, data & 7, 0xFF);
		voiceSet(0, data & 0x08);
		voiceSet(2, data & 0x10);
		arcDiscreteWrite(nowTicks(), BOMB_FALLS, data & 0x80);
		break;
	case 1:
		tuneSet(1, data & 7, 0xFF);
		voiceSet(1, data & 0x08);
		break;
	case 2:
		waveNew(0, (data & 9) | (data & 2) << 1 | (data & 4) >> 1);
		waveNew(1, data >> 4);
		break;
	default:
		tuneSet(2, data >> 4 & 7, 0xFF);
		break;
	}
}

static void effectsWrite(unsigned at, uint8_t data) {
	static void (*const writes[])(unsigned, uint8_t) = { sasukeWrite, satansatWrite, vanguardWrite, fantasyWrite };
	uint64_t const now = nowTicks();
	recordsTo(arcCycles(&board.soundClock, now));
	voicesTo(arcCycles(&board.soundClock, voicesTime(now)));
	writes[hw.machine->effects](at, data);
}

// The speech chip takes a command, and with some of them data, four bits at a time.
static void speak(uint8_t data) {
	enum { STROBES = 0x30, ADDRESS = 2, FIRST_SETTING = 4, SECOND_SETTING = 6, SPEED = 8, STOP = 10, START = 12, DIGITS = 5 };
	uint8_t const four = data & 15;
	if ((data & STROBES) != STROBES) {
		return;
	}
	recordsTo(arcCycles(&board.soundClock, nowTicks()));
	if (board.command) {
		board.address |= board.command == ADDRESS ? (uint32_t) four << 4 * board.digits++ : 0;
		board.command = board.command == ADDRESS && board.digits < DIGITS ? ADDRESS : 0;
	} else if (four == ADDRESS || four == FIRST_SETTING || four == SECOND_SETTING || four == SPEED) {
		board.command = four;
		board.address = four == ADDRESS ? 0 : board.address, board.digits = four == ADDRESS ? 0 : board.digits;
	} else if (four == STOP) {
		arcSampleStop(&board.records, SPEECH);
	} else if (four == START && board.digits == DIGITS && !arcSamplePlaying(&board.records, SPEECH)) {
		bool const later = hw.machine->effects == FANTASY;
		for (unsigned i = 0; i < SENTENCES; i++) {
			if (sentences[later][i] && sentences[later][i] == board.address) {
				arcSampleStart(&board.records, SPEECH, i + (later ? 0 : WORDS), false);
				break;
			}
		}
	}
}

// --- The 6502 ---

static bool isOld(void) {
	return hw.machine->effects <= SATANSAT;
}

static uint8_t portRead(unsigned n) {
	unsigned value = *hw.port[n] & ~(uint32_t) (hw.answers[n].music | hw.answers[n].count);
	if (hw.answers[n].music) {
		voicesTo(arcCycles(&board.soundClock, voicesTime(nowTicks())));
		value |= board.voices[0].mute ? hw.answers[n].music : 0;
	}
	if (hw.answers[n].count) {                        // a counter with twice the 6502's clock (which MAME always finds a hair before its next step)
		unsigned const mask = hw.answers[n].count, count = (2 * (board.cycles + (unsigned) board.cpu.clock - 1) - 1) & 15;
		value |= count * (mask & (~mask + 1)) & mask;
	}
	return (uint8_t) value;
}

static uint8_t mainRead(uint16_t a) {
	uint16_t const first = (uint16_t) (isOld() ? 0xB004 : hw.machine->registers + 0x104);
	board.cpu.clock += a >= WAITS && !isOld();        // (the 6502 is held up)
	return a >= first && a < first + PORTS ? portRead(a - first) : a >= WAITS ? hw.program[a] : 0;
}

static void crtcWrite(unsigned port, uint8_t data) {
	struct Crtc6845Picture picture;
	int32_t const now = (int32_t) nowTicks();
	crtc6845To(&board.crtc, now, CHARACTER, board.unseen);
	crtc6845Write(&board.crtc, port, data);
	if (port && crtc6845Picture(&board.crtc, &picture)) {
		board.length = (int32_t) (picture.columns * picture.lines) * CHARACTER;
		board.unseen = (int32_t) (picture.columns * (picture.lines - picture.height)) * CHARACTER;
		crtc6845To(&board.crtc, now, CHARACTER, board.unseen);
	}
}

static void mainWrite(uint16_t a, uint8_t data) {
	enum { SOUND = 0x100, LOOK = 0x103, SCROLL_X = 0x200, SCROLL_Y = 0x300, WORDS_AT = 0x400 };
	unsigned const at = (unsigned) (a - hw.machine->registers);
	if (at < 2) {
		crtcWrite(at, data);
	} else if (isOld()) {
		switch (a) {
		case 0xB000: case 0xB001: effectsWrite(a & 1, data); break;
		case 0xB002: board.turned = data & 1, board.asks = data >> 1 & 1; break;
		case 0xB003: board.back = data & 3; break;
		default: break;
		}
	} else if (at >= SOUND && at <= LOOK) {
		if (at < LOOK || hw.machine->effects == FANTASY) {
			effectsWrite(at & 3, data);
		}
		if (at == LOOK) {
			board.back = data & 7, board.bank = ~data >> 3 & 1, board.turned = data >> 7;
		}
	} else if (at == SCROLL_X || at == SCROLL_Y) {
		board.scroll[at == SCROLL_Y] = data;
	} else if (at == WORDS_AT && hw.machine->speaks) {
		speak(data);
	}
}

static void interruptTaken(void) {
	board.cpu.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell frontCell(unsigned column, unsigned row) {
	unsigned const n = row * CELLS + column;
	return (struct ArcCell) { .tile = board.ram[FRONT + n], .pens = frontPens[board.ram[LOOKS + n] & (isOld() ? 3 : 7)] };
}

static struct ArcCell rearCell(unsigned column, unsigned row) {
	unsigned const n = row * CELLS + column, look = board.ram[LOOKS + n];
	return (struct ArcCell) { .tile = (board.ram[REAR + n] | board.bank << 8) % hw.rear.count, .pens = rearPens[isOld() ? look >> 2 & 3 : look >> 3 & 7] };
}

// The dots of the front characters that the program has changed since the last picture
static void lettersMake(void) {
	enum { PLANE = (RAM - DOTS) / 2 };
	const uint8_t* const now = board.ram + DOTS;
	unsigned const high = hw.machine->effects == SASUKE ? PLANE : 0;
	for (unsigned i = 0; i < PLANE; i++) {
		if (now[i] != seen[i] || now[i + PLANE] != seen[i + PLANE]) {
			seen[i] = now[i], seen[i + PLANE] = now[i + PLANE];
			for (unsigned bit = 0; bit < 8; bit++) {
				letterDots[i * 8 + bit] = (uint8_t) ((now[i ^ high] << bit >> 6 & 2) | (now[i ^ high ^ PLANE] << bit >> 7 & 1));
			}
		}
	}
}

static void show(void) {
	hw.hues[BACK] = hw.hues[isOld() ? HUES / 4 + board.back : HUES / 2 + PENS * board.back];
	lettersMake();
	arcCanvasStart(&canvas, BACK);
	arcMap(&canvas, &hw.rear, CELLS, CELLS, board.scroll[0], board.scroll[1] + hw.machine->up, board.turned, board.turned, rearCell);
	arcMap(&canvas, &letters, CELLS, CELLS, 0, hw.machine->up, board.turned, board.turned, frontCell);
	arcCanvasShow(&canvas, 0, 0, hw.hues);
}

// --- Loading ---

static void colorsMake(const struct ArcMemory* proms) {
	static const uint8_t weights[3] = { 0x21, 0x47, 0x97 }, blues[2] = { 0x52, 0xAD };
	unsigned const rear = isOld() ? HUES / 4 : HUES / 2;
	for (unsigned i = 0; i < HUES; i++) {
		unsigned const data = i < proms->size ? proms->data[i] : 0;
		unsigned levels[3] = { 0, 0, 0 };
		for (unsigned bit = 0; bit < 3; bit++) {
			levels[0] += data >> bit & 1 ? weights[bit] : 0, levels[1] += data >> (3 + bit) & 1 ? weights[bit] : 0;
			levels[2] += bit < 2 && data >> (6 + bit) & 1 ? blues[bit] : 0;
		}
		hw.hues[i] = levels[0] << 16 | levels[1] << 8 | levels[2];
	}
	for (unsigned group = 0; group < GROUPS; group++) {
		for (unsigned pen = 0; pen < PENS; pen++) {
			unsigned const hue = isOld() ? 4 * pen + (group & 3) : 4 * group + pen;
			frontPens[group][pen] = pen ? (uint16_t) hue : ARC_CLEAR;
			rearPens[group][pen] = pen ? (uint16_t) (rear + hue) : BACK;
		}
	}
}

static void clocksSet(void) {
	enum { SLOW = MAME_CHARACTERS, FAST = TICKS };
	unsigned const percent = arcCpuPercent;
	board.clock.hertz = (arcMameLike ? isOld() ? SLOW : FAST : isOld() ? 1 : 2) * (uint64_t) percent;
	board.clock.base = (arcMameLike ? 2 * MAME_CHARACTERS : 2) * 100ull;
	if (arcMameLike && percent == 100) {
		board.clock.hertz /= 100, board.clock.base /= 100;
	}
	board.soundClock.hertz = RATE, board.stepClock.hertz = SN76477_HERTZ, board.soundClock.base = board.stepClock.base = hw.ticks;
}

static bool isNoisy(void) {                       // it has an SN76477 that isn't played from recordings
	return hw.machine->effects >= VANGUARD;
}

static void stateLoaded(void) {
	enum { MOST = 1 << 22 };
	clocksSet();
	board.clock.rest %= board.clock.base, board.soundClock.rest %= hw.ticks, board.stepClock.rest %= hw.ticks;
	arc6502Loaded(&board.cpu);
	crtc6845Loaded(&board.crtc);
	bool const fine = board.length > 0 && board.length < MOST && board.unseen >= 0 && board.unseen < board.length;
	board.length = fine ? board.length : COLUMNS * LINES * CHARACTER, board.unseen = fine ? board.unseen : COLUMNS * (LINES - HEIGHT) * CHARACTER;
	board.played = board.played < -RATE || board.played > RATE ? 0 : board.played;
	board.recorded = board.recorded < 0 || board.recorded > RATE ? 0 : board.recorded;
	bool const timely = board.updateAt > -((int64_t) MOST << UPDATE_BITS) && board.updateAt < (int64_t) MOST << UPDATE_BITS;
	board.updateAt = timely ? board.updateAt : 0;
	board.beat = board.beat < 0 || board.beat >= hw.beat ? 0 : board.beat;
	for (unsigned n = 0; n < VOICES; n++) {
		struct Voice* const v = &board.voices[n];
		v->mask = v->mask == 0x1FF ? 0x1FF : 0xFF, v->note &= v->mask, v->from = v->from % (VOICES * TUNE) & 0xFF00, v->mute &= 1;
	}
	board.digits %= 6, board.once &= 1, board.back &= 7, board.bank &= 1, board.turned &= 1, board.asks &= 1, board.late &= 1;
	arcStreamLoaded(&tones);
	arcStreamLoaded(&records);
	if (isNoisy()) {
		sn76477Loaded(&board.noise);
		arcStreamLoaded(&noise);
	}
}

static void unload(void) {
	arcTilesFree(&hw.rear);
	arcSamplesFree();
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	const struct ArcMemory* const from = arcMemory("gfx1");
	if (!from) {
		return false;
	}
	uint32_t const half = (uint32_t) from->size / 2 * 8;
	bool const other = hw.machine->effects == SASUKE;
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 2, .count = half / 64, .step = 64, .plane = { other ? half : 0, other ? 0 : half } };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = i, l.y[i] = i * 8;
	}
	memset(letterDots, 0, sizeof(letterDots));
	memset(seen, 0, sizeof(seen));
	return arcTilesLoad(&hw.rear, from, &l);
}

static void portsLoad(void) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "DSW", "IN2" };
	for (unsigned i = 0; i < PORTS; i++) {
		struct ArcPortLine lines[4];
		unsigned const count = arcPortLines(tags[i], lines, 4);
		hw.port[i] = arcPort(tags[i]);
		for (unsigned k = 0; k < count && k < 4; k++) {
			hw.answers[i].music |= strstr(lines[k].name, "music0_playing") ? (uint8_t) lines[k].mask : 0;
			hw.answers[i].count |= strstr(lines[k].name, "sasuke_count_r") ? (uint8_t) lines[k].mask : 0;
		}
	}
}

static void busMake(void) {
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6502, bus.readOther = mainRead, bus.writeOther = mainWrite, bus.acknowledge = interruptTaken;
	arc6502Map(&bus, 0, RAM - 1, board.ram, board.ram);
	if (isOld()) {
		arc6502Map(&bus, 0x4000, 0x9FFF, hw.program + 0x4000, NULL);
		arc6502Map(&bus, 0xF800, 0xFFFF, hw.program + 0xF800, NULL);
	} else if (hw.machine->effects == FANTASY) {
		arc6502Map(&bus, 0x3000, 0x3FFF, hw.program + 0x3000, NULL);
	}
}

static bool noisesLoad(char* problem, size_t size) {
	enum Effects const effects = hw.machine->effects;
	if (effects == VANGUARD) {
		sn76477Rates(&hw.noise, &(struct Sn76477Parts) { .noise = 10e3, .filter = 30e3, .amplitude = 47e3, .feedback = 4.7e3 });
	} else if (effects == FANTASY) {
		sn76477Rates(&hw.noise, &(struct Sn76477Parts) { .noise = 470e3, .filter = 1.5e6, .filterCap = 220e-12, .amplitude = 470e3, .feedback = 4.7e3 });
		if (!arcDiscreteLoad(bomb, hw.ticks, noiseTo, problem, size)) {
			return false;
		}
		hw.bomb = arcDiscreteOutput(0, RATE, 0.5);
		arcDiscreteStream(0, &noise, (double) SN76477_HERTZ / SN76477_STEPS, 1.0);
	}
	if (effects != FANTASY || hw.machine->speaks) {
		arcSamplesLoad(effects == SASUKE ? "sasuke" : effects == FANTASY ? "fantasy" : "vanguard",
			effects == SASUKE ? oldRecords : effects == FANTASY ? fantasyRecords : vanguardRecords, problem, size);
	}
	return true;
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const tunes = arcMemory("snk6502"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.machine;
	}
	bool const whole = hw.machine && program && program->size >= 0x10000 && tunes && tunes->size >= (hw.machine->effects == FANTASY ? 3 : 2) * TUNE && proms;
	if (!whole || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	double const picture = COLUMNS * LINES / (double) MAME_CHARACTERS;
	float const refresh = (float) (1 / picture);          // MAME updates its sounds as often in a second as this times itself
	hw.program = program->data, hw.tunes = tunes->data;
	hw.ticks = arcMameLike ? 2 * MAME_CHARACTERS : TICKS;
	hw.steps = (uint32_t) ((double) (hw.machine->steps * 8) / RATE * ONE), hw.beat = (int32_t) (hw.machine->beat * RATE * ONE);
	hw.update = (int64_t) (hw.ticks / (double) (refresh * refresh) * (1 << UPDATE_BITS));
	colorsMake(proms);
	portsLoad();
	busMake();
	arcOutput.width = SIDE, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) hw.ticks / (COLUMNS * LINES * CHARACTER), arcOutput.soundRate = RATE;
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&tones);
	arcStreamPart(&records);
	if (isNoisy()) {
		arcStreamPart(&noise);
	}
	if (!noisesLoad(problem, size)) {
		unload();
		return false;
	}
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, FRONT, 0 };
	arcWatched[1] = (struct ArcWork) { board.ram + FRONT, REAR - FRONT, FRONT };
	arcWatched[2] = (struct ArcWork) { board.ram + REAR, LOOKS - REAR, REAR };
	arcWatched[3] = (struct ArcWork) { board.ram + LOOKS, DOTS - LOOKS, LOOKS };
	arcWatched[4] = (struct ArcWork) { board.ram + DOTS, RAM - DOTS, DOTS };
	return true;
}

// --- Running ---

static void power(void) {
	double const full = 32768.0 / 3768, firstUpdate = 0.02;  // (what MAME counts as the voices' full scale)
	memset(&board, 0, sizeof(board));
	clocksSet();
	crtc6845Power(&board.crtc);
	board.length = COLUMNS * LINES * CHARACTER, board.unseen = COLUMNS * (LINES - HEIGHT) * CHARACTER;
	board.updateAt = (int64_t) (firstUpdate * hw.ticks) << UPDATE_BITS;
	for (unsigned n = 0; n < VOICES; n++) {
		board.voices[n].mute = 1;
		tuneSet(n, 0, 0xFF);
		waveNew(n, 1);
	}
	waveSet(2, (const uint8_t[]) { 0, 0, 0, 15 }, 65535 / 160);
	arcSamplesPower(&board.records);
	arcStreamSet(&tones, RATE, RATE, 0.5 * full);
	arcStreamSet(&records, RATE, RATE, hw.machine->recorded);
	if (isNoisy()) {
		sn76477Power(&board.noise);
		board.noise.mixer = 2, board.noise.shape = 2;
		sn76477Off(&board.noise, hw.machine->effects == VANGUARD);
		arcStreamSet(&noise, (double) SN76477_HERTZ / SN76477_STEPS, RATE, 0.25);
	}
	if (hw.bomb) {
		arcDiscretePower();
	}
	arc6502Power(&board.cpu, &bus);
	board.cpu.event = INT64_MAX;
	board.late = arcMameLike;
}

static void soundFinish(uint64_t ticks) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	int64_t const samples = arcCycles(&board.soundClock, ticks);
	voicesTo(arcCycles(&board.soundClock, voicesTime(ticks)));
	recordsTo(samples);
	unsigned n = tones.count < records.count ? tones.count : records.count;
	if (isNoisy()) {
		noiseTo(ticks);
	}
	if (hw.bomb) {
		arcDiscreteFrame(ticks);
		n = hw.bomb->count < n ? hw.bomb->count : n;
	} else if (isNoisy()) {
		n = noise.count < n ? noise.count : n;
	}
	n = n ? n - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&tones, sums, n);
	arcStreamMix(&records, sums, n);
	if (hw.bomb) {
		arcStreamMix(hw.bomb, sums, n);
	} else if (isNoisy()) {
		arcStreamMix(&noise, sums, n);
	}
	arcSoundFinish(sums, n);
}

// Each coin that has dropped through asks for the 6502's NMI.
static void coinsLook(void) {
	enum { SLOTS = 3 };
	uint8_t const now = (uint8_t) (*hw.port[IN2] & (isOld() ? 1 : SLOTS));
	for (unsigned slot = 1; slot < SLOTS; slot++) {
		if ((now ^ board.coins) & slot) {
			board.cpu.cpu.nmi |= !(now & slot) && !board.coinLow;
			board.coinLow = !(now & slot);
		}
	}
	board.coins = now;
}

// From one blank's start to the next
static void frame(void) {
	int32_t at = 0;
	clocksSet();
	board.cpu.cpu.irq |= !board.late && (board.asks || !isOld());
	board.late = 0;
	coinsLook();
	for (int32_t end = board.crtc.blank + board.length; at < end; end = board.crtc.blank + board.length) {
		int32_t const next = at + SLICE < end ? at + SLICE : end;
		arc6502Run(&board.cpu, &bus, next == end ? cyclesBefore6502(&board.clock, (uint64_t) next, MAME_CHARACTERS) : arcCycles(&board.clock, (uint64_t) next));
		crtc6845To(&board.crtc, next, CHARACTER, board.unseen);
		at = next;
	}
	show();
	soundFinish((uint64_t) at);
	int64_t const cycles = arcClockFrame(&board.clock, (uint64_t) at), samples = arcClockFrame(&board.soundClock, (uint64_t) at);
	int64_t const steps = arcClockFrame(&board.stepClock, (uint64_t) at);
	arc6502Frame(&board.cpu, cycles);
	board.cpu.event = INT64_MAX;
	board.cycles = (uint8_t) ((board.cycles + cycles) & 7);
	board.played -= samples, board.recorded -= samples;
	board.updateAt -= (int64_t) at << UPDATE_BITS, board.updated -= at;
	if (isNoisy()) {
		sn76477Frame(&board.noise, steps);
	}
	crtc6845Frame(&board.crtc, at);
}

static void mode(void) {
}

const struct ArcBoard snk6502Board = { "SNK's 6502 boards", load, unload, power, frame, mode };

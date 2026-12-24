/* Copyright (c) Nicola Salmoria, Manuel Abadia, Ernesto Corvi, Bryan McPhail, Olivier Galibert, R. Belmont, Acho A. Tang, David Haywood,
 * Pierpaolo Prazzoli, Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After the sound maps of MAME's konami/thunderx.cpp, aliens.cpp, crimfght.cpp, ajax.cpp, 88games.cpp, blockhl.cpp, bottom9.cpp, chqflag.cpp,
 * mainevt.cpp, parodius.cpp, rollerg.cpp, simpsons.cpp, spy.cpp, surpratk.cpp, vendetta.cpp, tmnt.cpp, tmnt2.cpp, gradius3.cpp, xmen.cpp,
 * ultraman.cpp, asterix.cpp, gijoe.cpp, lethal.cpp, xexex.cpp, moo.cpp, dbz.cpp, bishi.cpp and mystwarr.cpp, and MAME's
 * devices/sound/k054321.cpp (BSD-3-Clause). */

#include "konamisound.h"
#include "../k007232.h"
#include "../k053260.h"
#include "../k054539.h"
#include "../sega/upd7759.h"
#include "../ym3812.h"
#include "../ymz280b.h"

#include "msm6295.h"
#include "opm.h"

#include <math.h>
#include <string.h>

#define OPM_NAME(x) konamiOpm##x
#include "opm.inc"

enum {
	STREAM_OPM, STREAM_PCM_0, STREAM_PCM_1, STREAM_KDSC, STREAM_SPEECH_0, STREAM_SPEECH_1, STREAM_OPL, STREAM_ADPCM_0, STREAM_ADPCM_1, STREAM_OKI, STREAM_TITLE,
	STREAM_YMZ, STREAMS,
};
enum { CLOCK_CHIPS, CLOCK_SPEECH, CLOCK_ADPCM, CLOCK_OKI, CLOCK_TITLE, CLOCK_YMZ, CLOCKS };
enum { ADPCM_HERTZ = 18432000, YMZ_HERTZ = 16934400, TITLE_HERTZ = 640000 / 32, OKI_LEVEL = 16 };
enum { SPEECH_SAMPLE = 8, RAM = 0x800, RAM_MOST = 0x4000, ROM_WINDOW = 0x8000, ROM_BANK = 0x4000, ROM_LAST_AT = 0x10000 };
enum { ARM_BLIND = 4 };           // cycles after a write to KONAMI_S_ARM for which a sample's beginning goes unnoticed: until the processor waits
enum { TITLE_RESET = 2, TITLE_PLAYS = 4 };
enum { OKI_ALL = 0x40000, OKI_BANK = 0x10000, OKI_BANKS = 63 };
enum { LATCH_OPEN = 0x10, LATCHED_BANK = 2 };  // of the boards with `nmiLatched`: the bit that lets it go, and the bank that MAME starts with
enum { VOLUMES = 65, VOLUME_FULL = 40, VOLUME_TWICE = 10, VOLUME_LEFT = 2, VOLUME_RIGHT = 1, VOLUME_ONE = 0x10000, CHANGES = 80 };  // of the 054321

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, clocks[CLOCKS];  // the Z80's, and the chips' from the Z80's cycles
	struct Opm opm;
	struct K007232 pcm[2];
	struct K053260 kdsc;
	struct Upd7759 speech[2];
	struct Ym3812 opl;
	struct Msm6295 oki;
	int64_t opmAt, okiAt, titleAt, mixAt;   // how far each has run, in its own clocks from the frame's start
	int64_t speechAt[2];
	int64_t armedAt;         // when an armed NMI comes, in the Z80's cycles
	int64_t tim2At;          // and the 053260's next interrupt
	uint64_t past;           // the chips' clocks before this frame, since the board was switched on
	uint32_t titlePlace;
	uint8_t latch[4];        // two from the main processor and one to it
	uint8_t masks, chip;     // the last write to the speech chips' lines, and which of them listens
	uint8_t romBank, okiBank, fmLine, speechBank;
	uint8_t nmiLine, nmiOn, asked;
	uint8_t armed;
	uint8_t title;           // the last write to KONAMI_S_TITLE
	uint8_t titlePlays;
	uint8_t on, volume;      // the 054321's
	uint8_t mute;            // the board lets nothing through
	uint8_t spare;
} side;
static struct K054539 adpcm[2];         // parts of the state of their own, where a board has them,
static struct Ymz280b ymz;              // and this one
static uint8_t ram[RAM_MOST];
static struct ArcStream streams[STREAMS];
static struct ArcZ80Bus bus;
struct OkiRom {
	const uint8_t* data;
	uint32_t size;
};
static struct {
	const struct KonamiSoundKind* kind;
	const uint8_t* program;
	uint32_t programSize;
	struct K007232Wiring pcm[2];
	struct K053260Wiring kdsc;
	struct Upd7759Rom speech[2];
	struct K054539Wiring adpcm[2];
	struct OkiRom oki;
	const uint8_t* title;
	uint32_t titleSamples;
	struct Ymz280bRom ymz;
	uint64_t base;
	uint32_t z80, chips;
	uint8_t waits;
	bool both;               // there is a 054321
	uint8_t what[0x100];     // for each page of the Z80's: 1 + the first spot in it, 0 for none
	int32_t volumes[VOLUMES];
} hw;
static struct {              // how loud everything was from the frame's samples on
	unsigned count;
	struct { unsigned from; int32_t left, right; } change[CHANGES];
} volumes;

static uint32_t okiWindow(void) {
	return hw.kind->okiWindow ? hw.kind->okiWindow : OKI_BANK;
}

static inline uint8_t okiRom(const struct OkiRom* m, uint32_t address) {
	uint32_t const window = okiWindow(), at = address < OKI_ALL - window ? address : side.okiBank * window + address % window;
	return at < m->size ? m->data[at] : 0;
}
#define MSM6295_NAME(x) konamiOki##x
#define MSM6295_BUS const struct OkiRom
#define MSM6295_ROM(m, s, a) okiRom(m, a)
#include "msm6295.inc"

// --- The chips ---

static int64_t clockOf(unsigned which, int64_t cycles) {
	return arcCycles(&side.clocks[which], (uint64_t) (cycles > 0 ? cycles : 0));
}

static int64_t chips(int64_t cycles) {
	return clockOf(CLOCK_CHIPS, cycles);
}

// The Z80's time at which a chip gets to one of its own
static int64_t cyclesAt(unsigned which, int64_t clock) {
	return (int64_t) arcTicks(&side.clocks[which], clock);
}

static void opmTo(int64_t clock) {
	static int16_t out[2 * 1024];
	uint8_t const wire = hw.kind->opm.wire;
	float toLeft = 1, toRight = 1;
	if (hw.kind->opmPlaced) {
		k054539Input(&adpcm[0], &toLeft, &toRight);
	}
	while (side.opmAt < clock) {
		int64_t const some = clock - side.opmAt < 64 * 1000 ? clock - side.opmAt : 64 * 1000;
		unsigned const count = konamiOpmRun(&side.opm, (uint32_t) some, out);
		for (unsigned i = 0; i < count; i++) {
			int32_t const left = out[2 * i], right = out[2 * i + 1];
			if (wire == KONAMI_S_SIDES || wire == KONAMI_S_SWAPPED) {
				arcStreamAdd(&streams[STREAM_OPM], left, right);
			} else {
				int32_t const both = wire == KONAMI_S_LEFT ? left : left + right;
				arcStreamAdd(&streams[STREAM_OPM], (int32_t) ((float) both * toLeft), (int32_t) ((float) both * toRight));
			}
		}
		side.opmAt += some;
	}
}

// A write to the YM2151's data. Timer B's first period is shorter by what the divider ahead of it, which goes on by itself, has counted of the chip's
// samples. MAME takes a whole number of samples a second and counts the one that has begun, too: a program that waits for this timer shows that.
static uint32_t opmWrite(int64_t clock, uint8_t data) {
	enum { TIMERS = 0x14, TIMER_A = 0, TIMER_B = 1, SAMPLE = 64, DIVIDER = 16 };
	opmTo(clock);
	bool const starts = side.opm.address == TIMERS && (data >> TIMER_B & 1) && !side.opm.running[TIMER_B];
	bool const other = side.opm.address == TIMERS && (data >> TIMER_A & 1) && !side.opm.running[TIMER_A];
	konamiOpmWrite(&side.opm, data);
	if (starts && arcMameLike) {
		uint64_t const samples = (side.past + (uint64_t) clock) * (hw.chips / SAMPLE) / hw.chips + 1;
		side.opm.left[TIMER_B] += (side.opm.samples - (uint32_t) (samples % DIVIDER)) * SAMPLE;
	}
	uint32_t const left = starts || other ? konamiOpmNextIrq(&side.opm) : UINT32_MAX;
	return left == UINT32_MAX ? 0 : left;
}

static void pcmTo(unsigned n, int64_t clock) {
	if (hw.kind->pcm[n].wire) {
		k007232To(&side.pcm[n], &hw.pcm[n], clock, &streams[STREAM_PCM_0 + n]);
	}
}

static void kdscTo(int64_t clock) {
	k053260To(&side.kdsc, &hw.kdsc, clock, &streams[STREAM_KDSC]);
}

static void adpcmTo(unsigned n, int64_t cycles) {
	if (hw.kind->adpcm[n].wire) {
		k054539To(&adpcm[n], &hw.adpcm[n], clockOf(CLOCK_ADPCM, cycles), &streams[STREAM_ADPCM_0 + n]);
	}
}

static void speechTo(unsigned n, int64_t cycles) {
	struct Upd7759* const u = &side.speech[n];
	int64_t const until = hw.kind->speech[n].wire ? clockOf(CLOCK_SPEECH, cycles) : side.speechAt[n];
	hw.speech[n].bank = side.speechBank;
	while (side.speechAt[n] + SPEECH_SAMPLE <= until) {
		int32_t left = SPEECH_SAMPLE;
		while (upd7759Busy(u) && u->left <= left) {
			left -= u->left > 0 ? u->left : 0;
			upd7759StepAlone(u, &hw.speech[n]);
		}
		u->left -= upd7759Busy(u) ? left : 0;
		int32_t const level = upd7759Busy(u) ? u->sample * 128 : 0;
		arcStreamAdd(&streams[STREAM_SPEECH_0 + n], level, level);
		side.speechAt[n] += SPEECH_SAMPLE;
	}
}

static void oplTo(int64_t clock) {
	ym3812To(&side.opl, clock, &streams[STREAM_OPL]);
}

static void okiTo(int64_t cycles) {
	static int32_t out[256];
	unsigned const divider = konamiOkiDivider(&side.oki);
	int64_t const clock = clockOf(CLOCK_OKI, cycles);
	while (side.okiAt + divider <= clock) {
		int64_t const due = (clock - side.okiAt) / divider;
		unsigned const count = due < 256 ? (unsigned) due : 256;
		konamiOkiRun(&hw.oki, &side.oki, out, count);
		for (unsigned i = 0; i < count; i++) {
			arcStreamAdd(&streams[STREAM_OKI], out[i], out[i]);
		}
		side.okiAt += (int64_t) count * divider;
	}
}

static void ymzTo(int64_t cycles) {
	ymz280bTo(&ymz, &hw.ymz, clockOf(CLOCK_YMZ, cycles), &streams[STREAM_YMZ]);
}

// Words of 13 bits, for the DAC that YM2151s have: a mantissa of ten, and by how many places it is shifted
static int32_t titleLevel(const uint8_t* word) {
	unsigned const value = ((unsigned) (word[0] | word[1] << 8) >> 3) ^ 0x1E00;
	return (int16_t) (value << 6) >> (value >> 10 & 7);
}

// A counter goes through the ROM, once, for as long as the program doesn't hold it at the start.
static void titleTo(int64_t cycles) {
	for (int64_t const clock = clockOf(CLOCK_TITLE, cycles); side.titleAt < clock; side.titleAt++) {
		int32_t const level = side.titlePlays ? titleLevel(&hw.title[2 * side.titlePlace]) : 0;
		if (side.titlePlays && ++side.titlePlace == hw.titleSamples) {
			side.titlePlace = 0, side.titlePlays = 0;
		}
		arcStreamAdd(&streams[STREAM_TITLE], level, level);
	}
}

static void titleWrite(uint8_t data) {
	upd7759Reset(&side.speech[0], data & TITLE_RESET);
	if (!(data & TITLE_PLAYS)) {
		side.titlePlace = 0, side.titlePlays = 0;
	} else {
		side.titlePlays = 1;
	}
	side.title = data;
}

// How loud both sides are from the present sample on
static void volumeSet(int64_t cycles) {
	int64_t const samples = (chips(cycles) - side.mixAt) / KONAMI_SOUND_SAMPLE;
	unsigned const n = volumes.count < CHANGES ? volumes.count++ : CHANGES - 1;
	int32_t const loud = side.mute ? 0 : hw.both ? hw.volumes[side.volume] : VOLUME_ONE;
	unsigned const on = hw.both ? side.on : VOLUME_LEFT | VOLUME_RIGHT;
	volumes.change[n].from = samples > 0 ? (unsigned) samples : 0;
	volumes.change[n].left = on & VOLUME_LEFT ? loud : 0, volumes.change[n].right = on & VOLUME_RIGHT ? loud : 0;
}

// --- Interrupts ---

static int64_t sooner(int64_t a, int64_t b) {
	return a < b ? a : b;
}

// When one of the chips next pulls a line
static void plan(void) {
	const struct KonamiSoundKind* const k = hw.kind;
	int64_t next = INT64_MAX;
	if ((k->opmNmi || k->opmIrq) && !side.fmLine) {
		uint32_t const left = konamiOpmNextIrq(&side.opm);
		next = left == UINT32_MAX ? next : cyclesAt(CLOCK_CHIPS, side.opmAt + left);
	}
	if (k->oplNmi && !side.fmLine) {
		int64_t const clock = ym3812Next(&side.opl);
		next = clock == INT64_MAX ? next : cyclesAt(CLOCK_CHIPS, clock);
	}
	if (k->adpcmNmi) {
		int64_t const clock = k054539Next(&adpcm[0]);
		next = clock == INT64_MAX ? next : sooner(next, cyclesAt(CLOCK_ADPCM, clock));
	}
	next = side.armed ? sooner(next, side.armedAt) : next;
	side.cpu.event = k->kdscIrq ? sooner(next, side.tim2At) : next;
}

static void event(int64_t now) {
	const struct KonamiSoundKind* const k = hw.kind;
	if (k->opmNmi || k->oplNmi) {
		if (k->opmNmi) {
			opmTo(chips(now));
		} else {
			oplTo(chips(now));
		}
		uint8_t const line = k->opmNmi ? konamiOpmIrq(&side.opm, 0) != 0 : ym3812Irq(&side.opl);
		side.cpu.nmi |= line && !side.fmLine;
		side.fmLine = line;
	}
	if (k->opmIrq) {
		opmTo(chips(now));
		side.cpu.irq = side.fmLine = konamiOpmIrq(&side.opm, 0) != 0;
	}
	if (k->adpcmNmi) {
		bool const rises = k054539Timer(&adpcm[0], clockOf(CLOCK_ADPCM, now));
		if (rises && k->nmiLatched) {
			side.cpu.nmi |= side.nmiOn && !side.nmiLine;
			side.nmiLine |= side.nmiOn;
		} else {
			side.cpu.nmi |= rises;
		}
	}
	if (side.armed && now >= side.armedAt) {
		side.cpu.nmi = 1, side.armed = 0;
	}
	if (k->kdscIrq && now >= side.tim2At) {
		side.cpu.irq = 1;
		side.tim2At = cyclesAt(CLOCK_CHIPS, k053260Tim2(&side.kdsc, chips(now) + 1));
	}
	plan();
}

static void gate(void) {
	uint8_t const line = side.asked && side.nmiOn;
	side.cpu.nmi |= line && !side.nmiLine;
	side.nmiLine = line;
}

// --- The Z80's bus ---

static void mapRom(void) {
	unsigned const last = side.romBank < 2 ? 0 : side.romBank - 2u;
	uint32_t const at = hw.kind->romLast ? ROM_LAST_AT + last * ROM_BANK : side.romBank * (uint32_t) ROM_BANK;
	if (hw.kind->romLast || hw.kind->romBanks) {
		arcZ80Map(&bus, ROM_WINDOW, ROM_WINDOW + ROM_BANK - 1, at + ROM_BANK <= hw.programSize ? hw.program + at : NULL, NULL);
	}
}

static const struct KonamiSoundSpot* spotAt(uint16_t address) {
	unsigned const first = hw.what[address >> 8];
	for (const struct KonamiSoundSpot* s = first ? &hw.kind->spots[first - 1] : NULL; s && s->what != KONAMI_S_END; s++) {
		if (address >= s->first && address <= s->last) {
			return s;
		}
	}
	return NULL;
}

static unsigned adpcmOf(unsigned what) {
	return what == KONAMI_S_ADPCM_1 || what == KONAMI_S_ADPCM_1_KEYS;
}

static unsigned adpcmFrom(unsigned what) {
	return what == KONAMI_S_ADPCM_0_KEYS || what == KONAMI_S_ADPCM_1_KEYS ? 0x200 : 0;
}

static bool memoryIs(uint16_t address) {  // that a slow board has not mapped
	return hw.waits && (address < hw.kind->rom || (address >= hw.kind->ram && address <= hw.kind->ramLast));
}

static uint8_t opmStatus(int64_t clock) {
	return konamiOpmStatus(&side.opm, (uint32_t) (clock > side.opmAt ? clock - side.opmAt : 0));
}

static uint8_t readOther(uint16_t address) {
	if (memoryIs(address)) {
		arcZ80Wait(hw.waits);
		return address < hw.kind->rom ? hw.program[address] : ram[(address - hw.kind->ram) % RAM];
	}
	const struct KonamiSoundSpot* const s = spotAt(address);
	int64_t const now = arcZ80Now(), clock = chips(now);
	if (!s) {
		return 0;
	}
	unsigned const n = address - s->first;
	switch (s->what) {
	case KONAMI_S_OPM: return opmStatus(clock);
	case KONAMI_S_OPL:
		oplTo(clock);
		return ym3812Read(&side.opl, n);
	case KONAMI_S_LATCH_ENDS:
		side.cpu.irq = 0;
		return side.latch[0];
	case KONAMI_S_LATCH: return side.latch[0];
	case KONAMI_S_LATCH_2:
		side.cpu.irq = 0;
		return side.latch[1];
	case KONAMI_S_PCM_0: case KONAMI_S_PCM_1: {
		unsigned const which = s->what - KONAMI_S_PCM_0;
		pcmTo(which, clock);
		return k007232Read(&side.pcm[which], &hw.pcm[which], n & 15);
	}
	case KONAMI_S_KDSC:
		kdscTo(clock);
		return k053260Read(&side.kdsc, &hw.kdsc, n);
	case KONAMI_S_ADPCM_0: case KONAMI_S_ADPCM_1: case KONAMI_S_ADPCM_0_KEYS: case KONAMI_S_ADPCM_1_KEYS: {
		unsigned const which = adpcmOf(s->what), at = n + adpcmFrom(s->what);
		adpcmTo(which, now);
		return k054539Read(&adpcm[which], &hw.adpcm[which], at);
	}
	case KONAMI_S_BOTH: return n == 2 || n == 3 ? side.latch[n - 2] : 0;
	case KONAMI_S_RAM: return ram[(address - hw.kind->ram) % RAM_MOST];
	case KONAMI_S_OKI:
		okiTo(now);
		return konamiOkiRead(&side.oki);
	case KONAMI_S_TITLE: return side.title;
	case KONAMI_S_READY: return arcMameLike ? 0 : 0x80;
	case KONAMI_S_BUSY:
		speechTo(0, now);
		return !upd7759Busy(&side.speech[0]);
	default: return 0;
	}
}

static void writeOther(uint16_t address, uint8_t data) {
	if (memoryIs(address)) {
		arcZ80Wait(hw.waits);
		if (address >= hw.kind->rom) {
			ram[(address - hw.kind->ram) % RAM] = data;
		}
		return;
	}
	const struct KonamiSoundSpot* const s = spotAt(address);
	int64_t const now = arcZ80Now(), clock = chips(now);
	if (!s) {
		return;
	}
	unsigned const n = address - s->first;
	switch (s->what) {
	case KONAMI_S_OPM:
		if (n & 1) {
			unsigned const pins = konamiOpmPins(&side.opm);
			opmWrite(clock, data);
			side.fmLine = konamiOpmIrq(&side.opm, 0) != 0;
			side.cpu.irq = hw.kind->opmIrq ? side.fmLine : side.cpu.irq;
			plan();
			if (hw.kind->pins && konamiOpmPins(&side.opm) != pins) {
				hw.kind->pins(konamiOpmPins(&side.opm));
			}
		} else {
			konamiOpmAddress(&side.opm, data);
		}
		break;
	case KONAMI_S_OPL:
		oplTo(clock);
		ym3812Write(&side.opl, n, data);
		side.fmLine = ym3812Irq(&side.opl);
		plan();
		break;
	case KONAMI_S_PCM_0: case KONAMI_S_PCM_1: {
		unsigned const which = s->what - KONAMI_S_PCM_0;
		pcmTo(which, clock);
		k007232Write(&side.pcm[which], &hw.pcm[which], n & 15, data);
		break;
	}
	case KONAMI_S_BANKS:
		pcmTo(0, clock), pcmTo(1, clock);
		hw.kind->banks(data);
		break;
	case KONAMI_S_VOLUME:
		pcmTo(0, clock), pcmTo(1, clock);
		hw.kind->volume(data);
		break;
	case KONAMI_S_KDSC:
		kdscTo(clock);
		k053260Write(&side.kdsc, n, data);
		break;
	case KONAMI_S_ARM:
		side.armed = 1, side.armedAt = cyclesAt(CLOCK_CHIPS, k053260Rises(&side.kdsc, chips(now + ARM_BLIND) - 1));
		plan();
		break;
	case KONAMI_S_ADPCM_0: case KONAMI_S_ADPCM_1: case KONAMI_S_ADPCM_0_KEYS: case KONAMI_S_ADPCM_1_KEYS: {
		unsigned const which = adpcmOf(s->what), at = n + adpcmFrom(s->what);
		if (hw.kind->opmPlaced) {
			opmTo(clock);
		}
		adpcmTo(which, now);
		k054539Write(&adpcm[which], clockOf(CLOCK_ADPCM, now), at, data);
		plan();
		break;
	}
	case KONAMI_S_BOTH:
		side.latch[2] = n ? side.latch[2] : data;
		break;
	case KONAMI_S_OKI:
		okiTo(now);
		konamiOkiWrite(&hw.oki, &side.oki, data);
		break;
	case KONAMI_S_TITLE:
		speechTo(0, now), titleTo(now);
		titleWrite(data);
		break;
	case KONAMI_S_NMI_ON:
		side.nmiOn = data & 1;
		gate();
		break;
	case KONAMI_S_ROM:
		side.romBank = data & (hw.kind->romLast ? 7 : hw.kind->romBanks - 1);
		mapRom();
		if (hw.kind->nmiLatched) {
			side.nmiOn = (data & LATCH_OPEN) != 0;
			side.nmiLine &= side.nmiOn;
		}
		break;
	case KONAMI_S_RAM: ram[(address - hw.kind->ram) % RAM_MOST] = data; break;
	case KONAMI_S_SPEECH:
		speechTo(side.chip, now);
		side.speech[side.chip].fifo = data;
		break;
	case KONAMI_S_SPEAK:
		speechTo(0, now), speechTo(1, now);
		side.masks = data;
		side.nmiLine &= data & 1;
		if (hw.kind->speak) {
			hw.kind->speak(data);
		}
		break;
	default: break;
	}
}

static uint8_t in(uint16_t port) {
	(void) port;
	return 0;
}

static void out(uint16_t port, uint8_t data) {
	(void) data;
	if (hw.kind->nmiGated && !(port & 0xFF)) {
		side.asked = 0;
		gate();
	}
}

static void acknowledge(void) {
	if (!hw.kind->latchAsks && !hw.kind->opmIrq) {
		side.cpu.irq = 0;
	}
}

// --- The boards ---

static void levels(unsigned chip, unsigned first, unsigned second) {  // of four bits: a voice to each output
	k007232Volume(&side.pcm[chip], 0, (uint8_t) (first * 0x11), 0);
	k007232Volume(&side.pcm[chip], 1, 0, (uint8_t) (second * 0x11));
}

static void upperFirst0(uint8_t data) {
	levels(0, data >> 4, data & 15);
}

static void upperFirst1(uint8_t data) {
	levels(1, data >> 4, data & 15);
}

static void lowerFirst0(uint8_t data) {
	levels(0, data & 15, data >> 4);
}

static void banksPairs(uint8_t data) {
	k007232Banks(&side.pcm[0], data & 3, data >> 2 & 3);
}

static const struct KonamiSoundSpot thunderxSpots[] = { { 0xA000, 0xA000, KONAMI_S_LATCH }, { 0xC000, 0xC001, KONAMI_S_OPM }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundThunderx = { .spots = thunderxSpots, .rom = 0x8000, .ram = 0x8000, .ramLast = 0x87FF, .opm = { KONAMI_S_TIED, 0.5 } };
const struct KonamiSoundKind konamiSoundBlockhl = { .spots = thunderxSpots, .rom = 0x8000, .ram = 0x8000, .ramLast = 0x87FF, .opm = { KONAMI_S_TIED, 0.6 } };

static const struct KonamiSoundSpot scontraSpots[] = { { 0xA000, 0xA000, KONAMI_S_LATCH }, { 0xB000, 0xB00D, KONAMI_S_PCM_0 }, { 0xC000, 0xC001, KONAMI_S_OPM },
	{ 0xF000, 0xF000, KONAMI_S_BANKS }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundScontra = { .spots = scontraSpots, .rom = 0x8000, .ram = 0x8000, .ramLast = 0x87FF, .opm = { KONAMI_S_TIED, 0.5 },
	.pcm = { { KONAMI_S_TIED, 0.1 } }, .banks = banksPairs, .ports = { upperFirst0 } };

static void aliensPins(unsigned pins) {
	pcmTo(0, side.opmAt);
	k007232Banks(&side.pcm[0], pins >> 1 & 1, pins & 1);
}
static const struct KonamiSoundSpot aliensSpots[] = { { 0xA000, 0xA001, KONAMI_S_OPM }, { 0xC000, 0xC000, KONAMI_S_LATCH_ENDS },
	{ 0xE000, 0xE00D, KONAMI_S_PCM_0 }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundAliens = { .spots = aliensSpots, .rom = 0x8000, .ram = 0x8000, .ramLast = 0x87FF, .opm = { KONAMI_S_TIED, 0.6 },
	.pcm = { { KONAMI_S_TIED, 0.2 } }, .pins = aliensPins, .ports = { lowerFirst0 }, .latchAsks = true };
const struct KonamiSoundKind konamiSoundCrimfght = { .spots = aliensSpots, .rom = 0x8000, .ram = 0x8000, .ramLast = 0x9FFF, .opm = { KONAMI_S_SIDES, 1.0 },
	.pcm = { { KONAMI_S_TIED, 0.2 } }, .pins = aliensPins, .ports = { lowerFirst0 } };

static void ajaxBanks(uint8_t data) {
	k007232Banks(&side.pcm[0], data >> 1 & 1, data & 1);
	k007232Banks(&side.pcm[1], data >> 4 & 3, data >> 2 & 3);
}
static void ajaxVolume(uint8_t data) {
	k007232Volume(&side.pcm[1], 0, (uint8_t) ((data & 15) * 0x11 / 2), (uint8_t) ((data & 15) * 0x11 / 2));
}
static void ajaxPort1(uint8_t data) {
	k007232Volume(&side.pcm[1], 1, (uint8_t) ((data & 15) * 0x11 / 2), (uint8_t) ((data >> 4) * 0x11 / 2));
}
static const struct KonamiSoundSpot ajaxSpots[] = { { 0x9000, 0x9000, KONAMI_S_BANKS }, { 0xA000, 0xA00D, KONAMI_S_PCM_0 }, { 0xB000, 0xB00D, KONAMI_S_PCM_1 },
	{ 0xB80C, 0xB80C, KONAMI_S_VOLUME }, { 0xC000, 0xC001, KONAMI_S_OPM }, { 0xE000, 0xE000, KONAMI_S_LATCH }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundAjax = { .spots = ajaxSpots, .rom = 0x8000, .ram = 0x8000, .ramLast = 0x87FF, .opm = { KONAMI_S_SIDES, 1.0 },
	.pcm = { { KONAMI_S_TIED, 0.2 }, { KONAMI_S_SIDES, 0.5 } }, .banks = ajaxBanks, .volume = ajaxVolume, .ports = { upperFirst0, ajaxPort1 } };

static void speakTwo(uint8_t data) {
	side.chip = data >> 2 & 1;
	upd7759Reset(&side.speech[side.chip], data & 2);
	upd7759Start(&side.speech[side.chip], !(data & 1));
}
static const struct KonamiSoundSpot gamesSpots[] = { { 0x9000, 0x9000, KONAMI_S_SPEECH }, { 0xA000, 0xA000, KONAMI_S_LATCH }, { 0xC000, 0xC001, KONAMI_S_OPM },
	{ 0xE000, 0xE000, KONAMI_S_SPEAK }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSound88games = { .spots = gamesSpots, .rom = 0x8000, .ram = 0x8000, .ramLast = 0x87FF, .opm = { KONAMI_S_TIED, 0.75 },
	.speech = { { KONAMI_S_TIED, 0.3 }, { KONAMI_S_TIED, 0.3 } }, .speak = speakTwo };

static void bottom9Banks(uint8_t data) {
	k007232Banks(&side.pcm[0], data & 3, data >> 2 & 3);
	k007232Banks(&side.pcm[1], data >> 4 & 3, data >> 6);
}
static const struct KonamiSoundSpot bottom9Spots[] = { { 0x9000, 0x9000, KONAMI_S_BANKS }, { 0xA000, 0xA00D, KONAMI_S_PCM_0 }, { 0xB000, 0xB00D, KONAMI_S_PCM_1 },
	{ 0xD000, 0xD000, KONAMI_S_LATCH }, { 0xF000, 0xF000, KONAMI_S_SPEAK }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundBottom9 = { .spots = bottom9Spots, .rom = 0x8000, .ram = 0x8000, .ramLast = 0x87FF,
	.pcm = { { KONAMI_S_TIED, 0.4 }, { KONAMI_S_TIED, 0.4 } }, .banks = bottom9Banks, .ports = { upperFirst0, upperFirst1 }, .nmiHeld = true };

static void chqflagBanks(uint8_t data) {
	k007232Banks(&side.pcm[0], data >> 4 & 3, data >> 6);
	k007232Banks(&side.pcm[1], data & 3, data >> 2 & 3);
}
// (Which half of the byte is the left side's is a guess of MAME's.)
static void chqflagPort0(uint8_t data) {
	k007232Volume(&side.pcm[0], 0, (uint8_t) ((data & 15) * 0x11 / 2), (uint8_t) ((data >> 4) * 0x11 / 2));
}
static void chqflagVolume(uint8_t data) {
	k007232Volume(&side.pcm[0], 1, (uint8_t) ((data & 15) * 0x11 / 2), (uint8_t) ((data >> 4) * 0x11 / 2));
}
static const struct KonamiSoundSpot chqflagSpots[] = { { 0x9000, 0x9000, KONAMI_S_BANKS }, { 0xA000, 0xA00D, KONAMI_S_PCM_0 }, { 0xA01C, 0xA01C, KONAMI_S_VOLUME },
	{ 0xB000, 0xB00D, KONAMI_S_PCM_1 }, { 0xC000, 0xC001, KONAMI_S_OPM }, { 0xD000, 0xD000, KONAMI_S_LATCH }, { 0xE000, 0xE000, KONAMI_S_LATCH_2 },
	{ 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundChqflag = { .spots = chqflagSpots, .rom = 0x8000, .ram = 0x8000, .ramLast = 0x87FF, .opm = { KONAMI_S_SIDES, 1.0 },
	.pcm = { { KONAMI_S_SIDES, 0.2 }, { KONAMI_S_TIED, 0.2 } }, .banks = chqflagBanks, .volume = chqflagVolume, .ports = { chqflagPort0, upperFirst1 },
	.opmNmi = true, .latchAsks = true };

static void mainevtBanks(uint8_t data) {
	banksPairs(data);
	speechTo(0, arcZ80Now());
	side.speechBank = data >> 4 & 3;
}
static void speakOne(uint8_t data) {
	upd7759Reset(&side.speech[0], data & 2);
	upd7759Start(&side.speech[0], !(data & 1));
}
static const struct KonamiSoundSpot mainevtSpots[] = { { 0x9000, 0x9000, KONAMI_S_SPEECH }, { 0xA000, 0xA000, KONAMI_S_LATCH }, { 0xB000, 0xB00D, KONAMI_S_PCM_0 },
	{ 0xD000, 0xD000, KONAMI_S_BUSY }, { 0xE000, 0xE000, KONAMI_S_SPEAK }, { 0xF000, 0xF000, KONAMI_S_BANKS }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundMainevt = { .spots = mainevtSpots, .rom = 0x8000, .ram = 0x8000, .ramLast = 0x83FF,
	.pcm = { { KONAMI_S_TIED, 0.2 } }, .speech = { { KONAMI_S_TIED, 0.5 } }, .banks = mainevtBanks, .ports = { upperFirst0 }, .speak = speakOne };
static const struct KonamiSoundSpot devstorsSpots[] = { { 0xA000, 0xA000, KONAMI_S_LATCH }, { 0xB000, 0xB00D, KONAMI_S_PCM_0 }, { 0xC000, 0xC001, KONAMI_S_OPM },
	{ 0xE000, 0xE000, KONAMI_S_SPEAK }, { 0xF000, 0xF000, KONAMI_S_BANKS }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundDevstors = { .spots = devstorsSpots, .rom = 0x8000, .ram = 0x8000, .ramLast = 0x83FF, .opm = { KONAMI_S_TIED, 0.3 },
	.pcm = { { KONAMI_S_TIED, 0.2 } }, .banks = banksPairs, .ports = { upperFirst0 } };

static const struct KonamiSoundSpot kdscSpots[] = { { 0xF800, 0xF801, KONAMI_S_OPM }, { 0xFA00, 0xFA00, KONAMI_S_ARM }, { 0xFC00, 0xFC2F, KONAMI_S_KDSC },
	{ 0xFE00, 0xFE00, KONAMI_S_ROM }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundParodius = { .spots = kdscSpots, .rom = 0xF000, .ram = 0xF000, .ramLast = 0xF7FF, .opm = { KONAMI_S_SIDES, 1.0 },
	.kdsc = { KONAMI_S_SIDES, 0.7 } };
const struct KonamiSoundKind konamiSoundSimpsons = { .spots = kdscSpots, .rom = 0x8000, .romLast = true, .ram = 0xF000, .ramLast = 0xF7FF,
	.opm = { KONAMI_S_LEFT, 0.5 }, .kdsc = { KONAMI_S_SIDES, 0.5 } };
const struct KonamiSoundKind konamiSoundVendetta = { .spots = kdscSpots, .rom = 0xF000, .ram = 0xF000, .ramLast = 0xF7FF, .opm = { KONAMI_S_SIDES, 0.5 },
	.kdsc = { KONAMI_S_SIDES, 0.75 } };

static const struct KonamiSoundSpot spySpots[] = { { 0x9000, 0x9000, KONAMI_S_BANKS }, { 0xA000, 0xA00D, KONAMI_S_PCM_0 }, { 0xB000, 0xB00D, KONAMI_S_PCM_1 },
	{ 0xC000, 0xC001, KONAMI_S_OPL }, { 0xD000, 0xD000, KONAMI_S_LATCH }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundSpy = { .spots = spySpots, .rom = 0x8000, .ram = 0x8000, .ramLast = 0x87FF, .opl = { KONAMI_S_TIED, 1.0 },
	.pcm = { { KONAMI_S_TIED, 0.2 }, { KONAMI_S_TIED, 0.2 } }, .banks = bottom9Banks, .ports = { upperFirst0, upperFirst1 }, .oplNmi = true };

static const struct KonamiSoundSpot rollergSpots[] = { { 0xA000, 0xA02F, KONAMI_S_KDSC }, { 0xC000, 0xC001, KONAMI_S_OPL }, { 0xFC00, 0xFC00, KONAMI_S_ARM },
	{ 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundRollerg = { .spots = rollergSpots, .rom = 0x8000, .ram = 0x8000, .ramLast = 0x87FF, .opl = { KONAMI_S_TIED, 1.0 },
	.kdsc = { KONAMI_S_TIED, 0.7 } };

static const struct KonamiSoundSpot noSpots[] = { { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundSurpratk = { .spots = noSpots, .opm = { KONAMI_S_SIDES, 1.0 } };
const struct KonamiSoundKind konamiSoundCuebrick = { .spots = noSpots, .opm = { KONAMI_S_TIED, 1.0 } };
const struct KonamiSoundKind konamiSoundSunsetbl = { .spots = noSpots, .okiHertz = 1056000, .okiPin7 = true, .oki = { KONAMI_S_TIED, 1.0 } };
const struct KonamiSoundKind konamiSoundViostormbl = { .spots = noSpots, .okiHertz = 1056000, .okiPin7 = true, .okiWindow = 0x20000, .oki = { KONAMI_S_TIED, 1.0 } };
const struct KonamiSoundKind konamiSoundBishi = { .spots = noSpots, .z80 = YMZ_HERTZ, .chips = 44100 * KONAMI_SOUND_SAMPLE, .ymz = { KONAMI_S_SIDES, 1.0 } };
const struct KonamiSoundKind konamiSoundXmenabl = { .spots = noSpots, .okiHertz = 1000000, .oki = { KONAMI_S_TIED, 1.0 }, .mutes = true };

// The boards with a 68000
static const struct KonamiSoundSpot miaSpots[] = { { 0xA000, 0xA000, KONAMI_S_LATCH }, { 0xB000, 0xB00D, KONAMI_S_PCM_0 }, { 0xC000, 0xC001, KONAMI_S_OPM },
	{ 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundMia = { .spots = miaSpots, .rom = 0x8000, .ram = 0x8000, .ramLast = 0x87FF, .opm = { KONAMI_S_TIED, 0.75 },
	.pcm = { { KONAMI_S_TIED, 0.15 } }, .ports = { upperFirst0 } };

static void speakTmnt(uint8_t data) {
	upd7759Start(&side.speech[0], !(data & 1));
}
static const struct KonamiSoundSpot tmntSpots[] = { { 0x9000, 0x9000, KONAMI_S_TITLE }, { 0xA000, 0xA000, KONAMI_S_LATCH }, { 0xB000, 0xB00D, KONAMI_S_PCM_0 },
	{ 0xC000, 0xC001, KONAMI_S_OPM }, { 0xD000, 0xD000, KONAMI_S_SPEECH }, { 0xE000, 0xE000, KONAMI_S_SPEAK }, { 0xF000, 0xF000, KONAMI_S_BUSY },
	{ 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundTmnt = { .spots = tmntSpots, .rom = 0x8000, .ram = 0x8000, .ramLast = 0x87FF, .opm = { KONAMI_S_TIED, 0.4 },
	.pcm = { { KONAMI_S_TIED, 0.15 } }, .speech = { { KONAMI_S_TIED, 0.3 } }, .title = { KONAMI_S_TIED, 0.25 }, .ports = { upperFirst0 }, .speak = speakTmnt,
	.speechHeld = true };
// In place of the 007232 there is a 68705 that feeds an MSM5205. Nobody has read out its program, so the samples are missing. The Z80 waits for a bit from it
// before each: with none, as in MAME, its program stops at the first, and there is no music either.
static const struct KonamiSoundSpot tmntucblSpots[] = { { 0x9000, 0x9000, KONAMI_S_TITLE }, { 0xA000, 0xA000, KONAMI_S_LATCH }, { 0xB00F, 0xB00F, KONAMI_S_READY },
	{ 0xC000, 0xC001, KONAMI_S_OPM }, { 0xD000, 0xD000, KONAMI_S_SPEECH }, { 0xE000, 0xE000, KONAMI_S_SPEAK }, { 0xF000, 0xF000, KONAMI_S_BUSY },
	{ 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundTmntucbl = { .spots = tmntucblSpots, .rom = 0x8000, .ram = 0x8000, .ramLast = 0x87FF, .opm = { KONAMI_S_TIED, 0.4 },
	.speech = { { KONAMI_S_TIED, 0.3 } }, .title = { KONAMI_S_TIED, 0.25 }, .speak = speakTmnt, .speechHeld = true };

static const struct KonamiSoundSpot punkshotSpots[] = { { 0xF800, 0xF801, KONAMI_S_OPM }, { 0xF810, 0xF811, KONAMI_S_OPM }, { 0xFA00, 0xFA00, KONAMI_S_ARM },
	{ 0xFC00, 0xFC2F, KONAMI_S_KDSC }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundPunkshot = { .spots = punkshotSpots, .rom = 0x8000, .ram = 0xF000, .ramLast = 0xF7FF, .opm = { KONAMI_S_TIED, 1.0 },
	.kdsc = { KONAMI_S_TIED, 0.7 } };
const struct KonamiSoundKind konamiSoundThndrx2 = { .spots = punkshotSpots, .rom = 0xF000, .ram = 0xF000, .ramLast = 0xF7FF, .opm = { KONAMI_S_SIDES, 0.25 },
	.kdsc = { KONAMI_S_SIDES, 0.5 } };
static const struct KonamiSoundSpot lgtnfghtSpots[] = { { 0xA000, 0xA001, KONAMI_S_OPM }, { 0xC000, 0xC02F, KONAMI_S_KDSC }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundLgtnfght = { .spots = lgtnfghtSpots, .rom = 0x8000, .ram = 0x8000, .ramLast = 0x87FF, .opm = { KONAMI_S_SIDES, 1.0 },
	.kdsc = { KONAMI_S_SIDES, 0.7 } };
static const struct KonamiSoundSpot ssridersSpots[] = { { 0xF800, 0xF801, KONAMI_S_OPM }, { 0xFA00, 0xFA2F, KONAMI_S_KDSC }, { 0xFC00, 0xFC00, KONAMI_S_ARM },
	{ 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundBlswhstl = { .spots = ssridersSpots, .rom = 0xF000, .ram = 0xF000, .ramLast = 0xF7FF, .opm = { KONAMI_S_SIDES, 0.7 },
	.kdsc = { KONAMI_S_SWAPPED, 0.5 } };
// (The memories of these two are too slow for 8 MHz and hold up the processor for a cycle each time.)
const struct KonamiSoundKind konamiSoundTmnt2 = { .spots = ssridersSpots, .z80 = 8000000, .waits = 1, .rom = 0xF000, .ram = 0xF000, .ramLast = 0xF7FF,
	.opm = { KONAMI_S_SIDES, 1.0 }, .kdsc = { KONAMI_S_SIDES, 0.75 } };
const struct KonamiSoundKind konamiSoundSsriders = { .spots = ssridersSpots, .z80 = 8000000, .waits = 1, .rom = 0xF000, .ram = 0xF000, .ramLast = 0xF7FF,
	.opm = { KONAMI_S_SIDES, 1.0 }, .kdsc = { KONAMI_S_SIDES, 0.7 } };
static const struct KonamiSoundSpot glfgreatSpots[] = { { 0xF800, 0xF82F, KONAMI_S_KDSC }, { 0xFA00, 0xFA00, KONAMI_S_ARM }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundGlfgreat = { .spots = glfgreatSpots, .rom = 0x8000, .ram = 0xF000, .ramLast = 0xF7FF, .kdsc = { KONAMI_S_SWAPPED, 1.0 },
	.kdscIrq = true };
static const struct KonamiSoundSpot prmrsocrSpots[] = { { 0xE000, 0xE0FF, KONAMI_S_ADPCM_0 }, { 0xE100, 0xE12F, KONAMI_S_ADPCM_0_KEYS },
	{ 0xF000, 0xF003, KONAMI_S_BOTH }, { 0xF800, 0xF800, KONAMI_S_ROM }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundPrmrsocr = { .spots = prmrsocrSpots, .z80 = 8000000, .chips = 3072000, .rom = 0x8000, .romBanks = 8, .ram = 0xC000,
	.ramLast = 0xDFFF, .ramSize = 0x2000, .adpcm = { { KONAMI_S_SIDES, 1.0 } }, .adpcmNmi = true };

static const struct KonamiSoundSpot gradius3Spots[] = { { 0xF000, 0xF000, KONAMI_S_BANKS }, { 0xF010, 0xF010, KONAMI_S_LATCH }, { 0xF020, 0xF02D, KONAMI_S_PCM_0 },
	{ 0xF030, 0xF031, KONAMI_S_OPM }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundGradius3 = { .spots = gradius3Spots, .rom = 0xF000, .ram = 0xF800, .ramLast = 0xFFFF, .opm = { KONAMI_S_LEFT, 1.0 },
	.pcm = { { KONAMI_S_TIED, 0.2 } }, .banks = banksPairs, .ports = { upperFirst0 } };

static const struct KonamiSoundSpot xmenSpots[] = { { 0xE000, 0xE22F, KONAMI_S_ADPCM_0 }, { 0xE800, 0xE801, KONAMI_S_OPM }, { 0xEC00, 0xEC01, KONAMI_S_OPM },
	{ 0xF000, 0xF003, KONAMI_S_BOTH }, { 0xF800, 0xF800, KONAMI_S_ROM }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundXmen = { .spots = xmenSpots, .z80 = 8000000, .chips = 4000000, .rom = 0x8000, .romBanks = 8, .ram = 0xC000,
	.ramLast = 0xDFFF, .ramSize = 0x2000, .opm = { KONAMI_S_SWAPPED, 0.2 }, .adpcm = { { KONAMI_S_SWAPPED, 1.0 } }, .adpcmNmi = true, .mutes = true };

static const struct KonamiSoundSpot ultramanSpots[] = { { 0xC000, 0xC000, KONAMI_S_LATCH }, { 0xD000, 0xD000, KONAMI_S_NMI_ON }, { 0xE000, 0xE000, KONAMI_S_OKI },
	{ 0xF000, 0xF001, KONAMI_S_OPM }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundUltraman = { .spots = ultramanSpots, .z80 = 4000000, .chips = 4000000, .okiHertz = 1056000, .okiPin7 = true, .rom = 0x8000,
	.ram = 0x8000, .ramLast = 0xBFFF, .ramSize = 0x4000, .opm = { KONAMI_S_SIDES, 1.0 }, .oki = { KONAMI_S_TIED, 0.5 }, .nmiGated = true };

static const struct KonamiSoundSpot asterixSpots[] = { { 0xF800, 0xF801, KONAMI_S_OPM }, { 0xFA00, 0xFA2F, KONAMI_S_KDSC }, { 0xFC00, 0xFC00, KONAMI_S_ARM },
	{ 0xFE00, 0xFE00, KONAMI_S_OPM }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundAsterix = { .spots = asterixSpots, .z80 = 6000000, .chips = 4000000, .rom = 0xF000, .ram = 0xF000, .ramLast = 0xF7FF,
	.opm = { KONAMI_S_SIDES, 1.0 }, .kdsc = { KONAMI_S_SIDES, 0.75 } };
static const struct KonamiSoundSpot gijoeSpots[] = { { 0xF800, 0xFA2F, KONAMI_S_ADPCM_0 }, { 0xFC00, 0xFC03, KONAMI_S_BOTH }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundGijoe = { .spots = gijoeSpots, .z80 = 8000000, .chips = 3072000, .rom = 0xF000, .ram = 0xF000, .ramLast = 0xF7FF,
	.adpcm = { { KONAMI_S_SWAPPED, 1.0 } }, .adpcmNmi = true };
const struct KonamiSoundKind konamiSoundLethal = { .spots = gijoeSpots, .z80 = 6000000, .chips = 3072000, .rom = 0xF000, .ram = 0xF000, .ramLast = 0xF7FF,
	.adpcm = { { KONAMI_S_SWAPPED, 1.0 } }, .adpcmNmi = true };
static const struct KonamiSoundSpot xexexSpots[] = { { 0xE000, 0xE22F, KONAMI_S_ADPCM_0 }, { 0xEC00, 0xEC01, KONAMI_S_OPM }, { 0xF000, 0xF003, KONAMI_S_BOTH },
	{ 0xF800, 0xF800, KONAMI_S_ROM }, { 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundXexex = { .spots = xexexSpots, .z80 = 8000000, .chips = 4000000, .rom = 0x8000, .romBanks = 8, .ram = 0xC000,
	.ramLast = 0xDFFF, .ramSize = 0x2000, .opm = { KONAMI_S_TIED, 0.2 * 71 / 55 }, .adpcm = { { KONAMI_S_TIED, 0.4 } }, .opmPlaced = true };
const struct KonamiSoundKind konamiSoundMoo = { .spots = xexexSpots, .z80 = 8000000, .chips = 4000000, .rom = 0x8000, .romBanks = 16, .ram = 0xC000,
	.ramLast = 0xDFFF, .ramSize = 0x2000, .opm = { KONAMI_S_SIDES, 0.3 }, .adpcm = { { KONAMI_S_SWAPPED, 0.5 } } };

static const struct KonamiSoundSpot dbzSpots[] = { { 0xC000, 0xC001, KONAMI_S_OPM }, { 0xD000, 0xD002, KONAMI_S_OKI }, { 0xE000, 0xE000, KONAMI_S_LATCH },
	{ 0, 0, KONAMI_S_END } };
const struct KonamiSoundKind konamiSoundDbz = { .spots = dbzSpots, .z80 = 4000000, .chips = 4000000, .okiHertz = 1056000, .okiPin7 = true, .rom = 0x8000,
	.ram = 0x8000, .ramLast = 0xBFFF, .ramSize = 0x4000, .opm = { KONAMI_S_SIDES, 1.0 }, .oki = { KONAMI_S_TIED, 1.0 }, .opmIrq = true };

// Two 054539s, or one, with RAM behind their registers
static const struct KonamiSoundSpot mystwarrSpots[] = { { 0xE000, 0xE22F, KONAMI_S_ADPCM_0 }, { 0xE230, 0xE3FF, KONAMI_S_RAM }, { 0xE400, 0xE62F, KONAMI_S_ADPCM_1 },
	{ 0xE630, 0xE7FF, KONAMI_S_RAM }, { 0xF000, 0xF003, KONAMI_S_BOTH }, { 0xF800, 0xF800, KONAMI_S_ROM }, { 0, 0, KONAMI_S_END } };
static const struct KonamiSoundSpot martchmpSpots[] = { { 0xE000, 0xE22F, KONAMI_S_ADPCM_0 }, { 0xE230, 0xE3FF, KONAMI_S_RAM }, { 0xE630, 0xE7FF, KONAMI_S_RAM },
	{ 0xF000, 0xF003, KONAMI_S_BOTH }, { 0xF800, 0xF800, KONAMI_S_ROM }, { 0, 0, KONAMI_S_END } };
// (How loud the voices are is MAME's: by ear)
static const float mystwarrFirst[K054539_VOICES] = { 0.8f, 0.8f, 0.8f, 0.8f, 2, 2, 2, 2 },
	mystwarrSecond[K054539_VOICES] = { 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f },
	metamrphFirst[K054539_VOICES] = { 0.8f, 0.8f, 0.8f, 0.8f, 1.8f, 1.8f, 1.8f, 1.8f },
	metamrphSecond[K054539_VOICES] = { 0.8f, 0.8f, 0.8f, 0.8f, 0.8f, 0.8f, 0.8f, 0.8f },
	viostormFirst[K054539_VOICES] = { 1, 1, 1, 1, 2, 2, 2, 2 }, martchmpFirst[K054539_VOICES] = { 1, 1, 1, 1, 1.4f, 1.4f, 1.4f, 1.4f },
	gaiapolsFirst[K054539_VOICES] = { 1, 1, 1, 1, 1, 2, 2, 2 };
#define MYSTWARR_SIDE .z80 = 8000000, .chips = 3072000, .rom = 0x8000, .romBanks = 16, .ram = 0xC000, .ramLast = 0xDFFF, .ramSize = 0x2800, \
	.adpcmNmi = true, .nmiLatched = true
#define MYSTWARR_CHIPS .spots = mystwarrSpots, .adpcm = { { KONAMI_S_SWAPPED, 1.0 }, { KONAMI_S_SWAPPED, 1.0 } }
const struct KonamiSoundKind konamiSoundMystwarr = { MYSTWARR_SIDE, MYSTWARR_CHIPS, .voices = { mystwarrFirst, mystwarrSecond } };
const struct KonamiSoundKind konamiSoundViostorm = { MYSTWARR_SIDE, MYSTWARR_CHIPS, .voices = { viostormFirst } };
const struct KonamiSoundKind konamiSoundMetamrph = { MYSTWARR_SIDE, MYSTWARR_CHIPS, .voices = { metamrphFirst, metamrphSecond } };
const struct KonamiSoundKind konamiSoundGaiapols = { MYSTWARR_SIDE, MYSTWARR_CHIPS, .voices = { gaiapolsFirst } };
const struct KonamiSoundKind konamiSoundMartchmp = { MYSTWARR_SIDE, .spots = martchmpSpots, .adpcm = { { KONAMI_S_SWAPPED, 1.0 } }, .voices = { martchmpFirst } };
// --- Loading ---

static bool samples(const char* tag, const uint8_t** data, uint32_t* size) {
	const struct ArcMemory* const m = tag ? arcMemory(tag) : NULL;
	*data = m ? m->data : NULL, *size = m ? (uint32_t) m->size : 0;
	return m && m->size > 0;
}

static bool chipsLoad(const struct KonamiSoundKind* k, const struct KonamiSoundRoms* roms) {
	bool good = true;
	for (unsigned i = 0; i < 2; i++) {
		if (k->pcm[i].wire) {
			good &= samples(roms->pcm[i], &hw.pcm[i].rom, &hw.pcm[i].size) && !(hw.pcm[i].size & (hw.pcm[i].size - 1));
			hw.pcm[i].port = k->ports[i], hw.pcm[i].tied = k->pcm[i].wire == KONAMI_S_TIED;
		}
		if (k->speech[i].wire) {
			good &= samples(roms->speech[i], &hw.speech[i].data, &hw.speech[i].size);
		}
		if (k->adpcm[i].wire) {
			const uint8_t* rom;
			uint32_t size;
			good &= samples(roms->adpcm[i], &rom, &size);
			if (good) {
				k054539Rom(&hw.adpcm[i], rom, size);
			}
			for (unsigned n = 0; k->voices[i] && n < K054539_VOICES; n++) {
				hw.adpcm[i].gain[n] = k->voices[i][n];
			}
		}
	}
	if (k->kdsc.wire) {
		good &= samples(roms->kdsc, &hw.kdsc.rom, &hw.kdsc.size);
		hw.kdsc.tied = k->kdsc.wire == KONAMI_S_TIED;
	}
	if (k->oki.wire) {
		good &= samples(roms->oki, &hw.oki.data, &hw.oki.size);
	}
	if (k->title.wire) {
		good &= samples(roms->title, &hw.title, &hw.titleSamples);
		hw.titleSamples /= 2;
	}
	if (k->ymz.wire) {
		good &= samples(roms->ymz, &hw.ymz.data, &hw.ymz.size);
	}
	return good;
}

static void mapAll(const struct KonamiSoundKind* k) {
	unsigned const size = k->ramSize ? k->ramSize : RAM;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.event = event, bus.acknowledge = acknowledge;
	if (!k->rom || hw.waits) {
		return;
	}
	arcZ80Map(&bus, 0, (uint16_t) (k->rom - 1), hw.program, NULL);
	for (unsigned at = k->ram; at < k->ramLast; at += size) {
		unsigned const last = at + size - 1 < k->ramLast ? at + size - 1 : k->ramLast;
		arcZ80Map(&bus, (uint16_t) at, (uint16_t) last, ram, ram);
	}
}

static const struct KonamiSoundOut* outOf(unsigned stream) {
	const struct KonamiSoundKind* const k = hw.kind;
	const struct KonamiSoundOut* const outs[STREAMS] = {
		&k->opm, &k->pcm[0], &k->pcm[1], &k->kdsc, &k->speech[0], &k->speech[1], &k->opl, &k->adpcm[0], &k->adpcm[1], &k->oki, &k->title,
		&k->ymz,
	};
	return outs[stream];
}

bool konamiSoundLoad(const struct KonamiSoundKind* kind, const struct KonamiSoundRoms* roms, uint64_t ticksSecond) {
	const struct ArcMemory* const program = kind->rom ? arcMemory(roms->program) : NULL;
	memset(&hw, 0, sizeof(hw));
	hw.kind = kind, hw.base = ticksSecond;
	hw.z80 = kind->z80 ? kind->z80 : KONAMI_SOUND_HERTZ, hw.chips = kind->chips ? kind->chips : KONAMI_SOUND_HERTZ;
	hw.waits = arcMameLike ? 0 : kind->waits;
	if ((kind->rom && (!program || program->size < kind->rom)) || !chipsLoad(kind, roms)) {
		return false;
	}
	hw.program = program ? program->data : NULL, hw.programSize = program ? (uint32_t) program->size : 0;
	for (unsigned i = 0; kind->spots[i].what != KONAMI_S_END; i++) {
		const struct KonamiSoundSpot* const s = &kind->spots[i];
		hw.both |= s->what == KONAMI_S_BOTH;
		for (unsigned page = s->first >> 8; page <= s->last >> 8; page++) {
			hw.what[page] = hw.what[page] ? hw.what[page] : (uint8_t) (i + 1);
		}
	}
	for (unsigned i = 0; i < VOLUMES; i++) {
		hw.volumes[i] = (int32_t) (pow(2, ((double) i - VOLUME_FULL) / VOLUME_TWICE) * 65536 + 0.5);
	}
	mapAll(kind);
	arcOutput.soundRate = (double) hw.chips / KONAMI_SOUND_SAMPLE;
	arcStatePart(&side, sizeof(side), NULL);
	if (kind->rom) {
		arcStatePart(ram, kind->ramSize ? kind->ramSize : RAM, NULL);
	}
	for (unsigned i = 0; i < STREAMS; i++) {
		if (outOf(i)->wire) {
			arcStreamPart(&streams[i]);
		}
	}
	for (unsigned i = 0; i < 2; i++) {
		if (kind->adpcm[i].wire) {
			arcStatePart(&adpcm[i], sizeof(adpcm[i]), NULL);
		}
	}
	if (kind->ymz.wire) {
		arcStatePart(&ymz, sizeof(ymz), NULL);
	}
	return true;
}

static void clocksSet(void) {
	static const unsigned hertz[CLOCKS] = { 0, UPD7759_CLOCK, ADPCM_HERTZ, 0, TITLE_HERTZ, YMZ_HERTZ };
	side.clock.hertz = hw.z80, side.clock.base = hw.base;
	for (unsigned i = 0; i < CLOCKS; i++) {
		side.clocks[i].hertz = i == CLOCK_CHIPS ? hw.chips : i == CLOCK_OKI ? hw.kind->okiHertz : hertz[i];
		side.clocks[i].base = hw.z80;
	}
}

static void streamsPower(void) {
	double const mix = arcOutput.soundRate, chip = hw.chips;
	double const rates[STREAMS] = {
		mix, chip / K007232_CLOCKS, chip / K007232_CLOCKS, mix, (double) UPD7759_CLOCK / SPEECH_SAMPLE, (double) UPD7759_CLOCK / SPEECH_SAMPLE, chip / YM3812_SAMPLE,
		(double) ADPCM_HERTZ / K054539_CLOCKS, (double) ADPCM_HERTZ / K054539_CLOCKS, (double) hw.kind->okiHertz / konamiOkiDivider(&side.oki), TITLE_HERTZ,
		(double) YMZ_HERTZ / YMZ280B_SAMPLE,
	};
	for (unsigned i = 0; i < STREAMS; i++) {
		if (outOf(i)->wire) {
			arcStreamSet(&streams[i], rates[i], mix, outOf(i)->gain * (i == STREAM_OKI ? OKI_LEVEL : i == STREAM_YMZ ? YMZ280B_GAIN : 1));
		}
	}
}

void konamiSoundPower(void) {
	const struct KonamiSoundKind* const k = hw.kind;
	memset(&side, 0, sizeof(side));
	memset(ram, 0, sizeof(ram));
	clocksSet();
	konamiOpmPower(&side.opm);
	konamiOpmReset(&side.opm);
	k053260Power(&side.kdsc);
	ym3812Power(&side.opl);
	konamiOkiPower(&side.oki, k->okiPin7);
	ymz280bPower(&ymz);
	side.okiBank = (uint8_t) (OKI_ALL / okiWindow() - 1);
	side.romBank = k->nmiLatched ? LATCHED_BANK : 0;
	for (unsigned i = 0; i < 2; i++) {
		k007232Power(&side.pcm[i]);
		upd7759Power(&side.speech[i]);
		k054539Power(&adpcm[i]);
	}
	if (k->speechHeld) {
		upd7759Reset(&side.speech[0], false);
	}
	streamsPower();
	arcZ80Power(&side.cpu);
	side.cpu.vector = 0xFF;
	side.cpu.held = !k->rom;
	side.mute = k->mutes;
	side.cpu.nmi = k->kdsc.wire != KONAMI_S_NONE;  // (the circuit between the 053260 and the NMI begins with the line low)
	side.tim2At = k->kdscIrq ? cyclesAt(CLOCK_CHIPS, k053260Tim2(&side.kdsc, 1)) : 0;
	volumes.count = 0;
	volumeSet(0);
	plan();
	mapRom();
}

static bool sane(int64_t time) {
	return time > -1000000 && time < 10000000;
}

void konamiSoundLoaded(void) {
	const struct KonamiSoundKind* const k = hw.kind;
	int64_t* const times[] = { &side.opmAt, &side.okiAt, &side.titleAt, &side.mixAt, &side.speechAt[0], &side.speechAt[1], &side.armedAt, &side.tim2At };
	arcZ80Loaded(&side.cpu);
	konamiOpmLoaded(&side.opm);
	k053260Loaded(&side.kdsc);
	ym3812Loaded(&side.opl);
	konamiOkiLoaded(&side.oki);
	if (k->ymz.wire) {
		ymz280bLoaded(&ymz);
	}
	for (unsigned i = 0; i < 2; i++) {
		k007232Loaded(&side.pcm[i]);
		upd7759Loaded(&side.speech[i]);
		if (k->adpcm[i].wire) {
			k054539Loaded(&adpcm[i]);
		}
	}
	for (unsigned i = 0; i < STREAMS; i++) {
		if (outOf(i)->wire) {
			arcStreamLoaded(&streams[i]);
		}
	}
	clocksSet();
	side.clock.rest %= side.clock.base;
	for (unsigned i = 0; i < CLOCKS; i++) {
		side.clocks[i].rest %= side.clocks[i].base;
	}
	for (unsigned i = 0; i < sizeof(times) / sizeof(times[0]); i++) {
		*times[i] = sane(*times[i]) ? *times[i] : 0;
	}
	side.titlePlace %= hw.titleSamples ? hw.titleSamples : 1;
	side.volume = side.volume < VOLUMES ? side.volume : VOLUMES - 1;
	side.chip &= 1, side.romBank &= 15, side.okiBank &= OKI_BANKS, side.fmLine &= 1, side.speechBank &= 3;
	side.nmiLine &= 1, side.nmiOn &= 1, side.asked &= 1, side.armed &= 1, side.titlePlays &= 1;
	volumes.count = 0;
	volumeSet(0);
	mapRom();
}

// --- Running ---

void konamiSoundTo(uint64_t ticks) {
	arcZ80Run(&side.cpu, &bus, arcCycles(&side.clock, ticks));
}

void konamiSoundLatch(unsigned which, uint8_t data) {
	side.latch[which] = data;
	// (Two of the boards wire the byte that waits, not a write of its own, to the interrupt)
	side.cpu.irq |= hw.kind->latchAsks && which == (hw.kind->opmNmi ? 1u : 0u);
}

void konamiSoundAsk(void) {
	side.cpu.irq = 1;
}

void konamiSoundNmi(void) {
	if (hw.kind->nmiGated) {
		side.asked = 1;
		gate();
		return;
	}
	side.cpu.nmi |= !side.nmiLine;
	side.nmiLine = hw.kind->nmiHeld;
}

uint8_t konamiSoundMasks(void) {
	return side.masks;
}

uint32_t konamiSoundOpm(unsigned n, uint8_t data) {
	if (n & 1) {
		return opmWrite(chips(side.cpu.clock), data);
	}
	konamiOpmAddress(&side.opm, data);
	return 0;
}

void konamiSoundOpmSoon(void) {
	uint32_t const left = konamiOpmNextIrq(&side.opm);
	opmTo(side.opmAt + (left <= 2 ? left : 0));
}

uint8_t konamiSoundOpmRead(void) {
	return opmStatus(chips(side.cpu.clock));
}

bool konamiSoundIrq(void) {
	if (hw.kind->ymz.wire) {
		ymzTo(side.cpu.clock);
		return ymz280bIrq(&ymz);
	}
	opmTo(chips(side.cpu.clock));
	return konamiOpmIrq(&side.opm, 0) != 0;
}

uint64_t konamiSoundIrqNext(void) {
	if (hw.kind->ymz.wire) {
		int64_t const clock = ymz280bNext(&ymz);
		return clock == INT64_MAX ? UINT64_MAX : arcTicks(&side.clock, cyclesAt(CLOCK_YMZ, clock));
	}
	uint32_t const left = konamiOpmNextIrq(&side.opm);
	return left == UINT32_MAX ? UINT64_MAX : arcTicks(&side.clock, cyclesAt(CLOCK_CHIPS, side.opmAt + left));
}

void konamiSoundYmz(unsigned n, uint8_t data) {
	ymzTo(side.cpu.clock);
	ymz280bWrite(&ymz, &hw.ymz, n, data);
}

uint8_t konamiSoundYmzRead(unsigned n) {
	ymzTo(side.cpu.clock);
	return ymz280bRead(&ymz, &hw.ymz, n);
}

void konamiSoundOki(uint8_t data) {
	okiTo(side.cpu.clock);
	konamiOkiWrite(&hw.oki, &side.oki, data);
}

uint8_t konamiSoundOkiRead(void) {
	okiTo(side.cpu.clock);
	return konamiOkiRead(&side.oki);
}

void konamiSoundMute(bool on) {
	if (side.mute != on) {
		side.mute = on;
		volumeSet(side.cpu.clock);
	}
}

void konamiSoundOkiBank(unsigned bank) {
	okiTo(side.cpu.clock);
	side.okiBank = bank & OKI_BANKS;
}

uint8_t konamiSoundMainRead(unsigned n) {
	return k053260MainRead(&side.kdsc, n);
}

void konamiSoundMainWrite(unsigned n, uint8_t data) {
	k053260MainWrite(&side.kdsc, n, data);
}

uint8_t konamiSoundBothRead(unsigned n) {
	return n == 10 ? side.latch[2] : 0;  // (8 would say whether it is busy, which it never is)
}

void konamiSoundBothWrite(unsigned n, uint8_t data) {
	switch (n) {
	case 0: side.on = data; break;
	case 2: side.volume = 0; break;
	case 3: side.volume = (uint8_t) (side.volume + (data && side.volume < VOLUMES - 1)); break;
	case 6: case 7:
		side.latch[n - 6] = data;
		return;
	default: return;
	}
	volumeSet(side.cpu.clock);
}

static void mix(unsigned stream, int32_t* sums, unsigned count) {
	static int32_t own[2 * ARC_SOUND_MAX];
	unsigned const wire = outOf(stream)->wire;
	bool const tied = wire == KONAMI_S_TIED && (stream == STREAM_ADPCM_0 || stream == STREAM_ADPCM_1);  // (the other chips' halves are together already)
	if (wire != KONAMI_S_SWAPPED && !tied) {
		arcStreamMix(&streams[stream], sums, count);
		return;
	}
	memset(own, 0, 2 * count * sizeof(own[0]));
	arcStreamMix(&streams[stream], own, count);
	for (unsigned i = 0; i < 2 * count; i++) {
		sums[i] += own[i ^ 1] + (tied ? own[i] : 0);
	}
}

// Everything goes through the 054321, and the frame's volumes with it.
static void loud(int32_t* sums, unsigned count) {
	for (unsigned i = 0; i < volumes.count; i++) {
		unsigned const from = volumes.change[i].from, next = i + 1 < volumes.count ? volumes.change[i + 1].from : count;
		for (unsigned k = from; k < next && k < count; k++) {
			sums[2 * k] = (int32_t) ((int64_t) sums[2 * k] * volumes.change[i].left >> 16);
			sums[2 * k + 1] = (int32_t) ((int64_t) sums[2 * k + 1] * volumes.change[i].right >> 16);
		}
	}
}

static void allTo(int64_t cycles) {
	const struct KonamiSoundKind* const k = hw.kind;
	int64_t const clock = chips(cycles);
	if (k->opm.wire) {
		opmTo(clock);
	}
	if (k->kdsc.wire) {
		kdscTo(clock);
	}
	if (k->opl.wire) {
		oplTo(clock);
	}
	if (k->oki.wire) {
		okiTo(cycles);
	}
	if (k->title.wire) {
		titleTo(cycles);
	}
	if (k->ymz.wire) {
		ymzTo(cycles);
	}
	for (unsigned i = 0; i < 2; i++) {
		pcmTo(i, clock);
		speechTo(i, cycles);
		adpcmTo(i, cycles);
	}
}

unsigned konamiSoundFrame(uint64_t ticks, int32_t* sums) {
	static int32_t own[2 * ARC_SOUND_MAX];
	const struct KonamiSoundKind* const k = hw.kind;
	konamiSoundTo(ticks);
	int64_t const cycles = arcCycles(&side.clock, ticks);
	allTo(cycles);
	unsigned count = (unsigned) ((chips(cycles) - side.mixAt) / KONAMI_SOUND_SAMPLE);
	count = count < ARC_SOUND_MAX ? count : ARC_SOUND_MAX;
	memset(own, 0, 2 * count * sizeof(own[0]));
	for (unsigned i = 0; i < STREAMS; i++) {
		if (outOf(i)->wire) {
			mix(i, own, count);
		}
	}
	if (hw.both || k->mutes) {
		loud(own, count);
	}
	for (unsigned i = 0; i < 2 * count; i++) {
		sums[i] += own[i];
	}

	int64_t const passed = arcClockFrame(&side.clock, ticks);
	int64_t clocks[CLOCKS];
	for (unsigned i = 0; i < CLOCKS; i++) {
		clocks[i] = arcClockFrame(&side.clocks[i], (uint64_t) passed);
	}
	side.mixAt += (int64_t) count * KONAMI_SOUND_SAMPLE - clocks[CLOCK_CHIPS];
	side.past += (uint64_t) clocks[CLOCK_CHIPS];
	arcZ80Frame(&side.cpu, passed);
	side.armedAt -= side.armed ? passed : side.armedAt;
	side.tim2At -= k->kdscIrq ? passed : 0;
	side.opmAt -= k->opm.wire ? clocks[CLOCK_CHIPS] : 0;
	side.okiAt -= k->oki.wire ? clocks[CLOCK_OKI] : 0;
	side.titleAt -= k->title.wire ? clocks[CLOCK_TITLE] : 0;
	if (k->ymz.wire) {
		ymz280bFrame(&ymz, clocks[CLOCK_YMZ]);
	}
	k053260Frame(&side.kdsc, k->kdsc.wire ? clocks[CLOCK_CHIPS] : 0);
	ym3812Frame(&side.opl, k->opl.wire ? clocks[CLOCK_CHIPS] : 0);
	for (unsigned i = 0; i < 2; i++) {
		k007232Frame(&side.pcm[i], k->pcm[i].wire ? clocks[CLOCK_CHIPS] : 0);
		side.speechAt[i] -= k->speech[i].wire ? clocks[CLOCK_SPEECH] : 0;
		if (k->adpcm[i].wire) {
			if (i || !k->adpcmNmi || k054539Next(&adpcm[i]) == INT64_MAX) {
				k054539Timer(&adpcm[i], adpcm[i].at);  // (whose pin goes nowhere, or is switched off)
			}
			k054539Frame(&adpcm[i], clocks[CLOCK_ADPCM]);
		}
	}
	volumes.count = 0;
	volumeSet(0);
	return count;
}

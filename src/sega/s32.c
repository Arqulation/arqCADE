/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segas32.cpp, segas32_m.cpp and s32comm.cpp (BSD-3-Clause; s32comm.cpp by Ariane Fugmann). */

// Sega's System 32: a V60 at 16 MHz, a Z80 with two YM3438s and an RF5C68, and the picture of s32video.h. Multi 32 has a V70 at
// 20 MHz, one YM3438, a MultiPCM and a second screen. Two sets are a pair of System 32 boards that share some RAM, a screen each.
// Two screens stand side by side in the picture.

#include "s32.h"
#include "s32mcu.h"
#include "s32video.h"
#include "s5296.h"

#include "../cpuv60.h"
#include "../eeprom.h"
#include "../ppi.h"
#include "../rf5c68.h"
#include "s32cd.h"

#include "multipcm.h"
#include "opn.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OPN_NAME(x) s32Opn##x
#define OPN_YM3438 1
#include "opn.inc"

enum {
	LINES = 262, TICKS_LINE = 2048, TICKS_FRAME = TICKS_LINE * LINES, TICK_HERTZ = 60 * TICKS_FRAME, LINE_BLANK = S32_HEIGHT,
	TICKS_SPRITES = TICK_HERTZ / 20000,  // the frame buffers change places 50 microseconds after the blank
	TIMER_HERTZ = 50000000 / 16, PCM_HERTZ = 50000000 / 4, MULTIPCM_HERTZ = 10000000,
	OPN_STEP = 144, OPN_BUSY = 192,      // in the Z80's clocks, which are the YM3438s' too
	SHARED_SIZE = 0x2000, BETWEEN_SIZE = 0x1000, LINK_SIZE = 0x800, KEPT_SIZE = 128,
};
#define NEVER INT64_MAX

enum Extra { EXTRA_NONE, EXTRA_ANALOG, EXTRA_TRACKS, EXTRA_FOUR, EXTRA_CD };
enum Guard { GUARD_NONE, GUARD_SONIC, GUARD_BRIVAL, GUARD_DARKEDGE, GUARD_DBZVRVS, GUARD_F1LAP, GUARD_JLEAGUE, GUARD_DSP };
enum Request { VBLANK_START, VBLANK_END, FROM_SOUND, TIMER0, TIMER1 };  // the V60's interrupts, the first before the others
enum SoundRequest { FROM_OPN, FROM_MAIN };

// What a board is made of
struct Side {
	const uint8_t* program;       // 2 MiB
	const uint8_t* soundRom;
	uint32_t soundSize;
	struct S32Graphics graphics;
	struct MultiPcmRom samples;
	const uint32_t* io[2][8];     // what is on the I/O chips' ports
	const uint32_t* more[8];      // a game's own controls
	uint32_t memory;              // the I/O port with the EEPROM's output line in it, on either chip
	struct ArcV60Bus bus;
	struct ArcZ80Bus soundBus;
	struct ArcStream streams[2];
};
static struct Side sides[2];
static struct {
	bool multi;
	unsigned sides, screens;      // boards, and screens to a board
	enum Extra extra;
	enum Guard guard;
	enum S32McuKey mcu;           // a protection processor that shares RAM with the V60
	uint16_t link;                // which program the link board has, by its number (0: none that does anything alone)
	bool bankMemory;              // the MultiPCM's banks are in the Z80's memory too
	bool upsideDown;              // the screen is seen in a mirror
	uint32_t mainHertz, z80Hertz, pcmHertz;
	unsigned pcmDivider;
} hw;

struct Board {
	uint16_t ram[0x10000];        // Multi 32 has all of it, System 32 half
	uint8_t shared[SHARED_SIZE];  // the Z80's RAM
	struct ArcV60 cpu;
	struct ArcZ80 z80;
	struct ArcClock clock, soundClock, pcmClock, mcuClock;
	int64_t timers[2];            // when they ask, in ticks from the frame's start
	uint8_t interrupts[16];
	uint8_t soundWaiting, soundSource[4];  // and what each of the Z80's three vectors is for, and which are masked
	uint8_t opnLine;
	uint8_t scratch;              // a latch of the sound side's own
	uint8_t pcmBank[2];
	uint8_t converter, analogBank;
	uint8_t linkOn, linkFlag;
	uint8_t linkWait;             // pictures since it began to look for others
	uint16_t soundBank;
	uint16_t start[6];            // where the trackballs were when their counters were cleared
	uint16_t dsp[4];
	uint8_t linkRam[LINK_SIZE];
	struct S5296 io[2];
	struct ArcPpi ppi;
	struct Eeprom eeprom;
	int64_t opnAt, pcmAt;         // how far each has run, in its own clocks from the frame's start
	int64_t busy[2];              // until when each YM3438 takes nothing more
	struct Opn opn[2];
	union {
		struct Rf5c68 rf;
		struct MultiPcm multi;
	} pcm;
	struct S32Video video;        // the last, as its last part isn't used on every board
};
static struct Board boards[2];
static struct {
	uint32_t random;
	uint8_t started;              // power is on for more than a picture
	uint8_t spare[3];
	uint8_t between[BETWEEN_SIZE];
} both;
static struct {                   // the CD board's
	struct S32Cd cd;
	struct ArcClock clock;
	int64_t at;
} music;
static struct ArcStream musicStream;
static uint8_t kept[2][KEPT_SIZE];  // the EEPROMs, as a frontend saves them

static struct Board* b;           // the board that runs
static struct Side* s;

// --- Interrupts ---

static unsigned waiting(void) {
	return b->interrupts[7] & ~b->interrupts[6] & 0x1F;
}

static void mainLine(void) {
	arcV60Irq(&b->cpu, waiting() != 0);
}

static void ask(enum Request which) {
	b->interrupts[7] |= (uint8_t) (1u << which);
	mainLine();
}

static uint8_t vector(void) {
	unsigned const now = waiting();
	for (unsigned i = 0; i < 5; i++) {
		if (now >> i & 1) {
			return b->interrupts[i];
		}
	}
	return 0;
}

static void soundLine(void) {
	unsigned const now = b->soundWaiting & ~b->soundSource[3] & 7;
	b->z80.irq = now != 0;
	if (now) {
		b->z80.vector = now & 1 ? 0 : now & 2 ? 2 : 4;
	}
}

static void soundAsk(enum SoundRequest which, bool on) {
	for (unsigned i = 0; i < 3; i++) {
		if (b->soundSource[i] == which) {
			b->soundWaiting = (uint8_t) (on ? b->soundWaiting | 1u << i : b->soundWaiting & ~(1u << i));
		}
	}
	soundLine();
}

static void timerSet(unsigned n) {
	unsigned const count = (b->interrupts[8 + 2 * n] | b->interrupts[9 + 2 * n] << 8) & 0xFFF;
	if (count) {
		uint64_t const now = arcTicks(&b->clock, arcV60Now());
		b->timers[n] = (int64_t) (now + (n ? (uint64_t) count * 0x100 * TICK_HERTZ / TIMER_HERTZ : (uint64_t) count * 0x800 * TICK_HERTZ / hw.mainHertz));
		arcV60Stop();
	}
}

// --- The sound side ---

static void opnTo(int64_t clock) {
	while (b->opnAt + OPN_STEP <= clock) {
		int16_t first[2], second[2] = { 0, 0 };
		s32OpnClock(&b->opn[0], first);
		if (!hw.multi) {
			s32OpnClock(&b->opn[1], second);
		}
		arcStreamAdd(&s->streams[0], first[0] + second[0], first[1] + second[1]);
		b->opnAt += OPN_STEP;
	}
	bool const line = s32OpnReadStatus(&b->opn[0]) & 3;
	if (line != b->opnLine) {
		b->opnLine = line;
		soundAsk(FROM_OPN, line);
	}
}

static void pcmTo(int64_t clock) {
	while (b->pcmAt + hw.pcmDivider <= clock) {
		int32_t out[2];
		if (hw.multi) {
			multiPcmSample(&b->pcm.multi, &s->samples, out);
		} else {
			rf5c68Clock(&b->pcm.rf, out);
		}
		arcStreamAdd(&s->streams[1], out[0], out[1]);
		b->pcmAt += hw.pcmDivider;
	}
}

static void pcmNow(void) {
	pcmTo(arcCycles(&b->pcmClock, arcTicks(&b->soundClock, arcZ80Now())));
}

// The first sample after which a timer of the first YM3438 can ask for an interrupt, or an earlier one
static void soundPlan(void) {
	const struct Opn* const y = &b->opn[0];
	int64_t samples = INT64_MAX;
	if (y->timerA.enable && y->timerA.irq && !y->timerA.line) {
		samples = y->timerA.enable == y->timerA.enableLatch ? 0x400 - (y->timerA.counter & 0x3FF) : 1;
	}
	if (y->timerB.enable && y->timerB.irq && !y->timerB.line) {
		int64_t const n = y->timerB.enable == y->timerB.enableLatch ? (0x100 - y->timerB.counter) * 16 - (y->timerB.divider & 15) : 1;
		samples = n < samples ? n : samples;
	}
	b->z80.event = samples == INT64_MAX ? INT64_MAX : b->opnAt + samples * OPN_STEP;
}

static void soundEvent(int64_t now) {
	opnTo(now);
	soundPlan();
	b->z80.event = b->z80.event <= now ? now + 1 : b->z80.event;
}

static void mapSound(void) {
	uint32_t const at = b->soundBank * 0x2000u;
	arcZ80Map(&s->soundBus, 0xA000, 0xBFFF, at + 0x2000 <= s->soundSize ? s->soundRom + at : NULL, NULL);
}

static void mapSamples(void) {
	for (unsigned i = 0; i < 2; i++) {
		uint32_t const at = b->pcmBank[i] * 0x80000u;
		bool const there = at + 0x80000 <= s->samples.lowSize;
		s->samples.bank[i] = there ? s->samples.low + at : NULL;
		s->samples.bankSize[i] = there ? 0x80000 : 0;
	}
}

static void samplesBank(uint8_t low, uint8_t high) {
	pcmNow();
	b->pcmBank[0] = low & 7, b->pcmBank[1] = high & 7;
	mapSamples();
}

static uint8_t soundRead(uint16_t address) {
	return (address & 0xE000) != 0xC000 ? 0xFF : hw.multi ? 0 : rf5c68Read(&b->pcm.rf, address & 0x1FFF);
}

static void soundWrite(uint16_t address, uint8_t data) {
	if ((address & 0xE000) == 0xC000) {
		pcmNow();
		if (hw.multi) {
			multiPcmWrite(&b->pcm.multi, &s->samples, address & 0x1FFF, data);
		} else {
			rf5c68Write(&b->pcm.rf, address & 0x1FFF, data);
		}
	} else if (hw.bankMemory && (address & 0xFFF0) == 0xB0) {
		samplesBank(data, data);
	}
}

static uint8_t soundIn(uint16_t port) {
	unsigned const group = port >> 4 & 15;
	if (group == 8 || (group == 9 && !hw.multi)) {
		int64_t const now = arcZ80Now();
		opnTo(now);
		soundPlan();
		return (uint8_t) ((s32OpnReadStatus(&b->opn[group & 1]) & 3) | (now < b->busy[group & 1] ? 0x80 : 0));
	}
	return (port & 0xFF) == 0xF1 ? b->scratch : 0xFF;
}

static void soundOut(uint16_t port, uint8_t data) {
	unsigned const group = port >> 4 & 15;
	switch (group) {
	case 9:
		if (hw.multi) {
			break;
		}
		// fall through
	case 8: {
		int64_t const now = arcZ80Now();
		opnTo(now);
		s32OpnWrite(&b->opn[group & 1], port & 3, data);
		if (port & 1) {
			b->busy[group & 1] = now + OPN_BUSY;
		}
		opnTo(now);  // (its line may have changed)
		soundPlan();
		break;
	}
	case 10:
		b->soundBank = (uint16_t) ((b->soundBank & ~0x3F) | (data & 0x3F));
		mapSound();
		break;
	case 11:
		if (hw.multi) {
			samplesBank(data, data >> 3);
		} else {
			b->soundBank = (uint16_t) ((b->soundBank & 0x3F) | (data & 4) << 4 | (data & 3) << 7);
			mapSound();
		}
		break;
	case 12:
		if (port & 1) {
			b->soundWaiting &= data;
			soundLine();
		}
		if (port & 4) {
			ask(FROM_SOUND);
		}
		break;
	case 13:
		if (!(port & 8)) {
			b->soundSource[port & 3] = data;
			soundLine();
		}
		break;
	case 15:
		if ((port & 0xFF) == 0xF1) {
			b->scratch = data;
		}
		break;
	default:
		break;
	}
}

static void soundSync(void) {
	arcZ80Run(&b->z80, &s->soundBus, arcCycles(&b->soundClock, arcTicks(&b->clock, arcV60Now())));
}

static void mcuSync(void) {
	s32McuRun(arcCycles(&b->mcuClock, arcTicks(&b->clock, arcV60Now())));
}

// --- The I/O chips and what a game has besides ---

static unsigned ioChip;  // the one that is written to

static int32_t microseconds(void) {
	return (int32_t) (arcTicks(&b->clock, arcV60Now()) * 1000000 / TICK_HERTZ);
}

static void ioPins(unsigned port, uint8_t data) {
	if (port == 7 && !ioChip) {
		b->video.bank = data;
	}
	if (port == (hw.multi ? 7 : 3) && ioChip == hw.multi) {  // (bits 1 and 0 of the first chip's D are the coin counters)
		eepromSet(&b->eeprom, data & 0x20, data & 0x40, data & 0x80, microseconds());
	}
}

static uint8_t ioRead(unsigned chip, unsigned n) {
	s->memory = (*s->io[chip][5] & 0x7F) | (uint32_t) eepromOut(&b->eeprom, microseconds()) << 7;
	const uint32_t* in[8];
	memcpy(in, s->io[chip], sizeof(in));
	in[5] = &s->memory;
	return s5296Read(&b->io[chip], n, in);
}

static void ioWrite(unsigned chip, unsigned n, uint8_t data) {
	bool const ran = b->io[0].count & 4;
	ioChip = chip;
	s5296Write(&b->io[chip], n, data, ioPins);
	b->video.shown[chip] = b->io[chip].count >> 1 & 1;
	bool const runs = b->io[0].count & 4;
	if (runs != ran) {
		soundSync();
		arcZ80Reset(&b->z80);
		b->z80.held = !runs;
	}
}

static void musicTo(uint64_t ticks) {
	int64_t const until = arcCycles(&music.clock, ticks);
	if (until > music.at) {
		s32CdPlay(&music.cd, &musicStream, (unsigned) (until - music.at));
		music.at = until;
	}
}

static uint64_t ticksNow(void) {
	return arcTicks(&b->clock, b->cpu.clock);
}

static uint8_t extraRead(unsigned n) {  // n: a word's number from 0x40 on
	switch (hw.extra) {
	case EXTRA_ANALOG:  // an MSM6253
		if (n >= 8 && n < 12) {
			uint8_t const bit = b->converter & 0x80;
			b->converter = (uint8_t) (b->converter << 1);
			return bit | 0x7F;
		}
		break;
	case EXTRA_TRACKS:  // three µPD4701s
		if (n < 12) {
			unsigned const axis = n >> 1, count = (*s->more[axis] - b->start[axis]) & 0xFFF;
			return (uint8_t) (n & 1 ? count >> 8 : count);
		}
		break;
	case EXTRA_FOUR:
		if (n >= 16 && n < 20) {
			return arcPpiRead(&b->ppi, n & 3, n < 19 ? (uint8_t) *s->more[n & 3] : 0xFF);
		}
		break;
	case EXTRA_CD:
		if (n < 16) {
			musicTo(ticksNow());
			return s32CdRead(&music.cd, n);
		} else if (n < 24) {
			// Port D is what a printer says: bit 0: it hasn't just taken a byte, 1: busy, 2: no paper, 3: no fault, 4: selected. The game waits for one
			// before it plays its disc, so there is one here that is always ready, and nothing is printed. (MAME has none.)
			uint8_t const lines[5] = { 0, 0, 0, arcMameLike ? 0xFF : 0xF9, 0 };
			return s32CdLines(&music.cd, n - 16, lines);
		}
		break;
	default:
		break;
	}
	return 0xFF;
}

static void extraWrite(unsigned n, uint8_t data) {
	switch (hw.extra) {
	case EXTRA_ANALOG:
		if (n >= 8 && n < 12) {
			unsigned const which = n & 3;
			b->converter = (uint8_t) *s->more[which >= 2 && b->analogBank ? which + 4 : which];
		} else if (n == 16 && hw.multi) {
			b->analogBank = data & 1;
		}
		break;
	case EXTRA_TRACKS:
		if (n < 12) {
			for (unsigned i = 0; i < 2; i++) {
				unsigned const axis = (n >> 2) * 2 + i;
				b->start[axis] = *s->more[axis] & 0xFFF;
			}
		}
		break;
	case EXTRA_FOUR:
		if (n >= 16 && n < 20) {
			arcPpiWrite(&b->ppi, n & 3, data);
		}
		break;
	case EXTRA_CD:
		if (n < 16) {
			musicTo(ticksNow());
			s32CdWrite(&music.cd, n, data);
		} else if (n < 24) {
			s32CdLinesWrite(&music.cd, n - 16, data);
		}
		break;
	default:
		break;
	}
}

// The link board: a cabinet with nothing on its line but its own plug, which makes a ring of one. What the board's program leaves
// in the RAM it shares, once a picture. The program itself isn't run: this is what MAME has it do. A cabinet set to be the first
// waits some four seconds for others, sends a count round the ring, and gets it back as it was.
static void linkTick(void) {
	enum { SELF = 1, ALONE = 1, WAIT = 233 };
	static const struct {
		uint16_t number;
		uint8_t role, status, id, count, ready;        // where the RAM has these
		uint8_t waiting;                               // the status without a ring; with one it is 1
		uint16_t from, to, size;                       // the cabinet's own data, and its place among everyone's
	} programs[] = {
		{ 14084, 2, 4, 1, 0, 3, 0, 0x480, 0x80, 0x80 },
		{ 15033, 2, 4, 1, 0, 3, 0, 0x710, 0x10, 0xE0 },
		{ 15612, 1, 0, 2, 3, 4, 5, 0x10, 0xF0, 0xE0 },
	};
	uint8_t* const ram = b->linkRam;
	for (unsigned i = 0; b->linkOn && i < sizeof(programs) / sizeof(programs[0]); i++) {
		if (programs[i].number != hw.link) {
			continue;
		}
		if (b->linkWait < WAIT) {
			if (hw.link == 15033 && ram[0] == 0x56 && ram[1] == 0x37 && ram[2] == 0x30) {  // the game greets it, and it answers
				memset(ram + 3, 0, LINK_SIZE - 3);
				ram[8] = 0x5A, ram[9] = 0x38, ram[10] = 0x30;
			}
			ram[programs[i].status] = programs[i].waiting;
			b->linkWait += ram[programs[i].role] == 1;
			if (b->linkWait < WAIT) {
				return;
			}
			ram[programs[i].status] = 1, ram[programs[i].id] = SELF, ram[programs[i].count] = ALONE;
		}
		if (ram[programs[i].ready]) {
			memcpy(ram + programs[i].to, ram + programs[i].from, programs[i].size);
		}
		ram[programs[i].ready] = 0;
	}
}

// --- Colors ---

static uint16_t toUpper(uint16_t c) {  // red, green and blue as the upper half of their RAM has them, their lowest bits apart
	return (uint16_t) ((c & 0x8000) | (c & 0x0400) << 4 | (c & 0x0020) << 8 | (c & 1) << 12 | (c & 0x7800) >> 3 | (c & 0x03C0) >> 2 | (c & 0x1E) >> 1);
}

static uint16_t fromUpper(uint16_t c) {
	return (uint16_t) ((c & 0x8000) | (c & 0x4000) >> 4 | (c & 0x2000) >> 8 | (c >> 12 & 1) | (c & 0x0F00) << 3 | (c & 0x00F0) << 2 | (c & 0x0F) << 1);
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static void colorWrite(unsigned screen, unsigned n, uint16_t data, uint16_t mask) {
	uint16_t* const colors = b->video.colors[screen];
	bool const upper = n & S32_COLORS;
	n &= S32_COLORS - 1;
	for (unsigned i = 0; i < (b->video.mixer[screen][0x4E / 2] & 0x0880 ? 2u : 1u); i++, n ^= S32_COLORS / 2) {  // (both halves alike for blending)
		uint16_t color = upper ? toUpper(colors[n]) : colors[n];
		put(&color, data, mask);
		colors[n] = upper ? fromUpper(color) : color;
	}
}

// --- The V60's side ---

static uint16_t ramRead(uint32_t address) {
	return b->ram[(address & (hw.multi ? 0x1FFFF : 0xFFFF)) >> 1];
}

static uint16_t dspRead(unsigned n) {  // a signal processor of the first of two boards, by what it does
	if (n == 2) {
		if (b->dsp[0] == 3) {
			b->dsp[0] = 0x8000, b->dsp[1] = 1;
		} else if (b->dsp[0] == 6) {
			b->dsp[0] = (uint16_t) (4 * b->dsp[1]);
		}
	}
	return b->dsp[n];
}

static uint16_t mainRead(uint32_t a, uint16_t mask) {
	switch (a >> 20) {
	case 2:
		if (hw.guard == GUARD_BRIVAL && (a & ~7u) == 0x20BA00 && mask == 0xFFFF && (a & 6) != 2) {
			return 0;
		}
		return ramRead(a);
	case 5:
		return 0xFF00 | s32ControlRead(&b->video, a >> 1 & 7);
	case 6: {
		unsigned const screen = hw.multi && (a & 0x80000);
		if (a & 0x10000) {
			return b->video.mixer[screen][a >> 1 & 0x3F];
		}
		uint16_t const color = b->video.colors[screen][a >> 1 & (S32_COLORS - 1)];
		return a & 0x8000 ? toUpper(color) : color;
	}
	case 7:
		soundSync();
		return (uint16_t) (b->shared[a & (SHARED_SIZE - 1)] | b->shared[(a & (SHARED_SIZE - 1)) + 1] << 8);
	case 8:
		if (hw.sides > 1 && (a & 0xFF000) == 0x10000) {
			return (uint16_t) (both.between[a & 0xFFF] | both.between[(a & 0xFFF) + 1] << 8);
		} else if (hw.sides > 1 && (a & 0xFFFFC) == 0x18000) {
			return b == &boards[1];
		} else if (a < 0x801000) {
			return 0xFF00 | b->linkRam[a >> 1 & (LINK_SIZE - 1)];
		} else if (a == 0x801000) {
			return 0xFFFE | b->linkOn;
		} else if (a == 0x801002) {
			return 0xFFFE | b->linkFlag;
		}
		return 0xFFFF;
	case 10:
		if (hw.mcu && a < 0xA01000) {
			mcuSync();
			return 0xFF00 | s32McuShared[a >> 1 & (S32_MCU_SHARED - 1)];
		}
		return hw.guard == GUARD_DSP && b == boards && a < 0xA00008 ? dspRead(a >> 1 & 3) : 0xFFFF;
	case 12: {
		unsigned const chip = hw.multi && (a & 0x80000), n = a >> 1 & 0x3F;
		return 0xFF00 | (n < 16 ? ioRead(chip, n) : n >= 32 && !chip ? extraRead(n - 32) : 0xFF);
	}
	case 13:
		if (a & 0x80000) {
			both.random = 1664525 * both.random + 1013904223;
			return (uint16_t) (both.random >> 16);
		}
		return 0xFFFF;
	default:
		return 0xFFFF;
	}
}

static void intWrite(unsigned n, uint8_t data) {
	if (n == 7) {
		b->interrupts[7] &= data;
	} else {
		b->interrupts[n] = data;
	}
	if (n == 6 || n == 7) {
		mainLine();
	} else if (n >= 8 && n < 12) {
		timerSet(n >> 1 & 1);
	} else if (n >= 12) {
		soundSync();
		soundAsk(FROM_MAIN, true);
	}
}

static const uint8_t* romAt(uint32_t address) {
	return s->program + (address & 0x1FFFFF);
}

static void mainWrite(uint32_t a, uint16_t data, uint16_t mask) {
	bool const low = mask & 0xFF;
	switch (a >> 20) {
	case 2: {
		uint16_t* const ram = &b->ram[(a & (hw.multi ? 0x1FFFF : 0xFFFF)) >> 1];
		put(ram, data, mask);
		if (hw.guard == GUARD_SONIC && a == 0x20E5C4) {  // what protection chips do with the RAM themselves
			const uint8_t* const order = romAt(0x263A + *ram * 2u);
			b->ram[0xF06E / 2] = *ram ? (uint16_t) (order[-1] | order[-2] << 8) : 7;
			b->ram[0xF0BC / 2] = b->ram[0xF0BE / 2] = 0;
		} else if (hw.guard == GUARD_JLEAGUE && a == 0x20F700) {
			put(&b->ram[0xF708 / 2], *romAt(0x7BBC0 + data * 2u), 0x00FF);
		} else if (hw.guard == GUARD_JLEAGUE && a == 0x20F704) {
			put(&b->ram[0x0016 / 2], data, 0x00FF);
		}
		break;
	}
	case 5:
		if (low) {
			s32ControlWrite(&b->video, a >> 1, (uint8_t) data);
		}
		break;
	case 6: {
		unsigned const screen = hw.multi && (a & 0x80000);
		if (a & 0x10000) {
			put(&b->video.mixer[screen][a >> 1 & 0x3F], data, mask);
		} else {
			colorWrite(screen, a >> 1 & 0x7FFF, data, mask);
		}
		break;
	}
	case 7:
		soundSync();
		if (low) {
			b->shared[a & (SHARED_SIZE - 1)] = (uint8_t) data;
		}
		if (mask & 0xFF00) {
			b->shared[(a & (SHARED_SIZE - 1)) + 1] = (uint8_t) (data >> 8);
		}
		break;
	case 8:
		if (hw.sides > 1 && (a & 0xFF000) == 0x10000) {
			if (low) {
				both.between[a & 0xFFF] = (uint8_t) data;
			}
			if (mask & 0xFF00) {
				both.between[(a & 0xFFF) + 1] = (uint8_t) (data >> 8);
			}
		} else if (!low) {
			break;
		} else if (a < 0x801000) {
			b->linkRam[a >> 1 & (LINK_SIZE - 1)] = (uint8_t) data;
		} else if (a == 0x801000) {
			b->linkOn = data & 1, b->linkWait = 0;
			linkTick();
		} else if (a == 0x801002 && b->linkOn) {
			b->linkFlag = data & 1;
		}
		break;
	case 10:
		if (hw.mcu) {
			if (low && a < 0xA01000) {
				mcuSync();
				s32McuShared[a >> 1 & (S32_MCU_SHARED - 1)] = (uint8_t) data;
			}
		} else if (hw.guard == GUARD_DSP && b == boards && a < 0xA00008) {
			put(&b->dsp[a >> 1 & 3], data, mask);
		} else if (hw.guard == GUARD_DBZVRVS && a < 0xA80000) {
			b->ram[0x80C8 / 2] = b->ram[0x0044 / 2];
		}
		break;
	case 12:
		if (low) {
			unsigned const chip = hw.multi && (a & 0x80000), n = a >> 1 & 0x3F;
			if (n < 16) {
				ioWrite(chip, n, (uint8_t) data);
			} else if (n >= 32 && !chip) {
				extraWrite(n - 32, (uint8_t) data);
			}
		}
		break;
	case 13:
		if (!(a & 0x80000)) {
			if (low) {
				intWrite(a & 14, (uint8_t) data);
			}
			if (mask & 0xFF00) {
				intWrite((a & 14) + 1, (uint8_t) (data >> 8));
			}
		}
		break;
	default:
		break;
	}
}

// What a protection chip does each time the picture ends
static void guardBlank(void) {
	uint8_t* const ram = (uint8_t*) b->ram;
	if (hw.guard == GUARD_DARKEDGE) {
		b->ram[0xF072 / 2] = b->ram[0xF082 / 2] = 0;
		if (ram[0xA12C] && !--ram[0xA12C]) {
			ram[0xA12E] = 1;
		}
	} else if (hw.guard == GUARD_F1LAP) {
		ram[0xF7C6] = 0;
		ram[0xEE81] = ram[0xEE81] == 0xFF ? 0 : ram[0xEE81];
	}
}

// --- Loading ---

static void select_(unsigned n) {
	b = &boards[n], s = &sides[n];
}

static void stateLoaded(void) {
	arcV60Loaded();
	if (hw.extra == EXTRA_CD) {
		s32CdLoaded(&music.cd);
		arcStreamLoaded(&musicStream);
		music.clock = (struct ArcClock) { 44100, TICK_HERTZ, music.clock.rest % TICK_HERTZ };
		music.at = music.at < -1000 || music.at > 1000 ? 0 : music.at;
	}
	for (unsigned n = 0; n < hw.sides; n++) {
		select_(n);
		b->cpu.dead &= 1;
		b->cpu.clock = b->cpu.clock < -100000 || b->cpu.clock > 100000 ? 0 : b->cpu.clock;
		arcZ80Loaded(&b->z80);
		s32OpnLoaded(&b->opn[0]);
		s32OpnLoaded(&b->opn[1]);
		eepromLoaded(&b->eeprom);
		s32VideoLoaded(&b->video);
		arcStreamLoaded(&s->streams[0]);
		arcStreamLoaded(&s->streams[1]);
		b->opnAt = b->opnAt < -100000 || b->opnAt > 100000 ? 0 : b->opnAt;
		b->pcmAt = b->pcmAt < -100000 || b->pcmAt > 100000 ? 0 : b->pcmAt;
		b->clock = (struct ArcClock) { hw.mainHertz, TICK_HERTZ, b->clock.rest % TICK_HERTZ };
		b->soundClock = (struct ArcClock) { hw.z80Hertz, TICK_HERTZ, b->soundClock.rest % TICK_HERTZ };
		b->pcmClock = (struct ArcClock) { hw.pcmHertz, TICK_HERTZ, b->pcmClock.rest % TICK_HERTZ };
		b->mcuClock = (struct ArcClock) { S32_MCU_HERTZ, TICK_HERTZ, b->mcuClock.rest % TICK_HERTZ };
		for (unsigned i = 0; i < 2; i++) {
			b->timers[i] = b->timers[i] < 0 ? 0 : b->timers[i];
		}
		mapSound();
		if (hw.multi) {
			for (unsigned i = 0; i < MULTIPCM_VOICES; i++) {
				b->pcm.multi.slots[i].pitchLfo.scale &= 7, b->pcm.multi.slots[i].amplitudeLfo.scale &= 7;
			}
			b->pcmBank[0] &= 7, b->pcmBank[1] &= 7;
			mapSamples();
		}
		mainLine();
		soundPlan();
	}
}

static void pages(struct ArcV60Bus* to, uint32_t from, uint32_t end, const void* read, void* write, uint32_t size) {
	for (uint32_t a = from; a < end; a += 1 << ARC_V60_PAGE) {
		uint32_t const at = (a - from) % size;
		to->read[a >> ARC_V60_PAGE] = read ? (const uint8_t*) read + at : NULL;
		to->write[a >> ARC_V60_PAGE] = write ? (uint8_t*) write + at : NULL;
	}
}

static struct ArcMemory* memoryOf(unsigned n, const char* tag) {
	char name[32];
	snprintf(name, sizeof(name), "%s%s", n ? "subpcb:" : "", tag);
	return arcMemory(name);
}

static const uint32_t* portOf(unsigned n, const char* tag, const char* end) {
	char name[32];
	snprintf(name, sizeof(name), "%s%s%s", n ? "subpcb:" : "", tag, end);
	return arcPort(name);
}

static bool sideLoad(unsigned n) {
	struct ArcMemory* const program = memoryOf(n, "maincpu");
	const struct ArcMemory* const sound = memoryOf(n, "soundcpu");
	const struct ArcMemory* const tiles = memoryOf(n, "tiles");
	const struct ArcMemory* const sprites = memoryOf(n, "sprites");
	const struct ArcMemory* const samples = memoryOf(n, "sega");
	const struct ArcMemory* const settings = memoryOf(n, "eeprom");
	if (!program || program->size < 0x200000 || !sound || sound->size < 0x10000 || !tiles || !sprites || (hw.multi && !samples)
		|| !s32Tiles(&s->graphics, tiles->data, (uint32_t) tiles->size)) {
		return false;
	}
	s->program = program->data;
	s->soundRom = sound->data, s->soundSize = (uint32_t) sound->size;
	s->graphics.sprites = sprites->data, s->graphics.spriteBanks = (uint32_t) (sprites->size >> 22), s->graphics.multi = hw.multi;
	if (hw.multi) {
		s->samples.low = samples->data, s->samples.lowSize = (uint32_t) samples->size;
	}
	memset(kept[n], 0xFF, KEPT_SIZE);
	if (settings) {
		memcpy(kept[n], settings->data, settings->size < KEPT_SIZE ? settings->size : KEPT_SIZE);
	}

	struct ArcV60Bus* const bus = &s->bus;
	bus->readOther = mainRead, bus->writeOther = mainWrite, bus->vector = vector;
	pages(bus, 0, 0x200000, s->program, NULL, 0x200000);
	pages(bus, 0x200000, 0x300000, b->ram, b->ram, hw.multi ? 0x20000 : 0x10000);
	pages(bus, 0x300000, 0x400000, b->video.ram, b->video.ram, sizeof(b->video.ram));
	pages(bus, 0x400000, 0x500000, b->video.sprites, b->video.sprites, sizeof(b->video.sprites));
	pages(bus, 0xF00000, 0x1000000, s->program, NULL, 0x200000);
	if (hw.guard == GUARD_BRIVAL) {  // the pages with words that something else than the V60 sees or changes
		bus->read[0x20B] = NULL;
	} else if (hw.guard == GUARD_SONIC) {
		bus->write[0x20E] = NULL;
	} else if (hw.guard == GUARD_JLEAGUE) {
		bus->write[0x20F] = NULL;
	}
	struct ArcZ80Bus* const second = &s->soundBus;
	second->readOther = soundRead, second->writeOther = soundWrite, second->in = soundIn, second->out = soundOut, second->event = soundEvent;
	arcZ80Map(second, 0, 0x9FFF, s->soundRom, NULL);
	arcZ80Map(second, 0xE000, 0xFFFF, b->shared, b->shared);

	static const char* const io[8] = { "P1_", "P2_", "PORTC_", "", "SERVICE12_", "SERVICE34_", "", "" };
	static const char* const more[][8] = {
		[EXTRA_NONE] = { "" }, [EXTRA_ANALOG] = { "ANALOG1", "ANALOG2", "ANALOG3", "ANALOG4", "ANALOG5", "ANALOG6", "ANALOG7", "ANALOG8" },
		[EXTRA_TRACKS] = { "TRACKX1", "TRACKY1", "TRACKX2", "TRACKY2", "TRACKX3", "TRACKY3" }, [EXTRA_FOUR] = { "EXTRA1", "EXTRA2", "EXTRA3" },
		[EXTRA_CD] = { "" },
	};
	for (unsigned i = 0; i < 8; i++) {
		for (unsigned chip = 0; chip < 2; chip++) {
			s->io[chip][i] = *io[i] ? portOf(n, io[i], chip ? "B" : "A") : arcPort("");
		}
		const char* const tag = more[hw.extra][i];
		s->more[i] = tag && *tag ? portOf(n, tag, "") : arcPort("");
	}
	return true;
}

static bool load(char* problem, size_t size) {
	static const struct {
		const char* machine;
		uint8_t extra, sides;
		bool multi;
		uint8_t mcu;
	} machines[] = {
		{ "sega_system32", EXTRA_NONE, 1, false, S32_MCU_NONE }, { "sega_system32_analog", EXTRA_ANALOG, 1, false, S32_MCU_NONE }, { "sega_system32_track", EXTRA_TRACKS, 1, false, S32_MCU_NONE },
		{ "sega_system32_4p", EXTRA_FOUR, 1, false, S32_MCU_NONE }, { "sega_system32_dual_direct", EXTRA_ANALOG, 2, false, S32_MCU_NONE },
		{ "sega_system32_dual_direct_upd7725", EXTRA_ANALOG, 2, false, S32_MCU_NONE },
		{ "sega_system32_ga2", EXTRA_FOUR, 1, false, S32_MCU_GA2 }, { "sega_system32_arf", EXTRA_FOUR, 1, false, S32_MCU_ARF },
		{ "sega_system32_cd", EXTRA_CD, 1, false, S32_MCU_NONE },
		{ "sega_multi32", EXTRA_NONE, 1, true, S32_MCU_NONE }, { "sega_multi32_analog", EXTRA_ANALOG, 1, true, S32_MCU_NONE }, { "sega_multi32_6p", EXTRA_FOUR, 1, true, S32_MCU_NONE },
	};
	static const struct {
		const char* init;
		uint8_t guard;
		uint16_t link;
	} kinds[] = {
		{ "sonic", GUARD_SONIC, 0 }, { "brival", GUARD_BRIVAL, 0 }, { "darkedge", GUARD_DARKEDGE, 0 }, { "dbzvrvs", GUARD_DBZVRVS, 0 },
		{ "f1lap", GUARD_F1LAP, 15612 }, { "f1lapt", GUARD_NONE, 15612 }, { "jleague", GUARD_JLEAGUE, 0 }, { "arescue", GUARD_DSP, 0 },
		{ "radr", GUARD_NONE, 14084 }, { "orunners", GUARD_NONE, 15033 }, { "scross", GUARD_NONE, 15033 },
	};
	const struct ArcSet* const set = arcGame.set;
	memset(&hw, 0, sizeof(hw));
	memset(sides, 0, sizeof(sides));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(set->machine, machines[i].machine)) {
			hw.extra = (enum Extra) machines[i].extra, hw.sides = machines[i].sides, hw.multi = machines[i].multi;
			hw.mcu = (enum S32McuKey) machines[i].mcu;
		}
	}
	if (!hw.sides) {
		snprintf(problem, size, "arqCADE can't run this set yet (%s, %s)", set->machine, set->init);
		return false;
	}
	for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
		if (!strcmp(set->init, kinds[i].init)) {
			hw.guard = (enum Guard) kinds[i].guard, hw.link = kinds[i].link;
		}
	}
	hw.screens = hw.multi ? 2 : 1;
	hw.bankMemory = !strcmp(set->init, "scross");
	hw.upsideDown = !hw.multi && !strcmp(set->init, "holo");
	hw.mainHertz = hw.multi ? 20000000 : 16107950, hw.z80Hertz = hw.multi ? 8000000 : 8053975;
	hw.pcmHertz = hw.multi ? MULTIPCM_HERTZ : PCM_HERTZ, hw.pcmDivider = hw.multi ? MULTIPCM_DIVIDER : RF5C68_DIVIDER;
	for (unsigned n = 0; n < hw.sides; n++) {
		select_(n);
		if (!sideLoad(n)) {
			snprintf(problem, size, "arqCADE has no board for this set");
			return false;
		}
	}
	if (!strcmp(set->init, "jpark")) {
		// Its cabinet moves, by a board of its own that the game waits for and that isn't here: two words of the program are
		// changed for it not to, as MAME has them.
		static const uint8_t past[4] = { 0x70, 0xCD, 0xCD, 0xD8 };
		memcpy(arcMemory("maincpu")->data + 0xC15A8, past, sizeof(past));
	}
	if (hw.multi) {
		multiPcmInit(MULTIPCM_HERTZ);
	}
	if (hw.mcu) {
		struct ArcMemory* const program = memoryOf(0, "mcu");
		if (!program || !s32McuLoad(program->data, (uint32_t) program->size, hw.mcu)) {
			snprintf(problem, size, "arqCADE has no board for this set");
			return false;
		}
	}

	arcOutput.width = S32_WIDTH, arcOutput.height = S32_HEIGHT;
	arcOutput.screens = (int) (hw.sides * hw.screens);
	arcOutput.frameRate = (double) TICK_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) hw.z80Hertz / OPN_STEP;
	arcOutput.aspect = 4.0 / 3.0;  // (mode() has these for two)
	arcWork = (struct ArcWork) { (uint8_t*) boards[0].ram, hw.multi ? 0x20000 : 0x10000, 0x200000 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) boards[0].ram, sizeof(boards[0].ram), 0x200000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) boards[0].video.ram, sizeof(boards[0].video.ram), 0x300000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) boards[0].video.sprites, sizeof(boards[0].video.sprites), 0x400000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) boards[0].video.colors[0], sizeof(boards[0].video.colors[0]), 0x600000 };
	arcKept = (struct ArcKept) { kept[0], hw.sides * KEPT_SIZE };
	for (unsigned n = 0; n < hw.sides; n++) {
		arcStatePart(&boards[n], offsetof(struct Board, video) + s32VideoSize(hw.screens), NULL);
		arcStreamPart(&sides[n].streams[0]);
		arcStreamPart(&sides[n].streams[1]);
	}
	arcStatePart(&both, sizeof(both), NULL);
	if (hw.extra == EXTRA_CD) {
		if (!*arcGame.disc || !s32CdOpen(arcGame.disc)) {
			snprintf(problem, size, "the game's disc couldn't be read");
			return false;
		}
		arcStatePart(&music, sizeof(music), NULL);
		arcStreamPart(&musicStream);
	}
	arcStatePart(NULL, 0, stateLoaded);
	return true;
}

static void unload(void) {
	s32CdClose();
	free(sides[0].graphics.tiles);
	free(sides[1].graphics.tiles);
	memset(sides, 0, sizeof(sides));
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	memset(&both, 0, sizeof(both));
	both.random = 0x9D14ABD7;
	if (!strcmp(arcGame.set->init, "f1en")) {
		memset(both.between, 0xFF, BETWEEN_SIZE / 2);
	}
	for (unsigned n = 0; n < hw.sides; n++) {
		select_(n);
		memset(b, 0, offsetof(struct Board, video));
		s32VideoPower(&b->video, hw.screens);
		memset(b->interrupts, 0xFF, sizeof(b->interrupts));
		arcPpiReset(&b->ppi);
		memcpy(b->eeprom.data, kept[n], KEPT_SIZE);
		eepromPower(&b->eeprom, true);
		arcClockSet(&b->clock, (uint64_t) hw.mainHertz * arcCpuPercent / 100, TICK_HERTZ);
		arcClockSet(&b->soundClock, hw.z80Hertz, TICK_HERTZ);
		arcClockSet(&b->pcmClock, hw.pcmHertz, TICK_HERTZ);
		arcClockSet(&b->mcuClock, S32_MCU_HERTZ, TICK_HERTZ);
		b->timers[0] = b->timers[1] = NEVER;
		s32OpnPower(&b->opn[0]);
		s32OpnPower(&b->opn[1]);
		if (hw.multi) {
			multiPcmPower(&b->pcm.multi);
			mapSamples();
		} else {
			rf5c68Power(&b->pcm.rf);
		}
		// (A channel's most is 8192 here, and a sixth of the whole on the chip.)
		arcStreamSet(&s->streams[0], arcOutput.soundRate, arcOutput.soundRate, (hw.multi ? 0.15 : 0.30) * 2 / 3);
		arcStreamSet(&s->streams[1], (double) hw.pcmHertz / hw.pcmDivider, arcOutput.soundRate, hw.multi ? 0.35 : 0.40);
		mapSound();
		arcZ80Power(&b->z80);
		b->z80.event = INT64_MAX;
		b->z80.held = 1;  // until the I/O chip lets it go
		arcV60Power(&b->cpu, hw.multi);
	}
	if (hw.mcu) {
		s32McuPower();
	}
	if (hw.extra == EXTRA_CD) {
		memset(&music, 0, sizeof(music));
		s32CdPower(&music.cd);
		arcClockSet(&music.clock, 44100, TICK_HERTZ);
		arcStreamSet(&musicStream, 44100, arcOutput.soundRate, 1);
	}
}

// Runs the board to a time, stopping where a timer asks
static void runTo(uint64_t until) {
	for (;;) {
		int64_t const next = b->timers[0] < b->timers[1] ? b->timers[0] : b->timers[1];
		uint64_t const stop = next < (int64_t) until ? (uint64_t) next : until;
		int64_t const cycles = arcCycles(&b->clock, stop);
		arcV60Run(&b->cpu, &s->bus, cycles);
		if (b->cpu.clock < cycles) {
			continue;  // it set a timer
		}
		for (unsigned i = 0; i < 2; i++) {
			if (b->timers[i] <= (int64_t) stop) {
				b->timers[i] = NEVER;
				ask(i ? TIMER1 : TIMER0);
			}
		}
		if (stop == until) {
			break;
		}
	}
	arcZ80Run(&b->z80, &s->soundBus, arcCycles(&b->soundClock, until));
	if (hw.mcu) {
		s32McuRun(arcCycles(&b->mcuClock, until));
	}
}

// Which of the screens are in the picture, from the first on the left
static void shown(unsigned* first, unsigned* end) {
	unsigned const all = hw.sides * hw.screens;
	bool const one = arcMameLike || arcScreens != ARC_SCREENS_ALL;  // (MAME's script looks at the first screen)
	*first = all > 1 && !arcMameLike && arcScreens == ARC_SCREENS_SECOND;
	*end = one ? *first + 1 : all;
}

static void draw(void) {
	unsigned first, end;
	shown(&first, &end);
	unsigned width = 0;
	for (unsigned n = first; n < end; n++) {
		width += s32Width(&boards[n / hw.screens].video);
	}
	arcOutput.width = (int) width;
	if (arcPictureSkipped) {
		return;
	}
	uint32_t* to = arcPicture;
	for (unsigned n = 0; n < hw.sides; n++) {
		unsigned const from = n * hw.screens, low = first > from ? first - from : 0, high = end < from + hw.screens ? end - from : hw.screens;
		if (end > from && low < high) {
			s32Draw(&boards[n].video, &sides[n].graphics, low, high, to, width);
			to += (high - low) * s32Width(&boards[n].video);
		}
	}
	if (hw.upsideDown && !arcMameLike) {
		static uint32_t line[S32_WIDTH];
		for (unsigned y = 0; y < S32_HEIGHT / 2; y++) {
			uint32_t* const upper = arcPicture + y * width;
			uint32_t* const lower = arcPicture + (S32_HEIGHT - 1 - y) * width;
			memcpy(line, upper, width * sizeof(*line));
			memcpy(upper, lower, width * sizeof(*line));
			memcpy(lower, line, width * sizeof(*line));
		}
	}
}

// From one blank's end to the next
static void frame(void) {
	for (unsigned n = 0; n < hw.sides; n++) {
		boards[n].clock.hertz = (uint64_t) hw.mainHertz * arcCpuPercent / 100;
		memcpy(boards[n].eeprom.data, kept[n], KEPT_SIZE);  // (a frontend may have put a save there)
	}
	for (unsigned line = 0; line < LINES; line++) {
		uint64_t const start = (uint64_t) line * TICKS_LINE;
		for (unsigned n = 0; n < hw.sides; n++) {
			select_(n);
			if (!line && both.started) {
				ask(VBLANK_END);
				runTo(TICKS_SPRITES);
				s32Sprites(&b->video, &s->graphics);
			} else if (line == LINE_BLANK) {
				ask(VBLANK_START);
				guardBlank();
				linkTick();
			}
		}
		if (line == LINE_BLANK) {
			draw();
		}
		for (unsigned n = 0; n < hw.sides; n++) {
			select_(n);
			runTo(start + TICKS_LINE);
		}
	}
	both.started = 1;
#ifdef ARC_PROBE
	for (unsigned n = 0; n < hw.sides; n++) {
		struct V60 const* const p = &boards[n].cpu.cpu;
		fprintf(stderr, "%u pc %08X psw %08X sp %08X dead %u ints %02X %02X shown %u %u z80 pc %04X held %u width %u\n", n, p->reg[32], p->reg[33], p->reg[31], boards[n].cpu.dead,
			boards[n].interrupts[6], boards[n].interrupts[7], boards[n].video.shown[0], boards[n].video.shown[1], boards[n].z80.cpu.pc, boards[n].z80.held, s32Width(&boards[n].video));
		uint8_t const* const l = boards[n].linkRam;
		fprintf(stderr, "  link on %u flag %u ram %02X %02X %02X %02X %02X %02X %02X %02X  %02X %02X %02X %02X  r0-5 %08X %08X %08X %08X %08X %08X\n", boards[n].linkOn, boards[n].linkFlag, l[0], l[1], l[2], l[3], l[4], l[5], l[6], l[7],
			l[8], l[9], l[10], l[11], p->reg[0], p->reg[1], p->reg[2], p->reg[3], p->reg[4], p->reg[5]);
	}
#endif

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned count = 0;
	for (unsigned n = 0; n < hw.sides; n++) {
		select_(n);
		opnTo(arcCycles(&b->soundClock, TICKS_FRAME));
		pcmTo(arcCycles(&b->pcmClock, TICKS_FRAME));
		if (!n) {
			count = s->streams[0].count - 1;
			memset(sums, 0, 2 * count * sizeof(sums[0]));
		}
		arcStreamMix(&s->streams[0], sums, count);
		arcStreamMix(&s->streams[1], sums, count);
		int64_t const past = arcClockFrame(&b->soundClock, TICKS_FRAME);
		arcZ80Frame(&b->z80, past);
		b->opnAt -= past;
		for (unsigned i = 0; i < 2; i++) {
			b->busy[i] = b->busy[i] > past ? b->busy[i] - past : 0;
			b->timers[i] = b->timers[i] == NEVER ? NEVER : b->timers[i] - TICKS_FRAME;
		}
		b->pcmAt -= arcClockFrame(&b->pcmClock, TICKS_FRAME);
		b->cpu.clock -= arcClockFrame(&b->clock, TICKS_FRAME);
		soundPlan();
		eepromFrame(&b->eeprom, 1000000 / 60);
		memcpy(kept[n], b->eeprom.data, KEPT_SIZE);
	}
	if (hw.extra == EXTRA_CD) {
		musicTo(TICKS_FRAME);
		arcStreamMix(&musicStream, sums, count);
		music.at -= arcClockFrame(&music.clock, TICKS_FRAME);
	}
	if (hw.mcu) {
		s32McuFrame(arcClockFrame(&b->mcuClock, TICKS_FRAME));
	}
	if (hw.multi) {  // (the board has its chips' left on the right)
		for (unsigned i = 0; i < count; i++) {
			int32_t const left = sums[2 * i];
			sums[2 * i] = sums[2 * i + 1], sums[2 * i + 1] = left;
		}
	}
	arcSoundFinish(sums, count);
}

static void mode(void) {
	unsigned first, end;
	shown(&first, &end);
	arcOutput.aspect = (end - first) * 4.0 / 3.0;
}

const struct ArcBoard s32Board = { "System 32", load, unload, power, frame, mode };

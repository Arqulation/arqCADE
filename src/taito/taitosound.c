/* Copyright (c) Philip Bennett, David Graves, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/taitosnd.cpp and taito/taito_f2.cpp (BSD-3-Clause). */

#include "taitosound.h"
#include "../msm5205.h"
#include "../ym2203.h"

#include "msm6295.h"
#include "opm.h"

#include <math.h>
#include <string.h>

#define OPM_NAME(x) taitoOpm##x
#include "opm.inc"

enum { BANK = 0x4000, OKI_BANK = 0x20000, PLAIN_RATE = 48000 };
struct Samples {
	const uint8_t* rom;
	uint32_t size;
	const uint8_t* bank;  // the lower half, where a board can change it, or NULL
};
static inline uint8_t okiByte(const struct Samples* m, uint32_t at) {
	if (m->bank) {
		return at < OKI_BANK ? m->bank[at] : m->rom[4 * OKI_BANK + (at - OKI_BANK)];
	}
	return at < m->size ? m->rom[at] : 0;
}
#define MSM6295_NAME(x) taitoOki##x
#define MSM6295_BUS const struct Samples
#define MSM6295_ROM(m, s, a) okiByte((m), (a))
#include "msm6295.inc"

// The chip between the two processors: what each has for the other is two pairs of halves of bytes
enum { FIRST_FULL = 1, SECOND_FULL = 2, FULL_BACK = 4 };
enum { STATUS = 4, NMI_OFF = 5, NMI_ON = 6 };
static struct {
	struct ArcZ80 z80;
	struct ArcClock clock;
	struct Ym2610 opnb;
	struct Ym2203 opn;
	struct Msm6295 oki;
	int64_t fmRest;              // what the last frames left over of its clock, in parts of the Z80's
	int64_t okiAt, okiRest;      // how far it has run, in the Z80's clocks, and what is over, in parts of its own
	uint8_t ram[0x2000];
	uint8_t toSound[4], toMain[4];
	uint8_t mainAt, soundAt;     // the register each is at
	uint8_t status, nmiOn, nmi;
	uint8_t bank, okiBank;
	uint8_t latch, half;
	uint8_t volume;              // the FM chip's, in percent
	uint8_t levels[4];           // the left half's on the right side and the left, and the right half's
	uint8_t spare[2];
} side;
// What only the boards with these chips have
enum { SPEECH_HERTZ = 8000, LOOP_HERTZ = 4 * SPEECH_HERTZ, OPM_CLOCKS = 64 };
static struct {
	struct Opm chip;
	int64_t at;                  // how far it has run, in its clocks, which are the Z80's
} opm;
static struct Ym2203 second;     // the pair's other
struct Voice {
	struct Msm5205 chip;
	uint32_t at, end;            // the next byte of its samples, and the one to stop at
	uint8_t byte, half;          // the one it is in; 1 when its upper half is out
	uint8_t held;                // in reset
	uint8_t level;               // how loud, of 256 steps
	uint8_t regs[8];
};
static struct {
	struct Voice voice[2];
	int64_t next;                // the Z80's clock at the next half byte
	uint8_t level[2];            // how loud each side is
	uint8_t turn;                // which of the output's samples it is of the four that a half byte is heard for
	uint8_t odd;                 // the CTC's output, halved
	uint8_t mode, counting;      // the CTC's first channel's, and whether it counts
	uint16_t constant;
	int64_t zero;                // when it next gets to 0
	int32_t now[2];              // where each chip's output is
} speech;
// The second Z80 and what only its board has
static struct {
	struct ArcZ80 z80;           // (as fast as the other)
	int64_t rest[2][2];          // each YM2203's levels after its capacitors
	struct Msm5205 chip;
	uint8_t pan[5];              // the FM's of each, the PSGs', and the MSM5205's
	uint8_t volume[8];           // each PSG's channels', and the FM's of each, in percent
	uint8_t command, nmiOn, data;
	uint8_t spare[4];
} mixed;
static struct ArcZ80Bus mixedBus;
static uint32_t loudness[256];   // a TC0060DCA's, in 1/65536
static struct TaitoSoundRom rom;
static struct Samples samples;
static struct ArcZ80Bus bus;
static struct ArcStream fm, psg, oki, fm2, psg2;  // (oki: an MSM5205's too)
static uint64_t base;
static uint32_t okiFrameRest;  // the pairs of a frame where no chip's rate is the output's

// --- The chips, by the Z80's clock ---

static int64_t fmClock(int64_t z80) {
	return (z80 * (int64_t) rom.fmHertz + side.fmRest) / rom.z80Hertz;
}

// The frame ends for it too.
static int64_t fmPassed(int64_t z80) {
	int64_t const sum = z80 * (int64_t) rom.fmHertz + side.fmRest;
	side.fmRest = sum % rom.z80Hertz;
	return sum / rom.z80Hertz;
}

static void quieter(struct ArcStream* s, uint32_t from) {
	for (uint32_t i = from; i < s->count; i++) {
		s->left[i] = s->left[i] * side.volume / 100, s->right[i] = s->right[i] * side.volume / 100;
	}
}

// (What the levels take away is a lot on some boards, whose amplifiers give it back: rom.fmGain is in here.)
static uint8_t levelOf(uint8_t data) {
	return rom.levels == TAITO_LEVELS_ALL ? (uint8_t) ((data & 31) * 255 / 31) : data;
}

static void levelled(struct ArcStream* s, uint32_t from) {
	int64_t const gain = (int64_t) (rom.fmGain * 65536 / 255 + 0.5);
	for (uint32_t i = from; i < s->count; i++) {
		int32_t const left = s->left[i], right = s->right[i];
		int64_t const onRight = (int64_t) left * side.levels[0] + (int64_t) right * side.levels[2];
		int64_t const onLeft = (int64_t) left * side.levels[1] + (int64_t) right * side.levels[3];
		if (rom.cabinet) {
			s->left[i] = s->right[i] = (int32_t) ((onLeft + onRight) / 2 * gain >> 16);
		} else {
			s->left[i] = (int32_t) (onLeft * gain >> 16), s->right[i] = (int32_t) (onRight * gain >> 16);
		}
	}
}

// Whose places in the Z80's memory the board has
static enum TaitoSounds places(void) {
	return rom.like2610 ? TAITO_2610 : rom.kind;
}

static bool isOpn(void) {
	return rom.kind == TAITO_2203 || rom.kind == TAITO_2203_HIGH || rom.kind == TAITO_2203_SWITCHES || rom.kind == TAITO_2203_PAIR || rom.kind == TAITO_2203_MIXED;
}

static bool isPair(void) {
	return rom.kind == TAITO_2203_PAIR || rom.kind == TAITO_2203_MIXED;
}

static void opmTo(int64_t clock) {
	static int16_t out[2 * 1024];
	while (opm.at < clock) {
		int64_t const some = clock - opm.at < OPM_CLOCKS * 1000 ? clock - opm.at : OPM_CLOCKS * 1000;
		unsigned const n = taitoOpmRun(&opm.chip, (uint32_t) some, out);
		for (unsigned i = 0; i < n; i++) {
			int32_t const both = out[2 * i] + out[2 * i + 1];
			if (rom.like2610) {
				arcStreamAdd(&fm, out[2 * i], out[2 * i + 1]);
			} else if (rom.loop) {
				arcStreamAdd(&fm, (int32_t) (((int64_t) out[2 * i] * loudness[speech.level[0]]) >> 16),
					(int32_t) (((int64_t) out[2 * i + 1] * loudness[speech.level[1]]) >> 16));
			} else if (rom.speakers == 2) {
				arcStreamAdd(&fm, (int32_t) (((int64_t) both * loudness[speech.level[0]]) >> 16), (int32_t) (((int64_t) both * loudness[speech.level[1]]) >> 16));
			} else {
				arcStreamAdd(&fm, both, both);  // (one speaker)
			}
		}
		opm.at += some;
	}
}

static void mixedTo(unsigned n, struct Ym2203* y, int64_t z80, struct ArcStream* itsFm, struct ArcStream* itsPsg) {
	uint8_t percent[4][2];
	for (unsigned v = 0; v < 4; v++) {
		uint32_t const pan = mixed.pan[v == 3 ? n : 2 + n], volume = mixed.volume[v == 3 ? 6 + n : 3 * n + v];
		percent[v][0] = (uint8_t) (pan * volume >> 8), percent[v][1] = (uint8_t) ((255 - pan) * volume >> 8);
	}
	ym2203ToLevels(y, fmClock(z80), itsFm, itsPsg, (const uint8_t (*)[2]) percent, mixed.rest[n]);
}

static void fmTo(int64_t z80) {
	uint32_t const fmFrom = fm.count, psgFrom = psg.count;
	if (rom.kind == TAITO_2203_MIXED) {
		mixedTo(0, &side.opn, z80, &fm, &psg);
		mixedTo(1, &second, z80, &fm2, &psg2);
	} else if (rom.kind == TAITO_2610) {
		ym2610To(&side.opnb, &rom.samples, fmClock(z80), &fm, &psg);
	} else if (isOpn()) {
		ym2203To(&side.opn, fmClock(z80), &fm, &psg);
		if (rom.kind == TAITO_2203_PAIR) {
			ym2203To(&second, fmClock(z80), &fm2, &psg2);
		}
	} else if (rom.kind == TAITO_2151) {
		opmTo(z80);
	}
	if (side.volume != 100) {
		quieter(&fm, fmFrom), quieter(&psg, psgFrom);
	}
	if (rom.levels) {
		levelled(&fm, fmFrom);
	}
	for (uint32_t i = psgFrom; rom.levels == TAITO_LEVELS_ALL && i < psg.count; i++) {
		psg.right[i] = psg.right[i] * (side.levels[0] + side.levels[2]) / 510;
		psg.left[i] = psg.left[i] * (side.levels[1] + side.levels[3]) / 510;
	}
}

static void okiTo(int64_t z80) {
	static int32_t out[256];
	if (!rom.oki || z80 <= side.okiAt) {
		return;
	}
	int64_t const each = (int64_t) taitoOkiDivider(&side.oki) * rom.z80Hertz;  // a sample, in parts of its clock
	side.okiRest += (z80 - side.okiAt) * rom.okiHertz;
	side.okiAt = z80;
	while (side.okiRest >= each) {
		int64_t const due = side.okiRest / each;
		unsigned const n = due < 256 ? (unsigned) due : 256;
		if (!taitoOkiRun(&samples, &side.oki, out, n)) {
			memset(out, 0, n * sizeof(out[0]));
		}
		for (unsigned i = 0; i < n; i++) {
			arcStreamAdd(&oki, out[i], out[i]);
		}
		side.okiRest -= n * each;
	}
}

// --- The MSM5205s: each takes half a byte 8,000 times a second, the upper half first ---

static uint8_t speechByte(uint32_t at) {
	return at < rom.speechSize ? rom.speech[at] : 0xFF;
}

static int32_t speechNext(unsigned n) {
	struct Voice* const v = &speech.voice[n];
	v->half ^= 1;
	if (v->half) {
		v->byte = speechByte(v->at);
		v->at = (v->at + 1) & (rom.speakers == 2 ? 0x7FFFF : rom.speechSize > 0x10000 ? 0x1FFFF : 0xFFFF);
	} else if (rom.speakers == 2 && v->at == v->end) {
		v->held = 1;
	}
	if (v->held) {
		msm5205Reset(&v->chip);
		return 0;
	}
	return msm5205Next(&v->chip, v->half ? v->byte >> 4 : v->byte & 15);
}

// The board whose second one plays a loop of 4 KB, for an engine, as fast as a Z80 CTC says
static int32_t loopNext(unsigned n) {
	struct Voice* const v = &speech.voice[n];
	if (v->held) {
		return 0;
	}
	v->half ^= 1;
	if (v->half) {
		v->byte = n == 0 ? speechByte(v->at) : v->at < rom.loopSize ? rom.loop[v->at] : 0xFF;
		v->at = (v->at + 1) & 0xFFFF;
	} else if (n == 1 && v->at == 0x1000) {
		v->at = 0;
		msm5205Reset(&v->chip);
		return 0;
	}
	return msm5205Next(&v->chip, v->half ? v->byte >> 4 : v->byte & 15);
}

enum { CTC_CONTROL = 1, CTC_RESET = 2, CTC_CONSTANT = 4, CTC_SLOW = 0x20, CTC_COUNTER = 0x40 };
static uint32_t ctcStep(void) {
	return speech.mode & CTC_SLOW ? 256 : 16;
}

static void loopTo(int64_t z80) {
	for (; speech.next <= z80; speech.next += rom.z80Hertz / LOOP_HERTZ) {
		if (!(speech.turn++ & 3)) {
			speech.now[0] = loopNext(0);
		}
		while (speech.counting && speech.zero <= speech.next) {
			speech.zero += (int64_t) ctcStep() * speech.constant;
			speech.odd ^= 1;
			if (speech.odd) {
				speech.now[1] = loopNext(1);
			}
		}
		int64_t const both = (int64_t) speech.now[0] * loudness[speech.voice[0].level] + (int64_t) speech.now[1] * loudness[speech.voice[1].level];
		arcStreamAdd(&oki, (int32_t) (both >> 16), (int32_t) (both >> 16));
	}
}

static void ctcWrite(uint16_t port, uint8_t data) {
	if (port & 0xFF) {
		return;
	}
	loopTo(arcZ80Now());
	if (speech.mode & CTC_CONSTANT) {
		speech.constant = data ? data : 256;
		speech.mode &= (uint8_t) ~(CTC_CONSTANT | CTC_RESET);
		speech.counting = !(speech.mode & CTC_COUNTER);  // (nothing is on its input)
		speech.zero = arcZ80Now() + (int64_t) ctcStep() * speech.constant;
	} else if (data & CTC_CONTROL) {
		speech.counting = data & (CTC_RESET | CTC_COUNTER) ? 0 : speech.counting;
		speech.mode = data;
	}
}

static uint8_t ctcRead(uint16_t port) {
	int64_t const left = speech.zero - arcZ80Now();
	return port & 0xFF ? 0xFF : speech.counting && left > 0 ? (uint8_t) ((left - 1) / ctcStep() + 1) : (uint8_t) speech.constant;
}

// 0xB000: the first one, 0xC000: the second; in each, where to start, start, and stop
static void loopWrite(uint16_t at, uint8_t data) {
	struct Voice* const v = &speech.voice[at >= 0xC000];
	loopTo(arcZ80Now());
	switch (at >> 8 & 0x0E) {
	case 0:
		v->at = (uint32_t) data << 8;
		break;
	case 4:
		if (v->held) {
			msm5205Reset(&v->chip);
		}
		v->held = 0;
		break;
	case 8:
		v->held = 1, v->half = 0;
		speech.now[at >= 0xC000] = 0;
		break;
	default:
		break;
	}
}

static void loopLevel(unsigned n, uint8_t data) {
	loopTo(arcZ80Now());
	opmTo(arcZ80Now());
	if (n < 2) {
		speech.voice[n].level = data;
	} else {
		speech.level[n - 2] = data;
	}
}

static void speechTo(int64_t z80) {
	if (rom.loop) {
		loopTo(z80);
		return;
	} else if (!rom.speakers) {
		return;
	}
	for (; speech.next <= z80; speech.next += rom.z80Hertz / SPEECH_HERTZ) {
		if (rom.speakers == 1) {
			int32_t const level = speechNext(0) * speech.voice[0].level / 255;
			arcStreamAdd(&oki, level, level);
		} else {
			int64_t const both = (int64_t) speechNext(0) * loudness[speech.voice[0].level] + (int64_t) speechNext(1) * loudness[speech.voice[1].level];
			arcStreamAdd(&oki, (int32_t) (both * loudness[speech.level[0]] >> 32), (int32_t) (both * loudness[speech.level[1]] >> 32));
		}
	}
}

// One of them: a page to start at, start, and stop
static void speechWrite(unsigned what, uint8_t data) {
	speechTo(arcZ80Now());
	if (what == 0) {
		speech.voice[0].at = (speech.voice[0].at & 0xFF) | (uint32_t) data << 8;
	} else if (what == 1) {
		speech.voice[0].held = speech.voice[0].half = 0;
	} else {
		speech.voice[0].held = 1;
		speech.voice[0].at &= 0xFF00;
	}
}

// The YM2203's board: where to start in two parts, start, and stop
static void speechPart(unsigned what, uint8_t data) {
	struct Voice* const v = &speech.voice[0];
	speechTo(arcZ80Now());
	if (what == 0) {
		v->at = (v->at & 0xFFFF) | (data & 1u) << 16;
	} else if (what == 1) {
		v->at = (v->at & 0x100FF) | (uint32_t) data << 8;
	} else {
		v->held = what == 3;
		v->at &= v->held ? 0x1FF00 : 0x1FFFF;
	}
}

// Two: where each starts and stops in 16s of bytes, a write that starts it, and its level
static void speechSet(unsigned n, unsigned reg, uint8_t data) {
	struct Voice* const v = &speech.voice[n];
	speechTo(arcZ80Now());
	v->regs[reg] = data;
	if (reg == 4) {
		v->at = (uint32_t) (v->regs[1] << 8 | v->regs[0]) << 4, v->end = (uint32_t) (v->regs[3] << 8 | v->regs[2]) << 4;
		v->held = 0;
		v->level = v->regs[5];
	}
}

static void speechLevel(unsigned n, uint8_t data) {
	speechTo(arcZ80Now());
	opmTo(arcZ80Now());
	speech.level[n] = data;
}

// What the FM chip's timers ask for, and when they next may
static void fmPins(void) {
	if (rom.kind == TAITO_OKI || rom.kind == TAITO_2203_PAIR) {  // (the pair's timers aren't wired)
		return;
	}
	if (rom.kind == TAITO_2151) {
		side.z80.irq = (uint8_t) taitoOpmIrq(&opm.chip, 0);  // (it has just been run)
		uint32_t const ahead = side.z80.irq ? UINT32_MAX : taitoOpmNextIrq(&opm.chip);
		side.z80.event = ahead == UINT32_MAX ? INT64_MAX : opm.at + ahead;
		return;
	}
	bool const opnb = rom.kind == TAITO_2610;
	int64_t const next = opnb ? ym2610Next(&side.opnb) : ym2203Next(&side.opn);
	side.z80.irq = opnb ? ym2610Irq(&side.opnb) : ym2203Irq(&side.opn);
	side.z80.event = next == INT64_MAX ? next : (next * rom.z80Hertz - side.fmRest + rom.fmHertz - 1) / rom.fmHertz;
}

// How loud a step of the board's sixteen is: 32 dB from the lowest to the highest
static uint8_t mixedStep(unsigned step) {
	return (uint8_t) (100 / pow(10, (32 - step * (32.0 / 15)) / 20));
}

// A YM2203's port A has its PSG's first channel and its FM, port B the PSG's others
static void mixedVolume(unsigned n, bool b, uint8_t data) {
	mixed.volume[3 * n + b] = mixedStep(data >> 4);
	mixed.volume[b ? 3 * n + 2 : 6 + n] = mixedStep(data & 15);
}

static uint8_t mixedIn(uint16_t port) {
	return port & 0xFF ? 0 : mixed.command;
}

static void mixedOut(uint16_t port, uint8_t data) {
	if ((port & 0xFF) < 2) {
		mixed.nmiOn = port & 1;
	} else if ((port & 0xFF) == 2) {
		mixed.data = data;
	}
}

static uint8_t mixedRead(uint16_t at) {
	(void) at;
	return 0;
}

static void mixedWrite(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

// The MSM5205 takes what it was last given and asks for more.
static void mixedEvent(int64_t now) {
	(void) now;
	int32_t level = 0;
	if (mixed.data & 0x20) {
		level = msm5205Next(&mixed.chip, mixed.data & 15);
	} else {
		msm5205Reset(&mixed.chip);
	}
	arcStreamAdd(&oki, level * mixedStep(mixed.pan[4] & 15) / 100, level * mixedStep(mixed.pan[4] >> 4) / 100);
	mixed.z80.nmi |= mixed.nmiOn;
	mixed.z80.event += rom.z80Hertz / SPEECH_HERTZ;
}

static void event(int64_t now) {
	fmTo(now);
	fmPins();
	side.z80.event = side.z80.event <= now ? now + 1 : side.z80.event;
}

static void bankSet(void) {
	uint32_t const at = side.bank % (rom.programSize / BANK) * BANK;
	arcZ80Map(&bus, 0x4000, 0x7FFF, rom.program + at, NULL);
}

static uint8_t fmRead(unsigned port) {
	int64_t const now = arcZ80Now();
	if (rom.kind == TAITO_2151) {
		return port ? taitoOpmStatus(&opm.chip, (uint32_t) (now > opm.at ? now - opm.at : 0)) : 0xFF;
	} else if (rom.kind == TAITO_2203_SWITCHES && port && (side.opn.address & 0xFE) == 0x0E) {
		return (uint8_t) *rom.switches[side.opn.address & 1];
	}
	fmTo(now);
	fmPins();
	return rom.kind == TAITO_2610 ? ym2610Read(&side.opnb, port, fmClock(now)) : ym2203Read(&side.opn, port, fmClock(now));
}

static void fmWrite(unsigned port, uint8_t data) {
	int64_t const now = arcZ80Now();
	if (rom.kind == TAITO_2151 && !port) {
		taitoOpmAddress(&opm.chip, data);
		return;
	}
	fmTo(now);
	if (rom.kind == TAITO_2610) {
		ym2610Write(&side.opnb, port, data, fmClock(now));
	} else if (rom.kind == TAITO_2151) {
		taitoOpmWrite(&opm.chip, data);
		if (!rom.like2610 && side.bank != (taitoOpmPins(&opm.chip) & (rom.banks - 1u))) {
			side.bank = (uint8_t) (taitoOpmPins(&opm.chip) & (rom.banks - 1u));
			bankSet();
		}
	} else {
		ym2203Write(&side.opn, port, data, fmClock(now));
		if (rom.kind == TAITO_2203_MIXED) {
			if ((port & 1) && (side.opn.address & 0xFE) == 0x0E) {
				mixedVolume(0, side.opn.address & 1, data);
			}
		} else if ((port & 1) && side.opn.address == 0x0E && rom.banks) {  // (its port A)
			side.bank = data & (rom.banks - 1);
			bankSet();
		} else if ((port & 1) && side.opn.address == 0x0F && rom.speakers) {
			speechTo(now);
			speech.voice[0].level = data;
		}
	}
	fmPins();
}

// --- The chip between the processors ---

static void nmiPin(void) {
	uint8_t const nmi = side.nmiOn && (side.status & (FIRST_FULL | SECOND_FULL));
	side.z80.nmi |= nmi && !side.nmi;
	side.nmi = nmi;
}

void taitoSoundPort(uint8_t data) {
	side.mainAt = data & 15;
}

void taitoSoundWrite(uint8_t data) {
	if (side.mainAt < 4) {
		side.toSound[side.mainAt] = data & 15;
		side.status |= side.mainAt & 1 ? FIRST_FULL << (side.mainAt >> 1) : 0;
		side.mainAt++;
		nmiPin();
	} else if (side.mainAt == STATUS) {
		taitoSoundHold(data & 15);
	}
}

void taitoSoundHold(bool held) {
	if (side.z80.held && !held) {
		arcZ80Reset(&side.z80);
	}
	side.z80.held = held;
}

uint8_t taitoSoundRead(void) {
	if (side.mainAt >= 4) {
		return side.mainAt == STATUS ? side.status : 0;
	}
	side.status &= side.mainAt & 1 ? (uint8_t) ~(FULL_BACK << (side.mainAt >> 1)) : 0xFF;
	return side.toMain[side.mainAt++];
}

static void linkWrite(uint8_t data) {
	if (side.soundAt < 4) {
		side.toMain[side.soundAt] = data & 15;
		side.status |= side.soundAt & 1 ? FULL_BACK << (side.soundAt >> 1) : 0;
		side.soundAt++;
	} else if (side.soundAt == NMI_OFF || side.soundAt == NMI_ON) {
		side.nmiOn = side.soundAt == NMI_ON;
		nmiPin();
	}
}

static uint8_t linkRead(void) {
	if (side.soundAt >= 4) {
		return side.soundAt == STATUS ? side.status : 0;
	}
	side.status &= side.soundAt & 1 ? (uint8_t) ~(FIRST_FULL << (side.soundAt >> 1)) : 0xFF;
	uint8_t const data = side.toSound[side.soundAt++];
	nmiPin();
	return data;
}

void taitoSoundHalf(unsigned n, uint8_t data) {
	if (n == 0) {
		side.half = data & 1;
	} else if (!side.half) {
		side.latch = (side.latch & 0xF0) | (data & 15);
	} else {
		side.latch = (uint8_t) (data << 4) | (side.latch & 15);
		side.z80.irq = 1;
	}
}

void taitoSoundLatch(uint8_t data) {
	side.latch = data;
	side.z80.irq = 1;
}

// --- The Z80's memory ---

static uint8_t readOther(uint16_t at) {
	switch (places()) {
	case TAITO_2610:
		return at >= 0xE000 && at < 0xE004 ? fmRead(at & 3) : at == 0xE201 ? linkRead() : at == 0xEA00 && rom.knob ? (uint8_t) *rom.knob : 0;
	case TAITO_2203:
		if ((at == 0xB000 || at == 0xB001) && rom.oki) {
			okiTo(arcZ80Now());
			return taitoOkiRead(&side.oki);
		}
		return at == 0x9000 || at == 0x9001 ? fmRead(at & 1) : at == 0xA001 ? linkRead() : 0;
	case TAITO_2151:
		return at == 0x9000 || at == 0x9001 ? fmRead(at & 1) : at == 0xA001 ? linkRead() : 0;
	case TAITO_2203_HIGH:
		return at == 0xF000 || at == 0xF001 ? fmRead(at & 1) : at == 0xE001 ? linkRead() : 0;
	case TAITO_2203_SWITCHES:
		return at == 0x9000 || at == 0x9001 ? fmRead(at & 1) : at == 0x8801 ? linkRead() : 0;
	case TAITO_2203_PAIR:
		if (at == 0xB800) {
			side.z80.irq = 0;
			return side.latch;
		} else if (at == 0xB400 || at == 0xB401) {
			fmTo(arcZ80Now());
			return ym2203Read(&second, at & 1, fmClock(arcZ80Now()));
		}
		return at == 0xB000 || at == 0xB001 ? fmRead(at & 1) : 0;
	case TAITO_2203_MIXED:
		if (at == 0xA000 || at == 0xA001) {
			fmTo(arcZ80Now());
			return ym2203Read(&second, at & 1, fmClock(arcZ80Now()));
		}
		return at == 0x9000 || at == 0x9001 ? fmRead(at & 1) : at == 0xB001 ? linkRead() : 0;
	default:
		if (at == 0x9800) {
			okiTo(arcZ80Now());
			return taitoOkiRead(&side.oki);
		} else if (at == 0xA000) {
			side.z80.irq = 0;
			return side.latch;
		}
		return 0;
	}
}

static void okiWrite(uint8_t data) {
	if (!rom.oki) {
		return;
	}
	okiTo(arcZ80Now());
	taitoOkiWrite(&samples, &side.oki, data);
}

static void writeOther(uint16_t at, uint8_t data) {
	switch (places()) {
	case TAITO_2610:
		if (at >= 0xE000 && at < 0xE004) {
			fmWrite(at & 3, data);
		} else if (at == 0xE200) {
			side.soundAt = data & 15;
		} else if (at == 0xE201) {
			linkWrite(data);
		} else if (at == 0xF200) {
			side.bank = data & (rom.banks - 1);
			bankSet();
		} else if (at >= 0xE400 && at < 0xE404 && rom.levels) {
			fmTo(arcZ80Now());
			side.levels[at & 3] = levelOf(data);
		}
		break;
	case TAITO_2203:
		if (at == 0x9000 || at == 0x9001) {
			fmWrite(at & 1, data);
		} else if (at == 0xA000) {
			side.soundAt = data & 15;
		} else if (at == 0xA001) {
			linkWrite(data);
		} else if (rom.speakers && at >= 0xB000 && at < 0xF000 && !(at & 0xFFF)) {
			speechPart((at >> 12) - 0xB, data);
		} else if (at == 0xB000 || at == 0xB001) {
			okiWrite(data);
		}
		break;
	case TAITO_2203_HIGH:
		if (at == 0xF000 || at == 0xF001) {
			fmWrite(at & 1, data);
		} else if (at == 0xE000) {
			side.soundAt = data & 15;
		} else if (at == 0xE001) {
			linkWrite(data);
		}
		break;
	case TAITO_2151:
		if (at == 0x9000 || at == 0x9001) {
			fmWrite(at & 1, data);
		} else if (at == 0xA000) {
			side.soundAt = data & 15;
		} else if (at == 0xA001) {
			linkWrite(data);
		} else if (rom.loop && at >= 0xB000 && at < 0xD000) {
			loopWrite(at, data);
		} else if (rom.loop && at >= 0xD000 && at < 0xE000 && !(at & 0x9FF)) {
			loopLevel(at >> 9 & 3, data);
		} else if (rom.speakers == 1 && (at == 0xB000 || at == 0xC000 || at == 0xD000)) {
			speechWrite((at >> 12) - 0xB, data);
		} else if (rom.speakers == 2 && at >= 0xB000 && at < 0xD000 && (at & 0xFFF) < 7) {
			speechSet((at >> 12) - 0xB, at & 7, data);
		} else if (rom.speakers == 2 && (at == 0xD000 || at == 0xE000)) {
			speechLevel((at >> 12) - 0xD, data);
		}
		break;
	case TAITO_2203_SWITCHES:
		if (at == 0x9000 || at == 0x9001) {
			fmWrite(at & 1, data);
		} else if (at == 0x8800) {
			side.soundAt = data & 15;
		} else if (at == 0x8801) {
			linkWrite(data);
		}
		break;
	case TAITO_2203_PAIR:
		if (at == 0xB000 || at == 0xB001) {
			fmWrite(at & 1, data);
		} else if (at == 0xB400 || at == 0xB401) {
			fmTo(arcZ80Now());
			ym2203Write(&second, at & 1, data, fmClock(arcZ80Now()));
		}
		break;
	case TAITO_2203_MIXED:
		if (at == 0x9000 || at == 0x9001) {
			fmWrite(at & 1, data);
		} else if (at == 0xA000 || at == 0xA001) {
			fmTo(arcZ80Now());
			ym2203Write(&second, at & 1, data, fmClock(arcZ80Now()));
			if ((at & 1) && (second.address & 0xFE) == 0x0E) {
				mixedVolume(1, second.address & 1, data);
			}
		} else if (at == 0xB000) {
			side.soundAt = data & 15;
		} else if (at == 0xB001) {
			linkWrite(data);
		} else if (at >= 0xC000 && at <= 0xD000 && !(at & 0x3FF)) {
			fmTo(arcZ80Now());
			mixed.pan[(at - 0xC000) >> 10] = data;
		} else if (at == 0xD400) {
			mixed.command = data;
		} else if (at == 0xDC00) {
			side.bank = data & (rom.banks - 1);
			bankSet();
		}
		break;
	default:
		if (at == 0x9000 && (data & 4)) {
			okiTo(arcZ80Now());
			side.okiBank = data & 3;
			samples.bank = rom.oki + side.okiBank * OKI_BANK;
		} else if (at == 0x9800) {
			okiWrite(data);
		}
		break;
	}
}

// --- All of it ---

double taitoSoundRate(const struct TaitoSoundRom* r) {
	return r->kind == TAITO_2610 ? (double) r->fmHertz / YM2610_FM : r->kind == TAITO_2151 ? (double) r->fmHertz / OPM_CLOCKS
		: r->kind == TAITO_OKI ? PLAIN_RATE : (double) r->fmHertz / YM2203_PSG;
}

void taitoSoundLoad(const struct TaitoSoundRom* r, uint64_t ticksSecond) {
	rom = *r, base = ticksSecond;
	samples = (struct Samples) { rom.oki, rom.okiSize, rom.kind == TAITO_OKI ? rom.oki : NULL };
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.event = rom.kind == TAITO_OKI || rom.kind == TAITO_2203_PAIR ? NULL : event;
	for (unsigned i = 0; i < 256; i++) {
		loudness[i] = (uint32_t) (65536 / (1 + exp(-10 * (i / 256.0 - 0.6))) + 0.5);
	}
	if (!rom.program) {
		rom.banks = 0;
	} else if (places() == TAITO_2610) {
		arcZ80Map(&bus, 0x0000, 0x3FFF, rom.program, NULL);
		arcZ80Map(&bus, 0xC000, 0xDFFF, side.ram, side.ram);
		if (rom.kind == TAITO_2151) {
			arcStatePart(&opm, sizeof(opm), NULL);
		}
	} else {
		bool const small = rom.kind == TAITO_OKI || rom.kind == TAITO_2203_SWITCHES;
		arcZ80Map(&bus, 0x0000, 0x7FFF, rom.program, NULL);
		arcZ80Map(&bus, 0x8000, small ? 0x87FF : rom.kind == TAITO_2203_HIGH ? 0x9FFF : 0x8FFF, side.ram, side.ram);
		if (rom.kind == TAITO_2203_PAIR) {
			arcZ80Map(&bus, 0xC000, 0xFFFF, rom.program + 0xC000, NULL);
		} else if (rom.kind == TAITO_2203_MIXED) {
			memset(&mixedBus, 0, sizeof(mixedBus));
			mixedBus.readOther = mixedRead, mixedBus.writeOther = mixedWrite, mixedBus.in = mixedIn, mixedBus.out = mixedOut, mixedBus.event = mixedEvent;
			arcZ80Map(&mixedBus, 0x0000, 0xFFFF, rom.talker, NULL);
			arcStatePart(&mixed, sizeof(mixed), NULL);
		}
		if (isPair()) {
			arcStatePart(&second, sizeof(second), NULL);
			arcStreamPart(&fm2);
			arcStreamPart(&psg2);
		} else if (rom.kind == TAITO_2151) {
			arcStatePart(&opm, sizeof(opm), NULL);
		}
		if (rom.speakers) {
			arcStatePart(&speech, sizeof(speech), NULL);
		}
		if (rom.loop) {
			bus.in = ctcRead, bus.out = ctcWrite;
		}
	}
	arcStatePart(&side, sizeof(side), NULL);
	arcStatePart(&okiFrameRest, sizeof(okiFrameRest), NULL);
	arcStreamPart(&fm);
	arcStreamPart(&psg);
	arcStreamPart(&oki);
}

void taitoSoundPower(void) {
	memset(&side, 0, sizeof(side));
	okiFrameRest = 0;
	arcClockSet(&side.clock, rom.z80Hertz, base);
	side.volume = 100;
	memset(side.levels, 0xFF, sizeof(side.levels));
	ym2610Power(&side.opnb, rom.six);
	ym2203Power(&side.opn);
	taitoOkiPower(&side.oki, rom.okiFast);
	samples.bank = rom.kind == TAITO_OKI ? rom.oki : NULL;
	memset(&speech, 0, sizeof(speech));
	memset(&opm, 0, sizeof(opm));
	taitoOpmPower(&opm.chip);
	taitoOpmReset(&opm.chip);
	ym2203Power(&second);
	speech.level[0] = speech.level[1] = speech.voice[0].level = speech.voice[1].level = 0xFF;
	speech.voice[0].held = speech.voice[1].held = 1;
	speech.next = rom.z80Hertz * 9 / 64000;  // (its clock's first fall, and what it takes to look)
	speech.mode = CTC_RESET, speech.constant = 256;
	double const rate = taitoSoundRate(&rom);
	bool const opnb = rom.kind == TAITO_2610;
	uint32_t const hertz = rom.fmHertz ? rom.fmHertz : 1;
	arcStreamSet(&fm, (double) hertz / (opnb ? YM2610_FM : rom.kind == TAITO_2151 ? OPM_CLOCKS : YM2203_FM), rate, rom.levels ? 1.0 : rom.fmGain);
	arcStreamSet(&psg, (double) hertz / (opnb ? YM2610_PSG : YM2203_PSG), rate, rom.psgGain);
	arcStreamSet(&fm2, (double) hertz / YM2203_FM, rate, rom.fmGain);
	arcStreamSet(&psg2, (double) hertz / YM2203_PSG, rate, rom.psgGain);
	memset(&mixed, 0, sizeof(mixed));
	memset(mixed.pan, 0x80, sizeof(mixed.pan));
	arcZ80Power(&mixed.z80);
	mixed.z80.event = speech.next;
	if (rom.speakers || rom.talker) {
		arcStreamSet(&oki, rom.loop ? LOOP_HERTZ : SPEECH_HERTZ, rate, rom.speechGain * 8);  // (12 bits, signed: half the whole at its loudest)
	} else {
		arcStreamSet(&oki, rom.okiHertz ? (double) rom.okiHertz / taitoOkiDivider(&side.oki) : rate, rate, rom.okiGain * 16);
	}
	arcZ80Power(&side.z80);
	side.z80.vector = 0xFF;
	side.z80.event = INT64_MAX;
	if (rom.banks) {
		side.bank = rom.firstBank;
		bankSet();
	}
}

void taitoSoundLoaded(void) {
	arcZ80Loaded(&side.z80);
	ym2610Loaded(&side.opnb);
	ym2203Loaded(&side.opn);
	taitoOkiLoaded(&side.oki);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
	arcStreamLoaded(&oki);
	if (rom.kind == TAITO_2151) {
		taitoOpmLoaded(&opm.chip);
		opm.at = opm.at < -200000 || opm.at > 200000 ? 0 : opm.at;
	} else if (isPair()) {
		ym2203Loaded(&second);
		arcStreamLoaded(&fm2);
		arcStreamLoaded(&psg2);
	}
	if (rom.kind == TAITO_2203_MIXED) {
		arcZ80Loaded(&mixed.z80);
		msm5205Loaded(&mixed.chip);
		mixed.z80.event = mixed.z80.event < -1000 || mixed.z80.event > 100000 ? 0 : mixed.z80.event;
		mixed.nmiOn &= 1;
		for (unsigned i = 0; i < 4; i++) {
			int64_t* const r = &mixed.rest[i >> 1][i & 1];
			*r = *r < -((int64_t) 1 << 31) || *r > (int64_t) 1 << 31 ? 0 : *r;
		}
		for (unsigned i = 0; i < 8; i++) {
			mixed.volume[i] = mixed.volume[i] > 100 ? 100 : mixed.volume[i];
		}
	}
	for (unsigned i = 0; i < 2; i++) {
		msm5205Loaded(&speech.voice[i].chip);
		speech.voice[i].half &= 1, speech.voice[i].at &= 0xFFFFF;
	}
	speech.next = speech.next < -200000 || speech.next > 200000 ? 0 : speech.next;
	speech.zero = speech.zero < -200000 || speech.zero > 200000 ? 0 : speech.zero;
	speech.constant = speech.constant < 1 || speech.constant > 256 ? 256 : speech.constant;
	side.clock.hertz = rom.z80Hertz, side.clock.base = base, side.clock.rest %= base;
	side.okiAt = side.okiAt < -200000 || side.okiAt > 200000 ? 0 : side.okiAt;
	side.fmRest = side.fmRest < 0 || side.fmRest >= rom.z80Hertz ? 0 : side.fmRest;
	side.okiRest = side.okiRest < 0 || side.okiRest > (int64_t) 165 * rom.z80Hertz ? 0 : side.okiRest;
	okiFrameRest %= (uint32_t) base;
	side.bank &= rom.banks ? rom.banks - 1 : 0, side.okiBank &= 3;
	side.volume = side.volume > 100 ? 100 : side.volume;
	side.mainAt &= 15, side.soundAt &= 15;
	if (rom.banks) {
		bankSet();
	} else if (rom.kind == TAITO_OKI) {
		samples.bank = rom.oki + side.okiBank * OKI_BANK;
	}
}

void taitoSoundVolume(uint64_t ticks, uint8_t percent) {
	taitoSoundTo(ticks);
	fmTo(arcCycles(&side.clock, ticks));
	side.volume = percent;
}

void taitoSoundLevel(uint64_t ticks, unsigned n, uint8_t data) {
	fmTo(arcCycles(&side.clock, ticks));
	side.levels[n & 3] = levelOf(data);
}

uint8_t taitoSoundChipRead(uint64_t ticks, unsigned port) {
	int64_t const now = arcCycles(&side.clock, ticks);
	fmTo(now);
	return ym2610Read(&side.opnb, port, fmClock(now));
}

void taitoSoundChipWrite(uint64_t ticks, unsigned port, uint8_t data) {
	int64_t const now = arcCycles(&side.clock, ticks);
	fmTo(now);
	ym2610Write(&side.opnb, port, data, fmClock(now));
}

void taitoSoundLate(uint64_t ticks) {
	side.z80.clock = mixed.z80.clock = arcCycles(&side.clock, ticks);
}

void taitoSoundTo(uint64_t ticks) {
	if (!rom.program) {
		side.z80.clock = arcCycles(&side.clock, ticks);
		return;
	}
	arcZ80Run(&side.z80, &bus, arcCycles(&side.clock, ticks));
	if (rom.kind == TAITO_2203_MIXED) {
		arcZ80Run(&mixed.z80, &mixedBus, arcCycles(&side.clock, ticks));
	}
}

unsigned taitoSoundFrame(uint64_t ticks, int32_t* sums) {
	taitoSoundTo(ticks);
	int64_t const end = arcCycles(&side.clock, ticks);
	fmTo(end);
	okiTo(end);
	speechTo(end);
	unsigned n;
	if (rom.kind == TAITO_OKI) {
		uint64_t const due = ticks * PLAIN_RATE + okiFrameRest;
		n = (unsigned) (due / base), okiFrameRest = (uint32_t) (due % base);
	} else {
		n = (isOpn() ? psg.count : fm.count) - 1;
	}
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	if (rom.kind != TAITO_OKI) {
		arcStreamMix(&fm, sums, n);
	}
	if (rom.kind == TAITO_2610 || isOpn()) {
		arcStreamMix(&psg, sums, n);
	}
	if (isPair()) {
		arcStreamMix(&fm2, sums, n);
		arcStreamMix(&psg2, sums, n);
	}
	if (rom.oki || rom.speakers || rom.talker) {
		arcStreamMix(&oki, sums, n);
	}
	int64_t const passed = arcClockFrame(&side.clock, ticks);
	arcZ80Frame(&side.z80, passed);
	if (rom.kind == TAITO_2610) {
		ym2610Frame(&side.opnb, fmPassed(passed));
	} else if (isOpn()) {
		int64_t const itsOwn = fmPassed(passed);
		ym2203Frame(&side.opn, itsOwn);
		if (isPair()) {
			ym2203Frame(&second, itsOwn);
		}
		if (rom.kind == TAITO_2203_MIXED) {
			arcZ80Frame(&mixed.z80, passed);
		}
	} else if (rom.kind == TAITO_2151) {
		opm.at -= passed;
	}
	side.okiAt -= rom.oki ? passed : 0;
	speech.next -= rom.speakers ? passed : 0;
	speech.zero -= speech.counting ? passed : speech.zero;
	fmPins();
	return n;
}

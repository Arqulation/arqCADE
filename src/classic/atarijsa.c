/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/atarijsa.cpp, atariscom.cpp, atarisac.cpp, badlands.cpp, gauntlet.cpp and atarisy1.cpp (BSD-3-Clause). */

#include "atarijsa.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { TIMED = 4 * 16 * 16 * 14 };              // the crystal's clocks between two of the timed interrupts
enum { ASKS_TIMED = 1, ASKS_FM = 2 };
enum { OKI_STEP = 3 * 33 };                     // likewise: an MSM6295 has a third of them, and 132 or 165 of its own a sample
enum { BANK = 0x1000, OKI_BANKS = 4, OKI_SPACE = 0x40000, OKI_HALF = OKI_SPACE / 2 };
enum { WHOLE = 127, LEVEL = 65536 };            // the loudest that a program sets all of it to; and a chip's level of 1.0

static struct AtariJsa* j;
static struct {
	const struct AtariJsaWiring* w;
	struct AtariJsaPace pace;
	const uint8_t* rom;
	uint8_t* spread[2];                         // the MSM6295s' ROMs as each bank shows them, one after the other
	struct Oki6295Rom samples[2][OKI_BANKS];
	const uint32_t* switches;
	struct PokeyWiring pokey;
} hw;
static struct Arc6502Bus bus;
static struct ArcStream notes, voices, words, effects;
static struct ArcStream made;                   // what a chip has just made, before it goes through its level
static bool running;
static int64_t outside;                         // the time while the 6502 doesn't run
static const struct Tms5220Wiring speechWiring = { .kind = TI_5220, .isC = true };

static bool isFirst(void) {                     // or one of the older boards with the same parts
	return hw.w->kind <= ATARI_JSA_I;
}
static bool isOlder(void) {
	return hw.w->kind < ATARI_JSA_I;
}
static bool isThird(void) {
	return hw.w->kind >= ATARI_JSA_III;
}
static bool isTimed(void) {                     // its interrupts come from the crystal
	return !isOlder() && hw.w->kind != ATARI_BADLANDS;
}

// --- Time ---

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}
static int64_t unitsNow(void) {                 // of the 6502's access under way
	int64_t const at = running ? paced(j->cpu.clock - 1) * hw.pace.cycle - j->early : outside;
	return at < 0 ? 0 : at;
}
static int64_t clocks(int64_t units) {          // the crystal's
	return arcCycles(&j->crystal, (uint64_t) units);
}

// --- Sound ---

static void pass(struct ArcStream* to, int32_t level) {
	for (uint32_t i = 0; i < made.count; i++) {
		arcStreamAdd(to, (int32_t) ((int64_t) made.left[i] * level / LEVEL), (int32_t) ((int64_t) made.right[i] * level / LEVEL));
	}
	made.count = 0;
}

static int32_t whole(void) {
	return isThird() ? j->whole * LEVEL / WHOLE : LEVEL;
}

static int32_t share(unsigned level, int32_t most) {  // (System 1 has no levels to set)
	return hw.w->kind == ATARI_SYSTEM1 ? LEVEL : LEVEL / most * (int32_t) ((unsigned) most & level);
}

static void notesTo(int64_t clock) {
	made.count = 0;
	(isFirst() || hw.w->kind >= ATARI_JSA_IIIS ? ym2151To : ym2151ToOne)(&j->fm, clock, &made);
	pass(&notes, isOlder() ? share(j->mix, 7) : whole() / 7 * (j->mix >> 1 & 7));
}

static void voicesTo(int64_t units) {           // the POKEY's clock is the 6502's
	if (hw.w->hasPokey) {
		made.count = 0;
		pokeyTo(&j->pokey, &j->pokeySound, &hw.pokey, (units + j->early) / hw.pace.cycle, &made);
		pass(&voices, isOlder() ? share(j->mix >> 3, 3) : j->isHeard ? share(j->mix >> 4, 3) : 0);
	}
}

// The speech chip has two clocks of the crystal's for every 9 or 11 of its own, as the program likes: its time is in these parts here
static int speechPart(void) {
	return j->control & 8 ? 9 : 11;
}
static int64_t speechParts(int64_t clock) {
	return j->speechAt + (clock - j->speechFrom) * 2;
}
static void wordsTo(int64_t clock) {
	if (hw.w->hasSpeech) {
		made.count = 0;
		tms5220To(&j->speech, &speechWiring, speechParts(clock) / speechPart(), &made);
		pass(&words, isOlder() ? share(j->mix >> 5, 7) : j->isHeard ? share(j->mix >> 6, 3) : 0);
	}
}

static unsigned okis(void) {
	return isFirst() || hw.w->noSamples ? 0 : hw.w->kind == ATARI_JSA_IIIS ? 2 : 1;
}
static const struct Oki6295Rom* okiRom(unsigned n) {
	return &hw.samples[n][j->okiBank[n]];
}
static void effectsTo(int64_t clock) {
	if (!okis()) {
		return;
	}
	int64_t const level = j->isHeard ? whole() / 2 * (1 + (j->mix & 1)) : 0;
	for (int64_t const until = (clock + j->okiEarly) / OKI_STEP; j->okiSteps < until; j->okiSteps++) {
		if (!j->okiPart) {
			for (unsigned n = 0; n < okis(); n++) {
				made.count = 0;
				oki6295To(&j->oki[n], okiRom(n), j->oki[n].at + 1, &made);
				j->okiHeld[n] = made.left[0];
			}
			j->okiPart = j->okiHigh ? 4 : 5;
		}
		j->okiPart--;
		arcStreamAdd(&effects, (int32_t) (j->okiHeld[0] * level / LEVEL), (int32_t) (j->okiHeld[okis() - 1] * level / LEVEL));
	}
	made.count = 0;
}

static void allTo(int64_t units) {
	int64_t const clock = clocks(units);
	notesTo(clock);
	voicesTo(units);
	wordsTo(clock);
	effectsTo(clock);
}

// --- The 6502's memory ---

static void asksSet(void) {
	j->cpu.cpu.irq = (j->timedAsks ? ASKS_TIMED : 0) | (hw.w->kind != ATARI_GAUNTLET && hw.w->kind != ATARI_BADLANDS && ym2151Irq(&j->fm, j->fm.at) ? ASKS_FM : 0);
}

static void bankSet(void) {
	if (!isOlder()) {
		arc6502Map(&bus, 0x3000, 0x3FFF, hw.rom + j->bank * BANK, NULL);
	}
}

static uint8_t switches(void) {
	unsigned value = (*hw.switches & 0x0F) | (j->answerWaits ? 0x20 : 0) | (j->commandWaits ? 0 : 0x40);
	if (isFirst() && hw.w->hasSpeech) {
		wordsTo(clocks(unitsNow()));
		value |= tms5220Ready(&j->speech) ? 0x10 : 0;
	}
	if (hw.w->kind == ATARI_BADLANDS) {
		return (uint8_t) (value | (hw.w->tested() ? 0x10 : 0x80));
	}
	// (MAME turns the test switch's bit over twice, so that it never reads as closed)
	return (uint8_t) (value | (hw.w->tested && hw.w->tested() && !arcMameLike ? isThird() ? 0x90 : 0x80 : 0));
}

static uint8_t read(uint16_t at) {
	if (at < 0x2800) {
		return at < 0x2002 || isThird() ? ym2151Read(&j->fm, at & 1, clocks(unitsNow())) : 0;
	}
	if (at >= 0x2C00 && !isThird()) {
		if (!isFirst()) {
			return 0;
		}
		voicesTo(unitsNow());
		return hw.w->hasPokey ? pokeyBoardRead(&j->pokey, &hw.pokey, at & 15) : 0xFF;
	}
	switch (at & 0x206) {
	case 0:
		if (!okis()) {
			return isFirst() ? 0 : 0xFF;
		}
		effectsTo(clocks(unitsNow()));
		return oki6295Read(&j->oki[at & 1 && okis() == 2 && isThird()]);
	case 2:
		j->commandWaits = 0;
		return j->command;
	case 4:
		return switches();
	case 6:
		j->timedAsks = 0;
		asksSet();
		return 0;
	default:
		return 0;
	}
}

static void controlWrite(int64_t units, uint8_t data) {
	int64_t const clock = clocks(units);
	if (isFirst()) {
		if (hw.w->hasSpeech) {
			wordsTo(clock);
			int64_t const own = speechParts(clock) / speechPart();
			j->control = data;
			j->speechAt = own * speechPart(), j->speechFrom = clock;
			tms5220Strobes(&j->speech, (uint8_t) ((data & 2 ? TMS5220_WS : 0) | (data & 4 ? TMS5220_RS : 0)));
		}
	} else {
		effectsTo(clock);
		j->okiHigh = data >> 3 & 1;
		for (unsigned n = 0; n < okis(); n++) {
			int64_t const at = j->oki[n].at;
			if (!(data & 4)) {
				oki6295Power(&j->oki[n], j->okiHigh);
				j->oki[n].at = at;
			} else {
				oki6295Pin7(&j->oki[n], j->okiHigh);
			}
		}
		j->okiBank[0] = (uint8_t) ((j->okiBank[0] & 2) | (data >> 1 & 1));
	}
	j->control = data;
	j->bank = isOlder() ? 0 : data >> 6;
	bankSet();
	if (j->fmStands != !(data & 1)) {
		notesTo(clock);
		j->fmStands = !(data & 1);
		if (!j->fmStands) {
			ym2151Reset(&j->fm);
			allTo(units);
			j->isHeard = ym2151Pins(&j->fm) & 1;
			asksSet();
		}
	}
}

static void write(uint16_t at, uint8_t data) {
	int64_t const units = unitsNow();
	if (at < 0x2800) {
		if ((at < 0x2002 || isThird()) && !j->fmStands) {
			notesTo(clocks(units));
			ym2151Write(&j->fm, at & 1, data);
			bool const heard = ym2151Pins(&j->fm) & 1;
			if (heard != j->isHeard) {
				allTo(units);
				j->isHeard = heard;
			}
			asksSet();
		}
		return;
	}
	if (at >= 0x2C00 && !isThird()) {
		if (hw.w->hasPokey) {
			voicesTo(units);
			pokeyBoardWrite(&j->pokey, &hw.pokey, at & 15, data);
		}
		return;
	}
	switch (at & 0x206) {
	case 0:
		if (isThird()) {
			allTo(units);
			j->whole = data;
		}
		break;
	case 6:
		j->timedAsks = 0;
		asksSet();
		break;
	case 0x200:
		if (okis()) {
			unsigned const n = at & 1 && okis() == 2;
			effectsTo(clocks(units));
			oki6295Write(&j->oki[n], okiRom(n), data);
		} else if (hw.w->hasSpeech) {
			wordsTo(clocks(units));
			tms5220Write(&j->speech, &speechWiring, data);
		}
		break;
	case 0x202:
		hw.w->answers(units, data);
		arc6502Stop();
		break;
	case 0x204:
		controlWrite(units, data);
		break;
	case 0x206:
		allTo(units);
		j->mix = hw.w->kind == ATARI_BADLANDS ? j->mix : data;
		if (isThird()) {
			j->okiBank[0] = (uint8_t) ((j->okiBank[0] & 1) | (data >> 3 & 2));
			j->okiBank[1] = data >> 6;
		}
		break;
	default:
		break;
	}
}

// SAC's: the same at other addresses, and its 68000's latches
static uint8_t sacRead(uint16_t at) {
	if (at < 0x2800) {
		return read(at);
	}
	switch (at & 0x406) {
	case 2: return read(0x2806);
	case 0x400: return read(0x2802);
	case 0x402:
		return (uint8_t) ((*hw.switches & 0x0F) | (j->answerWaits ? 0x20 : 0) | (j->commandWaits ? 0 : 0x40) | (hw.w->tested() && !arcMameLike ? 0x80 : 0));
	case 0x404: return hw.w->sac->take();
	case 0x406: return (uint8_t) (0xFF ^ hw.w->sac->waits() ^ (j->control & 8 ? 0 : 0x20));
	default: return 0;
	}
}
static void sacWrite(uint16_t at, uint8_t data) {
	if (at < 0x2800) {
		write(at, data);
		return;
	}
	switch (at & 0x406) {
	case 0:
		hw.w->sac->put(unitsNow(), data);
		arc6502Stop();
		break;
	case 2: write(0x2806, data); break;
	case 4: write(0x2A02, data); break;
	case 6:
		if ((j->control ^ data) & 8) {
			hw.w->sac->hold(unitsNow(), !(data & 8));
			arc6502Stop();
		}
		controlWrite(unitsNow(), data);
		break;
	default: break;
	}
}

static void fmWrite(uint16_t at, uint8_t data) {
	if (!j->fmStands) {
		notesTo(clocks(unitsNow()));
		ym2151Write(&j->fm, at & 1, data);
		asksSet();
	}
}
static void answer(uint8_t data) {
	hw.w->answers(unitsNow(), data);
	arc6502Stop();
}

// GAUNTLET's: everything is at 1000 to 17FF for the program, and the sound chips behind it. Its latch gives the chips one line at a time
static uint8_t gauntletRead(uint16_t at) {
	if (at >= 0x4000 || !(at & 0x1000)) {
		return 0xFF;
	}
	switch (at >> 4 & 0x83) {
	case 1:
		j->commandWaits = 0;
		return j->command;
	case 2: return (uint8_t) *hw.switches;
	case 3: {
		wordsTo(clocks(unitsNow()));
		bool const tested = hw.w->tested && hw.w->tested();
		return (uint8_t) ((j->commandWaits ? 0x80 : 0) | (j->answerWaits ? 0x40 : 0) | (tms5220Ready(&j->speech) ? 0 : 0x20) | (tested ? 0 : 0x10));
	}
	case 0x80:
		voicesTo(unitsNow());
		return pokeyBoardRead(&j->pokey, &hw.pokey, at & 15);
	case 0x81: return ym2151Read(&j->fm, at & 1, clocks(unitsNow()));
	case 0x83:
		j->timedAsks = 0;
		asksSet();
		return 0xFF;
	default: return 0xFF;
	}
}

static void gauntletWrite(uint16_t at, uint8_t data) {
	int64_t const units = unitsNow();
	if (at >= 0x4000 || !(at & 0x1000)) {
		return;
	}
	switch (at >> 4 & 0x83) {
	case 0: answer(data); break;
	case 2:
		allTo(units);
		j->mix = data;
		break;
	case 3: controlWrite(units, (uint8_t) ((j->control & ~(1u << (at & 7))) | (unsigned) data >> 7 << (at & 7))); break;
	case 0x80:
		voicesTo(units);
		pokeyBoardWrite(&j->pokey, &hw.pokey, at & 15, data);
		break;
	case 0x81: fmWrite(at, data); break;
	case 0x82:
		wordsTo(clocks(units));
		tms5220Write(&j->speech, &speechWiring, data);
		break;
	case 0x83:
		j->timedAsks = 0;
		asksSet();
		break;
	default: break;
	}
}

// System 1's: the lines to the speech chip come from the 6522 there, and the YM2151's from a latch
static uint8_t viaIn(unsigned port) {
	wordsTo(clocks(unitsNow()));
	return !port ? tms5220Read(&j->speech) : (uint8_t) ((tms5220Ready(&j->speech) ? 0 : 4) | (tms5220Irq(&j->speech) ? 0 : 8));
}
static void viaOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	int64_t const units = unitsNow();
	if (port) {
		controlWrite(units, (uint8_t) ((j->control & 0xF1) | (data & 3) << 1 | (data >> 1 & 8)));
	} else {
		wordsTo(clocks(units));
		tms5220Write(&j->speech, &speechWiring, data);
	}
}
static const struct Via6522Bus viaBus = { .in = viaIn, .out = viaOut };
static int64_t viaNow(void) {                   // (its clock is the 6502's)
	return (unitsNow() + j->early) / hw.pace.cycle;
}

static uint8_t systemRead(uint16_t at) {
	if (at >= 0x4000 || !(at & 0x1000)) {
		return 0;
	}
	if (!(at & 0x800)) {
		return hw.w->hasSpeech ? via6522Read(&j->via, &viaBus, at, viaNow()) : 0;
	}
	switch (at >> 4 & 7) {
	case 0: return ym2151Read(&j->fm, at & 1, clocks(unitsNow()));
	case 1:
		j->commandWaits = 0;
		return j->command;
	case 2:
		return (uint8_t) ((*hw.switches & 0x67) | (j->commandWaits ? 8 : 0) | (j->answerWaits ? 0x10 : 0) | (hw.w->tested && hw.w->tested() ? 0 : 0x80));
	case 7:
		voicesTo(unitsNow());
		return pokeyBoardRead(&j->pokey, &hw.pokey, at & 15);
	default: return 0;
	}
}

static void systemWrite(uint16_t at, uint8_t data) {
	if (at >= 0x4000 || !(at & 0x1000)) {
		return;
	}
	if (!(at & 0x800)) {
		if (hw.w->hasSpeech) {
			via6522Write(&j->via, &viaBus, at, data, viaNow());
		}
		return;
	}
	switch (at >> 4 & 7) {
	case 0: fmWrite(at, data); break;
	case 1: answer(data); break;
	case 2:
		if (!(at & 7)) {
			controlWrite(unitsNow(), (uint8_t) ((j->control & 0xFE) | (data & 1)));
		}
		break;
	case 7:
		voicesTo(unitsNow());
		pokeyBoardWrite(&j->pokey, &hw.pokey, at & 15, data);
		break;
	default: break;
	}
}

// --- What the main processor does to it ---

void atariJsaCommand(uint8_t data) {
	j->command = data;
	j->cpu.cpu.nmi |= !j->commandWaits;
	j->commandWaits = 1;
	arc6502Seen(&j->cpu);
}

static void olderStops(int64_t now) {           // the older boards' latches stop with the 6502
	outside = now;
	allTo(now);
	if (hw.w->kind == ATARI_GAUNTLET) {
		controlWrite(now, 0);
		j->mix = 0;
	} else {
		controlWrite(now, j->control & 0xFE);
		if (hw.w->hasSpeech) {
			via6522Reset(&j->via, &viaBus);
		}
	}
	outside = 0;
	j->answerWaits = 0;
	hw.w->asks(false);
}
void atariJsaHold(int64_t now, bool held) {
	if (j->cpu.held && !held) {
		arc6502Reset(&j->cpu, &bus);
		j->cpu.cpu.nmi = false;
	} else if (held && !j->cpu.held && isOlder()) {
		olderStops(now);
	}
	j->cpu.held = held;
}
void atariJsaAsk(void) {
	j->timedAsks = 1;
	asksSet();
	arc6502Seen(&j->cpu);
}
void atariJsaReset(int64_t now) {
	arc6502Reset(&j->cpu, &bus);
	j->cpu.cpu.irq = 0, j->cpu.cpu.nmi = false;
	if (isTimed() && arcMameLike) {             // (MAME counts its time anew from each reset of the processor)
		j->timed = clocks(now) + TIMED;
	}
	if (hw.w->kind == ATARI_BADLANDS) {         // (its latches stay as they are)
		outside = now;
		controlWrite(now, 0);
		outside = 0;
		asksSet();
	} else {
		j->answerWaits = 0;
		hw.w->asks(false);
	}
}

void atariJsaAnswered(uint8_t data) {
	j->answer = data, j->answerWaits = 1;
	hw.w->asks(true);
}

uint8_t atariJsaAnswer(void) {
	j->answerWaits = 0;
	hw.w->asks(false);
	return j->answer;
}

uint8_t atariJsaPort(void) {
	bool const tested = hw.w->tested && hw.w->tested();
	return (uint8_t) ((*hw.switches & 0x0F) | (j->answerWaits ? 0x20 : 0) | (j->commandWaits ? 0 : 0x40) | (tested ? 0x90 : 0));
}

// --- Turns ---

void atariJsaRun(int64_t until) {
	running = true;
	arc6502Run(&j->cpu, &bus, (until * arcCpuPercent + 99) / 100);
	j->at = paced(j->cpu.clock);
	running = false;
}

int64_t atariJsaNext(void) {
	int64_t const fm = ym2151Next(&j->fm);
	return (int64_t) arcTicks(&j->crystal, !isTimed() || fm < j->timed ? fm : j->timed);
}

void atariJsaHappen(int64_t now) {
	int64_t const clock = clocks(now);
	for (; isTimed() && j->timed <= clock; j->timed += TIMED) {
		j->timedAsks = 1;
	}
	if (ym2151Next(&j->fm) <= clock) {
		notesTo(clock);
	}
	asksSet();
	arc6502Seen(&j->cpu);
}

// --- The board ---

void atariJsaPace(const struct AtariJsaPace* pace) {
	hw.pace = *pace;
	j->crystal.hertz = ATARI_JSA_CRYSTAL, j->crystal.base = (uint64_t) pace->second;
	j->crystal.rest %= j->crystal.base;
	double const second = arcOutput.soundRate, gain = hw.w->gain;
	bool const isSystem1 = hw.w->kind == ATARI_SYSTEM1;
	arcStreamSet(&notes, (double) ATARI_JSA_CRYSTAL / YM2151_SAMPLE, second, (isSystem1 ? 0.48 : 0.60) * gain);
	arcStreamSet(&voices, ATARI_JSA_CRYSTAL / 2.0 / POKEY_SAMPLE, second, (isSystem1 ? 0.24 : 0.40) * 32768.0 / POKEY_FULL * gain);
	arcStreamSet(&words, ATARI_JSA_CRYSTAL * 2.0 / 11 / TMS5220_CLOCKS, second, (isSystem1 ? 0.6 : 1.0) * gain);
	arcStreamSet(&effects, (double) ATARI_JSA_CRYSTAL / OKI_STEP, second, 0.75 * 16 * gain);
}

void atariJsaRestart(void) {
	ym2151Reset(&j->fm);
	for (unsigned n = 0; n < 2; n++) {
		int64_t const at = j->oki[n].at;
		oki6295Power(&j->oki[n], true);
		j->oki[n].at = at;
		j->okiBank[n] = 0;
	}
	j->okiHigh = 1, j->mix = 0xFF, j->whole = WHOLE, j->isHeard = 0;
	j->bank = 0, j->control = hw.w->kind == ATARI_SAC ? 0 : j->control;
	bankSet();
	j->commandWaits = 0, j->timedAsks = 0;
	j->timed = TIMED;
	atariJsaReset(0);
	j->answerWaits = 0;
	hw.w->asks(false);
	if (isOlder()) {                            // (its latches begin anew, and hold the 6502 until the main program lets it go)
		j->cpu.held = 0;
		atariJsaHold(0, true);
	}
}

void atariJsaPower(const struct AtariJsaPace* pace) {
	memset(j, 0, sizeof(*j));
	atariJsaPace(pace);
	arc6502Power(&j->cpu, &bus);
	j->cpu.event = INT64_MAX;
	ym2151Power(&j->fm);
	pokeyPower(&j->pokey, &j->pokeySound);
	tms5220Power(&j->speech);
	via6522Power(&j->via);
	atariJsaRestart();
}

void atariJsaLoaded(void) {
	arc6502Loaded(&j->cpu);
	j->cpu.event = INT64_MAX;
	j->at = paced(j->cpu.clock);
	j->early = j->early < 0 || j->early >= hw.pace.cycle ? 0 : j->early;
	j->crystal.hertz = ATARI_JSA_CRYSTAL, j->crystal.base = (uint64_t) hw.pace.second;
	j->crystal.rest %= j->crystal.base;
	j->timed = j->timed < 0 || j->timed > TIMED ? TIMED : j->timed;
	ym2151Loaded(&j->fm);
	pokeyBoardLoaded(&j->pokey, &j->pokeySound);
	tms5220Loaded(&j->speech, &speechWiring);
	via6522Loaded(&j->via);
	for (unsigned n = 0; n < 2; n++) {
		oki6295Loaded(&j->oki[n]);
		j->okiBank[n] %= OKI_BANKS;
	}
	j->speechFrom = 0, j->speechAt = j->speechAt < 0 || j->speechAt >= speechPart() ? 0 : j->speechAt;
	j->okiHigh &= 1, j->okiPart %= 6, j->okiSteps = 0;
	j->okiEarly = j->okiEarly < 0 || j->okiEarly >= OKI_STEP ? 0 : j->okiEarly;
	j->bank %= 4, j->isHeard &= 1, j->fmStands &= 1;
	bankSet();
}

void atariJsaUnload(void) {
	free(hw.spread[0]);
	free(hw.spread[1]);
	memset(&hw, 0, sizeof(hw));
}

// The two halves of what a chip sees are each a bank of the larger ROMs, the upper one always the last
static bool samplesLoad(unsigned n, const struct ArcMemory* rom) {
	if (rom->size < 2 * OKI_SPACE || !isThird()) {
		for (unsigned bank = 0; bank < OKI_BANKS; bank++) {
			hw.samples[n][bank] = (struct Oki6295Rom) { rom->data, rom->size, rom->size };
		}
		return rom->size && !(rom->size & (rom->size - 1));
	}
	hw.spread[n] = malloc((OKI_BANKS - 1) * (size_t) OKI_SPACE);
	for (unsigned bank = 0; hw.spread[n] && bank < OKI_BANKS; bank++) {
		unsigned const which = bank ? bank - 1 : 0;  // (the first two show the same)
		uint8_t* const to = hw.spread[n] + which * (size_t) OKI_SPACE;
		memcpy(to, rom->data + which * OKI_HALF, OKI_HALF);
		memcpy(to + OKI_HALF, rom->data + 3 * OKI_HALF, OKI_HALF);
		hw.samples[n][bank] = (struct Oki6295Rom) { to, OKI_SPACE, OKI_SPACE };
	}
	return hw.spread[n] != NULL;
}

bool atariJsaLoad(struct AtariJsa* board, const struct AtariJsaWiring* w, char* problem, size_t size) {
	static const char* const ports[] = { "COIN", "1820", "JSAI", "JSAII", "AUDIO", "JSAIII", "JSAIII", "SAC" };
	j = board;
	hw.w = w;
	const struct ArcMemory* const rom = arcMemory(w->kind < ATARI_JSA_I || w->kind == ATARI_BADLANDS ? "audiocpu" : w->kind == ATARI_SAC ? "sac:cpu" : "jsa:cpu");
	if (!rom || rom->size < 0x10000) {
		snprintf(problem, size, "the sound board's program isn't there");
		return false;
	}
	hw.rom = rom->data;
	for (unsigned n = 0; n < okis(); n++) {
		const struct ArcMemory* const samples = arcMemory(n ? "jsa:oki2" : "jsa:oki1");
		if (!samples || !samplesLoad(n, samples)) {
			snprintf(problem, size, "the sound board's samples aren't there");
			return false;
		}
	}
	hw.switches = arcPort(ports[w->kind]);
	pokeyWire(&hw.pokey, POKEY_LINEAR, 0, 0, 0, ATARI_JSA_CRYSTAL / 2.0);
	hw.pokey.coupled = true;

	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6502;
	bus.readOther = w->kind == ATARI_SAC ? sacRead : !isOlder() ? read : w->kind == ATARI_GAUNTLET ? gauntletRead : systemRead;
	bus.writeOther = w->kind == ATARI_SAC ? sacWrite : !isOlder() ? write : w->kind == ATARI_GAUNTLET ? gauntletWrite : systemWrite;
	if (isOlder()) {
		arc6502Map(&bus, 0x0000, 0x0FFF, j->ram, j->ram);
		arc6502Map(&bus, 0x2000, 0x2FFF, j->ram, j->ram);
	} else {
		arc6502Map(&bus, 0x0000, 0x1FFF, j->ram, j->ram);
	}
	arc6502Map(&bus, 0x4000, 0xFFFF, hw.rom + 0x4000, NULL);
	arcStreamPart(&notes);
	arcStreamPart(&voices);
	arcStreamPart(&words);
	arcStreamPart(&effects);
	return true;
}

void atariJsaMix(int32_t* sums, unsigned n, int64_t frame) {
	static int32_t own[2 * ARC_SOUND_MAX];
	allTo(frame);
	memset(own, 0, 2 * n * sizeof(own[0]));
	arcStreamMix(&notes, own, n);
	if (hw.w->hasPokey) {
		arcStreamMix(&voices, own, n);
	}
	if (hw.w->hasSpeech) {
		arcStreamMix(&words, own, n);
	}
	if (okis()) {
		arcStreamMix(&effects, own, n);
	}
	bool const crossed = hw.w->sides == ATARI_JSA_CROSSED;
	for (unsigned i = 0; i < 2 * n; i += 2) {
		if (hw.w->sides == ATARI_JSA_ONE) {
			int32_t const both = own[i] + (isFirst() || hw.w->kind == ATARI_JSA_IIIS ? own[i + 1] : 0);
			sums[i] += both, sums[i + 1] += both;
		} else {
			sums[i] += own[i + crossed], sums[i + 1] += own[i + !crossed];
		}
	}
}

void atariJsaFrame(int64_t frame) {
	int64_t const cycles = (frame + j->early) / hw.pace.cycle;
	if (hw.w->hasPokey) {
		pokeyBoardFrame(&j->pokeySound, cycles);
	}
	j->early = (frame + j->early) % hw.pace.cycle;
	if (hw.w->kind == ATARI_SYSTEM1 && hw.w->hasSpeech) {
		via6522Frame(&j->via, cycles);
	}
	arc6502Frame(&j->cpu, cycles * arcCpuPercent / 100);
	j->at = paced(j->cpu.clock);
	int64_t const all = arcClockFrame(&j->crystal, (uint64_t) frame);
	ym2151Frame(&j->fm, all);
	j->timed = !isTimed() ? TIMED : j->timed - all;
	if (hw.w->hasSpeech) {
		int64_t const parts = speechParts(all), clock = parts / speechPart();
		tms5220Frame(&j->speech, clock);
		j->speechAt = parts - clock * speechPart(), j->speechFrom = 0;
	}
	if (okis()) {
		j->okiSteps -= (all + j->okiEarly) / OKI_STEP;
		j->okiEarly = (all + j->okiEarly) % OKI_STEP;
	}
	for (unsigned n = 0; n < okis(); n++) {
		j->oki[n].at = 0;
	}
}

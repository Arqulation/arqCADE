/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "atarichips.h"
#include "atarigen.h"

static struct AtariChips* c;
static const struct AtariChipsWiring* w;
static struct ArcStream effects, notes, made;

static int64_t okiSample(void) {              // in units of time
	return (int64_t) atariPace()->dot * w->okiDots * oki6295Clocks(w->okiHigh);
}
static int64_t fmClock(void) {
	return (int64_t) atariPace()->dot * w->fmDots;
}

static void pass(struct ArcStream* to, const struct AtariLoud* loud) {  // what a chip has made, as loud as it is let through
	for (unsigned i = 0; i < made.count; i++) {
		arcStreamAdd(to, (int32_t) ((int64_t) made.left[i] * loud->part / loud->whole), (int32_t) ((int64_t) made.right[i] * loud->part / loud->whole));
	}
	made.count = 0;
}
static void okiTo(int64_t units) {
	made.count = 0;
	oki6295To(&c->oki, w->rom, (units + c->okiEarly) / okiSample(), &made);
	pass(&effects, &c->effects);
}
static void fmTo(int64_t units) {
	if (w->fmDots) {
		made.count = 0;
		ym2413To(&c->fm, (units + c->fmEarly) / fmClock(), &made);
		pass(&notes, &c->notes);
	}
}

void atariOkiTo(void) {
	okiTo(atariNow());
}
void atariOkiReset(void) {
	atariOkiTo();
	int64_t const at = c->oki.at;
	uint32_t const bank = c->oki.bank;
	oki6295Power(&c->oki, w->okiHigh);
	c->oki.at = at, c->oki.bank = bank;
}
void atariOkiWrite(uint8_t data) {
	atariOkiTo();
	oki6295Write(&c->oki, w->rom, data);
}
uint8_t atariOkiRead(void) {
	atariOkiTo();
	return oki6295Read(&c->oki);
}
void atariOkiBank(uint32_t bank) {
	atariOkiTo();
	c->oki.bank = bank;
}
void atariOkiLoud(int32_t part, int32_t whole) {
	atariOkiTo();
	c->effects = (struct AtariLoud) { part, whole };
}

void atariFmReset(void) {
	fmTo(atariNow());
	int64_t const at = c->fm.at;
	ym2413Power(&c->fm);
	c->fm.at = at;
}
void atariFmWrite(unsigned port, uint8_t data) {
	fmTo(atariNow());
	ym2413Write(&c->fm, port, data);
}
void atariFmLoud(int32_t part, int32_t whole) {
	fmTo(atariNow());
	c->notes = (struct AtariLoud) { part, whole };
}

void atariChipsLoad(struct AtariChips* chips, const struct AtariChipsWiring* wiring) {
	c = chips, w = wiring;
	arcStreamPart(&effects);
	arcStreamPart(&notes);
}

void atariChipsPower(void) {
	double const second = (double) atariPace()->second;
	c->effects = c->notes = (struct AtariLoud) { 1, 1 };
	oki6295Power(&c->oki, w->okiHigh);
	ym2413Power(&c->fm);
	arcStreamSet(&effects, second / (double) okiSample(), arcOutput.soundRate, w->okiGain * 16);
	arcStreamSet(&notes, w->fmDots ? second / (double) (fmClock() * YM2413_SAMPLE) : arcOutput.soundRate, arcOutput.soundRate, w->fmGain * YM2413_LEVEL);
}

static void loudLoaded(struct AtariLoud* l) {
	if (l->whole < 1 || l->part < 0 || l->part > l->whole) {
		*l = (struct AtariLoud) { 1, 1 };
	}
}
void atariChipsLoaded(void) {
	oki6295Loaded(&c->oki);
	ym2413Loaded(&c->fm);
	arcStreamLoaded(&effects);
	arcStreamLoaded(&notes);
	loudLoaded(&c->effects);
	loudLoaded(&c->notes);
	c->okiEarly = c->okiEarly < 0 || c->okiEarly >= okiSample() ? 0 : c->okiEarly;
	c->fmEarly = c->fmEarly < 0 || c->fmEarly >= fmClock() ? 0 : c->fmEarly;
}

void atariChipsMix(int32_t* sums, unsigned n, int64_t frame) {
	okiTo(frame);
	arcStreamMix(&effects, sums, n);
	oki6295Frame(&c->oki, (frame + c->okiEarly) / okiSample());
	c->okiEarly = (frame + c->okiEarly) % okiSample();
	if (w->fmDots) {
		fmTo(frame);
		arcStreamMix(&notes, sums, n);
		ym2413Frame(&c->fm, (frame + c->fmEarly) / fmClock());
		c->fmEarly = (frame + c->fmEarly) % fmClock();
	}
}

/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "capsound.h"

#include <string.h>

enum { STEPS = 4, OKI_MIX = 6 };  // of the PSG's to a sample; and samples of the mix's to one of the MSM6295's
enum { PAIR_RATE = 48000 };       // samples a second of what the MSM5205s say
static struct CapSound* s;
static const struct CapSoundWiring* w;
static struct PsgWiring psgs;
static struct ArcZ80Bus bus;
static struct ArcStream fm[2], tones[2], beeps[2], spoken, said;
static uint64_t base;

static bool opn(void) {
	return w->chips == CAPSOUND_OPN;
}

static bool opm(void) {
	return w->chips == CAPSOUND_OPM;
}

static bool speaks(void) {
	return w->chips == CAPSOUND_OKI;
}

static bool bare(void) {
	return w->chips == CAPSOUND_NONE;
}

static unsigned okiClocks(void) {  // of the MSM6295 as the only chip,
	return oki6295Clocks(!w->okiLow);
}

static unsigned alsoClocks(void) { // and beside others
	return oki6295Clocks(!s->okiLow);
}

double capSoundRate(void) {
	double const clock = w->chipHertz;
	return bare() ? clock : speaks() ? clock * OKI_MIX / okiClocks() : opm() ? clock / YM2151_SAMPLE : opn() ? clock / YM2203_PSG : clock / (PSG_CLOCKS * STEPS);
}

// --- Its chips ---

// Their time is in a YM2203's or YM2151's clocks, a PSG's steps, which are an SN76489A's too, or an MSM6295's samples.
static int64_t chipTime(int64_t cycles) {  // from its Z80's cycles
	return (opn() || opm()) && w->hertz == w->chipHertz ? cycles : arcCycles(&s->chipClock, arcTicks(&s->clock, cycles));
}

// And the other way: the first of its Z80's cycles that isn't before that time of the chips
static int64_t cycleAt(int64_t clock) {
	if (clock == INT64_MAX || w->hertz == w->chipHertz) {
		return clock;
	}
	uint64_t const ticks = arcTicks(&s->chipClock, clock);
	int64_t const cycles = arcCycles(&s->clock, ticks);
	return cycles + (arcTicks(&s->clock, cycles) < ticks);
}

static void chipsTo(int64_t clock) {
	if (bare()) {
		return;
	} else if (speaks()) {
		oki6295To(&s->oki, &w->voices, clock, &spoken);
	} else if (opm()) {
		(w->stereo ? ym2151To : ym2151ToOne)(&s->opm, clock, &fm[0]);
	} else if (opn()) {
		ym2203To(&s->opn[0], clock, &fm[0], &tones[0]);
		ym2203To(&s->opn[1], clock, &fm[1], &tones[1]);
	} else {
		psgTo(&s->psg[0], &psgs, clock, &tones[0]);
		if (w->chips == CAPSOUND_PSG) {
			psgTo(&s->psg[1], &psgs, clock, &tones[1]);
		} else {
			snTo(&s->sn[0], STEPS, clock, &beeps[0]);
			snTo(&s->sn[1], STEPS, clock, &beeps[1]);
		}
	}
}

static void pins(void) {
	int64_t next = INT64_MAX;
	if (w->asks) {
		s->cpu.irq = opm() ? ym2151Irq(&s->opm, s->opm.at) : ym2203Irq(&s->opn[0]);
		next = cycleAt(opm() ? ym2151Next(&s->opm) : ym2203Next(&s->opn[0]));
	}
	if (w->pair) {
		int64_t const at = arcCycleFrom(&s->clock, s->due < s->edge ? s->due : s->edge);
		next = at < next ? at : next;
	}
	if (w->next) {
		int64_t const then = w->next(), at = then == INT64_MAX ? then : arcCycleFrom(&s->clock, then);
		next = at < next ? at : next;
	}
	s->cpu.event = w->asks || w->pair || w->next ? next : s->cpu.event;
}

static void chipWrite(int64_t clock, unsigned chip, unsigned port, uint8_t data) {
	chipsTo(clock);
	if (speaks()) {
		oki6295Write(&s->oki, &w->voices, data);
	} else if (opm()) {
		ym2151Write(&s->opm, port, data);
		pins();
	} else if (opn()) {
		ym2203Write(&s->opn[chip], port, data, clock);
		pins();
	} else if (port) {
		psgWrite(&s->psg[chip], &psgs, data);
	} else {
		psgAddress(&s->psg[chip], data);
	}
}

void capSoundChip(uint64_t ticks, unsigned chip, unsigned port, uint8_t data) {
	chipWrite(arcCycles(&s->chipClock, ticks), chip, port, data);
}

uint8_t capSoundVoices(uint64_t ticks) {
	chipsTo(arcCycles(&s->chipClock, ticks));
	return oki6295Read(&s->oki);
}

void capSoundChipsReset(void) {
	if (opn()) {
		ym2203Reset(&s->opn[0]);
		ym2203Reset(&s->opn[1]);
		pins();
	}
}

// The one beside the other chips up to its Z80's time
static uint64_t alsoTo(void) {
	uint64_t const ticks = arcTicks(&s->clock, arcZ80Now());
	oki6295To(&s->oki, &w->voices, arcCycles(&s->okiClock, ticks), &spoken);
	return ticks;
}

static uint8_t alsoData(uint8_t data) {
	uint8_t mirrored = 0;
	for (unsigned i = 0; i < 8; i++) {
		mirrored = (uint8_t) (mirrored | (data >> i & 1) << (7 - i));
	}
	return w->okiMirrored ? mirrored : data;
}

void capSoundOkiBank(uint32_t bank) {
	if (w->also) {
		alsoTo();
	} else {
		chipsTo(chipTime(arcZ80Now()));
	}
	s->oki.bank = bank;
}

void capSoundOkiPin7(bool high) {
	if (high != !s->okiLow) {
		uint64_t const ticks = alsoTo();
		s->okiLow = !high;
		oki6295Pin7(&s->oki, high);
		arcClockSet(&s->okiClock, w->okiHertz, base * alsoClocks());
		s->oki.at = arcCycles(&s->okiClock, ticks);
		arcStreamRate(&spoken, (double) w->okiHertz / alsoClocks(), capSoundRate());
	}
}

// --- The MSM5205s: 96 clocks to a sample ---

static int64_t clocksOf(unsigned n) {
	return (int64_t) (base * n / w->pairHertz);
}

static unsigned pairSteps(void) {
	return (unsigned) (base / PAIR_RATE);
}

static void pairTake(void) {
	bool const picked = w->pair == CAPSOUND_PAIR_PICKED;
	arcDacTo(&s->dac, pairSteps(), s->due, &said);
	for (unsigned i = 0; i < 2; i++) {
		unsigned const nibble = picked && s->second ? s->bytes[i] >> 4 : s->bytes[i] & 15u;
		s->bytes[i] = picked ? s->bytes[i] : s->bytes[i] >> 4;
		if (s->off >> i & 1) {
			msm5205Reset(&s->msm[i]);
			s->said[i] = 0;
		} else {
			s->said[i] = (int16_t) msm5205Next(&s->msm[i], nibble);
		}
	}
	int16_t const level = (int16_t) ((s->said[0] + s->said[1]) * 8);
	arcDacLevels(&s->dac, level, level);
	s->due = INT64_MAX;
	if (!picked) {
		s->second ^= 1;
		s->cpu.nmi |= !s->second && !s->cpu.held;
	}
}

static void pairEvent(int64_t now) {
	for (;;) {
		int64_t const at = s->due < s->edge ? s->due : s->edge;
		if (arcCycleFrom(&s->clock, at) > now) {
			return;
		}
		if (at == s->due) {
			pairTake();
			continue;
		}
		s->edge += clocksOf(48);
		s->vck ^= 1;
		s->due = s->vck ? INT64_MAX : at + clocksOf(6);
		if (s->vck && w->pair == CAPSOUND_PAIR_PICKED) {
			s->second ^= 1;
			s->cpu.nmi |= s->second && !s->cpu.held;
		}
	}
}

void capSoundPair(unsigned chip, uint8_t data) {
	s->bytes[chip] = data;
}

void capSoundPairReset(uint8_t off) {
	s->off = off;
}

// --- Its Z80 ---

static bool chipsWrite(uint16_t at, uint8_t data) {
	if (w->also && at == w->also) {
		alsoTo();
		oki6295Write(&s->oki, &w->voices, alsoData(data));
		return true;
	}
	if (w->taken && at == w->taken) {
		s->full = 0;
		return true;
	}
	for (unsigned i = 0; i < 2; i++) {
		if ((at & 0xFFFE) != w->chip[i] || !w->chip[i]) {
			continue;
		}
		int64_t const clock = chipTime(arcZ80Now());
		if (i && w->chips == CAPSOUND_PSG_SN) {
			chipsTo(clock);
			snWrite(&s->sn[at & 1], data);
		} else {
			chipWrite(clock, i, at & 1, data);
		}
		return true;
	}
	return false;
}

static uint8_t readOther(uint16_t at) {
	for (unsigned i = 0; i < w->latches; i++) {
		if (at == w->latch[i]) {
			s->full = i || w->taken ? s->full : 0;
			s->cpu.irq = w->waits ? s->full : s->cpu.irq;
			return s->latch[i];
		}
	}
	for (unsigned i = 0; i < 2 && (opn() || opm()); i++) {
		if ((at & 0xFFFE) == w->chip[i] && w->chip[i]) {
			int64_t const clock = chipTime(arcZ80Now());
			chipsTo(clock);
			uint8_t const data = opm() ? ym2151Read(&s->opm, at & 1, clock) : ym2203Read(&s->opn[i], at & 1, clock);
			pins();
			return data;
		}
	}
	if (w->also && at == w->also) {
		alsoTo();
		return alsoData(oki6295Read(&s->oki));
	}
	if (speaks() && at == w->chip[0]) {
		chipsTo(chipTime(arcZ80Now()));
		return oki6295Read(&s->oki);
	}
	return w->read ? w->read(at) : 0;
}

static void others(uint16_t at, uint8_t data) {
	if (w->write) {
		w->write(at, data);
		if (w->next) {
			pins();
		}
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (w->ports || !chipsWrite(at, data)) {
		others(at, data);
	}
}

static uint8_t portIn(uint16_t port) {
	return w->ports ? readOther((uint16_t) (0x100 | (port & 0xFF))) : 0;
}

static void portOut(uint16_t port, uint8_t data) {
	uint16_t const at = (uint16_t) (0x100 | (port & 0xFF));
	if (!w->ports || !chipsWrite(at, data)) {
		others(at, data);
	}
}

static void askNext(void) {
	s->askRest += (int64_t) (w->every % w->of);
	s->cpu.event += (int64_t) (w->every / w->of) + (s->askRest >= (int64_t) w->of);
	s->askRest %= (int64_t) w->of;
}

static void event(int64_t now) {
	if (w->asks || w->pair || w->next) {
		if (w->asks) {
			chipsTo(chipTime(now));
		}
		if (w->pair) {
			pairEvent(now);
		}
		if (w->next) {
			w->due(arcTicks(&s->clock, now));
		}
		pins();
		s->cpu.event = s->cpu.event <= now ? now + 1 : s->cpu.event;
	} else {
		s->cpu.irq |= !s->cpu.held;
		askNext();
	}
}

static void acknowledge(void) {
	if (!w->asks && !w->waits) {
		s->cpu.irq = 0;
	}
}

uint64_t capSoundNow(void) {
	return arcTicks(&s->clock, arcZ80Now());
}

void capSoundTo(uint64_t ticks) {
	if (w->hertz) {
		arcZ80Run(&s->cpu, &bus, arcCycles(&s->clock, ticks));
	}
}

void capSoundWrite(unsigned latch, uint8_t data) {
	s->latch[latch] = data;
	if (!latch) {
		s->cpu.nmi |= w->nmi && !s->full;
		s->cpu.irq |= w->waits;
		s->full = 1;
	}
}

void capSoundIrq(void) {
	s->cpu.irq |= !s->cpu.held;
}

void capSoundNmi(void) {
	s->cpu.nmi |= !s->cpu.held;
}

void capSoundHold(bool held) {
	if (held != s->cpu.held) {
		arcZ80Reset(&s->cpu);
		s->cpu.held = held;
	}
}

void capSoundMap(uint16_t first, uint16_t last, const uint8_t* program) {
	arcZ80Map(&bus, first, last, program, NULL);
}

// --- The board's part of it ---

static void clocksSet(void) {
	arcClockSet(&s->clock, w->hertz ? w->hertz : w->chipHertz, base);
	arcClockSet(&s->chipClock, opn() || opm() || speaks() || bare() ? w->chipHertz : w->chipHertz / PSG_CLOCKS, speaks() ? base * okiClocks() : base);
	arcClockSet(&s->okiClock, w->also ? w->okiHertz : 1, base * alsoClocks());
}

void capSoundWire(struct CapSound* state, const struct CapSoundWiring* how, const uint8_t* program, uint64_t ticks) {
	s = state, w = how, base = ticks;
	psgs = (struct PsgWiring) { .steps = STEPS, .ohms = how->ohms };
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = acknowledge;
	bus.event = how->asks || how->every || how->pair || how->next ? event : NULL;
	if (how->hertz) {
		arcZ80Map(&bus, 0, how->programEnd, program, NULL);
		uint8_t* const ram = how->more ? how->more : state->ram;
		arcZ80Map(&bus, how->ram, (uint16_t) (how->ram + (how->more ? how->moreSize : CAPSOUND_RAM) - 1), ram, ram);
	}
	if (speaks() || how->also) {
		arcStreamPart(&spoken);
	}
	if (how->pair) {
		arcStreamPart(&said);
	}
	if (opm()) {
		arcStreamPart(&fm[0]);
	}
	for (unsigned i = 0; i < 2 && !speaks() && !opm() && !bare(); i++) {
		if (opn()) {
			arcStreamPart(&fm[i]);
		}
		if (!i || w->chips != CAPSOUND_PSG_SN) {
			arcStreamPart(&tones[i]);
		}
		if (w->chips == CAPSOUND_PSG_SN) {
			arcStreamPart(&beeps[i]);
		}
	}
}

void capSoundPower(void) {
	double const rate = capSoundRate();
	memset(s, 0, sizeof(*s));
	s->okiLow = w->okiLow;
	clocksSet();
	arcZ80Power(&s->cpu);
	s->cpu.vector = 0xFF;
	for (unsigned i = 0; i < 2; i++) {
		ym2203Power(&s->opn[i]);
		psgPower(&s->psg[i]);
		snPower(&s->sn[i]);
		arcStreamSet(&fm[i], opm() ? rate : (double) w->chipHertz / YM2203_FM, rate, w->fm);
		arcStreamSet(&tones[i], rate, rate, w->psg);
		arcStreamSet(&beeps[i], rate, rate, w->sn);
	}
	ym2151Power(&s->opm);
	oki6295Power(&s->oki, !w->okiLow);
	arcStreamSet(&spoken, w->also ? (double) w->okiHertz / alsoClocks() : rate / OKI_MIX, rate, w->oki * 16);
	arcDacPower(&s->dac);
	msm5205Reset(&s->msm[0]);
	msm5205Reset(&s->msm[1]);
	s->due = INT64_MAX;
	if (w->pair) {
		arcStreamSet(&said, (double) base / pairSteps(), rate, w->pairGain);
		s->edge = clocksOf(48);
	}
	if (w->every) {
		s->cpu.event = 0;
		askNext();
	}
	pins();
}

unsigned capSoundFrame(uint64_t ticks, int32_t* sums) {
	capSoundTo(ticks);
	chipsTo(arcCycles(&s->chipClock, ticks));
	struct ArcStream* const first = speaks() ? &spoken : opm() ? &fm[0] : &tones[0];
	unsigned const n = bare() ? (unsigned) arcCycles(&s->chipClock, ticks) : (first->count - 1) * (speaks() ? OKI_MIX : 1);
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	if (!bare()) {
		arcStreamMix(first, sums, n);
	}
	if (w->chips == CAPSOUND_PSG_SN) {
		arcStreamMix(&beeps[0], sums, n);
		arcStreamMix(&beeps[1], sums, n);
	} else if (!speaks() && !opm() && !bare()) {
		arcStreamMix(&tones[1], sums, n);
	}
	if (opn()) {
		arcStreamMix(&fm[0], sums, n);
		arcStreamMix(&fm[1], sums, n);
	}
	if (w->also) {
		oki6295To(&s->oki, &w->voices, arcCycles(&s->okiClock, ticks), &spoken);
		arcStreamMix(&spoken, sums, n);
		oki6295Frame(&s->oki, arcClockFrame(&s->okiClock, ticks));
	}
	if (w->pair) {
		arcDacTo(&s->dac, pairSteps(), (int64_t) ticks, &said);
		arcStreamMix(&said, sums, n);
		arcDacFrame(&s->dac, (int64_t) ticks);
		s->edge -= (int64_t) ticks, s->due -= s->due == INT64_MAX ? 0 : (int64_t) ticks;
	}
	if (w->heard) {
		w->heard(ticks, sums, n);
	}
	int64_t const cycles = arcClockFrame(&s->clock, ticks), clocks = arcClockFrame(&s->chipClock, ticks);
	if (w->hertz) {
		arcZ80Frame(&s->cpu, cycles);
	}
	if (speaks()) {
		oki6295Frame(&s->oki, clocks);
	}
	if (opm()) {
		ym2151Frame(&s->opm, clocks);
	}
	for (unsigned i = 0; i < 2 && !speaks() && !opm() && !bare(); i++) {
		if (opn()) {
			ym2203Frame(&s->opn[i], clocks);
		} else if (!i || w->chips == CAPSOUND_PSG) {
			psgFrame(&s->psg[i], clocks);
		}
		if (w->chips == CAPSOUND_PSG_SN) {
			snFrame(&s->sn[i], clocks);
		}
	}
	pins();
	return n;
}

void capSoundLoaded(void) {
	uint64_t const rests[3] = { s->clock.rest, s->chipClock.rest, s->okiClock.rest };
	s->okiLow &= 1;
	clocksSet();
	s->clock.rest = rests[0] % base, s->chipClock.rest = rests[1] % (speaks() ? base * okiClocks() : base), s->okiClock.rest = rests[2] % (base * alsoClocks());
	s->askRest = w->every && s->askRest >= 0 ? s->askRest % (int64_t) w->of : 0;
	s->full &= 1;
	if (w->hertz) {
		arcZ80Loaded(&s->cpu);
		int64_t const longest = w->every ? (int64_t) (w->every / w->of) + 1 : 0;
		s->cpu.event = !w->every ? INT64_MAX : s->cpu.event < -ARC_Z80_LATE || s->cpu.event > longest ? longest : s->cpu.event;
	}
	if (speaks() || w->also) {
		oki6295Loaded(&s->oki);
		arcStreamLoaded(&spoken);
	}
	if (w->pair) {
		int64_t const least = -(int64_t) (ARC_Z80_LATE * base / w->hertz);
		arcDacLoaded(&s->dac, pairSteps());
		msm5205Loaded(&s->msm[0]);
		msm5205Loaded(&s->msm[1]);
		arcStreamLoaded(&said);
		s->vck &= 1, s->second &= 1, s->off &= 3;
		s->edge = s->edge < least || s->edge > clocksOf(48) ? clocksOf(48) : s->edge;
		s->due = s->due < least || s->due > clocksOf(6) ? INT64_MAX : s->due;
	}
	if (opm()) {
		ym2151Loaded(&s->opm);
		arcStreamLoaded(&fm[0]);
	}
	for (unsigned i = 0; i < 2 && !speaks() && !opm() && !bare(); i++) {
		if (opn()) {
			ym2203Loaded(&s->opn[i]);
			arcStreamLoaded(&fm[i]);
		} else if (!i || w->chips == CAPSOUND_PSG) {
			psgLoaded(&s->psg[i]);
		}
		if (!i || w->chips != CAPSOUND_PSG_SN) {
			arcStreamLoaded(&tones[i]);
		}
		if (w->chips == CAPSOUND_PSG_SN) {
			snLoaded(&s->sn[i]);
			arcStreamLoaded(&beeps[i]);
		}
	}
	pins();
}

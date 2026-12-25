/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "smallsound.h"
#include "small.h"
#include "tc8830f.h"
#include "../dac.h"
#include "../k005289.h"
#include "../k051649.h"
#include "../msm5205.h"
#include "../psg.h"
#include "../samples.h"
#include "../sn.h"
#include "../vlm5030.h"
#include "../ym2203.h"
#include "../ym2610.h"
#include "../ym3812.h"
#include "../sega/upd7759.h"

#include "msm6295.h"
#include "opm.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define OPM_NAME(x) smallOpm##x
#include "opm.inc"

struct OkiRom {
	const uint8_t* data;
	uint32_t size;
};
static inline uint8_t okiRom(const struct OkiRom* m, uint32_t address) {
	return address < m->size ? m->data[address] : 0;
}
#define MSM6295_NAME(x) smallOki##x
#define MSM6295_BUS const struct OkiRom
#define MSM6295_ROM(m, s, a) okiRom(m, a)
#include "msm6295.inc"

enum { MUSIC = 1, OTHERS = 2, STREAMS = 4 };  // the FM of a YM2203 or a YM2608; and the second and third output of a PSG, where each goes into the circuit by itself
enum { RATE = 50000 };                // about, for chips that are run in larger steps than their own
enum { OPM_CLOCKS = 64, DAC_CLOCKS = 32, SPEECH_CLOCKS = 8 };  // to a sample
enum { VLM_BANK = 0x10000 };
enum { DRUMS = 0x2000 };
#define DRUMS_CRC 0x23C9E0D8u
enum { ADPCM_CLOCKS = 8, ADPCM_NIBBLE = 96, ADPCM_LEVEL = 8 };
enum { OUTPUTS = 3, SETTINGS = 1 << SMALL_CAPS, WHOLE = 28, PARTS = 16 };  // a filter's part of a level: in 2^-28, on 16 bits behind the point

struct Filter {                       // of a PSG's outputs
	int64_t level[OUTPUTS];
	uint8_t caps[OUTPUTS];
	uint8_t spare[5];
};
struct Adpcm {
	struct Msm5205 chip;
	int32_t level;
	uint8_t have;                     // clocks since it took a nibble
	uint8_t nibble, taken;            // what is at its pins, and that it has taken one since somebody looked
	uint8_t held;                     // its reset pin is high: silence
};
struct Chip {                         // the state of one
	struct ArcClock clock;            // its clocks from the board's ticks
	int64_t at;                       // how far one that doesn't count itself has run
	uint32_t bank, spare;             // of a speech chip's ROM
	struct Filter filter;
	union {
		struct Psg psg;
		struct Sn sn;
		struct Ym2203 opn;
		struct Ym2610 opna;
		struct Opm opm;
		struct Ym3812 opl;
		struct K007232 pcm;
		struct Upd7759 speech;
		struct Vlm5030 vlm;
		struct ArcDac dac;
		struct K051649 scc;
		struct K005289 waves;
		struct Msm6295 oki;
		struct Adpcm adpcm;
		struct Tc8830f adm;
		struct ArcSamples recorded;
	} u;
};
static struct Chip chips[SMALL_CHIPS];
static struct {
	struct ArcClock clock;
	uint8_t muted;
	uint8_t spare[7];
} mix;
static uint32_t switched[16];         // the samples of this frame at which the amplifier was switched off or on
static unsigned switches;
static struct ArcStream* streams;     // STREAMS to a chip
static struct {
	const struct SmallChip* row;
	unsigned count;
	const struct SmallCircuit* circuit;
	struct ArcStream* out[2];         // the circuit's
	uint8_t steps[SMALL_CHIPS];       // of a chip that is run in larger ones
	struct PsgWiring psg[SMALL_CHIPS];
	int32_t levels[SMALL_CHIPS][32];  // of a PSG with another load
	struct K007232Wiring pcm[SMALL_CHIPS];
	struct Upd7759Rom speech[SMALL_CHIPS];
	struct Vlm5030Rom vlm[SMALL_CHIPS];
	struct OkiRom oki[SMALL_CHIPS];
	struct Ym2610Rom opna[SMALL_CHIPS];
	uint8_t* drums;                   // a YM2608's
	struct Tc8830fRom adm[SMALL_CHIPS];
	const uint8_t* proms[SMALL_CHIPS];
	int32_t part[SMALL_CHIPS][SETTINGS];  // of the way that a filtered level goes in a sample
} hw;

static bool filtered(const struct SmallChip* row) {
	return row->ohms > 0;
}

static struct ArcStream* streamOf(unsigned n, unsigned which) {
	return &streams[STREAMS * n + which];
}

static bool has(unsigned n, unsigned which) {
	const struct SmallChip* const row = &hw.row[n];
	bool const psg = row->kind == SMALL_S_PSG || row->kind == SMALL_S_OPN;
	return which == 0 || (which == MUSIC ? row->kind == SMALL_S_OPN || row->kind == SMALL_S_OPNA : psg && row->stream);
}

static double rateOf(unsigned n, unsigned which) {
	const struct SmallChip* const row = &hw.row[n];
	double const hertz = row->hertz;
	switch (row->kind) {
	case SMALL_S_PSG: return hertz / PSG_CLOCKS / hw.steps[n];
	case SMALL_S_SN: return hertz / SN_CLOCKS / hw.steps[n];
	case SMALL_S_OPN: return hertz / (which == MUSIC ? YM2203_FM : YM2203_PSG);
	case SMALL_S_OPNA: return hertz / (which == MUSIC ? YM2610_FM : YM2610_PSG);
	case SMALL_S_OPM: return hertz / OPM_CLOCKS;
	case SMALL_S_OPL: return hertz / YM3812_SAMPLE;
	case SMALL_S_PCM: return hertz / K007232_CLOCKS;
	case SMALL_S_SPEECH: return hertz / SPEECH_CLOCKS;
	case SMALL_S_VLM: return hertz / VLM5030_CLOCKS;
	case SMALL_S_SCC: case SMALL_S_WAVES: return hertz / hw.steps[n];
	case SMALL_S_OKI: return hertz / (row->pin7 ? 132 : 165);
	case SMALL_S_ADPCM: return hertz / ADPCM_CLOCKS;
	case SMALL_S_ADM: return hertz / TC8830F_CLOCKS;
	case SMALL_S_RECORDED: return hertz;
	case SMALL_S_OWN: return hertz / row->clocks;
	default: return hertz / DAC_CLOCKS;
	}
}

// --- Running ---

struct Through {
	struct Filter* filter;
	const int32_t* part;
	unsigned chip;
};

static int32_t outputThrough(const struct Through* t, unsigned output, int32_t level) {
	int64_t* const now = &t->filter->level[output];
	*now += (((int64_t) level * (1 << PARTS) - *now) * t->part[t->filter->caps[output]]) >> WHOLE;
	return (int32_t) (*now >> PARTS);
}

static int32_t allThrough(void* of, const int32_t level[3]) {
	return outputThrough(of, 0, level[0]) + outputThrough(of, 1, level[1]) + outputThrough(of, 2, level[2]);
}

static int32_t allApart(void* of, const int32_t level[3]) {
	const struct Through* const t = of;
	arcStreamAdd(streamOf(t->chip, 0), level[0], level[0]);
	arcStreamAdd(streamOf(t->chip, OTHERS), level[1], level[1]);
	arcStreamAdd(streamOf(t->chip, OTHERS + 1), level[2], level[2]);
	return 0;
}

static void opmTo(struct Chip* c, int64_t clock, const struct SmallChip* row, struct ArcStream* s) {
	static int16_t out[2 * 1024];
	while (c->at < clock) {
		int64_t const some = clock - c->at < OPM_CLOCKS * 1000 ? clock - c->at : OPM_CLOCKS * 1000;
		unsigned const count = smallOpmRun(&c->u.opm, (uint32_t) some, out);
		for (unsigned i = 0; i < count; i++) {
			int32_t const left = out[2 * i + row->swapped], right = out[2 * i + !row->swapped];
			arcStreamAdd(s, row->sides ? left : left + right, row->sides ? right : left + right);
		}
		c->at += some;
	}
}

static void speechTo(struct Chip* c, struct Upd7759Rom* rom, int64_t clock, struct ArcStream* s) {
	struct Upd7759* const u = &c->u.speech;
	rom->bank = c->bank;
	while (c->at + SPEECH_CLOCKS <= clock) {
		int32_t left = SPEECH_CLOCKS;
		while (upd7759Busy(u) && u->left <= left) {
			left -= u->left > 0 ? u->left : 0;
			upd7759StepAlone(u, rom);
		}
		u->left -= upd7759Busy(u) ? left : 0;
		int32_t const level = upd7759Busy(u) ? u->sample * 128 : 0;
		arcStreamAdd(s, level, level);
		c->at += SPEECH_CLOCKS;
	}
}

static void opnaTo(unsigned n, int64_t clock) {
	struct ArcStream* const fm = streamOf(n, MUSIC);
	uint32_t const had = fm->count;
	ym2610To(&chips[n].u.opna, &hw.opna[n], clock, fm, streamOf(n, 0));
	for (uint32_t i = had; !hw.row[n].sides && i < fm->count; i++) {
		fm->left[i] = fm->right[i] = fm->left[i] + fm->right[i];
	}
}

static void okiTo(unsigned n, int64_t clock, struct ArcStream* s) {
	static int32_t out[256];
	struct Chip* const c = &chips[n];
	unsigned const divider = smallOkiDivider(&c->u.oki);
	while (c->at + divider <= clock) {
		int64_t const due = (clock - c->at) / divider;
		unsigned const count = due < 256 ? (unsigned) due : 256;
		smallOkiRun(&hw.oki[n], &c->u.oki, out, count);
		for (unsigned i = 0; i < count; i++) {
			arcStreamAdd(s, out[i], out[i]);
		}
		c->at += (int64_t) count * divider;
	}
}

static void adpcmTo(struct Chip* c, int64_t clock, struct ArcStream* s) {
	struct Adpcm* const a = &c->u.adpcm;
	while (c->at + ADPCM_CLOCKS <= clock) {
		c->at += ADPCM_CLOCKS;
		a->have = (uint8_t) (a->have + ADPCM_CLOCKS);
		if (a->have >= ADPCM_NIBBLE) {
			a->have = 0, a->taken = 1;
			a->level = a->held ? 0 : msm5205Next(&a->chip, a->nibble);
		}
		arcStreamAdd(s, a->level, a->level);
	}
}

static void admTo(struct Chip* c, const struct Tc8830fRom* rom, int64_t clock, struct ArcStream* s) {
	for (; c->at + TC8830F_CLOCKS <= clock; c->at += TC8830F_CLOCKS) {
		int32_t const level = tc8830fStep(&c->u.adm, rom);
		arcStreamAdd(s, level, level);
	}
}

static void recordedTo(struct Chip* c, uint32_t rate, int64_t clock, struct ArcStream* s) {
	if (clock > c->at) {
		arcSamplesTo(&c->u.recorded, (unsigned) (clock - c->at), rate, s);
		c->at = clock;
	}
}

static void streamThrough(struct ArcStream* s, uint32_t from, const struct Through* t, unsigned output) {
	for (uint32_t i = from; i < s->count; i++) {
		s->left[i] = s->right[i] = outputThrough(t, output, s->left[i]);
	}
}

static void opnTo(unsigned n, int64_t clock, struct Through* through) {
	struct Ym2203* const y = &chips[n].u.opn;
	if (hw.row[n].stream) {
		ym2203ToThrough(y, clock, streamOf(n, MUSIC), NULL, allApart, through);
	} else if (filtered(&hw.row[n])) {
		ym2203ToThrough(y, clock, streamOf(n, MUSIC), streamOf(n, 0), allThrough, through);
	} else {
		ym2203To(y, clock, streamOf(n, MUSIC), streamOf(n, 0));
	}
}

static const struct Vlm5030Rom* vlmRom(unsigned n) {  // it reads 64 KB, of which a board can have more
	static struct Vlm5030Rom part;
	const struct Vlm5030Rom* const whole = &hw.vlm[n];
	if (whole->size <= VLM_BANK) {
		return whole;
	}
	part.data = whole->data + chips[n].bank * VLM_BANK % whole->size, part.size = VLM_BANK;
	return &part;
}

static void chipTo(unsigned n, uint64_t ticks) {
	struct Chip* const c = &chips[n];
	const struct SmallChip* const row = &hw.row[n];
	struct ArcStream* const s = streamOf(n, 0);
	int64_t const clock = arcCycles(&c->clock, ticks);
	struct Through through = { &c->filter, hw.part[n], n };
	uint32_t const had = s->count;
	switch (row->kind) {
	case SMALL_S_PSG:
		psgToThrough(&c->u.psg, &hw.psg[n], clock / PSG_CLOCKS, row->stream ? NULL : s, row->stream ? allApart : filtered(row) ? allThrough : NULL, &through);
		break;
	case SMALL_S_SN:
		snTo(&c->u.sn, hw.steps[n], clock / SN_CLOCKS, s);
		if (filtered(row)) {
			streamThrough(s, had, &through, 0);
		}
		break;
	case SMALL_S_OPN: opnTo(n, clock, &through); break;
	case SMALL_S_OPNA: opnaTo(n, clock); break;
	case SMALL_S_OPM: opmTo(c, clock, row, s); break;
	case SMALL_S_OPL: ym3812To(&c->u.opl, clock, s); break;
	case SMALL_S_PCM: k007232To(&c->u.pcm, &hw.pcm[n], clock, s); break;
	case SMALL_S_SPEECH: speechTo(c, &hw.speech[n], clock, s); break;
	case SMALL_S_VLM: vlm5030To(&c->u.vlm, vlmRom(n), clock, s); break;
	case SMALL_S_DAC: arcDacTo(&c->u.dac, DAC_CLOCKS, clock, s); break;
	case SMALL_S_SCC: k051649To(&c->u.scc, hw.steps[n], clock, s); break;
	case SMALL_S_WAVES: k005289To(&c->u.waves, hw.proms[n], hw.steps[n], clock, s); break;
	case SMALL_S_OKI: okiTo(n, clock, s); break;
	case SMALL_S_ADPCM: adpcmTo(c, clock, s); break;
	case SMALL_S_ADM: admTo(c, &hw.adm[n], clock, s); break;
	case SMALL_S_RECORDED: recordedTo(c, row->hertz, clock, s); break;
	case SMALL_S_OWN:
		if (clock > c->at) {
			row->run(s, clock - c->at);
			c->at = clock;
		}
		break;
	default: break;
	}
}

static void circuitChipsTo(uint64_t ticks) {
	for (unsigned n = 0; n < hw.count; n++) {
		if (hw.row[n].stream) {
			chipTo(n, ticks);
		}
	}
}

// --- For the machines ---

static void opnWrite(unsigned n, unsigned port, uint8_t data, int64_t clock) {
	struct Ym2203* const y = &chips[n].u.opn;
	ym2203Write(y, port, data, clock);
	if ((port & 1) && (y->address == 14 || y->address == 15) && hw.row[n].out) {
		hw.row[n].out(y->address & 1, data);
	}
}

static uint8_t opnRead(unsigned n, unsigned port, int64_t clock) {
	struct Ym2203* const y = &chips[n].u.opn;
	bool const pins = (port & 1) && (y->address == 14 || y->address == 15);
	return pins && hw.row[n].in ? hw.row[n].in(y->address & 1) : ym2203Read(y, port, clock);
}

static void speechWrite(unsigned n, unsigned port, uint8_t data) {
	struct Upd7759* const u = &chips[n].u.speech;
	switch (port) {
	case 0: u->fifo = data; break;
	case 1: upd7759Start(u, data); break;
	case 2: upd7759Reset(u, data); break;
	default: chips[n].bank = data; break;
	}
}

static void vlmWrite(unsigned n, unsigned port, uint8_t data) {
	struct Vlm5030* const v = &chips[n].u.vlm;
	switch (port) {
	case 0: vlm5030Data(v, data); break;
	case 1: vlm5030Start(v, vlmRom(n), data); break;
	case 2: vlm5030Reset(v, data); break;
	case 3: vlm5030Vcu(v, data); break;
	default: chips[n].bank = data; break;
	}
}

static void wavesWrite(struct K005289* k, unsigned port, uint8_t data) {
	enum { TAKES = 2, LATCHES = 0x1000 };
	if (port >= LATCHES) {
		k005289Latch(k, port >= 2 * LATCHES, port);
	} else if (port >= TAKES) {
		k005289Take(k, port & 1);
	} else {
		k005289Pins(k, port, data);
	}
}

static void dacWrite(struct ArcDac* d, bool sides, unsigned port, uint8_t data) {
	if (sides) {
		int16_t const level = (int16_t) ((data - 128) * 256);
		arcDacLevels(d, port ? d->level[0] : level, port ? level : d->level[1]);
	} else {
		arcDacWrite(d, data);
	}
}

static void opnaWrite(unsigned n, unsigned port, uint8_t data, int64_t clock) {
	struct Ym2610* const y = &chips[n].u.opna;
	ym2608Write(y, port, data, clock);
	if ((port & 3) == 1 && (y->address == 14 || y->address == 15) && hw.row[n].out) {
		hw.row[n].out(y->address & 1, data);
	}
}

static void asksLook(unsigned n) {
	const struct SmallChip* const row = &hw.row[n];
	int64_t next;
	bool asks;
	if (!row->asks) {
		return;
	}
	switch (row->kind) {
	case SMALL_S_OPN: next = ym2203Next(&chips[n].u.opn), asks = ym2203Irq(&chips[n].u.opn); break;
	case SMALL_S_OPNA: next = ym2610Next(&chips[n].u.opna), asks = ym2610Irq(&chips[n].u.opna); break;
	default: next = ym3812Next(&chips[n].u.opl), asks = ym3812Irq(&chips[n].u.opl); break;
	}
	smallAlarm(SMALL_ALARM_CHIP, next < INT64_MAX ? (int64_t) arcTicks(&chips[n].clock, next) : SMALL_NEVER);
	row->asks(asks);
}

void smallSoundAlarm(void) {
	for (unsigned n = 0; n < hw.count; n++) {
		if (hw.row[n].asks) {
			chipTo(n, smallNow());
			asksLook(n);
		}
	}
}

void smallSoundWrite(unsigned n, unsigned port, uint8_t data) {
	struct Chip* const c = &chips[n];
	uint64_t const now = smallNow();
	chipTo(n, now);
	switch (hw.row[n].kind) {
	case SMALL_S_PSG:
		if (port & 1) {
			psgWrite(&c->u.psg, &hw.psg[n], data);
		} else {
			psgAddress(&c->u.psg, data);
		}
		break;
	case SMALL_S_SN: snWrite(&c->u.sn, data); break;
	case SMALL_S_OPN:
		opnWrite(n, port, data, arcCycles(&c->clock, now));
		asksLook(n);
		break;
	case SMALL_S_OPNA:
		opnaWrite(n, port, data, arcCycles(&c->clock, now));
		asksLook(n);
		break;
	case SMALL_S_OPM:
		if (port & 1) {
			smallOpmWrite(&c->u.opm, data);
		} else {
			smallOpmAddress(&c->u.opm, data);
		}
		break;
	case SMALL_S_OPL:
		ym3812Write(&c->u.opl, port, data);
		asksLook(n);
		break;
	case SMALL_S_PCM:
		k007232Write(&c->u.pcm, &hw.pcm[n], port, data);
		if (port == K007232_PINS && hw.row[n].out) {
			hw.row[n].out(0, data);
		}
		break;
	case SMALL_S_SPEECH: speechWrite(n, port, data); break;
	case SMALL_S_VLM: vlmWrite(n, port, data); break;
	case SMALL_S_DAC: dacWrite(&c->u.dac, hw.row[n].sides, port, data); break;
	case SMALL_S_SCC: k051649Write(&c->u.scc, (uint8_t) port, data); break;
	case SMALL_S_WAVES: wavesWrite(&c->u.waves, port, data); break;
	case SMALL_S_OKI: smallOkiWrite(&hw.oki[n], &c->u.oki, data); break;
	case SMALL_S_ADPCM:
		c->u.adpcm.nibble = data & 15, c->u.adpcm.held = data >> 7;
		if (data >> 7) {
			msm5205Reset(&c->u.adpcm.chip);
		}
		break;
	case SMALL_S_ADM:
		if (port) {
			tc8830fReset(&c->u.adm, &hw.adm[n]);
		} else {
			tc8830fWrite(&c->u.adm, &hw.adm[n], data);
		}
		break;
	case SMALL_S_RECORDED:
		if (data == SMALL_SILENT) {
			arcSampleStop(&c->u.recorded, port);
		} else {
			arcSampleStart(&c->u.recorded, port, data & ~(unsigned) SMALL_AGAIN, data & SMALL_AGAIN);
		}
		break;
	default: break;
	}
}

uint8_t smallSoundRead(unsigned n, unsigned port) {
	struct Chip* const c = &chips[n];
	uint64_t const now = smallNow();
	int64_t const clock = arcCycles(&c->clock, now);
	chipTo(n, now);
	switch (hw.row[n].kind) {
	case SMALL_S_PSG: return psgRead(&c->u.psg, &hw.psg[n]);
	case SMALL_S_OPN: return opnRead(n, port, clock);
	case SMALL_S_OPNA: return ym2608Read(&c->u.opna, port, clock);
	case SMALL_S_OPM: return smallOpmStatus(&c->u.opm, (uint32_t) (clock > c->at ? clock - c->at : 0));
	case SMALL_S_OPL: return ym3812Read(&c->u.opl, port);
	case SMALL_S_PCM: return k007232Read(&c->u.pcm, &hw.pcm[n], port);
	case SMALL_S_SPEECH: return upd7759Busy(&c->u.speech);
	case SMALL_S_VLM: return c->u.vlm.busy;
	case SMALL_S_SCC: return k051649Read(&c->u.scc, (uint8_t) port);
	case SMALL_S_OKI: return smallOkiRead(&c->u.oki);
	case SMALL_S_RECORDED: return arcSamplePlaying(&c->u.recorded, port);
	case SMALL_S_ADPCM: {
		uint8_t const taken = c->u.adpcm.taken;
		c->u.adpcm.taken = 0;
		return taken;
	}
	default: return 0;
	}
}

void smallSoundTo(unsigned n) {
	chipTo(n, smallNow());
}

void smallSoundVolume(unsigned n, unsigned voice, uint8_t first, uint8_t second) {
	chipTo(n, smallNow());
	k007232Volume(&chips[n].u.pcm, voice, first, second);
}

void smallSoundBanks(unsigned n, unsigned first, unsigned second) {
	chipTo(n, smallNow());
	k007232Banks(&chips[n].u.pcm, first, second);
}

void smallSoundFilter(unsigned n, unsigned output, unsigned caps) {
	if (chips[n].filter.caps[output] != (caps & (SETTINGS - 1))) {
		chipTo(n, smallNow());
		chips[n].filter.caps[output] = (uint8_t) (caps & (SETTINGS - 1));
	}
}

void smallSoundNode(int node, uint8_t data) {
	arcDiscreteWrite(smallNow(), node, data);
}

void smallSoundMute(bool mute) {
	enum { MOST = sizeof(switched) / sizeof(switched[0]) };
	if (mix.muted == mute) {
		return;
	}
	mix.muted = mute;
	if (switches < MOST) {
		switched[switches++] = (uint32_t) arcCycles(&mix.clock, smallNow());
	} else {
		switches--;  // (this and the last one before it: there and back)
	}
}

// --- Loading ---

static bool samples(const char* tag, const uint8_t** data, uint32_t* size) {
	const struct ArcMemory* const m = tag ? arcMemory(tag) : NULL;
	*data = m ? m->data : NULL, *size = m ? (uint32_t) m->size : 0;
	return m && m->size > 0;
}

static uint8_t stepsOf(uint32_t hertz, unsigned clocks) {
	uint32_t const steps = (hertz / clocks + RATE / 2) / RATE;
	return (uint8_t) (steps ? steps : 1);
}

static int32_t partOf(double seconds, double rate) {
	return (int32_t) ((seconds > 0 ? 1 - exp(-1 / (seconds * rate)) : 1) * (1 << WHOLE) + 0.5);
}

static void filterSet(unsigned n) {
	const struct SmallChip* const row = &hw.row[n];
	for (unsigned caps = 0; caps < SETTINGS; caps++) {
		double farads = 0;
		for (unsigned i = 0; i < SMALL_CAPS; i++) {
			farads += caps >> i & 1 ? row->farads[i] : 0;
		}
		hw.part[n][caps] = partOf(row->ohms * farads, rateOf(n, 0));
	}
}

static bool chipLoad(unsigned n) {
	const struct SmallChip* const row = &hw.row[n];
	switch (row->kind) {
	case SMALL_S_PSG:
		hw.steps[n] = row->fine ? 1 : stepsOf(row->hertz, PSG_CLOCKS);
		hw.psg[n] = (struct PsgWiring) { .tied = row->tied, .steps = hw.steps[n], .in = row->in, .out = row->out, .levels = row->load ? hw.levels[n] : NULL };
		if (row->curve) {
			psgCurveAt(hw.levels[n], row->load);
		} else {
			psgLevelsAt(hw.levels[n], false, row->load ? row->load : 1000);
		}
		return true;
	case SMALL_S_SN:
		hw.steps[n] = stepsOf(row->hertz, SN_CLOCKS);
		return true;
	case SMALL_S_PCM:
		hw.pcm[n].tied = !row->sides;
		return samples(row->rom, &hw.pcm[n].rom, &hw.pcm[n].size) && !(hw.pcm[n].size & (hw.pcm[n].size - 1));
	case SMALL_S_SPEECH: return samples(row->rom, &hw.speech[n].data, &hw.speech[n].size);
	case SMALL_S_VLM:
		if (!row->rom) {
			return true;
		}
		if (!samples(row->rom, &hw.vlm[n].data, &hw.vlm[n].size)) {
			return false;
		}
		hw.vlm[n].size = row->most && row->most < hw.vlm[n].size ? row->most : hw.vlm[n].size;
		return true;
	case SMALL_S_SCC:
		hw.steps[n] = stepsOf(row->hertz, 1);
		return true;
	case SMALL_S_WAVES: {
		uint32_t size;
		hw.steps[n] = stepsOf(row->hertz, 1);
		return samples(row->rom, &hw.proms[n], &size) && size >= K005289_VOICES * K005289_PROM;
	}
	case SMALL_S_OKI: return samples(row->rom, &hw.oki[n].data, &hw.oki[n].size);
	case SMALL_S_OPNA:
		hw.drums = hw.drums ? hw.drums : arcChipFile("ym2608", DRUMS_CRC, DRUMS);
		hw.opna[n].a = hw.drums, hw.opna[n].aSize = hw.drums ? DRUMS : 0;
		return samples(row->rom, &hw.opna[n].b, &hw.opna[n].bSize);
	case SMALL_S_ADM: return samples(row->rom, &hw.adm[n].data, &hw.adm[n].size) && hw.adm[n].size > 0xFF && !(hw.adm[n].size & (hw.adm[n].size - 1));
	default: return true;
	}
}

static bool circuitLoad(const struct SmallCircuit* circuit) {
	char why[128];
	hw.circuit = circuit;
	if (!arcDiscreteLoad(circuit->nodes, smallHw.hertz, circuitChipsTo, why, sizeof(why))) {
		return false;
	}
	hw.out[0] = arcDiscreteOutput(0, arcOutput.soundRate, circuit->gain);
	hw.out[1] = circuit->sides ? arcDiscreteOutput(1, arcOutput.soundRate, circuit->gain) : NULL;
	return true;
}

void smallSoundMemory(unsigned n, const uint8_t* data, uint32_t size) {
	hw.vlm[n].data = data, hw.vlm[n].size = size;
}

bool smallSoundLoad(const struct SmallChip* row, const struct SmallCircuit* circuit, double rate, char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	switches = 0;
	hw.row = row;
	while (row[hw.count].kind != SMALL_S_END) {
		hw.count++;
	}
	streams = calloc(STREAMS * SMALL_CHIPS, sizeof(streams[0]));
	bool good = streams != NULL && hw.count > 0;
	for (unsigned n = 0; good && n < hw.count; n++) {
		good = chipLoad(n);
		filterSet(n);
	}
	if (!good) {
		return false;
	}
	for (unsigned n = 0; n < hw.count; n++) {
		if (row[n].kind == SMALL_S_RECORDED) {
			arcSamplesLoad(row[n].rom, row[n].names, problem, size);
		}
	}
	arcOutput.soundRate = rate > 0 ? rate : rateOf(0, 0);
	arcStatePart(chips, hw.count * sizeof(chips[0]), NULL);
	arcStatePart(&mix, sizeof(mix), NULL);
	for (unsigned n = 0; n < hw.count; n++) {
		for (unsigned which = 0; which < STREAMS; which++) {
			if (has(n, which)) {
				arcStreamPart(streamOf(n, which));
			}
		}
	}
	return !circuit || circuitLoad(circuit);
}

void smallSoundUnload(void) {
	for (unsigned n = 0; n < hw.count; n++) {
		if (hw.row[n].kind == SMALL_S_RECORDED) {
			arcSamplesFree();
		}
	}
	hw.count = 0;
	free(hw.drums);
	hw.drums = NULL;
	free(streams);
	streams = NULL;
}

static void clocksSet(void) {
	for (unsigned n = 0; n < hw.count; n++) {
		chips[n].clock.hertz = hw.row[n].hertz, chips[n].clock.base = smallHw.hertz;
	}
	// (In thousandths of a sample, for rates that aren't whole)
	mix.clock.hertz = (uint64_t) (arcOutput.soundRate * 1000 + 0.5), mix.clock.base = (uint64_t) smallHw.hertz * 1000;
}

static void chipPower(unsigned n) {
	struct Chip* const c = &chips[n];
	switch (hw.row[n].kind) {
	case SMALL_S_PSG: psgPower(&c->u.psg); break;
	case SMALL_S_SN: snPower(&c->u.sn); break;
	case SMALL_S_OPN: ym2203Power(&c->u.opn); break;
	case SMALL_S_OPNA: ym2608Power(&c->u.opna); break;
	case SMALL_S_OPM:
		smallOpmPower(&c->u.opm);
		smallOpmReset(&c->u.opm);
		break;
	case SMALL_S_OPL: ym3812Power(&c->u.opl); break;
	case SMALL_S_PCM: k007232Power(&c->u.pcm); break;
	case SMALL_S_SPEECH: upd7759Power(&c->u.speech); break;
	case SMALL_S_VLM: vlm5030Power(&c->u.vlm); break;
	case SMALL_S_DAC: arcDacPower(&c->u.dac); break;
	case SMALL_S_SCC: k051649Power(&c->u.scc); break;
	case SMALL_S_WAVES: k005289Power(&c->u.waves); break;
	case SMALL_S_OKI: smallOkiPower(&c->u.oki, hw.row[n].pin7); break;
	case SMALL_S_ADM: tc8830fReset(&c->u.adm, &hw.adm[n]); break;
	case SMALL_S_RECORDED: arcSamplesPower(&c->u.recorded); break;
	default: break;
	}
}

static double levelOf(unsigned n, unsigned which) {
	const struct SmallChip* const row = &hw.row[n];
	enum { OKI_LEVEL = 16 };
	// (A PSG's channel is as loud here as two in MAME. And MAME has three that are tied at 3 when all are at their loudest: here they are 0.4.)
	double const gain = row->tied ? row->gain * 7.48 : row->kind == SMALL_S_PSG && !row->load ? row->gain / 2 : row->kind == SMALL_S_OKI ? row->gain * OKI_LEVEL
		: row->kind == SMALL_S_ADPCM ? row->gain * ADPCM_LEVEL : row->kind == SMALL_S_OPNA ? row->gain * 2 / 3 : row->gain;
	return which == MUSIC ? row->music : gain;
}

void smallSoundPower(void) {
	memset(chips, 0, sizeof(chips));
	memset(&mix, 0, sizeof(mix));
	switches = 0;
	clocksSet();
	for (unsigned n = 0; n < hw.count; n++) {
		uint8_t const stream = hw.row[n].stream;
		chipPower(n);
		memset(chips[n].filter.caps, hw.row[n].filtered, OUTPUTS);
		for (unsigned which = 0; which < STREAMS; which++) {
			double const rate = rateOf(n, which);
			arcStreamSet(streamOf(n, which), rate, arcOutput.soundRate, levelOf(n, which));
			if (stream && has(n, which)) {
				arcDiscreteStream(stream - 1 + (which == MUSIC ? OUTPUTS : which ? which - OTHERS + 1 : 0), streamOf(n, which), rate, levelOf(n, which));
			}
		}
	}
	if (hw.circuit) {
		arcDiscretePower();
	}
}

static void framed(unsigned n, uint64_t ticks) {
	struct Chip* const c = &chips[n];
	int64_t const clocks = arcClockFrame(&c->clock, ticks);
	switch (hw.row[n].kind) {
	case SMALL_S_PSG: case SMALL_S_SN: {
		// (Clocks that don't make a step go to the next frame's.)
		int64_t const step = hw.row[n].kind == SMALL_S_PSG ? PSG_CLOCKS : SN_CLOCKS;
		c->clock.rest += (uint64_t) (clocks % step) * c->clock.base;
		if (step == PSG_CLOCKS) {
			psgFrame(&c->u.psg, clocks / step);
		} else {
			snFrame(&c->u.sn, clocks / step);
		}
		break;
	}
	case SMALL_S_OPN: ym2203Frame(&c->u.opn, clocks); break;
	case SMALL_S_OPNA: ym2610Frame(&c->u.opna, clocks); break;
	case SMALL_S_OPL: ym3812Frame(&c->u.opl, clocks); break;
	case SMALL_S_PCM: k007232Frame(&c->u.pcm, clocks); break;
	case SMALL_S_VLM: vlm5030Frame(&c->u.vlm, clocks); break;
	case SMALL_S_DAC: arcDacFrame(&c->u.dac, clocks); break;
	case SMALL_S_SCC: k051649Frame(&c->u.scc, clocks); break;
	case SMALL_S_WAVES: k005289Frame(&c->u.waves, clocks); break;
	default: c->at -= clocks; break;
	}
}

static void circuitMix(uint64_t ticks, int32_t* sums, unsigned count) {
	arcDiscreteFrame(ticks);
	if (hw.circuit->sides) {
		memset(hw.out[0]->left, 0, hw.out[0]->count * sizeof(hw.out[0]->left[0]));
		memset(hw.out[1]->right, 0, hw.out[1]->count * sizeof(hw.out[1]->right[0]));
		arcStreamMix(hw.out[1], sums, count);
	}
	arcStreamMix(hw.out[0], sums, count);
}

// What the amplifier lets through
static void mute(int32_t* sums, unsigned count) {
	bool off = mix.muted ^ (switches & 1);
	unsigned from = 0;
	for (unsigned i = 0; i <= switches; i++) {
		unsigned const to = i < switches && switched[i] < count ? switched[i] : count;
		if (off && to > from) {
			memset(sums + 2 * from, 0, 2 * (to - from) * sizeof(sums[0]));
		}
		from = to > from ? to : from, off = !off;
	}
	switches = 0;
}

unsigned smallSoundFrame(uint64_t ticks, int32_t* sums) {
	int64_t const due = arcClockFrame(&mix.clock, ticks);
	unsigned const count = due < ARC_SOUND_MAX ? (unsigned) due : ARC_SOUND_MAX;
	for (unsigned n = 0; n < hw.count; n++) {
		chipTo(n, ticks);
	}
	if (hw.circuit) {
		circuitMix(ticks, sums, count);
	}
	for (unsigned n = 0; n < hw.count; n++) {
		for (unsigned which = 0; which < STREAMS; which++) {
			if (has(n, which) && !hw.row[n].stream) {
				arcStreamMix(streamOf(n, which), sums, count);
			}
		}
		framed(n, ticks);
	}
	mute(sums, count);
	return count;
}

static void chipLoaded(unsigned n) {
	struct Chip* const c = &chips[n];
	switch (hw.row[n].kind) {
	case SMALL_S_PSG: psgLoaded(&c->u.psg); break;
	case SMALL_S_SN: snLoaded(&c->u.sn); break;
	case SMALL_S_OPN: ym2203Loaded(&c->u.opn); break;
	case SMALL_S_OPNA: ym2610Loaded(&c->u.opna); break;
	case SMALL_S_OPM: smallOpmLoaded(&c->u.opm); break;
	case SMALL_S_OPL: ym3812Loaded(&c->u.opl); break;
	case SMALL_S_PCM: k007232Loaded(&c->u.pcm); break;
	case SMALL_S_SPEECH: upd7759Loaded(&c->u.speech); break;
	case SMALL_S_VLM: vlm5030Loaded(&c->u.vlm); break;
	case SMALL_S_DAC: arcDacLoaded(&c->u.dac, DAC_CLOCKS); break;
	case SMALL_S_SCC: k051649Loaded(&c->u.scc); break;
	case SMALL_S_WAVES: k005289Loaded(&c->u.waves); break;
	case SMALL_S_OKI: smallOkiLoaded(&c->u.oki); break;
	case SMALL_S_ADPCM: msm5205Loaded(&c->u.adpcm.chip); break;
	case SMALL_S_ADM: tc8830fLoaded(&c->u.adm); break;
	default: break;
	}
}

void smallSoundLoaded(void) {
	clocksSet();
	mix.clock.rest %= mix.clock.base;
	mix.muted &= 1, switches = 0;
	if (hw.circuit) {
		arcStreamLoaded(hw.out[0]);
		if (hw.out[1]) {
			arcStreamLoaded(hw.out[1]);
		}
	}
	for (unsigned n = 0; n < hw.count; n++) {
		struct Chip* const c = &chips[n];
		c->clock.rest %= c->clock.base * SN_CLOCKS;
		c->at = c->at < -100000 || c->at > 1000000 ? 0 : c->at;
		for (unsigned i = 0; i < OUTPUTS; i++) {
			c->filter.caps[i] &= SETTINGS - 1;
			c->filter.level[i] = c->filter.level[i] >> (PARTS + 18) == c->filter.level[i] >> 63 ? c->filter.level[i] : 0;
		}
		chipLoaded(n);
		for (unsigned which = 0; which < STREAMS; which++) {
			arcStreamLoaded(streamOf(n, which));
		}
	}
}

/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's edevices/fantland.cpp (BSD-3-Clause). */

// Electronic Devices' boards with a V30, a V20 or an 8088, of 1989 and the years after: nothing but objects of 16 by 16 dots, up to 1,024 of them, placed
// by way of lists of offsets. A second processor makes the sound: with a YM2151 and a DAC, with a YM2151 alone, with a YM3526 and two SN76489As, or with
// four MSM5205s.

#include "fantland.h"
#include "../cpu8088.h"
#include "../cpunec.h"
#include "../dac.h"
#include "../msm5205.h"
#include "../sn.h"
#include "../tiles.h"
#include "../ym2151.h"
#include "../ym3526.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 216000000,
	RAM = 0x8000, OBJECTS = 0x2800, OFFSETS = 0x10000, SHADES = 0x200, SOUND_RAM = 0x2000, COLORS = 256, LISTED = 0x400,
	TILE = 16, TILE_BYTES = TILE * TILE * 6 / 8, MOST_WIDE = 352, MOST_HIGH = 256,
	DAC_CLOCKS = 128, SN_STEPS = 4, ASKS_HERTZ = 8000, VOICES = 4, NUMBER = 0x80 / 4,  // of the interrupt
};
enum Kind { FANTLAND, GALAXYGN, WHEELRUN, BORNTOFI };
static const struct Machine {
	const char* name;
	enum Kind kind;
	uint32_t mainHertz, soundHertz, chipHertz;
	uint16_t width, height, frames, samples;
} machines[] = {
	{ "fantland", FANTLAND, 8000000, 8000000, 4000000, 352, 256, 60, 800 }, { "galaxygn", GALAXYGN, 8000000, 7995500, 3000000, 352, 256, 60, 800 },
	{ "wheelrun", WHEELRUN, 6000000, 3500000, 3500000, 256, 224, 60, 800 }, { "borntofi", BORNTOFI, 8000000, 6144000, 384000, 352, 256, 54, 888 },
};

static struct {
	struct ArcNec nec;                             // the main processor, but GALAXYGN's sound processor
	struct Arc8088 intel;                          // the other one
	struct ArcZ80 z80;                             // WHEELRUN's instead of that
	struct ArcClock clock, soundClock, chipClock;  // chipClock: the YM's, or in WHEELRUN's case the YM3526's
	struct ArcClock partClock;                     // the DAC's steps, the SN76489As', or the voices' samples
	struct Ym2151 opm;
	struct Ym3526 opl;
	struct Sn sn[2];
	struct ArcDac dac;
	struct Voice {
		uint32_t from, to;                         // nibbles
		struct Msm5205 chip;
		uint16_t at;                               // how many it has had
		int16_t level;
		uint8_t on;
		uint8_t spare[3];
	} voice[VOICES];
	int64_t voicesAt;
	uint8_t ram[RAM], objects[OBJECTS], offsets[OFFSETS], shades[2 * SHADES], soundRam[SOUND_RAM];
	uint8_t enable, latch;
	uint8_t late;
	uint8_t ball[2];                               // what the trackballs' inputs show
	int8_t turns[2][2];                            // and how far they have yet to go
	uint8_t seen[2];                               // where the second one was
	uint8_t spare[5];
} board;
static struct {
	const struct Machine* is;
	const uint32_t *port[4], *controls, *gun[4], *stick[2], *ball[2], *turn[2][2];
	const struct ArcMemory* samples;
	struct ArcTiles tiles;
	uint32_t ticks;                                // to a frame
	uint16_t pens[4][64];
} hw;
static struct ArcNecBus necBus;
static struct Arc8088Bus intelBus;
static struct ArcZ80Bus z80Bus;
static struct ArcStream notes, tones[2], speaker;

// --- The sound ---

static uint64_t soundNow(void) {
	enum Kind const kind = hw.is->kind;
	return arcTicks(&board.soundClock, kind == GALAXYGN ? arcNecNow() : kind == WHEELRUN ? arcZ80Now() : board.intel.clock);
}

static void soundTo(uint64_t ticks) {
	int64_t const clock = arcCycles(&board.soundClock, ticks);
	switch (hw.is->kind) {
	case GALAXYGN: arcNecRun(&board.nec, &necBus, clock); break;
	case WHEELRUN: arcZ80Run(&board.z80, &z80Bus, clock); break;
	default: arc8088Run(&board.intel, &intelBus, clock); break;
	}
}

static void chipTo(uint64_t ticks) {
	int64_t const clock = arcCycles(&board.chipClock, ticks);
	if (hw.is->kind == WHEELRUN) {
		ym3526To(&board.opl, clock, &notes);
	} else {
		ym2151ToOne(&board.opm, clock, &notes);
	}
}

static void chipLine(uint64_t ticks) {             // its interrupt, and when it may next change
	int64_t const clock = arcCycles(&board.chipClock, ticks);
	if (hw.is->kind == GALAXYGN) {
		int64_t const next = ym2151Next(&board.opm);
		board.nec.irq = ym2151Irq(&board.opm, clock);
		board.nec.event = next == INT64_MAX ? next : arcCycleFrom(&board.soundClock, (int64_t) arcTicks(&board.chipClock, next));
	} else {
		int64_t const next = ym3526Next(&board.opl);
		board.z80.irq = ym3526Irq(&board.opl);
		board.z80.event = next == INT64_MAX ? next : arcCycleFrom(&board.soundClock, (int64_t) arcTicks(&board.chipClock, next));
	}
}

static void chipEvent(int64_t now) {
	uint64_t const ticks = arcTicks(&board.soundClock, now);
	chipTo(ticks);
	chipLine(ticks);
}

static void soundAsked(int64_t now) {              // FANTLAND: 8,000 times a second
	(void) now;
	board.intel.irq = 1;
	board.intel.event += hw.is->soundHertz / ASKS_HERTZ;
}

static uint8_t soundTaken(void) {
	if (hw.is->kind == FANTLAND) {
		board.intel.irq = 0;
	}
	return NUMBER;
}

static uint8_t soundIn(uint16_t port) {
	if (port == 0x80) {
		return board.latch;
	}
	return (port & 0xFFFE) == 0x100 ? ym2151Read(&board.opm, port & 1, arcCycles(&board.chipClock, soundNow())) : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	if ((port & 0xFFFE) == 0x100) {
		uint64_t const now = soundNow();
		chipTo(now);
		ym2151Write(&board.opm, port & 1, data);
		if (hw.is->kind == GALAXYGN) {
			chipLine(now);
		}
	} else if (port == 0x180 && hw.is->kind == FANTLAND) {
		arcDacTo(&board.dac, DAC_CLOCKS, board.intel.clock, &speaker);
		arcDacWrite(&board.dac, data);
	}
}

static uint16_t necSoundIn(uint16_t port, uint16_t mask) {
	(void) mask;
	return soundIn(port);
}

static void necSoundOut(uint16_t port, uint16_t data, uint16_t mask) {
	(void) mask;
	soundOut(port, (uint8_t) data);
}

static uint8_t zero(uint32_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint32_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint16_t necZero(uint32_t at, uint16_t mask) {
	(void) at, (void) mask;
	return 0;
}

static void necNowhere(uint32_t at, uint16_t data, uint16_t mask) {
	(void) at, (void) data, (void) mask;
}

// WHEELRUN's
static uint8_t z80Read(uint16_t at) {
	if ((at & 0xFFFE) == 0xA000) {
		chipTo(soundNow());
		return ym3526Read(&board.opl, at & 1);
	}
	return at == 0xD000 ? board.latch : 0;
}

static void z80Write(uint16_t at, uint8_t data) {
	uint64_t const now = soundNow();
	if ((at & 0xFFFE) == 0xA000) {
		chipTo(now);
		ym3526Write(&board.opl, at & 1, data);
		chipLine(now);
	} else if (at == 0xB000 || at == 0xC000) {
		unsigned const n = at == 0xC000;
		snTo(&board.sn[n], SN_STEPS, arcCycles(&board.partClock, now), &tones[n]);
		snWrite(&board.sn[n], data);
	}
}

static uint8_t z80In(uint16_t port) {
	(void) port;
	return 0;
}

static void z80Out(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

// BORNTOFI's four voices, whose recordings play until they are over. (MAME sends the third one out twice, and the fourth one not at all.)
static void voicesTo(int64_t sample) {
	for (; board.voicesAt < sample; board.voicesAt++) {
		int32_t sum = 0;
		for (unsigned i = 0; i < VOICES; i++) {
			struct Voice* const v = &board.voice[i];
			uint32_t const at = v->from + v->at;
			if (v->on && (at >= v->to || at >> 1 >= hw.samples->size)) {
				v->on = 0, v->level = 0;
				msm5205Reset(&v->chip);
			} else if (v->on) {
				v->level = (int16_t) msm5205Next(&v->chip, hw.samples->data[at >> 1] >> (at & 1) * 4 & 15);
				v->at++;
			}
			sum += v->level * 8;
		}
		arcStreamAdd(&speaker, sum, sum);
	}
}

static uint8_t voicesRead(uint32_t at) {
	return at == 0x4000 ? board.latch : 0;
}

static void voicesWrite(uint32_t at, uint8_t data) {
	if (at < 0x4000 || at >= 0x4000 + VOICES * 8) {
		return;
	}
	struct Voice* const v = &board.voice[at >> 3 & 3];
	unsigned const which = at & 7;
	voicesTo(arcCycles(&board.partClock, soundNow()));
	if (which) {
		unsigned const shift = (which - 1) * 4;
		v->from = (v->from & ~(15u << shift)) | (uint32_t) (data >> 4) << shift;
		v->to = (v->to & ~(15u << shift)) | (uint32_t) (data & 15) << shift;
	} else if (!data || data == 3) {
		v->on = data != 0, v->at = 0, v->level = 0;
		msm5205Reset(&v->chip);
	}
}

// --- The main bus ---

static uint64_t mainNow(void) {
	return arcTicks(&board.clock, hw.is->kind == GALAXYGN ? board.intel.clock : arcNecNow());
}

static uint8_t wheel(unsigned player) {            // how fast it is turned: 1 to 7, 4 at rest
	int const by = (int8_t) *hw.turn[player][0] + 4;
	return (uint8_t) (by > 7 ? 7 : by < 1 ? 1 : by);
}

// BORNTOFI's controls, of which a switch says which are there. A trackball's two wires a direction change by turns while it rolls
static uint8_t control(unsigned player) {
	unsigned const which = *hw.controls & 3;
	if (which) {
		return (uint8_t) (which == 2 ? *hw.stick[player] : *hw.port[player]);
	}
	uint8_t to = (uint8_t) ((board.ball[player] & 0x14) | (*hw.ball[player] & 0xC3));
	for (unsigned i = 0; i < 2; i++) {
		uint8_t const first = (uint8_t) (i ? 0x10 : 0x04), second = (uint8_t) (first << 1);
		int8_t* const left = &board.turns[player][i];
		if (*left) {
			bool const was = to & first;
			to ^= first, to |= was == (*left > 0) ? second : 0;
			*left = (int8_t) (*left - (*left > 0 ? 1 : -1));
		}
	}
	board.ball[player] = to;
	return to;
}

static uint8_t portRead(uint32_t at) {
	enum Kind const kind = hw.is->kind;
	unsigned const n = at & 3;
	switch (at & ~3u) {
	case 0xA3000: return kind == FANTLAND ? (uint8_t) (*hw.port[n >> 1] >> (n & 1) * 8) : 0;
	case 0x53000:
		if (kind == FANTLAND) {
			return 0;
		} else if (n < 2 && kind == BORNTOFI) {
			return control(n);
		}
		return n < 2 && kind == WHEELRUN ? (uint8_t) ((*hw.port[n] & ~0x70u) | (unsigned) wheel(n) << 4) : (uint8_t) *hw.port[n];
	case 0x57000: return kind == BORNTOFI ? (uint8_t) *hw.gun[n] : 0;
	default: return 0;
	}
}

static void portWrite(uint32_t at, uint8_t data) {
	enum Kind const kind = hw.is->kind;
	uint32_t const n = at - (kind == FANTLAND ? 0xA3000 : 0x53000);
	if (!n || (n == 1 && kind == BORNTOFI)) {
		board.enable = data;
	} else if (n == 2) {
		soundTo(mainNow());
		board.latch = data;
		if (kind == GALAXYGN) {
			board.nec.nmi = 1;
		} else if (kind == WHEELRUN) {
			board.z80.nmi = 1;
		} else {
			board.intel.nmi = 1;
		}
	}
}

static uint16_t necRead(uint32_t at, uint16_t mask) {
	unsigned const low = mask & 0xFF ? portRead(at) : 0;
	return (uint16_t) (low | (mask & 0xFF00 ? portRead(at | 1) << 8 : 0));
}

static void necWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (mask & 0xFF) {
		portWrite(at, (uint8_t) data);
	}
	if (mask & 0xFF00) {
		portWrite(at | 1, (uint8_t) (data >> 8));
	}
}

// --- The picture ---

static int part(unsigned bits, unsigned sign, unsigned from) {  // a place whose numbers from `from` on are below 0
	int const v = (int) (bits & (2 * sign - 1));
	return v >= (int) from ? v - (int) (2 * sign) : v;
}

static void show(void) {
	static uint16_t dots[MOST_WIDE * MOST_HIGH];
	const uint8_t *const which = board.objects + 0x2000, *const offsets = board.objects + 0x2400;
	bool const small = hw.is->height < 256;
	struct ArcCanvas canvas = { .dots = dots, .width = hw.is->width, .height = hw.is->height };
	uint32_t colors[COLORS];
	arcCanvasStart(&canvas, 0);
	for (unsigned i = 0; i < LISTED; i++) {
		const uint8_t *const o = board.objects + i * 8, *const by = offsets + which[i] * 4;
		unsigned const look = o[1];
		unsigned code = (unsigned) o[2] << 8 | o[3];
		bool flipX = look & 0x20, flipY = look & 0x10;
		int x = o[0] + (look & 0x80 ? 256 : 0), y = o[4] + (look & 0x40 ? 256 : 0);
		if (by[2] & 0x80) {                        // a further list has the offsets, more of the shape's number, and flips
			const uint8_t* const more = board.offsets + (((unsigned) by[2] << 8 | by[3]) & 0x3FFF) * 4;
			unsigned const down = more[0] | (unsigned) more[1] << 8, right = more[2] | (unsigned) more[3] << 8;
			code += down >> 9 & 31;
			flipY ^= down >> 14 & 1, flipX ^= down >> 15;
			x += part(right, 256, 0x180), y += part(down, 256, 256);
		} else {
			x += part(by[0] | (unsigned) by[2] << 8, 256, 0x180), y += part(by[1] | (unsigned) by[3] << 8, 256, 256);
		}
		y = small && y > 0 ? y & 0xFF : part((unsigned) y, 256, 256);
		arcDraw(&canvas, &hw.tiles, code, hw.pens[look & 3], flipX, flipY, part((unsigned) x, 256, 0x180), y);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[2 * i] | (unsigned) board.shades[2 * i + 1] << 8;
		uint32_t shade = 0;
		for (unsigned c = 3; c--;) {
			unsigned const five = raw >> c * 5 & 31;
			shade = shade << 8 | five << 3 | five >> 2;
		}
		colors[i] = shade;
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocks(void) {
	enum Kind const kind = hw.is->kind;
	arcClockSet(&board.clock, hw.is->mainHertz, HERTZ);
	arcClockSet(&board.soundClock, hw.is->soundHertz, HERTZ);
	arcClockSet(&board.chipClock, hw.is->chipHertz, HERTZ);
	arcClockSet(&board.partClock, kind == WHEELRUN ? hw.is->chipHertz / SN_CLOCKS : kind == BORNTOFI ? hw.is->chipHertz / 48 : hw.is->soundHertz, HERTZ);
}

static void stateLoaded(void) {
	struct ArcClock* const all[4] = { &board.clock, &board.soundClock, &board.chipClock, &board.partClock };
	uint64_t rests[4];
	for (unsigned i = 0; i < 4; i++) {
		rests[i] = all[i]->rest;
	}
	clocks();
	for (unsigned i = 0; i < 4; i++) {
		all[i]->rest = rests[i] % HERTZ;
	}
	arcNecLoaded(&board.nec, &necBus);
	arc8088Loaded(&board.intel);
	arcZ80Loaded(&board.z80);
	if (hw.is->kind == FANTLAND && (board.intel.event < -4096 || board.intel.event > (int64_t) hw.is->soundHertz)) {
		board.intel.event = 0;
	}
	ym2151Loaded(&board.opm);
	ym3526Loaded(&board.opl);
	snLoaded(&board.sn[0]);
	snLoaded(&board.sn[1]);
	arcDacLoaded(&board.dac, DAC_CLOCKS);
	arcStreamLoaded(&notes);
	arcStreamLoaded(&tones[0]);
	arcStreamLoaded(&tones[1]);
	arcStreamLoaded(&speaker);
	for (unsigned i = 0; i < VOICES; i++) {
		msm5205Loaded(&board.voice[i].chip);
		board.voice[i].on &= 1;
	}
	board.voicesAt = board.voicesAt < 0 || board.voicesAt > ASKS_HERTZ ? 0 : board.voicesAt;
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static void mainMap(const struct ArcMemory* program) {
	enum Kind const kind = hw.is->kind;
	struct Plain {
		uint32_t start, end;
		uint8_t* data;
		bool ram;
	} const wide[] = {
		{ 0x00000, 0x07FFF, board.ram, true }, { 0x08000, 0x3FFFF, program->data + 0x8000, false }, { 0x40000, 0x7FFFF, program->data, false },
		{ 0xA2000, 0xA23FF, board.shades, true }, { 0xA4000, 0xA67FF, board.objects, true }, { 0xC0000, 0xCFFFF, board.offsets, true },
		{ 0xE0000, 0xFFFFF, program->data + 0xE0000, false },
	}, narrow[] = {
		{ 0x00000, 0x07FFF, board.ram, true }, { kind == WHEELRUN ? 0x30000 : 0x10000, kind == WHEELRUN ? 0x3FFFF : 0x2FFFF, NULL, false },
		{ 0x52000, 0x523FF, board.shades, true }, { 0x54000, 0x567FF, board.objects, true }, { 0x60000, 0x6FFFF, board.offsets, true },
		{ 0x70000, 0x7FFFF, NULL, false }, { 0xF0000, 0xFFFFF, program->data + 0x70000, false },
	};
	for (unsigned i = 0; i < 7; i++) {
		const struct Plain* const p = kind == FANTLAND ? &wide[i] : &narrow[i];
		uint8_t* const data = p->data ? p->data : program->data + p->start;
		if (kind == GALAXYGN) {
			arc8088Map(&intelBus, p->start, p->end, data, p->ram ? data : NULL);
		} else {
			arcNecMap(&necBus, p->start, p->end, data, p->ram ? data : NULL);
		}
	}
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const shapes = arcMemory("gfx1");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.is = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.is;
	}
	hw.samples = arcMemory("adpcm");
	enum Kind const kind = hw.is ? hw.is->kind : FANTLAND;
	if (!hw.is || !program || program->size < (kind == FANTLAND ? 0x100000 : 0x80000) || !sound || sound->size < (kind == FANTLAND || kind == GALAXYGN ? 0x100000 : 0x10000)
			|| !shapes || shapes->size < TILE_BYTES || (kind == BORNTOFI && !hw.samples)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	struct ArcLayout layout = { .width = TILE, .height = TILE, .planes = 6, .count = (uint32_t) (shapes->size / TILE_BYTES), .step = TILE_BYTES * 8, .plane = { 0, 1, 2, 3, 4, 5 } };
	for (unsigned i = 0; i < TILE; i++) {
		layout.x[i] = (i / 4 * 4 + 3 - i % 4) * 6, layout.y[i] = i * TILE * 6;
	}
	if (!arcTilesLoad(&hw.tiles, shapes, &layout)) {
		snprintf(problem, size, "arqCADE can't hold this set's pictures");
		return false;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		hw.pens[i >> 6][i & 63] = (uint16_t) (i & 63 ? i : ARC_CLEAR);
	}
	static const char* const tags[4][4] = {
		{ "a3000", "a3002", "a3000", "a3002" }, { "P1", "P2", "DSW1", "DSW2" }, { "53000", "53001", "53002", "53003" }, { "P1_GUN", "P2_GUN", "DSW", "Controls" },
	};
	static const char *const guns[4] = { "P1-GUN.Y", "P1-GUN.X", "P2-GUN.Y", "P2-GUN.X" }, *const balls[2][2] = { { "P1-TRK.X", "P1-TRK.Y" }, { "P2-TRK.X", "P2-TRK.Y" } };
	for (unsigned i = 0; i < 4; i++) {
		hw.port[i] = arcPort(tags[kind][i]), hw.gun[i] = arcPort(guns[i]);
	}
	for (unsigned i = 0; i < 2; i++) {
		hw.stick[i] = arcPort(i ? "P2_JOY" : "P1_JOY"), hw.ball[i] = arcPort(i ? "P2_TRACK" : "P1_TRACK");
		hw.turn[i][0] = arcPort(kind == WHEELRUN ? i ? "WHEEL1" : "WHEEL0" : balls[i][0]), hw.turn[i][1] = arcPort(balls[i][1]);
	}
	hw.controls = arcPort("Controls");
	hw.ticks = HERTZ / hw.is->frames;

	memset(&necBus, 0, sizeof(necBus));
	memset(&intelBus, 0, sizeof(intelBus));
	memset(&z80Bus, 0, sizeof(z80Bus));
	necBus.kind = kind == FANTLAND ? ARC_V30 : ARC_V20;
	necBus.readOther = necRead, necBus.writeOther = necWrite;
	intelBus.readOther = zero, intelBus.writeOther = nowhere;
	mainMap(program);
	switch (kind) {
	case FANTLAND:
		arc8088Map(&intelBus, 0x00000, 0x01FFF, board.soundRam, board.soundRam);
		arc8088Map(&intelBus, 0x80000, 0x9FFFF, sound->data + 0x80000, NULL);
		arc8088Map(&intelBus, 0xC0000, 0xFFFFF, sound->data + 0xC0000, NULL);
		intelBus.in = soundIn, intelBus.out = soundOut, intelBus.acknowledge = soundTaken, intelBus.event = soundAsked;
		break;
	case GALAXYGN:
		intelBus.readOther = portRead, intelBus.writeOther = portWrite;
		necBus.readOther = necZero, necBus.writeOther = necNowhere;
		arcNecMap(&necBus, 0x00000, 0x01FFF, board.soundRam, board.soundRam);
		arcNecMap(&necBus, 0x80000, 0x9FFFF, sound->data + 0x80000, NULL);
		arcNecMap(&necBus, 0xC0000, 0xFFFFF, sound->data + 0xC0000, NULL);
		necBus.in = necSoundIn, necBus.out = necSoundOut, necBus.vector = soundTaken, necBus.event = chipEvent;
		break;
	case BORNTOFI:
		arc8088Map(&intelBus, 0x00000, 0x003FF, board.soundRam, board.soundRam);
		arc8088Map(&intelBus, 0x08000, 0x0FFFF, sound->data + 0x8000, NULL);
		arc8088Map(&intelBus, 0xF8000, 0xFFFFF, sound->data + 0x8000, NULL);
		intelBus.readOther = voicesRead, intelBus.writeOther = voicesWrite;
		break;
	default:
		arcZ80Map(&z80Bus, 0x0000, 0x7FFF, sound->data, NULL);
		arcZ80Map(&z80Bus, 0x8000, 0x87FF, board.soundRam, board.soundRam);
		z80Bus.readOther = z80Read, z80Bus.writeOther = z80Write, z80Bus.in = z80In, z80Bus.out = z80Out, z80Bus.event = chipEvent;
		break;
	}

	arcOutput.width = hw.is->width, arcOutput.height = hw.is->height;
	arcOutput.frameRate = hw.is->frames;
	arcOutput.soundRate = hw.is->frames * hw.is->samples;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0 };
	arcWatched[1] = (struct ArcWork) { board.objects, OBJECTS, kind == FANTLAND ? 0xA4000 : 0x54000 };
	arcWatched[2] = (struct ArcWork) { board.offsets, OFFSETS, kind == FANTLAND ? 0xC0000 : 0x60000 };
	arcWatched[3] = (struct ArcWork) { board.shades, SHADES, kind == FANTLAND ? 0xA2000 : 0x52000 };
	arcWatched[4] = (struct ArcWork) { board.soundRam, SOUND_RAM, kind == WHEELRUN ? 0x8000 : 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	arcStreamPart(&tones[0]);
	arcStreamPart(&tones[1]);
	arcStreamPart(&speaker);
	return true;
}

// --- Running ---

static void power(void) {
	enum Kind const kind = hw.is->kind;
	double const rate = arcOutput.soundRate;
	memset(&board, 0, sizeof(board));
	clocks();
	arcNecPower(&board.nec, &necBus);
	arc8088Power(&board.intel);
	arcZ80Power(&board.z80);
	if (kind == FANTLAND) {
		board.intel.event = hw.is->soundHertz / ASKS_HERTZ;
	}
	ym2151Power(&board.opm);
	ym3526Power(&board.opl);
	snPower(&board.sn[0]);
	snPower(&board.sn[1]);
	arcDacPower(&board.dac);
	for (unsigned i = 0; i < VOICES; i++) {
		msm5205Reset(&board.voice[i].chip);
	}
	arcStreamSet(&notes, (double) hw.is->chipHertz / (kind == WHEELRUN ? YM3526_SAMPLE : YM2151_SAMPLE), rate, kind == FANTLAND ? 0.35 : 1.0);
	for (unsigned i = 0; i < 2; i++) {
		arcStreamSet(&tones[i], (double) hw.is->chipHertz / SN_CLOCKS / SN_STEPS, rate, 0.75);
	}
	arcStreamSet(&speaker, kind == BORNTOFI ? ASKS_HERTZ : (double) hw.is->soundHertz / DAC_CLOCKS, rate, kind == FANTLAND ? 0.25 : 1.0);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	enum Kind const kind = hw.is->kind;
	unsigned const samples = hw.is->samples;
	uint64_t const ticks = hw.ticks;
	for (unsigned i = 0; i < 4 && kind == BORNTOFI; i++) {
		uint8_t const at = (uint8_t) *hw.turn[i >> 1][i & 1];  // (the first one's is how far it was moved, the second one's where it is)
		board.turns[i >> 1][i & 1] = (int8_t) (i < 2 ? at : at - board.seen[i & 1]);
		if (i >= 2) {
			board.seen[i & 1] = at;
		}
	}
	if (!board.late && board.enable & 8) {
		*(kind == GALAXYGN ? &board.intel.nmi : &board.nec.nmi) = 1;
	}
	board.late = 0;
	int64_t const until = arcCycles(&board.clock, ticks);
	if (kind == GALAXYGN) {
		arc8088Run(&board.intel, &intelBus, until);
	} else {
		arcNecRun(&board.nec, &necBus, until);
	}
	soundTo(ticks);
	show();

	memset(sums, 0, 2 * samples * sizeof(sums[0]));
	int64_t const part = arcCycles(&board.partClock, ticks);
	if (kind != BORNTOFI) {
		chipTo(ticks);
		arcStreamMix(&notes, sums, samples);
	}
	if (kind == FANTLAND) {
		arcDacTo(&board.dac, DAC_CLOCKS, part, &speaker);
		arcStreamMix(&speaker, sums, samples);
	} else if (kind == BORNTOFI) {
		voicesTo(part);
		arcStreamMix(&speaker, sums, samples);
	}
	for (unsigned i = 0; i < 2 && kind == WHEELRUN; i++) {
		snTo(&board.sn[i], SN_STEPS, part, &tones[i]);
		arcStreamMix(&tones[i], sums, samples);
	}
	arcSoundFinish(sums, samples);

	int64_t const clocks = arcClockFrame(&board.clock, ticks), soundClocks = arcClockFrame(&board.soundClock, ticks);
	arcNecFrame(&board.nec, &necBus, kind == GALAXYGN ? soundClocks : clocks);
	if (kind == WHEELRUN) {
		arcZ80Frame(&board.z80, soundClocks);
	} else {
		arc8088Frame(&board.intel, kind == GALAXYGN ? clocks : soundClocks);
	}
	int64_t const chipClocks = arcClockFrame(&board.chipClock, ticks), parts = arcClockFrame(&board.partClock, ticks);
	if (kind == WHEELRUN) {
		ym3526Frame(&board.opl, chipClocks);
		snFrame(&board.sn[0], parts);
		snFrame(&board.sn[1], parts);
	} else if (kind != BORNTOFI) {
		ym2151Frame(&board.opm, chipClocks);
	}
	if (kind == FANTLAND) {
		arcDacFrame(&board.dac, parts);
	} else if (kind == BORNTOFI) {
		board.voicesAt -= parts;
	}
}

static void mode(void) {
}

const struct ArcBoard fantlandBoard = { "Electronic Devices' 8088 and V30 boards", load, unload, power, frame, mode };

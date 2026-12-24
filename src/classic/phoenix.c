/* Copyright (c) Richard Davies, Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's phoenix/phoenix.cpp, phoenix_v.cpp and safarir.cpp (BSD-3-Clause). */

// Boards of 1979 to 1982 with an Intel 8085 (an 8080 on the oldest, a Z80 on copies), two pages of video memory of which one is seen, and two maps of
// characters: the one behind rolls sideways, the one before it stands. Nothing interrupts the program, which waits for the blank by itself.

#include "phoenix.h"
#include "fields.h"
#include "phoenixsound.h"
#include "resnet.h"
#include "../cpu8080.h"
#include "../psg.h"
#include "../samples.h"
#include "../tiles.h"
#include "../tms36xx.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS = 5500000, LINE = 352, LINES = 256, FRAME = LINE * LINES, BLANK = 48 * LINE,  // ticks: dots. The picture's blank comes first
	SAFARI_TICKS = 1500000, SAFARI_FRAME = SAFARI_TICKS / 60, SAFARI_BLANK = SAFARI_FRAME * 48 / 256,
	WIDTH = 256, HEIGHT = 208, COLUMNS = 32, SOUND_RATE = 48000, SOUNDS = 786, SAFARI_SOUNDS = 800,
	PAGE = 0x1000, SAFARI_PAGE = 0x800, TILES = 256, SETS = 64, COLORS = 256, PSG_HERTZ = 2750000, PSG_STEPS = 4, PSG_TICKS = PSG_CLOCKS * TICKS / PSG_HERTZ,
};
enum Kind { PHOENIX, PLEIADS, SURVIVAL, SAFARIR };

static struct {
	struct Arc8080 cpu;
	struct ArcZ80 z80;         // on copies
	struct ArcClock clock, noteClock, noiseClock;
	struct Tms36xx notes;
	struct PhoenixSound noises;
	struct ArcSamples recorded;
	struct Psg psg;
	int64_t samples;           // safarir: how far its recordings have been played this frame
	uint8_t page[2][PAGE];
	uint8_t shown, palette, turned, scroll, question;
	uint8_t guard, serial, last[2], asked;  // survival: what its protection answers, and the players' switches as it hands them on
	uint8_t wrote[2];          // safarir: to its sounds
	uint8_t late;
	uint8_t spare[3];
} board;
static struct {
	enum Kind kind;
	bool isZ80, coins;         // coins: it has more switches for them
	uint32_t ticks, frame, blank, sounds;
	const uint8_t* rom;
	uint32_t romSize;
	const uint32_t *in, *second, *controls, *cabinet, *switches, *more;
	uint8_t device;            // the lines of IN0 that the board answers
	struct ArcTiles behind, before;
	uint16_t pens[2][SETS][4]; // as they are, and with holes
	uint32_t colors[COLORS];
	struct ArcStream* tones;
} hw;
static struct Arc8080Bus bus;
static struct ArcZ80Bus z80Bus;
static struct Tms36xxWiring const phoenixNotes = { 372, 210, { 500, 0, 0, 1050, 0, 0 }, 0 }, pleiadsNotes = { 247, 0, { 330, 330, 0, 330, 0, 330 }, 0 };
static struct ArcStream notes, noises;     // (survival's PSG and safarir's recordings are on the first)

static uint64_t now(void) {
	return arcTicks(&board.clock, hw.isZ80 ? arcZ80Now() : board.cpu.clock);
}

static uint8_t* page(void) {               // the one that the program sees, which is the one that is shown
	return hw.kind == SAFARIR ? board.page[0] + board.shown * SAFARI_PAGE : board.page[board.shown];
}

// --- Picture: as it is at the blank ---

static struct ArcCell behindCell(unsigned column, unsigned row) {
	unsigned const at = row * COLUMNS + column, code = page()[(hw.kind == SAFARIR ? 0x400 : 0x800) + at];
	if (hw.kind == SAFARIR) {              // its colors depend on the place
		unsigned const upper = at & 0x100 ? !!(at & 0xC0) : (at & 0xC0) == 0x80;
		return (struct ArcCell) { code & 0x7F, hw.pens[0][code & 0x80 ? 6 : (at & 4 ? 2 : 1) | upper], false, false };
	}
	return (struct ArcCell) { code, hw.pens[0][code >> 5 | (unsigned) board.palette << 4], false, false };
}

static struct ArcCell beforeCell(unsigned column, unsigned row) {
	unsigned const at = row * COLUMNS + column, code = page()[at];
	if (hw.kind == SAFARIR) {
		return (struct ArcCell) { code & 0x7F, hw.pens[column >= 3][code & 0x80 ? 7 : (~at & 4) | (at >> 1 & 3)], false, false };
	}
	return (struct ArcCell) { code, hw.pens[1][code >> 5 | 8 | (unsigned) board.palette << 4], false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.behind, COLUMNS, COLUMNS, board.scroll, 0, board.turned, board.turned, behindCell);
	arcMap(&canvas, &hw.before, COLUMNS, COLUMNS, 0, 0, board.turned, board.turned, beforeCell);
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Sound ---

static uint8_t psgIn(unsigned port) {
	return port ? board.guard : 0xFF;
}
static struct PsgWiring const wiring = { .steps = PSG_STEPS, .in = psgIn };

static void soundTo(uint64_t ticks) {
	switch (hw.kind) {
	case PHOENIX: case PLEIADS:
		tms36xxTo(&board.notes, hw.kind == PHOENIX ? &phoenixNotes : &pleiadsNotes, arcCycles(&board.noteClock, ticks), &notes);
		phoenixSoundTo(&board.noises, arcCycles(&board.noiseClock, ticks), &noises);
		break;
	case SURVIVAL: psgTo(&board.psg, &wiring, (int64_t) (ticks / PSG_TICKS), &notes); break;
	default: {
		int64_t const to = (int64_t) (ticks * SAFARI_SOUNDS / SAFARI_FRAME);
		arcSamplesTo(&board.recorded, (unsigned) (to > board.samples ? to - board.samples : 0), SOUND_RATE, &notes);
		board.samples = to > board.samples ? to : board.samples;
		break;
	}
	}
}

static void tones(unsigned latch, uint8_t data) {  // phoenix: two squares that a program steers with a voltage each
	int64_t const at = (int64_t) now();
	if (latch) {
		arcDiscreteWrite(at, PHOENIX_1_DATA, data & 0x0F);
		arcDiscreteWrite(at, PHOENIX_1_FILT, data & 0x20);
		arcDiscreteWrite(at, PHOENIX_1_FREQ, data & 0x10);
	} else {
		arcDiscreteWrite(at, PHOENIX_2_DATA, data & 0x0F);
		arcDiscreteWrite(at, PHOENIX_2_FREQ, data >> 4 & 3);
		arcDiscreteWrite(at, PHOENIX_3_EN, data & 0x40);
		arcDiscreteWrite(at, PHOENIX_4_EN, data & 0x80);
	}
}

static void soundWrite(unsigned latch, uint8_t data) {
	if (hw.kind == PLEIADS && data == board.noises.latch[latch]) {
		return;
	}
	soundTo(now());
	if (hw.kind == PHOENIX) {
		tones(latch, data);
		if (latch) {
			tms36xxTune(&board.notes, data >> 6);
			return;
		}
	} else if (latch == 1) {
		tms36xxNote(&board.notes, data >> 6 == 3 ? 2 : data >> 6, data & 0x0F);
	}
	board.noises.latch[latch] = data;
}

static void safariWrite(uint8_t data) {    // which recording a write starts, by what was there before it
	uint8_t const before = board.wrote[0], rising = data & (uint8_t) ~before;
	struct ArcSamples* const s = &board.recorded;
	soundTo(now());
	if (rising == 0x12 || rising == 0x02 || rising == 0x95) {
		arcSampleStart(s, 0, rising == 0x12 ? 0 : rising == 0x02 ? 1 : 8, false);
	}
	if (rising == 0x04 && (data == 0x15 || data == 0x16)) {
		arcSampleStart(s, 1, 2, false);
	}
	if (data == 0x5F && (rising == 0x49 || rising == 0x5F)) {
		arcSampleStart(s, 2, 3, true);
	}
	if (!data || rising == 0x01) {
		arcSampleStop(s, 2);
	}
	if (data == 0x13) {
		if ((rising == 0x13 && before != 0x04) || (rising == 0x01 && before == 0x12)) {
			arcSampleStart(s, 3, 9, false);
		} else if (rising == 0x03 && board.wrote[1] == 0x15 && !arcSamplePlaying(s, 3)) {
			arcSampleStart(s, 3, 4, false);
		}
	}
	if (data == 0x53 && before == 0x55) {
		arcSampleStart(s, 3, 5, false);
	}
	if (data == 0x1F && rising == 0x1F) {
		arcSampleStart(s, 4, 6, false);
	}
	if (data == 0x14 && (rising == 0x14 || rising == 0x04)) {
		arcSampleStart(s, 4, 7, false);
	}
	if (data == 0x07 && rising == 0x07 && !arcSamplePlaying(s, 5)) {
		arcSampleStart(s, 5, 10, false);
	}
	board.wrote[1] = before, board.wrote[0] = data;
}

// --- The processor ---

static void lay(void) {
	uint16_t const start = hw.kind == SAFARIR ? 0x2000 : 0x4000, end = (uint16_t) (start + (hw.kind == SAFARIR ? SAFARI_PAGE : PAGE) - 1);
	arc8080Map(&bus, start, end, page(), page());
	arcZ80Map(&z80Bus, start, end, page(), page());
}

static uint8_t survivalRead(void) {        // its protection hands the switches on two reads late, with four of them changed
	static const uint8_t changed[16] = { 7, 8, 2, 10, 4, 12, 0xFF, 0xFF, 1, 0xFF, 3, 0xFF, 5, 0xFF, 0xFF, 0xFF };
	uint8_t const pressed = (uint8_t) ~(board.turned ? *hw.second : *hw.in), way = pressed >> 4;
	if (board.asked++ == 2) {
		board.asked = 0, board.guard = 0;
		return (uint8_t) ~pressed;
	}
	board.serial = (way >= 2 && way <= 5) || way == 0xA || way == 0xC;
	board.guard = way == 2 || way == 4 ? 0xFE : 0xFF;
	board.last[0] = board.last[1];
	board.last[1] = (uint8_t) ~(changed[way] == 0xFF ? pressed : (pressed & 0xF) | changed[way] << 4);
	return board.last[0];
}

static bool survivalSerial(void) {
	return board.serial;
}

static uint8_t switches(void) {            // with the blank on the highest line
	return (uint8_t) ((*hw.switches & 0x7F) | (now() < hw.blank ? 0 : 0x80));
}

static uint8_t inputs(void) {
	uint8_t const sticks = (uint8_t) *hw.controls, guard = board.question == 0x0C || board.question == 0x30 ? 0 : 8;
	uint8_t const own = (uint8_t) ((board.turned ? sticks >> 4 : sticks & 0xF) << 4 | guard);
	return (uint8_t) ((*hw.in & ~(uint32_t) hw.device) | (own & hw.device));
}

static uint8_t readOther(uint16_t at) {
	if (hw.kind == SAFARIR) {
		return at >= 0x3800 && at < 0x3C00 ? (uint8_t) *hw.in : at >= 0x3C00 && at < 0x4000 ? switches() : 0;
	}
	switch (at >> 10) {
	case 0x5000 >> 10: return hw.coins && at == 0x5000 ? (uint8_t) *hw.more : 0;
	case 0x6800 >> 10:
		if (hw.kind == SURVIVAL && at >= 0x6900 && at < 0x6A00) {
			return psgRead(&board.psg, &wiring);
		}
		return 0;
	case 0x7000 >> 10: return hw.kind == SURVIVAL ? survivalRead() : inputs();
	case 0x7800 >> 10: return switches();
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (hw.kind == SAFARIR) {
		switch (at >> 10) {
		case 0x2800 >> 10:
			board.shown = data & 1;
			lay();
			break;
		case 0x2C00 >> 10: board.scroll = data; break;
		case 0x3000 >> 10: safariWrite(data); break;
		default: break;
		}
		return;
	}
	switch (at >> 10) {
	case 0x5000 >> 10:
		if (board.shown != (data & 1)) {
			board.shown = data & 1, board.turned = board.shown && (*hw.cabinet & 1);
			lay();
		}
		board.palette = data >> 1 & (hw.kind == PLEIADS ? 3 : 1);
		if (hw.kind == PLEIADS) {
			board.question = data & 0xFC;
			soundWrite(2, data);
		}
		break;
	case 0x5800 >> 10: board.scroll = data; break;
	case 0x6000 >> 10:
		if (hw.kind != SURVIVAL) {
			soundWrite(0, data);
		}
		break;
	case 0x6800 >> 10:
		if (hw.kind != SURVIVAL) {
			soundWrite(1, data);
		} else if (at < 0x6900) {
			psgAddress(&board.psg, data);
		} else if (at < 0x6A00) {
			soundTo(now());
			psgWrite(&board.psg, &wiring, data);
		}
		break;
	default: break;
	}
}

// --- The board ---

static void clocksSet(void) {
	uint32_t const states = hw.kind == SAFARIR ? SAFARI_TICKS : TICKS / 2;
	board.clock.hertz = (uint64_t) states * arcCpuPercent / 100, board.clock.base = hw.ticks;
	board.noteClock.hertz = (hw.kind == PLEIADS ? pleiadsNotes.clock : phoenixNotes.clock) * TMS36XX_RATE, board.noteClock.base = hw.ticks;
	board.noiseClock.hertz = PHOENIX_SOUND_RATE, board.noiseClock.base = hw.ticks;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.noteClock.rest %= board.noteClock.base, board.noiseClock.rest %= board.noiseClock.base;
	arc8080Loaded(&board.cpu);
	arcZ80Loaded(&board.z80);
	board.cpu.event = board.z80.event = INT64_MAX;
	tms36xxLoaded(&board.notes);
	phoenixSoundLoaded(&board.noises);
	psgLoaded(&board.psg);
	arcStreamLoaded(&notes);
	arcStreamLoaded(&noises);
	board.samples = 0;
	board.shown &= 1, board.palette &= 3, board.turned &= 1, board.serial &= 1, board.asked %= 3, board.late &= 1;
	lay();
}

static void unload(void) {
	arcTilesFree(&hw.behind);
	arcTilesFree(&hw.before);
	arcSamplesFree();
}

static void colorsLoad(const struct ArcMemory* proms) {
	struct Net const net = { NET_OPEN, NET_PLAIN, 5000, { { NET_NONE, 2, 100, 270, { hw.kind == SURVIVAL ? 180 : 270, 1 } } } };
	uint32_t colors[COLORS];
	for (unsigned set = 0; set < SETS; set++) {
		for (unsigned dot = 0; dot < 4; dot++) {
			unsigned const pen = hw.kind == SAFARIR ? dot ? set & 7 : 0 : set * 4 + dot;
			hw.pens[0][set][dot] = (uint16_t) pen, hw.pens[1][set][dot] = (uint16_t) (dot ? pen : ARC_CLEAR);
		}
	}
	if (hw.kind == SAFARIR) {
		for (unsigned i = 0; i < 8; i++) {
			hw.colors[i] = (i & 4 ? 0xFF0000 : 0) | (i & 2 ? 0xFF00 : 0) | (i & 1 ? 0xFF : 0);
		}
		return;
	}
	bool const one = !arcMameLike && strstr(arcGame.set->init, "oneprom") != NULL;  // both halves of a color in one PROM (MAME parts them too late)
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const low = one ? proms->data[0x100 + i] >> 4 : proms->data[i], high = one ? proms->data[0x100 + i] & 0xF : proms->data[0x100 + i];
		uint32_t color = 0;
		for (unsigned n = 0; n < 3; n++) { // red, green and blue are on lines 0, 2 and 1
			unsigned const line = n ? 3 - n : 0;
			color = color << 8 | netLevel(&net, 0, (low >> line & 1) | (high >> line & 1) << 1);
		}
		colors[i] = color;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		hw.colors[i] = colors[(i & (hw.kind == PLEIADS ? 0xE0 : 0x60)) | (i & 3) << 3 | (i >> 2 & 7)];
	}
	netSpread(hw.colors, COLORS);
}

static bool tilesLoad(void) {
	bool const safari = hw.kind == SAFARIR;
	const struct ArcMemory *const behind = arcMemory(safari ? "gfx1" : "bgtiles"), *const before = arcMemory(safari ? "gfx2" : "fgtiles");
	struct ArcLayout layout = { .width = 8, .height = 8, .planes = safari ? 1 : 2, .count = safari ? TILES / 2 : TILES, .step = 64 };
	layout.plane[0] = safari ? 0 : TILES * 64;
	for (unsigned i = 0; i < 8; i++) {
		layout.x[i] = 7 - i, layout.y[i] = 8 * i;
	}
	return behind && before && arcTilesLoad(&hw.behind, behind, &layout) && arcTilesLoad(&hw.before, before, &layout);
}

static bool load(char* problem, size_t size) {
	static const char* const recordings[] = {
		"sound1-1", "sound1-2", "sound2", "sound3", "sound4-1", "sound4-2", "sound5-1", "sound5-2", "sound6", "sound7", "sound8", NULL,
	};
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	hw.kind = !strcmp(set->machine, "safarir") ? SAFARIR : !strcmp(set->machine, "survival") ? SURVIVAL : !strcmp(set->machine, "pleiads") ? PLEIADS : PHOENIX;
	hw.isZ80 = !strcmp(set->machine, "condor");
	hw.coins = strstr(set->init, "coindsw") != NULL;
	bool const safari = hw.kind == SAFARIR;
	uint32_t const least = safari ? 0x1800 : 0x4000;
	if (!program || program->size < least || (!safari && (!proms || proms->size < 0x200))) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	if (!tilesLoad()) {
		unload();
		snprintf(problem, size, "Something of this set's picture (%s) is missing", set->machine);
		return false;
	}
	hw.ticks = safari ? SAFARI_TICKS : TICKS, hw.frame = safari ? SAFARI_FRAME : FRAME, hw.blank = safari ? SAFARI_BLANK : BLANK;
	hw.sounds = safari ? SAFARI_SOUNDS : SOUNDS;
	hw.rom = program->data, hw.romSize = program->size;
	hw.in = arcPort(safari ? "INPUTS" : "IN0"), hw.second = arcPort("IN1"), hw.controls = arcPort("CTRL"), hw.cabinet = arcPort("CAB");
	hw.switches = arcPort(safari ? "DSW" : "DSW0"), hw.more = arcPort("DSW1");
	fieldsAsked("IN0", &hw.device);
	colorsLoad(proms);
	phoenixSoundLoad(hw.kind == PLEIADS ? CIRCUIT_PLEIADS : CIRCUIT_PHOENIX);
	if (safari) {
		arcSamplesLoad("safarir", recordings, problem, size);
	}

	memset(&bus, 0, sizeof(bus));
	memset(&z80Bus, 0, sizeof(z80Bus));
	bus.readOther = z80Bus.readOther = readOther, bus.writeOther = z80Bus.writeOther = writeOther;
	bus.is8085 = !safari, bus.serial = hw.kind == SURVIVAL ? survivalSerial : NULL;
	arc8080Map(&bus, 0, (uint16_t) (least - 1), hw.rom, NULL);
	arcZ80Map(&z80Bus, 0, (uint16_t) (least - 1), hw.rom, NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) hw.ticks / hw.frame, arcOutput.soundRate = hw.sounds * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.page[0], safari ? SAFARI_PAGE : PAGE, safari ? 0x2000 : 0x4000 };
	arcWatched[0] = (struct ArcWork) { board.page[0], PAGE, arcWork.address };
	arcWatched[1] = (struct ArcWork) { board.page[1], PAGE, arcWork.address };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	arcStreamPart(&noises);
	if (hw.kind == PHOENIX) {
		if (!arcDiscreteLoad(phoenixTones(), hw.ticks, NULL, problem, size)) {
			unload();
			return false;
		}
		hw.tones = arcDiscreteOutput(0, arcOutput.soundRate, 0.6);
	}
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc8080Power(&board.cpu);
	arcZ80Power(&board.z80);
	tms36xxPower(&board.notes);
	phoenixSoundPower(&board.noises);
	arcSamplesPower(&board.recorded);
	psgPower(&board.psg);
	switch (hw.kind) {
	case PHOENIX: arcStreamSet(&notes, phoenixNotes.clock * TMS36XX_RATE, arcOutput.soundRate, 0.5); break;
	case PLEIADS: arcStreamSet(&notes, pleiadsNotes.clock * TMS36XX_RATE, arcOutput.soundRate, 0.75); break;
	case SURVIVAL: arcStreamSet(&notes, (double) PSG_HERTZ / PSG_CLOCKS / PSG_STEPS, arcOutput.soundRate, 0.25); break;
	default: arcStreamSet(&notes, SOUND_RATE, arcOutput.soundRate, 0.5); break;
	}
	arcStreamSet(&noises, PHOENIX_SOUND_RATE, arcOutput.soundRate, 0.4);
	if (hw.tones) {
		arcDiscretePower();
	}
	lay();
	board.late = arcMameLike;
}

static void frame(void) {
	clocksSet();
	int64_t const cycles = arcCycles(&board.clock, hw.frame);
	if (hw.isZ80) {
		arcZ80Run(&board.z80, &z80Bus, cycles);
	} else {
		arc8080Run(&board.cpu, &bus, cycles);
	}
	soundTo(hw.frame);
	show();

	static int32_t sums[2 * SAFARI_SOUNDS];
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&notes, sums, hw.sounds);
	if (hw.kind == PHOENIX || hw.kind == PLEIADS) {
		arcStreamMix(&noises, sums, hw.sounds);
		tms36xxFrame(&board.notes, arcClockFrame(&board.noteClock, hw.frame));
		phoenixSoundFrame(&board.noises, arcClockFrame(&board.noiseClock, hw.frame));
	}
	if (hw.tones) {
		arcDiscreteFrame(hw.frame);
		arcStreamMix(hw.tones, sums, hw.sounds);
	}
	if (hw.kind == SURVIVAL) {
		psgFrame(&board.psg, hw.frame / PSG_TICKS);
	}
	arcSoundFinish(sums, hw.sounds);
	arcClockFrame(&board.clock, hw.frame);
	arc8080Frame(&board.cpu, hw.isZ80 ? 0 : cycles);
	arcZ80Frame(&board.z80, hw.isZ80 ? cycles : 0);
	board.samples = 0;
}

static void mode(void) {
}

const struct ArcBoard phoenixBoard = { "A board of 1980 with two maps and an 8085, and three like it", load, unload, power, frame, mode };

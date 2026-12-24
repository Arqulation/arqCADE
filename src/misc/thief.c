/* Copyright (c) Victor Trucco, Mike Balfour, Phil Stroffolino, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's pacific/thief.cpp and devices/video/tms9927.cpp (BSD-3-Clause). */

// Pacific Novelty's boards of 1980-82: a Z80 that draws on two pages of four planes, the later ones with a helper that copies shapes out of ROMs
// of its own, two AY-3-8910s, and a tape that goes round: one track talks, the other is noise

#include "thief.h"
#include "../ppi.h"
#include "../psg.h"
#include "../samples.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 5000000, CPU_HERTZ = 4000000, TICKS_STEP = 40, STEPS_SAMPLE = 2, MIX_HERTZ = BASE_HERTZ / TICKS_STEP / STEPS_SAMPLE,  // ticks: dots
	WIDTH = 256, MOST = 256, FRAME = 320 * 272, LONGEST = 2 * FRAME,
	RAM = 0x1000, PLANE = 0x2000, PLANES = 4, COLORS = 16, CHIPS = 2, IMAGES = 0x2000, SHAPES = 0x6000, CONTEXTS = 16, CONTEXT = 0x40,
	TALK = 0, CRASH = 1, MOST_SHAPED = 10,
};
enum Port { DSW1, DSW2, P1, P2, PORTS };
enum Control { TURNED = 0x01, DRAWN = 0x02, SEEN = 0x04 };
enum Helper { FROM, FROM_HIGH, ACROSS, DOWN, COLUMNS, ROWS, SHAPE, DOT, HOW, HELPERS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock;
	struct Psg psg[CHIPS];
	struct ArcPpi ppi;
	struct ArcSamples tape;
	int32_t length, sync, over;                    // a frame, and when in it the picture's pulse begins and ends (-1: never), in ticks from its blank's start
	int32_t blank;                                 // how much of it is the blank, and a line's dots
	int32_t across;
	int32_t end;                                   // this frame's
	uint16_t rows;
	uint8_t shape[9];                              // the TMS9927's
	uint8_t off;                                   // nor does it show anything
	uint8_t control, writes, reads;                // the planes that are written (a bit each), and the one that is read
	uint8_t chosen, late, slammed;
	uint8_t shades[COLORS];
	uint8_t helper[HELPERS], context;
	uint8_t shaped;                                // how often it was set up, up to MOST_SHAPED
	uint8_t spare[5];
	uint8_t ram[RAM], contexts[CONTEXTS * CONTEXT], images[IMAGES];
	uint8_t video[2 * PLANES][PLANE];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *shapes, *other;                 // the helper's, or NULL on the board without one
	unsigned drawn;                                // lines of this frame's picture
} hw;
static struct ArcZ80Bus bus;
static struct PsgWiring const wiring = { .steps = STEPS_SAMPLE };
static struct ArcStream notes[CHIPS], heard;

static int64_t now(void) {
	return (int64_t) arcTicks(&board.clock, arcZ80Now());
}

// --- The sound ---

static void notesTo(int64_t ticks) {
	for (unsigned n = 0; n < CHIPS; n++) {
		psgTo(&board.psg[n], &wiring, arcCycles(&board.stepClock, (uint64_t) ticks), &notes[n]);
	}
	if (heard.count < notes[0].count) {
		arcSamplesTo(&board.tape, notes[0].count - heard.count, MIX_HERTZ, &heard);
	}
}

static void tapeSet(void) {
	uint8_t const how = arcPpiPins(&board.ppi, 2, 0xFF);
	if (!how) {
		return;
	}
	notesTo(now());
	bool const goes = !(how & 0x20);
	for (unsigned i = TALK; i <= CRASH; i++) {
		if (goes && !arcSamplePlaying(&board.tape, i)) {
			arcSampleStart(&board.tape, i, i, true);
		}
		board.tape.channel[i].paused = !goes;
		board.tape.channel[i].volume = how >> (i == TALK ? 4 : 6) & 1 ? 0 : 256;
	}
}

// --- The picture's shape ---

static void shapeSet(void) {
	static uint8_t const columns[8] = { 20, 32, 40, 64, 72, 80, 96, 132 };
	const uint8_t* const r = board.shape;
	int32_t const width = (r[0] + 1) * 8, lines = r[4] * 2 + 256 + (r[1] >> 7) * 257;
	int32_t const seen = columns[r[2] & 7] * 8, rows = ((r[3] & 0x3F) + 1) * ((r[2] >> 3 & 15) + 1);
	if (board.off || seen > width || rows > lines || rows < 2) {
		return;
	}
	int32_t const left = (seen + ((r[1] & 7) + 1) * 8) % width, top = (lines - r[5]) % lines;
	board.length = width * lines, board.blank = (lines - rows) * width, board.across = width, board.rows = (uint16_t) rows;
	board.sync = (top - rows + lines) % lines * width + left;
	board.over = (top + 3 - rows + lines) % lines * width + left;
	if (!arcMameLike || board.shaped < MOST_SHAPED) {  // (the MAME that this is compared with leaves the blank to come alone from then on)
		board.end = board.length;
		board.shaped += board.shaped < MOST_SHAPED;
	}
}

static void shapeTouched(unsigned at) {
	switch (at) {
	case 0x0A: board.off = 1; break;
	case 0x0E:
		if (board.off) {
			board.off = 0;
			shapeSet();
			arcZ80Stop();
		}
		break;
	}
}

static void shapeWrite(unsigned at, uint8_t data) {
	if (at < 7) {
		bool const same = at == 6 && board.shape[at] == data;
		board.shape[at] = data;
		if (!same) {
			shapeSet();
			arcZ80Stop();
		}
	} else if (at == 0x0C || at == 0x0D) {
		board.shape[at - 0x0C + 7] = data;
	} else {
		shapeTouched(at);
	}
}

static uint8_t shapeRead(unsigned at) {
	if (at == 8 || at == 9) {
		return board.shape[at - 8 + 7];
	}
	shapeTouched(at);
	return 0xFF;
}

// --- The picture ---

static uint8_t videoRead(unsigned at) {
	return board.video[(board.control & DRAWN ? PLANES : 0) + board.reads][at];
}

static void videoWrite(unsigned at, uint8_t data) {
	for (unsigned i = 0; i < PLANES; i++) {
		if (board.writes >> i & 1) {
			board.video[(board.control & DRAWN ? PLANES : 0) + i][at] = data;
		}
	}
}

static void drawTo(unsigned lines) {
	static uint32_t const parts[4] = { 0x00, 0x55, 0xAA, 0xFF };
	uint32_t pens[COLORS];
	bool const turned = board.control & TURNED && arcMameLike;  // (it isn't turned round for the second player here)
	for (unsigned i = 0; i < COLORS; i++) {
		pens[i] = parts[board.shades[i] & 3] << 16 | parts[board.shades[i] >> 2 & 3] << 8 | parts[board.shades[i] >> 4 & 3];
	}
	for (; hw.drawn < lines; hw.drawn++) {
		uint32_t* const to = arcPicture + hw.drawn * arcOutput.width;
		unsigned const row = turned ? MOST - 1 - hw.drawn : hw.drawn;
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const from = turned ? WIDTH - 1 - x : x, at = row * (WIDTH / 8) + from / 8;
			unsigned color = 0;
			for (unsigned i = 0; i < PLANES; i++) {
				color |= (board.video[(board.control & SEEN ? PLANES : 0) + i][at] >> (7 - (from & 7)) & 1u) << i;
			}
			to[x] = board.off ? 0 : pens[color];
		}
	}
}

// --- The helper ---

static unsigned placeNext(void) {
	unsigned const at = board.helper[FROM] | board.helper[FROM_HIGH] << 8;
	board.helper[FROM_HIGH] += !++board.helper[FROM];
	return at;
}

static uint8_t shapeAt(unsigned at, uint8_t otherwise) {
	return at < IMAGES ? board.images[at] : at < IMAGES + SHAPES ? hw.shapes[at - IMAGES] : otherwise;
}

// Copies a shape on what is there, or turns the dots over that it has. MAME has it take no time, and nobody has measured it.
static void copy(uint8_t data) {
	bool const turns = data;
	uint8_t const width = board.helper[COLUMNS];
	uint8_t const x = (uint8_t) (board.helper[ACROSS] - width * 8);
	uint8_t y = (uint8_t) (board.helper[DOWN] + (board.helper[HOW] & 0x10 ? 7 - board.helper[ROWS] : 0));
	unsigned const beside = x & 7;
	for (unsigned left = (board.helper[ROWS] + 1) & 0xFF; left--; y = (uint8_t) (y + (board.helper[HOW] & 0x10 ? 1 : -1))) {
		for (unsigned i = 0; i <= width; i++) {
			unsigned at = (y * 32u + x / 8 + i) & (PLANE - 1);
			data = shapeAt(placeNext(), data);
			uint8_t was = videoRead(at);
			videoWrite(at, (uint8_t) (turns ? was ^ data >> beside : (was & 0xFF00 >> beside) | data >> beside));
			at = (at + 1) & (PLANE - 1);
			was = videoRead(at);
			uint8_t const rest = (uint8_t) (data << (8 - beside));
			videoWrite(at, (uint8_t) (turns ? was ^ rest : (was & 0xFF >> beside) | rest));
		}
	}
}

static uint8_t helperRead(unsigned at) {
	unsigned const place = 0xC000 | (board.helper[ACROSS] | board.helper[DOWN] << 8) >> 3;
	switch (at) {
	case ACROSS: return (uint8_t) place;              // where the dot is in the video RAM
	case DOWN: return (uint8_t) (place >> 8);
	case SHAPE: return shapeAt(placeNext(), board.helper[SHAPE]);
	case DOT: return (uint8_t) (board.helper[HOW] & 1 ? 1 << (board.helper[ACROSS] & 7) : 0x80 >> (board.helper[ACROSS] & 7));
	default: return board.helper[at];
	}
}

static void helperWrite(unsigned at, uint8_t data) {
	if (at != SHAPE) {
		board.helper[at] = data;
		return;
	}
	unsigned const place = placeNext();
	if (place < IMAGES) {
		board.images[place] = data;
	}
}

// --- The Z80's bus ---

static uint8_t readOther(uint16_t at) {
	if (at >= 0xC000 && at < 0xE000) {
		return videoRead(at - 0xC000);
	} else if (!hw.shapes) {
		return 0;
	}
	return at >= 0xE000 && at < 0xE000 + HELPERS ? helperRead(at - 0xE000) : at >= 0xE010 && at < 0xE030 ? hw.other[0x290 + at - 0xE010]
		: at >= 0xE080 && at < 0xE0C0 ? board.contexts[board.context * CONTEXT + at - 0xE080] : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xC000 && at < 0xE000) {
		videoWrite(at - 0xC000, data);
	} else if (!hw.shapes) {
		return;
	} else if (!at) {
		copy(data);
	} else if (at >= 0xE000 && at < 0xE000 + HELPERS) {
		helperWrite(at - 0xE000, data);
	} else if (at >= 0xE080 && at < 0xE0C0) {
		board.contexts[board.context * CONTEXT + at - 0xE080] = data;
	} else if (at == 0xE0C0) {
		board.context = data & (CONTEXTS - 1);
	}
}

static uint8_t inputs(void) {
	uint8_t data = 0xFF;
	for (unsigned i = 0; i < PORTS; i++) {
		data &= board.chosen >> i & 1 ? (uint8_t) *hw.port[i] : 0xFF;
	}
	return data;
}

static uint8_t in(uint16_t port) {
	port &= 0xFF;
	if (port >= 0x30 && port < 0x40) {
		return arcPpiRead(&board.ppi, port & 3, (port & 3) == 1 ? inputs() : 0xFF);
	} else if (port == 0x41 || port == 0x43) {
		return psgRead(&board.psg[port >> 1 & 1], &wiring);
	}
	return port >> 4 == 6 ? shapeRead(port & 15) : 0;
}

static void out(uint16_t port, uint8_t data) {
	port &= 0xFF;
	switch (port >> 4) {
	case 1: board.control = port == 0x10 ? data : board.control; break;
	case 3:
		arcPpiWrite(&board.ppi, port & 3, data);
		board.chosen = arcPpiPins(&board.ppi, 0, 0xFF);
		if (port & 2) {
			tapeSet();
		}
		break;
	case 4:
		if (port < 0x44 && port & 1) {
			notesTo(now());
			psgWrite(&board.psg[port >> 1 & 1], &wiring, data);
		} else if (port < 0x44) {
			psgAddress(&board.psg[port >> 1 & 1], data);
		}
		break;
	case 5:
		if (port == 0x50) {
			board.writes = data & 15, board.reads = data >> 4 & 3;
		}
		break;
	case 6: shapeWrite(port & 15, data); break;
	case 7: board.shades[port & 15] = data; break;
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- Loading ---

static void clocksSet(uint64_t rest, uint64_t stepRest) {
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.stepClock, 1, TICKS_STEP);
	board.clock.rest = rest % board.clock.base, board.stepClock.rest = stepRest % board.stepClock.base;
}

static void stateLoaded(void) {
	clocksSet(board.clock.rest, board.stepClock.rest);
	arcZ80Loaded(&board.cpu);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	arcStreamLoaded(&heard);
	if (board.length < 1 || board.length > LONGEST || board.across < 1 || board.rows > 1024) {
		board.length = FRAME, board.blank = 80 * 320, board.across = 320, board.rows = 192;
	}
	board.reads &= PLANES - 1, board.context &= CONTEXTS - 1;
}

static void unload(void) {
	arcSamplesFree();
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW1", "DSW2", "P1", "P2" };
	static const char* const sounds[] = { "talk", "crash", NULL };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const shapes = arcMemory("blitter"), *const other = arcMemory("copro");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x10000 || (shapes && (shapes->size < SHAPES || !other || other->size < 0x2B0))) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.shapes = shapes ? shapes->data : NULL, hw.other = other ? other->data : NULL;
	arcSamplesLoad(arcGame.set->machine, sounds, problem, size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x8000 + RAM - 1, board.ram, board.ram);
	if (shapes) {
		arcZ80Map(&bus, 0xA000, 0xAFFF, program->data + 0xA000, NULL);
	}

	arcOutput.width = WIDTH, arcOutput.height = shapes ? MOST : 192;
	arcOutput.frameRate = (double) BASE_HERTZ / FRAME;
	arcOutput.soundRate = MIX_HERTZ;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.video[0], sizeof(board.video), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	arcStreamPart(&heard);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet(0, 0);
	arcZ80Power(&board.cpu);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], MIX_HERTZ, MIX_HERTZ, 0.5 * 0.5);
	}
	arcStreamSet(&heard, MIX_HERTZ, MIX_HERTZ, 0.5);
	arcPpiReset(&board.ppi);
	arcSamplesPower(&board.tape);
	board.chosen = 0xFF;
	board.length = FRAME, board.blank = 80 * 320, board.across = 320, board.rows = 192;
	board.sync = board.over = -1;                  // (the TMS9927 makes no pulses before the program has set it up)
}

static int32_t sooner(int32_t at, int32_t next, int32_t event) {
	return event > at && event < next ? event : next;
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	bool const slammed = !(*hw.port[P2] & 0x10);
	board.cpu.nmi |= slammed && !board.slammed;
	board.slammed = slammed;
	hw.drawn = 0;
	int32_t at = 0;
	board.end = board.length;
	while (at < board.end) {
		int32_t const line = board.blank + (int32_t) (hw.drawn + 1) * board.across;
		int32_t next = sooner(at, sooner(at, board.end, board.sync), board.over);
		next = arcMameLike || (int) hw.drawn >= arcOutput.height ? next : sooner(at, next, line);
		int64_t const until = arcCycles(&board.clock, (uint64_t) next);
		arcZ80Run(&board.cpu, &bus, until);
		if (board.cpu.clock < until) {             // the picture has another shape now
			int32_t const reached = (int32_t) arcTicks(&board.clock, (uint64_t) board.cpu.clock);
			at = reached < next ? reached : next - 1;
			continue;
		}
		at = next;
		board.cpu.irq = at == board.sync ? 1 : at == board.over ? 0 : board.cpu.irq;
		while (!arcMameLike && (int) hw.drawn < arcOutput.height && at >= board.blank + (int32_t) (hw.drawn + 1) * board.across) {
			drawTo(hw.drawn + 1);
		}
	}
	drawTo(arcOutput.height);
	notesTo(at);
	unsigned const n = heard.count ? heard.count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes[0], sums, n);
	arcStreamMix(&notes[1], sums, n);
	arcStreamMix(&heard, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, (uint64_t) at));
	int64_t const steps = arcClockFrame(&board.stepClock, (uint64_t) at);
	psgFrame(&board.psg[0], steps);
	psgFrame(&board.psg[1], steps);
}

static void mode(void) {
}

const struct ArcBoard thiefBoard = { "Pacific Novelty's", load, unload, power, frame, mode };

/* Copyright (c) Philip Bennett
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/esripsys.cpp and esripsys_v.cpp (BSD-3-Clause). */

// Entertainment Sciences' board: one 6809 for the game, one that makes the list of what to draw, and a processor of its own (esrip.h) that draws it, in
// two halves from the middle outward, into the line that the beam comes to next. A third 6809 has a TMS5220 and a DAC. Time is in ticks of 50 MHz.

#include "esripsys.h"
#include "../cpu6809.h"
#include "../dac.h"
#include "../esrip.h"
#include "../ptm6840.h"
#include "../tms5220.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 512, HEIGHT = 384, LINES = 404, LINE = 655 * 4, DARK = WIDTH * 4, FRAME = LINES * LINE, BASE_HERTZ = 50000000, CPU_HERTZ = 2000000,
	RIP_CYCLE = 5, SPEECH_HERTZ = 640000, SAMPLES = 1016, DAC_CYCLES = 40, EARLY = 8, LATE = 2,  // EARLY, LATE: the slices of a line's picture, and of the rest
	SHARED = 0x4000, COLORS = 0x300, LIST = 0x1000, KEPT = 0x800, FIGURES = 1024, SCALES = 64, IMAGES = 0x40000,
	VIDEO_FIRQ = 1, IO_FIRQ = 2,
};
enum Port { KEYPAD_A, KEYPAD_B, COINS, IO_1, IO_2, STICKX, STICKY, PORTS };

static struct {
	struct Arc6809 game, lister, voice;
	struct Esrip rip;
	struct Ptm6840 timer;
	struct Tms5220 speech;
	struct ArcDac dac;
	struct ArcClock clock, soundClock, speechClock;        // the first two 6809s', the third one's
	uint8_t shared[SHARED], palette[COLORS + 0x100], list[2][LIST], ram[0x1000];
	uint8_t colorsOf[2][WIDTH], lightOf[2][WIDTH], ranks[2][WIDTH];  // the two lines: one is drawn while the other one is shown
	uint16_t code;                                         // of the DAC
	uint8_t light;                                         // what nothing is drawn on
	uint8_t which;                                         // of the lists the second 6809 has the other one
	uint8_t passed;                                        // that one has given its list away
	uint8_t gameSays, listerSays;
	uint8_t ioData, ioAt, ioFirq, ioAsks;
	uint8_t coins, keys;
	uint8_t keptLow, keptHigh;
	uint8_t toSound[2], toGame[2], waiting, answered;      // waiting: the sound's IRQ
	uint8_t dacHigh, volume;
	uint8_t nmi[2];
	uint8_t pads[2], coinsWere;
	uint8_t late;
	uint8_t spare[1];
} board;
static uint8_t kept[KEPT];
static struct {
	const uint8_t *program, *listerProgram, *soundProgram, *voices, *images, *wide[2];
	const uint32_t* port[PORTS];
	uint8_t stays[SCALES][SCALES];                         // whether a figure's dot is left out, or comes twice
	uint8_t length[FIGURES][SCALES];
	unsigned row;                                          // that the beam is in; not in the state, as it is only there while a frame runs
} hw;
static struct Arc6809Bus gameBus, listerBus, voiceBus;
static struct EsripBus ripBus;
static struct EsripWait ripWait;
static struct ArcStream heard, spoken;
static struct Tms5220Wiring const words = { .kind = TI_5220 };

static int64_t ticksOf(const struct ArcClock* c, const struct Arc6809* p) {
	return (int64_t) arcTicks(c, p->clock);
}

// --- The picture ---

static bool dark(int64_t now) {
	return now * RIP_CYCLE % LINE >= DARK;
}

static unsigned rowOf(int64_t ticks) {
	return (unsigned) (HEIGHT + ticks / LINE) % LINES;
}

static unsigned draws(unsigned row) {                      // the line that is being drawn
	return board.late && row >= HEIGHT ? 0 : row & 1;
}

static uint8_t ripStatus(int64_t now) {
	unsigned const row = rowOf(now * RIP_CYCLE);
	return (uint8_t) ((row < HEIGHT) | (dark(now) || (board.late && row >= HEIGHT) ? 0 : 2) | draws(row) << 2 | (board.which ^ 1u) << 4 | (row & 1) << 5
		| (board.listerSays & 0x80));
}

static int64_t ripSteady(int64_t now) {                    // the next edge of a line's picture, in its cycles
	int64_t const ticks = now * RIP_CYCLE, at = ticks % LINE;
	return (ticks - at + (at < DARK ? DARK : LINE) + RIP_CYCLE - 1) / RIP_CYCLE;
}

static void dotSet(unsigned line, uint32_t at, unsigned color, unsigned none, unsigned rank, unsigned light) {
	if (at < WIDTH && rank > board.ranks[line][at] && color != none) {
		board.colorsOf[line][at] = (uint8_t) color, board.ranks[line][at] = (uint8_t) rank, board.lightOf[line][at] = (uint8_t) light;
	}
}

static unsigned figureDraw(const struct Esrip* e) {
	unsigned const line = draws(rowOf(e->clock * RIP_CYCLE)), rank = e->attribute & 0xFF, light = e->attribute >> 8 & 15, colors = (unsigned) e->color << 4;
	bool const grows = e->xScale & 0x40, turned = e->xScale & 0x80, isWide = e->attribute & 0x8000;
	const uint8_t* const stays = hw.stays[e->xScale & 0x3F];
	uint32_t at = e->image ^ (uint32_t) e->bank * 0x8000, left = e->left, right = e->right;
	unsigned const last = grows ? hw.length[e->figure][e->xScale & 0x3F] : e->figure;
	const uint8_t *const first = hw.wide[turned], *const second = hw.wide[!turned];
	unsigned plane = 0;
	for (unsigned i = 0; i <= last; i++) {
		uint32_t const from = (plane << 16) + at;
		if (from < IMAGES && isWide) {
			dotSet(line, left, first[from], 0xFF, rank, light);
			dotSet(line, right, second[from], 0xFF, rank, light);
		} else if (from < IMAGES) {
			unsigned const two = hw.images[from], low = colors | (two & 15), high = colors | two >> 4;
			dotSet(line, left, turned ? low : high, colors | 15, rank, light);
			dotSet(line, right, turned ? high : low, colors | 15, rank, light);
		}
		bool const stay = stays[i & 63];
		if (grows || stay) {
			left--, right++;
		}
		if (!grows || !stay) {
			plane = (plane + 1) & 3;
			at += !plane;
		}
	}
	return last + 1;
}

static void lineShow(unsigned row) {                       // the one before this row is through
	unsigned const line = row & 1;
	if (!arcPictureSkipped) {
		static uint8_t of[COLORS];                         // the palette that the pens are made of
		static uint32_t pens[256];
		uint32_t* const to = arcPicture + (row - 1) * WIDTH;
		if (memcmp(of, board.palette, COLORS)) {
			memcpy(of, board.palette, COLORS);
			for (unsigned i = 0; i < 256; i++) {
				pens[i] = (uint32_t) (of[i] & 15) << 16 | (uint32_t) (of[0x100 + i] & 15) << 8 | (of[0x200 + i] & 15);
			}
		}
		for (unsigned x = 0; x < WIDTH; x++) {             // (15 times 15 stays within its eight bits)
			to[x] = pens[board.colorsOf[line][x]] * board.lightOf[line][x];
		}
	}
	memset(board.colorsOf[line], 0xFF, WIDTH);
	memset(board.lightOf[line], board.light, WIDTH);
	memset(board.ranks[line], 0, WIDTH);
}

// --- The game's 6809 ---

static void nmiSet(unsigned n, struct Arc6809* p, bool low) {
	if (low && !board.nmi[n]) {
		arc6809Nmi(p);
	}
	board.nmi[n] = low;
}

static void gameMap(void) {
	arc6809Map(&gameBus, 0x6000, 0xDFFF, hw.program + 0x10000 + (board.gameSays & 3) * 0x10000, NULL);
}

static void listsMap(void) {
	arc6809Map(&listerBus, 0x4000, 0x4FFF, board.list[!board.which], board.list[!board.which]);
	ripBus.list = board.list[board.which];
}

static unsigned keptAt(void) {
	return board.keptHigh << 3 | (board.keptLow & 3);
}

static uint8_t ioRead(void) {
	uint8_t data = 0xFF;
	switch (board.ioAt & 0x7F) {
	case 0x00: return board.toGame[1] & 0x3F;
	case 0x03: return board.toGame[0];
	case 0x05: return kept[keptAt()];
	case 0x08: data = (uint8_t) (*hw.port[KEYPAD_B] | board.keys); board.keys = board.ioAsks = 0; break;
	case 0x09: return (uint8_t) *hw.port[KEYPAD_A];
	case 0x0A: data = (uint8_t) (board.coins | (*hw.port[COINS] & 0x30)); board.coins = board.ioAsks = 0; break;
	case 0x10: return (uint8_t) *hw.port[IO_1];
	case 0x11: return (uint8_t) *hw.port[STICKX];
	case 0x12: return (uint8_t) *hw.port[STICKY];
	case 0x16: return board.ioAsks;
	case 0x18: return (uint8_t) *hw.port[IO_2];
	default: break;
	}
	return data;
}

static void ioWrite(uint8_t at) {
	uint8_t const data = board.ioData;
	board.ioAt = at;
	switch (at) {
	case 0x00: board.toSound[0] = data; break;
	case 0x02:
		nmiSet(1, &board.voice, !(data & 4));
		if (data & ~board.toSound[1] & 1) {
			board.waiting = 1, board.voice.irq = 1;
		}
		board.answered = data & 2 ? 0 : board.answered;
		board.toSound[1] = data;
		break;
	case 0x04: kept[keptAt()] = data; break;
	case 0x06: board.keptHigh = data; break;
	case 0x07: board.keptLow = data; break;
	case 0x15: board.ioFirq = data & 1; break;
	default: break;
	}
}

static uint8_t gameRead(uint16_t at) {
	if (at < 0x4300) {
		return board.palette[at - 0x4000];
	}
	switch (at >> 10) {
	case 0x12: return (uint8_t) ((rowOf(ticksOf(&board.clock, &board.game)) < HEIGHT ? 0x80 : 0) | (board.rip.out & 4) << 4 | (board.listerSays & 0x2F));
	case 0x13: return ioRead();
	default: return 0;
	}
}

static void gameWrite(uint16_t at, uint8_t data) {
	if (at == 0x4300) {
		board.light = data & 15;
		return;
	}
	switch (at >> 10) {
	case 0x12:
		board.gameSays = data;
		gameMap();
		board.lister.firq = !(data & 0x10);
		nmiSet(0, &board.lister, !(data & 0x80));
		if ((data >> 6 & 1) == board.rip.held) {
			esripSettle(&board.rip, &ripBus);
		}
		if (data & 0x40 && board.rip.held) {
			esripReset(&board.rip);
		}
		board.rip.held = !(data & 0x40);
		board.game.irq = data & 0x20 ? board.game.irq : 0;
		break;
	case 0x13: board.ioData = data; break;
	case 0x14:
		if (data & 0x80) {
			board.ioAt = data;
		} else {
			ioWrite(data);
		}
		break;
	default: break;
	}
}

// --- The one that makes the list ---

static uint8_t listerRead(uint16_t at) {
	if (at != 0x6000) {
		return 0;
	}
	unsigned const rip = board.rip.out;
	return (uint8_t) ((rowOf(ticksOf(&board.clock, &board.lister)) < HEIGHT ? 0x80 : 0) | (board.which ^ 1) << 6 | board.passed << 5 | (rip & 0x18) | (rip >> 6 & 1) << 1
		| rip >> 7);
}

static void listerWrite(uint16_t at, uint8_t data) {
	if (at == 0x6000) {
		if ((data ^ board.listerSays) & 0x80) {            // (the bit that the drawing one sees)
			esripSettle(&board.rip, &ripBus);
		}
		board.listerSays = data;
	} else if (at == 0x8000) {
		esripRun(&board.rip, &ripBus, ticksOf(&board.clock, &board.lister) / RIP_CYCLE);
		esripSettle(&board.rip, &ripBus);
		board.which ^= 1, board.passed = 1;
		listsMap();
	}
}

// --- The sound ---

static void speechTo(void) {
	tms5220To(&board.speech, &words, arcCycles(&board.speechClock, arcTicks(&board.soundClock, board.voice.clock)), &spoken);
}

static void voicesMap(void) {
	unsigned const half = board.toGame[1] & 0x20 ? 0x2000 : 0;
	for (unsigned i = 0; i < 3; i++) {
		arc6809Map(&voiceBus, 0x8000 + 0x2000 * i, 0x9FFF + 0x2000 * i, hw.voices + 0x4000 * i + half, NULL);
	}
}

static uint8_t voiceRead(uint16_t at) {
	switch (at) {
	case 0x2008: {
		speechTo();
		uint8_t const status = tms5220Read(&board.speech);
		return (uint8_t) ((tms5220Ready(&board.speech) ? 0 : 0x80) | (tms5220Irq(&board.speech) ? 0 : 0x40) | (status & 0xE0) >> 5);
	}
	case 0x2009: return 0xFF;
	case 0x200E: return board.toSound[0];
	case 0x200F: return (uint8_t) ((board.toSound[1] & 0xFC) | board.answered << 1 | board.waiting);
	default: break;
	}
	if (at >= 0x2020 && at < 0x2028) {
		ptm6840To(&board.timer, 1, board.voice.clock);
		uint8_t const data = ptm6840Read(&board.timer, at & 7, 1, board.voice.clock);
		board.voice.firq = board.timer.asks;
		return data;
	}
	return 0;
}

static void levelSet(void) {
	arcDacTo(&board.dac, DAC_CYCLES, board.voice.clock, &heard);
	int16_t const level = (int16_t) (((int) board.code - 512) * board.volume * 64 / 255);
	arcDacLevels(&board.dac, level, level);
}

static void voiceWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x2008:
		speechTo();
		tms5220Write(&board.speech, &words, data);
		return;
	case 0x200A: board.dacHigh = data & 3; return;
	case 0x200B: board.code = (uint16_t) (board.dacHigh << 8 | data); levelSet(); return;
	case 0x200C: board.volume = data; levelSet(); return;
	case 0x200E: board.toGame[0] = data; return;
	case 0x200F:
		if (board.toGame[1] & 0x40) {
			board.waiting = 0, board.voice.irq = 0;
		}
		board.answered |= (data & ~board.toGame[1]) >> 7;
		board.toGame[1] = data;
		voicesMap();
		return;
	default: break;
	}
	if (at >= 0x2020 && at < 0x2028) {
		ptm6840To(&board.timer, 1, board.voice.clock);
		ptm6840Write(&board.timer, at & 7, data, 1, board.voice.clock);
		board.voice.firq = board.timer.asks;
		arc6809Stop();
	}
}

static void voiceTo(int64_t until) {
	while (board.voice.clock < until) {
		int64_t const next = ptm6840Next(&board.timer);
		arc6809Run(&board.voice, &voiceBus, next > board.voice.clock ? next < until ? next : until : board.voice.clock + 1);
		ptm6840To(&board.timer, 1, board.voice.clock);
		board.voice.firq = board.timer.asks;
	}
}

// --- Loading and running ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
	arcClockRate(&board.soundClock, CPU_HERTZ, BASE_HERTZ);
	arcClockRate(&board.speechClock, SPEECH_HERTZ, BASE_HERTZ);
}

static void stateLoaded(void) {
	clocksSet();
	arc6809Loaded(&board.game), arc6809Loaded(&board.lister), arc6809Loaded(&board.voice);
	esripLoaded(&board.rip);
	memset(&ripWait, 0, sizeof(ripWait));
	ptm6840Loaded(&board.timer);
	tms5220Loaded(&board.speech, &words);
	arcDacLoaded(&board.dac, DAC_CYCLES);
	arcStreamLoaded(&heard);
	arcStreamLoaded(&spoken);
	board.which &= 1, board.passed &= 1, board.waiting &= 1, board.answered &= 1, board.dacHigh &= 3, board.late &= 1, board.code &= 0x3FF;
	gameMap();
	listsMap();
	voicesMap();
}

static void tablesMake(void) {
	for (unsigned scale = 0; scale < SCALES; scale++) {
		for (unsigned i = 1; i <= SCALES; i++) {           // bit 0 of the scale: one of 64 dots, and so on up to every other one
			unsigned low = 0;
			for (; low < 6 && !(i >> low & 1); low++) {}
			hw.stays[scale][i - 1] = low < 6 && scale >> (5 - low) & 1;
		}
		unsigned made = 0;
		for (unsigned i = 0; i < FIGURES; i++) {
			while (hw.stays[scale][made & 63]) {
				made++;
			}
			hw.length[i][scale] = (uint8_t) made++;
		}
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "KEYPAD_A", "KEYPAD_B", "COINS", "IO_1", "IO_2", "STICKX", "STICKY" };
	static const struct { const char* tag; size_t size; } parts[9] = {
		{ "game_cpu", 0x48000 }, { "frame_cpu", 0x10000 }, { "sound_cpu", 0x10000 }, { "sound_data", 0xC000 }, { "video_cpu", 0x1000 }, { "4bpp", IMAGES },
		{ "8bpp_l", IMAGES }, { "8bpp_r", IMAGES }, { "proms", 0x200 },
	};
	const struct ArcMemory* part[9];
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < 9; i++) {
		part[i] = arcMemory(parts[i].tag);
		if (!part[i] || part[i]->size < parts[i].size) {
			snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
			return false;
		}
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.program = part[0]->data, hw.listerProgram = part[1]->data, hw.soundProgram = part[2]->data, hw.voices = part[3]->data;
	hw.images = part[5]->data, hw.wide[0] = part[6]->data, hw.wide[1] = part[7]->data;
	tablesMake();

	memset(&gameBus, 0, sizeof(gameBus)), memset(&listerBus, 0, sizeof(listerBus)), memset(&voiceBus, 0, sizeof(voiceBus));
	gameBus.readOther = gameRead, gameBus.writeOther = gameWrite;
	arc6809Map(&gameBus, 0x0000, 0x3FFF, board.shared, board.shared);
	arc6809Map(&gameBus, 0x4000, 0x42FF, board.palette, board.palette);
	arc6809Map(&gameBus, 0xE000, 0xFFFF, hw.program + 0xE000, NULL);
	listerBus.readOther = listerRead, listerBus.writeOther = listerWrite;
	arc6809Map(&listerBus, 0x0000, 0x3FFF, board.shared, board.shared);
	arc6809Map(&listerBus, 0xC000, 0xFFFF, hw.listerProgram + 0xC000, NULL);
	voiceBus.readOther = voiceRead, voiceBus.writeOther = voiceWrite;
	arc6809Map(&voiceBus, 0x0000, 0x0FFF, board.ram, board.ram);
	arc6809Map(&voiceBus, 0xE000, 0xFFFF, hw.soundProgram + 0xE000, NULL);
	ripBus = (struct EsripBus) { .program = part[4]->data, .scales = part[8]->data, .status = ripStatus, .dark = dark, .draw = figureDraw, .steady = ripSteady, .wait = &ripWait };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / FRAME;
	arcOutput.soundRate = arcOutput.frameRate * SAMPLES;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.shared, SHARED, 0 };
	arcWatched[1] = (struct ArcWork) { board.palette, COLORS, 0x4000 };
	memset(kept, 0, sizeof(kept));
	arcKept = (struct ArcKept) { kept, KEPT };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(kept, sizeof(kept), NULL);
	arcStreamPart(&heard);
	arcStreamPart(&spoken);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcClockSet(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
	arcClockSet(&board.soundClock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.speechClock, SPEECH_HERTZ, BASE_HERTZ);
	board.late = arcMameLike;
	board.pads[0] = board.pads[1] = 0xFF;
	gameMap();
	listsMap();
	voicesMap();
	arc6809Power(&board.game, &gameBus);
	arc6809Power(&board.lister, &listerBus);
	arc6809Power(&board.voice, &voiceBus);
	esripPower(&board.rip);
	memset(&ripWait, 0, sizeof(ripWait));
	ptm6840Reset(&board.timer);
	tms5220Power(&board.speech);
	arcDacPower(&board.dac);
	arcStreamSet(&heard, (double) CPU_HERTZ / DAC_CYCLES, arcOutput.soundRate, 1);
	arcStreamSet(&spoken, (double) SPEECH_HERTZ / TMS5220_CLOCKS, arcOutput.soundRate, 1);
}

static void keysLook(void) {                               // a key or a coin asks for an interrupt
	uint8_t const pads[2] = { (uint8_t) *hw.port[KEYPAD_A] & 0x3F, (uint8_t) *hw.port[KEYPAD_B] & 0x1F }, coins = *hw.port[COINS] & 0x30;
	if ((board.pads[0] & ~pads[0]) | (board.pads[1] & ~pads[1])) {
		board.ioAsks |= 2, board.keys |= 0x20;
		arc6809Ask(&board.game, 0, IO_FIRQ);
	}
	if (coins & ~board.coinsWere) {
		board.ioAsks |= 2, board.coins = (uint8_t) (coins << 2);
		arc6809Ask(&board.game, 0, IO_FIRQ);
	}
	board.pads[0] = pads[0], board.pads[1] = pads[1], board.coinsWere = coins;
}

static void runTo(int64_t ticks) {
	int64_t const cycle = arcCycles(&board.clock, (uint64_t) ticks);
	arc6809Run(&board.game, &gameBus, cycle);
	arc6809Run(&board.lister, &listerBus, cycle);
	esripRun(&board.rip, &ripBus, ticks / RIP_CYCLE);
	voiceTo(arcCycles(&board.soundClock, (uint64_t) ticks));
}

static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	keysLook();
	if (!board.late) {
		board.game.irq = 1, board.passed = 0;
	}
	for (unsigned i = 0; i < LINES; i++) {
		int64_t const ticks = (int64_t) i * LINE;
		unsigned const row = (HEIGHT + i) % LINES;
		if (row && row <= HEIGHT && i) {
			lineShow(row);
		}
		for (unsigned part = 1; part <= EARLY; part++) {
			runTo(ticks + DARK * part / EARLY);
		}
		if (!board.late || row < HEIGHT) {
			board.game.firq = 0;
			board.game.firq = row && row < HEIGHT && row % 6 == 0 && board.ioFirq ? VIDEO_FIRQ : board.game.firq;
		}
		for (unsigned part = 1; part <= LATE; part++) {
			runTo(ticks + DARK + (LINE - DARK) * part / LATE);
		}
	}
	lineShow(HEIGHT);
	board.late = 0;

	memset(sums, 0, 2 * SAMPLES * sizeof(sums[0]));
	arcDacTo(&board.dac, DAC_CYCLES, arcCycles(&board.soundClock, FRAME), &heard);
	tms5220To(&board.speech, &words, arcCycles(&board.speechClock, FRAME), &spoken);
	arcStreamMix(&heard, sums, SAMPLES);
	arcStreamMix(&spoken, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);
	int64_t const cycles = arcClockFrame(&board.clock, FRAME), sound = arcClockFrame(&board.soundClock, FRAME);
	board.game.clock -= cycles, board.lister.clock -= cycles, board.voice.clock -= sound;
	esripSettle(&board.rip, &ripBus);
	board.rip.clock -= FRAME / RIP_CYCLE;
	ptm6840Frame(&board.timer, sound);
	arcDacFrame(&board.dac, sound);
	tms5220Frame(&board.speech, arcClockFrame(&board.speechClock, FRAME));
}

static void mode(void) {
}

const struct ArcBoard esripsysBoard = { "Entertainment Sciences' RIP", load, unload, power, frame, mode };

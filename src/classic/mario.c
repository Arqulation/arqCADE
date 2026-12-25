/* Copyright (c) Mirko Buffoni, Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nintendo/mario.cpp and nl_mario.cpp (BSD-3-Clause). */

// Nintendo's board of 1983 for two players at once: a Z80 with Zilog's own DMA for the sprites, and an M58715 that plays its tunes through a
// converter. Footsteps and skidding are circuits, which are played from recordings here. The copy has a Z80 and an AY-3-8910 for its sound.

#include "blank.h"
#include "mario.h"
#include "resnet.h"
#include "../analog.h"
#include "../cpu8048.h"
#include "../filter.h"
#include "../psg.h"
#include "../samples.h"
#include "../tiles.h"
#include "../z80dma.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS = 6000000, LINE = 384, LINES = 264, FRAME = LINE * LINES,  // ticks: dots. The picture's blank comes first
	MAIN_HERTZ = 4000000, SOUND_HERTZ = 11000000, SOUND_CYCLE = 15, COPY_HERTZ = 14318181, COPY_PART = 8, PSG_STEPS = 4,
	WIDTH = 256, HEIGHT = 224, TOP = 16, MAP = 0x400, SPRITES = 0x400, RAM = 0x800, SMALL = 0x400, PENS = 256,
	SOUNDS = 811, SOUND_RATE = 48000, DAC_PART = 8, INSIDE = 0x800, OUTSIDE = 0x1000, POLES = 3, BLOCKS = 2,
	FOOTSTEPS = 0, FOOTSTEPS_2 = 1, SKID = 2, LIFT = 17,             // LIFT: the map's first line when it isn't moved
};

static struct {
	struct ArcZ80 cpu, copy;
	struct Arc8048 sound;
	struct ArcClock clock, soundClock, stepClock;
	struct Z80Dma dma;
	struct Psg psg;
	struct ArcSamples recorded;
	int64_t dacAt;             // how far the converter's sound has got, in the processor's cycles
	int64_t blocked[BLOCKS];
	int32_t poles[POLES];
	uint32_t dacSum, dacHave;  // of the sample it is in
	uint8_t ram[2 * RAM];      // the upper half keeps the scores
	uint8_t map[MAP], sprites[SPRITES], small[SMALL];
	uint8_t scroll, bank, turned, palette;
	uint8_t nmiOn, nmiLine;    // the line stays up until the program lets it go
	uint8_t command;           // what the sound processor is told
	uint8_t lines[2];          // more of that, on its port 1 and its two test pins
	uint8_t skid, ask;         // the lines to the third circuit and to the copy's sound processor
	uint8_t dac;
	uint8_t late;
	uint8_t spare[7];
} board;
static struct {
	bool isCopy;
	const uint8_t *rom, *soundRom;
	const uint32_t *in[2], *switches, *monitor;
	uint8_t started[OUTSIDE];  // what the sound processor sees after a reset: its own program first
	struct ArcTiles tiles, objects;
	uint16_t pens[PENS / 8][8], objectPens[PENS / 8][8];
	uint32_t colors[2][PENS];
	int32_t poles[POLES], blocks[BLOCKS];
} hw;
static struct ArcZ80Bus bus, copyBus;
static struct Arc8048Bus soundBus;
static struct ArcStream tones, recordings;
static bool running;

static uint64_t now(void) {
	return running ? arcTicks(&board.clock, arcZ80Now()) : 0;
}

// --- Picture: as it is at the blank ---

static struct ArcCell cell(unsigned column, unsigned row) {
	uint8_t const code = board.map[row * 32 + column];
	return (struct ArcCell) { code | board.bank << 8, hw.pens[8 | code >> 5 | board.palette << 4], false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 32, 32, 0, (TOP + LIFT + board.scroll) & 0xFF, board.turned, board.turned, cell);
	for (const uint8_t* s = board.sprites; s < board.sprites + SPRITES; s += 4) {
		if (s[0]) {
			int const y = 240 - ((s[0] + (board.turned ? 0xF8 : 0xFA)) & 0xFF), x = s[3];
			bool const flipX = s[1] & 0x80, flipY = s[1] & 0x40;
			const uint16_t* const pens = hw.objectPens[(s[1] & 0x0F) | board.palette << 4];
			if (board.turned) {
				arcDraw(&canvas, &hw.objects, s[2], pens, !flipX, !flipY, 248 - x, 241 - y - TOP);
			} else {
				arcDraw(&canvas, &hw.objects, s[2], pens, flipX, flipY, x - 8, y + 1 - TOP);
			}
		}
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors[*hw.monitor & 1]);
}

// --- Sound ---

static void dacTo(int64_t until) {         // the converter, and the two amplifiers and the transistor after it with their capacitors
	while (board.dacAt < until) {
		int64_t const left = until - board.dacAt;
		uint32_t const some = left < DAC_PART - board.dacHave ? (uint32_t) left : DAC_PART - board.dacHave;
		board.dacSum += some * board.dac, board.dacHave += some, board.dacAt += some;
		if (board.dacHave == DAC_PART) {
			int32_t v = (int32_t) (board.dacSum << 16) / DAC_PART;
			for (unsigned n = 0; n < POLES; n++) {
				v = board.poles[n] = arcRcStep(board.poles[n], v, hw.poles[n]);
			}
			for (unsigned n = 0; n < BLOCKS; n++) {
				v = arcBlock(&board.blocked[n], hw.blocks[n], v);
			}
			v >>= 9;                       // (a level of the converter is 128 now)
			v = v > INT16_MAX ? INT16_MAX : v < INT16_MIN ? INT16_MIN : v;
			arcStreamAdd(&tones, v, v);
			board.dacSum = board.dacHave = 0;
		}
	}
}

static void soundTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.soundClock, ticks);
	if (hw.isCopy) {
		arcZ80Run(&board.copy, &copyBus, until);
	} else {
		arc8048Run(&board.sound, &soundBus, until);
	}
}

static uint8_t soundRead(uint8_t at) {
	uint8_t const page = board.sound.cpu.p2;
	return page & 0x80 ? board.command : hw.soundRom[(page & 0x0F) << 8 | at];
}

static void soundWrite(uint8_t at, uint8_t data) {
	(void) at;
	dacTo(board.sound.clock);
	board.dac = data;
}

static uint8_t soundIn(unsigned port) {
	return port == 0 ? soundRead(0) : port == 1 ? board.lines[0] : board.sound.cpu.p2 & 0xEF;
}

static void soundSees(void) {              // a line of port 2 decides whether the program in the chip or the one beside it runs
	soundBus.program = board.sound.cpu.p2 & 0x20 ? hw.started : hw.soundRom;
}

static void soundOut(unsigned port, uint8_t data) {
	(void) data;
	if (port == 2) {
		soundSees();
	}
}

static bool soundTest(unsigned n) {
	return board.lines[1] >> n & 1;
}

static void recordingStart(unsigned which) {
	if (!arcSamplePlaying(&board.recorded, which)) {
		arcSampleStart(&board.recorded, which, which, false);
	}
}

static void lineSet(uint8_t* lines, unsigned line, uint8_t data) {
	*lines = (uint8_t) ((*lines & ~(1u << line)) | (unsigned) data << line);
}

static void soundLine(unsigned line, uint8_t data) {
	soundTo(now());
	switch (line) {
	case 0:
		if (hw.isCopy) {
			board.copy.irq |= board.ask && !data;
			board.ask = data;
		} else {
			board.sound.irq = data;
		}
		break;
	case 1: case 2: lineSet(&board.lines[1], line - 1, data); break;
	case 7:
		if (board.skid && !data) {
			recordingStart(SKID);
		}
		board.skid = data;
		break;
	default: lineSet(&board.lines[0], line - 3, data); break;
	}
}

// --- The copy's sound processor ---

static uint8_t psgIn(unsigned port) {
	return port ? 0xFF : board.command;
}

static struct PsgWiring const wiring = { .steps = PSG_STEPS, .in = psgIn };

static void psgUpTo(int64_t cycles) {
	psgTo(&board.psg, &wiring, cycles / PSG_CLOCKS, &tones);
}

static uint8_t copyRead(uint16_t at) {
	return at == 0x4000 ? psgRead(&board.psg, &wiring) : 0;
}

static void copyWrite(uint16_t at, uint8_t data) {
	if (at == 0x4000) {
		psgUpTo(arcZ80Now());
		psgWrite(&board.psg, &wiring, data);
	} else if (at == 0x6000) {
		psgAddress(&board.psg, data);
	}
}

static void copyAcknowledge(void) {
	board.copy.irq = 0;
}

// --- The processor ---

static uint8_t memoryRead(uint16_t at);
static void memoryWrite(uint16_t at, uint8_t data);
static struct Z80DmaWiring const dmaWiring = { memoryRead, memoryWrite, NULL, NULL };

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0x7C00: return (uint8_t) *hw.in[0];
	case 0x7C80: return (uint8_t) *hw.in[1];
	case 0x7F80: return (uint8_t) *hw.switches;
	default: return 0;
	}
}

static void latchWrite(unsigned line, uint8_t data) {
	switch (line) {
	case 0: board.bank = data; break;
	case 2: board.turned = data; break;
	case 3: board.palette = data; break;
	case 4: board.nmiOn = data, board.nmiLine &= data; break;
	case 5: arcZ80Wait((int) z80DmaReady(&board.dma, &dmaWiring, data)); break;
	default: break;                        // (6 and 7 count coins)
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at == 0x7D00) {
		board.scroll = data;
	} else if (at == 0x7E00) {
		soundTo(now());
		board.command = data;
	} else if (at >= 0x7E80 && at < 0x7E88) {
		latchWrite(at & 7, data & 1);
	} else if (at >= 0x7F00 && at < (hw.isCopy ? 0x7F01 : 0x7F08)) {
		soundLine(at & 7, data & 1);
	} else if ((at == 0x7C00 || at == 0x7C80) && !hw.isCopy) {
		recordingStart(at == 0x7C00 ? FOOTSTEPS : FOOTSTEPS_2);
	}
}

static uint8_t memoryRead(uint16_t at) {
	const uint8_t* const page = bus.read[at >> 8];
	return page ? page[at & 0xFF] : readOther(at);
}

static void memoryWrite(uint16_t at, uint8_t data) {
	uint8_t* const page = bus.write[at >> 8];
	if (page) {
		page[at & 0xFF] = data;
	} else {
		writeOther(at, data);
	}
}

static uint8_t portIn(uint16_t port) {
	return port & 0xFF ? 0 : z80DmaRead(&board.dma);
}

static void portOut(uint16_t port, uint8_t data) {
	if (!(port & 0xFF)) {
		arcZ80Wait((int) z80DmaWrite(&board.dma, &dmaWiring, data));
	}
}

// --- The board ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = TICKS;
	board.soundClock.hertz = hw.isCopy ? COPY_HERTZ : SOUND_HERTZ;
	board.soundClock.base = (uint64_t) TICKS * (hw.isCopy ? COPY_PART : SOUND_CYCLE);
	board.stepClock.hertz = COPY_HERTZ, board.stepClock.base = (uint64_t) TICKS * COPY_PART * PSG_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.soundClock.rest %= board.soundClock.base, board.stepClock.rest %= board.stepClock.base;
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.copy);
	arc8048Loaded(&board.sound);
	board.cpu.event = board.copy.event = INT64_MAX;
	z80DmaLoaded(&board.dma);
	psgLoaded(&board.psg);
	arcStreamLoaded(&tones);
	arcStreamLoaded(&recordings);
	board.dacAt = board.dacAt < -100000 || board.dacAt > 100000 ? 0 : board.dacAt;
	board.dacHave %= DAC_PART, board.dacSum = board.dacSum > DAC_PART * 255 ? 0 : board.dacSum;
	board.bank &= 1, board.turned &= 1, board.palette &= 1, board.nmiOn &= 1, board.nmiLine &= 1, board.skid &= 1, board.ask &= 1, board.late &= 1;
	soundSees();
}

static void colorsLoad(const uint8_t* proms) {
	static struct Net const nets[2] = {
		{ NET_TTL, NET_SANYO, 5000, { { NET_DARLINGTON, 3, 470, 0, { 1000, 470, 220 } }, { NET_DARLINGTON, 3, 470, 0, { 1000, 470, 220 } }, { NET_EMITTER, 2, 680, 0, { 470, 220 } } } },
		{ NET_TTL, NET_PLAIN, 5000, { { NET_DARLINGTON, 3, 470, 0, { 1000, 470, 220 } }, { NET_DARLINGTON, 3, 470, 0, { 1000, 470, 220 } }, { NET_EMITTER, 2, 680, 0, { 470, 220 } } } },
	};
	for (unsigned n = 0; n < 2; n++) {
		for (unsigned i = 0; i < PENS; i++) {
			uint8_t const bits = proms[n * PENS + i];
			hw.colors[n][i] = (uint32_t) netLevel(&nets[n], 0, bits >> 5) << 16 | (uint32_t) netLevel(&nets[n], 1, bits >> 2 & 7) << 8
				| netLevel(&nets[n], 2, bits & 3);
		}
		netSpread(hw.colors[n], PENS);
	}
	for (unsigned set = 0; set < PENS / 8; set++) {
		for (unsigned dot = 0; dot < 8; dot++) {
			hw.pens[set][dot] = (uint16_t) (set * 8 + dot);
			hw.objectPens[set][dot] = (uint16_t) (dot ? set * 8 + dot : ARC_CLEAR);
		}
	}
}

static bool tilesLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("gfx1"), *const objects = arcMemory("gfx2");
	struct ArcLayout layout = { .width = 8, .height = 8, .planes = 2, .count = 512, .step = 64, .plane = { 512 * 64, 0 } };
	struct ArcLayout object = { .width = 16, .height = 16, .planes = 3, .count = 256, .step = 128, .plane = { 2 * 256 * 256, 256 * 256, 0 } };
	for (unsigned i = 0; i < 16; i++) {
		layout.x[i] = i, layout.y[i] = 8 * i;
		object.x[i] = i < 8 ? i : 256 * 16 * 8 + i - 8, object.y[i] = 8 * i;
	}
	return tiles && objects && arcTilesLoad(&hw.tiles, tiles, &layout) && arcTilesLoad(&hw.objects, objects, &object);
}

static void filtersLoad(void) {
	double const rate = (double) SOUND_HERTZ / SOUND_CYCLE / DAC_PART;
	hw.poles[0] = arcRcPart(125420, 1e-9, rate);       // two around the second amplifier: 1,269 and 7,395 hertz
	hw.poles[1] = arcRcPart(21522, 1e-9, rate);
	hw.poles[2] = arcRcPart(4751, 22e-9, rate);        // where all of the board's sounds meet
	hw.blocks[0] = arcRcPart(22430, 1e-6, rate) >> 2;  // the capacitors before and after the transistor
	hw.blocks[1] = arcRcPart(10000, 4.7e-6, rate) >> 2;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	arcSamplesFree();
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	hw.isCopy = !strcmp(set->machine, "masao");
	const struct ArcMemory* const sound = arcMemory(hw.isCopy ? "audiocpu" : "soundrom");
	if (!program || program->size < 0x10000 || !proms || proms->size < 2 * PENS || !sound || sound->size < OUTSIDE || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	hw.rom = program->data, hw.soundRom = sound->data;
	hw.in[0] = arcPort("IN0"), hw.in[1] = arcPort("IN1"), hw.switches = arcPort("DSW"), hw.monitor = arcPort("MONITOR");
	colorsLoad(proms->data);
	filtersLoad();

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut;
	arcZ80Map(&bus, 0x0000, 0x5FFF, hw.rom, NULL);
	arcZ80Map(&bus, 0x6000, 0x6FFF, board.ram, board.ram);
	arcZ80Map(&bus, 0x7000, 0x73FF, board.sprites, board.sprites);
	arcZ80Map(&bus, 0x7400, 0x77FF, board.map, board.map);
	arcZ80Map(&bus, 0xF000, 0xFFFF, hw.rom + 0xF000, NULL);
	memset(&copyBus, 0, sizeof(copyBus));
	copyBus.readOther = copyRead, copyBus.writeOther = copyWrite, copyBus.acknowledge = copyAcknowledge;
	if (hw.isCopy) {
		arcZ80Map(&copyBus, 0x0000, 0x0FFF, hw.soundRom, NULL);
		arcZ80Map(&copyBus, 0x2000, 0x23FF, board.small, board.small);
	} else {
		// The program inside the chip isn't known. All that it has to do is to start the one beside it.
		static const uint8_t start[] = { 0xF5, 0x04, 0x00 };
		memcpy(hw.started, start, sizeof(start));
		memcpy(hw.started + INSIDE, hw.soundRom + INSIDE, OUTSIDE - INSIDE);
		static const char* const names[] = { "run", "luigirun", "skid", NULL };
		arcSamplesLoad("mario", names, problem, size);
	}
	soundBus = (struct Arc8048Bus) { hw.started, OUTSIDE - 1, 0x7F, soundIn, soundOut, soundRead, soundWrite, soundTest, NULL };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) TICKS / FRAME, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram, RAM, 0x6000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.ram + RAM, RAM, 0x6800 };
	arcWatched[2] = (struct ArcWork) { board.map, MAP, 0x7400 };
	arcWatched[3] = (struct ArcWork) { board.sprites, SPRITES, 0x7000 };
	arcKept = (struct ArcKept) { board.ram + RAM, RAM };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&tones);
	arcStreamPart(&recordings);
	return true;
}

static void power(void) {
	uint8_t kept[RAM];
	memcpy(kept, board.ram + RAM, RAM);
	memset(&board, 0, sizeof(board));
	memcpy(board.ram + RAM, kept, RAM);
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.copy);
	arc8048Power(&board.sound);
	z80DmaPower(&board.dma);
	psgPower(&board.psg);
	arcSamplesPower(&board.recorded);
	arcStreamSet(&tones, hw.isCopy ? (double) COPY_HERTZ / COPY_PART / PSG_CLOCKS / PSG_STEPS : (double) SOUND_HERTZ / SOUND_CYCLE / DAC_PART, arcOutput.soundRate,
		hw.isCopy ? 0.25 : 0.7875);
	arcStreamSet(&recordings, SOUND_RATE, arcOutput.soundRate, 0.95);  // (as loud as the circuit above 200 Hz; the recordings have less below)
	soundSees();
	board.scroll = (uint8_t) -LIFT;        // (what the latch holds before the program writes to it isn't known; so MAME starts)
	board.late = arcMameLike;              // (MAME's screens start at a blank that nobody is told of)
}

static void frame(void) {
	clocksSet();
	if (!board.late && board.nmiOn && !board.nmiLine) {
		board.nmiLine = 1, board.cpu.nmi = 1;
	}
	board.late = 0;
	int64_t const cycles = arcCycles(&board.clock, FRAME), sounds = arcCycles(&board.soundClock, FRAME), steps = arcCycles(&board.stepClock, FRAME);
	running = true;
	arcZ80Run(&board.cpu, &bus, blankCycles(&board.clock, FRAME, TICKS));
	running = false;
	soundTo(FRAME);
	if (hw.isCopy) {
		psgTo(&board.psg, &wiring, steps, &tones);
	} else {
		dacTo(sounds);
	}
	show();

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&tones, sums, SOUNDS);
	if (!hw.isCopy) {
		arcSamplesTo(&board.recorded, SOUNDS, SOUND_RATE, &recordings);
		arcStreamMix(&recordings, sums, SOUNDS);
	}
	arcSoundFinish(sums, SOUNDS);
	arcClockFrame(&board.clock, FRAME);
	arcClockFrame(&board.soundClock, FRAME);
	int64_t const stepped = arcClockFrame(&board.stepClock, FRAME);
	psgFrame(&board.psg, hw.isCopy ? stepped : 0);
	arcZ80Frame(&board.cpu, cycles);
	arcZ80Frame(&board.copy, hw.isCopy ? sounds : 0);
	arc8048Frame(&board.sound, hw.isCopy ? 0 : sounds);
	board.dacAt -= hw.isCopy ? 0 : sounds;
}

static void mode(void) {
}

const struct ArcBoard marioBoard = { "Nintendo's board of 1983 with a Z80 DMA", load, unload, power, frame, mode };

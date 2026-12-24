/* Copyright (c) Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's capcom/sf.cpp (BSD-3-Clause). */

// Capcom's board of 1987 for a fighting game: characters, two scrolled maps out of ROMs, 128 objects of 16 x 16 or 32 x 32 dots, a Z80 with a
// YM2151 for the music, and one without any RAM that plays recorded voices on two MSM5205s. Some have an 8751 that stops the 68000 while it works
// on its bus.

#include "sf.h"
#include "capsound.h"
#include "../cpu8051.h"
#include "../dac.h"
#include "../msm5205.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, TICKS_FRAME = BASE_HERTZ / 60, HERTZ = 8000000, GUARD_HERTZ = 8000000, SOUND_HERTZ = 3579545,
	WIDTH = 384, LEFT = 64, TOP = 16, HEIGHT = 224,          // a frame starts with the line below the picture
	RAM = 0x4000, LIST = 0x3000, OBJECT = 0x20, TEXT = 0x800, COLORS = 0x400,  // in words; the list of objects is the end of the RAM
	ROOM = 0x8000,                                           // a bank of the voices' Z80
	ASK = BASE_HERTZ / 8000, CAPTURE = BASE_HERTZ / 64000, STEPS = BASE_HERTZ / 48000,  // its interrupts; an MSM5205's six clocks; a sample
};
enum Layer { FRONT, NEAR, FAR, OBJECTS, LAYERS };            // characters, the first map, the one behind it, the objects

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, guardClock, voiceClock;
	struct CapSound sound;
	struct Arc8051 guard;
	struct ArcZ80 voice;
	struct ArcDac dac;
	int64_t due[2], ask;                                     // when the nibble on each MSM5205's pins counts, and the voices' Z80's next interrupt, in ticks
	uint16_t ram[RAM], text[TEXT], colors[COLORS];
	uint16_t scroll[2];                                      // of the first map, and of the one behind it
	int16_t level[2];
	struct Msm5205 msm[2];
	uint8_t pins[2], bank;                                   // what is on the MSM5205s' pins; and the voices' bank
	uint8_t layers, asks, halted, odd, late;                 // odd: the lowest address line of the 8751's
	uint8_t spare[4];
} board;
static struct {
	unsigned level;                                          // of the interrupt that the blank asks for
	bool guarded;
	const uint32_t* port[8];                                 // NULL for one that isn't there
	const uint8_t *maps, *voices;
	unsigned banks;
	struct ArcTiles tiles[LAYERS];
	uint16_t pens[LAYERS][16][16];
	uint32_t shades[COLORS];
	struct CapSoundWiring wiring;
} hw;
static struct Arc68kBus bus;
static struct Arc8051Bus guardBus;
static struct ArcZ80Bus voiceBus;
static struct ArcStream spoken;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The voices ---

static int64_t voiceAt(int64_t ticks) {                      // the first of its Z80's cycles that isn't before that
	int64_t const cycles = arcCycles(&board.voiceClock, (uint64_t) (ticks < 0 ? 0 : ticks));
	return cycles + (ticks > 0 && arcTicks(&board.voiceClock, cycles) < (uint64_t) ticks);
}

static void voiceNext(void) {
	int64_t first = board.ask;
	for (unsigned i = 0; i < 2; i++) {
		first = board.due[i] < first ? board.due[i] : first;
	}
	board.voice.event = voiceAt(first);
}

static void voiceEvent(int64_t now) {
	for (unsigned i = 0; i < 2; i++) {
		if (board.due[i] == INT64_MAX || now < voiceAt(board.due[i])) {
			continue;
		}
		arcDacTo(&board.dac, STEPS, board.due[i], &spoken);
		board.level[i] = 0;
		if (board.pins[i] & 0x80) {
			msm5205Reset(&board.msm[i]);
		} else {
			board.level[i] = (int16_t) (msm5205Next(&board.msm[i], board.pins[i] & 15) * 8);
		}
		int16_t const sum = (int16_t) (board.level[0] + board.level[1]);
		arcDacLevels(&board.dac, sum, sum);
		board.due[i] = INT64_MAX;
	}
	if (now >= voiceAt(board.ask)) {
		board.voice.irq = 1;
		board.ask += ASK;
	}
	voiceNext();
}

static void voiceTaken(void) {
	board.voice.irq = 0;
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t voiceIn(uint16_t port) {
	return (port & 0xFF) == 1 ? board.sound.latch[0] : 0;
}

static void voiceBankSet(void) {
	arcZ80Map(&voiceBus, 0x8000, 0xFFFF, hw.voices + (1 + board.bank % hw.banks) * ROOM, NULL);
}

static void voiceOut(uint16_t port, uint8_t data) {
	unsigned const n = port & 0xFF;
	if (n < 2) {                                             // (its write is the MSM5205's clock too)
		board.pins[n] = data;
		board.due[n] = (int64_t) arcTicks(&board.voiceClock, arcZ80Now()) + CAPTURE;
		voiceNext();
	} else if (n == 2) {
		board.bank = data;
		voiceBankSet();
	}
}

static void soundTo(uint64_t ticks) {
	capSoundTo(ticks);
	arcZ80Run(&board.voice, &voiceBus, arcCycles(&board.voiceClock, ticks));
}

// --- The 8751 ---

static uint64_t guardNow(void) {
	return arcTicks(&board.guardClock, board.guard.clock);
}

static uint32_t guardPlace(uint16_t at) {
	uint32_t const place = at * 2u + board.odd;
	return place & 0x8000 ? 0xFF8000 | place : 0xC00000 | (place & 0x7FFF);
}

static uint8_t guardRead(uint16_t at) {
	return arc68kByteRead(&bus, guardPlace(at));
}

static void guardWrite(uint16_t at, uint8_t data) {
	arc68kByteWrite(&bus, guardPlace(at), data);
}

static uint8_t guardIn(unsigned port) {
	(void) port;
	return 0xFF;
}

static void guardOut(unsigned port, uint8_t data) {
	if (port == 3) {
		board.odd = data >> 4 & 1;
		if (!(data & 2)) {
			board.guard.int0 = 0, board.halted = 0;
		}
	}
}

// --- The 68000 ---

static void interrupts(void) {
	arc68kIrq(&board.cpu, board.asks ? (int) hw.level : 0);
}

static void acknowledge(int level) {
	(void) level;
	board.asks = 0;
	interrupts();
}

static void shadeSet(unsigned n) {
	unsigned const color = board.colors[n];
	hw.shades[n] = ((color >> 8 & 15) << 16 | (color >> 4 & 15) << 8 | (color & 15)) * 0x11;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	uint32_t const at = address & 0xFFFFFF;
	(void) mask;
	if (at >= 0xC00000 && at < 0xC00010) {
		const uint32_t* const port = hw.port[(at & 15) / 2];
		return port ? (uint16_t) *port : 0xFFFF;
	}
	return at >= 0xB00000 && at < 0xB00800 ? board.colors[(at - 0xB00000) / 2] : 0xFFFF;
}

static void mix(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static void guardCall(uint64_t ticks) {
	arc8051Run(&board.guard, &guardBus, arcCycles(&board.guardClock, ticks));
	board.guard.int0 = 1, board.halted = 1;
	arc68kStop();
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t const at = address & 0xFFFFFF;
	if (at >= 0xB00000 && at < 0xB00800) {
		mix(&board.colors[(at - 0xB00000) / 2], data, mask);
		shadeSet((at - 0xB00000) / 2);
		return;
	}
	bool const low = mask & 0xFF;
	switch (at & 0xFFFFFE) {
	case 0xC00010:
		if (low) {
			arcCoinLocks(3, ~data >> 4 & 3);
		}
		break;
	case 0xC00014: mix(&board.scroll[0], data, mask); break;
	case 0xC00018: mix(&board.scroll[1], data, mask); break;
	case 0xC0001A: board.layers = low ? (uint8_t) data : board.layers; break;
	case 0xC0001C:
		if (low) {
			soundTo(board.halted ? guardNow() : nowTicks());
			capSoundWrite(0, (uint8_t) data);
			capSoundNmi();
		}
		break;
	case 0xC0001E:
		if (hw.guarded && !board.halted) {
			guardCall(nowTicks());
		}
		break;
	default: break;
	}
}

static void cpuTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.clock, ticks);
	while (board.cpu.clock < until) {
		if (!board.halted) {
			arc68kRun(&board.cpu, &bus, until);
			continue;
		}
		while (board.halted && guardNow() < ticks) {
			arc8051Run(&board.guard, &guardBus, board.guard.clock + 1);
		}
		// (What is left of the instruction that stopped it, the reading of a word of the program, has still to wait.)
		int64_t const now = board.halted ? until : arcCycles(&board.clock, guardNow()) + 4;
		board.cpu.clock = now > board.cpu.clock ? now : board.cpu.clock;
	}
}

// --- The picture ---

static struct ArcCell text(unsigned column, unsigned row) {
	unsigned const word = board.text[row * 64 + column];
	return (struct ArcCell) { word & 0x3FF, hw.pens[FRONT][word >> 12], word & 0x400, word & 0x800 };
}

static struct ArcCell tile(unsigned layer, const uint8_t* map, unsigned column, unsigned row) {
	const uint8_t* const at = map + 2 * (column * 16 + row);
	const uint8_t* const more = at + 0x10000;
	return (struct ArcCell) { at[1] | (uint32_t) more[1] << 8, hw.pens[layer][at[0] & 15], more[0] & 1, more[0] & 2 };
}

static struct ArcCell far(unsigned column, unsigned row) {
	return tile(FAR, hw.maps, column, row);
}

static struct ArcCell near(unsigned column, unsigned row) {
	return tile(NEAR, hw.maps + 0x20000, column, row);
}

static bool turned(void) {
	return board.layers & 4;
}

static uint32_t objectTile(uint32_t n) {                     // (two of its address lines are crossed)
	return n ^ ((n >> 3 ^ n >> 4) & 1) * 0x18;
}

static void objectsShow(void) {
	for (int i = RAM - LIST - OBJECT; i >= 0; i -= OBJECT) {
		const uint16_t* const o = board.ram + LIST + i;
		unsigned const look = o[1], size = look & 0x400 ? 2 : 1;
		bool const flipX = !(look & 0x100) == turned(), flipY = !(look & 0x200) == turned();
		int const x = turned() ? 512 - 16 * (int) size - o[3] : o[3], y = turned() ? 256 - 16 * (int) size - o[2] : o[2];
		for (unsigned part = 0; part < size * size; part++) {
			unsigned const right = part % 2, down = part / 2;
			uint32_t const number = o[0] + (right ^ (flipX && size == 2)) + 16 * (down ^ (flipY && size == 2));
			arcDraw(&canvas, &hw.tiles[OBJECTS], objectTile(number), hw.pens[OBJECTS][look & 15], flipX, flipY, x + 16 * (int) right - LEFT, y + 16 * (int) down - TOP);
		}
	}
}

static void show(void) {
	arcCanvasStart(&canvas, 0);
	if (board.layers & 0x20) {
		arcMap(&canvas, &hw.tiles[FAR], 2048, 16, LEFT + board.scroll[1], TOP, turned(), turned(), far);
	}
	if (board.layers & 0x40) {
		arcMap(&canvas, &hw.tiles[NEAR], 2048, 16, LEFT + board.scroll[0], TOP, turned(), turned(), near);
	}
	if (board.layers & 0x80) {
		objectsShow();
	}
	if (board.layers & 8) {
		arcMap(&canvas, &hw.tiles[FRONT], 64, 32, LEFT, TOP, turned(), turned(), text);
	}
	arcCanvasShow(&canvas, 0, 0, hw.shades);
}

// --- The board ---

static void pensSet(void) {
	for (unsigned color = 0; color < 16; color++) {
		for (unsigned dot = 0; dot < 16; dot++) {
			hw.pens[FRONT][color][dot] = dot % 4 == 3 ? ARC_CLEAR : (uint16_t) (0x300 + color * 4 + dot % 4);
			hw.pens[FAR][color][dot] = (uint16_t) (color * 16 + dot);
			hw.pens[NEAR][color][dot] = dot == 15 ? ARC_CLEAR : (uint16_t) (0x100 + color * 16 + dot);
			hw.pens[OBJECTS][color][dot] = dot == 15 ? ARC_CLEAR : (uint16_t) (0x200 + color * 16 + dot);
		}
	}
}

static bool tilesLoad(void) {
	static const char* const names[LAYERS] = { "gfx4", "gfx2", "gfx1", "gfx3" };
	for (unsigned layer = 0; layer < LAYERS; layer++) {
		const struct ArcMemory* const memory = arcMemory(names[layer]);
		if (!memory) {
			return false;
		}
		uint32_t const half = (uint32_t) memory->size * 4;   // (in bits)
		struct ArcLayout layout = { 16, 16, 4, half / 512, 512, { 4, 0, half + 4, half }, { 0 }, { 0 } };
		if (layer == FRONT) {
			layout = (struct ArcLayout) { 8, 8, 2, (uint32_t) memory->size / 16, 128, { 4, 0 }, { 0 }, { 0 } };
		}
		for (unsigned i = 0; i < 16; i++) {
			layout.x[i] = i / 8 * 256 + i % 8 / 4 * 8 + i % 4, layout.y[i] = i * 16;
		}
		if (!arcTilesLoad(&hw.tiles[layer], memory, &layout)) {
			return false;
		}
	}
	return true;
}

static void clocksSet(void) {
	arcClockSet(&board.clock, HERTZ, BASE_HERTZ);
	arcClockSet(&board.guardClock, GUARD_HERTZ / 4, BASE_HERTZ * (uint64_t) (ARC_8051_DIVIDER / 4));
	arcClockSet(&board.voiceClock, SOUND_HERTZ, BASE_HERTZ);
}

static void stateLoaded(void) {
	int64_t const least = -(int64_t) ((uint64_t) ARC_Z80_LATE * BASE_HERTZ / SOUND_HERTZ);
	uint64_t const rests[3] = { board.clock.rest, board.guardClock.rest, board.voiceClock.rest };
	clocksSet();
	board.clock.rest = rests[0] % board.clock.base, board.guardClock.rest = rests[1] % board.guardClock.base, board.voiceClock.rest = rests[2] % board.voiceClock.base;
	arc68kLoaded(&board.cpu);
	arc8051Loaded(&board.guard);
	capSoundLoaded();
	arcZ80Loaded(&board.voice);
	arcDacLoaded(&board.dac, STEPS);
	arcStreamLoaded(&spoken);
	for (unsigned i = 0; i < 2; i++) {
		msm5205Loaded(&board.msm[i]);
		board.due[i] = board.due[i] < least || board.due[i] > CAPTURE ? INT64_MAX : board.due[i];
	}
	board.ask = board.ask < least || board.ask > ASK ? ASK : board.ask;
	board.asks &= 1, board.odd &= 1, board.late &= 1;
	board.halted = board.halted && hw.guarded;
	voiceBankSet();
	voiceNext();
	interrupts();
	for (unsigned i = 0; i < COLORS; i++) {
		shadeSet(i);
	}
}

static void unload(void) {
	for (unsigned i = 0; i < LAYERS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	const char* const machine = arcGame.set->machine;
	bool const pads = !strcmp(machine, "sfan") || !strcmp(machine, "sfp");
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const voices = arcMemory("audio2");
	const struct ArcMemory *const maps = arcMemory("tilerom"), *const guard = arcMemory("protcpu");
	memset(&hw, 0, sizeof(hw));
	hw.guarded = !strcmp(machine, "sfjp");
	hw.level = !strcmp(machine, "sfp") ? 6 : 1;
	bool const good = program && program->size >= 0x50000 && sound && sound->size >= 0x8000 && voices && voices->size >= 2 * ROOM && maps && maps->size >= 0x40000
		&& (!hw.guarded || (guard && guard->size >= 0x1000));
	if (!good || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	hw.maps = maps->data, hw.voices = voices->data, hw.banks = (unsigned) (voices->size / ROOM) - 1;
	const char* const ports[8] = { "IN0", "IN1", pads ? "PUNCH" : hw.guarded ? "IN2" : NULL, pads ? "KICK" : NULL, "DSW1", "DSW2", "SYSTEM", NULL };
	for (unsigned i = 0; i < 8; i++) {
		hw.port[i] = ports[i] ? arcPort(ports[i]) : NULL;
	}
	pensSet();
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0, 0x4FFFF, program->data, NULL);
	arc68kMap(&bus, 0x800000, 0x800FFF, board.text, board.text);
	arc68kMap(&bus, 0xFF8000, 0xFFFFFF, board.ram, board.ram);
	guardBus = (struct Arc8051Bus) { .rom = hw.guarded ? guard->data : NULL, .mask = 0xFFF, .read = guardRead, .write = guardWrite, .in = guardIn, .out = guardOut };
	memset(&voiceBus, 0, sizeof(voiceBus));
	voiceBus.readOther = nothing, voiceBus.writeOther = nowhere, voiceBus.in = voiceIn, voiceBus.out = voiceOut;
	voiceBus.event = voiceEvent, voiceBus.acknowledge = voiceTaken;
	arcZ80Map(&voiceBus, 0x0000, 0x7FFF, hw.voices, NULL);
	hw.wiring = (struct CapSoundWiring) {
		.chips = CAPSOUND_OPM, .hertz = SOUND_HERTZ, .chipHertz = SOUND_HERTZ, .programEnd = 0x7FFF, .ram = 0xC000, .latches = 1, .latch = { 0xC800 },
		.chip = { 0xE000 }, .asks = true, .stereo = true, .fm = 0.60,
	};
	capSoundWire(&board.sound, &hw.wiring, sound->data, BASE_HERTZ);
	arcStreamPart(&spoken);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = 60;
	arcOutput.soundRate = capSoundRate();
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0xFF8000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.text, sizeof(board.text), 0x800000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0xB00000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc8051Reset(&board.guard);
	capSoundPower();
	arcZ80Power(&board.voice);
	board.voice.vector = 0xFF;
	arcDacPower(&board.dac);
	msm5205Reset(&board.msm[0]);
	msm5205Reset(&board.msm[1]);
	arcStreamSet(&spoken, (double) BASE_HERTZ / STEPS, arcOutput.soundRate, 1.0);
	board.due[0] = board.due[1] = INT64_MAX, board.ask = ASK;
	voiceBankSet();
	voiceNext();
	arc68kPower(&board.cpu, &bus);
	for (unsigned i = 0; i < COLORS; i++) {
		shadeSet(i);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.asks |= !board.late;
	board.late = 0;
	interrupts();
	cpuTo(TICKS_FRAME);
	if (hw.guarded) {
		arc8051Run(&board.guard, &guardBus, arcCycles(&board.guardClock, TICKS_FRAME));
		board.guard.clock -= arcClockFrame(&board.guardClock, TICKS_FRAME);
	}
	soundTo(TICKS_FRAME);
	show();

	unsigned const n = capSoundFrame(TICKS_FRAME, sums);
	arcDacTo(&board.dac, STEPS, TICKS_FRAME, &spoken);
	arcStreamMix(&spoken, sums, n);
	arcSoundFinish(sums, n);
	arcDacFrame(&board.dac, TICKS_FRAME);
	board.ask -= TICKS_FRAME;
	for (unsigned i = 0; i < 2; i++) {
		board.due[i] -= board.due[i] == INT64_MAX ? 0 : TICKS_FRAME;
	}
	arcZ80Frame(&board.voice, arcClockFrame(&board.voiceClock, TICKS_FRAME));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard sfBoard = { "Capcom's board with two speech chips", load, unload, power, frame, mode };

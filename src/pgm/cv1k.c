/* Copyright (c) David Haywood, Luca Elia, MetalliC
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cave/cv1k.cpp (BSD-3-Clause). */

// Cave's CV1000 boards: an SH-3 with 8 MB of memory (16 on the later one), a drawing chip in an FPGA with 64 MB of its own (cv1kdraw.c), a NAND flash with
// the pictures, which the program unpacks and sends to that chip, a YMZ770 for the sound, and a clock chip whose EEPROM keeps the settings and the scores.

#include "cv1k.h"

#include "cpush3.h"
#include "cv1kdraw.h"
#include "k9f1g08.h"
#include "rtc9701.h"
#include "ymz770.h"
#include "../simd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	WIDE = 320, HIGH = 240, HERTZ = 102400000, SOUND_HERTZ = 16384000, SOUND_RATE = 48000, PROGRAM = 0x400000, RAM = 0x800000, RAM_LATER = 0x1000000,
	FRAME_PARTS = 7503,           // a frame is HERTZ / 60.024 clocks: FRAME_WHOLE, and FRAME_REST of so many parts
	FRAME_WHOLE = 1705984, FRAME_REST = 2048,
	BLANK_LINE = 2, BLANK_PULSE = 3 * FRAME_WHOLE / 262,  // the interrupt that the screen's sync pulse asks for, and how long that is (three lines)
	RAM_AT = 0x0C000000, FLASH_AT = 0x10000000, SOUND_AT = 0x10400000, SERIAL_AT = 0x10C00000, CHIP_AT = 0x18000000, CHIP_BYTES = 0x58, AREA = 0x00400000,
	SERIAL_DATA = 1, SERIAL_CLOCK = 2, SERIAL_SELECT = 4,
	WATCHED = 0x20000,            // of the RAM, for arcrun
};
enum { CHIP_START = 0x04, CHIP_LIST = 0x08, CHIP_READY = 0x10, CHIP_SCROLL_X = 0x14, CHIP_SCROLL_Y = 0x18, CHIP_ONES = 0x24, CHIP_ONES_TOO = 0x28,
	CHIP_CLIP_X = 0x40, CHIP_CLIP_Y = 0x44, CHIP_SWITCHES = 0x50, IS_READY = 0x10 };

static struct {                   // everything that changes, but for the large memories
	struct ArcSh3 cpu;
	struct Ymz770 sound;
	struct ArcClock soundClock, mixClock;
	struct Rtc9701 clock;
	struct K9f1g08 flash;
	struct Cv1kDraw chip;
	int64_t drawn;                // until when the drawing chip works
	int64_t frameClocks;          // how long this frame is
	uint32_t frameRest;
	uint8_t late;
	uint8_t spare[3];
} board;
static uint8_t eeprom[RTC9701_BYTES];
static struct {
	struct ArcSh3Bus bus;
	struct Cv1kMemory memory;
	struct Ymz770Rom samples;
	const uint8_t* flash;
	uint32_t flashSize;
	const uint32_t *ports[4], *switches;
	uint32_t* ram;
	uint32_t watchedAt;
} hw;
static struct ArcStream voices;
static uint16_t watched[WATCHED / 2];

// --- The processor's bus ---

static void soundTo(int64_t clock) {
	ymz770To(&board.sound, &hw.samples, arcCycles(&board.soundClock, (uint64_t) clock), &voices);
}

static uint32_t chipRead(unsigned at) {
	int64_t const now = arcSh3Now();
	arcSh3Steady(at == CHIP_READY && now < board.drawn ? board.drawn : INT64_MAX);
	switch (at) {
	case CHIP_READY:
		return now < board.drawn ? 0 : IS_READY;
	case CHIP_ONES: case CHIP_ONES_TOO:
		return 0xFFFFFFFF;
	case CHIP_SWITCHES:
		return *hw.switches;
	default:
		return 0;
	}
}

static void chipWrite(unsigned at, uint32_t data, uint32_t mask) {
	uint32_t* const reg = at == CHIP_LIST ? &board.chip.list : at == CHIP_SCROLL_X ? &board.chip.scrollX : at == CHIP_SCROLL_Y ? &board.chip.scrollY
		: at == CHIP_CLIP_X ? &board.chip.clipX : at == CHIP_CLIP_Y ? &board.chip.clipY : NULL;
	if (reg) {
		*reg = (*reg & ~mask) | (data & mask);
	} else if (at == CHIP_START && data & mask & 1) {
		board.drawn = arcSh3Now() + cv1kDrawList(&board.chip, &hw.memory) * (HERTZ / 100000) / 10000;
	}
}

static uint8_t byteRead(uint32_t address) {
	switch (address & ~(AREA - 1u)) {
	case FLASH_AT:
		return address & 7 ? 0xFF : k9f1g08Read(&board.flash, hw.flash, hw.flashSize);
	case SERIAL_AT:
		return (address & 7) == 1 ? (uint8_t) (0xFE | rtc9701Out(&board.clock)) : 0;
	default:
		return 0;
	}
}

static void byteWrite(uint32_t address, uint8_t data) {
	unsigned const at = address & 7;
	switch (address & ~(AREA - 1u)) {
	case FLASH_AT:
		if (at == 1) {
			k9f1g08Command(&board.flash, data);
		} else if (at == 2) {
			k9f1g08Address(&board.flash, data);
		}
		break;
	case SOUND_AT:
		soundTo(arcSh3Now());
		ymz770Write(&board.sound, &hw.samples, at, data);
		break;
	case SERIAL_AT:
		if (at == 1) {
			rtc9701Set(&board.clock, eeprom, data & SERIAL_SELECT, data & SERIAL_CLOCK, data & SERIAL_DATA);
		}
		break;
	default:
		break;
	}
}

static uint32_t read(uint32_t address, int size) {
	uint32_t value = 0;
	if (address - CHIP_AT < CHIP_BYTES) {
		return chipRead((address - CHIP_AT) & ~3u) >> (4 - (unsigned) size - (address & 3)) * 8 & (size == 4 ? 0xFFFFFFFF : (1u << size * 8) - 1);
	}
	for (int i = 0; i < size; i++) {
		value = value << 8 | byteRead(address + (uint32_t) i);
	}
	return value;
}

static void write(uint32_t address, uint32_t data, int size) {
	if (address - CHIP_AT < CHIP_BYTES) {
		unsigned const shift = (4 - (unsigned) size - (address & 3)) * 8;
		chipWrite((address - CHIP_AT) & ~3u, data << shift, (size == 4 ? 0xFFFFFFFF : (1u << size * 8) - 1) << shift);
		return;
	}
	for (int i = 0; i < size; i++) {
		byteWrite(address + (uint32_t) i, (uint8_t) (data >> (size - 1 - i) * 8));
	}
}

// (Port E's bit 5: the flash is ready, as it always is here. Port J loads the FPGA with the drawing chip's circuit, bit by bit.)
static uint8_t pins(unsigned port) {
	switch (port) {
	case ARC_SH3_C: return (uint8_t) *hw.ports[0];
	case ARC_SH3_D: return (uint8_t) *hw.ports[1];
	case ARC_SH3_F: return (uint8_t) *hw.ports[2];
	case ARC_SH3_L: return (uint8_t) *hw.ports[3];
	default: return 0xFF;
	}
}

// --- The picture ---

static uint32_t colorOf(uint32_t dot) {
	uint32_t const color = (dot & 0x7C00) << 9 | (dot & 0x3E0) << 6 | (dot & 0x1F) << 3;
	return color | (color >> 5 & 0x070707);
}

static void picture(void) {
	for (unsigned y = 0; y < HIGH; y++) {
		const uint16_t* const from = hw.memory.dots + ((board.chip.scrollY + y) & (CV1K_HIGH - 1)) * CV1K_WIDE;
		uint32_t* const to = arcPicture + y * WIDE;
		for (unsigned x = 0; x < WIDE;) {
			unsigned const at = (board.chip.scrollX + x) & (CV1K_WIDE - 1);
			if (at + 8 <= CV1K_WIDE && x + 8 <= WIDE) {
				dotsColors(to + x, dotsLoad(from + at));
				x += 8;
			} else {
				to[x++] = colorOf(from[at]);
			}
		}
		for (unsigned x = 0; arcMameLike && x < WIDE; x++) {
			to[x] &= 0xF8F8F8;  // (MAME leaves the lowest bits empty)
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.soundClock, SOUND_HERTZ, HERTZ);
	arcClockRate(&board.mixClock, SOUND_RATE, HERTZ);
}

static void stateLoaded(void) {
	clocksSet();
	arcSh3Loaded(&board.cpu, &hw.bus);
	ymz770Loaded(&board.sound);
	rtc9701Loaded(&board.clock);
	k9f1g08Loaded(&board.flash);
	board.frameRest %= FRAME_PARTS;
	arcStreamLoaded(&voices);
}

static void unload(void) {
	free(hw.ram);
	free(hw.memory.dots);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const names[4] = { "PORT_C", "PORT_D", "PORT_F", "PORT_L" };
	bool const later = !strcmp(arcGame.set->machine, "cv1k_d");
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const flash = arcMemory("nand"), *const samples = arcMemory("ymz770");
	memset(&hw, 0, sizeof(hw));
	if (!later && strcmp(arcGame.set->machine, "cv1k")) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	if (!program || program->size < PROGRAM || !flash || !samples) {
		snprintf(problem, size, "A memory of this set is missing");
		return false;
	}
	uint32_t const ramSize = later ? RAM_LATER : RAM;
	hw.ram = calloc(1, ramSize);
	hw.memory = (struct Cv1kMemory) { calloc(CV1K_WIDE * CV1K_HIGH, sizeof(*hw.memory.dots)), hw.ram, ramSize };
	if (!hw.ram || !hw.memory.dots) {
		snprintf(problem, size, "There isn't enough memory for this board");
		unload();
		return false;
	}
	arcWordsToHost(program->data, PROGRAM);  // and the two words of each longword change places
	uint32_t* const words = (uint32_t*) (void*) program->data;
	for (unsigned i = 0; i < PROGRAM / 4; i++) {
		words[i] = words[i] << 16 | words[i] >> 16;
	}
	hw.bus = (struct ArcSh3Bus) { .rom = words, .romSize = PROGRAM, .ram = hw.ram, .ramSize = ramSize, .read = read, .write = write, .pins = pins };
	hw.flash = flash->data, hw.flashSize = flash->size;
	hw.samples = (struct Ymz770Rom) { samples->data, samples->size, false };
	for (unsigned i = 0; i < 4; i++) {
		hw.ports[i] = arcPort(names[i]);
	}
	hw.switches = arcPort("DSW");
	hw.watchedAt = later ? 0x1C0000 : 0x40000;  // (where the program keeps its variables)

	arcOutput.width = WIDE, arcOutput.height = HIGH;
	arcOutput.frameRate = (double) HERTZ / (FRAME_WHOLE + (double) FRAME_REST / FRAME_PARTS);
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ARC_BIG(hw.ram), ramSize, RAM_AT };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) watched, sizeof(watched), RAM_AT + hw.watchedAt };
	arcKept = (struct ArcKept) { eeprom, sizeof(eeprom) };
	memset(eeprom, 0xFF, sizeof(eeprom));
	arcStreamPart(&voices);
	arcStatePart(hw.ram, ramSize, NULL);
	arcStatePart(hw.memory.dots, CV1K_WIDE * CV1K_HIGH * sizeof(*hw.memory.dots), NULL);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(hw.ram, 0, hw.bus.ramSize);
	memset(hw.memory.dots, 0, CV1K_WIDE * CV1K_HIGH * sizeof(*hw.memory.dots));
	clocksSet();
	ymz770Power(&board.sound);
	arcStreamSet(&voices, (double) SOUND_HERTZ / YMZ770_SAMPLE, SOUND_RATE, YMZ770_GAIN);
	rtc9701Power(&board.clock, arcTime());
	k9f1g08Power(&board.flash);
	arcSh3Power(&board.cpu, &hw.bus);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	hw.bus.flat = arcMameLike;  // (to be compared with its interpreter, by -nodrc: its recompiler counts the bus, but not the fetching of most instructions)
	board.frameRest += FRAME_REST;
	board.frameClocks = FRAME_WHOLE + board.frameRest / FRAME_PARTS;
	board.frameRest %= FRAME_PARTS;
	if (!board.late) {
		arcSh3Pin(&board.cpu, BLANK_LINE, true);
		arcSh3Run(&board.cpu, &hw.bus, BLANK_PULSE);
		arcSh3Pin(&board.cpu, BLANK_LINE, false);
	}
	board.late = 0;
	arcSh3Run(&board.cpu, &hw.bus, board.frameClocks);
	soundTo(board.frameClocks);
	if (!arcPictureSkipped) {
		picture();
	}
	rtc9701Run(&board.clock, (uint32_t) board.frameClocks, HERTZ);
	arcSh3Frame(&board.cpu, board.frameClocks);
	board.drawn = board.drawn > board.frameClocks ? board.drawn - board.frameClocks : 0;
	ymz770Frame(&board.sound, arcClockFrame(&board.soundClock, (uint64_t) board.frameClocks));

	unsigned const samples = (unsigned) arcClockFrame(&board.mixClock, (uint64_t) board.frameClocks);
	memset(sums, 0, 2 * samples * sizeof(sums[0]));
	arcStreamMix(&voices, sums, samples);
	for (unsigned i = 0; i < samples; i++) {  // (one speaker, on the chip's right output; the left one isn't connected)
		sums[2 * i] = sums[2 * i + 1];
	}
	arcSoundFinish(sums, samples);
	for (unsigned i = 0; arcMameLike && i < WATCHED / 2; i++) {
		watched[i] = (uint16_t) (hw.ram[(hw.watchedAt + i * 2) / 4] >> (i & 1 ? 0 : 16));
	}
}

static void mode(void) {
}

const struct ArcBoard cv1kBoard = { "Cave's CV1000", load, unload, power, frame, mode };

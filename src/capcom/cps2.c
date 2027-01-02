/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Capcom's CPS2: a 68000 at 16 MHz whose program is encrypted (cps2crypt.c), the CPS-A and CPS-B for three layers of
// tiles, chips of its own for the sprites (both in cpsvideo.c), and QSound's board (cpsq.c).
//
// docs/SOURCES.md says what each part is based on. The memory map and what differs between games come from MAME's
// capcom/cps2.cpp (Paul Leaman, David Haywood, Vas Crabb and others; BSD-3-Clause, see
// LICENSES/BSD-3-Clause-MAME.txt), as no document covers them.
//
// The 68000 runs a line at a time, with the sound side behind it, as on the CPS1.

#include "cps2.h"
#include "cps2crypt.h"
#include "cpsq.h"
#include "cpsraster.h"
#include "cpsthread.h"
#include "cpsvideo.h"
#include "../eeprom.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Ticks: 240 MHz, which the 8 MHz dots divide
enum { TICKS_DOT = 30, TICKS_LINE = 512 * TICKS_DOT, TICKS_FRAME = CPSVIDEO_LINES * TICKS_LINE };
#define TICKS_SECOND UINT64_C(240000000)
// The 68000 is clocked at 16 MHz, but its bus makes it wait, how long no document says. This is the speed that MAME
// found to come out like the board's.
#define MAIN_HERTZ UINT64_C(11800000)
enum { PROGRAM_SIZE = 0x400000, GFX_BANK = 0x200000, GFX_CAPCOM = 0x2000000 };  // (the last: the most that Capcom's boards have)

enum Dial { DIAL_NONE, DIAL_PADDLES, DIAL_SPINNERS };
// The registers of the sprites' chips, as words
enum { OUT_PRIORITY = 2, OUT_X = 4, OUT_Y = 5, OUT_WORDS = 6 };

static struct {
	bool dead;              // a board whose battery died: the sprites' registers are among the work RAM
	bool link;              // it has the communication board
	bool silent;            // a bootleg without QSound, whose sound processor's program was never read out
	uint16_t volume;        // what the volume's place reads
	int dial;
	bool openLow;           // the coin slots' locks are open at 0, where the others' are at 1
	bool threaded, stale;   // Fast's thread draws, and what it draws from has to be copied to it first
	const uint32_t* in[3];
	const uint32_t* dsw[3];
	const uint32_t* turn[2];
	const uint8_t* gfx;
	size_t gfxSize;
	uint16_t* opcodes;
	struct CpsVideoConfig video;
} hw;

static struct {
	uint16_t ram[0x8000];
	uint16_t gfxRam[CPSVIDEO_RAM / 2];
	uint16_t objects[2][CPS2_OBJECT_RAM / 2];
	uint16_t extra[0x2000];      // at 0x660000
	uint16_t instead[0x1000];    // the bootleg's, where QSound's shared RAM would be
	uint16_t out[OUT_WORDS];
	uint16_t extraSwitch;        // at 0x664000
	uint8_t bank;                // which object RAM the program doesn't write
	uint8_t lines;               // the interrupts waiting: bit 0 IPL1, bit 1 IPL2
	uint8_t sticks;              // whether the players' port gives the sticks or the dials
	uint8_t turned[2];           // which way each dial went last
	uint8_t spare;
	uint16_t turnedFrom[2];
	struct CpsRaster raster;
	struct {                     // the communication board's uPD71051
		uint8_t phase, mode, status, route;
	} usart;
} board;

static struct Arc68k cpu;
static struct Arc68kBus mainBus;
static struct ArcClock clock_, silence;
static struct CpsVideo video;
static struct Cps2Sprites sprites;
static struct Eeprom eeprom;

static void irqs(void) {
	arc68kIrq(&cpu, board.lines & 1 ? board.lines & 2 ? 6 : 2 : board.lines & 2 ? 4 : 0);
}

static void irqTaken(int level) {
	(void) level;
	board.lines = 0;  // the acknowledge cycle clears both
	irqs();
}

static inline void put(uint16_t* at, uint16_t data, uint16_t mask) {
	*at = (uint16_t) ((*at & ~mask) | (data & mask));
}

static uint64_t now(void) {
	return arcTicks(&clock_, arc68kNow());
}

static int32_t microseconds(void) {
	return (int32_t) (now() * 1000000 / TICKS_SECOND);
}

// --- The communication board, with nothing plugged into it ---

enum { USART_MODE, USART_SYNC1, USART_SYNC2, USART_COMMAND };

static void usartControl(uint8_t data) {
	switch (board.usart.phase) {
	case USART_MODE:
		board.usart.mode = data;
		board.usart.phase = data & 3 ? USART_COMMAND : USART_SYNC1;
		break;
	case USART_SYNC1:
		board.usart.phase = board.usart.mode & 0x80 ? USART_COMMAND : USART_SYNC2;
		break;
	case USART_SYNC2:
		board.usart.phase = USART_COMMAND;
		break;
	default:
		board.usart.status &= data & 0x10 ? (uint8_t) ~0x38u : 0xFF;
		if (data & 0x40) {
			board.usart.phase = USART_MODE;
			board.usart.status = 0;
		}
		return;
	}
	board.usart.status |= board.usart.phase == USART_COMMAND;  // ready to send
}

// --- The 68000's side ---

// The program sees one object RAM while the sprites' chips read the other.
static void mapObjects(void) {
	uint16_t* const one = board.objects[board.bank];
	uint16_t* const other = board.objects[board.bank ^ 1];
	arc68kMap(&mainBus, 0x700000, 0x701FFF, NULL, one);
	for (uint32_t at = 0x708000; at < 0x710000; at += CPS2_OBJECT_RAM) {
		arc68kMap(&mainBus, at, at + CPS2_OBJECT_RAM - 1, other, other);
	}
}

static uint16_t playersRead(void) {
	uint16_t const sticks = (uint16_t) *hw.in[0];
	if (hw.dial == DIAL_PADDLES) {
		return board.sticks ? sticks : (uint16_t) ((*hw.turn[0] & 0xFF) | *hw.turn[1] << 8);
	}
	if (hw.dial != DIAL_SPINNERS || *hw.in[1] & 0x10) {
		return sticks;  // (the switch at bit 4 chooses the sticks)
	}
	if (!board.sticks) {
		// The second buttons' bits say which way each dial went
		return (uint16_t) ((sticks & 0xDFDF) | board.turned[1] << 13 | board.turned[0] << 5);
	}
	uint16_t value = 0;
	for (unsigned i = 0; i < 2; i++) {
		uint16_t const at = *hw.turn[i] & 0xFFF, last = board.turnedFrom[i];
		value |= (uint16_t) ((at & 0xFF) << (8 * i));
		// (Past the end of its 12 bits it goes on from the other.)
		board.turned[i] = (at ^ last) & 0x800 ? at < last : at > last;
		board.turnedFrom[i] = at;
	}
	return value;
}

static uint16_t portRead(uint32_t low) {
	if (low >= 0x140 && low < 0x180) {
		unsigned const offset = low & 0x3E;
		if (offset >= 0x0E && offset <= 0x12) {
			return cpsRasterRead(&board.raster, offset, (uint32_t) (now() % TICKS_LINE / TICKS_DOT), video.b[7]);
		}
		return cpsVideoReadB(&video, offset);
	}
	switch (low) {
	case 0x00:
		return playersRead();
	case 0x10:
		return (uint16_t) *hw.in[1];
	case 0x20:
		return (uint16_t) ((*hw.in[2] & 0xFFFE) | eepromOut(&eeprom, microseconds()));
	case 0x30:
		return hw.volume;
	case 0xB0:
		return (uint16_t) ((*hw.dsw[0] & 0xFF) << 8 | (*hw.dsw[1] & 0xFF));
	case 0xB2:
		return (uint16_t) ((*hw.dsw[2] & 0xFF) << 8);
	default:
		return 0;
	}
}

static uint16_t mainRead(uint32_t address, uint16_t mask) {
	uint32_t const low = address & 0xFFFF;
	switch (address >> 16) {
	case 0x40:
		return low < 2 * OUT_WORDS ? board.out[low >> 1] : 0;
	case 0x61:
		if (low < 0x8000 || low >= 0xA000) {
			return 0;
		}
		if (hw.silent) {
			return board.instead[(low & 0x1FFF) >> 1];
		}
		cpsqTo(now());
		return (uint16_t) (0xFF00 | cpsqRead(0, (low & 0x1FFF) >> 1));
	case 0x62:
		if (hw.link && low == 0) {
			board.usart.status &= mask & 0xFF ? (uint8_t) ~2u : 0xFF;
			return 0;
		}
		return hw.link && low == 0x20 ? board.usart.status : 0;
	case 0x66:
		return low == 0x4000 ? board.extraSwitch : 0;
	case 0x80:
		if (low >= 0x4000 && low < 0x4180) {
			return portRead(low & 0x1FF);
		}
		return low >= 0x140 && low < 0x180 ? portRead(low) : 0;
	default:
		return 0;
	}
}

static void outWrite(unsigned n, uint16_t data, uint16_t mask) {
	put(&board.out[n], data, mask);
	if (n == OUT_X || n == OUT_Y) {
		uint16_t const value = board.out[n];
		*(n == OUT_X ? &sprites.moveX : &sprites.moveY) = value;
		if (hw.threaded) {
			cpsThreadPut(CPSDRAW_MOVE, n == OUT_Y, value, 0xFFFF);
		}
	}
}

static void portWrite(uint32_t low, uint16_t data, uint16_t mask) {
	unsigned const offset = low & 0x3E;
	if (low >= 0x100 && low < 0x140) {
		cpsVideoWriteA(&video, offset, data, mask);
		if (hw.threaded) {
			cpsThreadPut(CPSDRAW_A, offset, data, mask);
		}
		if (arcMameLike) {
			cpsVideoAtOnce(&video, board.gfxRam);
		}
	} else if (low >= 0x140 && low < 0x180) {
		if (offset >= 0x0E && offset <= 0x12) {
			cpsRasterWrite(&board.raster, offset, data);
		}
		cpsVideoWriteB(&video, offset, data, mask);
		if (hw.threaded) {
			cpsThreadPut(CPSDRAW_B, offset, data, mask);
		}
	} else if (low == 0x40) {
		if (mask & 0xFF00) {
			eepromSet(&eeprom, data & 0x4000, data & 0x2000, data & 0x1000, microseconds());
			board.sticks = hw.dial == DIAL_SPINNERS ? data >> 8 & 1 : board.sticks;
		}
		if (mask & 0xFF) {
			arcCoinLocks(15, (hw.openLow ? data : ~data) >> 4);  // (and two coin counters)
			if (!hw.silent) {
				cpsqTo(now());
				cpsqHold(!(data & 8));
			}
			board.sticks = hw.dial == DIAL_PADDLES ? data >> 1 & 1 : board.sticks;
		}
	} else if (low == 0xE0 && mask & 0xFF) {
		board.bank = data & 1;
		mapObjects();
	}
}

static void mainWrite(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t const low = address & 0xFFFF;
	switch (address >> 16) {
	case 0x40:
		if (low < 2 * OUT_WORDS) {
			outWrite(low >> 1, data, mask);
			if (hw.dead) {  // the same registers answer in its RAM's last page
				put(&board.ram[(0xFFF0 + low) >> 1], data, mask);
			}
		}
		break;
	case 0x61:
		if (low < 0x8000 || low >= 0xA000) {
			break;
		}
		if (hw.silent) {
			put(&board.instead[(low & 0x1FFF) >> 1], data, mask);
		} else if (mask & 0xFF) {
			cpsqTo(now());
			cpsqWrite(0, (low & 0x1FFF) >> 1, (uint8_t) data);
		}
		break;
	case 0x62:
		if (hw.link && mask & 0xFF) {
			if (low == 0x20) {
				usartControl((uint8_t) data);
			} else if (low == 0x08) {
				board.usart.route = (uint8_t) data;
			}
		}
		break;
	case 0x66:
		if (low == 0x4000) {
			put(&board.extraSwitch, data, mask);
		}
		break;
	case 0x80:
		if (low >= 0x4000 && low < 0x4180) {
			portWrite(low & 0x1FF, data, mask);
		} else if (low >= 0x100 && low < 0x180) {
			portWrite(low, data, mask);
		}
		break;
	case 0x90: case 0x91: case 0x92:
		put(&board.gfxRam[(address - 0x900000) >> 1], data, mask);
		if (hw.threaded) {
			cpsThreadPut(CPSDRAW_RAM, (address - 0x900000) >> 1, data, mask);
		}
		break;
	case 0xFF:  // a dead board's last page
		put(&board.ram[low >> 1], data, mask);
		if (low >= 0xFFF0 && low < 0xFFF0 + 2 * OUT_WORDS) {
			outWrite((low - 0xFFF0) >> 1, data, mask);
		}
		break;
	}
}

// --- Loading ---

// Each 2 MiB of the graphics has its two halves' 8-byte units one after the other in turn.
static bool unshuffle(uint8_t* data, size_t size) {
	uint64_t* const from = malloc(GFX_BANK);
	if (!from) {
		return false;
	}
	for (size_t at = 0; at + GFX_BANK <= size; at += GFX_BANK) {
		uint64_t* const to = (uint64_t*) (void*) (data + at);
		enum { HALF = GFX_BANK / 16 };
		memcpy(from, to, GFX_BANK);
		for (size_t i = 0; i < HALF; i++) {
			to[i] = from[2 * i], to[HALF + i] = from[2 * i + 1];
		}
	}
	free(from);
	return true;
}

// A bootleg's two graphics ROMs, whose words are elsewhere than on Capcom's boards
static bool reorder(uint8_t* data, size_t size) {
	uint16_t* const from = malloc(size);
	if (!from) {
		return false;
	}
	memcpy(from, data, size);
	uint16_t* const to = (uint16_t*) (void*) data;
	for (size_t i = 0; i < size / 2; i++) {
		size_t const at = (i & ~(size_t) 7) >> 2 | (i & 4) << 18 | (i & 2) >> 1 | (i & 1) << 21;
		to[i] = at < size / 2 ? from[at] : 0xFFFF;
	}
	free(from);
	return true;
}

static void stateLoaded(void) {
	arc68kLoaded(&cpu);
	cpsVideoLoaded(&video, &hw.video);
	eepromLoaded(&eeprom);
	board.bank &= 1;
	board.lines &= 3;
	board.sticks &= 1;
	board.usart.phase &= 3;
	for (unsigned i = 0; i < 3; i++) {
		board.raster.count[i] &= 0x1FF, board.raster.reload[i] &= 0x1FF;
	}
	sprites.count = sprites.count > CPS2_OBJECTS ? CPS2_OBJECTS : sprites.count;
	clock_.base = silence.base = TICKS_SECOND;
	clock_.rest %= TICKS_SECOND, silence.rest %= TICKS_SECOND;
	mapObjects();
	irqs();
	hw.stale = true;
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const gfx = arcMemory("gfx");
	struct ArcMemory* const key = arcMemory("key");
	memset(&hw, 0, sizeof(hw));
	hw.dead = !strncmp(set->machine, "dead", 4);
	hw.link = strstr(set->machine, "comm") != NULL;
	hw.silent = !strcmp(set->machine, "gigaman2");
	hw.dial = !strcmp(set->init, "pzloop2") ? DIAL_PADDLES : !strcmp(set->init, "ecofghtr") ? DIAL_SPINNERS : DIAL_NONE;
	hw.openLow = !strncmp(arcGame.wiredAs->name, "mmatrix", 7);
	// Bit 15 is 0 with the communication board connected, bit 14 with the extra RAM; the rest is the volume, here at
	// its loudest. The single boards have no such volume.
	hw.volume = !strcmp(set->init, "singbrd") ? 0xD000 : 0xE021;
	hw.opcodes = malloc(PROGRAM_SIZE);
	if (!program || program->size != PROGRAM_SIZE || !gfx || gfx->size < GFX_BANK || !hw.opcodes || (!hw.silent && (!key || key->size < 20))) {
		snprintf(problem, size, "arqCADE has no board for this set");
		return false;
	}
	arcWordsToHost(program->data, program->size);
	const uint16_t* const words = (const uint16_t*) (void*) program->data;
	if (hw.silent) {
		// Its program is there twice, decrypted in the upper half
		memcpy(hw.opcodes, words + PROGRAM_SIZE / 4, PROGRAM_SIZE / 2);
		memset(hw.opcodes + PROGRAM_SIZE / 4, 0, PROGRAM_SIZE / 2);
	} else {
		cps2Decrypt(key->data, words, hw.opcodes, PROGRAM_SIZE / 2);
	}
	if ((hw.silent && !reorder(gfx->data, gfx->size)) || !unshuffle(gfx->data, gfx->size)) {
		snprintf(problem, size, "out of memory");
		return false;
	}
	hw.gfx = gfx->data, hw.gfxSize = gfx->size;

	// The CPS-B-21 as it is without a battery of its own, and the layers' tiles from the ROMs' second 8 MiB
	hw.video = (struct CpsVideoConfig) {
		.id = 0x32, .idValue = 0xFFFF, .multX = 0x00, .multY = 0x02, .multLow = 0x04, .multHigh = 0x06, .layers = 0x26,
		.priority = { 0x28, 0x2A, 0x2C, 0x2E }, .palette = 0x30, .enable = { 0x02, 0x04, 0x08, 0x30, 0x30 },
		.range = { { CPSVIDEO_SCROLL1 | CPSVIDEO_SCROLL2 | CPSVIDEO_SCROLL3, 1, 0, 0x1FFFF } }, .bank = { 0x20000, 0x20000, 0, 0 },
		.noSprites = 1, .likeMame = arcMameLike,
	};
	// (One bootleg has just 8 MiB, which then answer there too.)
	hw.video.range[0].bank = hw.gfxSize > 0x800000;

	static const char* const tags[] = { "IN0", "IN1", "IN2", "DSWA", "DSWB", "DSWC" };
	for (unsigned i = 0; i < 6; i++) {
		*(i < 3 ? &hw.in[i] : &hw.dsw[i - 3]) = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 2; i++) {
		hw.turn[i] = arcPort(hw.dial == DIAL_PADDLES ? i ? "PADDLE2" : "PADDLE1" : i ? "DIAL1" : "DIAL0");
	}

	memset(&mainBus, 0, sizeof(mainBus));
	mainBus.readOther = mainRead, mainBus.writeOther = mainWrite, mainBus.acknowledge = irqTaken;
	arc68kMap(&mainBus, 0, PROGRAM_SIZE - 1, program->data, NULL);
	arc68kMap(&mainBus, 0x660000, 0x663FFF, board.extra, board.extra);
	arc68kMap(&mainBus, 0x900000, 0x900000 + CPSVIDEO_RAM - 1, board.gfxRam, board.gfxRam);
	arc68kMap(&mainBus, 0xFF0000, 0xFFFFFF, board.ram, board.ram);
	if (hw.dead) {
		arc68kMap(&mainBus, 0xFFF000, 0xFFFFFF, (uint8_t*) board.ram + 0xF000, NULL);
	}
	arc68kEncrypted(&mainBus, hw.opcodes, PROGRAM_SIZE);
	board.bank = 0;
	mapObjects();

	arcOutput.width = CPSVIDEO_WIDTH, arcOutput.height = CPSVIDEO_HEIGHT;
	arcOutput.frameRate = (double) TICKS_SECOND / TICKS_FRAME;
	arcOutput.soundRate = 24000;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), 0xFF0000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.gfxRam, sizeof(board.gfxRam), 0x900000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) video.a, sizeof(video.a), 0x804100 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) video.b, sizeof(video.b), 0x804140 };
	memset(eeprom.data, 0xFF, sizeof(eeprom.data));
	arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };

	arcStatePart(&board, sizeof(board), NULL);
	arcStatePart(&cpu, sizeof(cpu), NULL);
	arcStatePart(&clock_, sizeof(clock_), NULL);
	arcStatePart(&silence, sizeof(silence), NULL);
	arcStatePart(&video, sizeof(video), NULL);
	arcStatePart(&sprites, sizeof(sprites), NULL);
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), NULL);
	if (!hw.silent && !cpsqLoad(TICKS_SECOND, NULL, problem, size)) {
		snprintf(problem, size, "arqCADE has no board for this set");
		return false;
	}
	arcStatePart(NULL, 0, stateLoaded);
	return true;
}

static void unload(void) {
	cpsThreadStop();
	free(hw.opcodes);
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(&sprites, 0, sizeof(sprites));
	cpsRasterPower(&board.raster);
	arcClockSet(&clock_, MAIN_HERTZ * arcCpuPercent / 100, TICKS_SECOND);
	arcClockSet(&silence, 24000, TICKS_SECOND);
	hw.video.likeMame = arcMameLike;
	cpsVideoReset(&video, &hw.video);
	eepromPower(&eeprom, true);
	if (!hw.silent) {
		cpsqPower();
	}
	mapObjects();
	arc68kPower(&cpu, &mainBus);
	irqs();
	hw.stale = true;
}

static void drawLine(unsigned line) {
	if (arcPictureSkipped) {
		return;
	}
	cps2VideoLine(&video, &sprites, line, board.gfxRam, hw.gfx, hw.gfxSize, arcPicture + (line - CPSVIDEO_FIRST) * CPSVIDEO_WIDTH);
}

static void frame(void) {
	clock_.hertz = MAIN_HERTZ * arcCpuPercent / 100;
	// The sprites shown in a frame are those in the RAM as the blank before it starts.
	cps2SpritesTake(&sprites, board.objects[board.bank], board.out[OUT_PRIORITY], hw.gfxSize > GFX_CAPCOM);
	sprites.moveX = board.out[OUT_X], sprites.moveY = board.out[OUT_Y];
	if (hw.threaded) {
		if (hw.stale) {
			cpsThreadCopy(&video, board.gfxRam);
			hw.stale = false;
		}
		cpsThreadSprites(&sprites);
	}
	unsigned next = CPSVIDEO_FIRST;  // the first line that MAME hasn't drawn
	for (unsigned i = 0; i < CPSVIDEO_LINES; i++) {
		unsigned const line = (CPSVIDEO_VBLANK + i) % CPSVIDEO_LINES;
		if (line == CPSVIDEO_VBLANK) {
			board.lines |= 1;
			irqs();
		}
		bool const raster = cpsRasterLine(&board.raster, line);
		cpsVideoStep(&video, line, board.gfxRam);
		bool const seen = line >= CPSVIDEO_FIRST && line < CPSVIDEO_VBLANK;
		if (hw.threaded) {
			cpsThreadPut(CPSDRAW_STEP, line, 0, 0);
			if (seen) {
				cpsThreadPut(CPSDRAW_LINE, line, 0, 0);
			}
			cpsThreadGo();
		} else if (seen && !arcMameLike) {
			drawLine(line);
		}
		if (raster) {
			// Partway through the line, by the third counter (two dots each)
			arc68kRun(&cpu, &mainBus, arcCycles(&clock_, (uint64_t) i * TICKS_LINE + board.raster.count[2] * 2 * TICKS_DOT));
			board.lines |= 2;
			irqs();
			for (; arcMameLike && seen && next <= line; next++) {
				drawLine(next);  // MAME draws up to here now, and the rest at the next of these or the frame's end
			}
		}
		arc68kRun(&cpu, &mainBus, arcCycles(&clock_, (uint64_t) (i + 1) * TICKS_LINE));
	}
	if (arcMameLike) {
		for (; next < CPSVIDEO_VBLANK; next++) {
			drawLine(next);
		}
		cpsVideoColored(&video, arcPicture);
	}
	if (hw.silent) {
		static const int32_t none[2 * ARC_SOUND_MAX];
		arcSoundFinish(none, (unsigned) arcClockFrame(&silence, TICKS_FRAME));
	} else {
		cpsqFrame(TICKS_FRAME);
	}
	if (hw.threaded) {
		cpsThreadFinish();
	}
	eepromFrame(&eeprom, (int32_t) ((int64_t) TICKS_FRAME * 1000000 / TICKS_SECOND));
	arc68kFrame(&cpu, arcClockFrame(&clock_, TICKS_FRAME));
}

// Fast draws on a thread. The graphics RAM's writes then all come through mainWrite, to be passed on.
static void mode(void) {
	hw.threaded = arcMode == ARC_MODE_FAST && arcThreads && !arcMameLike && cpsThreadStart();
	if (hw.threaded) {
		cpsThreadRom(hw.gfx, hw.gfxSize, arcPicture);
	} else {
		cpsThreadStop();
	}
	hw.stale = true;
	arc68kMap(&mainBus, 0x900000, 0x900000 + CPSVIDEO_RAM - 1, board.gfxRam, hw.threaded ? NULL : board.gfxRam);
}

const struct ArcBoard cps2Board = { "CPS2", load, unload, power, frame, mode };

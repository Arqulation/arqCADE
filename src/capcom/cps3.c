/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later AND BSD-3-Clause
 *
 * Capcom's CPS3: an SH-2 at 25 MHz that decrypts its program as it fetches it, flash chips that hold everything a disc
 * brought, and custom chips for the picture and 16 voices. What each register does, and the encryption, are from MAME
 * (src/mame/capcom/cps3.cpp and cps3_a.cpp; Copyright (c) David Haywood, Andreas Naive, Tomasz Slanina, ElSemi, Philip
 * Bennett; LICENSES/BSD-3-Clause-MAME.txt).
 *
 * A set with a disc starts with its flash as the board's own installer would leave it: the disc's files are the chips'
 * contents, byte for byte the dumps of the same game's version without a disc. */

#include "cps3.h"
#include "cps3scsi.h"
#include "cps3video.h"

#include "sh2.h"
#include "sh2jit.h"

#include "disc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	CLOCK = 42954545,                         // the video and sound crystal, which times are counted in
	MAIN_HERTZ = 25000000,
	TICKS_LINE = 546 * 5, LINES = 264, BLANK_LINES = LINES - CPS3_HEIGHT,
	TICKS_FRAME = TICKS_LINE * LINES,
	TICKS_SAMPLE = 3 * 384,
	BIOS_SIZE = 0x80000, RAM_SIZE = 0x80000,
	PROGRAM_SIMM = 0x800000, PROGRAM_SIZE = 2 * PROGRAM_SIMM,
	GFX_SIMM = 0x1000000, GFX_SIMMS = 5,
	CHIP_SIZE = 0x200000, CHIPS = 8 + GFX_SIMMS * 8,
	DMA_CYCLES = MAIN_HERTZ / 10000, LIST_CYCLES = MAIN_HERTZ / 250000,  // 100 and 4 microseconds, both guesses of MAME's
	NEVER = SH2_TS_DISABLED,
};
enum { DMA_LIST = 1, DMA_CHARACTERS = 2, DMA_COLORS = 4 };
enum { IRQ_BLANK = 1, IRQ_DMA = 2 };
enum { ENCRYPTED, BOOT_ENCRYPTED, PLAIN };   // what of the board's program is: all, all but the flash's data, nothing

// --- The board's state ---

static struct {
	uint16_t ram[RAM_SIZE / 2];
	uint32_t objects[CPS3_OBJECT_RAM / 4];
	uint32_t list[CPS3_OBJECT_RAM / 4];
	uint16_t color[CPS3_COLORS];
	uint32_t shown[CPS3_COLORS];              // the colors as they are seen
	uint8_t characters[CPS3_CHARACTERS];
	uint8_t text[CPS3_TEXT_RAM];
	uint8_t fram[0x400];
	uint32_t scroll[8], layers[16], screen[8], listScroll[8];
	uint32_t characterBank, flashBank;
	uint32_t colorFrom, colorTo, colorFade, colorOther;
	uint32_t characterList, characterOther;
	uint32_t table;                           // where the decompression's pairs are
	uint32_t width;
	int32_t dmaDone, listDone, sh2Dma;        // when each is, in the SH-2's cycles from the frame's start
	uint16_t dma, listControl;
	uint16_t eepromRead, textScroll, textScrollX;
	uint8_t textColors, irqs;
	struct { uint8_t step, mode; } chip[CHIPS];
	struct {
		uint32_t reg[8], at, rest;
	} voice[16];
	uint16_t keys;
	int32_t soundTicks;                       // the time up to which the sound is made, from the frame's start
	int32_t busTime;
	uint32_t busLock, busData;
	uint32_t cpuSize;
	uint8_t cpu[0x4000];                      // the SH-2, as sh2StateAction writes it
	struct Cps3Scsi scsi;
} board;
static uint32_t eeprom[0x80 / 4];
static struct ArcClock clock_;

static struct {
	uint16_t* bios;           // as the CPU reads and runs it
	uint16_t* data;           // the program flash as the CPU reads it, and as it runs it (the same, unless only code is encrypted)
	uint16_t* code;
	uint8_t* gfx;
	uint32_t gfxSize, chips;  // chips: a bit for each SIMM there, the first two bits the program's
	uint32_t key1, key2;
	int kind;
	const uint32_t *in, *extra;
	struct Disc* disc;
	uint32_t discSectors;
	int32_t next;             // when the SH-2 has to stop for the next event
	int32_t end;
} hw;

static bool flashQuiet = true;  // no chip of the program's flash is in the middle of a command
static bool flashStill = true;  // and none has changed in this frame
static uint16_t nothing[0x8000];

// --- The encryption ---

static inline uint16_t turn(uint16_t v, unsigned by) {
	return (uint16_t) (v << by | v >> (16 - by));
}

static inline uint16_t mix(uint16_t v, uint16_t with) {
	uint16_t const sum = (uint16_t) (v + turn(v, 2));
	return turn(sum, 4) ^ (sum & (v ^ with));
}

// The same for both halves of the word at an address (a multiple of 4)
static uint16_t mask(uint32_t address) {
	if (hw.kind == PLAIN) {
		return 0;
	}
	address ^= hw.key1;
	uint16_t v = mix((uint16_t) ~address, (uint16_t) hw.key2);
	v = mix((uint16_t) (v ^ ~(address >> 16)), (uint16_t) (hw.key2 >> 16));
	return (uint16_t) (v ^ address ^ hw.key2);
}

uint16_t cps3Opcode(uint32_t A, uint16_t word) {
	return word ^ mask(A & ~3u);
}

// --- The flash chips (29F016A) ---

// A chip's commands take three writes; each chip keeps how far it is and what its reads give. Programming and erasing are
// done at once here.
enum { MODE_READ, MODE_ID, MODE_PROGRAM, MODE_ERASE, MODE_STATUS };

// What the SH-2's core may do with the flash (sh2config.h)
static void flashSet(bool isQuiet, bool still) {
	flashQuiet = isQuiet, flashStill = still;
	memset(arcSh2Kind + (0x06000000 >> 16), (isQuiet ? ARC_SH2_PLAIN : 0) | (still ? ARC_SH2_CODE | ARC_SH2_STILL : 0), 0x01000000 >> 16);
}

static void quiet(void) {
	bool all = true;
	for (unsigned i = 0; i < 8; i++) {
		all &= board.chip[i].mode == MODE_READ && !board.chip[i].step;
	}
	if (all != flashQuiet) {
		flashSet(all, flashStill);
	}
}

static bool there(unsigned chip) {
	// (A 32 Mbit SIMM has its first two chips only)
	return chip < 8 ? hw.chips >> (chip / 4) & 1 : (uint64_t) (chip - 8) / 2 * 2 * CHIP_SIZE < hw.gfxSize;
}

static uint8_t rawProgram(uint32_t at) {
	uint8_t const byte = ne16_rbo_be8(hw.data, at);
	uint16_t const over = hw.kind == ENCRYPTED ? mask(0x06000000 + (at & ~3u)) : 0;
	return byte ^ (uint8_t) (at & 1 ? over : over >> 8);
}

// Compiled code goes at the first change, and none is made from the flash until the frame is over, so that a whole
// program written byte by byte costs this once a frame.
static void programChanged(void) {
	if (flashStill) {
		flashSet(flashQuiet, false);
		sh2CodeChanged();
	}
}

static void setProgram(uint32_t at, uint8_t byte) {
	programChanged();
	uint16_t const over = mask(0x06000000 + (at & ~3u));
	uint8_t const clear = byte ^ (uint8_t) (at & 1 ? over : over >> 8);
	ne16_wbo_be8(hw.code, at, clear);
	ne16_wbo_be8(hw.data, at, hw.kind == ENCRYPTED ? clear : byte);
}

// Where a chip's byte is: in the program (chips 0 to 7) or in the graphics
static uint32_t chipByte(unsigned chip, uint32_t at) {
	return chip < 8 ? chip / 4 * PROGRAM_SIMM + at * 4 + chip % 4 : (chip - 8) / 2 * 2 * CHIP_SIZE + at * 2 + (chip & 1);
}

static uint8_t chipStored(unsigned chip, uint32_t at) {
	uint32_t const where = chipByte(chip, at);
	return chip < 8 ? rawProgram(where) : hw.gfx[where];
}

static void chipStore(unsigned chip, uint32_t at, uint8_t byte) {
	uint32_t const where = chipByte(chip, at);
	if (chip < 8) {
		setProgram(where, byte);
	} else {
		hw.gfx[where] = byte;
	}
}

static uint8_t chipRead(unsigned chip, uint32_t at) {
	if (!there(chip)) {
		return 0xFF;
	}
	switch (board.chip[chip].mode) {
	case MODE_ID:
		return at & 0xFF ? (at & 0xFF) == 1 ? 0xAD : 0 : 0x04;  // Fujitsu's 29F016A
	case MODE_STATUS:  // done, once read
		board.chip[chip].mode = MODE_READ;
		quiet();
		return chipStored(chip, at);
	default:
		return chipStored(chip, at);
	}
}

static void chipWrite(unsigned chip, uint32_t at, uint8_t data) {
	if (!there(chip)) {
		return;
	}
	uint8_t* const step = &board.chip[chip].step;
	uint8_t* const mode = &board.chip[chip].mode;
	uint32_t const low = at & 0x7FF;
	if (*mode == MODE_PROGRAM) {
		chipStore(chip, at, chipStored(chip, at) & data);
		*mode = MODE_READ, *step = 0;
	} else if (data == 0xF0) {
		*mode = MODE_READ, *step = 0;
	} else if (!*step && low == 0x555 && data == 0xAA) {
		*step = 1;
	} else if (*step == 1 && low == 0x2AA && data == 0x55) {
		*step = 2;
	} else if (*step == 2) {
		*step = 0;
		if (*mode == MODE_ERASE && data == 0x10) {
			for (uint32_t i = 0; i < CHIP_SIZE; i++) {
				chipStore(chip, i, 0xFF);
			}
			*mode = MODE_READ;
		} else if (*mode == MODE_ERASE && data == 0x30) {
			for (uint32_t i = at & ~0xFFFFu, n = 0; n < 0x10000; n++) {
				chipStore(chip, i + n, 0xFF);
			}
			*mode = MODE_ERASE, *step = 2;  // more sectors may follow
		} else {
			*mode = data == 0x90 ? MODE_ID : data == 0xA0 ? MODE_PROGRAM : data == 0x80 ? MODE_ERASE : MODE_READ;
		}
	} else {
		*step = 0;
	}
	if (chip < 8) {
		quiet();
	}
}

// --- The sound: 16 voices of 8-bit samples from the graphics flash ---

static int8_t sample(uint32_t at) {
	at ^= 2;
	return at < hw.gfxSize ? (int8_t) hw.gfx[at] : 0;
}

static void soundTo(int32_t ticks) {
	while (board.soundTicks + TICKS_SAMPLE <= ticks && arcSoundCount < ARC_SOUND_MAX) {
		board.soundTicks += TICKS_SAMPLE;
		int64_t left = 0, right = 0;
		for (unsigned i = 0; i < 16; i++) {
			if (!(board.keys >> i & 1)) {
				continue;
			}
			const uint32_t* const r = board.voice[i].reg;
			uint32_t const start = (r[1] >> 16 | r[1] << 16) - 0x400000, end = (r[5] >> 16 | r[5] << 16) - 0x400000;
			uint32_t const loop = ((r[3] & 0xFFFF) | r[4] << 16) - 0x400000;
			uint32_t at = board.voice[i].at + (board.voice[i].rest >> 12);
			board.voice[i].rest &= 0xFFF;
			if (start + at >= end) {
				if (!(r[2] & 1)) {
					continue;  // (over: it stays there)
				}
				at = at + loop - end;
			}
			board.voice[i].at = at;
			int const value = sample(start + at);
			board.voice[i].rest += r[3] >> 16;
			left += value * (int16_t) (r[7] >> 16), right += value * (int16_t) r[7];
		}
		left /= 256, right /= 256;
		arcSound[2 * arcSoundCount] = (int16_t) (left > 32767 ? 32767 : left < -32768 ? -32768 : left);
		arcSound[2 * arcSoundCount++ + 1] = (int16_t) (right > 32767 ? 32767 : right < -32768 ? -32768 : right);
	}
}

static int32_t now(void) {
	return SH7095_mem_timestamp;
}

static int32_t ticksNow(void) {
	return (int32_t) arcTicks(&clock_, now());
}

static void soundWrite(unsigned n, uint32_t data, uint32_t bits) {
	soundTo(ticksNow());
	if (n < 0x80) {
		uint32_t* const r = &board.voice[n / 8].reg[n & 7];
		*r = (*r & ~bits) | (data & bits);
	} else if (n == 0x80) {
		uint16_t const keys = (uint16_t) (data >> 16), fresh = keys & ~board.keys;
		for (unsigned i = 0; i < 16; i++) {
			if (fresh >> i & 1) {
				board.voice[i].at = board.voice[i].rest = 0;
			}
		}
		board.keys = keys;
	}
}

// --- The interrupts and the events ---

static void irqs(void) {
	sh2SetIRL(&CPU[0], board.irqs & IRQ_BLANK ? 12 : board.irqs & IRQ_DMA ? 10 : 0);
}

static void plan(void) {
	int32_t next = hw.end;
	next = board.dmaDone < next ? board.dmaDone : next;
	next = board.listDone < next ? board.listDone : next;
	next = board.sh2Dma < next ? board.sh2Dma : next;
	hw.next = next;
}

static void dmaEvent(int32_t at) {
	board.sh2Dma = at;
	plan();
}

static void dmaStarted(uint16_t which) {
	board.dma |= which;
	board.dmaDone = now() + DMA_CYCLES;
	plan();
}

static void events(int32_t time) {
	if (time >= board.sh2Dma) {
		int32_t const at = board.sh2Dma;
		board.sh2Dma = NEVER;
		int32_t const again = sh2DmaUpdate(&CPU[0], at);
		board.sh2Dma = board.sh2Dma < again ? board.sh2Dma : again;
	}
	if (time >= board.listDone) {
		board.listDone = NEVER;
		board.dma &= (uint16_t) ~DMA_LIST;
	}
	if (time >= board.dmaDone) {
		board.dmaDone = NEVER;
		board.dma &= DMA_LIST;
		board.irqs |= IRQ_DMA;
		irqs();
	}
	plan();
}

// --- The DMA of the colors, the characters and the sprite lists ---

static inline uint8_t gfxByte(uint32_t at) {
	return at < hw.gfxSize ? hw.gfx[at] : 0;
}

static unsigned fade(unsigned c, unsigned how) {
	if (!(how & 0x40)) {
		return c;
	}
	return how & 0x20 ? ((c ^ 31) * (~how & 31) >> 5) ^ 31 : c * (how & 31) >> 5;
}

static void colorSet(uint32_t n, uint16_t data, uint32_t how) {
	unsigned r = data & 31, g = data >> 5 & 31, b = data >> 10 & 31;
	if (how & 0x40400040) {
		r = fade(r, how >> 24 & 0x7F), g = fade(g, how >> 16 & 0x7F), b = fade(b, how & 0x7F);
		data = (uint16_t) ((data & 0x8000) | r | g << 5 | b << 10);
	}
	n &= CPS3_COLORS - 1;
	board.color[n] = data;
	board.shown[n] = r << 19 | g << 11 | b << 3;
}

static void colorDma(uint32_t control) {
	uint32_t const from = ((board.colorFrom << 1) - 0x400000) >> 1, count = board.colorOther >> 16 | (control & 1) << 16;
	for (uint32_t i = 0; i < count; i++) {
		uint32_t const at = ((from + i) ^ 1) * 2;
		colorSet((board.colorTo + i) ^ 1, (uint16_t) (gfxByte(at) << 8 | gfxByte(at + 1)), board.colorFade);
	}
	dmaStarted(DMA_COLORS);
}

// Where decompressed dots go. The six-bit way packs runs into bytes of its own; the eight-bit way has a run's length
// follow two dots that are the same.
struct Unpack {
	uint32_t to, left;
	unsigned last, before;
	bool done;
};

static void unpackSix(struct Unpack* u, uint8_t byte) {
	unsigned const run = byte & 0x40 ? (byte & 0x3Fu) + 1 : 1;
	if (!(byte & 0x40)) {
		u->last = byte;
	}
	uint8_t const dot = byte & 0x40 ? u->last & 0x3F : byte;
	for (unsigned i = 0; i < run && u->to + i < CPS3_CHARACTERS; i++) {
		board.characters[u->to + i] = dot;
	}
	u->to += run;
	u->left = u->left > run ? u->left - run : 0;
	u->done = !u->left || u->to >= CPS3_CHARACTERS;
}

static void unpackEight(struct Unpack* u, uint8_t byte) {
	unsigned run = 1;
	uint8_t dot = byte;
	if (u->last == u->before) {
		run = (byte + 1u) & 0xFF;
		dot = (uint8_t) u->last;
		u->before = 0xFFFF;
	} else {
		u->before = u->last;
		u->last = byte;
	}
	for (unsigned i = 0; i < run; i++) {
		board.characters[u->to++ & (CPS3_CHARACTERS - 1)] = dot;
	}
	u->left = u->left > run ? u->left - run : 0;
}

static uint32_t characterWord(uint32_t n) {
	const uint8_t* const p = board.characters + (n * 4 & (CPS3_CHARACTERS - 1));
	return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
}

static void characterDma(uint32_t list) {
	for (unsigned i = 0; i < 0x1000; i += 3) {
		uint32_t const how = characterWord(list + i), to = characterWord(list + i + 1) << 3;
		uint32_t from = (characterWord(list + i + 2) << 1) - 0x400000;
		if (how & 0x01000000) {
			break;
		}
		struct Unpack u = { .to = to, .left = ((how & 0x1FFFFF) + 1) << 3 };
		switch (how >> 21 & 7) {
		case 4:
			board.table = from;
			break;
		case 2:
			u.to &= CPS3_CHARACTERS - 1;
			while (!u.done && from < hw.gfxSize) {
				uint8_t const byte = gfxByte(from++);
				if (byte & 0x80) {
					unpackSix(&u, gfxByte(board.table + (byte & 0x7Fu) * 2));
					if (!u.done) {
						unpackSix(&u, gfxByte(board.table + (byte & 0x7Fu) * 2 + 1));
					}
				} else {
					unpackSix(&u, byte);
				}
			}
			break;
		case 3:
			u.last = 0xFFFE, u.before = 0xFFFF;
			while (u.left && from < hw.gfxSize) {
				unsigned control = gfxByte(from++);
				for (unsigned k = 0; k < 8 && u.left; k++, control <<= 1) {
					uint8_t const byte = gfxByte(from++);
					if (control & 0x80) {
						unpackEight(&u, gfxByte(board.table + (byte & 0x7Fu) * 2));
						unpackEight(&u, gfxByte(board.table + (byte & 0x7Fu) * 2 + 1));
					} else {
						unpackEight(&u, byte);
					}
				}
			}
			break;
		case 0:
			for (; u.left; u.left--) {
				board.characters[u.to++ & (CPS3_CHARACTERS - 1)] = gfxByte(from++);
			}
			break;
		}
	}
	dmaStarted(DMA_CHARACTERS);
}

static void listDma(uint16_t was) {
	if (board.dma & DMA_LIST || (board.listControl & 9) != 8 || (was & 9) != 9) {
		return;
	}
	enum { WORDS = CPS3_OBJECT_RAM / 4 };
	for (unsigned i = 0; i < 0x2000 / 4; i += 4) {
		memcpy(board.list + i, board.objects + i, 16);
		uint32_t const main = board.objects[i];
		if (main & 0x80000000) {
			break;
		}
		uint32_t const at = (main & 0x7FFF) << 2, words = (main >> 16 & 0x1FF) * 4;
		uint32_t const n = at + words <= WORDS ? words : WORDS - at;
		memcpy(board.list + at, board.objects + at, n * 4);
	}
	memcpy(board.listScroll, board.scroll, sizeof(board.scroll));
	board.dma |= DMA_LIST;
	board.listDone = now() + LIST_CYCLES;
	plan();
}

// --- What the SH-2 reads and writes ---

static inline void put(uint32_t* to, uint32_t data, uint32_t bits) {
	*to = (*to & ~bits) | (data & bits);
}

// Eight-bit chips on bits 16 to 23 and 0 to 7
static inline unsigned lane(uint32_t A, bool low) {
	return ((A & 0xFFFF) >> 2) * 2 + low;
}

static uint32_t gfxFlash(uint32_t A) {
	return (board.flashBank << 21) + (A & 0x1FFFFC);
}

static uint32_t read32(uint32_t A, uint32_t bits) {
	uint32_t value = 0;
	switch (A >> 16) {
	case 0x300:
		return A < 0x03000400 ? (uint32_t) board.fram[A & 0x3FC] << 24 | (uint32_t) board.fram[(A & 0x3FC) + 1] << 16 |
			(uint32_t) board.fram[(A & 0x3FC) + 2] << 8 | board.fram[(A & 0x3FC) + 3] : 0;
	case 0x400: case 0x401: case 0x402: case 0x403: case 0x404: case 0x405: case 0x406: case 0x407:
		return board.objects[(A & 0x7FFFF) >> 2];
	case 0x408: case 0x409: case 0x40A: case 0x40B:
		return (uint32_t) board.color[(A & 0x3FFFF) >> 1] << 16 | board.color[(A & 0x3FFFF) >> 1 | 1];
	case 0x40C:
		return (A & 0xFFFF) == 0x0C ? (uint32_t) board.dma << 16 : 0;
	case 0x40E:
		if ((A & 0xFFFF) < 0x200) {
			return board.voice[(A & 0x1FF) >> 5].reg[A >> 2 & 7];
		}
		return (A & 0xFFFF) == 0x200 ? (uint32_t) board.keys << 16 : 0;
	case 0x500:
		switch (A & 0xFFFF) {
		case 0:
			return *hw.in;
		case 4:
			return *hw.extra;
		}
		if ((A & 0xFFFF) >= 0xA00 && (A & 0xFFFF) < 0xA20) {
			return 0xFFFFFFFF;
		}
		if ((A & 0xFFFF) >= 0x1100 && (A & 0xFFFF) < 0x1180) {
			uint32_t const word = eeprom[(A & 0x7F) >> 2];
			board.eepromRead = (uint16_t) (bits & 0xFF000000 ? word >> 16 : word);
			return 0;
		}
		return (A & 0xFFFF) == 0x1200 && !(bits & 0xFF000000) ? board.eepromRead : 0;
	case 0x504:
		return (uint32_t) board.text[lane(A, false)] << 16 | board.text[lane(A, true)];
	case 0x514:
		if (!(A & 0xFFFC)) {
			value |= bits & 0x00FF0000 ? (uint32_t) cps3ScsiRead(&board.scsi, 0) << 16 : 0;
			value |= bits & 0x000000FF ? cps3ScsiRead(&board.scsi, 1) : 0;
		}
		return value;
	}
	if (A >= 0x04100000 && A < 0x04200000) {
		return characterWord(((board.characterBank & 7) << 20 | (A & 0xFFFFC)) >> 2);
	}
	if (A >= 0x04200000 && A < 0x04400000) {
		uint32_t const at = gfxFlash(A);
		unsigned const pair = 8 + at / (2 * CHIP_SIZE) * 2;
		uint32_t const in = (at & (2 * CHIP_SIZE - 1)) >> 1;
		if (pair >= CHIPS) {
			return 0xFFFFFFFF;
		}
		for (unsigned i = 0; i < 4; i++) {
			value |= bits >> (24 - 8 * i) & 0xFF ? (uint32_t) chipRead(pair + (i & 1), in + i / 2) << (24 - 8 * i) : 0;
		}
	}
	return value;
}

static void videoWrite(uint32_t low, uint32_t data, uint32_t bits) {
	if (low < 0x20) {
		put(&board.scroll[low >> 2], data, bits);
	} else if (low < 0x60) {
		put(&board.layers[(low - 0x20) >> 2], data, bits);
	} else if (low < 0x80) {
		put(&board.screen[(low - 0x60) >> 2], data, bits);
	}
	switch (low) {
	case 0x80:
		if (bits & 0xFFFF) {
			uint16_t const was = board.listControl;
			board.listControl = (uint16_t) ((was & ~bits) | (data & bits));
			listDma(was);
		}
		break;
	case 0x84:
		board.characterBank = bits & 0xFF ? data : board.characterBank;
		break;
	case 0x88:
		board.flashBank = bits & 0xFF000000 ? (data >> 16) - 2 : board.flashBank;
		break;
	case 0x94:
		board.characterList = bits & 0xFF ? data & 0xFFFF : board.characterList;
		break;
	case 0x98:
		put(&board.characterOther, data, bits);
		if (bits & 0xFF000000 && data & 0x00400000) {
			characterDma(board.characterList | (board.characterOther & 0x003F0000));
		}
		break;
	case 0xA0:
		put(&board.colorFrom, data, bits);
		break;
	case 0xA4:
		put(&board.colorTo, data, bits);
		break;
	case 0xA8:
		put(&board.colorFade, data, bits);
		break;
	case 0xAC:
		put(&board.colorOther, data, bits);
		if (bits & 0xFF && data & 2) {
			colorDma(data);
		}
		break;
	}
}

static void textRegister(unsigned n, uint8_t data) {
	switch (n) {
	case 0x07: board.textScrollX = (uint16_t) ((board.textScrollX & 0xFF00) | data); break;
	case 0x08: board.textScrollX = (uint16_t) ((board.textScrollX & 0xFF) | data << 8); break;
	case 0x10: board.textScroll = (uint16_t) ((board.textScroll & 0xFF00) | data); break;
	case 0x11: board.textScroll = (uint16_t) ((board.textScroll & 0xFF) | data << 8); break;
	case 0x12: board.textColors = data; break;
	}
}

static void write32(uint32_t A, uint32_t data, uint32_t bits) {
	uint32_t const low = A & 0xFFFF;
	switch (A >> 16) {
	case 0x300:
		for (unsigned i = 0; low < 0x400 && i < 4; i++) {
			if (bits >> (24 - 8 * i) & 0xFF) {
				board.fram[low + i] = (uint8_t) (data >> (24 - 8 * i));
			}
		}
		return;
	case 0x400: case 0x401: case 0x402: case 0x403: case 0x404: case 0x405: case 0x406: case 0x407:
		put(&board.objects[(A & 0x7FFFF) >> 2], data, bits);
		return;
	case 0x408: case 0x409: case 0x40A: case 0x40B:
		for (unsigned i = 0; i < 2; i++) {
			uint32_t const n = (A & 0x3FFFF) >> 1 | i;
			uint16_t const half = (uint16_t) (i ? bits : bits >> 16), value = (uint16_t) (i ? data : data >> 16);
			if (half) {
				colorSet(n, (uint16_t) ((board.color[n] & ~half) | (value & half)), 0);
			}
		}
		return;
	case 0x40C:
		videoWrite(low, data, bits);
		return;
	case 0x40E:
		if (low < 0x300) {
			soundWrite(low >> 2, data, bits);
		}
		return;
	case 0x500:
		if (low >= 0x1080 && low < 0x1100) {
			put(&eeprom[(low & 0x7F) >> 2], data, bits);
		} else if (low == 8 && bits & 0x00FF0000) {
			arcCoinLocks(3, ~data >> 16);  // (and two coin counters)
		}
		return;
	case 0x504:
		if (bits & 0x00FF0000) {
			board.text[lane(A, false)] = (uint8_t) (data >> 16);
		}
		if (bits & 0xFF) {
			board.text[lane(A, true)] = (uint8_t) data;
		}
		return;
	case 0x505:
		if (low < 0x2C) {
			if (bits & 0x00FF0000) {
				textRegister(lane(A, false), (uint8_t) (data >> 16));
			}
			if (bits & 0xFF) {
				textRegister(lane(A, true), (uint8_t) data);
			}
		}
		return;
	case 0x510:
		board.irqs &= (uint8_t) ~IRQ_BLANK;
		irqs();
		return;
	case 0x511:
		board.irqs &= (uint8_t) ~IRQ_DMA;
		irqs();
		return;
	case 0x514:
		if (!low && bits & 0x00FF0000) {
			cps3ScsiWrite(&board.scsi, 0, (uint8_t) (data >> 16));
		}
		if (!low && bits & 0xFF) {
			cps3ScsiWrite(&board.scsi, 1, (uint8_t) data);
		}
		return;
	}
	if (A >= 0x04100000 && A < 0x04200000) {
		uint8_t* const p = board.characters + ((board.characterBank & 7) << 20 | (A & 0xFFFFC));
		for (unsigned i = 0; i < 4; i++) {
			if (bits >> (24 - 8 * i) & 0xFF) {
				p[i] = (uint8_t) (data >> (24 - 8 * i));
			}
		}
	} else if (A >= 0x04200000 && A < 0x04400000) {
		uint32_t const at = gfxFlash(A);
		unsigned const pair = 8 + at / (2 * CHIP_SIZE) * 2;
		for (unsigned i = 0; pair < CHIPS && i < 4; i++) {
			if (bits >> (24 - 8 * i) & 0xFF) {
				chipWrite(pair + (i & 1), ((at & (2 * CHIP_SIZE - 1)) >> 1) + i / 2, (uint8_t) (data >> (24 - 8 * i)));
			}
		}
	}
}

// (The flash and the boot ROM are read by the CPU's own DMA without the decryption.)
static void busLow(uint32_t A, uint32_t* DB, unsigned size, bool write, int32_t* dma) {
	(void) size;
	if (dma) {
		*dma += 1;
	}
	if (!write) {
		uint16_t const word = A < BIOS_SIZE ? ne16_rbo_be16(hw.bios, A & ~1u) ^ (dma ? mask(A & ~3u) : 0) : 0;
		*DB = (*DB & 0xFFFF0000) | word;
	}
}

static inline uint32_t bitsOf(uint32_t A, unsigned size) {
	return (0xFFFFFFFFu >> ((4 - size) * 8)) << (((A & 3) ^ (4 - size)) << 3);
}

static void busMiddle(uint32_t A, uint32_t* DB, unsigned size, bool write, int32_t* dma) {
	if (dma) {
		*dma += 1;
	}
	if (A >> 24 == 2) {
		if (A >= 0x02000000 + RAM_SIZE) {
			*DB = write ? *DB : 0;
		} else if (!write) {
			*DB = ne16_rbo_be32(board.ram, A & (RAM_SIZE - 4));
		} else if (size == 4) {
			ne16_wbo_be32(board.ram, A & (RAM_SIZE - 4), *DB);
		} else if (size == 2) {
			ne16_wbo_be16(board.ram, A & (RAM_SIZE - 2), (uint16_t) (*DB >> ((~A & 2) << 3)));
		} else {
			ne16_wbo_be8(board.ram, A & (RAM_SIZE - 1), (uint8_t) (*DB >> ((~A & 3) << 3)));
		}
		return;
	}
	if (write) {
		write32(A & ~3u, *DB, bitsOf(A, size));
	} else {
		*DB = read32(A & ~3u, bitsOf(A, size));
	}
}

static void busFlash(uint32_t A, uint32_t* DB, unsigned size, bool write, int32_t* dma) {
	uint32_t const at = A & 0xFFFFFC, bits = bitsOf(A, size);
	if (A >> 24 != 6) {
		*DB = write ? *DB : 0;
		return;
	}
	unsigned const first = at / PROGRAM_SIMM * 4;
	if (write) {
		for (unsigned i = 0; i < 4; i++) {
			if (bits >> (24 - 8 * i) & 0xFF) {
				chipWrite(first + i, (at & (PROGRAM_SIMM - 1)) >> 2, (uint8_t) (*DB >> (24 - 8 * i)));
			}
		}
		return;
	}
	uint32_t const over = hw.kind == ENCRYPTED ? mask(0x06000000 + at) * 0x10001u : 0;
	if (flashQuiet) {
		*DB = ne16_rbo_be32(hw.data, at) ^ (dma ? over : 0);
		return;
	}
	uint32_t value = 0;
	for (unsigned i = 0; i < 4; i++) {
		value |= bits >> (24 - 8 * i) & 0xFF ? (uint32_t) chipRead(first + i, (at & (PROGRAM_SIMM - 1)) >> 2) << (24 - 8 * i) : 0;
	}
	*DB = value ^ (dma ? 0 : over);
}

// --- The disc ---

uint32_t cps3DiscSectors(void) {
	return hw.discSectors;
}

bool cps3DiscRead(uint32_t sector, uint8_t* to) {
	uint8_t raw[2352 + 96];
	if (!hw.disc || sector >= hw.discSectors) {
		return false;
	}
	discReadRaw(hw.disc, (int32_t) sector, raw);
	memcpy(to, raw + 16, 2048);
	return true;
}

static uint32_t little(const uint8_t* p) {
	return p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
}

// The flash filled from the disc: a file 10, 20, 30, 31... for each 8 MiB, by its SIMM and its half of it. How many there were.
static unsigned install(uint8_t* program) {
	uint8_t sector[2048];
	if (!cps3DiscRead(16, sector) || memcmp(sector + 1, "CD001", 5)) {
		return 0;
	}
	uint32_t const root = little(sector + 156 + 2), size = little(sector + 156 + 10);
	unsigned found = 0;
	for (uint32_t n = 0; n < size / 2048 && n < 16; n++) {
		if (!cps3DiscRead(root + n, sector)) {
			break;
		}
		for (unsigned at = 0; at + 34 < 2048 && sector[at] >= 34; at += sector[at]) {
			const uint8_t* const entry = sector + at;
			unsigned const simm = entry[33] - '0', half = entry[34] - '0';
			bool const named = entry[32] >= 2 && (entry[32] == 2 || entry[35] == ';') && !(entry[25] & 2);
			if (!named || simm < 1 || simm > 2 + GFX_SIMMS || half > (simm > 2)) {
				continue;
			}
			uint8_t* const to = simm > 2 ? hw.gfx : program;
			uint32_t const where = simm > 2 ? (simm - 3) * GFX_SIMM + half * PROGRAM_SIMM : (simm - 1) * PROGRAM_SIMM;
			uint32_t const room = simm > 2 ? hw.gfxSize : PROGRAM_SIZE, first = little(entry + 2), length = little(entry + 10);
			uint8_t data[2048];
			for (uint32_t k = 0; k < length && where + k + 2048 <= room && k < PROGRAM_SIMM; k += 2048) {
				if (!cps3DiscRead(first + k / 2048, data)) {
					return 0;
				}
				memcpy(to + where + k, data, 2048);
			}
			found++;
		}
	}
	return found;
}

// --- Loading ---

static void cpuState(bool load) {
	struct ArcSh2Bytes s = { board.cpu, board.cpu + sizeof(board.cpu), false };
	if (load) {
		SH7095_mem_timestamp = board.busTime, SH7095_BusLock = board.busLock, SH7095_DB = board.busData;
	} else {
		board.busTime = SH7095_mem_timestamp, board.busLock = SH7095_BusLock, board.busData = SH7095_DB;
	}
	sh2StateAction(&CPU[0], &s, load);
	board.cpuSize = (uint32_t) (s.at - board.cpu);
}

static void stateLoaded(void) {
	int32_t const most = 2 * MAIN_HERTZ;
	board.dmaDone = board.dmaDone < 0 ? 0 : board.dmaDone;
	board.listDone = board.listDone < 0 ? 0 : board.listDone;
	board.sh2Dma = board.sh2Dma < -most ? 0 : board.sh2Dma;
	board.busTime = board.busTime < 0 || board.busTime > most ? 0 : board.busTime;
	board.soundTicks = board.soundTicks > TICKS_FRAME || board.soundTicks < -TICKS_SAMPLE ? 0 : board.soundTicks;
	board.width = board.width < 64 || board.width > CPS3_WIDTH_MAX ? 384 : board.width;
	board.irqs &= 3;
	clock_.base = CLOCK;
	clock_.rest %= CLOCK;
	for (unsigned i = 0; i < CHIPS; i++) {
		board.chip[i].mode = board.chip[i].mode > MODE_STATUS ? 0 : board.chip[i].mode;
		board.chip[i].step = board.chip[i].step > 2 ? 0 : board.chip[i].step;
	}
	cps3ScsiLoaded(&board.scsi);
	quiet();
	int32_t const dma = board.sh2Dma;
	cpuState(true);
	board.sh2Dma = dma;
	arcOutput.width = (int) board.width;
	hw.end = 0;
	plan();
}

static const struct {
	const char* init;
	uint32_t key1, key2;
	int kind;
} keys[] = {
	{ "redearth", 0x9E300AB1, 0xA175B82C, ENCRYPTED }, { "sfiii", 0xB5FE053E, 0xFC03925A, ENCRYPTED }, { "sfiii2", 0, 0, BOOT_ENCRYPTED },
	{ "jojo", 0x02203EE3, 0x01301972, ENCRYPTED }, { "sfiii3", 0xA55432B4, 0x0C129981, ENCRYPTED },
	{ "jojoba", 0x23323EE3, 0x03021972, ENCRYPTED }, { "cps3boot", 0, 0, PLAIN },
};
// The SIMMs on each board: whether it has the second program SIMM, and its MiB of graphics
static const struct {
	const char* machine;
	bool second;
	uint8_t graphics;
} simms[] = {
	{ "redearth", false, 36 }, { "sfiii", false, 36 }, { "sfiii2", true, 48 }, { "jojo", true, 36 }, { "sfiii3", true, 64 }, { "jojoba", true, 48 },
};

static void mapFetch(uint32_t start, uint32_t size, const uint16_t* from) {
	for (uint32_t top = 0; top < 0x40000000; top += 0x20000000) {  // cached or not
		for (uint32_t at = 0; at < size; at += 0x10000) {
			uint32_t const A = top + start + at;
			arcSh2Fetch[A >> 16] = (uintptr_t) from + (from == nothing ? 0 : at) - A;
			SH7095_FastMap[A >> 16] = arcSh2Fetch[A >> 16];
		}
	}
}

static uint8_t vector(void) {
	return (uint8_t) (64 + CPU[0].IRL / 2);
}

// Exact interprets; the others run compiled code, which does the same step for step.
static void mode(void) {
	sh2JitEnable(arcMode != ARC_MODE_EXACT);
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const bios = arcMemory("bios");
	memset(&hw, 0, sizeof(hw));
	bool known = false;
	for (unsigned i = 0; i < sizeof(keys) / sizeof(*keys); i++) {
		if (!strcmp(set->init, keys[i].init)) {
			hw.key1 = keys[i].key1, hw.key2 = keys[i].key2, hw.kind = keys[i].kind;
			known = true;
		}
	}
	for (unsigned i = 0; i < sizeof(simms) / sizeof(*simms); i++) {
		if (!strcmp(set->machine, simms[i].machine)) {
			hw.chips = simms[i].second ? 3 : 1;
			hw.gfxSize = (uint32_t) simms[i].graphics << 20;
		}
	}
	if (!known || !hw.gfxSize || !bios || bios->size != BIOS_SIZE) {
		snprintf(problem, size, "arqCADE has no board for this set");
		return false;
	}
	hw.bios = (uint16_t*) (void*) bios->data;
	arcWordsToHost(bios->data, bios->size);
	for (uint32_t at = 0; at < BIOS_SIZE; at += 2) {
		hw.bios[at / 2] ^= mask(at & ~3u);
	}
	hw.code = malloc(PROGRAM_SIZE);
	hw.data = hw.kind == BOOT_ENCRYPTED ? malloc(PROGRAM_SIZE) : hw.code;
	hw.gfx = malloc(hw.gfxSize);
	uint8_t* const program = malloc(PROGRAM_SIZE);
	if (!hw.code || !hw.data || !hw.gfx || !program) {
		free(program);
		snprintf(problem, size, "out of memory");
		return false;
	}
	memset(program, 0xFF, PROGRAM_SIZE);
	memset(hw.gfx, 0xFF, hw.gfxSize);
	for (unsigned chip = 0; chip < CHIPS; chip++) {
		char tag[16];
		snprintf(tag, sizeof(tag), "simm%u.%u", chip < 8 ? chip / 4 + 1 : chip / 8 + 2, chip < 8 ? chip % 4 : chip % 8);
		struct ArcMemory* const m = arcMemory(tag);
		uint8_t* const to = chip < 8 ? program : hw.gfx;
		for (uint32_t i = 0; m && there(chip) && i < m->size && i < CHIP_SIZE; i++) {
			to[chipByte(chip, i)] = m->data[i];
		}
		if (m) {  // (they are read from here on in one piece)
			free(m->data);
			m->data = NULL, m->size = 0;
		}
	}
	if (*arcGame.disc) {
		hw.disc = discOpen(arcGame.disc);
		if (!hw.disc) {
			free(program);
			snprintf(problem, size, "the game's disc couldn't be read");
			return false;
		}
		struct DiscTrackLayout layout;
		hw.discSectors = discTrackLayout(hw.disc, 1, &layout) && layout.sectors > 0 ? (uint32_t) layout.sectors : 0;
		install(program);
	}
	memcpy(hw.code, program, PROGRAM_SIZE);
	free(program);
	arcWordsToHost((uint8_t*) hw.code, PROGRAM_SIZE);
	if (hw.data != hw.code) {
		memcpy(hw.data, hw.code, PROGRAM_SIZE);
	}
	if (hw.kind != PLAIN) {
		for (uint32_t at = 0; at < PROGRAM_SIZE; at += 4) {
			uint16_t const over = mask(0x06000000 + at);
			hw.code[at / 2] ^= over, hw.code[at / 2 + 1] ^= over;
		}
	}
	hw.in = arcPort("INPUTS"), hw.extra = arcPort("EXTRA");

	for (uint32_t A = 0; A < 1u << 16; A++) {
		arcSh2Fetch[A] = SH7095_FastMap[A] = (uintptr_t) nothing - (A << 16);
	}
	mapFetch(0, BIOS_SIZE, hw.bios);
	mapFetch(0x02000000, RAM_SIZE, board.ram);
	mapFetch(0x06000000, PROGRAM_SIZE, hw.data);
	for (uint32_t A = 0x06000000; A < 0x06000000 + PROGRAM_SIZE; A += 0x10000) {
		arcSh2Fetch[A >> 16] = (uintptr_t) hw.code + (A & 0xFFFFFF) - A;
		arcSh2Fetch[(A + 0x20000000) >> 16] = arcSh2Fetch[A >> 16] - 0x20000000;
	}
	// (What runs from the main RAM is interpreted: the board doesn't tell the recompiler of its writes there.)
	arcSh2Hooks = (struct ArcSh2Hooks) { .low = busLow, .middle = busMiddle, .high = busFlash, .dmaEvent = dmaEvent, .opcode = cps3Opcode,
		.ram = board.ram, .ramBase = 0x02000000, .ramBits = 19 };
	memset(arcSh2Kind, 0, sizeof(arcSh2Kind));
	memset(arcSh2Kind, ARC_SH2_PLAIN | ARC_SH2_CODE | ARC_SH2_STILL, BIOS_SIZE >> 16);
	memset(arcSh2Kind + (0x02000000 >> 16), ARC_SH2_PLAIN, RAM_SIZE >> 16);
	flashSet(true, true);
	for (unsigned i = 0; i < 2; i++) {
		sh2Init(&CPU[i], i, i, vector);
		sh2SetMD5(&CPU[i], false);
	}
	sh2JitInit(&hw.next);
	mode();

	arcOutput.width = 384, arcOutput.height = CPS3_HEIGHT;
	arcOutput.frameRate = (double) CLOCK / TICKS_FRAME;
	arcOutput.soundRate = (double) CLOCK / TICKS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), 0x02000000 };
	memset(eeprom, 0, sizeof(eeprom));
	arcKept = (struct ArcKept) { (uint8_t*) eeprom, sizeof(eeprom) };
	arcStatePart(&board, sizeof(board), NULL);
	arcStatePart(&clock_, sizeof(clock_), stateLoaded);
	return true;
}

static void unload(void) {
	if (hw.disc) {
		discClose(hw.disc);
	}
	if (hw.data != hw.code) {
		free(hw.data);
	}
	free(hw.code);
	free(hw.gfx);
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.table = ~0u;
	board.list[0] = 0x80000000;
	board.width = 384;
	board.dmaDone = board.listDone = board.sh2Dma = NEVER;
	cps3ScsiPower(&board.scsi);
	arcClockSet(&clock_, MAIN_HERTZ * (uint64_t) arcCpuPercent / 100, CLOCK);
	arcOutput.width = 384;
	hw.end = 0;
	quiet();
	SH7095_mem_timestamp = 0, SH7095_BusLock = 0, SH7095_DB = 0;
	for (unsigned i = 0; i < 2; i++) {
		CPU[i].timestamp = 0;
		sh2TruePowerOn(&CPU[i]);
	}
	sh2Reset(&CPU[0], true, false);
	sh2SetActive(&CPU[1], false);
	irqs();
	cpuState(false);
}

static void draw(void) {
	unsigned const width = cps3Width(board.screen);
	board.width = width ? width : board.width;
	arcOutput.width = (int) board.width;
	struct Cps3Picture const picture = {
		board.characters, board.objects, board.list, board.listScroll, board.layers, board.screen, board.shown, board.text,
		board.textColors, board.textScroll,
	};
	cps3Draw(&picture, board.width, arcPicture);
}

// A frame from one vertical blank to the next, which shows what is in the RAM then
static void frame(void) {
	sh2FrameStart();
	if (!flashStill) {
		flashSet(flashQuiet, true);
	}
	clock_.hertz = MAIN_HERTZ * (uint64_t) arcCpuPercent / 100;
	arcSoundCount = 0;
	hw.end = (int32_t) arcCycles(&clock_, TICKS_FRAME);
	board.irqs |= IRQ_BLANK;
	irqs();
	plan();
	int32_t time = CPU[0].timestamp;
	while (time < hw.end) {
		time = sh2RunSlice(&hw.next);
		events(time);
	}
	sh2ParkSync();
	sh2ForceInternalEventUpdates(&CPU[0]);
	soundTo(TICKS_FRAME);
	board.soundTicks -= TICKS_FRAME;
	int32_t const cycles = (int32_t) arcClockFrame(&clock_, TICKS_FRAME);
	SH7095_mem_timestamp -= cycles;
	sh2AdjustTS(&CPU[0], -cycles);
	board.dmaDone -= board.dmaDone == NEVER ? 0 : cycles;
	board.listDone -= board.listDone == NEVER ? 0 : cycles;
	board.sh2Dma -= board.sh2Dma == NEVER ? 0 : cycles;
	hw.end = 0;
	draw();
	cpuState(false);
}

const struct ArcBoard cps3Board = { "CPS3", load, unload, power, frame, mode };

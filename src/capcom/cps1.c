/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Capcom's CPS1: a 68000 at 10 or 12 MHz, the CPS-A and CPS-B (cpsvideo.c), and one of two sound boards: a
// Z80 at 3.58 MHz with a YM2151 and an MSM6295, or one at 8 MHz, a Kabuki, with QSound.
//
// docs/SOURCES.md says what each part is based on. The memory maps, the logic chips' equations and what
// differs between games come from MAME's capcom/cps1.cpp (Paul Leaman; BSD-3-Clause, see
// LICENSES/BSD-3-Clause-MAME.txt), as no document covers them.
//
// The 68000 runs a line at a time. The sound side runs behind it and is brought up to its time whenever one
// can see the other: the sound latches, the RAM QSound's boards share, and a frame's end. So nothing depends
// on how finely the two are interleaved.

#include "cps1.h"
#include "cpsq.h"
#include "cpsraster.h"
#include "cpsthread.h"
#include "cpsvideo.h"
#include "../eeprom.h"
#include "../panel.h"
#include "../m48t35.h"
#include "kabuki.h"
#include "kenseim.h"

#include "msm6295.h"
#include "opm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OPM_NAME(x) cpsOpm##x
#include "opm.inc"

struct Samples {
	const uint8_t* rom;
	uint32_t size;
};
#define MSM6295_NAME(x) cpsOki##x
#define MSM6295_BUS const struct Samples
#define MSM6295_ROM(m, s, a) ((a) < (m)->size ? (m)->rom[(a)] : 0)
#include "msm6295.inc"

// How a set's board is wired (cps1-games.inc)
struct Cps1Chip {
	uint8_t id;
	uint16_t idValue;
	uint8_t product[4];    // the factors' registers, then the product's lower and upper half
	uint8_t layers, priority[4], palette;
	uint8_t enable[5];
};
struct Cps1Pal {
	uint32_t bank[4];
	struct {
		uint8_t uses, bank;
		uint32_t start, end;
	} range[CPSVIDEO_RANGES];
};
struct Cps1Game {
	const char* name;
	uint8_t chip, pal;
	uint8_t in2, in3, out2;  // the C-board's ports among the CPS-B's registers, 0 for none
	uint8_t quirk;           // a bootleg's differences, numbered as MAME does
};
#include "cps1-games.inc"

// Ticks: 240 MHz, which the 8 MHz dots and both 68000 clocks divide
enum { TICKS_DOT = 30, TICKS_LINE = 512 * TICKS_DOT, TICKS_FRAME = CPSVIDEO_LINES * TICKS_LINE };
#define TICKS_SECOND UINT64_C(240000000)
#define YM_CLOCK UINT64_C(3579545)
#define OKI_CLOCK UINT64_C(1000000)

// The variants of the memory map
enum Map { MAP_CPS1, MAP_DIALS, MAP_QSOUND, MAP_HACK3, MAP_HACK10, MAP_HACKV2, MAP_HACKV3, MAP_CALENDAR };
// Where a serial EEPROM is, if there is one
enum { EEPROM_NONE, EEPROM_QSOUND, EEPROM_CPSB };

static struct {
	const struct Cps1Game* game;
	int map;
	bool qsound, raster;
	uint32_t mainHertz;
	int eeprom;
	uint32_t cpsB[2];       // where the CPS-B's registers are, 0 for no second place
	bool hunt;              // one more bootleg's reads
	bool moles;             // the board that works the moles is on it (kenseim.c)
	bool wideSwitches;      // the switches are on both halves of the bus
	uint8_t* clockRam;      // the M48T35's
	uint16_t* scratch;      // RAM a bootleg has at 0xe00000
	bool threaded;          // Fast's thread draws
	bool stale;             // and what it draws from has to be copied to it first
	bool pins;              // it's wired as 3wondersb is: some of the CPS-A's registers are always the same
	const uint32_t* in[4];  // IN0 to IN3
	const uint32_t* dsw[3];
	const uint32_t* dial[2];
	const uint8_t* gfx;
	size_t gfxSize;
	const uint8_t* soundRom;
	uint32_t soundRomSize;
	const uint8_t* rawSound;
	uint8_t* opcodes;       // the Kabuki's program as opcodes
	struct CpsVideoConfig video;
	uint16_t (*protection)(uint32_t address, uint16_t* value);
} hw;

static struct {
	uint16_t ram[0x8000];
	uint16_t gfxRam[CPSVIDEO_RAM / 2];
	uint8_t soundRam[0x800];     // the Z80's
	uint16_t extra[0x80];        // a bootleg's stack
	uint8_t latch[2];
	uint8_t bank;
	uint8_t lines;               // the interrupts waiting: bit 0 IPL1, bit 1 IPL2
	uint16_t dialBase[2];
	uint16_t guard;              // a bootleg's protection chip's last value
	uint32_t steal;              // what the CPS-A's bus time left over, in 1/4 of a 68000 cycle times its MHz
	int64_t chipAt[2];           // how far each sound chip has run, in its own clocks from the frame's start
	struct CpsRaster raster;
} board;

static struct Arc68k cpu;
static struct Arc68kBus mainBus;
static struct ArcZ80 z80_;
static struct ArcZ80Bus soundBus;
static struct {
	struct ArcClock main, z80, chip[2];
} clocks;
static struct CpsVideo video;
static struct Opm opm;
static struct Msm6295 oki;
static struct Samples samples;
static struct ArcStream streams[2];
static struct Eeprom eeprom;
static struct M48t35 calendar;

// --- The sound side ---

static void opmTo(int64_t clock) {
	static int16_t out[2 * 1024];
	while (board.chipAt[0] < clock) {
		int64_t const some = clock - board.chipAt[0] < 64 * 1000 ? clock - board.chipAt[0] : 64 * 1000;
		unsigned const n = cpsOpmRun(&opm, (uint32_t) some, out);
		for (unsigned i = 0; i < n; i++) {
			int32_t const both = out[2 * i] + out[2 * i + 1];  // the board has one speaker
			arcStreamAdd(&streams[0], both, both);
		}
		board.chipAt[0] += some;
	}
}

static void okiTo(int64_t clock) {
	static int32_t out[256];
	unsigned const divider = cpsOkiDivider(&oki);
	while (clock - board.chipAt[1] >= divider) {
		int64_t const due = (clock - board.chipAt[1]) / divider;
		unsigned const n = due < 256 ? (unsigned) due : 256;
		if (!cpsOkiRun(&samples, &oki, out, n)) {
			memset(out, 0, n * sizeof(out[0]));
		}
		for (unsigned i = 0; i < n; i++) {
			arcStreamAdd(&streams[1], out[i], out[i]);
		}
		board.chipAt[1] += (int64_t) n * divider;
	}
}

// A chip's clock at the Z80's time
static int64_t chipNow(int chip) {
	return arcCycles(&clocks.chip[chip], arcTicks(&clocks.z80, arcZ80Now()));
}

// The YM2151's interrupt line, and when it next changes by itself
static void opmLine(int64_t now) {
	uint32_t const ahead = (uint32_t) (now > board.chipAt[0] ? now - board.chipAt[0] : 0);
	z80_.irq = cpsOpmIrq(&opm, ahead);
	uint32_t const next = z80_.irq ? UINT32_MAX : cpsOpmNextIrq(&opm);
	z80_.event = next == UINT32_MAX ? INT64_MAX : board.chipAt[0] + next;
}

static uint8_t soundRead(uint16_t address) {
	switch (address) {
	case 0xF000:
		return 0xFF;  // (the YM2151's status is at A0 = 1 only; the other place drives nothing)
	case 0xF001: {
		int64_t const now = arcZ80Now();
		return cpsOpmStatus(&opm, (uint32_t) (now > board.chipAt[0] ? now - board.chipAt[0] : 0));
	}
	case 0xF002:
		okiTo(chipNow(1));
		return cpsOkiRead(&oki);
	case 0xF008:
		return board.latch[0];
	case 0xF00A:
		return board.latch[1];
	default:
		return 0;
	}
}

static void mapBank(void) {
	uint32_t const at = 0x10000u + board.bank * 0x4000u;
	arcZ80Map(&soundBus, 0x8000, 0xBFFF, at + 0x4000 <= hw.soundRomSize ? hw.soundRom + at : hw.soundRomSize ? hw.soundRom + 0x10000 : hw.soundRom, NULL);
}

static void soundWrite(uint16_t address, uint8_t data) {
	switch (address) {
	case 0xF000:
		cpsOpmAddress(&opm, data);
		break;
	case 0xF001:
		// (The YM2151's clock is the Z80's.)
		opmTo(arcZ80Now());
		cpsOpmWrite(&opm, data);
		opmLine(arcZ80Now());
		break;
	case 0xF002:
		okiTo(chipNow(1));
		cpsOkiWrite(&samples, &oki, data);
		break;
	case 0xF004:
		board.bank = data & 1;
		mapBank();
		break;
	case 0xF006:
		okiTo(chipNow(1));
		cpsOkiPin7(&oki, data & 1);
		arcStreamRate(&streams[1], (double) OKI_CLOCK / cpsOkiDivider(&oki), arcOutput.soundRate);
		break;
	}
}

static void soundEvent(int64_t now) {
	opmLine(now);
}

// The Z80 brought up to the 68000's time
static void soundSync(void) {
	uint64_t const now = arcTicks(&clocks.main, arc68kNow());
	if (hw.qsound) {
		cpsqTo(now);
	} else {
		arcZ80Run(&z80_, &soundBus, arcCycles(&clocks.z80, now));
	}
}

// --- The 68000's side ---

static uint16_t playersRead(void) {
	if (hw.moles) {
		kenseiTo(arcTicks(&clocks.main, arc68kNow()));
		return kenseiIn(1, (uint16_t) *hw.in[1]);
	}
	return (uint16_t) *hw.in[1];
}

static void irqs(void) {
	arc68kIrq(&cpu, board.lines & 1 ? board.lines & 2 ? 6 : 2 : board.lines & 2 ? 4 : 0);
}

static void irqTaken(int level) {
	(void) level;
	board.lines = 0;  // the acknowledge cycle clears both
	irqs();
}

static int32_t microseconds(void) {
	return (int32_t) (arcTicks(&clocks.main, arc68kNow()) * 1000000 / TICKS_SECOND);
}

static void eepromWrite(uint16_t data) {
	eepromSet(&eeprom, data & 0x80, data & 0x40, data & 0x01, microseconds());
}

static uint16_t cpsBRead(unsigned offset) {
	offset &= 0x3E;
	if (hw.eeprom == EEPROM_CPSB && offset == 0x3A) {
		return eepromOut(&eeprom, microseconds());
	}
	uint16_t const v = cpsVideoReadB(&video, offset);
	if (offset == video.config.id || offset == video.config.multLow || offset == video.config.multHigh) {
		return v;
	}
	if (hw.game->in2 && offset == hw.game->in2) {
		return (uint16_t) (*hw.in[2] & 0xFF) * 0x0101;
	}
	if (hw.game->in3 && offset == hw.game->in3) {
		return (uint16_t) (*hw.in[3] & 0xFF) * 0x0101;
	}
	if (hw.raster && offset >= 0x0E && offset <= 0x12) {
		uint32_t const dots = (uint32_t) (arcTicks(&clocks.main, arc68kNow()) % TICKS_LINE / TICKS_DOT);
		return cpsRasterRead(&board.raster, offset, dots, video.b[7]);
	}
	return v;
}

static void cpsBWrite(unsigned offset, uint16_t data, uint16_t mask) {
	offset &= 0x3E;
	if (hw.eeprom == EEPROM_CPSB && offset == 0x3A) {
		eepromWrite(data);
		return;
	}
	if (hw.raster && offset >= 0x0E && offset <= 0x12) {
		cpsRasterWrite(&board.raster, offset, data);
	}
	if (hw.pins && offset == 0x30) {
		data = 0x3F, mask = 0xFFFF;
	}
	if (hw.game->out2 && offset == hw.game->out2 && mask & 0xFF) {  // (on the C-board: lamps and coin locks, wired in one of two ways)
		arcCoinLocks(12, video.config.idValue == 0x0402 ? (~data & 1) << 2 : (~data & 2) << 1 | (~data & 8));
	}
	cpsVideoWriteB(&video, offset, data, mask);
	if (hw.threaded) {
		cpsThreadPut(CPSDRAW_B, offset, data, mask);
	}
}

static uint16_t switches(unsigned n) {
	uint16_t v = (uint16_t) ((n ? *hw.dsw[n - 1] : *hw.in[0]) & 0xFF);
	if (hw.moles && !n) {
		kenseiTo(arcTicks(&clocks.main, arc68kNow()));
		v = kenseiIn(0, v);
	}
	return (uint16_t) (v << 8 | (hw.wideSwitches ? v : 0xFF));
}

static uint16_t dialRead(unsigned n) {
	return (uint16_t) ((*hw.dial[n] - board.dialBase[n]) & 0xFFF);
}

static uint16_t mainRead(uint32_t address, uint16_t mask) {
	uint32_t const low = address & 0xFFFF;
	if (address >= 0xFF0000 && hw.clockRam) {
		// The calendar's RAM is the lower half of the work RAM
		return (uint16_t) ((board.ram[low >> 1] & 0xFF00) | m48t35Read(&calendar, hw.clockRam, M48T35_SIZE, (uint16_t) (low >> 1)));
	}
	if (hw.protection) {
		uint16_t value;
		if (hw.protection(address, &value)) {
			return value;
		}
	}
	if (address >= 0x900000 && address < 0x900000 + CPSVIDEO_RAM) {
		return board.gfxRam[(address - 0x900000) >> 1];
	}
	if (address >> 16 == 0x80) {
		if (low >= 0x100 && low < 0x200) {
			uint32_t const at = address & ~0x3Fu;
			if (at == hw.cpsB[0] || at == hw.cpsB[1]) {
				return cpsBRead(low);
			}
		}
		if (hw.map == MAP_HACK3) {
			if (low == 0x10) {
				return (uint16_t) *hw.in[1];
			}
			if (low == 0x186) {
				return (uint16_t) (*hw.in[2] & 0xFF) * 0x0101;
			}
			return low >= 0x28 && low < 0x30 ? switches((low - 0x28) >> 1) : 0;
		}
		if (low < 8) {
			return playersRead();
		}
		if (low >= 0x18 && low < 0x20) {
			return switches((low - 0x18) >> 1);
		}
		if (hw.map == MAP_DIALS && low >= 0x52 && low < 0x5E) {
			// The uPD4701A's counters, a byte at a time: 8 bits, then the upper 4
			unsigned const n = low >= 0x5A, part = (low - (n ? 0x5A : 0x52)) >> 1;
			return part < 2 ? (uint16_t) (0xFF00 | (part ? dialRead(n) >> 8 : dialRead(n) & 0xFF)) : 0;
		}
		return 0;
	}
	if (hw.map == MAP_HACKV3 && address >> 16 == 0x88) {
		return low < 8 ? (uint16_t) *hw.in[1] : low < 16 ? switches((low - 8) >> 1) : 0;
	}
	if (address >> 16 == 0xF0 && hw.rawSound) {
		return (uint16_t) (0xFF00 | hw.rawSound[low >> 1]);
	}
	if (hw.map == MAP_HACK10 && address >= 0xFEFF00 && address < 0xFF0000) {
		return board.extra[(address & 0xFF) >> 1];
	}
	if (hw.hunt) {
		return address >= 0xF18000 && address < 0xF1A000 ? 0xFFFF : address == 0xFC0000 ? (uint16_t) *hw.in[2] : 0;
	}
	if (address >> 16 == 0xF1) {
		if (low == 0xC000) {
			return hw.map == MAP_HACK10 ? (uint16_t) (*hw.in[2] & 0xFF) * 0x0101 : (uint16_t) (*hw.in[2] & 0xFF);
		}
		if (hw.map != MAP_QSOUND) {
			return 0;
		}
		if ((low >= 0x8000 && low < 0xA000) || low >= 0xE000) {
			soundSync();
			return (uint16_t) (0xFF00 | cpsqRead(low >= 0xE000, (low & 0x1FFF) >> 1));
		}
		if (low == 0xC002) {
			return (uint16_t) (*hw.in[3] & 0xFF);
		}
		return low == 0xC006 ? eepromOut(&eeprom, microseconds()) : 0;
	}
	(void) mask;
	return 0;
}

static void latchWrite(unsigned n, uint16_t data, uint16_t mask) {
	if (n && !(mask & 0xFF)) {
		return;
	}
	soundSync();
	board.latch[n] = (uint8_t) (mask & 0xFF ? data : data >> 8);
}

// What 3wondersb's board has wired, whatever its program writes: CPS-A registers and their values
static const uint16_t pinsA[4][2] = { { 0x22, 0x3E }, { 0x04, 0x90C0 }, { 0x06, 0x9100 }, { 0x0A, 0x9140 } };

static void writeA(unsigned offset, uint16_t data, uint16_t mask) {
	if (hw.map == MAP_HACKV2 && offset < 0x0C && offset != 8) {
		// (Its program writes other values, but its board has these places wired.)
		static const uint16_t wired[] = { 0x9100, 0x90C0, 0x9040, 0x9080, 0, 0x9000 };
		data = wired[offset >> 1], mask = 0xFFFF;
	}
	for (unsigned i = 0; hw.pins && i < 4; i++) {
		if (offset == pinsA[i][0]) {
			data = pinsA[i][1], mask = 0xFFFF;
		}
	}
	cpsVideoWriteA(&video, offset, data, mask);
	if (hw.threaded) {
		cpsThreadPut(CPSDRAW_A, offset, data, mask);
	}
	if (arcMameLike) {
		cpsVideoAtOnce(&video, board.gfxRam);
	}
}

static void coinLocks34(uint16_t data) {
	arcCoinLocks(12, (~data & 2) << 1 | (~data & 8));
}

static void mainWrite(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t const low = address & 0xFFFF;
	if (address >= 0xFF0000 && hw.clockRam) {
		board.ram[low >> 1] = (uint16_t) ((board.ram[low >> 1] & ~mask) | (data & mask));
		if (mask & 0xFF) {
			m48t35Write(&calendar, hw.clockRam, M48T35_SIZE, (uint16_t) (low >> 1), (uint8_t) data);
		}
		return;
	}
	if (hw.map == MAP_HACK10 && address >= 0xFEFF00 && address < 0xFF0000) {
		uint16_t* const at = &board.extra[(address & 0xFF) >> 1];
		*at = (uint16_t) ((*at & ~mask) | (data & mask));
		return;
	}
	if (address >= 0x900000 && address < 0x900000 + CPSVIDEO_RAM) {
		uint16_t* const at = &board.gfxRam[(address - 0x900000) >> 1];
		*at = (uint16_t) ((*at & ~mask) | (data & mask));
		if (hw.threaded) {
			cpsThreadPut(CPSDRAW_RAM, (address - 0x900000) >> 1, data, mask);
		}
		return;
	}
	if (address >> 16 == 0x80) {
		if (low >= 0x100 && low < 0x140) {
			writeA(low & 0x3F, data, mask);
			return;
		}
		uint32_t const at = address & ~0x3Fu;
		if (low >= 0x140 && (at == hw.cpsB[0] || at == hw.cpsB[1])) {
			cpsBWrite(low, data, mask);
			return;
		}
		uint32_t const latches = hw.map == MAP_HACK3 ? 0x190 : 0x180;
		if (low >= latches && low < latches + 16) {
			latchWrite((low - latches) >> 3, data, mask);
			return;
		}
		if (hw.map == MAP_HACK3 && low >= 0x1A0 && low < 0x1C4) {
			writeA(low - 0x1A0, data, mask);
		} else if (hw.map == MAP_HACK3 && low == 0x1C4) {
			cpsBWrite(0x14, data, mask);
		} else if (hw.map == MAP_HACK10 && low >= 0x1A2 && low < 0x1B4) {
			writeA(low - 0x1A2, data, mask);
		} else if (hw.map == MAP_DIALS && (low == 0x40 || low == 0x48) && mask & 0xFF) {
			unsigned const n = low == 0x48;
			board.dialBase[n] = (uint16_t) *hw.dial[n];
		}
		if (low >= 0x30 && low < 0x38 && mask & 0xFF00 && hw.moles) {
			kenseiTo(arcTicks(&clocks.main, arc68kNow()));
			kenseiAnswer(data);
		} else if (low >= 0x30 && low < 0x38 && mask & 0xFF00) {
			arcCoinLocks(3, ~data >> 10);  // (and two coin counters)
		}
		return;
	}
	if (address >> 16 == 0xF1 && hw.map == MAP_QSOUND) {
		if ((low >= 0x8000 && low < 0xA000) || low >= 0xE000) {
			if (mask & 0xFF) {
				soundSync();
				cpsqWrite(low >= 0xE000, (low & 0x1FFF) >> 1, (uint8_t) data);
			}
		} else if (low == 0xC006 && mask & 0xFF) {
			eepromWrite(data);
		} else if (low == 0xC004 && mask & 0xFF) {
			coinLocks34(data);
		}
		return;
	}
	if (hw.protection && mask) {
		board.guard = address == 0x5762B0 ? data : board.guard;
	}
}

// --- What boards that aren't Capcom's added ---

static uint16_t guardRb(uint32_t address, uint16_t* value) {
	bool const mine = address >= 0x200000 && address < 0x300000;
	*value = address == 0x201200 ? (strcmp(arcGame.set->init, "sf2rb") ? 0 : 2) : address == 0x281200 ? 0x40 : 0;
	return mine;
}

static uint16_t guardDongb(uint32_t address, uint16_t* value) {
	*value = address == 0x180000 || address == 0x1F7040 ? 0x210 : 0;
	return address >= 0x180000 && address < 0x200000;
}

static uint16_t guardBlp(uint32_t address, uint16_t* value) {
	*value = board.guard == 0 ? 0x1992 : board.guard == 4 ? 0x408 : 0xFFFF;
	return address == 0x57A2B0;
}

static uint16_t guardB4(uint32_t address, uint16_t* value) {
	unsigned const v = board.guard & 0xFF;
	*value = v <= 7 ? (uint16_t) (v + 0x20) : board.guard == 0x17 ? 0x7321 : 0xFFFF;
	return address == 0x57A2B0;
}

// The Mach 215 that decrypts the upper half of a program: the lower byte of each word, a bit of it at a time
static void decryptMach(uint8_t* rom, uint32_t size) {
	static const uint8_t flips[8] = { 0x04, 0x21, 0x01, 0x50, 0x40, 0x06, 0x08, 0x88 };
	enum { INVERTED = 0x88 };  // the bits that count when they are 0
	for (uint32_t at = 0x80001; at < 0x100000 && at < size; at += 2) {
		uint8_t const from = rom[at] ^ INVERTED;
		uint8_t to = 0;
		for (unsigned n = 0; n < 8; n++) {
			to ^= from >> n & 1 ? flips[n] : 0;
		}
		rom[at] = to;
	}
}

static void swapEnds(uint8_t* data, uint32_t from, uint32_t to) {
	for (uint32_t i = from; i < to; i++) {
		data[i] = (uint8_t) ((data[i] & 0x7E) | data[i] << 7 | data[i] >> 7);
	}
}

// Byte n comes from where n's address bits, each moved to the line it's wired to, point.
static bool shuffle(struct ArcMemory* m, const uint8_t lines[28]) {
	uint8_t* const from = malloc(m->size);
	if (!from) {
		return false;
	}
	memcpy(from, m->data, m->size);
	for (uint32_t i = 0; i < m->size; i++) {
		uint32_t at = 0;
		for (unsigned b = 0; b < 28; b++) {
			at |= (i >> lines[b] & 1) << b;
		}
		m->data[i] = at < m->size ? from[at] : 0xFF;
	}
	free(from);
	return true;
}

// What is done to a set by its MAME init function's name. False for one arqCADE doesn't do yet.
static bool prepare(void) {
	const char* const init = arcGame.set->init;
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const gfx = arcMemory("gfx");
	const struct KabukiKey* const key = kabukiKey(init);
	if (key) {
		struct ArcMemory* const sound = arcMemory("audiocpu");
		hw.opcodes = malloc(0x8000);
		if (!hw.opcodes || !sound || sound->size < 0x8000) {
			return false;
		}
		kabukiDecode(key, sound->data, hw.opcodes, sound->data, 0, 0x8000);
		return true;
	}
	if (!*init || !strcmp(init, "kenseim")) {
		return true;
	}
	if (!strcmp(init, "sf2ee")) {
		hw.cpsB[0] = 0x8001C0;
	} else if (!strcmp(init, "sf2thndr")) {
		hw.cpsB[1] = 0x8001C0;
	} else if (!strcmp(init, "sf2hack")) {
		hw.wideSwitches = true;
	} else if (!strcmp(init, "sf2rk")) {
		hw.wideSwitches = true;
		swapEnds(gfx->data, 0, 0x400000);
		swapEnds(gfx->data, 0x480000, 0x600000);
	} else if (!strcmp(init, "sf2rb") || !strcmp(init, "sf2rb2")) {
		hw.protection = guardRb;
	} else if (!strcmp(init, "sf2dongb")) {
		hw.protection = guardDongb;
	} else if (!strcmp(init, "sf2ceblp")) {
		hw.protection = guardBlp;
	} else if (!strcmp(init, "pang3b4")) {
		hw.protection = guardB4;
	} else if (!strcmp(init, "pang3") || !strcmp(init, "pang3b")) {
		if (!init[5]) {
			decryptMach(program->data, program->size);
		}
		hw.eeprom = EEPROM_CPSB;
	} else if (!strcmp(init, "ganbare")) {
		hw.raster = true;
	} else if (!strcmp(init, "dinohunt")) {
		hw.hunt = true;
	} else if (!strcmp(init, "cps1mult")) {
		// Both ROMs' address lines are shuffled
		static const uint8_t programLines[] = { 0, 4, 3, 2, 1, 11, 12, 10, 9, 14, 15, 13, 8, 7, 6, 5, 20, 22, 25, 19, 24, 21, 17, 16, 23, 18, 26, 27 };
		static const uint8_t gfxLines[] = { 0, 6, 5, 4, 3, 13, 14, 12, 11, 16, 17, 15, 10, 9, 8, 7, 22, 24, 26, 2, 25, 23, 19, 18, 21, 20, 1, 27 };
		return shuffle(program, programLines) && shuffle(gfx, gfxLines);
	} else if (!strcmp(init, "sf2m8")) {
		// Eight ROMs' bytes in turn, from where the set's list left them
		struct ArcMemory* const from = arcMemory("user2");
		if (!from || from->size < 0x200000) {
			return false;
		}
		static const uint32_t order[8] = { 0, 0x100000, 1, 0x100001, 0x80000, 0x180000, 0x80001, 0x180001 };
		for (uint32_t i = 0; i < 0x60000 * 4 && 0x480000 + i < gfx->size; i++) {
			gfx->data[0x480000 + i] = from->data[(0x20000 + (i >> 3) * 2) | order[i & 7]];
		}
	} else {
		return false;
	}
	return true;
}

static const struct Cps1Game* gameFind(const char* set) {
	for (size_t i = 0; i < sizeof(cps1Games) / sizeof(cps1Games[0]); i++) {
		if (!strcmp(cps1Games[i].name, set)) {
			return &cps1Games[i];
		}
	}
	return NULL;
}

static void configure(const struct Cps1Game* game, struct CpsVideoConfig* v) {
	const struct Cps1Chip* const c = &cps1Chips[game->chip];
	const struct Cps1Pal* const p = &cps1Pals[game->pal];
	memset(v, 0, sizeof(*v));
	v->id = c->id, v->idValue = c->idValue;
	v->multX = c->product[0], v->multY = c->product[1], v->multLow = c->product[2], v->multHigh = c->product[3];
	v->layers = c->layers, v->palette = c->palette;
	for (unsigned i = 0; i < 5; i++) {
		v->enable[i] = c->enable[i];
	}
	for (unsigned i = 0; i < 4; i++) {
		v->priority[i] = c->priority[i];
		v->bank[i] = p->bank[i];
	}
	for (unsigned i = 0; i < CPSVIDEO_RANGES; i++) {
		v->range[i].uses = p->range[i].uses, v->range[i].bank = p->range[i].bank;
		v->range[i].start = p->range[i].start, v->range[i].end = p->range[i].end;
	}
	// How far each hack moves the scrolls, from its program's own mistakes or its board's timing (MAME)
	static const struct {
		uint8_t quirk;
		int16_t moved[3];
		uint16_t objects;
	} hacks[] = {
		{ 1, { -12, -14, -16 }, 0x9100 }, { 2, { -16, -16, -16 }, 0x9100 }, { 3, { -8, -11, -12 }, 0 }, { 8, { 4, 6, 10 }, 0 },
		{ 14, { -70, -64, -70 }, 0 }, { 15, { -64, -64, -64 }, 0 },
	};
	uint8_t const quirk = game->quirk;
	for (size_t i = 0; i < sizeof(hacks) / sizeof(hacks[0]); i++) {
		if (hacks[i].quirk == (quirk & 15)) {
			memcpy(v->moved, hacks[i].moved, sizeof(v->moved));
			v->objects = hacks[i].objects;
		}
	}
	v->endInY = (quirk & 15) == 3;
	v->backToFront = quirk >> 6 & 1;
	v->everyFrame = quirk >> 7;
	v->likeMame = arcMameLike;
}

bool cps1Wire(const char* set, struct CpsVideoConfig* to, uint8_t inputs[2]) {
	const struct Cps1Game *const listed = gameFind(set), *const game = listed ? listed : gameFind("cps2");  // (MAME's own fallback)
	configure(game, to);
	inputs[0] = game->in2, inputs[1] = game->in3;
	return listed != NULL;
}

static void configureVideo(void) {
	configure(hw.game, &hw.video);
	hw.pins = hw.game->quirk == 0x88;
	// One bootleg sets the sprites' bit 7 and leaves nothing where the CPS-A would look for their colors: with the
	// table its title is in the wrong ones, so its board's own chips can't have had it.
	hw.video.noColorTable = strstr(arcGame.wiredAs->maker, "bootleg") != NULL;
}

static void stateLoaded(void) {
	arc68kLoaded(&cpu);
	arcZ80Loaded(&z80_);
	cpsVideoLoaded(&video, &hw.video);
	cpsOpmLoaded(&opm);
	cpsOkiLoaded(&oki);
	arcStreamLoaded(&streams[0]);
	arcStreamLoaded(&streams[1]);
	eepromLoaded(&eeprom);
	board.bank &= 15;
	board.lines &= 3;
	board.steal %= 4000000;
	for (int i = 0; i < 2; i++) {
		board.chipAt[i] = board.chipAt[i] < -100000 || board.chipAt[i] > 100000 ? 0 : board.chipAt[i];
	}
	struct ArcClock* const all = &clocks.main;
	for (unsigned i = 0; i < sizeof(clocks) / sizeof(*all); i++) {
		all[i].base = TICKS_SECOND;
		all[i].rest %= all[i].base;
	}
	clocks.z80.hertz = YM_CLOCK;
	clocks.chip[0].hertz = YM_CLOCK;
	clocks.chip[1].hertz = OKI_CLOCK;
	mapBank();
	irqs();
	hw.stale = true;
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const gfx = arcMemory("gfx");
	struct ArcMemory* const sound = arcMemory("audiocpu");
	memset(&hw, 0, sizeof(hw));
	hw.game = gameFind(set->name);
	if (!hw.game) {
		hw.game = gameFind(arcGame.wiredAs->name);
	}
	static const uint8_t none[0x4000] = { 0x76 };            // (HALT: a few copies of which only the program and the pictures are known are silent)
	if (!hw.game || !program || !gfx || (sound && sound->size < 0x18000)) {
		snprintf(problem, size, "arqCADE has no board for this set");
		return false;
	}
	static const struct {
		const char* name;
		uint8_t map;
		uint32_t hertz;
	} machines[] = {
		{ "cps1_10MHz", MAP_CPS1, 10000000 }, { "forgottn", MAP_DIALS, 10000000 }, { "ganbare", MAP_CALENDAR, 10000000 },
		{ "sf2cems6", MAP_HACK3, 10000000 }, { "sf2m3", MAP_HACK3, 12000000 }, { "sf2m10", MAP_HACK10, 12000000 },
		{ "varthb2", MAP_HACKV2, 12000000 }, { "varthb3", MAP_HACKV3, 12000000 }, { "qsound", MAP_QSOUND, 12000000 },
	};
	hw.map = MAP_CPS1, hw.mainHertz = 12000000;
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(machines[i].name, set->machine)) {
			hw.map = machines[i].map, hw.mainHertz = machines[i].hertz;
		}
	}
	hw.qsound = hw.map == MAP_QSOUND;
	hw.wideSwitches = hw.map >= MAP_HACK3 && hw.map <= MAP_HACKV3;
	hw.cpsB[0] = 0x800140;
	hw.eeprom = hw.qsound ? EEPROM_QSOUND : EEPROM_NONE;
	if (!prepare()) {
		snprintf(problem, size, "arqCADE can't run this set yet (%s)", set->init);
		return false;
	}
	configureVideo();
	arcWordsToHost(program->data, program->size);
	hw.gfx = gfx->data, hw.gfxSize = gfx->size;
	hw.soundRom = sound ? sound->data : none, hw.soundRomSize = sound ? sound->size : 0;
	struct ArcMemory* const raw = arcMemory("audiorom_raw");
	hw.rawSound = raw && raw->size >= 0x8000 ? raw->data : NULL;
	struct ArcMemory* const voices = arcMemory("oki");
	samples.rom = voices ? voices->data : NULL;
	samples.size = voices ? voices->size : 0;
	static const char* const tags[] = { "IN0", "IN1", "IN2", "IN3", "DSWA", "DSWB", "DSWC", "DIAL0", "DIAL1" };
	for (unsigned i = 0; i < 9; i++) {
		const uint32_t* const port = arcPort(tags[i]);
		*(i < 4 ? &hw.in[i] : i < 7 ? &hw.dsw[i - 4] : &hw.dial[i - 7]) = port;
	}

	// The 68000's memory
	memset(&mainBus, 0, sizeof(mainBus));
	mainBus.readOther = mainRead, mainBus.writeOther = mainWrite, mainBus.acknowledge = irqTaken;
	arc68kMap(&mainBus, 0, (program->size < 0x400000 ? program->size : 0x400000) - 1, program->data, NULL);
	arc68kMap(&mainBus, 0x900000, 0x900000 + CPSVIDEO_RAM - 1, board.gfxRam, board.gfxRam);
	if (hw.map != MAP_CALENDAR) {
		arc68kMap(&mainBus, 0xFF0000, 0xFFFFFF, board.ram, board.ram);
	}
	if (hw.protection == guardRb) {
		arc68kMap(&mainBus, 0x200000, 0x2FFFFF, NULL, NULL);
	} else if (hw.protection == guardDongb) {
		arc68kMap(&mainBus, 0x180000, 0x1FFFFF, NULL, NULL);
	}
	// The Z80's
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite;
	soundBus.event = soundEvent;
	arcZ80Map(&soundBus, 0, hw.soundRomSize ? 0x7FFF : 0x3FFF, hw.soundRom, NULL);
	arcZ80Map(&soundBus, 0xD000, 0xD7FF, board.soundRam, board.soundRam);
	board.bank = 0;
	mapBank();

	arcOutput.width = CPSVIDEO_WIDTH, arcOutput.height = CPSVIDEO_HEIGHT;
	arcOutput.frameRate = (double) TICKS_SECOND / TICKS_FRAME;
	arcOutput.soundRate = YM_CLOCK / 64.0;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), 0xFF0000 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0xFF0000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.gfxRam, sizeof(board.gfxRam), 0x900000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) video.a, sizeof(video.a), 0x800100 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) video.b, sizeof(video.b), 0x800140 };
	if (hw.eeprom) {
		memset(eeprom.data, 0xFF, sizeof(eeprom.data));
		arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	}

	if (hw.map == MAP_CALENDAR) {
		hw.clockRam = calloc(1, M48T35_SIZE);
		if (!hw.clockRam) {
			return false;
		}
		const struct ArcMemory* const first = arcMemory("timekeeper");
		if (first && first->size == M48T35_SIZE) {
			memcpy(hw.clockRam, first->data, M48T35_SIZE);
		}
		arcKept = (struct ArcKept) { hw.clockRam, M48T35_SIZE };
		arcStatePart(&calendar, sizeof(calendar), NULL);
	}
	hw.moles = !strcmp(set->machine, "kenseim");
	if (hw.moles && !kenseiLoad(TICKS_SECOND)) {
		snprintf(problem, size, "This set's second program is missing");
		return false;
	}
	arcOutput.panel = hw.moles;
	if (hw.map == MAP_HACK10) {
		hw.scratch = calloc(1, 0x100000);
		if (!hw.scratch) {
			return false;
		}
		arc68kMap(&mainBus, 0xE00000, 0xEFFFFF, hw.scratch, hw.scratch);
		arcStatePart(hw.scratch, 0x100000, NULL);
	}
	arcStatePart(&board, sizeof(board), NULL);
	arcStatePart(&cpu, sizeof(cpu), NULL);
	arcStatePart(&clocks, sizeof(clocks), NULL);
	arcStatePart(&video, sizeof(video), NULL);
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), NULL);
	if (hw.qsound) {
		if (!cpsqLoad(TICKS_SECOND, hw.opcodes, problem, size)) {
			return false;
		}
	} else {
		arcStatePart(&z80_, sizeof(z80_), NULL);
		arcStatePart(&opm, sizeof(opm), NULL);
		arcStatePart(&oki, sizeof(oki), NULL);
		arcStreamPart(&streams[0]);
		arcStreamPart(&streams[1]);
	}
	arcStatePart(NULL, 0, stateLoaded);
	return true;
}

static void unload(void) {
	cpsThreadStop();
	free(hw.opcodes);
	free(hw.clockRam);
	free(hw.scratch);
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	cpsRasterPower(&board.raster);
	arcClockSet(&clocks.main, (uint64_t) hw.mainHertz * arcCpuPercent / 100, TICKS_SECOND);
	arcClockSet(&clocks.z80, YM_CLOCK, TICKS_SECOND);
	arcClockSet(&clocks.chip[0], YM_CLOCK, TICKS_SECOND);
	arcClockSet(&clocks.chip[1], OKI_CLOCK, TICKS_SECOND);
	hw.video.likeMame = arcMameLike;
	cpsVideoReset(&video, &hw.video);
	if (hw.clockRam) {
		m48t35Set(&calendar, arcTime());
	}
	if (hw.scratch) {
		memset(hw.scratch, 0, 0x100000);
	}
	eepromPower(&eeprom, hw.eeprom == EEPROM_CPSB);
	cpsOpmPower(&opm);
	cpsOpmReset(&opm);
	cpsOkiPower(&oki, 1);
	// How loud each chip is in the mix is as MAME has it: no document or measurement says
	arcStreamSet(&streams[0], arcOutput.soundRate, arcOutput.soundRate, 0.35);
	arcStreamSet(&streams[1], (double) OKI_CLOCK / cpsOkiDivider(&oki), arcOutput.soundRate, 0.30 * 16);
	mapBank();
	arcZ80Power(&z80_);
	z80_.event = INT64_MAX;
	if (hw.qsound) {
		cpsqPower();
	}
	if (hw.moles) {
		kenseiPower(TICKS_SECOND);
	}
	arc68kPower(&cpu, &mainBus);
	irqs();
	hw.stale = true;
}

// The moles, the lamps of the start buttons and the two meters
static void molesShow(void) {
	enum { BACK = 0x43202B, HOLE = 0x0C0C0C, METER = 0xFF2028, DARK = 0x301014, LIT = 0xFFFFFF, UNLIT = 0x585858 };
	static uint32_t const colors[2] = { 0xFF3850, 0x20A8FF };
	static struct { double x, y, across; } const holes[6] = { { 36, 13, 18 }, { 12, 21, 15 }, { 60, 21, 15 }, { 12, 45, 15 }, { 36, 42, 15 }, { 60, 45, 15 } };
	struct KenseiPanel const is = kenseiPanel();
	if (arcPanelOpen(57, BACK, &is, sizeof(is))) {
		for (unsigned side = 0; side < 2; side++) {
			double const left = side ? 320 - 72 - 8 : 8;
			for (unsigned i = 0; i < 6; i++) {
				arcPanelDisc(left + holes[i].x, holes[i].y, holes[i].across * 1.3, HOLE);
				if (is.moles[side] >> i & 1) {
					arcPanelDisc(left + holes[i].x, holes[i].y, holes[i].across, colors[side]);
				}
			}
			arcPanelBox(88 + 74 * side, 8, 70, 7, HOLE);
			for (unsigned i = 0; i < 10; i++) {
				arcPanelBox(90 + 74 * side + 6.8 * i, 9.5, 5, 4, is.meters >> (side ? 19 - i : i) & 1 ? METER : DARK);
			}
			arcPanelDisc(123 + 74 * side, 38, 14, HOLE);
			arcPanelDisc(123 + 74 * side, 38, 11, is.starts[side] ? LIT : UNLIT);
		}
	}
	arcPanelShow();
}

static void frame(void) {
	if (hw.threaded && hw.stale) {
		cpsThreadCopy(&video, board.gfxRam);
		cpsThreadSprites(NULL);
		hw.stale = false;
	}
	clocks.main.hertz = (uint64_t) hw.mainHertz * arcCpuPercent / 100;
	for (unsigned i = 0; i < CPSVIDEO_LINES; i++) {
		unsigned const line = (CPSVIDEO_VBLANK + i) % CPSVIDEO_LINES;
		if (line == CPSVIDEO_VBLANK) {
			board.lines |= 1;
			irqs();
		}
		if (hw.pins && line == CPSVIDEO_VBLANK) {
			for (unsigned k = 0; k < 4; k++) {
				writeA(pinsA[k][0], pinsA[k][1], 0xFFFF);
			}
			cpsBWrite(0x30, 0x3F, 0xFFFF);
		}
		bool const raster = hw.raster && cpsRasterLine(&board.raster, line);
		unsigned const taken = cpsVideoStep(&video, line, board.gfxRam);
		if (!arcMameLike) {
			// The CPS-A has the bus for some 4 MHz periods, and the 68000 waits
			uint64_t const wait = taken * clocks.main.hertz + board.steal;
			cpu.clock += (int64_t) (wait / 4000000);
			board.steal = (uint32_t) (wait % 4000000);
		}
		bool const seen = line >= CPSVIDEO_FIRST && line < CPSVIDEO_VBLANK;
		if (hw.threaded) {
			cpsThreadPut(CPSDRAW_STEP, line, 0, 0);
			if (seen) {
				cpsThreadPut(CPSDRAW_LINE, line, 0, 0);
			}
			cpsThreadGo();
		} else if (seen && (!arcMameLike || hw.raster)) {
			cpsVideoLine(&video, line, board.gfxRam, hw.gfx, hw.gfxSize, arcPicture + (line - CPSVIDEO_FIRST) * CPSVIDEO_WIDTH);
		}
		if (raster) {
			// Partway through the line, by the third counter (two dots each)
			arc68kRun(&cpu, &mainBus, arcCycles(&clocks.main, (uint64_t) i * TICKS_LINE + board.raster.count[2] * 2 * TICKS_DOT));
			board.lines |= 2;
			irqs();
		}
		arc68kRun(&cpu, &mainBus, arcCycles(&clocks.main, (uint64_t) (i + 1) * TICKS_LINE));
	}

	if (arcMameLike) {
		// MAME draws all the lines at the end of the last, from what the registers and the RAM hold then
		for (unsigned line = CPSVIDEO_FIRST; !hw.raster && line < CPSVIDEO_VBLANK; line++) {
			cpsVideoLine(&video, line, board.gfxRam, hw.gfx, hw.gfxSize, arcPicture + (line - CPSVIDEO_FIRST) * CPSVIDEO_WIDTH);
		}
		// (A board that copies its palette every frame does so in MAME as the picture is drawn.)
		video.copy |= hw.video.everyFrame;
		cpsVideoAtOnce(&video, board.gfxRam);
		cpsVideoColored(&video, arcPicture);
	}

	// The sound side to the frame's end, and every part's time counted from the next one's start
	if (hw.qsound) {
		cpsqFrame(TICKS_FRAME);
	} else {
		static int32_t sums[2 * ARC_SOUND_MAX];
		arcZ80Run(&z80_, &soundBus, arcCycles(&clocks.z80, TICKS_FRAME));
		opmTo(arcCycles(&clocks.chip[0], TICKS_FRAME));
		okiTo(arcCycles(&clocks.chip[1], TICKS_FRAME));
		unsigned const n = streams[0].count - 1;
		memset(sums, 0, 2 * n * sizeof(sums[0]));
		arcStreamMix(&streams[0], sums, n);
		arcStreamMix(&streams[1], sums, n);
		arcSoundFinish(sums, n);
		arcZ80Frame(&z80_, arcClockFrame(&clocks.z80, TICKS_FRAME));
		for (unsigned k = 0; k < 2; k++) {
			board.chipAt[k] -= arcClockFrame(&clocks.chip[k], TICKS_FRAME);
		}
	}
	if (hw.moles) {
		kenseiFrame(TICKS_FRAME);
	}
	if (hw.threaded) {
		cpsThreadFinish();
	}
	if (hw.clockRam) {
		m48t35Run(&calendar, TICKS_FRAME, (uint32_t) TICKS_SECOND);
	}
	eepromFrame(&eeprom, (int32_t) ((int64_t) TICKS_FRAME * 1000000 / TICKS_SECOND));
	arc68kFrame(&cpu, arcClockFrame(&clocks.main, TICKS_FRAME));
	if (hw.moles) {
		molesShow();
	}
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

const struct ArcBoard cps1Board = { "CPS1", load, unload, power, frame, mode };

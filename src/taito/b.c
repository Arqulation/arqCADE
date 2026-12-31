/* Copyright (c) Jarek Burczynski, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * After MAME's taito/taito_b.cpp and taito/taito_b_v.cpp (GPL-2.0-or-later). */

// Taito's B boards: a 68000, Taito's sound side (taitosound.c), and one chip for the whole picture (tc0180vcu.c). As on the F2
// boards, every game has its chips at addresses of its own.

#include "b.h"
#include "../eeprom.h"
#include "../hd63484.h"
#include "taitosound.h"
#include "tc0180vcu.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, FRAMES_SECOND = 60, TICKS_FRAME = BASE_HERTZ / FRAMES_SECOND,
	LINES = 256, TICKS_SECOND_ASK = TICKS_FRAME / LINES * 8 + TICKS_FRAME % LINES * 8 / LINES,  // the picture chip's second interrupt comes 8 lines after its first
	RAM = 0x10000, MORE_RAM = 0x30000, DRAWN = 0x100000, COLORS_ALL = 0x1000, AREAS = 20,
};
enum { SENSED = 4 };                // the level of realpunc's pad
enum Kind {
	END, ROM, WORK, COLORS, PICTURE, SOUND,
	IO, IO_EITHER, IO_SWAPPED,  // the TC0220IOC; one that takes a byte on either half; and that with each two registers swapped
	IO_BEHIND,                  // the TC0040IOC, whose registers are behind two
	PORT, TRACKS,
	SAVE, COINS34, VOLUME,      // the save chip, the coin slots of players 3 and 4, and the MB87078
	DOTS, DOTS_SCROLL,
	MORE, DRAWER, LAYERS, SOUND_BYTES,  // realpunc's: further RAM, a chip that draws, what shows of all, and the sound side's data again
};
enum Lane { BOTH, HIGH, LOW };      // the half of the bus a chip is on
enum Port { IO0, IO1, IO2, IO3, IO7, IN3, IN4, IN5, P3_P4, P3_P4_A, P3_P4_B, TRACKX1, TRACKX2, TRACKY1, TRACKY2, PORTS };
enum Sounds { FM_2610, FM_2610B, FM_2203, FM_2203_OKI };
struct Place {
	uint8_t kind, lane, port;       // (SAVE, COINS34: whether it can be read; SOUND: whether it can't)
	uint32_t first, last;
};
struct Machine {
	const char* name;
	uint8_t sprites, back, front, text;  // where each one's colors start
	uint8_t first, second;          // the levels of the picture chip's interrupts
	bool five;                      // 5 bits a color, not 4
	uint8_t sounds, z80Megahertz, megahertz;
	struct Place places[AREAS];
};

#define PLACES_RASTSAG2 { ROM, 0, 0, 0x000000, 0x07FFFF }, { COLORS, 0, 0, 0x200000, 0x201FFF }, { PICTURE, 0, 0, 0x400000, 0x47FFFF }, \
	{ WORK, 0, 0, 0x600000, 0x607FFF }, { SOUND, HIGH, 0, 0x800000, 0x800003 }, { IO, HIGH, 0, 0xA00000, 0xA0000F }
#define PLACES_RAMBO3 { ROM, 0, 0, 0x000000, 0x07FFFF }, { SOUND, HIGH, 0, 0x200000, 0x200003 }, { PICTURE, 0, 0, 0x400000, 0x47FFFF }, \
	{ IO, HIGH, 0, 0x600000, 0x60000F }, { TRACKS, 0, 0, 0x600010, 0x60001F }, { WORK, 0, 0, 0x800000, 0x803FFF }, { COLORS, 0, 0, 0xA00000, 0xA01FFF }
#define PLACES_PBOBBLE { ROM, 0, 0, 0x000000, 0x07FFFF }, { PICTURE, 0, 0, 0x400000, 0x47FFFF }, { IO_EITHER, HIGH, 0, 0x500000, 0x50000F }, \
	{ PORT, 0, P3_P4_A, 0x500024, 0x500025 }, { SAVE, 0, 1, 0x500026, 0x500027 }, { COINS34, 0, 0, 0x500028, 0x500029 }, \
	{ PORT, 0, P3_P4_B, 0x50002E, 0x50002F }, { VOLUME, HIGH, 0, 0x600000, 0x600003 }, { SOUND, HIGH, 0, 0x700000, 0x700003 }, \
	{ COLORS, 0, 0, 0x800000, 0x801FFF }, { WORK, 0, 0, 0x900000, 0x90FFFF }

static const struct Machine machines[] = {
	{ "rastsag2", 0x40, 0xC0, 0x80, 0x00, 4, 2, false, FM_2610, 4, 12, { PLACES_RASTSAG2 } },
	{ "ashura", 0x40, 0xC0, 0x80, 0x00, 4, 2, false, FM_2610, 4, 12, { PLACES_RASTSAG2 } },
	{ "crimec", 0x80, 0x00, 0x40, 0xC0, 5, 3, false, FM_2610, 4, 12, { { ROM, 0, 0, 0x000000, 0x07FFFF }, { IO, HIGH, 0, 0x200000, 0x20000F },
		{ PICTURE, 0, 0, 0x400000, 0x47FFFF }, { SOUND, HIGH, 0, 0x600000, 0x600003 }, { COLORS, 0, 0, 0x800000, 0x801FFF }, { WORK, 0, 0, 0xA00000, 0xA0FFFF } } },
	{ "tetrist", 0x40, 0xC0, 0x80, 0x00, 4, 2, true, FM_2610, 4, 12, { { ROM, 0, 0, 0x000000, 0x07FFFF }, { SOUND, HIGH, 0, 0x200000, 0x200003 },
		{ PICTURE, 0, 0, 0x400000, 0x47FFFF }, { IO, HIGH, 0, 0x600000, 0x60000F }, { WORK, 0, 0, 0x800000, 0x807FFF }, { COLORS, 0, 0, 0xA00000, 0xA01FFF } } },
	{ "tetrista", 0x10, 0x30, 0x20, 0x00, 5, 4, true, FM_2203, 6, 12, { { ROM, 0, 0, 0x000000, 0x07FFFF }, { COLORS, 0, 0, 0x200000, 0x201FFF },
		{ PICTURE, 0, 0, 0x400000, 0x47FFFF }, { IO_BEHIND, HIGH, 0, 0x600000, 0x600003 }, { WORK, 0, 0, 0x800000, 0x803FFF }, { SOUND, HIGH, 0, 0xA00000, 0xA00003 } } },
	{ "masterw", 0x10, 0x30, 0x20, 0x00, 5, 4, false, FM_2203, 6, 12, { { ROM, 0, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0, 0x200000, 0x203FFF },
		{ PICTURE, 0, 0, 0x400000, 0x47FFFF }, { COLORS, 0, 0, 0x600000, 0x601FFF }, { IO_BEHIND, HIGH, 0, 0x800000, 0x800003 }, { SOUND, HIGH, 0, 0xA00000, 0xA00003 } } },
	{ "hitice", 0x40, 0xC0, 0x80, 0x00, 4, 6, false, FM_2203_OKI, 6, 12, { { ROM, 0, 0, 0x000000, 0x07FFFF }, { PICTURE, 0, 0, 0x400000, 0x47FFFF },
		{ IO, HIGH, 0, 0x600000, 0x60000F }, { PORT, 0, P3_P4, 0x610000, 0x610001 }, { SOUND, HIGH, 0, 0x700000, 0x700003 }, { WORK, 0, 0, 0x800000, 0x803FFF },
		{ COLORS, 0, 0, 0xA00000, 0xA01FFF }, { DOTS, 0, 0, 0xB00000, 0xB7FFFF }, { DOTS_SCROLL, 0, 0, 0xBFFFF0, 0xBFFFF5 } } },
	{ "rambo3p", 0x40, 0xC0, 0x80, 0x00, 6, 1, false, FM_2610, 4, 12, { PLACES_RAMBO3 } },
	{ "rambo3", 0x10, 0x30, 0x20, 0x00, 6, 1, false, FM_2610, 4, 12, { PLACES_RAMBO3 } },
	{ "pbobble", 0x80, 0x00, 0x40, 0xC0, 3, 5, true, FM_2610B, 8, 12, { PLACES_PBOBBLE } },
	{ "spacedx", 0x80, 0x00, 0x40, 0xC0, 3, 5, true, FM_2610, 4, 12, { PLACES_PBOBBLE } },
	{ "spacedxo", 0x10, 0x30, 0x20, 0x00, 6, 4, true, FM_2610, 4, 12, { { ROM, 0, 0, 0x000000, 0x07FFFF }, { SOUND, HIGH, 0, 0x100000, 0x100003 },
		{ IO_EITHER, LOW, 0, 0x200000, 0x20000F }, { PORT, 0, IN3, 0x210000, 0x210001 }, { PORT, 0, IN4, 0x220000, 0x220001 }, { PORT, 0, IN5, 0x230000, 0x230001 },
		{ COLORS, 0, 0, 0x300000, 0x301FFF }, { WORK, 0, 0, 0x400000, 0x40FFFF }, { PICTURE, 0, 0, 0x500000, 0x57FFFF } } },
	{ "qzshowby", 0x80, 0x00, 0x40, 0xC0, 3, 5, true, FM_2610B, 4, 16, { { ROM, 0, 0, 0x000000, 0x0FFFFF }, { IO_EITHER, HIGH, 0, 0x200000, 0x20000F },
		{ PORT, 0, P3_P4_A, 0x200024, 0x200025 }, { SAVE, 0, 0, 0x200026, 0x200027 }, { COINS34, 0, 1, 0x200028, 0x200029 }, { PORT, 0, P3_P4_B, 0x20002E, 0x20002F },
		{ PICTURE, 0, 0, 0x400000, 0x47FFFF }, { SOUND, HIGH, 0, 0x600000, 0x600003 }, { VOLUME, HIGH, 0, 0x700000, 0x700003 }, { COLORS, 0, 0, 0x800000, 0x801FFF },
		{ WORK, 0, 0, 0x900000, 0x90FFFF } } },
	{ "viofight", 0x10, 0x30, 0x20, 0x00, 4, 1, false, FM_2203_OKI, 6, 12, { { ROM, 0, 0, 0x000000, 0x07FFFF }, { SOUND, HIGH, 0, 0x200000, 0x200003 },
		{ PICTURE, 0, 0, 0x400000, 0x47FFFF }, { COLORS, 0, 0, 0x600000, 0x601FFF }, { IO, HIGH, 0, 0x800000, 0x80000F }, { WORK, 0, 0, 0xA00000, 0xA03FFF } } },
	{ "silentd", 0x10, 0x30, 0x20, 0x00, 6, 4, true, FM_2610B, 4, 12, { { ROM, 0, 0, 0x000000, 0x07FFFF }, { SOUND, HIGH, 0, 0x100000, 0x100003 },
		{ IO, LOW, 0, 0x200000, 0x20000F }, { PORT, 0, IN3, 0x210000, 0x210001 }, { PORT, 0, IN4, 0x220000, 0x220001 }, { PORT, 0, IN5, 0x230000, 0x230001 },
		{ COLORS, 0, 0, 0x300000, 0x301FFF }, { WORK, 0, 0, 0x400000, 0x403FFF }, { PICTURE, 0, 0, 0x500000, 0x57FFFF } } },
	{ "selfeena", 0x10, 0x30, 0x20, 0x00, 6, 4, true, FM_2610, 4, 12, { { ROM, 0, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0, 0x100000, 0x103FFF },
		{ PICTURE, 0, 0, 0x200000, 0x27FFFF }, { COLORS, 0, 0, 0x300000, 0x301FFF }, { IO, HIGH, 0, 0x400000, 0x40000F }, { IO, HIGH, 0, 0x410000, 0x41000F },
		{ SOUND, HIGH, 0, 0x500000, 0x500003 } } },
	{ "realpunc", 0x40, 0xC0, 0x80, 0x00, 2, 3, true, FM_2610B, 6, 12, { { ROM, 0, 0, 0x000000, 0x0FFFFF }, { WORK, 0, 0, 0x100000, 0x10FFFF },
		{ MORE, 0, 0, 0x110000, 0x13FFFF }, { IO_SWAPPED, 0, 0, 0x180000, 0x18000F }, { LAYERS, 0, 0, 0x184000, 0x184001 }, { SOUND, HIGH, 1, 0x188000, 0x188003 },
		{ PICTURE, 0, 0, 0x200000, 0x27FFFF }, { COLORS, 0, 0, 0x280000, 0x281FFF }, { DRAWER, 0, 0, 0x300000, 0x300003 }, { SOUND_BYTES, HIGH, 0, 0x320002, 0x320003 } } },
	{ "sbm", 0x40, 0xC0, 0x80, 0x00, 4, 5, false, FM_2610B, 4, 12, { { ROM, 0, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0, 0x100000, 0x10FFFF },
		{ COLORS, 0, 0, 0x200000, 0x201FFF }, { IO_SWAPPED, 0, 0, 0x300000, 0x30000F }, { SOUND, HIGH, 0, 0x320000, 0x320003 }, { PICTURE, 0, 0, 0x900000, 0x97FFFF } } },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	struct Tc0180 video;
	uint16_t ram[RAM / 2];
	uint16_t color[COLORS_ALL];
	uint16_t saveLast, coins34;  // the words last written there
	uint8_t asks;                // for the picture chip's first interrupt (1), and for its second (2)
	uint8_t late;                // power came on at this frame's start, and its blank goes unnoticed
	uint8_t coins;               // what the I/O chip was last told of the coin slots
	uint8_t ioAt;                // the TC0040IOC's register that is behind its first
	uint8_t volumeAt;            // the MB87078's channel, and how its next level is meant
	uint8_t sensors;             // the pad's, as they were a frame ago
	uint16_t layers;             // of realpunc: bit 0: its sprites are behind what is drawn; 1: which shows; 2: and else a camera's picture
	uint8_t spare[4];
} board;
static struct {
	struct Hd63484 chip;
	uint16_t memory[DRAWN / 2], ram[MORE_RAM / 2];
} drawer;
static const struct Hd63484Memory drawn = { drawer.memory, DRAWN / 2 };
static struct Tc0180Dots dots;
static struct Eeprom eeprom;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	struct Tc0180Rom rom;
	bool dots, save, drawer;
} hw;
static struct Arc68kBus bus;

// --- The 68000's bus ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void coinsWrite(uint8_t data) {
	board.coins = data;
	arcCoinLocks(3, ~data);  // (and two coin counters)
}

static int32_t microseconds(void) {
	return (int32_t) (nowTicks() * 1000000 / BASE_HERTZ);
}

static uint8_t ioRead(unsigned n) {
	switch (n) {
	case 1:
		return (uint8_t) (hw.save ? (*hw.port[IO1] & 0xFE) | eepromOut(&eeprom, microseconds()) : *hw.port[IO1]);
	case 0: case 2: case 3:
		return (uint8_t) *hw.port[IO0 + n];
	case 4:
		return board.coins;
	case 7:
		return (uint8_t) *hw.port[IO7];
	default:
		return 0xFF;
	}
}

static const struct Place* placeAt(uint32_t address) {
	for (const struct Place* p = hw.machine->places; p->kind != END; p++) {
		if (address >= p->first && address <= p->last) {
			return p;
		}
	}
	return NULL;
}

static uint16_t onLane(const struct Place* p, uint8_t data) {
	return p->lane == HIGH ? (uint16_t) (data << 8) : data;
}

static uint16_t merged(uint16_t old, uint16_t data, uint16_t mask) {
	return (uint16_t) ((old & ~mask) | (data & mask));
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	const struct Place* const p = placeAt(address);
	if (!p) {
		return 0;
	}
	unsigned const n = (address - p->first) >> 1;
	bool const heard = p->lane == BOTH || (mask & (p->lane == HIGH ? 0xFF00 : 0xFF));
	switch (p->kind) {
	case PICTURE:
		return n >= 0x20000 ? tc0180FrameRead(&board.video, n - 0x20000) : n >= 0xC000 && n < 0xC010 ? board.video.control[n - 0xC000] : 0;
	case SOUND:
		if (n == 1 && heard && !p->port) {
			taitoSoundTo(nowTicks());
			return onLane(p, taitoSoundRead());
		}
		return 0;
	case IO: case IO_EITHER:
		return heard ? onLane(p, ioRead(n)) : 0;
	case IO_SWAPPED:
		return ioRead(n ^ 1);
	case IO_BEHIND:
		return heard && n == 0 ? onLane(p, ioRead(board.ioAt)) : 0;
	case PORT:
		return (uint16_t) *hw.port[p->port];
	case TRACKS: {  // each way a ball turns, its low byte first
		static const uint8_t balls[4] = { TRACKX1, TRACKY1, TRACKX2, TRACKY2 };
		uint16_t const at = (uint16_t) *hw.port[balls[n >> 1]];
		return n & 1 ? at : (uint16_t) (at << 8);
	}
	case DRAWER:
		return hd63484Read(&drawer.chip, n, (unsigned) (nowTicks() * LINES / TICKS_FRAME));
	case SAVE:
		return p->port ? board.saveLast : 0;
	case COINS34:
		return p->port ? board.coins34 : 0;
	default:
		return 0;
	}
}

// The MB87078 has the level of four channels, in half decibels down; the FM chip is on its second.
static void volumeWrite(unsigned n, uint8_t data) {
	if (n == 1) {
		board.volumeAt = data & 0x1F;
	} else if ((board.volumeAt & 3) == 1) {
		unsigned const how = board.volumeAt >> 2;  // bit 0: on; 1: at 0 dB; 2: at -32 dB
		int const down = how & 4 ? 64 : how & 2 ? 0 : ~data & 0x3F;
		taitoSoundVolume(nowTicks(), how & 1 ? (uint8_t) (100 * pow(10, down / -40.0) + 0.5) : 0);
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	const struct Place* const p = placeAt(address);
	if (!p) {
		return;
	}
	unsigned const n = (address - p->first) >> 1;
	bool const heard = p->lane == BOTH || (mask & (p->lane == HIGH ? 0xFF00 : 0xFF));
	uint8_t const byte = (uint8_t) (p->lane == HIGH ? data >> 8 : data);
	switch (p->kind) {
	case PICTURE:
		if (n >= 0x20000) {
			tc0180FrameWrite(&board.video, n - 0x20000, data, mask);
		} else if (n >= 0xC000 && n < 0xC010) {
			tc0180Write(&board.video, n - 0xC000, data, mask);
		}
		break;
	case SOUND:
		if (heard) {
			taitoSoundTo(nowTicks());
			if (n == 0) {
				taitoSoundPort(byte);
			} else {
				taitoSoundWrite(byte);
			}
		}
		break;
	case IO:
		if (heard && n == 4) {
			coinsWrite(byte);
		}
		break;
	case IO_EITHER: case IO_SWAPPED:
		if ((p->kind == IO_SWAPPED ? n ^ 1 : n) == 4) {
			coinsWrite(heard && p->lane != BOTH ? byte : (uint8_t) (mask & 0xFF ? data : data >> 8));
		}
		break;
	case IO_BEHIND:
		if (heard && n == 1) {
			board.ioAt = byte;
		} else if (heard && board.ioAt == 4) {
			coinsWrite(byte);
		}
		break;
	case SOUND_BYTES:
		if (heard) {
			taitoSoundTo(nowTicks());
			taitoSoundWrite(byte);
		}
		break;
	case DRAWER:
		hd63484Write(&drawer.chip, &drawn, n, data);
		break;
	case LAYERS:
		board.layers = merged(board.layers, data, mask);
		break;
	case SAVE:
		board.saveLast = merged(board.saveLast, data, mask);
		if (mask & 0xFF00) {
			eepromSet(&eeprom, data & 0x1000, data & 0x0800, data & 0x0400, microseconds());
		}
		break;
	case COINS34:
		board.coins34 = merged(board.coins34, data, mask);
		arcCoinLocks(12, ~(unsigned) board.coins34 >> 6);
		break;
	case VOLUME:
		if (heard) {
			volumeWrite(n, byte);
		}
		break;
	case DOTS_SCROLL:
		dots.scroll[n] = merged(dots.scroll[n], data, mask);
		break;
	default:
		break;
	}
}

static void interrupts(void) {
	int const first = board.asks & 1 ? hw.machine->first : 0, second = board.asks & 2 ? hw.machine->second : 0;
	arc68kIrq(&board.cpu, board.asks & 4 ? SENSED : first > second ? first : second);
}

static void acknowledge(int level) {
	board.asks &= (uint8_t) ~(hw.drawer && level == SENSED ? 4 : level == hw.machine->first ? 1 : level == hw.machine->second ? 2 : 0);
	interrupts();
}

static void mapAll(void) {
	struct ArcMemory* const program = arcMemory("maincpu");
	for (const struct Place* p = hw.machine->places; p->kind != END; p++) {
		uint32_t const size = p->last - p->first + 1;
		switch (p->kind) {
		case ROM:
			arc68kMap(&bus, p->first, p->first + (program->size < size ? (uint32_t) program->size : size) - 1, program->data, NULL);
			break;
		case WORK:
			arc68kMap(&bus, p->first, p->last, board.ram, board.ram);
			break;
		case COLORS:
			arc68kMap(&bus, p->first, p->last, board.color, board.color);
			break;
		case PICTURE:
			arc68kMap(&bus, p->first, p->first + sizeof(board.video.ram) - 1, board.video.ram, board.video.ram);
			arc68kMap(&bus, p->first + 0x10000, p->first + 0x10000 + sizeof(board.video.second) - 1, board.video.second, board.video.second);
			break;
		case MORE:
			arc68kMap(&bus, p->first, p->last, drawer.ram, drawer.ram);
			break;
		case DOTS:
			arc68kMap(&bus, p->first, p->last, dots.ram, dots.ram);
			break;
		default:
			break;
		}
	}
}

// --- The board ---

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	board.clock.base = BASE_HERTZ, board.clock.rest %= BASE_HERTZ;
	tc0180Loaded(&board.video);
	taitoSoundLoaded();
	if (hw.save) {
		eepromLoaded(&eeprom);
	}
	if (hw.drawer) {
		hd63484Loaded(&drawer.chip);
	}
	board.asks &= hw.drawer ? 7 : 3, board.late &= 1, board.volumeAt &= 0x1F;
	interrupts();
}

static bool sounds(char* problem, size_t size) {
	struct ArcMemory* const program = arcMemory("audiocpu");
	struct ArcMemory* const a = arcMemory("ymsnd:adpcma");
	struct ArcMemory* const b = arcMemory("ymsnd:adpcmb");
	struct ArcMemory* const oki = arcMemory("oki");
	uint8_t const kind = hw.machine->sounds;
	bool const opnb = kind == FM_2610 || kind == FM_2610B;
	struct TaitoSoundRom rom = {
		.kind = opnb ? TAITO_2610 : TAITO_2203, .six = kind == FM_2610B, .one = opnb, .banks = 4,
		.z80Hertz = hw.machine->z80Megahertz * 1000000u, .fmHertz = opnb ? 8000000 : 3000000,
		.fmGain = opnb ? 1.0 : 0.80, .psgGain = opnb ? 0.75 : 0.25,
	};
	if (!program || program->size < 0x10000 || (opnb && !a) || (kind == FM_2203_OKI && !oki)) {
		snprintf(problem, size, "This set has no sound ROMs that arqCADE knows");
		return false;
	}
	rom.program = program->data, rom.programSize = (uint32_t) program->size;
	if (opnb) {
		const struct ArcMemory* const other = b ? b : a;
		rom.samples = (struct Ym2610Rom) { .a = a->data, .b = other->data, .aSize = (uint32_t) a->size, .bSize = (uint32_t) other->size };
	}
	if (kind == FM_2203_OKI) {
		rom.oki = oki->data, rom.okiSize = (uint32_t) oki->size;
		rom.okiHertz = 1056000, rom.okiFast = true, rom.okiGain = 0.50;
	}
	arcOutput.soundRate = taitoSoundRate(&rom);
	taitoSoundLoad(&rom, BASE_HERTZ);
	return true;
}

static const uint32_t* portOf(const char* const tags[3]) {  // the first of these there is
	const uint32_t* const none = arcPort("");
	for (unsigned i = 0; i < 3 && tags[i]; i++) {
		if (arcPort(tags[i]) != none) {
			return arcPort(tags[i]);
		}
	}
	return none;
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const tiles = arcMemory("tc0180vcu");
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !program || !tiles) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	static const char* const tags[PORTS][3] = {
		{ "DSWA", "SERVICE" }, { "DSWB", "COIN" }, { "IN0", "JOY", "START" }, { "IN1", "P1_P2_A", "START" }, { "IN2", "P1_P2_B", "PHOTOSENSOR" },
		{ "IN3" }, { "IN4" }, { "IN5" }, { "P3_P4" }, { "P3_P4_A" }, { "P3_P4_B" }, { "TRACKX1" }, { "TRACKX2" }, { "TRACKY1" }, { "TRACKY2" },
	};
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = portOf(tags[i]);
	}
	for (const struct Place* p = hw.machine->places; p->kind != END; p++) {
		hw.dots |= p->kind == DOTS, hw.save |= p->kind == SAVE, hw.drawer |= p->kind == DRAWER;
	}
	if (!sounds(problem, size)) {
		return false;
	}
	if (!tc0180RomSet(&hw.rom, tiles->data, tiles->size)) {
		snprintf(problem, size, "There isn't enough memory for this game");
		return false;
	}
	hw.rom.sprites = hw.machine->sprites, hw.rom.back = hw.machine->back, hw.rom.front = hw.machine->front, hw.rom.text = hw.machine->text;
	arcWordsToHost(program->data, program->size);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	mapAll();

	arcOutput.width = TC0180_WIDTH, arcOutput.height = TC0180_HEIGHT;
	arcOutput.frameRate = FRAMES_SECOND;
	arcOutput.aspect = 4.0 / 3.0;
	for (const struct Place* p = hw.machine->places; p->kind != END; p++) {  // (watched: as much of each as every game has)
		if (p->kind == WORK) {
			arcWork = (struct ArcWork) { ARC_BIG(board.ram), p->last - p->first + 1, p->first };
			arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, 0x4000, p->first };
		} else if (p->kind == PICTURE) {
			arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video.ram, sizeof(board.video.ram), p->first };
			arcWatched[3] = (struct ArcWork) { (uint8_t*) board.video.second, sizeof(board.video.second), p->first + 0x10000 };
		} else if (p->kind == COLORS) {
			arcWatched[2] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), p->first };
		}
	}
	arcStatePart(&board, sizeof(board), NULL);
	if (hw.dots) {
		arcStatePart(&dots, sizeof(dots), NULL);
	}
	if (hw.drawer) {
		arcStatePart(&drawer, sizeof(drawer), NULL);
	}
	if (hw.save) {
		memset(eeprom.data, 0xFF, sizeof(eeprom.data));
		arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
		arcStatePart(&eeprom, offsetof(struct Eeprom, data), NULL);
	}
	arcStatePart(NULL, 0, stateLoaded);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static void clockSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->megahertz * 1000000 * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(&dots, 0, sizeof(dots));
	memset(&drawer, 0, sizeof(drawer));
	hd63484Power(&drawer.chip);
	board.sensors = (uint8_t) *hw.port[IO7];
	clockSet();
	tc0180Power(&board.video);
	eepromPower(&eeprom, true);
	taitoSoundPower();
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (its screens of this kind start at a blank that nobody is told of)
}

static uint32_t five(unsigned x) {
	return (x & 31) << 3 | (x >> 2 & 7);
}

// Before that of the picture chip and behind its text: what the other one has drawn, with 5 bits a color as well, but their lowest in another order; 0 is
// clear. (The first line on the screen is the 17th of both. A camera's picture isn't emulated: black, as in MAME.)
static void drawnShow(const uint32_t* shown) {
	static uint16_t front[TC0180_HEIGHT][TC0180_WIDTH];
	tc0180Front(&board.video, &hw.rom, !(board.layers & 1), front);
	for (unsigned y = 0; y < TC0180_HEIGHT; y++) {
		uint16_t line[TC0180_WIDTH] = { 0 };
		uint32_t* const to = arcPicture + y * TC0180_WIDTH;
		unsigned const below = y + TC0180_TOP;
		if (board.layers & 2) {
			hd63484Line(&drawer.chip, &drawn, TC0180_TOP, below + TC0180_TOP, TC0180_WIDTH, line);
		}
		for (unsigned x = 0; x < TC0180_WIDTH; x++) {
			unsigned const c = line[x];
			to[x] = front[y][x] ? shown[front[y][x] & (COLORS_ALL - 1)] : board.layers & 2 ? c ?
				five((c >> 11 & 30) | (c >> 1 & 1)) << 16 | five((c >> 7 & 30) | (c >> 2 & 1)) << 8 | five((c >> 3 & 30) | (c >> 3 & 1)) : to[x] : board.layers & 4 ? 0 : to[x];
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint16_t picture[TC0180_HEIGHT][TC0180_WIDTH];
	static uint32_t shown[COLORS_ALL];
	tc0180Draw(&board.video, &hw.rom, hw.dots ? &dots : NULL, picture);
	for (unsigned i = 0; i < COLORS_ALL; i++) {
		unsigned const c = board.color[i];
		shown[i] = hw.machine->five ? five((c >> 11 & 30) | (c >> 3 & 1)) << 16 | five((c >> 7 & 30) | (c >> 2 & 1)) << 8 | five((c >> 3 & 30) | (c >> 1 & 1))
			: ((c >> 12) << 16 | (c >> 8 & 15) << 8 | (c >> 4 & 15)) * 0x11;
	}
	for (unsigned y = 0; y < TC0180_HEIGHT; y++) {
		for (unsigned x = 0; x < TC0180_WIDTH; x++) {
			arcPicture[y * TC0180_WIDTH + x] = shown[picture[y][x] & (COLORS_ALL - 1)];
		}
	}
	// (MAME 0.289 has a routine for this, screen_update_realpunc, that its machine doesn't call: the player's photo is never seen there.)
	if (hw.drawer && !arcMameLike && board.layers & 6 && board.video.control[7] >> 8 & 0x20) {
		drawnShow(shown);
	}
}

static void frame(void) {
	clockSet();
	if (hw.drawer && ((board.sensors ^ *hw.port[IO7]) & 0x70)) {
		board.asks |= 4;
	}
	board.sensors = (uint8_t) *hw.port[IO7];
	if (!board.late) {
		board.asks |= 1;
		interrupts();
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_SECOND_ASK));
		board.asks |= 2;
		interrupts();
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	tc0180Blank(&board.video, &hw.rom);  // (its sprites, drawn now on the page that isn't seen, are the next picture's)

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, taitoSoundFrame(TICKS_FRAME, sums));
	eepromFrame(&eeprom, 1000000 / FRAMES_SECOND);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard bBoard = { "Taito B", load, unload, power, frame, mode };

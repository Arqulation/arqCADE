/* Copyright (c) David Haywood, Xing Xing, Andreas Naive
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/pgm2.cpp (BSD-3-Clause). */

// IGS's PGM2: an ARM946E-S with 16 KB of ROM inside (the IGS036), which deciphers the program ROM on the cartridge, an IGS037 for the picture
// (pgm2video.c), a YMZ774 for the sound, a reader for chip cards (pgm2card.c) and a RAM with a battery.

#include "pgm2.h"

#include "cpuarm.h"
#include "igs036.h"
#include "pgm2card.h"
#include "pgm2module.h"
#include "pgm2video.h"
#include "ymz770.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	HERTZ = 100000000,            // the processor's clock isn't known: MAME's guess
	SOUND_HERTZ = 22579200, SOUND_RATE = 44100,
	INNER = 0x4000, RAM = 0x80000, KEPT_RAM = 0x10000, CARTRIDGE_RAM = 0x200000, SPACE = 0x1000000, GRAIN = 0x100000, TEXT_ROM = 0x200000,
	RAM_AT = 0x20000000, ROM_AT = 0x10000000,
	SOURCE_READER = 3, SOURCE_BLANK = 12,
};
struct Machine {
	const char* name;
	uint16_t wide, high;
	uint32_t whole, rest, parts;  // a frame's clocks, and what is left in so many parts
	bool ram;                     // the cartridge has RAM, and its ROM behind it
};
static const struct Machine machines[] = {
	{ "pgm2", 448, 224, 1692620, 1040, 5908, false },  // 59.08 Hz was measured: 264 lines
	{ "pgm2_ramrom", 448, 224, 1692620, 1040, 5908, true },
	{ "pgm2_hires", 512, 240, 1692620, 1040, 5908, false },
	{ "pgm2_lores", 320, 240, 1689600, 0, 1, false },  // 15,625 lines a second (not verified)
};

static struct {                   // everything that changes, but for the two large memories
	struct ArcArm arm;
	struct Igs036Irq irqs;
	struct Pgm2Video video;
	struct Pgm2Reader reader;
	struct Ymz770 sound;
	struct ArcClock soundClock, mixClock;
	struct Pgm2Module module;
	uint8_t key[IGS036_KEYS];
	int64_t clocks;               // since the start, up to this frame
	int64_t started;              // when that was, by arcTime()
	uint32_t frameRest;
	uint32_t lines;               // the processor's own output lines
	uint8_t deciphers;            // it deciphers what it reads from the ROM
	uint8_t late;
	uint8_t spare[6];
} board;
static uint8_t ram[RAM];
static struct Kept {
	uint8_t ram[KEPT_RAM];
	struct Pgm2Card cards[PGM2_SLOTS];
	uint32_t counting;            // since when the processor's counter of seconds has been going, by arcTime(): it goes on with the battery
	uint32_t spare;
} kept;
static struct {
	const struct Machine* machine;
	struct ArcArmBus bus;
	struct Pgm2Rom pictures;
	struct Ymz770Rom samples;
	const struct Pgm2ModuleKey* moduleKey;
	struct Pgm2ModuleKey plainKey;  // one with the sums of such a set
	const uint8_t* deciphered;    // what the cartridge's RAM has once the processor deciphers it, where the set's files were read behind the cipher
	const uint8_t* rom;           // the program as it is on the cartridge
	uint32_t romSize;
	uint8_t* plain;               // the cartridge's RAM, if it has one, and the program as the processor reads it
	uint32_t ramSize;
	bool made, madeOpen, madePlain;  // what the program there was made with
	uint8_t madeKey[IGS036_KEYS];
	const uint32_t *ports[2], *cards;
	bool hasCards;
} hw;
static struct ArcStream voices;

// --- The program ROM ---

// Puts what the processor sees in the ROM's place: the ROM, or what the module and the cipher make of it.
static void romMap(void) {
	// (A set that was read from behind the module: then it is the closed module that makes something else of it, by the same rule.)
	bool const open = hw.moduleKey && (bool) board.module.open != hw.pictures.plain, ciphered = board.deciphers && !hw.pictures.plain;
	bool const raw = !open && !ciphered, same = hw.made && hw.madeOpen == open && hw.madePlain == ciphered
		&& (!ciphered || !memcmp(hw.madeKey, board.key, sizeof(board.key)));
	uint8_t* const plain = hw.plain + hw.ramSize;
	if ((!raw || hw.ramSize) && !same) {
		const uint8_t* from = hw.rom;
		if (open) {
			pgm2ModuleOpen(hw.moduleKey, from, plain, hw.romSize);
			from = plain;
		}
		if (ciphered) {
			igs036Decipher(from, plain, hw.romSize, hw.ramSize, board.key);
		} else if (from != plain) {
			memcpy(plain, from, hw.romSize);
		}
		hw.made = true, hw.madeOpen = open, hw.madePlain = ciphered;
		memcpy(hw.madeKey, board.key, sizeof(board.key));
		arcArm9Mapped();
	}
	struct ArcArmArea const was = hw.bus.area[ROM_AT >> 24];
	arcArmMap(&hw.bus, ROM_AT, raw && !hw.ramSize ? hw.rom : hw.plain, hw.plain, board.module.sums ? 0 : hw.ramSize + hw.romSize);
	hw.bus.area[ROM_AT >> 24].writes = hw.ramSize;
	const struct ArcArmArea* const is = &hw.bus.area[ROM_AT >> 24];
	if (is->read != was.read || is->size != was.size || is->writes != was.writes) {
		arcArm9Mapped();
	}
}

// (What is written to the RAM from then on isn't deciphered; the one program that has it writes nothing more.)
static void decipher(void) {
	if (!board.deciphers && hw.deciphered) {
		memcpy(hw.plain, hw.deciphered, hw.ramSize);
		arcArm9Mapped();
	} else if (!board.deciphers) {
		igs036Decipher(hw.plain, hw.plain, hw.ramSize, 0, board.key);
		arcArm9Mapped();
	}
	board.deciphers = 1;
	romMap();
}

// --- The processor's bus ---

static void soundTo(int64_t clock) {
	ymz770To(&board.sound, &hw.samples, arcCycles(&board.soundClock, (uint64_t) clock), &voices);
}

static uint32_t* videoAt(uint32_t address) {
	static const struct { uint32_t size; size_t at; } parts[] = {
		{ PGM2_LIST, offsetof(struct Pgm2Video, list) }, { PGM2_BACK, offsetof(struct Pgm2Video, back) }, { PGM2_TEXT, offsetof(struct Pgm2Video, text) },
		{ PGM2_LIST_COLORS, offsetof(struct Pgm2Video, listColors) }, { PGM2_BACK_COLORS, offsetof(struct Pgm2Video, backColors) },
		{ PGM2_TEXT_COLORS, offsetof(struct Pgm2Video, textColors) }, { PGM2_ZOOM, offsetof(struct Pgm2Video, zoom) }, { PGM2_LINES, offsetof(struct Pgm2Video, lines) },
	};
	unsigned const part = address >> 17 & 0x7F;
	uint32_t const at = part == 7 ? address & (PGM2_LINES - 1) : address & 0x1FFFF;
	return part < sizeof(parts) / sizeof(*parts) && at < parts[part].size ? (uint32_t*) (void*) ((uint8_t*) &board.video + parts[part].at) + at / 4 : NULL;
}

enum { SHARED_AT = 0x30100000, REGS_AT = 0x30120000, BLANK_TAKEN = 0x18 / 4, SHARED_BANK = 0x30 / 4 };

static uint32_t videoRead(uint32_t address) {
	const uint32_t* const at = videoAt(address);
	if (address - SHARED_AT < 0x100) {
		const uint8_t* const p = board.reader.shared[board.reader.bank & 1] + (address >> 1 & 0x7E);
		return p[0] | (uint32_t) p[1] << 16;
	}
	return at ? *at : address - REGS_AT < 0x10 ? board.video.regs[(address - REGS_AT) / 4] : 0;
}

static void videoWrite(uint32_t address, uint32_t data, uint32_t mask) {
	uint32_t* at = videoAt(address);
	if (address - SHARED_AT < 0x100) {
		uint8_t* const p = board.reader.shared[board.reader.bank & 1] + (address >> 1 & 0x7E);
		p[0] = mask & 0xFF ? (uint8_t) data : p[0], p[1] = mask & 0xFF0000 ? (uint8_t) (data >> 16) : p[1];
		return;
	}
	unsigned const reg = (address - REGS_AT) / 4;
	at = !at && address - REGS_AT < PGM2_REGS ? &board.video.regs[reg] : at;
	if (!at) {
		return;
	}
	*at = (*at & ~mask) | (data & mask);
	if (address - REGS_AT >= PGM2_REGS) {
		return;
	}
	if (reg == BLANK_TAKEN && mask & 0xFFFF) {
		igs036IrqSet(&board.irqs, SOURCE_BLANK, false);
	} else if (reg == SHARED_BANK && mask >> 16) {
		board.reader.bank = *at >> 16 & 1;
	}
}

enum { OWN_IRQS = 0xFFFFF000, OWN_LINES_UP = 0xFFFFF430, OWN_LINES_DOWN = 0xFFFFF434, OWN_PINS = 0xFFFFF43C, OWN_DECIPHER = 0xFFFFFA08, OWN_CLOCKS_READY = 0xFFFFFA0C,
	OWN_KEY = 0xFFFFFC00, OWN_COUNTER = 0xFFFFFD20, OWN_SECONDS = 0xFFFFFD28, LINE_DATA = 0x100, LINE_CLOCK = 0x200, COUNTER_RESTART = 1 << 18 };

static int64_t timeNow(void) {
	return board.started + (board.clocks + arcArm9Now()) / HERTZ;
}

static uint32_t ownRead(uint32_t address) {
	if (address - OWN_IRQS < IGS036_IRQ_BYTES) {
		uint32_t const data = igs036IrqRead(&board.irqs, address - OWN_IRQS);
		board.arm.irq = igs036IrqWanted(&board.irqs);
		return data;
	}
	if (address >= OWN_KEY && address < OWN_KEY + IGS036_KEYS) {
		const uint8_t* const p = board.key + (address - OWN_KEY);
		return p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
	}
	switch (address) {
	case OWN_PINS: return board.module.out ? LINE_DATA : 0;
	case OWN_CLOCKS_READY: return 0x180;
	default: return 0;
	}
}

static void ownWrite(uint32_t address, uint32_t data, uint32_t mask) {
	if (address - OWN_IRQS < IGS036_IRQ_BYTES) {
		igs036IrqWrite(&board.irqs, address - OWN_IRQS, data, mask);
	} else if (address >= OWN_KEY && address < OWN_KEY + IGS036_KEYS) {
		for (unsigned i = 0; i < 4; i++) {
			uint8_t* const p = board.key + (address - OWN_KEY) + i;
			*p = mask >> 8 * i & 0xFF ? (uint8_t) (data >> 8 * i) : *p;
		}
	} else if (address == OWN_DECIPHER) {
		decipher();
	} else if (address == OWN_COUNTER && data & mask & COUNTER_RESTART) {
		kept.counting = (uint32_t) timeNow();
	} else if ((address == OWN_LINES_UP || address == OWN_LINES_DOWN) && hw.moduleKey) {
		board.lines = address == OWN_LINES_UP ? board.lines | (data & mask) : board.lines & ~(data & mask);
		pgm2ModuleLines(&board.module, hw.moduleKey, board.lines & LINE_DATA, board.lines & LINE_CLOCK);
	}
}

// The ROM's area where it isn't read directly: past its end, or while the module shows its checksum in some of the first words
static uint32_t romRead(uint32_t address) {
	uint32_t const at = address - ROM_AT;
	if (at >= hw.ramSize + hw.romSize) {
		return 0;
	}
	const uint8_t* const p = hw.bus.area[ROM_AT >> 24].read + at;
	return p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
}

static uint32_t readOther(uint32_t address, uint32_t mask) {
	uint32_t data = 0;
	if (address >> 24 == 0x40) {
		if (address == 0x40000000) {
			soundTo(arcArm9Now());
			for (unsigned i = 0; i < 4; i++) {
				data |= mask >> 8 * i & 0xFF ? (uint32_t) ymz770Read(&board.sound, i) << 8 * i : 0;
			}
		}
		return data;
	}
	if (address == OWN_SECONDS) {
		return timeNow() > kept.counting ? (uint32_t) (timeNow() - kept.counting) : 0;
	}
	arcArm9Steady();
	switch (address >> 24) {
	case 0x03:
		return address >= 0x03600000 && address < 0x036C0000 ? board.reader.reg[address >> 17 & 7] : address == 0x03900000 ? *hw.ports[0] : address == 0x03A00000 ? *hw.ports[1] : 0;
	case ROM_AT >> 24:
		data = romRead(address);
		for (unsigned i = 0; board.module.sums && address < ROM_AT + 0x10 && i < 2; i++) {
			unsigned const word = (address & 0xF) / 2 + i;
			if (mask >> 16 * i & 0xFFFF && word >= 1 && word <= 4) {
				data = (data & ~(0xFFFFu << 16 * i)) | (uint32_t) pgm2ModuleSum(&board.module, hw.moduleKey, word) << 16 * i;
			}
		}
		romMap();
		return data;
	case 0x30:
		return videoRead(address);
	case 0xFF:
		return ownRead(address);
	default:
		return 0;
	}
}

static void writeOther(uint32_t address, uint32_t data, uint32_t mask) {
	int64_t const now = arcArm9Now();
	switch (address >> 24) {
	case 0x03:
		if (address >= 0x03600000 && address < 0x036C0000) {
			board.reader.in = hw.hasCards && *hw.cards & 1 ? (1 << PGM2_SLOTS) - 1 : 0;
			if (pgm2ReaderWrite(&board.reader, kept.cards, address >> 17 & 7, data, mask, now, HERTZ)) {
				igs036IrqSet(&board.irqs, SOURCE_READER, false);
			}
			arcArm9Stop();
		}
		break;
	case ROM_AT >> 24:
		for (unsigned i = 0; hw.moduleKey && i < 2; i++) {
			if (mask >> 16 * i & 0xFFFF) {
				pgm2ModuleWrite(&board.module, hw.moduleKey, (uint16_t) (data >> 16 * i));
			}
		}
		romMap();
		break;
	case 0x30:
		videoWrite(address, data, mask);
		break;
	case 0x40:
		soundTo(now);
		for (unsigned i = 0; address == 0x40000000 && i < 4; i++) {
			if (mask >> 8 * i & 0xFF) {
				ymz770Write(&board.sound, &hw.samples, i, (uint8_t) (data >> 8 * i));
			}
		}
		break;
	case 0xFF:
		ownWrite(address, data, mask);
		break;
	default:
		break;
	}
	board.arm.irq = igs036IrqWanted(&board.irqs);
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.soundClock, SOUND_HERTZ, HERTZ);
	arcClockRate(&board.mixClock, SOUND_RATE, HERTZ);
}

static void stateLoaded(void) {
	clocksSet();
	igs036IrqLoaded(&board.irqs);
	pgm2ModuleLoaded(&board.module);
	board.module.open = board.module.open && hw.moduleKey, board.module.sums = board.module.sums && hw.moduleKey;
	board.deciphers = board.deciphers != 0;
	board.frameRest %= hw.machine->parts;
	romMap();
	arcArm9Loaded(&board.arm, &hw.bus);
	ymz770Loaded(&board.sound);
	arcStreamLoaded(&voices);
}

static void unload(void) {
	free(hw.plain);
	memset(&hw, 0, sizeof(hw));
}

static bool isPower(uint32_t size) {
	return size && !(size & (size - 1));
}

static bool load(char* problem, size_t size) {
	struct ArcMemory *const inner = arcMemory("maincpu"), *const rom = arcMemory("mainrom"), *const tiles = arcMemory("tiles"), *const backs = arcMemory("bgtile");
	struct ArcMemory *const masks = arcMemory("sprites_mask"), *const colors = arcMemory("sprites_colour"), *const samples = arcMemory("ymz774");
	const struct ArcMemory *const first = arcMemory("sram"), *const card = arcMemory("default_card"), *const behind = arcMemory("mainram");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(*machines); i++) {
		hw.machine = strcmp(machines[i].name, arcGame.set->machine) ? hw.machine : &machines[i];
	}
	if (!hw.machine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	if (!inner || inner->size < INNER || !rom || rom->size > SPACE || !tiles || !backs || !masks || !colors || !samples || !isPower(masks->size) || !isPower(colors->size)) {
		snprintf(problem, size, "A memory of this set is missing");
		return false;
	}
	hw.romSize = rom->size;
	while (hw.romSize > GRAIN && !memcmp(rom->data + hw.romSize - GRAIN, rom->data + hw.romSize - GRAIN + 1, GRAIN - 1)) {  // (the part of its area that has no ROM)
		hw.romSize -= GRAIN;
	}
	while (!isPower(hw.romSize)) {
		hw.romSize += hw.romSize & (0 - hw.romSize);
	}
	hw.ramSize = hw.machine->ram ? CARTRIDGE_RAM : 0;
	hw.plain = calloc(1, hw.ramSize + hw.romSize);
	if (!hw.plain) {
		snprintf(problem, size, "There isn't enough memory for this board");
		return false;
	}
	hw.rom = rom->data;
	hw.moduleKey = pgm2ModuleKey(arcGame.set->init);
	hw.pictures = (struct Pgm2Rom) { tiles->data, backs->data, masks->data, colors->data, tiles->size, backs->size, masks->size, colors->size, tiles->size > TEXT_ROM };
	if (hw.moduleKey && hw.pictures.plain) {
		hw.plainKey = *hw.moduleKey;
		pgm2ModuleSums(&hw.plainKey, hw.rom, hw.romSize);
		hw.moduleKey = &hw.plainKey;
	}
	hw.deciphered = behind && behind->size == hw.ramSize ? behind->data : NULL;
	pgm2RomDecode(&hw.pictures);
	hw.samples = (struct Ymz770Rom) { samples->data, samples->size, true };
	hw.ports[0] = arcPort("INPUTS0"), hw.ports[1] = arcPort("INPUTS1"), hw.cards = arcPort("CARDS");
	hw.hasCards = card && card->size >= sizeof(kept.cards[0]);
	hw.bus = (struct ArcArmBus) { .readOther = readOther, .writeOther = writeOther };
	arcArmMap(&hw.bus, 0, inner->data, NULL, INNER);
	arcArmMap(&hw.bus, 0x02000000, kept.ram, kept.ram, KEPT_RAM);
	arcArmMap(&hw.bus, RAM_AT, ram, ram, RAM);

	arcOutput.width = hw.machine->wide, arcOutput.height = hw.machine->high;
	arcOutput.frameRate = (double) HERTZ / (hw.machine->whole + (double) hw.machine->rest / hw.machine->parts);
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ram, sizeof(ram), RAM_AT };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { kept.ram, sizeof(kept.ram), 0x02000000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video.list, PGM2_LIST, 0x30000000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.video.back, PGM2_BACK, 0x30020000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.video.text, PGM2_TEXT, 0x30040000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.video.listColors, PGM2_LIST_COLORS, 0x30060000 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.video.backColors, PGM2_BACK_COLORS, 0x30080000 };
	arcWatched[7] = (struct ArcWork) { (uint8_t*) board.video.textColors, PGM2_TEXT_COLORS, 0x300A0000 };
	memset(&kept, 0, sizeof(kept));
	if (first && first->size == KEPT_RAM) {
		memcpy(kept.ram, first->data, KEPT_RAM);
	}
	for (unsigned i = 0; hw.hasCards && i < PGM2_SLOTS; i++) {
		memcpy(&kept.cards[i], card->data, sizeof(kept.cards[i]));
	}
	arcKept = (struct ArcKept) { (uint8_t*) &kept, sizeof(kept) };
	arcStreamPart(&voices);
	arcStatePart(ram, sizeof(ram), NULL);
	if (hw.ramSize) {
		arcStatePart(hw.plain, hw.ramSize, NULL);
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(ram, 0, sizeof(ram));
	memset(hw.plain, 0, hw.ramSize);
	clocksSet();
	igs036IrqPower(&board.irqs);
	pgm2ModulePower(&board.module);
	romMap();
	ymz770Power(&board.sound);
	arcStreamSet(&voices, SOUND_RATE, SOUND_RATE, YMZ770_GAIN);
	board.started = arcTime();
	arcArm9Power(&board.arm, &hw.bus);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void run(int64_t until) {
	while (board.arm.clock < until) {
		int64_t const due = board.reader.due;
		arcArm9Run(&board.arm, &hw.bus, due && due < until ? due : until);
		if (board.reader.due && board.arm.clock >= board.reader.due) {
			board.reader.due = 0;
			igs036IrqSet(&board.irqs, SOURCE_READER, true);
			board.arm.irq = igs036IrqWanted(&board.irqs);
		}
	}
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	board.frameRest += hw.machine->rest;
	int64_t const clocks = hw.machine->whole + board.frameRest / hw.machine->parts;
	board.frameRest %= hw.machine->parts;
	if (!board.clocks && !kept.counting) {  // (a new battery)
		kept.counting = (uint32_t) board.started;
	}
	if (!board.late) {
		pgm2Latch(&board.video);
		igs036IrqSet(&board.irqs, SOURCE_BLANK, true);
		board.arm.irq = igs036IrqWanted(&board.irqs);
	}
	board.late = 0;
	run(clocks);
	soundTo(clocks);
	pgm2Picture(&board.video, &hw.pictures, hw.machine->wide, hw.machine->high, arcPicture);
	arcArm9Frame(&board.arm, clocks);
	board.reader.due = board.reader.due > clocks ? board.reader.due - clocks : 0;
	board.clocks += clocks;
	ymz770Frame(&board.sound, arcClockFrame(&board.soundClock, (uint64_t) clocks));

	unsigned const samples = (unsigned) arcClockFrame(&board.mixClock, (uint64_t) clocks);
	memset(sums, 0, 2 * samples * sizeof(sums[0]));
	arcStreamMix(&voices, sums, samples);
	arcSoundFinish(sums, samples);
}

static void mode(void) {
}

const struct ArcBoard pgm2Board = { "IGS's PGM2", load, unload, power, frame, mode };

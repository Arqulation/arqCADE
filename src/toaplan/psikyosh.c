/* Copyright (c) David Haywood, Paul Priest
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's psikyo/psikyosh.cpp, psikyo4.cpp and their headers (BSD-3-Clause). */

// Psikyo's boards of 1997 to 2002 with an SH-2: PS3, PS5 and PS5v2, whose video chip is a PS6406B (ps6406.h), and PS4 with a PS6807 (ps6807.h) and
// two screens. The rest is the same on all of them: 1 MiB of RAM, a YMF278B for all of the sound, and a 93C56 for what the operator sets.

#include "psikyosh.h"
#include "../cpush2.h"
#include "../eeprom.h"
#include "../ymf278b.h"
#include "ps6406.h"
#include "ps6807.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum {
	CRYSTAL = 57272727, CYCLE = 40,                       // a tick is a twentieth of the crystal's, a cycle of the SH-2 and of the YMF278B two of those
	PERCENT = 100,
	FRAME_60 = 19090909,                                  // (57.272727 MHz / 60 Hz: what all but one were measured to have)
	FRAME_60_PS4 = 19090900,                              // (as MAME has it: from 57.2727 MHz)
	FRAME_240 = 443 * 262 * 8 * 20,
	LINES = 224, LINES_240 = 240,
	PROGRAM = 0x100000, RAM = 0x100000, RAM_AT = 0x06000000,
	VIDEO_SIZE = 0x80000, VIDEO_COLORS = 0x40000, VIDEO_ZOOM = 0x50000, VIDEO_REGS = 0x5FFE0, VIDEO_ROM = 0x60000,
	PS4_COLORS = 0x4000, PS4_REGS = 0x3FE0, PS4_ROM = 0x6000, PS4_SIZE = 0x8000,
	BLANK = 4, OPL = 12,                                  // the interrupts
	DOG_FRAMES = 180,
};
enum Kind { PS3, PS5, PANEL, PS4, PS4_PANEL };                // PANEL: with a mahjong panel
static const struct Machine {
	const char* name;
	enum Kind kind;
	uint32_t frame;
	uint16_t lines;
	uint32_t video, data, ports, opl;                     // where each is
} machines[] = {
	{ "psikyo3v1", PS3, FRAME_60, LINES, 0x03000000, 0x02000000, 0x05800000, 0x05000000 },
	{ "psikyo5", PS5, FRAME_60, LINES, 0x04000000, 0x05000000, 0x03000000, 0x03100000 },
	{ "psikyo5_240", PS5, FRAME_240, LINES_240, 0x04000000, 0x05000000, 0x03000000, 0x03100000 },
	{ "psikyo5_mahjong", PANEL, FRAME_60, LINES, 0x04000000, 0x05000000, 0x03000000, 0x03100000 },
	{ "ps4big", PS4_PANEL, FRAME_60_PS4, LINES, 0x03000000, 0x02000000, 0x05800000, 0x05000000 },
	{ "ps4small", PS4, FRAME_60_PS4, LINES_240, 0x03000000, 0x02000000, 0x05800000, 0x05000000 },
};

static struct {
	const struct Machine* machine;
	const uint32_t *inputs, *jumpers, *more, *system, *controller, *panel, *keys[2][4];
	struct { const uint8_t* data; uint32_t size; } tiles;
	struct Ymf278bRom waves;
} hw;
static struct {
	struct ArcSh2 cpu;
	struct ArcClock clock, chips;                         // the SH-2's, and that of the YMF278B and the EEPROM
	uint16_t ram[RAM / 2];
	uint8_t blank;                                        // the blank's interrupt waits
	uint8_t late;
	uint8_t rows;                                         // of the panels' keys, that are looked at
	uint8_t banks[4];                                     // the YMF278B's memory, by 1 MiB
	uint8_t dog;                                          // frames until the watchdog bites, 0 before it is first kicked
} board;
static struct Ps6406 video;
static struct Ps6807 video4;
static struct Ymf278b opl;
static struct Eeprom66 eeprom;
static struct ArcStream notes;

static inline bool isPs4(void) {
	return hw.machine->kind >= PS4;
}

// --- Interrupts and sound ---

static void irqSet(void) {
	arcSh2Irq(ymf278bIrq(&opl) ? OPL : board.blank ? BLANK : 0);
}

static void chipTo(int64_t now) {
	uint32_t i = notes.count;
	for (ymf278bTo(&opl, &hw.waves, now, &notes, true); i < notes.count; i++) {
		int32_t const left = notes.left[i], right = notes.right[i];
		// PS4: each half for one screen, the chip's left one for the screen on the right. The others have one speaker.
		notes.left[i] = isPs4() ? right : left + right, notes.right[i] = isPs4() ? left : left + right;
	}
}

// The SH-2's option for its clock leaves the chips beside it as they are.
static int64_t chipTime(int64_t now) {
	return arcCycles(&board.chips, arcTicks(&board.clock, now));
}

static void eventSet(void) {
	int64_t const at = ymf278bNext(&opl);
	arcSh2Event(at <= 0 || at == INT64_MAX ? at : arcCycleFrom(&board.clock, (int64_t) arcTicks(&board.chips, at)));
}

static void event(int64_t now) {
	chipTo(chipTime(now));
	irqSet();
	eventSet();
}

static uint32_t oplRead(uint32_t at, uint32_t mask) {
	uint32_t data = 0;
	int64_t const time = arcSh2Now(), now = chipTime(time);
	chipTo(now);
	for (unsigned i = 0, down = 24; i < 4; i++, down -= 8) {
		data |= mask >> down & 0xFF ? (uint32_t) ymf278bRead(&opl, &hw.waves, (at & 4) + i, now) << down : 0;
	}
	event(time);
	return data;
}

static void oplWrite(uint32_t at, uint32_t data, uint32_t mask) {
	int64_t const time = arcSh2Now(), now = chipTime(time);
	chipTo(now);
	for (unsigned i = 0, down = 24; i < 4; i++, down -= 8) {
		if (mask >> down & 0xFF) {
			ymf278bWrite(&opl, &hw.waves, (at & 4) + i, (uint8_t) (data >> down), now);
		}
	}
	event(time);
}

// --- Ports ---

static int32_t microseconds(int64_t cycles) {
	return (int32_t) (cycles * 2000000 / CRYSTAL);
}

static bool eepromBit(void) {
	return eepromOut(&eeprom.chip, microseconds(chipTime(arcSh2Now())));
}

static void eepromWrite(uint8_t data) {
	eepromSet(&eeprom.chip, data & 0x80, data & 0x40, data & 0x20, microseconds(chipTime(arcSh2Now())));
}

// A mahjong panel on a board made for levers and buttons: a circuit between them makes two of these of each key, one for the key's row and one for
// its column. (Of keys that are held together this has the first alone.)
static uint32_t panel(void) {
	enum { K1 = 0x0400, K2 = 0x0040, K3 = 0x0080, K4 = 0x8000, K5 = 0x4000, K6 = 0x0010, K8 = 0x1000, K9 = 0x2000, K10 = 0x0020, K11 = 0x0800 };
	static const uint16_t codes[] = {
		K4 | K3, K4 | K2, K4 | K6, K4 | K10, K5 | K3, K5 | K2, K5 | K6, K5 | K10, K8 | K3, K8 | K2, K8 | K6, K8 | K10, K9 | K3, K9 | K2,  // A to N
		K11 | K3, K9 | K10, K9 | K6, K11 | K2, K11 | K6, K1 | K3,                                                                      // kan, pon, chi, reach, ron, start
	};
	uint32_t const value = *hw.inputs, keys = (*hw.panel & 0x7FFFF) | (value & 0x01000000 ? 0 : 0x80000);
	if (!(*hw.controller & 1)) {
		return value;
	}
	for (unsigned i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
		if (keys >> i & 1) {
			return (value | 0xFFFF0000) & ~((uint32_t) codes[i] << 16);
		}
	}
	return value | 0xFFFF0000;
}

static uint32_t keysOf(unsigned player) {
	uint32_t keys = 0x3F;
	for (unsigned i = 0; i < 4; i++) {
		keys &= board.rows >> i & 1 ? *hw.keys[player][i] : 0x3F;
	}
	return keys | 0xC0;
}

static uint32_t portRead(uint32_t at) {
	if (!isPs4()) {
		return at & 4 ? (*hw.jumpers & ~0x10000000u) | (uint32_t) eepromBit() << 28 : hw.machine->kind == PANEL ? panel() : *hw.inputs;
	} else if (hw.machine->kind == PS4) {
		return at & 4 ? *hw.more : *hw.inputs;
	}
	return keysOf(at >> 2 & 1) << 24 | 0x00FFFF00 | (*hw.system & 0xFF);
}

static void portWrite(uint32_t at, uint32_t data, uint32_t mask) {
	if (!isPs4()) {
		if (at & 4 && mask & 0xFF000000) {
			eepromWrite((uint8_t) (data >> 24));
		}
		return;
	}
	for (unsigned i = 0; i < 4 && at & 8 && mask & 0xFFFF0000; i++) {  // a digit for each quarter of the sound's memory
		unsigned const bank = data >> (16 + 4 * i) & 15;
		if (mask >> (16 + 4 * i) & 15 && bank < hw.waves.size >> 20) {
			board.banks[i] = (uint8_t) bank;
		}
	}
	if (at & 8 && mask & 0xFF00) {
		board.rows = (uint8_t) (data >> 8);
	}
}

// --- The video chips ---

// The tiles as the program sees them for its tests: a part that a register chooses. The two ROMs side by side give the low byte first.
static uint32_t romRead(uint32_t at) {
	const uint8_t* const from = hw.tiles.data + at;
	return at + 4 <= hw.tiles.size ? (uint32_t) from[3] << 24 | (uint32_t) from[2] << 16 | (uint32_t) from[1] << 8 | from[0] : 0;
}

static inline uint32_t wordsRead(const uint16_t* words) {
	return (uint32_t) words[0] << 16 | words[1];
}

static inline void wordsWrite(uint16_t* words, uint32_t data, uint32_t mask) {
	words[0] = (uint16_t) ((words[0] & ~(mask >> 16)) | (data & mask) >> 16);
	words[1] = (uint16_t) ((words[1] & ~mask) | (data & mask));
}

static uint16_t* videoWords(uint32_t at) {
	return at >= VIDEO_COLORS && at < VIDEO_COLORS + sizeof(video.color) ? &video.color[(at - VIDEO_COLORS) / 2] :
		at >= VIDEO_ZOOM && at < VIDEO_ZOOM + sizeof(video.zoom) ? &video.zoom[(at - VIDEO_ZOOM) / 2] :
		at >= VIDEO_REGS && at < VIDEO_REGS + sizeof(video.regs) ? &video.regs[(at - VIDEO_REGS) / 2] : NULL;
}

static uint16_t* video4Words(uint32_t at) {
	return at < sizeof(video4.sprite) ? &video4.sprite[at / 2] : at >= PS4_COLORS && at < PS4_COLORS + sizeof(video4.color) ? &video4.color[(at - PS4_COLORS) / 2] :
		at >= PS4_REGS && at < PS4_REGS + sizeof(video4.regs) ? &video4.regs[(at - PS4_REGS) / 2] : NULL;
}

// The blank's interrupt stays until the program writes here with two bits off
static void blankWrite(uint32_t data) {
	if (!(data & 0x00C00000)) {
		board.blank = 0;
		irqSet();
	}
}

static void dogKick(void) {
	board.dog = DOG_FRAMES;
}

static uint32_t videoRead(uint32_t at) {
	if (at >= VIDEO_ROM) {
		return romRead((video.regs[9] & 0xFFFu) * 0x20000 + (at - VIDEO_ROM));
	} else if (at == VIDEO_REGS - 4 && hw.machine->kind == PS3) {
		dogKick();
	}
	const uint16_t* const words = videoWords(at);
	return words ? wordsRead(words) : 0;
}

static void videoWrite(uint32_t at, uint32_t data, uint32_t mask) {
	uint16_t* const words = videoWords(at);
	if (words) {
		wordsWrite(words, data, mask);
	} else if (at == VIDEO_REGS - 4) {
		blankWrite(data & mask);
	}
}

static uint32_t video4Read(uint32_t at) {
	if (at >= PS4_ROM) {
		return romRead((video4.regs[7] & 0x1FFFu) * 0x2000 + (at - PS4_ROM));
	} else if (at == PS4_REGS) {
		return (*hw.jumpers & ~0x00100000u) | (uint32_t) eepromBit() << 20;
	} else if (at > PS4_REGS && at < PS4_COLORS && at != PS4_REGS + 8 && at != PS4_REGS + 12) {
		return 0;
	}
	const uint16_t* const words = video4Words(at);
	return words ? wordsRead(words) : 0;
}

static void video4Write(uint32_t at, uint32_t data, uint32_t mask) {
	uint16_t* const words = video4Words(at);
	if (at == PS4_REGS) {
		if (mask & 0xFF0000) {
			eepromWrite((uint8_t) (data >> 16));
		}
	} else if (words) {
		wordsWrite(words, data, mask);
	}
	if (at == PS4_REGS + 4) {
		blankWrite(data & mask);
	}
}

// --- The SH-2's bus ---

static uint32_t busRead(uint32_t at, uint32_t mask) {
	const struct Machine* const m = hw.machine;
	uint32_t const inVideo = at - m->video;
	if (inVideo < VIDEO_SIZE) {
		return isPs4() ? inVideo < PS4_SIZE ? video4Read(inVideo) : 0 : videoRead(inVideo);
	} else if (at - m->opl < 8) {
		return oplRead(at, mask);
	} else if (at - m->ports < 8) {
		return portRead(at);
	} else if (m->kind == PS3 && at - (0x04000000 + VIDEO_ROM) < VIDEO_SIZE - VIDEO_ROM) {
		return videoRead(at - 0x04000000);
	}
	return 0;
}

static void busWrite(uint32_t at, uint32_t data, uint32_t mask) {
	const struct Machine* const m = hw.machine;
	uint32_t const inVideo = at - m->video;
	if (inVideo < VIDEO_SIZE) {
		if (!isPs4()) {
			videoWrite(inVideo, data, mask);
		} else if (inVideo < PS4_SIZE) {
			video4Write(inVideo, data, mask);
		}
	} else if (at - m->opl < 8) {
		oplWrite(at, data, mask);
	} else if (at - m->ports < 12) {
		portWrite(at - m->ports, data, mask);
	}
}

static const struct ArcSh2Bus bus = { busRead, busWrite, event, true };

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, arcCpuPercent, CYCLE * PERCENT);
	arcClockRate(&board.chips, 1, CYCLE);
}

static void stateLoaded(void) {
	clocksSet();
	arcSh2Loaded(&board.cpu);
	arcStreamLoaded(&notes);
	ymf278bLoaded(&opl);
	eepromLoaded(&eeprom.chip);
	ps6406Loaded(&video);
	board.dog = board.dog > DOG_FRAMES ? DOG_FRAMES : board.dog;
	irqSet();
}

static void ports(void) {
	static const char* const keys[2][4] = { { "KEY0", "KEY1", "KEY2", "KEY3" }, { "KEY5", "KEY6", "KEY7", "KEY8" } };
	hw.inputs = arcPort(isPs4() ? "P1_P2" : "INPUTS"), hw.more = arcPort("P3_P4"), hw.jumpers = arcPort("JP4"), hw.system = arcPort("SYSTEM");
	hw.controller = arcPort("CONTROLLER"), hw.panel = arcPort("MAHJONG");
	for (unsigned i = 0; i < 8; i++) {
		hw.keys[i / 4][i % 4] = arcPort(keys[i / 4][i % 4]);
	}
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	const struct ArcMemory *const tiles = hw.machine ? arcMemory(isPs4() ? "gfx1" : "gfx") : NULL, *const waves = arcMemory("ymf");
	if (!hw.machine || !program || program->size < PROGRAM || !tiles || tiles->size < 0x100000 || !waves) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	hw.tiles.data = tiles->data, hw.tiles.size = (uint32_t) tiles->size;
	hw.waves = (struct Ymf278bRom) { waves->data, (uint32_t) waves->size, isPs4() ? board.banks : NULL };
	ports();
	arcWordsToHost(program->data, program->size);

	arcSh2Load(&bus);
	arcSh2Map(0, program->data, PROGRAM, ARC_SH2_ROM);
	if (program->size > PROGRAM) {
		uint32_t const more = (uint32_t) program->size - PROGRAM, most = hw.machine->kind == PS3 ? 0x100000 : isPs4() ? 0x200000 : 0x80000;
		arcSh2Map(hw.machine->data, program->data + PROGRAM, more < most ? more : most, ARC_SH2_ROM);
	}
	if (!isPs4()) {
		arcSh2Map(hw.machine->video, video.ram, sizeof(video.ram), ARC_SH2_DATA);
	}
	arcSh2Map(RAM_AT, board.ram, RAM, ARC_SH2_RAM);
	arcSh2Start();

	const struct ArcMemory* const first = arcMemory("eeprom");
	uint8_t* const kept = (uint8_t*) &eeprom + offsetof(struct Eeprom, data);
	memset(kept, 0, EEPROM66_SIZE);
	if (first && first->size >= EEPROM56_SIZE) {
		memcpy(kept, first->data, EEPROM56_SIZE);
	}
	arcKept = (struct ArcKept) { kept, EEPROM56_SIZE };

	arcOutput.width = isPs4() ? 2 * PS6807_WIDTH : PS6406_WIDTH, arcOutput.height = hw.machine->lines;
	arcOutput.screens = isPs4() ? 2 : 1;
	arcOutput.frameRate = CRYSTAL * 20.0 / hw.machine->frame;
	arcOutput.soundRate = CRYSTAL / 2.0 / YMF278B_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;  // (mode() has this for two screens)
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), RAM_AT };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, 0x10000, RAM_AT };
	if (isPs4()) {
		arcWatched[1] = (struct ArcWork) { (uint8_t*) video4.sprite, sizeof(video4.sprite), hw.machine->video };
		arcWatched[2] = (struct ArcWork) { (uint8_t*) video4.color, sizeof(video4.color), hw.machine->video + PS4_COLORS };
		arcWatched[3] = (struct ArcWork) { (uint8_t*) &video4.regs[4], 8, hw.machine->video + PS4_REGS + 8 };
		arcStatePart(&video4, sizeof(video4), NULL);
	} else {
		arcWatched[1] = (struct ArcWork) { (uint8_t*) video.ram, sizeof(video.ram), hw.machine->video };
		arcWatched[2] = (struct ArcWork) { (uint8_t*) video.color, sizeof(video.color), hw.machine->video + VIDEO_COLORS };
		arcWatched[3] = (struct ArcWork) { (uint8_t*) video.zoom, sizeof(video.zoom), hw.machine->video + VIDEO_ZOOM };
		arcWatched[4] = (struct ArcWork) { (uint8_t*) video.regs, sizeof(video.regs), hw.machine->video + VIDEO_REGS };
		arcStatePart(&video, sizeof(video), NULL);
	}
	arcStatePart(&eeprom.chip, offsetof(struct Eeprom, data), NULL);
	arcStatePart(kept, EEPROM56_SIZE, NULL);
	arcStatePart(&opl, sizeof(opl), NULL);
	arcStreamPart(&notes);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

// --- Running ---

static void reset(void) {
	arcSh2Power(&board.cpu);
	board.blank = 0, board.dog = 0;
	irqSet();
	eventSet();
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(&video, 0, sizeof(video));
	memset(&video4, 0, sizeof(video4));
	clocksSet();
	for (uint8_t i = 0; i < 4; i++) {
		board.banks[i] = i;
	}
	eepromPower(&eeprom.chip, EEPROM_56_BYTES);
	ymf278bPower(&opl);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, 1.0);
	reset();
	board.late = arcMameLike;  // (its screens start at a blank that nobody is told of)
}

// Which of two screens are in the picture
static void shown(unsigned* first, unsigned* end) {
	bool const one = arcScreens != ARC_SCREENS_ALL && !arcMameLike;
	*first = one && arcScreens == ARC_SCREENS_SECOND;
	*end = one ? *first + 1 : 2;
}

static void draw(void) {
	if (!isPs4()) {
		struct Ps6406Rom const rom = { hw.tiles.data, hw.tiles.size };
		ps6406Draw(&video, &rom, arcPicture, hw.machine->lines);
		ps6406List(&video);
		return;
	}
	struct Ps6807Rom const rom = { hw.tiles.data, hw.tiles.size };
	unsigned first, end;
	shown(&first, &end);
	unsigned const wide = (end - first) * PS6807_WIDTH;
	arcOutput.width = (int) wide;
	for (unsigned n = first; n < end; n++) {
		ps6807Draw(&video4, &rom, n, arcPicture + (n - first) * PS6807_WIDTH, wide, hw.machine->lines);
	}
}

// From one blank to the next. At a blank the picture is made from what the memories hold, with the sprites that were listed at the blank before.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (board.dog && !--board.dog) {
		reset();
	}
	board.blank = board.late ? board.blank : 1;
	board.late = 0;
	irqSet();
	int64_t const cycles = arcCycles(&board.clock, hw.machine->frame), chips = arcCycles(&board.chips, hw.machine->frame);
	arcSh2Run(&board.cpu, cycles);
	chipTo(chips);
	draw();

	unsigned const n = notes.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	arcClockFrame(&board.clock, hw.machine->frame), arcClockFrame(&board.chips, hw.machine->frame);
	arcSh2Frame(&board.cpu, cycles);
	ymf278bFrame(&opl, chips);
	eepromFrame(&eeprom.chip, microseconds(chips));
}

static void mode(void) {
	arcSh2Mode();
	if (isPs4()) {
		unsigned first, end;
		shown(&first, &end);
		arcOutput.aspect = (end - first) * 4.0 / 3.0;
	}
}

const struct ArcBoard psikyoshBoard = { "Psikyo's boards with an SH-2", load, unload, power, frame, mode };
const struct ArcBoard psikyo4Board = { "Psikyo's boards with an SH-2 and two screens", load, unload, power, frame, mode };

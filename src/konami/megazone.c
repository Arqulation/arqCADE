/* Copyright (c) Chris Hardy, Manuel Abadia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/megazone.cpp and pandoras.cpp (BSD-3-Clause). */

#include "megazone.h"
#include "layers.h"
#include "small.h"

#include <string.h>

// 18.432 MHz for the picture and the processors beside it, dots of 6.144 MHz, and 14.31818 MHz for the sound
enum { MAIN_HERTZ = 1536000, SOUND_HERTZ = 1789773, SPEECH_HERTZ = 7159091, DAC_HERTZ = 3200000 };  // (the last: how finely its changes are taken)
enum { FIRST = 16, BLANK = 240, TURN_Y = 240 };
enum { PSG, DAC };                                    // chips
enum { LATCH, LATCH_2, STATUS, ASKED_A, ASKED_B, SCROLL_X, SCROLL_Y };  // small.registers
enum { LIST_SIZE = 0x100 };                            // of pandoras; megazone has four times as many

static struct {
	struct ArcTiles tiles, sprites;
	uint16_t tilePens[16][16], spritePens[16][16];
	bool behind;                                      // which kind of tiles is being drawn
	uint8_t speech;                                   // which processor the 8039 is
} hw;

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static void watch(unsigned maps, unsigned sprites, unsigned shared, unsigned others) {
	arcWatched[0] = (struct ArcWork) { small.ram + maps, 0x1000, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + sprites, 0x400, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + shared, 0x800, 0 };
	arcWatched[3] = (struct ArcWork) { small.ram + others, 0x800, 0 };
}

static bool colorsLoad(void) {
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!proms || proms->size < 0x220) {
		return false;
	}
	smallColors332(proms->data, 32, 1000);
	smallPens(hw.spritePens, proms->data + 0x20, 16, 16, 0, SMALL_CLEAR_COLOR);
	smallPens(hw.tilePens, proms->data + 0x120, 16, 16, 0x10, SMALL_CLEAR_NONE);
	return smallTiles8(&hw.tiles, "tiles", 0, 0);
}

// The 8039 plays samples through its first port. Its second takes back the interrupt, and says how far it is.
static void speechOut(uint16_t port, uint8_t data) {
	if (port == SMALL_P1) {
		smallSoundWrite(DAC, 0, data);
	} else if (port == SMALL_P2) {
		if (!(data & 0x80)) {
			smallIrq(hw.speech, false);
		}
		small.registers[STATUS] = data >> 4 & 7;
	}
}

static uint8_t speechRead(uint16_t at) {
	(void) at;
	return small.registers[LATCH_2];
}

static void speechLatch(uint8_t data) {
	smallTo(hw.speech);
	small.registers[LATCH_2] = data;
}

static void speechAsk(void) {
	smallTo(hw.speech);
	smallIrq(hw.speech, true);
}

// --- megazone: a KONAMI-1, and a Z80 that reads the controls as well ---

enum { MAIN, SOUND, MEGA_SPEECH };                    // processors
enum { IN0, IN1, IN2, DSW1, DSW2 };                   // ports
enum { TURNS = 5, ASKS = 7 };                         // the switches
enum { NUMBERS = 0x0000, HOW = 0x0800, MAP_2 = 0x0400, LIST = 0x1000, SHARED = 0x1800, MEGA_RAM = 0x2000 };  // small.ram
enum { COLUMNS = 6, WIDTH = 288, MEGA_TURN_X = WIDTH - 16 };

static void turned(void) {
	smallHw.turnX = smallHw.turnY = smallIsOn(TURNS);
}

static uint8_t nothingRead(uint16_t at) {
	(void) at;
	return 0;
}

static void megazoneWrite(uint16_t at, uint8_t data) {
	if (at < 8) {
		smallSwitch(at, data);
		turned();
	} else if (at == 0x0800) {
		smallWatchdog();
	} else if (at == 0x1000) {
		small.registers[SCROLL_X] = data;
	} else if (at == 0x1800) {
		small.registers[SCROLL_Y] = data;
	}
}

static uint8_t megazoneSoundRead(uint16_t at) {
	switch (at) {
	case 0x6000: return smallPort(IN0);
	case 0x6001: return smallPort(IN1);
	case 0x6002: return smallPort(IN2);
	case 0x8000: return smallPort(DSW2);
	case 0x8001: return smallPort(DSW1);
	default: return 0;
	}
}

static void megazoneSoundWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x2000: speechAsk(); break;
	case 0x4000: speechLatch(data); break;
	case 0xC001: smallWatchdog(); break;
	default: break;
	}
}

static uint8_t megazoneSoundIn(uint16_t port) {
	return (port & 0xFF) < 3 ? smallSoundRead(PSG, 1) : 0;
}

static void megazoneSoundOut(uint16_t port, uint8_t data) {
	if ((port & 0xFD) == 0) {
		smallSoundWrite(PSG, port >> 1 & 1, data);
	}
}

static uint8_t megazonePsgIn(unsigned port) {         // the PSG's clock divided by 4,096, and the 8039's status
	if (port) {
		return 0xFF;
	}
	smallTo(hw.speech);
	return (uint8_t) ((smallCycles(SOUND) * 7159 / 12288 / 512 & 15) << 4 | small.registers[STATUS]);
}

static void megazonePsgOut(unsigned port, uint8_t data) {
	for (unsigned i = 0; port && i < 3; i++) {
		smallSoundFilter(PSG, i, data >> 2 * i & 3);
	}
}

static bool megazoneLoad(void) {
	const uint8_t* const rom = smallRom(MAIN, 0x4000, 0xC000);
	const uint8_t* const sound = smallRom(SOUND, 0, 0x2000);
	uint8_t* const ram = small.ram;
	hw.speech = MEGA_SPEECH;
	watch(NUMBERS, LIST, SHARED, MEGA_RAM);
	arcWork = (struct ArcWork) { ram + SHARED, 0x800, 0x3800 };
	smallMap(MAIN, 0x2000, 0x33FF, ram, ram);
	smallMap(MAIN, 0x3800, 0x3FFF, ram + SHARED, ram + SHARED);
	smallMap(MAIN, 0x4000, 0xFFFF, rom, NULL);
	smallMap(SOUND, 0x0000, 0x1FFF, sound, NULL);
	smallMap(SOUND, 0xE000, 0xE7FF, ram + SHARED, ram + SHARED);
	return rom && sound && colorsLoad() && smallTilesFours(&hw.sprites, "sprites", 0, 0, 16, true);
}

static void megazoneLine(unsigned n) {
	if (n == BLANK) {
		if (smallIsOn(ASKS)) {
			smallIrqOnce(MAIN);
		}
		smallIrqOnce(SOUND);
	}
}

static struct ArcCell megazoneCell(unsigned column, unsigned row) {
	const uint8_t* const map = small.ram + row * 32 + column;
	uint8_t const how = map[HOW];
	return (struct ArcCell) { map[NUMBERS] | (how & 0x80u) << 1, hw.tilePens[how & 15], how & 0x40, how & 0x20 };
}

static struct ArcCell megazoneText(unsigned column, unsigned row) {
	return megazoneCell(column + MAP_2, row);
}

static void megazoneShow(struct KonamiPicture* p) {
	const struct SmallLayer map = { &hw.tiles, 32, 32, megazoneCell }, text = { &hw.tiles, 32, 32, megazoneText };
	bool const turn = smallHw.turnX;                  // (of the maps only: the program puts its sprites elsewhere by itself)
	smallLayer(p, NULL, &map, small.registers[SCROLL_X] - 32, small.registers[SCROLL_Y]);
	for (const uint8_t* s = small.ram + LIST + 0x3FC; s >= small.ram + LIST; s -= 4) {
		int const x = turn ? MEGA_TURN_X - (s[3] - 11) : s[3] + 32, y = 255 - ((s[1] + 16) & 0xFF);
		smallSprite(p, &hw.sprites, s[2], hw.spritePens[s[0] & 15], !(s[0] & 0x40) != turn, (s[0] & 0x80) != (turn ? 0x80 : 0), x, turn ? TURN_Y - (y + 2) : y);
	}
	struct KonamiClip clip = konamiClip(p);
	clip.right = 8 * COLUMNS;
	smallLayer(p, &clip, &text, 0, 0);
}

static const struct SmallChip megazoneChips[] = {
	{ .kind = SMALL_S_PSG, .hertz = SOUND_HERTZ, .gain = 0.30, .in = megazonePsgIn, .out = megazonePsgOut, .ohms = 1000.0 * 2400 / 3400,
		.farads = { 10e-9, 220e-9 } },
	{ .kind = SMALL_S_DAC, .hertz = DAC_HERTZ, .gain = 0.25 }, { .kind = SMALL_S_END },
};

// --- pandoras: two 6809Es ---

enum { SECOND = 1, PANDORAS_SOUND, PANDORAS_SPEECH };
enum { SYSTEM, P1, P2, PANDORAS_DSW1, PANDORAS_DSW2, PANDORAS_DSW3 };
enum { ASKS_A, ASKS_B = 6, RUNS_B };
enum { P_LIST = 0x0800, P_HOW = 0x1000, P_NUMBERS = 0x1400, P_SHARED = 0x2000, P_SOUND_RAM = 0x2800, PANDORAS_RAM = 0x2C00, P_TURN_X = 240 };  // small.ram

static void pandorasSwitch(unsigned n, uint8_t data) {
	if (!smallSwitch(n, data)) {
		return;
	}
	bool const on = data & 1;
	if ((n == ASKS_A || n == ASKS_B) && !on) {
		smallIrq(n == ASKS_A ? MAIN : SECOND, false);
	} else if (n == RUNS_B) {
		smallHold(SECOND, !on);
	}
	turned();
}

static void pandorasFast(unsigned cpu, uint8_t data) {  // the FIRQ that one gives the other
	uint8_t* const asked = &small.registers[cpu == MAIN ? ASKED_A : ASKED_B];
	if (data && !*asked) {
		smallFirqOnce(cpu);
	}
	*asked = data;
}

static void pandorasWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x1A00:
		small.registers[SCROLL_Y] = data;
		break;
	case 0x1C00:
		smallTo(PANDORAS_SOUND);
		smallIrqOnce(PANDORAS_SOUND);
		break;
	case 0x1E00:
		smallTo(PANDORAS_SOUND);
		small.registers[LATCH] = data;
		break;
	case 0x2000: pandorasFast(SECOND, data); break;
	case 0x2001: smallWatchdog(); break;
	default:
		if (at >= 0x1800 && at < 0x1808) {
			pandorasSwitch(at & 7, data);
		}
		break;
	}
}

static uint8_t pandorasSecondRead(uint16_t at) {
	switch (at) {
	case 0x1800: return smallPort(PANDORAS_DSW1);
	case 0x1A00: return smallPort(SYSTEM);
	case 0x1A01: return smallPort(P1);
	case 0x1A02: return smallPort(P2);
	case 0x1A03: return smallPort(PANDORAS_DSW3);
	case 0x1C00: return smallPort(PANDORAS_DSW2);
	default: return 0;
	}
}

static void pandorasSecondWrite(uint16_t at, uint8_t data) {
	if (at >= 0x1800 && at < 0x1808) {
		pandorasSwitch(at & 7, data);
	} else if (at == 0x8000) {
		smallWatchdog();
	} else if (at == 0xA000) {
		pandorasFast(MAIN, data);
	}
}

static uint8_t pandorasSoundRead(uint16_t at) {
	return at == 0x4000 ? small.registers[LATCH] : at == 0x6001 ? smallSoundRead(PSG, 1) : 0;
}

static void pandorasSoundWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x6000: smallSoundWrite(PSG, 0, data); break;
	case 0x6002: smallSoundWrite(PSG, 1, data); break;
	case 0x8000: speechAsk(); break;
	case 0xA000: speechLatch(data); break;
	default: break;
	}
}

static uint8_t pandorasPsgIn(unsigned port) {
	if (port) {
		return smallCycles(PANDORAS_SOUND) / 512 & 15;
	}
	smallTo(hw.speech);
	return small.registers[STATUS] >> 1 & 1;
}

static bool pandorasLoad(void) {
	const struct ArcMemory* const sprites = arcMemory("sprites");
	const uint8_t* const low = smallRom(MAIN, 0x4000, 0x2000);
	const uint8_t* const rom = smallRom(MAIN, 0x8000, 0x8000);
	const uint8_t* const second = smallRom(SECOND, 0xE000, 0x2000);
	const uint8_t* const sound = smallRom(PANDORAS_SOUND, 0, 0x2000);
	uint8_t* const ram = small.ram;
	struct ArcLayout square = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 16; i++) {
		square.x[i] = 4 * i, square.y[i] = 64 * i;
	}
	if (!low || !rom || !second || !sound || !sprites || !colorsLoad()) {
		return false;
	}
	square.count = (uint32_t) sprites->size * 8 / square.step;
	hw.speech = PANDORAS_SPEECH;
	watch(P_HOW, P_LIST, P_SHARED, 0);
	arcWork = (struct ArcWork) { ram + P_SHARED, 0x800, 0x6000 };
	smallMap(MAIN, 0x0000, 0x17FF, ram, ram);
	smallMap(MAIN, 0x4000, 0x5FFF, low, NULL);
	smallMap(MAIN, 0x6000, 0x67FF, ram + P_SHARED, ram + P_SHARED);
	smallMap(MAIN, 0x8000, 0xFFFF, rom, NULL);
	smallMap(SECOND, 0x0000, 0x17FF, ram, ram);
	smallMap(SECOND, 0xC000, 0xC7FF, ram + P_SHARED, ram + P_SHARED);
	smallMap(SECOND, 0xE000, 0xFFFF, second, NULL);
	smallMap(PANDORAS_SOUND, 0x0000, 0x1FFF, sound, NULL);
	smallMap(PANDORAS_SOUND, 0x2000, 0x23FF, ram + P_SOUND_RAM, ram + P_SOUND_RAM);
	return arcTilesLoad(&hw.sprites, sprites, &square);
}

static void pandorasLine(unsigned n) {
	if (n == BLANK && smallIsOn(ASKS_A)) {
		smallIrq(MAIN, true);
	}
	if (n == BLANK && smallIsOn(ASKS_B)) {
		smallIrq(SECOND, true);
	}
}

static struct ArcCell pandorasCell(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column;
	uint8_t const how = small.ram[P_HOW + at];
	bool const behind = how & 0x20;
	return (struct ArcCell) { small.ram[P_NUMBERS + at] | (how & 0x10u) << 4, behind == hw.behind ? hw.tilePens[how & 15] : smallNothing,
		how & 0x40, how & 0x80 };
}

static void pandorasShow(struct KonamiPicture* p) {
	const struct SmallLayer map = { &hw.tiles, 32, 32, pandorasCell };
	bool const turn = smallHw.turnX;                  // (of the map only, as on megazone)
	hw.behind = true;
	smallLayer(p, NULL, &map, 0, small.registers[SCROLL_Y]);
	for (const uint8_t* s = small.ram + P_LIST; s < small.ram + P_LIST + LIST_SIZE; s += 4) {
		int const x = s[1], y = 240 - s[0];
		smallSprite(p, &hw.sprites, s[2], hw.spritePens[s[3] & 15], (s[3] & 0x40) != (turn ? 0x40 : 0), (s[3] & 0x80) != (turn ? 0x80 : 0),
			turn ? P_TURN_X - x : x, turn ? TURN_Y - y : y);
	}
	hw.behind = false;
	smallLayer(p, NULL, &map, 0, small.registers[SCROLL_Y]);
}

static const struct SmallChip pandorasChips[] = {
	{ .kind = SMALL_S_PSG, .hertz = SOUND_HERTZ, .gain = 0.40, .in = pandorasPsgIn },
	{ .kind = SMALL_S_DAC, .hertz = DAC_HERTZ, .gain = 0.12 }, { .kind = SMALL_S_END },
};

// --- The machines ---

#define MACHINE .hertz = SMALL_HERTZ_18, .first = FIRST, .seen = BLANK - FIRST, .dogWaits = true, .unload = unload, .reset = turned, .loaded = turned

static const struct SmallMachine machines[] = {
	{ MACHINE, .name = "megazone", .width = WIDTH, .ram = MEGA_RAM, .ports = { "IN0", "IN1", "IN2", "DSW1", "DSW2" }, .chips = megazoneChips,
		.cpus = { { SMALL_KONAMI1, MAIN_HERTZ, "maincpu", nothingRead, megazoneWrite, NULL, NULL, false },
			{ SMALL_Z80, 2 * MAIN_HERTZ, "audiocpu", megazoneSoundRead, megazoneSoundWrite, megazoneSoundIn, megazoneSoundOut, false },
			{ SMALL_8039, SPEECH_HERTZ, "daccpu", speechRead, NULL, NULL, speechOut, false } },
		.load = megazoneLoad, .line = megazoneLine, .show = megazoneShow },
	{ MACHINE, .name = "pandoras", .width = 256, .mameHertz = SMALL_MAME_HERTZ, .mameLines = SMALL_MAME_LINES, .ram = PANDORAS_RAM,
		.ports = { "SYSTEM", "P1", "P2", "DSW1", "DSW2", "DSW3" }, .chips = pandorasChips,
		.cpus = { { SMALL_6809, 2 * MAIN_HERTZ, "maincpu", nothingRead, pandorasWrite, NULL, NULL, false },
			{ SMALL_6809, 2 * MAIN_HERTZ, "sub", pandorasSecondRead, pandorasSecondWrite, NULL, NULL, true },
			{ SMALL_Z80, SOUND_HERTZ, "audiocpu", pandorasSoundRead, pandorasSoundWrite, NULL, NULL, false },
			{ SMALL_8039, SPEECH_HERTZ, "mcu", speechRead, NULL, NULL, speechOut, false } },
		.load = pandorasLoad, .line = pandorasLine, .show = pandorasShow },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard megazoneBoard = { "Konami megazone", load, smallUnload, smallPower, smallFrame, smallMode };

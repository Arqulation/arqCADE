/* Copyright (c) Zsolt Vasvari, Ariane Fugmann
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/vicdual.cpp, sega/vicdual_v.cpp and sega/vicdual-97269pb.cpp (BSD-3-Clause). */

// Sega's and Gremlin's boards of 1977 to 1982: a Z80, an 8080 on the first, and one plane of characters whose patterns are in RAM, with two colors for
// each 32 of them out of a PROM. There are no interrupts: the program looks at the beam, and a coin resets the processor. No decoder stands between it
// and its ports, but gates on the address lines, so that one access can reach several.

#include "vicdual.h"
#include "vicsound.h"
#include "../cpu8080.h"
#include "../tiles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 15468480, CPU_HERTZ = BASE_HERTZ / 8, DOT = 3, DOTS = 0x148, LINES = 0x106, SYNC_END = 0x130,
	TICKS_LINE = DOTS * DOT, TICKS_FRAME = LINES * TICKS_LINE,
	WIDTH = 256, HEIGHT = 224, CELLS = WIDTH / 8, ALL = HEIGHT * CELLS,   // eight dots of a line each
	COIN_TICKS = BASE_HERTZ * 7 / 100, COIN_SHORT = BASE_HERTZ / 100, PLAY_TICKS = BASE_HERTZ * 15 / 100, TIMER_HERTZ = 500,
	CODES = 0x400, RAM = 0x400, PATTERNS = 0x800, MORE = 0x1000, PAGE = 0x100,
	PLAIN = 8, SHADES = 256,                                              // colors: the PROM's, and those of the submarine game's sky and sea
	MEMORY = 3, PORT = 4,                                                 // the Z80's cycles into an access when the board hears of it
	READ_PORTS = 4, ANSWERS = 4, WRITE_BITS = 7,
};

// --- The boards ---

enum Reads { BITS_0_3, BITS_0_2_3, NUMBERS };         // which address lines ask for IN0, IN1 and so on; or the number in the lowest two
enum Writes { NONE, COIN, BANK, BANK_TURNED, CIRCUIT, CIRCUIT_BESIDE, SOUND_1, SOUND_2 };
enum Look { BLACK, SWITCHED, COLORED };               // black and white, or as the cabinet's switch says
enum Flags { INTEL = 1, HIGH = 2, OPEN = 4, BANK_3 = 8 };  // an 8080; the characters from C000 on; RAM at 8000 and nothing at 4000; its bank at reset
enum Guard { UNGUARDED, SHOOTER, BORDER, FAIR, SWORDS, SUBMARINE };  // who answers where there is no memory
struct Machine {
	const char* name;
	uint16_t rom;                                     // so much of the program, again and again up to 7FFF
	uint8_t flags, reads, look, guard, sound;
	uint8_t writes[WRITE_BITS];                       // what each address line of a port that is written sets off
	const char* pack;
};
static const struct Machine machines[] = {
	{ "depthch", 0x4000, INTEL, BITS_0_3, BLACK, UNGUARDED, 0, { COIN, NONE, SOUND_1 }, "depthch" },
	{ "safari", 0x4000, HIGH | OPEN, BITS_0_3, BLACK, UNGUARDED, 0, { COIN }, NULL },
	{ "frogs", 0x4000, 0, BITS_0_3, BLACK, UNGUARDED, 0, { COIN, SOUND_1 }, "frogs" },
	{ "headon", 0x2000, HIGH, BITS_0_3, SWITCHED, UNGUARDED, VIC_CIRCUIT, { COIN, CIRCUIT }, NULL },
	{ "headons", 0x2000, HIGH, BITS_0_3, BLACK, UNGUARDED, VIC_CIRCUIT, { COIN, CIRCUIT }, NULL },
	{ "sspaceat", 0x2000, HIGH, BITS_0_2_3, SWITCHED, UNGUARDED, 0, { COIN }, NULL },
	{ "headon2", 0x2000, HIGH | BANK_3, BITS_0_2_3, COLORED, UNGUARDED, VIC_CIRCUIT, { COIN, CIRCUIT }, NULL },
	{ "headon2bw", 0x2000, HIGH | BANK_3, BITS_0_2_3, BLACK, UNGUARDED, VIC_CIRCUIT, { COIN, CIRCUIT }, NULL },
	{ "digger", 0x2000, HIGH, BITS_0_2_3, COLORED, UNGUARDED, 0, { COIN, NONE, BANK }, NULL },
	{ "invinco", 0x4000, HIGH, BITS_0_2_3, COLORED, UNGUARDED, 0, { COIN, SOUND_1, BANK }, "invinco" },
	{ "nsub", 0x4000, HIGH, BITS_0_3, COLORED, UNGUARDED, 0, { COIN, SOUND_1, BANK }, "nsub" },
	{ "nsubc", 0x4000, HIGH, NUMBERS, COLORED, SUBMARINE, 0, { SOUND_1, BANK, NONE, COIN }, "nsub" },
	{ "invho2", 0x4000, 0, NUMBERS, COLORED, UNGUARDED, VIC_CIRCUIT, { CIRCUIT_BESIDE, SOUND_1, NONE, COIN, NONE, NONE, BANK }, "invinco" },
	{ "invds", 0x4000, 0, NUMBERS, COLORED, UNGUARDED, 0, { SOUND_1, NONE, NONE, COIN, NONE, NONE, BANK }, "invinco" },
	{ "carhntds", 0x8000, 0, NUMBERS, COLORED, UNGUARDED, 0, { NONE, NONE, NONE, COIN, NONE, NONE, BANK }, NULL },
	{ "sspacaho", 0x4000, 0, NUMBERS, COLORED, UNGUARDED, VIC_CIRCUIT, { CIRCUIT_BESIDE, NONE, NONE, COIN, NONE, NONE, BANK }, NULL },
	{ "spacetrk", 0x4000, 0, NUMBERS, COLORED, UNGUARDED, 0, { NONE, NONE, NONE, COIN, NONE, NONE, BANK }, NULL },
	{ "alphaho", 0x4000, 0, NUMBERS, COLORED, UNGUARDED, 0, { NONE, NONE, NONE, COIN, NONE, NONE, BANK }, NULL },
	{ "carnival", 0x4000, 0, NUMBERS, COLORED, UNGUARDED, VIC_MUSIC, { SOUND_1, SOUND_2, NONE, COIN, NONE, NONE, BANK }, "carnival" },
	{ "carnivalb", 0x4000, 0, NUMBERS, COLORED, UNGUARDED, VIC_MUSIC | VIC_PIT, { SOUND_1, SOUND_2, NONE, COIN, NONE, NONE, BANK }, "carnival" },
	{ "carnivalh", 0x4000, 0, BITS_0_3, COLORED, FAIR, 0, { COIN }, NULL },
	{ "tranqgun", 0x4000, 0, NUMBERS, COLORED, SHOOTER, 0, { SOUND_1, BANK, NONE, COIN }, "tranqgun" },
	{ "brdrline", 0x4000, 0, NUMBERS, COLORED, UNGUARDED, 0, { SOUND_1, BANK, NONE, COIN }, "tranqgun" },
	{ "brdrlinet", 0x4000, 0, NUMBERS, COLORED, BORDER, 0, { SOUND_1, BANK, NONE, COIN }, "tranqgun" },
	{ "pulsar", 0x4000, 0, NUMBERS, COLORED, UNGUARDED, 0, { SOUND_1, SOUND_2, NONE, COIN, NONE, NONE, BANK }, "pulsar" },
	{ "heiankyo", 0x4000, 0, NUMBERS, COLORED, UNGUARDED, 0, { NONE, NONE, NONE, COIN }, NULL },
	{ "headonn", 0x4000, 0, NUMBERS, COLORED, UNGUARDED, VIC_CIRCUIT, { CIRCUIT_BESIDE, BANK_TURNED, NONE, COIN }, NULL },
	{ "samurai", 0x4000, 0, NUMBERS, COLORED, SWORDS, 0, { NONE, BANK, NONE, COIN }, NULL },
};

// What a bit of an input port follows, by the name that MAME's list has for it
enum Source { LINE_64, VISIBLE, SHOWN, TIMER, COIN_CLOSED, LIVES, GUARDS };
static const struct { const char* name; enum Source source; } sources[] = {
	{ "get_64v", LINE_64 }, { "vblank_comp_r", VISIBLE }, { "cblank_comp_r", SHOWN }, { "timer_value_r", TIMER }, { "coin_status_r", COIN_CLOSED },
	{ "fake_lives_r<", LIVES }, { "samurai_protection_r<", GUARDS },
};
struct Answer { uint8_t mask, low, source, which; };  // which: a switch's port and bit, or which of the guard's bits

static struct {
	struct ArcZ80 cpu;
	struct Arc8080 intel;
	struct ArcClock clock;
	uint8_t codes[CODES], ram[RAM], patterns[PATTERNS], more[MORE];
	uint32_t second;                    // ticks since the last whole second
	uint32_t coinLeft;                  // when the coin's switch opens again, in ticks from the frame's start; 0 while it is open
	uint32_t playAt;                    // the submarine game's coin board: when it next looks whether plays are waiting
	uint8_t coin, coins, bank, guard;   // the switch as the program sees it; the slots' in the last frame; bits 2 and 3 of bank are the sea's
	uint8_t plays, coinsLeft;           // plays that wait, and coins to the next
	uint8_t spare[6];
} board;
static struct {
	const struct Machine* m;
	const uint8_t *rom, *colors;
	const uint32_t *port[READ_PORTS], *lives[2], *coin, *coinage, *cabinet;
	struct Answer answers[READ_PORTS][ANSWERS];
	bool coinIsNmi, black;
	int16_t sea[SHADES];                // the color behind the characters at each pair of dots, or -1 for theirs
	uint32_t pens[PLAIN + SHADES];
	uint16_t dots[WIDTH * HEIGHT];
	unsigned drawn;                     // of the picture's cells, in this frame
} hw;
static struct ArcZ80Bus bus;
static struct Arc8080Bus intelBus;

// --- Time ---

static uint64_t ticksNow(int64_t into) {
	return arcTicks(&board.clock, hw.m->flags & INTEL ? board.intel.clock : arcZ80Now() - (arcMameLike ? into : 0));
}

struct Beam { unsigned line, dot; };
static struct Beam beam(uint64_t ticks) {
	unsigned const dots = (unsigned) (arcMameLike ? (2 * ticks + DOT) / (2 * DOT) : ticks / DOT);  // (MAME's is half a dot ahead)
	return (struct Beam) { (dots / DOTS + HEIGHT) % LINES, dots % DOTS };
}

static void coinTo(uint64_t ticks) {
	if (board.coinLeft && ticks >= board.coinLeft) {
		board.coin = 0, board.coinLeft = 0;
	}
}

// --- The picture ---

static void drawTo(unsigned until) {
	for (; hw.drawn < until; hw.drawn++) {
		unsigned const column = hw.drawn % CELLS, y = hw.drawn / CELLS;
		uint8_t const code = board.codes[(y >> 3) * CELLS + column], colors = hw.colors[(board.bank & 3) << 3 | code >> 5];
		uint8_t const pattern = board.patterns[code << 3 | (y & 7)];
		unsigned const front = hw.black ? 7 : colors >> 5 & 7, back = hw.black ? 0 : colors >> 1 & 7;
		uint16_t* const to = &hw.dots[y * WIDTH + column * 8];
		unsigned behind = back;
		for (unsigned i = 0; i < 8; i++) {
			if (board.bank & 4) {       // (the daughterboard with the sea is there. MAME has its last color go on to the end of a character)
				int const sea = hw.sea[(board.bank & 8) << 4 | ((column * 8 + i + 5) & 0xFF) >> 1];
				behind = sea >= 0 ? (unsigned) sea : arcMameLike ? behind : back;
			}
			to[i] = (uint16_t) (pattern >> (7 - i) & 1 ? front : behind);
		}
	}
}

// Something that the picture is made of changes: the beam has been where it has been. (MAME draws whole lines, up to the end of the beam's.)
static void drawNow(int64_t into) {
	struct Beam const b = beam(ticksNow(into));
	if (b.line < HEIGHT) {
		unsigned const across = arcMameLike || b.dot >= WIDTH ? CELLS : b.dot / 8 + 1;
		drawTo(b.line * CELLS + across);
	}
}

// --- The coins ---

static void coinIn(uint64_t ticks) {
	if (hw.m->flags & INTEL) {
		arc8080Reset(&board.intel);
	} else {
		arcZ80Reset(&board.cpu);
	}
	board.coinLeft = (uint32_t) ticks + COIN_TICKS;
}

static void playEvent(int64_t now) {
	(void) now;
	uint32_t const at = board.playAt;
	board.playAt += PLAY_TICKS;
	board.cpu.event = arcCycles(&board.clock, board.playAt);
	if (board.plays) {
		board.plays--;
		coinTo(at);
		coinIn(at);
	}
}

static void coinsLook(void) {
	uint8_t const coins = (uint8_t) *hw.coin, pushed = (uint8_t) (coins & ~board.coins);
	board.coins = coins;
	if (hw.coinage) {                   // two slots with a switch board for each one's price, and the service coin
		unsigned const price = *hw.coinage;
		for (unsigned slot = 0; slot < 2; slot++) {
			if (!(pushed >> slot & 1)) {
				continue;
			}
			if (slot && !(price & 0x40)) {
				board.plays = (uint8_t) (board.plays + (price >> 3 & 7));
			} else if (!--board.coinsLeft) {
				board.coinsLeft = price & 7, board.plays++;
			}
		}
		board.plays = (uint8_t) (board.plays + (pushed >> 2 & 1));
	} else if (pushed & 1 && hw.coinIsNmi) {
		board.cpu.nmi = 1, board.coin = 1;
		board.coinLeft = COIN_SHORT;
	} else if (pushed & 1) {
		coinIn(0);
	}
}

// --- The ports ---

static bool answered(const struct Answer* a, uint64_t ticks) {
	struct Beam const b = beam(ticks);
	unsigned const count = (b.line + (b.dot >= SYNC_END)) % LINES;
	switch (a->source) {
	case LINE_64: return count >> 6 & 1;
	case VISIBLE: return count < HEIGHT;
	case SHOWN: return count < HEIGHT && b.dot < WIDTH;
	case TIMER: return (board.second + ticks) * TIMER_HERTZ / BASE_HERTZ & 1;
	case COIN_CLOSED: return board.coin;
	case LIVES: return !(*hw.lives[a->which >> 7] & a->which & 0x7F);
	default: return (board.guard == 0xAB ? 0x02 : board.guard == 0x1D ? 0x0C : 0) >> a->which & 1;
	}
}

static uint8_t input(unsigned n) {
	uint8_t bits = (uint8_t) *hw.port[n];
	uint64_t const ticks = ticksNow(PORT);
	coinTo(ticks);
	for (const struct Answer* a = hw.answers[n]; a < hw.answers[n] + ANSWERS && a->mask; a++) {
		bits = (uint8_t) (answered(a, ticks) != a->low ? bits | a->mask : bits & ~a->mask);
	}
	return bits;
}

static uint8_t in(uint8_t port) {
	if (hw.m->reads == NUMBERS) {
		return input(port & 3);
	}
	uint8_t bits = port & 1 ? input(0) : 0xFF;
	if (hw.m->reads == BITS_0_3) {
		return port & 8 ? bits & input(1) : bits;
	}
	bits = port & 4 ? bits & input(1) : bits;
	return port & 8 ? bits & input(2) : bits;
}

static void bankSet(uint8_t bank) {
	drawNow(PORT);
	board.bank = bank;
}

static void out(uint8_t port, uint8_t data) {
	for (unsigned i = 0; i < WRITE_BITS; i++) {
		if (!(port >> i & 1)) {
			continue;
		}
		switch (hw.m->writes[i]) {
		case COIN:
			coinTo(ticksNow(PORT));
			board.coin = 1;
			break;
		case BANK:
			bankSet(data & (hw.sea[0] || hw.sea[1] ? 15 : 3));
			break;
		case BANK_TURNED:
			bankSet((data & 3) ^ 1);
			break;
		case CIRCUIT: case CIRCUIT_BESIDE:
			vicSoundCircuit(hw.m->writes[i] == CIRCUIT ? vicCircuitAlone : vicCircuitBeside, data, ticksNow(PORT));
			break;
		case SOUND_1: case SOUND_2:
			vicSoundBits(hw.m->writes[i] - SOUND_1, data, ticksNow(PORT));
			break;
		default:
			break;
		}
	}
}

static uint8_t zIn(uint16_t port) { return in((uint8_t) port); }
static void zOut(uint16_t port, uint8_t data) { out((uint8_t) port, data); }

// --- The memory ---

static uint8_t readOther(uint16_t at) {
	switch (hw.m->guard) {
	case SHOOTER:
		return at == 0x7800 ? board.guard : 0;
	case BORDER:
		return at == 0x7800 ? board.guard : hw.rom[at & 0x3FFF];
	case FAIR:
		return board.guard == 0x24 ? 2 : board.guard == 0x66 ? 7 : board.guard == 0x48 ? 3 : 0;
	case SUBMARINE:
		return at == 0x7F00 ? board.guard : hw.rom[at & 0x3FFF];
	default:
		return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	switch (hw.m->guard) {
	case SHOOTER:
		if (at == 0x4000) {
			board.guard = data == 0xD8 ? 2 : data == 0x3A ? 1 : data == 0x6A ? 6 : board.guard;
		}
		break;
	case BORDER:
		if (at == 0xE9A8) {
			board.guard = data == 0xD8 ? 2 : data == 0x3A ? 1 : board.guard;
			return;
		}
		break;
	case FAIR:
		board.guard = at >= 0xE000 && at < 0xF000 ? data : board.guard;
		break;
	case SWORDS:
		board.guard = at < 0x8000 ? data : board.guard;
		break;
	case SUBMARINE:
		if (at == 0xEBE8) {
			board.guard = data == 0x24 ? 2 : data == 0x66 ? 7 : board.guard;
			return;
		}
		break;
	default:
		break;
	}
	if (at < (hw.m->flags & HIGH ? 0xC000 : 0x8000)) {
		return;
	}
	at &= 0xFFF;
	if (at >= CODES && at < CODES + RAM) {
		board.ram[at - CODES] = data;
		return;
	}
	drawNow(MEMORY);
	if (at < CODES) {
		board.codes[at] = data;
	} else {
		board.patterns[at - CODES - RAM] = data;
	}
}

static void map(uint16_t start, uint16_t end, const void* read, void* write) {
	arcZ80Map(&bus, start, end, read, write);
	arc8080Map(&intelBus, start, end, read, write);
}

static void mapAll(void) {
	enum Guard const guard = hw.m->guard;
	bool const high = hw.m->flags & HIGH;
	memset(&bus, 0, sizeof(bus));
	memset(&intelBus, 0, sizeof(intelBus));
	bus.readOther = intelBus.readOther = readOther, bus.writeOther = intelBus.writeOther = writeOther;
	bus.in = zIn, bus.out = zOut, bus.event = playEvent;
	intelBus.in = in, intelBus.out = out;
	unsigned const programEnd = hw.m->flags & OPEN || guard == SHOOTER || guard == FAIR ? 0x4000 : 0x8000;
	for (unsigned at = 0; at < programEnd; at += PAGE) {
		if (!(guard == BORDER && at == 0x7800) && !(guard == SUBMARINE && at == 0x7F00)) {
			map((uint16_t) at, (uint16_t) (at + PAGE - 1), hw.rom + at % hw.m->rom, NULL);
		}
	}
	for (unsigned at = 0x8000; at < 0x10000; at += 0x1000) {
		if (high && at < 0xC000) {
			if (hw.m->flags & OPEN) {
				map((uint16_t) at, (uint16_t) (at + MORE - 1), board.more, board.more);
			}
			continue;
		}
		map((uint16_t) at, (uint16_t) (at + CODES - 1), board.codes, NULL);
		map((uint16_t) (at + CODES), (uint16_t) (at + CODES + RAM - 1), board.ram, guard == FAIR && at == 0xE000 ? NULL : board.ram);
		map((uint16_t) (at + CODES + RAM), (uint16_t) (at + 0xFFF), board.patterns, NULL);
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arc8080Loaded(&board.intel);
	board.clock.rest %= BASE_HERTZ;
	clocksSet();
	board.second %= BASE_HERTZ, board.coin &= 1, board.bank &= hw.sea[0] || hw.sea[1] ? 15 : 3;
	board.coinLeft = board.coinLeft > COIN_TICKS ? 0 : board.coinLeft;
	board.playAt = board.playAt > PLAY_TICKS ? 0 : board.playAt;
	board.cpu.event = hw.coinage ? arcCycles(&board.clock, board.playAt) : INT64_MAX;
	board.intel.event = INT64_MAX;
}

static void unload(void) {
	vicSoundUnload();
	memset(&hw, 0, sizeof(hw));
}

static void colorsLoad(void) {
	for (unsigned i = 0; i < PLAIN; i++) {  // black, green, blue, cyan, red, yellow, magenta, white
		hw.pens[i] = (i & 4 ? 0xFF0000u : 0) | (i & 1 ? 0xFF00u : 0) | (i & 2 ? 0xFFu : 0);
	}
	if (strncmp(hw.m->name, "nsub", 4)) {
		return;
	}
	// The submarine game's daughterboard: from cyan at the horizon to blue, and from blue to black
	uint8_t* const sea = arcChipFile("s97269pb", 0x8E633B5C, SHADES);
	for (unsigned i = 0; i < SHADES; i++) {
		unsigned const kind = sea ? sea[i] >> 4 : 15, level = sea ? sea[i] & 15u : 0;
		hw.sea[i] = (int16_t) (kind == 1 || kind == 4 ? (int) (PLAIN + i) : -1);
		hw.pens[PLAIN + i] = kind == 1 ? (0x80 + level * 8) << 8 | 0xFF : level * 0x11;
	}
	free(sea);
}

static bool answersLoad(char* problem, size_t size) {
	static const char* const tags[READ_PORTS] = { "IN0", "IN1", "IN2", "IN3" };
	for (unsigned n = 0; n < READ_PORTS; n++) {
		struct ArcPortLine lines[ANSWERS];
		unsigned const count = arcPortLines(tags[n], lines, ANSWERS);
		hw.port[n] = arcPort(tags[n]);
		for (unsigned i = 0; i < count; i++) {
			unsigned k = 0;
			while (k < sizeof(sources) / sizeof(sources[0]) && strncmp(lines[i].name, sources[k].name, strlen(sources[k].name))) {
				k++;
			}
			if (k == sizeof(sources) / sizeof(sources[0])) {
				snprintf(problem, size, "arqCADE doesn't know what is on a wire of this set's (%s)", lines[i].name);
				return false;
			}
			unsigned const which = (unsigned) strtoul(lines[i].name + strlen(sources[k].name), NULL, 0);
			hw.answers[n][i] = (struct Answer) { (uint8_t) lines[i].mask, lines[i].low, sources[k].source, (uint8_t) (which >> 8 << 7 | (which & 0x7F)) };
		}
	}
	return true;
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const colors = arcMemory("proms");
	static const uint8_t none[32];
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.m = strcmp(machines[i].name, set->machine) ? hw.m : &machines[i];
	}
	if (!hw.m || !program || program->size < hw.m->rom || (hw.m->look != BLACK && (!colors || colors->size < sizeof(none)))) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	hw.rom = program->data, hw.colors = colors && colors->size >= sizeof(none) ? colors->data : none;
	hw.lives[0] = arcPort("FAKE_LIVES.0"), hw.lives[1] = arcPort("FAKE_LIVES.1");
	hw.coin = arcPort("COIN"), hw.cabinet = arcPort("COLOR_BW");
	hw.coinage = strcmp(set->machine, "nsub") ? NULL : arcPort("COINAGE");
	hw.coinIsNmi = !strcmp(arcGame.wiredAs->name, "headonsa") || !strcmp(arcGame.wiredAs->name, "headon2s");  // (two copies that have the coin on NMI, and look at it only briefly)
	colorsLoad();
	mapAll();
	if (!answersLoad(problem, size) || !vicSoundLoad(hw.m->sound, hw.m->pack, BASE_HERTZ, problem, size)) {
		unload();
		return false;
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, hw.m->flags & HIGH ? 0xC400 : 0x8400 };
	arcWatched[1] = (struct ArcWork) { board.codes, CODES, 0 };
	arcWatched[2] = (struct ArcWork) { board.patterns, PATTERNS, 0 };
	arcWatched[3] = (struct ArcWork) { board.more, MORE, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arc8080Power(&board.intel);
	board.intel.event = INT64_MAX;
	board.bank = hw.m->flags & BANK_3 ? 3 : 0;
	if (hw.coinage) {
		board.cpu.event = 0;
		board.coinsLeft = *hw.coinage & 7;
	}
	vicSoundPower();
}

// From one blank's start to the next
static void frame(void) {
	struct ArcCanvas canvas = { .dots = hw.dots, .width = WIDTH, .height = HEIGHT };
	clocksSet();
	hw.drawn = 0;
	hw.black = hw.m->look == BLACK || (hw.m->look == SWITCHED && *hw.cabinet & 1);
	coinsLook();
	int64_t const until = arcCycles(&board.clock, TICKS_FRAME);
	if (hw.m->flags & INTEL) {
		arc8080Run(&board.intel, &intelBus, until);
	} else {
		arcZ80Run(&board.cpu, &bus, until);
	}
	drawTo(ALL);
	arcCanvasShow(&canvas, 0, 0, hw.pens);
	vicSoundFrame(TICKS_FRAME);

	coinTo(TICKS_FRAME);
	board.coinLeft -= board.coinLeft ? TICKS_FRAME : 0;
	board.playAt = board.playAt > TICKS_FRAME ? board.playAt - TICKS_FRAME : 0;
	board.second = (board.second + TICKS_FRAME) % BASE_HERTZ;
	int64_t const cycles = arcClockFrame(&board.clock, TICKS_FRAME);
	if (hw.m->flags & INTEL) {
		arc8080Frame(&board.intel, cycles);
	} else {
		arcZ80Frame(&board.cpu, cycles);
	}
}

static void mode(void) {
}

const struct ArcBoard vicdualBoard = { "Sega's and Gremlin's character boards", load, unload, power, frame, mode };

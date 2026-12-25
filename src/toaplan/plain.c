/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "plain.h"
#include "blank.h"
#include "dog.h"

#include <string.h>

enum { PAGE = 0x1000, LEVELS = 8 };

static struct Plain with;
static struct {
	struct Arc68k m68;
	struct Arc68020 m20;
	struct ArcZ80 z80;
	struct ArcClock clock;
	struct Dog dog;
	uint8_t asks[LEVELS];
	uint8_t late;
	uint8_t spare[7];
} plain;
static struct Arc68kBus bus;
static struct Arc68020Bus wideBus;
struct ArcZ80Bus plainBus;
static struct BlankPort ports[PLAIN_PORTS];

void plainPut(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

uint64_t plainNow(void) {
	return arcTicks(&plain.clock, with.z80 ? arcZ80Now() : with.m68020 ? arc68020Now() : arc68kNow());
}

bool plainBlank(void) {
	return plainNow() < (arcMameLike && with.guessed ? (uint64_t) with.ticks * with.guessed / 1000000 : (uint64_t) (with.lines - with.height) * with.line);
}

// --- The processor ---

static void askSet(void) {
	int level = LEVELS - 1;
	if (with.z80) {
		plain.z80.irq = plain.asks[PLAIN_INT];
		return;
	}
	while (level && !plain.asks[level]) {
		level--;
	}
	if (with.m68020) {
		plain.m20.irq = level;
	} else {
		arc68kIrq(&plain.m68, level);
	}
}

void plainAsk(unsigned level) {
	if (with.z80 && level == PLAIN_NMI) {
		plain.z80.nmi = 1;
		return;
	}
	plain.asks[level % LEVELS] = 1;
	askSet();
}

void plainServed(unsigned level) {
	plain.asks[level % LEVELS] = 0;
	askSet();
}

static void acknowledge(int level) {
	if (!with.stay) {
		plainServed((unsigned) level);
	}
}

static void taken(void) {
	acknowledge(PLAIN_INT);
}

void plainHeard(void) {
	dogHears(&plain.dog, plainNow(), with.ticks);
}

static void mainTo(uint32_t ticks) {
	int64_t const cycles = arcCycles(&plain.clock, ticks);
	if (with.z80) {
		arcZ80Run(&plain.z80, &plainBus, cycles);
	} else if (with.m68020) {
		arc68020Run(&plain.m20, &wideBus, cycles);
	} else {
		arc68kRun(&plain.m68, &bus, cycles);
	}
	if (with.others) {
		with.others(ticks);
	}
}

static void runTo(uint32_t ticks) {
	for (int64_t at = plain.dog.bites; at <= ticks; at = plain.dog.bites) {
		mainTo((uint32_t) at);
		if (plain.dog.bites == at) {     // the program hasn't been heard on the way
			sideReset((uint64_t) at);
			if (with.z80) {
				arcZ80Reset(&plain.z80);
			} else if (with.m68020) {
				arc68020Reset(&plain.m20, &wideBus);
			} else {
				arc68kReset(&plain.m68, &bus);
			}
			dogPower(&plain.dog, false, with.ticks);
		}
	}
	mainTo(ticks);
}

static uint16_t* ramAt(uint32_t address) {
	for (unsigned i = 0; i < PLAIN_RAMS && with.ram[i].size; i++) {
		if (address - with.ram[i].at < with.ram[i].size) {
			return with.ram[i].words + (address - with.ram[i].at) / 2;
		}
	}
	return NULL;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	const uint16_t* const word = ramAt(address);
	if (word) {
		return *word;
	}
	for (unsigned i = 0; i < PLAIN_PORTS && with.ports[i].tag; i++) {
		if (address == with.ports[i].at) {
			return (uint16_t) (ports[i].mask ? blankRead(&ports[i], plainBlank()) : *ports[i].value);
		}
	}
	return with.read ? with.read(address, mask) : 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	uint16_t* const word = ramAt(address);
	if (word) {
		plainPut(word, data, mask);
	} else if (with.write) {
		with.write(address, data, mask);
	}
}

// The 68EC020 has 32 bits at once: the board gives and takes them as two words
static uint32_t readWide(uint32_t address, uint32_t mask) {
	uint32_t const upper = mask >> 16 ? readOther(address, (uint16_t) (mask >> 16)) : 0;
	return upper << 16 | (mask & 0xFFFF ? readOther(address + 2, (uint16_t) mask) : 0);
}

static void writeWide(uint32_t address, uint32_t data, uint32_t mask) {
	if (mask >> 16) {
		writeOther(address, (uint16_t) (data >> 16), (uint16_t) (mask >> 16));
	}
	if (mask & 0xFFFF) {
		writeOther(address + 2, (uint16_t) data, (uint16_t) mask);
	}
}

static uint8_t nothing(uint16_t address) {
	(void) address;
	return 0;
}

static void nowhere(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

// --- All of it ---

static void clocksSet(void) {
	plain.clock.hertz = (uint64_t) with.hertz * arcCpuPercent / 100, plain.clock.base = with.ticks;
}

bool plainRaw(struct ArcTiles* t, const char* tag, unsigned side) {
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from || from->size < side * side) {
		return false;
	}
	*t = (struct ArcTiles) { from->data, (uint32_t) (from->size / (side * side)), (uint8_t) side, (uint8_t) side };
	return true;
}

bool plainPlanes(struct ArcTiles* t, const char* tag, unsigned side, unsigned planes, bool lastHighest, uint32_t bytes) {
	const struct ArcMemory* const from = arcMemory(tag);
	uint32_t const plane = from ? (uint32_t) (from->size / planes * 8) : 0, step = bytes ? bytes * 8 : side * side;
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = (uint8_t) planes, .count = plane / step, .step = step };
	for (unsigned i = 0; i < planes; i++) {
		l.plane[i] = (lastHighest ? planes - 1 - i : i) * plane;
	}
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = i / 8 * 128 + i % 8, l.y[i] = i / 16 * 512 + i % 16 * 8;
	}
	return from && arcTilesLoad(t, from, &l);
}

void plainColors(uint32_t* to, const uint16_t* from, unsigned count, enum PlainColors order) {
	for (unsigned i = 0; i < count; i++) {
		unsigned const w = from[i], x = order == PLAIN_XRGB || order == PLAIN_XBGR ? w : w >> 1;
		uint32_t red = x >> 10 & 31, green = x >> 5 & 31, blue = x & 31;
		if (order == PLAIN_XBGR) {
			red = w & 31, blue = w >> 10 & 31;
		} else if (order == PLAIN_RGBRGBX) {
			red = (w >> 11 & 30) | (w >> 3 & 1), green = (w >> 7 & 30) | (w >> 2 & 1), blue = (w >> 3 & 30) | (w >> 1 & 1);
		}
		to[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
}

static uint32_t after(const struct PlainAsk* a) {
	return (uint32_t) (a->line + with.lines - with.bottom) % with.lines;
}

bool plainLoad(const struct Plain* p) {
	struct ArcMemory* const rom = arcMemory("maincpu");
	with = *p;
	with.side.ticks = with.ticks;
	if (!rom || rom->size < with.rom || !sideLoad(&with.side)) {
		return false;
	}
	memset(&bus, 0, sizeof(bus));
	memset(&plainBus, 0, sizeof(plainBus));
	memset(&wideBus, 0, sizeof(wideBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	wideBus.readOther = readWide, wideBus.writeOther = writeWide, wideBus.acknowledge = acknowledge;
	plainBus.readOther = nothing, plainBus.writeOther = nowhere, plainBus.acknowledge = taken;
	if (!with.z80) {
		arcWordsToHost(rom->data, rom->size);
		arc68kMap(&bus, 0, with.rom - 1, rom->data, NULL);
		arc68020Map(&wideBus, 0, with.rom - 1, rom->data, NULL);
	}
	for (unsigned i = 0; i < PLAIN_RAMS && with.ram[i].size; i++) {
		const struct PlainRam* const r = &with.ram[i];
		if (!(r->at % PAGE) && r->size >= PAGE) {      // (the rest of the others, and of a last page, is reached the slow way)
			arc68kMap(&bus, r->at, r->at + r->size / PAGE * PAGE - 1, r->words, r->words);
			arc68020Map(&wideBus, r->at, r->at + r->size / PAGE * PAGE - 1, r->words, r->words);
		}
	}
	for (unsigned i = 0; i < PLAIN_PORTS && with.ports[i].tag; i++) {
		ports[i] = blankPort(with.ports[i].tag);
	}
	for (unsigned i = 1; i < PLAIN_ASKS && with.asks[i].level; i++) {  // in the order that they come in after the blank
		for (unsigned k = i; k && after(&with.asks[k]) < after(&with.asks[k - 1]); k--) {
			struct PlainAsk const first = with.asks[k];
			with.asks[k] = with.asks[k - 1], with.asks[k - 1] = first;
		}
	}
	arcOutput.width = with.width, arcOutput.height = with.height;
	arcOutput.frameRate = (double) with.ticks / with.line / with.lines;
	arcOutput.aspect = 4.0 / 3.0;
	arcStatePart(&plain, sizeof(plain), NULL);
	return true;
}

void plainPower(void) {
	memset(&plain, 0, sizeof(plain));
	clocksSet();
	dogPower(&plain.dog, false, with.ticks);
	sidePower();
	if (with.z80) {
		arcZ80Power(&plain.z80);
	} else if (with.m68020) {
		arc68020Power(&plain.m20, &wideBus);
	} else {
		arc68kPower(&plain.m68, &bus);
	}
	plain.late = arcMameLike;  // (its screens start at a blank that nobody is told of)
}

void plainLoaded(void) {
	if (with.z80) {
		arcZ80Loaded(&plain.z80);
	} else if (with.m68020) {
		arc68020Loaded(&plain.m20);
	} else {
		arc68kLoaded(&plain.m68);
	}
	plain.clock.rest %= with.ticks;
	clocksSet();
	dogLoaded(&plain.dog, with.ticks);
	sideLoaded();
}

// From one blank's start to the next
void plainFrame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	uint32_t const end = with.lines * with.line;
	clocksSet();
	if (with.blank && !plain.late) {
		with.blank();
	}
	for (unsigned i = 0; i < PLAIN_ASKS && with.asks[i].level; i++) {
		uint32_t const at = after(&with.asks[i]);
		runTo(at * with.line);
		if ((at || !plain.late) && (!with.wants || with.wants(with.asks[i].level))) {
			plainAsk(with.asks[i].level);
		}
	}
	plain.late = 0;
	runTo(end);
	unsigned const n = sideFrame(end, sums);
	if (with.mix) {
		with.mix(end, sums, n);
	}
	with.draw();
	arcSoundFinish(sums, n);
	int64_t const cycles = arcClockFrame(&plain.clock, end);
	dogFrame(&plain.dog, end);
	if (with.z80) {
		arcZ80Frame(&plain.z80, cycles);
	} else if (with.m68020) {
		arc68020Frame(&plain.m20, cycles);
	} else {
		arc68kFrame(&plain.m68, cycles);
	}
}

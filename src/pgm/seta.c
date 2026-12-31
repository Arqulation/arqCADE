/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/seta.cpp (BSD-3-Clause). */

#include "seta.h"
#include "adc0834.h"
#include "ds2430a.h"
#include "setamachines.h"
#include "setarace.h"
#include "setaroulette.h"
#include "setasound.h"
#include "setavideo.h"
#include "../pit8253.h"
#include "../upd4701.h"

#include <stdio.h>
#include <string.h>

#define NEVER INT64_MAX

enum {
	RATE_PARTS = 10000, SOUND_RATE = 48000, TIMER_HERTZ = 1000000,
	PAGE_BITS = 12, PAGE = 1 << PAGE_BITS, PAGES = 0x1000, WORK_PAGES = 16, MEMORY_PAGES = 128, SLOTS = 64, SLOT_AREAS = 8,
	LINE_FIRST = 240, LINE_SECOND = 112,          // of the picture, at which some boards interrupt the 68000
	TIMER_LEVEL = 4, OPL_LEVEL = 2,
	ROM_PART = 0x80000, WATCHED_COLORS = 0xC00,
	DOG_MILLIS = 3000, RACE_DOG_MILLIS = 2000,    // (the first is MAME's guess; jockeyc's own test wants less than 2.5 s)
	PRIZE_SECONDS = 3,
	PAIRS = 0x100, SIXES = 0x81, WORDS = 16, LAST_WORD = 15,
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, timerClock;
	struct SetaVideo video;
	struct Pit8253 timer;
	struct SetaRace race;
	struct SetaRoulette roulette;
	struct Ds2430a chip;
	struct Upd4701 dials[2];
	struct Adc0834 gun;
	int64_t timerAt;                    // clocks that the uPD71054 has run since the frame's start
	int64_t dog;                        // when the watchdog resets the board, or NEVER
	int64_t prize;                      // when keroppi's prize is out, or NEVER
	uint64_t passed;                    // ticks since power on, for the clock chip
	uint16_t pairs[2][PAIRS];           // pairlove's memory, and what was in it before
	uint16_t sixes[SIXES];              // inttoote's
	uint16_t logic;                     // what thunderl's chip has made of the last address
	uint16_t flag;                      // the register beside the sprites
	uint8_t asked;                      // the interrupts, a bit a level
	uint8_t word;                       // how many of keroppi's words are read
	uint8_t prizeOut;                   // its switch waits to be read
	uint8_t bites;                      // the watchdog has run out
	uint8_t replan;                     // the 68000 was stopped to look at what is next
	uint8_t late;
	uint8_t spare[2];
} board;
static uint16_t memory[MEMORY_PAGES][PAGE / 2];  // whatever RAM a board has; the first pages are the program's own
struct Slot {
	uint8_t count;
	struct SetaArea area[SLOT_AREAS];
};
static struct {
	const struct SetaMachine* is;
	uint64_t base;                      // ticks a second
	struct SetaWiring video;
	const uint16_t *palette, *palette2;
	unsigned colors;
	unsigned pages;                     // of the memory that the board has
	unsigned blank;                     // the line of the picture at which its blank starts
	uint32_t work;                      // where the program's own memory is
	uint8_t lasting;                    // the interrupts that the program has to end, a bit a level
	bool timer, oneLine, dials, guns, race, opl, table;
	uint32_t chipBit;                   // of the coins' port on crazyfgt
	const uint32_t *port[SETA_PORTS_ALL], *switches, *dial[2][2], *aims[4];
	uint8_t slotOf[PAGES];
	struct Slot slots[SLOTS];
} hw;
static uint32_t colors[SETA_COLORS];
static uint16_t registers[2][3];        // the layers' as the last picture had them, to be watched
static struct Arc68kBus bus;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static int64_t nanos(uint64_t ticks) {
	return (int64_t) (ticks * 1000000000 / hw.base);
}

// --- Interrupts ---

static void asks(void) {
	unsigned bits = board.asked | (hw.opl && setaOplIrq(arcTicks(&board.clock, board.cpu.clock)) ? 1u << OPL_LEVEL : 0);
	int level = 0;
	while (bits >>= 1) {
		level++;
	}
	arc68kIrq(&board.cpu, level);
}

static void acknowledge(int level) {
	if (!(hw.lasting >> level & 1)) {
		board.asked &= (uint8_t) ~(1u << level);
		asks();
	}
}

static void isOver(unsigned level) {
	board.asked &= (uint8_t) ~(1u << level);
	asks();
}

// The uPD71054's first counter interrupts whenever its output rises
static void timerTo(uint64_t ticks) {
	int64_t left = arcCycles(&board.timerClock, ticks) - board.timerAt;
	board.timerAt += left > 0 ? left : 0;
	while (left > 0) {
		uint32_t const next = pit8253Next(&board.timer, 0);
		int64_t const some = next < left ? next : left;
		bool const was = board.timer.counter[0].out;
		pit8253Run(&board.timer, 0, some);
		left -= some;
		board.asked |= !was && board.timer.counter[0].out ? 1u << TIMER_LEVEL : 0;
	}
}

static uint64_t timerNext(void) {
	uint32_t const next = hw.timer ? pit8253Next(&board.timer, 0) : UINT32_MAX;
	return next == UINT32_MAX ? UINT64_MAX : arcTicks(&board.timerClock, board.timerAt + next);
}

// What comes next may be another thing now
static void replan(void) {
	board.replan = 1;
	arc68kStop();
}

// --- Single boards' own parts ---

static void dogKicked(uint64_t ticks) {
	board.dog = (int64_t) (ticks + hw.base * (hw.race ? RACE_DOG_MILLIS : DOG_MILLIS) / 1000);
}

// thunderl: a programmed logic chip makes eight bits out of the address that was written to last
static uint16_t logicOf(uint32_t at) {
	unsigned const a2 = at >> 2 & 1, a3 = at >> 3 & 1, a6 = at >> 6 & 1, a8 = at >> 8 & 1;
	unsigned const a11 = at >> 11 & 1, a13 = at >> 13 & 1, a15 = at >> 15 & 1, a16 = at >> 16 & 1;
	unsigned const low = a2 | !a6, lower = low | !a8, high = a6 & a13, higher = high | !a16;
	return (uint16_t) (a2 | (a2 & !a3) << 1 | low << 2 | lower << 3 | (a3 & !a11 & a15) << 4 | high << 5 | higher << 6 | (higher & lower) << 7);
}

// keroppi: a chip that gives these words one after the other; and coins that push out a prize, which takes some time
static uint16_t wordRead(void) {
	static const uint16_t words[WORDS] = { 0, 0, 0, 0, 0x2000, 0x2000, 0x2000, 0x2000, 0x2000, 0x2000, 0x400, 0x400, 0x400, 0, 0, 0 };
	uint16_t const word = words[board.word];
	board.word += board.word < LAST_WORD;
	return word;
}

static uint16_t prizeCoins(void) {
	uint16_t coins = (uint16_t) *hw.port[SETA_COINS];
	if (board.prizeOut) {
		coins &= (uint16_t) ~2u;
		board.prizeOut = 0;
		board.prize = NEVER;
	}
	return coins;
}

static void gunWrite(uint16_t data) {
	uint8_t aims[4];
	for (unsigned i = 0; i < 4; i++) {
		aims[i] = (uint8_t) *hw.aims[i];
	}
	adc0834Set(&board.gun, data & 4, data & 2, data & 1, aims);  // (bits 3 and 4 kick the guns)
}

// --- The 68000's bus, where it isn't memory ---

static uint16_t portRead(unsigned n) {
	uint16_t data = n < SETA_PORTS_ALL ? (uint16_t) *hw.port[n] : 0xFFFF;
	if (n == SETA_FIGHT_COINS) {
		data = (uint16_t) ((data & ~hw.chipBit) | (ds2430aRead(&board.chip, nanos(now())) ? hw.chipBit : 0));
	}
	return n == SETA_RACE_COINS ? setaRaceCoins(&board.race, data, now()) : data;
}

static uint16_t partRead(const struct SetaArea* a, unsigned word) {
	switch (a->kind) {
	case SETA_PORTS: return portRead(a->n + word);
	case SETA_SWITCHES: return word ? *hw.switches & 0xFF : *hw.switches >> 8 & 0xFF;
	case SETA_DIALS: return upd4701Read(&board.dials[word >> 2 & 1], word & 3, 0);
	case SETA_ONES: return 0xFFFF;
	case SETA_WORDS: return wordRead();
	case SETA_WORDS_START:
		board.word = 0;
		return 0;
	case SETA_PRIZE_COINS: return prizeCoins();
	case SETA_LOGIC: return board.logic;
	case SETA_GUN: return board.gun.out;
	case SETA_RACE_SWITCHES: return setaRaceSwitches(word);
	case SETA_CLOCK: return setaRaceClock(word, arcTime() + (int64_t) ((board.passed + now()) / hw.base));
	case SETA_FLAG: return board.flag;
	case SETA_CONTROL: return word < 3 ? board.video.layer[a->n].control[word] : 0;
	case SETA_LINES: return board.video.sprites.lines[word % X1001_LINES];
	case SETA_PLACE: return board.video.sprites.control[word & 3];
	case SETA_SOUND: return setaSoundRead(word, now());
	case SETA_TIMER:
		timerTo(now());
		return pit8253Read(&board.timer, word & 3);
	case SETA_DOG:
		dogKicked(now());
		return 0xFFFF;
	case SETA_ACK_BOTH:
		isOver(a->n);
		return 0;
	case SETA_PAIRS: {
		uint16_t const data = board.pairs[0][word % PAIRS];
		board.pairs[0][word % PAIRS] = board.pairs[1][word % PAIRS];
		return data;
	}
	case SETA_KEYS: return setaRaceKeys(&board.race);
	case SETA_SIX: return board.sixes[word % SIXES] & 0x3F;
	case SETA_OKI: return setaOkiRead(now());
	case SETA_TABLE: return setaRouletteRead(&board.roulette, word, (int64_t) now());
	case SETA_CODE_BYTES: {
		uint16_t const code = board.video.sprites.codes[word / 2 % X1001_CODES];
		return (uint16_t) (word & 1 ? code << 8 : code & 0xFF00);
	}
	default: return 0;
	}
}

static void timerWrite(unsigned address, uint8_t data) {
	timerTo(now());
	bool const was = board.timer.counter[0].out;
	pit8253Write(&board.timer, address, data);
	board.asked |= !was && board.timer.counter[0].out ? 1u << TIMER_LEVEL : 0;
	asks();
	replan();
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// Registers of eight bits: `low` is the bus's lower half, which most of them are on
static void registerWrite(const struct SetaArea* a, unsigned word, uint16_t data) {
	uint8_t const low = (uint8_t) data;
	switch (a->kind) {
	case SETA_LINES: board.video.sprites.lines[word % X1001_LINES] = low; break;
	case SETA_PLACE: board.video.sprites.control[word & 3] = low; break;
	case SETA_TIMER: timerWrite(word & 3, low); break;
	case SETA_OKI: setaOkiWrite(low, now()); break;
	case SETA_OPL:
		setaOplWrite(word & 1, low, now());
		asks();
		replan();
		break;
	case SETA_ACK_ZERO:
		if (!(low & 1)) {
			isOver(a->n);
		}
		break;
	case SETA_LOCKS: arcCoinLocks(3, ~low >> 2 & 3u); break;
	case SETA_ORDER:
		board.video.order = low & 7;
		setaSoundBank(low >> 3 & 7, now());
		break;
	case SETA_LATCH:
		setaSoundRun(now());
		setaLatchWrite(low, now());
		break;
	case SETA_VOICES: setaVoicesBank((low >> 3 & 1) << 1 | (low >> 2 & 1), now()); break;
	case SETA_ONE_LINE: ds2430aSet(&board.chip, !(low & 0x20), nanos(now())); break;
	default: break;
	}
}

static void partWrite(const struct SetaArea* a, unsigned word, uint16_t data, uint16_t mask) {
	switch (a->kind) {
	case SETA_CONTROL:
		if (word < 3) {
			x1012Write(&board.video.layer[a->n], word, data, mask);
		}
		break;
	case SETA_SOUND: setaSoundWrite(word, data, mask, now()); break;
	case SETA_DOG: dogKicked(now()); break;
	case SETA_ACK: case SETA_ACK_BOTH: isOver(a->n); break;
	case SETA_PAIRS:
		board.pairs[1][word % PAIRS] = board.pairs[0][word % PAIRS];
		board.pairs[0][word % PAIRS] = data;
		break;
	case SETA_KEYS: case SETA_RACE_OUT: setaRaceWrite(&board.race, a->kind == SETA_RACE_OUT, data, mask, now()); break;
	case SETA_TABLE: setaRouletteWrite(&board.roulette, word, data, mask, (int64_t) now()); break;
	case SETA_CODE_BYTES: {
		uint16_t* const code = &board.video.sprites.codes[word / 2 % X1001_CODES];
		put(code, word & 1 ? data >> 8 : data, word & 1 ? mask >> 8 : mask & 0xFF00);
		break;
	}
	case SETA_LINE_BYTES:
		if (mask & 0xFF00 && !(word & 1)) {
			board.video.sprites.lines[word / 2 % X1001_LINES] = (uint8_t) (data >> 8);
		}
		break;
	case SETA_PLACE_BYTES:
		if (mask & 0xFF00 && !(word & 1) && word / 2 < 4) {
			board.video.sprites.control[word / 2] = (uint8_t) (data >> 8);
		}
		break;
	case SETA_SIX: put(&board.sixes[word % SIXES], data, mask); break;
	case SETA_FLAG:
		put(&board.flag, data, mask);
		board.video.sprites.opaque = hw.oneLine || !arcMameLike ? board.flag >> 8 : 0;  // (MAME has it on crazyfgt only)
		break;
	case SETA_LOGIC_SET: board.logic = logicOf(word * 2); break;
	case SETA_PRIZE:
		if (data & 0x10 && board.prize == NEVER && !board.prizeOut) {
			board.prize = (int64_t) (now() + hw.base * PRIZE_SECONDS);
		}
		break;
	case SETA_GUN_SET: gunWrite(data); break;
	case SETA_LATCH_HIGH:
		if (mask & 0xFF00) {
			setaSoundRun(now());
			setaLatchWrite((uint8_t) (data >> 8), now());
		}
		break;
	case SETA_PLACE_HIGH:
		if (mask & 0xFF00) {
			board.video.sprites.control[0] = (uint8_t) (data >> 8);
		}
		break;
	default:
		if (mask & 0xFF) {
			registerWrite(a, word, data);
		}
		break;
	}
}

static const struct SetaArea* areaAt(uint32_t at, unsigned first, unsigned last) {
	const struct Slot* const s = &hw.slots[hw.slotOf[at >> PAGE_BITS & (PAGES - 1)]];
	for (unsigned i = s->count; i--;) {
		const struct SetaArea* const a = &s->area[i];
		if ((at | 1) >= a->at && (at & ~1u) <= a->end && a->kind >= first && a->kind < last) {
			return a;
		}
	}
	return NULL;
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	const struct SetaArea* const a = areaAt(at, SETA_READ, SETA_WRITTEN);
	(void) mask;
	return a ? partRead(a, ((at | 1) - a->at) >> 1) : 0;
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	const struct SetaArea* const a = areaAt(at, SETA_CONTROL, SETA_KINDS);
	if (a) {
		partWrite(a, ((at | 1) - a->at) >> 1, data, mask);
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) hw.is->hertz * arcCpuPercent / 100, hw.base);
	arcClockRate(&board.timerClock, TIMER_HERTZ, hw.base);
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	pit8253Loaded(&board.timer);
	setaRaceLoaded(&board.race);
	setaRouletteLoaded(&board.roulette);
	ds2430aLoaded(&board.chip);
	board.timerAt = board.timerAt < -1000 || board.timerAt > 1000 ? 0 : board.timerAt;
	board.dog = board.dog < 0 ? 0 : board.dog, board.prize = board.prize < 0 ? 0 : board.prize;
	board.word &= LAST_WORD, board.prizeOut &= 1, board.bites &= 1, board.replan = 0, board.late &= 1;
	board.video.order &= 7;
}

static void unload(void) {
	setaVideoFree(&hw.video);
	memset(&hw, 0, sizeof(hw));
}

// Whether a later one of the machine's lists has the same part in another place
static bool isMoved(unsigned list, const struct SetaArea* a) {
	for (unsigned i = list + 1; a->kind > SETA_KEPT && i < SETA_MAPS && hw.is->maps[i]; i++) {
		for (const struct SetaArea* b = hw.is->maps[i]; b->kind; b++) {
			if (b->kind == a->kind && b->n == a->n) {
				return true;
			}
		}
	}
	return false;
}

static bool memoryMap(const struct SetaArea* a, uint8_t* pageOf) {
	uint32_t const first = a->at >> PAGE_BITS, last = a->end >> PAGE_BITS;
	for (uint32_t p = first; p <= last; p++) {
		uint32_t const at = p << PAGE_BITS;
		if (a->kind == SETA_WORK) {
			hw.work = a->at;
			pageOf[p] = (uint8_t) (1 + (p - first) % WORK_PAGES);
		} else if (!pageOf[p]) {
			if (hw.pages == MEMORY_PAGES) {
				return false;
			}
			pageOf[p] = (uint8_t) ++hw.pages;
		}
		arc68kMap(&bus, at, at + PAGE - 1, memory[pageOf[p] - 1], memory[pageOf[p] - 1]);
	}
	uint16_t* const words = memory[pageOf[first] - 1] + (a->at & (PAGE - 1)) / 2;
	unsigned const n = (a->end + 1 - a->at) / 2;
	if (a->kind == SETA_PALETTE) {
		hw.palette = words;
		hw.colors = n < SETA_COLORS / 2 ? n : SETA_COLORS / 2;
	} else if (a->kind == SETA_PALETTE2) {
		hw.palette2 = words;
	} else if (a->kind == SETA_KEPT) {
		const struct ArcMemory* const first = arcMemory("nvram");    // (what a gun board was delivered with: where its guns point)
		arcKept = (struct ArcKept) { (uint8_t*) words, n * 2 };
		if (first && first->size == arcKept.size) {
			memcpy(words, first->data, first->size);
		}
	}
	return true;
}

static bool registersMap(const struct SetaArea* a, unsigned* slots) {
	for (uint32_t p = a->at >> PAGE_BITS; p <= a->end >> PAGE_BITS; p++) {
		if (!hw.slotOf[p]) {
			if (++*slots == SLOTS) {
				return false;
			}
			hw.slotOf[p] = (uint8_t) *slots;
		}
		struct Slot* const s = &hw.slots[hw.slotOf[p]];
		if (s->count == SLOT_AREAS) {
			return false;
		}
		s->area[s->count++] = *a;
	}
	return true;
}

static bool mapsMake(const struct ArcMemory* program) {
	static uint8_t pageOf[PAGES];  // the page of memory[] that is there, from 1 on
	unsigned slots = 0;
	uint32_t const size = program->size > 0x200000 ? 0x200000 : (uint32_t) program->size;
	memset(&bus, 0, sizeof(bus));
	memset(pageOf, 0, sizeof(pageOf));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	hw.pages = WORK_PAGES;
	arc68kMap(&bus, 0, size - 1, program->data, NULL);
	for (unsigned list = 0; list < SETA_MAPS && hw.is->maps[list]; list++) {
		for (const struct SetaArea* a = hw.is->maps[list]; a->kind; a++) {
			if (isMoved(list, a) || (!hw.video.layers && (a->kind == SETA_MAP || a->kind == SETA_CONTROL))) {
				continue;
			}
			switch (a->kind) {
			case SETA_ROM:
				if (a->n * ROM_PART + (a->end + 1 - a->at) <= program->size) {
					arc68kMap(&bus, a->at, a->end, program->data + a->n * ROM_PART, NULL);
				}
				break;
			case SETA_MAP: arc68kMap(&bus, a->at, a->end, board.video.layer[a->n].map, board.video.layer[a->n].map); break;
			case SETA_CODES: arc68kMap(&bus, a->at, a->end, board.video.sprites.codes, board.video.sprites.codes); break;
			case SETA_RAM: case SETA_KEPT: case SETA_WORK: case SETA_PALETTE: case SETA_PALETTE2:
				if (!memoryMap(a, pageOf)) {
					return false;
				}
				break;
			default:
				if (!registersMap(a, &slots)) {
					return false;
				}
				hw.timer |= a->kind == SETA_TIMER, hw.oneLine |= a->kind == SETA_ONE_LINE, hw.dials |= a->kind == SETA_DIALS;
				hw.guns |= a->kind == SETA_GUN, hw.race |= a->kind == SETA_KEYS, hw.opl |= a->kind == SETA_OPL;
				hw.table |= a->kind == SETA_TABLE;
				break;
			}
		}
	}
	return true;
}

static bool videoLoad(void) {
	enum { FIRST = 0, OTHER = 1 };
	static const struct { enum SetaTiles tiles[2]; struct X1012Colors ways[2][2]; } kinds[] = {  // of each layer, by its bit for them
		[SETA_ONE_LAYER] = { { SETA_4, SETA_4 }, { { { 0, 0x1F, 0xF }, { 0, 0x1F, 0xF } } } },
		[SETA_ONE_OF_8] = { { SETA_8, SETA_8 }, { { { 0, 0x1F, 0xFF }, { 0, 0x1F, 0xFF } } } },
		[SETA_FOURS] = { { SETA_4, SETA_4 }, { { { 0x400, 0x1F, 0xF }, { 0x400, 0x1F, 0xF } }, { { 0x200, 0x1F, 0xF }, { 0x200, 0x1F, 0xF } } } },
		[SETA_SIX_OR_FOUR] = { { SETA_6, SETA_6 }, { { { 0x400, 0x1F, 0xF }, { 0x400, 0, 0x3F } }, { { 0x200, 0x1F, 0xF }, { 0x200, 0, 0x3F } } } },
		[SETA_SIXES] = { { SETA_6, SETA_6 }, { { { 0x400, 0x1F, 0x3F }, { 0x400, 0x1F, 0x3F } }, { { 0x200, 0x1F, 0x3F }, { 0x200, 0x1F, 0x3F } } } },
		[SETA_SIXES_APART] = { { SETA_6_APART, SETA_6_APART }, { { { 0x400, 0x1F, 0x3F }, { 0x400, 0x1F, 0x3F } }, { { 0x200, 0x1F, 0x3F }, { 0x200, 0x1F, 0x3F } } } },
		[SETA_SIXES_BY_64] = { { SETA_6, SETA_6 }, { { { 0x400, 0x1C, 0x3F }, { 0x400, 0x1C, 0x3F } }, { { 0x200, 0x1C, 0x3F }, { 0x200, 0x1C, 0x3F } } } },
		[SETA_SIXES_BY_64_OTHER] = { { SETA_6, SETA_6 }, { { { 0x200, 0x1C, 0x3F }, { 0x200, 0x1C, 0x3F } }, { { 0x400, 0x1C, 0x3F }, { 0x400, 0x1C, 0x3F } } } },
		[SETA_SIX_AND_FOUR] = { { SETA_6, SETA_4 }, { { { 0x400, 0x1C, 0x3F }, { 0x400, 0x1C, 0x3F } }, { { 0x200, 0x1F, 0xF }, { 0x200, 0x1F, 0xF } } } },
	};
	const struct SetaMachine* const m = hw.is;
	const struct ArcMemory* const layers[2] = { arcMemory("gfx2"), arcMemory("gfx3") };
	enum SetaSprites const sprites = !strcmp(m->name, "wiggie") ? SETA_WIGGIE : !strcmp(m->name, "superbar") ? SETA_SUPERBAR : SETA_PLAIN;
	hw.video.left = m->left, hw.video.top = m->top, hw.video.width = m->width, hw.video.height = m->height;
	hw.video.layersTurned = m->has & SETA_TURNED;
	hw.video.layers = m->colors == SETA_NO_LAYERS ? 0 : m->colors == SETA_ONE_LAYER || m->colors == SETA_ONE_OF_8 ? 1 : 2;
	hw.video.sprites = (struct X1001Rom) {
		.bank = 0x1000, .down = 0xE, .downTurned = -0x12, .backDown = -1, .backDownTurned = 1, .across = m->across, .acrossTurned = m->acrossTurned,
		.banked = true, .together = true, .color = !strcmp(m->name, "pairlove") ? 0x200 : 0,
	};
	if (!strcmp(m->name, "krzybowl")) {
		hw.video.sprites.downTurned = -6, hw.video.sprites.backDownTurned = -3;
	} else if (m->asks == SETA_RACE) {
		hw.video.sprites.downTurned = -0xA;
	}
	if (m->asks == SETA_EVERY_32) {
		hw.video.sprites.bank = 0x800, hw.video.sprites.together = false, hw.video.sprites.color = 0x100;
		hw.video.sprites.backAcross = 2, hw.video.sprites.backDownTurned = 0;
	}
	for (unsigned i = 0; i < hw.video.layers; i++) {
		hw.video.layer[i] = (struct X1012Wiring) { .colors = { kinds[m->colors].ways[i][FIRST], kinds[m->colors].ways[i][OTHER] },
			.left = m->layers, .leftTurned = m->layersTurned, .shades = i && m->colors == SETA_SIX_OR_FOUR ? 0x600 : 0 };
	}
	return setaVideoLoad(&hw.video, arcMemory("gfx1"), sprites, layers, kinds[m->colors].tiles);
}

static void portsLoad(void) {
	static const char* const names[SETA_PORTS_ALL] = { "P1", "P2", "COINS", "P3", "P4", "EXTRA", "COINS", "UNK", "INPUT", "COIN", "SERVICE" };
	struct ArcPortLine line;
	for (unsigned i = 0; i < SETA_PORTS_ALL; i++) {
		hw.port[i] = arcPort(names[i]);
	}
	hw.switches = arcPort("DSW");
	hw.dial[0][0] = arcPort("TRACK1_X"), hw.dial[0][1] = arcPort("TRACK1_Y"), hw.dial[1][0] = arcPort("TRACK2_X"), hw.dial[1][1] = arcPort("TRACK2_Y");
	hw.aims[0] = arcPort("GUNX1"), hw.aims[1] = arcPort("GUNY1"), hw.aims[2] = arcPort("GUNX2"), hw.aims[3] = arcPort("GUNY2");
	hw.chipBit = hw.oneLine && arcPortLines("COINS", &line, 1) ? line.mask : 0;
}

// Two boards have each sixteen bytes of their program crossed
static void uncross(struct ArcMemory* program) {
	static const uint8_t from[16] = { 0, 1, 8, 9, 2, 3, 10, 11, 4, 5, 12, 13, 6, 7, 14, 15 };
	for (size_t at = 0; at + 16 <= program->size; at += 16) {
		uint8_t old[16];
		memcpy(old, program->data + at, sizeof(old));
		for (unsigned i = 0; i < 16; i++) {
			program->data[at + i] = old[from[i]];
		}
	}
}

static bool load(char* problem, size_t size) {
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const colorRom = arcMemory("proms"), *const chip = arcMemory("eeprom");
	memset(&hw, 0, sizeof(hw));
	memset(memory, 0, sizeof(memory));
	memset(colors, 0, sizeof(colors));
	for (unsigned i = 0; i < setaMachineCount && !hw.is; i++) {
		hw.is = strcmp(setaMachines[i].name, arcGame.set->machine) ? NULL : &setaMachines[i];
	}
	hw.base = hw.is ? (uint64_t) hw.is->rate * SETA_TICKS / RATE_PARTS : 0;
	if (!hw.is || !program || program->size < 0x10000 || !setaSoundLoad(hw.is, hw.base) || !videoLoad() || !mapsMake(program) ||
			(!hw.palette && (!colorRom || colorRom->size < 0x400)) || (hw.oneLine && (!chip || chip->size != DS2430A_BYTES + DS2430A_NUMBER))) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	if (!strcmp(hw.is->name, "wiggie") || !strcmp(hw.is->name, "superbar")) {
		uncross(program);
	}
	arcWordsToHost(program->data, program->size);
	if (!strcmp(hw.is->name, "inttoote")) {  // (its test of a protection nobody knows is left out, and its wait for a bet, as MAME has it)
		uint16_t* const words = (uint16_t*) (void*) program->data;
		words[0x4DE0 / 2] = words[0x4DE2 / 2] = 0x4E71, words[0x368A / 2] = 0x50F9;
	}
	portsLoad();
	hw.blank = hw.is->top + hw.is->height;
	hw.lasting = (uint8_t) ((hw.is->has & SETA_HOLDS ? 1u << hw.is->blank : 0) | (hw.timer ? 1u << TIMER_LEVEL : 0) | (hw.is->asks == SETA_TWICE_2_4 ? 0x14 : 0));
	for (unsigned i = 0; !hw.palette && i < 0x200; i++) {  // (these boards have fixed colors, in a ROM)
		uint16_t const word = (uint16_t) (colorRom->data[2 * i] << 8 | colorRom->data[2 * i + 1]);
		setaColors(&colors[i], &word, 1);
	}
	if (hw.table) {  // (its sprites have 16 of the 32 colors that they can name, twice)
		memcpy(colors + 0x200, colors + 0x100, 0x100 * sizeof(*colors));
	}
	if (hw.oneLine) {
		memcpy(board.chip.data, chip->data, DS2430A_BYTES);
		memcpy(board.chip.number, chip->data + DS2430A_BYTES, DS2430A_NUMBER);
		arcKept = (struct ArcKept) { board.chip.data, DS2430A_BYTES };
	}
	if (hw.race) {
		setaRaceLoad(hw.base);
	}
	if (hw.table) {
		setaRouletteLoad(hw.base);
	}

	arcOutput.width = hw.is->width, arcOutput.height = hw.is->height;
	arcOutput.frameRate = (double) hw.is->rate / RATE_PARTS;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(memory[0]), WORK_PAGES * PAGE, hw.work };
	arcWatched[1] = (struct ArcWork) { hw.palette ? (uint8_t*) hw.palette : (uint8_t*) memory[MEMORY_PAGES - 1], WATCHED_COLORS, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video.layer[0].map, sizeof(board.video.layer[0].map), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.video.layer[1].map, sizeof(board.video.layer[1].map), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.video.sprites.codes, sizeof(board.video.sprites.codes), 0 };
	arcWatched[5] = (struct ArcWork) { board.video.sprites.lines, sizeof(board.video.sprites.lines), 0 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) registers[0], sizeof(registers[0]), 0 };
	arcWatched[7] = (struct ArcWork) { (uint8_t*) registers[1], sizeof(registers[1]), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(memory, hw.pages * sizeof(memory[0]), NULL);
	return true;
}

// --- Running ---

static void power(void) {
	uint8_t kept[DS2430A_BYTES], number[DS2430A_NUMBER];
	memcpy(kept, board.chip.data, sizeof(kept));
	memcpy(number, board.chip.number, sizeof(number));
	uint8_t* const battery = hw.oneLine ? NULL : arcKept.data;
	memset(&board, 0, sizeof(board));
	for (unsigned i = 0; i < MEMORY_PAGES; i++) {
		if (!battery || (uint8_t*) memory[i] < battery || (uint8_t*) memory[i] >= battery + arcKept.size) {
			memset(memory[i], 0, sizeof(memory[i]));
		}
	}
	memcpy(board.chip.data, kept, sizeof(kept));
	memcpy(board.chip.number, number, sizeof(number));
	clocksSet();
	x1001Power(&board.video.sprites);
	pit8253Power(&board.timer);
	adc0834Power(&board.gun);
	ds2430aPower(&board.chip);
	setaRacePower(&board.race);
	setaRoulettePower(&board.roulette);
	setaSoundPower();
	arc68kPower(&board.cpu, &bus);
	board.dog = board.prize = NEVER;
	if (hw.race) {
		dogKicked(0);  // (it runs from the start)
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// The watchdog has the whole board start again, but for its memories
static void restart(void) {
	board.asked = board.bites = 0;
	board.dog = NEVER;
	board.video.order = 0;
	setaSoundReset();
	arc68kReset(&board.cpu, &bus);
	if (hw.race) {
		dogKicked(arcTicks(&board.clock, board.cpu.clock));
	}
}

// The interrupts at the start of a line of the picture
static unsigned levelsAt(unsigned line) {
	enum { RACE_COMMON = 15, RACE_FIRST = 38, RACE_SECOND = 61, RACE_REST = 85, RACE_STEP = 23 };
	switch (hw.is->asks) {
	case SETA_EVERY_32: return line == hw.blank ? 1u << 4 : line % 32 ? 0 : 1u << 2;
	case SETA_TWICE_1_2: return line == LINE_FIRST ? 1u << 1 : line == LINE_SECOND ? 1u << 2 : 0;
	case SETA_TWICE_2_4: return line == LINE_FIRST ? 1u << 2 : line == LINE_SECOND ? 1u << 4 : 0;
	case SETA_RACE:
		return line == RACE_COMMON ? 1u << 4 : line == RACE_FIRST ? 1u << 1 : line == RACE_SECOND ? 1u << 2
			: line >= RACE_REST && !(line % RACE_STEP) ? 1u << 6 : 0;
	default: return line == hw.blank ? 1u << hw.is->blank : 0;
	}
}

static uint64_t earlier(uint64_t a, uint64_t b) {
	return a < b ? a : b;
}

static void runTo(uint64_t until) {
	uint64_t at = 0;
	do {
		uint64_t const timer = timerNext(), opl = hw.opl ? setaOplNext() : UINT64_MAX;
		uint64_t const next = earlier(until, earlier(earlier(timer, opl), (uint64_t) earlier((uint64_t) board.dog, (uint64_t) board.prize)));
		board.replan = 0;
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, next));
		at = arcTicks(&board.clock, board.cpu.clock);
		if (board.replan && at < next) {
			continue;
		}
		at = next;
		if (hw.timer) {
			timerTo(at);
		}
		if (hw.opl) {
			setaOplIrq(at);  // (its timers run up to now)
		}
		if ((int64_t) at >= board.prize) {
			board.prize = NEVER;
			board.prizeOut = 1;
		}
		if ((int64_t) at >= board.dog) {
			restart();
		}
		asks();
	} while (at < until);
}

static void picture(void) {
	bool const copies = hw.is->has & SETA_COPIES;
	if (hw.palette) {
		setaColors(colors, hw.palette, hw.colors);
	}
	if (hw.palette2) {
		setaColors(colors + SETA_COLORS / 2, hw.palette2, SETA_COLORS / 2);
	}
	for (unsigned i = 0; i < 6; i++) {
		registers[i / 3][i % 3] = board.video.layer[i / 3].control[i % 3];
	}
	if (copies && hw.is->has & SETA_COPIES_FIRST) {
		x1001Blank(&board.video.sprites, &hw.video.sprites);
	}
	setaVideoDraw(&board.video, &hw.video, 0, X1001_HEIGHT);
	setaVideoShow(&hw.video, colors);
	if (hw.table) {
		setaRouletteShow(&board.roulette, colors[0]);
	}
	if (copies && !(hw.is->has & SETA_COPIES_FIRST)) {
		x1001Blank(&board.video.sprites, &hw.video.sprites);
	}
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	for (unsigned i = 0; hw.dials && i < 4; i++) {
		upd4701Move(&board.dials[i / 2], i % 2, *hw.dial[i / 2][i % 2]);
	}
	if (hw.table) {
		setaRouletteTouch(&board.roulette);
	}
	for (unsigned i = 0; i < SETA_LINES_ALL; i++) {
		if (i || !board.late) {
			board.asked |= (uint8_t) levelsAt((hw.blank + i) % SETA_LINES_ALL);
			asks();
		}
		runTo((uint64_t) (i + 1) * SETA_TICKS_LINE);
		setaSoundRun((uint64_t) (i + 1) * SETA_TICKS_LINE);
	}
	board.late = 0;
	board.passed += SETA_TICKS;
	picture();
	setaSoundFrame();
	if (hw.timer) {
		board.timerAt -= arcClockFrame(&board.timerClock, SETA_TICKS);
	}
	if (hw.race) {
		setaRaceFrame(&board.race, SETA_TICKS);
	}
	if (hw.table) {
		setaRouletteFrame(&board.roulette, SETA_TICKS);
	}
	if (hw.oneLine) {
		ds2430aFrame(&board.chip, nanos(SETA_TICKS));
	}
	board.dog -= board.dog == NEVER ? 0 : SETA_TICKS;
	board.prize -= board.prize == NEVER ? 0 : SETA_TICKS;
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, SETA_TICKS));
}

static void mode(void) {
}

const struct ArcBoard setaBoard = { "Seta's 68000 boards", load, unload, power, frame, mode };

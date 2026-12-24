/* Copyright (c) Aaron Giles, Couriersud, Stephane Humbert, Robbbert, Nicola Salmoria, hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's galaxian/galaxian.cpp, galaxian/scramble_a.cpp and shared/cclimber_a.cpp (BSD-3-Clause). */

#include "galaxianspeech.h"

#include <string.h>

enum {
	TALKER_HERTZ = 4000000, SPEECH_HERTZ = 640000, PROM_HERTZ = SPEECH_HERTZ / 2, PROM_CLOCKS = TMS5110_CLOCKS / 2, PLAYER_HERTZ = 768000, PLAYER_STEPS = 16,
	SPEECH_ROM = 0x1000, PLAYER_ROM = 0x2000, OVER = 0x70, PART = 64,
	SBHOEI_HERTZ = 4000000, SBHOEI_CLOCKS = 15, SBHOEI_PROGRAM = 0x800, SBHOEI_ROM = 0x1000, FILTERS_HERTZ = 3120000, FILTERS_LOUD = 256,
};

static struct GalaxianSpeech* s;
static struct {
	enum GalaxianSounds board;
	uint32_t ticks, size;
	const uint8_t* rom;
	struct TmsPromWiring prom;
} hw;
static struct ArcStream voice;

bool galaxianSpeaks(enum GalaxianSounds board) {
	return board == BOARD_SCORPION || board == BOARD_HAREM || board == BOARD_AD2083 || board == BOARD_SBHOEI || board == PSG_MSHUTTLE;
}

static bool talker(void) {
	return hw.board == BOARD_SCORPION || hw.board == BOARD_HAREM;
}

static void clocksSet(void) {
	if (hw.board == BOARD_SBHOEI) {
		s->clock.hertz = SBHOEI_HERTZ, s->clock.base = (uint64_t) hw.ticks * SBHOEI_CLOCKS;
		s->promClock.hertz = FILTERS_HERTZ / SP0250_CLOCKS, s->promClock.base = hw.ticks;
	} else {
		s->clock.hertz = talker() ? TALKER_HERTZ / DIGITALKER_CLOCKS : hw.board == BOARD_AD2083 ? SPEECH_HERTZ / TMS5110_CLOCKS : PLAYER_HERTZ;
		s->promClock.hertz = PROM_HERTZ, s->clock.base = s->promClock.base = hw.ticks;
	}
}

// --- sbhoei: an 8039 gives an SP0250 its words ---

static void filtersTo(int64_t until) {
	for (; s->made < until; s->made++) {
		int32_t const level = sp0250Sample(&s->filters) * FILTERS_LOUD;
		arcStreamAdd(&voice, level, level);
	}
}

static void filtersNow(void) {               // up to the 8039's time
	filtersTo(arcCycles(&s->promClock, arcTicks(&s->clock, s->cpu.clock)));
}

static uint8_t boardIn(unsigned port) {
	return port == 1 ? (s->cpu.cpu.p1 & 0x80) | s->command : 0xFF;
}

static void boardOut(unsigned port, uint8_t data) {
	if (port == 0) {
		filtersNow();
		sp0250Write(&s->filters, data);
	} else if (port == 2) {
		if (data & ~s->pins & 0x80) {
			filtersNow();
			sp0250Power(&s->filters);
		}
		s->pins = data;
	}
}

static uint8_t boardRead(uint8_t at) {
	return hw.rom[((s->pins & 7) | (s->pins >> 2 & 8)) << 8 | at];
}

static bool boardTest(unsigned n) {
	if (!n) {
		return false;
	}
	filtersNow();
	return sp0250Asks(&s->filters);
}

static struct Arc8048Bus bus = { .lines = SBHOEI_PROGRAM - 1, .ram = 0x7F, .in = boardIn, .out = boardOut, .read = boardRead, .test = boardTest };

bool galaxianSpeechLoad(struct GalaxianSpeech* state, enum GalaxianSounds board, uint32_t ticks) {
	s = state;
	memset(&hw, 0, sizeof(hw));
	hw.board = board, hw.ticks = ticks;
	bool const hoei = board == BOARD_SBHOEI, prom = board == BOARD_AD2083;
	const struct ArcMemory* const rom = arcMemory(talker() ? "digitalker" : prom ? "tmsprom" : hoei ? "sbhoei_sound_rom" : "cclimber_audio:samples");
	const struct ArcMemory* const orders = arcMemory(hoei ? "i8039" : "5110ctrl");
	if (!rom || rom->size < (talker() ? 0x200 : hoei ? SBHOEI_ROM : PLAYER_ROM) || ((hoei || prom) && (!orders || orders->size < (hoei ? SBHOEI_PROGRAM : 32)))) {
		return false;
	}
	bus.program = hoei ? orders->data : NULL;
	hw.rom = rom->data, hw.size = (uint32_t) rom->size;
	if (board == BOARD_AD2083) {
		hw.prom = (struct TmsPromWiring) { orders->data, hw.rom, SPEECH_ROM, 1, { 8, 2, 8, 2 }, 6, 7 };
	}
	arcStreamPart(&voice);
	return true;
}

void galaxianSpeechPower(void) {
	memset(s, 0, sizeof(*s));
	clocksSet();
	digitalkerPower(&s->talker);
	tms5110Power(&s->speech);
	if (talker()) {
		arcStreamSet(&voice, (double) TALKER_HERTZ / DIGITALKER_CLOCKS / DIGITALKER_STEPS, arcOutput.soundRate, 0.16);
	} else if (hw.board == BOARD_AD2083) {
		arcStreamSet(&voice, (double) SPEECH_HERTZ / TMS5110_CLOCKS, arcOutput.soundRate, 1.0);
	} else if (hw.board == BOARD_SBHOEI) {
		arcStreamSet(&voice, (double) FILTERS_HERTZ / SP0250_CLOCKS, arcOutput.soundRate, 1.0);
		arc8048Power(&s->cpu);
		sp0250Power(&s->filters);
		s->pins = 0xFF;
	} else {
		arcStreamSet(&voice, (double) PLAYER_HERTZ / PLAYER_STEPS, arcOutput.soundRate, 1.0);  // (its level goes to both sides of the middle)
	}
}

// --- ad2083: the words' bits, and the orders ---

static unsigned wordsBit(void) {
	return tmsPromBit(&s->prom, &hw.prom);
}

static struct Tms5110Wiring const words = { TI_5110A, wordsBit, NULL, NULL };

static void ordered(int64_t clock, uint8_t lines, uint8_t strobe) {
	tms5110To(&s->speech, &words, clock / PROM_CLOCKS, &voice);
	tms5110Write(&s->speech, &words, lines, strobe);
}

// --- mshuttle: the player ---

static void playerTo(int64_t until) {
	while (s->player.at < until) {
		if (s->player.at >= s->player.next) {
			uint8_t const data = hw.rom[s->player.place >> 1 & (PLAYER_ROM - 1)];
			s->player.level = s->player.place & 1 ? data & 15 : data >> 4;
			s->player.place += s->player.runs;
			if (data == OVER) {
				s->player.place = (uint32_t) s->player.again * PART;
			}
			s->player.next = s->player.at + 256 - s->player.rate;
		}
		int64_t const room = PLAYER_STEPS - s->player.filled, left = s->player.next - s->player.at;
		int64_t some = until - s->player.at;
		some = some < room ? some : room, some = some < left ? some : left;
		s->player.sum += s->player.level * 0x800 * s->player.volume / 31 * (int32_t) some;
		s->player.at += some, s->player.filled = (uint8_t) (s->player.filled + some);
		if (some == room) {
			arcStreamAdd(&voice, s->player.sum / PLAYER_STEPS, s->player.sum / PLAYER_STEPS);
			s->player.sum = 0, s->player.filled = 0;
		}
	}
}

// --- All of them ---

static void to(uint64_t ticks) {
	if (talker()) {
		digitalkerTo(&s->talker, hw.rom, hw.size, arcCycles(&s->clock, ticks), &voice);
	} else if (hw.board == BOARD_AD2083) {
		tmsPromTo(&s->prom, &hw.prom, arcCycles(&s->promClock, ticks), ordered);
		tms5110To(&s->speech, &words, arcCycles(&s->clock, ticks), &voice);
	} else if (hw.board == BOARD_SBHOEI) {
		arc8048Run(&s->cpu, &bus, arcCycles(&s->clock, ticks));
		filtersTo(arcCycles(&s->promClock, ticks));
	} else {
		playerTo(arcCycles(&s->clock, ticks));
	}
}

static void wordStart(uint8_t data) {
	if (hw.board == BOARD_SBHOEI) {
		s->command = data & 0x7F, s->cpu.irq = data >> 7;
		return;
	}
	static const uint8_t lines[8] = { 0, 4, 2, 6, 1, 5, 3, 7 };
	uint32_t const from = data >> 3 == 1 ? SPEECH_ROM : data >> 3 == 3 ? 0 : s->prom.base;  // (the board has room for two ROMs more)
	tmsPromStart(&s->prom, &hw.prom, from, lines[data & 7]);
}

void galaxianSpeechWrite(uint64_t ticks, enum GalaxianSpeechWrites what, uint8_t data) {
	to(ticks);
	switch (what) {
	case SPEECH_DATA: digitalkerData(&s->talker, data); break;
	case SPEECH_LINES: digitalkerLines(&s->talker, hw.rom, hw.size, data & 7); break;
	case SPEECH_WORD: wordStart(data); break;
	case PLAYER_FROM: s->player.from = data; break;
	case PLAYER_AGAIN: s->player.again = data; break;
	case PLAYER_RATE: s->player.rate = data; break;
	case PLAYER_VOLUME: s->player.volume = data & 31; break;
	case PLAYER_RUNS:
		if (data && !s->player.runs) {
			s->player.place = (uint32_t) s->player.from * PART;
		}
		s->player.runs = data != 0;
		break;
	}
}

uint8_t galaxianSpeechAnswer(uint64_t ticks) {
	to(ticks);
	return hw.board == BOARD_SBHOEI ? s->cpu.cpu.p1 : s->talker.done;
}

void galaxianSpeechFrame(uint64_t ticks, int32_t* sums, unsigned n) {
	to(ticks);
	arcStreamMix(&voice, sums, n);
	int64_t const passed = arcClockFrame(&s->clock, ticks), orders = arcClockFrame(&s->promClock, ticks);
	if (talker()) {
		digitalkerFrame(&s->talker, passed);
	} else if (hw.board == BOARD_AD2083) {
		tms5110Frame(&s->speech, passed);
		tmsPromFrame(&s->prom, orders);
	} else if (hw.board == BOARD_SBHOEI) {
		arc8048Frame(&s->cpu, passed);
		s->made -= orders;
	} else {
		s->player.at -= passed, s->player.next -= passed;
	}
}

void galaxianSpeechLoaded(void) {
	clocksSet();
	s->clock.rest %= s->clock.base, s->promClock.rest %= s->promClock.base;
	if (talker()) {
		digitalkerLoaded(&s->talker);
	} else if (hw.board == BOARD_AD2083) {
		tms5110Loaded(&s->speech, &words);
		tmsPromLoaded(&s->prom, &hw.prom);
		s->prom.base &= SPEECH_ROM;
	} else if (hw.board == BOARD_SBHOEI) {
		arc8048Loaded(&s->cpu);
		sp0250Loaded(&s->filters);
		s->command &= 0x7F, s->made = 0;
	} else {
		int64_t const wait = s->player.next - s->player.at;
		s->player.at = 0, s->player.next = wait < 0 || wait > 256 ? 0 : wait, s->player.filled &= PLAYER_STEPS - 1;
		s->player.volume &= 31, s->player.runs &= 1, s->player.level &= 15, s->player.place &= 0xFFFFFF;
		s->player.sum = s->player.sum < 0 || s->player.sum > 0x100000 ? 0 : s->player.sum;
	}
	arcStreamLoaded(&voice);
}

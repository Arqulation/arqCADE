/* Copyright (c) Aaron Giles, Paul Leaman
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cinematronics/leland_a.cpp (BSD-3-Clause). */

#include "lelandsound.h"
#include "../cpu80186.h"
#include "../dac.h"
#include "../pit8253.h"
#include "../ym2151.h"

#include <string.h>

enum {
	CPU_HERTZ = 8000000, PIT_HERTZ = 4000000, REDLINE_PIT_HERTZ = 7000000, MUSIC_HERTZ = 4000000,
	RAM = LELAND_SOUND_RAM, VOICES = 8, PITS = 3, FINE = 6, EXTERNAL = 3,      // (voice 3 is the one that reads by itself)
	STEPS_SAMPLE = 160,                                                       // the converters' sample, in the 80186's cycles
	PART = 0x80, PARTS = 6,                                                   // what its six selects cover each
	LOUDEST = 24,                                                             // of all converters together, in fifths
};

static struct {
	struct Arc80186 cpu;
	struct Pit8253 pit[PITS];
	struct ArcDac dac;
	struct ArcClock clock, pitClock;
	struct Ym2151 music;
	int64_t pitAt;
	uint32_t start, stop;                          // of what the converter that reads by itself reads
	uint16_t select;                               // PACS: where what is around the 80186 is
	uint16_t command, answer, fine;
	uint8_t byPorts, mapped;                       // and whether that is among its ports or in its memory
	uint8_t control, waits;                        // the lines from the master; a bit for each voice whose clock has come
	uint8_t level[VOICES], volume[VOICES];
	uint8_t external;                              // that converter goes
	uint8_t odd;                                   // half a clock of the YM2151
	uint8_t spare[4];
	uint8_t ram[RAM];
} sound;
static struct {
	enum LelandSound kind;
	const uint8_t *program, *ext;
	size_t extSize;
	uint64_t base;
	unsigned pits;
} hw;
static struct Arc80186Bus bus;
static struct ArcStream heard, notes;
uint8_t* const lelandSoundRam = sound.ram;

// --- The converters ---

static void levelSet(void) {
	int64_t sum = 0;                               // in 1/(255 x 256) of a fifth
	for (unsigned i = 0; i < VOICES; i++) {
		sum += (int64_t) sound.volume[i] * 2 * (2 * sound.level[i] - 256);  // (a volume goes up to twice the supply)
	}
	if (hw.kind != LELAND_REDLINE) {
		sum += 5 * 255 * 256 * ((int64_t) (2 * sound.fine) - 1024) / 1024;
	}
	arcDacTo(&sound.dac, STEPS_SAMPLE, sound.cpu.clock, &heard);
	arcDacLevels(&sound.dac, (int16_t) (sum * 32767 / (LOUDEST * 255 * 256)), (int16_t) (sum * 32767 / (LOUDEST * 255 * 256)));
}

static void waitsSet(unsigned voice, bool waits) {
	sound.waits = (uint8_t) (waits ? sound.waits | 1 << voice : sound.waits & ~(1 << voice));
}

static void dacWrite(unsigned at, uint16_t data, uint16_t mask) {
	unsigned const voice = at & 7;
	if (mask & 0x00FF) {
		if ((at & 0x40) != 0) {                    // the two that are fed by DMA
			arc80186Ask(&sound.cpu, at >> 5 & 1, false);
		}
		sound.level[voice] = (uint8_t) data;
		waitsSet(voice, false);
	}
	if (mask & 0xFF00) {
		sound.volume[voice] = (uint8_t) (data >> 8);
	}
	levelSet();
}

// --- The 8254s ---

static void pitOut(unsigned pit, unsigned counter, bool high) {
	if (pit == 0 && counter < 2) {
		arc80186Ask(&sound.cpu, counter, high);
	} else if (pit == 0) {
		waitsSet(2, high);
	} else if (hw.kind == LELAND_THIRD || (pit == 1 && counter < 2)) {
		waitsSet(3 + counter, high);
	} else if (pit == 2 && counter == 0) {
		waitsSet(5, high);
	}
}

static uint32_t pitNext(void) {
	uint32_t next = UINT32_MAX;
	for (unsigned i = 0; i < hw.pits; i++) {
		for (unsigned n = 0; n < PIT8253_COUNTERS; n++) {
			uint32_t const its = pit8253Next(&sound.pit[i], n);
			next = its < next ? its : next;
		}
	}
	return next;
}

static void pitsTo(int64_t cycle) {
	int64_t const until = arcCycles(&sound.pitClock, (uint64_t) cycle);
	while (sound.pitAt < until) {
		uint32_t const next = pitNext();
		int64_t const some = until - sound.pitAt < next ? until - sound.pitAt : next;
		for (unsigned i = 0; i < hw.pits; i++) {
			for (unsigned n = 0; n < PIT8253_COUNTERS; n++) {
				bool const was = sound.pit[i].counter[n].out;
				pit8253Run(&sound.pit[i], n, some);
				if (sound.pit[i].counter[n].out != was) {
					pitOut(i, n, !was);
				}
			}
		}
		sound.pitAt += some;
	}
}

static void eventSet(void) {
	uint32_t const next = pitNext();
	sound.cpu.event = next == UINT32_MAX ? INT64_MAX : (int64_t) arcTicks(&sound.pitClock, sound.pitAt + next);
}

static void event(int64_t cycle) {
	pitsTo(cycle);
	eventSet();
}

static void pitWrite(unsigned pit, unsigned at, uint8_t data) {
	bool was[PIT8253_COUNTERS];
	pitsTo(sound.cpu.clock);
	for (unsigned n = 0; n < PIT8253_COUNTERS; n++) {
		was[n] = sound.pit[pit].counter[n].out;
	}
	pit8253Write(&sound.pit[pit], at, data);
	for (unsigned n = 0; n < PIT8253_COUNTERS; n++) {
		if (sound.pit[pit].counter[n].out != was[n]) {
			pitOut(pit, n, !was[n]);
		}
	}
	eventSet();
}

static void timerOut(unsigned timer, bool high) {
	if (timer == 0 && hw.kind != LELAND_REDLINE) {
		waitsSet(FINE, high);
	} else if (timer == 1 && hw.kind == LELAND_WSF) {
		if (high && sound.external && sound.start < sound.stop) {
			sound.level[EXTERNAL] = sound.start < hw.extSize ? hw.ext[sound.start] : 0;
			sound.start++;
			levelSet();
		}
		waitsSet(EXTERNAL, high);
	}
}

// --- What the 80186 has around it ---

static int64_t musicNow(void) {                    // the YM2151's clock is half the 80186's
	return (sound.cpu.clock + sound.odd) >> 1;
}

static void lastWrite(unsigned at, uint16_t data, uint16_t mask) {  // the last select, from ataxx's board on
	if (mask & 0x00FF) {
		switch (at & 0x1F) {
		case 0: dacWrite(0x40, data, 0x00FF); return;
		case 1: dacWrite(0x61, data, 0x00FF); return;
		case 2: dacWrite(0x02, data, 0x00FF); return;
		case 3:
			sound.volume[0] = (uint8_t) ((data & 7) << 5), sound.volume[1] = (uint8_t) ((data >> 3 & 7) << 5), sound.volume[2] = (uint8_t) ((data >> 6 & 3) << 6);
			levelSet();
			return;
		}
	}
	if (hw.kind != LELAND_WSF) {
		return;
	}
	uint32_t* const to = at == 6 ? &sound.start : &sound.stop;
	switch (at) {
	case 4: case 5: sound.external = at == 4; break;
	case 6: case 7: *to = (uint32_t) (((*to >> 4 & (uint16_t) ~mask) | (data & mask)) << 4); break;
	}
}

static uint16_t partRead(unsigned at, uint16_t mask) {
	unsigned const word = at >> 1 & 0x3F;
	switch (at / PART) {
	case 0: return hw.kind == LELAND_REDLINE ? sound.waits << 1 & 0x7E : sound.waits >> 1 & 0x3E;
	case 1: return sound.command;
	case 2: case 3: case 4: {
		unsigned const pit = at / PART - 2;
		if (pit < hw.pits) {
			if (mask & 0x00FF) {
				pitsTo(sound.cpu.clock);
				return pit8253Read(&sound.pit[pit], word & 3);
			}
		} else if (pit == 1 && hw.kind == LELAND_WSF) {
			ym2151ToOne(&sound.music, musicNow(), &notes);
			return ym2151Read(&sound.music, word & 1, musicNow());
		}
		return 0xFFFF;
	}
	default: return 0xFFFF;
	}
}

static void partWrite(unsigned at, uint16_t data, uint16_t mask) {
	unsigned const word = at >> 1 & 0x3F, part = at / PART;
	if (part == 1) {
		sound.answer = data;
	} else if (part >= 2 && part - 2 < hw.pits) {
		if (mask & 0x00FF) {
			pitWrite(part - 2, word & 3, (uint8_t) data);
		}
	} else if (part == 3 && hw.kind == LELAND_WSF) {
		ym2151ToOne(&sound.music, musicNow(), &notes);
		ym2151Write(&sound.music, word & 1, (uint8_t) data);
	} else if (part == 4 && hw.kind != LELAND_REDLINE && mask == 0xFFFF) {
		sound.fine = data & 0x3FF;
		waitsSet(FINE, false);
		levelSet();
	} else if (part == 5 && hw.kind > LELAND_THIRD) {
		lastWrite(word, data, mask);
	}
}

static uint32_t selected(void) {
	return (uint32_t) (sound.select & 0xFFC0) << 4;
}

static bool isPart(uint32_t at, bool port, unsigned* part) {
	uint32_t const from = port ? selected() & 0xFFFF : selected();
	*part = at - from;
	return sound.mapped && sound.byPorts == port && at >= from && at < from + PART * PARTS;
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	unsigned part;
	return isPart(at, false, &part) ? partRead(part, mask) : at < 0x20000 ? (uint16_t) (sound.ram[at & (RAM - 1)] | sound.ram[(at & (RAM - 1)) + 1] << 8)
		: (uint16_t) (hw.program[at] | hw.program[at + 1] << 8);
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	unsigned part;
	if (isPart(at, false, &part)) {
		partWrite(part, data, mask);
	} else if (at < 0x20000) {
		uint8_t* const to = &sound.ram[at & (RAM - 1)];
		to[0] = mask & 0x00FF ? (uint8_t) data : to[0], to[1] = mask & 0xFF00 ? (uint8_t) (data >> 8) : to[1];
	}
}

static uint16_t in(uint16_t at, uint16_t mask) {
	unsigned part;
	return isPart(at, true, &part) ? partRead(part, mask) : 0;
}

static void out(uint16_t at, uint16_t data, uint16_t mask) {
	unsigned part;
	unsigned const word = at >> 1;
	if (isPart(at, true, &part)) {
		partWrite(part, data, mask);
	} else if (hw.kind == LELAND_REDLINE) {        // the volume is in the address
		dacWrite((word >> 8 & 7) | (word & 0x2000 ? 0x40 : 0) | (word & 0x800 ? 0x20 : 0), (uint16_t) ((data & 0xFF) | (word & 0xFF) << 8), 0xFFFF);
	} else if (hw.kind == LELAND_THIRD) {
		dacWrite(word, data, mask);
	}
}

static void mapSet(void) {
	arc80186Map(&bus, 0x20000, 0xFFFFF, hw.program + 0x20000, NULL);
	for (uint32_t at = 0; at < 0x20000; at += RAM) {
		arc80186Map(&bus, at, at + RAM - 1, sound.ram, sound.ram);
	}
	if (sound.mapped && !sound.byPorts) {
		uint32_t const from = selected() & 0xFFFFF;
		arc80186Map(&bus, from, from + PART * PARTS - 1 < 0xFFFFF ? from + PART * PARTS - 1 : 0xFFFFF, NULL, NULL);
	}
}

static void ownSet(void) {                         // where the 80186 has its own registers
	if (sound.cpu.place & 0x1000) {
		uint32_t const from = (sound.cpu.place & 0xFFFu) << 8;
		arc80186Map(&bus, from, from + 0xFF, NULL, NULL);
	}
}

static void decoderSet(unsigned which, uint16_t data) {
	if (which == 2) {
		sound.select = data;
	} else if (which == 4) {
		sound.byPorts = !(data & 0x40), sound.mapped = 1;
		mapSet();
		ownSet();
	} else if (which == 5) {
		mapSet();
		ownSet();
	}
}

// --- From outside ---

static void chipsReset(void) {
	for (unsigned i = 0; i < PITS; i++) {
		pit8253Power(&sound.pit[i]);
	}
	ym2151Reset(&sound.music);
	arc80186Reset(&sound.cpu);
	sound.waits = 0, sound.start = sound.stop = 0, sound.external = 0;
	if (hw.kind == LELAND_WSF) {
		sound.volume[EXTERNAL] = 0xFF;             // (nothing sets it)
		levelSet();
	}
	eventSet();
}

void lelandSoundControl(uint8_t data) {
	uint8_t const change = (sound.control ^ data) & 0xF8;
	if (!change) {
		return;
	}
	sound.control = data;
	if (change & 0x80) {
		pitsTo(sound.cpu.clock);
		if (hw.kind == LELAND_WSF) {
			ym2151ToOne(&sound.music, musicNow(), &notes);
		}
		sound.cpu.held = !(data & 0x80);
		if (sound.cpu.held) {
			arc80186Reset(&sound.cpu);
		}
	}
	sound.cpu.test = !(data & 0x10);               // (bit 6 is its NMI, which would cut its work short: nothing waits for it)
	arc80186Pin(&sound.cpu, 0, data & 0x20);
	arc80186Pin(&sound.cpu, 1, data & 0x08);
	if (change & data & 0x80) {
		chipsReset();
	}
}

void lelandSoundCommand(bool high, uint8_t data) {
	sound.command = (uint16_t) (high ? (sound.command & 0xFF) | data << 8 : (sound.command & 0xFF00) | data);
}

uint8_t lelandSoundAnswer(void) {
	return (uint8_t) sound.answer;
}

void lelandSoundTo(uint64_t ticks) {
	arc80186Run(&sound.cpu, &bus, arcCycles(&sound.clock, ticks));
}

// --- Loading and running ---

static void clocksSet(void) {
	arcClockRate(&sound.clock, CPU_HERTZ, hw.base);
	arcClockRate(&sound.pitClock, hw.kind == LELAND_REDLINE ? REDLINE_PIT_HERTZ : PIT_HERTZ, CPU_HERTZ);
}

static void stateLoaded(void) {
	clocksSet();
	arc80186Loaded(&sound.cpu);
	for (unsigned i = 0; i < PITS; i++) {
		pit8253Loaded(&sound.pit[i]);
	}
	arcDacLoaded(&sound.dac, STEPS_SAMPLE);
	ym2151Loaded(&sound.music);
	arcStreamLoaded(&heard);
	arcStreamLoaded(&notes);
	sound.odd &= 1, sound.fine &= 0x3FF, sound.byPorts &= 1, sound.mapped &= 1, sound.external &= 1;
	mapSet();
	ownSet();
}

void lelandSoundLoad(enum LelandSound kind, const uint8_t* program, const uint8_t* ext, size_t extSize, uint64_t base) {
	hw.kind = kind, hw.program = program, hw.ext = ext, hw.extSize = ext ? extSize : 0, hw.base = base;
	hw.pits = kind == LELAND_REDLINE ? 3 : kind == LELAND_THIRD ? 2 : 1;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out;
	bus.selected = decoderSet, bus.timerOut = timerOut, bus.event = event;
	arcStatePart(&sound, sizeof(sound), stateLoaded);
	arcStreamPart(&heard);
	arcStreamPart(&notes);
}

void lelandSoundPower(double mixRate) {
	memset(&sound, 0, sizeof(sound));
	arcClockSet(&sound.clock, CPU_HERTZ, hw.base);
	arcClockSet(&sound.pitClock, hw.kind == LELAND_REDLINE ? REDLINE_PIT_HERTZ : PIT_HERTZ, CPU_HERTZ);
	mapSet();
	arc80186Power(&sound.cpu);
	ym2151Power(&sound.music);
	arcDacPower(&sound.dac);
	arcStreamSet(&heard, (double) CPU_HERTZ / STEPS_SAMPLE, mixRate, LOUDEST / 5.0);
	arcStreamSet(&notes, (double) MUSIC_HERTZ / YM2151_SAMPLE, mixRate, 0.4);
	sound.control = 0xF8;
	chipsReset();
}

void lelandSoundFrame(uint64_t ticks, int32_t* sums, unsigned samples) {
	lelandSoundTo(ticks);
	int64_t const cycles = arcCycles(&sound.clock, ticks);
	pitsTo(sound.cpu.clock);
	arcDacTo(&sound.dac, STEPS_SAMPLE, cycles, &heard);
	arcStreamMix(&heard, sums, samples);
	if (hw.kind == LELAND_WSF) {
		ym2151ToOne(&sound.music, (cycles + sound.odd) >> 1, &notes);
		arcStreamMix(&notes, sums, samples);
		ym2151Frame(&sound.music, (cycles + sound.odd) >> 1);
		sound.odd = (cycles + sound.odd) & 1;
	}
	arcClockFrame(&sound.clock, ticks);
	arc80186Frame(&sound.cpu, cycles);
	sound.pitAt -= arcClockFrame(&sound.pitClock, (uint64_t) cycles);
	arcDacFrame(&sound.dac, cycles);
	eventSet();
}

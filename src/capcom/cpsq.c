/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The memory map and the interrupt's rate are from MAME's capcom/cps1.cpp (Paul Leaman; BSD-3-Clause, see
// LICENSES/BSD-3-Clause-MAME.txt).
#include "cpsq.h"

#include "qsound.h"
#include "qsoundstand.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Samples {
	const uint8_t* rom;
	uint32_t size;
	uint16_t dsp[0x1000];
};
#define QSOUND_NAME(x) cpsQs##x
#define QSOUND_BUS const struct Samples
#define QSOUND_ROM(m, s, a) ((a) < (m)->size ? (m)->rom[(a)] : 0)
#define QSOUND_DSP_ROM(m, s, a) ((m)->dsp[(a)])
#include "qsound.inc"

#define Z80_CLOCK UINT64_C(8000000)
#define QSOUND_CLOCK UINT64_C(60000000)
enum { IRQ_PERIOD = 32000 };  // 250 a second, as measured (MAME)

static struct {
	uint8_t shared[2][0x1000];
	uint8_t bank, spare[7];
	int64_t at;        // how far QSound has run, in its own clocks from the frame's start
} side;
static struct ArcZ80 z80_;
static struct ArcZ80Bus bus;
static struct {
	struct ArcClock z80, chip;
} clocks;
static struct Qsound qs;
static struct Samples samples;
static struct ArcStream stream;
static const uint8_t* rom;
static uint32_t romSize;
static uint8_t bankLines;     // those of the bank's bits that the ROM has: one more on a board with a larger one than Capcom's
static uint64_t second;

static void qsTo(int64_t clock) {
	static int16_t out[2 * 512];
	while (clock - side.at >= QSOUND_DIVIDER) {
		int64_t const due = (clock - side.at) / QSOUND_DIVIDER;
		unsigned const n = due < 512 ? (unsigned) due : 512;
		cpsQsRun(&samples, &qs, out, n);
		for (unsigned i = 0; i < n; i++) {
			arcStreamAdd(&stream, out[2 * i], out[2 * i + 1]);
		}
		side.at += (int64_t) n * QSOUND_DIVIDER;
	}
}

// QSound's clock at the Z80's time
static int64_t chipNow(void) {
	return arcCycles(&clocks.chip, arcTicks(&clocks.z80, arcZ80Now()));
}

static uint8_t soundRead(uint16_t address) {
	if (address == 0xD007) {
		qsTo(chipNow());
		return cpsQsRead(&qs);
	}
	return 0;
}

static void mapBank(void) {
	uint32_t const at = 0x10000u + side.bank * 0x4000u;
	arcZ80Map(&bus, 0x8000, 0xBFFF, at + 0x4000 <= romSize ? rom + at : rom + 0x10000, NULL);
}

static void soundWrite(uint16_t address, uint8_t data) {
	if (address >= 0xD000 && address <= 0xD002) {
		qsTo(chipNow());
		cpsQsWrite(&qs, address & 3, data);
	} else if (address == 0xD003) {
		side.bank = data & bankLines;
		mapBank();
	}
}

static void soundEvent(int64_t now) {
	(void) now;
	z80_.irq = 1;
	z80_.event += IRQ_PERIOD;
}

static void soundTaken(void) {
	z80_.irq = 0;
}

void cpsqTo(uint64_t ticks) {
	arcZ80Run(&z80_, &bus, arcCycles(&clocks.z80, ticks));
}

uint8_t cpsqRead(unsigned ram, unsigned where) {
	return side.shared[ram & 1][where & 0xFFF];
}

void cpsqWrite(unsigned ram, unsigned where, uint8_t data) {
	side.shared[ram & 1][where & 0xFFF] = data;
}

void cpsqHold(bool held) {
	if (held && !z80_.held) {
		arcZ80Reset(&z80_);
	}
	z80_.held = held;
}

static void stateLoaded(void) {
	arcZ80Loaded(&z80_);
	cpsQsLoaded(&qs);
	arcStreamLoaded(&stream);
	side.bank &= bankLines;
	side.at = side.at < -100000 || side.at > 100000 ? 0 : side.at;
	clocks.z80.hertz = Z80_CLOCK, clocks.chip.hertz = QSOUND_CLOCK;
	clocks.z80.base = clocks.chip.base = second;
	clocks.z80.rest %= second, clocks.chip.rest %= second;
	mapBank();
}

bool cpsqLoad(uint64_t ticks, const uint8_t* opcodes, char* problem, size_t size) {
	struct ArcMemory* const program = arcMemory("audiocpu");
	struct ArcMemory* const voices = arcMemory("qsound");
	if (!program || program->size < 0x18000) {
		return false;
	}
	second = ticks;
	rom = program->data, romSize = program->size;
	bankLines = romSize > 0x50000 ? 31 : 15;
	samples.rom = voices ? voices->data : NULL;
	samples.size = voices ? voices->size : 0;
	uint8_t* const dsp = arcChipFile("qsound", 0xD6CF5EF5, 0x6000);
	if (!dsp) {
		qsoundStandIn(samples.dsp);
		snprintf(problem, size, "without QSound's wide sound: dl-1425.bin isn't there (qsound.zip, beside the set or in the system folder)");
	}
	for (unsigned i = 0; dsp && i < 0x1000; i++) {
		samples.dsp[i] = (uint16_t) (dsp[2 * i] | dsp[2 * i + 1] << 8);
	}
	free(dsp);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = soundRead, bus.writeOther = soundWrite;
	bus.event = soundEvent, bus.acknowledge = soundTaken;
	arcZ80Map(&bus, 0, 0x7FFF, rom, NULL);
	for (unsigned page = 0; page < 0x80 && opcodes; page++) {
		bus.fetch[page] = opcodes + (page << 8);
	}
	arcZ80Map(&bus, 0xC000, 0xCFFF, side.shared[0], side.shared[0]);
	arcZ80Map(&bus, 0xF000, 0xFFFF, side.shared[1], side.shared[1]);
	side.bank = 0;
	mapBank();
	arcOutput.soundRate = (double) QSOUND_CLOCK / QSOUND_DIVIDER;
	arcStatePart(&side, sizeof(side), NULL);
	arcStatePart(&z80_, sizeof(z80_), NULL);
	arcStatePart(&clocks, sizeof(clocks), NULL);
	arcStatePart(&qs, sizeof(qs), NULL);
	arcStreamPart(&stream);
	arcStatePart(NULL, 0, stateLoaded);
	return true;
}

void cpsqPower(void) {
	memset(&side, 0, sizeof(side));
	arcClockSet(&clocks.z80, Z80_CLOCK, second);
	arcClockSet(&clocks.chip, QSOUND_CLOCK, second);
	cpsQsPower(&qs);
	arcStreamSet(&stream, arcOutput.soundRate, arcOutput.soundRate, 1.0);
	mapBank();
	arcZ80Power(&z80_);
	z80_.event = IRQ_PERIOD;
}

void cpsqFrame(uint64_t ticks) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	cpsqTo(ticks);
	qsTo(arcCycles(&clocks.chip, ticks));
	unsigned const n = stream.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&stream, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&z80_, arcClockFrame(&clocks.z80, ticks));
	side.at -= arcClockFrame(&clocks.chip, ticks);
}

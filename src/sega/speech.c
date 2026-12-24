/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segaspeech.cpp and the circuit in its sega/nl_segaspeech.cpp (BSD-3-Clause). */

#include "speech.h"
#include "../cpu8048.h"
#include "../sp0250.h"

#include <math.h>
#include <string.h>

enum {
	CHIP_HERTZ = 3120000, PER_CYCLE = 15, CPU_HERTZ = CHIP_HERTZ / PER_CYCLE,
	PULSES = 4, SLOTS = 39,                   // the chip's output is on for so many of 39 slots, four times a sample
	PROGRAM = 0x800, PHRASES = 0x4000,
};
enum { SPEECH_ON = 0x08, OTHER_ON = 0x20 };   // of the control register
enum { ONES = 32768 / 64 };

static struct {
	struct Arc8048 cpu;
	struct ArcClock clock;
	struct Sp0250 voice;
	int64_t at;                               // how far the voice has run, in the 8035's cycles from the frame's start
	double series, shunt, fed;                // what the output circuit's capacitors hold
	int32_t last;                             // the voice's last sample
	uint16_t into;                            // the chip's clocks since then
	uint8_t latch, rose, page, control;       // from the main board; the edge of its highest bit; the 8035's port 2
} speech;
static struct {
	const uint8_t* phrases;
	uint64_t base;
} hw;
static struct Arc8048Bus bus;
static struct ArcStream stream;

// Behind the chip: a resistor of 10K to 5 volts while it is on, 22K and 0.1 uF in series, 0.047 uF and 250K to ground, and an amplifier that gives
// what is there and 10/4.7 of it, the latter a little slower. All of it together lets through what is below about 130 Hz best: a voice made by this
// chip is meant to be heard so.
static double filtered(double on) {
	static double const span = 1.0 / SPEECH_MIX_HERTZ;
	double const held = speech.series + speech.shunt;
	double const current = on * (5 - held) / 32e3 - (1 - on) * held / 22e3;
	speech.series += current * (span / 0.1e-6);
	speech.shunt += (current - speech.shunt / 250e3) * (span / 0.047e-6);
	speech.fed += (speech.shunt * (10 / 4.7) - speech.fed) * (span / 30e-6 / (1 + span / 30e-6 / 2));
	return speech.shunt + speech.fed;
}

enum { LOUDER = 3 };  // by which the filtered voice is made as loud as MAME's

static void sample(void) {
	int const voice = sp0250Sample(&speech.voice);
	bool const heard = speech.control & SPEECH_ON;
	for (unsigned i = 0; i < PULSES; i++) {
		static const uint8_t more[PULSES] = { 3, 1, 2, 0 };
		double const out = filtered(((voice + 68 + more[i]) >> 2) * (1.0 / SLOTS));
		int32_t const raw = (speech.last * (int) (PULSES - 1 - i) + voice * (int) (i + 1)) * (ONES / PULSES);
		int32_t const level = arcMameLike ? raw : (int32_t) lrint(out * (LOUDER * 32768 / 5.0));
		arcStreamAdd(&stream, heard ? level : 0, heard ? level : 0);
	}
	speech.last = voice;
}

static void voiceTo(int64_t cycles) {
	int64_t clocks = speech.into + (cycles > speech.at ? cycles - speech.at : 0) * PER_CYCLE;
	for (; clocks >= SP0250_CLOCKS; clocks -= SP0250_CLOCKS) {
		sample();
	}
	speech.into = (uint16_t) clocks;
	speech.at = cycles > speech.at ? cycles : speech.at;
}

// --- The 8035 ---

static uint8_t portRead(unsigned port) {
	return port == 1 ? speech.latch & 0x7F : 0xFF;
}

static void portWrite(unsigned port, uint8_t data) {
	if (port == 1) {
		speech.rose &= data >> 7;
	} else if (port == 2) {
		speech.page = data;
	}
}

static uint8_t phraseRead(uint8_t at) {
	return hw.phrases[(speech.page & 0x3F) << 8 | at];
}

static void voiceWrite(uint8_t at, uint8_t data) {
	(void) at;
	voiceTo(speech.cpu.clock);
	sp0250Write(&speech.voice, data);
}

static bool test(unsigned n) {
	if (!n) {
		return speech.rose;
	}
	voiceTo(speech.cpu.clock);
	return sp0250Asks(&speech.voice);
}

static void cpuTo(uint64_t ticks) {
	arc8048Run(&speech.cpu, &bus, arcCycles(&speech.clock, ticks));
}

// --- For the main board ---

void segaSpeechWrite(uint64_t ticks, uint8_t data) {
	cpuTo(ticks);
	speech.cpu.irq = !(data & 0x80);
	speech.rose |= data & 0x80 && !(speech.latch & 0x80);
	speech.latch = data;
}

void segaSpeechControl(uint64_t ticks, uint8_t data) {
	cpuTo(ticks);
	voiceTo(arcCycles(&speech.clock, ticks));
	speech.control = data;
}

bool segaSpeechPasses(void) {
	return speech.control & OTHER_ON;
}

static double sound(double level) {
	return level > -10 && level < 10 ? level : 0;
}

static void stateLoaded(void) {
	arc8048Loaded(&speech.cpu);
	sp0250Loaded(&speech.voice);
	speech.clock.hertz = CPU_HERTZ, speech.clock.base = hw.base, speech.clock.rest %= hw.base;
	speech.at = 0, speech.into %= SP0250_CLOCKS, speech.rose &= 1;
	speech.series = sound(speech.series), speech.shunt = sound(speech.shunt), speech.fed = sound(speech.fed);
	speech.last = speech.last < -64 || speech.last > 63 ? 0 : speech.last;
	arcStreamLoaded(&stream);
}

struct ArcStream* segaSpeechLoad(uint64_t base) {
	const struct ArcMemory *const program = arcMemory("speech:cpu"), *const phrases = arcMemory("speech:data");
	if (!program || program->size < PROGRAM || !phrases || phrases->size < PHRASES) {
		return NULL;
	}
	bus = (struct Arc8048Bus) { .program = program->data, .lines = PROGRAM - 1, .ram = 0x3F, .in = portRead, .out = portWrite, .read = phraseRead, .write = voiceWrite, .test = test };
	hw.phrases = phrases->data, hw.base = base;
	arcStatePart(&speech, sizeof(speech), stateLoaded);
	arcStreamPart(&stream);
	return &stream;
}

void segaSpeechPower(double mixRate, double gain) {
	memset(&speech, 0, sizeof(speech));
	arcClockSet(&speech.clock, CPU_HERTZ, hw.base);
	arc8048Power(&speech.cpu);
	sp0250Power(&speech.voice);
	speech.page = 0xFF, speech.control = SPEECH_ON | OTHER_ON;
	double const on = 17.0 / SLOTS;  // where silence leaves the first capacitor
	speech.series = 5 * on / 32e3 / (on / 32e3 + (1 - on) / 22e3);
	arcStreamSet(&stream, SPEECH_MIX_HERTZ, mixRate, gain);
}

void segaSpeechFrame(uint64_t ticks) {
	cpuTo(ticks);
	int64_t const cycles = arcClockFrame(&speech.clock, ticks);
	voiceTo(cycles);
	speech.at -= cycles;
	arc8048Frame(&speech.cpu, cycles);
}

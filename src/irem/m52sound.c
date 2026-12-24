/* Copyright (c) Andrew Gardner, Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's irem/irem.cpp, irem/nl_kidniki.cpp and sound/ay8910.cpp (BSD-3-Clause). */

#include "m52sound.h"
#include "drums.h"
#include "../cpu6801.h"
#include "../dac.h"
#include "../discrete/discrete.h"
#include "../filter.h"
#include "../msm5205.h"
#include "../psg.h"

#include <string.h>

enum {
	HERTZ = 3579545, CYCLE = 4,      // the crystal; the 6803 and both AY-3-8910s have a quarter of it
	SAMPLE = 16,                     // cycles to one of the sound's samples:
	STEPS = SAMPLE / PSG_CLOCKS,     // two of the AY-3-8910's steps
	SPEECH_HERTZ = 384000, CAPTURE = 6,  // the MSM5205s' own, and how many of its clocks a level comes after VCK's fall
	BEATS = 64,                      // the most that the drums' pins move in a frame
};
#define NEVER INT64_MAX
#define CHIP_RATE ((double) HERTZ / (CYCLE * SAMPLE))
enum { TO_FIRST = 8, TO_SECOND = 16, IS_NUMBER = 4, STROBE = 1 };  // port 2: which AY-3-8910, and what port 1 has for it
enum { OUTPUT_A = 0x40, OUTPUT_B = 0x80, PORT_A = 14 };  // register 7: the ports drive their pins; and the first one's register

static struct {
	struct Arc6801 cpu;
	struct ArcClock clock, speechClock;
	struct Psg psg[2];               // at 45M and 45L
	int64_t rest[2];                 // where their wires are on average
	struct Msm5205 speech[2];
	struct ArcDac dac;
	int64_t edge, capture;           // when VCK changes, and when the level does: in the MSM5205s' clocks
	struct {
		int64_t in, bass, all;       // what the capacitors in the lines are at
		struct ArcPole first, last;
		struct ArcPair second, low;
	} filter;
	uint8_t latch, bus, control;     // the command; and what the 6803's ports 1 and 2 have
	uint8_t vck, divider, wide, quiet;  // VCK; the MSM5205s' S1 and S2, 4B and resets
	uint8_t nibble[2];
	uint8_t carried;                 // cycles of the last frame that make no whole step of the AY-3-8910s
	uint8_t beaten;                  // the drums' pins
	uint8_t fed;                     // the MSM5205s that a nibble has been written for since the power came on
	uint8_t spare[4];
} sound;
static enum M52Sound kind;
static const uint8_t* rom;
static uint32_t ticksBase;
static struct Arc6801Bus bus;
static struct ArcStream tones[2], spoken, *circuit;
static struct {                      // when the drums' pins moved in this frame, in the sound's samples
	uint32_t at[BEATS];
	uint8_t pins[BEATS], count;
} beats;

// --- The chips ---

// What an AY-3-8910's output is: a resistor to the supply that a level makes smaller, one to the supply that is always there, and one to ground. In
// ohms, as measured.
static const uint16_t levelOhms[16] = { 15950, 15350, 15090, 14760, 14275, 13620, 12890, 11370, 10600, 8590, 7190, 5985, 4820, 3945, 3017, 2345 };
enum { UP = 800000, DOWN = 8000000, OHMS = 470 };  // (and what goes to ground from the wire that all three are tied to, where they are)
// How much it pulls towards the supply at each level by MAME's other measure of them, with a load of 2 kilohms, in nanosiemens
static const int32_t pulls[16] = { 2, 1886, 2642, 3858, 5595, 8243, 12053, 19638, 23662, 39295, 55540, 70330, 92619, 118875, 148760, 183791 };

static unsigned playing;             // the AY-3-8910 whose levels come

// Where the wire of all three is, 32,768 being the supply
static int32_t tied(const uint8_t level[3]) {
	int64_t const nano = 1000000000;
	int64_t up = 3 * (nano / UP);
	for (unsigned i = 0; i < 3; i++) {
		up += nano / levelOhms[level[i] & 15];
	}
	return (int32_t) ((up << 15) / (up + 3 * (nano / DOWN) + nano / OHMS));
}

// The levels of the three outputs, for so many steps, which come in whole samples in the end
static void listen(const uint8_t level[3], unsigned steps) {
	static int64_t sum[2];
	static unsigned have;
	int32_t now[2] = { 0 };
	if (kind != M52SOUND_M62) {
		now[0] = tied(level);
	} else {
		// The M62 has the first one's outputs and two of the second one's on one wire. The sixth has its own.
		now[0] = pulls[level[0] & 15] + pulls[level[1] & 15], now[playing] += pulls[level[2] & 15];
	}
	while (steps) {
		unsigned const part = steps < STEPS - have ? steps : STEPS - have;
		sum[0] += (int64_t) now[0] * part, sum[1] += (int64_t) now[1] * part, have += part, steps -= part;
		if (have < STEPS) {
			continue;
		}
		if (kind == M52SOUND_M62) {
			arcStreamAdd(&tones[playing], (int32_t) (sum[0] / STEPS), (int32_t) (sum[1] / STEPS));
		} else {
			enum { DC = 14 };        // (the capacitor after them)
			int32_t const v = (int32_t) (sum[0] / STEPS - (sound.rest[playing] >> DC));
			sound.rest[playing] += v;
			arcStreamAdd(&tones[playing], v, v);
		}
		sum[0] = sum[1] = 0, have = 0;
	}
}

static uint8_t command(unsigned port) {
	return port ? 0xFF : sound.latch;
}

static const struct PsgWiring wiring[2] = { { .steps = STEPS, .in = command }, { .steps = STEPS } };

static void tonesTo(int64_t now) {
	for (playing = 0; playing < 2; playing++) {
		psgLevels(&sound.psg[playing], STEPS, (now + sound.carried) / PSG_CLOCKS, listen);
	}
}

static int64_t speechAt(int64_t cycle) {
	return arcCycles(&sound.speechClock, arcTicks(&sound.clock, cycle));
}

static const uint8_t half[4] = { 48, 24, 32, 0 };  // of VCK's period, by S1 and S2. With both the chip waits for somebody else's VCK.

// The first AY-3-8910's port B sets the MSM5205s up. Its pins are high while the port is an input.
static void speechSet(void) {
	const uint8_t* const r = sound.psg[0].chip.regs;
	uint8_t const pins = r[7] & OUTPUT_B ? r[15] : 0xFF, divider = pins >> 2 & 3;
	if (divider != sound.divider) {
		sound.divider = divider;
		sound.edge = half[divider] ? speechAt(sound.cpu.clock) + half[divider] : NEVER;
		sound.cpu.held = 1;          // (its run ends here: what comes next may be nearer now)
	}
	sound.wide = pins >> 4 & 1, sound.quiet = pins & 3;
}

// The M62's second AY-3-8910 has its drums on port A.
static void beat(void) {
	const uint8_t* const r = sound.psg[1].chip.regs;
	uint8_t const pins = (r[7] & OUTPUT_A ? r[14] : 0xFF) & 15;
	if (pins != sound.beaten) {
		unsigned const i = beats.count < BEATS ? beats.count++ : BEATS - 1;
		beats.at[i] = (uint32_t) ((sound.cpu.clock + sound.carried) / SAMPLE), beats.pins[i] = sound.beaten = pins;
	}
}

static void speechEvent(int64_t at, uint64_t tick) {
	if (at == sound.capture) {
		int16_t level[2] = { 0 };
		for (unsigned i = 0; i < (kind == M52SOUND_SMALL ? 1u : 2u); i++) {
			// (alpha1v's program only wants VCK and never has anything to say, but doesn't hold the chip in reset for that. What would
			// be heard of it isn't known: with nibbles of 0 it would run past its top twice a second, a loud thump each time. Taken as silent.)
			if ((sound.quiet | ~sound.fed) >> i & 1) {
				msm5205Reset(&sound.speech[i]);
			} else {
				level[i] = (int16_t) msm5205Next(&sound.speech[i], sound.nibble[i]);
			}
		}
		arcDacTo(&sound.dac, SAMPLE, arcCycles(&sound.clock, tick), &spoken);
		arcDacLevels(&sound.dac, level[0], level[1]);
		sound.capture = NEVER;
	}
	if (at == sound.edge) {
		sound.edge = half[sound.divider] ? at + half[sound.divider] : NEVER;
		sound.vck ^= 1;
		if (sound.vck) {
			arc6801Nmi(&sound.cpu);
		} else {
			sound.capture = at + CAPTURE;
		}
	}
}

// --- The 6803's bus ---

static uint8_t nothing(uint16_t address) {
	(void) address;
	return 0;
}

static void speak(unsigned chip, uint8_t data) {
	sound.nibble[chip] = (uint8_t) (sound.wide ? data & 15 : (data & 7) << 1);
	sound.fed |= (uint8_t) (1u << chip);
}

static void heard(void) {
	if (sound.latch & 0x80) {
		arc6801Line(&sound.cpu, false);
	}
}

static void writeOther(uint16_t address, uint8_t data) {
	if (kind == M52SOUND_M62) {
		if (address & 0x800) {
			unsigned const at = address & 3;
			if (!at) {
				heard();
			} else if (at < 3) {
				speak(at - 1, data);
			}
		}
		return;
	}
	unsigned const at = kind == M52SOUND_LARGE ? address >> 13 : address >> 12 & 7;
	if (!at) {
		for (unsigned i = 0; i < 2; i++) {
			if (address >> i & 1) {
				speak(i, data);
			}
		}
	} else if (at == 1) {
		heard();
	}
}

static uint8_t portIn(unsigned port) {
	if (port) {
		return 0;
	}
	unsigned const which = sound.control & TO_FIRST ? 0 : 1;
	if (!which && sound.psg[0].chip.address == PORT_A) {
		return sound.latch;          // (even where the port drives its pins low meanwhile, as in some programs: a TTL latch is the stronger one)
	}
	return sound.control & (TO_FIRST | TO_SECOND) ? psgRead(&sound.psg[which], &wiring[which]) : 0xFF;
}

static void portOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (!port) {
		sound.bus = data;
		return;
	}
	if (sound.control & ~data & STROBE) {
		for (unsigned i = 0; i < 2; i++) {
			if (!(sound.control & (i ? TO_SECOND : TO_FIRST))) {
				continue;
			}
			if (sound.control & IS_NUMBER) {
				psgAddress(&sound.psg[i], sound.bus);
			} else {
				tonesTo(sound.cpu.clock);
				psgWrite(&sound.psg[i], &wiring[i], sound.bus);
			}
		}
		speechSet();
		if (kind == M52SOUND_M62) {
			beat();
		}
	}
	sound.control = data;
}

static void soundTo(uint64_t ticks) {
	for (;;) {
		int64_t const next = sound.edge < sound.capture ? sound.edge : sound.capture;
		uint64_t const tick = next == NEVER ? UINT64_MAX : arcTicks(&sound.speechClock, next);
		arc6801Run(&sound.cpu, &bus, arcCycles(&sound.clock, tick < ticks ? tick : ticks));
		if (sound.cpu.held) {
			sound.cpu.held = 0;
			continue;
		}
		if (tick > ticks) {
			break;
		}
		speechEvent(next, tick);
	}
}

// --- After the chips ---

// The small board's circuit, as MAME has it. (Its list goes on with a filter and a coupling that nobody hears.)
static const discrete_mixer_desc withSupply = {
	DISC_MIXER_IS_RESISTOR, { RES_K(10), RES_K(47), RES_K(2.2) }, { 0, 0, 0 }, { CAP_U(0.1), 0, 0 }, 0, 0, 0, 0, 0, 1
};
static const discrete_mixer_desc withTones = {
	DISC_MIXER_IS_RESISTOR, { RES_K(10), RES_K(2.2) }, { 0, 0 }, { 0, 0 }, 0, RES_K(50), 0, CAP_U(1), 0, 1
};
DISCRETE_SOUND_START(small)
	DISCRETE_INPUTX_STREAM(NODE_01, 0, 1.0, 0)  // the AY-3-8910s
	DISCRETE_INPUTX_STREAM(NODE_02, 1, 1.0, 0)
	DISCRETE_INPUTX_STREAM(NODE_03, 2, 1.0, 0)  // the MSM5205
	DISCRETE_ADDER2(NODE_09, 1, NODE_01, NODE_02)
	DISCRETE_DIVIDE(NODE_10, 1, NODE_09, 2.0)
	DISCRETE_MIXER3(NODE_20, 1, NODE_03, 32767.0, 0, &withSupply)
	DISCRETE_RCFILTER(NODE_25, NODE_20, RES_K(10), CAP_U(0.022))
	DISCRETE_MIXER2(NODE_40, 1, NODE_10, NODE_25, &withTones)
	DISCRETE_OUTPUT(NODE_40, 18.0)
DISCRETE_SOUND_END

// The other two: a plain sum, and what follows from the M62's resistors, capacitors and amplifiers, whose circuit MAME has for a simulator
// of its own. The filters' numbers are for HERTZ / CYCLE / SAMPLE, 55,930 samples a second. All is in 1/256 of the output's steps.
// tones has what the AY-3-8910s say, with their gain, and voice what each of the MSM5205s says: left and right.

// Where a wire is, in 2^-20 V, that outputs pull up to 5 V and `down` nanosiemens (and 1/256 of them here) pull down, with `there` coming in otherwise
static int64_t wire(int64_t up, int64_t down, int64_t there) {
	return (up * (5 << 20) + there) / (up + down);
}

// The M62's: tones has the pull on both wires, and drum what the drums' amplifier says, in V.
static int32_t mixM62(const int32_t tones[2], const int32_t voice[2], double drum) {
	enum { HIGH_DOWN = 2227660, BASS_DOWN = 2134327 };  // 470 ohms, and what follows: 10 and 150 kilohms
	enum { HIGH = 164006, BASS = 321581, DRUMS = 607430 };  // 2^16 is as much as comes in: what the resistors of the mix leave
	static const struct ArcPairOf bass = { 41755, -527456269, 259187833 };        // 150 kilohms twice, 6.8 and 3.3 nF: 224 Hz
	static const struct ArcPoleOf first = { 8603036, 8603036, 251229385 };        // 10 kilohms and 27 nF, then 10 kilohms twice with
	static const struct ArcPairOf second = { 1061615, -484243513, 220054517 };    // 27 and 6.8 nF: 589 Hz, and 1,175 Hz
	static const struct ArcPoleOf last = { 21340383, 21340383, 225754690 };       // what drives 10 nF: 1,538 Hz
	int64_t const high = wire(tones[0], HIGH_DOWN * INT64_C(256), (INT64_C(160000) * 256) << 20);
	int32_t const low = arcBlock(&sound.filter.bass, 15998, (int32_t) wire(tones[1], BASS_DOWN * INT64_C(256), 0));
	int32_t const speech = arcPole(&sound.filter.first, &first, arcBlock(&sound.filter.in, 494334, voice[0] + voice[1]));
	int64_t const drums = (int32_t) (drum * 1048576), tonal = high * HIGH + (int64_t) arcPair(&sound.filter.low, &bass, low) * BASS;
	int64_t const all = (tonal + drums * DRUMS) / 65536 + arcPair(&sound.filter.second, &second, speech);
	return arcPole(&sound.filter.last, &last, arcBlock(&sound.filter.all, 79634, (int32_t) all));
}

static unsigned mixCircuit(int32_t* sums) {
	unsigned const n = circuit->count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(circuit, sums, n);
	return n;
}

// How loud the M62 is, is a choice: at MAME's level the loudest moments of battroad, kidniki, spelunk2, horizon and others are cut off. At this one, in
// 256ths of it, nothing is but some samples in kidniki and spelunkr.
enum { M62_LEVEL = 141 };

static unsigned mixChips(int32_t* sums) {
	static int32_t voice[2 * ARC_SOUND_MAX];
	unsigned const n = spoken.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0])), memset(voice, 0, 2 * n * sizeof(voice[0]));
	arcStreamMix(&tones[0], sums, n);
	arcStreamMix(&tones[1], sums, n);
	arcStreamMix(&spoken, voice, n);
	for (unsigned i = 0, b = 0; i < 2 * n; i += 2) {
		if (kind != M52SOUND_M62) {
			sums[i] = sums[i + 1] = sums[i] + voice[i] + voice[i + 1];
			continue;
		}
		for (; b < beats.count && beats.at[b] <= i / 2; b++) {
			drumsPins(beats.pins[b]);
		}
		int32_t const level = mixM62(&sums[i], &voice[i], drumsNext());
		sums[i] = sums[i + 1] = arcMameLike ? level : (int32_t) ((int64_t) level * M62_LEVEL / 256);
	}
	if (beats.count) {
		drumsPins(sound.beaten), beats.count = 0;
	}
	return n;
}

// --- The board's side ---

static struct ArcStream* const streams[] = { &tones[0], &tones[1], &spoken };

static void clockSet(void) {
	sound.clock.hertz = HERTZ, sound.clock.base = (uint64_t) ticksBase * CYCLE;
	sound.speechClock.hertz = SPEECH_HERTZ, sound.speechClock.base = ticksBase;
}

static void loaded(void) {
	clockSet();
	sound.clock.rest %= sound.clock.base, sound.speechClock.rest %= sound.speechClock.base;
	arc6801Loaded(&sound.cpu);
	for (unsigned i = 0; i < 2; i++) {
		psgLoaded(&sound.psg[i]);
		msm5205Loaded(&sound.speech[i]);
	}
	arcDacLoaded(&sound.dac, SAMPLE);
	for (unsigned i = 0; i < 3; i++) {
		arcStreamLoaded(streams[i]);
	}
	sound.divider &= 3, sound.vck &= 1, sound.carried &= PSG_CLOCKS - 1, sound.beaten &= 15;
	sound.edge = sound.edge < 0 ? 0 : sound.edge, sound.capture = sound.capture < 0 ? 0 : sound.capture;
}

bool m52SoundLoad(enum M52Sound which, const struct ArcMemory* program, uint32_t base) {
	unsigned const first = which == M52SOUND_SMALL ? 0x20 : 0x40, mask = which == M52SOUND_SMALL ? 0x7F : 0xFF;
	if (!program || program->size < (mask + 1u) << 8) {
		return false;
	}
	kind = which, rom = program->data, ticksBase = base;
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6803, bus.read = nothing, bus.write = writeOther, bus.in = portIn, bus.out = portOut;
	for (unsigned page = 0; page < 256; page++) {
		bus.pages[page] = (page & mask) >= first ? rom + ((page & mask) << 8) : NULL;
	}
	arcStatePart(&sound, sizeof(sound), loaded);
	for (unsigned i = 0; i < 3; i++) {
		arcStreamPart(streams[i]);
	}
	arcOutput.soundRate = which == M52SOUND_SMALL ? (double) ARC_DISCRETE_RATE : CHIP_RATE;
	circuit = NULL;
	if (which == M52SOUND_SMALL) {
		char problem[128];
		if (!arcDiscreteLoad(small, base, NULL, problem, sizeof(problem))) {
			return false;
		}
		circuit = arcDiscreteOutput(0, arcOutput.soundRate, 1.0);
		arcDiscreteStream(0, &tones[0], CHIP_RATE, 1.0);
		arcDiscreteStream(1, &tones[1], CHIP_RATE, 1.0);
		arcDiscreteStream(2, &spoken, CHIP_RATE, 8.0);
	} else if (which == M52SOUND_M62) {
		drumsLoad(CHIP_RATE);
	}
	return true;
}

void m52SoundPower(void) {
	static const double toneGain[] = { 1.0, 0.8, 1.0 }, voiceGain[] = { 1.0, 6.4, 27.5582 };  // (the small board's circuit has its own)
	memset(&sound, 0, sizeof(sound));
	clockSet();
	for (unsigned i = 0; i < 2; i++) {
		psgPower(&sound.psg[i]);
		arcStreamSet(&tones[i], CHIP_RATE, CHIP_RATE, toneGain[kind]);
	}
	arcDacPower(&sound.dac);
	arcStreamSet(&spoken, CHIP_RATE, CHIP_RATE, voiceGain[kind]);
	if (circuit) {
		arcDiscretePower();
	} else if (kind == M52SOUND_M62) {
		drumsPower();
	}
	beats.count = 0;
	sound.edge = sound.capture = NEVER;
	sound.divider = 3, sound.beaten = 15;
	arc6801Power(&sound.cpu, &bus);
	arc6801Line(&sound.cpu, true);
	speechSet();
}

void m52SoundSend(uint64_t ticks, uint8_t data) {
	soundTo(ticks);
	sound.latch = data;
	if (!(data & 0x80)) {
		arc6801Line(&sound.cpu, true);
	}
}

void m52SoundFrame(uint32_t length) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	int64_t const end = arcCycles(&sound.clock, length);
	soundTo(length);
	tonesTo(end);
	arcDacTo(&sound.dac, SAMPLE, end, &spoken);

	if (circuit) {
		arcDiscreteFrame(length);
	}
	arcSoundFinish(sums, circuit ? mixCircuit(sums) : mixChips(sums));

	int64_t const passed = arcClockFrame(&sound.clock, length), speech = arcClockFrame(&sound.speechClock, length);
	arc6801Frame(&sound.cpu, passed);
	for (unsigned i = 0; i < 2; i++) {
		psgFrame(&sound.psg[i], (passed + sound.carried) / PSG_CLOCKS);
	}
	sound.carried = (uint8_t) ((passed + sound.carried) % PSG_CLOCKS);
	arcDacFrame(&sound.dac, passed);
	sound.edge -= sound.edge == NEVER ? 0 : speech, sound.capture -= sound.capture == NEVER ? 0 : speech;
}

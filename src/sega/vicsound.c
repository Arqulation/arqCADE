/* Copyright (c) Derrick Renaud, Couriersud, Aaron Giles, Ariane Fugmann, Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/vicdual_a.cpp, sega/vicdual.cpp and sega/vicdual-97271p.cpp (BSD-3-Clause). */

#include "vicsound.h"
#include "../discrete/discrete.h"
#include "../pit8253.h"
#include "../psg.h"
#include "../samples.h"

#include "mcs48.h"

#include <string.h>

enum {
	MIX_HERTZ = 48000, MUSIC_HERTZ = 3579545, MUSIC_CYCLE = 15, CHIP_DIVIDER = 3,  // the music board's crystal, and what its parts make of it
	PSG_STEPS = 4, PIT_CLOCKS = 25,                                                // to a sample
	CUES = 24, SOUNDS = 13, INPUTS = 7, RUNS = 0x10, TELLS = 0x08,                 // the music's bits of the second port
};

// --- The recordings ---

enum How { FALLING = 0, RISING = 1, LOOPED = 2, STOPS = 4, HELD = LOOPED | STOPS };  // set off at which edge of its bit, and whether the other ends it
struct Cue { uint8_t port, bit, how, channel, sound; };
struct Pack {
	const char* name;
	uint8_t rest;                      // the ports as they start
	const char* sounds[SOUNDS + 1];
	struct Cue cues[CUES];             // up to one with a bit of 8
};
enum { END = 8 };

static const struct Pack packs[] = {
	{ "depthch", 0, { "longex", "shortex", "spray", "bonus", "sonar" },
		{ { 0, 0, RISING, 0, 0 }, { 0, 1, RISING, 1, 1 }, { 0, 2, RISING, 2, 2 }, { 0, 3, RISING | HELD, 4, 4 }, { 0, 3, FALLING, 3, 3 }, { .bit = END } } },
	{ "invinco", 0, { "saucer", "move1", "move2", "fire", "invhit", "shiphit" },
		{ { 0, 2, FALLING, 0, 0 }, { 0, 3, FALLING, 1, 1 }, { 0, 4, FALLING, 2, 2 }, { 0, 5, FALLING, 3, 3 }, { 0, 6, FALLING, 4, 4 }, { 0, 7, FALLING, 5, 5 },
			{ .bit = END } } },
	{ "pulsar", 0, { "clang", "key", "alienhit", "phit", "ashoot", "pshoot", "bonus", "sizzle", "gate", "birth", "hbeat", "movmaze" },
		{ { 0, 0, FALLING, 0, 0 }, { 0, 1, FALLING, 1, 1 }, { 0, 2, FALLING, 2, 2 }, { 0, 3, FALLING, 3, 3 }, { 0, 4, FALLING, 4, 4 }, { 0, 5, FALLING, 5, 5 },
			{ 0, 6, FALLING, 6, 6 }, { 1, 0, FALLING, 7, 7 }, { 1, 1, FALLING | STOPS, 0, 8 }, { 1, 2, FALLING, 9, 9 }, { 1, 3, FALLING | HELD, 10, 10 },
			{ 1, 4, FALLING | HELD, 11, 11 }, { .bit = END } } },
	{ "carnival", 0, { "bear", "bonus1", "bonus2", "clang", "duck1", "duck2", "duck3", "pipehit", "ranking", "rifle" },
		{ { 0, 0, FALLING, 9, 9 }, { 0, 1, FALLING, 3, 3 }, { 0, 2, FALLING | HELD, 4, 4 }, { 0, 3, FALLING | HELD, 5, 5 }, { 0, 4, FALLING | HELD, 6, 6 },
			{ 0, 5, FALLING, 7, 7 }, { 0, 6, FALLING, 1, 1 }, { 0, 7, FALLING, 2, 2 }, { 1, 2, FALLING, 0, 0 }, { 1, 5, FALLING, 8, 8 }, { .bit = END } } },
	{ "nsub", 0xFF, { "SND_EXPL_L0", "SND_EXPL_L1", "SND_SONAR", "SND_LAUNCH0", "SND_LAUNCH1", "SND_WARNING0", "SND_WARNING1", "SND_EXPL_S0", "SND_EXPL_S1",
		"SND_BONUS0", "SND_BONUS1", "SND_CODE", "SND_BOAT" },
		{ { 0, 0, FALLING | HELD, 5, 5 }, { 0, 0, RISING | STOPS, 6, 6 }, { 0, 1, FALLING | HELD, 2, 2 }, { 0, 2, FALLING | HELD, 3, 3 }, { 0, 2, RISING | STOPS, 4, 4 },
			{ 0, 3, FALLING | HELD, 0, 0 }, { 0, 3, RISING | STOPS, 1, 1 }, { 0, 4, FALLING | HELD, 7, 7 }, { 0, 4, RISING | STOPS, 8, 8 },
			{ 0, 5, FALLING | HELD, 9, 9 }, { 0, 5, RISING | STOPS, 10, 10 }, { 0, 6, FALLING | HELD, 11, 11 }, { 0, 7, FALLING | HELD, 12, 12 }, { .bit = END } } },
};

static struct {
	struct ArcSamples samples;
	struct ArcClock mixClock, musicClock, stepClock, pitClock;
	struct Psg psg;
	struct Pit8253 pit;
	int64_t sampled, musicAt, pitAt;   // how far each has got: samples, the 8035's machine cycles, the 8253's clocks
	int32_t pitSum;
	struct Mcs48 music;
	uint8_t port[2];
	uint8_t musicHeld, musicData, musicBus, pitHave;
	uint8_t spare[6];
} sound;
static struct {
	unsigned has;
	uint64_t base;
	const struct Pack* pack;
	const uint8_t* program;
	struct ArcStream* circuit;
} hw;
static struct ArcStream records, tones;

static void recordsTo(uint64_t ticks) {
	int64_t const until = arcCycles(&sound.mixClock, ticks);
	if (until > sound.sampled) {
		arcSamplesTo(&sound.samples, (unsigned) (until - sound.sampled), MIX_HERTZ, &records);
		sound.sampled = until;
	}
}

// --- The circuit ---

#define FAST_OTHERS NODE_01
#define FAST_PLAYER NODE_02
#define CARS NODE_03
#define CRASH NODE_04
#define SCREECH_1 NODE_05
#define SCREECH_2 NODE_06
#define BONUS NODE_07
static const int inputs[INPUTS] = { FAST_OTHERS, FAST_PLAYER, CARS, CRASH, SCREECH_1, SCREECH_2, BONUS };
const uint8_t vicCircuitAlone[INPUTS] = { 3, 0, 6, 2, 1, 4, 5 }, vicCircuitBeside[INPUTS] = { 6, 4, 5, 7, 3, 2, 1 };

#define OTHERS_OUT NODE_200
#define PLAYER_OUT NODE_201
#define CRASH_OUT NODE_202
#define SCREECH_1_OUT NODE_203
#define SCREECH_2_OUT NODE_204
#define BONUS_OUT NODE_205

static const discrete_mixer_desc mixer = {
	DISC_MIXER_IS_RESISTOR, { RES_K(130), RES_K(130), RES_K(100), RES_K(100), RES_K(100), RES_K(10) }, { 0 }, { 0, 0, 0, 0, CAP_N(470), 0 },
	0, RES_K(100), 0, CAP_U(1), 0, 1
};
static const discrete_mixer_desc crashMixer = {
	DISC_MIXER_IS_OP_AMP, { RES_K(50), RES_K(10) }, { 0 }, { CAP_N(100), CAP_U(1) }, 0, RES_K(100), 0, 0, 0, 1
};
static const discrete_inverter_osc_desc screechParts = { DEFAULT_CD40XX_VALUES(12), DISC_INVERTER_IS_TYPE4 };
static const discrete_inverter_osc_desc bonusParts = { DEFAULT_CD40XX_VALUES(12), DISC_INVERTER_IS_TYPE5 | DISC_INVERTER_OUT_IS_LOGIC };
static const discrete_555_desc bonus555 = { DISC_555_OUT_ENERGY | DISC_555_OUT_DC, 12, DEFAULT_555_CHARGE, 12.0 - 0.5 };
static const discrete_555_desc crash555 = { DISC_555_OUT_SQW | DISC_555_OUT_DC | DISC_555_TRIGGER_IS_LOGIC, 12, DEFAULT_555_CHARGE, 12.0 - 0.5 };
static const discrete_555_cc_desc motor555 = { DISC_555_OUT_SQW | DISC_555_OUT_DC, 12, DEFAULT_555_VALUES, 0.6 };
static const discrete_lfsr_desc mm5837 = {  // (its clock at 12 volts is given as anything from 38 to 100 kHz)
	DISC_CLK_IS_FREQ, 17, 0, 13, 16, DISC_LFSR_XOR, DISC_LFSR_NOT_IN0, DISC_LFSR_REPLACE, 1, 0, 16
};
static const discrete_op_amp_filt_info rumble = { .r1 = RES_K(15), .r2 = RES_K(15), .c1 = CAP_N(470), .c2 = CAP_N(47) };

DISCRETE_SOUND_START(circuit)
	DISCRETE_INPUT_LOGIC(FAST_OTHERS)
	DISCRETE_INPUT_LOGIC(FAST_PLAYER)
	DISCRETE_INPUT_LOGIC(CARS)
	DISCRETE_INPUT_LOGIC(CRASH)
	DISCRETE_INPUT_LOGIC(SCREECH_1)
	DISCRETE_INPUT_LOGIC(SCREECH_2)
	DISCRETE_INPUT_LOGIC(BONUS)

	// The player's motor: a 555 whose current goes up with the speed, and three dividers
	DISCRETE_RAMP(NODE_20, 1, CARS, (12 - 10.8) / 7, 12, 10.8, 12)
	DISCRETE_RAMP(NODE_21, 1, FAST_PLAYER, 2.0 / 0.8, 0, -2, 0)
	DISCRETE_ADDER2(NODE_22, 1, NODE_20, NODE_21)
	DISCRETE_555_CC(NODE_25, CARS, NODE_22, RES_K(10), CAP_N(100), 0, 0, RES_K(1), &motor555)
	DISCRETE_COUNTER(NODE_26, 1, 0, NODE_25, 0, 1, DISC_COUNT_UP, 0, DISC_CLK_ON_R_EDGE)
	DISCRETE_COUNTER(NODE_27, 1, 0, NODE_25, 0, 3, DISC_COUNT_UP, 0, DISC_CLK_ON_R_EDGE)
	DISCRETE_COUNTER(NODE_28, 1, 0, NODE_25, 0, 2, DISC_COUNT_UP, 0, DISC_CLK_ON_R_EDGE)
	DISCRETE_TRANSFORM5(NODE_29, NODE_26, NODE_27, NODE_28, 1, 2, "13>24=+0+")
	DISCRETE_MULTIPLY(PLAYER_OUT, NODE_29, 12 / 3)

	// The others' motor
	DISCRETE_RAMP(NODE_30, 1, CARS, (12 - 10.8) / 7, 12, 10.8, 12)
	DISCRETE_RAMP(NODE_31, 1, FAST_OTHERS, 2.0 / 0.8, 0, -2, 0)
	DISCRETE_ADDER2(NODE_32, 1, NODE_30, NODE_31)
	DISCRETE_555_CC(NODE_35, CARS, NODE_32, RES_K(10), CAP_N(100), 0, 0, RES_K(1), &motor555)
	DISCRETE_COUNTER(NODE_36, 1, 0, NODE_35, 0, 1, DISC_COUNT_UP, 0, DISC_CLK_ON_R_EDGE)
	DISCRETE_COUNTER(NODE_37, 1, 0, NODE_35, 0, 3, DISC_COUNT_UP, 0, DISC_CLK_ON_R_EDGE)
	DISCRETE_COUNTER(NODE_38, 1, 0, NODE_35, 0, 2, DISC_COUNT_UP, 0, DISC_CLK_ON_R_EDGE)
	DISCRETE_TRANSFORM5(NODE_39, NODE_36, NODE_37, NODE_38, 1, 2, "13>24=+0+")
	DISCRETE_MULTIPLY(OTHERS_OUT, NODE_39, 12 / 3)

	// Two sets of tires: oscillators of inverters, which noise shakes
	DISCRETE_MULTIPLY(NODE_50, SCREECH_1, 12)
	DISCRETE_LFSR_NOISE(NODE_51, 1, 1, 100000, 12.0, 0, 6.0, &mm5837)
	DISCRETE_INVERTER_OSC(SCREECH_1_OUT, NODE_50, NODE_51, RES_K(10), RES_K(100), CAP_N(47), RES_K(10), &screechParts)
	DISCRETE_MULTIPLY(NODE_60, SCREECH_2, 12)
	DISCRETE_INVERTER_OSC(SCREECH_2_OUT, NODE_60, NODE_51, RES_K(10), RES_K(100), CAP_N(57), RES_K(10), &screechParts)

	// The bonus: one oscillator that switches another's pitch
	DISCRETE_LOGIC_INVERT(NODE_70, BONUS)
	DISCRETE_MULTIPLY(NODE_71, NODE_70, 12)
	DISCRETE_INVERTER_OSC(NODE_73, NODE_71, 0, RES_K(22), RES_M(1), CAP_N(470), RES_M(10), &bonusParts)
	DISCRETE_TRANSFORM3(NODE_74, NODE_73, 200000, 165000, "102*-")
	DISCRETE_555_ASTABLE(NODE_75, 1, NODE_74, RES_K(100), CAP_N(10), &bonus555)
	DISCRETE_MULTIPLY(BONUS_OUT, NODE_75, BONUS)

	// The crash: noise through two filters, for half a second and for one
	DISCRETE_LOGIC_INVERT(NODE_80, CRASH)
	DISCRETE_555_MSTABLE(NODE_81, 1, NODE_80, RES_K(470), CAP_U(1), &crash555)
	DISCRETE_MULTIPLY(NODE_84, NODE_81, NODE_51)
	DISCRETE_FILTER1(NODE_85, 1, NODE_84, 500, DISC_FILTER_BANDPASS)
	DISCRETE_555_MSTABLE(NODE_86, 1, NODE_80, RES_K(470), CAP_U(2.2), &crash555)
	DISCRETE_MULTIPLY(NODE_87, NODE_86, NODE_51)
	DISCRETE_SALLEN_KEY_FILTER(NODE_88, 1, NODE_87, DISC_SALLEN_KEY_LOW_PASS, &rumble)
	DISCRETE_MIXER2(NODE_95, 1, NODE_85, NODE_88, &crashMixer)
	DISCRETE_TRANSFORM2(CRASH_OUT, NODE_95, 12, "01/")

	DISCRETE_MIXER6(NODE_210, 1, PLAYER_OUT, OTHERS_OUT, SCREECH_1_OUT, SCREECH_2_OUT, BONUS_OUT, CRASH_OUT, &mixer)
	DISCRETE_OUTPUT(NODE_210, 37000.0 / 12.0)
DISCRETE_SOUND_END

void vicSoundCircuit(const uint8_t* order, uint8_t data, uint64_t ticks) {
	for (unsigned i = 0; hw.circuit && i < INPUTS; i++) {
		arcDiscreteWrite(ticks, inputs[i], data >> order[i] & 1);
	}
}

// --- The music ---

static const struct PsgWiring wiring = { .steps = PSG_STEPS };

static void pitTo(int64_t clock) {
	while (sound.pitAt < clock) {
		int64_t some = PIT_CLOCKS - sound.pitHave;
		some = some < clock - sound.pitAt ? some : clock - sound.pitAt;
		for (unsigned i = 0; i < PIT8253_COUNTERS; i++) {
			sound.pitSum += (int32_t) pit8253Run(&sound.pit, i, some);
		}
		sound.pitAt += some, sound.pitHave = (uint8_t) (sound.pitHave + some);
		if (sound.pitHave == PIT_CLOCKS) {
			int32_t const level = sound.pitSum * (32768 / PIT_CLOCKS);
			arcStreamAdd(&tones, level, level);
			sound.pitSum = 0, sound.pitHave = 0;
		}
	}
}

static void tonesTo(uint64_t ticks) {
	if (hw.has & VIC_PIT) {
		pitTo(arcCycles(&sound.pitClock, ticks));
	} else {
		psgTo(&sound.psg, &wiring, arcCycles(&sound.stepClock, ticks), &tones);
	}
}

static void musicOut(int port, uint8_t data) {
	uint8_t const before = sound.musicBus;
	if (port == 1) {
		sound.musicData = data;
	} else if (port == 2) {
		sound.musicBus = data;
	}
	if (hw.has & VIC_PIT ? port == 2 && data & ~before & 0x80 : sound.musicBus & 0x40) {
		tonesTo(arcTicks(&sound.musicClock, sound.musicAt));
		if (hw.has & VIC_PIT) {
			pit8253Write(&sound.pit, data >> 5 & 3, sound.musicData);
		} else if (sound.musicBus & 0x80) {
			psgAddress(&sound.psg, sound.musicData);
		} else {
			psgWrite(&sound.psg, &wiring, sound.musicData);
		}
	}
}

#define MCS48_NAME(x) vicMusic##x
#define MCS48_BUS void
#define MCS48_ROM(m, a) ((void) (m), hw.program[(a) & 0x3FF])
#define MCS48_XRD(m, a) ((void) (a), (uint8_t) 0xFF)
#define MCS48_XWR(m, a, v) ((void) (a), (void) (v))
#define MCS48_IN(m, p) ((void) (m), (void) (p), (uint8_t) 0xFF)
#define MCS48_OUT(m, p, v) ((void) (m), musicOut(p, v))
#define MCS48_T0(m) 0
#define MCS48_T1(m) (sound.port[1] & TELLS ? 0 : 1)
#define MCS48_INT(m) 1
#define MCS48_EXPANDER(m, op, p, v) ((void) (op), (void) (p), (void) (v), (uint8_t) 0x0F)
#define MCS48_RAM_MASK 0x3F
#include "mcs48.inc"

static void musicTo(uint64_t ticks) {
	int64_t const until = arcCycles(&sound.musicClock, ticks);
	while (sound.musicAt < until && !sound.musicHeld) {
		sound.musicAt += vicMusicStep(NULL, &sound.music);
	}
	sound.musicAt = sound.musicAt > until ? sound.musicAt : until;
}

// --- For the board ---

void vicSoundBits(unsigned port, uint8_t data, uint64_t ticks) {
	uint8_t const changed = sound.port[port] ^ data;
	if (!changed) {
		return;
	}
	if (hw.program && port) {
		musicTo(ticks);
		if (changed & RUNS && !(data & RUNS)) {
			vicMusicReset(&sound.music);
		}
		sound.musicHeld = !(data & RUNS);
	}
	sound.port[port] = data;
	recordsTo(ticks);
	for (const struct Cue* c = hw.pack ? hw.pack->cues : NULL; c && c->bit != END; c++) {
		if (c->port == port && changed >> c->bit & 1) {
			if ((data >> c->bit & 1) == (c->how & RISING)) {
				arcSampleStart(&sound.samples, c->channel, c->sound, c->how & LOOPED);
			} else if (c->how & STOPS) {
				arcSampleStop(&sound.samples, c->channel);
			}
		}
	}
}

static void clocksSet(void) {
	sound.mixClock.hertz = MIX_HERTZ, sound.mixClock.base = hw.base;
	sound.musicClock.hertz = sound.stepClock.hertz = sound.pitClock.hertz = MUSIC_HERTZ;
	sound.musicClock.base = hw.base * MUSIC_CYCLE, sound.stepClock.base = hw.base * CHIP_DIVIDER * PSG_CLOCKS, sound.pitClock.base = hw.base * CHIP_DIVIDER;
}

static void stateLoaded(void) {
	clocksSet();
	sound.mixClock.rest %= sound.mixClock.base, sound.musicClock.rest %= sound.musicClock.base;
	sound.stepClock.rest %= sound.stepClock.base, sound.pitClock.rest %= sound.pitClock.base;
	psgLoaded(&sound.psg);
	pit8253Loaded(&sound.pit);
	vicMusicLoaded(&sound.music);
	arcStreamLoaded(&records);
	arcStreamLoaded(&tones);
	sound.sampled = 0, sound.pitHave %= PIT_CLOCKS, sound.musicHeld &= 1;
	sound.pitSum = sound.pitSum < 0 || sound.pitSum > PIT8253_COUNTERS * PIT_CLOCKS ? 0 : sound.pitSum;
	sound.musicAt = sound.musicAt < 0 || sound.musicAt > 100 ? 0 : sound.musicAt, sound.pitAt = 0;
}

bool vicSoundLoad(unsigned has, const char* pack, uint64_t base, char* problem, size_t size) {
	const struct ArcMemory* const program = has & VIC_MUSIC ? arcMemory("audiocpu") : NULL;
	memset(&hw, 0, sizeof(hw));
	hw.has = has, hw.base = base, hw.program = program && program->size >= 0x400 ? program->data : NULL;
	for (unsigned i = 0; pack && i < sizeof(packs) / sizeof(packs[0]); i++) {
		if (!strcmp(packs[i].name, pack)) {
			hw.pack = &packs[i];
			arcSamplesLoad(pack, packs[i].sounds, problem, size);
		}
	}
	if (has & VIC_CIRCUIT) {
		if (!arcDiscreteLoad(circuit, base, NULL, problem, size)) {
			return false;
		}
		hw.circuit = arcDiscreteOutput(0, MIX_HERTZ, 1.0);
	}
	arcOutput.soundRate = MIX_HERTZ;
	arcStatePart(&sound, sizeof(sound), stateLoaded);
	arcStreamPart(&records);
	arcStreamPart(&tones);
	return true;
}

void vicSoundUnload(void) {
	memset(&hw, 0, sizeof(hw));
}

void vicSoundPower(void) {
	memset(&sound, 0, sizeof(sound));
	clocksSet();
	arcSamplesPower(&sound.samples);
	psgPower(&sound.psg);
	pit8253Power(&sound.pit);
	vicMusicReset(&sound.music);
	sound.port[0] = sound.port[1] = hw.pack ? hw.pack->rest : 0;
	if (hw.circuit) {
		arcDiscretePower();
	}
	arcStreamSet(&records, MIX_HERTZ, MIX_HERTZ, 0.5);
	double const chip = (double) MUSIC_HERTZ / CHIP_DIVIDER;
	arcStreamSet(&tones, hw.has & VIC_PIT ? chip / PIT_CLOCKS : chip / PSG_CLOCKS / PSG_STEPS, MIX_HERTZ, hw.has & VIC_PIT ? 0.15 : 0.125);
}

void vicSoundFrame(uint64_t ticks) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	recordsTo(ticks);
	if (hw.program) {
		musicTo(ticks);
		tonesTo(ticks);
	}
	if (hw.circuit) {
		arcDiscreteFrame(ticks);
	}
	unsigned const n = records.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&records, sums, n);
	arcStreamMix(&tones, sums, n);
	if (hw.circuit) {
		arcStreamMix(hw.circuit, sums, n);
	}
	arcSoundFinish(sums, n);
	arcClockFrame(&sound.mixClock, ticks);
	sound.sampled = 0;
	if (hw.program) {
		sound.musicAt -= arcClockFrame(&sound.musicClock, ticks);
	}
	if (hw.has & VIC_PIT) {
		sound.pitAt -= arcClockFrame(&sound.pitClock, ticks);
	} else if (hw.program) {
		psgFrame(&sound.psg, arcClockFrame(&sound.stepClock, ticks));
	}
}

/* Copyright (c) Mike Balfour, Derrick Renaud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/canyon_a.cpp, copsnrob_a.cpp and nitedrvr_a.cpp (BSD-3-Clause). */

// The sound circuits of three of Atari's boards of 1976 and 1977: motors whose tones are divided out of one oscillator, noise from shift registers,
// and what each game adds. copsnrob's shots and its screeching tires aren't in MAME's circuit yet, nor here.

#include "atarimonocircuits.h"
#include "../discrete/node.h"

#include <math.h>
#include <string.h>

// --- copsnrob's own kinds of nodes ---

#define NOISE_HIGH 4.2
struct Noise {                     // two outputs, of neighboring stages of a shift register of 16
	double used;
	uint8_t phase, low, high, isSplit[2], spare[3];
};
struct NoiseSet { double half; };  // of its clock's period

static void noiseReset(struct ArcNode* n) {
	((struct NoiseSet*) n->set)->half = 0.5 / IN(0);
	memset(n->state, 0, sizeof(struct Noise));
}

static void noiseStep(struct ArcNode* n) {
	struct Noise* const s = n->state;
	double const half = ((const struct NoiseSet*) n->set)->half;
	unsigned const last = s->low >> 4 & 3u;
	s->used += sampleTime;
	if (s->used > half) {
		s->used -= half;
		s->phase ^= 1;
		if (s->phase) {
			unsigned const in = ~((s->low >> 6) ^ s->high) & 1u;
			s->low = (uint8_t) (s->low << 1 | s->high >> 7);
			s->high = (uint8_t) (s->high << 1 | in);
			s->high = s->high == 0xFF ? 0 : s->high;
			double const part = s->used / sampleTime;
			for (unsigned i = 0; i < 2; i++) {
				unsigned const bit = s->low >> (4 + i) & 1u;
				if (bit != (last >> i & 1)) {
					SET(i, NOISE_HIGH * (bit ? part : 1.0 - part));
					s->isSplit[i] = 1;
				}
			}
		}
	} else {
		for (unsigned i = 0; i < 2; i++) {
			if (s->isSplit[i]) {
				SET(i, NOISE_HIGH * (last >> i & 1));
				s->isSplit[i] = 0;
			}
		}
	}
}

static const struct ArcNodeKind arcNode_noise = { .step = noiseStep, .reset = noiseReset, .outputs = 2, .state = sizeof(struct Noise),
	.set = sizeof(struct NoiseSet) };

#define ONCE_HIGH (5.0 - 0.5)
struct Once { double level; int64_t isOn; };                      // a 555 that makes one pulse
struct OnceSet { double rc, part; };

static void zingsOnceReset(struct ArcNode* n) {
	struct OnceSet* const s = n->set;
	s->rc = IN(1) * IN(2), s->part = rcCharge(s->rc);
	memset(n->state, 0, sizeof(struct Once));
	SET(0, 0);
}

static void zingsOnceStep(struct ArcNode* n) {
	const struct OnceSet* const s = n->set;
	struct Once* const o = n->state;
	double const threshold = 5.0 * 2 / 3;
	bool const isAsked = IN(0) < 5.0 / 3;
	double time = 0;
	o->isOn = isAsked || o->isOn;
	if (o->isOn) {
		double const way = ONCE_HIGH - o->level;
		o->level += way * s->part;
		if (!isAsked && o->level > threshold) {
			o->isOn = 0;
			time = s->rc * arcLog(1.0 / (1.0 - ((o->level - threshold) / way)));
			o->level = threshold;
			o->level -= o->level * rcChargeIn(s->rc, time);
			time /= sampleTime;
		}
	} else {
		if (o->level == 0) {
			return;
		}
		o->level -= o->level * s->part;
		o->level = o->level < 0.000001 ? 0 : o->level;
	}
	SET(0, time > 0 ? ONCE_HIGH * time : o->isOn ? ONCE_HIGH : 0.0);
}

static const struct ArcNodeKind arcNode_zingsOnce = { .step = zingsOnceStep, .reset = zingsOnceReset, .outputs = 1, .state = sizeof(struct Once),
	.set = sizeof(struct OnceSet) };

#define ZINGS_HIGH 4.5
struct Zings { double level[2]; int64_t isOn; };                  // a 555 that runs while its first input is high, which bends its thresholds as well
struct ZingsSet { double rc, through, part[2]; };

static void zingsReset(struct ArcNode* n) {
	struct ZingsSet* const s = n->set;
	s->through = RES_3_PARALLEL(IN(1), RES_K(10), RES_K(5));
	s->rc = IN(2) * IN(4);
	s->part[0] = rcCharge(IN(1) * IN(3)), s->part[1] = rcCharge(s->rc);
	memset(n->state, 0, sizeof(struct Zings));
}

static void zingsStep(struct ArcNode* n) {
	const struct ZingsSet* const s = n->set;
	struct Zings* const z = n->state;
	double const in = IN(0);
	double const middle = (5.0 / RES_K(5) + in / IN(1)) * s->through, way = middle - z->level[0];
	z->level[0] = fabs(way) < 0.000001 ? middle : z->level[0] + way * s->part[0];
	double level = z->level[1];
	if (in < 0.7) {
		z->isOn = 0;
		if (level != 0) {                           // (what is left goes to the output only)
			level -= level * s->part[1];
			SET(0, level < 0.000001 ? 0.0 : level);
		}
		return;
	}
	double const threshold = z->level[0] * 2 / 3, trigger = z->level[0] / 3;
	if (z->isOn) {
		double const up = ZINGS_HIGH - level;
		level += up * s->part[1];
		if (level > threshold) {
			z->isOn = 0;
			double const time = s->rc * arcLog(1.0 / (1.0 - ((level - threshold) / up)));
			level = threshold - threshold * rcChargeIn(s->rc, time);
		}
	} else {
		double const down = level;
		level -= down * s->part[1];
		if (level < trigger) {
			z->isOn = 1;
			if (down > 0) {
				double const time = s->rc * arcLog(1.0 / (1.0 - ((trigger - level) / down)));
				level = trigger + (ZINGS_HIGH - trigger) * rcChargeIn(s->rc, time);
			}
		}
	}
	z->level[1] = level > 0 ? level : 0.0;
	SET(0, z->level[1]);
}

static const struct ArcNodeKind arcNode_zings = { .step = zingsStep, .reset = zingsReset, .outputs = 1, .state = sizeof(struct Zings),
	.set = sizeof(struct ZingsSet) };

// --- The circuits ---

#define CANYON_MOTORSND1 NODE_10
#define CANYON_MOTORSND2 NODE_11
#define CANYON_EXPLODESND NODE_12
#define CANYON_WHISTLESND1 NODE_13
#define CANYON_WHISTLESND2 NODE_14
#define CANYON_NOISE NODE_15
static const discrete_555_desc canyonWhistl555 = { DISC_555_OUT_CAP | DISC_555_OUT_AC, 5, DEFAULT_555_VALUES };
static const discrete_lfsr_desc canyon_lfsr = { DISC_CLK_IS_FREQ, 16, 0, 6, 8, DISC_LFSR_XNOR, DISC_LFSR_OR, DISC_LFSR_REPLACE, 0x000001, 0, 15 };
enum { CANYON_MOTOR1_PERCENT = 20, CANYON_MOTOR2_PERCENT = 30, CANYON_WHISTLE1_PERCENT = 70, CANYON_WHISTLE2_PERCENT = 80 };  // how the trimmers stand
#define CANYON_AT(_node, _num) NODE_RELATIVE(_node, _num)
#define CANYON_MOTOR(_output, _data, _attract, _num, _percent) \
	DISCRETE_RCFILTER(CANYON_AT(NODE_20, _num), _data, 123000, 1e-6) \
	DISCRETE_ADJUSTMENT(CANYON_AT(NODE_21, _num), (214.0 - 27.0) / 12 / 15, (4416.0 - 27.0) / 12 / 15, DISC_LOGADJ, _percent) \
	DISCRETE_MULTIPLY(CANYON_AT(NODE_22, _num), CANYON_AT(NODE_20, _num), CANYON_AT(NODE_21, _num)) \
	DISCRETE_MULTADD(CANYON_AT(NODE_23, _num), CANYON_AT(NODE_22, _num), 2, 27.0 / 6) \
	DISCRETE_SQUAREWAVE(CANYON_AT(NODE_24, _num), 1, CANYON_AT(NODE_23, _num), (142.9 / 3), 50.0, 0, 0) \
	DISCRETE_RCFILTER(CANYON_AT(NODE_25, _num), CANYON_AT(NODE_24, _num), 10000, 1e-7) \
	DISCRETE_MULTADD(CANYON_AT(NODE_26, _num), CANYON_AT(NODE_22, _num), 3, 27.0 / 4) \
	DISCRETE_SQUAREWAVE(CANYON_AT(NODE_27, _num), 1, CANYON_AT(NODE_26, _num), (142.9 / 3), 50.0, 0, 0) \
	DISCRETE_RCFILTER(CANYON_AT(NODE_28, _num), CANYON_AT(NODE_27, _num), 10000, 1e-7) \
	DISCRETE_MULTADD(CANYON_AT(NODE_29, _num), CANYON_AT(NODE_22, _num), 4, 27.0 / 3) \
	DISCRETE_SQUAREWAVE(CANYON_AT(NODE_30, _num), 1, CANYON_AT(NODE_29, _num), (142.9 / 3), 100.0 / 3, 0, 360.0 / 3) \
	DISCRETE_RCFILTER(CANYON_AT(NODE_31, _num), CANYON_AT(NODE_30, _num), 10000, 1e-7) \
	DISCRETE_ADDER3(_output, _attract, CANYON_AT(NODE_25, _num), CANYON_AT(NODE_28, _num), CANYON_AT(NODE_31, _num))
#define CANYON_WHISTLE(_output, _enable, _num, _percent) \
	DISCRETE_ADJUSTMENT(CANYON_AT(NODE_70, _num), 50000, 100000, DISC_LINADJ, _percent) \
	DISCRETE_MULTADD(CANYON_AT(NODE_71, _num), _enable, 3.05 - 0.33, 0.33) \
	DISCRETE_RCDISC2(CANYON_AT(NODE_72, _num), _enable, CANYON_AT(NODE_71, _num), 1.0, CANYON_AT(NODE_71, _num), 68000.0, 2.2e-5) \
	DISCRETE_555_ASTABLE_CV(CANYON_AT(NODE_73, _num), _enable, 33000, CANYON_AT(NODE_70, _num), 1e-8, CANYON_AT(NODE_72, _num), &canyonWhistl555) \
	DISCRETE_MULTIPLY(_output, CANYON_AT(NODE_73, _num), 519.4 / 3.3)
DISCRETE_SOUND_START(canyon)
	DISCRETE_INPUTX_DATA(CANYON_MOTOR1_DATA, -1, 0x0F, 0)
	DISCRETE_INPUTX_DATA(CANYON_MOTOR2_DATA, -1, 0x0F, 0)
	DISCRETE_INPUT_LOGIC(CANYON_WHISTLE1_EN)
	DISCRETE_INPUT_LOGIC(CANYON_WHISTLE2_EN)
	DISCRETE_INPUT_NOT(CANYON_ATTRACT1_EN)
	DISCRETE_INPUT_NOT(CANYON_ATTRACT2_EN)
	DISCRETE_INPUTX_DATA(CANYON_EXPLODE_DATA, 1000.0 / 15.0, 0, 0.0)
	CANYON_MOTOR(CANYON_MOTORSND1, CANYON_MOTOR1_DATA, CANYON_ATTRACT1_EN, 0, CANYON_MOTOR1_PERCENT)
	CANYON_MOTOR(CANYON_MOTORSND2, CANYON_MOTOR2_DATA, CANYON_ATTRACT2_EN, 20, CANYON_MOTOR2_PERCENT)
	DISCRETE_LOGIC_OR(NODE_60, CANYON_ATTRACT1_EN, CANYON_ATTRACT2_EN)
	DISCRETE_LFSR_NOISE(CANYON_NOISE, NODE_60, NODE_60, 15750.0 / 4, 1.0, 0, 0, &canyon_lfsr)
	DISCRETE_MULTIPLY(NODE_61, CANYON_NOISE, CANYON_EXPLODE_DATA)
	DISCRETE_RCFILTER(CANYON_EXPLODESND, NODE_61, 545, 5e-6)
	CANYON_WHISTLE(CANYON_WHISTLESND1, CANYON_WHISTLE1_EN, 0, CANYON_WHISTLE1_PERCENT)
	CANYON_WHISTLE(CANYON_WHISTLESND2, CANYON_WHISTLE2_EN, 5, CANYON_WHISTLE2_PERCENT)
	DISCRETE_ADDER3(NODE_90, 1, CANYON_MOTORSND1, CANYON_EXPLODESND, CANYON_WHISTLESND1)
	DISCRETE_ADDER3(NODE_91, 1, CANYON_MOTORSND2, CANYON_EXPLODESND, CANYON_WHISTLESND2)
	DISCRETE_OUTPUT(NODE_90, 77)
	DISCRETE_OUTPUT(NODE_91, 77)
DISCRETE_SOUND_END

#define COPSNROB_MOTOR0_SND NODE_11
#define COPSNROB_MOTOR1_SND NODE_12
#define COPSNROB_MOTOR2_SND NODE_13
#define COPSNROB_MOTOR3_SND NODE_14
#define COPSNROB_FZ_SND NODE_15
#define COPSNROB_CRASH_SND NODE_16
#define COPSNROB_SCREECH_SND NODE_17
#define COPSNROB_NOISE_1 NODE_18
#define COPSNROB_NOISE_2 NODE_18_01
#define COPSNROB_R16 RES_K(10)
#define COPSNROB_R18 RES_K(100)
#define COPSNROB_R19 RES_K(100)
#define COPSNROB_R20 RES_K(100)
#define COPSNROB_R21 RES_K(47)
#define COPSNROB_R25 RES_K(47)
#define COPSNROB_R26 RES_K(150)
#define COPSNROB_R27 RES_K(22)
#define COPSNROB_R28 RES_K(18)
#define COPSNROB_R33 RES_K(10)
#define COPSNROB_R35 RES_K(10)
#define COPSNROB_R36 RES_K(15)
#define COPSNROB_R37 RES_K(4.7)
#define COPSNROB_R38 RES_K(15)
#define COPSNROB_R39 RES_K(10)
#define COPSNROB_R41 RES_K(33)
#define COPSNROB_R42 RES_K(33)
#define COPSNROB_R53 RES_K(47)
#define COPSNROB_R56 RES_K(470)
#define COPSNROB_R57 RES_K(820)
#define COPSNROB_R58 RES_K(68)
#define COPSNROB_R64 RES_K(47)
#define COPSNROB_R65 RES_K(4.7)
#define COPSNROB_R69 RES_K(330)
#define COPSNROB_R70 RES_K(330)
#define COPSNROB_R71 RES_K(100)
#define COPSNROB_R72 RES_K(100)
#define COPSNROB_R73 RES_K(47)
#define COPSNROB_R74 RES_K(1)
#define COPSNROB_R75 RES_K(1)
#define COPSNROB_R79 RES_K(2.2)
#define COPSNROB_R80 RES_K(1)
#define COPSNROB_R81 RES_K(8.2)
#define COPSNROB_R82 RES_K(3.9)
#define COPSNROB_R86 RES_K(330)
#define COPSNROB_R87 (820)
#define COPSNROB_R88 RES_K(1)
#define COPSNROB_R89 RES_K(1)
#define COPSNROB_R92 RES_K(100)
#define COPSNROB_R93 RES_K(100)
#define COPSNROB_R94 RES_K(10)
#define COPSNROB_C3 CAP_U(100)
#define COPSNROB_C12 CAP_U(0.1)
#define COPSNROB_C13 CAP_U(0.1)
#define COPSNROB_C17 CAP_U(0.001)
#define COPSNROB_C19 CAP_U(10)
#define COPSNROB_C20 CAP_U(0.01)
#define COPSNROB_C23 CAP_U(0.1)
#define COPSNROB_C24 CAP_U(0.22)
#define COPSNROB_C33 CAP_U(10)
#define COPSNROB_C36 CAP_U(100)
#define COPSNROB_C39 CAP_U(0.1)
#define COPSNROB_C42 CAP_U(0.047)
#define COPSNROB_C43 CAP_U(0.047)
#define COPSNROB_C55 CAP_U(0.1)
#define COPSNROB_C58 CAP_U(0.1)
#define COPSNROB_C59 CAP_U(0.1)
#define COPSNROB_2V (15750/2/2)
static const discrete_555_desc copsnrob_motor23_555_1 = { DISC_555_OUT_SQW, 5, DEFAULT_555_VALUES };
static const discrete_555_desc copsnrob_motor23_555_2 = { DISC_555_OUT_ENERGY | DISC_555_TRIGGER_IS_VOLTAGE, 5, DEFAULT_555_VALUES };
static const discrete_op_amp_filt_info copsnrob_motor23_filter = { COPSNROB_R28, 0, COPSNROB_R87, 0, COPSNROB_R86, COPSNROB_C42, COPSNROB_C43, 0,
	5.0 * RES_VOLTAGE_DIVIDER(COPSNROB_R88, COPSNROB_R89), 5, 0 };
static const discrete_dac_r1_ladder copsnrob_crash_dac = { 4, { COPSNROB_R81, COPSNROB_R82, COPSNROB_R79, COPSNROB_R80 }, 0, 0, 0, COPSNROB_C58 };
static const discrete_mixer_desc copsnrob_final_mixer01 = { DISC_MIXER_IS_RESISTOR, { COPSNROB_R21, COPSNROB_R25, COPSNROB_R33, COPSNROB_R70,
	COPSNROB_R71 }, { 0 }, { 0 }, 0, COPSNROB_R35, 0, COPSNROB_C59, 0, 1 };
static const discrete_dac_r1_ladder copsnrob_motor01_cc_dac = { 1, { COPSNROB_R56 }, 5.0 - 0.5, COPSNROB_R58, COPSNROB_R57, COPSNROB_C33 };
static const discrete_dac_r1_ladder copsnrob_motor01_out_dac = { 4, { COPSNROB_R20, COPSNROB_R18, 0, COPSNROB_R19 }, 0, 0, 0, COPSNROB_C12 };
static const discrete_mixer_desc copsnrob_final_mixer23 = { DISC_MIXER_IS_RESISTOR, { COPSNROB_R93, COPSNROB_R92, COPSNROB_R72, COPSNROB_R69,
	COPSNROB_R16 }, { 0 }, { 0 }, 0, COPSNROB_R94, 0, COPSNROB_C55, 0, 1 };
static const discrete_dac_r1_ladder copsnrob_motor23_cv_dac = { 1, { COPSNROB_R65 }, 5, RES_K(5), RES_K(10), COPSNROB_C36 };
static const discrete_555_cc_desc copsnrob_motor01_555cc = { DISC_555_OUT_COUNT_R | DISCRETE_555_CC_TO_DISCHARGE_PIN, 5, DEFAULT_555_CC_SOURCE, 1, 0.6 };
#define COPSNROB_NODE(_base, _num, _offset) NODE_RELATIVE(_base, _num * 100 + _offset)
#define COPSNROB_MOTOR01_NODE(_num, _offset) COPSNROB_NODE(NODE_20, _num, _offset)
#define COPSNROB_MOTOR23_NODE(_num, _offset) COPSNROB_NODE(NODE_30, _num, _offset)
#define COPSNROB_MOTOR01(_output, _input, _num) \
	DISCRETE_DAC_R1(COPSNROB_MOTOR01_NODE(_num, 0), _input, 4.2, &copsnrob_motor01_cc_dac) \
	DISCRETE_555_CC(COPSNROB_MOTOR01_NODE(_num, 1), 1, COPSNROB_MOTOR01_NODE(_num, 0), COPSNROB_R53, COPSNROB_C20, 0, 0, COPSNROB_R39, &copsnrob_motor01_555cc) \
	DISCRETE_COUNTER(COPSNROB_MOTOR01_NODE(_num, 2), 1, 0, COPSNROB_MOTOR01_NODE(_num, 1), 0, 3, DISC_COUNT_UP, 0, DISC_CLK_BY_COUNT) \
	DISCRETE_COUNTER_7492(COPSNROB_MOTOR01_NODE(_num, 3), 1, 0, COPSNROB_MOTOR01_NODE(_num, 1), DISC_CLK_BY_COUNT) \
	DISCRETE_TRANSFORM3(COPSNROB_MOTOR01_NODE(_num, 4), COPSNROB_MOTOR01_NODE(_num, 2), COPSNROB_MOTOR01_NODE(_num, 3), 2, "02&2/12*+") \
	DISCRETE_DAC_R1(_output, COPSNROB_MOTOR01_NODE(_num, 4), 4.2, &copsnrob_motor01_out_dac)
#define COPSNROB_MOTOR23(_output, _input, _num) \
	DISCRETE_DAC_R1(COPSNROB_MOTOR23_NODE(_num, 0), _input, 4.2, &copsnrob_motor23_cv_dac) \
	DISCRETE_555_ASTABLE_CV(COPSNROB_MOTOR23_NODE(_num, 1), 1, COPSNROB_R64, COPSNROB_R42, COPSNROB_C24, COPSNROB_MOTOR23_NODE(_num, 0), &copsnrob_motor23_555_1) \
	DISCRETE_CRFILTER_VREF(COPSNROB_MOTOR23_NODE(_num, 2), COPSNROB_MOTOR23_NODE(_num, 1), RES_3_PARALLEL(COPSNROB_R27, RES_K(10), RES_K(5)), COPSNROB_C17, \
		5.0 * RES_VOLTAGE_DIVIDER(RES_2_PARALLEL(COPSNROB_R27, RES_K(10)), RES_K(5))) \
	DISCRETE_555_MSTABLE(COPSNROB_MOTOR23_NODE(_num, 3), 1, COPSNROB_MOTOR23_NODE(_num, 2), COPSNROB_R41, COPSNROB_C23, &copsnrob_motor23_555_2) \
	DISCRETE_OP_AMP_FILTER(_output, 1, COPSNROB_MOTOR23_NODE(_num, 3), 0, DISC_OP_AMP_FILTER_IS_BAND_PASS_1M, &copsnrob_motor23_filter)
DISCRETE_SOUND_START(copsnrob)
	DISCRETE_INPUT_LOGIC(COPSNROB_MOTOR0_INV)
	DISCRETE_INPUT_LOGIC(COPSNROB_MOTOR1_INV)
	DISCRETE_INPUT_LOGIC(COPSNROB_MOTOR2_INV)
	DISCRETE_INPUT_LOGIC(COPSNROB_MOTOR3_INV)
	DISCRETE_INPUT_NOT(COPSNROB_CRASH_INV)
	DISCRETE_INPUT_LOGIC(COPSNROB_SCREECH_INV)
	DISCRETE_INPUT_NOT(COPSNROB_AUDIO_ENABLE)
	DISCRETE_CONSTANT(COPSNROB_ZINGS_INV, 4)
	DISCRETE_CONSTANT(COPSNROB_FIRES_INV, 4)
	COPSNROB_MOTOR01(COPSNROB_MOTOR0_SND, COPSNROB_MOTOR0_INV, 0)
	COPSNROB_MOTOR01(COPSNROB_MOTOR1_SND, COPSNROB_MOTOR1_INV, 1)
	COPSNROB_MOTOR23(COPSNROB_MOTOR2_SND, COPSNROB_MOTOR2_INV, 0)
	COPSNROB_MOTOR23(COPSNROB_MOTOR3_SND, COPSNROB_MOTOR3_INV, 1)
	DISCRETE_CUSTOM1(COPSNROB_NOISE_1, noise, COPSNROB_2V, NULL)
	DISCRETE_COUNTER(NODE_40, NODE_41, COPSNROB_CRASH_INV, 92, 0, 15, DISC_COUNT_DOWN, 15, DISC_CLK_IS_FREQ)
	DISCRETE_TRANSFORM2(NODE_41, NODE_40, 0, "01=!")
	DISCRETE_SWITCH(NODE_42, 1, COPSNROB_NOISE_2, 0, NODE_40)
	DISCRETE_DAC_R1(COPSNROB_CRASH_SND, NODE_42, 3.8, &copsnrob_crash_dac)
	DISCRETE_CONSTANT(COPSNROB_SCREECH_SND, 0)
	DISCRETE_CUSTOM3(NODE_60, zingsOnce, COPSNROB_ZINGS_INV, COPSNROB_R38, COPSNROB_C19, NULL)
	DISCRETE_CUSTOM5(NODE_61, zings, NODE_60, COPSNROB_R36, COPSNROB_R37, COPSNROB_C3, COPSNROB_C13, NULL)
	DISCRETE_CRFILTER_VREF(NODE_62, NODE_61, COPSNROB_R26, COPSNROB_C39, 5.0 * RES_VOLTAGE_DIVIDER(COPSNROB_R74, COPSNROB_R75))
	DISCRETE_GAIN(COPSNROB_FZ_SND, NODE_62, COPSNROB_R73 / COPSNROB_R26)
	DISCRETE_MIXER5(NODE_90, COPSNROB_AUDIO_ENABLE, COPSNROB_MOTOR1_SND, COPSNROB_MOTOR0_SND, COPSNROB_FZ_SND, COPSNROB_SCREECH_SND, COPSNROB_CRASH_SND,
		&copsnrob_final_mixer01)
	DISCRETE_MIXER5(NODE_91, COPSNROB_AUDIO_ENABLE, COPSNROB_MOTOR3_SND, COPSNROB_MOTOR2_SND, COPSNROB_CRASH_SND, COPSNROB_SCREECH_SND, COPSNROB_FZ_SND,
		&copsnrob_final_mixer23)
	DISCRETE_OUTPUT(NODE_90, 32767.0 * 3.5)
	DISCRETE_OUTPUT(NODE_91, 32767.0 * 3.5)
DISCRETE_SOUND_END

enum { NITEDRVR_MOTOR_PERCENT = 60 };
static const discrete_lfsr_desc nitedrvr_lfsr = { DISC_CLK_IS_FREQ, 16, 0, 0, 14, DISC_LFSR_XNOR, DISC_LFSR_OR, DISC_LFSR_REPLACE, 0x000001, 0, 15 };
#define NITEDRVR_NOISE NODE_10
#define NITEDRVR_BANG_SND NODE_11
#define NITEDRVR_MOTOR_SND NODE_12
#define NITEDRVR_SCREECH1_SND NODE_13
#define NITEDRVR_SCREECH2_SND NODE_14
DISCRETE_SOUND_START(nitedrvr)
	DISCRETE_INPUTX_DATA(NITEDRVR_BANG_DATA, 1000.0 / 15, 0.0, 0.0)
	DISCRETE_INPUT_LOGIC(NITEDRVR_SKID1_EN)
	DISCRETE_INPUT_LOGIC(NITEDRVR_SKID2_EN)
	DISCRETE_INPUTX_DATA(NITEDRVR_MOTOR_DATA, -1, 0x0F, 0)
	DISCRETE_INPUT_LOGIC(NITEDRVR_CRASH_EN)
	DISCRETE_INPUT_NOT(NITEDRVR_ATTRACT_EN)
	DISCRETE_RCFILTER(NODE_20, NITEDRVR_MOTOR_DATA, 123037, 2.2e-6)
	DISCRETE_ADJUSTMENT(NODE_21, (214.0 - 27.0) / 12 / 31, (4416.0 - 27.0) / 12 / 31, DISC_LOGADJ, NITEDRVR_MOTOR_PERCENT)
	DISCRETE_MULTIPLY(NODE_22, NODE_20, NODE_21)
	DISCRETE_MULTADD(NODE_23, NODE_22, 2, 27.0 / 6)
	DISCRETE_SQUAREWAVE(NODE_24, 1, NODE_23, (786.7 / 3), 50.0, 0, 0)
	DISCRETE_RCFILTER(NODE_25, NODE_24, 10000, 1e-7)
	DISCRETE_MULTADD(NODE_26, NODE_22, 3, 27.0 / 4)
	DISCRETE_SQUAREWAVE(NODE_27, 1, NODE_26, (786.7 / 3), 50.0, 0, 0)
	DISCRETE_RCFILTER(NODE_28, NODE_27, 10000, 1e-7)
	DISCRETE_MULTADD(NODE_29, NODE_22, 4, 27.0 / 3)
	DISCRETE_SQUAREWAVE(NODE_30, 1, NODE_29, (786.7 / 3), 100.0 / 3, 0, 360.0 / 3)
	DISCRETE_RCFILTER(NODE_31, NODE_30, 10000, 1e-7)
	DISCRETE_ADDER3(NITEDRVR_MOTOR_SND, NITEDRVR_ATTRACT_EN, NODE_25, NODE_28, NODE_31)
	DISCRETE_LFSR_NOISE(NITEDRVR_NOISE, NITEDRVR_CRASH_EN, NITEDRVR_CRASH_EN, 15750.0 / 2 / 4, 1.0, 0, 0, &nitedrvr_lfsr)
	DISCRETE_MULTIPLY(NODE_62, NITEDRVR_NOISE, NITEDRVR_BANG_DATA)
	DISCRETE_RCFILTER(NITEDRVR_BANG_SND, NODE_62, 545.6, 3.3e-7)
	DISCRETE_INVERT(NODE_70, NITEDRVR_NOISE)
	DISCRETE_RCFILTER(NODE_71, NODE_70, 1000, 1e-5)
	DISCRETE_MULTADD(NODE_72, NODE_71, 940.0 - 630.0, ((940.0 - 630.0) / 2) + 630.0)
	DISCRETE_SQUAREWAVE(NITEDRVR_SCREECH1_SND, NITEDRVR_SKID1_EN, NODE_72, 226.9, 31.5, 0, 0.0)
	DISCRETE_MULTADD(NODE_75, NODE_71, 1380.0 - 626.0, 626.0 + ((1380.0 - 626.0) / 2))
	DISCRETE_MULTADD(NODE_76, NODE_71, 32.0 - 13.0, 13.0 + ((32.0 - 13.0) / 2))
	DISCRETE_SQUAREWAVE(NITEDRVR_SCREECH2_SND, NITEDRVR_SKID2_EN, NODE_75, 226.9, NODE_76, 0, 0.0)
	DISCRETE_ADDER4(NODE_90, 1, NITEDRVR_MOTOR_SND, NITEDRVR_BANG_SND, NITEDRVR_SCREECH1_SND, NITEDRVR_SCREECH2_SND)
	DISCRETE_OUTPUT(NODE_90, 65534.0 / (786.7 + 1000.0 + 226.9))
DISCRETE_SOUND_END

const struct ArcNodeEntry* canyonCircuit(void) {
	return canyon;
}
const struct ArcNodeEntry* copsnrobCircuit(void) {
	return copsnrob;
}
const struct ArcNodeEntry* nitedrvrCircuit(void) {
	return nitedrvr;
}

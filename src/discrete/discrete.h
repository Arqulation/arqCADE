/* Copyright (c) K.Wilkins, Couriersud, Derrick Renaud, Frank Palazzolo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause */

// Sound circuits, simulated part by part: MAME's discrete sound library in C. A circuit is a list of nodes, each a few
// parts whose level is worked out 48,000 times a second from the levels of others. The lists are written with MAME's own
// macros, so that a board's circuit can be taken over as MAME has it; its src/devices/sound/discrete.h explains every one.
//
//     DISCRETE_SOUND_START(circuit)
//         DISCRETE_INPUT_LOGIC(NODE_01)
//         DISCRETE_RCFILTER(NODE_02, NODE_01, RES_K(10), CAP_U(1))
//         DISCRETE_OUTPUT(NODE_02, 10000)
//     DISCRETE_SOUND_END
//
// Other than in MAME: a trimmer (DISCRETE_ADJUSTMENT) has where it stands, in percent, for a port's name; an inverter's
// description is a discrete_inverter_osc_desc, with DISC_INVERTER_ before its options; and a board that has kinds of
// nodes of its own defines them with node.h. All of it is plain arithmetic in doubles with functions of its own
// (functions.c), so every machine makes the same sound. One circuit runs at a time.

#ifndef ARQCADE_DISCRETE_H
#define ARQCADE_DISCRETE_H

#include "../board.h"

enum { ARC_NODE_INPUTS = 10, ARC_NODE_OUTPUTS = 8, ARC_NODES = 300, ARC_DISCRETE_RATE = 48000, ARC_DISCRETE_OUTPUTS = 8, ARC_DISCRETE_STREAMS = 16 };

struct ArcNodeKind;
struct ArcNodeEntry {
	int node;                         // NODE_01 on, a DSO_ of those below, or 0 at the list's end
	int inputs;
	const struct ArcNodeKind* kind;
	const void* custom;               // the parts, for the kinds that have a table of them
	double values[ARC_NODE_INPUTS];   // of each input: a value, or the number of the node that it is on
};

// --- For boards ---

// Sets a circuit up when a board is loaded, for a board that counts `base` ticks a second. before(ticks), where it isn't
// NULL, is called ahead of any run that a write causes: it brings the chips that the circuit listens to up to that time.
// False if a node is asked for that isn't there, which problem then says. All of its state is registered.
bool arcDiscreteLoad(const struct ArcNodeEntry* circuit, uint64_t base, void (*before)(uint64_t ticks), char* problem, size_t size);
// What its DISCRETE_OUTPUTs give, in their order: a stream to mix at mixRate; a gain of 1 is a full scale of 32768.
struct ArcStream* arcDiscreteOutput(unsigned number, double mixRate, double gain);
// The stream that a DISCRETE_INPUT_STREAM has the number of: a chip at `rate` samples a second whose sample of 1 is a level
// of `level` in the circuit. It is the circuit's alone, which lets go of what it has read: not to be mixed as well.
void arcDiscreteStream(unsigned number, struct ArcStream* stream, double rate, double level);
void arcDiscretePower(void);
void arcDiscreteReset(void);
void arcDiscreteWrite(uint64_t ticks, int node, unsigned data);  // to an input, at a time
void arcDiscreteTo(uint64_t ticks);                              // the sound up to a time
void arcDiscreteFrame(uint64_t ticks);                           // up to the frame's end, which the next one's times count from
double arcDiscreteLevel(int node);                               // as of the last sample
void arcDiscreteFree(void);                                      // (arcUnload does it)

// --- Parts ---

#define RES_R(res) ((double) (res))
#define RES_K(res) ((double) (res) * 1e3)
#define RES_M(res) ((double) (res) * 1e6)
#define CAP_U(cap) ((double) (cap) * 1e-6)
#define CAP_N(cap) ((double) (cap) * 1e-9)
#define CAP_P(cap) ((double) (cap) * 1e-12)
#define RES_VOLTAGE_DIVIDER(r1, r2) ((double) (r2) / ((double) (r1) + (double) (r2)))
#define RES_2_PARALLEL(r1, r2) (((r1) * (r2)) / ((r1) + (r2)))
#define RES_3_PARALLEL(r1, r2, r3) (1.0 / (1.0 / (r1) + 1.0 / (r2) + 1.0 / (r3)))
#define RES_4_PARALLEL(r1, r2, r3, r4) (1.0 / (1.0 / (r1) + 1.0 / (r2) + 1.0 / (r3) + 1.0 / (r4)))
#define RES_5_PARALLEL(r1, r2, r3, r4, r5) (1.0 / (1.0 / (r1) + 1.0 / (r2) + 1.0 / (r3) + 1.0 / (r4) + 1.0 / (r5)))
#define RES_6_PARALLEL(r1, r2, r3, r4, r5, r6) (1.0 / (1.0 / (r1) + 1.0 / (r2) + 1.0 / (r3) + 1.0 / (r4) + 1.0 / (r5) + 1.0 / (r6)))
#define RES_2_SERIAL(r1, r2) ((r1) + (r2))
#define FREQ_OF_555(r1, r2, c) (1.49 / (((r1) + 2 * (r2)) * (c)))
#define TIME_OF_74LS123(r, c) (0.45 * (double) (r) * (double) (c))

// --- The nodes' numbers: NODE_01 to NODE_299, and NODE_xx_01 to NODE_xx_07 for the further outputs of one ---

#define NODE(x) (0x40000000 + (x) * 8)
#define NODE_SUB(x, y) ((x) + (y))
#define NODE_RELATIVE(x, y) ((x) + (y) * 8)
#define ARC_NODE_NAMES(name, x) NODE_##name = NODE(x), NODE_##name##_00 = NODE(x), NODE_##name##_01, NODE_##name##_02, NODE_##name##_03, \
	NODE_##name##_04, NODE_##name##_05, NODE_##name##_06, NODE_##name##_07
#define ARC_NODE_TEN(t) ARC_NODE_NAMES(t##0, t##0), ARC_NODE_NAMES(t##1, t##1), ARC_NODE_NAMES(t##2, t##2), ARC_NODE_NAMES(t##3, t##3), \
	ARC_NODE_NAMES(t##4, t##4), ARC_NODE_NAMES(t##5, t##5), ARC_NODE_NAMES(t##6, t##6), ARC_NODE_NAMES(t##7, t##7), \
	ARC_NODE_NAMES(t##8, t##8), ARC_NODE_NAMES(t##9, t##9)
enum {
	NODE_NC = -1,
	ARC_NODE_NAMES(00, 0), ARC_NODE_NAMES(01, 1), ARC_NODE_NAMES(02, 2), ARC_NODE_NAMES(03, 3), ARC_NODE_NAMES(04, 4),
	ARC_NODE_NAMES(05, 5), ARC_NODE_NAMES(06, 6), ARC_NODE_NAMES(07, 7), ARC_NODE_NAMES(08, 8), ARC_NODE_NAMES(09, 9),
	ARC_NODE_TEN(1), ARC_NODE_TEN(2), ARC_NODE_TEN(3), ARC_NODE_TEN(4), ARC_NODE_TEN(5), ARC_NODE_TEN(6), ARC_NODE_TEN(7),
	ARC_NODE_TEN(8), ARC_NODE_TEN(9), ARC_NODE_TEN(10), ARC_NODE_TEN(11), ARC_NODE_TEN(12), ARC_NODE_TEN(13), ARC_NODE_TEN(14),
	ARC_NODE_TEN(15), ARC_NODE_TEN(16), ARC_NODE_TEN(17), ARC_NODE_TEN(18), ARC_NODE_TEN(19), ARC_NODE_TEN(20), ARC_NODE_TEN(21),
	ARC_NODE_TEN(22), ARC_NODE_TEN(23), ARC_NODE_TEN(24), ARC_NODE_TEN(25), ARC_NODE_TEN(26), ARC_NODE_TEN(27), ARC_NODE_TEN(28), ARC_NODE_TEN(29)
};
#undef ARC_NODE_NAMES
#undef ARC_NODE_TEN

// --- Options ---

#define DEFAULT_TTL_V_LOGIC_1 3.4
#define DISC_LOGADJ 1.0
#define DISC_LINADJ 0.0

// DISCRETE_COMP_ADDER types
#define DISC_COMP_P_CAPACITOR 0x00
#define DISC_COMP_P_RESISTOR 0x01
// clk types
#define DISC_CLK_MASK 0x03
#define DISC_CLK_ON_F_EDGE 0x00
#define DISC_CLK_ON_R_EDGE 0x01
#define DISC_CLK_BY_COUNT 0x02
#define DISC_CLK_IS_FREQ 0x03
#define DISC_COUNT_DOWN 0
#define DISC_COUNT_UP 1
#define DISC_COUNTER_IS_7492 0x08
#define DISC_OUT_MASK 0x30
#define DISC_OUT_DEFAULT 0x00
#define DISC_OUT_IS_ENERGY 0x10
#define DISC_OUT_HAS_XTIME 0x20

// Function possibilities for the LFSR feedback nodes
// 2 inputs, one output
#define DISC_LFSR_XOR 0
#define DISC_LFSR_OR 1
#define DISC_LFSR_AND 2
#define DISC_LFSR_XNOR 3
#define DISC_LFSR_NOR 4
#define DISC_LFSR_NAND 5
#define DISC_LFSR_IN0 6
#define DISC_LFSR_IN1 7
#define DISC_LFSR_NOT_IN0 8
#define DISC_LFSR_NOT_IN1 9
#define DISC_LFSR_REPLACE 10
#define DISC_LFSR_XOR_INV_IN0 11
#define DISC_LFSR_XOR_INV_IN1 12

// LFSR Flag Bits
#define DISC_LFSR_FLAG_OUT_INVERT 0x01
#define DISC_LFSR_FLAG_RESET_TYPE_L 0x00
#define DISC_LFSR_FLAG_RESET_TYPE_H 0x02
#define DISC_LFSR_FLAG_OUTPUT_F0 0x04
#define DISC_LFSR_FLAG_OUTPUT_SR_SN1 0x08

// Sample & Hold supported clock types
#define DISC_SAMPHOLD_REDGE 0
#define DISC_SAMPHOLD_FEDGE 1
#define DISC_SAMPHOLD_HLATCH 2
#define DISC_SAMPHOLD_LLATCH 3

// Shift options
#define DISC_LOGIC_SHIFT__RESET_L 0x00
#define DISC_LOGIC_SHIFT__RESET_H 0x10
#define DISC_LOGIC_SHIFT__LEFT 0x00
#define DISC_LOGIC_SHIFT__RIGHT 0x20

// Maximum number of resistors in ladder chain
#define DISC_LADDER_MAXRES 8

// Filter types
#define DISC_FILTER_LOWPASS 0
#define DISC_FILTER_HIGHPASS 1
#define DISC_FILTER_BANDPASS 2

// Mixer types
#define DISC_MIXER_IS_RESISTOR 0
#define DISC_MIXER_IS_OP_AMP 1
#define DISC_MIXER_IS_OP_AMP_WITH_RI 2  // Used only internally.  Use DISC_MIXER_IS_OP_AMP

// Triggered Op Amp Functions
enum {
	DISC_OP_AMP_TRIGGER_FUNCTION_NONE,
	DISC_OP_AMP_TRIGGER_FUNCTION_TRG0,
	DISC_OP_AMP_TRIGGER_FUNCTION_TRG0_INV,
	DISC_OP_AMP_TRIGGER_FUNCTION_TRG1,
	DISC_OP_AMP_TRIGGER_FUNCTION_TRG1_INV,
	DISC_OP_AMP_TRIGGER_FUNCTION_TRG2,
	DISC_OP_AMP_TRIGGER_FUNCTION_TRG2_INV,
	DISC_OP_AMP_TRIGGER_FUNCTION_TRG01_AND,
	DISC_OP_AMP_TRIGGER_FUNCTION_TRG01_NAND
};

// Common Op Amp Flags and values
#define DISC_OP_AMP_IS_NORTON 0x100
#define OP_AMP_NORTON_VBE 0.5  // This is the norton junction voltage. Used only internally.
#define OP_AMP_VP_RAIL_OFFSET 1.5  // This is how close an op-amp can get to the vP rail. Used only internally.

// Integrate options
#define DISC_INTEGRATE_OP_AMP_1 0x00
#define DISC_INTEGRATE_OP_AMP_2 0x10
// op amp 1 shot types
#define DISC_OP_AMP_1SHT_1 0x00

// Op Amp Filter Options
#define DISC_OP_AMP_FILTER_IS_LOW_PASS_1 0x00
#define DISC_OP_AMP_FILTER_IS_HIGH_PASS_1 0x10
#define DISC_OP_AMP_FILTER_IS_BAND_PASS_1 0x20
#define DISC_OP_AMP_FILTER_IS_BAND_PASS_1M 0x30
#define DISC_OP_AMP_FILTER_IS_HIGH_PASS_0 0x40
#define DISC_OP_AMP_FILTER_IS_BAND_PASS_0 0x50
#define DISC_OP_AMP_FILTER_IS_LOW_PASS_1_A 0x60
#define DISC_OP_AMP_FILTER_TYPE_MASK (0xf0 | DISC_OP_AMP_IS_NORTON)  // Used only internally.

// Sallen-Key filter Options
#define DISC_SALLEN_KEY_LOW_PASS 0x01
#define DISC_SALLEN_KEY_HIGH_PASS 0x02

// Op Amp Oscillator Flags
#define DISC_OP_AMP_OSCILLATOR_TYPE_MASK (0xf0 | DISC_OP_AMP_IS_NORTON)  // Used only internally.
#define DISC_OP_AMP_OSCILLATOR_1 0x00
#define DISC_OP_AMP_OSCILLATOR_2 0x10
#define DISC_OP_AMP_OSCILLATOR_VCO_1 0x20
#define DISC_OP_AMP_OSCILLATOR_VCO_2 0x30
#define DISC_OP_AMP_OSCILLATOR_VCO_3 0x40
#define DISC_OP_AMP_OSCILLATOR_OUT_MASK 0x07
#define DISC_OP_AMP_OSCILLATOR_OUT_CAP 0x00
#define DISC_OP_AMP_OSCILLATOR_OUT_SQW 0x01
#define DISC_OP_AMP_OSCILLATOR_OUT_ENERGY 0x02
#define DISC_OP_AMP_OSCILLATOR_OUT_LOGIC_X 0x03
#define DISC_OP_AMP_OSCILLATOR_OUT_COUNT_F_X 0x04
#define DISC_OP_AMP_OSCILLATOR_OUT_COUNT_R_X 0x05

// Schmitt Oscillator Options
#define DISC_SCHMITT_OSC_IN_IS_LOGIC 0x00
#define DISC_SCHMITT_OSC_IN_IS_VOLTAGE 0x01
#define DISC_SCHMITT_OSC_ENAB_IS_AND 0x00
#define DISC_SCHMITT_OSC_ENAB_IS_NAND 0x02
#define DISC_SCHMITT_OSC_ENAB_IS_OR 0x04
#define DISC_SCHMITT_OSC_ENAB_IS_NOR 0x06
#define DISC_SCHMITT_OSC_ENAB_MASK 0x06
// 555 Common output flags
#define DISC_555_OUT_DC 0x00
#define DISC_555_OUT_AC 0x10
#define DISC_555_TRIGGER_IS_LOGIC 0x00
#define DISC_555_TRIGGER_IS_VOLTAGE 0x20
#define DISC_555_TRIGGER_IS_COUNT 0x40
#define DSD_555_TRIGGER_TYPE_MASK 0x60
#define DISC_555_TRIGGER_DISCHARGES_CAP 0x80
#define DISC_555_OUT_SQW 0x00  // Squarewave
#define DISC_555_OUT_CAP 0x01  // Cap charge waveform
#define DISC_555_OUT_COUNT_F 0x02  // Falling count
#define DISC_555_OUT_COUNT_R 0x03  // Rising count
#define DISC_555_OUT_ENERGY 0x04
#define DISC_555_OUT_LOGIC_X 0x05
#define DISC_555_OUT_COUNT_F_X 0x06
#define DISC_555_OUT_COUNT_R_X 0x07
#define DISC_555_OUT_MASK 0x07
#define DISC_555_ASTABLE_HAS_FAST_CHARGE_DIODE 0x80
#define DISCRETE_555_CC_TO_DISCHARGE_PIN 0x00
#define DISCRETE_555_CC_TO_CAP 0x80
// 566 output flags
#define DISC_566_OUT_DC 0x00
#define DISC_566_OUT_AC 0x10
#define DISC_566_OUT_SQUARE 0x00  // Squarewave
#define DISC_566_OUT_ENERGY 0x01  // anti-aliased Squarewave
#define DISC_566_OUT_TRIANGLE 0x02  // Triangle waveform
#define DISC_566_OUT_LOGIC 0x03  // 0/1 logic output
#define DISC_566_OUT_COUNT_F 0x04
#define DISC_566_OUT_COUNT_R 0x05
#define DISC_566_OUT_COUNT_F_X 0x06
#define DISC_566_OUT_COUNT_R_X 0x07
#define DISC_566_OUT_MASK 0x07

// LS624 output flags
#define DISC_LS624_OUT_SQUARE 0x01
#define DISC_LS624_OUT_ENERGY 0x02
#define DISC_LS624_OUT_LOGIC 0x03
#define DISC_LS624_OUT_LOGIC_X 0x04
#define DISC_LS624_OUT_COUNT_F 0x05
#define DISC_LS624_OUT_COUNT_R 0x06
#define DISC_LS624_OUT_COUNT_F_X 0x07
#define DISC_LS624_OUT_COUNT_R_X 0x08

// Oneshot types
#define DISC_ONESHOT_FEDGE 0x00
#define DISC_ONESHOT_REDGE 0x01
#define DISC_ONESHOT_NORETRIG 0x00
#define DISC_ONESHOT_RETRIG 0x02
#define DISC_OUT_ACTIVE_LOW 0x04
#define DISC_OUT_ACTIVE_HIGH 0x00
#define DISC_CD4066_THRESHOLD 2.75

// Integrate
#define DISC_RC_INTEGRATE_TYPE1 0x00
#define DISC_RC_INTEGRATE_TYPE2 0x01
#define DISC_RC_INTEGRATE_TYPE3 0x02

// Inverter oscillators' options
#define DISC_INVERTER_IS_TYPE1 0x00
#define DISC_INVERTER_IS_TYPE2 0x01
#define DISC_INVERTER_IS_TYPE3 0x02
#define DISC_INVERTER_IS_TYPE4 0x03
#define DISC_INVERTER_IS_TYPE5 0x04
#define DISC_INVERTER_TYPE_MASK 0x0f
#define DISC_INVERTER_OUT_IS_LOGIC 0x10

// --- Tables of parts ---

typedef struct {
	int clockType;
	int bitlength;
	int resetValue;
	int feedbackBitsel0;
	int feedbackBitsel1;
	int feedbackFunction0;  // Combines bitsel0 & bitsel1
	int feedbackFunction1;  // Combines funct0 & infeed bit
	int feedbackFunction2;  // Combines funct1 & shifted register
	int feedbackFunction2Mask;  // Which bits are affected by function 2
	int flags;
	int outputBit;
} discrete_lfsr_desc;

typedef struct {
	uint32_t type;
	double r1;
	double r2;
	double r3;
	double r4;
	double r5;
	double r6;
	double r7;
	double r8;
	double c;
	double vP;  // Op amp B+
} discrete_op_amp_osc_info;

#define DEFAULT_7414_VALUES 1.7, 0.9, 3.4
#define DEFAULT_74LS14_VALUES 1.6, 0.8, 3.4

typedef struct {
	double rIn;
	double rFeedback;
	double c;
	double trshRise;  // voltage that triggers the gate input to go high (vGate) on rise
	double trshFall;  // voltage that triggers the gate input to go low (0V) on fall
	double vGate;  // the output high voltage of the gate that gets fedback through rFeedback
	int options;  // bitmapped options
} discrete_schmitt_osc_desc;

typedef struct {
	int type;
	double cDefault;  // Default component. 0 if not used.
	int length;
	double c[DISC_LADDER_MAXRES];  // Component table
} discrete_comp_adder_table;

typedef struct {
	int ladderLength;  // 2 to DISC_LADDER_MAXRES. 1 would be useless.
	double r[DISC_LADDER_MAXRES];  // Don't use 0 for valid resistors. That is a short.
	double vBias;  // Voltage Bias resistor is tied to (0 = not used)
	double rBias;  // Additional resistor tied to vBias (0 = not used)
	double rGnd;  // Resistor tied to ground (0 = not used)
	double cFilter;  // Filtering cap (0 = not used)
} discrete_dac_r1_ladder;

typedef struct {
	uint32_t type;
	double r1;  // r1a + r1b
	double r2;  // r2a + r2b
	double r3;  // r3a + r3b
	double c;
	double v1;
	double vP;
	double f0;
	double f1;
	double f2;
} discrete_integrate_info;
#define DISC_MAX_MIXER_INPUTS 8

typedef struct {
	int type;
	double r[DISC_MAX_MIXER_INPUTS];  // static input resistance values. These are in series with rNode, if used.
	int rNode[DISC_MAX_MIXER_INPUTS];  // variable resistance nodes, if needed. 0 if not used.
	double c[DISC_MAX_MIXER_INPUTS];
	double rI;
	double rF;
	double cF;
	double cAmp;
	double vRef;
	double gain;  // Scale value to get output close to +/- 32767
} discrete_mixer_desc;

typedef struct {
	uint32_t type;
	double r1;
	double r2;
	double r3;
	double r4;
	double c;
	double vN;  // Op amp B-
	double vP;  // Op amp B+
} discrete_op_amp_info;

typedef struct {
	uint32_t type;
	double r1;
	double r2;
	double r3;
	double r4;
	double r5;
	double c1;
	double c2;
	double vN;  // Op amp B-
	double vP;  // Op amp B+
} discrete_op_amp_1sht_info;

typedef struct {
	double r1;
	double r2;  // r2a + r2b
	double r3;  // r3a + r3b
	double r4;
	double r5;
	double r6;
	double r7;
	double r8;
	double r9;
	double r10;
	double r11;
	double c1;
	double c2;
	double c3;
	double c4;
	double v1;
	double v2;
	double v3;
	double vP;
	int f0;
	int f1;
	int f2;
	int f3;
	int f4;
	int f5;
} discrete_op_amp_tvca_info;

typedef struct {
	double r1;
	double r2;
	double r3;
	double r4;
	double rF;
	double c1;
	double c2;
	double c3;
	double vRef;
	double vP;
	double vN;
} discrete_op_amp_filt_info;

#define DEFAULT_555_CHARGE -1
#define DEFAULT_555_HIGH -1
#define DEFAULT_555_VALUES DEFAULT_555_CHARGE, DEFAULT_555_HIGH

typedef struct {
	int options;  // bit mapped options
	double vPos;  // B+ voltage of 555
	double vCharge;  // voltage to charge circuit (Defaults to vPos)
	double vOutHigh;  // High output voltage of 555 (Defaults to vPos - 1.2V)
} discrete_555_desc;

#define DEFAULT_555_CC_SOURCE DEFAULT_555_CHARGE

typedef struct {
	int options;  // bit mapped options
	double vPos;  // B+ voltage of 555
	double vCcSource;  // Voltage of the Constant Current source
	double vOutHigh;  // High output voltage of 555 (Defaults to vPos - 1.2V)
	double vCcJunction;  // The voltage drop of the Constant Current source transistor (0 if Op Amp)
} discrete_555_cc_desc;

typedef struct {
	int options;  // bit mapped options
	double r1, r2, r3, r4, c;
	double vPos;  // B+ voltage of 555
	double vCharge;  // (ignored)
	double vOutHigh;  // High output voltage of 555 (Defaults to vPos - 1.2V)
} discrete_555_vco1_desc;

typedef struct {
	double attackTime;  // All times are in seconds
	double attackValue;
	double decayTime;
	double decayValue;
	double sustainTime;
	double sustainValue;
	double releaseTime;
	double releaseValue;
} discrete_adsr;

typedef struct {
	double vB;
	double vOutLow;
	double vOutHigh;
	double vInFall;  // voltage that triggers the gate input to go low (0V) on fall
	double vInRise;  // voltage that triggers the gate input to go high (vGate) on rise
	double clamp;  // voltage is clamped to -clamp ... vB+clamp if clamp >= 0
	int options;  // bitmapped options
} discrete_inverter_osc_desc;
#define DEFAULT_CD40XX_VALUES(vB) (vB), (vB) * 0.02, (vB) * 0.98, (vB) / 5.0 * 1.5, (vB) / 5.0 * 3.5, 0.1

// --- The nodes ---

extern const struct ArcNodeKind arcNode_dss_adjustment, arcNode_dss_constant, arcNode_dss_input_data,
	arcNode_dss_input_logic, arcNode_dss_input_not, arcNode_dss_input_pulse, arcNode_dss_input_stream, arcNode_dss_counter,
	arcNode_dss_lfsr_noise, arcNode_dss_noise, arcNode_dss_note, arcNode_dss_sawtoothwave, arcNode_dss_sinewave,
	arcNode_dss_squarewave, arcNode_dss_squarewfix, arcNode_dss_squarewave2, arcNode_dss_trianglewave,
	arcNode_dss_inverter_osc, arcNode_dss_op_amp_osc, arcNode_dss_schmitt_osc, arcNode_dst_adder, arcNode_dst_clamp,
	arcNode_dst_divide, arcNode_dst_gain, arcNode_dst_logic_inv, arcNode_dst_bits_decode, arcNode_dst_logic_and,
	arcNode_dst_logic_nand, arcNode_dst_logic_or, arcNode_dst_logic_nor, arcNode_dst_logic_xor, arcNode_dst_logic_nxor,
	arcNode_dst_logic_dff, arcNode_dst_logic_jkff, arcNode_dst_logic_shift, arcNode_dst_lookup_table, arcNode_dst_multiplex,
	arcNode_dst_oneshot, arcNode_dst_ramp, arcNode_dst_samphold, arcNode_dst_switch, arcNode_dst_aswitch,
	arcNode_dst_transform, arcNode_dst_comp_adder, arcNode_dst_dac_r1, arcNode_dst_diode_mix, arcNode_dst_integrate,
	arcNode_dst_mixer, arcNode_dst_op_amp, arcNode_dst_op_amp_1sht, arcNode_dst_tvca_op_amp, arcNode_dst_xtime_buffer,
	arcNode_dst_xtime_and, arcNode_dst_xtime_or, arcNode_dst_xtime_xor, arcNode_dst_filter1, arcNode_dst_filter2,
	arcNode_dst_sallen_key, arcNode_dst_crfilter, arcNode_dst_op_amp_filt, arcNode_dst_rc_circuit_1, arcNode_dst_rcdisc,
	arcNode_dst_rcdisc2, arcNode_dst_rcdisc3, arcNode_dst_rcdisc4, arcNode_dst_rcdisc5, arcNode_dst_rcdisc_mod,
	arcNode_dst_rcfilter, arcNode_dst_rcfilter_sw, arcNode_dst_rcintegrate, arcNode_dsd_555_astbl, arcNode_dsd_555_mstbl,
	arcNode_dsd_555_cc, arcNode_dsd_555_vco1, arcNode_dsd_566, arcNode_dsd_ls624;

enum { DSO_NOP = -10, DSO_IMPORT, DSO_DELETE, DSO_REPLACE, DSO_TASK_START, DSO_TASK_END, DSO_OUTPUT };
#define ARC_NODE(node, class, inputs, custom, ...) {node, inputs, &arcNode_##class, custom, {__VA_ARGS__}},
#define ARC_NODE_SPECIAL(what, custom, ...) {what, 2, NULL, custom, {__VA_ARGS__}},
#define DISCRETE_SOUND_START(name) static const struct ArcNodeEntry name[] = {
#define DISCRETE_SOUND_END {0} };

#define DISCRETE_ADJUSTMENT(NODE, MIN, MAX, LOGLIN, PERCENT) ARC_NODE(NODE, dss_adjustment, 6, NULL, MIN, MAX, LOGLIN, PERCENT, 0, 100)
#define DISCRETE_ADJUSTMENTX(NODE, MIN, MAX, LOGLIN, PERCENT, PMIN, PMAX) ARC_NODE(NODE, dss_adjustment, 6, NULL, MIN, MAX, LOGLIN, PERCENT, PMIN, \
	PMAX)
#define DISCRETE_CONSTANT(NODE, CONST) ARC_NODE(NODE, dss_constant, 1, NULL, CONST)
#define DISCRETE_INPUT_DATA(NODE) ARC_NODE(NODE, dss_input_data, 3, NULL, 1, 0, 0)
#define DISCRETE_INPUTX_DATA(NODE, GAIN, OFFSET, INIT) ARC_NODE(NODE, dss_input_data, 3, NULL, GAIN, OFFSET, INIT)
#define DISCRETE_INPUT_LOGIC(NODE) ARC_NODE(NODE, dss_input_logic, 3, NULL, 1, 0, 0)
#define DISCRETE_INPUTX_LOGIC(NODE, GAIN, OFFSET, INIT) ARC_NODE(NODE, dss_input_logic, 3, NULL, GAIN, OFFSET, INIT)
#define DISCRETE_INPUT_NOT(NODE) ARC_NODE(NODE, dss_input_not, 3, NULL, 1, 0, 0)
#define DISCRETE_INPUTX_NOT(NODE, GAIN, OFFSET, INIT) ARC_NODE(NODE, dss_input_not, 3, NULL, GAIN, OFFSET, INIT)
#define DISCRETE_INPUT_PULSE(NODE, INIT) ARC_NODE(NODE, dss_input_pulse, 3, NULL, 1, 0, INIT)
#define DISCRETE_INPUT_STREAM(NODE, NUM) ARC_NODE(NODE, dss_input_stream, 3, NULL, NUM, 1, 0)
#define DISCRETE_INPUTX_STREAM(NODE, NUM, GAIN, OFFSET) ARC_NODE(NODE, dss_input_stream, 3, NULL, NUM, GAIN, OFFSET)
#define DISCRETE_INPUT_BUFFER(NODE, NUM) ARC_NODE(NODE, dss_input_data, 3, NULL, 1, 0, 0)
#define DISCRETE_COUNTER(NODE, ENAB, RESET, CLK, MIN, MAX, DIR, INIT0, CLKTYPE) ARC_NODE(NODE, dss_counter, 8, NULL, ENAB, RESET, CLK, MIN, MAX, \
	DIR, INIT0, CLKTYPE)
#define DISCRETE_COUNTER_7492(NODE, ENAB, RESET, CLK, CLKTYPE) ARC_NODE(NODE, dss_counter, 8, NULL, ENAB, RESET, CLK, CLKTYPE, 0, 1, 0, \
	DISC_COUNTER_IS_7492)
#define DISCRETE_LFSR_NOISE(NODE, ENAB, RESET, CLK, AMPL, FEED, BIAS, LFSRTB) ARC_NODE(NODE, dss_lfsr_noise, 6, LFSRTB, ENAB, RESET, CLK, AMPL, \
	FEED, BIAS)
#define DISCRETE_NOISE(NODE, ENAB, FREQ, AMPL, BIAS) ARC_NODE(NODE, dss_noise, 4, NULL, ENAB, FREQ, AMPL, BIAS)
#define DISCRETE_NOTE(NODE, ENAB, CLK, DATA, MAX1, MAX2, CLKTYPE) ARC_NODE(NODE, dss_note, 6, NULL, ENAB, CLK, DATA, MAX1, MAX2, CLKTYPE)
#define DISCRETE_SAWTOOTHWAVE(NODE, ENAB, FREQ, AMPL, BIAS, GRAD, PHASE) ARC_NODE(NODE, dss_sawtoothwave, 6, NULL, ENAB, FREQ, AMPL, BIAS, GRAD, \
	PHASE)
#define DISCRETE_SINEWAVE(NODE, ENAB, FREQ, AMPL, BIAS, PHASE) ARC_NODE(NODE, dss_sinewave, 5, NULL, ENAB, FREQ, AMPL, BIAS, PHASE)
#define DISCRETE_SQUAREWAVE(NODE, ENAB, FREQ, AMPL, DUTY, BIAS, PHASE) ARC_NODE(NODE, dss_squarewave, 6, NULL, ENAB, FREQ, AMPL, DUTY, BIAS, PHASE)
#define DISCRETE_SQUAREWFIX(NODE, ENAB, FREQ, AMPL, DUTY, BIAS, PHASE) ARC_NODE(NODE, dss_squarewfix, 6, NULL, ENAB, FREQ, AMPL, DUTY, BIAS, PHASE)
#define DISCRETE_SQUAREWAVE2(NODE, ENAB, AMPL, T_OFF, T_ON, BIAS, TSHIFT) ARC_NODE(NODE, dss_squarewave2, 6, NULL, ENAB, AMPL, T_OFF, T_ON, BIAS, \
	TSHIFT)
#define DISCRETE_TRIANGLEWAVE(NODE, ENAB, FREQ, AMPL, BIAS, PHASE) ARC_NODE(NODE, dss_trianglewave, 5, NULL, ENAB, FREQ, AMPL, BIAS, PHASE)
#define DISCRETE_INVERTER_OSC(NODE, ENAB, MOD, RCHARGE, RP, C, R2, INFO) ARC_NODE(NODE, dss_inverter_osc, 6, INFO, ENAB, MOD, RCHARGE, RP, C, R2)
#define DISCRETE_OP_AMP_OSCILLATOR(NODE, ENAB, INFO) ARC_NODE(NODE, dss_op_amp_osc, 1, INFO, ENAB)
#define DISCRETE_OP_AMP_VCO1(NODE, ENAB, VMOD1, INFO) ARC_NODE(NODE, dss_op_amp_osc, 2, INFO, ENAB, VMOD1)
#define DISCRETE_OP_AMP_VCO2(NODE, ENAB, VMOD1, VMOD2, INFO) ARC_NODE(NODE, dss_op_amp_osc, 3, INFO, ENAB, VMOD1, VMOD2)
#define DISCRETE_SCHMITT_OSCILLATOR(NODE, ENAB, INP0, AMPL, TABLE) ARC_NODE(NODE, dss_schmitt_osc, 3, TABLE, ENAB, INP0, AMPL)
#define DISCRETE_ADDER2(NODE, ENAB, INP0, INP1) ARC_NODE(NODE, dst_adder, 3, NULL, ENAB, INP0, INP1)
#define DISCRETE_ADDER3(NODE, ENAB, INP0, INP1, INP2) ARC_NODE(NODE, dst_adder, 4, NULL, ENAB, INP0, INP1, INP2)
#define DISCRETE_ADDER4(NODE, ENAB, INP0, INP1, INP2, INP3) ARC_NODE(NODE, dst_adder, 5, NULL, ENAB, INP0, INP1, INP2, INP3)
#define DISCRETE_CLAMP(NODE, INP0, MIN, MAX) ARC_NODE(NODE, dst_clamp, 3, NULL, INP0, MIN, MAX)
#define DISCRETE_DIVIDE(NODE, ENAB, INP0, INP1) ARC_NODE(NODE, dst_divide, 3, NULL, ENAB, INP0, INP1)
#define DISCRETE_GAIN(NODE, INP0, GAIN) ARC_NODE(NODE, dst_gain, 3, NULL, INP0, GAIN, 0)
#define DISCRETE_INVERT(NODE, INP0) ARC_NODE(NODE, dst_gain, 3, NULL, INP0, -1, 0)
#define DISCRETE_LOGIC_INVERT(NODE, INP0) ARC_NODE(NODE, dst_logic_inv, 1, NULL, INP0)
#define DISCRETE_BIT_DECODE(NODE, INP, BIT_N, VOUT) ARC_NODE(NODE, dst_bits_decode, 4, NULL, INP, BIT_N, BIT_N, VOUT)
#define DISCRETE_BITS_DECODE(NODE, INP, BIT_FROM, BIT_TO, VOUT) ARC_NODE(NODE, dst_bits_decode, 4, NULL, INP, BIT_FROM, BIT_TO, VOUT)
#define DISCRETE_LOGIC_AND(NODE, INP0, INP1) ARC_NODE(NODE, dst_logic_and, 4, NULL, INP0, INP1, 1.0, 1.0)
#define DISCRETE_LOGIC_AND3(NODE, INP0, INP1, INP2) ARC_NODE(NODE, dst_logic_and, 4, NULL, INP0, INP1, INP2, 1.0)
#define DISCRETE_LOGIC_AND4(NODE, INP0, INP1, INP2, INP3) ARC_NODE(NODE, dst_logic_and, 4, NULL, INP0, INP1, INP2, INP3)
#define DISCRETE_LOGIC_NAND(NODE, INP0, INP1) ARC_NODE(NODE, dst_logic_nand, 4, NULL, INP0, INP1, 1.0, 1.0)
#define DISCRETE_LOGIC_NAND3(NODE, INP0, INP1, INP2) ARC_NODE(NODE, dst_logic_nand, 4, NULL, INP0, INP1, INP2, 1.0)
#define DISCRETE_LOGIC_NAND4(NODE, INP0, INP1, INP2, INP3) ARC_NODE(NODE, dst_logic_nand, 4, NULL, INP0, INP1, INP2, INP3)
#define DISCRETE_LOGIC_OR(NODE, INP0, INP1) ARC_NODE(NODE, dst_logic_or, 4, NULL, INP0, INP1, 0.0, 0.0)
#define DISCRETE_LOGIC_OR3(NODE, INP0, INP1, INP2) ARC_NODE(NODE, dst_logic_or, 4, NULL, INP0, INP1, INP2, 0.0)
#define DISCRETE_LOGIC_OR4(NODE, INP0, INP1, INP2, INP3) ARC_NODE(NODE, dst_logic_or, 4, NULL, INP0, INP1, INP2, INP3)
#define DISCRETE_LOGIC_NOR(NODE, INP0, INP1) ARC_NODE(NODE, dst_logic_nor, 4, NULL, INP0, INP1, 0.0, 0.0)
#define DISCRETE_LOGIC_NOR3(NODE, INP0, INP1, INP2) ARC_NODE(NODE, dst_logic_nor, 4, NULL, INP0, INP1, INP2, 0.0)
#define DISCRETE_LOGIC_NOR4(NODE, INP0, INP1, INP2, INP3) ARC_NODE(NODE, dst_logic_nor, 4, NULL, INP0, INP1, INP2, INP3)
#define DISCRETE_LOGIC_XOR(NODE, INP0, INP1) ARC_NODE(NODE, dst_logic_xor, 2, NULL, INP0, INP1)
#define DISCRETE_LOGIC_XNOR(NODE, INP0, INP1) ARC_NODE(NODE, dst_logic_nxor, 2, NULL, INP0, INP1)
#define DISCRETE_LOGIC_DFLIPFLOP(NODE, RESET, SET, CLK, INP) ARC_NODE(NODE, dst_logic_dff, 4, NULL, RESET, SET, CLK, INP)
#define DISCRETE_LOGIC_JKFLIPFLOP(NODE, RESET, SET, CLK, J, K) ARC_NODE(NODE, dst_logic_jkff, 5, NULL, RESET, SET, CLK, J, K)
#define DISCRETE_LOGIC_SHIFT(NODE, INP0, RESET, CLK, SIZE, OPTIONS) ARC_NODE(NODE, dst_logic_shift, 5, NULL, INP0, RESET, CLK, SIZE, OPTIONS)
#define DISCRETE_LOOKUP_TABLE(NODE, ADDR, SIZE, TABLE) ARC_NODE(NODE, dst_lookup_table, 2, TABLE, ADDR, SIZE)
#define DISCRETE_MULTIPLEX2(NODE, ADDR, INP0, INP1) ARC_NODE(NODE, dst_multiplex, 3, NULL, ADDR, INP0, INP1)
#define DISCRETE_MULTIPLEX4(NODE, ADDR, INP0, INP1, INP2, INP3) ARC_NODE(NODE, dst_multiplex, 5, NULL, ADDR, INP0, INP1, INP2, INP3)
#define DISCRETE_MULTIPLEX8(NODE, ADDR, INP0, INP1, INP2, INP3, INP4, INP5, INP6, INP7) ARC_NODE(NODE, dst_multiplex, 9, NULL, ADDR, INP0, INP1, \
	INP2, INP3, INP4, INP5, INP6, INP7)
#define DISCRETE_MULTIPLY(NODE, INP0, INP1) ARC_NODE(NODE, dst_gain, 3, NULL, INP0, INP1, 0)
#define DISCRETE_MULTADD(NODE, INP0, INP1, INP2) ARC_NODE(NODE, dst_gain, 3, NULL, INP0, INP1, INP2)
#define DISCRETE_ONESHOT(NODE, TRIG, AMPL, WIDTH, TYPE) ARC_NODE(NODE, dst_oneshot, 5, NULL, 0, TRIG, AMPL, WIDTH, TYPE)
#define DISCRETE_ONESHOTR(NODE, RESET, TRIG, AMPL, WIDTH, TYPE) ARC_NODE(NODE, dst_oneshot, 5, NULL, RESET, TRIG, AMPL, WIDTH, TYPE)
#define DISCRETE_ONOFF(NODE, ENAB, INP0) ARC_NODE(NODE, dst_gain, 3, NULL, ENAB, INP0, 0)
#define DISCRETE_RAMP(NODE, ENAB, RAMP, GRAD, START, END, CLAMP) ARC_NODE(NODE, dst_ramp, 6, NULL, ENAB, RAMP, GRAD, START, END, CLAMP)
#define DISCRETE_SAMPLHOLD(NODE, INP0, CLOCK, CLKTYPE) ARC_NODE(NODE, dst_samphold, 3, NULL, INP0, CLOCK, CLKTYPE)
#define DISCRETE_SWITCH(NODE, ENAB, SWITCH, INP0, INP1) ARC_NODE(NODE, dst_switch, 4, NULL, ENAB, SWITCH, INP0, INP1)
#define DISCRETE_ASWITCH(NODE, CTRL, INP, THRESHOLD) ARC_NODE(NODE, dst_aswitch, 3, NULL, CTRL, INP, THRESHOLD)
#define DISCRETE_TRANSFORM2(NODE, INP0, INP1, FUNCT) ARC_NODE(NODE, dst_transform, 2, FUNCT, INP0, INP1)
#define DISCRETE_TRANSFORM3(NODE, INP0, INP1, INP2, FUNCT) ARC_NODE(NODE, dst_transform, 3, FUNCT, INP0, INP1, INP2)
#define DISCRETE_TRANSFORM4(NODE, INP0, INP1, INP2, INP3, FUNCT) ARC_NODE(NODE, dst_transform, 4, FUNCT, INP0, INP1, INP2, INP3)
#define DISCRETE_TRANSFORM5(NODE, INP0, INP1, INP2, INP3, INP4, FUNCT) ARC_NODE(NODE, dst_transform, 5, FUNCT, INP0, INP1, INP2, INP3, INP4)
#define DISCRETE_COMP_ADDER(NODE, DATA, TABLE) ARC_NODE(NODE, dst_comp_adder, 1, TABLE, DATA)
#define DISCRETE_DAC_R1(NODE, DATA, VDATA, LADDER) ARC_NODE(NODE, dst_dac_r1, 2, LADDER, DATA, VDATA)
#define DISCRETE_DIODE_MIXER2(NODE, IN0, IN1, TABLE) ARC_NODE(NODE, dst_diode_mix, 2, TABLE, IN0, IN1)
#define DISCRETE_DIODE_MIXER3(NODE, IN0, IN1, IN2, TABLE) ARC_NODE(NODE, dst_diode_mix, 3, TABLE, IN0, IN1, IN2)
#define DISCRETE_DIODE_MIXER4(NODE, IN0, IN1, IN2, IN3, TABLE) ARC_NODE(NODE, dst_diode_mix, 4, TABLE, IN0, IN1, IN2, IN3)
#define DISCRETE_INTEGRATE(NODE, TRG0, TRG1, INFO) ARC_NODE(NODE, dst_integrate, 2, INFO, TRG0, TRG1)
#define DISCRETE_MIXER2(NODE, ENAB, IN0, IN1, INFO) ARC_NODE(NODE, dst_mixer, 3, INFO, ENAB, IN0, IN1)
#define DISCRETE_MIXER3(NODE, ENAB, IN0, IN1, IN2, INFO) ARC_NODE(NODE, dst_mixer, 4, INFO, ENAB, IN0, IN1, IN2)
#define DISCRETE_MIXER4(NODE, ENAB, IN0, IN1, IN2, IN3, INFO) ARC_NODE(NODE, dst_mixer, 5, INFO, ENAB, IN0, IN1, IN2, IN3)
#define DISCRETE_MIXER5(NODE, ENAB, IN0, IN1, IN2, IN3, IN4, INFO) ARC_NODE(NODE, dst_mixer, 6, INFO, ENAB, IN0, IN1, IN2, IN3, IN4)
#define DISCRETE_MIXER6(NODE, ENAB, IN0, IN1, IN2, IN3, IN4, IN5, INFO) ARC_NODE(NODE, dst_mixer, 7, INFO, ENAB, IN0, IN1, IN2, IN3, IN4, IN5)
#define DISCRETE_MIXER7(NODE, ENAB, IN0, IN1, IN2, IN3, IN4, IN5, IN6, INFO) ARC_NODE(NODE, dst_mixer, 8, INFO, ENAB, IN0, IN1, IN2, IN3, IN4, IN5, \
	IN6)
#define DISCRETE_MIXER8(NODE, ENAB, IN0, IN1, IN2, IN3, IN4, IN5, IN6, IN7, INFO) ARC_NODE(NODE, dst_mixer, 9, INFO, ENAB, IN0, IN1, IN2, IN3, IN4, \
	IN5, IN6, IN7)
#define DISCRETE_OP_AMP(NODE, ENAB, IN0, IN1, INFO) ARC_NODE(NODE, dst_op_amp, 3, INFO, ENAB, IN0, IN1)
#define DISCRETE_OP_AMP_ONESHOT(NODE, TRIG, INFO) ARC_NODE(NODE, dst_op_amp_1sht, 1, INFO, TRIG)
#define DISCRETE_OP_AMP_TRIG_VCA(NODE, TRG0, TRG1, TRG2, IN0, IN1, INFO) ARC_NODE(NODE, dst_tvca_op_amp, 5, INFO, TRG0, TRG1, TRG2, IN0, IN1)
#define DISCRETE_XTIME_BUFFER(NODE, IN0, LOW, HIGH) ARC_NODE(NODE, dst_xtime_buffer, 4, NULL, IN0, LOW, HIGH, 0)
#define DISCRETE_XTIME_INVERTER(NODE, IN0, LOW, HIGH) ARC_NODE(NODE, dst_xtime_buffer, 4, NULL, IN0, LOW, HIGH, 1)
#define DISCRETE_XTIME_AND(NODE, IN0, IN1, LOW, HIGH) ARC_NODE(NODE, dst_xtime_and, 5, NULL, IN0, IN1, LOW, HIGH, 0)
#define DISCRETE_XTIME_NAND(NODE, IN0, IN1, LOW, HIGH) ARC_NODE(NODE, dst_xtime_and, 5, NULL, IN0, IN1, LOW, HIGH, 1)
#define DISCRETE_XTIME_OR(NODE, IN0, IN1, LOW, HIGH) ARC_NODE(NODE, dst_xtime_or, 5, NULL, IN0, IN1, LOW, HIGH, 0)
#define DISCRETE_XTIME_NOR(NODE, IN0, IN1, LOW, HIGH) ARC_NODE(NODE, dst_xtime_or, 5, NULL, IN0, IN1, LOW, HIGH, 1)
#define DISCRETE_XTIME_XOR(NODE, IN0, IN1, LOW, HIGH) ARC_NODE(NODE, dst_xtime_xor, 5, NULL, IN0, IN1, LOW, HIGH, 0)
#define DISCRETE_FILTER1(NODE, ENAB, INP0, FREQ, TYPE) ARC_NODE(NODE, dst_filter1, 4, NULL, ENAB, INP0, FREQ, TYPE)
#define DISCRETE_FILTER2(NODE, ENAB, INP0, FREQ, DAMP, TYPE) ARC_NODE(NODE, dst_filter2, 5, NULL, ENAB, INP0, FREQ, DAMP, TYPE)
#define DISCRETE_SALLEN_KEY_FILTER(NODE, ENAB, INP0, TYPE, INFO) ARC_NODE(NODE, dst_sallen_key, 3, INFO, ENAB, INP0, TYPE)
#define DISCRETE_CRFILTER(NODE, INP0, RVAL, CVAL) ARC_NODE(NODE, dst_crfilter, 3, NULL, INP0, RVAL, CVAL)
#define DISCRETE_CRFILTER_VREF(NODE, INP0, RVAL, CVAL, VREF) ARC_NODE(NODE, dst_crfilter, 4, NULL, INP0, RVAL, CVAL, VREF)
#define DISCRETE_OP_AMP_FILTER(NODE, ENAB, INP0, INP1, TYPE, INFO) ARC_NODE(NODE, dst_op_amp_filt, 4, INFO, ENAB, INP0, INP1, TYPE)
#define DISCRETE_RC_CIRCUIT_1(NODE, INP0, INP1, RVAL, CVAL) ARC_NODE(NODE, dst_rc_circuit_1, 4, NULL, INP0, INP1, RVAL, CVAL)
#define DISCRETE_RCDISC(NODE, ENAB, INP0, RVAL, CVAL) ARC_NODE(NODE, dst_rcdisc, 4, NULL, ENAB, INP0, RVAL, CVAL)
#define DISCRETE_RCDISC2(NODE, SWITCH, INP0, RVAL0, INP1, RVAL1, CVAL) ARC_NODE(NODE, dst_rcdisc2, 6, NULL, SWITCH, INP0, RVAL0, INP1, RVAL1, CVAL)
#define DISCRETE_RCDISC3(NODE, ENAB, INP0, RVAL0, RVAL1, CVAL, DJV) ARC_NODE(NODE, dst_rcdisc3, 6, NULL, ENAB, INP0, RVAL0, RVAL1, CVAL, DJV)
#define DISCRETE_RCDISC4(NODE, ENAB, INP0, RVAL0, RVAL1, RVAL2, CVAL, VP, TYPE) ARC_NODE(NODE, dst_rcdisc4, 8, NULL, ENAB, INP0, RVAL0, RVAL1, \
	RVAL2, CVAL, VP, TYPE)
#define DISCRETE_RCDISC5(NODE, ENAB, INP0, RVAL, CVAL) ARC_NODE(NODE, dst_rcdisc5, 4, NULL, ENAB, INP0, RVAL, CVAL)
#define DISCRETE_RCDISC_MODULATED(NODE, INP0, INP1, RVAL0, RVAL1, RVAL2, RVAL3, CVAL, VP) ARC_NODE(NODE, dst_rcdisc_mod, 8, NULL, INP0, INP1, RVAL0, \
	RVAL1, RVAL2, RVAL3, CVAL, VP)
#define DISCRETE_RCFILTER(NODE, INP0, RVAL, CVAL) ARC_NODE(NODE, dst_rcfilter, 3, NULL, INP0, RVAL, CVAL)
#define DISCRETE_RCFILTER_VREF(NODE, INP0, RVAL, CVAL, VREF) ARC_NODE(NODE, dst_rcfilter, 4, NULL, INP0, RVAL, CVAL, VREF)
#define DISCRETE_RCFILTER_SW(NODE, ENAB, INP0, SW, RVAL, CVAL1, CVAL2, CVAL3, CVAL4) ARC_NODE(NODE, dst_rcfilter_sw, 8, NULL, ENAB, INP0, SW, RVAL, \
	CVAL1, CVAL2, CVAL3, CVAL4)
#define DISCRETE_RCINTEGRATE(NODE, INP0, RVAL0, RVAL1, RVAL2, CVAL, vP, TYPE) ARC_NODE(NODE, dst_rcintegrate, 7, NULL, INP0, RVAL0, RVAL1, RVAL2, \
	CVAL, vP, TYPE)
#define DISCRETE_CUSTOM1(NODE, CLASS, IN0, INFO) ARC_NODE(NODE, CLASS, 1, INFO, IN0)
#define DISCRETE_CUSTOM2(NODE, CLASS, IN0, IN1, INFO) ARC_NODE(NODE, CLASS, 2, INFO, IN0, IN1)
#define DISCRETE_CUSTOM3(NODE, CLASS, IN0, IN1, IN2, INFO) ARC_NODE(NODE, CLASS, 3, INFO, IN0, IN1, IN2)
#define DISCRETE_CUSTOM4(NODE, CLASS, IN0, IN1, IN2, IN3, INFO) ARC_NODE(NODE, CLASS, 4, INFO, IN0, IN1, IN2, IN3)
#define DISCRETE_CUSTOM5(NODE, CLASS, IN0, IN1, IN2, IN3, IN4, INFO) ARC_NODE(NODE, CLASS, 5, INFO, IN0, IN1, IN2, IN3, IN4)
#define DISCRETE_CUSTOM6(NODE, CLASS, IN0, IN1, IN2, IN3, IN4, IN5, INFO) ARC_NODE(NODE, CLASS, 6, INFO, IN0, IN1, IN2, IN3, IN4, IN5)
#define DISCRETE_CUSTOM7(NODE, CLASS, IN0, IN1, IN2, IN3, IN4, IN5, IN6, INFO) ARC_NODE(NODE, CLASS, 7, INFO, IN0, IN1, IN2, IN3, IN4, IN5, IN6)
#define DISCRETE_CUSTOM8(NODE, CLASS, IN0, IN1, IN2, IN3, IN4, IN5, IN6, IN7, INFO) ARC_NODE(NODE, CLASS, 8, INFO, IN0, IN1, IN2, IN3, IN4, IN5, \
	IN6, IN7)
#define DISCRETE_CUSTOM9(NODE, CLASS, IN0, IN1, IN2, IN3, IN4, IN5, IN6, IN7, IN8, INFO) ARC_NODE(NODE, CLASS, 9, INFO, IN0, IN1, IN2, IN3, IN4, \
	IN5, IN6, IN7, IN8)
#define DISCRETE_555_ASTABLE(NODE, RESET, R1, R2, C, OPTIONS) ARC_NODE(NODE, dsd_555_astbl, 5, OPTIONS, RESET, R1, R2, C, -1)
#define DISCRETE_555_ASTABLE_CV(NODE, RESET, R1, R2, C, CTRLV, OPTIONS) ARC_NODE(NODE, dsd_555_astbl, 5, OPTIONS, RESET, R1, R2, C, CTRLV)
#define DISCRETE_555_MSTABLE(NODE, RESET, TRIG, R, C, OPTIONS) ARC_NODE(NODE, dsd_555_mstbl, 4, OPTIONS, RESET, TRIG, R, C)
#define DISCRETE_555_CC(NODE, RESET, VIN, R, C, RBIAS, RGND, RDIS, OPTIONS) ARC_NODE(NODE, dsd_555_cc, 7, OPTIONS, RESET, VIN, R, C, RBIAS, RGND, \
	RDIS)
#define DISCRETE_555_VCO1(NODE, RESET, VIN, OPTIONS) ARC_NODE(NODE, dsd_555_vco1, 3, OPTIONS, RESET, VIN, -1)
#define DISCRETE_555_VCO1_CV(NODE, RESET, VIN, CTRLV, OPTIONS) ARC_NODE(NODE, dsd_555_vco1, 3, OPTIONS, RESET, VIN, CTRLV)
#define DISCRETE_566(NODE, VMOD, R, C, VPOS, VNEG, VCHARGE, OPTIONS) ARC_NODE(NODE, dsd_566, 7, NULL, VMOD, R, C, VPOS, VNEG, VCHARGE, OPTIONS)
#define DISCRETE_74LS624(NODE, ENAB, VMOD, VRNG, C, R_FREQ_IN, C_FREQ_IN, R_RNG_IN, OUTTYPE) ARC_NODE(NODE, dsd_ls624, 8, NULL, ENAB, VMOD, VRNG, C, \
	R_FREQ_IN, C_FREQ_IN, R_RNG_IN, OUTTYPE)
#define DISCRETE_NOP(NODE) ARC_NODE_SPECIAL(DSO_NOP, NULL, 0)
#define DISCRETE_IMPORT(INFO) ARC_NODE_SPECIAL(DSO_IMPORT, &(INFO), 0)
#define DISCRETE_DELETE(NODE_FROM, NODE_TO) ARC_NODE_SPECIAL(DSO_DELETE, NULL, NODE_FROM, NODE_TO)
#define DISCRETE_REPLACE ARC_NODE_SPECIAL(DSO_REPLACE, NULL, 0)
#define DISCRETE_TASK_START(TASK_GROUP) ARC_NODE_SPECIAL(DSO_TASK_START, NULL, TASK_GROUP, 0)
#define DISCRETE_TASK_END() ARC_NODE_SPECIAL(DSO_TASK_END, NULL, 0)
#define DISCRETE_OUTPUT(OPNODE, GAIN) ARC_NODE_SPECIAL(DSO_OUTPUT, NULL, OPNODE, GAIN)

#endif

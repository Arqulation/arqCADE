/* Copyright (c) K.Wilkins, Couriersud, Derrick Renaud, Frank Palazzolo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause */

// What kinds of nodes are made of: for this folder's files, and for boards that have kinds of their own. A file that
// includes this is compiled without fused multiply-adds (CMakeLists.txt), which not every machine has.

#ifndef ARQCADE_NODE_H
#define ARQCADE_NODE_H

#include "discrete.h"

struct ArcNode {
	const double* input[ARC_NODE_INPUTS];
	double* output;
	void* state;              // of the node's own, in the save states
	void* set;                // what its reset works out of its parts: the same every time, so not in them
	double* table;
	const void* custom;
	const double* extra[8];   // levels of nodes that stand in its table of parts
	const struct ArcNodeEntry* entry;
	unsigned nodes;           // a bit for each input that is on another node
	unsigned number;          // an output's, or a stream's
};
struct ArcNodeKind {
	void (*step)(struct ArcNode* n);    // for each sample; NULL where only a reset or a write changes its level
	void (*reset)(struct ArcNode* n);
	int outputs;                        // 1 to 8
	int table;                          // the doubles in its table, which its reset fills
	size_t state, set;                  // sizes
};

#define IN(k) (*n->input[k])
#define SET(k, level) (n->output[k] = (level))

// How often what a node does within a sample is looked at again, at the most: only levels that no circuit has need more.
#define TURNS 1000

#define PI 3.14159265358979323846
#define DISC_MIXER_MAX_INPS 8
static const double sampleRate = ARC_DISCRETE_RATE, sampleTime = 1.0 / ARC_DISCRETE_RATE;

// Those of math.h aren't the same to the last bit everywhere.
double arcExp(double x);
double arcLog(double x);
double arcLog10(double x);
double arcPow(double x, double y);  // of x >= 0
double arcSin(double x);
double arcTan(double x);

// How much of the way to where it is going a capacitor gets through a resistor in a sample, or in a time; and what is left
static inline double rcCharge(double rc) {
	return 1.0 - arcExp(-sampleTime / rc);
}
static inline double rcChargeIn(double rc, double dt) {
	return 1.0 - arcExp(-dt / rc);
}
static inline double rcLeft(double rc) {
	return arcExp(-sampleTime / rc);
}
static inline double lesser(double a, double b) {
	return b < a ? b : a;
}
static inline double greater(double a, double b) {
	return a < b ? b : a;
}

const double* arcNodeOutput(double value);  // where the level is of the node that a value is the number of; NULL if it isn't one
uint32_t arcNodeRandom(void);

// One of the DISC_OP_AMP_TRIGGER_FUNCTION_s
static inline int arcNodeTrigger(int trig0, int trig1, int trig2, int function) {
	switch (function) {
	case DISC_OP_AMP_TRIGGER_FUNCTION_TRG0: return trig0;
	case DISC_OP_AMP_TRIGGER_FUNCTION_TRG0_INV: return !trig0;
	case DISC_OP_AMP_TRIGGER_FUNCTION_TRG1: return trig1;
	case DISC_OP_AMP_TRIGGER_FUNCTION_TRG1_INV: return !trig1;
	case DISC_OP_AMP_TRIGGER_FUNCTION_TRG2: return trig2;
	case DISC_OP_AMP_TRIGGER_FUNCTION_TRG2_INV: return !trig2;
	case DISC_OP_AMP_TRIGGER_FUNCTION_TRG01_AND: return trig0 && trig1;
	case DISC_OP_AMP_TRIGGER_FUNCTION_TRG01_NAND: return !(trig0 && trig1);
	default: return 1;
	}
}

#endif

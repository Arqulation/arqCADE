/* Copyright (c) K.Wilkins, Couriersud, Derrick Renaud, Frank Palazzolo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause */

// Runs a circuit of discrete.h, and has the nodes that let something into it or out. After MAME's discrete sound device
// (src/devices/sound/discrete.cpp and disc_inp.hxx): the nodes are stepped in the order of the list, or where that is cut
// into tasks, in the order of the tasks' groups; an input takes effect from the next sample on.

#include "node.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { FRACTION = 16 };  // of a level of 1 in the outputs' streams
enum { SEED = (int) 0x9D14ABD7u };

static struct {
	const struct ArcNodeEntry* list[ARC_NODES + 1];
	unsigned count;
	struct ArcNode nodes[ARC_NODES + 1], *byNumber[ARC_NODES], *steps[ARC_NODES + 1];
	unsigned stepCount, outputs;
	double* memory;                                 // the outputs and states of all nodes, and what isn't saved behind them
	size_t saved;                                   // the doubles of it that are
	uint64_t base;                                  // the board's clock, in hertz
	void (*before)(uint64_t ticks);
	struct ArcStream* streams[ARC_DISCRETE_STREAMS];
	double levels[ARC_DISCRETE_STREAMS], heard[ARC_DISCRETE_STREAMS];
	uint64_t streamSteps[ARC_DISCRETE_STREAMS];
} circuit;
static struct ArcStream outputs[ARC_DISCRETE_OUTPUTS];
static struct {
	struct ArcClock clock;
	int64_t at;                                     // the samples made in this frame
	uint64_t streamAt[ARC_DISCRETE_STREAMS];        // how far each stream has been read, in 2^-32 of its samples
	double heard[ARC_DISCRETE_STREAMS];             // what was read last
	uint32_t random, spare;
} now;
static const double nothing;

const double* arcNodeOutput(double value) {
	if (!(value > NODE(0) && value < NODE(ARC_NODES))) {
		return NULL;
	}
	int const place = (int) value - NODE(0);
	struct ArcNode* const n = circuit.byNumber[place >> 3];
	return !n ? NULL : (place & 7) < n->entry->kind->outputs ? &n->output[place & 7] : &nothing;
}

uint32_t arcNodeRandom(void) {
	now.random = 1664525 * now.random + 1013904223;
	return now.random >> 16 | now.random << 16;
}

// --- The nodes at its edges ---

static void constantReset(struct ArcNode* n) {
	SET(0, IN(0));
}
const struct ArcNodeKind arcNode_dss_constant = {.reset = constantReset, .outputs = 1};

// Inputs: a byte written, or whether it was zero, times a gain with something added
struct Input {
	uint8_t data;
};
static void inputLevel(struct ArcNode* n, uint8_t data) {
	((struct Input*) n->state)->data = data;
	SET(0, data * IN(0) + IN(1));
}
static void inputDataReset(struct ArcNode* n) {
	inputLevel(n, (uint8_t) IN(2));
}
static void inputLogicReset(struct ArcNode* n) {
	inputLevel(n, IN(2) != 0);
}
static void inputNotReset(struct ArcNode* n) {
	inputLevel(n, IN(2) == 0);
}
// (one that goes back to its first level after a sample)
static void inputPulseStep(struct ArcNode* n) {
	struct Input* const c = n->state;
	SET(0, c->data);
	c->data = (uint8_t) IN(2);
}
static void inputPulseReset(struct ArcNode* n) {
	struct Input* const c = n->state;
	c->data = IN(2) != 0;
	SET(0, c->data);
}
const struct ArcNodeKind arcNode_dss_input_data = {.reset = inputDataReset, .outputs = 1, .state = sizeof(struct Input)};
const struct ArcNodeKind arcNode_dss_input_logic = {.reset = inputLogicReset, .outputs = 1, .state = sizeof(struct Input)};
const struct ArcNodeKind arcNode_dss_input_not = {.reset = inputNotReset, .outputs = 1, .state = sizeof(struct Input)};
const struct ArcNodeKind arcNode_dss_input_pulse = {.step = inputPulseStep, .reset = inputPulseReset, .outputs = 1, .state = sizeof(struct Input)};

// A trimmer: between two values by how far it is turned, or by how far on a logarithmic scale
static void adjustmentReset(struct ArcNode* n) {
	double const turned = (IN(3) - IN(4)) * (1.0 / (IN(5) - IN(4)));
	if (IN(2) == 0) {
		SET(0, turned * (IN(1) - IN(0)) + IN(0));
	} else {
		double const low = arcLog10(IN(0) > 0 ? IN(0) : 1), high = arcLog10(IN(1) > 0 ? IN(1) : 1);
		SET(0, arcPow(10, turned * (high - low) + low));
	}
}
const struct ArcNodeKind arcNode_dss_adjustment = {.reset = adjustmentReset, .outputs = 1};

static void inputStreamStep(struct ArcNode* n) {
	SET(0, now.heard[n->number] * IN(1) + IN(2));
}
static void inputStreamReset(struct ArcNode* n) {
	(void) n;
}
const struct ArcNodeKind arcNode_dss_input_stream = {.step = inputStreamStep, .reset = inputStreamReset, .outputs = 1};

static void outputStep(struct ArcNode* n) {
	double const level = IN(0) * IN(1) * FRACTION;
	// (a level that is no number, or beyond any that a sound has, isn't one to make a sample of)
	int32_t const sample = level > -1e9 && level < 1e9 ? (int32_t) floor(level + 0.5) : 0;
	arcStreamAdd(&outputs[n->number], sample, sample);
}
static void outputReset(struct ArcNode* n) {
	(void) n;
}
static const struct ArcNodeKind output = {.step = outputStep, .reset = outputReset};

// --- Setting it up ---

static bool failed(char* problem, size_t size, const char* format, ...) {
	va_list arguments;
	va_start(arguments, format);
	vsnprintf(problem, size, format, arguments);
	va_end(arguments);
	arcDiscreteFree();
	return false;
}

// The list with those it imports in place, and its changes to them made
static bool flatten(const struct ArcNodeEntry* e, char* problem, size_t size) {
	for (; e->node; e++) {
		if (e->node == DSO_IMPORT) {
			if (!flatten(e->custom, problem, size)) {
				return false;
			}
		} else if (e->node == DSO_REPLACE) {
			unsigned i = 0;
			for (e++; i < circuit.count && circuit.list[i]->node != e->node; i++) {}
			if (i == circuit.count) {
				return failed(problem, size, "the circuit has no node %d to replace", (e->node - NODE(0)) / 8);
			}
			circuit.list[i] = e;
		} else if (e->node == DSO_DELETE) {
			unsigned kept = 0;
			for (unsigned i = 0; i < circuit.count; i++) {
				int const node = circuit.list[i]->node;
				if (!(node >= e->values[0] && node <= e->values[1])) {
					circuit.list[kept++] = circuit.list[i];
				}
			}
			circuit.count = kept;
		} else if (e->node != DSO_NOP) {
			if (circuit.count == ARC_NODES) {
				return failed(problem, size, "the circuit has more than %d nodes", ARC_NODES);
			}
			circuit.list[circuit.count++] = e;
		}
	}
	return true;
}

static size_t doubles(size_t bytes) {
	return (bytes + sizeof(double) - 1) / sizeof(double);
}

static void loaded(void) {
	now.clock.hertz = ARC_DISCRETE_RATE, now.clock.base = circuit.base, now.clock.rest %= circuit.base;
	now.at = now.at < -ARC_DISCRETE_RATE || now.at > ARC_DISCRETE_RATE ? 0 : now.at;
}

bool arcDiscreteLoad(const struct ArcNodeEntry* entries, uint64_t base, void (*before)(uint64_t ticks), char* problem, size_t size) {
	arcDiscreteFree();
	circuit.before = before;
	if (!flatten(entries, problem, size)) {
		return false;
	}
	size_t saved = 0, all = 0;
	int group = 0, groups[ARC_NODES + 1];
	bool tasks = false;
	unsigned count = 0;
	for (unsigned i = 0; i < circuit.count; i++) {
		tasks |= circuit.list[i]->node == DSO_TASK_START;
	}
	group = tasks ? -1 : 0;
	for (unsigned i = 0; i < circuit.count; i++) {
		const struct ArcNodeEntry* const e = circuit.list[i];
		if (e->node == DSO_TASK_START || e->node == DSO_TASK_END) {
			group = e->node == DSO_TASK_START ? (int) e->values[0] : -1;
			continue;
		}
		struct ArcNode* const n = &circuit.nodes[count];
		const struct ArcNodeKind* const kind = e->node == DSO_OUTPUT ? &output : e->kind;
		if (kind->step && group < 0) {
			return failed(problem, size, "node %d of the circuit is outside of its tasks", (e->node - NODE(0)) / 8);
		}
		n->entry = e, n->custom = e->custom;
		groups[count++] = group;
		if (e->node == DSO_OUTPUT) {
			n->number = circuit.outputs++;
			if (circuit.outputs > ARC_DISCRETE_OUTPUTS) {
				return failed(problem, size, "the circuit has more than %d outputs", ARC_DISCRETE_OUTPUTS);
			}
			continue;
		}
		if (kind == &arcNode_dss_input_stream) {
			n->number = (unsigned) e->values[0] % ARC_DISCRETE_STREAMS;
		}
		int const place = (e->node - NODE(0)) / 8;
		if (place < 1 || place >= ARC_NODES || circuit.byNumber[place]) {
			return failed(problem, size, "the circuit has two nodes %d", place);
		}
		circuit.byNumber[place] = n;
		saved += (size_t) kind->outputs + doubles(kind->state);
		all += doubles(kind->set) + (size_t) kind->table;
	}
	circuit.count = count;
	circuit.saved = saved;
	circuit.memory = calloc(saved + all + 1, sizeof(double));
	if (!circuit.memory) {
		return failed(problem, size, "no memory for the circuit");
	}
	double *state = circuit.memory, *set = circuit.memory + saved;
	for (unsigned i = 0; i < count; i++) {
		struct ArcNode* const n = &circuit.nodes[i];
		if (n->entry->kind) {
			const struct ArcNodeKind* const kind = n->entry->kind;
			n->output = state, state += kind->outputs;
			n->state = state, state += doubles(kind->state);
			n->set = set, set += doubles(kind->set);
			n->table = set, set += kind->table;
		}
	}
	for (unsigned i = 0; i < count; i++) {
		struct ArcNode* const n = &circuit.nodes[i];
		for (int k = 0; k < ARC_NODE_INPUTS; k++) {
			double const value = n->entry->values[k];
			n->input[k] = &n->entry->values[k];
			if (k < n->entry->inputs && value > NODE(0) && value <= NODE(ARC_NODES)) {
				n->input[k] = arcNodeOutput(value);
				n->nodes |= 1u << k;
				if (!n->input[k]) {
					return failed(problem, size, "node %d of the circuit is on node %d, which isn't there",
						n->entry->node < 0 ? 0 : (n->entry->node - NODE(0)) / 8, ((int) value - NODE(0)) / 8);
				}
			}
		}
	}
	for (group = 0; group < 10; group++) {
		for (unsigned i = 0; i < count; i++) {
			const struct ArcNodeEntry* const e = circuit.nodes[i].entry;
			if (groups[i] == group && (e->node == DSO_OUTPUT || e->kind->step)) {
				circuit.steps[circuit.stepCount++] = &circuit.nodes[i];
			}
		}
	}
	memset(&now, 0, sizeof(now));
	circuit.base = base ? base : 1;
	arcClockSet(&now.clock, ARC_DISCRETE_RATE, circuit.base);
	arcStatePart(&now, sizeof(now), loaded);
	arcStatePart(circuit.memory, saved * sizeof(double), NULL);
	return true;
}

void arcDiscreteFree(void) {
	free(circuit.memory);
	memset(&circuit, 0, sizeof(circuit));
}

struct ArcStream* arcDiscreteOutput(unsigned number, double mixRate, double gain) {
	struct ArcStream* const s = &outputs[number % ARC_DISCRETE_OUTPUTS];
	arcStreamSet(s, ARC_DISCRETE_RATE, mixRate, gain / FRACTION);
	arcStreamPart(s);
	return s;
}

void arcDiscreteStream(unsigned number, struct ArcStream* stream, double rate, double level) {
	number %= ARC_DISCRETE_STREAMS;
	circuit.streams[number] = stream;
	circuit.levels[number] = level;
	circuit.streamSteps[number] = (uint64_t) (rate / ARC_DISCRETE_RATE * 4294967296.0 + 0.5);
}

// --- Running it ---

void arcDiscreteReset(void) {
	for (unsigned i = 0; i < circuit.count; i++) {
		struct ArcNode* const n = &circuit.nodes[i];
		if (n->entry->kind) {
			SET(0, 0);
			n->entry->kind->reset(n);
		}
	}
}

void arcDiscretePower(void) {
	memset(circuit.memory, 0, circuit.saved * sizeof(double));
	memset(&now, 0, sizeof(now));
	arcClockSet(&now.clock, ARC_DISCRETE_RATE, circuit.base ? circuit.base : 1);
	now.random = (uint32_t) SEED;
	arcDiscreteReset();
}

// What a chip makes in the time of one sample: the mean of its own, or where it makes fewer, the last one
static void hear(unsigned number) {
	const struct ArcStream* const s = circuit.streams[number];
	uint64_t const next = now.streamAt[number] + circuit.streamSteps[number];
	int64_t sum = 0;
	int heard = 0;
	for (uint64_t k = (now.streamAt[number] >> 32) + 1; k <= next >> 32 && k < s->count; k++) {
		sum += s->left[k], heard++;
	}
	now.streamAt[number] = next;
	if (heard) {
		now.heard[number] = (double) sum / heard * circuit.levels[number];
	}
}

static void run(int64_t until) {
	for (; now.at < until; now.at++) {
		for (unsigned k = 0; k < ARC_DISCRETE_STREAMS; k++) {
			if (circuit.streams[k]) {
				hear(k);
			}
		}
		for (unsigned i = 0; i < circuit.stepCount; i++) {
			struct ArcNode* const n = circuit.steps[i];
			(n->entry->kind ? n->entry->kind->step : outputStep)(n);
		}
	}
}

void arcDiscreteTo(uint64_t ticks) {
	run(arcCycles(&now.clock, ticks));
}

void arcDiscreteWrite(uint64_t ticks, int node, unsigned data) {
	int const place = (node - NODE(0)) / 8;
	struct ArcNode* const n = place > 0 && place < ARC_NODES ? circuit.byNumber[place] : NULL;
	const struct ArcNodeKind* const kind = n ? n->entry->kind : NULL;
	bool const pulse = kind == &arcNode_dss_input_pulse;
	if (!pulse && kind != &arcNode_dss_input_data && kind != &arcNode_dss_input_logic && kind != &arcNode_dss_input_not) {
		return;
	}
	uint8_t const level = kind == &arcNode_dss_input_data ? (uint8_t) data : kind == &arcNode_dss_input_not ? !(data & 0xFF) : !!(data & 0xFF);
	struct Input* const c = n->state;
	if (c->data == level) {
		return;
	}
	if (circuit.before) {
		circuit.before(ticks);
	}
	arcDiscreteTo(ticks);
	if (pulse) {
		c->data = level;
	} else {
		inputLevel(n, level);
	}
}

void arcDiscreteFrame(uint64_t ticks) {
	arcDiscreteTo(ticks);
	now.at -= arcClockFrame(&now.clock, ticks);
	for (unsigned k = 0; k < ARC_DISCRETE_STREAMS; k++) {
		struct ArcStream* const s = circuit.streams[k];
		if (!s || !s->count) {
			continue;
		}
		// What has been read is let go, all but the last sample.
		uint32_t const read = (uint32_t) (now.streamAt[k] >> 32), gone = read < s->count - 1 ? read : s->count - 1;
		s->count -= gone;
		memmove(s->left, s->left + gone, s->count * sizeof(s->left[0]));
		memmove(s->right, s->right + gone, s->count * sizeof(s->right[0]));
		now.streamAt[k] = (now.streamAt[k] & 0xFFFFFFFF) | (uint64_t) (read - gone > 1 ? 1 : read - gone) << 32;
	}
}

double arcDiscreteLevel(int node) {
	const double* const level = arcNodeOutput(node);
	return level ? *level : 0;
}

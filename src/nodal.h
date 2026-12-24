/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Small circuits by their parts: resistors, capacitors, diodes, NPN transistors and amplifiers between numbered nodes, as a schematic has them. They
// are worked out in steps of one length by the trapezoidal rule, their junctions by Newton's method. The time that takes goes with the square of a
// circuit's size: where a part hardly loads the one before it, cut there, and have the first circuit's node drive the second.

#ifndef ARQCADE_NODAL_H
#define ARQCADE_NODAL_H

#include <stdbool.h>
#include <stdint.h>

enum { ARC_NODAL_NODES = 20, ARC_NODAL_DRIVEN = 7, ARC_NODAL_CAPS = 8, ARC_NODAL_JUNCTIONS = 4, ARC_NODAL_SEEN = 3 };
enum ArcPartKind { ARC_OHMS = 1, ARC_FARADS, ARC_DIODE, ARC_NPN, ARC_AMPLIFIER };
struct ArcPart {
	uint8_t kind;
	uint8_t a, b, c;                 // its nodes: a diode's anode and cathode; a transistor's collector, base and emitter; an amplifier's output, + and -
	double value;                    // ohms, or farads, or the frequency at which an amplifier's gain is 1
	const double* model;             // a diode's saturation current and emission coefficient; a transistor's Is, Bf, Nf, Br and Nr
};

struct ArcNodal {                    // made from the parts
	unsigned driven, caps, junctions, seen;
	double saturation[ARC_NODAL_JUNCTIONS], scale[ARC_NODAL_JUNCTIONS], critical[ARC_NODAL_JUNCTIONS];
	double turn[ARC_NODAL_JUNCTIONS][ARC_NODAL_JUNCTIONS];  // what each junction's current does to each one's voltage
	double held[ARC_NODAL_JUNCTIONS + ARC_NODAL_CAPS + ARC_NODAL_SEEN][ARC_NODAL_CAPS];  // what the capacitors do to junctions, to capacitors, to what is seen
	double in[ARC_NODAL_JUNCTIONS + ARC_NODAL_CAPS + ARC_NODAL_SEEN][ARC_NODAL_DRIVEN];
	double current[ARC_NODAL_JUNCTIONS + ARC_NODAL_CAPS + ARC_NODAL_SEEN][ARC_NODAL_JUNCTIONS];
};
struct ArcNodalState {               // part of a board's state
	double held[ARC_NODAL_CAPS], junction[ARC_NODAL_JUNCTIONS];
};

// Node 0 is ground, those from 1 to `driven` have the voltages that a step is given, and the others follow without a gap. seen: up to three nodes
// whose voltages a step gives back, 0 for none. False if there is too much of anything.
bool arcNodalMake(struct ArcNodal* c, const struct ArcPart* parts, unsigned count, unsigned driven, const uint8_t seen[ARC_NODAL_SEEN], double rate);
// The state that it settles to with these voltages
void arcNodalRest(struct ArcNodalState* s, const struct ArcPart* parts, unsigned count, unsigned driven, double rate, const double* in);
void arcNodalStep(const struct ArcNodal* c, struct ArcNodalState* s, const double* in, double* out);
void arcNodalLoaded(struct ArcNodalState* s);

#endif

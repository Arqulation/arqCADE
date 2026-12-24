/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "nodal.h"
#include "discrete/node.h"

#include <math.h>
#include <string.h>

enum { POWERS = 64, TRIES = 60 };
#define LN2 0.69314718055994530942
#define THERMAL 0.02585              // V, at 300 K
#define LEAK 1e-12                   // siemens from every node to ground, so that none hangs in the air
#define NEAR 1e-6                    // V
static double powers[POWERS];        // of 2: 0/64, 1/64...

// --- Making it ---

struct Work {
	unsigned nodes, driven, caps, junctions;
	double g[ARC_NODAL_NODES][2 * ARC_NODAL_NODES];  // the unknown nodes' conductances, and room for the inverse
	double in[ARC_NODAL_NODES][ARC_NODAL_DRIVEN];
	double held[ARC_NODAL_NODES][ARC_NODAL_CAPS], current[ARC_NODAL_NODES][ARC_NODAL_JUNCTIONS];
	struct { uint8_t a, b; double g; } cap[ARC_NODAL_CAPS];
	struct { uint8_t a, b; double saturation, volts; } junction[ARC_NODAL_JUNCTIONS];
};

static void across(struct Work* w, unsigned from, unsigned to, unsigned plus, unsigned minus, double g) {  // a current of g x (plus - minus) between two nodes
	unsigned const ends[2] = { from, to }, by[2] = { plus, minus };
	for (unsigned e = 0; e < 2; e++) {
		if (ends[e] <= w->driven) {
			continue;
		}
		unsigned const row = ends[e] - w->driven - 1;
		for (unsigned k = 0; k < 2; k++) {
			double const v = e == k ? g : -g;
			if (by[k] > w->driven) {
				w->g[row][by[k] - w->driven - 1] += v;
			} else if (by[k]) {
				w->in[row][by[k] - 1] -= v;
			}
		}
	}
}

static bool capacitor(struct Work* w, unsigned a, unsigned b, double g) {
	if (w->caps == ARC_NODAL_CAPS) {
		return false;
	}
	w->cap[w->caps].a = (uint8_t) a, w->cap[w->caps].b = (uint8_t) b, w->cap[w->caps].g = g;
	across(w, a, b, a, b, g);
	if (a > w->driven) {
		w->held[a - w->driven - 1][w->caps] += 1;
	}
	if (b > w->driven) {
		w->held[b - w->driven - 1][w->caps] -= 1;
	}
	w->caps++;
	return true;
}

static bool junction(struct Work* w, unsigned a, unsigned b, double saturation, double volts) {
	if (w->junctions == ARC_NODAL_JUNCTIONS) {
		return false;
	}
	w->junction[w->junctions].a = (uint8_t) a, w->junction[w->junctions].b = (uint8_t) b;
	w->junction[w->junctions].saturation = saturation, w->junction[w->junctions++].volts = volts * THERMAL;
	return true;
}

static void into(struct Work* w, unsigned node, double share) {  // of the newest junction's current
	if (node > w->driven) {
		w->current[node - w->driven - 1][w->junctions - 1] += share;
	}
}

static bool place(struct Work* w, const struct ArcPart* p, double rate) {
	switch (p->kind) {
	case ARC_OHMS:
		across(w, p->a, p->b, p->a, p->b, 1 / p->value);
		return true;
	case ARC_FARADS:
		return capacitor(w, p->a, p->b, 2 * rate * p->value);
	case ARC_DIODE:
		if (!junction(w, p->a, p->b, p->model[0], p->model[1])) {
			return false;
		}
		into(w, p->a, -1), into(w, p->b, 1);
		return true;
	case ARC_NPN: {                  // after Ebers and Moll
		double const forward = p->model[1] / (1 + p->model[1]), back = p->model[3] / (1 + p->model[3]);
		if (!junction(w, p->b, p->c, p->model[0] / forward, p->model[2])) {
			return false;
		}
		into(w, p->b, forward - 1), into(w, p->a, -forward), into(w, p->c, 1);
		if (!junction(w, p->b, p->a, p->model[0] / back, p->model[4])) {
			return false;
		}
		into(w, p->b, back - 1), into(w, p->a, 1), into(w, p->c, -back);
		return true;
	}
	case ARC_AMPLIFIER: {            // a current into a capacitor, whose voltage is what the output has behind 50 ohms
		double const farads = 1e-9, ohms = 50;
		unsigned const inside = w->driven + 1 + w->nodes;
		if (w->nodes == ARC_NODAL_NODES) {
			return false;
		}
		w->nodes++;
		across(w, 0, inside, p->b, p->c, 2 * 3.14159265358979323846 * p->value * farads);
		across(w, p->a, 0, p->a, inside, 1 / ohms);
		return capacitor(w, inside, 0, 2 * rate * farads);
	}
	default:
		return false;
	}
}

static bool turnOver(struct Work* w) {  // the inverse, in the right half
	unsigned const n = w->nodes;
	for (unsigned i = 0; i < n; i++) {
		w->g[i][i] += LEAK;
		memset(&w->g[i][n], 0, n * sizeof(double));
		w->g[i][n + i] = 1;
	}
	for (unsigned i = 0; i < n; i++) {
		unsigned best = i;
		for (unsigned r = i + 1; r < n; r++) {
			best = fabs(w->g[r][i]) > fabs(w->g[best][i]) ? r : best;
		}
		if (w->g[best][i] == 0) {
			return false;
		}
		for (unsigned k = 0; k < 2 * n; k++) {
			double const t = w->g[i][k];
			w->g[i][k] = w->g[best][k], w->g[best][k] = t;
		}
		double const by = 1 / w->g[i][i];
		for (unsigned k = 0; k < 2 * n; k++) {
			w->g[i][k] *= by;
		}
		for (unsigned r = 0; r < n; r++) {
			double const part = w->g[r][i];
			for (unsigned k = 0; r != i && part != 0 && k < 2 * n; k++) {
				w->g[r][k] -= part * w->g[i][k];
			}
		}
	}
	return true;
}

// The voltage from b to a, by all that drives the circuit, into a row
static void voltage(const struct Work* w, struct ArcNodal* c, unsigned row, unsigned a, unsigned b, double by) {
	unsigned const ends[2] = { a, b }, n = w->nodes;
	for (unsigned e = 0; e < 2; e++) {
		double const sign = e ? -by : by;
		if (ends[e] <= w->driven) {
			if (ends[e]) {
				c->in[row][ends[e] - 1] += sign;
			}
			continue;
		}
		const double* const line = &w->g[ends[e] - w->driven - 1][n];
		for (unsigned i = 0; i < n; i++) {
			for (unsigned k = 0; k < w->caps; k++) {
				c->held[row][k] += sign * line[i] * w->held[i][k];
			}
			for (unsigned k = 0; k < w->driven; k++) {
				c->in[row][k] += sign * line[i] * w->in[i][k];
			}
			for (unsigned k = 0; k < w->junctions; k++) {
				c->current[row][k] += sign * line[i] * w->current[i][k];
			}
		}
	}
}

bool arcNodalMake(struct ArcNodal* c, const struct ArcPart* parts, unsigned count, unsigned driven, const uint8_t seen[ARC_NODAL_SEEN], double rate) {
	struct Work w = { .driven = driven };
	if (!powers[0]) {
		for (unsigned i = 0; i < POWERS; i++) {
			powers[i] = arcExp(i * (LN2 / POWERS));
		}
	}
	memset(c, 0, sizeof(*c));
	for (unsigned i = 0; i < count; i++) {
		unsigned const last = parts[i].a > parts[i].b ? parts[i].a : parts[i].b, highest = parts[i].c > last ? parts[i].c : last;
		w.nodes = highest > driven + w.nodes ? highest - driven : w.nodes;
	}
	if (driven > ARC_NODAL_DRIVEN || w.nodes > ARC_NODAL_NODES) {
		return false;
	}
	for (unsigned i = 0; i < count; i++) {
		if (!place(&w, &parts[i], rate)) {
			return false;
		}
	}
	if (!turnOver(&w)) {
		return false;
	}
	c->driven = driven, c->caps = w.caps, c->junctions = w.junctions;
	for (unsigned j = 0; j < w.junctions; j++) {
		double const volts = w.junction[j].volts;
		voltage(&w, c, j, w.junction[j].a, w.junction[j].b, 1);
		memcpy(c->turn[j], c->current[j], sizeof(c->turn[j]));
		c->saturation[j] = w.junction[j].saturation, c->scale[j] = 1 / volts;
		c->critical[j] = volts * arcLog(volts / (w.junction[j].saturation * 1.41421356237309504880));
	}
	for (unsigned k = 0; k < w.caps; k++) {  // (what a capacitor holds is its conductance times its voltage and its current)
		unsigned const row = w.junctions + k;
		voltage(&w, c, row, w.cap[k].a, w.cap[k].b, 2 * w.cap[k].g);
		c->held[row][k] -= 1;
	}
	for (; c->seen < ARC_NODAL_SEEN && seen[c->seen]; c->seen++) {
		voltage(&w, c, w.junctions + w.caps + c->seen, seen[c->seen], 0, 1);
	}
	return true;
}

// --- Running it ---

static double raise(double x) {      // e to the x, to 11 digits
	double const y = (x < -600 ? -600 : x > 600 ? 600 : x) * (POWERS / LN2);
	int const n = (int) (y + 65536.5) - 65536, part = n & (POWERS - 1);
	double const r = (y - n) * (LN2 / POWERS);
	uint64_t bits;
	memcpy(&bits, &powers[part], sizeof(bits));
	bits += (uint64_t) (int64_t) ((n - part) / POWERS) << 52;
	double whole;
	memcpy(&whole, &bits, sizeof(whole));
	return whole * (1 + r * (1 + r * (0.5 + r * (1.0 / 6))));
}

// The junctions' currents
static void solve(const struct ArcNodal* c, struct ArcNodalState* s, const double* in, double* current) {
	unsigned const n = c->junctions;
	double open[ARC_NODAL_JUNCTIONS];  // what each would have if none had a current
	for (unsigned j = 0; j < n; j++) {
		double v = 0;
		for (unsigned k = 0; k < c->caps; k++) {
			v += c->held[j][k] * s->held[k];
		}
		for (unsigned k = 0; k < c->driven; k++) {
			v += c->in[j][k] * in[k];
		}
		open[j] = v;
	}
	for (unsigned tries = 0; tries < TRIES; tries++) {
		double g[ARC_NODAL_JUNCTIONS], a[ARC_NODAL_JUNCTIONS][ARC_NODAL_JUNCTIONS], d[ARC_NODAL_JUNCTIONS];
		for (unsigned j = 0; j < n; j++) {
			double const e = c->saturation[j] * raise(s->junction[j] * c->scale[j]);
			current[j] = e - c->saturation[j], g[j] = e * c->scale[j];
		}
		for (unsigned j = 0; j < n; j++) {
			d[j] = open[j] - s->junction[j];
			for (unsigned k = 0; k < n; k++) {
				d[j] += c->turn[j][k] * current[k];
				a[j][k] = (j == k) - c->turn[j][k] * g[k];
			}
		}
		for (unsigned i = 0; i < n; i++) {
			for (unsigned r = i + 1; r < n; r++) {
				double const part = a[r][i] / a[i][i];
				for (unsigned k = i + 1; k < n; k++) {
					a[r][k] -= part * a[i][k];
				}
				d[r] -= part * d[i];
			}
		}
		bool near = true;
		for (unsigned i = n; i-- > 0;) {
			for (unsigned k = i + 1; k < n; k++) {
				d[i] -= a[i][k] * d[k];
			}
			d[i] /= a[i][i];
		}
		for (unsigned j = 0; j < n; j++) {
			// (Beyond where it begins to conduct a junction goes on in small steps.)
			double const from = s->junction[j], base = from > c->critical[j] ? from : c->critical[j], most = base + 3 / c->scale[j];
			double const to = from + d[j] > most ? most : from + d[j];
			near = near && to - from < NEAR && from - to < NEAR;
			current[j] += g[j] * (to - from);
			s->junction[j] = to;
		}
		if (near) {
			break;
		}
	}
}

void arcNodalStep(const struct ArcNodal* c, struct ArcNodalState* s, const double* in, double* out) {
	double current[ARC_NODAL_JUNCTIONS], result[ARC_NODAL_CAPS + ARC_NODAL_SEEN];
	if (c->junctions) {
		solve(c, s, in, current);
	}
	for (unsigned i = 0; i < c->caps + c->seen; i++) {
		unsigned const row = c->junctions + i;
		double v = 0;
		for (unsigned k = 0; k < c->caps; k++) {
			v += c->held[row][k] * s->held[k];
		}
		for (unsigned k = 0; k < c->driven; k++) {
			v += c->in[row][k] * in[k];
		}
		for (unsigned k = 0; k < c->junctions; k++) {
			v += c->current[row][k] * current[k];
		}
		result[i] = v;
	}
	memcpy(s->held, result, c->caps * sizeof(result[0]));
	memcpy(out, result + c->caps, c->seen * sizeof(result[0]));
}

void arcNodalRest(struct ArcNodalState* s, const struct ArcPart* parts, unsigned count, unsigned driven, double rate, const double* in) {
	static struct ArcNodal slow;
	double const seldom = 1e-7;      // steps a second: as good as no current through a capacitor
	double out[ARC_NODAL_SEEN];
	memset(s, 0, sizeof(*s));
	if (arcNodalMake(&slow, parts, count, driven, (const uint8_t[ARC_NODAL_SEEN]) { 0 }, seldom)) {
		arcNodalStep(&slow, s, in, out);
		for (unsigned k = 0; k < slow.caps; k++) {  // (twice the conductance times the voltage there, once here)
			s->held[k] *= rate / seldom / 2;
		}
	}
}

void arcNodalLoaded(struct ArcNodalState* s) {
	for (unsigned k = 0; k < ARC_NODAL_CAPS; k++) {
		s->held[k] = fabs(s->held[k]) < 1e6 ? s->held[k] : 0;
	}
	for (unsigned k = 0; k < ARC_NODAL_JUNCTIONS; k++) {
		s->junction[k] = fabs(s->junction[k]) < 1e3 ? s->junction[k] : 0;
	}
}

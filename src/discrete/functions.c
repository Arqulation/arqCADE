/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The functions of the discrete circuits, in nothing but additions, multiplications and divisions: those are rounded the
// same way on every machine, and the libraries' own exp or log aren't. Each is good to a few units in the last place.

#include "node.h"

#include <math.h>
#include <string.h>

// (split so that the first part times a small whole number is exact)
#define LN2_HIGH 0.693147180369123816490
#define LN2_LOW 1.90821492927058770002e-10
#define HALF_PI_HIGH 1.57079632673412561417
#define HALF_PI_LOW 6.07710050650619224932e-11

static double powerOf2(int k) {
	uint64_t const bits = (uint64_t) (k + 1023) << 52;
	double x;
	memcpy(&x, &bits, sizeof(x));
	return x;
}

double arcExp(double x) {
	if (x != x || x > 709.78) {
		return x != x ? x : HUGE_VAL;
	}
	if (x < -745.2) {
		return 0;
	}
	int const k = (int) floor(x * 1.44269504088896340736 + 0.5);
	double const r = (x - k * LN2_HIGH) - k * LN2_LOW;
	double sum = 1;
	for (int i = 13; i > 0; i--) {
		sum = 1 + sum * r / i;
	}
	return k < -1000 ? sum * powerOf2(k + 200) * powerOf2(-200) : k > 1023 ? sum * powerOf2(1023) * 2 : sum * powerOf2(k);
}

double arcLog(double x) {
	if (!(x > 0) || x > 1.7976931348623157e308) {
		return x == 0 ? -HUGE_VAL : x > 0 ? x : (double) NAN;
	}
	int k = 0;
	if (x < 2.2250738585072014e-308) {
		x *= powerOf2(54), k = -54;
	}
	uint64_t bits;
	memcpy(&bits, &x, sizeof(bits));
	k += (int) (bits >> 52) - 1023;
	bits = (bits & UINT64_C(0xFFFFFFFFFFFFF)) | UINT64_C(0x3FF) << 52;
	double m;
	memcpy(&m, &bits, sizeof(m));
	if (m > 1.41421356237309504880) {
		m /= 2, k++;
	}
	double const f = (m - 1) / (m + 1), square = f * f;
	double sum = 0;
	for (int i = 23; i > 1; i -= 2) {
		sum = (sum + 1.0 / i) * square;
	}
	return k * LN2_HIGH + (2 * f + (2 * f * sum + k * LN2_LOW));
}

double arcLog10(double x) {
	return arcLog(x) * 0.43429448190325182765;
}

double arcPow(double x, double y) {
	return y == 0 ? 1 : x == 0 ? (y > 0 ? 0 : HUGE_VAL) : arcExp(y * arcLog(x));
}

static double sinOrCos(double x, int quarter) {
	double const n = floor(x * 0.63661977236758134308 + 0.5);
	double const r = (x - n * HALF_PI_HIGH) - n * HALF_PI_LOW, square = r * r;
	quarter += (int) (n - 4 * floor(n / 4));
	double sum = 1;
	for (int i = quarter & 1 ? 18 : 19; i > 1; i -= 2) {
		sum = 1 - sum * square / (i * (i - 1));
	}
	sum = quarter & 1 ? sum : sum * r;
	return quarter & 2 ? -sum : sum;
}

double arcSin(double x) {
	return fabs(x) < 1e9 ? sinOrCos(x, 0) : 0;
}

double arcTan(double x) {
	return fabs(x) < 1e9 ? sinOrCos(x, 0) / sinOrCos(x, 1) : 0;
}

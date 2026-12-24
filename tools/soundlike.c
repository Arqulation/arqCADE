/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// soundlike OURS.wav MAME.wav [NAME]: how alike two recordings of the same play are, though one starts later and the games drift apart.
// Each second of ours is looked for in the other within a second and a half; what is found says how alike and how loud. The strongest
// tone of each second says whether the pitch is right, and the bands whether one is duller, even where nothing is found.
// One line: rms of both | seconds alike, the best, loudness beside MAME's | the pitch beside MAME's | bands beside MAME's in decibels.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RATE 12000
#define PI 3.14159265358979323846
#define BANDS 7
static const int edges[BANDS + 1] = { 60, 200, 500, 1000, 2000, 4000, 8000, 16000 };

struct Sound { int rate; long n; float* left; double rms; };

static int load(const char* path, struct Sound* s) {
	FILE* const f = fopen(path, "rb");
	uint8_t head[12], chunk[8], form[16];
	int channels = 0, bits = 0;
	if (!f || fread(head, 1, 12, f) != 12 || memcmp(head, "RIFF", 4) || memcmp(head + 8, "WAVE", 4)) {
		if (f) {
			fclose(f);
		}
		return 0;
	}
	while (fread(chunk, 1, 8, f) == 8) {
		uint32_t size = chunk[4] | chunk[5] << 8 | chunk[6] << 16 | (uint32_t) chunk[7] << 24;
		if (!memcmp(chunk, "fmt ", 4) && size >= 16 && fread(form, 1, 16, f) == 16) {
			channels = form[2], bits = form[14], s->rate = form[4] | form[5] << 8 | form[6] << 16;
			fseek(f, (long) (size - 16 + (size & 1)), SEEK_CUR);
		} else if (!memcmp(chunk, "data", 4)) {
			if (!channels || bits != 16) {
				break;
			}
			long const at = ftell(f);
			fseek(f, 0, SEEK_END);
			long const rest = ftell(f) - at;
			size = size > (uint32_t) rest || !size ? (uint32_t) rest : size;  // (a recording that was cut short)
			fseek(f, at, SEEK_SET);
			s->n = (long) (size / 2 / (unsigned) channels);
			int16_t* const raw = malloc((size_t) s->n * 2 * (unsigned) channels + 1);
			s->left = malloc((size_t) s->n * sizeof(float) + 1);
			s->n = (long) fread(raw, 2 * (size_t) channels, (size_t) s->n, f);
			double sum = 0, squares = 0;
			for (long i = 0; i < s->n; i++) {
				s->left[i] = raw[i * channels];
				sum += s->left[i], squares += (double) s->left[i] * s->left[i];
			}
			s->rms = s->n ? sqrt(fmax(0, squares / s->n - sum / s->n * (sum / s->n))) : 0;
			free(raw);
			fclose(f);
			return s->n > 0;
		} else {
			fseek(f, (long) (size + (size & 1)), SEEK_CUR);
		}
	}
	fclose(f);
	return 0;
}

static void fft(double* re, double* im, int n, int back) {
	for (int i = 1, j = 0; i < n; i++) {
		int bit = n >> 1;
		for (; j & bit; bit >>= 1) {
			j ^= bit;
		}
		j ^= bit;
		if (i < j) {
			double t = re[i]; re[i] = re[j], re[j] = t;
			t = im[i], im[i] = im[j], im[j] = t;
		}
	}
	for (int len = 2; len <= n; len <<= 1) {
		double const a = (back ? 2 : -2) * PI / len, cr = cos(a), ci = sin(a);
		for (int i = 0; i < n; i += len) {
			double wr = 1, wi = 0;
			for (int k = 0; k < len / 2; k++) {
				int const p = i + k, q = p + len / 2;
				double const xr = re[q] * wr - im[q] * wi, xi = re[q] * wi + im[q] * wr;
				re[q] = re[p] - xr, im[q] = im[p] - xi, re[p] += xr, im[p] += xi;
				double const t = wr * cr - wi * ci;
				wi = wr * ci + wi * cr, wr = t;
			}
		}
	}
}

// To 12 kHz, each sample the mean of those about it
static float* slow(const struct Sound* s, long* n) {
	*n = (long) ((double) s->n * RATE / s->rate);
	float* const out = malloc((size_t) *n * sizeof(float) + 1);
	int const k = s->rate / RATE + 1;
	for (long i = 0; i < *n; i++) {
		long const at = (long) ((double) i * s->rate / RATE);
		double sum = 0;
		int c = 0;
		for (long j = at - k / 2; j <= at + k / 2; j++) {
			if (j >= 0 && j < s->n) {
				sum += s->left[j], c++;
			}
		}
		out[i] = (float) (c ? sum / c : 0);
	}
	return out;
}

static int upDouble(const void* a, const void* b) {
	double const x = *(const double*) a, y = *(const double*) b;
	return x < y ? -1 : x > y;
}

// The bands' power over all of it, and each second's strongest tone (0: too quiet)
static void spectrum(const struct Sound* s, double* bands, double* tone, long seconds) {
	enum { N = 8192 };
	static double re[N], im[N], power[N / 2];
	long const step = s->rate / 8;
	long count = 0;
	memset(bands, 0, BANDS * sizeof(double));
	for (long sec = 0; sec < seconds; sec++) {
		memset(power, 0, sizeof(power));
		for (int part = 0; part < 8; part++) {
			long const at = sec * s->rate + part * step;
			if (at + N > s->n) {
				break;
			}
			double mean = 0;
			for (int i = 0; i < N; i++) {
				mean += s->left[at + i] / N;
			}
			for (int i = 0; i < N; i++) {
				re[i] = (s->left[at + i] - mean) * (0.5 - 0.5 * cos(2 * PI * i / N)), im[i] = 0;
			}
			fft(re, im, N, 0);
			for (int i = 1; i < N / 2; i++) {
				double const p = re[i] * re[i] + im[i] * im[i];
				power[i] += p;
				double const f = (double) i * s->rate / N;
				for (int b = 0; b < BANDS; b++) {
					bands[b] += f >= edges[b] && f < edges[b + 1] ? p : 0;
				}
			}
			count++;
		}
		int best = 0;
		for (int i = 1; i < N / 2 && (double) i * s->rate / N < 6000; i++) {
			best = (double) i * s->rate / N >= 60 && power[i] > power[best] ? i : best;
		}
		tone[sec] = best && power[best] > 8.0 * 30 * 30 * N * N / 64 ? (double) best * s->rate / N : 0;
	}
	for (int b = 0; b < BANDS; b++) {
		bands[b] = count ? bands[b] / count / N / N : 0;
	}
}

int main(int argc, char** argv) {
	struct Sound a, b;
	const char* const name = argc > 3 ? argv[3] : argc > 1 ? argv[1] : "";
	if (argc < 3 || !load(argv[1], &a)) {
		printf("%-11s ours isn't there\n", name);
		return 1;
	}
	if (!load(argv[2], &b)) {
		printf("%-11s MAME's isn't there (ours %.0f)\n", name, a.rms);
		return 1;
	}
	long na, nb;
	float *const x = slow(&a, &na), *const y = slow(&b, &nb);
	enum { AROUND = RATE * 3 / 2, FFT = 65536 };
	static double xr[FFT], xi[FFT], yr[FFT], yi[FFT];
	double loud[4096], best = 0, most = 0, upside[4096];
	int alike = 0, over = 0, heard = 0;
	for (long at = AROUND; at + RATE + AROUND < (na < nb ? na : nb) && heard < 4096; at += RATE) {
		double mean = 0, squares = 0;
		for (int i = 0; i < RATE; i++) {
			mean += x[at + i] / RATE;
		}
		for (int i = 0; i < RATE; i++) {
			squares += (x[at + i] - mean) * (x[at + i] - mean);
		}
		if (sqrt(squares / RATE) < 30) {
			continue;
		}
		heard++;
		memset(xr, 0, sizeof(xr)), memset(xi, 0, sizeof(xi)), memset(yr, 0, sizeof(yr)), memset(yi, 0, sizeof(yi));
		double my = 0;
		int const wide = RATE + 2 * AROUND;
		for (int i = 0; i < wide; i++) {
			my += y[at - AROUND + i] / wide;
		}
		for (int i = 0; i < RATE; i++) {
			xr[i] = x[at + i] - mean;
		}
		for (int i = 0; i < wide; i++) {
			yr[i] = y[at - AROUND + i] - my;
		}
		static double sum[RATE + 2 * AROUND + 1], sum2[RATE + 2 * AROUND + 1];
		for (int i = 0; i < wide; i++) {
			sum[i + 1] = sum[i] + yr[i], sum2[i + 1] = sum2[i] + yr[i] * yr[i];
		}
		fft(xr, xi, FFT, 0), fft(yr, yi, FFT, 0);
		for (int i = 0; i < FFT; i++) {
			double const r = yr[i] * xr[i] + yi[i] * xi[i], m = yi[i] * xr[i] - yr[i] * xi[i];
			yr[i] = r, yi[i] = m;
		}
		fft(yr, yi, FFT, 1);
		double c = 0, level = 1;
		for (int i = 0; i <= 2 * AROUND; i++) {
			double const m = (sum[i + RATE] - sum[i]) / RATE, e = sum2[i + RATE] - sum2[i] - m * m * RATE;
			double const v = e > RATE ? yr[i] / FFT / sqrt(e * squares) : 0;  // (its own mean goes: ours has none)
			if (fabs(v) > fabs(c)) {
				c = v, level = sqrt(squares / e);
			}
		}
		if (c > 0.8) {
			loud[alike++] = level;
		} else if (c < -0.8) {
			upside[over++] = level;
		}
		best = c > best ? c : best, most = fabs(c) > most ? fabs(c) : most;
	}
	long const seconds = (long) fmin((double) a.n / a.rate, (double) b.n / b.rate);
	double pa[BANDS], pb[BANDS], *const ta = calloc((size_t) seconds + 1, sizeof(double)), *const tb = calloc((size_t) seconds + 1, sizeof(double));
	spectrum(&a, pa, ta, seconds), spectrum(&b, pb, tb, seconds);
	double* const ratio = calloc((size_t) seconds + 1, sizeof(double));
	int tones = 0;
	for (long i = 0; i < seconds; i++) {
		if (ta[i] && tb[i]) {
			ratio[tones++] = ta[i] / tb[i];
		}
	}
	qsort(loud, (size_t) alike, sizeof(*loud), upDouble), qsort(upside, (size_t) over, sizeof(*upside), upDouble);
	qsort(ratio, (size_t) tones, sizeof(*ratio), upDouble);
	printf("%-11s %5.0f %5.0f | %2d of %2d %4.2f ", name, a.rms, b.rms, alike, heard, best);
	if (alike) {
		printf("x%5.2f", loud[alike / 2]);
	} else if (over) {
		printf("upside down %d x%.2f", over, upside[over / 2]);
	} else {
		printf("     -");
	}
	if (tones) {
		printf(" | pitch x%4.2f |", ratio[tones / 2]);
	} else {
		printf(" | pitch     - |");
	}
	for (int i = 0; i < BANDS; i++) {
		if (pb[i] > 0.05 || pa[i] > 0.05) {
			printf(" %5.1f", 10 * log10((pa[i] + 1e-3) / (pb[i] + 1e-3)));
		} else {
			printf("     -");
		}
	}
	printf("\n");
	return 0;
}

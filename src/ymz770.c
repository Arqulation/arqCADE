/* Copyright (c) Olivier Galibert, R. Belmont, MetalliC
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/ymz770.cpp and devices/sound/mpeg_audio.cpp (BSD-3-Clause). */

#include "ymz770.h"

#include <string.h>

enum { BLOCK_STEPS = 36, SILENT = 63, TABLES = 5, FULL_VOLUME = 128 << 17, FOREVER = 255, SYNC = 0xFFF, SYNC_WITHIN = 4096 * 8 };

// --- The blocks: layer 2 of ISO/IEC 11172-3, with a header of their own ---

// The standard's window, times 65536. Its second half is the first turned around, with the sign changed but at multiples of 64.
static const int32_t half[257] = {
	0, -1, -1, -1, -1, -1, -1, -2, -2, -2, -2, -3, -3, -4, -4, -5,
	-5, -6, -7, -7, -8, -9, -10, -11, -13, -14, -16, -17, -19, -21, -24, -26,
	-29, -31, -35, -38, -41, -45, -49, -53, -58, -63, -68, -73, -79, -85, -91, -97,
	-104, -111, -117, -125, -132, -139, -147, -154, -161, -169, -176, -183, -190, -196, -202, -208,
	213, 218, 222, 225, 227, 228, 228, 227, 224, 221, 215, 208, 200, 189, 177, 163,
	146, 127, 106, 83, 57, 29, -2, -36, -72, -111, -153, -197, -244, -294, -347, -401,
	-459, -519, -581, -645, -711, -779, -848, -919, -991, -1064, -1137, -1210, -1283, -1356, -1428, -1498,
	-1567, -1634, -1698, -1759, -1817, -1870, -1919, -1962, -2001, -2032, -2057, -2075, -2085, -2087, -2080, -2063,
	2037, 2000, 1952, 1893, 1822, 1739, 1644, 1535, 1414, 1280, 1131, 970, 794, 605, 402, 185,
	-45, -288, -545, -814, -1095, -1388, -1692, -2006, -2330, -2663, -3004, -3351, -3705, -4063, -4425, -4788,
	-5153, -5517, -5879, -6237, -6589, -6935, -7271, -7597, -7910, -8209, -8491, -8755, -8998, -9219, -9416, -9585,
	-9727, -9838, -9916, -9959, -9966, -9935, -9863, -9750, -9592, -9389, -9139, -8840, -8492, -8092, -7640, -7134,
	6574, 5959, 5288, 4561, 3776, 2935, 2037, 1082, 70, -998, -2122, -3300, -4533, -5818, -7154, -8540,
	-9975, -11455, -12980, -14548, -16155, -17799, -19478, -21189, -22929, -24694, -26482, -28289, -30112, -31947, -33791, -35640,
	-37489, -39336, -41176, -43006, -44821, -46617, -48390, -50137, -51853, -53534, -55178, -56778, -58333, -59838, -61289, -62684,
	-64019, -65290, -66494, -67629, -68692, -69679, -70590, -71420, -72169, -72835, -73415, -73908, -74313, -74630, -74856, -74992,
	75038,
};
// cos(n pi / 64), times 1 << 30
static const int32_t quarter[33] = {
	1073741824, 1072448455, 1068571464, 1062120190, 1053110176, 1041563127, 1027506862, 1010975242, 992008094, 970651112, 946955747,
	920979082, 892783698, 862437520, 830013654, 795590213, 759250125, 721080937, 681174602, 639627258, 596538995, 552013618, 506158392,
	459083786, 410903207, 361732726, 311690799, 260897982, 209476638, 157550647, 105245103, 52686014, 0,
};
static int32_t cosine[YMZ770_BANDS][YMZ770_BANDS / 2], window[YMZ770_STEP][16];

static int32_t cosineOf(unsigned n) {
	n &= 127;
	n = n > 64 ? 128 - n : n;
	return n > 32 ? -quarter[64 - n] : quarter[n];
}

static void tablesMake(void) {
	for (unsigned i = 0; i < YMZ770_BANDS; i++) {
		for (unsigned j = 0; j < YMZ770_BANDS / 2; j++) {
			cosine[i][j] = cosineOf(i * (2 * j + 1));
		}
		for (unsigned j = 0; j < 16; j++) {
			unsigned const at = i + j * 32;
			window[i][j] = at <= 256 ? half[at] : at % 64 ? -half[512 - at] : half[512 - at];
		}
	}
}

static uint8_t byteAt(const struct Ymz770Rom* rom, uint32_t at) {
	return at < rom->size ? rom->data[at] : 0;
}

static unsigned take(struct Ymz770Voice* v, const struct Ymz770Rom* rom, unsigned bits) {  // up to 16
	uint32_t const at = v->at >> 3, three = (uint32_t) byteAt(rom, at) << 16 | (uint32_t) byteAt(rom, at + 1) << 8 | byteAt(rom, at + 2);
	uint32_t const value = (three << (v->at & 7) & 0xFFFFFF) >> (24 - bits);
	v->at += bits;
	return value;
}

// The kinds that a band's number in a block stands for: 0 for a silent band, else a row of `levels`
enum { KINDS = 9 };
static const struct { uint8_t bits, kind[16]; } choice[KINDS] = {
	{ 4, { 0, 1, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17 } },
	{ 4, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 17 } },
	{ 3, { 0, 1, 2, 3, 4, 5, 6, 17 } },
	{ 2, { 0, 1, 2, 17 } },
	{ 0, { 0 } },
	{ 4, { 0, 1, 2, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 } },
	{ 3, { 0, 1, 2, 4, 5, 6, 7, 8 } },
	{ 4, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 } },
	{ 2, { 0, 1, 2, 4 } },
};
static const uint8_t choices[TABLES][YMZ770_BANDS] = {
	{ 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 4 },
	{ 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 4, 4 },
	{ 5, 5, 6, 6, 6, 6, 6, 6, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4 },
	{ 5, 5, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4 },
	{ 7, 7, 7, 7, 6, 6, 6, 6, 6, 6, 6, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 4, 4 },
};
static const uint8_t bandsOf[TABLES] = { 27, 30, 8, 12, 30 };
static const struct { uint16_t count; uint8_t bits; bool grouped; } levels[18] = {  // how many levels a sample has, and its bits, or those of three together
	{ 1, 0, false }, { 3, 5, true }, { 5, 7, true }, { 7, 3, false }, { 9, 10, true }, { 15, 4, false }, { 31, 5, false }, { 63, 6, false }, { 127, 7, false },
	{ 255, 8, false }, { 511, 9, false }, { 1023, 10, false }, { 2047, 11, false }, { 4095, 12, false }, { 8191, 13, false }, { 16383, 14, false }, { 32767, 15, false },
	{ 65535, 16, false },
};

// Finds the next block and reads what stands before its samples. False if there is none, or an empty one, which end a phrase.
static bool blockBegins(struct Ymz770Voice* v, const struct Ymz770Rom* rom) {
	uint32_t const limit = v->at + SYNC_WITHIN;
	unsigned sync = take(v, rom, 12), variant = 0;
	for (;; sync = (sync << 1 | take(v, rom, 1)) & SYNC) {
		if (v->at > limit || v->at >> 3 >= rom->size) {
			return false;
		}
		if (sync == SYNC) {
			variant = take(v, rom, 3);
			if ((variant & 3) == 2) {  // (2 and 6: with half the sample rate, and with all of it. The rate itself is the chip's own.)
				break;
			}
			v->at -= 3;
		}
	}
	bool const whole = take(v, rom, 1);  // older phrases, whose blocks are all of the same length
	unsigned const threes = take(v, rom, 4);
	take(v, rom, 2);
	unsigned const rest = take(v, rom, 2), stereo = take(v, rom, 4) >> 2, given = take(v, rom, 3), table = whole ? v->table : given;
	unsigned const steps = whole ? BLOCK_STEPS : 3 * threes + rest;
	take(v, rom, 1);
	if (stereo != 3 || table >= TABLES || !steps) {  // (phrases in stereo need two voices; no ROM known has one)
		return false;
	}
	uint8_t shared[YMZ770_BANDS] = { 0 };
	memset(v->kind, 0, sizeof(v->kind)), memset(v->factor, SILENT, sizeof(v->factor));
	for (unsigned b = 0; b < bandsOf[table]; b++) {
		unsigned const which = choices[table][b];
		v->kind[b] = choice[which].kind[take(v, rom, choice[which].bits)];
	}
	for (unsigned b = 0; b < YMZ770_BANDS; b++) {
		shared[b] = v->kind[b] ? (uint8_t) take(v, rom, 2) : 0;
	}
	for (unsigned b = 0; b < YMZ770_BANDS; b++) {
		if (v->kind[b]) {
			v->factor[0][b] = (uint8_t) take(v, rom, 6);
			v->factor[1][b] = shared[b] == 1 || shared[b] == 2 ? v->factor[0][b] : (uint8_t) take(v, rom, 6);
			v->factor[2][b] = shared[b] == 2 ? v->factor[0][b] : shared[b] == 3 ? v->factor[1][b] : (uint8_t) take(v, rom, 6);
		}
	}
	v->steps = (uint8_t) (steps > BLOCK_STEPS ? BLOCK_STEPS : steps);
	v->step = 0;
	return true;
}

// One sample of a band: the levels are spread evenly around 0. The factors go down by a third of an octave each.
static int32_t scaled(unsigned value, unsigned count, unsigned factor) {
	static const uint32_t third[3] = { 2147483648u, 1704458901, 1352829926 };  // 2, 2^(2/3), 2^(1/3), times 1 << 30
	return factor == SILENT ? 0 : (int32_t) (((int64_t) (2 * (int32_t) value - (int32_t) count + 1) * third[factor % 3] / count) >> (factor / 3 + 6));
}

static void bandsTake(struct Ymz770Voice* v, const struct Ymz770Rom* rom) {
	for (unsigned b = 0; b < YMZ770_BANDS; b++) {
		unsigned const kind = v->kind[b], count = levels[kind].count, bits = levels[kind].bits, factor = v->factor[v->step / 12][b];
		unsigned all = kind && levels[kind].grouped ? take(v, rom, bits) : 0;
		for (unsigned i = 0; i < 3; i++) {
			if (!kind) {
				v->band[i][b] = 0;
			} else if (levels[kind].grouped) {
				v->band[i][b] = scaled(all % count, count, factor);
				all /= count;
			} else {
				v->band[i][b] = scaled(take(v, rom, bits), count, factor);
			}
		}
	}
}

static void stepMake(struct Ymz770Voice* v, const struct Ymz770Rom* rom) {
	if (v->step % 3 == 0) {
		bandsTake(v, rom);
	}
	const int32_t* const in = v->band[v->step % 3];
	int32_t side[2][YMZ770_BANDS / 2];
	for (unsigned j = 0; j < YMZ770_BANDS / 2; j++) {
		side[0][j] = in[j] + in[YMZ770_BANDS - 1 - j], side[1][j] = in[j] - in[YMZ770_BANDS - 1 - j];
	}
	v->newest = (v->newest - 1) & 15;
	for (unsigned i = 0; i < YMZ770_BANDS; i++) {
		int64_t sum = 0;
		for (unsigned j = 0; j < YMZ770_BANDS / 2; j++) {
			sum += (int64_t) side[i & 1][j] * cosine[i][j];
		}
		v->history[v->newest][i] = (int32_t) (sum >> 30);
	}
	for (unsigned i = 0; i < YMZ770_STEP; i++) {
		int64_t sum = 0;
		for (unsigned j = 0; j < 16; j += 2) {
			const int32_t *const a = v->history[(v->newest + j) & 15], *const b = v->history[(v->newest + j + 1) & 15];
			if (i < 16) {
				sum += (int64_t) a[16 + i] * window[i][j] - (int64_t) b[16 - i] * window[i][j + 1];
			} else {
				sum -= (int64_t) (i == 16 ? 0 : a[48 - i]) * window[i][j] + (int64_t) b[i - 16] * window[i][j + 1];
			}
		}
		sum = (sum + (1 << 24)) >> 25;
		v->out[i] = (int16_t) (sum > 32767 ? 32767 : sum < -32768 ? -32768 : sum);
	}
	v->step++;
	v->sample = 0;
}

// --- The voices ---

static void forget(struct Ymz770Voice* v) {
	memset(v->history, 0, sizeof(v->history));
	v->newest = 0;
}

static bool sounds(const struct Ymz770Voice* v) {  // whether it is inside a block
	return v->sample < YMZ770_STEP || v->step < v->steps;
}

static uint32_t entry(const struct Ymz770Rom* rom, uint32_t at) {  // a place, out of one of the ROM's lists
	uint32_t const three = (uint32_t) byteAt(rom, at + 1) << 16 | (uint32_t) byteAt(rom, at + 2) << 8 | byteAt(rom, at + 3);
	return rom->second ? ((byteAt(rom, at) & 15u) << 24 | three) * 2 : three;
}

// A voice between two blocks: the next one of its phrase, the first of one that starts or starts again, or the end
static void nextBlock(struct Ymz770Voice* v, const struct Ymz770Rom* rom) {
	for (;;) {
		if (v->last) {
			if (!v->loop) {
				v->playing = false;
				forget(v);
				return;
			}
			v->loop -= v->loop != FOREVER;
			v->starts = true;
		}
		if (!v->playing) {
			return;
		}
		if (v->starts) {
			uint32_t const at = 4u * v->phrase;
			v->table = byteAt(rom, at) >> 4 & 7;
			v->at = entry(rom, at) * 8;
			if (!v->last && v->next.volume != v->now.volume) {
				forget(v);  // (what is left of the phrase before may be heard else. When the chip does this isn't known.)
			}
			v->starts = false;
		}
		if (blockBegins(v, rom)) {
			v->last = v->steps < BLOCK_STEPS;
			v->now = v->next;
			return;
		}
		v->steps = v->step = 0;
		v->playing = !v->last;  // (a phrase that has nothing at all isn't begun twice)
		v->last = true;
	}
}

static int32_t voiceNext(struct Ymz770Voice* v, const struct Ymz770Rom* rom) {
	if (!sounds(v)) {
		if (!v->playing || v->paused) {
			return 0;
		}
		nextBlock(v, rom);
		if (!sounds(v)) {
			return 0;
		}
	}
	if (v->sample == YMZ770_STEP) {
		stepMake(v, rom);
	}
	int32_t const sample = v->out[v->sample++] * (v->volume >> 17) >> 7;
	if (!sounds(v) && !v->playing) {
		forget(v);
	}
	return sample * v->now.volume >> 7;
}

static void start(struct Ymz770Voice* v) {
	v->starts = v->playing = true;
	v->last = false;
}

// --- The registers, and the lists that write them ---

static void listStops(struct Ymz770* y, const struct Ymz770List* list) {
	for (unsigned n = 0; n < YMZ770_VOICES; n++) {
		if (list->stops >> n & 1) {
			y->voice[n].playing = false;
		}
	}
}

static void listStarts(struct Ymz770List* list, const struct Ymz770Rom* rom) {
	list->at = entry(rom, (rom->second ? 0x2000 : 0x400) + 4u * list->number);
	list->wait = 0;
	list->playing = true;
}

static void write770(struct Ymz770* y, const struct Ymz770Rom* rom, unsigned reg, uint8_t data) {
	if (reg == 0) {
		y->mute = data & 1;
	} else if (reg == 1) {
		y->volume = data;
	} else if (reg == 2) {
		y->boost = data & 7, y->limit = data >> 4 & 7;
	} else if (reg >= 0x40 && reg < 0x60) {
		struct Ymz770Voice* const v = &y->voice[reg >> 2 & 7];
		switch (reg & 3) {
		case 0:
			v->phrase = data;
			break;
		case 1:
			v->volume = FULL_VOLUME;
			v->next.volume = data;
			break;
		case 2:
			v->next.pan = (uint8_t) (data << 3);
			break;
		default:
			if ((data & 6) == 2 || ((data & 6) == 6 && !v->playing)) {  // (6: go on, if it plays)
				start(v);
			} else if (!(data & 6)) {
				v->playing = false;
			}
			v->loop = data & 1 ? FOREVER : 0;
		}
	} else if (reg >= 0x80) {
		struct Ymz770List* const list = &y->list[reg >> 4 & 7];
		switch (reg & 15) {
		case 0:
			list->number = data;
			break;
		case 1:
			if ((data & 6) == 2 || ((data & 6) == 6 && !list->playing)) {
				listStarts(list, rom);
			} else if (!(data & 6) && list->playing) {
				list->playing = false;
				listStops(y, list);
			}
			list->loop = data & 1;
			break;
		case 2:
			list->timer = (uint16_t) ((list->timer & 0xFF) | data << 8);
			break;
		case 3:
			list->timer = (uint16_t) ((list->timer & 0xFF00) | data);
			break;
		case 6:
			list->stops = data;
			break;
		default:
			break;
		}
	}
}

static void pairSet(uint16_t* to, unsigned reg, uint8_t data, uint8_t upper) {  // the upper half at even registers
	*to = (uint16_t) (reg & 1 ? (*to & 0xFF00) | data : (*to & 0xFF) | (data & upper) << 8);
}

static void write774List(struct Ymz770* y, const struct Ymz770Rom* rom, unsigned reg, uint8_t data) {
	struct Ymz770List *const list = &y->list[reg & 7], *const pair = &y->list[reg >> 1 & 7];
	struct Ymz770Chain* const chain = &y->chain[reg & 7];
	switch (reg & 0xF8) {
	case 0x60: case 0x68:
		pairSet(&pair->number, reg, data, 7);
		break;
	case 0x70:
		if (data) {
			listStarts(list, rom);
			list->paused = false;
		} else {
			if (list->playing) {
				listStops(y, list);
			}
			list->playing = false;
		}
		break;
	case 0x78:
		list->paused = data != 0;
		break;
	case 0x80:
		list->loop = data;
		break;
	case 0x88: case 0x90:
		pairSet(&y->list[(reg - 0x88) >> 1].timer, reg, data, 0xFF);
		break;
	case 0xA0: case 0xA8:
		pairSet(&pair->stops, reg, data, 0xFF);
		break;
	case 0xB0:
		chain->number = data;
		break;
	case 0xB8:
		if (data) {
			chain->at = entry(rom, 0x6000 + 4u * chain->number);
			chain->playing = true, chain->waits = false;
		} else {
			chain->playing = false;
			if (list->playing) {
				listStops(y, list);
			}
			list->playing = false;
		}
		break;
	case 0xC0:
		chain->loop = data;
		break;
	default:
		break;
	}
}

static void write774(struct Ymz770* y, const struct Ymz770Rom* rom, unsigned bank, unsigned reg, uint8_t data) {
	if (reg < 0x10) {
		pairSet(&y->voice[(reg >> 1) + bank * 8].phrase, reg, data, 7);
	} else if (reg < 0x60) {
		struct Ymz770Voice* const v = &y->voice[(reg & 7) + bank * 8];
		switch (reg & 0xF8) {
		case 0x10:
			v->next.target = data;
			break;
		case 0x18:
			v->next.delay = data;
			break;
		case 0x20:
			v->next.volume = data;
			break;
		case 0x28:
			v->next.pan = data;
			break;
		case 0x48:
			v->loop = data;
			break;
		case 0x50:
			if (data) {
				start(v);
				v->paused = false;
			} else {
				v->playing = false;
			}
			break;
		case 0x58:
			v->paused = data != 0;
			break;
		default:  // (slow pans, and a second pair of speakers: no game uses them)
			break;
		}
	} else if (reg < 0xD0) {
		if (!bank) {  // (the other bank: an equalizer)
			write774List(y, rom, reg, data);
		}
	} else if (reg == 0xD0) {
		y->volume = data;
	} else if (reg == 0xD2) {
		y->limit = data;
	} else if (reg == 0xF0) {
		y->bank = data & 1;
	}
}

static uint8_t listByte(uint32_t* at, const struct Ymz770Rom* rom) {
	return rom->size ? rom->data[(*at)++ % rom->size] : 0;
}

static void lists770(struct Ymz770* y, const struct Ymz770Rom* rom) {
	enum { WAIT = 0x0E, END = 0x0F };
	for (unsigned n = 0; n < YMZ770_LISTS; n++) {
		struct Ymz770List* const list = &y->list[n];
		if (!list->playing) {
			continue;
		}
		if (list->wait) {
			list->wait--;
			continue;
		}
		uint8_t const reg = listByte(&list->at, rom), data = listByte(&list->at, rom);
		if (reg == END) {
			listStops(y, list);
			if (list->loop) {
				listStarts(list, rom);
			} else {
				list->playing = false;
			}
		} else if (reg == WAIT) {
			list->wait = list->timer * 32u + 31;
		} else {
			write770(y, rom, reg, data);
		}
	}
}

static void chainNext(struct Ymz770Chain* chain, struct Ymz770List* list, const struct Ymz770Rom* rom) {
	uint8_t const high = listByte(&chain->at, rom);
	list->number = (uint16_t) ((high << 8 | listByte(&chain->at, rom)) & 0x7FF);
	list->loop = listByte(&chain->at, rom);
	listStarts(list, rom);
	list->paused = false;
	chain->waits = true;
	if (listByte(&chain->at, rom) == 0xFF) {
		if (chain->loop) {
			chain->loop -= chain->loop != FOREVER;
			chain->at = entry(rom, 0x6000 + 4u * chain->number);
		} else {
			chain->playing = false;
		}
	}
}

static void lists774(struct Ymz770* y, const struct Ymz770Rom* rom) {
	enum { BANK = 0xF0, WAIT = 0xFE, END = 0xFF };
	for (unsigned n = 0; n < YMZ770_LISTS; n++) {
		struct Ymz770List* const list = &y->list[n];
		struct Ymz770Chain* const chain = &y->chain[n];
		if (chain->playing && !chain->waits) {
			chainNext(chain, list, rom);
		}
		if (!list->playing || list->paused) {
			continue;
		}
		if (list->wait) {
			list->wait--;
			continue;
		}
		uint8_t const reg = listByte(&list->at, rom), data = listByte(&list->at, rom);
		if (reg == END) {
			listStops(y, list);
			if (list->loop) {
				list->loop -= list->loop != FOREVER;
				listStarts(list, rom);
			} else {
				list->playing = chain->waits = false;
			}
		} else if (reg == WAIT) {
			list->wait = list->timer * 32u + 31;
		} else if (reg == BANK) {
			list->bank = data & 1;
		} else {  // the registers of lists are this list's own
			bool const own = !list->bank && reg >= 0x60 && reg < 0xB0, pair = reg < 0x70 || (reg >= 0x88 && reg < 0x98) || reg >= 0xA0;
			write774(y, rom, list->bank, reg + (own ? pair ? n * 2 : n : 0), data);
		}
	}
}

static void volumesMove(struct Ymz770* y) {
	for (unsigned n = 0; n < YMZ770_VOICES; n++) {
		struct Ymz770Voice* const v = &y->voice[n];
		int32_t const target = v->now.target;
		if (v->playing && !v->paused && v->volume >> 17 != target) {
			unsigned const delay = v->now.delay;
			int32_t const step = (int32_t) (delay < 32 ? delay : (32 | (delay & 31)) << ((delay >> 5) - 1));
			v->volume = !delay ? target << 17 : v->volume >> 17 < target ? v->volume + step : v->volume - step;
		}
	}
}

// --- For the boards ---

void ymz770Power(struct Ymz770* y) {
	memset(y, 0, sizeof(*y));
	for (unsigned n = 0; n < YMZ770_VOICES; n++) {
		y->voice[n].now.pan = y->voice[n].next.pan = 64;
		y->voice[n].sample = YMZ770_STEP;
	}
	tablesMake();
}

void ymz770To(struct Ymz770* y, const struct Ymz770Rom* rom, int64_t clock, struct ArcStream* out) {
	static const int32_t most[4] = { INT32_MAX, 32768, 32768 * 875 / 1000, 32768 * 75 / 100 };  // the clip limiter's settings
	int const each = rom->second ? YMZ774_SAMPLE : YMZ770_SAMPLE;
	for (; y->at + each <= clock; y->at += each) {
		int32_t left = 0, right = 0;
		if (rom->second) {
			volumesMove(y);
			lists774(y, rom);
		} else {
			lists770(y, rom);
		}
		for (unsigned n = 0; n < YMZ770_VOICES; n++) {
			int32_t const sample = voiceNext(&y->voice[n], rom);
			right += sample * y->voice[n].now.pan >> 7;
			left += sample * (128 - y->voice[n].now.pan) >> 7;
		}
		int32_t const limit = most[y->limit < 4 ? y->limit : 0];
		left = left * y->volume >> (7 - y->boost), right = right * y->volume >> (7 - y->boost);
		left = left > limit ? limit : left < -limit ? -limit : left;
		right = right > limit ? limit : right < -limit ? -limit : right;
		arcStreamAdd(out, y->mute ? 0 : left, y->mute ? 0 : right);
	}
}

void ymz770Write(struct Ymz770* y, const struct Ymz770Rom* rom, unsigned port, uint8_t data) {
	if (!(port & 1)) {
		y->reg = data;
	} else if (rom->second) {
		write774(y, rom, y->bank, y->reg, data);
	} else {
		write770(y, rom, y->reg, data);
	}
}

uint8_t ymz770Read(const struct Ymz770* y, unsigned port) {
	enum { UPPER = 0xE3, LOWER = 0xE4 };
	uint8_t playing = 0;
	if (port & 1 && (y->reg == UPPER || y->reg == LOWER)) {
		for (unsigned n = 0; n < 8; n++) {
			playing |= (uint8_t) (y->voice[n + (y->reg == UPPER ? 8 : 0)].playing << n);
		}
	}
	return playing;
}

void ymz770Loaded(struct Ymz770* y) {
	for (unsigned n = 0; n < YMZ770_VOICES; n++) {
		struct Ymz770Voice* const v = &y->voice[n];
		v->newest &= 15;
		v->sample = v->sample > YMZ770_STEP ? YMZ770_STEP : v->sample;
		v->steps = v->steps > BLOCK_STEPS ? BLOCK_STEPS : v->steps;
		v->step = v->step > v->steps ? v->steps : v->step;
		for (unsigned b = 0; b < YMZ770_BANDS; b++) {
			v->kind[b] = v->kind[b] < sizeof(levels) / sizeof(*levels) ? v->kind[b] : 0;
			for (unsigned i = 0; i < 3; i++) {
				v->factor[i][b] &= SILENT;
			}
		}
	}
	y->bank &= 1;
	for (unsigned n = 0; n < YMZ770_LISTS; n++) {
		y->list[n].bank &= 1;
	}
	tablesMake();
}

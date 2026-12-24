/* Copyright (c) Frank Palazzolo, Jarek Burczynski, Aaron Giles, Jonathan Gevaryahu, Raphael Nabet, Couriersud, Michael Zapf
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/tms5110.cpp, tms5110r.hxx and tms5220.cpp (BSD-3-Clause). The tables are those of the chips, as read from their dies. */

#include "tispeech.h"

#include <string.h>

enum { CHIRP = 52, PARTS = 12, LAST_TURN = 7, FIRST_STAGES = 4, BEATS = 0x1FF };

static const uint8_t loudness[16] = {
	0, 1, 2, 3, 4, 6, 8, 11, 16, 23, 33, 47, 63, 85, 114, 0,
};
static const uint8_t loudness0280[16] = {
	0, 0, 1, 1, 2, 3, 5, 7, 10, 15, 21, 30, 43, 61, 86, 0,
};
static const uint8_t pitch0280[32] = {
	0, 41, 43, 45, 47, 49, 51, 53, 55, 58, 60, 63, 66, 70, 73, 76, 79, 83, 87, 90, 94, 99, 103, 107, 112, 118, 123, 129, 134, 140, 147, 153,
};
static const uint8_t pitch5110[32] = {
	0, 15, 16, 17, 19, 21, 22, 25, 26, 29, 32, 36, 40, 42, 46, 50, 55, 60, 64, 68, 72, 76, 80, 84, 86, 93, 101, 110, 120, 132, 144, 159,
};
static const uint8_t pitch2501[64] = {
	0, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 34, 36, 38, 40, 41, 43, 45, 48, 49, 51, 54, 55, 57, 60, 62, 64,
	68, 72, 74, 76, 81, 85, 87, 90, 96, 99, 103, 107, 112, 117, 122, 127, 133, 139, 145, 151, 157, 164, 171, 178, 186, 194, 202, 211,
};
static const uint8_t pitch5220[64] = {
	0, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 44, 46, 48, 50, 52, 53, 56,
	58, 60, 62, 65, 68, 70, 72, 76, 78, 80, 84, 86, 91, 94, 98, 101, 105, 109, 114, 118, 122, 127, 132, 137, 142, 148, 153, 159,
};
static const int16_t filter0280[TI_STAGES][32] = {
	{ -501, -497, -493, -488, -480, -471, -460, -446, -427, -405, -378, -344, -305, -259, -206, -148, -86, -21, 45, 110, 171, 227, 277, 320, 357, 388,
	  413, 434, 451, 464, 474, 498 },
	{ -349, -328, -305, -280, -252, -223, -192, -158, -124, -88, -51, -14, 23, 60, 97, 133, 167, 199, 230, 259, 286, 310, 333, 354, 372, 389, 404,
	  417, 429, 439, 449, 506 },
	{ -397, -365, -327, -282, -229, -170, -104, -36, 35, 104, 169, 228, 281, 326, 364, 396 },
	{ -369, -334, -293, -245, -191, -131, -67, -1, 64, 128, 188, 243, 291, 332, 367, 397 },
	{ -319, -286, -250, -211, -168, -122, -74, -25, 24, 73, 121, 167, 210, 249, 285, 318 },
	{ -290, -252, -209, -163, -114, -62, -9, 44, 97, 147, 194, 238, 278, 313, 344, 371 },
	{ -291, -256, -216, -174, -128, -80, -31, 19, 69, 117, 163, 206, 246, 283, 316, 345 },
	{ -218, -133, -38, 59, 152, 235, 305, 361 },
	{ -226, -157, -82, -3, 76, 151, 220, 280 },
	{ -179, -122, -61, 1, 62, 123, 179, 231 },
};
static const int16_t filter2801[TI_STAGES][32] = {
	{ -501, -498, -495, -490, -485, -478, -469, -459, -446, -431, -412, -389, -362, -331, -295, -253, -207, -156, -102, -45, 13, 70, 126, 179, 228,
	  272, 311, 345, 374, 399, 420, 437 },
	{ -376, -357, -335, -312, -286, -258, -227, -195, -161, -124, -87, -49, -10, 29, 68, 106, 143, 178, 212, 243, 272, 299, 324, 346, 366, 384, 400,
	  414, 427, 438, 448, 506 },
	{ -407, -381, -349, -311, -268, -218, -162, -102, -39, 25, 89, 149, 206, 257, 302, 341 },
	{ -290, -252, -209, -163, -114, -62, -9, 44, 97, 147, 194, 238, 278, 313, 344, 371 },
	{ -318, -283, -245, -202, -156, -107, -56, -3, 49, 101, 150, 196, 239, 278, 313, 344 },
	{ -193, -152, -109, -65, -20, 26, 71, 115, 158, 198, 235, 270, 301, 330, 355, 377 },
	{ -254, -218, -180, -140, -97, -53, -8, 36, 81, 124, 165, 204, 240, 274, 304, 332 },
	{ -205, -112, -10, 92, 187, 269, 336, 387 },
	{ -249, -183, -110, -32, 48, 126, 198, 261 },
	{ -190, -133, -73, -10, 53, 115, 173, 227 },
};
static const int16_t filter5110[TI_STAGES][32] = {
	{ -501, -498, -497, -495, -493, -491, -488, -482, -478, -474, -469, -464, -459, -452, -445, -437, -412, -380, -339, -288, -227, -158, -81, -1,
	  80, 157, 226, 287, 337, 379, 411, 436 },
	{ -328, -303, -274, -244, -211, -175, -138, -99, -59, -18, 24, 64, 105, 143, 180, 215, 248, 278, 306, 331, 354, 374, 392, 408, 422, 435, 445,
	  455, 463, 470, 476, 506 },
	{ -441, -387, -333, -279, -225, -171, -117, -63, -9, 45, 98, 152, 206, 260, 314, 368 },
	{ -328, -273, -217, -161, -106, -50, 5, 61, 116, 172, 228, 283, 339, 394, 450, 506 },
	{ -328, -282, -235, -189, -142, -96, -50, -3, 43, 90, 136, 182, 229, 275, 322, 368 },
	{ -256, -212, -168, -123, -79, -35, 10, 54, 98, 143, 187, 232, 276, 320, 365, 409 },
	{ -308, -260, -212, -164, -117, -69, -21, 27, 75, 122, 170, 218, 266, 314, 361, 409 },
	{ -256, -161, -66, 29, 124, 219, 314, 409 },
	{ -256, -176, -96, -15, 65, 146, 226, 307 },
	{ -205, -132, -59, 14, 87, 160, 234, 307 },
};
static const int8_t chirp0280[CHIRP] = {
	0, 42, -44, 50, -78, 18, 37, 20, 2, -31, -59, 2, 95, 90, 5, 15, 38, -4, -91, -91, -42, -35, -36, -4, 37, 43, 34, 33, 15, -1, -8, -18, -19, -17,
	-9, -10, -6, 0, 3, 2, 1,
};
static const int8_t chirp2801[CHIRP] = {
	0, 43, -44, 51, -77, 18, 37, 20, 2, -30, -58, 3, 96, 91, 5, 15, 38, -4, -90, -91, -42, -35, -35, -3, 37, 43, 35, 34, 15, -1, -8, -17, -19, -17,
	-9, -9, -6, 1, 4, 3, 1,
};
static const int8_t chirpLater[CHIRP] = {
	0, 3, 15, 40, 76, 108, 113, 80, 37, 38, 76, 68, 26, 50, 59, 19, 55, 26, 37, 31, 29,
};
static const uint8_t bitsOf[TI_STAGES] = { 5, 5, 4, 4, 4, 4, 4, 3, 3, 3 };
static const uint8_t glide[8] = { 0, 3, 3, 3, 2, 2, 1, 1 };  // how much of the way is left out at each turn, as a shift

static const struct {
	const uint8_t *loudness, *pitch;
	const int16_t (*stage)[32];
	const int8_t* chirp;
	uint8_t pitchBits;
} kinds[] = {
	[TI_5100] = { loudness0280, pitch0280, filter0280, chirp0280, 5 },
	[TI_5110A] = { loudness, pitch5110, filter5110, chirpLater, 5 },
	[TI_M58817] = { loudness, pitch0280, filter2801, chirp2801, 5 },
	[TI_5200] = { loudness, pitch2501, filter2801, chirpLater, 6 },
	[TI_5220] = { loudness, pitch5220, filter5110, chirpLater, 6 },
};

// The chip multiplies a number of 10 bits by one of 15, and what is above them is lost.
static int32_t times(int32_t a, int32_t b) {
	a = ((a + 0x200) & 0x3FF) - 0x200, b = ((b + 0x4000) & 0x7FFF) - 0x4000;
	return a * b >> 9;
}

static int32_t filtered(struct TiVoice* v, int32_t pulse) {
	int32_t up[TI_STAGES + 1];
	up[TI_STAGES] = times(v->before, pulse * 64);
	for (unsigned i = TI_STAGES; i-- > 0;) {
		up[i] = up[i + 1] - times(v->stage[i], v->kept[i]);
	}
	for (unsigned i = TI_STAGES - 1; i > 0; i--) {
		v->kept[i] = v->kept[i - 1] + times(v->stage[i - 1], up[i - 1]);
	}
	v->kept[0] = up[0];
	v->before = v->loudness;
	return up[0];
}

static int16_t glided(const struct TiVoice* v, int16_t now, int32_t to, bool nothing) {
	int32_t const way = v->jumps && v->turn ? 0 : to - now;
	return (int16_t) (nothing ? 0 : now + (way >> glide[v->turn]));
}

static void move(struct TiVoice* v, enum TiKind kind) {
	if (v->part == 0) {
		v->still = v->turn ? v->still : 0;
		v->loudness = glided(v, v->loudness, kinds[kind].loudness[v->frame.loudness], v->clear);
	} else if (v->part == 1) {
		v->pitch = glided(v, v->pitch, kinds[kind].pitch[v->frame.pitch], v->clear);
	} else if (v->part < PARTS) {
		unsigned const i = v->part - 2u;
		v->stage[i] = glided(v, v->stage[i], kinds[kind].stage[i][v->frame.stage[i]], i < FIRST_STAGES ? v->clear : v->clearLast);
	}
}

// Goes on to the next step; says whether a frame ends with this one.
static bool walk(struct TiVoice* v) {
	bool const last = ++v->step == 2 && v->part == PARTS, over = last && v->turn == LAST_TURN;
	if (last) {
		v->step = v->first, v->part = 0, v->turn = (v->turn + 1) & LAST_TURN;
	} else if (v->step == 3) {
		v->step = v->first, v->part++;
	}
	return over;
}

static void takeUp(struct TiVoice* v) {
	v->sounds = v->talks;
	v->talks |= v->asked;
}

int16_t tiVoiceSample(struct TiVoice* v, enum TiKind kind, void (*next)(struct TiVoice* v)) {
	if (!v->sounds) {
		if (walk(v)) {
			takeUp(v);
		}
		return -1;
	}
	if (v->turn == 0 && v->part == PARTS && v->step == 1) {
		next(v);
		bool const quiet = v->frame.loudness == TI_SILENCE, noisy = v->frame.pitch == 0;
		if (v->frame.loudness == TI_STOP) {
			v->talks = v->asked = 0;
		}
		v->jumps = v->noisy != noisy || (v->quiet && !quiet) || (kind >= TI_5200 && v->noisy && quiet);
	} else if (v->step == 2) {
		move(v, kind);
	}
	int32_t const pulse = !v->noisy ? kinds[kind].chirp[v->beat < CHIRP ? v->beat : CHIRP - 1] : v->noise & 1 ? -64 : 64;
	for (unsigned i = 0; i < 20; i++) {
		v->noise = (uint16_t) (v->noise << 1 | ((v->noise >> 12 ^ v->noise >> 3 ^ v->noise >> 2 ^ v->noise) & 1));
	}
	int32_t sample = ((filtered(v, pulse) + 0x4000) & 0x7FFF) - 0x4000;
	sample = (sample > 0x7FF ? 0x7FF : sample < -0x800 ? -0x800 : sample) & ~0xF;  // (the converter has eight bits)
	bool const held = v->part == PARTS && v->step == 1 && v->turn == LAST_TURN && v->jumps;
	if (walk(v)) {
		v->still |= held;
		v->quiet = v->frame.loudness == TI_SILENCE, v->noisy = v->frame.pitch == 0;
		takeUp(v);
	}
	v->beat = v->beat + 1 >= v->pitch || v->still ? 0 : (v->beat + 1) & BEATS;
	return (int16_t) (sample * 16 | (sample & 0x7F0) >> 3 | (sample & 0x400) >> 10);
}

void tiVoiceFrame(struct TiVoice* v, enum TiKind kind, unsigned (*bits)(unsigned count), bool (*dry)(void)) {
	v->clear = v->clearLast = 0;
	v->frame.loudness = (uint8_t) bits(4);
	if (v->frame.loudness == TI_SILENCE || v->frame.loudness == TI_STOP || (dry && dry())) {
		return;
	}
	bool const again = bits(1);  // with the stages of the frame before
	v->frame.pitch = (uint8_t) bits(kinds[kind].pitchBits);
	v->clearLast = v->frame.pitch == 0;
	for (unsigned i = 0; !again && !(dry && dry()) && i < (v->frame.pitch ? TI_STAGES : FIRST_STAGES); i++) {
		v->frame.stage[i] = (uint8_t) bits(bitsOf[i]);
	}
}

void tiVoiceSpeak(struct TiVoice* v, bool slow) {
	v->asked = v->talks = 1;
	v->frame = (struct TiFrame) { 0, 0, { 0, 0, 0, 0, 15, 15, 15, 7, 7, 7 } };
	v->clear = v->clearLast = v->quiet = v->noisy = 1;
	v->first = !slow;
}

bool tiVoiceBusy(const struct TiVoice* v) {
	return v->asked || v->sounds;
}

void tiVoicePower(struct TiVoice* v) {
	memset(v, 0, sizeof(*v));
	v->noise = 0x1FFF;
	v->first = v->jumps = v->quiet = v->noisy = 1;
}

void tiVoiceLoaded(struct TiVoice* v, enum TiKind kind) {
	v->frame.loudness &= 15, v->frame.pitch &= (uint8_t) ((1u << kinds[kind].pitchBits) - 1);
	for (unsigned i = 0; i < TI_STAGES; i++) {
		v->frame.stage[i] &= (uint8_t) ((1u << bitsOf[i]) - 1);
		v->kept[i] = v->kept[i] < -0x100000 || v->kept[i] > 0x100000 ? 0 : v->kept[i];
	}
	v->turn &= LAST_TURN, v->part = v->part > PARTS ? 0 : v->part, v->first &= 1, v->step = v->step > 2 ? v->first : v->step, v->beat &= BEATS;
}

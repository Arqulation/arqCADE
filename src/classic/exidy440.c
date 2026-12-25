/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's exidy/exidy440.cpp and exidy/exidy440_v.cpp (BSD-3-Clause). */

// Exidy's boards of 1983 to 1989, most of them for a gun: a 6809 whose program draws a picture of 16 colors itself, 40 objects of 16 x 16 dots that bring
// 16 times as many over it, and a second 6809 with four voices of recorded sound. The board interrupts the program where the gun looks, or where an
// object covers a dot of a color that counts as hit.

#include "exidy440.h"

#include "../cpu6809.h"
#include "exidycvsd.h"
#include "turns.h"

#include <stdio.h>
#include <string.h>

enum {  // times in halves of a dot, so that MAME's blank can be a hair early
	SECOND = 2 * 6489600, LINE = 2 * 416, LINES = 260, FRAME = LINE * LINES, WIDTH = 320, ROWS = 240, SAMPLES = 800,
	MAIN_CYCLE = 8, SOUND_CYCLE = 16, SAMPLE = 256, VOICE_RATE = SECOND / SAMPLE,
	MIXED = SECOND / 50,                                     // MAME mixes its sound that often, which ends a turn
	ACCESS = 5,                                              // the cycle of LDA and STA in which they get to the memory
	OBJECTS = 40, SIDE = 16, HITS = 128, LOOKS = 13, ABOVE = 6,  // the gun sees 13 lines, from the sixth above its middle on
	BANK = 0x4000, KEPT = 0x2000, ROM = 0x50000, SECRETS = 0x18,
};
#define NEVER INT64_MAX
enum { MAIN, SOUND, CPUS };

static struct {
	struct Arc6809 main, sound;
	struct ExidyCvsd cvsd;
	struct Later later;
	int64_t at[CPUS];
	int64_t mixes, look;             // when MAME mixes next, and when the gun sees its next line
	int64_t hitAt[HITS];
	uint16_t hitX[HITS];
	uint16_t lookX;
	uint8_t looks, drawn;            // how many lines the gun has seen, and how many of the picture are drawn
	uint8_t ram[0x2A00], work[0x1000];  // the objects' dots, the objects, and what the program likes
	uint8_t video[0x10000];          // two dots a byte
	uint8_t colors[2][0x200];
	uint8_t kept[KEPT];
	uint8_t soundRam[0x2000];
	uint8_t volumes[16];
	uint8_t bank, line, x;           // the line that the program draws in, and where the last hit was, as it sees that
	uint8_t blankAsks, hitAsks, asks, asksGun;
	uint8_t colorsIn, colorsOut, scroll;
	uint8_t command, isTaken, coins;
	uint8_t secret, secretAt;        // which of two lists the first bank reads as at the moment (0: neither), and how far
	uint8_t late;
	uint8_t spare[4];
} board;
static struct {
	const uint8_t *rom, *samples;
	size_t sampleSize;
	const uint32_t *in[4], *gun[2], *more, *button;
	const uint8_t (*secrets)[SECRETS];
	struct ArcPortLine lines[4];
	unsigned lineCount;
	unsigned rows;
	bool hasScroll, isClay;          // topsecex's and claypign's own ways
	struct Turns turns;
	int64_t hair;
	int64_t hitNext;
} hw;
static struct Arc6809Bus mainBus, soundBus;
static struct ArcStream voices;
static uint8_t dots[ROWS][WIDTH];

// What two games' first bank says to whoever asks at the right places, with 24 bytes each
static const uint8_t showdown[2][SECRETS] = {
	{ 0x15, 0x40, 0xC1, 0x8D, 0x4C, 0x84, 0x0E, 0xCE, 0x52, 0xD0, 0x99, 0x48, 0x80, 0x09, 0xC9, 0x45, 0xC4, 0x8E, 0x5A, 0x92, 0x18, 0xD8, 0x51, 0xC0 },
	{ 0x11, 0x51, 0xC0, 0x89, 0x4D, 0x85, 0x0C, 0xCC, 0x46, 0xD2, 0x98, 0x59, 0x91, 0x08, 0xC8, 0x41, 0xC5, 0x8C, 0x4E, 0x86, 0x1A, 0xDA, 0x50, 0xD1 },
};
static const uint8_t yukon[2][SECRETS] = {
	{ 0x31, 0x40, 0xC1, 0x95, 0x54, 0x90, 0x16, 0xD6, 0x62, 0xE0, 0xA5, 0x44, 0x80, 0x05, 0xC5, 0x51, 0xD0, 0x96, 0x66, 0xA2, 0x24, 0xE4, 0x61, 0xC0 },
	{ 0x21, 0x61, 0xC0, 0x85, 0x55, 0x91, 0x14, 0xD4, 0x52, 0xE2, 0xA4, 0x65, 0xA1, 0x04, 0xC4, 0x41, 0xD1, 0x94, 0x56, 0x92, 0x26, 0xE6, 0x60, 0xE1 },
};

// --- Time ---

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}

static int64_t now(void) {                       // while the main processor gets to something
	return paced(board.main.clock + ACCESS) * MAIN_CYCLE;
}

static unsigned lineNow(void) {
	return (unsigned) (hw.rows + now() / LINE) % LINES;
}

// --- Picture ---

static void asksSet(void) {
	board.main.firq = board.blankAsks || (board.asks && board.hitAsks);
}

static int64_t timeOf(unsigned x, unsigned y, int64_t from) {  // when the picture's dot comes next
	int64_t const at = (int64_t) (y + LINES - hw.rows) * LINE + 2 * x - hw.hair;
	return at <= from ? at + FRAME : at;
}

static void hitFirst(void) {
	hw.hitNext = NEVER;
	for (unsigned i = 0; i < HITS; i++) {
		hw.hitNext = board.hitAt[i] < hw.hitNext ? board.hitAt[i] : hw.hitNext;
	}
}

static void objectsDraw(unsigned first, unsigned last, int64_t at) {
	const uint8_t* const colors = board.colors[board.colorsOut];
	unsigned hits = 0;
	for (unsigned i = OBJECTS; i-- > 0;) {
		const uint8_t* const o = board.ram + 0x2000 + 4 * i;
		const uint8_t* from = board.ram + (size_t) (~o[3] & 0x3F) * (SIDE * SIDE / 2);
		int const left = ~(o[1] << 8 | o[2]) & 0x1FF, x = left >= 0x1FF - SIDE ? left - 0x1FF : left;
		int y = (~o[0] & 0xFF) + 1;
		if (y >= (int) last + SIDE) {
			continue;
		}
		for (unsigned row = 0; row < SIDE && y >= (int) first; row++, y--, from += SIDE / 2) {
			if (y > (int) last) {
				continue;
			}
			const uint8_t* const under = board.video + (size_t) (((unsigned) y + board.scroll) % ROWS) * 256;
			for (int k = 0; k < SIDE; k++) {
				unsigned const dot = k & 1 ? from[k >> 1] & 15u : from[k >> 1] >> 4u;
				int const place = x + k;
				if (dot && place >= 0 && place < WIDTH) {
					unsigned const pen = dot << 4 | (place & 1 ? under[place >> 1] & 15u : under[place >> 1] >> 4u);
					dots[y][place] = (uint8_t) pen;
					if (colors[2 * pen] & 0x80 && !hw.hasScroll && hits < HITS) {
						board.hitAt[hits] = timeOf((unsigned) place, (unsigned) y, at), board.hitX[hits++] = (uint16_t) place;
					}
				}
			}
		}
	}
	if (hits) {
		hitFirst();
	}
}

static void drawTo(unsigned last, int64_t at) {  // the lines up to this one, as they are now
	unsigned const first = board.drawn;
	last = last < hw.rows ? last : hw.rows - 1;
	if (first > last) {
		return;
	}
	for (unsigned y = first; y <= last; y++) {
		const uint8_t* const from = board.video + (size_t) ((y + board.scroll) % ROWS) * 256;
		for (unsigned x = 0; x < WIDTH; x += 2) {
			dots[y][x] = from[x >> 1] >> 4, dots[y][x + 1] = from[x >> 1] & 15;
		}
	}
	objectsDraw(first, last, at);
	board.drawn = (uint8_t) (last + 1);
	if (last == hw.rows - 1 && !hw.hasScroll) {
		board.lookX = (uint16_t) ((*hw.gun[0] & 0xFF) * WIDTH >> 8), board.looks = 0;
		board.look = timeOf(board.lookX, (*hw.gun[1] & 0xFF) * ROWS >> 8, at) - ABOVE * LINE;
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	uint32_t colors[256];
	for (unsigned i = 0; i < 256; i++) {
		unsigned const word = board.colors[board.colorsOut][2 * i] << 8 | board.colors[board.colorsOut][2 * i + 1];
		unsigned const r = word >> 10 & 31, g = word >> 5 & 31, b = word & 31;
		colors[i] = (uint32_t) (r << 3 | r >> 2) << 16 | (uint32_t) (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	uint32_t* to = arcPicture;
	for (unsigned y = 0; y < hw.rows; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			*to++ = colors[dots[y][x]];
		}
	}
}

static void hit(unsigned x, bool isGun) {
	if (board.asks && board.asksGun == isGun) {
		board.hitAsks = 1;
		asksSet();
	}
	board.x = (uint8_t) (((x + 1) / 2 + 3) ^ 2);
}

// --- The main processor ---

static void mapSet(void) {
	const uint8_t* const at = hw.rom + 0x10000 + (size_t) board.bank * BANK;
	bool const isSecret = hw.secrets && !board.bank, isKept = board.bank == 15;
	arc6809Map(&mainBus, 0x2A00, 0x2AFF, board.video + board.line * 256, board.video + board.line * 256);
	arc6809Map(&mainBus, 0x2C00, 0x2DFF, board.colors[board.colorsIn], board.colors[board.colorsIn]);
	arc6809Map(&mainBus, 0x4000, 0x5FFF, isSecret ? NULL : at, NULL);
	arc6809Map(&mainBus, 0x6000, 0x7FFF, isSecret ? NULL : isKept ? board.kept : at + 0x2000, isKept ? board.kept : NULL);
}

static uint8_t secretRead(unsigned at) {         // (the games look for two places, and then expect a list)
	uint8_t result = 0xFF;
	if (board.secret) {
		result = hw.secrets[board.secret - 1][board.secretAt++];
		board.secretAt = board.secretAt == SECRETS ? 0 : board.secretAt;
	}
	if (at == 0x0055) {
		board.secret = 0;
	} else if (!board.secret) {
		board.secret = at == 0x1243 ? 2 : 1, board.secretAt = 0;
	}
	return result;
}

static uint8_t switchesRead(void) {
	uint8_t in = (uint8_t) *hw.in[0];
	for (unsigned i = 0; i < hw.lineCount; i++) {
		const struct ArcPortLine* const l = &hw.lines[i];
		bool const on = !strcmp(l->name, "firq_beam_r") ? board.hitAsks : !strcmp(l->name, "firq_vblank_r") ? board.blankAsks : *hw.button & 1;
		in = (uint8_t) ((in & ~l->mask) | (on != l->low ? l->mask : 0));
	}
	return in;
}

static uint8_t readOther(uint16_t at) {
	uint8_t data = 0;
	if (at >= 0x4000 && at < 0x8000) {
		return secretRead(at & (BANK - 1));
	}
	switch (at) {
	case 0x2B00:
		data = lineNow() < 255 ? (uint8_t) lineNow() : 255;
		break;
	case 0x2B01:
		board.hitAsks = 0;
		asksSet();
		data = board.x;
		break;
	case 0x2B02: data = board.line; break;
	case 0x2B03: data = switchesRead(); break;
	case 0x2EC0: case 0x2EC1: case 0x2EC2: case 0x2EC3: data = hw.isClay ? 0x76 : 0; break;
	case 0x2EC5: data = hw.hasScroll ? (*hw.gun[1] & 1 ? 1 : 2) : 0; break;
	case 0x2EC6: data = hw.hasScroll ? (uint8_t) *hw.gun[0] : 0; break;
	case 0x2EC7: data = hw.hasScroll ? (uint8_t) *hw.more : 0; break;
	default:
		switch (at & 0xFFE0) {
		case 0x2E20:
			board.main.irq = 0;
			data = (uint8_t) *hw.in[3];
			break;
		case 0x2E60: data = (uint8_t) *hw.in[1]; break;
		case 0x2E80: data = (uint8_t) *hw.in[2]; break;
		case 0x2EA0: data = board.isTaken ? 0xF7 : 0xFF; break;
		default: break;
		}
	}
	return data;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0x2000 && at < 0x2100) {
		if (at < 0x2000 + 4 * OBJECTS) {
			drawTo(lineNow(), now());
		}
		board.ram[at] = data;
	} else if (at == 0x2B01) {
		board.blankAsks = 0;
		asksSet();
	} else if (at == 0x2B02) {
		board.line = data;
		mapSet();
	} else if (at == 0x2B03) {
		board.bank = data >> 4;
		board.asks = data >> 3 & 1, board.asksGun = data >> 2 & 1, board.colorsIn = data >> 1 & 1, board.colorsOut = data & 1;
		mapSet();
		asksSet();
	} else if (at >= 0x2E00 && at < 0x2E20) {
		laterAdd(&board.later, now(), 0, data);
		arc6809Stop();
	} else if (at >= 0x2E20 && at < 0x2E40) {
		board.main.irq = 0;
	} else if (at == 0x2EC1 && hw.hasScroll) {
		board.scroll = data;
	}
}

// --- The sound's processor ---

static void voicesTo(int64_t at) {
	exidyCvsdTo(&board.cvsd, hw.samples, hw.sampleSize, at / SAMPLE, &voices);
}

static uint8_t soundRead(uint16_t at) {
	switch (at >> 10) {
	case 0x20:
		voicesTo((board.sound.clock + ACCESS) * SOUND_CYCLE);
		return exidyCvsdRead(&board.cvsd, at & 31);
	case 0x21: return board.volumes[at & 15];
	case 0x22:
		board.sound.firq = 0, board.isTaken = 1;
		return board.command;
	default: return 0;
	}
}

static void soundWrite(uint16_t at, uint8_t data) {
	switch (at >> 10) {
	case 0x20:
		voicesTo((board.sound.clock + ACCESS) * SOUND_CYCLE);
		exidyCvsdWrite(&board.cvsd, at & 31, data);
		break;
	case 0x21:
		voicesTo((board.sound.clock + ACCESS) * SOUND_CYCLE);
		board.volumes[at & 15] = (uint8_t) ~data;
		if (!(at & 8)) {
			board.cvsd.voices[at >> 1 & 3].volumes[at & 1] = (uint8_t) ~data;
		}
		break;
	case 0x25: board.cvsd.voices[at & 3].bank = data; break;
	case 0x26: board.sound.irq = 0; break;
	default: break;
	}
}

// --- Turns ---

static int64_t next(void) {
	int64_t const times[] = { laterNext(&board.later), board.look, hw.hitNext, board.mixes };
	int64_t first = times[0];
	for (unsigned i = 1; i < sizeof(times) / sizeof(times[0]); i++) {
		first = times[i] < first ? times[i] : first;
	}
	return first;
}

static void happen(int64_t until) {
	for (int64_t at = next(); at <= until; at = next()) {
		struct LaterOne one;
		if (laterTake(&board.later, at, &one)) {
			board.command = one.data, board.isTaken = 0;
			board.sound.firq = 1;
		} else if (board.look <= at) {
			hit(board.lookX, true);
			board.look = ++board.looks < LOOKS ? board.look + LINE : NEVER;
		} else if (hw.hitNext <= at) {
			for (unsigned i = 0; i < HITS; i++) {
				if (board.hitAt[i] == hw.hitNext) {
					board.hitAt[i] = NEVER;
					hit(board.hitX[i], false);
				}
			}
			hitFirst();
		} else {
			board.mixes += MIXED;
		}
	}
}

static void runMain(int64_t until) {
	arc6809Run(&board.main, &mainBus, (until * arcCpuPercent + 99) / 100);
	board.at[MAIN] = paced(board.main.clock);
}

static void runSound(int64_t until) {
	arc6809Run(&board.sound, &soundBus, until);
	board.at[SOUND] = board.sound.clock;
}

// --- The board ---

static void loadedState(void) {
	arc6809Loaded(&board.main);
	arc6809Loaded(&board.sound);
	laterLoaded(&board.later);
	exidyCvsdLoaded(&board.cvsd);
	arcStreamLoaded(&voices);
	board.bank &= 15, board.colorsIn &= 1, board.colorsOut &= 1, board.asks &= 1, board.asksGun &= 1, board.blankAsks &= 1, board.hitAsks &= 1;
	board.secret = hw.secrets && board.secret < 3 ? board.secret : 0, board.secretAt %= SECRETS;
	board.drawn = 0, board.looks = board.looks > LOOKS ? LOOKS : board.looks;
	board.mixes = board.mixes < 0 || board.mixes > MIXED ? MIXED : board.mixes;
	board.look = board.look < 0 ? NEVER : board.look;
	for (unsigned i = 0; i < HITS; i++) {
		board.hitAt[i] = board.hitAt[i] < 0 ? NEVER : board.hitAt[i];
	}
	hitFirst();
	mapSet();
}

static void unload(void) {
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const rom = arcMemory("maincpu"), *const sound = arcMemory("440audio:audiocpu"), *const samples = arcMemory("440audio:samples");
	memset(&hw, 0, sizeof(hw));
	if (rom->size < ROM || sound->size < 0x2000 || !samples->size) {
		snprintf(problem, size, "Something of this set is missing.");
		return false;
	}
	const char* const init = arcGame.set->init;
	hw.rom = rom->data, hw.samples = samples->data, hw.sampleSize = samples->size;
	hw.hasScroll = !strcmp(arcGame.set->machine, "topsecex"), hw.isClay = !strcmp(init, "claypign");
	hw.secrets = !strcmp(init, "showdown") ? showdown : !strcmp(init, "yukon") ? yukon : NULL;
	hw.rows = hw.hasScroll ? 236 : ROWS;
	static const char* const tags[4] = { "IN0", "IN1", "IN2", "IN3" };
	for (unsigned i = 0; i < 4; i++) {
		hw.in[i] = arcPort(tags[i]);
	}
	hw.gun[0] = arcPort("AN0"), hw.gun[1] = arcPort("AN1"), hw.more = arcPort("IN4"), hw.button = arcPort("HITNMISS_BUTTON1");
	hw.lineCount = arcPortLines("IN0", hw.lines, 4);

	memset(&mainBus, 0, sizeof(mainBus));
	mainBus.readOther = readOther, mainBus.writeOther = writeOther;
	arc6809Map(&mainBus, 0x0000, 0x1FFF, board.ram, board.ram);
	arc6809Map(&mainBus, 0x2000, 0x20FF, board.ram + 0x2000, NULL);
	arc6809Map(&mainBus, 0x2100, 0x29FF, board.ram + 0x2100, board.ram + 0x2100);
	arc6809Map(&mainBus, 0x3000, 0x3FFF, board.work, board.work);
	arc6809Map(&mainBus, 0x8000, 0xFFFF, hw.rom + 0x8000, NULL);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite;
	arc6809Map(&soundBus, 0xA000, 0xBFFF, board.soundRam, board.soundRam);
	arc6809Map(&soundBus, 0xE000, 0xFFFF, sound->data, NULL);

	arcOutput.width = WIDTH, arcOutput.height = (int) hw.rows;
	arcOutput.frameRate = (double) SECOND / FRAME, arcOutput.soundRate = SAMPLES * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.work, sizeof(board.work), 0x3000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x0000 };
	arcKept = (struct ArcKept) { board.kept, KEPT };
	arcStatePart(&board, sizeof(board), loadedState);
	arcStreamPart(&voices);
	return true;
}

static void power(void) {
	uint8_t kept[KEPT];
	memcpy(kept, board.kept, KEPT);
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, kept, KEPT);
	uint64_t const second = 1000000000000000000u;
	hw.hair = arcMameLike && second % (SECOND / 2) > second % (SECOND / MAIN_CYCLE);
	for (unsigned i = 0; i < HITS; i++) {
		board.hitAt[i] = NEVER;
	}
	board.look = NEVER, board.mixes = MIXED, board.isTaken = 1, board.coins = 3;
	hitFirst();
	mapSet();
	exidyCvsdPower(&board.cvsd);
	arc6809Power(&board.main, &mainBus);
	arc6809Power(&board.sound, &soundBus);
	arcStreamSet(&voices, VOICE_RATE, arcOutput.soundRate, 1.0);
	board.late = arcMameLike;                         // (MAME's screens start at a blank that nobody is told of)
}

static void frame(void) {
	if (!board.late) {
		uint8_t const coins = *hw.in[3] & 3;
		board.main.irq |= (board.coins & ~coins) != 0;  // a coin starts to fall
		board.coins = coins;
		board.blankAsks = 1, board.sound.irq = 1;
		asksSet();
	}
	hw.turns = (struct Turns) { .cpus = { { runMain, &board.at[MAIN], MAIN_CYCLE, NULL, 0 }, { runSound, &board.at[SOUND], SOUND_CYCLE, NULL, 0 } },
		.count = CPUS, .longest = SECOND / 60, .next = next, .happen = happen };
	board.at[MAIN] = paced(board.main.clock);
	int64_t const from = board.late ? 0 : -hw.hair;
	board.late = 0;
	turnsRun(&hw.turns, from, FRAME - hw.hair);
	drawTo(hw.rows - 1, FRAME - hw.hair);
	show();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	voicesTo(FRAME);
	arcStreamMix(&voices, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);

	board.main.clock -= (int64_t) (FRAME / MAIN_CYCLE) * arcCpuPercent / 100;
	board.sound.clock -= FRAME / SOUND_CYCLE;
	board.at[SOUND] = board.sound.clock;
	laterFrame(&board.later, FRAME);
	exidyCvsdFrame(&board.cvsd, FRAME / SAMPLE);
	board.mixes -= FRAME;
	board.look -= board.look == NEVER ? 0 : FRAME;
	for (unsigned i = 0; i < HITS; i++) {
		board.hitAt[i] -= board.hitAt[i] == NEVER ? 0 : FRAME;
	}
	hitFirst();
	board.drawn = 0;
}

static void mode(void) {
}

const struct ArcBoard exidy440Board = { "Exidy's board of 1983 with two 6809s", load, unload, power, frame, mode };

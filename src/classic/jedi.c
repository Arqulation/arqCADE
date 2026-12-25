/* Copyright (c) Dan Boris, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/jedi.cpp (BSD-3-Clause). */

// Atari's board of 1984 with two 6502s: a background of dots twice as wide, which two PROMs smooth with the dots beside and above them, letters
// before it, 48 sprites, and 1,024 colors with a brightness of their own. The second processor has four POKEYs, two of them for one side each, and
// a TMS5220. Two X2212s keep the scores.

#include "jedi.h"
#include "turns.h"
#include "x2212.h"
#include "../adc0808.h"
#include "../cpu6502.h"
#include "../pokey.h"
#include "../tms5220.h"

#include <stdio.h>
#include <string.h>

enum { MAIN, AUDIO, CPUS };
enum { WIDTH = 296, HEIGHT = 240, LINES = 262, SAMPLES = 800, VOICES = 4, SPRITES = 48, WATCHDOG = 180, ROWS = 0x1F0 };
enum { VOICE_HERTZ = 1512000, SPEECH_HERTZ = 672000 };
// Time is in 1/495,180,000,000 of a second. A frame begins with the blank, which lasts the lines that aren't seen.
#define SECOND 495180000000
#define FRAME (SECOND / 60)
#define LINE (FRAME / LINES)
#define BLANK (LINE * (LINES - HEIGHT))
#define VOICE_CLOCK (SECOND / VOICE_HERTZ)
#define SPEECH_CLOCK (SECOND / SPEECH_HERTZ)
#define CONVERSION (ADC0808_CLOCKS * SPEECH_CLOCK)
#define NEVER INT64_MAX
static int64_t const unit[CPUS] = { SECOND / 2500000, SECOND / 1512000 };
enum { ASKINGS = 8, FIRST_ASKING = 16, ASKING_LINES = 32, WRAPPED = 6 };  // the interrupts' line changes at lines 256, 32, 64 ... 224
enum { LATER_COMMAND, LATER_ANSWER, LATER_RUNS };                         // what one processor does to the other
enum { LETTERS_BANK = 4, AUDIO_RUNS = 6, PICTURE_OFF = 7 };               // the latch's outputs

static struct {
	struct Arc6502 cpu[CPUS];
	int64_t at[CPUS], early[CPUS];           // the processors' clocks at their usual pace, and the part of a cycle that the frame before left
	struct Later later;
	struct X2212 kept;                       // both of them: one has the low halves
	struct Adc0808 converter;
	struct Pokey pokey[VOICES];
	struct PokeySound pokeySound[VOICES];
	struct Tms5220 speech;
	int64_t speechEarly;
	uint8_t ram[CPUS][0x800];
	uint8_t back[0x800], front[0xC00];       // front: the letters, then what the sprites are, their other bits, places down and across
	uint8_t palette[0x800];                  // the low bytes, then the high ones
	uint8_t latch[8];
	uint8_t bank, smooth, dog, late;
	uint8_t command, answer, commandWaits, answerWaits;
	uint8_t askings, speaks;                 // how often the interrupts' line has changed in this frame; the speech is heard
	uint16_t down, across;                   // the background's scroll
	uint8_t spare[2];
} board;

static struct {
	const uint8_t *rom, *letters, *back, *sprites, *proms;
	const uint32_t *in[2], *stick[2];
	struct PokeyWiring pokey;
	struct Turns turns;
} hw;
static struct Arc6502Bus bus[CPUS];
static struct ArcStream voices[VOICES], words;
static const struct Tms5220Wiring speechWiring = { .kind = TI_5220 };
static int running = -1;                     // the processor that does

// --- Time ---

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}
static int64_t unitsNow(void) {              // of the access under way
	if (running < 0) {
		return 0;
	}
	int64_t const cycle = paced(board.cpu[running].clock - 1);
	return (cycle > 0 ? cycle : 0) * unit[running] - board.early[running];
}

static void voicesTo(int64_t units) {        // (their clock is the second processor's)
	int64_t const cycles = (units + board.early[AUDIO]) / VOICE_CLOCK;
	for (unsigned n = 0; n < VOICES; n++) {
		pokeyTo(&board.pokey[n], &board.pokeySound[n], &hw.pokey, cycles > 0 ? cycles : 0, &voices[n]);
	}
}
static void speechTo(int64_t units) {
	uint32_t const from = words.count;
	tms5220To(&board.speech, &speechWiring, (units + board.speechEarly) / SPEECH_CLOCK, &words);
	for (uint32_t i = from; i < words.count && !board.speaks; i++) {
		words.left[i] = words.right[i] = 0;
	}
}

static void tell(unsigned what, uint8_t data) {
	laterAdd(&board.later, unitsNow(), what, data);
	arc6502Stop();
}

// --- The first processor's memory ---

static uint8_t mainRead(uint16_t at) {
	switch (at >> 10) {
	case 0x0800 >> 10: return board.kept.ram[at & 0xFF];
	case 0x0C00 >> 10:
		if (!(at & 1)) {
			return (uint8_t) *hw.in[0];
		}
		return (uint8_t) ((*hw.in[1] & 0x1F) | board.answerWaits << 5 | board.commandWaits << 6 | (unitsNow() < BLANK) << 7);
	case 0x1400 >> 10:
		board.answerWaits = 0;
		return board.answer;
	case 0x1800 >> 10: return adc0808Read(&board.converter);
	default: return 0;
	}
}

static void bankSet(void) {
	arc6502Map(&bus[MAIN], 0x4000, 0x7FFF, hw.rom + 0x10000 + board.bank * 0x4000, NULL);
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at >= 0x0800 && at < 0x0C00) {
		board.kept.ram[at & 0xFF] = data;
		return;
	} else if (at < 0x1C00 || at >= 0x4000) {
		return;
	}
	switch (at >> 7) {
	case 0x1C00 >> 7: x2212Recall(&board.kept, at & 1); break;
	case 0x1C80 >> 7: adc0808Start(&board.converter, at & 7, unitsNow(), CONVERSION); arc6502Stop(); break;
	case 0x1D00 >> 7: x2212Store(&board.kept, true), x2212Store(&board.kept, false); break;
	case 0x1D80 >> 7: board.dog = WATCHDOG; break;
	case 0x1E00 >> 7: board.cpu[MAIN].cpu.irq = 0; break;
	case 0x1E80 >> 7:
		if ((at & 7) == AUDIO_RUNS && board.latch[AUDIO_RUNS] != data >> 7) {
			tell(LATER_RUNS, data >> 7);
		}
		board.latch[at & 7] = data >> 7;
		break;
	case 0x1F00 >> 7: tell(LATER_COMMAND, data); break;
	case 0x1F80 >> 7:
		board.bank = data & 4 ? 2 : data & 2 ? 1 : data & 1 ? 0 : board.bank;
		bankSet();
		break;
	default:
		if (at >= 0x3E00) {
			board.smooth = data & 3;
		} else if (at >= 0x3D00) {
			board.across = (uint16_t) ((at & 1) << 8 | data);
		} else if (at >= 0x3C00) {
			board.down = (uint16_t) ((at & 1) << 8 | data);
		}
		break;
	}
}

// --- The second one's ---

static uint8_t audioRead(uint16_t at) {
	if (at >= 0x0800 && at < 0x1000) {
		voicesTo(unitsNow());
		return pokeyBoardRead(&board.pokey[at >> 4 & 3], &hw.pokey, at & 15);
	}
	switch (at >> 10) {
	case 0x1800 >> 10:
		board.commandWaits = 0;
		return board.command;
	case 0x1C00 >> 10:
		if (at & 1) {
			return (uint8_t) (board.commandWaits << 7 | board.answerWaits << 6);
		}
		speechTo(unitsNow());
		return tms5220Ready(&board.speech) ? 0 : 0x80;
	default: return 0;
	}
}

static void audioWrite(uint16_t at, uint8_t data) {
	if (at >= 0x0800 && at < 0x1000) {
		voicesTo(unitsNow());
		pokeyBoardWrite(&board.pokey[at >> 4 & 3], &hw.pokey, at & 15, data);
		return;
	}
	switch (at >> 8) {
	case 0x10: board.cpu[AUDIO].cpu.irq = 0; break;
	case 0x11: speechTo(unitsNow()), tms5220Write(&board.speech, &speechWiring, data); break;
	case 0x12: case 0x13: speechTo(unitsNow()), tms5220Strobes(&board.speech, (uint8_t) (TMS5220_RS | (at & 0x100 ? TMS5220_WS : 0))); break;
	case 0x14: tell(LATER_ANSWER, data); break;
	case 0x15: speechTo(unitsNow()), board.speaks = data & 1; break;
	default: break;
	}
}

// --- Picture ---

static unsigned backDot(uint8_t low, uint8_t high, unsigned x) {  // of a tile's eight, each four planes deep in two bytes of two
	unsigned const n = 3 - (x >> 1 & 3);
	return (low >> (4 + n) & 1u) << 3 | (low >> n & 1u) << 2 | (high >> (4 + n) & 1u) << 1 | (high >> n & 1u);
}

static uint16_t dots[HEIGHT][WIDTH];

static void mapsDraw(void) {
	const uint8_t *const beside = hw.proms + board.smooth * 0x100, *const over = beside + 0x800;
	uint8_t above[WIDTH] = { 0 };
	for (unsigned y = 0; y < HEIGHT; y++) {
		unsigned const down = y + board.down;
		uint8_t before = 0;
		for (unsigned x = 0; x < WIDTH; x += 2) {
			unsigned const letter = (unsigned) board.latch[LETTERS_BANK] << 8 | board.front[(y & 0xF8) << 3 | x >> 3];
			uint8_t const two = (uint8_t) (hw.letters[letter << 4 | (y & 7) << 1 | (x >> 2 & 1)] << (x & 2) * 2);
			unsigned across = x + board.across;
			unsigned const place = (down & ROWS) << 1 | (across & ROWS) >> 4;
			uint8_t const more = board.back[0x400 | place];
			unsigned const tile = board.back[place] | (more & 1u) << 8 | (more & 8u) << 6 | (more & 2u) << 9;
			across ^= more & 4 ? 15 : 0;
			const uint8_t* const from = hw.back + (tile << 4 | (down & 14) | (across >> 3 & 1));
			uint8_t const own = (uint8_t) backDot(from[0], from[0x8000], across), first = beside[before << 4 | own];
			dots[y][x] = (uint16_t) ((two & 0xC0) << 2 | over[above[x] << 4 | first]);
			dots[y][x + 1] = (uint16_t) ((two & 0x30) << 4 | over[above[x + 1] << 4 | own]);
			above[x] = first, above[x + 1] = own, before = own;
		}
	}
}

static void spritesDraw(void) {
	const uint8_t* const list = board.front + 0x7C0;
	for (unsigned n = 0; n < SPRITES; n++) {
		uint8_t const how = list[n + 0x40];
		bool const isTall = how & 8;
		unsigned const height = isTall ? 32 : 16;
		unsigned const code = (list[n] | (how & 4u) << 8 | (how & 0x40u) << 3 | (how & 2u) << 7) & (isTall ? ~1u : ~0u);
		uint8_t const top = (uint8_t) (241 - list[n + 0x80] - (isTall ? 16 : 0));
		unsigned const left = list[n + 0x100] + ((how & 1u) << 8) - 2;
		for (unsigned row = 0; row < height; row++) {
			uint8_t const y = (uint8_t) (top + (how & 0x20 ? height - 1 - row : row));
			const uint8_t* const from = hw.sprites + (code << 5) + row * 2;
			for (unsigned i = 0; i < 8 && y < HEIGHT; i++) {
				unsigned const color = backDot(from[i >> 2], from[(i >> 2) + 0x10000], i << 1), x = (left + (how & 0x10 ? 7 - i : i)) & 0x1FF;
				if (color && x < WIDTH) {
					dots[y][x] = (uint16_t) ((dots[y][x] & 0x30F) | color << 4);
				}
			}
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	if (board.latch[PICTURE_OFF]) {
		memset(arcPicture, 0, WIDTH * HEIGHT * sizeof(arcPicture[0]));
		return;
	}
	mapsDraw();
	spritesDraw();
	uint32_t colors[0x400];
	for (unsigned i = 0; i < 0x400; i++) {
		unsigned const c = (unsigned) board.palette[0x400 | i] << 8 | board.palette[i], bright = 5 * (c >> 9 & 7);
		colors[i] = (c >> 6 & 7) * bright << 16 | (c >> 3 & 7) * bright << 8 | (c & 7) * bright;
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = colors[dots[y][x]];
		}
	}
}

// --- The board ---

static void run(int which, int64_t until) {
	int const last = running;
	running = which;
	arc6502Run(&board.cpu[which], &bus[which], (until * arcCpuPercent + 99) / 100);
	board.at[which] = paced(board.cpu[which].clock);
	running = last;
}
static void runMain(int64_t until) {
	run(MAIN, until);
}
static void runAudio(int64_t until) {
	run(AUDIO, until);
}

static int64_t askingTime(void) {
	return board.askings < ASKINGS ? (FIRST_ASKING + board.askings * ASKING_LINES + (board.askings ? WRAPPED : 0)) * LINE : NEVER;
}
static int64_t next(void) {
	int64_t first = laterNext(&board.later);
	int64_t const asking = askingTime();
	first = asking < first ? asking : first;
	return board.converter.busy && board.converter.done < first ? board.converter.done : first;
}
static void happen(int64_t now) {
	struct LaterOne one;
	for (int64_t at = next(); at <= now; at = next()) {
		if (laterTake(&board.later, at, &one)) {
			if (one.what == LATER_COMMAND) {
				board.command = one.data, board.commandWaits = 1;
			} else if (one.what == LATER_ANSWER) {
				board.answer = one.data, board.answerWaits = 1;
			} else {
				if (one.data && board.cpu[AUDIO].held) {
					arc6502Reset(&board.cpu[AUDIO], &bus[AUDIO]);
				}
				board.cpu[AUDIO].held = !one.data;
				if (!one.data) {
					speechTo(at);
					board.speaks = 0;
				}
			}
		} else if (askingTime() <= at) {
			for (unsigned n = 0; n < CPUS; n++) {
				board.cpu[n].cpu.irq = !(board.askings & 1);
				arc6502Seen(&board.cpu[n]);
			}
			pokeySlice((at + board.early[AUDIO]) / VOICE_CLOCK);
			board.askings++;
		} else {
			unsigned const which = board.converter.input;
			adc0808Done(&board.converter, which == 0 ? (uint8_t) *hw.stick[1] : which == 2 ? (uint8_t) *hw.stick[0] : 0);
		}
	}
}

static void reset(void) {
	for (unsigned n = 0; n < CPUS; n++) {
		arc6502Reset(&board.cpu[n], &bus[n]);
		board.cpu[n].cpu.irq = 0;
	}
	board.cpu[AUDIO].held = 1;
	memset(board.latch, 0, sizeof(board.latch));
	x2212Recall(&board.kept, true);
	board.commandWaits = board.answerWaits = 0, board.speaks = 0;
	board.dog = 0;                           // (it only runs once it is kicked)
}

static void stateLoaded(void) {
	for (unsigned n = 0; n < CPUS; n++) {
		arc6502Loaded(&board.cpu[n]);
		board.cpu[n].event = NEVER;
		board.early[n] = board.early[n] < 0 || board.early[n] >= unit[n] ? 0 : board.early[n];
		board.at[n] = paced(board.cpu[n].clock);
	}
	for (unsigned n = 0; n < VOICES; n++) {
		pokeyBoardLoaded(&board.pokey[n], &board.pokeySound[n]);
	}
	laterLoaded(&board.later);
	tms5220Loaded(&board.speech, &speechWiring);
	board.speechEarly = board.speechEarly < 0 || board.speechEarly >= SPEECH_CLOCK ? 0 : board.speechEarly;
	board.converter.busy &= 1, board.converter.input &= 7;
	board.bank %= 3, board.smooth &= 3, board.late &= 1, board.speaks &= 1, board.commandWaits &= 1, board.answerWaits &= 1, board.askings = 0;
	board.down &= 0x1FF, board.across &= 0x1FF;
	for (unsigned i = 0; i < 8; i++) {
		board.latch[i] &= 1;
	}
	bankSet();
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	static const struct { const char* name; uint32_t size; } parts[6] = { { "maincpu", 0x1C000 }, { "audiocpu", 0x10000 }, { "tx_gfx", 0x2000 }, { "bg_gfx", 0x10000 },
		{ "spr_gfx", 0x20000 }, { "proms", 0x1000 } };
	const uint8_t* data[6];
	for (unsigned i = 0; i < 6; i++) {
		const struct ArcMemory* const m = arcMemory(parts[i].name);
		if (!m || m->size < parts[i].size) {
			snprintf(problem, size, "this set isn't one that the board knows");
			return false;
		}
		data[i] = m->data;
	}
	hw.rom = data[0], hw.letters = data[2], hw.back = data[3], hw.sprites = data[4], hw.proms = data[5];
	hw.in[0] = arcPort("0c00"), hw.in[1] = arcPort("0c01"), hw.stick[0] = arcPort("STICKX"), hw.stick[1] = arcPort("STICKY");
	pokeyWire(&hw.pokey, POKEY_AMPLIFIED, 1e3, 0, 5.0, VOICE_HERTZ);
	hw.pokey.coupled = true;

	memset(bus, 0, sizeof(bus));
	bus[MAIN].kind = bus[AUDIO].kind = ARC_6502;
	bus[MAIN].readOther = mainRead, bus[MAIN].writeOther = mainWrite;
	arc6502Map(&bus[MAIN], 0x0000, 0x07FF, board.ram[MAIN], board.ram[MAIN]);
	arc6502Map(&bus[MAIN], 0x2000, 0x27FF, board.back, board.back);
	arc6502Map(&bus[MAIN], 0x2800, 0x2FFF, board.palette, board.palette);
	arc6502Map(&bus[MAIN], 0x3000, 0x3BFF, board.front, board.front);
	arc6502Map(&bus[MAIN], 0x8000, 0xFFFF, hw.rom + 0x8000, NULL);
	bus[AUDIO].readOther = audioRead, bus[AUDIO].writeOther = audioWrite;
	arc6502Map(&bus[AUDIO], 0x0000, 0x07FF, board.ram[AUDIO], board.ram[AUDIO]);
	arc6502Map(&bus[AUDIO], 0x8000, 0xFFFF, data[1] + 0x8000, NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = 60.0, arcOutput.soundRate = 60.0 * SAMPLES;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram[MAIN], sizeof(board.ram[MAIN]), 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.back, sizeof(board.back), 0x2000 };
	arcWatched[2] = (struct ArcWork) { board.palette, sizeof(board.palette), 0x2800 };
	arcWatched[3] = (struct ArcWork) { board.front, sizeof(board.front), 0x3000 };
	arcWatched[4] = (struct ArcWork) { board.ram[AUDIO], sizeof(board.ram[AUDIO]), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned n = 0; n < VOICES; n++) {
		arcStreamPart(&voices[n]);
	}
	arcStreamPart(&words);
	x2212Blank(&board.kept);
	const struct ArcMemory *const low = arcMemory("novram12b"), *const high = arcMemory("novram12c");
	for (unsigned i = 0; i < X2212_SIZE && low && high && low->size >= X2212_SIZE && high->size >= X2212_SIZE; i++) {
		board.kept.kept[i] = (uint8_t) ((low->data[i] & 15) | high->data[i] << 4);
	}
	arcKept.data = board.kept.kept, arcKept.size = X2212_SIZE;
	return true;
}

static void power(void) {
	uint8_t kept[X2212_SIZE];
	memcpy(kept, board.kept.kept, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memcpy(board.kept.kept, kept, sizeof(kept));
	x2212Power(&board.kept);
	bankSet();
	for (unsigned n = 0; n < CPUS; n++) {
		arc6502Power(&board.cpu[n], &bus[n]);
		board.cpu[n].event = NEVER;
	}
	for (unsigned n = 0; n < VOICES; n++) {
		pokeyPower(&board.pokey[n], &board.pokeySound[n]);
		arcStreamSet(&voices[n], (double) VOICE_HERTZ / POKEY_SAMPLE, arcOutput.soundRate, 0.3 * 32768.0 / POKEY_FULL);
	}
	tms5220Power(&board.speech);
	arcStreamSet(&words, (double) SPEECH_HERTZ / TMS5220_CLOCKS, arcOutput.soundRate, 1.0);
	reset();
	board.late = arcMameLike;
}

static void frame(void) {
	if (!board.late && board.dog && !--board.dog) {
		reset();
	}
	board.askings = board.late;              // (when it is switched on, the first change is at line 32)
	hw.turns = (struct Turns) { .cpus = { { runMain, &board.at[MAIN], (int32_t) unit[MAIN], NULL, (int32_t) board.early[MAIN] },
		{ runAudio, &board.at[AUDIO], (int32_t) unit[AUDIO], &board.cpu[AUDIO].held, (int32_t) board.early[AUDIO] } },
		.count = CPUS, .longest = SECOND / 240, .next = next, .happen = happen };
	turnsRun(&hw.turns, 0, FRAME);
	show();

	static int32_t sums[2 * SAMPLES], both[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	voicesTo(FRAME);
	speechTo(FRAME);
	for (unsigned n = 0; n < VOICES; n++) {      // the last two are each on one side
		memset(both, 0, sizeof(both));
		arcStreamMix(&voices[n], both, SAMPLES);
		for (unsigned i = 0; i < 2 * SAMPLES; i++) {
			sums[i] += n < 2 || (i & 1) == n - 2 ? both[i] : 0;
		}
		pokeyBoardFrame(&board.pokeySound[n], (FRAME + board.early[AUDIO]) / VOICE_CLOCK);
	}
	arcStreamMix(&words, sums, SAMPLES);
	tms5220Frame(&board.speech, (FRAME + board.speechEarly) / SPEECH_CLOCK);
	board.speechEarly = (FRAME + board.speechEarly) % SPEECH_CLOCK;
	arcSoundFinish(sums, SAMPLES);

	for (unsigned n = 0; n < CPUS; n++) {
		arc6502Frame(&board.cpu[n], (FRAME + board.early[n]) / unit[n] * arcCpuPercent / 100);
		board.at[n] = paced(board.cpu[n].clock);
		board.early[n] = (FRAME + board.early[n]) % unit[n];
	}
	laterFrame(&board.later, FRAME);
	board.converter.done -= board.converter.busy ? FRAME : 0;
	board.askings = 0, board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard jediBoard = { "Atari's board of 1984 with two 6502s", load, unload, power, frame, mode };

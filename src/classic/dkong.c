/* Copyright (c) Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nintendo/dkong.cpp, dkong_a.cpp and dkong_v.cpp (BSD-3-Clause). */

// Nintendo's boards of 1980 to 1983 with a Z80 whose sprites a DMA chip copies, and those that other makers built on them: with a 2650 and a
// protection in place of the Z80, with a program that a counter decodes in four ways, or with a small board that keeps the best scores.
// The sound comes from an 8035 that feeds a converter and starts circuits of their own, on the last one from two 2A03s.

#include "blank.h"
#include "dkong.h"
#include "dkongcircuits.h"
#include "dkongvideo.h"
#include "fields.h"
#include "../cpu2650.h"
#include "../cpu8048.h"
#include "../eeprom.h"
#include "../i8257.h"
#include "../rp2a03.h"
#include "../sn.h"
#include "../tms5110.h"
#include "../z80dma.h"
#include "opm.h"

#include <stdio.h>
#include <string.h>

#define OPM_NAME(x) dkongOpm##x
#include "opm.inc"

enum {
	TICKS = 6144000, LINE = 384, FRAME = LINE * DKONG_LINES, BLANK = LINE * DKONG_BLANK,  // ticks: dots. The picture's blank comes first
	MAIN_HERTZ = TICKS / 2, SMALL_HERTZ = TICKS / 4, LAST_HERTZ = 4000000, SOUND_HERTZ = 400000, SPEECH_HERTZ = 640000, RICOH_HERTZ = 21477272, RICOH_PART = 12,
	SOUNDS = 794, SN_STEPS = 4, DOG_FRAMES = 182, RAM = 0xC00, MORE = 0x400, NEAR = 0x800, WRITE_EARLY = 3,
	HALF = 0x8000, BANK = 0x4000, BUCKETS = 0x200, OPM_MOST = 1024,
};
enum Main { Z80_DKONG, Z80_JUNIOR, Z80_THIRD, Z80_JAMMIN, SMALL_2650 };
enum Sound { SOUND_RADAR, SOUND_SPEECH, SOUND_DKONG, SOUND_JUNIOR, SOUND_RICOH, SOUND_SN, SOUND_OPM };
enum Extra { NOTHING, SCORES = 1, SCORES_SWAP = 2, FOUR_PROGRAMS = 4, SENSE_LOW = 8, NO_DOG = 16 };
enum Guard { GUARD_COUNTS, GUARD_COUNTS_FLAG, GUARD_TOGGLE };  // what the 2650's ports answer

static const struct Machine {
	const char* name;
	uint8_t main, sound, colors, sprites, back, extra;
} machines[] = {
	{ "radarscp", Z80_DKONG, SOUND_RADAR, DKONG_RADAR, DKONG_16_A_LINE, DKONG_GRID, NO_DOG },
	{ "radarscp1", Z80_DKONG, SOUND_SPEECH, DKONG_RADAR_FIRST, DKONG_16_A_LINE, DKONG_GRID_FIRST, NO_DOG },
	{ "dkong2b", Z80_DKONG, SOUND_DKONG, DKONG_TWO_PROMS, DKONG_16_A_LINE, DKONG_NO_BACK, NOTHING },
	{ "dk_braze", Z80_DKONG, SOUND_DKONG, DKONG_TWO_PROMS, DKONG_16_A_LINE, DKONG_NO_BACK, SCORES },
	{ "dkongjr", Z80_JUNIOR, SOUND_JUNIOR, DKONG_TWO_PROMS, DKONG_16_A_LINE, DKONG_NO_BACK, NOTHING },
	{ "dkj_braze", Z80_JUNIOR, SOUND_JUNIOR, DKONG_TWO_PROMS, DKONG_16_A_LINE, DKONG_NO_BACK, SCORES },
	{ "ddk_braze", Z80_JUNIOR, SOUND_JUNIOR, DKONG_TWO_PROMS, DKONG_16_A_LINE, DKONG_NO_BACK, SCORES | SCORES_SWAP },
	{ "pestplce", Z80_JUNIOR, SOUND_JUNIOR, DKONG_TWO_PROMS, DKONG_ALL, DKONG_NO_BACK, NOTHING },
	{ "dkong3b", Z80_JUNIOR, SOUND_JUNIOR, DKONG_THREE_PROMS, DKONG_16_A_LINE, DKONG_NO_BACK, NOTHING },
	{ "dkong3", Z80_THIRD, SOUND_RICOH, DKONG_THREE_PROMS, DKONG_16_A_LINE, DKONG_NO_BACK, NO_DOG },
	{ "dk3_braze", Z80_THIRD, SOUND_RICOH, DKONG_THREE_PROMS, DKONG_16_A_LINE, DKONG_NO_BACK, SCORES | NO_DOG },
	{ "s2650", SMALL_2650, SOUND_DKONG, DKONG_TWO_PROMS, DKONG_16_A_LINE, DKONG_NO_BACK, NOTHING },
	{ "herbiedk", SMALL_2650, SOUND_DKONG, DKONG_TWO_PROMS, DKONG_16_A_LINE, DKONG_NO_BACK, SENSE_LOW },
	{ "spclforc", SMALL_2650, SOUND_SN, DKONG_TWO_PROMS, DKONG_16_WITH_BANKS, DKONG_NO_BACK, SENSE_LOW },
	{ "strtheat", Z80_DKONG, SOUND_DKONG, DKONG_TWO_PROMS, DKONG_16_A_LINE, DKONG_NO_BACK, FOUR_PROGRAMS },
	{ "drakton", Z80_DKONG, SOUND_DKONG, DKONG_TWO_PROMS, DKONG_16_A_LINE, DKONG_NO_BACK, FOUR_PROGRAMS },
	{ "drktnjr", Z80_JUNIOR, SOUND_JUNIOR, DKONG_TWO_PROMS, DKONG_16_A_LINE, DKONG_NO_BACK, FOUR_PROGRAMS },
	{ "jammin", Z80_JAMMIN, SOUND_OPM, DKONG_TWO_PROMS, DKONG_16_A_LINE, DKONG_NO_BACK, NO_DOG },
};

static struct {
	struct ArcZ80 cpu;
	struct Arc2650 small;
	struct Arc8048 sound;
	struct Rp2a03 ricoh[2];
	struct ArcClock clock, soundClock, stepClock, speechClock;
	struct DkongVideo video;
	struct I8257 dma;
	struct Z80Dma lastDma;
	struct Eeprom scores;
	struct Sn sn;
	struct Tms6100 words;      // the first board's speech
	struct Tms5110 speech;
	int64_t opmAt;
	int32_t microseconds;      // how much longer this frame was than the EEPROM has been told, in 10^-6 of 1/TICKS
	uint32_t dog;              // blanks since the program last fed the watchdog, or 0 before it first does
	uint8_t ram[RAM + MORE], near[2][NEAR];
	uint8_t command[3];        // to the sound processors
	uint8_t latch;             // eight lines to the sound circuits
	uint8_t more[2];           // on dkongjr's board: lines 1 of two latches more
	uint8_t moved;             // the byte that the 8257 holds
	uint8_t nmiOn, nmiLine;    // the line stays up until the program lets it go
	uint8_t bank;              // which of four programs, or which half of the scores' board
	uint8_t counter;           // that chooses it
	uint8_t loop, count, flag; // the 2650's protection
	uint8_t late;
	uint8_t spare[1];
} board;
static struct Opm opm;
static struct {
	const struct Machine* m;
	enum Guard guard;
	const uint8_t *rom, *soundRom, *ricohRom[2];
	const uint8_t* buckets;    // which part of memory the 8257's addresses reach on the 2650's boards
	const uint32_t *in[3], *second[2], *switches[2], *service, *choice;
	uint8_t asked;             // the line of IN2 that the sound processor answers
	uint8_t eeprom;            // where that is: C0 or C8
	uint8_t decoded[4 * BANK];
	int16_t bucketOf[BUCKETS];
	uint32_t scoresKept;
	struct ArcStream* circuit;
	const struct ArcMemory* words;
} hw;
static struct ArcZ80Bus bus;
static struct Arc2650Bus smallBus;
static struct Arc8048Bus soundBus;
static struct Rp2a03Bus ricohBus[2];
static struct ArcStream tones, ricohs[2], voice;
static bool running;

static bool small(void) {
	return hw.m->main == SMALL_2650;
}

static bool junior(void) {
	return hw.m->sound == SOUND_JUNIOR;
}

static uint64_t now(void) {
	return !running ? 0 : arcTicks(&board.clock, small() ? board.small.clock : arcZ80Now());
}

static void draw(void) {                   // the lines up to the beam's. (MAME's Z80 writes as an access begins)
	uint64_t const early = !arcMameLike || small() || !running ? now() : arcTicks(&board.clock, arcZ80Now() > WRITE_EARLY ? arcZ80Now() - WRITE_EARLY : 0);
	dkongVideoTo((int) (early / LINE));
}

// --- Sound ---

static void tell(uint64_t ticks, int node, uint8_t data) {   // the circuits
	if (hw.circuit) {
		arcDiscreteWrite(ticks, node, data);
	}
}

static uint64_t soundNow(void) {
	return arcTicks(&board.soundClock, board.sound.clock);
}

static void soundTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.soundClock, ticks);
	switch (hw.m->sound) {
	case SOUND_RICOH:
		rp2a03Run(&board.ricoh[0], &ricohBus[0], until);
		rp2a03Run(&board.ricoh[1], &ricohBus[1], until);
		break;
	case SOUND_SN: snTo(&board.sn, SN_STEPS, arcCycles(&board.stepClock, ticks), &tones); break;
	case SOUND_OPM: {
		static int16_t out[2 * OPM_MOST];
		while (board.opmAt < until) {
			int64_t const some = until - board.opmAt < 64 * 1000 ? until - board.opmAt : 64 * 1000;
			unsigned const n = dkongOpmRun(&opm, (uint32_t) some, out);
			for (unsigned i = 0; i < n; i++) {
				arcStreamAdd(&tones, out[2 * i], out[2 * i + 1]);
			}
			board.opmAt += some;
		}
		break;
	}
	default: arc8048Run(&board.sound, &soundBus, until); break;
	}
}

static unsigned wordsBit(void) {
	return tms6100Bit(&board.words, hw.words->data, (uint32_t) hw.words->size, true);
}

static void wordsAddress(uint8_t data) {
	tms6100Address(&board.words, data);
}

static void wordsBranch(void) {
	tms6100Branch(&board.words, hw.words->data, (uint32_t) hw.words->size);
}

static struct Tms5110Wiring const speechWiring = { TI_M58817, wordsBit, wordsAddress, wordsBranch };

static void speechTo(uint64_t ticks) {
	tms5110To(&board.speech, &speechWiring, arcCycles(&board.speechClock, ticks), &voice);
}

static uint8_t soundRead(uint8_t at) {
	uint8_t const page = board.sound.cpu.p2;
	switch (hw.m->sound) {
	case SOUND_JUNIOR: return board.command[0] & 0x1F;
	case SOUND_SPEECH: return ~board.command[0] & 0x0F;
	default: return page & 0x40 ? ~board.command[0] & 0x0F : hw.soundRom[0x1000 + (page & 7) * 0x100 + at];  // (the first board's speech is said to be there)
	}
}

static void soundWrite(uint8_t at, uint8_t data) {
	(void) at;
	if (hw.m->sound == SOUND_SPEECH) {
		tell(soundNow(), DS_DAC, data);
	}
}

static uint8_t soundIn(unsigned port) {
	uint8_t const third = board.latch >> 3 & 1;
	switch (port) {
	case 0: return soundRead(0);
	case 1:
		if (hw.m->sound != SOUND_SPEECH) {
			return 0xFF;
		}
		speechTo(soundNow());
		return (uint8_t) ((third ? 0 : 0x80) | tms5110Busy(&board.speech) << 6);
	default:
		if (junior()) {
			return (uint8_t) (0x8F | (~((board.more[0] << 6) | third << 5 | (board.latch >> 6 & 1) << 4) & 0x70));
		}
		return hw.m->sound == SOUND_SPEECH ? 0 : third ? 0xDF : 0xFF;
	}
}

static void soundOut(unsigned port, uint8_t data) {
	if (port == 1 && hw.m->sound == SOUND_SPEECH) {
		speechTo(soundNow());
		tms5110Write(&board.speech, &speechWiring, data & 15, data >> 4 & 1);
	} else if (port == 1) {
		tell(soundNow(), DS_DAC, data);
	} else if (port == 2) {
		tell(soundNow(), DS_DISCHARGE_INV, data >> 7);
		board.video.gridWire = data >> 5 & 1;
	}
}

static bool soundTest(unsigned n) {
	return !(board.latch >> (n ? 4 : 5) & 1);
}

static void latchWrite(unsigned line, uint8_t data) {
	static const int nodes[8] = { DS_SOUND0_INV, DS_SOUND1_INV, DS_SOUND2_INV, 0, 0, 0, DS_SOUND6_INV, DS_SOUND7_INV };
	soundTo(now());
	if (line == 2) {
		draw();
		board.video.swings = data & 1;
	}
	board.latch = (uint8_t) ((board.latch & ~(1u << line)) | (data & 1u) << line);
	if (nodes[line] && !(line == 6 && junior())) {
		tell(now(), nodes[line], data & 1);
	}
}

static void commandWrite(unsigned which, uint8_t data) {
	soundTo(now());
	board.command[which] = data;
}

static uint8_t ricohRead(uint16_t at) {
	return at == 0x4016 ? board.command[0] : at == 0x4017 ? board.command[1] : 0;
}

static uint8_t ricohReadSecond(uint16_t at) {
	return at == 0x4016 ? board.command[2] : 0;
}

static void ricohWrite(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

// --- The DMA chips ---

static void writeOther(uint16_t at, uint8_t data);
static uint8_t readOther(uint16_t at);
static void smallWrite(uint16_t at, uint8_t data);
static uint8_t smallRead(uint16_t at);

static uint8_t memoryRead(uint16_t at) {
	if (small()) {
		int const bucket = hw.bucketOf[at >> 10];
		at = (uint16_t) ((bucket << 7 & 0x7C00) | (at & 0x3FF));
		const uint8_t* const page = smallBus.read[at >> 8];
		return bucket < 0 ? 0 : page ? page[at & 0xFF] : smallRead(at);
	}
	const uint8_t* const page = bus.read[at >> 8];
	return page ? page[at & 0xFF] : readOther(at);
}

static void memoryWrite(uint16_t at, uint8_t data) {
	if (small()) {
		int const bucket = hw.bucketOf[at >> 10];
		at = (uint16_t) ((bucket << 7 & 0x7C00) | (at & 0x3FF));
		uint8_t* const page = smallBus.write[at >> 8];
		if (page && bucket >= 0) {
			page[at & 0xFF] = data;
		} else if (bucket >= 0) {
			smallWrite(at, data);
		}
		return;
	}
	uint8_t* const page = bus.write[at >> 8];
	if (page) {
		page[at & 0xFF] = data;
	} else {
		writeOther(at, data);
	}
}

static uint8_t movedRead(unsigned channel) {
	(void) channel;
	return board.moved;
}

static void movedWrite(unsigned channel, uint8_t data) {
	(void) channel;
	board.moved = data;
}

static struct I8257Wiring const dmaWiring = { memoryRead, memoryWrite, movedRead, movedWrite, true };
static struct Z80DmaWiring const lastDmaWiring = { memoryRead, memoryWrite, NULL, NULL };

static void hold(unsigned cycles) {        // the processor stands still for that many of its boards' cycles
	if (small()) {
		board.small.clock += cycles / 2;
	} else {
		arcZ80Wait((int) cycles);
	}
}

static void dmaAsk(uint8_t data) {
	board.dma.asked = data & 1 ? 3 : 0;
	hold(i8257Run(&board.dma, &dmaWiring));
}

static void lastDmaHold(unsigned cycles) {
	hold(cycles * (LAST_HERTZ / 1000) / (MAIN_HERTZ / 1000));
}

// --- What the boards have in common ---

static uint8_t thirdPort(void) {           // it feeds the watchdog too
	uint8_t data = (uint8_t) *hw.in[2];
	board.dog = 1;
	if (hw.asked & 0x40) {
		soundTo(now());
		data = (uint8_t) ((data & ~0x40) | (~board.sound.cpu.p2 & 0x10) << 2);
	}
	return data | (uint8_t) ((*hw.service & 1) << 7);
}

static void nmiSet(uint8_t data) {
	board.nmiOn = data & 1;
	board.nmiLine &= board.nmiOn;
}

static void paletteSet(unsigned line, uint8_t data) {
	draw();
	board.video.palette = (uint8_t) ((board.video.palette & ~(1u << line)) | (data & 1u) << line);
}

static void soundAsk(uint8_t data) {
	soundTo(now());
	board.sound.irq = data != 0;
}

static void mapWrite(unsigned at, uint8_t data) {
	if (board.video.map[at] != data) {
		draw();
		board.video.map[at] = data;
	}
}

static void spriteWrite(unsigned at, uint8_t data) {
	if (board.video.sprites[at] != data) {
		draw();
		board.video.sprites[at] = data;
	}
}

static void videoSet(uint8_t* what, uint8_t data) {
	draw();
	*what = data & 1;
}

static int32_t microseconds(void) {
	return (int32_t) (now() * 1000000 / TICKS);
}

static void banksSet(void) {               // the program's pages, where they change
	if (hw.m->extra & FOUR_PROGRAMS) {
		arcZ80Map(&bus, 0x0000, 0x3FFF, hw.decoded + board.bank * BANK, NULL);
	} else if (hw.m->extra & SCORES) {
		const uint8_t* const half = hw.decoded + (board.bank ? HALF : 0);
		arcZ80Map(&bus, 0x0000, 0x5FFF, hw.m->main == Z80_THIRD ? hw.decoded : half, NULL);
		arcZ80Map(&bus, 0x8000, 0xFFFF, hw.m->main == Z80_THIRD ? hw.decoded + HALF : half, NULL);
		bus.read[hw.eeprom] = NULL;
	}
}

static uint8_t programNext(uint16_t port) {            // a counter that ports read up and down decides how the program is decoded
	board.counter = (board.counter + (port & 1 ? 15 : 1)) & 15;
	if (board.counter >= 8 && board.counter < 12) {
		board.bank = board.counter & 3;
		banksSet();
	}
	return 0;
}

static uint8_t dodgeRead(unsigned which) {             // a stick of strtheat's cabinet, unless a switch says otherwise
	return (uint8_t) (*hw.switches[0] & 0x40 ? *hw.in[which] : (*hw.in[which] & ~3u) | (*hw.second[which] & 3));
}

// --- The Z80's memory ---

static uint8_t readOther(uint16_t at) {
	if (hw.eeprom && (at >> 8) == hw.eeprom) {
		return at & 0xFF ? hw.decoded[(hw.m->main == Z80_THIRD || !board.bank ? 0 : HALF) + (hw.m->main == Z80_THIRD ? at : at - HALF)]
			: eepromOut(&board.scores, microseconds());
	}
	switch (hw.m->main) {
	case Z80_THIRD:
		switch (at) {
		case 0x7C00: return (uint8_t) *hw.in[0];
		case 0x7C80: return (uint8_t) *hw.in[1];
		case 0x7D00: return (uint8_t) *hw.switches[0];
		case 0x7D80: return (uint8_t) *hw.switches[1];
		default: return 0;
		}
	case Z80_JAMMIN:
		switch (at) {
		case 0x4000: case 0x4001:
			soundTo(now());
			return at & 1 ? dkongOpmStatus(&opm, 0) : 0;
		case 0x7C00: return (uint8_t) *hw.in[0];
		case 0x7C80: return (uint8_t) *hw.in[1];
		case 0x7D07: return (uint8_t) *hw.in[2];
		case 0x7D80: return (uint8_t) *hw.switches[0];
		default: break;
		}
		break;
	default:
		switch (at) {
		case 0x7C00: return hw.second[0] ? dodgeRead(0) : (uint8_t) *hw.in[0];
		case 0x7C80: return hw.second[1] ? dodgeRead(1) : (uint8_t) *hw.in[1];
		case 0x7D00: return thirdPort();
		case 0x7D80: return (uint8_t) *hw.switches[0];
		default: break;
		}
		break;
	}
	return at >= 0x7800 && at < 0x7810 ? i8257Read(&board.dma, &dmaWiring, at & 15) : 0;
}

static void thirdWrite(uint16_t at, uint8_t data) {    // dkong3's registers
	switch (at) {
	case 0x7C00: commandWrite(0, data); break;
	case 0x7C80: commandWrite(1, data); break;
	case 0x7D00: commandWrite(2, data); break;
	case 0x7D80:
		soundTo(now());
		rp2a03Hold(&board.ricoh[0], &ricohBus[0], !(data & 1));
		rp2a03Hold(&board.ricoh[1], &ricohBus[1], !(data & 1));
		break;
	case 0x7E81: videoSet(&board.video.bank, ~data); break;
	case 0x7E82: videoSet(&board.video.turned, data); break;
	case 0x7E83: videoSet(&board.video.spriteBank, data); break;
	case 0x7E84: nmiSet(data); break;
	case 0x7E85: lastDmaHold(z80DmaReady(&board.lastDma, &lastDmaWiring, data & 1)); break;
	case 0x7E86: case 0x7E87: paletteSet(at & 1, data); break;
	default: break;
	}
}

static void jamminWrite(uint16_t at, uint8_t data) {
	if (at < 0x4002) {
		soundTo(now());
		(at & 1 ? dkongOpmWrite : dkongOpmAddress)(&opm, data);
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	bool const isJunior = hw.m->main == Z80_JUNIOR;
	if (at >= 0x7000 && at < 0x7800) {
		(at < 0x7400 ? spriteWrite : mapWrite)(at & 0x3FF, data);
	} else if (hw.eeprom && at == hw.eeprom << 8) {
		eepromSet(&board.scores, data & 4, data & 2, data & 1, microseconds());
	} else if (hw.eeprom == 0xC8 && at == 0xE000) {
		board.bank = data & 1;
		banksSet();
	} else if (hw.m->main == Z80_THIRD) {
		thirdWrite(at, data);
	} else if (at >= 0x7800 && at < 0x7810) {
		i8257Write(&board.dma, &dmaWiring, at & 15, data);
	} else if (at < 0x7800) {
		jamminWrite(at, data);
	} else if (at >= 0x7D82 && at < 0x7D88) {
		switch (at & 7) {
		case 2: videoSet(&board.video.turned, data); break;
		case 3: videoSet(&board.video.spriteBank, data); break;
		case 4: nmiSet(data); break;
		case 5: dmaAsk(data); break;
		default: paletteSet(at & 1, data); break;
		}
	} else if (hw.m->main == Z80_JAMMIN) {
		return;
	} else if (at >= 0x7D00 && at < 0x7D08) {
		latchWrite(at & 7, data);
	} else if (at == 0x7C00) {
		commandWrite(0, data);
	} else if (at == 0x7C80) {
		if (isJunior) {
			videoSet(&board.video.bank, data);
		} else {
			draw();
			board.video.gridColor = ~data & 7;
		}
	} else if (at == 0x7C81 && isJunior) {
		soundTo(now());
		board.more[0] = data & 1;
	} else if (at == 0x7D80) {
		soundAsk(data);
	} else if (at == 0x7D81 && isJunior) {
		soundTo(now());
		board.more[1] = data & 1;
		tell(now(), DS_SOUND9_INV, data & 1);
	} else if (at == 0x7D81) {
		videoSet(&board.video.gridOn, data);
	}
}

static uint8_t portIn(uint16_t port) {
	return hw.m->extra & FOUR_PROGRAMS ? programNext(port) : hw.m->main == Z80_THIRD && !(port & 0xFF) ? z80DmaRead(&board.lastDma) : 0;
}

static void portOut(uint16_t port, uint8_t data) {
	if (hw.m->main == Z80_THIRD && !(port & 0xFF)) {
		lastDmaHold(z80DmaWrite(&board.lastDma, &lastDmaWiring, data));
	}
}

// --- The 2650's memory: four pages of its program, and the board after each of them ---

static uint8_t smallRead(uint16_t at) {
	at &= 0x1FFF;
	if (at >= 0x1F00 && at < 0x1F80) {
		return board.ram[RAM + at - 0x1C00];
	} else if (at >= 0x1F80 && at < 0x1F90) {
		return i8257Read(&board.dma, &dmaWiring, at & 15);
	}
	return at >= 0x1400 && at < 0x1480 ? (uint8_t) *hw.in[0] : at == 0x1480 ? (uint8_t) *hw.in[1] : at >= 0x1500 && at < 0x1580 ? thirdPort()
		: at == 0x1580 ? (uint8_t) *hw.switches[0] : 0;
}

static void smallWrite(uint16_t at, uint8_t data) {
	at &= 0x1FFF;
	if (at >= 0x1000 && at < 0x1400) {
		spriteWrite(at & 0x3FF, data);
	} else if (at >= 0x1800 && at < 0x1C00) {
		mapWrite(at & 0x3FF, data);
	} else if (at >= 0x1F00 && at < 0x1F80) {
		board.ram[RAM + at - 0x1C00] = data;
	} else if (at >= 0x1F80 && at < 0x1F90) {
		i8257Write(&board.dma, &dmaWiring, at & 15, data);
	} else if (at >= 0x1400 && at < 0x1480) {
		commandWrite(0, data);
	} else if (at >= 0x1500 && at < 0x1508) {
		latchWrite(at & 7, data);
	} else if (at >= 0x1580 && at < 0x1588) {
		switch (at & 7) {
		case 0: soundAsk(data); break;
		case 2: videoSet(&board.video.turned, data); break;
		case 3: videoSet(&board.video.spriteBank, data); break;
		case 5: dmaAsk(data); break;
		case 6: case 7: paletteSet(at & 1, data); break;
		default: break;
		}
	}
}

// Its protection: one port counts down from what the program wrote last, or tells how often it was read
static uint8_t smallIn(uint8_t port) {
	if (port > 1) {
		return 0;
	}
	if (port == 1 && hw.guard == GUARD_TOGGLE) {
		board.count = (uint8_t) (board.count + !(board.loop & 0x80));
		return board.count;
	}
	bool const counts = port ? hw.guard == GUARD_COUNTS : hw.guard == GUARD_COUNTS ? !board.flag : hw.guard == GUARD_COUNTS_FLAG && board.flag;
	uint8_t const answer = board.loop;
	board.loop = (uint8_t) (board.loop - counts);
	return answer;
}

static void smallOut(unsigned which, uint8_t data) {
	if (which == ARC_2650_DATA && hw.m->sound == SOUND_SN) {
		soundTo(now());
		snWrite(&board.sn, data);
	} else if (which == ARC_2650_DATA) {
		board.loop = data;
	}
}

static void smallFlag(bool on) {
	board.flag = on;
	board.loop = on ? 0xFB : board.loop;
}

static bool smallSense(void) {
	return (now() < BLANK) != ((hw.m->extra & SENSE_LOW) != 0);
}

static void smallAcknowledge(void) {
	board.small.irq = 0;
}

// --- The board ---

static void clocksSet(void) {
	uint32_t const main = small() ? SMALL_HERTZ : hw.m->main == Z80_THIRD ? LAST_HERTZ : MAIN_HERTZ;
	bool const ricoh = hw.m->sound == SOUND_RICOH;
	board.clock.hertz = (uint64_t) main * arcCpuPercent / 100, board.clock.base = TICKS;
	board.soundClock.hertz = ricoh ? RICOH_HERTZ : hw.m->sound == SOUND_OPM ? MAIN_HERTZ : SOUND_HERTZ, board.soundClock.base = ricoh ? TICKS * RICOH_PART : TICKS;
	board.stepClock.hertz = MAIN_HERTZ / SN_CLOCKS, board.stepClock.base = TICKS;
	board.speechClock.hertz = SPEECH_HERTZ / TMS5110_CLOCKS, board.speechClock.base = TICKS;
}

static void reset(void) {
	arcZ80Reset(&board.cpu);
	board.cpu.irq = 0;
	arc2650Reset(&board.small);
	arc8048Reset(&board.sound);
	board.sound.irq = 0;
	if (hw.m->sound == SOUND_RICOH) {
		for (unsigned n = 0; n < 2; n++) {
			rp2a03Hold(&board.ricoh[n], &ricohBus[n], true);
			rp2a03Hold(&board.ricoh[n], &ricohBus[n], false);
		}
	}
	i8257Power(&board.dma);
	z80DmaPower(&board.lastDma);
	memset(board.command, 0, sizeof(board.command));
	board.latch = 0, board.more[0] = board.more[1] = 0, board.video.gridWire = 0, board.video.swings = 0;
	if (hw.m->extra & FOUR_PROGRAMS) {
		board.bank = hw.second[0] ? 0 : 1, board.counter = 8 + board.bank;
	} else if (hw.m->extra & SCORES_SWAP) {
		board.bank ^= 1;
	}
	banksSet();
	board.dog = 0;
}

static void stateLoaded(void) {
	struct ArcClock* const clocks[] = { &board.clock, &board.soundClock, &board.stepClock, &board.speechClock };
	clocksSet();
	for (unsigned i = 0; i < sizeof(clocks) / sizeof(clocks[0]); i++) {
		clocks[i]->rest %= clocks[i]->base;
	}
	arcZ80Loaded(&board.cpu);
	arc2650Loaded(&board.small);
	arc8048Loaded(&board.sound);
	if (hw.m->sound == SOUND_RICOH) {
		rp2a03Loaded(&board.ricoh[0]);
		rp2a03Loaded(&board.ricoh[1]);
	}
	if (hw.m->sound == SOUND_SPEECH) {
		tms5110Loaded(&board.speech, &speechWiring);
	}
	board.cpu.event = board.small.event = INT64_MAX;
	dkongVideoLoaded();
	i8257Loaded(&board.dma);
	z80DmaLoaded(&board.lastDma);
	eepromLoaded(&board.scores);
	snLoaded(&board.sn);
	dkongOpmLoaded(&opm);
	board.opmAt = board.opmAt < -100000 || board.opmAt > 100000 ? 0 : board.opmAt;
	arcStreamLoaded(&tones);
	arcStreamLoaded(&ricohs[0]);
	arcStreamLoaded(&ricohs[1]);
	arcStreamLoaded(&voice);
	board.bank &= 3, board.counter &= 15, board.nmiOn &= 1, board.nmiLine &= 1, board.flag &= 1, board.late &= 1, board.more[0] &= 1, board.more[1] &= 1;
	board.microseconds = board.microseconds < 0 || board.microseconds >= TICKS ? 0 : board.microseconds;
	banksSet();
}

static uint8_t swapped(unsigned data, const uint8_t order[8]) {  // the lines of a byte in another order, the highest first
	unsigned out = 0;
	for (unsigned n = 0; n < 8; n++) {
		out = out << 1 | (data >> order[n] & 1);
	}
	return (uint8_t) out;
}

static void programsDecode(bool isDrakton) {           // each of the four ways: lines that are turned over, and their order
	static const struct { uint8_t straight, order[8]; } ways[2][4] = {
		{ { 0x03, { 0, 6, 1, 7, 3, 4, 2, 5 } }, { 0x81, { 0, 6, 4, 1, 3, 7, 2, 5 } }, { 0x0A, { 6, 3, 1, 7, 0, 4, 2, 5 } }, { 0x88, { 6, 3, 4, 1, 0, 7, 2, 5 } } },
		{ { 0x02, { 7, 6, 1, 3, 0, 4, 2, 5 } }, { 0x40, { 7, 1, 4, 3, 0, 6, 2, 5 } }, { 0x8A, { 7, 6, 1, 0, 3, 4, 2, 5 } }, { 0xC8, { 7, 1, 4, 0, 3, 6, 2, 5 } } },
	};
	for (unsigned way = 0; way < 4; way++) {
		for (unsigned at = 0; at < BANK; at++) {
			hw.decoded[way * BANK + at] = swapped(hw.rom[at] ^ (uint8_t) ~ways[isDrakton][way].straight, ways[isDrakton][way].order);
		}
	}
}

static void scoresDecode(const uint8_t* from) {        // the scores' board has its ROM's lines in another order
	static const uint8_t pages[8] = { 7, 2, 3, 1, 0, 6, 4, 5 }, lines[8] = { 1, 4, 5, 7, 6, 0, 3, 2 };
	for (unsigned at = 0; at < 0x10000; at++) {
		hw.decoded[(unsigned) swapped(at >> 8, pages) << 8 | (at & 0xFF)] = swapped(from[at], lines);
	}
}

static bool setLoad(struct ArcMemory* program) {       // what single sets need
	const char* const init = arcGame.set->init;
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!strcmp(init, "herodk")) {
		for (unsigned at = 0; at < 0x8000; at++) {     // two lines crossed
			uint8_t const v = program->data[at];
			program->data[at] = at & 0x1000 ? v : (uint8_t) ((v & 0xE7) | (v & 0x10) >> 1 | (v & 0x08) << 1);
		}
	} else if (!strcmp(init, "dkingjr") && proms && proms->size >= 0x200) {
		for (unsigned at = 0; at < 0x200; at++) {
			proms->data[at] ^= 0xFF;
		}
	}
	if (hw.m->extra & FOUR_PROGRAMS) {
		programsDecode(!strcmp(init, "drakton"));
	} else if (hw.m->extra & SCORES) {
		const struct ArcMemory* const more = arcMemory("braze");
		if (!more || more->size < 0x10000) {
			return false;
		}
		scoresDecode(more->data);
		hw.eeprom = !strcmp(init, "dkongx") ? 0xC8 : 0xC0;
		memset(board.scores.data, 0xFF, sizeof(board.scores.data));  // (as a new one is)
	}
	if (small()) {
		const struct ArcMemory* const buckets = arcMemory("user1");
		if (!buckets || buckets->size < BUCKETS) {
			return false;
		}
		memset(hw.bucketOf, 0xFF, sizeof(hw.bucketOf));
		for (unsigned n = 0; n < BUCKETS; n++) {
			hw.bucketOf[buckets->data[n]] = (int16_t) n;
		}
		const char* const name = arcGame.wiredAs->name;
		hw.guard = hw.m->sound == SOUND_SN ? GUARD_COUNTS_FLAG : !strcmp(name, "herbiedk") || !strncmp(name, "8ballact", 8) ? GUARD_TOGGLE : GUARD_COUNTS;
	}
	return true;
}

static void z80Map(void) {
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut;
	switch (hw.m->main) {
	case Z80_JAMMIN:
		arcZ80Map(&bus, 0x0000, 0x3FFF, hw.rom, NULL);
		arcZ80Map(&bus, 0x5000, 0x50FF, board.ram + RAM, board.ram + RAM);
		arcZ80Map(&bus, 0x8000, 0xBFFF, hw.rom + 0x8000, NULL);
		break;
	case Z80_DKONG: arcZ80Map(&bus, 0x0000, 0x4FFF, hw.rom, NULL); break;
	default:
		arcZ80Map(&bus, 0x0000, 0x5FFF, hw.rom, NULL);
		arcZ80Map(&bus, 0x6C00, 0x6FFF, board.ram + RAM, board.ram + RAM);
		arcZ80Map(&bus, 0x8000, 0x9FFF, hw.rom + 0x8000, NULL);
		if (hw.m->main == Z80_JUNIOR) {
			arcZ80Map(&bus, 0xB000, 0xBFFF, hw.rom + 0xB000, NULL);
			arcZ80Map(&bus, 0xD000, 0xDFFF, hw.rom + 0xD000, NULL);
		}
		break;
	}
	arcZ80Map(&bus, 0x6000, 0x6BFF, board.ram, board.ram);
	arcZ80Map(&bus, 0x7000, 0x73FF, board.video.sprites, NULL);
	arcZ80Map(&bus, 0x7400, 0x77FF, board.video.map, NULL);
}

static void smallMap(void) {
	memset(&smallBus, 0, sizeof(smallBus));
	smallBus.readOther = smallRead, smallBus.writeOther = smallWrite, smallBus.in = smallIn, smallBus.outOwn = smallOut;
	smallBus.sense = smallSense, smallBus.flag = smallFlag, smallBus.acknowledge = smallAcknowledge;
	for (unsigned page = 0; page < 0x8000; page += 0x2000) {
		arc2650Map(&smallBus, (uint16_t) page, (uint16_t) (page + 0x0FFF), hw.rom + page, NULL);
		arc2650Map(&smallBus, (uint16_t) (page + 0x1000), (uint16_t) (page + 0x13FF), board.video.sprites, NULL);
		arc2650Map(&smallBus, (uint16_t) (page + 0x1600), (uint16_t) (page + 0x17FF), board.ram, board.ram);
		arc2650Map(&smallBus, (uint16_t) (page + 0x1800), (uint16_t) (page + 0x1BFF), board.video.map, NULL);
		arc2650Map(&smallBus, (uint16_t) (page + 0x1C00), (uint16_t) (page + 0x1EFF), board.ram + RAM, board.ram + RAM);
	}
}

static bool soundLoad(void) {
	const struct ArcMemory *const program = arcMemory("soundcpu"), *const first = arcMemory("rp2a03a"), *const second = arcMemory("rp2a03b");
	switch (hw.m->sound) {
	case SOUND_RICOH:
		if (!first || !second || first->size < 0x10000 || second->size < 0x10000) {
			return false;
		}
		memset(ricohBus, 0, sizeof(ricohBus));
		for (unsigned n = 0; n < 2; n++) {
			struct Rp2a03Bus* const b = &ricohBus[n];
			b->readOther = n ? ricohReadSecond : ricohRead, b->writeOther = ricohWrite, b->echo = true, b->stream = &ricohs[n];
			for (unsigned at = 0; at < 0x4000; at += NEAR) {
				rp2a03Map(b, at, at + NEAR - 1, board.near[n], board.near[n]);
			}
			for (unsigned at = 0x8000; at < 0x10000; at += 0x2000) {
				rp2a03Map(b, at, at + 0x1FFF, (n ? second : first)->data + 0x8000, NULL);
			}
		}
		return true;
	case SOUND_SN: case SOUND_OPM: return true;
	default:
		hw.words = arcMemory("m58819");
		if (hw.m->sound == SOUND_SPEECH && (!hw.words || hw.words->size < 0x800)) {
			return false;
		}
		if (!program || program->size < (junior() || hw.m->sound == SOUND_SPEECH ? 0x1000 : 0x1800)) {
			if (!program || program->size < 0x1000) {
				return false;
			}
		}
		hw.soundRom = program->data;
		soundBus = (struct Arc8048Bus) { program->data, 0xFFF, 0x3F, soundIn, soundOut, soundRead, soundWrite, soundTest, NULL };
		return true;
	}
}

static void unload(void) {
	dkongVideoFree();
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.m = !strcmp(machines[i].name, set->machine) ? &machines[i] : hw.m;
	}
	if (!hw.m || !program || program->size < (small() ? 0x8000 : 0x10000)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	hw.rom = program->data;
	if (!setLoad(program) || !soundLoad() || !dkongVideoLoad(&board.video, hw.m->colors, hw.m->sprites, hw.m->back)) {
		snprintf(problem, size, "Something that this set's board (%s) needs is missing", set->machine);
		return false;
	}
	hw.in[0] = arcPort("IN0"), hw.in[1] = arcPort("IN1"), hw.in[2] = arcPort("IN2");
	hw.switches[0] = arcPort("DSW0"), hw.switches[1] = arcPort("DSW1");
	static const uint32_t none = 0;
	uint8_t unused;
	hw.service = fieldsAsked("SERVICE1", &unused) ? arcPort("SERVICE1") : &none;
	if (!strcmp(set->machine, "strtheat")) {
		hw.second[0] = arcPort("IN4"), hw.second[1] = arcPort("IN5");
	}
	if (!junior()) {
		fieldsAsked("IN2", &hw.asked);
	}
	if (small()) {
		smallMap();
	} else {
		z80Map();
	}

	arcOutput.width = DKONG_WIDTH, arcOutput.height = DKONG_HEIGHT;
	arcOutput.frameRate = (double) TICKS / FRAME, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram, RAM, small() ? 0x1600 : 0x6000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.ram + RAM, MORE, small() ? 0x1C00 : 0x6C00 };
	arcWatched[2] = (struct ArcWork) { board.video.map, DKONG_MAP, small() ? 0x1800 : 0x7400 };
	arcWatched[3] = (struct ArcWork) { board.video.sprites, DKONG_SPRITES, small() ? 0x1000 : 0x7000 };
	if (hw.m->extra & SCORES) {
		arcKept = (struct ArcKept) { board.scores.data, sizeof(board.scores.data) };
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(&opm, sizeof(opm), NULL);
	arcStreamPart(&tones);
	arcStreamPart(&ricohs[0]);
	arcStreamPart(&ricohs[1]);
	arcStreamPart(&voice);
	if (hw.m->sound <= SOUND_JUNIOR) {
		if (!arcDiscreteLoad(dkongCircuit(junior() ? CIRCUIT_DKONGJR : hw.m->sound == SOUND_DKONG ? CIRCUIT_DKONG : CIRCUIT_RADARSCP), TICKS, NULL, problem, size)) {
			unload();
			return false;
		}
		hw.circuit = arcDiscreteOutput(0, arcOutput.soundRate, junior() ? 0.5 : hw.m->sound == SOUND_DKONG ? 0.9 : 0.7);
	}
	return true;
}

static void power(void) {
	uint8_t kept[sizeof(board.scores.data)];
	memcpy(kept, board.scores.data, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memcpy(board.scores.data, kept, sizeof(kept));
	clocksSet();
	arcZ80Power(&board.cpu);
	arc2650Power(&board.small);
	board.small.vector = 3;
	arc8048Power(&board.sound);
	dkongVideoPower();
	eepromPower(&board.scores, false);
	for (unsigned n = 0; n < 2; n++) {
		if (hw.m->sound == SOUND_RICOH) {
			rp2a03Power(&board.ricoh[n], &ricohBus[n]);
		}
		arcStreamSet(&ricohs[n], (double) RICOH_HERTZ / RICOH_PART / RP2A03_CYCLES, arcOutput.soundRate, 0.5);
	}
	snPower(&board.sn);
	dkongOpmPower(&opm);
	dkongOpmReset(&opm);
	arcStreamSet(&tones, hw.m->sound == SOUND_OPM ? (double) MAIN_HERTZ / 64 : (double) MAIN_HERTZ / SN_CLOCKS / SN_STEPS, arcOutput.soundRate,
		hw.m->sound == SOUND_OPM ? 0.6 : 0.5);
	tms5110Power(&board.speech);
	arcStreamSet(&voice, (double) SPEECH_HERTZ / TMS5110_CLOCKS, arcOutput.soundRate, 1.0);
	if (hw.circuit) {
		arcDiscretePower();
	}
	reset();
	board.late = arcMameLike;
}

static void blank(void) {
	if (!(hw.m->extra & NO_DOG) && board.dog && ++board.dog > DOG_FRAMES) {
		reset();
	}
	if (small()) {
		board.small.irq = 1;
	} else if (board.nmiOn && !board.nmiLine) {
		board.nmiLine = 1, board.cpu.nmi = 1;
	}
	if (hw.m->sound == SOUND_RICOH) {
		rp2a03Nmi(&board.ricoh[0]);
		rp2a03Nmi(&board.ricoh[1]);
	}
}

static void frame(void) {
	clocksSet();
	if (!board.late) {
		blank();
	}
	board.late = 0;
	int64_t const cycles = arcCycles(&board.clock, FRAME), until = blankCycles(&board.clock, FRAME, TICKS);
	running = true;
	if (small()) {
		arc2650Run(&board.small, &smallBus, until);
	} else {
		arcZ80Run(&board.cpu, &bus, until);
	}
	running = false;
	soundTo(FRAME);
	dkongVideoFrame();

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	if (hw.m->sound == SOUND_RICOH) {
		arcStreamMix(&ricohs[0], sums, SOUNDS);
		arcStreamMix(&ricohs[1], sums, SOUNDS);
	} else if (hw.m->sound == SOUND_SN || hw.m->sound == SOUND_OPM) {
		arcStreamMix(&tones, sums, SOUNDS);
	} else {
		arcDiscreteFrame(FRAME);
		arcStreamMix(hw.circuit, sums, SOUNDS);
	}
	if (hw.m->sound == SOUND_SPEECH) {
		speechTo(FRAME);
		arcStreamMix(&voice, sums, SOUNDS);
	}
	arcSoundFinish(sums, SOUNDS);

	arcClockFrame(&board.clock, FRAME);
	int64_t const sounds = arcClockFrame(&board.soundClock, FRAME);
	int64_t const steps = arcClockFrame(&board.stepClock, FRAME);
	int64_t const spoken = arcClockFrame(&board.speechClock, FRAME);
	if (hw.m->sound == SOUND_SPEECH) {
		tms5110Frame(&board.speech, spoken);
	}
	arcZ80Frame(&board.cpu, small() ? 0 : cycles);
	arc2650Frame(&board.small, small() ? cycles : 0);
	switch (hw.m->sound) {
	case SOUND_RICOH:
		rp2a03Frame(&board.ricoh[0], sounds);
		rp2a03Frame(&board.ricoh[1], sounds);
		break;
	case SOUND_SN: snFrame(&board.sn, steps); break;
	case SOUND_OPM: board.opmAt -= sounds; break;
	default: arc8048Frame(&board.sound, sounds); break;
	}
	int64_t const passed = (int64_t) FRAME * 1000000 + board.microseconds;
	eepromFrame(&board.scores, (int32_t) (passed / TICKS));
	board.microseconds = (int32_t) (passed % TICKS);
}

static void mode(void) {
}

const struct ArcBoard dkongBoard = { "Nintendo's boards of 1980 to 1983", load, unload, power, frame, mode };

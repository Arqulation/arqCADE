/* Copyright (c) David Haywood, Dirk Best
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/megaphx.cpp and misc/inder_sb.cpp (BSD-3-Clause). */

// Inder's and Dinamic's board of 1990: a 68000 that runs from its RAM, the TMS34010 board of indervid.h for its picture, a Z80 with four DACs for its
// sound, and a PIC between the 68000 and the switches

#include "megaphx.h"
#include "indervid.h"
#include "../dac.h"
#include "../pic16c5x.h"
#include "../ppi.h"
#include "../z80ctc.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 120000000, CPU_HERTZ = 8000000, SOUND_HERTZ = 8000000, PIC_HERTZ = 6000000,
	SLICE = BASE_HERTZ / 1000000, LONG_SLICE = 8 * SLICE,  // how far the processors run in turn; what they do to each other is on time but for their answers
	BOOT_CYCLES = 50,                                      // the 68000 starts from ROM at 0, which RAM then takes the place of
	RAM = 0x10000, SOUND_RAM = 0x4000, BANK = 0x8000, BANKS = 8, PIC_WORDS = 0x200, VOICES = 4,
	STEPS_SAMPLE = 160,                                    // the sound's sample, in cycles of its Z80
};
enum Port { P1, P2, START, DSW1, DSW2, PORTS };

static struct {
	struct Arc68k cpu;
	struct ArcZ80 sound;
	struct Pic16c5x pic;
	struct Z80Ctc ctc;
	struct ArcPpi ppi;
	struct ArcDac dac;
	struct ArcClock clock, soundClock, picClock;
	uint16_t ram[RAM / 2];
	uint8_t soundRam[SOUND_RAM];
	uint8_t booting;                               // the ROM is at 0
	uint8_t order, sent, answer;                   // a byte for the Z80, whether there has been one, and its own
	uint8_t banks[VOICES], bank;                   // a voice's bank of ROM is there once its interrupt has been taken
	uint8_t levels[VOICES], volumes[VOICES];
	uint8_t picAsked, toPicData, toPicClock, fromPicData, fromPicClock;
	uint8_t switches[2], between, bit, loads, clocks;  // two shift registers in a row with the DIP switches
	uint8_t odd;                                   // half a clock of the CTC
	uint8_t spare[3];
	struct InderVideo video;
} board;
static struct {
	const uint32_t* port[PORTS];
	uint16_t *boot, *data;
	const uint8_t *sound, *voices;
	struct Pic16c5xBus pic;
	uint16_t program[PIC_WORDS];                   // the PIC's
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream heard;
static int64_t reached;                            // how far the frame has got

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The sound's Z80 ---

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static int64_t ctcNow(void) {                      // its clock is half the Z80's
	return (arcZ80Now() + board.odd) >> 1;
}

static void ctcAsks(void) {
	int const vector = z80CtcAsks(&board.ctc);
	int64_t const next = z80CtcNext(&board.ctc);
	board.sound.irq = vector >= 0;
	board.sound.vector = vector >= 0 ? (uint8_t) vector : board.sound.vector;
	board.sound.event = next > INT64_MAX / 4 ? INT64_MAX : 2 * next - board.odd;
}

static void soundEvent(int64_t cycle) {
	z80CtcTo(&board.ctc, (cycle + board.odd) >> 1, NULL);
	ctcAsks();
}

static void soundTaken(void) {
	z80CtcTaken(&board.ctc);
	ctcAsks();
}

static void soundReturned(void) {
	z80CtcReturned(&board.ctc);
	ctcAsks();
}

static void bankSet(void) {
	arcZ80Map(&soundBus, 0x8000, 0xFFFF, hw.voices + (board.bank & (BANKS - 1)) * BANK, NULL);
}

// The voices' vectors are at 20 to 27: which one is read says whose bank of samples is wanted.
static uint8_t soundRead(uint16_t at) {
	if ((at & 0xFFF9) == 0x20) {
		board.bank = board.banks[at >> 1 & 3] & (BANKS - 1);
		bankSet();
	}
	return at < 0x100 ? hw.sound[at] : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t soundIn(uint16_t port) {
	port &= 0xFF;
	if (port >= 0x20 && port < 0x24) {
		z80CtcTo(&board.ctc, ctcNow(), NULL);
		return z80CtcRead(&board.ctc, port & 3, ctcNow());
	} else if (port == 0x30) {
		return board.order;
	} else if (port == 0x31) {
		uint8_t const sent = board.sent;
		board.sent = 0;
		return sent;
	}
	return 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port < 8) {
		int sum = 0;
		arcDacTo(&board.dac, STEPS_SAMPLE, arcZ80Now(), &heard);
		*(port & 1 ? &board.volumes[port >> 1] : &board.levels[port >> 1]) = data;
		for (unsigned i = 0; i < VOICES; i++) {
			sum += (int8_t) board.levels[i] * board.volumes[i];
		}
		arcDacLevels(&board.dac, (int16_t) (sum / 4), (int16_t) (sum / 4));
	} else if (port >= 0x10 && port < 0x14) {
		board.banks[port & 3] = data;
	} else if (port >= 0x20 && port < 0x24) {
		z80CtcTo(&board.ctc, ctcNow(), NULL);
		z80CtcWrite(&board.ctc, port & 3, data, ctcNow());
		ctcAsks();
	} else if (port == 0x30) {
		board.answer = data;
	}
}

// --- The PIC, which hands the switches on ---

static void picTo(uint64_t ticks) {
	pic16c5xRun(&board.pic, &hw.pic, arcCycles(&board.picClock, ticks));
}

static uint8_t picIn(unsigned port) {
	if (port == 0) {
		board.picAsked = 0;                        // (it is reading what it was asked)
		return (uint8_t) (board.toPicData | board.toPicClock << 3);
	}
	return (uint8_t) (board.picAsked | board.bit << 1 | (*hw.port[START] & 3) << 4);
}

static void picOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (port == 0) {
		board.fromPicData = data & 1, board.fromPicClock = data >> 2 & 1;
		return;
	}
	board.loads = !(data & 4);
	if (data & 8 && !board.clocks) {
		uint8_t const second = board.loads ? (uint8_t) *hw.port[DSW2] : (uint8_t) (board.switches[1] << 1 | board.between);
		board.switches[0] = board.loads ? (uint8_t) *hw.port[DSW1] : (uint8_t) (board.switches[0] << 1);
		board.switches[1] = second;
		board.between = board.switches[0] >> 7, board.bit = second >> 7;
	}
	board.clocks = data >> 3 & 1;
}

// --- The 68000's bus ---

static void asked(bool high) {
	arc68kIrq(&board.cpu, high ? 4 : 0);
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	switch (at) {
	case 0x040000: case 0x040002: case 0x040004: case 0x040006: return inderVideoRead((int64_t) now(), at >> 1 & 3);
	case 0x050002:
		soundTo(now());
		return board.answer;
	case 0x060000: return arcPpiRead(&board.ppi, 0, (uint8_t) *hw.port[P1]);
	case 0x060002: return arcPpiRead(&board.ppi, 1, (uint8_t) *hw.port[P2]);
	case 0x060004:
		picTo(now());
		return arcPpiRead(&board.ppi, 2, (uint8_t) (board.fromPicData << 1 | board.fromPicClock << 3));
	case 0x060006: return arcPpiRead(&board.ppi, 3, 0);
	default: return 0;
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	switch (at) {
	case 0x040000: case 0x040002: case 0x040004: case 0x040006: inderVideoWrite((int64_t) now(), at >> 1 & 3, data, mask); break;
	case 0x050000:
		soundTo(now());
		board.order = (uint8_t) (data & mask), board.sent = 0xFF;
		break;
	case 0x060000: case 0x060002: case 0x060004: case 0x060006:
		if (mask & 0xFF) {
			picTo(now());
			arcPpiWrite(&board.ppi, at >> 1 & 3, (uint8_t) data);
			if (at & 4) {
				uint8_t const pins = arcPpiPins(&board.ppi, 2, 0);
				board.picAsked |= pins >> 4 & 1;   // (it takes this back itself)
				board.toPicData = pins >> 6 & 1, board.toPicClock = pins >> 7;
			}
		}
		break;
	}
}

static void bootSet(void) {
	if (board.booting) {
		arc68kMap(&bus, 0x000000, 0x03FFFF, hw.boot, NULL);
	} else {
		arc68kMap(&bus, 0x000000, 0x03FFFF, NULL, NULL);
		arc68kMap(&bus, 0x000000, RAM - 1, board.ram, board.ram);
	}
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rests[3] = { board.clock.rest, board.soundClock.rest, board.picClock.rest };
	arcClockSet(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
	arcClockSet(&board.soundClock, SOUND_HERTZ, BASE_HERTZ);
	arcClockSet(&board.picClock, PIC_HERTZ / PIC16C5X_CLOCKS, BASE_HERTZ);
	board.clock.rest = rests[0] % board.clock.base, board.soundClock.rest = rests[1] % board.soundClock.base, board.picClock.rest = rests[2] % board.picClock.base;
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	pic16c5xLoaded(&board.pic);
	z80CtcLoaded(&board.ctc);
	arcDacLoaded(&board.dac, STEPS_SAMPLE);
	arcStreamLoaded(&heard);
	inderVideoLoaded();
	board.booting &= 1, board.odd &= 1, board.bank &= BANKS - 1;
	board.picAsked &= 1, board.toPicData &= 1, board.toPicClock &= 1, board.fromPicData &= 1, board.fromPicClock &= 1;
	board.between &= 1, board.bit &= 1, board.loads &= 1, board.clocks &= 1;
	bootSet();
	bankSet();
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "START", "DSW1", "DSW2" };
	const struct ArcMemory *const boot = arcMemory("boot"), *const data = arcMemory("data"), *const pic = arcMemory("pic");
	const struct ArcMemory *const sound = arcMemory("inder_sb:audiocpu"), *const voices = arcMemory("inder_sb:user2");
	memset(&hw, 0, sizeof(hw));
	if (!boot || boot->size < 0x40000 || !data || data->size < 0x100000 || !pic || pic->size < 2 * PIC_WORDS || !sound || sound->size < 0x2000 || !voices
			|| voices->size < BANKS * BANK) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	arcWordsToHost(boot->data, boot->size);
	arcWordsToHost(data->data, data->size);
	hw.boot = (uint16_t*) boot->data, hw.data = (uint16_t*) data->data;
	hw.sound = sound->data, hw.voices = voices->data;
	for (unsigned i = 0; i < PIC_WORDS; i++) {
		hw.program[i] = (uint16_t) (pic->data[2 * i] | pic->data[2 * i + 1] << 8);
	}
	hw.pic = (struct Pic16c5xBus) { .program = hw.program, .mask = PIC_WORDS - 1, .in = picIn, .out = picOut };

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc68kMap(&bus, 0x800000, 0x8FFFFF, hw.data, NULL);
	arc68kMap(&bus, 0xFC0000, 0xFFFFFF, hw.boot, NULL);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut;
	soundBus.event = soundEvent, soundBus.acknowledge = soundTaken, soundBus.returned = soundReturned;
	soundBus.fetch[0] = hw.sound;
	arcZ80Map(&soundBus, 0x0100, 0x1FFF, hw.sound + 0x100, NULL);
	arcZ80Map(&soundBus, 0x4000, 0x7FFF, board.soundRam, board.soundRam);
	inderVideoWire(&board.video, BASE_HERTZ, 100, strcmp(arcGame.set->machine, "hamboy") ? 8 : 4, asked);

	arcOutput.width = INDER_WIDTH, arcOutput.height = INDER_HEIGHT;
	arcOutput.frameRate = INDER_HERTZ / 12.0 / (212 * 262);
	arcOutput.soundRate = (double) SOUND_HERTZ / STEPS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, RAM, 0x000000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video.vram, 2 * INDER_VRAM, 0 };
	arcWatched[2] = (struct ArcWork) { board.soundRam, SOUND_RAM, 0x4000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&heard);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	board.booting = 1;
	bootSet();
	bankSet();
	inderVideoPower();
	arc68kPower(&board.cpu, &bus);
	arcZ80Power(&board.sound);
	pic16c5xPower(&board.pic, &hw.pic);
	z80CtcPower(&board.ctc);
	ctcAsks();
	arcPpiReset(&board.ppi);
	arcDacPower(&board.dac);
	arcStreamSet(&heard, arcOutput.soundRate, arcOutput.soundRate, 2);  // (four voices of 0.5, a quarter of each of which is what the DAC is given)
}

static void runTo(int64_t ticks) {
	int64_t const slice = arcMameLike ? SLICE : LONG_SLICE;
	while (reached < ticks) {
		reached = ticks - reached > slice ? reached + slice : ticks;
		int64_t const cycles = arcCycles(&board.clock, (uint64_t) reached);
		if (board.booting) {
			arc68kRun(&board.cpu, &bus, cycles < BOOT_CYCLES ? cycles : BOOT_CYCLES);
			if (board.cpu.clock >= BOOT_CYCLES) {
				board.booting = 0;
				bootSet();
			}
		}
		arc68kRun(&board.cpu, &bus, cycles);
		picTo((uint64_t) reached);
		inderVideoTo(reached);
		soundTo((uint64_t) reached);
	}
}

static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	reached = 0;
	uint64_t const length = (uint64_t) inderVideoFrame(runTo);
	int64_t const cycles = arcClockFrame(&board.soundClock, length);
	arcDacTo(&board.dac, STEPS_SAMPLE, cycles, &heard);
	unsigned const n = heard.count ? heard.count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&heard, sums, n);
	arcSoundFinish(sums, n);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, length));
	arcZ80Frame(&board.sound, cycles);
	z80CtcFrame(&board.ctc, (cycles + board.odd) >> 1);
	board.odd = (cycles + board.odd) & 1;
	arcDacFrame(&board.dac, cycles);
	board.pic.clock -= arcClockFrame(&board.picClock, length);
}

static void mode(void) {
}

const struct ArcBoard megaphxBoard = { "Inder's board", load, unload, power, frame, mode };

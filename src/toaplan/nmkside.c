/* Copyright (c) Mirko Buffoni, Nicola Salmoria, Bryan McPhail, David Haywood, R. Belmont, Alex Marshall, Angelo Salese, Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nmk/nmk16.cpp, nmk/nmk004.cpp and shared/seibusound.cpp (BSD-3-Clause). */

#include "nmkside.h"
#include "../nmk112.h"
#include "../tlcs90.h"

#include <stdlib.h>
#include <string.h>

enum { INNER_CRC = 0x8AE61A09, INNER = 0x2000 };  // the NMK004's own program
enum { BANK = 0x4000, BANKS = 8, SEIBU_BANK = 0x8000 };

static struct {
	struct Tlcs90 cpu;
	struct ArcClock clock;
	int64_t beat;                // when the next interrupt comes that stands for a missing chip's. INT64_MAX: none
	uint8_t ram[0x2000];         // the TMP90C840's or C841's
	struct Nmk112 parts;
	uint8_t part[2];             // what the MSM6295s reach, where there is no NMK112
	uint8_t bank;                // of the processor's ROM
	uint8_t command[2], answer;
	uint8_t holds;               // the 68000 is held in reset
	uint8_t spare;
} board;
static struct {
	struct NmkSound with;
	struct Tlcs90Bus bus;
	uint8_t* rom;                // its processor's
	uint32_t size;
	uint8_t* inner;
	uint32_t voices[2];          // how large the MSM6295s' ROMs are
	uint32_t ticks;
	bool own;                    // its processor is one of Toshiba's
} hw;

// Where the YM2203 is missing (powerinsb, powerinsc, tdragon3h) its program is the original's still. It has the chip's timer A at 716, which is 67.6
// interrupts a second at 1.5 MHz, and it goes by them. tdragon3h's board has a 7474 and a 74367 in the chip's place, which give the interrupt and what
// the program reads there; how often isn't known. Here: as often as the program asks for.
static int64_t beatLength(void) {
	return !hw.with.missing || (arcMameLike && hw.with.missing == NMK_MISSING_MUTE) ? INT64_MAX :
		arcMameLike ? hw.ticks / 120 : (int64_t) hw.ticks * (72 * (1024 - 716)) / 1500000;
}

// --- What the MSM6295s reach ---

static uint32_t place(unsigned n, uint32_t at) {
	switch (hw.with.parts) {
	case NMK_UPPER: return at < 0x20000 ? at : hw.with.from + board.part[n] * 0x20000u + (at & 0x1FFFF);
	case NMK_112: return nmk112Place(&board.parts, n, true, hw.voices[n], at);
	case NMK_LAST: return at < 0x30000 ? at : hw.with.from + board.part[n] * 0x10000u + (at & 0xFFFF);
	case NMK_HALVES: return n ? board.part[n] * 0x40000u + at : at;
	default: return at;
	}
}

static void partSet(uint64_t ticks, unsigned n, uint8_t part) {
	sideOkiTo(ticks, n);
	board.part[n] = part;
}

static void partsWrite(uint64_t ticks, unsigned at, uint8_t data) {
	sideOkiTo(ticks, at >> 2 & 1);
	nmk112Write(&board.parts, at, data);
}

// --- The TMP90C840 and TMP90C841 ---

static uint64_t ownNow(void) {
	return arcTicks(&board.clock, tlcs90Now());
}

static void ownBankSet(void) {
	tlcs90Map(&hw.bus, 0x8000, 0xBFFF, hw.rom + board.bank * BANK, NULL);
}

static uint8_t ownRead(uint32_t address) {
	if (hw.with.player == NMK_004) {
		switch (address) {
		case 0xF800: case 0xF801: return sideChipRead(ownNow(), 0, address & 1);
		case 0xF900: return sideOkiRead(ownNow(), 0);
		case 0xFA00: return sideOkiRead(ownNow(), 1);
		case 0xFB00: return board.command[0];
		default: return 0;
		}
	}
	switch (address) {
	case 0xC000: case 0xC001: return sideChipRead(ownNow(), 0, address & 1);
	case 0xC800: return sideOkiRead(ownNow(), 0);
	case 0xC808: return sideOkiRead(ownNow(), 1);
	case 0xD800: return board.command[0];
	default: return 0;
	}
}

static void ownWrite(uint32_t address, uint8_t data) {
	if (hw.with.player == NMK_004) {
		switch (address) {
		case 0xF800: case 0xF801: sideChipWrite(ownNow(), 0, address & 1, data); break;
		case 0xF900: sideOkiWrite(ownNow(), 0, data); break;
		case 0xFA00: sideOkiWrite(ownNow(), 1, data); break;
		case 0xFC00: board.answer = data; break;
		case 0xFC01: case 0xFC02: partSet(ownNow(), address - 0xFC01, data & 3); break;
		default: break;
		}
		return;
	}
	switch (address) {
	case 0xC000: case 0xC001: sideChipWrite(ownNow(), 0, address & 1, data); break;
	case 0xC800: sideOkiWrite(ownNow(), 0, data); break;
	case 0xC808: sideOkiWrite(ownNow(), 1, data); break;
	case 0xC810: case 0xC811: case 0xC812: case 0xC813: case 0xC814: case 0xC815: case 0xC816: case 0xC817:
		partsWrite(ownNow(), address & 7, data);
		break;
	case 0xD000: board.bank = data & (BANKS - 1); ownBankSet(); break;
	case 0xD800: board.answer = data; break;
	default: break;
	}
}

static void ownOut(unsigned port, uint8_t data) {
	if (hw.with.player == NMK_004 && port == 4) {
		board.holds = data & 1;
	}
}

static void ownEvent(int64_t now) {
	sideLook(arcTicks(&board.clock, now));
}

static void chipAsks(bool asks, int64_t next) {
	tlcs90Set(&board.cpu, TLCS90_INT0, asks);
	board.cpu.event = asks || next == INT64_MAX ? INT64_MAX : arcCycles(&board.clock, (uint64_t) next) + 1;
}

// --- The Z80s ---

static void bankSet(void) {
	if (hw.with.player == NMK_SEIBU) {
		// 64 KB, or two parts of the second 64 KB; the program's first 8 KB are always the same
		uint32_t const at = hw.size > 0x10000 ? 0x10000u + (board.bank & 1) * SEIBU_BANK : 0x8000;
		arcZ80Map(&sideBus, 0x8000, 0xFFFF, hw.rom + at, NULL);
	} else if (hw.with.player == NMK_Z80_112 || hw.with.player == NMK_Z80_PORTS) {
		arcZ80Map(&sideBus, 0x8000, 0xBFFF, hw.rom + board.bank * BANK, NULL);
	}
}

static uint8_t memoryRead(uint16_t address) {
	uint64_t const now = sideNow();
	switch (hw.with.player) {
	case NMK_Z80_BANKS: return address == 0xF000 ? sideTake() : address == 0xF400 ? sideOkiRead(now, 0) : address == 0xF500 ? sideOkiRead(now, 1) : 0;
	case NMK_Z80_112: return address == 0xF000 ? sideTake() : 0;
	case NMK_Z80_PLAIN: return address == 0xE000 ? sideTake() : 0;
	case NMK_Z80_ONE: return address == 0x9800 ? sideOkiRead(now, 0) : address == 0xA000 ? sideTake() : 0;
	case NMK_Z80_2151:
		return address == 0xF800 ? sideTake() : (address & 0xFFFE) == 0xF808 ? sideChipRead(now, 0, address & 1) : address == 0xF80A ? sideOkiRead(now, 0) : 0;
	case NMK_Z80_TWO: return address == 0xFFF0 ? sideTake() : address == 0xFFF8 ? sideOkiRead(now, 1) : address == 0xFFFA ? sideOkiRead(now, 0) : sideRam[address & 0xFFF];
	case NMK_SEIBU:
		switch (address) {
		case 0x4008: case 0x4009: return sideChipRead(now, 0, address & 1);
		case 0x4010: case 0x4011: return board.command[address & 1];
		case 0x4013: return 0xFF;     // (coins: not used)
		case 0x6000: return sideOkiRead(now, 0);
		default: return 0;            // (4012: the 68000 hasn't taken an answer: it never does)
		}
	default: return 0;
	}
}

static void banksWrite(uint64_t now, uint16_t address, uint8_t data) {
	switch (address) {
	case 0xF000: sideAnswer(data); break;
	case 0xF400: case 0xF500: sideOkiWrite(now, address >> 8 & 1, data); break;
	case 0xF600: case 0xF700:
		if ((data & 3) != 3) {
			partSet(now, address >> 8 & 1, data & 3);
		}
		break;
	default: break;
	}
}

static void seibuWrite(uint64_t now, uint16_t address, uint8_t data) {
	switch (address) {
	case 0x4001: case 0x4003: sideServed(true); break;
	case 0x4002: sideServed(false); break;
	case 0x4007: board.bank = data & 1; bankSet(); break;
	case 0x4008: case 0x4009: sideChipWrite(now, 0, address & 1, data); break;
	case 0x6000: sideOkiWrite(now, 0, data); break;
	default: break;
	}
}

static void memoryWrite(uint16_t address, uint8_t data) {
	uint64_t const now = sideNow();
	switch (hw.with.player) {
	case NMK_Z80_BANKS: banksWrite(now, address, data); break;
	case NMK_Z80_112:
		if (address == 0xE001) {
			board.bank = data & (BANKS - 1);
			bankSet();
		} else if (address == 0xF000) {
			sideAnswer(data);
		}
		break;
	case NMK_Z80_ONE:
		if (address == 0x9000) {
			partSet(now, 0, data & 3);
		} else if (address == 0x9800) {
			sideOkiWrite(now, 0, data);
		}
		break;
	case NMK_Z80_2151:
		if ((address & 0xFFFE) == 0xF808) {
			sideChipWrite(now, 0, address & 1, data);
		} else if (address == 0xF80A) {
			sideOkiWrite(now, 0, data);
		}
		break;
	case NMK_Z80_TWO:
		if (address == 0xFFF2) {
			if (data >= 0xFE) {
				partSet(now, 1, data & 1);
			}
		} else if (address == 0xFFF8 || address == 0xFFFA) {
			sideOkiWrite(now, address == 0xFFF8, data);
		} else if (address >= 0xFF00) {
			sideRam[address & 0xFFF] = data;
		}
		break;
	case NMK_SEIBU: seibuWrite(now, address, data); break;
	default: break;
	}
}

static uint8_t portRead(uint16_t port) {
	unsigned const at = port & 0xFF;
	if (hw.with.player == NMK_Z80_PORTS) {
		return (at & 0xFE) == 2 ? sideChipRead(sideNow(), 0, at & 1) : at == 6 ? sideTake() : 0;
	}
	if (at < 2) {
		return hw.with.missing ? !at : sideChipRead(sideNow(), 0, at);  // (its place reads 1: timer A has run out, and the chip isn't busy)
	}
	return at == 0x80 ? sideOkiRead(sideNow(), 0) : at == 0x88 ? sideOkiRead(sideNow(), 1) : 0;
}

static void portWrite(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF;
	if (hw.with.player == NMK_Z80_PORTS) {
		if (!at) {
			board.bank = data & (BANKS - 1);
			bankSet();
		} else if ((at & 0xFE) == 2) {
			sideChipWrite(sideNow(), 0, at & 1, data);
		} else if (at == 6) {
			sideAnswer(data);
		}
	} else if (at < 2) {
		sideChipWrite(sideNow(), 0, at, data);
	} else if (at == 0x80 || at == 0x88) {
		sideOkiWrite(sideNow(), at >> 3 & 1, data);
	} else if ((at & 0xF8) == 0x90) {
		partsWrite(sideNow(), at & 7, data);
	}
}

// Its ROM from 0 to `end`, and its RAM from `ram` to `ramEnd`
static void z80Map(uint32_t end, uint16_t ram, uint16_t ramEnd) {
	arcZ80Map(&sideBus, 0x0000, (uint16_t) (end - 1), hw.rom, NULL);
	arcZ80Map(&sideBus, ram, ramEnd, sideRam, sideRam);
}

// --- For the 68000 ---

void nmkSideTo(uint64_t ticks) {
	if (hw.own) {
		tlcs90Run(&board.cpu, &hw.bus, arcCycles(&board.clock, ticks));
		return;
	}
	while (board.beat <= (int64_t) ticks) {
		sideAsk((uint64_t) board.beat);
		board.beat += beatLength();
	}
	sideTo(ticks);
}

void nmkSideCommand(uint64_t ticks, uint16_t data, uint16_t mask) {
	nmkSideTo(ticks);
	for (unsigned n = 0; n < 2; n++) {
		board.command[n] = mask >> 8 * n & 1 ? (uint8_t) (data >> 8 * n) : board.command[n];
	}
	if (!hw.own && (mask & 0xFF || hw.with.player == NMK_SEIBU)) {
		sideCommand(ticks, (uint8_t) data);
	}
}

uint8_t nmkSideAnswered(uint64_t ticks) {
	nmkSideTo(ticks);
	return hw.own ? board.answer : sideAnswered(ticks);
}

void nmkSideKeep(uint64_t ticks, bool on) {
	if (hw.with.player == NMK_004) {
		nmkSideTo(ticks);
		tlcs90Set(&board.cpu, TLCS90_NMI, on);
	}
}

bool nmkSideHolds(void) {
	return board.holds;
}

void nmkSideHold(uint64_t ticks, bool held) {
	if (!hw.own && hw.with.clock) {
		sideHold(ticks, held);
	}
}

void nmkSidePart(uint64_t ticks, unsigned at, uint8_t data) {
	if (hw.with.parts == NMK_112) {
		partsWrite(ticks, at, data);
	} else {
		partSet(ticks, 0, data & (hw.with.parts == NMK_LAST ? 7 : 3));
	}
}

// --- All of it ---

static void clockSet(void) {
	board.clock.hertz = hw.with.clock, board.clock.base = hw.ticks;
}

bool nmkSideNeedsRom(const struct NmkSound* s) {
	uint8_t* const rom = s->player == NMK_004 ? arcChipFile("nmk004", INNER_CRC, INNER) : NULL;
	free(rom);
	return s->player == NMK_004 && !rom;
}

static bool ownLoad(void) {
	memset(&hw.bus, 0, sizeof(hw.bus));
	hw.bus.readOther = ownRead, hw.bus.writeOther = ownWrite, hw.bus.out = ownOut, hw.bus.event = ownEvent;
	if (hw.with.player == NMK_004) {
		hw.inner = arcChipFile("nmk004", INNER_CRC, INNER);
		if (!hw.inner || hw.size < 0xF000) {
			return false;
		}
		tlcs90Map(&hw.bus, 0x0000, INNER - 1, hw.inner, NULL);
		tlcs90Map(&hw.bus, INNER, 0xEFFF, hw.rom + INNER, NULL);
		tlcs90Map(&hw.bus, 0xF000, 0xF7FF, board.ram, board.ram);
	} else {
		if (hw.size < BANKS * BANK) {
			return false;
		}
		tlcs90Map(&hw.bus, 0x0000, 0x7FFF, hw.rom, NULL);
		tlcs90Map(&hw.bus, 0xE000, 0xFFFF, board.ram, board.ram);
	}
	return true;
}

static bool z80Load(void) {
	static const uint32_t least[] = { [NMK_Z80_BANKS] = 0xC000, [NMK_Z80_112] = BANKS * BANK, [NMK_Z80_PLAIN] = 0xC000, [NMK_Z80_ONE] = 0x8000,
		[NMK_Z80_2151] = 0xF000, [NMK_Z80_TWO] = 0xF000, [NMK_Z80_PORTS] = BANKS * BANK, [NMK_SEIBU] = 0x10000 };
	if (hw.size < least[hw.with.player]) {
		return false;
	}
	switch (hw.with.player) {
	case NMK_Z80_BANKS: z80Map(0xC000, 0xC000, 0xC7FF); break;
	case NMK_Z80_112: z80Map(0x8000, 0xC000, 0xDFFF); break;
	case NMK_Z80_PLAIN: z80Map(0xC000, 0xC000, 0xDFFF); break;
	case NMK_Z80_ONE: z80Map(0x8000, 0x8000, 0x87FF); break;
	case NMK_Z80_2151: z80Map(0xF000, 0xF000, 0xF7FF); break;
	case NMK_Z80_TWO:
		z80Map(0xF000, 0xF000, 0xF7FF);
		arcZ80Map(&sideBus, 0xF800, 0xFEFF, sideRam + 0x800, sideRam + 0x800);
		break;
	case NMK_Z80_PORTS: z80Map(0x8000, 0xC000, 0xDFFF); break;
	default: z80Map(0x2000, 0x2000, 0x27FF); break;
	}
	sideBus.readOther = memoryRead, sideBus.writeOther = memoryWrite, sideBus.in = portRead, sideBus.out = portWrite;
	return true;
}

bool nmkSideLoad(const struct NmkSound* s, uint32_t ticks) {
	bool const own = s->player == NMK_004 || s->player == NMK_90841;
	struct ArcMemory* const rom = s->player == NMK_68000 ? NULL : arcMemory(s->player == NMK_004 ? "nmk004" : "audiocpu");
	memset(&hw, 0, sizeof(hw));
	hw.with = *s, hw.ticks = ticks, hw.own = own;
	hw.rom = rom ? rom->data : NULL, hw.size = rom ? (uint32_t) rom->size : 0;
	struct Side side = { .ticks = ticks, .hertz = own ? 0 : s->clock, .chip = s->chip, .chips = s->chip != SIDE_NO_CHIP, .asks = !own, .chipHertz = s->chipClock,
		.gain = s->gain, .psgGain = s->psgGain, .place = s->parts ? place : NULL, .line = own ? chipAsks : NULL };
	side.latch = s->player == NMK_SEIBU ? SIDE_SEIBU : s->player == NMK_Z80_PORTS ? SIDE_NMI :
		s->player == NMK_Z80_ONE || s->player == NMK_Z80_2151 || s->player == NMK_Z80_TWO ? SIDE_INT : SIDE_PLAIN;
	for (unsigned n = 0; n < 2; n++) {
		const struct ArcMemory* const voice = s->voices[n] ? arcMemory(s->voices[n]) : NULL;
		hw.voices[n] = voice ? (uint32_t) voice->size : 0;
		side.oki[n] = (struct SideOki) { s->voices[n], s->voiceClock, s->fast, s->voiceGain };
	}
	if (!sideLoad(&side) || (s->player != NMK_68000 && !(own ? ownLoad() : z80Load()))) {
		return false;
	}
	arcStatePart(&board, sizeof(board), NULL);
	return true;
}

void nmkSideUnload(void) {
	free(hw.inner);
	memset(&hw, 0, sizeof(hw));
}

void nmkSidePower(void) {
	memset(&board, 0, sizeof(board));
	board.command[0] = board.command[1] = hw.with.player == NMK_004 ? 0xFF : 0;
	board.answer = hw.with.player == NMK_004 ? 0xFF : 0;
	clockSet();
	tlcs90Power(&board.cpu);
	board.beat = beatLength();
	if (hw.with.player == NMK_90841) {
		ownBankSet();
	}
	sidePower();
	bankSet();
}

void nmkSideLoaded(void) {
	board.clock.rest %= hw.ticks;
	clockSet();
	board.bank &= BANKS - 1, board.holds &= 1;
	int64_t const length = beatLength();
	board.beat = length == INT64_MAX ? length : board.beat < 0 || board.beat > length ? length : board.beat;
	if (hw.own) {
		tlcs90Loaded(&board.cpu);
	}
	if (hw.with.player == NMK_90841) {
		ownBankSet();
	}
	sideLoaded();
	bankSet();
}

unsigned nmkSideFrame(uint32_t ticks, int32_t* sums) {
	nmkSideTo(ticks);
	unsigned const n = sideFrame(ticks, sums);
	if (hw.own) {
		tlcs90Frame(&board.cpu, arcClockFrame(&board.clock, ticks));
	}
	board.beat -= board.beat == INT64_MAX ? 0 : ticks;
	return n;
}

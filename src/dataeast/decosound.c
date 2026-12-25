/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * How the parts are wired: after MAME's dataeast/dec0.cpp and dataeast/cninja.cpp (BSD-3-Clause). */

#include "decosound.h"
#include "../msm5205.h"
#include "../ym2203.h"
#include "../ym3526.h"
#include "../ym3812.h"
#include "fmtimers.h"
#include "../slices.h"
#include "msm6295.h"
#include "opm.h"

#include <string.h>

#define OPM_NAME(x) decoOpm##x
#include "opm.inc"

enum { OKI_SIZE = 0x40000, OPM_CLOCKS = 64, VOICE_CLOCKS = 48, VOICE_TAKES = 30, SLOW_OPN = 2500000, PLAIN_RATE = 48000, RAM_SIZE = 0x2000, FULL = 256 };
struct Samples {
	const uint8_t* rom;
	uint32_t size, from, fixed;
};
static inline uint8_t okiByte(const struct Samples* m, uint32_t at) {
	uint32_t const place = at < m->fixed ? at : m->from + at;
	return place < m->size ? m->rom[place] : 0;
}
#define MSM6295_NAME(x) decoOki##x
#define MSM6295_BUS const struct Samples
#define MSM6295_ROM(m, s, a) okiByte((m), (a))
#include "msm6295.inc"

enum { ASKS_OPN = 1, ASKS_OPL = 2, ASKS_OPM = 4, ASKS_VOICE = 8, ASKS_LATCH = 16 };
enum Clocked { CPU, OPN, OPL, OPM, OKI, VOICE = OKI + DECO_OKIS, CLOCKS };

static struct {
	struct Arc6502 m6502;
	struct Arc6280 huc;
	struct ArcZ80 z80;
	struct Arc6809 m6809;
	struct ArcClock clock[CLOCKS];
	struct Ym2203 opn[2];
	struct Ym3526 opl;
	struct Ym3812 opl2;
	struct Opm opm;
	struct Msm6295 oki[DECO_OKIS];
	struct Msm5205 msm;
	struct FmTimers opnTimers, oplTimers;  // on MAME's terms, in the mode for comparisons
	int64_t opmAt, okiAt[DECO_OKIS];  // how far they have run, in their clocks
	int64_t voiceAt;                  // when the MSM5205 takes its next half byte, in its own
	uint32_t okiFrom[DECO_OKIS];      // where in its samples an MSM6295 reads from
	uint32_t rest;                    // the pairs of a frame where no chip's rate is the output's
	uint8_t ram[RAM_SIZE];
	uint8_t latch, pending;
	uint8_t asks;                     // who asks for the interrupt
	uint8_t voice, second;            // the byte for the MSM5205, and whether its lower half is next. (Of the late kind: bit 0 for the upper, bit 1
	                                  // when it is about to be taken.)
	uint8_t silent, voiceAsks;
	uint8_t spare;
	uint16_t level[DECO_OKIS + 1][2];  // of 256, how loud each MSM6295 and the YM2151 are on each side
} side;
static struct DecoSound set;
static struct Samples samples[DECO_OKIS];
static struct Arc6502Bus bus6502;
static struct Arc6280Bus bus6280;
static struct ArcZ80Bus busZ80;
static struct Arc6809Bus bus6809;
static struct ArcStream fm[2], psg[2], opl, opm, oki[DECO_OKIS], voice;
static uint64_t base;
static bool inside;  // the processor runs, so that a Z80's time is with it
static bool runs;    // a 6809, just now

// --- The time ---

static int64_t cpuNow(void) {
	return set.cpu == DECO_6502 ? side.m6502.clock : set.cpu == DECO_6280 ? side.huc.cpu.clock : set.cpu == DECO_6809 ? side.m6809.clock
		: inside ? arcZ80Now() : side.z80.clock;
}

// The cycle in which the access under way begins. (The 6809 runs an instruction as a whole: here its access is taken for the last cycle of a load or a store
// with a 16-bit address.)
static int64_t busCycle(void) {
	enum { ACCESS_6809 = 4, ACCESS_Z80 = 3 };
	return cpuNow() + (set.cpu == DECO_6502 ? -1 : set.cpu == DECO_6809 ? ACCESS_6809 : set.cpu == DECO_Z80 ? -ACCESS_Z80 : 0);
}

static uint64_t ticksNow(void) {
	return arcTicks(&side.clock[CPU], cpuNow());
}

static int64_t chipNow(enum Clocked chip) {
	return arcCycles(&side.clock[chip], ticksNow());
}

// --- The chips, up to a time ---

static unsigned opns(void) {
	return !set.opn ? 0 : set.opnTwice ? 2 : 1;
}

static void opnTo(uint64_t ticks) {
	for (unsigned i = 0; i < opns(); i++) {
		ym2203To(&side.opn[i], arcCycles(&side.clock[OPN], ticks), &fm[i], &psg[i]);
	}
}

static void oplTo(uint64_t ticks) {
	int64_t const clock = arcCycles(&side.clock[OPL], ticks);
	if (set.opl2) {
		ym3812To(&side.opl2, clock, &opl);
	} else {
		ym3526To(&side.opl, clock, &opl);
	}
}

static void opmTo(uint64_t ticks) {
	static int16_t out[2 * 1024];
	int64_t const clock = arcCycles(&side.clock[OPM], ticks);
	while (side.opmAt < clock) {
		int64_t const some = clock - side.opmAt < OPM_CLOCKS * 1000 ? clock - side.opmAt : OPM_CLOCKS * 1000;
		unsigned const n = decoOpmRun(&side.opm, (uint32_t) some, out);
		for (unsigned i = 0; i < n; i++) {
			int32_t const left = set.stereo ? out[2 * i] : out[2 * i] + out[2 * i + 1], right = set.stereo ? out[2 * i + 1] : left;
			arcStreamAdd(&opm, left * side.level[DECO_OKIS][0] / FULL, right * side.level[DECO_OKIS][1] / FULL);
		}
		side.opmAt += some;
	}
}

static void okiTo(unsigned chip, uint64_t ticks) {
	static int32_t out[256];
	int64_t const clock = arcCycles(&side.clock[OKI + chip], ticks), each = decoOkiDivider(&side.oki[chip]);
	while (clock - side.okiAt[chip] >= each) {
		int64_t const due = (clock - side.okiAt[chip]) / each;
		unsigned const n = due < 256 ? (unsigned) due : 256;
		if (!decoOkiRun(&samples[chip], &side.oki[chip], out, n)) {
			memset(out, 0, n * sizeof(out[0]));
		}
		for (unsigned i = 0; i < n; i++) {
			arcStreamAdd(&oki[chip], out[i] * side.level[chip][0] / FULL, out[i] * side.level[chip][1] / FULL);
		}
		side.okiAt[chip] += n * each;
	}
}

// --- The interrupts ---

static void lines(void) {
	uint8_t const chips = side.asks & ~ASKS_LATCH;
	switch (set.cpu) {
	case DECO_6502: side.m6502.cpu.irq = side.asks; break;
	case DECO_6280:
		arc6280Line(&side.huc, HUC6280_IRQ1, side.asks & ASKS_LATCH);
		arc6280Line(&side.huc, HUC6280_IRQ2, chips);
		break;
	case DECO_Z80: side.z80.irq = side.asks != 0; break;
	case DECO_6809: {
		uint8_t const latch = side.asks & ASKS_LATCH;
		side.m6809.irq = set.chipsFast ? latch : chips, side.m6809.firq = set.chipsFast ? chips : latch;
		break;
	}
	case DECO_NOBODY: break;
	}
}

static void nmi(void) {
	switch (set.cpu) {
	case DECO_6502: side.m6502.cpu.nmi = true; break;
	case DECO_6280: side.huc.cpu.nmi = true; break;
	case DECO_Z80: side.z80.nmi = 1; break;
	case DECO_6809: arc6809Nmi(&side.m6809); break;
	case DECO_NOBODY: break;
	}
}

// MAME's timers up to a cycle of the processor. Its 6502 looks at its interrupts a cycle after an instruction's start.
static void timersTo(int64_t cycle) {
	if (arcMameLike && set.opn) {
		fmTimersTo(&side.opnTimers, false, &side.clock[CPU], &side.clock[OPN], cycle);
	}
	if (arcMameLike && set.opl) {
		fmTimersTo(&side.oplTimers, true, &side.clock[CPU], &side.clock[OPL], cycle);
	}
}

static void timersWrite(struct FmTimers* t, enum Clocked chip, unsigned port, uint8_t data) {
	if (arcMameLike) {
		int64_t const now = busCycle();
		timersTo(now);
		uint64_t const at = arcTicks(&side.clock[CPU], now + (set.cpu == DECO_6809));  // (a 6809's writes count at their ends)
		fmTimersWrite(t, chip == OPL, &side.clock[chip], side.clock[CPU].hertz, at, port, data);
	}
}

static int64_t timersNext(void) {
	int64_t const opn = set.opn && set.opnAsks ? fmTimersNext(&side.opnTimers, false, &side.clock[CPU], &side.clock[OPN]) : INT64_MAX;
	int64_t const opl = set.opl && set.oplAsks ? fmTimersNext(&side.oplTimers, true, &side.clock[CPU], &side.clock[OPL]) : INT64_MAX;
	int64_t const next = opn < opl ? opn : opl;
	return next == INT64_MAX ? next : next - (set.cpu == DECO_6502);
}

static uint64_t earlier(uint64_t a, enum Clocked chip, int64_t clock) {
	uint64_t const b = clock == INT64_MAX ? UINT64_MAX : arcTicks(&side.clock[chip], clock);
	return a < b ? a : b;
}

// After anything about a chip has changed: who asks now, and when to look again
static void pins(void) {
	uint64_t next = UINT64_MAX;
	uint8_t asks = side.asks & (ASKS_VOICE | ASKS_LATCH);
	if (arcMameLike) {
		asks |= set.opnAsks && fmTimersIrq(&side.opnTimers, false) ? ASKS_OPN : 0;
		asks |= set.oplAsks && fmTimersIrq(&side.oplTimers, true) ? ASKS_OPL : 0;
	}
	if (!arcMameLike && set.opn && set.opnAsks) {
		asks |= ym2203Irq(&side.opn[0]) ? ASKS_OPN : 0;
		next = earlier(next, OPN, ym2203Next(&side.opn[0]));
	}
	if (!arcMameLike && set.opl && set.oplAsks) {
		asks |= (set.opl2 ? ym3812Irq(&side.opl2) : ym3526Irq(&side.opl)) ? ASKS_OPL : 0;
		next = earlier(next, OPL, set.opl2 ? ym3812Next(&side.opl2) : ym3526Next(&side.opl));
	}
	if (set.opm && set.opmAsks) {
		bool const now = decoOpmIrq(&side.opm, 0);
		uint32_t const ahead = now ? UINT32_MAX : decoOpmNextIrq(&side.opm);
		asks |= now ? ASKS_OPM : 0;
		next = earlier(next, OPM, ahead == UINT32_MAX ? INT64_MAX : side.opmAt + ahead);
	}
	if (set.voice) {
		next = earlier(next, VOICE, side.voiceAt);
	}
	if (asks != side.asks) {
		side.asks = asks;
		lines();
	}
	int64_t const timers = arcMameLike ? timersNext() : INT64_MAX, others = next == UINT64_MAX ? INT64_MAX : arcCycles(&side.clock[CPU], next) + 1;
	int64_t const event = timers < others ? timers : others;
	if (runs && event < side.m6502.event) {
		arc6809Stop();                 // (it has no event of its own: decoSoundTo runs it from one to the next)
	}
	side.m6502.event = side.huc.event = side.z80.event = event;
}

static void voiceLate(void) {
	enum { UPPER = 1, SOON = 2 };
	if (!(side.second & SOON)) {
		side.second = (side.second ^ UPPER) | SOON;
		if (side.second & UPPER && side.voiceAsks) {
			side.asks |= ASKS_VOICE;
			lines();
		}
		side.voiceAt += VOICE_TAKES;
		return;
	}
	int32_t level = 0;
	side.second &= UPPER;
	if (side.silent) {
		msm5205Reset(&side.msm);
	} else {
		level = msm5205Next(&side.msm, side.second & UPPER ? side.voice >> 4 : side.voice & 15);
	}
	arcStreamAdd(&voice, level, level);
	side.voiceAt += VOICE_CLOCKS - VOICE_TAKES;
}

static void voiceNext(void) {
	if (set.voiceKind == DECO_VOICE_LATE) {
		voiceLate();
		return;
	}
	bool const asks = !side.second;
	int32_t level = 0;
	if (asks && side.voiceAsks) {
		side.asks |= ASKS_VOICE;
		lines();
	}
	if (side.silent) {
		msm5205Reset(&side.msm);
	} else {
		level = msm5205Next(&side.msm, side.voice >> 4);
	}
	side.voice = (uint8_t) (side.voice << 4), side.second ^= 1;
	arcStreamAdd(&voice, level, level);
	side.voiceAt += VOICE_CLOCKS;
}

static void event(int64_t now) {
	uint64_t const ticks = arcTicks(&side.clock[CPU], now);
	timersTo(now + (set.cpu == DECO_6502));
	if (!arcMameLike && set.opn && set.opnAsks) {
		opnTo(ticks);
	}
	if (!arcMameLike && set.opl && set.oplAsks) {
		oplTo(ticks);
	}
	if (set.opm && set.opmAsks) {
		opmTo(ticks);
	}
	while (set.voice && arcCycles(&side.clock[VOICE], ticks) >= side.voiceAt) {
		voiceNext();
	}
	pins();
}

static void acknowledge(void) {
	if (side.asks & ASKS_VOICE && set.voiceKind == DECO_VOICE_HOLD) {
		side.asks &= (uint8_t) ~ASKS_VOICE;
		lines();
	}
}

// --- The processor's bus ---

static enum DecoPart partAt(uint32_t address, unsigned* port) {
	for (unsigned i = 0; i < set.count; i++) {
		if (address >= set.places[i].from && address <= set.places[i].to) {
			*port = address - set.places[i].from;
			return set.places[i].part;
		}
	}
	return DECO_NOTHING;
}

// The YM2203's ports, after a write to its register 7 or one of theirs
static void opnPorts(uint8_t n, uint8_t before) {
	enum { MODES = 7, PORT_A = 14, OUTPUT_A = 0x40 };
	const uint8_t* const regs = side.opn[0].psg.regs;
	for (unsigned i = 0; i < 2; i++) {
		bool const out = regs[MODES] & OUTPUT_A << i;
		if (n == PORT_A + i ? out : n == MODES && (before ^ regs[MODES]) & OUTPUT_A << i) {
			set.ports(i, out ? regs[PORT_A + i] : 0xFF);
		}
	}
}

static uint8_t opmRead(unsigned port) {
	return port & 1 || set.opmBoth ? decoOpmStatus(&side.opm, 0) : 0xFF;
}

static void opmWrite(unsigned port, uint8_t data) {
	if (!(port & 1)) {
		decoOpmAddress(&side.opm, data);
		return;
	}
	unsigned const before = decoOpmPins(&side.opm);
	decoOpmWrite(&side.opm, data);
	unsigned const now = decoOpmPins(&side.opm);
	if (now != before && set.pins) {
		set.pins((uint8_t) now);
	}
}

static uint8_t readAt(uint32_t address) {
	unsigned port = 0;
	uint8_t data = 0;
	enum DecoPart const part = partAt(address, &port);
	switch (part) {
	case DECO_OPN: case DECO_OPN_2:
		opnTo(ticksNow());
		data = ym2203Read(&side.opn[part - DECO_OPN], port & 1, chipNow(OPN));
		if (arcMameLike && !(port & 1) && part == DECO_OPN) {
			enum { FLAGS = 3 };
			timersTo(busCycle());
			data = (uint8_t) ((data & ~FLAGS) | side.opnTimers.flags);
		}
		pins();
		break;
	case DECO_OPL:
		oplTo(ticksNow());
		data = set.opl2 ? ym3812Read(&side.opl2, port & 1) : ym3526Read(&side.opl, port & 1);
		if (arcMameLike && !(port & 1)) {
			enum { IRQ = 0x80, FIRST = 0x40, SECOND = 0x20 };
			timersTo(busCycle());
			data = (uint8_t) ((data & ~(IRQ | FIRST | SECOND)) | (fmTimersIrq(&side.oplTimers, true) ? IRQ : 0) | (side.oplTimers.flags & 1 ? FIRST : 0)
				| (side.oplTimers.flags & 2 ? SECOND : 0));
		}
		pins();
		break;
	case DECO_OPM:
		opmTo(ticksNow());
		data = opmRead(port);
		pins();
		break;
	case DECO_OKI: case DECO_OKI_2: case DECO_OKI_3:
		okiTo(part - DECO_OKI, ticksNow());
		data = decoOkiRead(&side.oki[part - DECO_OKI]);
		break;
	case DECO_LATCH:
		data = side.latch;
		decoSoundTaken();
		break;
	case DECO_WAITS:
		data = !side.pending;
		break;
	case DECO_BOARD:
		data = set.read ? set.read(address) : 0;
		break;
	default:
		break;
	}
	return data;
}

static void writeAt(uint32_t address, uint8_t data) {
	unsigned port = 0;
	enum DecoPart const part = partAt(address, &port);
	switch (part) {
	case DECO_OPN: case DECO_OPN_2:
		opnTo(ticksNow());
		{
			struct Ym2203* const opn = &side.opn[part - DECO_OPN];
			uint8_t const modes = opn->psg.regs[7];
			ym2203Write(opn, port & 1, data, chipNow(OPN));
			if (part == DECO_OPN) {
				timersWrite(&side.opnTimers, OPN, port & 1, data);
			}
			if (set.ports && port & 1 && part == DECO_OPN) {
				opnPorts(opn->address, modes);
			}
		}
		pins();
		break;
	case DECO_OPL:
		oplTo(ticksNow());
		if (set.opl2) {
			ym3812Write(&side.opl2, port & 1, data);
		} else {
			ym3526Write(&side.opl, port & 1, data);
		}
		timersWrite(&side.oplTimers, OPL, port & 1, data);
		pins();
		break;
	case DECO_OPM:
		opmTo(ticksNow());
		opmWrite(port, data);
		pins();
		break;
	case DECO_OKI: case DECO_OKI_2: case DECO_OKI_3:
		okiTo(part - DECO_OKI, ticksNow());
		decoOkiWrite(&samples[part - DECO_OKI], &side.oki[part - DECO_OKI], data);
		break;
	case DECO_VOICE:
		side.voice = data;
		if (side.asks & ASKS_VOICE && set.voiceKind != DECO_VOICE_HOLD) {
			side.asks &= (uint8_t) ~ASKS_VOICE;
			lines();
		}
		break;
	case DECO_BOARD:
		if (set.write) {
			set.write(address, data);
		}
		break;
	default:
		break;
	}
}

static uint8_t read16(uint16_t address) {
	return readAt(address);
}

static void write16(uint16_t address, uint8_t data) {
	writeAt(address, data);
}

static uint8_t in(uint16_t port) {
	return set.portsProgram ? set.program[port] : set.portMask ? readAt(0x10000u | (port & set.portMask)) : set.read ? set.read(0x10000 | port) : 0;
}

static void out(uint16_t port, uint8_t data) {
	if (set.portMask) {
		writeAt(0x10000u | (port & set.portMask), data);
	} else if (set.write) {
		set.write(0x10000 | port, data);
	}
}

// --- What the board calls ---

void decoSoundMap(uint32_t from, uint32_t to, const uint8_t* rom) {
	switch (set.cpu) {
	case DECO_6502: arc6502Map(&bus6502, from, to, rom, NULL); break;
	case DECO_6280: arc6280Map(&bus6280, from, to, rom, NULL); break;
	case DECO_Z80: arcZ80Map(&busZ80, (uint16_t) from, (uint16_t) to, rom, NULL); break;
	case DECO_6809: arc6809Map(&bus6809, from, to, rom, NULL); break;
	case DECO_NOBODY: break;
	}
}

void decoSoundPlaces(const struct DecoPlace* places, unsigned count) {
	set.places = places, set.count = count;
}

void decoSoundOkiBank(unsigned chip, uint32_t from) {
	if (side.okiFrom[chip] != from) {
		okiTo(chip, ticksNow());
		samples[chip].from = side.okiFrom[chip] = from;
	}
}

void decoSoundVoice(bool silent, bool asks) {
	side.silent = silent, side.voiceAsks = asks;
	if (!asks && side.asks & ASKS_VOICE) {
		side.asks &= (uint8_t) ~ASKS_VOICE;
		lines();
	}
}

uint8_t* decoSoundRam(void) {
	return side.ram;
}

void decoSoundShare(uint32_t from, uint32_t to, uint8_t* ram) {
	switch (set.cpu) {
	case DECO_6502: arc6502Map(&bus6502, from, to, ram, ram); break;
	case DECO_6280: arc6280Map(&bus6280, from, to, ram, ram); break;
	case DECO_Z80: arcZ80Map(&busZ80, (uint16_t) from, (uint16_t) to, ram, ram); break;
	case DECO_6809: arc6809Map(&bus6809, from, to, ram, ram); break;
	case DECO_NOBODY: break;
	}
}

void decoSoundNmi(void) {
	nmi();
}

uint64_t decoSoundNow(void) {
	return ticksNow();
}

bool decoSoundSees(uint64_t ticks) {
	return isThere(&side.clock[CPU], busCycle(), ticks, set.mameRate ? set.mameRate : 1);
}

bool decoSoundIsOver(uint64_t ticks) {
	return isOver(&side.clock[CPU], busCycle() + (set.cpu == DECO_6809), ticks, set.mameRate ? set.mameRate : 1);
}

void decoSoundTo(uint64_t ticks) {
	int64_t const until = set.mameRate && arcMameLike ? cyclesBefore(&side.clock[CPU], ticks, set.mameRate) - (set.cpu == DECO_6502)
		: arcCycles(&side.clock[CPU], ticks);
	inside = true;
	switch (set.cpu) {
	case DECO_6502: arc6502Run(&side.m6502, &bus6502, until); break;
	case DECO_6280: arc6280Run(&side.huc, &bus6280, until); break;
	case DECO_Z80: arcZ80Run(&side.z80, &busZ80, until); break;
	case DECO_6809: {
		// From one event to the next. One that comes nearer meanwhile ends the run.
		while (side.m6809.clock < until) {
			if (side.m6809.clock >= side.m6502.event) {
				event(side.m6809.clock);
			}
			runs = true;
			arc6809Run(&side.m6809, &bus6809, side.m6502.event < until ? side.m6502.event : until);
			runs = false;
		}
		break;
	}
	case DECO_NOBODY: break;
	}
	inside = false;
}

void decoSoundLatch(uint64_t ticks, uint8_t data) {
	decoSoundTo(ticks);
	side.latch = data;
	if (set.latchNmi && (!side.pending || set.latchEach)) {
		nmi();
	}
	side.pending = 1;
	if (set.latchIrq) {
		side.asks |= ASKS_LATCH;
		lines();
	}
}

uint8_t decoSoundLatched(void) {
	return side.latch;
}

void decoSoundTaken(void) {
	side.pending = 0;
	if (side.asks & ASKS_LATCH) {
		side.asks &= (uint8_t) ~ASKS_LATCH;
		lines();
	}
}

bool decoSoundPending(uint64_t ticks) {
	decoSoundTo(ticks);
	return side.pending;
}

void decoSoundHold(uint64_t ticks, bool held) {
	decoSoundTo(ticks);
	switch (set.cpu) {
	case DECO_6502:
		if (side.m6502.held && !held) {
			arc6502Reset(&side.m6502, &bus6502);
		}
		side.m6502.held = held;
		break;
	case DECO_6280:
		if (side.huc.held && !held) {
			arc6280Reset(&side.huc, &bus6280);
		}
		side.huc.held = held;
		break;
	case DECO_Z80:
		if (side.z80.held && !held) {
			arcZ80Reset(&side.z80);
		}
		side.z80.held = held;
		break;
	case DECO_6809:
		if (side.m6809.held && !held) {
			arc6809Reset(&side.m6809, &bus6809);
		}
		side.m6809.held = held;
		break;
	case DECO_NOBODY: break;
	}
}

uint8_t decoSoundOpmRead(uint64_t ticks, unsigned port) {
	opmTo(ticks);
	return opmRead(port);
}

void decoSoundOpmWrite(uint64_t ticks, unsigned port, uint8_t data) {
	opmTo(ticks);
	opmWrite(port, data);
}

uint8_t decoSoundOkiRead(uint64_t ticks, unsigned chip) {
	okiTo(chip, ticks);
	return decoOkiRead(&side.oki[chip]);
}

void decoSoundOkiWrite(uint64_t ticks, unsigned chip, uint8_t data) {
	okiTo(chip, ticks);
	decoOkiWrite(&samples[chip], &side.oki[chip], data);
}

void decoSoundOkiFrom(uint64_t ticks, unsigned chip, uint32_t from) {
	okiTo(chip, ticks);
	samples[chip].from = side.okiFrom[chip] = from;
}

void decoSoundLevel(uint64_t ticks, unsigned chip, unsigned left, unsigned right) {
	if (chip < DECO_OKIS) {
		okiTo(chip, ticks);
	} else {
		opmTo(ticks);
	}
	side.level[chip][0] = (uint16_t) left, side.level[chip][1] = (uint16_t) right;
}

// --- Loading, and the frame ---

static unsigned psgClocks(void) {
	return set.opn < SLOW_OPN ? SSG_SAMPLE / 2 : SSG_SAMPLE;
}

static double rateOf(void) {
	return set.opm ? (double) set.opm / OPM_CLOCKS : set.opn ? (double) set.opn / psgClocks() : set.opl ? (double) set.opl / YM3526_SAMPLE : PLAIN_RATE;
}

static uint32_t cpuHertz(void) {
	uint32_t const cycles = set.cpu == DECO_NOBODY ? 1000000 : arcMameLike && set.mameHertz ? set.mameHertz : set.hertz;
	return set.cpu == DECO_6280 ? 3 * cycles : cycles;
}

static void clocksSet(void) {
	uint32_t const hertz[CLOCKS] = { cpuHertz(), set.opn, set.opl, set.opm, set.oki[0], set.oki[1], set.oki[2], set.voice };
	for (unsigned i = 0; i < CLOCKS; i++) {
		side.clock[i].hertz = hertz[i], side.clock[i].base = base;
	}
}

static void loaded(void) {
	clocksSet();
	for (unsigned i = 0; i < CLOCKS; i++) {
		side.clock[i].rest %= base;
	}
	switch (set.cpu) {
	case DECO_6502: arc6502Loaded(&side.m6502); break;
	case DECO_6280: arc6280Loaded(&side.huc); break;
	case DECO_Z80: arcZ80Loaded(&side.z80); break;
	case DECO_6809: arc6809Loaded(&side.m6809); break;
	case DECO_NOBODY: break;
	}
	for (unsigned i = 0; i < 2; i++) {
		ym2203Loaded(&side.opn[i]);
		arcStreamLoaded(&fm[i]);
		arcStreamLoaded(&psg[i]);
	}
	ym3526Loaded(&side.opl);
	ym3812Loaded(&side.opl2);
	decoOpmLoaded(&side.opm);
	side.opmAt = side.opmAt < -200000 || side.opmAt > 200000 ? 0 : side.opmAt;
	for (unsigned i = 0; i < DECO_OKIS; i++) {
		decoOkiLoaded(&side.oki[i]);
		samples[i].from = side.okiFrom[i];
		side.okiAt[i] = side.okiAt[i] < -200000 || side.okiAt[i] > 200000 ? 0 : side.okiAt[i];
		arcStreamLoaded(&oki[i]);
	}
	msm5205Loaded(&side.msm);
	fmTimersLoaded(&side.opnTimers, &side.clock[OPN]);
	fmTimersLoaded(&side.oplTimers, &side.clock[OPL]);
	side.voiceAt = side.voiceAt < -1000 || side.voiceAt > 200000 ? 0 : side.voiceAt;
	side.rest %= (uint32_t) base;
	side.pending = side.pending != 0, side.second &= set.voiceKind == DECO_VOICE_LATE ? 3 : 1, side.silent = side.silent != 0, side.voiceAsks = side.voiceAsks != 0;
	side.asks &= 31;
	for (unsigned i = 0; i < 2 * (DECO_OKIS + 1); i++) {
		side.level[i / 2][i % 2] = side.level[i / 2][i % 2] > FULL ? FULL : side.level[i / 2][i % 2];
	}
	arcStreamLoaded(&opl);
	arcStreamLoaded(&opm);
	arcStreamLoaded(&voice);
}

void decoSoundLoad(const struct DecoSound* sound, uint64_t ticksSecond) {
	set = *sound;
	base = ticksSecond;
	memset(&bus6502, 0, sizeof(bus6502));
	memset(&bus6280, 0, sizeof(bus6280));
	memset(&busZ80, 0, sizeof(busZ80));
	memset(&bus6809, 0, sizeof(bus6809));
	bus6502.kind = set.kind, bus6502.readOther = read16, bus6502.writeOther = write16, bus6502.event = event, bus6502.acknowledge = acknowledge;
	bus6280.readOther = readAt, bus6280.writeOther = writeAt, bus6280.event = event;
	busZ80.readOther = read16, busZ80.writeOther = write16, busZ80.in = in, busZ80.out = out, busZ80.event = event;
	bus6809.readOther = read16, bus6809.writeOther = write16;
	decoSoundMap(set.programFrom, set.programTo ? set.programTo : set.cpu == DECO_Z80 && !set.programFrom ? 0x7FFF : 0xFFFF, set.program + set.programFrom);
	uint32_t const from = set.ramFrom, to = set.ramFrom + set.ramSize - 1;
	switch (set.ramSize ? set.cpu : DECO_NOBODY) {  // (a board may have all of it itself)
	case DECO_6502: arc6502Map(&bus6502, from, to, side.ram, side.ram); break;
	case DECO_6280: arc6280Map(&bus6280, from, to, side.ram, side.ram); break;
	case DECO_Z80: arcZ80Map(&busZ80, (uint16_t) from, (uint16_t) to, side.ram, side.ram); break;
	case DECO_6809: arc6809Map(&bus6809, from, to, side.ram, side.ram); break;
	case DECO_NOBODY: break;
	}
	arcStatePart(&side, sizeof(side), loaded);
	for (unsigned i = 0; i < opns(); i++) {
		arcStreamPart(&fm[i]);
		arcStreamPart(&psg[i]);
	}
	if (set.opl) {
		arcStreamPart(&opl);
	}
	if (set.opm) {
		arcStreamPart(&opm);
	}
	for (unsigned i = 0; i < DECO_OKIS; i++) {
		samples[i] = set.samples[i] ? (struct Samples) { set.samples[i]->data, (uint32_t) set.samples[i]->size, 0, set.okiFixed[i] } : (struct Samples) { NULL, 0, 0, 0 };
		if (set.oki[i]) {
			arcStreamPart(&oki[i]);
		}
	}
	if (set.voice) {
		arcStreamPart(&voice);
	}
	arcOutput.soundRate = rateOf();
}

void decoSoundPower(void) {
	double const rate = rateOf();
	memset(&side, 0, sizeof(side));
	clocksSet();
	for (unsigned i = 0; i < 2; i++) {
		ym2203Power(&side.opn[i]);
		side.opn[i].ssg.sample = (uint8_t) psgClocks();
		arcStreamSet(&fm[i], (double) set.opn / YM2203_FM, rate, set.fmGain);
		arcStreamSet(&psg[i], (double) set.opn / psgClocks(), rate, set.psgGain);
	}
	ym3526Power(&side.opl);
	ym3812Power(&side.opl2);
	decoOpmPower(&side.opm);
	decoOpmReset(&side.opm);
	msm5205Reset(&side.msm);
	arcStreamSet(&opl, (double) set.opl / YM3526_SAMPLE, rate, set.oplGain);
	arcStreamSet(&opm, (double) set.opm / OPM_CLOCKS, rate, set.opmGain);
	arcStreamSet(&voice, (double) set.voice / VOICE_CLOCKS, rate, set.voiceGain * 8);
	for (unsigned i = 0; i < DECO_OKIS; i++) {
		decoOkiPower(&side.oki[i], !set.okiLow);
		samples[i].from = 0;
		arcStreamSet(&oki[i], (double) set.oki[i] / decoOkiDivider(&side.oki[i]), rate, set.okiGain[i] * 16);
	}
	side.voiceAt = VOICE_CLOCKS, side.voiceAsks = 1;
	for (unsigned i = 0; i < 2 * (DECO_OKIS + 1); i++) {
		side.level[i / 2][i % 2] = FULL;
	}
	switch (set.cpu) {
	case DECO_6502: arc6502Power(&side.m6502, &bus6502); break;
	case DECO_6280:
		arc6280Power(&side.huc, &bus6280);
		side.huc.slow = arcMameLike && set.mameSlow ? set.mameSlow : 1;
		break;
	case DECO_Z80: arcZ80Power(&side.z80); break;
	case DECO_6809: arc6809Power(&side.m6809, &bus6809); break;
	case DECO_NOBODY: break;
	}
	pins();
}

unsigned decoSoundFrame(uint64_t ticks, int32_t* sums) {
	unsigned n;
	decoSoundTo(ticks);
	if (set.opn) {
		opnTo(ticks);
	}
	if (set.opl) {
		oplTo(ticks);
	}
	if (set.opm) {
		opmTo(ticks);
	}
	for (unsigned i = 0; i < DECO_OKIS; i++) {
		if (set.oki[i]) {
			okiTo(i, ticks);
		}
	}
	if (set.opm || set.opn || set.opl) {
		n = (set.opm ? opm.count : set.opn ? psg[0].count : opl.count) - 1;
	} else {
		uint64_t const due = ticks * PLAIN_RATE + side.rest;
		n = (unsigned) (due / base), side.rest = (uint32_t) (due % base);
	}
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < opns(); i++) {
		arcStreamMix(&fm[i], sums, n);
		arcStreamMix(&psg[i], sums, n);
	}
	if (set.opl) {
		arcStreamMix(&opl, sums, n);
	}
	if (set.opm) {
		arcStreamMix(&opm, sums, n);
	}
	for (unsigned i = 0; i < DECO_OKIS; i++) {
		if (set.oki[i]) {
			arcStreamMix(&oki[i], sums, n);
		}
	}
	if (set.voice) {
		arcStreamMix(&voice, sums, n);
	}

	int64_t passed[CLOCKS];
	for (unsigned i = 0; i < CLOCKS; i++) {
		passed[i] = arcClockFrame(&side.clock[i], ticks);
	}
	switch (set.cpu) {
	case DECO_6502: arc6502Frame(&side.m6502, passed[CPU]); break;
	case DECO_6280: arc6280Frame(&side.huc, passed[CPU]); break;
	case DECO_Z80: arcZ80Frame(&side.z80, passed[CPU]); break;
	case DECO_6809: side.m6809.clock -= passed[CPU]; break;
	case DECO_NOBODY: break;
	}
	if (arcMameLike) {
		fmTimersFrame(&side.opnTimers, ticks, passed[OPN]);
		fmTimersFrame(&side.oplTimers, ticks, passed[OPL]);
	}
	for (unsigned i = 0; i < opns(); i++) {
		ym2203Frame(&side.opn[i], passed[OPN]);
	}
	if (set.opl && set.opl2) {
		ym3812Frame(&side.opl2, passed[OPL]);
	} else if (set.opl) {
		ym3526Frame(&side.opl, passed[OPL]);
	}
	side.opmAt -= passed[OPM], side.voiceAt -= passed[VOICE];
	for (unsigned i = 0; i < DECO_OKIS; i++) {
		side.okiAt[i] -= passed[OKI + i];
	}
	pins();
	return n;
}

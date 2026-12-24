/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "small.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Small small;
struct SmallHw smallHw;

enum { HELD_BY_BOARD = 1, HELD_ONCE = 2 };  // a line
enum { MCS_CLOCKS = 15, MCS_RAM = 0x80 };   // an 8039: a cycle is so many of its crystal's
enum { WAITS = 3 };                         // seconds: MAME's guess where nobody has measured the watchdog

static int running = -1;     // the processor whose instruction is being done
static uint8_t busy;         // those that are in the middle of one: that, and the ones that it was brought up by
static uint8_t wakes;        // the 68000s that another one has let out of reset, which they come out of when its turn is over
static uint64_t letGo;       // when it did
static uint64_t present;     // the time while there is none
static int64_t aim;          // how far they are to run now
static unsigned drawn;       // how many of the lines that are seen are drawn in this frame

// An 8039's pins T0 and T1 are the two ports after its own.
static uint8_t mcsIn(unsigned port) {
	uint8_t (*const in)(uint16_t) = smallHw.machine->cpus[running].in;
	return in ? in((uint16_t) port) : 0xFF;
}

static void mcsOut(unsigned port, uint8_t data) {
	void (*const out)(uint16_t, uint8_t) = smallHw.machine->cpus[running].out;
	if (out) {
		out((uint16_t) port, data);
	}
}

static uint8_t mcsRead(uint8_t at) {
	return smallHw.machine->cpus[running].read(at);
}

static void mcsWrite(uint8_t at, uint8_t data) {
	smallHw.machine->cpus[running].write(at, data);
}

static bool mcsTest(unsigned n) {
	uint8_t (*const in)(uint16_t) = smallHw.machine->cpus[running].in;
	return in && (in((uint16_t) (SMALL_T0 + n)) & 1);
}

// A 6800's memory: only reading goes by pages in its core.
static void m6800Write(uint16_t at, uint8_t data) {
	void (*const other)(uint16_t, uint8_t) = smallHw.machine->cpus[running].write;
	uint8_t* const to = smallHw.written[smallHw.slot[running]][at >> 8];
	if (to) {
		to[at & 0xFF] = data;
	} else if (other) {
		other(at, data);
	}
}

static uint8_t kindOf(unsigned cpu) {
	return smallHw.machine->cpus[cpu].kind;
}

static bool motorola(unsigned cpu) {  // (whose registers and lines Konami's own processor has too)
	return kindOf(cpu) == SMALL_6809 || kindOf(cpu) == SMALL_KONAMI1 || kindOf(cpu) == SMALL_052001;
}

static struct Arc6809Bus* bus6809Of(unsigned cpu) {
	return kindOf(cpu) == SMALL_052001 ? &smallHw.busKonami.memory : &smallHw.bus6809[cpu];
}

static struct Arc68k* m68000Of(unsigned cpu) {
	return &small.m68000[smallHw.slot[cpu]];
}

static struct Arc6801* m6800Of(unsigned cpu) {
	return &small.m6800[smallHw.slot[cpu]];
}

static void levelsSet(unsigned cpu) {
	unsigned const all = small.asks[cpu] | small.asksOnce[cpu];
	int level = 7;
	while (level && !(all >> level & 1)) {
		level--;
	}
	if (kindOf(cpu) == SMALL_68020) {
		small.m68020.irq = level;
	} else {
		arc68kIrq(m68000Of(cpu), level);
	}
}

// --- For the machines ---

const uint8_t* smallRom(unsigned cpu, uint32_t at, uint32_t size) {
	return at + size <= smallHw.romSize[cpu] ? smallHw.rom[cpu] + at : NULL;
}

void smallMap(unsigned cpu, unsigned start, unsigned end, const uint8_t* read, uint8_t* write) {
	const struct SmallHw* const h = &smallHw;
	if (kindOf(cpu) == SMALL_6800) {
		for (unsigned page = start >> 8; page <= end >> 8; page++) {
			unsigned const from = (page << 8) - start;
			smallHw.bus6800[h->slot[cpu]].pages[page] = read ? read + from : NULL, smallHw.written[h->slot[cpu]][page] = write ? write + from : NULL;
		}
		return;
	}
	if (!motorola(cpu)) {
		arcZ80Map(&smallHw.busZ80[cpu], (uint16_t) start, (uint16_t) end, read, write);
		return;
	}
	arc6809Map(bus6809Of(cpu), start, end, read, write);
	bool const encrypted = h->decoded[cpu] && read >= h->rom[cpu] && read < h->rom[cpu] + h->romSize[cpu];
	for (unsigned page = start >> 8; page <= end >> 8; page++) {
		smallHw.bus6809[cpu].opcodes[page] = encrypted ? h->decoded[cpu] + (read - h->rom[cpu]) + ((page << 8) - start) : NULL;
	}
}

void smallMap16(unsigned cpu, uint32_t start, uint32_t end, const void* read, void* write) {
	if (kindOf(cpu) == SMALL_68020) {
		arc68020Map(&smallHw.bus68020, start, end, read, write);
	} else {
		arc68kMap(&smallHw.bus68000[smallHw.slot[cpu]], start, end, read, write);
	}
}

static int64_t clockOf(unsigned cpu) {
	switch (kindOf(cpu)) {
	case SMALL_68000: return running == (int) cpu ? arc68kNow() : m68000Of(cpu)->clock;
	case SMALL_68020: return running == (int) cpu ? arc68020Now() : small.m68020.clock;
	case SMALL_Z80: return running == (int) cpu ? arcZ80Now() : small.z80[cpu].clock;
	case SMALL_8039: return small.mcs.clock;
	case SMALL_6800: return m6800Of(cpu)->clock;
	default: return small.m6809[cpu].clock;
	}
}

uint64_t smallNow(void) {
	return running < 0 ? present : arcTicks(&small.clock[running], clockOf((unsigned) running));
}

uint64_t smallCycles(unsigned cpu) {
	return small.gone[cpu] + (uint64_t) clockOf(cpu);
}

unsigned smallLine(void) {
	return (smallHw.blank + (unsigned) (smallNow() / smallHw.dots)) % smallHw.lines;
}

static bool isBusy(unsigned cpu) {
	bool found = busy >> cpu & 1;
	for (unsigned i = 0; i < SMALL_CPUS && kindOf(cpu) == SMALL_68000; i++) {  // (one 68000 can't be run from inside another)
		found |= (busy >> i & 1) && kindOf(i) == SMALL_68000;
	}
	return found;
}

static void cpuRun(unsigned cpu, int64_t until) {
	switch (kindOf(cpu)) {
	case SMALL_052001: arcKonamiRun(&small.m6809[cpu], &smallHw.busKonami, until); break;
	case SMALL_68020: arc68020Run(&small.m68020, &smallHw.bus68020, until); break;
	case SMALL_68000: arc68kRun(m68000Of(cpu), &smallHw.bus68000[smallHw.slot[cpu]], until); break;
	case SMALL_8039: arc8048Run(&small.mcs, &smallHw.bus8048, until); break;
	case SMALL_6800: arc6801Run(m6800Of(cpu), &smallHw.bus6800[smallHw.slot[cpu]], until); break;
	case SMALL_Z80: arcZ80Run(&small.z80[cpu], &smallHw.busZ80[cpu], until); break;
	default: arc6809Run(&small.m6809[cpu], &smallHw.bus6809[cpu], until); break;
	}
}

static void runStop(void) {                      // after this instruction
	switch (kindOf((unsigned) running)) {
	case SMALL_Z80: arcZ80Stop(); break;
	case SMALL_68000: arc68kStop(); break;
	case SMALL_68020: arc68020Stop(); break;
	case SMALL_6800: arc6801Stop(); break;
	case SMALL_6809: case SMALL_KONAMI1: arc6809Stop(); break;
	default: break;
	}
}

static void runTo(unsigned cpu, uint64_t ticks) {
	if (!kindOf(cpu) || isBusy(cpu)) {
		return;
	}
	if (wakes >> cpu & 1) {
		m68000Of(cpu)->clock = arcCycles(&small.clock[cpu], letGo);
		smallHold(cpu, false);
	}
	int const outer = running;
	int64_t const until = arcCycles(&small.clock[cpu], ticks);
	const struct SmallCpu* const c = &smallHw.machine->cpus[cpu];
	running = (int) cpu, busy |= 1u << cpu;
	while (c->beats && small.beat[cpu] <= until) {
		cpuRun(cpu, small.beat[cpu]);
		small.beat[cpu] += c->beats;
		c->beat();
	}
	cpuRun(cpu, until);
	running = outer, busy &= ~(1u << cpu);
}

void smallTo(unsigned cpu) {
	runTo(cpu, smallNow());
}

void smallIrq(unsigned cpu, bool on) {
	if (motorola(cpu)) {
		struct Arc6809* const p = &small.m6809[cpu];
		p->irq = (uint8_t) (on ? p->irq | HELD_BY_BOARD : 0);
	} else if (kindOf(cpu) == SMALL_8039) {
		small.mcs.irq = on;
	} else if (kindOf(cpu) == SMALL_6800) {
		arc6801Line(m6800Of(cpu), on);
	} else {
		small.level[cpu] = on, small.once[cpu] &= on;
		small.z80[cpu].irq = on || small.once[cpu];
	}
}

void smallFirq(unsigned cpu, bool on) {
	struct Arc6809* const p = &small.m6809[cpu];
	p->firq = (uint8_t) (on ? p->firq | HELD_BY_BOARD : 0);
}

void smallNmi(unsigned cpu, bool on) {
	if (on && !small.nmiLine[cpu]) {
		if (motorola(cpu)) {
			arc6809Nmi(&small.m6809[cpu]);
		} else if (kindOf(cpu) == SMALL_6800) {
			arc6801Nmi(m6800Of(cpu));
		} else {
			small.z80[cpu].nmi = !small.z80[cpu].held;
		}
	}
	small.nmiLine[cpu] = on;
}

void smallIrqOnce(unsigned cpu) {
	if (motorola(cpu)) {
		arc6809Ask(&small.m6809[cpu], HELD_ONCE, 0);
	} else {
		small.once[cpu] = 1, small.z80[cpu].irq = 1;
	}
}

void smallFirqOnce(unsigned cpu) {
	arc6809Ask(&small.m6809[cpu], 0, HELD_ONCE);
}

void smallLevel(unsigned cpu, unsigned level, bool on) {
	small.asks[cpu] = (uint8_t) (on ? small.asks[cpu] | 1u << level : small.asks[cpu] & ~(1u << level));
	small.asksOnce[cpu] &= (uint8_t) (on ? 0xFF : ~(1u << level));
	levelsSet(cpu);
}

void smallLevelOnce(unsigned cpu, unsigned level) {
	small.asksOnce[cpu] |= (uint8_t) (1u << level);
	levelsSet(cpu);
}

static void cpuReset(unsigned cpu) {
	switch (kindOf(cpu)) {
	case SMALL_68020: arc68020Reset(&small.m68020, &smallHw.bus68020); break;
	case SMALL_68000: arc68kReset(m68000Of(cpu), &smallHw.bus68000[smallHw.slot[cpu]]); break;
	case SMALL_052001: arcKonamiReset(&small.m6809[cpu], &smallHw.busKonami); break;
	case SMALL_8039:
		arc8048Reset(&small.mcs);
		small.mcs.irq = 0;
		break;
	case SMALL_6800: arc6801Reset(m6800Of(cpu), &smallHw.bus6800[smallHw.slot[cpu]]); break;
	case SMALL_Z80: arcZ80Reset(&small.z80[cpu]); break;
	default: arc6809Reset(&small.m6809[cpu], &smallHw.bus6809[cpu]); break;
	}
}

static uint8_t* heldOf(unsigned cpu) {               // whether it is in reset; the others always run
	switch (kindOf(cpu)) {
	case SMALL_68000: return &m68000Of(cpu)->held;
	case SMALL_68020: return &small.m68020.held;
	case SMALL_Z80: return &small.z80[cpu].held;
	case SMALL_6800: return &m6800Of(cpu)->held;
	default: return motorola(cpu) ? &small.m6809[cpu].held : NULL;
	}
}

void smallHold(unsigned cpu, bool held) {
	uint8_t* const now = heldOf(cpu);
	wakes &= (uint8_t) ~(1u << cpu);
	if (*now && !held) {
		if (isBusy(cpu)) {                       // (nor can one be reset from inside another)
			wakes |= (uint8_t) (1u << cpu), letGo = smallNow();
			return;
		}
		*now = 0;
		cpuReset(cpu);
	}
	*now = held;
}

void smallWatchdog(void) {
	small.watched = 1, small.blanks = 0;
	small.kicked = (int64_t) smallNow();
}

// --- The buses ---

bool smallSwitch(unsigned n, uint8_t data) {
	uint8_t const bit = (uint8_t) (1 << (n & 7));
	bool const changed = smallIsOn(n) != (data & 1);
	small.registers[SMALL_SWITCHES] ^= changed ? bit : 0;
	return changed;
}

static uint8_t nothingRead(uint16_t address) {
	(void) address;
	return 0;
}

static void nothingWrite(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static void nothingComes(int64_t now) {
	(void) now;
	small.z80[running].event = INT64_MAX;
}

static uint16_t nothingRead16(uint32_t address, uint16_t mask) {
	(void) address, (void) mask;
	return 0;
}

static void nothingWrite16(uint32_t address, uint16_t data, uint16_t mask) {
	(void) address, (void) data, (void) mask;
}

static void nothingSet(uint8_t data) {
	(void) data;
}

static void acknowledge(void) {
	small.once[running] = 0;
	small.z80[running].irq = small.level[running];
}

static void acknowledge16(int level) {
	small.asksOnce[running] &= (uint8_t) ~(1u << level);
	levelsSet((unsigned) running);
}

// --- Loading ---

static void clocksSet(void) {
	for (unsigned i = 0; i < SMALL_CPUS; i++) {
		small.clock[i].hertz = smallHw.machine->cpus[i].kind ? (uint64_t) smallHw.machine->cpus[i].hertz * (i ? 100 : arcCpuPercent) / 100 : 1;
		small.clock[i].base = (uint64_t) smallHw.hertz * (kindOf(i) == SMALL_8039 ? MCS_CLOCKS : 1);
	}
}

static void timeSet(void) {
	const struct SmallMachine* const m = smallHw.machine;
	struct SmallHw* const h = &smallHw;
	bool const mame = arcMameLike && m->mameHertz;
	uint32_t const hertz = m->hertz ? m->hertz : SMALL_HERTZ;
	unsigned const dots = m->dots ? m->dots : SMALL_DOTS;
	h->hertz = mame ? m->mameHertz : hertz;
	h->dots = !mame || !m->mameLine ? dots : small.timed && !m->mameSeen ? dots * (m->mameHertz / hertz) : m->mameLine;
	bool const other = mame && m->mameSeen && !small.timed;
	h->lines = mame && (other || !m->mameSeen) ? m->mameLines : m->lines ? m->lines : SMALL_LINES;
	h->blank = (unsigned) (m->first + (other ? m->mameSeen : m->seen)) % h->lines;
	arcOutput.frameRate = (double) h->hertz / (h->dots * h->lines);
}

void smallTimed(void) {
	small.timed = 1;
}

static void mapSet(void) {
	if (smallHw.machine->map) {
		smallHw.machine->map();
	}
}

static void stateLoaded(void) {
	const struct SmallMachine* const m = smallHw.machine;
	small.timed &= 1;
	timeSet();
	clocksSet();
	for (unsigned i = 0; i < SMALL_CPUS; i++) {
		small.clock[i].rest %= small.clock[i].base;
		small.level[i] &= 1, small.once[i] &= 1, small.nmiLine[i] &= 1;
		if (m->cpus[i].kind == SMALL_Z80) {
			arcZ80Loaded(&small.z80[i]);
		} else if (motorola(i)) {
			arc6809Loaded(&small.m6809[i]);
		} else if (m->cpus[i].kind == SMALL_68020) {
			arc68020Loaded(&small.m68020);
		}
	}
	for (unsigned i = 0; i < SMALL_68000S; i++) {
		if (smallHw.bus68000[i].readOther) {
			arc68kLoaded(&small.m68000[i]);
		}
	}
	if (smallHw.bus8048.program) {
		arc8048Loaded(&small.mcs);
	}
	for (unsigned i = 0; i < SMALL_ALARMS; i++) {
		small.alarm[i] = small.alarm[i] < 0 ? 0 : small.alarm[i];
	}
	for (unsigned i = 0; i < SMALL_CPUS; i++) {
		small.beat[i] = small.beat[i] < 0 || small.beat[i] > 0xFFFF ? 0 : small.beat[i];
		if (kindOf(i) == SMALL_6800) {
			arc6801Loaded(m6800Of(i));
		}
	}
	int64_t const frame = (int64_t) smallHw.dots * smallHw.lines;
	small.kicked = small.kicked > frame || small.kicked < -1000 * frame ? 0 : small.kicked;
	small.watched &= 1, small.late &= 1, small.odd &= 1;
	if (m->loaded) {
		m->loaded();
	}
	mapSet();
	smallSoundLoaded();
}

// The KONAMI-1 turns four bits of every opcode around, which ones by two lines of its address. After a prefix it does so with the next byte too.
bool smallDecode(unsigned cpu) {
	uint8_t* const to = smallHw.decoded[cpu] ? smallHw.decoded[cpu] : malloc(smallHw.romSize[cpu]);
	smallHw.decoded[cpu] = to;
	for (uint32_t i = 0; to && i < smallHw.romSize[cpu]; i++) {
		to[i] = (uint8_t) (smallHw.rom[cpu][i] ^ (i & 2 ? 0x80 : 0x20) ^ (i & 8 ? 0x08 : 0x02));
	}
	smallHw.bus6809[cpu].prefixed = true;
	return to != NULL;
}

static bool cpusLoad(const struct SmallMachine* m) {
	unsigned sixteens = 0, eights = 0;
	bool good = true;
	for (unsigned i = 0; i < SMALL_CPUS && m->cpus[i].kind; i++) {
		const struct SmallCpu* const c = &m->cpus[i];
		const struct ArcMemory* const rom = arcMemory(c->rom);
		if (!rom) {
			return false;
		}
		smallHw.rom[i] = rom->data, smallHw.romSize[i] = (uint32_t) rom->size;
		uint8_t (*const read)(uint16_t) = c->read ? c->read : nothingRead;
		void (*const write)(uint16_t, uint8_t) = c->write ? c->write : nothingWrite;
		bus6809Of(i)->readOther = read, bus6809Of(i)->writeOther = write;
		struct ArcZ80Bus* const b = &smallHw.busZ80[i];
		b->readOther = read, b->writeOther = write, b->in = c->in ? c->in : nothingRead, b->out = c->out ? c->out : nothingWrite;
		b->event = nothingComes, b->acknowledge = acknowledge;
		if (c->kind == SMALL_8039) {                  // (its program is outside of it, in an EPROM of its own; an 8749 has it inside)
			smallHw.bus8048 = (struct Arc8048Bus) { rom->data, (uint16_t) (rom->size < 0x1000 ? rom->size - 1 : 0xFFF), MCS_RAM - 1, mcsIn, mcsOut,
				c->read ? mcsRead : NULL, c->write ? mcsWrite : NULL, mcsTest, NULL };
		}
		if (c->kind == SMALL_68000) {
			smallHw.slot[i] = (uint8_t) sixteens++;
			struct Arc68kBus* const wide = &smallHw.bus68000[smallHw.slot[i]];
			wide->readOther = c->read16 ? c->read16 : nothingRead16, wide->writeOther = c->write16 ? c->write16 : nothingWrite16;
			wide->acknowledge = acknowledge16;
			arcWordsToHost(rom->data, rom->size);
		}
		if (c->kind == SMALL_68020) {
			smallHw.bus68020.readOther = c->read32, smallHw.bus68020.writeOther = c->write32, smallHw.bus68020.acknowledge = acknowledge16;
			arcWordsToHost(rom->data, rom->size);
		}
		if (c->kind == SMALL_052001) {
			smallHw.busKonami.lines = c->lines ? c->lines : nothingSet;
		}
		if (c->kind == SMALL_6800) {
			smallHw.slot[i] = (uint8_t) eights++;
			smallHw.bus6800[smallHw.slot[i]] = (struct Arc6801Bus) { .kind = ARC_6802, .read = read, .write = m6800Write };
		}
		good &= c->kind != SMALL_KONAMI1 || smallDecode(i);
	}
	return good;
}

bool smallLoad(const struct SmallMachine* machines, unsigned count, char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	const struct SmallMachine* m = NULL;
	for (unsigned i = 0; i < count; i++) {
		m = !strcmp(set->machine, machines[i].name) && (!machines[i].init || !strcmp(set->init, machines[i].init)) ? &machines[i] : m;
	}
	memset(&smallHw, 0, sizeof(smallHw));
	if (!m) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	struct SmallHw* const h = &smallHw;
	h->machine = m;
	memset(&small, 0, sizeof(small));
	smallMode();
	for (unsigned i = 0; i < SMALL_PORTS; i++) {
		h->port[i] = arcPort(m->ports[i] ? m->ports[i] : "");
	}
	unsigned const width = m->width * (arcMameLike && m->mameDots ? m->mameDots : 1u);
	arcWork = (struct ArcWork) { small.ram, m->ram < 0x2000 ? m->ram : 0x2000, m->ramAt };  // (or what the machine's own loading says)
	if (!konamiPictureLoad(&h->picture, m->left, m->first, (int) width, m->seen) || !cpusLoad(m)
			|| !smallSoundLoad(m->chips, m->circuit, m->soundRate, problem, size) || (m->load && !m->load())) {
		snprintf(problem, size, "This set (%s) lacks some of its ROMs", set->name);
		return false;
	}
	arcOutput.width = (int) width, arcOutput.height = m->seen;
	arcOutput.aspect = 4.0 / 3.0;
	arcStatePart(&small, offsetof(struct Small, ram) + m->ram, stateLoaded);
	return true;
}

void smallUnload(void) {
	if (smallHw.machine && smallHw.machine->unload) {
		smallHw.machine->unload();
	}
	for (unsigned i = 0; i < SMALL_CPUS; i++) {
		free(smallHw.decoded[i]);
	}
	konamiPictureFree(&smallHw.picture);
	smallSoundUnload();
	memset(&smallHw, 0, sizeof(smallHw));
}

// --- Running ---

// What the watchdog's line resets too. The memories keep what they have.
static void reset(void) {
	const struct SmallMachine* const m = smallHw.machine;
	memset(small.registers, 0, sizeof(small.registers));
	memset(small.nmiLine, 0, sizeof(small.nmiLine));
	memset(small.asks, 0, sizeof(small.asks));
	memset(small.asksOnce, 0, sizeof(small.asksOnce));
	small.watched = !m->dogWaits && (m->dog || m->dogBlanks), small.blanks = 0;
	small.kicked = (int64_t) present;
	if (m->reset) {
		m->reset();
	}
	mapSet();
	for (unsigned i = 0; i < SMALL_CPUS && m->cpus[i].kind; i++) {
		uint8_t* const held = heldOf(i);
		cpuReset(i);
		if (kindOf(i) == SMALL_68000) {
			arc68kIrq(m68000Of(i), 0);
		}
		small.m68020.irq = 0;
		if (held) {
			*held = m->cpus[i].held;
		}
	}
}

void smallPower(void) {
	static uint8_t kept[0x4000];     // what a battery holds stays
	const struct SmallMachine* const m = smallHw.machine;
	size_t const size = arcKept.size <= sizeof(kept) ? arcKept.size : 0;
	if (size) {
		memcpy(kept, arcKept.data, size);
	}
	memset(&small, 0, sizeof(small));
	if (size) {
		memcpy(arcKept.data, kept, size);
	}
	for (unsigned i = 0; i < SMALL_ALARMS; i++) {
		small.alarm[i] = SMALL_NEVER;
	}
	running = -1, busy = wakes = 0, present = 0;
	timeSet();
	clocksSet();
	smallSoundPower();
	if (m->power) {
		m->power();
	}
	mapSet();
	for (unsigned i = 0; i < SMALL_CPUS && m->cpus[i].kind; i++) {
		if (kindOf(i) == SMALL_68020) {
			arc68020Power(&small.m68020, &smallHw.bus68020);
		} else if (kindOf(i) == SMALL_68000) {
			arc68kPower(m68000Of(i), &smallHw.bus68000[smallHw.slot[i]]);
		} else if (kindOf(i) == SMALL_052001) {
			arcKonamiPower(&small.m6809[i], &smallHw.busKonami);
		} else if (motorola(i)) {
			arc6809Power(&small.m6809[i], &smallHw.bus6809[i]);
		} else if (kindOf(i) == SMALL_6800) {
			arc6801Power(m6800Of(i), &smallHw.bus6800[smallHw.slot[i]]);
		} else if (kindOf(i) == SMALL_Z80) {
			arcZ80Power(&small.z80[i]);
			small.z80[i].vector = 0xFF, small.z80[i].event = INT64_MAX;
		} else if (kindOf(i) == SMALL_8039) {
			arc8048Power(&small.mcs);
		}
	}
	for (unsigned i = 0; i < SMALL_CPUS; i++) {
		small.beat[i] = m->cpus[i].beats;
	}
	reset();
	small.late = arcMameLike;
}

// Draws what is seen up to a line, but without it
void smallDrawTo(unsigned line) {
	struct KonamiPicture* const p = &smallHw.picture;
	const struct SmallMachine* const m = smallHw.machine;
	if (line <= drawn) {
		return;
	}
	if (m->paint) {
		m->paint(arcPicture);
		drawn = m->seen;
		return;
	}
	p->turnX = smallHw.turnX, p->turnY = smallHw.turnY;
	p->from = (int) (p->turnY ? m->seen - line : drawn), p->to = (int) (p->turnY ? m->seen - drawn : line);
	if (m->colors) {
		m->colors(smallHw.colors);
	}
	if (m->shade > 0) {
		konamiShade(smallHw.colors, SMALL_COLORS, m->shade, smallHw.dark);
	}
	m->show(p);
	konamiPictureShow(p, smallHw.colors, smallHw.dark, NULL);
	drawn = line;
}

void smallDraw(void) {
	unsigned const first = smallHw.machine->first, through = (smallLine() + smallHw.lines - first) % smallHw.lines;
	smallDrawTo(through < smallHw.machine->seen ? through + 1 : drawn);  // (in the blank there is nothing to do: what is left is drawn at the frame's end)
}

void smallChange(void) {
	if (!arcMameLike) {
		smallDraw();
	}
}

static int64_t biteTime(void) {  // when the watchdog is through with waiting, if it goes by the clock
	const struct SmallMachine* const m = smallHw.machine;
	int64_t const waits = m->dog ? (int64_t) m->dog * smallHw.hertz / (m->hertz ? m->hertz : SMALL_HERTZ) : WAITS * (int64_t) smallHw.hertz;
	return small.watched && !m->dogBlanks ? small.kicked + waits : INT64_MAX;
}

static bool bites(void) {
	uint8_t const blanks = smallHw.machine->dogBlanks;
	return blanks ? small.watched && small.blanks >= blanks : (int64_t) present >= biteTime();
}

static void biteIfDue(void) {
	if (bites()) {
		smallSoundPower();
		reset();
	}
}

// The next thing that happens by itself, at a time that isn't a line's beginning: the watchdog's bite, or an alarm
static int64_t soonest(unsigned* which) {
	int64_t next = biteTime();
	*which = SMALL_ALARMS;
	for (unsigned i = 0; i < SMALL_ALARMS; i++) {
		if (small.alarm[i] < next) {
			next = small.alarm[i], *which = i;
		}
	}
	return next;
}

static void happens(unsigned which) {
	if (which == SMALL_ALARMS) {
		biteIfDue();
		return;
	}
	small.alarm[which] = SMALL_NEVER;
	if (which == SMALL_ALARM_CHIP) {
		smallSoundAlarm();
	} else {
		smallHw.machine->alarms[which]();
	}
}

void smallAlarm(unsigned n, int64_t time) {
	small.alarm[n] = time > (int64_t) present ? time : (int64_t) present;
	if (running >= 0 && small.alarm[n] < aim) {  // (whoever runs now is to go no further than that)
		runStop();
	}
}

// Whether all of them have got there: not if one has set an alarm for a time before that.
static bool allTo(uint64_t until) {
	unsigned which;
	aim = (int64_t) until;
	for (unsigned cpu = 0; cpu < SMALL_CPUS && smallHw.machine->cpus[cpu].kind; cpu++) {
		runTo(cpu, until);
		if (soonest(&which) < (int64_t) until) {
			return false;
		}
	}
	present = until;
	return true;
}

static void turnTo(uint64_t until) {
	for (;;) {
		unsigned which;
		int64_t const next = soonest(&which);
		bool const before = next < (int64_t) until;
		if (allTo(before ? (uint64_t) next : until)) {
			if (!before) {
				return;
			}
			happens(which);
		}
	}
}

void smallFrame(void) {
	const struct SmallMachine* const m = smallHw.machine;
	unsigned const turns = m->turns ? m->turns : 1;
	clocksSet();
	drawn = 0;
	small.odd ^= 1, small.blanks = (uint8_t) (small.blanks + (small.watched && !small.late));
	for (unsigned n = 0; n < smallHw.lines; n++) {
		unsigned const dots = smallHw.dots;
		uint8_t const timed = small.timed;
		present = (uint64_t) n * dots;
		biteIfDue();
		if (n || !small.late) {
			m->line((smallHw.blank + n) % smallHw.lines);
		}
		for (unsigned i = 1; i <= turns; i++) {
			turnTo((uint64_t) n * dots + i * dots / turns);
		}
		if (small.timed != timed) {  // (the blank began when it did, but beside MAME the lines since then were others)
			timeSet();
			n = (unsigned) ((present - 1) / smallHw.dots);
			turnTo((uint64_t) (n + 1) * smallHw.dots);
		}
	}
	small.late = 0;
	smallDrawTo(m->seen);

	static int32_t sums[2 * ARC_SOUND_MAX];
	memset(sums, 0, sizeof(sums));
	arcSoundFinish(sums, smallSoundFrame(present, sums));
	for (unsigned i = 0; i < SMALL_CPUS && m->cpus[i].kind; i++) {
		int64_t const cycles = arcClockFrame(&small.clock[i], present);
		small.gone[i] += (uint64_t) cycles;
		small.beat[i] -= m->cpus[i].beats ? cycles : 0;
		if (kindOf(i) == SMALL_68020) {
			arc68020Frame(&small.m68020, cycles);
		} else if (kindOf(i) == SMALL_68000) {
			arc68kFrame(m68000Of(i), cycles);
		} else if (motorola(i)) {
			small.m6809[i].clock -= cycles;
		} else if (kindOf(i) == SMALL_8039) {
			arc8048Frame(&small.mcs, cycles);
		} else if (kindOf(i) == SMALL_6800) {
			arc6801Frame(m6800Of(i), cycles);
		} else {
			arcZ80Frame(&small.z80[i], cycles);
		}
	}
	small.kicked -= (int64_t) present;
	small.kicked = small.watched ? small.kicked : 0;
	for (unsigned i = 0; i < SMALL_ALARMS; i++) {
		small.alarm[i] -= small.alarm[i] < SMALL_NEVER ? (int64_t) present : 0;
	}
	present = 0;
}

void smallMode(void) {
	timeSet();
}

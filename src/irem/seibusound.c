/* Copyright (c) Bryan McPhail, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/seibusound.cpp (BSD-3-Clause). */

#include "seibusound.h"
#include "../msm5205.h"
#include "../ym2151.h"
#include "../ym2203.h"
#include "../ym3812.h"
#include "msm6295.h"
#include "sei80bu.h"

#include <string.h>

enum { FIXED = 0x2000, BANK = 0x8000, BANKED = 0x10000, BANKS = 2, PARTS = 1 + BANKS, OKI_BANK = 0x40000 };
enum { RST_FM = 0xD7, RST_MAIN = 0xDF };       // RST 10 and RST 18
enum { TALK_BEAT = 48, TALK_TAKEN = 30 };      // the MSM5205s' clocks from nibble to nibble, and until one is taken: at the fall, and 6 later
struct Talker {
	uint32_t at, end;                          // in its ROM
	uint8_t second, playing;                   // a byte's lower nibble comes next
	uint8_t nibble, spare;
	struct Msm5205 voice;
};
static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, okiClock, talkClock;
	struct Ym2151 fm;                          // the one or the others
	struct Ym3812 opl;
	struct Ym2203 opn[2];
	struct Msm6295 oki[2];
	int64_t okiAt;                             // the clock up to which they have played
	uint8_t ram[0x800];
	uint8_t latch[2], answer[2];
	uint8_t sent, answered;                    // each side's bytes wait for the other
	uint8_t told, telling, timing;             // the main processor asks; and what the Z80 is busy with, until it says that it's done
	uint8_t bank, voices;                      // of the program, and of the samples
	uint8_t talked;                            // the MSM5205s have their nibbles, and take them next
	uint8_t masked;                            // a register's number has been written, its byte not yet
	uint8_t spare[3];
	int64_t talkAt;                            // when they do something next
	struct Talker talkers[2];
} sound;
static struct SeibuWires wires;
static struct {
	uint32_t base;
	const struct ArcMemory* samples[2];
	const uint32_t* coins;
	uint8_t data[PARTS * BANK], opcodes[PARTS * BANK];  // the program as the Z80 gets it: its lower half, and the banks of its upper one
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream fm[2], tones[2], spoken[2];
static unsigned opns, streams;                 // how many YM2203s there are, and streams of the last kind

// --- The MSM6295s ---

static inline uint8_t okiByte(const struct ArcMemory* m, uint32_t at) {
	at += sound.voices * OKI_BANK;
	return m && at < m->size ? m->data[at] : 0;
}
#define MSM6295_NAME(x) seibuOki##x
#define MSM6295_BUS const struct ArcMemory
#define MSM6295_ROM(m, s, a) okiByte((m), (a))
#include "msm6295.inc"

static void okiTo(uint64_t ticks) {
	int64_t const until = arcCycles(&sound.okiClock, ticks), each = seibuOkiDivider(&sound.oki[0]);
	for (; sound.okiAt + each <= until; sound.okiAt += each) {
		for (unsigned i = 0; i < wires.voices; i++) {
			int32_t level = 0;
			if (!seibuOkiRun(hw.samples[i], &sound.oki[i], &level, 1)) {
				level = 0;
			}
			arcStreamAdd(&spoken[i], level, level);
		}
	}
}

// --- The MSM5205s ---

static void talkTo(uint64_t ticks) {
	int64_t const until = wires.talkHertz ? arcCycles(&sound.talkClock, ticks) : 0;
	for (; wires.talkHertz && sound.talkAt <= until; sound.talkAt += sound.talked ? TALK_TAKEN : TALK_BEAT - TALK_TAKEN) {
		for (unsigned i = 0; i < 2; i++) {
			struct Talker* const t = &sound.talkers[i];
			if (sound.talked) {
				if (t->playing) {
					msm5205Next(&t->voice, t->nibble);
				} else {
					msm5205Reset(&t->voice);
				}
				int const level = t->voice.level & ~3;
				arcStreamAdd(&spoken[i], level, level);
			} else if (t->playing) {
				const struct ArcMemory* const m = hw.samples[i];
				unsigned const both = m && t->at < m->size ? m->data[t->at] : 0;
				t->nibble = (uint8_t) (t->second ? both & 15 : both >> 4);
				t->second ^= 1;
				if (!t->second && ++t->at >= t->end) {
					t->playing = 0;                // (so its last nibble is never taken)
				}
			}
		}
		sound.talked ^= 1;
	}
}

static void talkWrite(unsigned which, unsigned at, uint8_t data) {
	struct Talker* const t = &sound.talkers[which];
	talkTo(arcTicks(&sound.clock, arcZ80Now()));
	switch (at) {
	case 0x05: t->at = (uint32_t) data << 8, t->second = 0; break;
	case 0x06: t->end = (uint32_t) data << 8; break;
	default: t->playing = data == 1 || (data != 0 && t->playing); break;  // (the program sends 0, 2 and 1)
	}
}

// --- The FM chips ---

static void fmTo(int64_t clock) {
	if (wires.chip == SEIBU_YM3812) {
		ym3812To(&sound.opl, clock, &fm[0]);
	} else if (!opns) {
		ym2151ToOne(&sound.fm, clock, &fm[0]);
	}
	for (unsigned i = 0; i < opns; i++) {
		ym2203To(&sound.opn[i], clock, &fm[i], &tones[i]);
	}
}

static uint8_t fmRead(unsigned which, unsigned port, int64_t now) {
	fmTo(now);
	if (wires.chip == SEIBU_YM3812) {
		return ym3812Read(&sound.opl, port);
	}
	return !opns ? ym2151Read(&sound.fm, port, now) : which < opns ? ym2203Read(&sound.opn[which], port, now) : 0;
}

static void fmWrite(unsigned which, unsigned port, uint8_t data, int64_t now) {
	fmTo(now);
	if (wires.chip == SEIBU_YM3812) {
		ym3812Write(&sound.opl, port, data);
	} else if (!opns) {
		ym2151Write(&sound.fm, port, data);
	} else if (which < opns) {
		ym2203Write(&sound.opn[which], port, data, now);
	}
}

// --- The Z80 ---

static uint64_t nowTicks(void) {
	return arcTicks(&sound.clock, arcZ80Now());
}

static bool fmAsks(int64_t now) {
	return wires.chip == SEIBU_YM3812 ? ym3812Irq(&sound.opl) : opns ? ym2203Irq(&sound.opn[0]) : ym2151Irq(&sound.fm, now);
}

static void copiesPins(int64_t now) {            // `timing` is its NMI line, which stays until the program says that it has seen it
	bool const asks = fmAsks(now) && !sound.masked && !sound.timing;
	sound.cpu.irq = sound.told, sound.cpu.vector = 0xFF;
	sound.cpu.nmi |= asks, sound.timing |= asks;
	sound.cpu.event = ym3812Next(&sound.opl);
}

static void pins(int64_t now) {
	if (wires.copied) {
		copiesPins(now);
		return;
	}
	bool const told = sound.told && !sound.telling, timer = fmAsks(now) && !sound.timing;
	sound.cpu.irq = told || timer;
	sound.cpu.vector = told ? RST_MAIN : RST_FM;
	sound.cpu.event = wires.chip == SEIBU_YM3812 ? ym3812Next(&sound.opl) : opns ? ym2203Next(&sound.opn[0]) : ym2151Next(&sound.fm);
}

static void taken(void) {
	if (wires.copied) {
		return;
	}
	if (sound.told && !sound.telling) {
		sound.told = 0, sound.telling = 1;
	} else {
		sound.timing = 1;
	}
	pins(arcZ80Now());
}

static void event(int64_t now) {
	fmTo(now);
	pins(now);
	sound.cpu.event = sound.cpu.event <= now ? now + 1 : sound.cpu.event;
}

static uint8_t memoryRead(uint16_t at) {
	int64_t const now = arcZ80Now();
	switch (at) {
	case 0x4008: case 0x4009: {
		uint8_t const data = fmRead(0, at & 1, now);
		pins(now);
		return data;
	}
	case 0x6008: case 0x6009: return opns ? fmRead(1, at & 1, now) : 0;
	case 0x4010: case 0x4011: return sound.latch[at & 1];
	case 0x4012: return sound.answered;
	case 0x4013: return (uint8_t) *hw.coins;
	case 0x6000: case 0x6002: {
		unsigned const which = at >> 1 & 1;
		if (which < wires.voices) {
			okiTo(nowTicks());
			return seibuOkiRead(&sound.oki[which]);
		}
		return 0;
	}
	default: return wires.lock == SEIBU_WHOLE && at < BANK ? hw.data[at] : 0;
	}
}

static void map(uint16_t first, uint16_t last, uint32_t from) {
	arcZ80Map(&bus, first, last, hw.data + from, NULL);
	for (unsigned page = first >> 8; page <= last >> 8; page++, from += 0x100) {
		bus.fetch[page] = hw.opcodes + from;
	}
}

static void bankSet(void) {
	map(0x8000, 0xFFFF, (1u + sound.bank) * BANK);
}

static void memoryWrite(uint16_t at, uint8_t data) {
	int64_t const now = arcZ80Now();
	if (at == wires.bank) {
		sound.bank = data & 1;
		bankSet();
		return;
	}
	if (wires.talkHertz && ((at & 0xDFFF) == 0x4005 || (at & 0xDFFF) == 0x4006 || (at & 0xDFFF) == 0x401A)) {
		talkWrite(at >> 13 & 1, at & 0xFF, data);
		return;
	}
	switch (at) {
	case 0x4000: sound.sent = 0, sound.answered = 1; break;
	case 0x4001: case 0x4003:
		sound.telling = 0, sound.told &= !wires.copied;
		pins(now);
		break;
	case 0x4002: sound.timing = 0; pins(now); break;
	case 0x4008: case 0x4009:
		fmWrite(0, at & 1, data, now);
		sound.masked = !(at & 1);              // (a copy's NMI never comes between a register's number and its byte)
		pins(now);
		break;
	case 0x6008: case 0x6009:
		if (opns) {
			fmWrite(1, at & 1, data, now);
		}
		break;
	case 0x4018: case 0x4019: sound.answer[at & 1] = data; break;
	case 0x6000: case 0x6002: {
		unsigned const which = at >> 1 & 1;
		if (which < wires.voices) {
			okiTo(nowTicks());
			seibuOkiWrite(hw.samples[which], &sound.oki[which], data);
		}
		break;
	}
	default: break;                            // (the coins' counters, and what isn't known)
	}
}

static uint8_t portRead(uint16_t port) {
	(void) port;
	return 0;
}

static void portWrite(uint16_t port, uint8_t data) {
	if (wires.banks && !(port & 0xFF)) {
		okiTo(nowTicks());
		sound.voices = data & 1;
	}
}

// --- The board's side ---

static void clocksSet(void) {
	sound.clock.hertz = wires.hertz, sound.okiClock.hertz = wires.okiHertz;
	sound.talkClock.hertz = wires.talkHertz;
	sound.clock.base = sound.okiClock.base = sound.talkClock.base = hw.base;
}

static void loaded(void) {
	clocksSet();
	sound.clock.rest %= hw.base, sound.okiClock.rest %= hw.base, sound.talkClock.rest %= hw.base;
	arcZ80Loaded(&sound.cpu);
	ym2151Loaded(&sound.fm), ym3812Loaded(&sound.opl);
	arcStreamLoaded(&fm[0]);
	for (unsigned i = 0; i < opns; i++) {
		ym2203Loaded(&sound.opn[i]);
		arcStreamLoaded(&fm[i]), arcStreamLoaded(&tones[i]);
	}
	for (unsigned i = 0; i < 2; i++) {
		seibuOkiLoaded(&sound.oki[i]);
		msm5205Loaded(&sound.talkers[i].voice);
		sound.talkers[i].second &= 1, sound.talkers[i].playing &= 1, sound.talkers[i].nibble &= 15;
		arcStreamLoaded(&spoken[i]);
	}
	sound.talked &= 1, sound.talkAt = sound.talkAt < 0 || sound.talkAt > 2 * TALK_BEAT ? 0 : sound.talkAt;
	int64_t const late = 2 * seibuOkiDivider(&sound.oki[0]);
	sound.okiAt = sound.okiAt < -late || sound.okiAt > (int64_t) wires.okiHertz ? 0 : sound.okiAt;
	sound.masked &= 1, sound.sent &= 1, sound.answered &= 1, sound.told &= 1, sound.telling &= 1, sound.timing &= 1, sound.bank &= 1, sound.voices &= 1;
	bankSet();
}

bool seibuSoundLoad(const struct SeibuWires* w, uint32_t base) {
	const struct ArcMemory* const program = arcMemory("audiocpu");
	wires = *w;
	hw.base = base;
	hw.samples[0] = arcMemory(wires.talkHertz ? "adpcm1" : wires.voices > 1 ? "oki1" : "oki"), hw.samples[1] = arcMemory(wires.talkHertz ? "adpcm2" : "oki2");
	streams = wires.talkHertz ? 2 : wires.voices;
	hw.coins = arcPort("COIN");
	if (!program || program->size < BANKED) {
		return false;
	}
	uint32_t const banks = (uint32_t) ((program->size - BANKED) / BANK);
	memcpy(hw.data, program->data, BANK);
	for (unsigned i = 0; i < BANKS; i++) {
		memcpy(hw.data + (1 + i) * BANK, program->data + (banks ? BANKED + i % banks * BANK : BANK), BANK);
	}
	memcpy(hw.opcodes, hw.data, sizeof(hw.opcodes));
	for (unsigned i = 0; wires.lock == SEIBU_COPY && i < FIXED; i++) {
		hw.data[i] ^= 0x55;                    // (its opcodes are as they are)
	}
	if (wires.lock == SEIBU_SPLIT) {
		memcpy(hw.opcodes, hw.data + FIXED, FIXED);
	} else if (wires.lock == SEIBU_START || wires.lock == SEIBU_WHOLE) {
		sei80buDecrypt(hw.data, wires.lock == SEIBU_WHOLE ? sizeof(hw.data) : FIXED, hw.data, hw.opcodes);
	}
	for (unsigned i = 0; wires.talkHertz && i < 2; i++) {  // (their ROMs' data lines are in another order)
		struct ArcMemory* const m = (struct ArcMemory*) hw.samples[i];
		for (uint32_t at = 0; m && at < m->size; at++) {
			unsigned const d = m->data[at];
			m->data[at] = (uint8_t) ((d & 0x81) | (d & 0x20) << 1 | (d & 0x08) << 2 | (d & 0x02) << 3 | (d & 0x40) >> 3 | (d & 0x10) >> 2 | (d & 0x04) >> 1);
		}
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = memoryRead, bus.writeOther = memoryWrite, bus.in = portRead, bus.out = portWrite;
	bus.event = event, bus.acknowledge = taken;
	map(0x0000, wires.lock == SEIBU_WHOLE ? 0x3FFF : FIXED - 1, 0);
	arcZ80Map(&bus, 0x2000, 0x27FF, sound.ram, sound.ram);
	bankSet();
	opns = wires.chip == SEIBU_YM2203 ? 1 : wires.chip == SEIBU_YM2203_TWO ? 2 : 0;
	arcOutput.soundRate = (double) wires.hertz / (opns ? SSG_SAMPLE : wires.chip == SEIBU_YM3812 ? YM3812_SAMPLE : YM2151_SAMPLE);
	arcStatePart(&sound, sizeof(sound), loaded);
	arcStreamPart(&fm[0]);
	for (unsigned i = 0; i < opns; i++) {
		arcStreamPart(&tones[i]);
		if (i) {
			arcStreamPart(&fm[i]);
		}
	}
	for (unsigned i = 0; i < streams; i++) {
		arcStreamPart(&spoken[i]);
	}
	return true;
}

void seibuSoundPower(void) {
	double const rate = arcOutput.soundRate;
	memset(&sound, 0, sizeof(sound));
	clocksSet();
	arcZ80Power(&sound.cpu);
	ym2151Power(&sound.fm), ym3812Power(&sound.opl);
	arcStreamSet(&fm[0], rate, rate, wires.fm);
	for (unsigned i = 0; i < opns; i++) {
		ym2203Power(&sound.opn[i]);
		arcStreamSet(&fm[i], (double) wires.hertz / YM2203_FM, rate, wires.fm);
		arcStreamSet(&tones[i], rate, rate, wires.fm);
	}
	for (unsigned i = 0; i < 2; i++) {
		seibuOkiPower(&sound.oki[i], !wires.low);
		if (wires.talkHertz) {
			arcStreamSet(&spoken[i], (double) wires.talkHertz / TALK_BEAT, rate, wires.spoken * 8);
		} else {
			arcStreamSet(&spoken[i], (double) wires.okiHertz / seibuOkiDivider(&sound.oki[i]), rate, wires.spoken * 16);
		}
	}
	sound.talkAt = TALK_BEAT / 2;
	bankSet();
	pins(0);
}

void seibuSoundTo(uint64_t ticks) {
	arcZ80Run(&sound.cpu, &bus, arcCycles(&sound.clock, ticks));
}

uint8_t seibuSoundRead(uint64_t ticks, unsigned at) {
	seibuSoundTo(ticks);
	return at == 2 || at == 3 ? sound.answer[at & 1] : at == 5 ? sound.sent : 0xFF;
}

void seibuSoundWrite(uint64_t ticks, unsigned at, uint8_t data) {
	seibuSoundTo(ticks);
	switch (at) {
	case 0: case 1:
		sound.latch[at] = data;
		if (at && wires.copied) {
			sound.told = 1;
			pins(sound.cpu.clock);
		}
		break;
	case 4:
		sound.told = 1;
		pins(sound.cpu.clock);
		break;
	case 2: case 6: sound.answered = 0, sound.sent = 1; break;
	default: break;
	}
}

void seibuSoundFrame(uint32_t length) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	int64_t const end = arcCycles(&sound.clock, length);
	seibuSoundTo(length);
	fmTo(end);
	okiTo(length), talkTo(length);
	unsigned const n = (opns ? tones[0].count : fm[0].count) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm[0], sums, n);
	for (unsigned i = 0; i < opns; i++) {
		arcStreamMix(&tones[i], sums, n);
		if (i) {
			arcStreamMix(&fm[i], sums, n);
		}
	}
	for (unsigned i = 0; i < streams; i++) {
		arcStreamMix(&spoken[i], sums, n);
	}
	arcSoundFinish(sums, n);
	int64_t const passed = arcClockFrame(&sound.clock, length);
	arcZ80Frame(&sound.cpu, passed);
	if (wires.chip == SEIBU_YM2151) {  // (a chip that isn't there stays where it is)
		ym2151Frame(&sound.fm, passed);
	} else if (wires.chip == SEIBU_YM3812) {
		ym3812Frame(&sound.opl, passed);
	}
	for (unsigned i = 0; i < opns; i++) {
		ym2203Frame(&sound.opn[i], passed);
	}
	if (wires.voices) {
		sound.okiAt -= arcClockFrame(&sound.okiClock, length);
	}
	if (wires.talkHertz) {
		sound.talkAt -= arcClockFrame(&sound.talkClock, length);
	}
	pins(sound.cpu.clock);
}

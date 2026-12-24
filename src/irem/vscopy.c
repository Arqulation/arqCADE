/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's vsystem/pspikes.cpp (BSD-3-Clause). */

#include "vscopy.h"
#include "../sega/upd7759.h"
#include "../ym2151.h"
#include "../ym3812.h"
#include "msm6295.h"

#include <string.h>

enum { RAM = 0x800, BANK = 0x20000, RATE = 48000, SPEECH_CLOCKS = 8 };  // (clocks of the µPD7759's to a sample of ours)
static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, oplClock, speechClock;
	struct Ym2151 fm;
	struct Ym3812 opl;
	struct Upd7759 speech;
	struct Msm6295 oki;
	int64_t speechAt;                  // how far it has got, in its clocks
	uint64_t okiAt, okiRest, mixRest;  // how far it has got; and what is left of its next sample, and of the output's
	uint8_t ram[RAM];
	uint8_t latch, waits, bank;
	uint8_t spare[5];
} sound;
static struct VsCopyWires wires;
static const struct ArcMemory* rom;
static uint32_t ticksBase;
static struct ArcZ80Bus bus;
static struct ArcStream music, spoken;

// --- The MSM6295 ---

static inline uint8_t okiByte(const struct ArcMemory* m, uint32_t at) {
	at += at >= BANK && !wires.flat ? wires.firstBank + sound.bank * (uint32_t) BANK - BANK : 0;
	return at < m->size ? m->data[at] : 0;
}
#define MSM6295_NAME(x) vsCopyChip##x
#define MSM6295_BUS const struct ArcMemory
#define MSM6295_ROM(m, s, a) okiByte((m), (a))
#include "msm6295.inc"

static void okiTo(uint64_t ticks) {
	uint64_t const each = (uint64_t) vsCopyChipDivider(&sound.oki) * ticksBase;
	sound.okiRest += ticks > sound.okiAt ? (ticks - sound.okiAt) * wires.okiHertz : 0;
	sound.okiAt = ticks > sound.okiAt ? ticks : sound.okiAt;
	for (; sound.okiRest >= each; sound.okiRest -= each) {
		int32_t level;
		if (!vsCopyChipRun(rom, &sound.oki, &level, 1)) {
			level = 0;
		}
		arcStreamAdd(&spoken, level, level);
	}
}

uint8_t vsCopyOkiRead(uint64_t ticks) {
	okiTo(ticks);
	return vsCopyChipRead(&sound.oki);
}

void vsCopyOkiWrite(uint64_t ticks, uint8_t data) {
	okiTo(ticks);
	vsCopyChipWrite(rom, &sound.oki, data);
}

void vsCopyBank(uint64_t ticks, unsigned bank) {
	okiTo(ticks);
	sound.bank = bank & 3;
}

// --- The µPD7759 ---

static void speechTo(uint64_t ticks) {
	struct Upd7759Rom const own = { .data = rom->data, .size = rom->size };
	struct Upd7759* const u = &sound.speech;
	for (int64_t const clock = arcCycles(&sound.speechClock, ticks); sound.speechAt + SPEECH_CLOCKS <= clock; sound.speechAt += SPEECH_CLOCKS) {
		int32_t left = SPEECH_CLOCKS;
		while (upd7759Busy(u) && u->left <= left) {
			left -= u->left > 0 ? u->left : 0;
			upd7759StepAlone(u, &own);
		}
		u->left -= upd7759Busy(u) ? left : 0;
		int32_t const level = upd7759Busy(u) ? u->sample * 128 : 0;
		arcStreamAdd(&spoken, level, level);
	}
}

// --- The Z80 ---

static uint64_t ticksAt(int64_t cycles) {
	return arcTicks(&sound.clock, cycles);
}

static uint64_t now(void) {
	return ticksAt(arcZ80Now());
}

static void oplTo(uint64_t ticks) {
	ym3812To(&sound.opl, arcCycles(&sound.oplClock, ticks), &music);
}

static void pins(void) {
	if (wires.kind < VS_COPY_3812) {
		sound.cpu.irq = wires.kind == VS_COPY_2151 && sound.waits;
		return;
	}
	sound.cpu.irq = ym3812Irq(&sound.opl);
	sound.cpu.event = arcCycles(&sound.clock, arcTicks(&sound.oplClock, ym3812Next(&sound.opl)));
}

static void event(int64_t cycles) {
	if (wires.kind < VS_COPY_3812) {
		sound.cpu.event = INT64_MAX;
		return;
	}
	oplTo(ticksAt(cycles));
	pins();
	sound.cpu.event = sound.cpu.event <= cycles ? cycles + 1 : sound.cpu.event;
}

static uint8_t oplRead(void) {
	oplTo(now());
	return ym3812Read(&sound.opl, 0);
}

static void oplWrite(unsigned port, uint8_t data) {
	oplTo(now());
	ym3812Write(&sound.opl, port, data);
	pins();
}

static uint8_t heard(void) {  // (reading it lets the pin go)
	sound.waits = 0;
	pins();
	return sound.latch;
}

static uint8_t readOther(uint16_t at) {
	if (wires.kind == VS_COPY_3812) {
		return at == 0xF800 ? vsCopyOkiRead(now()) : at == 0xFC20 ? heard() : 0;
	}
	if (wires.kind > VS_COPY_3812) {
		return at != 0xF800 ? 0 : wires.kind == VS_COPY_SPEECH ? heard() : sound.latch;
	}
	if (wires.kind == VS_COPY_Z80) {
		return at == 0x9800 ? vsCopyOkiRead(now()) : at == 0xA000 ? heard() : 0;
	}
	if ((at & 0xFFFE) == 0xE000) {
		ym2151ToOne(&sound.fm, arcZ80Now(), &music);
		return ym2151Read(&sound.fm, at & 1, arcZ80Now());
	}
	return at == 0xE800 ? heard() : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (wires.kind == VS_COPY_Z80) {
		if (at == 0x9000 && data & 4) {
			vsCopyBank(now(), data);
		} else if (at == 0x9800) {
			vsCopyOkiWrite(now(), data);
		}
	} else if (wires.kind == VS_COPY_3812) {
		if (at == 0xF800) {
			vsCopyOkiWrite(now(), data);
		} else if ((at & 0xFFFE) == 0xF810) {
			oplWrite(at & 1, data);
		}
	} else if (wires.kind == VS_COPY_2151 && (at & 0xFFFE) == 0xE000) {
		ym2151ToOne(&sound.fm, arcZ80Now(), &music);
		ym2151Write(&sound.fm, at & 1, data);
	}
}

static uint8_t portIn(uint16_t port) {
	if (wires.kind <= VS_COPY_3812) {
		return 0;
	}
	port &= 0xFF;
	return port == 0x00 ? oplRead() : port == 0x40 && wires.kind == VS_COPY_PORTS ? vsCopyOkiRead(now()) : 0;
}

static void speechOut(bool resets, uint8_t data) {
	speechTo(now());
	if (resets) {
		upd7759Reset(&sound.speech, data & 0x80);
		return;
	}
	sound.speech.fifo = data;
	upd7759Start(&sound.speech, false);
	upd7759Start(&sound.speech, true);
}

static void portOut(uint16_t port, uint8_t data) {
	bool const speaks = wires.kind == VS_COPY_SPEECH;
	if (wires.kind <= VS_COPY_3812) {
		return;
	}
	switch (port & 0xFF) {
	case 0x00: case 0x20: oplWrite((port & 0xFF) == 0x20, data); break;
	case 0x40: case 0x80:
		if (speaks) {
			speechOut((port & 0xFF) == 0x80, data);
		} else if ((port & 0xFF) == 0x40) {
			vsCopyOkiWrite(now(), data);
		}
		break;
	case 0xC0: sound.waits &= speaks; break;
	default: break;
	}
}

// --- The board's side ---

static void clockSet(void) {
	sound.clock.hertz = wires.kind == VS_COPY_PLAIN ? 1 : wires.hertz, sound.clock.base = ticksBase;
	sound.oplClock.hertz = wires.kind < VS_COPY_3812 ? 1 : wires.fmHertz, sound.oplClock.base = ticksBase;
	sound.speechClock.hertz = UPD7759_CLOCK, sound.speechClock.base = ticksBase;
}

static void loaded(void) {
	clockSet();
	sound.clock.rest %= ticksBase, sound.oplClock.rest %= ticksBase, sound.speechClock.rest %= ticksBase;
	sound.speechAt = sound.speechAt > -SPEECH_CLOCKS && sound.speechAt <= 0 ? sound.speechAt : 0;
	sound.okiAt = 0, sound.okiRest %= (uint64_t) 165 * ticksBase, sound.mixRest %= ticksBase;
	sound.waits &= 1, sound.bank &= 3;
	arcZ80Loaded(&sound.cpu);
	ym2151Loaded(&sound.fm), ym3812Loaded(&sound.opl), upd7759Loaded(&sound.speech);
	vsCopyChipLoaded(&sound.oki);
	arcStreamLoaded(&music), arcStreamLoaded(&spoken);
	pins();
}

void vsCopyLoad(const struct VsCopyWires* w, const uint8_t* program, const struct ArcMemory* samples, uint32_t base) {
	wires = *w, rom = samples, ticksBase = base;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.event = event;
	if (wires.kind == VS_COPY_Z80) {
		arcZ80Map(&bus, 0x0000, 0x7FFF, program, NULL);
		arcZ80Map(&bus, 0x8000, 0x87FF, sound.ram, sound.ram);
	} else if (wires.kind == VS_COPY_2151) {
		arcZ80Map(&bus, 0x0000, 0xDFFF, program, NULL);
		arcZ80Map(&bus, 0xF800, 0xFFFF, sound.ram, sound.ram);
	} else if (wires.kind >= VS_COPY_3812) {
		arcZ80Map(&bus, 0x0000, 0xEFFF, program, NULL);
		arcZ80Map(&bus, 0xF000, 0xF7FF, sound.ram, sound.ram);
	}
	arcStatePart(&sound, sizeof(sound), loaded);
	arcStreamPart(&music), arcStreamPart(&spoken);
	arcOutput.soundRate = wires.kind == VS_COPY_2151 ? (double) wires.hertz / YM2151_SAMPLE
		: wires.kind >= VS_COPY_3812 ? (double) wires.fmHertz / YM3812_SAMPLE : RATE;
}

void vsCopyPower(void) {
	double const rate = arcOutput.soundRate;
	memset(&sound, 0, sizeof(sound));
	clockSet();
	arcZ80Power(&sound.cpu);
	sound.cpu.vector = 0xFF, sound.cpu.event = INT64_MAX;
	ym2151Power(&sound.fm), ym3812Power(&sound.opl), upd7759Power(&sound.speech);
	vsCopyChipPower(&sound.oki, wires.high);
	arcStreamSet(&music, rate, rate, wires.gain);
	if (wires.kind == VS_COPY_SPEECH) {
		arcStreamSet(&spoken, (double) UPD7759_CLOCK / SPEECH_CLOCKS, rate, wires.spoken);
	} else {
		arcStreamSet(&spoken, (double) wires.okiHertz / vsCopyChipDivider(&sound.oki), rate, 16 * (wires.kind >= VS_COPY_3812 ? wires.spoken : wires.gain));
	}
	pins();
}

void vsCopyTo(uint64_t ticks) {
	if (wires.kind != VS_COPY_PLAIN) {
		arcZ80Run(&sound.cpu, &bus, arcCycles(&sound.clock, ticks));
	}
}

void vsCopySend(uint64_t ticks, uint8_t data) {
	vsCopyTo(ticks);
	sound.latch = data;
	// (that pin is held down until it is heard, but on karatblzbl's board)
	sound.cpu.nmi |= wires.kind == VS_COPY_SPEECH || (wires.kind != VS_COPY_2151 && !sound.waits);
	sound.waits = 1;
	pins();
}

bool vsCopyWaits(uint64_t ticks) {
	vsCopyTo(ticks);
	return sound.waits;
}

void vsCopyFrame(uint32_t length) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	vsCopyTo(length);
	unsigned n;
	if (wires.kind == VS_COPY_2151) {
		ym2151ToOne(&sound.fm, arcCycles(&sound.clock, length), &music);
		n = music.count - 1;
		memset(sums, 0, 2 * n * sizeof(sums[0]));
		arcStreamMix(&music, sums, n);
	} else if (wires.kind >= VS_COPY_3812) {
		oplTo(length);
		if (wires.kind == VS_COPY_SPEECH) {
			speechTo(length);
		} else {
			okiTo(length);
			sound.okiAt = 0;
		}
		n = music.count - 1;
		memset(sums, 0, 2 * n * sizeof(sums[0]));
		arcStreamMix(&music, sums, n);
		arcStreamMix(&spoken, sums, n);
	} else {
		okiTo(length);
		sound.okiAt = 0;
		uint64_t const due = (uint64_t) length * RATE + sound.mixRest;
		n = (unsigned) (due / ticksBase), sound.mixRest = due % ticksBase;
		memset(sums, 0, 2 * n * sizeof(sums[0]));
		arcStreamMix(&spoken, sums, n);
	}
	arcSoundFinish(sums, n);
	if (wires.kind != VS_COPY_PLAIN) {
		int64_t const passed = arcClockFrame(&sound.clock, length);
		arcZ80Frame(&sound.cpu, passed);
		if (wires.kind == VS_COPY_2151) {
			ym2151Frame(&sound.fm, passed);
		} else if (wires.kind >= VS_COPY_3812) {
			ym3812Frame(&sound.opl, arcClockFrame(&sound.oplClock, length));
			sound.speechAt -= wires.kind == VS_COPY_SPEECH ? arcClockFrame(&sound.speechClock, length) : 0;
			pins();
		}
	}
}

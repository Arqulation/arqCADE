/* Copyright (c) Bryan McPhail, Manuel Abadia, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/thunderx.cpp, aliens.cpp, ajax.cpp, parodius.cpp and rollerg.cpp (BSD-3-Clause). */

#include "k8.h"

#include <stdio.h>
#include <string.h>

enum { CHIP_CLOCKS = 4 };  // the 051960 counts in fourths of a dot
#define KONAMI_SHADE 0.6f         // (MAME's, where nobody has looked)
enum { WATCHDOG = 177 };          // frames in 3 seconds. (MAME's guess for the 051550.)
enum { TURN = 32 };               // cycles between two looks at what is due, on boards where anything ever is

struct K8 k8;
struct K8Hw k8Hw;
static uint64_t lineStart;        // when the present line began
static unsigned frameFirst;       // and which one the frame began with

// --- Interrupts ---

static void level(uint8_t* lines, uint8_t source, bool on) {
	*lines = (uint8_t) (on ? *lines | source : *lines & ~source);
}

static void nmi(uint8_t source, bool on) {
	if (on && !(k8.nmiLines & source)) {
		arc6809Nmi(&k8.cpu);
	}
	level(&k8.nmiLines, source, on);
}

static void tilesLine(enum K052109Line which, bool on) {
	unsigned const wires = k8Hw.machine->wires;
	if (which == K052109_IRQ && (wires & K8_TILES_IRQ)) {
		level(&k8.cpu.irq, K8_BY_TILES, on);
	} else if (which == K052109_IRQ && (wires & K8_TILES_IRQ_SECOND)) {
		level(&k8.second.irq, K8_BY_TILES, on);
	} else if (which == K052109_NMI && (wires & K8_TILES_NMI)) {
		nmi(K8_BY_TILES, on);
	}
}

static void spritesLine(enum K051960Line which, bool on) {
	unsigned const wires = k8Hw.machine->wires;
	if (which == K051960_IRQ && (wires & K8_SPRITES_IRQ)) {
		level(&k8.cpu.irq, K8_BY_SPRITES, on);
	} else if (which == K051960_NMI && (wires & K8_SPRITES_NMI)) {
		nmi(K8_BY_SPRITES, on);
	}
}

// --- For the machines ---

const uint8_t* k8Rom(uint32_t at, uint32_t size) {
	return at + size <= k8Hw.programSize ? k8Hw.program + at : NULL;
}

uint64_t k8Now(void) {
	return arcTicks(&k8.clock, k8.cpu.clock + arcKonamiInto());
}

uint8_t k8ChipsRead(unsigned n) {
	if (!k8.tiles.romRead) {
		if (n >= 0x3800 && n < 0x3808) {
			return k051937Read(&k8.sprites, &k8Hw.sprites, n - 0x3800, (int64_t) k8Now() * CHIP_CLOCKS);
		}
		if (n >= 0x3C00) {
			return k051960Read(&k8.sprites, &k8Hw.sprites, n - 0x3C00);
		}
	}
	return k052109Read(&k8.tiles, &k8Hw.tiles, n);
}

void k8ChipsWrite(unsigned n, uint8_t data) {
	if (n >= 0x3800 && n < 0x3808) {
		k051937Write(&k8.sprites, &k8Hw.sprites, n - 0x3800, data);
	} else if (n >= 0x3C00) {
		k051960Write(&k8.sprites, n - 0x3C00, data);
	} else {
		k052109Write(&k8.tiles, &k8Hw.tiles, n, data);
	}
}

void k8Latch(uint8_t data) {
	konamiSoundTo(k8Now());
	konamiSoundLatch(0, data);
}

void k8LatchSecond(uint8_t data) {
	konamiSoundTo(k8Now());
	konamiSoundLatch(1, data);
}

void k8LatchAsk(uint8_t data) {
	k8Latch(data);
	konamiSoundAsk();
}

void k8SoundAsk(void) {
	konamiSoundTo(k8Now());
	konamiSoundAsk();
}

void k8Watchdog(void) {
	k8.quiet = 1;
}

unsigned k8Line(void) {
	return (frameFirst + (unsigned) (k8Now() / K8_LINE)) % k8Hw.lines;
}

void k8Due(unsigned cycles) {
	k8.waits = 1, k8.due = k8.cpu.clock + cycles;
}

void k8DueDots(unsigned dots) {
	k8.waits = 1, k8.due = arcCycles(&k8.clock, lineStart + dots);
}

void k8DueAfter(unsigned dots) {
	k8.waits = 1, k8.due += (int64_t) (dots * k8.clock.hertz / k8.clock.base);
}

void k8SecondTo(uint64_t now) {
	arc6809Run(&k8.second, &k8Hw.secondBus, arcCycles(&k8.secondClock, now));
}

// --- Loading ---

static void clocksSet(void) {
	k8.clock.hertz = (uint64_t) K8_HERTZ * arcCpuPercent / 100, k8.clock.base = K8_DOT_HERTZ;
	k8.secondClock.hertz = k8.clock.hertz, k8.secondClock.base = K8_DOT_HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	k8.clock.rest %= k8.clock.base, k8.secondClock.rest %= k8.secondClock.base;
	arc6809Loaded(&k8.cpu);
	arc6809Loaded(&k8.second);
	k052109Loaded(&k8.tiles);
	k051960Loaded(&k8.sprites);
	konamiSoundLoaded();
	k8.quiet = k8.quiet > WATCHDOG ? WATCHDOG : k8.quiet;
	k8.due = k8.due < -100000 || k8.due > 1000000 ? 0 : k8.due;
	k8.waits &= k8Hw.machine->done != NULL;
	k8Hw.machine->map();
}

static bool chipsLoad(const struct K8Machine* m) {
	struct K8Hw* const h = &k8Hw;
	h->tiles.cell = m->tile, h->tiles.line = tilesLine;
	h->sprites.cell = m->sprite, h->sprites.line = spritesLine, h->sprites.far = m->far, h->sprites.lights = m->lights;
	h->zoomed.cell = m->zoomed, h->zoomed.right = m->spritesRight, h->zoomed.up = m->spritesUp, h->zoomed.far = m->far, h->zoomed.ignored = -1;
	h->packed.cell = m->packed, h->packed.right = m->spritesRight, h->packed.up = m->spritesUp, h->packed.ignored = -1;
	h->packed.lineWidth = K8_LINE;
	bool good = !m->tilesRom || k052109Load(&h->tiles, m->tilesRom);
	good = good && (!m->spritesRom || k051960Load(&h->sprites, m->spritesRom, m->planes));
	good = good && (!m->zoomedRom || k053245Load(&h->zoomed, m->zoomedRom, m->zoomedLayout)) && (!m->packedRom || k053247Load(&h->packed, m->packedRom));
	for (unsigned i = 0; i < 2 && good; i++) {
		h->turned[i].cell = m->zoom[i], h->turned[i].bits = m->zoomBits[i], h->turned[i].halves = m->zoomHalves[i];
		h->turned[i].right = m->zoomRight, h->turned[i].down = m->zoomDown;
		good = !m->zoomRom[i] || k051316Load(&h->turned[i], m->zoomRom[i]);
	}
	return good;
}

bool k8Load(const struct K8Machine* machines, unsigned count, char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory* const second = arcMemory("sub");
	memset(&k8Hw, 0, sizeof(k8Hw));
	for (unsigned i = 0; i < count; i++) {
		k8Hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : k8Hw.machine;
	}
	const struct K8Machine* const m = k8Hw.machine;
	if (!m || !program) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	k8Hw.program = program->data, k8Hw.programSize = (uint32_t) program->size;
	k8Hw.secondProgram = second ? second->data : NULL, k8Hw.secondSize = second ? (uint32_t) second->size : 0;
	static const char* const tags[K8_PORTS] = { "P1", "P2", "P3", "P4", "SYSTEM", "DSW1", "DSW2", "DSW3",
		"IN0", "IN1", "IN2", "IN3", "IN4", "COIN", "TEST", "SERVICE", "EEPROM" };
	for (unsigned i = 0; i < K8_PORTS; i++) {
		k8Hw.port[i] = arcPort(tags[i]);
	}
	k8Hw.bus.memory.readOther = m->read, k8Hw.bus.memory.writeOther = m->write, k8Hw.bus.lines = m->lines;
	k8Hw.secondBus.readOther = m->secondRead, k8Hw.secondBus.writeOther = m->secondWrite;
	unsigned const seen = m->seen ? m->seen : K8_SEEN;
	k8Hw.first = m->seen ? m->first : K8_FIRST, k8Hw.blank = k8Hw.first + seen;
	k8Hw.lines = m->total ? m->total : K8_LINES;
	if (!konamiPictureLoad(&k8Hw.picture, m->left, (int) k8Hw.first, m->width, (int) seen) || !chipsLoad(m) || !konamiSoundLoad(m->sound, &m->roms, K8_DOT_HERTZ)
			|| (m->load && !m->load())) {
		snprintf(problem, size, "This set (%s) lacks some of its ROMs", set->name);
		return false;
	}
	if (m->mixer && !konamiMixerLoad(&k8Hw.mixer, m->mixer, &k8Hw.picture)) {  // (not every set of a board has its PROM)
		konamiMixerFree(&k8Hw.mixer);
	}
	arcOutput.width = m->width, arcOutput.height = seen;
	arcOutput.frameRate = (double) K8_DOT_HERTZ / (K8_LINE * k8Hw.lines);
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { k8.ram, 0x2000, m->ramAt };
	arcStatePart(&k8, sizeof(k8), stateLoaded);
	return true;
}

void k8Unload(void) {
	k052109Free(&k8Hw.tiles);
	k051960Free(&k8Hw.sprites);
	k053245Free(&k8Hw.zoomed);
	k053247Free(&k8Hw.packed);
	k051316Free(&k8Hw.turned[0]);
	k051316Free(&k8Hw.turned[1]);
	konamiMixerFree(&k8Hw.mixer);
	konamiPictureFree(&k8Hw.picture);
	memset(&k8Hw, 0, sizeof(k8Hw));
}

// --- Running ---

// What the watchdog's line resets too. The memories keep what they have.
static void reset(void) {
	const struct K8Machine* const m = k8Hw.machine;
	k8.bank = k8.secondBank = k8.video = k8.test = k8.waits = 0;
	memset(k8.more, 0, sizeof(k8.more));
	k8.quiet = 0;
	k051733Power(&k8.maths);
	k054000Power(&k8.boxes);
	memset(&k8.timing, 0, sizeof(k8.timing));
	memset(&k8.converter, 0, sizeof(k8.converter));
	if (m->reset) {
		m->reset();
	}
	m->map();
	if (m->own) {
		arcKonamiReset(&k8.cpu, &k8Hw.bus);
	} else {
		arc6809Reset(&k8.cpu, &k8Hw.bus.memory);
	}
	if (m->secondRead) {
		arc6809Reset(&k8.second, &k8Hw.secondBus);
	}
}

void k8Power(void) {
	const struct K8Machine* const m = k8Hw.machine;
	static uint8_t kept[0x1000];
	if (arcKept.size) {
		memcpy(kept, arcKept.data, arcKept.size);
	}
	memset(&k8, 0, sizeof(k8));
	if (arcKept.size) {
		memcpy(arcKept.data, kept, arcKept.size);
	}
	clocksSet();
	k052109Power(&k8.tiles);
	k051960Power(&k8.sprites);
	k053245Power(&k8.zoomed);
	k053247Power(&k8.packed);
	k051316Power(&k8.turned[0]);
	k051316Power(&k8.turned[1]);
	konamiSoundPower();
	m->map();
	if (m->own) {
		arcKonamiPower(&k8.cpu, &k8Hw.bus);
	} else {
		arc6809Power(&k8.cpu, &k8Hw.bus.memory);
	}
	if (m->secondRead) {
		arc6809Power(&k8.second, &k8Hw.secondBus);
	}
	reset();
	k8.late = arcMameLike;
}

void k8ShadeRed(uint32_t* colors, uint32_t* dark, uint32_t* bright) {
	for (unsigned i = 0; i < k8Hw.machine->colors; i++) {
		dark[i] = (colors[i] & 0xFFFF) | (uint32_t) ((colors[i] >> 16 & 0xFF) * 0.6) << 16;
		bright[i] = colors[i];
	}
}

static void mixedSprite(struct K051960Cell* c) {
	const struct K8Machine* const m = k8Hw.machine;
	unsigned const bits = c->color >> m->mixer->first & 7;
	m->sprite(c);
	c->under = 0, c->color |= bits * MIX_COLORS / 16;
}

void k8Mix(struct KonamiPicture* p, unsigned lines) {
	const struct KonamiMixWiring* const w = k8Hw.machine->mixer;
	struct K051960Wiring sprites = k8Hw.sprites;
	sprites.cell = mixedSprite, sprites.far = true;
	for (unsigned i = 0; i < MIX_PARTS; i++) {
		struct KonamiPicture* const part = &k8Hw.mixer.part[i];
		konamiPictureFill(part, 0);
		if (w->from[i] == MIX_SPRITES) {
			k051960Draw(&k8.sprites, &sprites, part, K051960_ALL);
		} else if (w->from[i] == MIX_TURNED) {
			k051316Draw(&k8.turned[0], &k8Hw.turned[0], part, K051316_ALL, 0);
		} else {
			k052109Draw(&k8.tiles, &k8Hw.tiles, part, w->from[i], K052109_ALL, true, 0);
		}
	}
	konamiMix(p, &k8Hw.mixer, lines);
}

static void show(void) {
	static uint32_t colors[KONAMI_COLORS], dark[KONAMI_COLORS], bright[KONAMI_COLORS];
	const struct K8Machine* const m = k8Hw.machine;
	konamiColors(m->words ? m->words : k8.colors, m->colors, colors);
	if (m->shade) {
		m->shade(colors, dark, bright);
	} else {
		konamiShade(colors, m->colors, m->dark > 0 ? m->dark : KONAMI_SHADE, dark);
		konamiShade(colors, m->colors, 1 / KONAMI_SHADE, bright);
	}
	(k8Mixing() ? m->mixed : m->show)(&k8Hw.picture);
	konamiPictureShow(&k8Hw.picture, colors, dark, bright);
}

static void firstTo(int64_t cycles) {
	const struct K8Machine* const m = k8Hw.machine;
	while (k8.cpu.clock < cycles) {
		int64_t const next = !m->done ? cycles : k8.waits ? k8.due : k8.cpu.clock + TURN, until = next < cycles ? next : cycles;
		if (m->own) {
			arcKonamiRun(&k8.cpu, &k8Hw.bus, until);
		} else {
			arc6809Run(&k8.cpu, &k8Hw.bus.memory, until);
		}
		if (k8.waits && k8.cpu.clock >= k8.due) {
			k8.waits = 0;
			m->done();
		}
	}
}

static void run(uint64_t until) {
	firstTo(arcCycles(&k8.clock, until));
	if (k8Hw.machine->secondRead) {
		k8SecondTo(until);
	}
	konamiSoundTo(until);
}

void k8Frame(void) {
	const struct K8Machine* const m = k8Hw.machine;
	// A frame goes from one blank's beginning to the next, or from its end where the board wants that. (MAME starts at a beginning.)
	unsigned const lines = m->after && k8.late ? 2 * k8Hw.lines - (k8Hw.blank - k8Hw.first) : k8Hw.lines;
	uint64_t const dots = lines * K8_LINE;
	frameFirst = m->after && !k8.late ? k8Hw.first : k8Hw.blank;
	clocksSet();
	for (unsigned n = 0; n < lines; n++) {
		unsigned const line = (frameFirst + n) % k8Hw.lines;
		lineStart = n * K8_LINE;
		if (n || !k8.late) {
			if (m->tilesRom) {
				k052109Beam(&k8.tiles, &k8Hw.tiles, line);
			}
			if (m->spritesRom) {
				k051960Beam(&k8.sprites, &k8Hw.sprites, line, (int64_t) lineStart * CHIP_CLOCKS);
			}
			if (m->line) {
				m->line(line);
			}
		}
		run(lineStart + K8_LINE);
	}
	k8.late = 0;
	if (m->after && m->tilesRom) {
		k052109Begins(&k8.tiles);
	}
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	memset(sums, 0, sizeof(sums));
	arcSoundFinish(sums, konamiSoundFrame(dots, sums));
	k051960Frame(&k8.sprites, (int64_t) dots * CHIP_CLOCKS);
	int64_t const cycles = arcClockFrame(&k8.clock, dots);
	k8.cpu.clock -= cycles, k8.due -= k8.waits ? cycles : 0;
	k8.converter.done -= k8.converter.busy ? (int64_t) dots : 0;
	k8.second.clock -= m->secondRead ? arcClockFrame(&k8.secondClock, dots) : 0;
	if (k8.quiet && ++k8.quiet > WATCHDOG) {
		konamiSoundPower();
		reset();
	}
}

void k8Mode(void) {
}

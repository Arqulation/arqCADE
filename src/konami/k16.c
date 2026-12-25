/* Copyright (c) Nicola Salmoria, Manuel Abadia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/tmnt.cpp, tmnt2.cpp, gradius3.cpp, xmen.cpp and ultraman.cpp (BSD-3-Clause). */

#include "k16.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum { CHIP_CLOCKS = 4 };         // the 051960 counts in fourths of a dot
enum { WATCHDOG = 177 };          // frames in 3 seconds. (MAME's guess.)
#define KONAMI_SHADE 0.6f         // (MAME's, where nobody has looked)

static const struct K16Time usual = { K16_DOT_HERTZ, K16_LINE, K16_LINES, K16_BLANK, K16_FIRST, K16_SEEN };

struct K16 k16;
struct K16Hw k16Hw;
struct Eeprom k16Eeprom;
static unsigned runs;             // which processor does
static int drawn;                 // how many lines of the present picture are
static bool colorsNew;            // since they were last looked up

static uint32_t frameDots(void) {
	return (uint32_t) k16Hw.time.line * k16Hw.time.lines;
}

static void timeSet(void) {
	const struct K16Machine* const m = k16Hw.machine;
	const struct K16Time* const own = m->time ? m->time : &usual;
	k16Hw.time = *own;
	if (arcMameLike && m->mameTime) {
		unsigned const smaller = m->mameTime->hertz / own->hertz;
		k16Hw.time.hertz = m->mameTime->hertz, k16Hw.time.line = (uint16_t) (own->line * smaller);
		k16Hw.time = k16.timed ? k16Hw.time : *m->mameTime;
	}
	k16Hw.picture.top = k16Hw.time.first - (arcMameLike ? 0 : m->behind);
}

// --- Interrupts ---

static void levels(unsigned which) {
	unsigned const all = k16.held[which] | k16.once[which];
	int level = 7;
	while (level && !(all >> level & 1)) {
		level--;
	}
	arc68kIrq(which ? &k16.second : &k16.cpu, level);
}

void k16Hold(unsigned which, unsigned level, bool on) {
	k16.held[which] = (uint8_t) (on ? k16.held[which] | 1u << level : k16.held[which] & ~(1u << level));
	levels(which);
}

void k16Ask(unsigned which, unsigned level) {
	k16.once[which] |= (uint8_t) (1u << level);
	levels(which);
}

static void acknowledge(int level) {
	k16.once[runs] &= (uint8_t) ~(1u << level);
	levels(runs);
}

static void tilesLine(enum K052109Line which, bool on) {
	if (which == K052109_IRQ && k16Hw.machine->tilesLevel) {
		k16Hold(0, k16Hw.machine->tilesLevel, on);
	}
}

static void spritesLine(enum K051960Line which, bool on) {
	(void) which, (void) on;
}

// --- For the machines ---

uint64_t k16Now(void) {
	return arcTicks(runs ? &k16.secondClock : &k16.clock, arc68kNow());
}

unsigned k16Line(void) {
	const struct K16Time* const t = &k16Hw.time;
	return (t->blank + (unsigned) (k16Now() / t->line)) % t->lines;
}

bool k16InBlank(void) {
	unsigned const line = k16Line();
	return line >= k16Hw.time.blank || line < k16Hw.time.first;
}

void k16SecondHold(bool on) {
	if (k16.second.held && !on) {
		int64_t const now = arcCycles(&k16.secondClock, k16Now());
		k16.second.clock = now > k16.second.clock ? now : k16.second.clock;
		k16.begins = 1;
	}
	k16.second.held = on;
}

void k16SoundTo(void) {
	konamiSoundTo(k16Now());
}

void k16SoundAsk(void) {
	k16SoundTo();
	konamiSoundAsk();
}

void k16SoundAskOn(bool line, bool wanted) {
	if (k16.asks != line && line == wanted) {
		k16SoundAsk();
	}
	k16.asks = line;
}

void k16TilesRead(bool on) {
	k16.tiles.romRead = on;
}

static int32_t microsecondsOf(uint64_t dots) {
	return (int32_t) (dots * 1000000 / k16Hw.time.hertz);
}

static int32_t microseconds(void) {
	return microsecondsOf(k16Now());
}

void k16EventIn(unsigned microsecondsNow) {
	k16.event = (uint32_t) ((uint64_t) microsecondsNow * k16Hw.time.hertz / 1000000);
}

void k16SaveWrite(unsigned lines) {
	eepromSet(&k16Eeprom, lines & 2, lines & 4, lines & 1, microseconds());
}

unsigned k16Save(void) {
	return eepromOut(&k16Eeprom, microseconds()) | (unsigned) eepromReady(&k16Eeprom, microseconds()) << 1;
}

void k16Watchdog(void) {
	k16.quiet = 1;
}

void k16Timed(void) {
	k16.timed = 1;
}

// --- The picture ---

static void colorsShow(int from, int to) {
	static uint32_t colors[KONAMI_COLORS], dark[KONAMI_COLORS], bright[KONAMI_COLORS];
	const struct K16Machine* const m = k16Hw.machine;
	struct KonamiPicture part = k16Hw.picture;
	if (colorsNew) {
		(m->wide ? m->rgb ? konamiColorsWide : konamiColorsWideBgr : m->rgb ? konamiColorsRgb : konamiColorsBgr)(k16.colors, m->colors, colors);
		if (m->mix) {
			colorsNew = false;
		} else if (m->shade) {
			m->shade(colors, dark, bright);
		} else {
			konamiShade(colors, m->colors, m->dark > 0 ? m->dark : KONAMI_SHADE, dark);
			konamiShade(colors, m->colors, 1 / KONAMI_SHADE, bright);
		}
		colorsNew = m->shade != NULL;  // (registers go into those, too)
	}
	part.from = from, part.to = to;
	if (m->mix) {
		m->mix(&part, colors);
	} else {
		konamiPictureShow(&part, colors, dark, bright);
	}
}

static void drawTo(int line) {
	struct KonamiPicture* const p = &k16Hw.picture;
	int const to = line < p->height ? line : p->height;
	if (to > drawn) {
		p->from = drawn, p->to = to;
		k16Hw.machine->show(p);
		if (!arcMameLike) {
			colorsShow(drawn, to);
		}
		drawn = to;
	}
}

void k16Change(void) {
	// (MAME leaves out the line that the beam is in. Here its first half counts as done.)
	const struct K16Time* const t = &k16Hw.time;
	uint64_t const dots = k16Now() + (arcMameLike ? 0u : t->line / 2u);
	drawTo((int) (dots / t->line) - (t->lines - t->blank) - t->first);
}

static void changeIf(bool changes) {
	if (changes && !arcMameLike) {
		k16Change();
	}
}

// --- The processors' buses ---

static const struct K16Spot* spotAt(unsigned which, uint32_t address, bool writes) {
	const struct K16Machine* const m = k16Hw.machine;
	unsigned const first = k16Hw.places[which][address >> ARC_68K_PAGE & (ARC_68K_PAGES - 1)];
	const struct K16Spot* const spots = which ? m->secondSpots : m->spots;
	for (const struct K16Spot* s = first ? &spots[first - 1] : NULL; s && s->what != K16_END && s->first <= address; s++) {
		if (address <= s->last && !(writes && (s->what == K16_PORT || s->what == K16_MEMORY_READ || s->what == K16_PACKED_ROM))) {
			return s;
		}
	}
	return NULL;
}

static uint8_t byteRead(const struct K16Spot* s, unsigned n) {
	struct K16Hw* const h = &k16Hw;
	switch (s->what) {
	case K16_SCREEN_BYTES: return (uint8_t) (n & 1 ? k16.colors[n >> 1] : k16.colors[n >> 1] >> 8);
	case K16_TILES_BYTES: return k052109Read(&k16.tiles, &h->tiles, n);
	case K16_SPRITES: return k051960Read(&k16.sprites, &h->sprites, n);
	case K16_SPRITES_SET: return k051937Read(&k16.sprites, &h->sprites, n, (int64_t) k16Now() * CHIP_CLOCKS);
	case K16_ZOOMED_SET_FAR: n = (n >> 1 & ~1u) | (n & 1);  // fall through
	case K16_ZOOMED_SET:
		changeIf(true);
		return k053244Read(&k16.zoomed, &h->zoomed, n);
	case K16_PACKED_ROM: return k053246Read(&k16.packed, &h->packed, n);
	case K16_ZOOM: return k16.zoom[s->n].ram[n & (K051316_RAM - 1)];
	case K16_BOXES: return k054000Read(&k16.boxes, n);
	case K16_OPM:
		k16SoundTo();
		return n & 1 ? konamiSoundOpmRead() : 0xFF;
	case K16_YMZ: {
		k16SoundTo();
		uint8_t const data = konamiSoundYmzRead(n & 1);
		k16Hold(0, h->machine->soundLevel, konamiSoundIrq());
		return data;
	}
	case K16_KDSC:
		k16SoundTo();
		return konamiSoundMainRead(n);
	case K16_BOTH:
		k16SoundTo();
		return konamiSoundBothRead(n);
	case K16_OKI:
		k16SoundTo();
		return konamiSoundOkiRead();
	default: return 0;
	}
}

static void tilesWrite(unsigned n, uint8_t data) {
	if (k16Hw.machine->parts && arcMameLike) {
		k16Change();
	}
	changeIf(n < K052109_RAM && k16.tiles.ram[n] != data);
	k052109Write(&k16.tiles, &k16Hw.tiles, n, data);
}

static void colorWrite(unsigned n, uint16_t color) {
	if (k16.colors[n] != color) {
		changeIf(true);
		k16.colors[n] = color, colorsNew = true;
	}
}

static void byteWrite(const struct K16Spot* s, unsigned n, uint8_t data) {
	struct K16Hw* const h = &k16Hw;
	switch (s->what) {
	case K16_SCREEN_BYTES:
		colorWrite(n >> 1, k16Mixed(k16.colors[n >> 1], (uint16_t) (data * 0x101), n & 1 ? 0x00FF : 0xFF00));
		break;
	case K16_TILES_BYTES: tilesWrite(n, data); break;
	case K16_SPRITES: k051960Write(&k16.sprites, n, data); break;
	case K16_SPRITES_SET:
		changeIf(true);
		k051937Write(&k16.sprites, &h->sprites, n, data);
		break;
	case K16_ZOOMED_SET_FAR: n = (n >> 1 & ~1u) | (n & 1);  // fall through
	case K16_ZOOMED_SET:
		changeIf(true);
		k053244Write(&k16.zoomed, n, data);
		break;
	case K16_ORDER:
		changeIf(k16.order.registers[n & 15] != (data & 0x3F));
		k053251Write(&k16.order, n, data);
		break;
	case K16_PACKED_SET:
		changeIf(k16.packed.registers[n & 7] != data);
		k053246Write(&k16.packed, n, data);
		break;
	case K16_ZOOM:
		n &= K051316_RAM - 1;
		changeIf(k16.zoom[s->n].ram[n] != data);
		k16.zoom[s->n].ram[n] = data;
		break;
	case K16_ZOOM_SET:
		changeIf(k16.zoom[s->n].registers[n & 15] != data);
		k051316Write(&k16.zoom[s->n], n, data);
		break;
	case K16_BOXES: k054000Write(&k16.boxes, n, data); break;
	case K16_OPM:
		k16SoundTo();
		konamiSoundOpm(n, data);
		k16Hold(0, h->machine->soundLevel, konamiSoundIrq());
		arc68kStop();  // (its timers may be others now)
		break;
	case K16_YMZ:
		k16SoundTo();
		konamiSoundYmz(n & 1, data);
		k16Hold(0, h->machine->soundLevel, konamiSoundIrq());
		arc68kStop();
		break;
	case K16_KDSC:
		k16SoundTo();
		konamiSoundMainWrite(n, data);
		break;
	case K16_BOTH:
		k16SoundTo();
		konamiSoundBothWrite(n, data);
		break;
	case K16_LATCH:
		k16SoundTo();
		konamiSoundLatch(0, data);
		break;
	case K16_SOUND_NMI:
		k16SoundTo();
		konamiSoundNmi();
		break;
	case K16_OKI:
		k16SoundTo();
		konamiSoundOki(data);
		break;
	default: break;
	}
}

// The board's RAM for the 053245 is eight times as large as the chip's: its address lines 1, 5 and 6 don't go to the chip, which has the words
// for which they are 0.
static bool zoomedHas(unsigned at) {
	return !(at & 0x31);
}

static unsigned zoomedPlace(unsigned at) {
	return (at & 0x0E) | (at & 0x1FC0) >> 2;
}

void k16ListWrite(unsigned at, uint16_t data, uint16_t mask) {
	k16.list[at] = k16Mixed(k16.list[at], data, mask);
	if (zoomedHas(at)) {
		uint8_t* const chip = &k16.zoomed.ram[zoomedPlace(at)];
		chip[0] = mask & 0xFF00 ? (uint8_t) (data >> 8) : chip[0], chip[1] = mask & 0xFF ? (uint8_t) data : chip[1];
	}
}

static uint16_t wordRead(const struct K16Spot* s, unsigned at, uint16_t mask) {
	const struct K16Machine* const m = k16Hw.machine;
	switch (s->what) {
	case K16_PORT: {
		uint16_t const value = (uint16_t) *k16Hw.port[s->n];
		return m->port ? m->port(s->n, value) : value;
	}
	case K16_DOG:
		k16Watchdog();
		return 0;
	case K16_ASK:
		k16SoundAsk();
		return 0;
	case K16_TILES_FAR: at = (at & 0x3000) >> 1 | (at & 0x7FF);  // fall through
	case K16_TILES:
		return mask & 0xFF00 ? (uint16_t) (k052109Read(&k16.tiles, &k16Hw.tiles, at) << 8) : k052109Read(&k16.tiles, &k16Hw.tiles, at + 0x2000);
	case K16_ZOOMED: {
		const uint8_t* const chip = &k16.zoomed.ram[zoomedPlace(at)];
		return zoomedHas(at) ? (uint16_t) (chip[0] << 8 | chip[1]) : k16.list[at];
	}
	case K16_ZOOMED_LIST: return (uint16_t) (k16.zoomed.ram[2 * at] << 8 | k16.zoomed.ram[2 * at + 1]);
	case K16_TURNED_LINES: return k16.turned.lines[at];
	case K16_OWN: return m->read ? m->read(s->n, at, mask) : 0;
	default: return 0;
	}
}

static void wordWrite(const struct K16Spot* s, unsigned at, uint16_t data, uint16_t mask) {
	switch (s->what) {
	case K16_SCREEN: colorWrite(at, k16Mixed(k16.colors[at], data, mask)); break;
	case K16_DOG: k16Watchdog(); break;
	case K16_ASK: k16SoundAsk(); break;
	case K16_TILES_FAR: at = (at & 0x3000) >> 1 | (at & 0x7FF);  // fall through
	case K16_TILES:
		if (mask & 0xFF00) {
			tilesWrite(at, (uint8_t) (data >> 8));
		} else {
			tilesWrite(at + 0x2000, (uint8_t) data);
		}
		break;
	case K16_LIST: case K16_ZOOMED: k16ListWrite(at, data, mask); break;
	case K16_ZOOMED_LIST: {
		uint8_t* const chip = &k16.zoomed.ram[2 * at];
		chip[0] = mask & 0xFF00 ? (uint8_t) (data >> 8) : chip[0], chip[1] = mask & 0xFF ? (uint8_t) data : chip[1];
		break;
	}
	case K16_TURNED: case K16_TURNED_LINES: {
		uint16_t* const word = s->what == K16_TURNED ? &k16.turned.registers[at] : &k16.turned.lines[at];
		uint16_t const now = k16Mixed(*word, data, mask);
		changeIf(now != *word);
		*word = now;
		break;
	}
	case K16_OWN:
		if (k16Hw.machine->write) {
			k16Hw.machine->write(s->n, at, data, mask);
		}
		break;
	default: break;
	}
}

static uint16_t readFrom(unsigned which, uint32_t address, uint16_t mask) {
	const struct K16Spot* const s = spotAt(which, address, false);
	unsigned const at = s ? (address - s->first) >> 1 : 0;
	switch (s ? s->half : K16_WORDS) {
	case K16_LOW: return mask & 0xFF ? byteRead(s, at) : 0;
	case K16_HIGH: return mask & 0xFF00 ? (uint16_t) (byteRead(s, at) << 8) : 0;
	case K16_EACH: {
		bool const both = arcMameLike && s->what == K16_ZOOMED_SET_FAR;  // (MAME reads both there, whatever it is asked for)
		unsigned const low = mask & 0xFF || both ? byteRead(s, 2 * at + 1) : 0;
		return (uint16_t) (low | (mask & 0xFF00 || both ? (unsigned) byteRead(s, 2 * at) << 8 : 0));
	}
	default: return s ? wordRead(s, at, mask) : 0;
	}
}

static void writeTo(unsigned which, uint32_t address, uint16_t data, uint16_t mask) {
	const struct K16Spot* const s = spotAt(which, address, true);
	unsigned const at = s ? (address - s->first) >> 1 : 0, half = s ? s->half : K16_WORDS;
	if (half == K16_WORDS) {
		if (s) {
			wordWrite(s, at, data, mask);
		}
		return;
	}
	if (half != K16_LOW && (mask & 0xFF00)) {
		byteWrite(s, half == K16_EACH ? 2 * at : at, (uint8_t) (data >> 8));
	}
	if (half != K16_HIGH && (mask & 0xFF)) {
		byteWrite(s, half == K16_EACH ? 2 * at + 1 : at, (uint8_t) data);
	}
}

static uint16_t firstRead(uint32_t address, uint16_t mask) {
	return readFrom(0, address, mask);
}

static void firstWrite(uint32_t address, uint16_t data, uint16_t mask) {
	writeTo(0, address, data, mask);
}

uint16_t k16Read(uint32_t address) {
	const uint16_t* const page = (const uint16_t*) (const void*) k16Hw.bus[0].read[address >> ARC_68K_PAGE & (ARC_68K_PAGES - 1)];
	return page ? page[(address & ((1u << ARC_68K_PAGE) - 1)) >> 1] : firstRead(address & 0xFFFFFE, 0xFFFF);
}

void k16Write(uint32_t address, uint16_t data) {
	uint16_t* const page = (uint16_t*) (void*) k16Hw.bus[0].write[address >> ARC_68K_PAGE & (ARC_68K_PAGES - 1)];
	if (page) {
		page[(address & ((1u << ARC_68K_PAGE) - 1)) >> 1] = data;
	} else {
		firstWrite(address & 0xFFFFFE, data, 0xFFFF);
	}
}

static uint16_t secondRead(uint32_t address, uint16_t mask) {
	return readFrom(1, address, mask);
}

static void secondWrite(uint32_t address, uint16_t data, uint16_t mask) {
	writeTo(1, address, data, mask);
}

// --- Loading ---

static bool mapOne(unsigned which, const struct K16Spot* s) {
	struct K16Hw* const h = &k16Hw;
	uint32_t const size = s->last + 1 - s->first;
	const void* read = NULL;
	void* write = NULL;
	switch (s->what) {
	case K16_ROM:
		if (s->from + size > (which ? h->secondSize : h->programSize)) {
			return false;
		}
		read = (which ? h->secondProgram : h->program) + s->from;
		break;
	case K16_WORK: read = write = k16.ram + s->from / 2; break;
	case K16_LIST: read = k16.list; break;
	case K16_PACKED: read = write = k16.packed.ram; break;
	case K16_SCREEN: read = k16.colors; break;
	case K16_MEMORY: read = write = (uint8_t*) h->memory[s->n].data + s->from; break;
	case K16_MEMORY_READ: read = (const uint8_t*) h->memory[s->n].data + s->from; break;
	default: return true;
	}
	arc68kMap(&h->bus[which], s->first, s->last, read, write);
	return true;
}

static bool mapAll(unsigned which, const struct K16Spot* spots) {
	struct Arc68kBus* const b = &k16Hw.bus[which];
	b->readOther = which ? secondRead : firstRead, b->writeOther = which ? secondWrite : firstWrite, b->acknowledge = acknowledge;
	for (unsigned i = 0; spots && spots[i].what != K16_END; i++) {
		if (!mapOne(which, &spots[i])) {
			return false;
		}
		for (uint32_t page = spots[i].first >> ARC_68K_PAGE; page <= spots[i].last >> ARC_68K_PAGE; page++) {
			uint8_t* const place = &k16Hw.places[which][page];
			*place = *place ? *place : (uint8_t) (i + 1);
		}
	}
	return true;
}

static void clocksSet(void) {
	k16.clock.hertz = (uint64_t) k16Hw.machine->hertz * arcCpuPercent / 100, k16.clock.base = k16Hw.time.hertz;
	k16.secondClock.hertz = k16.clock.hertz, k16.secondClock.base = k16Hw.time.hertz;
}

static void stateLoaded(void) {
	timeSet();
	clocksSet();
	k16.clock.rest %= k16.clock.base, k16.secondClock.rest %= k16.secondClock.base;
	arc68kLoaded(&k16.cpu);
	arc68kLoaded(&k16.second);
	k052109Loaded(&k16.tiles);
	k051960Loaded(&k16.sprites);
	eepromLoaded(&k16Eeprom);
	konamiSoundLoaded();
	k16.quiet = k16.quiet > WATCHDOG ? WATCHDOG : k16.quiet;
	k16.asks &= 1, k16.begins &= 1, k16.timed &= 1;
	colorsNew = true;
	if (k16Hw.machine->loaded) {
		k16Hw.machine->loaded();
	}
}

static bool chipsLoad(const struct K16Machine* m) {
	struct K16Hw* const h = &k16Hw;
	h->tiles.cell = m->tile, h->tiles.line = tilesLine;
	h->sprites.cell = m->sprite, h->sprites.line = spritesLine;
	h->zoomed.cell = m->zoomed, h->zoomed.right = m->spritesRight, h->zoomed.up = m->spritesUp, h->zoomed.ignored = m->firstIgnored ? 0 : -1;
	h->packed.cell = m->packed, h->packed.right = m->spritesRight, h->packed.up = m->spritesUp, h->packed.ignored = -1;
	h->packed.lineWidth = (m->time ? m->time : &usual)->line, h->packed.list = arcMameLike && !m->ownList ? k16.packed.ram : k16.shown;
	bool good = !m->tilesRom || k052109Load(&h->tiles, m->tilesRom);
	good = good && (!m->spritesRom || k051960Load(&h->sprites, m->spritesRom, m->planes));
	good = good && (!m->zoomedRom || k053245Load(&h->zoomed, m->zoomedRom, arcMameLike ? NULL : m->zoomedLayout)) && (!m->packedRom || k053247Load(&h->packed, m->packedRom));
	for (unsigned i = 0; i < K16_ZOOMS && good; i++) {
		h->zoom[i].cell = m->zoom[i], h->zoom[i].bits = 4, h->zoom[i].right = m->zoomRight, h->zoom[i].down = m->zoomDown;
		good = !m->zoomRom[i] || k051316Load(&h->zoom[i], m->zoomRom[i]);
	}
	return good;
}

// A program's words, turned into the host's once
static const uint8_t* wordsOf(const char* tag, uint32_t* size) {
	const struct ArcMemory* const m = arcMemory(tag);
	*size = m ? (uint32_t) m->size : 0;
	if (m) {
		arcWordsToHost(m->data, m->size);
	}
	return m ? m->data : NULL;
}

bool k16Load(const struct K16Machine* machines, unsigned count, char* problem, size_t size) {
	static const char* const tags[K16_PORTS] = { "P1", "P2", "P3", "P4", "P1_P2", "P3_P4", "P1_P3", "P2_P4", "P5_P6", "P1_COINS", "P2_EEPROM", "COINS", "SYSTEM",
		"EEPROM", "DSW1", "DSW2", "DSW3", "DSW1_DSW2", "COINS_DSW3", "IN0", "IN1", "START", "SYSTEM_DSW1", "DSW", "INPUTS", "IN0_P1" };
	const struct ArcSet* const set = arcGame.set;
	struct K16Hw* const h = &k16Hw;
	memset(h, 0, sizeof(*h));
	for (unsigned i = 0; i < count; i++) {
		h->machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : h->machine;
	}
	const struct K16Machine* const m = h->machine;
	if (!m) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	k16.timed = 0;
	timeSet();
	const struct K16Time* const t = &h->time;
	h->program = wordsOf("maincpu", &h->programSize);
	h->secondProgram = m->secondSpots ? wordsOf("sub", &h->secondSize) : NULL;
	for (unsigned i = 0; i < K16_PORTS; i++) {
		h->port[i] = arcPort(tags[i]);
	}
	if (!h->program || !konamiPictureLoad(&h->picture, m->left, t->first, m->width, t->seen) || !konamiSoundLoad(m->sound, &m->roms, t->hertz)
			|| (m->load && !m->load()) || !chipsLoad(m) || !mapAll(0, m->spots) || !mapAll(1, m->secondSpots)) {
		snprintf(problem, size, "This set (%s) lacks some of its ROMs", set->name);
		return false;
	}
	arcOutput.width = m->width, arcOutput.height = t->seen;
	arcOutput.frameRate = (double) t->hertz / frameDots();
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { (uint8_t*) k16.ram, m->workSize ? m->workSize : 0x4000, m->workAt };
	if (m->saves) {
		const struct ArcMemory* const first = arcMemory("eeprom");
		memset(k16Eeprom.data, 0xFF, sizeof(k16Eeprom.data));
		if (first && first->size == sizeof(k16Eeprom.data)) {
			memcpy(k16Eeprom.data, first->data, sizeof(k16Eeprom.data));
		}
		arcKept = (struct ArcKept) { k16Eeprom.data, sizeof(k16Eeprom.data) };
		arcStatePart(&k16Eeprom, offsetof(struct Eeprom, data), NULL);
	}
	arcStatePart(&k16, sizeof(k16), stateLoaded);
	return true;
}

void k16Unload(void) {
	struct K16Hw* const h = &k16Hw;
	k052109Free(&h->tiles);
	k051960Free(&h->sprites);
	k053245Free(&h->zoomed);
	k053247Free(&h->packed);
	for (unsigned i = 0; i < K16_ZOOMS; i++) {
		k051316Free(&h->zoom[i]);
	}
	konamiPictureFree(&h->picture);
	memset(h, 0, sizeof(*h));
}

// --- Running ---

// What the watchdog's line resets too. The memories keep what they have.
static void reset(void) {
	const struct K16Machine* const m = k16Hw.machine;
	memset(k16.registers, 0, sizeof(k16.registers));
	memset(k16.held, 0, sizeof(k16.held)), memset(k16.once, 0, sizeof(k16.once));
	k16.quiet = 0, k16.asks = 0, k16.begins = 0, k16.event = 0, k16.tiles.romRead = 0;
	k054000Power(&k16.boxes);
	memset(&k16.converter, 0, sizeof(k16.converter));
	levels(0), levels(1);
	arc68kReset(&k16.cpu, &k16Hw.bus[0]);
	if (m->secondSpots) {
		runs = 1;
		arc68kReset(&k16.second, &k16Hw.bus[1]);
		runs = 0;
	}
	if (m->reset) {
		m->reset();
	}
}

void k16Power(void) {
	const struct K16Machine* const m = k16Hw.machine;
	static uint8_t kept[0x8000];
	size_t const size = arcKept.size < sizeof(kept) ? arcKept.size : sizeof(kept);
	if (size) {
		memcpy(kept, arcKept.data, size);
	}
	memset(&k16, 0, sizeof(k16));
	if (m->power) {
		m->power();
	}
	if (size) {
		memcpy(arcKept.data, kept, size);
	}
	timeSet();
	clocksSet();
	runs = 0;
	k052109Power(&k16.tiles);
	k051960Power(&k16.sprites);
	k053245Power(&k16.zoomed);
	k053247Power(&k16.packed);
	for (unsigned i = 0; i < K16_ZOOMS; i++) {
		k051316Power(&k16.zoom[i]);
	}
	eepromPower(&k16Eeprom, EEPROM_ER5911);
	konamiSoundPower();
	arc68kPower(&k16.cpu, &k16Hw.bus[0]);
	if (m->secondSpots) {
		runs = 1;
		arc68kPower(&k16.second, &k16Hw.bus[1]);
		runs = 0;
	}
	reset();
	k16.late = arcMameLike;
	colorsNew = true;
}

static void firstRun(uint64_t until) {
	uint8_t const level = k16Hw.machine->soundLevel;
	int64_t const end = arcCycles(&k16.clock, until);
	while (k16.cpu.clock < end) {
		uint64_t const now = arcTicks(&k16.clock, k16.cpu.clock), music = level ? konamiSoundIrqNext() : UINT64_MAX;
		uint64_t const next = (music > now ? music : now) + 2;  // (a tick is more than a cycle: it gets on in any case)
		arc68kRun(&k16.cpu, &k16Hw.bus[0], music != UINT64_MAX && next < until ? arcCycles(&k16.clock, next) : end);
		if (level) {
			konamiSoundTo(arcTicks(&k16.clock, k16.cpu.clock));
			k16Hold(0, level, konamiSoundIrq());
		}
	}
}

static void run(uint64_t until) {
	const struct K16Machine* const m = k16Hw.machine;
	firstRun(until);
	if (m->secondSpots) {
		runs = 1;
		if (k16.begins) {
			arc68kReset(&k16.second, &k16Hw.bus[1]);
			k16.begins = 0;
		}
		arc68kRun(&k16.second, &k16Hw.bus[1], arcCycles(&k16.secondClock, until));
		runs = 0;
	}
	konamiSoundTo(until);
}

static void lineBegins(unsigned line, uint64_t start) {
	const struct K16Machine* const m = k16Hw.machine;
	if (m->tile) {
		k052109Beam(&k16.tiles, &k16Hw.tiles, line);
	}
	if (m->spritesRom) {
		k051960Beam(&k16.sprites, &k16Hw.sprites, line, (int64_t) start * CHIP_CLOCKS);
	}
	if (m->packedRom && !m->ownList && line == k16Hw.time.blank && k053246Takes(&k16.packed)) {
		memcpy(k16.shown, k16.packed.ram, sizeof(k16.shown));
	}
	if (m->line) {
		m->line(line);
	}
}

// A line, whose machine may have something to do in the midst of it
static void lineRun(uint64_t start, uint64_t shows) {
	const struct K16Time* const t = &k16Hw.time;
	if (k16.event > start && k16.event <= start + t->line) {
		run(k16.event);
		k16.event = 0;
		k16Hw.machine->event();
	}
	if (shows > start && shows <= start + t->line) {
		run(shows);
		drawTo(t->seen);
		colorsShow(0, t->seen);
	}
	run(start + t->line);
}

void k16Frame(void) {
	const struct K16Machine* const m = k16Hw.machine;
	const struct K16Time* const t = &k16Hw.time;
	uint64_t const shows = arcMameLike ? (uint64_t) m->mameShows * t->hertz / 1000000 : 0;
	clocksSet();
	drawn = 0;
	for (unsigned n = 0; n < t->lines; n++) {
		uint64_t const start = (uint64_t) n * t->line, end = start + t->line;
		uint8_t const timed = k16.timed;
		if (n || !k16.late) {
			lineBegins((t->blank + n) % t->lines, start);
		}
		lineRun(start, shows);
		if (k16.timed != timed && arcMameLike) {  // (the blank began when it did, but the lines since then were others)
			timeSet();
			n = (unsigned) ((end - 1) / t->line);
			run((uint64_t) (n + 1) * t->line);
		}
	}
	k16.late = 0;
	drawTo(t->seen);
	if (arcMameLike && !shows) {
		colorsShow(0, t->seen);
	}

	static int32_t sums[2 * ARC_SOUND_MAX];
	memset(sums, 0, sizeof(sums));
	uint32_t const dots = frameDots();
	arcSoundFinish(sums, konamiSoundFrame(dots, sums));
	k051960Frame(&k16.sprites, dots * CHIP_CLOCKS);
	eepromFrame(&k16Eeprom, microsecondsOf(dots));
	arc68kFrame(&k16.cpu, arcClockFrame(&k16.clock, dots));
	if (m->secondSpots) {
		arc68kFrame(&k16.second, arcClockFrame(&k16.secondClock, dots));
	}
	k16.converter.done -= k16.converter.busy ? dots : 0;
	if (k16.quiet && ++k16.quiet > WATCHDOG) {
		konamiSoundPower();
		reset();
	}
}

void k16Mode(void) {
}

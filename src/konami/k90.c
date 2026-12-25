/* Copyright (c) Nicola Salmoria, Ernesto Corvi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/parodius.cpp, surpratk.cpp, rollerg.cpp, simpsons.cpp and vendetta.cpp (BSD-3-Clause). */

// Konami's boards of 1990 and 1991 with an 8-bit processor and sprites of any size: parodius, surpratk and rollerg with the 053245, simpsons,
// vendetta and esckids with the 053247. All but rollerg have the 052109's three maps and a 053251, which decides by numbers that the program
// gives it what is in front.

#include "k90.h"
#include "k8.h"
#include "../eeprom.h"

#include <stddef.h>
#include <string.h>

enum { BANK = 0x2000, SOURCES = K053251_MAPS };

// What is in the last 128 bytes of the 052109's window, instead of its RAM. A number below K8_PORTS is a port.
enum What { ZOOMED = K8_PORTS, PACKED, PACKED_ROM, ORDER, BOXES, TIMING, CONTROL, VIDEO, ASK, KDSC, DOG, DOG_CONTROL, MUSIC };
enum { SPOTS = 0x1F80 };
struct Spot {
	uint8_t first, last, what;
};
struct Kind {                       // of a board, beside its struct K8Machine
	const struct Spot* spots;       // to an entry with last < first
	uint16_t window;                // where the processor has the 052109
	uint8_t savePort, saveBit;      // the port with the EEPROM's two lines, and the lower one's bit; the next is the other's
	uint8_t saveIn;                 // the bit of VIDEO that is its data. (Its select line is bit 3 and its clock bit 4.)
	bool lowReads;                  // CONTROL's bit 5 lets the processor read the 053247's ROMs when it is 0
	void (*video)(uint8_t data);
};
static const struct Kind* kind;
static struct Eeprom eeprom;
static uint16_t watched[K053247_SPRITES * K053247_WORDS];  // the 053245's RAM, for the comparison

static int32_t microseconds(void) {
	return (int32_t) (k8Now() * 1000000 / K8_DOT_HERTZ);
}

// --- What is in front ---

static struct K053251Order order;    // made for each picture

static void mapsShow(struct KonamiPicture* p, const uint8_t source[SOURCES], bool filled) {
	k053251Order(&order, &k8.order, source);
	konamiPictureFill(p, 16 * k053251Colors(&k8.order, 0));
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, order.map[0], K052109_ALL, filled, 1);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, order.map[1], K052109_ALL, false, 2);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, order.map[2], K052109_ALL, false, 4);
}

// --- The registers ---

static uint8_t kdscRead(unsigned n) {
	konamiSoundTo(k8Now());
	return konamiSoundMainRead(n & 1);
}

static void kdscWrite(unsigned n, uint8_t data) {
	konamiSoundTo(k8Now());
	konamiSoundMainWrite(n & 1, data);
}

static const struct Spot* spotAt(unsigned n) {
	n -= SPOTS;
	for (const struct Spot* s = n < 0x80 ? kind->spots : NULL; s && s->first <= s->last; s++) {
		if (n >= s->first && n <= s->last) {
			return s;
		}
	}
	return NULL;
}

static uint8_t portRead(unsigned which) {
	uint8_t const port = k8Port(which);
	if (!kind->saveIn || which != kind->savePort) {
		return port;
	}
	unsigned const lines = eepromOut(&eeprom, microseconds()) | (unsigned) eepromReady(&eeprom, microseconds()) << 1;
	return (uint8_t) ((port & ~(3u << kind->saveBit)) | lines << kind->saveBit);
}

static uint8_t windowRead(uint16_t address) {
	unsigned const n = (unsigned) address - kind->window;
	const struct Spot* const s = spotAt(n);
	unsigned const at = s ? n - SPOTS - s->first : 0;
	if (n >= K052109_WINDOW) {
		return 0;
	}
	switch (s ? s->what : ORDER) {
	case ZOOMED: return k053244Read(&k8.zoomed, &k8Hw.zoomed, at);
	case PACKED_ROM: return k053246Read(&k8.packed, &k8Hw.packed, at);
	case BOXES: return k054000Read(&k8.boxes, at);
	case TIMING: return k053252Read(&k8.timing, at, k8Line());
	case KDSC: return kdscRead(at);
	case ASK:
		k8SoundAsk();
		return 0;
	case DOG: case DOG_CONTROL:
		k8Watchdog();
		return 0;
	case PACKED: case ORDER: case CONTROL: case VIDEO: case MUSIC: return k052109Read(&k8.tiles, &k8Hw.tiles, n);
	default: return portRead(s->what);
	}
}

static void musicWrite(unsigned n, uint8_t data);

static void windowWrite(uint16_t address, uint8_t data) {
	unsigned const n = (unsigned) address - kind->window;
	const struct Spot* const s = spotAt(n);
	unsigned const at = s ? n - SPOTS - s->first : 0;
	if (n >= K052109_WINDOW) {
		return;
	}
	switch (s ? s->what : K8_P1) {
	case ZOOMED: k053244Write(&k8.zoomed, at, data); break;
	case PACKED: k053246Write(&k8.packed, at, data); break;
	case ORDER: k053251Write(&k8.order, at, data); break;
	case BOXES: k054000Write(&k8.boxes, at, data); break;
	case TIMING: k053252Write(&k8.timing, at, data); break;
	case CONTROL: case DOG_CONTROL:
		k8.tiles.romRead = data >> 3 & 1;
		k8.packed.romRead = (data >> 5 & 1) != kind->lowReads;
		break;
	case VIDEO:
		kind->video(data);
		k8Hw.machine->map();
		break;
	case KDSC: kdscWrite(at, data); break;
	case ASK: k8SoundAsk(); break;
	case MUSIC: musicWrite(at, data); break;
	default: k052109Write(&k8.tiles, &k8Hw.tiles, n, data); break;
	}
}

static void lines(uint8_t data) {
	k8.bank = data;
	k8Hw.machine->map();
}

// For the boards with an EEPROM. Their programs write FF here when they are done with it, by mistake as it seems, and the board takes no notice.
static bool saveWrite(uint8_t data) {
	if (data == 0xFF) {
		return false;
	}
	eepromSet(&eeprom, data & 8, data & 0x10, data >> kind->saveIn & 1, microseconds());
	k8.video = data;
	return true;
}

static void justVideo(uint8_t data) {
	k8.video = data;
}

// --- parodius, surpratk ---

static void parodiusTile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	c->code |= (c->color & 3) << 8 | (c->color & 0x10) << 6 | (c->color & 0x0C) << 9 | bank << 13;
	c->color = order.colors[layer] + (c->color >> 5);
}

static void surpratkTile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	c->code |= (c->color & 3) << 8 | (c->color & 0x10) << 6 | (c->color & 0x0C) << 9 | bank << 13;
	c->turnX = c->color & 0x80;
	c->color = order.colors[layer] + (c->color >> 5 & 3);
}

static void parodiusSprite(struct K05324Cell* c) {
	c->under = k053251Under(&order, 0x20 | (c->color & 0x60) >> 2);
	c->color = order.sprites + (c->color & 0x1F);
}

static void parodiusShow(struct KonamiPicture* p) {
	static const uint8_t source[SOURCES] = { 2, 4, 3 };
	mapsShow(p, source, false);
	k053245Draw(&k8.zoomed, &k8Hw.zoomed, p);
}

static uint8_t* halfOfColors(void) {
	return k8.colors + (k8.video & 4 ? 0x800 : 0);
}

static void parodiusMap(void) {
	uint8_t* const low = k8.video & 1 ? halfOfColors() : k8.ram;
	uint8_t* const sprites = k8.video & 2 ? k8.zoomed.ram : NULL;
	k8Map(0x0000, 0x07FF, low, low);
	k8Map(0x0800, 0x1FFF, k8.ram + 0x800, k8.ram + 0x800);
	k8Map(0x2000, 0x27FF, sprites, sprites);
	k8Map(0x6000, 0x9FFF, k8Rom(((k8.bank & 15u) ^ 15) * 2 * BANK, 2 * BANK), NULL);
	k8Map(0xA000, 0xFFFF, k8Rom(0x3A000, 0x6000), NULL);
}

static void surpratkMap(void) {
	uint8_t* const low = k8.video & 2 ? halfOfColors() : k8.video & 1 ? k8.zoomed.ram : k8.ram;
	k8Map(0x0000, 0x07FF, low, low);
	k8Map(0x0800, 0x1FFF, k8.ram + 0x800, k8.ram + 0x800);
	k8Map(0x2000, 0x3FFF, k8Rom((k8.bank & 0x1Fu) * BANK, BANK), NULL);
	k8Map(0x8000, 0xFFFF, k8Rom(0x38000, 0x8000), NULL);
}

// Its YM2151 is on the main processor's bus, and the timers' interrupt is that one's FIRQ
static void musicLook(void) {
	konamiSoundTo(k8Now());
	if (arcMameLike) {
		konamiSoundOpmSoon();
	}
	bool const on = konamiSoundIrq();
	uint64_t const next = on ? UINT64_MAX : konamiSoundIrqNext();
	k8.cpu.firq = on ? K8_BY_BOARD : 0;
	k8.waits = next != UINT64_MAX;
	k8.due = k8.waits ? arcCycles(&k8.clock, next) + 1 : 0;
}

static void musicWrite(unsigned n, uint8_t data) {
	konamiSoundTo(k8Now());
	uint32_t const left = konamiSoundOpm(n, data);
	if (n & 1) {
		musicLook();
	}
	if (left && k8.waits && arcMameLike) {      // (there to the very cycle, as its programs show)
		k8.due = k8.cpu.clock + arcKonamiInto() + (int64_t) ((uint64_t) left * K8_HERTZ / KONAMI_SOUND_HERTZ);
	}
}

// --- rollerg ---

static void rollergTile(struct K051316Cell* c) {
	c->code |= (c->color & 15) << 8;
	c->color = c->color >> 4 & 3;
}

static void rollergSprite(struct K05324Cell* c) {
	c->under = c->color & 0x10 ? 0 : KONAMI_UNDER_1;
	c->color = 16 + (c->color & 15);
}

static void rollergShow(struct KonamiPicture* p) {
	konamiPictureFill(p, 256);
	k051316Draw(&k8.turned[0], &k8Hw.turned[0], p, K051316_SEEN, 1);
	k053245Draw(&k8.zoomed, &k8Hw.zoomed, p);
}

static void rollergMap(void) {
	uint8_t* const map = k8.turned[0].ram;
	k8Map(0x0800, 0x0FFF, k8.video & 4 ? NULL : map, map);
	k8Map(0x1000, 0x17FF, k8.zoomed.ram, k8.zoomed.ram);
	k8Map(0x1800, 0x1FFF, k8.colors, k8.colors);
	k8Map(0x2000, 0x3AFF, k8.ram, k8.ram);
	k8Map(0x4000, 0x7FFF, k8Rom((k8.bank & 7u) % 6 * 2 * BANK, 2 * BANK), NULL);
	k8Map(0x8000, 0xFFFF, k8Rom(0x18000, 0x8000), NULL);
}

static uint8_t rollergRead(uint16_t address) {
	switch (address) {
	case 0x0020:
		k8Watchdog();
		return 0;
	case 0x0030: case 0x0031: return kdscRead(address);
	case 0x0050: return k8Port(K8_P1);
	case 0x0051: return k8Port(K8_P2);
	case 0x0052: return k8Port(K8_DSW3);
	case 0x0053: return k8Port(K8_DSW1);
	case 0x0060: return k8Port(K8_DSW2);
	case 0x0061: return 0x7F;  // (nobody knows what that is; the program wants the highest bit clear)
	default:
		return (address & ~15) == 0x0100 ? k053252Read(&k8.timing, address & 15, k8Line())
			: (address & ~15) == 0x0300 ? k053244Read(&k8.zoomed, &k8Hw.zoomed, address & 15)
			: (address & ~0x7FF) == 0x0800 ? k051316RomRead(&k8.turned[0], &k8Hw.turned[0], address & 0x7FF) : 0;
	}
}

static void rollergWrite(uint16_t address, uint8_t data) {
	switch (address & ~15) {
	case 0x0010:
		if (address == 0x0010) {
			k8.video = data;
			k8.turned[0].endless = data >> 5 & 1;
			rollergMap();
		}
		break;
	case 0x0020:
		if (address == 0x0020) {
			k8Watchdog();
		}
		break;
	case 0x0030:
		if (address < 0x0032) {
			kdscWrite(address, data);
		}
		break;
	case 0x0040:
		if (address == 0x0040) {
			k8SoundAsk();
		}
		break;
	case 0x0100:
		k053252Write(&k8.timing, address & 15, data);
		k8.cpu.irq &= (address & 15) == K053252_DONE_1 ? ~K8_BY_BOARD : 0xFF;
		break;
	case 0x0200: k051316Write(&k8.turned[0], address & 15, data); break;
	case 0x0300: k053244Write(&k8.zoomed, address & 15, data); break;
	default: break;
	}
}

static void rollergLine(unsigned line) {
	k8.cpu.irq |= line == k8Hw.blank ? K8_BY_BOARD : 0;
}

// --- simpsons ---

enum { TOLD = 256, HELD = 2048, LIST = 0x1000 };  // dots from the blank until the copy of the sprites' list is told of, and for how long

static void simpsonsTile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	c->code |= (c->color & 0x3F) << 8 | bank << 14;
	c->color = order.colors[layer] + (c->color >> 6);
}

static void simpsonsSprite(struct K053247Cell* c) {
	c->is.under = k053251Under(&order, (c->is.color & 0xF80) >> 6);
	c->is.color = order.sprites + (c->is.color & 0x1F);
}

static void simpsonsShow(struct KonamiPicture* p) {
	static const uint8_t source[SOURCES] = { 2, 3, 4 };
	mapsShow(p, source, false);
	k053247Draw(&k8.packed, &k8Hw.packed, p);
}

static void simpsonsMap(void) {
	uint8_t* const low = k8.video & 1 ? k8.colors : NULL;
	uint8_t* const high = k8.video & 2 ? k8.shared : NULL;  // the sprites' list and 4 KB of RAM after it
	k8Map(0x0000, 0x0FFF, low, low);
	k8Map(0x2000, 0x3FFF, high, high);
	k8Map(0x4000, 0x5FFF, k8.ram, k8.ram);
	k8Map(0x6000, 0x7FFF, k8Rom((k8.bank & 0x3Fu) * BANK, BANK), NULL);
	k8Map(0x8000, 0xFFFF, k8Rom(0x78000, 0x8000), NULL);
}

static void simpsonsVideo(uint8_t data) {
	if (saveWrite(data) && !(data & 4)) {
		k8.cpu.firq = 0;
	}
}

static unsigned listWord(unsigned at) {
	return (unsigned) (k8.shared[2 * at] << 8 | k8.shared[2 * at + 1]);
}

// The list goes to the 053247, those that are seen one after another
static void simpsonsLine(unsigned line) {
	if (line != k8Hw.blank || !k053246Takes(&k8.packed)) {
		return;
	}
	unsigned to = 0;
	for (unsigned from = 0; from < K053247_SPRITES * K053247_WORDS; from += K053247_WORDS) {
		unsigned const first = listWord(from);
		for (unsigned i = 0; (first & 0x8000) && (first & 0xFF) && i < K053247_WORDS; i++) {
			k8.packed.ram[to++] = (uint16_t) listWord(from + i);
		}
	}
	for (; to < K053247_SPRITES * K053247_WORDS; to += K053247_WORDS) {
		k8.packed.ram[to] = 0;
	}
	k8.more[0] = 0;
	k8DueDots(TOLD);
}

static void simpsonsDone(void) {
	if (k8.more[0]) {
		k8.cpu.firq = 0;
	} else {
		k8.cpu.firq = k8.video & 4 ? K8_BY_BOARD : k8.cpu.firq;
		k8.more[0] = 1;
		k8DueAfter(HELD);
	}
}

// --- vendetta, esckids ---

enum { BUSY = K8_DOT_HERTZ / 4000 };  // dots that the copy of the sprites' list takes. (MAME's 250 microseconds.)

static void vendettaTile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	c->code |= (c->color & 3) << 8 | (c->color & 0x30) << 6 | (c->color & 0x0C) << 10 | bank << 14;
	c->color = order.colors[layer] + (c->color >> 6);
}

static void vendettaSprite(struct K053247Cell* c) {
	c->is.under = k053251Under(&order, (c->is.color & 0x3E0) >> 4);
	c->is.color = order.sprites + (c->is.color & 0x1F);
}

static void vendettaShow(struct KonamiPicture* p) {
	static const uint8_t source[SOURCES] = { 2, 3, 4 };
	mapsShow(p, source, true);
	k053247Draw(&k8.packed, &k8Hw.packed, p);
}

static void vendettaMap(void) {
	uint8_t* const list = k8.video & 1 ? k8.shared : NULL;
	uint8_t* const colors = k8.video & 1 ? k8.colors : NULL;
	k8Map(0x0000, 0x1FFF, k8Rom(k8.bank * (uint32_t) BANK, BANK), NULL);
	k8Map(0x2000, 0x3FFF, k8.ram, k8.ram);
	k8Map(0x4000, 0x4FFF, list, list);
	k8Map(0x6000, 0x6FFF, colors, colors);
	k8Map(0x8000, 0xFFFF, k8Rom(0x38000, 0x8000), NULL);
}

static void esckidsMap(void) {
	uint8_t* const list = k8.video & 1 ? k8.shared : NULL;
	uint8_t* const colors = k8.video & 1 ? k8.colors : NULL;
	k8Map(0x0000, 0x1FFF, k8.ram, k8.ram);
	k8Map(0x2000, 0x2FFF, list, list);
	k8Map(0x4000, 0x4FFF, colors, colors);
	k8Map(0x6000, 0x7FFF, k8Rom(k8.bank * (uint32_t) BANK, BANK), NULL);
	k8Map(0x8000, 0xFFFF, k8Rom(0x18000, 0x8000), NULL);
}

static void vendettaLines(uint8_t data) {
	if (data < 0x1C) {
		lines(data);
	}
}

static void vendettaVideo(uint8_t data) {
	if (saveWrite(data) && !(data & 0x40)) {
		k8.cpu.irq &= ~K8_BY_BOARD;
	}
}

static void vendettaLine(unsigned line) {
	if (line != k8Hw.blank) {
		return;
	}
	k8.cpu.irq |= k8.video & 0x40 ? K8_BY_BOARD : 0;
	if (k053246Takes(&k8.packed)) {
		for (unsigned i = 0; i < LIST / 2; i++) {
			k8.packed.ram[i] = (uint16_t) listWord(i);
		}
		k8DueDots(BUSY);
	}
}

static void vendettaDone(void) {
}

static uint8_t vendettaRead(uint16_t address) {
	const struct Spot* const s = spotAt((unsigned) address - kind->window);
	uint8_t const data = windowRead(address);
	return s && s->what == K8_EEPROM ? (uint8_t) ((data & ~8) | k8.waits << 3) : data;
}

// --- The board ---

static const struct Spot parodiusSpots[] = { { 0x0C, 0x0C, K8_P1 }, { 0x0D, 0x0D, K8_P2 }, { 0x0E, 0x0E, K8_DSW3 }, { 0x0F, 0x0F, K8_DSW1 },
	{ 0x10, 0x10, K8_DSW2 }, { 0x20, 0x2F, ZOOMED }, { 0x30, 0x3F, ORDER }, { 0x40, 0x40, DOG_CONTROL }, { 0x44, 0x44, VIDEO }, { 0x48, 0x48, ASK },
	{ 0x4C, 0x4D, KDSC }, { 1, 0, 0 } };
static const struct Spot surpratkSpots[] = { { 0x0C, 0x0C, K8_P1 }, { 0x0D, 0x0D, K8_P2 }, { 0x0E, 0x0E, K8_DSW3 }, { 0x0F, 0x0F, K8_DSW1 },
	{ 0x10, 0x10, K8_DSW2 }, { 0x20, 0x2F, ZOOMED }, { 0x30, 0x3F, ORDER }, { 0x40, 0x40, DOG_CONTROL }, { 0x44, 0x44, VIDEO }, { 0x50, 0x51, MUSIC }, { 1, 0, 0 } };
static const struct Spot simpsonsSpots[] = { { 0x00, 0x00, K8_COIN }, { 0x01, 0x01, K8_TEST }, { 0x10, 0x10, K8_P1 }, { 0x11, 0x11, K8_P2 },
	{ 0x12, 0x12, K8_P3 }, { 0x13, 0x13, K8_P4 }, { 0x20, 0x27, PACKED }, { 0x30, 0x3F, ORDER }, { 0x40, 0x40, CONTROL }, { 0x42, 0x42, VIDEO },
	{ 0x44, 0x44, ASK }, { 0x46, 0x47, KDSC }, { 0x48, 0x49, PACKED_ROM }, { 0x4A, 0x4A, DOG }, { 1, 0, 0 } };
static const struct Spot vendettaSpots[] = { { 0x00, 0x1F, BOXES }, { 0x20, 0x2F, ORDER }, { 0x30, 0x37, PACKED }, { 0x40, 0x40, K8_P1 },
	{ 0x41, 0x41, K8_P2 }, { 0x42, 0x42, K8_P3 }, { 0x43, 0x43, K8_P4 }, { 0x50, 0x50, K8_EEPROM }, { 0x51, 0x51, K8_SERVICE }, { 0x60, 0x60, CONTROL },
	{ 0x62, 0x62, VIDEO }, { 0x64, 0x64, ASK }, { 0x66, 0x67, KDSC }, { 0x68, 0x69, PACKED_ROM }, { 0x6A, 0x6A, DOG }, { 1, 0, 0 } };
static const struct Spot esckidsSpots[] = { { 0x00, 0x00, K8_P1 }, { 0x01, 0x01, K8_P2 }, { 0x02, 0x02, K8_P3 }, { 0x03, 0x03, K8_P4 },
	{ 0x12, 0x12, K8_EEPROM }, { 0x13, 0x13, K8_SERVICE }, { 0x20, 0x27, PACKED }, { 0x30, 0x3F, ORDER }, { 0x40, 0x4F, TIMING }, { 0x50, 0x50, CONTROL },
	{ 0x52, 0x52, VIDEO }, { 0x54, 0x54, ASK }, { 0x56, 0x57, KDSC }, { 0x58, 0x59, PACKED_ROM }, { 1, 0, 0 } };

#define KDSC_ROMS { .program = "audiocpu", .kdsc = "k053260" }
static const struct K8Machine machines[] = {
	{ .name = "parodius", .own = true, .wires = K8_TILES_IRQ, .left = 16, .width = 288, .colors = 2048,
		.tilesRom = "k052109", .tile = parodiusTile, .zoomedRom = "k053245", .zoomed = parodiusSprite,
		.map = parodiusMap, .read = windowRead, .write = windowWrite, .lines = lines, .show = parodiusShow, .ramAt = 0x0000,
		.sound = &konamiSoundParodius, .roms = KDSC_ROMS },
	{ .name = "surpratk", .own = true, .wires = K8_TILES_IRQ, .left = 0, .width = 320, .colors = 2048, .shade = k8ShadeRed,
		.tilesRom = "k052109", .tile = surpratkTile, .zoomedRom = "k053244", .zoomed = parodiusSprite, .far = true,
		.map = surpratkMap, .read = windowRead, .write = windowWrite, .lines = lines, .show = parodiusShow, .done = musicLook, .ramAt = 0x0000,
		.sound = &konamiSoundSurpratk },
	{ .name = "rollerg", .own = true, .left = 16, .width = 288, .colors = 1024,
		.zoomRom = { "k051316" }, .zoomBits = { 4 }, .zoom = { rollergTile }, .zoomRight = 22, .zoomDown = 1,
		.zoomedRom = "k053244", .zoomed = rollergSprite, .spritesRight = -3, .spritesUp = -1,
		.map = rollergMap, .read = rollergRead, .write = rollergWrite, .lines = lines, .line = rollergLine, .show = rollergShow, .ramAt = 0x2000,
		.sound = &konamiSoundRollerg, .roms = KDSC_ROMS },
	{ .name = "simpsons", .own = true, .after = true, .wires = K8_TILES_IRQ, .left = 0, .width = 320, .colors = 2048,
		.tilesRom = "k052109", .tile = simpsonsTile, .packedRom = "k053246", .packed = simpsonsSprite, .spritesRight = -43, .spritesUp = 23,
		.map = simpsonsMap, .read = windowRead, .write = windowWrite, .lines = lines, .line = simpsonsLine, .done = simpsonsDone, .show = simpsonsShow, .ramAt = 0x4000,
		.sound = &konamiSoundSimpsons, .roms = KDSC_ROMS },
	{ .name = "vendetta", .own = true, .left = 8, .width = 304, .colors = 2048,
		.tilesRom = "k052109", .tile = vendettaTile, .packedRom = "k053246", .packed = vendettaSprite, .spritesRight = -43, .spritesUp = 6,
		.map = vendettaMap, .read = vendettaRead, .write = windowWrite, .lines = vendettaLines, .line = vendettaLine, .done = vendettaDone,
		.show = vendettaShow, .ramAt = 0x2000,
		.sound = &konamiSoundVendetta, .roms = KDSC_ROMS },
	{ .name = "esckids", .own = true, .left = 0, .width = 320, .first = 8, .seen = 240, .colors = 2048,
		.tilesRom = "k052109", .tile = parodiusTile, .packedRom = "k053246", .packed = vendettaSprite, .spritesRight = 5, .spritesUp = 6,
		.map = esckidsMap, .read = vendettaRead, .write = windowWrite, .lines = vendettaLines, .line = vendettaLine, .done = vendettaDone,
		.show = vendettaShow, .ramAt = 0x0000,
		.sound = &konamiSoundVendetta, .roms = KDSC_ROMS },
};
enum { MACHINES = sizeof(machines) / sizeof(machines[0]) };
static const struct Kind kinds[MACHINES] = {
	{ .spots = parodiusSpots, .window = 0x2000, .video = justVideo },
	{ .spots = surpratkSpots, .window = 0x4000, .video = justVideo },
	{ .spots = parodiusSpots, .video = justVideo },  // (rollerg has its own ways)
	{ .spots = simpsonsSpots, .window = 0x0000, .savePort = K8_TEST, .saveBit = 4, .saveIn = 7, .lowReads = true, .video = simpsonsVideo },
	{ .spots = vendettaSpots, .window = 0x4000, .savePort = K8_EEPROM, .saveBit = 0, .saveIn = 5, .video = vendettaVideo },
	{ .spots = esckidsSpots, .window = 0x2000, .savePort = K8_EEPROM, .saveBit = 0, .saveIn = 5, .video = vendettaVideo },
};

static void saveLoaded(void) {
	eepromLoaded(&eeprom);
}

static bool load(char* problem, size_t size) {
	if (!k8Load(machines, MACHINES, problem, size)) {
		return false;
	}
	kind = &kinds[k8Hw.machine - machines];
	if (kind->saveIn) {
		const struct ArcMemory* const first = arcMemory("eeprom");
		memset(eeprom.data, 0xFF, sizeof(eeprom.data));
		if (first && first->size == sizeof(eeprom.data)) {
			memcpy(eeprom.data, first->data, sizeof(eeprom.data));
		}
		arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	}
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), saveLoaded);
	unsigned const banked = k8Hw.machine->zoomedRom && kind->window ? 0x800 : 0;  // (the comparison doesn't see a bank's part of the work RAM)
	arcWatched[0] = (struct ArcWork) { k8.ram + banked, 0x2000, k8Hw.machine->ramAt + banked };
	arcWatched[1] = (struct ArcWork) { k8.colors, sizeof(k8.colors), 0 };
	arcWatched[2] = (struct ArcWork) { k8.tiles.ram, sizeof(k8.tiles.ram), 0 };
	arcWatched[3] = k8Hw.machine->packedRom ? (struct ArcWork) { (uint8_t*) k8.packed.ram, sizeof(k8.packed.ram), 0 }
		: (struct ArcWork) { (uint8_t*) watched, sizeof(watched), 0 };
	arcWatched[4] = (struct ArcWork) { k8.turned[0].ram, sizeof(k8.turned[0].ram), 0 };
	return true;
}

static void power(void) {
	eepromPower(&eeprom, EEPROM_ER5911);
	k8Power();
}

static void frame(void) {
	bool const longer = k8.late && k8Hw.machine->after;
	k8Frame();
	eepromFrame(&eeprom, (int32_t) ((int64_t) K8_LINE * (longer ? 2 * K8_LINES - K8_SEEN : K8_LINES) * 1000000 / K8_DOT_HERTZ));
	if (arcMameLike) {
		k053245Words(&k8.zoomed, watched);
	}
}

const struct ArcBoard k90Board = { "Konami's 8-bit boards with the 053245 or the 053247", load, k8Unload, power, frame, k8Mode };

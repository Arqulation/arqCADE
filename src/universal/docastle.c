/* Copyright (c) Brad Oliver
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's universal/docastle.cpp (BSD-3-Clause). */

#include "docastle.h"
#include "../crtc6845.h"
#include "../msm5205.h"
#include "../sn.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

// Two Z80s that hand each other bytes through one latch: at each access to it the first waits until the second has been there, too. The second one
// reads the controls and plays the sounds. (A third brings the list of the sprites to the chip that shows them. Nothing else comes of it, so it is left
// out here, as it is in MAME.) An HD6845S gives the picture its timing.
enum { MAIN, SUB, CPUS };
enum { HERTZ = 4000000 };                              // of all the processors and the sound chips
// A tick is so short that a cycle of a Z80 and a character of the HD6845S, at 9.828 MHz / 16, have a whole number of them
enum { CYCLE = 2457, CHARACTER = 16000 };
#define TICKS_SECOND ((double) CYCLE * HERTZ)
enum { COLUMNS = 39, LINES = 264, LINE = COLUMNS * CHARACTER, SLICE = 8 * LINE };  // until the program has said so itself
enum { LEFT = 8, WIDTH = 240, HEIGHT = 192, FIRST = 32, SIDE = 256, LAST = SIDE - 1 };  // what is seen of a map of 256 x 256 dots
enum { ACCESS = 3, PORT = 4, LAG = 24 };               // cycles: of a memory's access, of a port's, and more than any instruction has before its access
enum { READY = 32 };                                   // cycles that a write to a SN76489A takes
enum { PATIENCE = 200000 };                            // cycles after which the second processor doesn't come any more
enum { DOG = 179 };                                    // pictures in 3 seconds
enum { NOTES = 4, STEPS_SAMPLE = 5, SAMPLE = STEPS_SAMPLE * SN_CLOCKS };  // cycles of a sample
enum { VOICE_HERTZ = 8000, VOICE_SAMPLE = HERTZ / VOICE_HERTZ, VOICE_FIRST = VOICE_SAMPLE + 62, VOICE_PART = 0x8000 };  // of the MSM5205
enum { RAM = 0, RAM_SIZE = 0x1800, SPRITES = 0x1800, SPRITES_SIZE = 0x200, CODES = 0x1C00, MAP_SIZE = 0x400, HOWS = 0x2000, SUB_RAM = 0x2400,
	SUB_RAM_SIZE = 0x800, RAM_ALL = 0x2C00 };
enum Port { NOTHING, DSW2, DSW1, JOYS, JOYS2, BUTTONS, NOTHING_2, SYSTEM, PORTS };  // as the TMS1025s have them

static struct {
	struct ArcZ80 cpu[CPUS];
	struct Crtc6845 crtc;
	struct Sn notes[NOTES];
	struct Msm5205 voice;
	struct ArcClock clock, steps;
	int64_t asked, came;                               // when the first processor began to wait for the second, and when that one came
	int64_t voiceAt;                                   // the MSM5205's next sample
	int32_t length, unseen;                            // ticks of a picture, and of the blank ahead of it
	int32_t origin;                                    // the beginning of the first line that is seen, of this picture or the one before
	int32_t voicePlace, voiceEnd;                      // nibbles
	int32_t level;
	uint8_t latch, before;                             // the byte between the two, and the one before it
	uint8_t waits;
	uint8_t chosen, port;                              // the port that is read next, and what was read last
	uint8_t turned;
	uint8_t voiceHow, voiceIdle;
	uint8_t dog, dogOn;
	uint8_t spare[2];
	uint8_t ram[RAM_ALL];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* ports[PORTS];
	struct ArcTiles tiles, sprites;
	const uint8_t* voice;
	uint32_t voiceSize;
	uint32_t colors[256];
} hw;
static struct ArcZ80Bus bus[CPUS];
static struct ArcStream noteStreams[NOTES], voiceStream;

struct Machine {
	const char* name;
	uint16_t rom, ram, more, moreEnd;                  // the first program's ROM is below `rom`, and between `more` and moreEnd
	uint16_t nmi, voice;
	uint16_t subLatch, subNotes;
	bool mirrored;                                     // the maps can be seen 800h higher as well
	bool lowFront;                                     // dots of 0 to 7 are ahead of the sprites, and not those of 8 to 15
};
static const struct Machine machines[] = {
	{ "docastle", 0x8000, 0x8000, 0, 0, 0xE000, 0, 0xA000, 0xE000, true, false },
	{ "dorunrun", 0x2000, 0x2000, 0x4000, 0xA000, 0xB800, 0, 0xE000, 0xA000, false, true },
	{ "idsoccer", 0x4000, 0x4000, 0x6000, 0xA000, 0xE000, 0xC000, 0xA000, 0xE000, true, true },
};

// --- When what happens ---

static int64_t cycleOf(int64_t ticks) {
	return arcCycles(&board.clock, (uint64_t) ticks);
}

// The second processor is interrupted where bit 6 of the address that the HD6845S puts out has become 1 at the end of a line.
static bool bit6(const struct Crtc6845Picture* p, unsigned line) {
	return (p->start + line / p->tall * p->width + board.crtc.reg[2]) >> 6 & 1;
}

static int64_t riseNext(int64_t after) {
	struct Crtc6845Picture p;
	if (board.crtc.counts && crtc6845Picture(&board.crtc, &p)) {
		int64_t const line = (int64_t) p.columns * CHARACTER;
		bool was = bit6(&p, p.lines - 1);
		for (unsigned n = 0; n < 3 * p.lines; n++) {
			bool const on = bit6(&p, n % p.lines);
			int64_t const at = board.origin + n * line + board.crtc.reg[2] * CHARACTER;
			if (on && !was && at >= 0 && cycleOf(at) > after) {
				return cycleOf(at);
			}
			was = on;
		}
	}
	return INT64_MAX;
}

// The first one's interrupt is the vertical sync itself. (So MAME has it. The schematics say the cursor's pin, which would be the start of the picture.)
static int64_t syncNext(int64_t after, bool begins) {
	struct Crtc6845Picture p;
	if (board.crtc.counts && crtc6845Picture(&board.crtc, &p)) {
		int64_t const line = (int64_t) p.columns * CHARACTER;
		unsigned const width = board.crtc.reg[3] >> 4 ? board.crtc.reg[3] >> 4 : 16;
		for (int64_t at = board.origin + (board.crtc.reg[7] * p.tall + (begins ? 0 : width)) * line; at < INT32_MAX; at += p.lines * line) {
			if (at >= 0 && cycleOf(at) > after) {
				return cycleOf(at);
			}
		}
	}
	return INT64_MAX;
}

static void mainEvent(int64_t now) {
	struct ArcZ80* const p = &board.cpu[MAIN];
	while (p->event <= now) {
		p->irq ^= 1;
		p->event = syncNext(p->event, !p->irq);
	}
}

static void subEvent(int64_t now) {
	struct ArcZ80* const p = &board.cpu[SUB];
	while (p->event <= now) {
		p->irq = 1;
		p->event = riseNext(p->event);
	}
}

static void subTaken(void) {
	board.cpu[SUB].irq = 0;
}

static void crtcWrite(unsigned port, uint8_t data) {
	struct Crtc6845Picture p;
	int64_t const cycle = arcZ80Now() - PORT;
	int32_t const now = (int32_t) arcTicks(&board.clock, cycle);
	crtc6845To(&board.crtc, now, CHARACTER, board.unseen);
	crtc6845Write(&board.crtc, port, data);
	if (port && crtc6845Picture(&board.crtc, &p)) {
		int32_t const line = (int32_t) p.columns * CHARACTER;
		board.length = (int32_t) p.lines * line, board.unseen = (int32_t) (p.lines - p.height) * line;
		crtc6845To(&board.crtc, now, CHARACTER, board.unseen);
		board.origin = crtc6845Next(&board.crtc, CHARACTER) - board.length;
		board.cpu[MAIN].event = syncNext(cycle, !board.cpu[MAIN].irq);
		board.cpu[SUB].event = riseNext(cycle);
	}
}

// --- The sound ---

static void noteTo(unsigned n, uint64_t ticks) {
	snTo(&board.notes[n], STEPS_SAMPLE, arcCycles(&board.steps, ticks), &noteStreams[n]);
}

static void noteWrite(unsigned n, uint8_t data) {
	noteTo(n, arcTicks(&board.clock, arcZ80Now() - ACCESS));
	snWrite(&board.notes[n], data);
	arcZ80Wait(READY - ACCESS);
}

static void voiceTo(int64_t cycles) {
	for (; hw.voice && board.voiceAt <= cycles; board.voiceAt += VOICE_SAMPLE) {
		uint32_t const place = (uint32_t) board.voicePlace;
		board.voiceIdle |= board.voicePlace >= board.voiceEnd || place / 2 >= hw.voiceSize;
		if (board.voiceIdle) {
			msm5205Reset(&board.voice);
			board.level = 0;
		} else {
			board.level = msm5205Next(&board.voice, place & 1 ? hw.voice[place / 2] & 15u : hw.voice[place / 2] >> 4);
			board.voicePlace++;
		}
		arcStreamAdd(&voiceStream, board.level, board.level);
	}
}

static void voiceWrite(uint8_t data) {
	uint8_t const falls = board.voiceHow & (uint8_t) ~data;
	voiceTo(arcZ80Now() - ACCESS);
	board.voiceIdle |= falls >> 7;
	if (falls & 0x40) {
		board.voicePlace = (data & 3) * VOICE_PART, board.voiceEnd = board.voicePlace + VOICE_PART;
		board.voiceIdle = 0;
	}
	board.voiceHow = data;
}

// --- Between the two processors ---

enum { GIVES = 1, TAKES };                             // what the first one waits with

// The second one goes on until it comes to the latch, at `now` or later. Gives the time.
static int64_t wait(int64_t now, uint8_t with) {
	board.asked = now, board.came = now + PATIENCE, board.waits = with;
	arcZ80Run(&board.cpu[SUB], &bus[SUB], board.came);
	board.waits = 0;
	return board.came;
}

// The second one is there: the byte that it finds, or that it changes. (An instruction of its that has begun before the first one's write can come to
// the latch before that, too.)
static uint8_t* subAtLatch(void) {
	int64_t const now = arcZ80Now() - ACCESS;
	if (board.waits == GIVES && now < board.asked) {
		return &board.before;
	} else if (board.waits && now >= board.asked) {
		board.came = now, board.waits = 0;
		arcZ80Stop();
	}
	return &board.latch;
}

static uint8_t mainTakes(void) {
	int64_t const now = arcZ80Now() - ACCESS;
	arcZ80Wait(wait(now, TAKES) - now);                // (its access begins anew then)
	return board.latch;
}

static void mainGives(uint8_t data) {
	int64_t const now = arcZ80Now() - ACCESS;
	board.before = board.latch, board.latch = data;
	int64_t const more = wait(now, GIVES) + 1 - now - ACCESS;
	arcZ80Wait(more > 0 ? more : 0);
}

static uint8_t mainRead(uint16_t at) {
	if (at >= 0xA000 && at < 0xA800) {
		return mainTakes();
	} else if (hw.voice && at == hw.machine->voice) {
		voiceTo(arcZ80Now() - ACCESS);
		return board.voiceIdle ? 0 : 0x80;
	}
	return 0;
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at >= 0xA000 && at < 0xA800) {
		mainGives(data);
	} else if (at == 0xA800) {
		board.dog = 0, board.dogOn = 1;
	} else if (at == hw.machine->nmi) {
		arcZ80Run(&board.cpu[SUB], &bus[SUB], arcZ80Now());
		board.cpu[SUB].nmi = 1;
	} else if (hw.voice && at == hw.machine->voice) {
		voiceWrite(data);
	}
}

static void mainOut(uint16_t port, uint8_t data) {
	if (!(port & 0xFD)) {
		crtcWrite(port >> 1 & 1, data);
	}
}

// Two TMS1025s give the port that the last access has chosen, and this one chooses the next. The address also turns the picture round.
static uint8_t controls(uint16_t at) {
	board.port = board.chosen ? (uint8_t) *hw.ports[board.chosen] : board.port;
	board.chosen = at & 7, board.turned = at >> 7 & 1;
	return board.port;
}

static uint8_t subRead(uint16_t at) {
	if (at >> 11 == hw.machine->subLatch >> 11) {
		return *subAtLatch();
	}
	return (at & 0xFF78) == 0xC000 ? controls(at) : 0;
}

static void subWrite(uint16_t at, uint8_t data) {
	if (at >> 11 == hw.machine->subLatch >> 11) {
		*subAtLatch() = data;
	} else if (at >> 12 == hw.machine->subNotes >> 12 && !(at & 0x3FF)) {
		noteWrite(at >> 10 & 3, data);
	} else if ((at & 0xFF78) == 0xC000) {
		board.turned = at >> 7 & 1;
	}
}

// --- The picture ---

// Of two sprites the later one in the list is ahead of the other. A dot of 15 can't be seen, but hides those of the sprites behind it.
enum { HIDDEN = 0x100, SHOWN = 0x200 };

static void sprite(uint16_t* over, const uint8_t* s) {
	bool const many = hw.sprites.count > 256;
	unsigned const code = many ? s[3] | (s[2] & 0x10u) << 4 | (s[2] & 0x80u) << 2 : s[3], color = s[2] & (many ? 0x0Fu : 0x1Fu);
	bool const flipX = (s[2] >> 6 & 1) != board.turned, flipY = (many ? 0 : s[2] >> 7) != board.turned;
	int const side = hw.sprites.width, x = ((s[1] + 8) & 0xFF) - 8, y = s[0];
	int const left = board.turned ? SIDE - side - x : x, top = (board.turned ? SIDE - side - y : y) - FIRST;
	const uint8_t* const dots = hw.sprites.dots + code % hw.sprites.count * (unsigned) (side * side);
	for (int i = 0; i < side * side; i++) {
		int const column = i % side, row = i / side, atX = left + (flipX ? side - 1 - column : column), atY = top + (flipY ? side - 1 - row : row);
		if (dots[i] >= 8 && atX >= 0 && atX < SIDE && atY >= 0 && atY < HEIGHT && !over[atY * SIDE + atX]) {
			over[atY * SIDE + atX] = (uint16_t) (dots[i] == 15 ? HIDDEN : SHOWN | color << 3 | (dots[i] & 7u));
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint16_t over[HEIGHT * SIDE];
	memset(over, 0, sizeof(over));
	for (unsigned i = SPRITES_SIZE / 4; i-- > 0;) {
		sprite(over, board.ram + SPRITES + 4 * i);
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		uint32_t* const to = arcPicture + y * arcOutput.width;
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const mapX = board.turned ? LAST - LEFT - x : LEFT + x, mapY = board.turned ? LAST - FIRST - y : FIRST + y;
			unsigned const cell = mapY / 8 * (SIDE / 8) + mapX / 8, how = board.ram[HOWS + cell], code = board.ram[CODES + cell] | (how & 0x20) << 3;
			unsigned const dot = hw.tiles.dots[code % hw.tiles.count * 64 + mapY % 8 * 8 + mapX % 8], sprites = over[y * SIDE + LEFT + x];
			bool const front = (dot < 8) == hw.machine->lowFront;
			to[x] = hw.colors[!front && (sprites & SHOWN) ? sprites & 0xFF : (how & 0x1F) << 3 | (dot & 7)];
		}
	}
}

// --- Loading ---

static void stateLoaded(void) {
	struct Crtc6845Picture p;
	arcClockRate(&board.clock, 1, CYCLE);
	arcClockRate(&board.steps, 1, CYCLE * SN_CLOCKS);
	for (unsigned i = 0; i < CPUS; i++) {              // (the second one may be behind the frame's start)
		int64_t const clock = board.cpu[i].clock;
		arcZ80Loaded(&board.cpu[i]);
		board.cpu[i].clock = clock < -LAG || clock > PATIENCE + LAG ? 0 : clock;
	}
	for (unsigned i = 0; i < NOTES; i++) {
		snLoaded(&board.notes[i]);
		arcStreamLoaded(&noteStreams[i]);
	}
	msm5205Loaded(&board.voice);
	arcStreamLoaded(&voiceStream);
	crtc6845Loaded(&board.crtc);
	bool const fine = crtc6845Picture(&board.crtc, &p);
	int32_t const line = fine ? (int32_t) p.columns * CHARACTER : LINE;
	board.length = (fine ? (int32_t) p.lines : LINES) * line, board.unseen = (fine ? (int32_t) (p.lines - p.height) : LINES - HEIGHT) * line;
	board.origin = board.origin <= -board.length || board.origin > board.length ? 0 : board.origin;
	board.voiceAt = board.voiceAt < 0 || board.voiceAt > PATIENCE + LAG + VOICE_SAMPLE ? 0 : board.voiceAt;
	board.voicePlace &= 0x3FFFF, board.voiceEnd &= 0x3FFFF;
	board.chosen &= 7, board.turned &= 1, board.voiceIdle &= 1, board.waits = 0, board.dogOn &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool graphicsLoad(void) {
	const struct ArcMemory* const letters = arcMemory("gfx1"), * const shapes = arcMemory("gfx2"), * const proms = arcMemory("proms");
	if (!letters || !shapes || !proms || proms->size < 0x100) {
		return false;
	}
	struct ArcLayout const small = { 8, 8, 4, (uint32_t) letters->size / 32, 256, { 0, 1, 2, 3 }, { 0, 4, 8, 12, 16, 20, 24, 28 }, { 0, 32, 64, 96, 128, 160,
		192, 224 } };
	struct ArcLayout const large = { 16, 16, 4, (uint32_t) shapes->size / 128, 1024, { 0, 1, 2, 3 }, { 0, 4, 8, 12, 16, 20, 24, 28, 32, 36, 40, 44, 48, 52, 56,
		60 }, { 0, 64, 128, 192, 256, 320, 384, 448, 512, 576, 640, 704, 768, 832, 896, 960 } };
	for (unsigned i = 0; i < 256; i++) {
		unsigned const c = proms->data[i];
		unsigned const red = (c >> 5 & 1) * 0x23 + (c >> 6 & 1) * 0x4B + (c >> 7 & 1) * 0x91, green = (c >> 2 & 1) * 0x23 + (c >> 3 & 1) * 0x4B + (c >> 4 & 1) * 0x91;
		hw.colors[i] = red << 16 | green << 8 | ((c & 1) * 0x52 + (c >> 1 & 1) * 0xAD);
	}
	return arcTilesLoad(&hw.tiles, letters, &small) && arcTilesLoad(&hw.sprites, shapes, &large);
}

static void mainMap(const uint8_t* rom) {
	const struct Machine* const m = hw.machine;
	struct ArcZ80Bus* const b = &bus[MAIN];
	uint8_t* const r = board.ram;
	b->readOther = mainRead, b->writeOther = mainWrite, b->out = mainOut, b->event = mainEvent;
	arcZ80Map(b, 0, (uint16_t) (m->rom - 1), rom, NULL);
	if (m->more) {
		arcZ80Map(b, m->more, (uint16_t) (m->moreEnd - 1), rom + m->more, NULL);
	}
	arcZ80Map(b, m->ram, (uint16_t) (m->ram + RAM_SIZE - 1), r + RAM, r + RAM);
	arcZ80Map(b, (uint16_t) (m->ram + RAM_SIZE), (uint16_t) (m->ram + RAM_SIZE + SPRITES_SIZE - 1), NULL, r + SPRITES);
	for (uint32_t at = 0xB000; at < (m->mirrored ? 0xC000u : 0xB800u); at += 0x800) {
		arcZ80Map(b, (uint16_t) at, (uint16_t) (at + MAP_SIZE - 1), r + CODES, r + CODES);
		arcZ80Map(b, (uint16_t) (at + MAP_SIZE), (uint16_t) (at + 2 * MAP_SIZE - 1), r + HOWS, r + HOWS);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { [DSW2] = "DSW2", [DSW1] = "DSW1", [JOYS] = "JOYS", [JOYS2] = "JOYS2", [BUTTONS] = "BUTTONS", [SYSTEM] = "SYSTEM" };
	static const uint32_t nothing = 0;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const second = arcMemory("subcpu"), *const voice = arcMemory("adpcm");
	unload();
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !program || program->size < 0x10000 || !second || second->size < 0x4000) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	} else if (!graphicsLoad()) {
		snprintf(problem, size, "this set's pictures can't be read");
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {             // (a port that nothing is wired to reads as zeros)
		hw.ports[i] = tags[i] && (i != JOYS2 || hw.machine->voice) ? arcPort(tags[i]) : &nothing;
	}
	hw.voice = hw.machine->voice && voice ? voice->data : NULL, hw.voiceSize = voice ? (uint32_t) voice->size : 0;

	memset(bus, 0, sizeof(bus));
	mainMap(program->data);
	bus[SUB].readOther = subRead, bus[SUB].writeOther = subWrite, bus[SUB].event = subEvent, bus[SUB].acknowledge = subTaken;
	arcZ80Map(&bus[SUB], 0x0000, 0x3FFF, second->data, NULL);
	arcZ80Map(&bus[SUB], 0x8000, 0x87FF, board.ram + SUB_RAM, board.ram + SUB_RAM);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = TICKS_SECOND / ((double) LINES * LINE);
	arcOutput.soundRate = (double) HERTZ / SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram + RAM, RAM_SIZE, hw.machine->ram };
	arcWatched[1] = (struct ArcWork) { board.ram + SPRITES, SPRITES_SIZE, 0 };
	arcWatched[2] = (struct ArcWork) { board.ram + CODES, MAP_SIZE, 0 };
	arcWatched[3] = (struct ArcWork) { board.ram + HOWS, MAP_SIZE, 0 };
	arcWatched[4] = (struct ArcWork) { board.ram + SUB_RAM, SUB_RAM_SIZE, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned i = 0; i < NOTES; i++) {
		arcStreamPart(&noteStreams[i]);
	}
	arcStreamPart(&voiceStream);
	return true;
}

// --- Running ---

static void reset(void) {
	for (unsigned i = 0; i < CPUS; i++) {
		arcZ80Reset(&board.cpu[i]);
	}
	board.voiceHow = board.chosen = board.turned = board.waits = board.dog = board.dogOn = 0;
	board.voiceIdle = 1;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcClockSet(&board.clock, 1, CYCLE);
	arcClockSet(&board.steps, 1, CYCLE * SN_CLOCKS);
	crtc6845Power(&board.crtc);
	for (unsigned i = 0; i < CPUS; i++) {
		arcZ80Power(&board.cpu[i]);
		board.cpu[i].vector = 0xFF, board.cpu[i].event = INT64_MAX;
	}
	for (unsigned i = 0; i < NOTES; i++) {
		snPower(&board.notes[i]);
		arcStreamSet(&noteStreams[i], arcOutput.soundRate, arcOutput.soundRate, 0.25);
	}
	msm5205Reset(&board.voice);
	arcStreamSet(&voiceStream, VOICE_HERTZ, arcOutput.soundRate, 0.40 * 8);
	board.voiceAt = VOICE_FIRST;
	board.length = LINES * LINE, board.unseen = (LINES - HEIGHT) * LINE;
	reset();
}

static int32_t sooner(int32_t a, int32_t b) {
	return a < b ? a : b;
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	int32_t at = 0;
	while (at < board.crtc.blank + board.length) {
		at = sooner(sooner(at + SLICE, board.crtc.blank + board.length), crtc6845Next(&board.crtc, CHARACTER));
		arcZ80Run(&board.cpu[MAIN], &bus[MAIN], cycleOf(at));
		arcZ80Run(&board.cpu[SUB], &bus[SUB], cycleOf(at) - LAG);  // (never ahead of the first one, which may be about to give it something)
		crtc6845To(&board.crtc, at, CHARACTER, board.unseen);
	}
	show();
	for (unsigned i = 0; i < NOTES; i++) {
		noteTo(i, (uint64_t) at);
	}
	voiceTo(cycleOf(at));
	unsigned const n = noteStreams[0].count ? noteStreams[0].count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < NOTES; i++) {
		arcStreamMix(&noteStreams[i], sums, n);
	}
	arcStreamMix(&voiceStream, sums, n);
	arcSoundFinish(sums, n);

	int64_t const cycles = arcClockFrame(&board.clock, (uint64_t) at), steps = arcClockFrame(&board.steps, (uint64_t) at);
	for (unsigned i = 0; i < CPUS; i++) {
		arcZ80Frame(&board.cpu[i], cycles);
	}
	for (unsigned i = 0; i < NOTES; i++) {
		snFrame(&board.notes[i], steps);
	}
	board.voiceAt -= hw.voice ? cycles : 0;
	crtc6845Frame(&board.crtc, at);
	for (board.origin -= at; board.origin + board.length <= 0; board.origin += board.length) {
	}
	board.dog += board.dogOn;
	if (board.dog > DOG) {
		reset();
	}
}

static void mode(void) {
}

const struct ArcBoard docastleBoard = { "Universal docastle", load, unload, power, frame, mode };

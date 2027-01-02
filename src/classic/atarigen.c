/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/atarigen.cpp, atariscom.cpp, vindictr.cpp, klax.cpp, blstroid.cpp, xybots.cpp, toobin.cpp and eprom.cpp (BSD-3-Clause). */

#include "atarigen.h"

#include <stdio.h>
#include <string.h>

enum { QUANTUM = 60, WATCHDOG = 180 };        // the usual turns a second; and the blanks that a watchdog waits for where nothing else is said
enum LaterWhat { LATER_COMMAND, LATER_ANSWER, LATER_RESET, LATER_HOLD, LATER_SOUND };

struct AtariGen atari;
struct Arc68kBus atariBus[ATARI_MAINS];
struct Arc68020Bus atariTwentyBus;

static const struct AtariMachine* const machines[] = {
	&vindictrMachine, &klaxMachine, &klaxBootleg, &blstroidMachine, &xybotsMachine, &toobinMachine, &epromMachine, &epromKlax, &epromGuts,
	&thunderjMachine, &batmanMachine, &reliefMachine, &shuuzMachine, &offtwallMachine, &skullxboMachine, &badlandsMachine, &rampartMachine, &arcadeclMachine, &sparkzMachine, &marblmd2Machine,
	&hydraMachine, &hydrapMachine, &pfslap111, &pfslap112, &pfslap113, &pfslap114, &pitfightbMachine,
	&gauntletMachine, &gauntletTwo, &gauntletSecond, &vindctr2Machine,
	&marbleMachine, &peterpakMachine, &indytempMachine, &roadrunnMachine, &roadb109Machine, &roadb110Machine, &reliefs1Machine,
	&g42x200, &g42x400, &gx2x200, &gx2x400, &tmekMachine, &primrageMachine, &primrage20Machine,
	&cyberbalMachine, &cyberbal2pMachine, &cyberbaltMachine,
};
static struct {
	const struct AtariMachine* m;
	struct AtariPace pace;
	int64_t line, frame;
	struct Turns turns;
	const struct AtariGuard* guard;
	bool isWatched;                           // the SLAPSTIC waits for an address that may be anywhere
} hw;
static struct {                               // the first processor's pages while they are taken off its bus for that
	const uint8_t* read[ARC_68K_PAGES];
	uint8_t* write[ARC_68K_PAGES];
} pages;
static int running = -1;                      // the main processor that does
static int64_t eventAt;                       // or the time of what happens

static uint16_t dots[2][ARC_WIDTH_MAX * ARC_HEIGHT_MAX];
static struct ArcCanvas canvas, objects;
static uint32_t colors[ATARI_COLORS];
static uint16_t seen[ATARI_PALETTE];          // the palette that they were made from
static bool colorsGood;

// --- Time ---

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}

int64_t atariNow(void) {
	int64_t const at = running < 0 ? eventAt : paced(hw.m->isTwenty ? arc68020Now() : arc68kNow()) * hw.pace.main - atari.early[running];
	return at < 0 ? 0 : at;
}
int64_t atariFrame(void) {
	return hw.frame;
}
const struct AtariPace* atariPace(void) {
	return &hw.pace;
}
void atariClock(struct ArcClock* c, uint64_t hertz, bool isNew) {
	uint64_t const second = (uint64_t) hw.pace.second;
	uint64_t a = second, b = hertz;
	while (b) {
		uint64_t const rest = a % b;
		a = b, b = rest;
	}
	(isNew ? arcClockSet : arcClockRate)(c, hertz / a, second / a);
}

// (MAME says that the picture is at a dot from half a dot before it on)
static int64_t place(void) {
	return atariNow() + hw.pace.dot / 2;
}
int atariLine(void) {
	return (int) ((place() / hw.line + hw.m->height) % hw.m->lines);
}
int atariDot(void) {
	return (int) (place() % hw.line / hw.pace.dot);
}
bool atariBlank(void) {
	return atariNow() < (hw.m->lines - hw.m->height) * hw.line;
}
bool atariLineBlank(void) {
	return atariDot() >= hw.m->width;
}

static int64_t timeOf(int line, int dot) {
	return (line + hw.m->lines - hw.m->height) % hw.m->lines * hw.line + (int64_t) dot * hw.pace.dot;
}
int64_t atariNext(int line, int dot) {
	int64_t const at = timeOf(line, dot);
	return at <= place() ? at + hw.frame : at;
}

// --- Processors ---

static void asksSet(unsigned n) {
	unsigned const asks = atari.asks[n];
	int const level = !asks ? 0 : hw.m->levelsAdd ? (int) asks >> 1 : 31 - __builtin_clz(asks);
	if (hw.m->isTwenty) {
		atari.twenty.irq = level;
	} else {
		arc68kIrq(&atari.main[n], level);
	}
}
void atariAsk(unsigned n, unsigned level, bool on) {
	atari.asks[n] = (uint8_t) (on ? atari.asks[n] | 1u << level : atari.asks[n] & ~(1u << level));
	asksSet(n);
}
void atariStop(void) {
	if (hw.m->isTwenty) {
		arc68020Stop();
	} else {
		arc68kStop();
	}
}
void atariHaltToBlank(void) {
	int const dots = hw.m->lineDots, ends = dots * 9 / 10, dot = atariDot(), wait = ends - dot + (dot >= ends ? dots : 0);
	int64_t const units = (int64_t) wait * hw.pace.dot;
	arc68kWait((unsigned) ((units + hw.pace.main - 1) / hw.pace.main * arcCpuPercent / 100));
}
void atariHold(unsigned n, bool held) {
	laterAdd(&atari.later, atariNow(), LATER_HOLD, (uint8_t) (n << 1 | held));
	atariStop();
}
void atariKick(void) {
	atari.dog = hw.m->dog ? hw.m->dog : WATCHDOG;
}
void atariPut(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// --- The SLAPSTIC ---

static void guardSet(void) {
	bool const watched = slapsticListens(&atari.guard, &hw.guard->w);
	if (watched && !hw.isWatched) {
		memset(atariBus[0].read, 0, sizeof(atariBus[0].read)), memset(atariBus[0].write, 0, sizeof(atariBus[0].write));
	} else if (!watched && hw.isWatched) {
		memcpy(atariBus[0].read, pages.read, sizeof(pages.read)), memcpy(atariBus[0].write, pages.write, sizeof(pages.write));
	}
	hw.isWatched = watched;
}
static void guardSees(uint32_t at) {          // (what is read is still that of the bank before)
	slapsticSee(&atari.guard, &hw.guard->w, at);
	guardSet();
}
static bool isGuarded(uint32_t at) {
	const struct SlapsticWiring* const w = &hw.guard->w;
	return (at & ~w->mirror) >= w->start && (at & ~w->mirror) <= w->end;
}

static uint16_t guardedRead(uint32_t at, uint16_t mask) {
	uint8_t const* const page = pages.read[at >> ARC_68K_PAGE];
	uint16_t data;
	if (isGuarded(at)) {
		data = hw.guard->rom[(atari.guard.bank * hw.guard->size + (at & (hw.guard->size - 1))) >> 1];
	} else if (page) {
		memcpy(&data, page + (at & ((1 << ARC_68K_PAGE) - 2)), 2);
	} else {
		data = hw.m->read(at, mask);
	}
	guardSees(at);
	return data;
}
static void guardedWrite(uint32_t at, uint16_t data, uint16_t mask) {
	uint8_t* const page = pages.write[at >> ARC_68K_PAGE];
	if (page) {
		uint16_t word;
		memcpy(&word, page + (at & ((1 << ARC_68K_PAGE) - 2)), 2);
		atariPut(&word, data, mask);
		memcpy(page + (at & ((1 << ARC_68K_PAGE) - 2)), &word, 2);
	} else if (!isGuarded(at)) {
		hw.m->write(at, data, mask);
	}
	guardSees(at);
}

void atariGuard(const struct AtariGuard* guard) {
	hw.guard = guard;
	memcpy(pages.read, atariBus[0].read, sizeof(pages.read)), memcpy(pages.write, atariBus[0].write, sizeof(pages.write));
	atariBus[0].readOther = guardedRead, atariBus[0].writeOther = guardedWrite;
}

// --- The EEPROM: once unlocked it takes one byte ---

uint16_t atariKeptRead(uint32_t at) {
	return atari.unlocked ? hw.m->open : (uint16_t) ((hw.m->open & 0xFF00) | atari.kept[(at >> 1) % hw.m->kept]);
}
void atariKeptWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (mask & 0xFF && atari.unlocked) {
		atari.kept[(at >> 1) % hw.m->kept] = (uint8_t) data;
		atari.unlocked = 0;
	}
}
void atariKeptUnlock(void) {
	atari.unlocked = 1;
}

// --- The sound board ---

static void talk(int64_t at, enum LaterWhat what, uint8_t data) {
	laterAdd(&atari.later, at, what, data);
	if (running >= 0) {
		atariStop();
	}
}
void atariSoundCommand(uint16_t data, uint16_t mask) {
	if (mask & 0xFF) {
		talk(atariNow(), LATER_COMMAND, (uint8_t) data);
	}
}
uint16_t atariSoundAnswer(uint16_t mask) {
	return mask & 0xFF ? (uint16_t) ((hw.m->open & 0xFF00) | atariJsaAnswer()) : hw.m->open;
}
void atariSoundReset(void) {
	talk(atariNow(), LATER_RESET, 0);
}
void atariSoundHold(bool held, bool all) {
	talk(atariNow(), LATER_SOUND, (uint8_t) (held | all << 1));
}
void atariSoundAnswers(int64_t at, uint8_t data) {
	talk(at, LATER_ANSWER, data);
}
void atariSoundAsks(bool on) {
	atariAsk(0, hw.m->soundLevel, on);
}

// --- Picture ---

void atariColorsOld(void) {
	colorsGood = false;
}
static void colorsMake(void) {
	if (!colorsGood) {
		memset(colors, 0, sizeof(colors));
	}
	for (unsigned i = 0; i < hw.m->palette; i++) {
		if (!colorsGood || seen[i] != atari.palette[i]) {
			seen[i] = atari.palette[i];
			hw.m->color(i, colors);
		}
	}
	colorsGood = true;
}
static void show(int top, int bottom) {
	if (arcPictureSkipped) {
		return;
	}
	if (hw.m->paint) {
		hw.m->paint(top, bottom);
		return;
	}
	colorsMake();
	if (arcOutput.width != canvas.width) {        // one of two monitors
		int const first = arcScreens == ARC_SCREENS_SECOND ? arcOutput.width : 0;
		for (int i = top * arcOutput.width; i < bottom * arcOutput.width; i++) {
			arcPicture[i] = colors[canvas.dots[first + i + i / arcOutput.width * (canvas.width - arcOutput.width)] & (ATARI_COLORS - 1)];
		}
		return;
	}
	int i = top * canvas.width;
	for (; i + 4 <= bottom * canvas.width; i += 4) {       // (four numbers in one read)
		uint64_t four;
		memcpy(&four, canvas.dots + i, sizeof(four));
		four &= (ATARI_COLORS - 1) * UINT64_C(0x0001000100010001);
		uint32_t* const to = arcPicture + i;
		unsigned const last = __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__ ? 0 : 3;
		to[last] = colors[four & 0xFFFF], to[last ^ 1] = colors[four >> 16 & 0xFFFF], to[last ^ 2] = colors[four >> 32 & 0xFFFF], to[last ^ 3] = colors[four >> 48];
	}
	for (; i < bottom * canvas.width; i++) {
		arcPicture[i] = colors[canvas.dots[i] & (ATARI_COLORS - 1)];
	}
}

void atariDrawTo(int line) {
	line = line > hw.m->height ? hw.m->height : line;
	if (line > atari.drawn) {
		canvas.top = objects.top = atari.drawn, canvas.bottom = objects.bottom = line;
		hw.m->draw(&canvas, &objects);
		if (hw.m->colorsAtOnce) {
			show(atari.drawn, line);
		}
		atari.drawn = (int16_t) line;
	}
}

uint16_t atariPens[ATARI_COLORS], atariLetters[2][64][4];

static bool tilesLoad(struct ArcTiles* t, const char* tag, struct ArcLayout l) {
	const struct ArcMemory* const from = arcMemory(tag);
	l.width = l.height = 8;
	for (unsigned i = 0; i < 8; i++) {
		l.y[i] = i * l.step / 8;
	}
	if (!from || from->size * 8 < l.step) {
		return false;
	}
	l.count = (uint32_t) (from->size * 8 / l.step);
	return arcTilesLoad(t, from, &l);
}
bool atariPackedLoad(struct ArcTiles* t, const char* tag) {
	return tilesLoad(t, tag, (struct ArcLayout) { .planes = 4, .step = 256, .plane = { 0, 1, 2, 3 }, .x = { 0, 4, 8, 12, 16, 20, 24, 28 } });
}
void atariLettersSet(unsigned first) {
	for (unsigned i = 0; i < 64 * 4; i++) {
		atariLetters[1][i / 4][i % 4] = (uint16_t) (first + i);
		atariLetters[0][i / 4][i % 4] = i % 4 ? (uint16_t) (first + i) : ARC_CLEAR;
	}
}
bool atariLettersLoad(struct ArcTiles* t, const char* tag, unsigned first) {
	atariLettersSet(first);
	return tilesLoad(t, tag, (struct ArcLayout) { .planes = 2, .step = 128, .plane = { 0, 4 }, .x = { 0, 1, 2, 3, 8, 9, 10, 11 } });
}
uint32_t atariColorBright(uint16_t word) {
	unsigned const level = (word >> 12) * 17u;
	return (level * (word >> 8 & 15) * 17 >> 8) << 16 | (level * (word >> 4 & 15) * 17 >> 8) << 8 | (level * (word & 15) * 17 >> 8);
}
uint32_t atariColor(uint16_t word) {
	uint32_t made = 0;
	for (unsigned i = 0; i < 3; i++) {
		unsigned const level = (word >> (10 - i * 5) & 31u) << 1 | word >> 15;
		made = made << 8 | level << 2 | level >> 4;
	}
	return made;
}
bool atariPlanesLoad(struct ArcTiles* t, const char* tag, bool lastFirst) {
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from || from->size < 4 * 8) {
		return false;
	}
	uint32_t const quarter = (uint32_t) from->size / 4;
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .count = quarter / 8, .step = 64 };
	for (unsigned i = 0; i < 8; i++) {
		l.plane[i / 2] = (lastFirst ? 3 - i / 2 : i / 2) * quarter * 8;
		l.x[i] = i, l.y[i] = i * 8;
	}
	return arcTilesLoad(t, from, &l);
}

// --- What happens ---

static int step(void) {
	return hw.m->every ? hw.m->every : ATARI_STRIP;
}

static int64_t next(void) {
	int64_t at = laterNext(&atari.later);
	int64_t const others[] = { atari.line >= 0 ? timeOf(atari.line, 0) : ATARI_NEVER, hw.m->next ? hw.m->next() : ATARI_NEVER, hw.m->sound ? atariJsaNext() : ATARI_NEVER };
	for (unsigned i = 0; i < 3; i++) {
		at = others[i] < at ? others[i] : at;
	}
	return at;
}

static void lineBegins(void) {
	int const line = atari.line;
	int const after = line + step();
	atari.line = (int16_t) (line >= hw.m->height ? after < hw.m->lines ? after : 0 : after < hw.m->height ? after : -1);
	if (!line) {
		atari.drawn = 0;
	}
	if (line % ATARI_STRIP == 0 && line < hw.m->height && !(hw.m->isPlain && arcMameLike)) {
		atariDrawTo(line);
	}
	if (hw.m->every) {
		hw.m->line(line);
	}
}

// The two processors take finer turns while they talk: so many a second, for a so many-th of a second
static bool isOlder(void) {
	return hw.m->sound && hw.m->sound->kind < ATARI_JSA_I;
}
static int64_t fineTurn(void) {
	return hw.pace.second / (isOlder() ? 1789772 : 200000);
}
static void talks(int64_t now) {
	if (hw.m->sound->kind != ATARI_BADLANDS) {
		atari.fineUntil = now + hw.pace.second / (isOlder() ? 10000 : 1000);
	}
}

static void happens(const struct LaterOne* one, int64_t now) {
	switch ((enum LaterWhat) one->what) {
	case LATER_COMMAND:
		atariJsaCommand(one->data);
		talks(now);
		break;
	case LATER_RESET:
		atariJsaReset(now);
		talks(now);
		break;
	case LATER_ANSWER:
		atariJsaAnswered(one->data);
		break;
	case LATER_SOUND:
		if (one->data & 2) {
			atariJsaRestart();
		}
		atariJsaHold(now, one->data & 1);
		break;
	case LATER_HOLD: {
		unsigned const n = one->data >> 1;
		bool const held = one->data & 1;
		if (atari.main[n].held && !held) {
			arc68kReset(&atari.main[n], &atariBus[n]);
		}
		atari.main[n].held = held;
		break;
	}
	}
}

static void happen(int64_t now) {
	struct LaterOne one;
	for (int64_t at = next(); at <= now; at = next()) {
		eventAt = at;
		if (laterTake(&atari.later, at, &one)) {
			happens(&one, at);
		} else if (atari.line >= 0 && timeOf(atari.line, 0) <= at) {
			lineBegins();
		} else if (hw.m->next && hw.m->next() <= at) {
			hw.m->happen(at);
		} else {
			atariJsaHappen(at);
		}
	}
}

static void run(unsigned n, int64_t until) {
	running = (int) n;
	arc68kRun(&atari.main[n], &atariBus[n], (until * arcCpuPercent + 99) / 100);
	atari.at[n] = paced(atari.main[n].clock);
	running = -1;
}
static void run0(int64_t until) {
	run(0, until);
}
static void runTwenty(int64_t until) {
	running = 0;
	arc68020Run(&atari.twenty, &atariTwentyBus, (until * arcCpuPercent + 99) / 100);
	atari.at[0] = paced(atari.twenty.clock);
	running = -1;
}
static void run1(int64_t until) {
	run(1, until);
}

// --- The board ---

static void reset(void) {
	if (hw.guard) {
		slapsticReset(&atari.guard, &hw.guard->w);
		guardSet();
	}
	if (hw.m->isTwenty) {
		atari.twenty.held = 0;
		arc68020Reset(&atari.twenty, &atariTwentyBus);
	}
	for (unsigned n = 0; n < hw.m->mains; n++) {
		atari.main[n].held = 0;
		arc68kReset(&atari.main[n], &atariBus[n]);
	}
	if (hw.m->sound) {
		atariJsaRestart();
	}
	if (hw.m->reset) {
		hw.m->reset();
	}
	atari.unlocked = 0;
	atari.dog = hw.m->dog;
	atari.line = 0;
}

static struct AtariJsaPace soundPace(void) {
	return (struct AtariJsaPace) { hw.pace.second, hw.pace.sound };
}

static void stateLoaded(void) {
	if (hw.m->isTwenty) {
		arc68020Loaded(&atari.twenty);
		atari.twenty.held &= 1;
		atari.at[0] = paced(atari.twenty.clock);
		atari.early[0] = atari.early[0] < 0 || atari.early[0] >= hw.pace.main ? 0 : atari.early[0];
		asksSet(0);
	}
	for (unsigned n = 0; n < hw.m->mains; n++) {
		arc68kLoaded(&atari.main[n]);
		atari.main[n].held &= 1;
		atari.at[n] = paced(atari.main[n].clock);
		atari.early[n] = atari.early[n] < 0 || atari.early[n] >= hw.pace.main ? 0 : atari.early[n];
		asksSet(n);
	}
	if (hw.m->sound) {
		atariJsaLoaded();
	}
	if (hw.guard) {
		slapsticLoaded(&atari.guard);
		guardSet();
	}
	laterLoaded(&atari.later);
	atari.fineUntil = atari.fineUntil < 0 || atari.fineUntil > hw.pace.second ? 0 : atari.fineUntil;
	atari.unlocked &= 1, atari.late &= 1;
	atari.line = 0, atari.drawn = 0;
	colorsGood = false;
}

static void unload(void) {
	if (hw.m && hw.m->unload) {
		hw.m->unload();
	}
	if (hw.m && hw.m->sound) {
		atariJsaUnload();
	}
	memset(&hw, 0, sizeof(hw));
}

bool atariWords(uint16_t* to, const char* tag, uint32_t bytes) {
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from || from->size < bytes) {
		return false;
	}
	memcpy(to, from->data, bytes);
	arcWordsToHost((uint8_t*) to, bytes);
	return true;
}

const char* atariChip;

static bool load(char* problem, size_t size) {
	atariChip = NULL;
	memset(&hw, 0, sizeof(hw));
	memset(atariBus, 0, sizeof(atariBus)), memset(&atariTwentyBus, 0, sizeof(atariTwentyBus));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(machines[i]->name, arcGame.set->machine)) {
			hw.m = machines[i];
		}
	}
	snprintf(problem, size, "this set isn't one that the board knows");
	if (!hw.m) {
		return false;
	}
	for (unsigned i = 0; i < ATARI_COLORS; i++) {
		atariPens[i] = (uint16_t) i;
	}
	for (unsigned n = 0; n < ATARI_MAINS; n++) {
		atariBus[n].readOther = hw.m->read, atariBus[n].writeOther = hw.m->write, atariBus[n].isTen = hw.m->isTen;
	}
	arcOutput.width = hw.m->width, arcOutput.height = hw.m->height;
	arcOutput.frameRate = hw.m->dots / (hw.m->lineDots * hw.m->lines), arcOutput.soundRate = arcOutput.frameRate * ATARI_SAMPLES;
	arcOutput.aspect = hw.m->isPair ? 8.0 / 3.0 : 4.0 / 3.0, arcOutput.screens = hw.m->isPair ? 2 : 1;
	canvas = (struct ArcCanvas) { dots[0], hw.m->width, hw.m->height, 0, 0, hw.m->width, hw.m->height };
	objects = canvas, objects.dots = dots[1];
	arcStatePart(&atari, sizeof(atari), stateLoaded);
	if ((hw.m->sound && !atariJsaLoad(&atari.sound, hw.m->sound, problem, size)) || !hw.m->load()) {
		if (atariChip) {
			snprintf(problem, size, "the program of the sound board is missing: %s.zip belongs beside the game's zip", atariChip);
		}
		unload();
		return false;
	}
	const struct ArcMemory* const kept = arcMemory("eeprom");
	memset(atari.kept, 0xFF, sizeof(atari.kept));
	if (kept) {
		memcpy(atari.kept, kept->data, kept->size < hw.m->kept ? kept->size : hw.m->kept);
	}
	arcKept.data = atari.kept, arcKept.size = hw.m->kept;
	return true;
}

static void power(void) {
	static uint8_t kept[ATARI_KEPT];
	memcpy(kept, atari.kept, sizeof(kept));
	memset(&atari, 0, sizeof(atari));
	memcpy(atari.kept, kept, sizeof(kept));
	hw.pace = arcMameLike ? hw.m->mame : hw.m->pace;
	hw.line = (int64_t) hw.m->lineDots * hw.pace.dot, hw.frame = hw.m->lines * hw.line;
	memset(dots, 0, sizeof(dots));
	colorsGood = false;
	if (hw.m->sound) {
		struct AtariJsaPace const pace = soundPace();
		atariJsaPower(&pace);
	}
	if (hw.guard) {
		slapsticReset(&atari.guard, &hw.guard->w);
		guardSet();
	}
	if (hw.m->isTwenty) {
		arc68020Power(&atari.twenty, &atariTwentyBus);
	}
	for (unsigned n = 0; n < hw.m->mains; n++) {
		arc68kPower(&atari.main[n], &atariBus[n]);
	}
	if (hw.m->power) {
		hw.m->power();
	}
	reset();
	atari.late = arcMameLike;
}

static void frame(void) {
	int const first = (hw.m->height + step() - 1) / step() * step();  // of the lines that aren't seen
	atari.line = (int16_t) (atari.late || first >= hw.m->lines ? 0 : first);
	atari.drawn = (int16_t) hw.m->height;     // (until the picture begins)
	eventAt = 0;
	if (!atari.late) {
		if (atari.dog && !--atari.dog) {
			reset();
		}
		if (hw.m->blank) {
			hw.m->blank();
		}
	}
	unsigned const turns = arcMameLike && hw.m->perfect ? hw.m->perfect : hw.m->turns ? hw.m->turns : QUANTUM;
	hw.turns = (struct Turns) { .longest = hw.pace.second / turns, .fine = fineTurn(), .fineUntil = &atari.fineUntil,
		.next = next, .happen = happen };
	if (hw.m->isTwenty) {
		hw.turns.cpus[hw.turns.count++] = (struct TurnsCpu) { runTwenty, &atari.at[0], hw.pace.main, &atari.twenty.held, (int32_t) atari.early[0] };
	}
	for (unsigned n = 0; n < hw.m->mains; n++) {
		hw.turns.cpus[hw.turns.count++] = (struct TurnsCpu) { n ? run1 : run0, &atari.at[n], hw.pace.main, &atari.main[n].held, (int32_t) atari.early[n] };
	}
	if (hw.m->sound) {
		hw.turns.cpus[hw.turns.count++] = (struct TurnsCpu) { atariJsaRun, &atari.sound.at, hw.pace.sound, &atari.sound.cpu.held,
			(int32_t) atari.sound.early };
	}
	if (hw.m->others) {
		hw.m->others(&hw.turns);
	}
	turnsRun(&hw.turns, 0, hw.frame);
	eventAt = hw.frame;
	atariDrawTo(hw.m->height);
	if (!hw.m->colorsAtOnce) {
		show(0, hw.m->height);
	}

	static int32_t sums[2 * ATARI_SAMPLES];
	memset(sums, 0, sizeof(sums));
	if (hw.m->sound) {
		atariJsaMix(sums, ATARI_SAMPLES, hw.frame);
		atariJsaFrame(hw.frame);
	}
	if (hw.m->mix) {
		hw.m->mix(sums, ATARI_SAMPLES, hw.frame);
	}
	arcSoundFinish(sums, ATARI_SAMPLES);

	if (hw.m->isTwenty) {
		int64_t const all = hw.frame + atari.early[0];
		arc68020Frame(&atari.twenty, all / hw.pace.main * arcCpuPercent / 100);
		atari.at[0] = paced(atari.twenty.clock);
		atari.early[0] = all % hw.pace.main;
	}
	for (unsigned n = 0; n < hw.m->mains; n++) {
		int64_t const all = hw.frame + atari.early[n];
		arc68kFrame(&atari.main[n], all / hw.pace.main * arcCpuPercent / 100);
		atari.at[n] = paced(atari.main[n].clock);
		atari.early[n] = all % hw.pace.main;
	}
	laterFrame(&atari.later, hw.frame);
	atari.fineUntil = atari.fineUntil > hw.frame ? atari.fineUntil - hw.frame : 0;
	atari.line = 0, atari.drawn = 0, atari.late = 0;
}

static void mode(void) {
	if (hw.m && hw.m->isPair) {
		bool const both = arcScreens == ARC_SCREENS_ALL || arcMameLike;
		arcOutput.width = both ? hw.m->width : hw.m->width / 2;
		arcOutput.aspect = both ? 8.0 / 3.0 : 4.0 / 3.0;
	}
}

const struct ArcBoard atariGenBoard = { "Atari's 68000 boards", load, unload, power, frame, mode };

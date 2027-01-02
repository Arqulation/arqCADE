/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// arqCADE as a frontend sees it: a set loaded, a frame run with what the players do, its picture and its
// sound, save states and what the board keeps.

#ifndef ARQCADE_ARCADE_H
#define ARQCADE_ARCADE_H

#include "sets.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ARQ_CADE_VERSION "0.1"

enum {
	ARC_WIDTH_MAX = 1344,  // of a board whose picture is made of dots
	ARC_HEIGHT_MAX = 512,
	ARC_VECTOR_LINES = 1440, ARC_PICTURE = ARC_VECTOR_LINES * 4 / 3 * ARC_VECTOR_LINES,  // of one whose picture is made of lines
	ARC_SOUND_MAX = 4096,  // pairs of samples in a frame
	ARC_PLAYERS = 4,
	ARC_BUTTONS = 10, ARC_SERVICES = 4,
};

// What the loaded board shows and plays
struct ArcOutput {
	int width, height;
	int rotate;            // quarter turns to the left that put the picture upright
	double frameRate, soundRate;
	double aspect;         // of the screen as it stands in the cabinet, or of those side by side
	int screens;           // how many the cabinet has side by side, 0 for one
	bool vector;           // a vector monitor, whose picture is as large as it was asked for (arcVectorLook)
	bool panel;            // the cabinet has lamps or digits beside the screen, which can stand under the picture (arcSetPanel)
};
extern struct ArcOutput arcOutput;
extern uint32_t arcPicture[ARC_PICTURE];     // XRGB8888, arcOutput.width to a line
extern bool arcPictureTouched;                // something else than the board has drawn in arcPicture: for whoever does, and vector.c, which clears only its own
extern bool arcPictureSkipped;                // nobody will see this frame: a board may leave arcPicture as it is, and does everything else (tests/skiptest.c)
extern int16_t arcSound[2 * ARC_SOUND_MAX];                  // pairs, left first
extern unsigned arcSoundCount;                               // the pairs this frame

// What each player does, set before each frame. Bits of ArcPlayer.buttons:
enum {
	ARC_UP = 1, ARC_DOWN = 2, ARC_LEFT = 4, ARC_RIGHT = 8, ARC_START = 16, ARC_COIN = 32, ARC_SELECT = 64,
	ARC_BUTTON1 = 128,     // the others follow
};
struct ArcPlayer {
	uint32_t buttons;
	int16_t turn;          // how far a dial turned since the last frame, right is more
	int16_t mouse[2];      // how far a mouse moved since the last frame, right and down are more
	int16_t stick[2][2];   // the left and the right analog stick, across and down, -32768 to 32767
	int16_t trigger[2];    // the left and the right analog trigger, 0 to 32767
	uint8_t pressed;       // a bit for each of them that is only a button, held: it goes down over a few frames, as a foot would
	int16_t aim[2];        // where a gun points in the picture, across and down, -32767 to 32767; how much further than before unless `aimed`
	bool aimed;
};
struct ArcInput {
	struct ArcPlayer player[ARC_PLAYERS];
	uint32_t keys;         // a mahjong panel's, a bit for each of enum ArcKey (sets.h)
	uint8_t service;       // the coin door's service coin (bit 0), and the others that have names (arcServiceName), a bit for each
	bool test;             // and its test switch
};
extern struct ArcInput arcInput;

// Loads the set that path is (a zip or a 7z), or the one named if a file holds several ("" for the
// default). False with the reason in problem; on success it holds anything odd, or nothing.
bool arcLoad(const char* path, const char* set, const char* systemFolder, char* problem, size_t size);
extern void (*arcMemoriesReady)(void);  // for tools: called when a set's memories are there, before its board takes them
void arcUnload(void);
void arcPower(void);
void arcRunFrame(void);

// Exact and Balanced run it all on one thread. Fast draws the picture on a thread of its own when threads is
// true. The pictures and the sound are the same in all three, and a state saved in one loads in the others.
enum ArcMode { ARC_MODE_EXACT, ARC_MODE_BALANCED, ARC_MODE_FAST };
void arcSetMode(int mode, bool threads);
// The main processor's clock in percent of the board's own (100)
void arcCpuSpeed(unsigned percent);
// Which screens a cabinet with two shows, side by side when all: arcOutput says how large that is
enum ArcScreens { ARC_SCREENS_ALL, ARC_SCREENS_FIRST, ARC_SCREENS_SECOND };
void arcSetScreens(int which);
// How a vector monitor's picture is made: the lines that it is high (its width follows: arcOutput changes at once), and how wide the beam is and
// how far its glow goes, in 480ths of the height
void arcVectorLook(int lines, double width, double glow);
// Whether the lamps and digits that a cabinet has beside its screen are shown under the picture, which is then larger and has another shape
void arcSetPanel(bool on);
// The time a board's calendar starts from at power on, in seconds since 2000 began (0 unless set)
void arcSetTime(int64_t seconds);
// For comparisons with MAME: the board leaves out what MAME's doesn't have (docs/SOURCES.md says what).
void arcLikeMame(bool on);
void arcSameRandom(bool on);  // and random numbers come from a series that MAME is made to give too (tools/mameframes.lua)

// Save states. A state of another set, or of another version of arqCADE's state, is refused.
size_t arcStateSize(void);
void arcStateSave(void* data);
bool arcStateLoad(const void* data, size_t size);
int arcStatePlace(size_t at, size_t* inside);  // for tests: which of its parts a byte of a state is in, by their order, and where in that part

// What the board keeps without power, for the frontend to read and write in place (NULL for nothing)
uint8_t* arcSaveData(void);
size_t arcSaveSize(void);
// The main processor's work RAM, as 16-bit words in the host's order on a 16-bit board
uint8_t* arcWorkRam(size_t* size, uint32_t* address);
// The byte of it that the main processor has at address, NULL for one that is elsewhere
uint8_t* arcWorkByte(uint32_t address);
// A byte of the main processor's memory between two frames, also of one that the board itself serves, as a screen's: false where nothing can be reached
bool arcByteRead(uint32_t address, uint8_t* data);
bool arcByteWrite(uint32_t address, uint8_t data);
// After such bytes were changed that may be a program's: code that a recompiler made of the old ones is dropped, as after a state is loaded.
void arcCodeChanged(void);

// The cabinet's DIP switches: how many there are, each one, and its setting now
int arcSwitches(void);
const struct ArcField* arcSwitch(int n);
uint32_t arcSwitchValue(int n);
void arcSwitchSet(int n, uint32_t value);
// What player's button `number` (from 1) does by the cabinet's label, "" for no label, NULL for no button
const char* arcServiceName(int number);  // likewise, of those from 1 to ARC_SERVICES. One after the first that has no name is pressed with the first
const char* arcButtonName(int player, int number);
int arcPlayers(void);
bool arcHasDial(void);
// Where a player's gun points in the picture, false when there's nothing to show: no gun, or the game shows it
bool arcGunAt(int player, int* x, int* y);
uint32_t arcPanelKeys(void);            // the keys that the set's mahjong panels have, a bit for each of enum ArcKey (sets.h)
bool arcHasField(int kind, int player);  // whether the set has a control of enum ArcFieldKind (sets.h)

#endif

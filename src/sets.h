/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The sets arqCADE knows (src/sets.inc, made by tools/mksets.py from MAME's lists and src/altered.txt), and one of them loaded
// from its zip into the memories its board reads.
//
// The tables are shared by every board: a set is a list of memories, a memory a list of files and where
// their bytes go, and a cabinet a list of ports. Sets that have a memory in common share its list, so a
// clone costs only what differs.

#ifndef ARQCADE_SETS_H
#define ARQCADE_SETS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum ArcRomOp {
	ARC_ROM_LOAD,      // the first `length` bytes of a file of `size`
	ARC_ROM_CONTINUE,  // the same file's next `length` bytes
	ARC_ROM_RELOAD,    // the same file from its start again
	ARC_ROM_IGNORE,    // the same file's next `length` bytes passed over
	ARC_ROM_FILL,      // `length` bytes set to `crc`
	ARC_ROM_COPY,      // `length` bytes from offset `crc` of the memory whose tag is `name`
	ARC_ROM_DISC,      // a disc image instead: `name` is its name in arcStrings, `crc` the start of its SHA-1
};

enum {
	ARC_ROM_SWAP = 1,     // each group's bytes the other way round
	ARC_ROM_NODUMP = 2,   // never read out of a board
	ARC_ROM_BADDUMP = 4,  // known to be read out badly
	ARC_ROM_HIGH = 8,     // of four bits: the upper half of each byte
	ARC_ROM_LOW = 16,     // or the lower
	ARC_ROM_XOR = 32,     // what changes in the bytes that are there already
};

// Bytes go to `offset` in the memory, `group` at a time, with `skip` passed over after each group.
struct ArcRom {
	uint32_t crc;
	uint32_t name;    // the CRC-32 of the file's name in lower case
	uint32_t offset, length, size;
	uint8_t op, group, skip, flags;
};

struct ArcRegion {
	uint32_t size, first;  // first: in arcRoms
	uint16_t count;
	uint16_t tag;          // in arcTags
	uint8_t fill;
	uint8_t optional;      // nothing the emulation needs: missing files are no problem
	uint8_t inverted;      // every bit the other way once it is filled
};

enum {
	ARC_SET_NOT_WORKING = 1,  // MAME lists it as not working
	ARC_SET_IMPERFECT = 2,    // MAME lists its picture as imperfect
	ARC_SET_FOUR_WAYS = 4,    // its cabinet's sticks know one direction at a time
	ARC_SET_NOT_MAMES = 8,    // MAME doesn't have it: it is from src/altered.txt
	ARC_SET_ODD_WORDS = 16,   // and it was written on an emulator, for its 68000 reads and writes words at odd addresses
};

struct ArcSet {
	const char* name;     // the zip's name
	const char* title;
	const char* maker;
	const char* machine;  // which variant of its board it runs on, by MAME's name for it
	const char* init;     // what is done to it at load, by MAME's name for it ("" for nothing)
	const char* lender;   // the zip that may hold the rest of its files, where its parent isn't one of these sets ("" for none)
	uint32_t firstRegion;
	int16_t parent;       // in arcSets, -1 for none
	uint16_t year;        // 0 when it isn't known
	uint16_t inputs;      // in arcInputs
	uint16_t board;       // enum ArcBoardId
	uint8_t regions;
	uint8_t rotate;       // quarter turns, counterclockwise
	uint8_t flags;
};

// What a cabinet's port bits are wired to
enum ArcFieldKind {
	ARC_FIELD_FIXED,      // nothing: always `value`
	ARC_FIELD_UP, ARC_FIELD_DOWN, ARC_FIELD_LEFT, ARC_FIELD_RIGHT,
	// `number` from 1; `first` is how many frames the switch closes for (a coin that drops through, a trigger that fires once), 0 for as long as it is held;
	// or ARC_STAYS for a button that stays in until it is pressed again (a gear shift)
	ARC_FIELD_BUTTON, ARC_FIELD_START, ARC_FIELD_COIN, ARC_FIELD_SERVICE,
	ARC_FIELD_TEST,       // the service mode switch
	ARC_FIELD_SELECT,
	ARC_FIELD_DIP,        // a DIP switch: `name` and its settings
	ARC_FIELD_DIAL,       // a count that goes up as it turns right, or down (ARC_AXIS_REVERSE), or ARC_TRACK_STEP
	ARC_FIELD_POSITION,   // a switch of `number` positions; what each reads as is in its settings, if it has any
	ARC_FIELD_DEVICE,     // a chip's output line, the board's to answer (arcPortLines); `name` is what MAME's list has for who does
	ARC_FIELD_UP2, ARC_FIELD_DOWN2, ARC_FIELD_LEFT2, ARC_FIELD_RIGHT2,  // a second stick
	ARC_FIELD_TRACK,      // a trackball's count: `number` 0 across (right is more, unless ARC_AXIS_REVERSE), 1 down, and ARC_TRACK_STEP
	ARC_FIELD_STICK,      // a lever's or pedal's place, `value` at rest: `number` is one of enum ArcAxis, its two settings the ends
	ARC_FIELD_KEY,        // a mahjong panel's key: `number` is one of enum ArcKey
	ARC_FIELD_GUN,        // where a light gun points: `number` 0 across, 1 down, and ARC_GUN_UNSEEN; its settings what it reads at the picture's two edges
};
enum { ARC_STAYS = 0xFFFF };
enum { ARC_GUN_UNSEEN = 0x40 };  // the game doesn't show where it points
enum { ARC_TRACK_STEP = 0x40 };  // it reads as how far it has rolled, or turned, since the frame before
enum ArcAxis { ARC_AXIS_X, ARC_AXIS_Y, ARC_AXIS_Z, ARC_AXIS_PEDAL, ARC_AXIS_PEDAL2, ARC_AXIS_REVERSE = 0x80 };
enum ArcKey {
	ARC_KEY_A, ARC_KEY_N = 13, ARC_KEY_KAN, ARC_KEY_PON, ARC_KEY_CHI, ARC_KEY_REACH, ARC_KEY_RON, ARC_KEY_BET, ARC_KEY_LAST_CHANCE, ARC_KEY_SCORE,
	ARC_KEY_DOUBLE_UP, ARC_KEY_FLIP_FLOP, ARC_KEY_BIG, ARC_KEY_SMALL, ARC_KEYS
};

struct ArcField {
	uint32_t mask;
	uint32_t value;      // at rest (for a DIP switch, as the cabinet is delivered)
	uint16_t name;       // in arcStrings, 0 for none
	uint16_t first;      // a DIP switch's settings, in arcSettings
	uint8_t settings;
	uint8_t kind, player, number;
};

struct ArcSetting {
	uint32_t value;
	uint16_t name;
};

struct ArcPort {
	uint16_t tag;        // in arcStrings
	uint32_t first;      // in arcFields
	uint8_t count;
};

struct ArcInputList {
	uint16_t first;      // in arcPorts
	uint8_t count;
};

enum ArcBoardId {
#define ARC_BOARD(name, board, files) ARC_BOARD_##name,
#include "boards.inc"
#undef ARC_BOARD
	ARC_BOARDS
};

extern const struct ArcSet arcSets[];
extern const int arcSetCount;
extern const struct ArcRegion arcRegions[];
extern const struct ArcRom arcRoms[];
extern const char* const arcTags[];
extern const struct ArcInputList arcInputs[];
extern const struct ArcPort arcPorts[];
extern const struct ArcField arcFields[];
extern const struct ArcSetting arcSettings[];
extern const char* const arcStrings[];

struct ArcMemory {
	uint8_t* data;
	uint32_t size;
	uint16_t tag;
};

enum { ARC_MEMORIES = 48 };

struct ArcGame {
	const struct ArcSet* set;
	const struct ArcSet* wiredAs;  // the set whose board it has, for what a board decides by a set's name: itself, or the one that src/altered.txt says
	struct ArcMemory memory[ARC_MEMORIES];
	int memories;
	int renamed;    // files found by their name whose checksum isn't the listed one
	int patched;    // files that an IPS patch was put on
	int badDumps;
	char disc[4096];  // the path of its disc image, "" for none
};

extern struct ArcGame arcGame;

// The sets a file could be: those whose files are all in it, or in the zips its set shares. `path` is a
// zip, a 7z or a disc image. Fills found with up to most of them, the one the file is named after first, and gives how
// many there are. A set with a disc counts only when both its zip and its disc are found, unless none does: then the
// first is given, whose loading says what's missing. Not to be called while a game is loaded.
int arcSetsIn(const char* path, const char* systemFolder, const struct ArcSet** found, int most);
// The set with this name, NULL for none.
const struct ArcSet* arcSetNamed(const char* name);
// Loads a set from path, with the zips of its parents and of shared chips beside it or in systemFolder.
// False with the reason in problem, which otherwise holds anything odd about it, or nothing.
bool arcGameLoad(const struct ArcSet* set, const char* path, const char* systemFolder, char* problem, size_t size);
void arcGameUnload(void);
// The loaded game's memory with this tag, NULL for none.
struct ArcMemory* arcMemory(const char* tag);
// A file that a chip on the board brings (not in the set's list): from the set's zips, or from `zip` beside
// them or in the system folder. malloc'd, NULL when it isn't there.
uint8_t* arcChipFile(const char* zip, uint32_t crc, uint32_t size);
// Where the pack of recorded sounds with this name is (src/samples.h): in a folder "samples" beside the game, or in the system
// folder's own or that of another emulator there.
bool arcSoundPack(const char* name, char* path, size_t size);

#endif

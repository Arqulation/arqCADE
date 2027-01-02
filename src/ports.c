/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The cabinet's ports: what the players do and how the DIP switches are set, put on the bits the set's list
// says they are wired to.

#include "board.h"

#include <string.h>

enum { PORTS = 48, SWITCHES = 48, PUSHED = 12000, ROLL = 10 };  // ROLL: a trackball's counts a frame at a stick's end
static const struct ArcInputList* list;
static uint32_t values[PORTS];
static const uint32_t open_ = 0xFFFFFFFF;
static uint64_t asked;                   // the ports that the board has asked for, a bit each
static struct {
	const struct ArcField* field;
	int port;
	uint32_t value;
} switches[SWITCHES];
static int switchCount;
static uint32_t turns[ARC_PLAYERS];
static int32_t rolled[ARC_PLAYERS][2];   // the trackballs, in 1/256 of a count, and where they were a frame ago
static int32_t rolledLast[ARC_PLAYERS][2];
static int32_t aims[ARC_PLAYERS][2];     // where the guns point in the picture, -32767 to 32767, and where they start
static int32_t aimsFirst[ARC_PLAYERS][2];
static bool hasStick[ARC_PLAYERS];       // a player has a stick of switches besides
static enum ArcHands hands;
static uint32_t in[ARC_PLAYERS], before[ARC_PLAYERS];  // the buttons that stay, by number: which are in, and which were held
static uint32_t inMame[ARC_PLAYERS];     // the first of them a frame late, as MAME has them
enum { SWITCHES_A_PLAYER = 7 + ARC_BUTTONS };
static struct {                          // for switches that count for a few frames only, as a coin that drops through or a trigger that fires once:
	uint8_t player[ARC_PLAYERS][SWITCHES_A_PLAYER], service[ARC_SERVICES];  // the frames since one was closed, with this one; 0 once it is long ago
	uint8_t serviceBefore;
	uint8_t eased[3];                    // how far down the triggers that are only buttons are, four bits each; the fourth player's are at once
} since;
static uint8_t locks;                    // the coin slots that are locked, a bit each

struct ArcInput arcInput;

static const struct ArcPort* port(int n) {
	return &arcPorts[list->first + n];
}

const uint32_t* arcPort(const char* tag) {
	for (int i = 0; list && i < list->count && i < PORTS; i++) {
		if (!strcmp(arcStrings[port(i)->tag], tag)) {
			asked |= (uint64_t) 1 << i;
			return &values[i];
		}
	}
	return &open_;
}

const char* arcPortUnread(int n) {
	for (int i = 0; list && i < list->count && i < PORTS; i++) {
		bool wired = false;
		for (int k = 0; k < port(i)->count; k++) {
			wired |= arcFields[port(i)->first + k].kind != ARC_FIELD_FIXED;
		}
		if (wired && !(asked >> i & 1) && !n--) {
			return arcStrings[port(i)->tag];
		}
	}
	return NULL;
}

unsigned arcPortLines(const char* tag, struct ArcPortLine* lines, unsigned most) {
	unsigned n = 0;
	for (int i = 0; list && i < list->count; i++) {
		for (int k = 0; k < port(i)->count && !strcmp(arcStrings[port(i)->tag], tag); k++) {
			const struct ArcField* const f = &arcFields[port(i)->first + k];
			if (f->kind == ARC_FIELD_DEVICE && f->name && n < most) {
				lines[n++] = (struct ArcPortLine) { arcStrings[f->name], f->mask, f->value != 0 };
			}
		}
	}
	return n;
}

void arcCoinLocks(unsigned slots, unsigned locked) {
	locks = (uint8_t) ((locks & ~slots) | (locked & slots));
}

void arcPortsHands(enum ArcHands which) {
	hands = which;
}

static const struct ArcField* fieldOf(int kind, int player, int number);

// What a gun reads for the place it points at
static uint32_t aimed(const struct ArcField* f) {
	int64_t const from = (int32_t) arcSettings[f->first].value, to = (int32_t) arcSettings[f->first + 1].value, most = f->mask >> __builtin_ctz(f->mask);
	int64_t const along = (to - from) * ((f->player < ARC_PLAYERS ? aims[f->player][f->number & 1] : 0) + 32767);
	int64_t const at = from + (along + (along < 0 ? -32767 : 32767)) / 65534;
	return (uint32_t) (at < 0 ? 0 : at > most ? most : at);
}

// The place it points at when it reads what it does at rest
static void aimFirst(const struct ArcField* f) {
	int64_t const from = (int32_t) arcSettings[f->first].value, to = (int32_t) arcSettings[f->first + 1].value;
	if (f->player < ARC_PLAYERS) {
		aims[f->player][f->number & 1] = aimsFirst[f->player][f->number & 1] =
			(int32_t) (((f->value >> __builtin_ctz(f->mask)) - from) * 65534 / (to - from)) - 32767;
	}
}

void arcPortsLoad(const struct ArcInputList* l) {
	list = l;
	asked = 0;
	hands = ARC_HANDS_OWN;
	switchCount = 0;
	memset(turns, 0, sizeof(turns));
	memset(rolled, 0, sizeof(rolled));
	memset(rolledLast, 0, sizeof(rolledLast));
	memset(aims, 0, sizeof(aims));
	memset(in, 0, sizeof(in));
	memset(before, 0, sizeof(before));
	memset(&since, 0, sizeof(since));
	arcStatePart(in, sizeof(in), NULL);
	arcStatePart(before, sizeof(before), NULL);
	arcStatePart(&since, sizeof(since), NULL);
	arcStatePart(&locks, sizeof(locks), NULL);
	arcStatePart(turns, sizeof(turns), NULL);
	arcStatePart(rolled, sizeof(rolled), NULL);
	arcStatePart(rolledLast, sizeof(rolledLast), NULL);
	arcStatePart(aims, sizeof(aims), NULL);
	for (int p = 0; p < ARC_PLAYERS; p++) {
		hasStick[p] = fieldOf(ARC_FIELD_LEFT, p, 0) || fieldOf(ARC_FIELD_UP, p, 0);
	}
	for (int i = 0; i < l->count; i++) {
		for (int k = 0; k < port(i)->count; k++) {
			const struct ArcField* const f = &arcFields[port(i)->first + k];
			if (f->kind == ARC_FIELD_DIP && switchCount < SWITCHES) {
				switches[switchCount].field = f;
				switches[switchCount].port = i;
				switches[switchCount++].value = f->value;
			}
			if (f->kind == ARC_FIELD_GUN) {
				aimFirst(f);
			}
		}
	}
	arcPortsUpdate();
}

// Whether a switch that counts for f's number of frames still does
static bool counts(const uint8_t* frames, const struct ArcField* f) {
	return *frames && *frames <= f->first;
}

static bool pressed(const struct ArcField* f) {
	static const uint8_t bits[] = {
		[ARC_FIELD_UP] = ARC_UP, [ARC_FIELD_DOWN] = ARC_DOWN, [ARC_FIELD_LEFT] = ARC_LEFT, [ARC_FIELD_RIGHT] = ARC_RIGHT,
		[ARC_FIELD_SELECT] = ARC_SELECT,
	};
	uint32_t const held = f->player < ARC_PLAYERS ? arcInput.player[f->player].buttons : 0;
	bool const brief = f->first && f->first != ARC_STAYS && f->player < ARC_PLAYERS;
	const uint8_t* const frames = since.player[f->player < ARC_PLAYERS ? f->player : 0];
	switch (f->kind) {
	case ARC_FIELD_BUTTON:
		return brief && f->number <= ARC_BUTTONS ? counts(&frames[__builtin_ctz(ARC_BUTTON1) + f->number - 1], f)
			: (f->first && f->player < ARC_PLAYERS ? (arcMameLike ? inMame : in)[f->player] : held) & (uint32_t) ARC_BUTTON1 << (f->number - 1);
	case ARC_FIELD_COIN:
		if (f->player < 8 && locks >> f->player & 1) {
			return false;
		}
		return brief ? counts(&frames[__builtin_ctz(ARC_COIN)], f) : (held & ARC_COIN) != 0;
	case ARC_FIELD_START:
		return brief ? counts(&frames[__builtin_ctz(ARC_START)], f) : (held & ARC_START) != 0;
	case ARC_FIELD_SERVICE: {
		unsigned const which = f->name && f->number <= ARC_SERVICES ? f->number - 1u : 0;
		return f->first ? counts(&since.service[which], f) : arcInput.service >> which & 1;
	}
	case ARC_FIELD_TEST:
		return arcInput.test;
	case ARC_FIELD_KEY:
		return arcInput.keys >> f->number & 1;
	case ARC_FIELD_UP2: case ARC_FIELD_DOWN2: case ARC_FIELD_LEFT2: case ARC_FIELD_RIGHT2: {
		if (f->player >= ARC_PLAYERS) {
			return false;
		}
		bool const down = f->kind == ARC_FIELD_UP2 || f->kind == ARC_FIELD_DOWN2;
		int const at = arcInput.player[f->player].stick[1][down];
		return f->kind == ARC_FIELD_UP2 || f->kind == ARC_FIELD_LEFT2 ? at < -PUSHED : at > PUSHED;
	}
	case ARC_FIELD_UP: case ARC_FIELD_DOWN: case ARC_FIELD_LEFT: case ARC_FIELD_RIGHT: case ARC_FIELD_SELECT:
		return held & bits[f->kind];
	default:
		return false;
	}
}

// Which pad, and which of its sticks, a field of the list's player is on
static const struct ArcPlayer* padOf(const struct ArcField* f, unsigned* side) {
	unsigned const p = f->player;
	*side = hands == ARC_HANDS_OWN ? p < ARC_PLAYERS && hasStick[p] : p & 1;
	unsigned const pad = hands == ARC_HANDS_OWN ? p : p / 2;
	return pad < ARC_PLAYERS ? &arcInput.player[pad] : NULL;
}

// How far a stick is pushed. The pad's directions push the left one all the way, where they do nothing else.
static int pushed(const struct ArcPlayer* p, unsigned side, unsigned down) {
	uint32_t const less = down ? ARC_UP : ARC_LEFT, more = down ? ARC_DOWN : ARC_RIGHT;
	if (!side && (p->buttons & (less | more)) && !hasStick[p - arcInput.player]) {
		return p->buttons & less ? -32767 : 32767;
	}
	int const at = p->stick[side][down];
	return at > -2500 && at < 2500 ? 0 : at < -32767 ? -32767 : at;
}

static void roll(void) {
	memcpy(rolledLast, rolled, sizeof(rolled));
	for (int i = 0; list && i < list->count && i < PORTS; i++) {
		for (int k = 0; k < port(i)->count; k++) {
			const struct ArcField* const f = &arcFields[port(i)->first + k];
			unsigned side;
			const struct ArcPlayer* const p = f->kind == ARC_FIELD_TRACK && f->player < ARC_PLAYERS ? padOf(f, &side) : NULL;
			if (p) {
				unsigned const down = f->number & 1;
				rolled[f->player][down] += pushed(p, side, down) * ROLL / 128 + p->mouse[down] * 256;
			}
		}
	}
}

static uint32_t placeOf(const struct ArcField* f) {
	int64_t const least = arcSettings[f->first].value, most = arcSettings[f->first + 1].value, rest = f->value >> __builtin_ctz(f->mask);
	unsigned side;
	const struct ArcPlayer* const p = padOf(f, &side);
	int64_t at = 0;
	switch (p ? f->number & ~ARC_AXIS_REVERSE : -1) {
	case ARC_AXIS_X: at = pushed(p, side, 0); break;
	case ARC_AXIS_Y: at = pushed(p, side, 1); break;
	case ARC_AXIS_PEDAL: at = p->trigger[1]; break;
	case ARC_AXIS_PEDAL2: at = p->trigger[0]; break;
	case ARC_AXIS_Z: at = p->trigger[side]; break;
	default: break;
	}
	at = f->number & ARC_AXIS_REVERSE ? -at : at;
	// (One that rests at its end goes the other way whichever way it is said to.)
	at = (at < 0 && rest <= least) || (at > 0 && rest >= most) ? -at : at;
	return (uint32_t) (rest + (at < 0 ? at * (rest - least) : at * (most - rest)) / 32767);
}

static void closed(uint8_t* frames, unsigned count, uint32_t now, uint32_t last) {
	for (unsigned i = 0; i < count; i++) {
		frames[i] = (now & ~last) >> i & 1 ? 1 : frames[i] ? (uint8_t) (frames[i] + 1) : 0;
	}
}

static void ease(unsigned p) {
	enum { STEPS = 8 };                  // (some games start a race only on a pedal that is halfway down)
	struct ArcPlayer* const to = &arcInput.player[p];
	for (unsigned i = 0; i < 2; i++) {
		unsigned step = STEPS;
		if (p < sizeof(since.eased)) {
			unsigned const at = since.eased[p] >> (4 * i) & 15;
			step = !(to->pressed >> i & 1) ? 0 : at < STEPS ? at + 1 : STEPS;
			since.eased[p] = (uint8_t) ((since.eased[p] & ~(15u << (4 * i))) | step << (4 * i));
		}
		if (to->pressed >> i & 1) {
			to->trigger[i] = (int16_t) (32767 * step / STEPS);
		}
	}
}

// Two opposite directions at once can't come from a stick, and some games go wrong on them: neither counts.
static void straighten(void) {
	for (int p = 0; p < ARC_PLAYERS; p++) {
		ease((unsigned) p);
		uint32_t* const b = &arcInput.player[p].buttons;
		*b &= (*b & (ARC_UP | ARC_DOWN)) == (ARC_UP | ARC_DOWN) ? ~(uint32_t) (ARC_UP | ARC_DOWN) : ~0u;
		*b &= (*b & (ARC_LEFT | ARC_RIGHT)) == (ARC_LEFT | ARC_RIGHT) ? ~(uint32_t) (ARC_LEFT | ARC_RIGHT) : ~0u;
		turns[p] += (uint32_t) arcInput.player[p].turn;
		inMame[p] = in[p];
		in[p] ^= *b & ~before[p];
		closed(since.player[p], SWITCHES_A_PLAYER, *b, before[p]);
		before[p] = *b;
		for (int i = 0; i < 2; i++) {
			int32_t const at = arcInput.player[p].aim[i] + (arcInput.player[p].aimed ? 0 : aims[p][i]);
			aims[p][i] = at < -32767 ? -32767 : at > 32767 ? 32767 : at;
		}
	}
	closed(since.service, ARC_SERVICES, arcInput.service, since.serviceBefore);
	since.serviceBefore = (uint8_t) arcInput.service;
	roll();
}

void arcPortsUpdate(void) {
	straighten();
	for (int i = 0; list && i < list->count && i < PORTS; i++) {
		uint32_t value = 0;
		for (int k = 0; k < port(i)->count; k++) {
			const struct ArcField* const f = &arcFields[port(i)->first + k];
			uint32_t v = f->value;
			if (f->kind == ARC_FIELD_DIAL && f->number & ARC_TRACK_STEP) {
				int32_t const moved = f->player < ARC_PLAYERS ? arcInput.player[f->player].turn : 0;
				v = ((uint32_t) (f->number & ARC_AXIS_REVERSE ? -moved : moved) << __builtin_ctz(f->mask)) & f->mask;
			} else if (f->kind == ARC_FIELD_DIAL || f->kind == ARC_FIELD_POSITION) {
				uint32_t turn = f->player < ARC_PLAYERS ? turns[f->player] : 0;
				turn = f->settings ? arcSettings[f->first + turn % f->settings].value : f->number & ARC_AXIS_REVERSE ? ~turn : turn;
				v = (turn << __builtin_ctz(f->mask)) & f->mask;
			} else if (f->kind == ARC_FIELD_TRACK) {
				int32_t const count = f->player < ARC_PLAYERS ? rolled[f->player][f->number & 1] >> 8 : 0;
				int32_t const from = f->number & ARC_TRACK_STEP && f->player < ARC_PLAYERS ? rolledLast[f->player][f->number & 1] >> 8 : 0;
				// (One the other way round starts at its last count, as MAME's do, and a step of it is just the opposite.)
				int32_t const at = !(f->number & ARC_AXIS_REVERSE) ? count - from : f->number & ARC_TRACK_STEP ? from - count : ~count;
				v = ((uint32_t) at << __builtin_ctz(f->mask)) & f->mask;
			} else if (f->kind == ARC_FIELD_STICK) {
				v = (placeOf(f) << __builtin_ctz(f->mask)) & f->mask;
			} else if (f->kind == ARC_FIELD_GUN) {
				v = aimed(f) << __builtin_ctz(f->mask);
			} else if (pressed(f)) {
				v = ~f->value & f->mask;
			}
			value = (value & ~f->mask) | v;
		}
		values[i] = value;
	}
	for (int s = 0; s < switchCount; s++) {
		uint32_t* const v = &values[switches[s].port];
		*v = (*v & ~switches[s].field->mask) | (switches[s].value & switches[s].field->mask);
	}
}

int arcSwitches(void) {
	return switchCount;
}

const struct ArcField* arcSwitch(int n) {
	return switches[n].field;
}

uint32_t arcSwitchValue(int n) {
	return switches[n].value;
}

void arcSwitchSet(int n, uint32_t value) {
	if (n >= 0 && n < switchCount) {
		switches[n].value = value & switches[n].field->mask;
	}
}

static const struct ArcField* fieldOf(int kind, int player, int number) {
	for (int i = 0; list && i < list->count; i++) {
		for (int k = 0; k < port(i)->count; k++) {
			const struct ArcField* const f = &arcFields[port(i)->first + k];
			if (f->kind == kind && f->player == player && (!number || f->number == number)) {
				return f;
			}
		}
	}
	return NULL;
}

const char* arcButtonName(int player, int number) {
	const struct ArcField* const f = fieldOf(ARC_FIELD_BUTTON, player, number);
	return f ? arcStrings[f->name] : NULL;
}

const char* arcServiceName(int number) {
	const struct ArcField* const f = fieldOf(ARC_FIELD_SERVICE, 0, number);
	return f && (number == 1 || f->name) ? arcStrings[f->name] : NULL;
}

int arcPlayers(void) {
	int n = 1;
	for (int p = 1; p < ARC_PLAYERS; p++) {
		if (fieldOf(ARC_FIELD_START, p, 0) || fieldOf(ARC_FIELD_BUTTON, p, 0)) {
			n = p + 1;
		}
	}
	return n;
}

bool arcGunAt(int player, int* x, int* y) {
	const struct ArcField* const across = player < ARC_PLAYERS ? fieldOf(ARC_FIELD_GUN, player, 0) : NULL;
	// (Another player's than the first is there once it has moved.)
	if (!across || !(across->number & ARC_GUN_UNSEEN) || (player && !memcmp(aims[player], aimsFirst[player], sizeof(aims[player])))) {
		return false;
	}
	*x = (int) ((int64_t) (aims[player][0] + 32767) * (arcOutput.width - 1) / 65534);
	*y = (int) ((int64_t) (aims[player][1] + 32767) * (arcOutput.height - 1) / 65534);
	return true;
}

uint32_t arcPanelKeys(void) {
	uint32_t keys = 0;
	for (int i = 0; list && i < list->count; i++) {
		for (int k = 0; k < port(i)->count; k++) {
			const struct ArcField* const f = &arcFields[port(i)->first + k];
			keys |= f->kind == ARC_FIELD_KEY && f->number < ARC_KEYS ? 1u << f->number : 0;
		}
	}
	return keys;
}

bool arcHasField(int kind, int player) {
	return fieldOf(kind, player, 0) != NULL;
}

bool arcHasDial(void) {
	return fieldOf(ARC_FIELD_DIAL, 0, 0) || fieldOf(ARC_FIELD_POSITION, 0, 0);
}

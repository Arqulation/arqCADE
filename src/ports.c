/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The cabinet's ports: what the players do and how the DIP switches are set, put on the bits the set's list
// says they are wired to.

#include "board.h"

#include <string.h>

enum { PORTS = 32, SWITCHES = 48 };
static const struct ArcInputList* list;
static uint32_t values[PORTS];
static const uint32_t open_ = 0xFFFFFFFF;
static struct {
	const struct ArcField* field;
	int port;
	uint32_t value;
} switches[SWITCHES];
static int switchCount;
static uint32_t turns[ARC_PLAYERS];

struct ArcInput arcInput;

static const struct ArcPort* port(int n) {
	return &arcPorts[list->first + n];
}

const uint32_t* arcPort(const char* tag) {
	for (int i = 0; list && i < list->count && i < PORTS; i++) {
		if (!strcmp(arcStrings[port(i)->tag], tag)) {
			return &values[i];
		}
	}
	return &open_;
}

void arcPortsLoad(const struct ArcInputList* l) {
	list = l;
	switchCount = 0;
	memset(turns, 0, sizeof(turns));
	arcStatePart(turns, sizeof(turns), NULL);
	for (int i = 0; i < l->count; i++) {
		for (int k = 0; k < port(i)->count; k++) {
			const struct ArcField* const f = &arcFields[port(i)->first + k];
			if (f->kind == ARC_FIELD_DIP && switchCount < SWITCHES) {
				switches[switchCount].field = f;
				switches[switchCount].port = i;
				switches[switchCount++].value = f->value;
			}
		}
	}
	arcPortsUpdate();
}

static bool pressed(const struct ArcField* f) {
	static const uint8_t bits[] = {
		[ARC_FIELD_UP] = ARC_UP, [ARC_FIELD_DOWN] = ARC_DOWN, [ARC_FIELD_LEFT] = ARC_LEFT, [ARC_FIELD_RIGHT] = ARC_RIGHT,
		[ARC_FIELD_START] = ARC_START, [ARC_FIELD_COIN] = ARC_COIN, [ARC_FIELD_SELECT] = ARC_SELECT,
	};
	uint32_t const held = f->player < ARC_PLAYERS ? arcInput.player[f->player].buttons : 0;
	switch (f->kind) {
	case ARC_FIELD_BUTTON:
		return held & (uint32_t) ARC_BUTTON1 << (f->number - 1);
	case ARC_FIELD_SERVICE:
		return arcInput.service;
	case ARC_FIELD_TEST:
		return arcInput.test;
	case ARC_FIELD_UP: case ARC_FIELD_DOWN: case ARC_FIELD_LEFT: case ARC_FIELD_RIGHT: case ARC_FIELD_START: case ARC_FIELD_COIN:
	case ARC_FIELD_SELECT:
		return held & bits[f->kind];
	default:
		return false;
	}
}

// Two opposite directions at once can't come from a stick, and some games go wrong on them: neither counts.
static void straighten(void) {
	for (int p = 0; p < ARC_PLAYERS; p++) {
		uint32_t* const b = &arcInput.player[p].buttons;
		*b &= (*b & (ARC_UP | ARC_DOWN)) == (ARC_UP | ARC_DOWN) ? ~(uint32_t) (ARC_UP | ARC_DOWN) : ~0u;
		*b &= (*b & (ARC_LEFT | ARC_RIGHT)) == (ARC_LEFT | ARC_RIGHT) ? ~(uint32_t) (ARC_LEFT | ARC_RIGHT) : ~0u;
		turns[p] += (uint32_t) arcInput.player[p].turn;
	}
}

void arcPortsUpdate(void) {
	straighten();
	for (int i = 0; list && i < list->count && i < PORTS; i++) {
		uint32_t value = 0;
		for (int k = 0; k < port(i)->count; k++) {
			const struct ArcField* const f = &arcFields[port(i)->first + k];
			uint32_t v = f->value;
			if (f->kind == ARC_FIELD_DIAL || f->kind == ARC_FIELD_POSITION) {
				uint32_t const turn = f->player < ARC_PLAYERS ? turns[f->player] : 0;
				v = (turn << __builtin_ctz(f->mask)) & f->mask;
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

int arcPlayers(void) {
	int n = 1;
	for (int p = 1; p < ARC_PLAYERS; p++) {
		if (fieldOf(ARC_FIELD_START, p, 0) || fieldOf(ARC_FIELD_BUTTON, p, 0)) {
			n = p + 1;
		}
	}
	return n;
}

bool arcHasDial(void) {
	return fieldOf(ARC_FIELD_DIAL, 0, 0) || fieldOf(ARC_FIELD_POSITION, 0, 0);
}

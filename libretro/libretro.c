/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// arqCADE as a libretro core: a set's zip or 7z, split, merged or non-merged, with its parent's and the
// shared chips' zips beside it or in the frontend's system folder. A file that holds several versions of a
// game asks which to play (picker.c), unless its path names one: game.zip#name.
//
// Each cabinet's DIP switches are options of its own, given to the frontend once the set is known.

#include "arcade.h"
#include "files.h"
#include "letters.h"
#include "libretro.h"
#include "options.h"
#include "picker.h"
#include "scores.h"
#include "stickdpad.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static retro_environment_t environ_cb;
static retro_video_refresh_t video_cb;
static retro_audio_sample_batch_t audio_batch_cb;
static retro_input_poll_t input_poll_cb;
static retro_input_state_t input_state_cb;
static retro_log_printf_t log_cb;

static bool loaded, picking;
static char gamePath[4096], systemFolder[4096], saveFolder[4096];

// Options (Arqulators' docs/OPTIONS.md): these, and the cabinet's DIP switches behind System's

enum { SWITCHES = 48, OWN = 19 };
static const struct retro_core_option_v2_definition ownOptions[OWN] = {
	{ "arq_cade_mode", "Mode", NULL,
		"Exact and Balanced run the whole board on one thread. Fast draws the picture on a thread of its own "
		"(Fast Mode Threads), faster on a device with a core to spare. All three give the same pictures and "
		"sound, frame for frame. Saved states load in any mode.",
		NULL, "system", { { "fast", "Fast" }, { "balanced", "Balanced" }, { "exact", "Exact" }, { NULL, NULL } }, "fast" },
	{ "arq_cade_cpu_clock", "CPU Clock", NULL,
		"The main processor run slower or faster than the hardware's. Faster takes away slowdown, slower adds "
		"it; some games then run too fast or too slow, or go wrong.",
		NULL, "system", { { "25", "25%" }, { "50", "50%" }, { "75", "75%" }, { "100", "100% (Hardware)" }, { "125", "125%" },
			{ "150", "150%" }, { "175", "175%" }, { "200", "200%" }, { "250", "250%" }, { "300", "300%" }, { "400", "400%" },
			{ NULL, NULL } }, "100" },
	{ "arq_cade_version_picker", "Version Picker", NULL,
		"Asks which version to play when a file holds several. Off plays the one the file is named after. "
		"Applies when a game is opened.",
		NULL, "system", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_cade_threads", "Fast Mode Threads", NULL,
		"Fast mode's picture drawn on a thread of its own, as the device's cores allow. Off keeps it on the "
		"main thread, for devices whose cores are busy.",
		NULL, "system_performance", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_cade_vector_resolution", "Vector Resolution", NULL,
		"For games with a vector monitor, whose picture is made of lines instead of dots: how large it is drawn. "
		"More makes the lines finer and smoother on a big screen, and takes longer.",
		NULL, "video", { { "480", "640x480" }, { "720", "960x720" }, { "960", "1280x960" }, { "1080", "1440x1080" }, { "1440", "1920x1440" },
			{ NULL, NULL } }, "960" },
	{ "arq_cade_vector_width", "Vector Line Width", NULL,
		"How wide a vector monitor's beam is. It looks the same at every resolution.",
		NULL, "video", { { "50", "50%" }, { "75", "75%" }, { "100", "100%" }, { "150", "150%" }, { "200", "200%" }, { "300", "300%" },
			{ NULL, NULL } }, "100" },
	{ "arq_cade_vector_glow", "Vector Line Glow", NULL,
		"A soft light on both sides of a vector monitor's lines, as its glass spreads it. Wider takes longer to draw.",
		NULL, "video", { { "0", "Off" }, { "2", "Narrow" }, { "4", "Medium" }, { "8", "Wide" }, { NULL, NULL } }, "0" },
	{ "arq_cade_panel", "Cabinet Lamps", NULL,
		"For cabinets with lamps or digits beside the screen, which show the score of some games: they are drawn under the picture. Off leaves "
		"the picture alone.",
		NULL, "video", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_cade_rotate", "Rotate Vertical Games", NULL,
		"Games made for a screen on its side are turned upright. Off leaves them as the board draws them, for a "
		"screen that is on its side too. Applies when a game is opened.",
		NULL, "video", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_cade_screens", "Screens", NULL,
		"For cabinets with two screens: both side by side, or one of them larger.",
		NULL, "video", { { "both", "Both" }, { "left", "Left" }, { "right", "Right" }, { NULL, NULL } }, "both" },
	{ "arq_cade_layout", "Button Layout", NULL,
		"Where a game's buttons are on the pad. Pad: B A Y X first, and six buttons in two rows on Y X L and B A R. Modern: six on Y X R and "
		"B A R2, as on most arcade sticks. Panel: every game's buttons along the rows Y X R L and B A R2 L2.",
		NULL, "input", { { "pad", "Pad" }, { "modern", "Modern" }, { "panel", "Panel" }, { NULL, NULL } }, "pad" },
	{ "arq_cade_left_stick_dpad", "Left Stick as D-Pad", NULL,
		"The left stick presses the D-pad too. Off: the game ignores the left stick.",
		NULL, "input", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_cade_ways", "Stick Directions", NULL,
		"One at a Time leaves diagonals out, as a 4-way stick does: the direction pressed last counts. As the Cabinet does so for the games whose "
		"cabinet had such a stick.",
		NULL, "input", { { "cabinet", "As the Cabinet" }, { "8", "All Eight" }, { "4", "One at a Time" }, { NULL, NULL } }, "cabinet" },
	{ "arq_cade_turbo", "Turbo Buttons", NULL,
		"The buttons that fire again and again while held, by the game's own numbers.",
		NULL, "input", { { "disabled", "Off" }, { "1", "Button 1" }, { "2", "Button 2" }, { "3", "Button 3" }, { "12", "Buttons 1 and 2" },
			{ "123", "Buttons 1 to 3" }, { "all", "All" }, { NULL, NULL } }, "disabled" },
	{ "arq_cade_turbo_rate", "Turbo Rate", NULL,
		"How fast a turbo button fires: presses a second.",
		NULL, "input", { { "2", "15 a Second" }, { "3", "10 a Second" }, { "4", "7.5 a Second" }, { "6", "5 a Second" }, { NULL, NULL } }, "2" },
	{ "arq_cade_gun_aim", "Light Gun Aim", NULL,
		"How a pad aims. Stick Moves: the left stick or the d-pad moves the aim. Stick Points: the stick's place "
		"is the place on the screen. Touching the screen aims and fires, and a port can be a light gun instead.",
		NULL, "input", { { "moves", "Stick Moves" }, { "points", "Stick Points" }, { NULL, NULL } }, "moves" },
	{ "arq_cade_gun_speed", "Light Gun Aim Speed", NULL,
		"How fast the stick and the d-pad move the aim.",
		NULL, "input", { { "25", "25%" }, { "50", "50%" }, { "75", "75%" }, { "100", "100%" }, { "150", "150%" }, { "200", "200%" },
			{ "300", "300%" }, { NULL, NULL } }, "100" },
	{ "arq_cade_crosshair", "Light Gun Crosshair", NULL,
		"A crosshair where each gun points, in its player's color, in games that don't show one.",
		NULL, "input", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_cade_scores", "High Scores", NULL,
		"Keeps the scores of games whose board forgot them without power, in a .hi file beside the saves. Needs hiscore.dat in the system folder, "
		"and an entry for the game in it. Applies when a game is opened.",
		NULL, "media", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
};
static const struct retro_core_option_v2_category allCategories[] = {
	{ "system", "System", "The mode, the processor's clock, and which version of a game is played." },
	{ "system_performance", "System: Performance", "Fast mode's thread." },
	{ "system_switches", "System: DIP Switches", "The switches on this game's board." },
	{ "video", "Video", "Vector monitors, vertical games, and cabinets with two screens." },
	{ "input", "Input", "Button layout, turbo buttons, and light guns." },
	{ "media", "Media and Saves", "High scores." },
	{ NULL, NULL, NULL },
};
static struct retro_core_option_v2_category categories[sizeof(allCategories) / sizeof(allCategories[0])];
static struct retro_core_option_v2_definition optionDefinitions[OWN + SWITCHES + 1];
static struct retro_core_options_v2 options = { categories, optionDefinitions };
static struct {
	char key[96], name[80];
	int field;
	char number[RETRO_NUM_CORE_OPTION_VALUES_MAX][12];
} switchOptions[SWITCHES];
static int switchCount;

// A name as part of a key: its letters and digits in lower case, _ for the rest
static void slug(char* to, size_t size, const char* from) {
	size_t n = 0;
	for (; *from && n + 1 < size; from++) {
		if (isalnum((unsigned char) *from)) {
			to[n++] = (char) tolower((unsigned char) *from);
		} else if (n && to[n - 1] != '_') {
			to[n++] = '_';
		}
	}
	to[n && to[n - 1] == '_' ? n - 1 : n] = 0;
}

static void giveOptions(void) {
	memset(optionDefinitions, 0, sizeof(optionDefinitions));
	int systems = 0;
	while (!strncmp(ownOptions[systems].category_key, "system", 6)) {
		optionDefinitions[systems] = ownOptions[systems];
		systems++;
	}
	switchCount = 0;
	for (int i = 0; loaded && i < arcSwitches() && switchCount < SWITCHES; i++) {
		const struct ArcField* const f = arcSwitch(i);
		const char* const name = arcStrings[f->name];
		if (f->settings < 2 || !strcasecmp(name, "Unused") || !strcasecmp(name, "Unknown")) {
			continue;
		}
		struct retro_core_option_v2_definition* const d = &optionDefinitions[systems + switchCount];
		char part[48];
		slug(part, sizeof(part), name);
		snprintf(switchOptions[switchCount].key, sizeof(switchOptions[0].key), "arq_cade_dip_%s_%s", arcGame.set->name, part);
		snprintf(switchOptions[switchCount].name, sizeof(switchOptions[0].name), "%s", name);
		for (int k = 0; k < switchCount; k++) {
			if (!strcmp(switchOptions[k].key, switchOptions[switchCount].key)) {
				size_t const n = strlen(switchOptions[switchCount].key);
				snprintf(switchOptions[switchCount].key + n, sizeof(switchOptions[0].key) - n, "_%d", i);
				break;
			}
		}
		switchOptions[switchCount].field = i;
		d->key = switchOptions[switchCount].key;
		d->desc = switchOptions[switchCount].name;
		d->info = "A switch on the game's board. Most are read only when the game starts: Restart after a change.";
		d->category_key = "system_switches";
		int n = 0;
		for (int k = 0; k < f->settings && n < RETRO_NUM_CORE_OPTION_VALUES_MAX - 1; k++) {
			const struct ArcSetting* const s = &arcSettings[f->first + k];
			char* const number = switchOptions[switchCount].number[n];
			snprintf(number, sizeof(switchOptions[0].number[0]), "%x", s->value);
			d->values[n++] = (struct retro_core_option_value) { number, arcStrings[s->name] };
			if (s->value == f->value) {
				d->default_value = number;
			}
		}
		switchCount++;
	}
	memcpy(&optionDefinitions[systems + switchCount], &ownOptions[systems], (size_t) (OWN - systems) * sizeof(ownOptions[0]));
	int n = 0;
	for (size_t i = 0; i < sizeof(allCategories) / sizeof(allCategories[0]); i++) {
		if (switchCount || !allCategories[i].key || strcmp(allCategories[i].key, "system_switches")) {
			categories[n++] = allCategories[i];
		}
	}
	optionsGive(environ_cb, &options);
	optionsForget();
}

static bool guns;  // whether the set has any

static bool showOptions(void) {
	struct retro_core_option_display display = { "arq_cade_threads", optionIs(environ_cb, "arq_cade_mode", "fast") };
	environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &display);
	bool const gun = loaded && guns, vector = loaded && arcOutput.vector;
	struct retro_core_option_display const some[] = { { "arq_cade_screens", loaded && arcOutput.screens > 1 }, { "arq_cade_gun_aim", gun }, { "arq_cade_turbo_rate", !optionIs(environ_cb, "arq_cade_turbo", "disabled") },
		{ "arq_cade_gun_speed", gun && !optionIs(environ_cb, "arq_cade_gun_aim", "points") }, { "arq_cade_crosshair", gun },
		{ "arq_cade_vector_resolution", vector }, { "arq_cade_vector_width", vector }, { "arq_cade_vector_glow", vector },
		{ "arq_cade_panel", loaded && arcOutput.panel } };
	for (size_t i = 0; i < sizeof(some) / sizeof(some[0]); i++) {
		display = some[i];
		environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &display);
	}
	return true;
}

// What a vector monitor's picture looks like, before a game is loaded and whenever it changes
static void vectorOptions(void) {
	static const char* const keys[3] = { "arq_cade_vector_resolution", "arq_cade_vector_width", "arq_cade_vector_glow" };
	static int looks[3] = { 960, 100, 0 };
	bool changed = false;
	for (unsigned i = 0; i < 3; i++) {
		const char* const value = optionValue(environ_cb, keys[i]);
		int const look = value ? atoi(value) : looks[i];
		changed |= look != looks[i];
		looks[i] = look;
	}
	if (!changed) {
		return;
	}
	int const lines = arcOutput.height;
	arcVectorLook(looks[0], looks[1] / 100.0, looks[2]);
	if (loaded && arcOutput.vector && arcOutput.height != lines) {
		struct retro_system_av_info info;
		retro_get_system_av_info(&info);
		environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &info);
	}
}

static void readOptions(void) {
	int const mode = optionIs(environ_cb, "arq_cade_mode", "exact") ? ARC_MODE_EXACT
		: optionIs(environ_cb, "arq_cade_mode", "balanced") ? ARC_MODE_BALANCED : ARC_MODE_FAST;
	bool const threads = !optionIs(environ_cb, "arq_cade_threads", "disabled");
	static int modeWas = -1;
	static bool threadsWere;
	if (mode != modeWas || threads != threadsWere) {
		modeWas = mode, threadsWere = threads;
		arcSetMode(mode, threads);
	}
	arcSetPanel(!optionIs(environ_cb, "arq_cade_panel", "disabled"));
	int const screens = optionIs(environ_cb, "arq_cade_screens", "left") ? ARC_SCREENS_FIRST
		: optionIs(environ_cb, "arq_cade_screens", "right") ? ARC_SCREENS_SECOND : ARC_SCREENS_ALL;
	static int screensWere = -1;
	if (screens != screensWere) {
		bool const running = screensWere >= 0 && loaded;
		screensWere = screens;
		arcSetScreens(screens);
		if (running && arcOutput.screens > 1) {
			struct retro_system_av_info info;
			retro_get_system_av_info(&info);
			environ_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &info.geometry);
		}
	}
	vectorOptions();
	const char* const clock = optionValue(environ_cb, "arq_cade_cpu_clock");
	arcCpuSpeed(clock ? (unsigned) atoi(clock) : 100);
	for (int i = 0; i < switchCount; i++) {
		const char* const value = optionValue(environ_cb, switchOptions[i].key);
		if (value) {
			arcSwitchSet(switchOptions[i].field, (uint32_t) strtoul(value, NULL, 16));
		}
	}
}

void retro_set_environment(retro_environment_t cb) {
	environ_cb = cb;
	struct retro_log_callback log;
	if (cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log)) {
		log_cb = log.log;
	}
	bool noGame = false;
	cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &noGame);
	static const struct retro_controller_description pads[] = { { "Joystick", RETRO_DEVICE_JOYPAD }, { "Light Gun", RETRO_DEVICE_LIGHTGUN } };
	static const struct retro_controller_info controllers[] = { { pads, 2 }, { pads, 2 }, { pads, 2 }, { pads, 2 }, { NULL, 0 } };
	cb(RETRO_ENVIRONMENT_SET_CONTROLLER_INFO, (void*) controllers);
	giveOptions();
	static struct retro_core_options_update_display_callback update = { showOptions };
	cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_UPDATE_DISPLAY_CALLBACK, &update);
}

void retro_set_video_refresh(retro_video_refresh_t cb) {
	video_cb = cb;
}

void retro_set_audio_sample(retro_audio_sample_t cb) {
	(void) cb;
}

void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) {
	audio_batch_cb = cb;
}

void retro_set_input_poll(retro_input_poll_t cb) {
	input_poll_cb = cb;
}

void retro_set_input_state(retro_input_state_t cb) {
	input_state_cb = cb;
}

void retro_init(void) {
}

void retro_deinit(void) {
	arcUnload();
}

unsigned retro_api_version(void) {
	return RETRO_API_VERSION;
}

void retro_get_system_info(struct retro_system_info* info) {
	memset(info, 0, sizeof(*info));
	info->library_name = "arqCADE";
	info->library_version = ARQ_CADE_VERSION;
	info->valid_extensions = "zip|7z|chd";
	info->need_fullpath = true;
	info->block_extract = true;
}

static bool upright(void) {
	return loaded && arcOutput.rotate & 1 && !optionIs(environ_cb, "arq_cade_rotate", "disabled");
}

static double shape;  // the picture's, as the frontend knows it

void retro_get_system_av_info(struct retro_system_av_info* info) {
	memset(info, 0, sizeof(*info));
	if (!loaded) {
		info->geometry = (struct retro_game_geometry) { PICKER_WIDTH, PICKER_HEIGHT, ARC_WIDTH_MAX, ARC_HEIGHT_MAX, 4.0f / 3.0f };
		info->timing.fps = 60;
		info->timing.sample_rate = PICKER_SOUND * 60;
		return;
	}
	// (The frontend turns the picture, so its shape is given as the board draws it.)
	unsigned const width = (unsigned) arcOutput.width, height = (unsigned) arcOutput.height;
	info->geometry = (struct retro_game_geometry) { width, height, arcOutput.vector ? width : ARC_WIDTH_MAX, arcOutput.vector ? height : ARC_HEIGHT_MAX,
		(float) (upright() ? 1 / arcOutput.aspect : arcOutput.aspect) };
	info->timing.fps = arcOutput.frameRate;
	info->timing.sample_rate = arcOutput.soundRate;
	shape = arcOutput.aspect;
}

static bool lightGun[ARC_PLAYERS];  // the ports that are one

void retro_set_controller_port_device(unsigned port, unsigned device) {
	if (port < ARC_PLAYERS) {
		lightGun[port] = device == RETRO_DEVICE_LIGHTGUN;
	}
}

// A board's calendar starts at the host's local time, as its battery would have kept it.
static void setTime(void) {
	time_t const now = time(NULL);
	struct tm t;
	if (localtime_r(&now, &t)) {
		int const years = t.tm_year - 100;
		arcSetTime(((int64_t) years * 365 + (years + 3) / 4 + t.tm_yday) * 86400 + t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec);
	}
}

// What a save state holds besides the board, so that run-ahead, which goes back to one every frame, does the same each time
struct Beside {
	uint32_t turbo;                  // frames, for the turbo buttons
	uint8_t across[ARC_PLAYERS];     // whether the direction pressed last was left or right
	uint8_t before[ARC_PLAYERS];     // the directions a frame ago
	uint8_t scores;                  // scoresBack
	uint8_t key;                     // of a mahjong panel: the one that the pad's cursor is on,
	uint8_t keySeen;                 // for how many frames more that is shown,
	uint8_t keyMoves;                // and for how many the d-pad has been held
};
static struct Beside beside;

// Cheats: bytes that are written before every frame
enum { CHEATS = 256, CHEAT_CHANGES = 8 };
static struct {
	uint32_t address;
	uint8_t value;
	uint8_t changes;                 // how often it found another value: the first few times compiled code is dropped, as it may be a program's
} cheats[CHEATS];
static unsigned cheatCount;

void retro_reset(void) {
	if (loaded) {
		setTime();
		readOptions();
		scoresReset();
		arcPower();
	}
}

// The board's buttons on the pad: the four on its face, then L, R, L2, R2. Six in two rows of three go on
// Y X L and B A R, the way pads carry them.
static const unsigned faceFirst[ARC_BUTTONS] = {
	RETRO_DEVICE_ID_JOYPAD_B, RETRO_DEVICE_ID_JOYPAD_A, RETRO_DEVICE_ID_JOYPAD_Y, RETRO_DEVICE_ID_JOYPAD_X, RETRO_DEVICE_ID_JOYPAD_L,
	RETRO_DEVICE_ID_JOYPAD_R, RETRO_DEVICE_ID_JOYPAD_L2, RETRO_DEVICE_ID_JOYPAD_R2, 16, 16,
};
static const unsigned twoRows[ARC_BUTTONS] = {
	RETRO_DEVICE_ID_JOYPAD_Y, RETRO_DEVICE_ID_JOYPAD_X, RETRO_DEVICE_ID_JOYPAD_L, RETRO_DEVICE_ID_JOYPAD_B, RETRO_DEVICE_ID_JOYPAD_A,
	RETRO_DEVICE_ID_JOYPAD_R, 16, 16, 16, 16,
};

static const unsigned twoRowsModern[ARC_BUTTONS] = {
	RETRO_DEVICE_ID_JOYPAD_Y, RETRO_DEVICE_ID_JOYPAD_X, RETRO_DEVICE_ID_JOYPAD_R, RETRO_DEVICE_ID_JOYPAD_B, RETRO_DEVICE_ID_JOYPAD_A,
	RETRO_DEVICE_ID_JOYPAD_R2, 16, 16, 16, 16,
};
static const unsigned rowsOfPanel[ARC_BUTTONS] = {
	RETRO_DEVICE_ID_JOYPAD_Y, RETRO_DEVICE_ID_JOYPAD_X, RETRO_DEVICE_ID_JOYPAD_R, RETRO_DEVICE_ID_JOYPAD_L, RETRO_DEVICE_ID_JOYPAD_B,
	RETRO_DEVICE_ID_JOYPAD_A, RETRO_DEVICE_ID_JOYPAD_R2, RETRO_DEVICE_ID_JOYPAD_L2, 16, 16,
};
static enum { LAYOUT_PAD, LAYOUT_MODERN, LAYOUT_PANEL } layoutIs;

static const unsigned* layout(void) {
	bool const six = arcButtonName(0, 5) && arcButtonName(0, 6) && !arcButtonName(0, 7);
	return six ? layoutIs == LAYOUT_PAD ? twoRows : twoRowsModern : layoutIs == LAYOUT_PANEL ? rowsOfPanel : faceFirst;
}

static int readLayout(void) {
	return optionIs(environ_cb, "arq_cade_layout", "modern") ? LAYOUT_MODERN : optionIs(environ_cb, "arq_cade_layout", "panel") ? LAYOUT_PANEL : LAYOUT_PAD;
}

static bool levers, panel;  // whether the set has any

// The pad's buttons for the coin door's: L3, and for those after the first that have names, as the ones that lead through an old board's
// setup, what the set leaves free. 16 for none
static unsigned services[ARC_SERVICES];

static void placeServices(void) {
	static const unsigned ids[] = { RETRO_DEVICE_ID_JOYPAD_R3, RETRO_DEVICE_ID_JOYPAD_R2, RETRO_DEVICE_ID_JOYPAD_L2, RETRO_DEVICE_ID_JOYPAD_R,
		RETRO_DEVICE_ID_JOYPAD_L, RETRO_DEVICE_ID_JOYPAD_X, RETRO_DEVICE_ID_JOYPAD_Y };
	bool const triggers = arcHasField(ARC_FIELD_STICK, 0);
	unsigned next = arcHasField(ARC_FIELD_TEST, 0);
	services[0] = RETRO_DEVICE_ID_JOYPAD_L3;
	for (int n = 1; n < ARC_SERVICES; n++) {
		services[n] = 16;
		for (; arcServiceName(n + 1) && services[n] == 16 && next < sizeof(ids) / sizeof(ids[0]); next++) {
			bool taken = triggers && (ids[next] == RETRO_DEVICE_ID_JOYPAD_L2 || ids[next] == RETRO_DEVICE_ID_JOYPAD_R2);
			taken |= panel && next > 2;                    // (the calls of a mahjong panel: padKeys)
			for (int b = 0; b < ARC_BUTTONS; b++) {
				taken |= layout()[b] == ids[next] && arcButtonName(0, b + 1);
			}
			services[n] = taken ? 16 : ids[next];
		}
	}
}

// Left Stick as D-Pad, where the game has no use of its own for a player's left stick
static bool stickIsPad(unsigned p) {
	return !optionIs(environ_cb, "arq_cade_left_stick_dpad", "disabled") && !levers && !arcHasDial() && !(guns && arcHasField(ARC_FIELD_GUN, (int) p));
}

static void setDescriptors(void) {
	static struct retro_input_descriptor list[ARC_PLAYERS * (ARC_BUTTONS + 15) + ARC_SERVICES + 12];
	static char names[ARC_PLAYERS][ARC_BUTTONS][48];
	int n = 0;
	for (int p = 0; p < arcPlayers(); p++) {
		static const struct {
			unsigned id;
			const char* name;
		} common[] = {
			{ RETRO_DEVICE_ID_JOYPAD_LEFT, "Left" }, { RETRO_DEVICE_ID_JOYPAD_UP, "Up" }, { RETRO_DEVICE_ID_JOYPAD_DOWN, "Down" },
			{ RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" }, { RETRO_DEVICE_ID_JOYPAD_START, "Start" }, { RETRO_DEVICE_ID_JOYPAD_SELECT, "Coin" },
		};
		for (size_t i = 0; i < sizeof(common) / sizeof(common[0]); i++) {
			list[n++] = (struct retro_input_descriptor) { (unsigned) p, RETRO_DEVICE_JOYPAD, 0, common[i].id, common[i].name };
		}
		for (int b = 0; b < ARC_BUTTONS; b++) {
			const char* const name = arcButtonName(p, b + 1);
			if (name && layout()[b] < 16) {
				if (*name) {
					snprintf(names[p][b], sizeof(names[p][b]), "%s", name);
				} else {
					snprintf(names[p][b], sizeof(names[p][b]), "Button %d", b + 1);
				}
				list[n++] = (struct retro_input_descriptor) { (unsigned) p, RETRO_DEVICE_JOYPAD, 0, layout()[b], names[p][b] };
			}
		}
		if (guns && arcHasField(ARC_FIELD_GUN, p)) {
			for (unsigned i = 0; i < 2; i++) {
				list[n++] = (struct retro_input_descriptor) { (unsigned) p, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, i, i ? "Aim Up and Down" : "Aim Across" };
			}
		} else if (arcHasDial()) {
			list[n++] = (struct retro_input_descriptor) { (unsigned) p, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,
				RETRO_DEVICE_ID_ANALOG_X, "Dial (or the mouse)" };
		}
		if (stickIsPad((unsigned) p)) {
			for (unsigned i = 0; i < 2; i++) {
				list[n++] = (struct retro_input_descriptor) { (unsigned) p, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, i, i ? "Up / Down" : "Left / Right" };
			}
		}
		if (levers) {
			static const struct {
				unsigned index, id;
				const char* name;
			} sticks[] = {
				{ RETRO_DEVICE_INDEX_ANALOG_LEFT, 0, "Left Stick Across" }, { RETRO_DEVICE_INDEX_ANALOG_LEFT, 1, "Left Stick Up and Down" },
				{ RETRO_DEVICE_INDEX_ANALOG_RIGHT, 0, "Right Stick Across" }, { RETRO_DEVICE_INDEX_ANALOG_RIGHT, 1, "Right Stick Up and Down" },
				{ RETRO_DEVICE_INDEX_ANALOG_BUTTON, RETRO_DEVICE_ID_JOYPAD_L2, "Left Trigger" },
				{ RETRO_DEVICE_INDEX_ANALOG_BUTTON, RETRO_DEVICE_ID_JOYPAD_R2, "Right Trigger" },
			};
			for (size_t i = 0; i < sizeof(sticks) / sizeof(sticks[0]); i++) {
				list[n++] = (struct retro_input_descriptor) { (unsigned) p, RETRO_DEVICE_ANALOG, sticks[i].index, sticks[i].id, sticks[i].name };
			}
		}
	}
	static const struct {
		unsigned id;
		const char* name;
	} hand[] = {
		{ RETRO_DEVICE_ID_JOYPAD_LEFT, "Key to the Left" }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, "Key to the Right" }, { RETRO_DEVICE_ID_JOYPAD_B, "Press the Key" },
		{ RETRO_DEVICE_ID_JOYPAD_A, "Ron" }, { RETRO_DEVICE_ID_JOYPAD_Y, "Chi" }, { RETRO_DEVICE_ID_JOYPAD_X, "Pon" }, { RETRO_DEVICE_ID_JOYPAD_L, "Kan" },
		{ RETRO_DEVICE_ID_JOYPAD_R, "Reach" }, { RETRO_DEVICE_ID_JOYPAD_UP, "Bet" },
	};
	for (size_t i = 0; panel && i < sizeof(hand) / sizeof(hand[0]); i++) {
		list[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, hand[i].id, hand[i].name };
	}
	for (int i = 0; i < ARC_SERVICES; i++) {
		const char* const name = arcServiceName(i + 1);
		if (services[i] < 16 && (name || !i)) {
			list[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, services[i], name && *name ? name : "Service Coin" };
		}
	}
	if (arcHasField(ARC_FIELD_TEST, 0) || !arcServiceName(2)) {
		list[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R3, "Test Switch" };
	}
	memset(&list[n], 0, sizeof(list[n]));
	environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, list);
}

// What a machine whose battery memory is still empty waits for, where its own screen doesn't say so or a pad's
// player can't know which key is meant. (These and their other versions; every other board sets itself up.)
static const struct FirstStart { const char* set; const char* says; } firstStarts[] = {
	{ "zookeep", "First start: the machine asks for its location's name. Restart it once to play." },
	{ "opwolf3", "First start: the machine sets up its memory. Wait ten seconds, then restart it once to play." },
	{ "joust2", "First start: once the machine says FACTORY SETTINGS RESTORED, restart it to play." },
	{ "qtono1", "First start: press the second player's Start to begin." },
	{ "qsangoku", "First start: press the second player's Start to begin." },
	{ "funcube", "First start: press the service key (L3) to clear the memory error." },
	{ "funcube3", "First start: press the service key (L3) to clear the memory error." },
};
static const char* firstStart;  // to be said at the first frame, unless the frontend brings back what the battery kept
static uint32_t keptAtStart;

static uint32_t keptHash(void) {
	uint32_t hash = 2166136261;
	const uint8_t* const kept = arcSaveData();
	for (size_t i = 0; i < arcSaveSize(); i++) {
		hash = (hash ^ kept[i]) * 16777619;
	}
	return hash;
}

static void firstStartFind(void) {
	const struct ArcSet* const set = arcGame.set;
	const char* const parent = set->parent < 0 ? "" : arcSets[set->parent].name;
	firstStart = NULL;
	for (size_t i = 0; i < sizeof(firstStarts) / sizeof(firstStarts[0]); i++) {
		if (!strcmp(set->name, firstStarts[i].set) || !strcmp(parent, firstStarts[i].set)) {
			firstStart = firstStarts[i].says;
		}
	}
	keptAtStart = firstStart ? keptHash() : 0;
}

static void firstStartSay(void) {
	if (firstStart && keptHash() == keptAtStart) {
		struct retro_message message = { firstStart, 900 };
		environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
	}
	firstStart = NULL;
}

static bool start(const char* set) {
	char problem[1024];
	vectorOptions();
	if (!arcLoad(gamePath, set, systemFolder, problem, sizeof(problem))) {
		arqLoadError(environ_cb, log_cb, "arqCADE", "%s", problem);
		return false;
	}
	loaded = true;
	levers = panel = guns = false;
	for (int p = 0; p < 2 * ARC_PLAYERS; p++) {
		levers |= arcHasField(ARC_FIELD_TRACK, p) || arcHasField(ARC_FIELD_STICK, p) || arcHasField(ARC_FIELD_UP2, p) || arcHasField(ARC_FIELD_LEFT2, p);
		panel |= arcHasField(ARC_FIELD_KEY, p);
		guns |= arcHasField(ARC_FIELD_GUN, p);
	}
	layoutIs = readLayout();
	placeServices();
	setTime();
	giveOptions();
	readOptions();
	showOptions();
	arcPower();  // with the switches as they're set
	firstStartFind();
	memset(&beside, 0, sizeof(beside));
	scoresStart(optionIs(environ_cb, "arq_cade_scores", "disabled") ? NULL : systemFolder, saveFolder, arcGame.set->name, arcGame.set->name);
	setDescriptors();
	unsigned turns = upright() ? (unsigned) arcOutput.rotate & 3 : 0;
	environ_cb(RETRO_ENVIRONMENT_SET_ROTATION, &turns);
	size_t size;
	uint32_t address;
	uint8_t* const ram = arcWorkRam(&size, &address);
	static struct retro_memory_descriptor descriptor;
	static struct retro_memory_map map = { &descriptor, 1 };
	descriptor = (struct retro_memory_descriptor) { RETRO_MEMDESC_SYSTEM_RAM, ram, 0, address, 0, 0, size, NULL };
	environ_cb(RETRO_ENVIRONMENT_SET_MEMORY_MAPS, &map);
	bool achievements = true;
	environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &achievements);
	if (log_cb) {
		log_cb(RETRO_LOG_INFO, "arqCADE: %s (%s), %s%s%s\n", arcGame.set->title, arcGame.set->name, arcGame.set->machine, *problem ? "; " : "", problem);
		if (arcGame.badDumps) {
			log_cb(RETRO_LOG_WARN, "arqCADE: %d of its files are dumps MAME marks as bad\n", arcGame.badDumps);
		}
	}
	return true;
}

bool retro_load_game(const struct retro_game_info* game) {
	if (!game || !game->path) {
		return false;
	}
	enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
	if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format)) {
		return false;
	}
	const char* folder = NULL;
	environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &folder);
	snprintf(systemFolder, sizeof(systemFolder), "%s", folder ? folder : "");
	const char* saves = NULL;
	environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &saves);
	snprintf(saveFolder, sizeof(saveFolder), "%s", saves ? saves : systemFolder);
	snprintf(gamePath, sizeof(gamePath), "%s", game->path);
	char set[64] = "";
	char* const hash = strrchr(gamePath, '#');
	if (hash && hash - gamePath > 3 && (!strncasecmp(hash - 4, ".zip", 4) || !strncasecmp(hash - 3, ".7z", 3))) {
		*hash = 0;
		snprintf(set, sizeof(set), "%s", hash + 1);
		char* const dot = strrchr(set, '.');
		if (dot) {
			*dot = 0;
		}
	}
	if (!*set && !optionIs(environ_cb, "arq_cade_version_picker", "disabled")) {
		static const struct ArcSet* found[PICKER_MOST];
		int const n = arcSetsIn(gamePath, systemFolder, found, PICKER_MOST);
		if (n > 1) {
			pickerStart(found, n);
			picking = true;
			return true;
		}
	}
	return start(set);
}

bool retro_load_game_special(unsigned type, const struct retro_game_info* info, size_t num) {
	(void) type;
	(void) info;
	(void) num;
	return false;
}

void retro_unload_game(void) {
	if (loaded) {
		scoresStop();
	}
	loaded = picking = false;
	cheatCount = 0;
	arcUnload();
}

unsigned retro_get_region(void) {
	return RETRO_REGION_NTSC;
}

// A mahjong panel on a keyboard, where MAME has it
static const struct {
	unsigned key;
	const char* name;
} panelKeys[ARC_KEYS] = {
	{ RETROK_a, "A" }, { RETROK_b, "B" }, { RETROK_c, "C" }, { RETROK_d, "D" }, { RETROK_e, "E" }, { RETROK_f, "F" }, { RETROK_g, "G" }, { RETROK_h, "H" },
	{ RETROK_i, "I" }, { RETROK_j, "J" }, { RETROK_k, "K" }, { RETROK_l, "L" }, { RETROK_m, "M" }, { RETROK_n, "N" }, { RETROK_LCTRL, "Kan" },
	{ RETROK_LALT, "Pon" }, { RETROK_SPACE, "Chi" }, { RETROK_LSHIFT, "Reach" }, { RETROK_z, "Ron" }, { RETROK_3, "Bet" }, { RETROK_RALT, "Last Chance" },
	{ RETROK_RCTRL, "Score" }, { RETROK_RSHIFT, "Double Up" }, { RETROK_y, "Flip Flop" }, { RETROK_RETURN, "Big" }, { RETROK_BACKSPACE, "Small" },
};

// And on a pad: left and right go along all the keys that the set has, one button presses the one that is shown, and the calls have buttons of their own
static const struct {
	unsigned id;
	enum ArcKey key;
} padKeys[] = {
	{ RETRO_DEVICE_ID_JOYPAD_A, ARC_KEY_RON }, { RETRO_DEVICE_ID_JOYPAD_Y, ARC_KEY_CHI }, { RETRO_DEVICE_ID_JOYPAD_X, ARC_KEY_PON },
	{ RETRO_DEVICE_ID_JOYPAD_L, ARC_KEY_KAN }, { RETRO_DEVICE_ID_JOYPAD_R, ARC_KEY_REACH }, { RETRO_DEVICE_ID_JOYPAD_UP, ARC_KEY_BET },
};

static uint32_t padPanel(void) {
	enum { FIRST = 18, EACH = 5, SHOWN = 180 };
	uint32_t const has = arcPanelKeys();
	unsigned const stick = stickIsPad(0) ? stickDpadHeld(input_state_cb, 0) : 0;
	bool const left = input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT) || stick >> RETRO_DEVICE_ID_JOYPAD_LEFT & 1;
	bool const right = input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT) || stick >> RETRO_DEVICE_ID_JOYPAD_RIGHT & 1;
	bool const press = input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B);
	beside.keyMoves = left == right ? 0 : beside.keyMoves < FIRST + EACH ? beside.keyMoves + 1 : FIRST + 1;
	beside.keySeen = left || right || press ? SHOWN : beside.keySeen ? beside.keySeen - 1 : 0;
	beside.key %= ARC_KEYS;
	bool const moves = beside.keyMoves == 1 || beside.keyMoves == FIRST + EACH;
	for (unsigned i = 0; has && (moves || !(has >> beside.key & 1)) && i < ARC_KEYS; i++) {
		beside.key = (uint8_t) ((beside.key + (left ? ARC_KEYS - 1 : 1)) % ARC_KEYS);
		if (has >> beside.key & 1) {
			break;
		}
	}
	uint32_t keys = press ? 1u << beside.key : 0;
	for (size_t i = 0; i < sizeof(padKeys) / sizeof(padKeys[0]); i++) {
		keys |= input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, padKeys[i].id) ? 1u << padKeys[i].key : 0;
	}
	return keys;
}

// The keys along the picture's lower edge while the pad's cursor is in use, as much of them as there is room for
static void drawPanel(void) {
	int const width = arcOutput.width, high = 12, y = arcOutput.height - high;
	uint32_t const has = arcPanelKeys();
	int all = 0, before = 0;
	for (int k = 0; k < ARC_KEYS; k++) {
		int const wide = has >> k & 1 ? 6 * (int) strlen(panelKeys[k].name) + 6 : 0;
		all += wide, before += k < beside.key ? wide : 0;
	}
	if (y < 0 || !all) {
		return;
	}
	arcPictureTouched = true;
	for (int i = 0; i < high * width; i++) {
		arcPicture[y * width + i] = 0x101418;
	}
	int x = all <= width ? (width - all) / 2 : before < width / 2 ? 0 : before > all - width / 2 ? width - all : width / 2 - before;
	for (int k = 0; k < ARC_KEYS; k++) {
		int const letters = has >> k & 1 ? (int) strlen(panelKeys[k].name) : 0, wide = letters ? 6 * letters + 6 : 0;
		for (int i = 0; i < wide * high; i++) {
			int const column = x + i % wide, row = i / wide - 2, c = (i % wide - 3 + 6) / 6 - 1, bit = i % wide - 3 - 6 * c;
			bool const ink = c >= 0 && c < letters && bit < 5 && row >= 0 && row < 8 && arcLetters[panelKeys[k].name[c] - 32][row] >> (4 - bit) & 1;
			if (column >= 0 && column < width) {
				arcPicture[(y + i / wide) * width + column] = k == beside.key ? ink ? 0xFFFFFF : 0x1F6F78 : ink ? 0xD8DCE0 : 0x101418;
			}
		}
		x += wide;
	}
}

static int state(unsigned p, unsigned device, unsigned id) {
	return input_state_cb(p, device, 0, id);
}

// Where a player's gun points: a light gun, a touch on the screen, or the left stick, which moves the aim (a third of a
// second across the picture when it's pushed all the way, slower the less it is) or whose place is the place aimed at.
static void readGun(unsigned p) {
	struct ArcPlayer* const to = &arcInput.player[p];
	if (lightGun[p]) {
		static const struct {
			unsigned id;
			uint32_t bit;
		} buttons[] = {
			{ RETRO_DEVICE_ID_LIGHTGUN_TRIGGER, ARC_BUTTON1 }, { RETRO_DEVICE_ID_LIGHTGUN_AUX_A, ARC_BUTTON1 << 1 }, { RETRO_DEVICE_ID_LIGHTGUN_AUX_B, ARC_BUTTON1 << 2 },
			{ RETRO_DEVICE_ID_LIGHTGUN_AUX_C, ARC_BUTTON1 << 3 }, { RETRO_DEVICE_ID_LIGHTGUN_RELOAD, ARC_BUTTON1 },
			{ RETRO_DEVICE_ID_LIGHTGUN_START, ARC_START }, { RETRO_DEVICE_ID_LIGHTGUN_SELECT, ARC_COIN },
		};
		for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
			to->buttons |= state(p, RETRO_DEVICE_LIGHTGUN, buttons[i].id) ? buttons[i].bit : 0;
		}
		// (A shot off the screen is one at its corner.)
		bool const off = state(p, RETRO_DEVICE_LIGHTGUN, RETRO_DEVICE_ID_LIGHTGUN_RELOAD) || state(p, RETRO_DEVICE_LIGHTGUN, RETRO_DEVICE_ID_LIGHTGUN_IS_OFFSCREEN);
		to->aim[0] = off ? -32767 : (int16_t) state(p, RETRO_DEVICE_LIGHTGUN, RETRO_DEVICE_ID_LIGHTGUN_SCREEN_X);
		to->aim[1] = off ? -32767 : (int16_t) state(p, RETRO_DEVICE_LIGHTGUN, RETRO_DEVICE_ID_LIGHTGUN_SCREEN_Y);
		to->aimed = true;
		return;
	}
	if (!p && state(p, RETRO_DEVICE_POINTER, RETRO_DEVICE_ID_POINTER_PRESSED)) {
		to->aim[0] = (int16_t) state(p, RETRO_DEVICE_POINTER, RETRO_DEVICE_ID_POINTER_X);
		to->aim[1] = (int16_t) state(p, RETRO_DEVICE_POINTER, RETRO_DEVICE_ID_POINTER_Y);
		to->buttons |= ARC_BUTTON1;
		to->aimed = true;
		return;
	}
	// A mouse: the first player's aims where its arrow is, which a click does as well, and the others' move the aim, a dot of the picture at a time
	int const moved[2] = { state(p, RETRO_DEVICE_MOUSE, RETRO_DEVICE_ID_MOUSE_X), state(p, RETRO_DEVICE_MOUSE, RETRO_DEVICE_ID_MOUSE_Y) };
	to->buttons |= p && state(p, RETRO_DEVICE_MOUSE, RETRO_DEVICE_ID_MOUSE_LEFT) ? ARC_BUTTON1 : 0;
	to->buttons |= state(p, RETRO_DEVICE_MOUSE, RETRO_DEVICE_ID_MOUSE_RIGHT) ? ARC_BUTTON1 << 1 : 0;
	to->buttons |= state(p, RETRO_DEVICE_MOUSE, RETRO_DEVICE_ID_MOUSE_MIDDLE) ? ARC_BUTTON1 << 2 : 0;
	bool const points = optionIs(environ_cb, "arq_cade_gun_aim", "points");
	if (!points && (moved[0] || moved[1])) {
		int const arrow[2] = { p ? 0 : state(p, RETRO_DEVICE_POINTER, RETRO_DEVICE_ID_POINTER_X), p ? 0 : state(p, RETRO_DEVICE_POINTER, RETRO_DEVICE_ID_POINTER_Y) };
		to->aimed = arrow[0] || arrow[1];
		for (unsigned i = 0; i < 2; i++) {
			int const by = moved[i] * (65534 / ((i == (unsigned) upright() ? arcOutput.width : arcOutput.height) | 1));
			to->aim[i] = (int16_t) (to->aimed ? arrow[i] : by < -32767 ? -32767 : by > 32767 ? 32767 : by);
		}
		return;
	}
	enum { DEAD = 0x1000, STEP = 3072, PAD = 20000 };  // PAD: how far the d-pad pushes the stick
	const char* const percent = optionValue(environ_cb, "arq_cade_gun_speed");
	int const speed = percent ? atoi(percent) : 100;
	for (unsigned i = 0; i < 2; i++) {
		int push = input_state_cb(p, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, i);
		if (points) {
			to->aim[i] = (int16_t) (push < -32767 ? -32767 : push);
			continue;
		}
		uint32_t const less = i ? ARC_UP : ARC_LEFT, more = i ? ARC_DOWN : ARC_RIGHT;
		push = to->buttons & less ? -PAD : to->buttons & more ? PAD : push;
		int const past = abs(push) - DEAD;
		int64_t const step = past <= 0 ? 0 : (int64_t) past * past * STEP * speed / 100 / ((int64_t) (32767 - DEAD) * (32767 - DEAD));
		to->aim[i] = (int16_t) (push < 0 ? -step : step);
	}
	to->aimed = points;
}

// The player sees the picture of a turned screen upright, and aims in what is seen: the board has it as it draws it
static void turnAim(struct ArcPlayer* p) {
	int16_t const across = p->aim[0], down = p->aim[1];
	switch (upright() ? arcOutput.rotate & 3 : 0) {
	case 1: p->aim[0] = (int16_t) -down, p->aim[1] = across; break;
	case 2: p->aim[0] = (int16_t) -across, p->aim[1] = (int16_t) -down; break;
	case 3: p->aim[0] = down, p->aim[1] = (int16_t) -across; break;
	default: break;
	}
}

// The guns' crosshairs, over the picture that was just made
static void drawCrosshairs(void) {
	static const uint32_t colors[ARC_PLAYERS] = { 0xFF2020, 0x2060FF, 0x20E020, 0xFFE020 };
	int const width = arcOutput.width, height = arcOutput.height, arm = height / 40 + 2;
	for (int p = 0; p < ARC_PLAYERS; p++) {
		int x, y;
		if (!arcGunAt(p, &x, &y)) {
			continue;
		}
		arcPictureTouched = true;
		for (int k = -arm; k <= arm; k++) {
			if (x + k >= 0 && x + k < width) {
				arcPicture[y * width + x + k] = colors[p];
			}
			if (y + k >= 0 && y + k < height) {
				arcPicture[(y + k) * width + x] = colors[p];
			}
		}
	}
}

static uint32_t turboButtons(void) {
	const char* const value = optionValue(environ_cb, "arq_cade_turbo");
	uint32_t bits = 0;
	if (value && !strcmp(value, "all")) {
		return ((1u << ARC_BUTTONS) - 1) * ARC_BUTTON1;
	}
	for (const char* c = value; c && *c >= '1' && *c <= '9'; c++) {
		bits |= (uint32_t) ARC_BUTTON1 << (*c - '1');
	}
	return bits;
}

// Turbo buttons, and a stick that knows one direction at a time
static void changeInput(void) {
	const char* const rate = optionValue(environ_cb, "arq_cade_turbo_rate");
	unsigned const frames = rate && atoi(rate) > 0 ? (unsigned) atoi(rate) : 2;
	uint32_t const turbo = beside.turbo++ / frames & 1 ? turboButtons() : 0;
	bool const four = optionIs(environ_cb, "arq_cade_ways", "4") ||
		(arcGame.set->flags & ARC_SET_FOUR_WAYS && !optionIs(environ_cb, "arq_cade_ways", "8"));
	for (unsigned p = 0; p < ARC_PLAYERS; p++) {
		uint32_t* const buttons = &arcInput.player[p].buttons;
		*buttons &= ~turbo;
		uint32_t const now = *buttons & 15, fresh = now & ~(uint32_t) beside.before[p];
		uint32_t const sides = ARC_LEFT | ARC_RIGHT, heights = ARC_UP | ARC_DOWN;
		beside.before[p] = (uint8_t) now;
		if (!(now & sides) || !(now & heights)) {
			beside.across[p] = (now & sides) != 0;
		} else {
			beside.across[p] = fresh & sides && !(fresh & heights) ? 1 : fresh & heights && !(fresh & sides) ? 0 : beside.across[p];
			*buttons &= four ? ~(beside.across[p] ? heights : sides) : ~0u;
		}
	}
}

static void readInput(void) {
	memset(&arcInput, 0, sizeof(arcInput));
	const unsigned* const buttons = layout();
	for (unsigned p = 0; p < ARC_PLAYERS; p++) {
		static const unsigned common[] = { RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN, RETRO_DEVICE_ID_JOYPAD_LEFT,
			RETRO_DEVICE_ID_JOYPAD_RIGHT, RETRO_DEVICE_ID_JOYPAD_START, RETRO_DEVICE_ID_JOYPAD_SELECT };
		unsigned const stick = stickIsPad(p) ? stickDpadHeld(input_state_cb, p) : 0;
		for (unsigned i = 0; i < 6; i++) {
			arcInput.player[p].buttons |= input_state_cb(p, RETRO_DEVICE_JOYPAD, 0, common[i]) || stick >> common[i] & 1 ? 1u << i : 0;
		}
		for (unsigned b = 0; b < ARC_BUTTONS; b++) {
			if (buttons[b] < 16 && input_state_cb(p, RETRO_DEVICE_JOYPAD, 0, buttons[b])) {
				arcInput.player[p].buttons |= (uint32_t) ARC_BUTTON1 << b;
			}
		}
		if (guns && arcHasField(ARC_FIELD_GUN, (int) p)) {
			readGun(p);
			turnAim(&arcInput.player[p]);
		}
		if (arcHasDial()) {
			int const stick = input_state_cb(p, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X);
			int turn = stick > -4096 && stick < 4096 ? 0 : stick * 24 / 32768;
			turn += input_state_cb(p, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_X);
			arcInput.player[p].turn = (int16_t) turn;
		}
		for (unsigned i = 0; levers && i < 2; i++) {
			struct ArcPlayer* const to = &arcInput.player[p];
			to->mouse[i] = input_state_cb(p, RETRO_DEVICE_MOUSE, 0, i ? RETRO_DEVICE_ID_MOUSE_Y : RETRO_DEVICE_ID_MOUSE_X);
			to->stick[0][i] = input_state_cb(p, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, i);
			to->stick[1][i] = input_state_cb(p, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, i);
			unsigned const trigger = i ? RETRO_DEVICE_ID_JOYPAD_R2 : RETRO_DEVICE_ID_JOYPAD_L2;
			to->trigger[i] = input_state_cb(p, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_BUTTON, trigger);
			if (!to->trigger[i] && input_state_cb(p, RETRO_DEVICE_JOYPAD, 0, trigger)) {
				to->pressed |= (uint8_t) (1u << i);  // (a trigger that is only a button)
			}
		}
	}
	for (unsigned k = 0; panel && k < ARC_KEYS; k++) {
		arcInput.keys |= input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, panelKeys[k].key) ? 1u << k : 0;
	}
	arcInput.keys |= panel ? padPanel() : 0;
	for (int i = 0; i < ARC_SERVICES; i++) {
		arcInput.service |= services[i] < 16 && input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, services[i]) ? 1u << i : 0;
	}
	arcInput.test = input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R3);
}

// The picker's frame; the game starts once a version is chosen.
static void runPicker(void) {
	static const int16_t silence[2 * PICKER_SOUND];
	uint32_t held = 0;
	static const unsigned ids[] = { RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN, RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT,
		RETRO_DEVICE_ID_JOYPAD_START, RETRO_DEVICE_ID_JOYPAD_A, RETRO_DEVICE_ID_JOYPAD_B };
	unsigned const stick = optionIs(environ_cb, "arq_cade_left_stick_dpad", "disabled") ? 0 : stickDpadHeld(input_state_cb, 0);
	for (unsigned i = 0; i < 7; i++) {
		held |= input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, ids[i]) || stick >> ids[i] & 1 ? i < 4 ? 1u << i : PICKER_CHOOSE : 0;
	}
	const struct ArcSet* const chosen = pickerFrame(held);
	if (chosen) {
		if (start(chosen->name)) {
			picking = false;
			struct retro_system_av_info info;
			retro_get_system_av_info(&info);
			environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &info);
			return;
		}
		loaded = false;
		pickerRefused(chosen);
	}
	video_cb(pickerPicture, PICKER_WIDTH, PICKER_HEIGHT, PICKER_WIDTH * sizeof(uint32_t));
	audio_batch_cb(silence, PICKER_SOUND);
}

void retro_run(void) {
	optionsRefresh(environ_cb);
	input_poll_cb();
	if (picking) {
		runPicker();
		if (picking) {
			return;
		}
	}
	if (!loaded) {
		return;
	}
	firstStartSay();
	readOptions();
	static bool stickWas;
	bool const stick = !optionIs(environ_cb, "arq_cade_left_stick_dpad", "disabled");
	if (layoutIs != (unsigned) readLayout() || stick != stickWas) {
		layoutIs = readLayout();
		stickWas = stick;
		placeServices();
		setDescriptors();
	}
	readInput();
	changeInput();
	bool code = false;
	for (unsigned i = 0; i < cheatCount; i++) {
		uint8_t now;
		if (arcByteRead(cheats[i].address, &now) && now != cheats[i].value && arcByteWrite(cheats[i].address, cheats[i].value) && cheats[i].changes < CHEAT_CHANGES) {
			cheats[i].changes++, code = true;          // (a program's byte changes once; one that the game writes again and again is none)
		}
	}
	if (code) {
		arcCodeChanged();
	}
	// A frame that the frontend won't show (run-ahead's, or netplay catching up) isn't drawn
	int shows = RETRO_AV_ENABLE_VIDEO;
	bool dupe = false;
	arcPictureSkipped = environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &shows) && !(shows & RETRO_AV_ENABLE_VIDEO) &&
		environ_cb(RETRO_ENVIRONMENT_GET_CAN_DUPE, &dupe) && dupe;
	arcRunFrame();
	scoresFrame();
	if (arcOutput.aspect != shape) {                   // (a cabinet's lamps under the picture)
		struct retro_system_av_info info;
		retro_get_system_av_info(&info);
		environ_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &info.geometry);
	}
	if (guns && !arcPictureSkipped && !optionIs(environ_cb, "arq_cade_crosshair", "disabled")) {
		drawCrosshairs();
	}
	if (panel && beside.keySeen && !arcPictureSkipped) {
		drawPanel();
	}
	video_cb(arcPictureSkipped ? NULL : arcPicture, (unsigned) arcOutput.width, (unsigned) arcOutput.height, (size_t) arcOutput.width * sizeof(uint32_t));
	if (arcSoundCount) {
		audio_batch_cb(arcSound, arcSoundCount);
	}
}

// Before a version is chosen there is no state; frontends that ask for the size once ask again when the
// core says it can change.
size_t retro_serialize_size(void) {
	size_t const own = arcStateSize();
	return own ? own + sizeof(beside) : 0;
}

bool retro_serialize(void* data, size_t size) {
	size_t const own = arcStateSize();
	if (!loaded || size < own + sizeof(beside)) {
		return false;
	}
	arcStateSave(data);
	beside.scores = scoresBack;
	memcpy((uint8_t*) data + own, &beside, sizeof(beside));
	return true;
}

bool retro_unserialize(const void* data, size_t size) {
	size_t const own = arcStateSize();
	if (!loaded || size < own + sizeof(beside) || !arcStateLoad(data, own)) {
		return false;
	}
	memcpy(&beside, (const uint8_t*) data + own, sizeof(beside));
	scoresBack = beside.scores;
	return true;
}

void* retro_get_memory_data(unsigned id) {
	size_t size;
	uint32_t address;
	return !loaded ? NULL : id == RETRO_MEMORY_SAVE_RAM ? arcSaveData() : id == RETRO_MEMORY_SYSTEM_RAM ? arcWorkRam(&size, &address) : NULL;
}

size_t retro_get_memory_size(unsigned id) {
	size_t size = 0;
	uint32_t address;
	arcWorkRam(&size, &address);
	return !loaded ? 0 : id == RETRO_MEMORY_SAVE_RAM ? arcSaveSize() : id == RETRO_MEMORY_SYSTEM_RAM ? size : 0;
}

void retro_cheat_reset(void) {
	cheatCount = 0;
}

// ADDRESS:VALUE in hexadecimal, as many as there are with + or spaces between them. The value is one, two or four bytes, the first at the address
void retro_cheat_set(unsigned index, bool enabled, const char* code) {
	(void) index;
	while (enabled && code && *code) {
		char* end;
		unsigned long const address = strtoul(code, &end, 16);
		if (end == code || !strchr(":- ", *end) || !*end) {
			break;
		}
		const char* const from = end + 1;
		unsigned long const value = strtoul(from, &end, 16);
		size_t const digits = (size_t) (end - from);
		if (!digits || digits > 8) {
			break;
		}
		unsigned const bytes = digits > 4 ? 4 : digits > 2 ? 2 : 1;
		for (unsigned b = 0; b < bytes && cheatCount < CHEATS; b++) {
			cheats[cheatCount].changes = 0;
			cheats[cheatCount].address = (uint32_t) address + b;
			cheats[cheatCount++].value = (uint8_t) (value >> 8 * (bytes - 1 - b));
		}
		code = end + strspn(end, "+ \t\r\n");
	}
}

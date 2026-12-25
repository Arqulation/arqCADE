/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The core as a frontend sees it, where arqNEO is built in (the submodule arqneo): a Neo Geo's cartridge goes to arqNEO's own frontend, with its options,
// controls, saves and high scores, and everything else to arqCADE's. CMakeLists.txt gives each one's functions a name of its own: neo_retro_run, cade_retro_run.

#include "libretro.h"

#include "../arqneo/src/neo.h"
#include "../src/sets.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

// The type, the name, what it is given, and what it is given on
#define FUNCTIONS(F) \
	F(size_t, serialize_size, (void), ()) \
	F(bool, serialize, (void* data, size_t size), (data, size)) \
	F(bool, unserialize, (const void* data, size_t size), (data, size)) \
	F(unsigned, get_region, (void), ()) \
	F(void*, get_memory_data, (unsigned id), (id)) \
	F(size_t, get_memory_size, (unsigned id), (id)) \
	F(void, get_system_av_info, (struct retro_system_av_info* info), (info)) \
	F(void, reset, (void), ()) \
	F(void, run, (void), ()) \
	F(void, cheat_reset, (void), ()) \
	F(void, cheat_set, (unsigned index, bool enabled, const char* code), (index, enabled, code))
// Those that both are to know of from the start
#define SETTERS(F) \
	F(set_video_refresh, retro_video_refresh_t) \
	F(set_audio_sample, retro_audio_sample_t) \
	F(set_audio_sample_batch, retro_audio_sample_batch_t) \
	F(set_input_poll, retro_input_poll_t) \
	F(set_input_state, retro_input_state_t)

#define OTHERS(p) \
	void p##_retro_set_environment(retro_environment_t cb); \
	void p##_retro_init(void); \
	void p##_retro_deinit(void); \
	bool p##_retro_load_game(const struct retro_game_info* game); \
	void p##_retro_unload_game(void); \
	void p##_retro_set_controller_port_device(unsigned port, unsigned device);
#define DECLARE(type, name, given, on) type cade_retro_##name given; type neo_retro_##name given;
#define DECLARE_SETTER(name, type) void cade_retro_##name(type cb); void neo_retro_##name(type cb);
OTHERS(cade)
OTHERS(neo)
void cade_retro_get_system_info(struct retro_system_info* info);
FUNCTIONS(DECLARE)
SETTERS(DECLARE_SETTER)

static bool isNeo;  // the game that is loaded is a Neo Geo's
static retro_environment_t environment;

#define PASS(type, name, given, on) \
	type retro_##name given { \
		return isNeo ? neo_retro_##name on : cade_retro_##name on; \
	}
#define PASS_SETTER(name, type) \
	void retro_##name(type cb) { \
		cade_retro_##name(cb); \
		neo_retro_##name(cb); \
	}
FUNCTIONS(PASS)
SETTERS(PASS_SETTER)

// A .neo file, a list of a multi-slot board's cartridges, or a zip by the name of one of arqNEO's sets. (Neo Geo CD discs are left to arqNEO itself.)
static bool isNeoGame(const char* path) {
	const char* const dot = strrchr(path, '.');
	if (!dot || strchr(dot, '/')) {
		return false;
	}
	if (!strcasecmp(dot, ".neo") || neoIsSlotList(path)) {
		return true;
	}
	if (strcasecmp(dot, ".zip") || !neoSetByName(path)) {
		return false;
	}
	const char* const slash = strrchr(path, '/');
	char name[64];
	snprintf(name, sizeof(name), "%.*s", (int) (dot - (slash ? slash + 1 : path)), slash ? slash + 1 : path);
	return !arcSetNamed(name);
}

void retro_set_environment(retro_environment_t cb) {
	environment = cb;
	cade_retro_set_environment(cb);
}

void retro_init(void) {
	cade_retro_init();
	neo_retro_init();
}

void retro_deinit(void) {
	neo_retro_deinit();
	cade_retro_deinit();
}

unsigned retro_api_version(void) {
	return RETRO_API_VERSION;
}

void retro_get_system_info(struct retro_system_info* info) {
	cade_retro_get_system_info(info);
	info->valid_extensions = "zip|7z|chd|neo|mvs";
}

void retro_set_controller_port_device(unsigned port, unsigned device) {
	cade_retro_set_controller_port_device(port, device);
	neo_retro_set_controller_port_device(port, device);
}

bool retro_load_game(const struct retro_game_info* game) {
	isNeo = game && game->path && isNeoGame(game->path);
	if (!isNeo) {
		return cade_retro_load_game(game);
	}
	neo_retro_set_environment(environment);  // its options stand in place of arqCADE's
	if (neo_retro_load_game(game)) {
		return true;
	}
	isNeo = false;
	cade_retro_set_environment(environment);
	return false;
}

bool retro_load_game_special(unsigned type, const struct retro_game_info* info, size_t num) {
	(void) type;
	(void) info;
	(void) num;
	return false;
}

void retro_unload_game(void) {
	if (!isNeo) {
		cade_retro_unload_game();
		return;
	}
	neo_retro_unload_game();
	isNeo = false;
	cade_retro_set_environment(environment);
}

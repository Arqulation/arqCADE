/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The libretro core as a frontend uses it: coretest core.so folder [picture.ppm [mahjong.zip|gun.zip]]. A merged set of our own asks for its
// version, the one chosen starts, the DIP switches are offered as options and reach the board, and states and the picture's
// shape are as they should be. The picker's screen goes to picture.ppm.

#include "libretro.h"
#include "madeset.h"

#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int checks, failures;
#define CHECK(what) check((what), #what, __LINE__)
static bool check(bool right, const char* what, int line) {
	checks++;
	if (!right) {
		failures++;
		printf("line %d: %s\n", line, what);
	}
	return right;
}

static const char* folder;
static unsigned held;
static const uint32_t* picture;
static unsigned width, height;
static size_t pitch, heard;
static struct retro_system_av_info changed;
static int changes, rotation = -1;
static char logged[8192], set_[2][128];
static struct retro_core_options_v2* options;
static bool renewed;  // an option has another value now
static char shown[4096];
static char said[256];  // the last message on the screen
static int sayings;

static void record(enum retro_log_level level, const char* format, ...) {
	(void) level;
	va_list args;
	va_start(args, format);
	size_t const n = strlen(logged);
	vsnprintf(logged + n, sizeof(logged) - n, format, args);
	va_end(args);
}

static bool environment(unsigned command, void* data) {
	switch (command) {
	case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
		((struct retro_log_callback*) data)->log = record;
		return true;
	case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
		return *(enum retro_pixel_format*) data == RETRO_PIXEL_FORMAT_XRGB8888;
	case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
	case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
		*(const char**) data = folder;
		return true;
	case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
		*(unsigned*) data = 2;
		return true;
	case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
		options = data;
		return true;
	case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY:
		return true;
	case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
		*(bool*) data = renewed;
		renewed = false;
		return true;
	case RETRO_ENVIRONMENT_GET_VARIABLE: {
		struct retro_variable* const v = data;
		v->value = NULL;
		if (*set_[0] && !strcmp(v->key, set_[0])) {
			v->value = set_[1];
			return true;
		}
		for (struct retro_core_option_v2_definition* d = options ? options->definitions : NULL; d && d->key; d++) {
			if (!strcmp(d->key, v->key)) {
				v->value = d->default_value ? d->default_value : d->values[0].value;
			}
		}
		return v->value;
	}
	case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
		changed = *(struct retro_system_av_info*) data;
		changes++;
		return true;
	case RETRO_ENVIRONMENT_SET_ROTATION:
		rotation = *(int*) data;
		return true;
	case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
		*shown = 0;
		for (struct retro_input_descriptor* d = data; d->description; d++) {
			snprintf(shown + strlen(shown), sizeof(shown) - strlen(shown), "%u:%s;", d->port, d->description);
		}
		return true;
	case RETRO_ENVIRONMENT_SET_MESSAGE:
		snprintf(said, sizeof(said), "%s", ((const struct retro_message*) data)->msg);
		sayings++;
		return true;
	case RETRO_ENVIRONMENT_SET_MESSAGE_EXT:
		return true;
	default:
		return false;
	}
}

static void video(const void* data, unsigned w, unsigned h, size_t p) {
	picture = data, width = w, height = h, pitch = p;
}
static size_t audio(const int16_t* data, size_t frames) {
	(void) data;
	heard += frames;
	return frames;
}
static void poll(void) {
}
static int stick[2];  // the first player's left one
static int mouse[2][2], arrow[2];  // how far each player's moves this frame, and where the first one's points
static int16_t state(unsigned port, unsigned device, unsigned index, unsigned id) {
	if (device == RETRO_DEVICE_ANALOG) {
		return !port && index == RETRO_DEVICE_INDEX_ANALOG_LEFT && id < 2 ? (int16_t) stick[id] : 0;
	}
	if (device == RETRO_DEVICE_MOUSE) {
		return port < 2 && id < 2 ? (int16_t) mouse[port][id] : 0;
	}
	if (device == RETRO_DEVICE_POINTER) {
		return !port && id < 2 ? (int16_t) arrow[id] : 0;
	}
	return !port && device == RETRO_DEVICE_JOYPAD && id < 16 ? held >> id & 1 : 0;
}

// Where a crosshair of this color is
static bool cross(uint32_t color, int* x, int* y) {
	size_t const line = pitch / 4;
	for (*y = 2; *y < (int) height - 2; ++*y) {
		for (*x = 2; *x < (int) width - 2; ++*x) {
			const uint32_t* const at = picture + (size_t) *y * line + *x;
			if (at[0] == color && at[-2] == color && at[2] == color && at[-2 * (int) line] == color && at[2 * line] == color) {
				return true;
			}
		}
	}
	return false;
}

// The same state? And if not, where the first difference is
static bool same(const uint8_t* a, const uint8_t* b, size_t size, bool tell) {
	size_t at = 0, apart = 0;
	for (size_t i = size; i-- > 0;) {
		at = a[i] != b[i] ? i : at, apart += a[i] != b[i];
	}
	if (apart && tell) {
		printf("%zu of %zu bytes differ, the first at %zu: %02X and %02X\n", apart, size, at, a[at], b[at]);
	}
	return !apart;
}

static void write(const char* path) {
	FILE* const f = fopen(path, "wb");
	fprintf(f, "P6\n%u %u\n255\n", width, height);
	for (unsigned y = 0; y < height; y++) {
		for (unsigned x = 0; x < width; x++) {
			uint32_t const c = picture[y * (pitch / 4) + x];
			fputc((int) (c >> 16 & 255), f), fputc((int) (c >> 8 & 255), f), fputc((int) (c & 255), f);
		}
	}
	fclose(f);
}

int main(int argc, char** argv) {
	void* const core = argc > 2 ? dlopen(argv[1], RTLD_NOW) : NULL;
	if (!core) {
		printf("coretest core.so folder [picture.ppm]\n%s\n", argc > 2 ? dlerror() : "");
		return 1;
	}
	folder = argv[2];
	mkdir(folder, 0777);
#define GET(name) __typeof__(&name) const p_##name = (__typeof__(&name)) dlsym(core, #name)
	GET(retro_set_environment); GET(retro_set_video_refresh); GET(retro_set_audio_sample_batch); GET(retro_set_input_poll);
	GET(retro_set_input_state); GET(retro_init); GET(retro_deinit); GET(retro_load_game); GET(retro_unload_game); GET(retro_run);
	GET(retro_get_system_av_info); GET(retro_serialize_size); GET(retro_serialize); GET(retro_unserialize); GET(retro_get_system_info);
	GET(retro_cheat_reset); GET(retro_cheat_set); GET(retro_get_memory_data); GET(retro_get_memory_size);

	// The merged set: every version of one game, each in a folder
	const struct ArcSet* const parent = arcSetNamed("ffight");
	struct MadeFiles shared = { 0 };
	char path[1024];
	snprintf(path, sizeof(path), "%s/ffight.zip", folder);
	struct MadeZip z;
	if (!CHECK(madeZipOpen(&z, path))) {
		return 1;
	}
	madeSet(&shared, parent, NULL);
	madeZipAdd(&z, &shared, "", NULL);
	int versions = 1;
	for (int i = 0; i < arcSetCount; i++) {
		if (arcSets[i].parent == parent - arcSets) {
			struct MadeFiles own = { 0 };
			madeSet(&own, &arcSets[i], NULL);
			madeZipAdd(&z, &own, arcSets[i].name, &shared);
			madeFree(&own);
			versions++;
		}
	}
	madeZipClose(&z);
	madeFree(&shared);

	p_retro_set_environment(environment);
	p_retro_set_video_refresh(video);
	p_retro_set_audio_sample_batch(audio);
	p_retro_set_input_poll(poll);
	p_retro_set_input_state(state);
	p_retro_init();
	struct retro_game_info game = { path, NULL, 0, NULL };
	struct retro_system_av_info info;

	CHECK(p_retro_load_game(&game));
	p_retro_get_system_av_info(&info);
	held = 1 << RETRO_DEVICE_ID_JOYPAD_START;  // held since before: chooses nothing
	p_retro_run();
	CHECK(width == info.geometry.base_width && height == info.geometry.base_height && !changes && heard);
	CHECK(!p_retro_serialize_size());
	held = 0;
	p_retro_run();
	for (int i = 0; i < 2; i++) {
		held = 1 << RETRO_DEVICE_ID_JOYPAD_DOWN;
		p_retro_run();
		held = 0;
		p_retro_run();
	}
	if (argc > 3) {
		write(argv[3]);
	}
	held = 1 << RETRO_DEVICE_ID_JOYPAD_START;
	p_retro_run();
	CHECK(changes == 1 && changed.geometry.base_width == 384 && changed.timing.fps > 59.6 && changed.timing.fps < 59.7);
	CHECK(strstr(logged, "ffight") && !strstr(logged, "(ffight)"));
	held = 0;
	heard = 0;
	p_retro_run();
	CHECK(width == 384 && height == 224 && heard > 900);
	int switches = 0;
	for (const struct retro_core_option_v2_definition* d = options->definitions; d->key; d++) {
		switches += !strncmp(d->key, "arq_cade_dip_ffight", 19);
	}
	CHECK(switches > 8);
	CHECK(strstr(shown, "0:Coin;") && strstr(shown, "1:Start;"));
	size_t const size = p_retro_serialize_size();
	uint8_t *const a = calloc(2, size), *const b = a + size;
	CHECK(size && p_retro_serialize(a, size));
	p_retro_run();
	p_retro_run();
	CHECK(p_retro_unserialize(a, size) && p_retro_serialize(b, size) && !memcmp(a, b, size));
	free(a);
	p_retro_unload_game();
	CHECK(!p_retro_serialize_size());

	// A version named in the path: no question
	char named[1100];
	snprintf(named, sizeof(named), "%s#ffightj", path);
	game.path = named;
	*logged = 0, changes = 0;
	CHECK(p_retro_load_game(&game) && strstr(logged, "(ffightj)"));
	p_retro_run();
	CHECK(width == 384 && !changes);
	p_retro_unload_game();

	// The picker switched off: the version that the file is named after
	game.path = path;
	strcpy(set_[0], "arq_cade_version_picker"), strcpy(set_[1], "disabled");
	*logged = 0;
	CHECK(p_retro_load_game(&game) && strstr(logged, "(ffight)"));
	p_retro_unload_game();

	// Cheats: bytes as the main processor has them, held in every frame, and gone once they are taken away. And run-ahead with a turbo button:
	// going back to a state does the same frames again, also where the button's turn is in the middle
	strcpy(set_[0], "arq_cade_turbo"), strcpy(set_[1], "1");
	snprintf(named, sizeof(named), "%s#ffight", path);
	game.path = named;
	CHECK(p_retro_load_game(&game) && !(arcSetNamed("ffight")->flags & ARC_SET_FOUR_WAYS) && arcSetNamed("pacman")->flags & ARC_SET_FOUR_WAYS);
	uint8_t* const work = p_retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM);
	if (CHECK(work && p_retro_get_memory_size(RETRO_MEMORY_SYSTEM_RAM) == 0x10000)) {
		p_retro_cheat_reset();
		p_retro_cheat_set(0, true, "FF8000:1234+FF8003:56");
		p_retro_cheat_set(1, false, "FF8004:77");
		p_retro_cheat_set(2, true, "nothing");
		memset(work + 0x8000, 0, 8);
		p_retro_run();
		uint16_t words[4];
		memcpy(words, work + 0x8000, 8);
		CHECK(words[0] == 0x1234 && words[1] == 0x0056 && !words[2]);
		p_retro_cheat_reset();
		memset(work + 0x8000, 0, 8);
		p_retro_run();
		memcpy(words, work + 0x8000, 8);
		CHECK(!words[0] && !words[1]);
	}
	held = 1 << RETRO_DEVICE_ID_JOYPAD_B | 1 << RETRO_DEVICE_ID_JOYPAD_Y;
	size_t const whole = p_retro_serialize_size();
	uint8_t *const from = calloc(3, whole), *const once = from + whole, *const again = once + whole;
	bool alike = whole != 0;
	for (int i = 0; alike && i < 12; i++) {
		alike = p_retro_serialize(from, whole);
		p_retro_run();
		p_retro_run();
		alike = alike && p_retro_serialize(once, whole) && p_retro_unserialize(from, whole);
		p_retro_run();
		p_retro_run();
		alike = alike && p_retro_serialize(again, whole) && !memcmp(once, again, whole) && p_retro_unserialize(from, whole);
		p_retro_run();
	}
	CHECK(alike);
	free(from);
	held = 0;
	p_retro_unload_game();

	// Left Stick as D-Pad: what the core remembers of the directions, and all else, is the same as from the D-pad; with the option off the stick does nothing
	strcpy(set_[0], "arq_cade_left_stick_dpad"), strcpy(set_[1], "enabled");
	CHECK(p_retro_load_game(&game) && strstr(shown, "0:Left / Right;") && strstr(shown, "1:Up / Down;"));
	size_t const each = p_retro_serialize_size();
	uint8_t *const start = calloc(4, each), *const none = start + each, *const pad = none + each, *const pushed = pad + each;
	p_retro_run();
	CHECK(p_retro_serialize(start, each));
	p_retro_run();
	CHECK(p_retro_serialize(none, each));
	static const struct {
		int x, y;
		unsigned pressed;
	} pushes[] = {
		{ -32768, 0, 1 << RETRO_DEVICE_ID_JOYPAD_LEFT }, { 32767, 0, 1 << RETRO_DEVICE_ID_JOYPAD_RIGHT }, { 0, -32768, 1 << RETRO_DEVICE_ID_JOYPAD_UP },
		{ 0, 32767, 1 << RETRO_DEVICE_ID_JOYPAD_DOWN }, { 23000, -23000, 1 << RETRO_DEVICE_ID_JOYPAD_RIGHT | 1 << RETRO_DEVICE_ID_JOYPAD_UP }, { 4000, -4000, 0 },
	};
	for (size_t i = 0; i < sizeof(pushes) / sizeof(pushes[0]); i++) {
		CHECK(p_retro_unserialize(start, each));
		held = pushes[i].pressed;
		p_retro_run();
		held = 0;
		CHECK(p_retro_serialize(pad, each) && same(pad, none, each, !pushes[i].pressed) == !pushes[i].pressed && p_retro_unserialize(start, each));
		stick[0] = pushes[i].x, stick[1] = pushes[i].y;
		p_retro_run();
		stick[0] = stick[1] = 0;
		CHECK(p_retro_serialize(pushed, each) && same(pushed, pad, each, true));
	}
	stick[0] = -32768, stick[1] = 0;
	strcpy(set_[1], "disabled"), renewed = true;
	CHECK(p_retro_unserialize(start, each));
	p_retro_run();
	CHECK(p_retro_serialize(pushed, each) && same(pushed, none, each, true) && !strstr(shown, "0:Left / Right;"));
	strcpy(set_[1], "enabled"), renewed = true;
	p_retro_run();
	CHECK(strstr(shown, "0:Left / Right;"));
	stick[0] = 0;
	free(start);
	p_retro_unload_game();

	// And where a game has its own use for the stick, it keeps that
	static const struct {
		const char *name, *has;
		bool free;
	} others[] = { { "pacman", "0:Coin;", true }, { "arkanoid", "0:Dial (or the mouse);", false }, { "robotron", "0:Left Stick Across;", false },
		{ "outrun", "0:Left Stick Across;", false }, { "lethalen", "0:Aim Across;", false } };
	for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
		const struct ArcSet* const one = arcSetNamed(others[i].name);
		struct MadeFiles files = { 0 };
		snprintf(named, sizeof(named), "%s/%s.zip", folder, others[i].name);
		struct MadeZip zip;
		if (!CHECK(one && madeZipOpen(&zip, named))) {
			continue;
		}
		madeSet(&files, one, NULL);
		madeZipAdd(&zip, &files, "", NULL);
		madeZipClose(&zip);
		madeFree(&files);
		game.path = named;
		if (!CHECK(p_retro_load_game(&game))) {
			printf("%s: %s\n", others[i].name, logged);
			continue;
		}
		p_retro_run();
		if (!CHECK(strstr(shown, others[i].has) && !strstr(shown, "0:Left / Right;") == !others[i].free)) {
			printf("%s: %s\n", others[i].name, shown);
		}
		p_retro_unload_game();
	}
	strcpy(set_[0], "arq_cade_version_picker"), strcpy(set_[1], "disabled");

	// A machine whose empty battery memory needs a hand says so once, also in another version; not when the frontend brings its memory back, nor elsewhere
	static const struct {
		const char *name, *says;
	} firsts[] = { { "zookeep", "Restart it" }, { "joust2r1", "restart it" }, { "funcube", "L3" }, { "qtono1", "Start" }, { "robotron", NULL } };
	for (size_t i = 0; i < sizeof(firsts) / sizeof(firsts[0]); i++) {
		const struct ArcSet* const one = arcSetNamed(firsts[i].name);
		struct MadeFiles files = { 0 };
		snprintf(named, sizeof(named), "%s/%s.zip", folder, firsts[i].name);
		struct MadeZip zip;
		if (!CHECK(one && madeZipOpen(&zip, named))) {
			continue;
		}
		madeSet(&files, one, NULL);
		madeZipAdd(&zip, &files, "", NULL);
		madeZipClose(&zip);
		madeFree(&files);
		game.path = named;
		for (int again = 0; again < 2; again++) {
			*logged = *said = 0, sayings = 0;
			if (!CHECK(p_retro_load_game(&game))) {
				printf("%s: %s\n", firsts[i].name, logged);
				break;
			}
			uint8_t* const kept = p_retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
			CHECK(kept && p_retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) && !sayings);
			if (again && kept) {
				kept[0] ^= 1;
			}
			p_retro_run();
			p_retro_run();
			if (!CHECK(firsts[i].says && !again ? sayings == 1 && strstr(said, firsts[i].says) : !sayings)) {
				printf("%s, %s: %d messages, %s\n", firsts[i].name, again ? "again" : "first", sayings, said);
			}
			p_retro_unload_game();
		}
	}

	// A file that is nothing of ours
	snprintf(named, sizeof(named), "%s/none.zip", folder);
	game.path = named;
	CHECK(!p_retro_load_game(&game));

	// A Neo Geo's cartridge goes to arqNEO, which misses it here; and arqCADE is as before then, with its own options
	struct retro_system_info about;
	p_retro_get_system_info(&about);
	if (strstr(about.valid_extensions, "neo")) {
		snprintf(named, sizeof(named), "%s/none.neo", folder);
		*logged = 0;
		CHECK(!p_retro_load_game(&game) && strstr(logged, "arqNEO"));
		CHECK(!strncmp(options->definitions->key, "arq_cade_", 9) && !p_retro_serialize_size());
		game.path = path;
		*logged = 0;
		CHECK(p_retro_load_game(&game) && strstr(logged, "(ffight)"));
		p_retro_run();
		CHECK(width == 384);
		p_retro_unload_game();
	}
	// A real game with a mahjong panel, played on a pad: the cursor moves, the key under it gets to the board, and going back to a state brings all back
	if (argc > 4) {
		game.path = argv[4];
		CHECK(p_retro_load_game(&game));
	}
	if (argc > 4 && strstr(shown, "0:Aim Across;")) {
		// Mice: the first player's points, the second one's moves the aim
		for (int i = 0; i < 300; i++) {
			p_retro_run();
		}
		int x, y, a, b;
		mouse[0][0] = mouse[1][0] = mouse[1][1] = 1, arrow[0] = 16384, arrow[1] = -8192;
		p_retro_run();
		CHECK(cross(0xFF2020, &x, &y) && abs(x - (int) width * 3 / 4) < 3 && abs(y - (int) height * 3 / 8) < 3);
		CHECK(cross(0x2060FF, &x, &y));
		mouse[0][0] = 0, mouse[1][0] = 40, mouse[1][1] = -20;
		p_retro_run();
		CHECK(cross(0x2060FF, &a, &b) && abs(a - x - 40) < 2 && abs(b - y + 20) < 2);
		mouse[1][0] = mouse[1][1] = 0;
		p_retro_run();
		CHECK(cross(0x2060FF, &x, &y) && x == a && y == b && cross(0xFF2020, &a, &b) && abs(a - (int) width * 3 / 4) < 3);
		write(argv[3]);
		p_retro_unload_game();
	} else if (argc > 4) {
		CHECK(strstr(shown, "0:Key to the Right;") != NULL);
		static const unsigned way[] = { RETRO_DEVICE_ID_JOYPAD_SELECT, RETRO_DEVICE_ID_JOYPAD_START, RETRO_DEVICE_ID_JOYPAD_RIGHT, RETRO_DEVICE_ID_JOYPAD_RIGHT };
		for (int i = 0; i < 1200; i++) {
			held = i >= 1000 && i % 50 < 5 ? 1u << way[(i - 1000) / 50] : 0;
			p_retro_run();
		}
		held = 0;
		size_t const panel = p_retro_serialize_size(), board = panel - 16;  // (without what the core itself remembers)
		uint8_t *const before = calloc(3, panel), *const pressed = before + panel, *const idle = pressed + panel;
		CHECK(p_retro_serialize(before, panel) && before[board + 13] == 2);
		held = 1 << RETRO_DEVICE_ID_JOYPAD_B;
		for (int i = 0; i < 6; i++) {
			p_retro_run();
		}
		write(argv[3]);
		CHECK(p_retro_serialize(pressed, panel) && p_retro_unserialize(before, panel));
		held = 0;
		for (int i = 0; i < 6; i++) {
			p_retro_run();
		}
		CHECK(p_retro_serialize(idle, panel) && memcmp(idle, pressed, board));
		CHECK(p_retro_unserialize(before, panel));
		held = 1 << RETRO_DEVICE_ID_JOYPAD_B;
		for (int i = 0; i < 6; i++) {
			p_retro_run();
		}
		CHECK(p_retro_serialize(idle, panel) && !memcmp(idle, pressed, panel));
		free(before);
		p_retro_unload_game();
	}
	p_retro_deinit();
	printf("%d versions; %d checks, %d failed\n", versions, checks, failures);
	return failures != 0;
}

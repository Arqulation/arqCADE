/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segag80r_a.cpp, sega/segag80r.cpp, sega/segag80.cpp and sega/segag80v.cpp (BSD-3-Clause), and the circuits in its
 * sega/nl_astrob.cpp, sega/nl_elim.cpp and sega/nl_spacfury.cpp. */

// Most of what is heard was made by circuits, and is played from recordings of them. Besides: a melody out of a ROM; a TMS3617 and a uPD7751
// that plays samples (monsterb); a Z80 with two SN76496s (sindbadm); an AY-3-8912 (zektor); and boards that others have too.

#include "g80sound.h"
#include "../cpu8048.h"
#include "../ppi.h"
#include "../psg.h"
#include "../samples.h"
#include "../sn.h"
#include "../tms36xx.h"
#include "speech.h"
#include "usb.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
	MIX_HERTZ = USB_MIX_HERTZ, NOISES_MIX = 62500,
	STEP_HERTZ = 100000, STEPS_MIX = STEP_HERTZ / MIX_HERTZ, STEPS_NOTE = 2542,  // the melody: its counter's clock (a guess of MAME's), and a 555's 39.3 Hz
	CPU_HERTZ = 6000000 / 15, CYCLES_MIX = CPU_HERTZ / MIX_HERTZ, SAMPLES_ROM = 0x1000,
	MUSIC_CLOCK = 247, MUSIC_DECAY = 500,
	SOUND_HERTZ = 4000000, CALLS = 240, SOUND_RAM = 0x800,
	RATES = 10, INVADERS = 4, STATUS_WAIT = 200,
	NOTES_HERTZ = 15468480 / 8, NOTES_STEPS = 4,
	BANG_RATE = 22050, BANG_COUNT = BANG_RATE * 5 / 2,
};

static struct {
	struct ArcSamples samples;
	struct ArcClock mixClock, stepClock, cpuClock, musicClock, soundClock, noiseClock[2], notesClock;
	int64_t sampled;                       // the recordings' samples made in this frame
	struct ArcPpi ppi;
	uint8_t was[2];                        // what was last written to two ports of triggers
	uint8_t rate;                          // of attack, from 0: the invaders' pitch
	uint8_t line;                          // the sound's Z80 is called
	struct Melody {                        // of a 1981 game
		int64_t at;                        // how far it has run, in steps
		double mean;                       // what a capacitor behind it holds
		uint16_t place, wait;              // in its ROM; steps until the 555 moves it on, or 0
		uint8_t port, tone, count, high, sum, part, spare[6];
	} melody;
	struct Speaker {                       // the samples of a 1982 platform game
		struct Arc8048 cpu;
		int64_t at;
		int32_t sum;
		uint16_t part;
		uint8_t level, ready, command, address[4], spare[5];
	} speaker;
	struct Tms36xx music;
	struct ArcZ80 sound;
	struct Sn noise[2];
	uint8_t third, command, voices, spare[5];
	struct Psg notes;
	uint8_t ram[SOUND_RAM];
} s;
struct Cue;
static struct {
	enum G80Kind kind;
	uint64_t base;
	unsigned mix;
	const uint8_t *notes, *tones;          // of a 1981 game
	const uint8_t *chosen, *recorded;      // which of the melody chip's voices sound, and the uPD7751's samples
	uint32_t recordedSize;
	struct ArcStream *speech, *usb;
	const struct Cue* cues;                // of the boards that are nothing but such circuits
	double pitch[2][INVADERS][RATES];
} hw;
static struct ArcStream records, melody, speaker, music, noises[2], notes;
static struct Arc8048Bus speakerBus;
static struct ArcZ80Bus soundBus;

struct Cue { uint8_t port, bit, held; };

// --- Recordings ---

// What has come since `from`, for a game whose sound goes through the speech board, which can shut it out
static void passed(struct ArcStream* stream, uint32_t from) {
	if (hw.speech && !segaSpeechPasses()) {
		memset(stream->left + from, 0, (stream->count - from) * sizeof(stream->left[0]));
		memset(stream->right + from, 0, (stream->count - from) * sizeof(stream->right[0]));
	}
}

static void recordsTo(uint64_t ticks) {
	int64_t const until = arcCycles(&s.mixClock, ticks);
	uint32_t const from = records.count;
	if (until > s.sampled) {
		arcSamplesTo(&s.samples, (unsigned) (until - s.sampled), hw.mix, &records);
		s.sampled = until;
		passed(&records, from);
	}
}

// Each circuit is set off by a line that goes down; one that is held sounds until it is up again.
static const char* const sounds005[] = { "lexplode", "sexplode", "dropbomb", "shoot", "missile", "helicopt", "whistle", NULL };
static const struct Cue cues005[] = { { 0, 0, 0 }, { 0, 1, 0 }, { 0, 2, 0 }, { 0, 3, 0 }, { 0, 4, 0 }, { 0, 5, 1 }, { 0, 6, 1 }, { 0xFF, 0, 0 } };
static const char* const soundsSpaceod[] = { "ssound", "eexplode", "accel", "erocket", "bomb", "pexplode", "fire", "scoreup", "warp", "birth", "damaged", NULL };
static const struct Cue cuesSpaceod[] = {
	{ 0, 0, 1 }, { 0, 2, 0 }, { 0, 4, 0 }, { 0, 5, 0 }, { 0, 6, 0 }, { 0, 7, 0 }, { 1, 0, 0 }, { 1, 1, 0 }, { 1, 3, 0 }, { 1, 6, 0 }, { 1, 7, 0 }, { 0xFF, 0, 0 },
};
static const char* const soundsMonsterb[] = { "zap", "jumpdown", NULL };
static const struct Cue cuesMonsterb[] = { { 1, 0, 0 }, { 1, 1, 0 }, { 0xFF, 0, 0 } };
static const char* const soundsElim[] = { "elim1", "elim11", "elim10", "elim9", "elim2", "elim6", "elim6", "elim3", "elim4", "elim7", "elim7", "elim5", NULL };
static const struct Cue cuesElim[] = {
	{ 0, 1, 0 }, { 0, 2, 0 }, { 0, 3, 0 }, { 0, 4, 0 }, { 0, 5, 0 }, { 0, 6, 0 }, { 0, 7, 0 }, { 1, 4, 1 }, { 1, 5, 1 }, { 0xFF, 0, 0 },
};
static const char* const soundsSpacfury[] = { "sfury1", "sfury2", "sfury5", "sfury9", "sfury10", "sfury3", "sfury4", "sfury6", "sfury7", "sfury8", NULL };
static const struct Cue cuesSpacfury[] = {
	{ 0, 0, 1 }, { 0, 1, 1 }, { 0, 2, 1 }, { 0, 6, 1 }, { 0, 7, 1 }, { 1, 0, 0 }, { 1, 1, 0 }, { 1, 2, 0 }, { 1, 3, 0 }, { 1, 4, 0 }, { 1, 5, 0 }, { 0xFF, 0, 0 },
};

static void cuesWrite(uint64_t ticks, const struct Cue* cues, unsigned port, uint8_t data) {
	uint8_t const changed = data ^ s.was[port];
	s.was[port] = data;
	if (!changed) {
		return;
	}
	recordsTo(ticks);
	for (unsigned i = 0; cues[i].port != 0xFF; i++) {
		if (cues[i].port != port || !(changed >> cues[i].bit & 1)) {
			continue;
		}
		if (!(data >> cues[i].bit & 1)) {
			arcSampleStart(&s.samples, i, i, cues[i].held);
		} else if (cues[i].held) {
			arcSampleStop(&s.samples, i);
		}
	}
}

// --- The boards of the vector games ---

enum { THRUST = 9, BACKGROUND = 11, BANG = 10 };

// Two noises for the ships' engines, each as loud as two resistors make it; and a tone whose pitch goes by two bits, which was recorded with the first
// alone. (Its frequencies are 225, 140 and 88 Hz: an LM566 with 9.33, 10.21 or 10.98 volts at its control pin.)
static void enginesWrite(uint8_t data) {
	static const double loud[4] = { 0, 1 / 470.0, 1 / 270.0, 1 / 470.0 + 1 / 270.0 }, other[4] = { 0, 1 / 680.0, 1 / 390.0, 1 / 680.0 + 1 / 390.0 };
	static const double pitch[4] = { 0, 1, 140 / 225.0, 88 / 225.0 };
	uint8_t const on = (uint8_t) ~data;
	double const volume[2] = { loud[on & 3] * (256 / loud[3]), other[on >> 2 & 3] * (256 / loud[3]) };
	for (unsigned i = 0; i < 2; i++) {
		if (volume[i] <= 0) {
			arcSampleStop(&s.samples, THRUST + i);
		} else if (!arcSamplePlaying(&s.samples, THRUST + i)) {
			arcSampleStart(&s.samples, THRUST + i, THRUST + i, true);
		}
		s.samples.channel[THRUST + i].volume = (uint16_t) volume[i];
	}
	if (!(on >> 6)) {
		arcSampleStop(&s.samples, BACKGROUND);
		return;
	} else if (!arcSamplePlaying(&s.samples, BACKGROUND)) {
		arcSampleStart(&s.samples, BACKGROUND, BACKGROUND, true);
	}
	s.samples.channel[BACKGROUND].rate = (uint32_t) (arcSampleRate(BACKGROUND) * pitch[on >> 6]);
}

static void circuitsWrite(uint64_t ticks, unsigned port, uint8_t data) {
	bool const engines = hw.cues == cuesElim && port && data != s.was[1];
	cuesWrite(ticks, hw.cues, port, data);
	if (engines) {
		enginesWrite(data);
	}
}

// Nobody has recorded one sound of the second board: it is a sum of three square waves, those that "sfury3" is made of (they ran slower in the machine
// that was recorded than their parts say), through a filter tuned to 393 Hz, and dies away as fast.
static void bangLoad(void) {
	static const double hertz[3] = { 89.3, 59.3, 89.4 };
	double const q = 5.8, turn = 2 * 3.14159265358979 * 393 / BANG_RATE, slope = sin(turn) / (2 * q);
	int16_t* const to = malloc(BANG_COUNT * sizeof(int16_t));
	double phase[3] = { 0 }, in[2] = { 0 }, out[2] = { 0 };
	for (unsigned i = 0; to && i < BANG_COUNT; i++) {
		double const time = (double) i / BANG_RATE, level = time < 0.076 ? 1 - exp(-time / 0.0103) : exp((0.076 - time) / 0.47);
		double sum = 0;
		for (unsigned k = 0; k < 3; k++) {
			phase[k] += hertz[k] / BANG_RATE;
			phase[k] -= phase[k] >= 1;
			sum += phase[k] < 0.5 ? 1 : -1;
		}
		double const now = (slope * (sum - in[1]) + 2 * cos(turn) * out[0] - (1 - slope) * out[1]) / (1 + slope);
		in[1] = in[0], in[0] = sum, out[1] = out[0], out[0] = now;
		double const sample = now * level * 20000;
		to[i] = (int16_t) (sample > 32767 ? 32767 : sample < -32768 ? -32768 : sample);
	}
	if (to) {
		arcSamplesOwn(BANG, to, BANG_COUNT, BANG_RATE);
	}
}

static struct PsgWiring const notesWiring = { .steps = NOTES_STEPS };

static void notesTo(uint64_t ticks) {
	uint32_t const from = notes.count;
	psgTo(&s.notes, &notesWiring, arcCycles(&s.notesClock, ticks), &notes);
	passed(&notes, from);
}

// --- The invaders ---

enum { ASTEROID = 8, REFUEL, PLAYER_SHOT, ENEMY_SHOT, SHORT_NOISE, LONG_NOISE, BONUS, SONAR };
enum { MUTED = 0x20, WARPED_NOT = 0x80 };
static const char* const soundsAstrob[] = {
	"invadr1", "winvadr1", "invadr2", "winvadr2", "invadr3", "winvadr3", "invadr4", "winvadr4",
	"asteroid", "refuel", "pbullet", "ebullet", "eexplode", "pexplode", "deedle", "sonar", NULL,
};

// The invaders sound by four 555s, whose pitch goes up as the attack gets faster: a counter with ten outputs feeds one of ten resistors, an amplifier
// turns that into a voltage, and it goes to the timers' control pins. The recordings are of the first of the ten. (The lengths of time
// follow from the parts' values.)
static void pitchesLoad(void) {
	static const double attack[RATES] = { 120, 82, 62, 56, 47, 39, 33, 27, 24, 22 };                               // kilohms, as all here
	static const struct { double a, b, control; } timers[INVADERS] = { { 150, 10, 10 }, { 10, 100, 10 }, { 10, 68, 10 }, { 10, 100, 4.7 } };
	for (unsigned warped = 0; warped < 2; warped++) {
		double const held = warped ? 12 * 10 / 14.7 : (12 / 4.7) / (1 / 4.7 + 2 / 10.0);  // (the warp's line ties another 10K to ground, or nothing)
		for (unsigned i = 0; i < INVADERS; i++) {
			double first = 0;
			for (unsigned n = 0; n < RATES; n++) {
				double const out = held - 22 * (12 - 0.6 - held) / attack[n], inside = 10 / 3.0;
				double const control = (8 / inside + out / timers[i].control) / (1 / inside + 1 / timers[i].control);
				double const period = (timers[i].a + timers[i].b) * log((12 - control / 2) / (12 - control)) + timers[i].b * log(2.0);
				first = n ? first : period;
				hw.pitch[warped][i][n] = first / period;
			}
		}
	}
}

static void attackWrite(uint64_t ticks, unsigned port, uint8_t data) {
	uint8_t const changed = data ^ s.was[port], fell = changed & (uint8_t) ~data;
	recordsTo(ticks);
	s.was[port] = data;
	if (!port) {
		bool const warped = !(data & WARPED_NOT);
		for (unsigned i = 0; i < INVADERS; i++) {
			if (data >> i & 1) {
				arcSampleStop(&s.samples, i);
			} else if ((fell >> i & 1) || changed & WARPED_NOT) {
				arcSampleStart(&s.samples, i, 2 * i + warped, true);
			}
		}
		if (data & 0x10) {
			arcSampleStop(&s.samples, ASTEROID);
		} else if (fell & 0x10) {
			arcSampleStart(&s.samples, ASTEROID, ASTEROID, true);
		}
		if (data & 0x40) {
			arcSampleStop(&s.samples, REFUEL);
		} else if (!arcSamplePlaying(&s.samples, REFUEL)) {
			arcSampleStart(&s.samples, REFUEL, REFUEL, false);
		}
	} else {
		static const uint8_t once[] = { 0, PLAYER_SHOT, 1, ENEMY_SHOT, 2, SHORT_NOISE, 3, LONG_NOISE, 6, BONUS, 7, SONAR };
		for (unsigned i = 0; i < sizeof(once); i += 2) {
			if (fell >> once[i] & 1) {
				arcSampleStart(&s.samples, once[i + 1], once[i + 1], false);
			}
		}
		s.rate = (uint8_t) (!(data & 0x20) ? 0 : fell & 0x10 ? (s.rate + 1) % RATES : s.rate);
	}
	for (unsigned i = 0; i < ARC_SAMPLE_CHANNELS; i++) {
		struct ArcSampleChannel* const c = &s.samples.channel[i];
		c->volume = s.was[0] & MUTED ? 0 : 256;
		if (i < INVADERS && c->sound >= 0) {
			c->rate = (uint32_t) (arcSampleRate((unsigned) c->sound) * hw.pitch[!(s.was[0] & WARPED_NOT)][i][s.rate] + 0.5);
		}
	}
}

// --- The melody of a 1981 game ---

enum { NOTE_HELD = 0x10, NOTE_BY_ITSELF = 0x20, NOTE_NEXT = 0x40 };

static void noteRead(void) {
	struct Melody* const m = &s.melody;
	uint8_t const was = m->tone;
	m->tone = hw.notes[m->place];
	if ((was ^ m->tone) & 0x20) {
		m->wait = m->tone & 0x20 ? STEPS_NOTE : 0;
	}
}

static void noteNext(void) {
	s.melody.place = (uint16_t) ((s.melody.place & 0x780) | ((s.melody.place + 1) & 0x7F));
	noteRead();
}

static void melodyTo(int64_t until) {
	struct Melody* const m = &s.melody;
	for (; m->at < until; m->at++) {
		if (m->wait && !--m->wait) {
			m->wait = STEPS_NOTE;
			if ((m->port & (NOTE_BY_ITSELF | NOTE_HELD)) == NOTE_BY_ITSELF) {
				noteNext();
			}
		}
		if (!(m->port & NOTE_HELD) && !++m->count) {
			m->count = hw.tones[m->tone & 0x1F];
			m->high ^= m->count != 0xFF;  // (a tone too high to be heard)
		}
		m->sum += m->high;
		if (++m->part == STEPS_MIX) {
			double const level = m->sum * (32768.0 / STEPS_MIX);
			m->mean += (level - m->mean) * (1 / 800.0);
			arcStreamAdd(&melody, (int32_t) (level - m->mean), (int32_t) (level - m->mean));
			m->sum = m->part = 0;
		}
	}
}

static void melodyWrite(uint64_t ticks, uint8_t data) {
	struct Melody* const m = &s.melody;
	melodyTo(arcCycles(&s.stepClock, ticks));
	bool const next = data & ~m->port & NOTE_NEXT && !(data & (NOTE_BY_ITSELF | NOTE_HELD));
	m->port = data;
	m->place = (uint16_t) ((data & 0x0F) << 7 | (m->place & 0x7F));
	if (data & NOTE_HELD) {
		m->place &= 0x780, m->high = 0;
	}
	if (next) {
		noteNext();
	} else {
		noteRead();
	}
}

// --- The board of a 1982 platform game ---

static void speakerTo(int64_t cycles) {
	struct Speaker* const p = &s.speaker;
	while (p->at < cycles) {
		int64_t const left = CYCLES_MIX - p->part, n = cycles - p->at < left ? cycles - p->at : left;
		p->sum += (p->level - 0x80) * (int32_t) n, p->at += n, p->part = (uint16_t) (p->part + n);
		if (p->part == CYCLES_MIX) {
			arcStreamAdd(&speaker, p->sum * (256 / CYCLES_MIX), p->sum * (256 / CYCLES_MIX));
			p->sum = 0, p->part = 0;
		}
	}
}

static uint8_t speakerIn(unsigned port) {
	const uint8_t* const a = s.speaker.address;
	if (port) {
		return port == 2 ? (uint8_t) (0x80 | s.speaker.command << 4) : 0xFF;
	}
	uint32_t at = (uint32_t) (a[0] | a[1] << 4 | a[2] << 8);
	for (unsigned i = 0; i < hw.recordedSize / SAMPLES_ROM && i < 4; i++) {
		at |= a[3] >> i & 1 ? 0 : i * SAMPLES_ROM;
	}
	return hw.recorded[at % hw.recordedSize];
}

static void speakerOut(unsigned port, uint8_t data) {
	if (port == 1) {
		speakerTo(s.speaker.cpu.clock);
		s.speaker.level = data;
	} else if (port == 2) {
		s.speaker.ready = data >> 7;
	}
}

static uint8_t speakerExpander(int op, int port, uint8_t data) {
	uint8_t* const to = &s.speaker.address[(port - 4) & 3];
	*to = op == 1 ? data & 15 : op == 2 ? *to | (data & 15) : op == 3 ? *to & data & 15 : *to;
	return 15;
}

static struct Tms36xxWiring wiring(void) {
	struct Tms36xxWiring w = { .clock = MUSIC_CLOCK, .off = (uint8_t) ~s.voices };
	for (unsigned i = 0; i < TMS36XX_VOICES; i++) {
		w.decay[i] = MUSIC_DECAY;
	}
	return w;
}

static void musicTo(uint64_t ticks) {
	struct Tms36xxWiring const w = wiring();
	tms36xxTo(&s.music, &w, arcCycles(&s.musicClock, ticks), &music);
}

static void musicWrite(uint64_t ticks, uint8_t data) {
	musicTo(ticks);
	tms36xxNote(&s.music, 0, data & 15);
	s.voices = hw.chosen[data >> 4] >> 2 & 0x3F;
}

static void speakerCommand(uint64_t ticks, uint8_t data) {
	arc8048Run(&s.speaker.cpu, &speakerBus, arcCycles(&s.cpuClock, ticks));
	s.speaker.command = data & 7, s.speaker.cpu.irq = !(data & 8);
}

// --- The board with a Z80 ---

static void noisesTo(uint64_t ticks) {
	for (unsigned n = 0; n < 2; n++) {
		snTo(&s.noise[n], n ? 2 : 4, arcCycles(&s.noiseClock[n], ticks), &noises[n]);
	}
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&s.sound, &soundBus, arcCycles(&s.soundClock, ticks));
}

static void soundEvent(int64_t clock) {
	(void) clock;
	s.sound.irq = 1;
	s.third = (uint8_t) ((s.third + 1) % 3);
	s.sound.event += SOUND_HERTZ / CALLS + (s.third != 2);  // (16,666 cycles and two thirds)
}

static void soundAcknowledge(void) {
	s.sound.irq = 0;
}

static void soundCalled(void) {
	bool const line = !(arcPpiPins(&s.ppi, 2, 0x80) & 0x80);
	s.sound.nmi |= line && !s.line, s.line = line;
}

static uint8_t soundRead(uint16_t at) {
	if (at < 0xE000) {
		return 0;
	}
	arcPpiTaken(&s.ppi, 0);
	soundCalled();
	return s.command;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at >= 0xA000 && at < 0xE000) {
		noisesTo(arcTicks(&s.soundClock, arcZ80Now()));
		uint8_t turned = 0;  // (its data lines are the wrong way round)
		for (unsigned i = 0; i < 8; i++) {
			turned |= (uint8_t) ((data >> i & 1) << (7 - i));
		}
		snWrite(&s.noise[at >= 0xC000], turned);
	}
}

static uint8_t soundIn(uint16_t port) {
	(void) port;
	return 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

// --- For the main board ---

static bool parallel(uint8_t port) {
	return hw.kind == G80_SINDBADM ? (port & 0xFC) == 0x80 : (hw.kind == G80_005 || hw.kind == G80_MONSTERB) && (port & 0xFC) == 0x0C;
}

uint8_t g80SoundRead(uint64_t ticks, uint8_t port, uint8_t row) {
	if (hw.usb && port == 0x3F) {
		uint8_t const status = segaUsbRead(ticks);
		if (arcMameLike) {
			arcZ80Wait(STATUS_WAIT);
		}
		return status;
	}
	if (!parallel(port)) {
		return 0;
	}
	uint8_t outside = (port & 3) == 1 ? row : 0;
	if (hw.kind == G80_MONSTERB) {
		arc8048Run(&s.speaker.cpu, &speakerBus, arcCycles(&s.cpuClock, ticks));
		outside = (uint8_t) (s.speaker.ready << 4);
	} else if (hw.kind == G80_SINDBADM) {
		soundTo(ticks);
	}
	return arcPpiRead(&s.ppi, port & 3, outside);
}

static void parallelSet(uint64_t ticks, unsigned n, bool all) {
	uint8_t const a = arcPpiPins(&s.ppi, 0, 0xFF), b = arcPpiPins(&s.ppi, 1, 0xFF), c = arcPpiPins(&s.ppi, 2, 0xFF);
	if (hw.kind == G80_SINDBADM) {
		s.command = a;
		soundCalled();
		return;
	}
	if (hw.kind == G80_005) {
		cuesWrite(ticks, cues005, 0, a);
		if (n == 1 || all) {
			melodyWrite(ticks, b);
		}
		return;
	}
	if (!n || all) {
		musicWrite(ticks, a);
	}
	cuesWrite(ticks, cuesMonsterb, 1, b);
	speakerCommand(ticks, c);
}

static void speechControl(uint64_t ticks, uint8_t data) {
	if (hw.kind == G80_ZEKTOR) {
		notesTo(ticks);
	}
	if (!hw.usb) {
		recordsTo(ticks);
	}
	segaSpeechControl(ticks, data);
	if (hw.usb) {
		segaUsbHeard(ticks, segaSpeechPasses());
	}
}

void g80SoundWrite(uint64_t ticks, uint8_t port, uint8_t data) {
	if (parallel(port)) {
		if (hw.kind == G80_SINDBADM) {
			soundTo(ticks);
		}
		arcPpiWrite(&s.ppi, port & 3, data);
		parallelSet(ticks, port & 3, (port & 3) == 3 && data & 0x80);
	} else if (hw.usb && port == 0x3F) {
		segaUsbWrite(ticks, data);
	} else if (hw.speech && port == 0x38) {
		segaSpeechWrite(ticks, data);
	} else if (hw.speech && port == 0x3B) {
		speechControl(ticks, data);
	} else if (hw.cues && (port & 0xFE) == 0x3E) {
		circuitsWrite(ticks, port & 1, data);
	} else if (hw.kind == G80_ZEKTOR && (port & 0xFE) == 0x3C) {
		notesTo(ticks);
		if (port & 1) {
			psgWrite(&s.notes, &notesWiring, data);
		} else {
			psgAddress(&s.notes, data);
		}
	} else if (hw.kind == G80_SPACEOD && (port & 0xFE) == 0x0E) {
		cuesWrite(ticks, cuesSpaceod, port & 1, data);
	} else if (hw.kind == G80_ASTROB && (port & 0xFE) == 0x3E) {
		attackWrite(ticks, port & 1, data);
	}
}

// --- Loading ---

static void clocksSet(void) {
	struct { struct ArcClock* clock; uint64_t hertz; } const clocks[] = {
		{ &s.mixClock, hw.mix }, { &s.stepClock, STEP_HERTZ }, { &s.cpuClock, CPU_HERTZ }, { &s.musicClock, MUSIC_CLOCK * TMS36XX_RATE },
		{ &s.soundClock, SOUND_HERTZ }, { &s.noiseClock[0], SOUND_HERTZ / SN_CLOCKS }, { &s.noiseClock[1], SOUND_HERTZ / 2 / SN_CLOCKS },
		{ &s.notesClock, NOTES_HERTZ / PSG_CLOCKS },
	};
	for (unsigned i = 0; i < sizeof(clocks) / sizeof(clocks[0]); i++) {
		clocks[i].clock->hertz = clocks[i].hertz, clocks[i].clock->base = hw.base, clocks[i].clock->rest %= hw.base;
	}
}

static void stateLoaded(void) {
	clocksSet();
	s.sampled = 0, s.rate %= RATES, s.line &= 1;
	struct Melody* const m = &s.melody;
	m->at = 0, m->place &= 0x7FF, m->wait = m->wait > STEPS_NOTE ? STEPS_NOTE : m->wait, m->high &= 1, m->part %= STEPS_MIX;
	m->mean = m->mean > -65536 && m->mean < 65536 ? m->mean : 0;
	arc8048Loaded(&s.speaker.cpu);
	s.speaker.at = 0, s.speaker.part %= CYCLES_MIX, s.speaker.ready &= 1, s.speaker.command &= 7;
	for (unsigned i = 0; i < 4; i++) {
		s.speaker.address[i] &= 15;
	}
	tms36xxLoaded(&s.music);
	arcZ80Loaded(&s.sound);
	s.sound.event = s.sound.event >= -ARC_Z80_LATE && s.sound.event <= SOUND_HERTZ / CALLS + 1 ? s.sound.event : SOUND_HERTZ / CALLS + 1;
	s.third %= 3, s.voices &= 0x3F;
	for (unsigned n = 0; n < 2; n++) {
		snLoaded(&s.noise[n]);
	}
	psgLoaded(&s.notes);
	struct ArcStream* const all[] = { &records, &melody, &speaker, &music, &noises[0], &noises[1], &notes };
	for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
		arcStreamLoaded(all[i]);
	}
}

static const uint8_t* rom(const char* name, uint32_t size) {
	const struct ArcMemory* const m = arcMemory(name);
	return m && m->size >= size ? m->data : NULL;
}

bool g80SoundLoad(enum G80Kind kind, uint64_t base, char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	hw.kind = kind, hw.base = base, hw.mix = kind == G80_SINDBADM ? NOISES_MIX : MIX_HERTZ;
	arcStatePart(&s, sizeof(s), stateLoaded);
	bool there = true;
	switch (kind) {
	case G80_ASTROB:
		pitchesLoad();
		hw.speech = segaSpeechLoad(base);
		there = hw.speech;
		arcSamplesLoad("astrob", soundsAstrob, problem, size);
		break;
	case G80_005:
		hw.notes = rom("005", 0x800), hw.tones = rom("proms", 0x20);
		there = hw.notes && hw.tones;
		arcSamplesLoad("005", sounds005, problem, size);
		arcStreamPart(&melody);
		break;
	case G80_SPACEOD:
		arcSamplesLoad("spaceod", soundsSpaceod, problem, size);
		break;
	case G80_MONSTERB: {
		const struct ArcMemory* const recorded = arcMemory("soundbrd:upd7751");
		speakerBus = (struct Arc8048Bus) { .program = rom("soundbrd:audiocpu", 0x400), .lines = 0x3FF, .ram = 0x3F, .in = speakerIn, .out = speakerOut, .expander = speakerExpander };
		hw.chosen = rom("prom", 0x10), hw.recorded = recorded ? recorded->data : NULL, hw.recordedSize = recorded ? recorded->size : 0;
		there = speakerBus.program && hw.chosen && hw.recordedSize;
		arcSamplesLoad("monsterb", soundsMonsterb, problem, size);
		arcStreamPart(&speaker);
		arcStreamPart(&music);
		break;
	}
	case G80_ELIM:
		hw.cues = cuesElim;
		arcSamplesLoad("elim2", soundsElim, problem, size);
		break;
	case G80_SPACFURY:                         // (one set has its speech from a board that nobody has looked into)
		hw.cues = cuesSpacfury, hw.speech = arcMemory("speech:cpu") ? segaSpeechLoad(base) : NULL;
		arcSamplesLoad("spacfury", soundsSpacfury, problem, size);
		bangLoad();
		break;
	case G80_ZEKTOR:
		hw.cues = cuesElim, hw.speech = segaSpeechLoad(base);
		there = hw.speech;
		arcSamplesLoad("zektor", soundsElim, problem, size);
		arcStreamPart(&notes);
		break;
	case G80_STARTREK:
		hw.speech = segaSpeechLoad(base);
		there = hw.speech;
		hw.usb = segaUsbLoad(base);
		return there;
	case G80_PIGNEWT: case G80_TACSCAN:
		hw.usb = segaUsbLoad(base);
		return true;
	case G80_SINDBADM:
		there = rom("audiocpu", 0x2000);
		if (there) {
			memset(&soundBus, 0, sizeof(soundBus));
			soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut;
			soundBus.event = soundEvent, soundBus.acknowledge = soundAcknowledge;
			arcZ80Map(&soundBus, 0x0000, 0x1FFF, rom("audiocpu", 0x2000), NULL);
			for (unsigned at = 0x8000; at < 0xA000; at += SOUND_RAM) {
				arcZ80Map(&soundBus, (uint16_t) at, (uint16_t) (at + SOUND_RAM - 1), s.ram, s.ram);
			}
		}
		arcStreamPart(&noises[0]);
		arcStreamPart(&noises[1]);
		break;
	}
	if (kind != G80_SINDBADM) {
		arcStreamPart(&records);
	}
	return there;
}

double g80SoundRate(void) {
	return hw.mix;
}

void g80SoundPower(void) {
	memset(&s, 0, sizeof(s));
	clocksSet();
	arcSamplesPower(&s.samples);
	arcStreamSet(&records, hw.mix, hw.mix, hw.kind == G80_ASTROB ? 0.5 : 0.25);
	arcStreamSet(&melody, MIX_HERTZ, hw.mix, 0.25);
	arcStreamSet(&speaker, MIX_HERTZ, hw.mix, 0.5);
	arcStreamSet(&music, MUSIC_CLOCK * TMS36XX_RATE, hw.mix, 0.5);
	arcStreamSet(&notes, (double) NOTES_HERTZ / PSG_CLOCKS / NOTES_STEPS, hw.mix, 0.2);
	psgPower(&s.notes);
	arcPpiReset(&s.ppi);
	arc8048Power(&s.speaker.cpu);
	s.speaker.level = 0xFF, s.speaker.ready = 1;
	tms36xxPower(&s.music);
	arcZ80Power(&s.sound);
	s.sound.event = SOUND_HERTZ / CALLS + 1;
	for (unsigned n = 0; n < 2; n++) {
		snPower(&s.noise[n]);
		arcStreamSet(&noises[n], NOISES_MIX, NOISES_MIX, 1.0);
	}
	if (hw.speech) {
		segaSpeechPower(hw.mix, 0.5);
	}
	if (hw.usb) {
		segaUsbPower(hw.mix, 1.0);
	}
	if (hw.kind == G80_005) {
		noteRead();
	}
	if (hw.kind == G80_005 || hw.kind == G80_MONSTERB) {
		parallelSet(0, 3, true);  // (in reset its lines are inputs, which float high)
	}
}

void g80SoundFrame(uint64_t ticks) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	struct ArcStream* all[3] = { &records, NULL, NULL };  // the first has as many samples as go out
	unsigned count = 1;
	if (hw.usb) {
		segaUsbFrame(ticks);
		all[0] = hw.usb;
	} else if (hw.kind == G80_SINDBADM) {
		soundTo(ticks);
		noisesTo(ticks);
		all[0] = &noises[0], all[count++] = &noises[1];
	} else {
		recordsTo(ticks);
		arcClockFrame(&s.mixClock, ticks);
		s.sampled = 0;
	}
	if (hw.speech) {
		segaSpeechFrame(ticks);
		all[count++] = hw.speech;
	}
	if (hw.kind == G80_005) {
		melodyTo(arcCycles(&s.stepClock, ticks));
		s.melody.at -= arcClockFrame(&s.stepClock, ticks);
		all[count++] = &melody;
	} else if (hw.kind == G80_ZEKTOR) {
		notesTo(ticks);
		psgFrame(&s.notes, arcClockFrame(&s.notesClock, ticks));
		all[count++] = &notes;
	} else if (hw.kind == G80_MONSTERB) {
		musicTo(ticks);
		tms36xxFrame(&s.music, arcClockFrame(&s.musicClock, ticks));
		int64_t const cycles = arcCycles(&s.cpuClock, ticks);
		arc8048Run(&s.speaker.cpu, &speakerBus, cycles);
		speakerTo(cycles);
		arcClockFrame(&s.cpuClock, ticks);
		arc8048Frame(&s.speaker.cpu, cycles);
		s.speaker.at -= cycles;
		all[count++] = &speaker, all[count++] = &music;
	}
	unsigned const n = all[0]->count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < count; i++) {
		arcStreamMix(all[i], sums, n);
	}
	arcSoundFinish(sums, n);
	if (hw.kind == G80_SINDBADM) {
		arcZ80Frame(&s.sound, arcClockFrame(&s.soundClock, ticks));
		for (unsigned i = 0; i < 2; i++) {
			snFrame(&s.noise[i], arcClockFrame(&s.noiseClock[i], ticks));
		}
	}
}

/* Copyright (c) Vas Crabb, Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND CC0-1.0 AND GPL-2.0-or-later
 *
 * After MAME's zaccaria/zaccaria_a.cpp (BSD-3-Clause), and for the circuit's parts zaccaria/nl_zac1b11142.cpp (CC0-1.0). */

#include "zacsound.h"
#include "../discrete/node.h"
#include "../pia.h"
#include "../tms5220.h"

#include <string.h>

enum { AY_4G, AY_4H, SPEECH, DAC };                          // sound chips
enum { RAM_SIZE = 0x80 };
enum { CRYSTAL = 3579545, SPEECH_HERTZ = 649200 };           // (the second one is a resistor and a capacitor, and was measured)
enum { PORT_A, PORT_B };
enum { TRUMPET_LEVEL = 0x07, BASS_DRUM = 0x08, SNARE = 0x10 };  // what 4G's port A does,
enum { SOFTER = 1, TRUMPET_LOUD = 2, DULLER = 4 };           // and 4H's: port A has the first two, port B the last

static struct {
	struct Pia speechPia, melodyPia;
	struct Tms5220 speech;
	uint8_t ram[2][RAM_SIZE];
	uint8_t command, melody;                                 // what the host wrote, and what the first 6802 did for the second
	uint8_t beat;                                            // the level of the time base
	uint8_t more;                                            // 4H's ports
	uint8_t spare[4];
} board;

// --- The circuit ---

// Its amplifiers are LM3900s: what flows into the + input, which stays at a diode's voltage, is what they make flow into the -, which stays there too.
// The resistors at the + input so set the level at rest. Each one is worked out by itself, for nothing goes back from its output to those before it.
#define DIODE 0.55
#define SUPPLY 5.0
#define LOWEST 0.03
#define HIGHEST (SUPPLY - 0.5)
#define OUTPUT 100.0                                         // ohms
#define SWITCH RES_K(1)                                      // a CD4016's, at this supply
#define LOAD RES_K(1)                                        // from each of the AY-3-8910s' outputs to ground
#define HALF (0.5 / ARC_DISCRETE_RATE)
#define FEED(volts, ohms) (((volts) - DIODE) / (ohms))       // into an input

static double within(double level) {
	return greater(LOWEST, lesser(level, HIGHEST));
}

// A resistor and a capacitor in a row, with so much across both: what flows through them in this sample
static double row(double* held, double across, double ohms, double farads) {
	double const current = (across - *held) / (ohms + HALF / farads);
	*held += 2 * HALF * current / farads;
	return current;
}

// A capacitor to ground that so much flows into, with so many siemens from there to ground: its voltage in this sample
static double ground(double* held, double current, double siemens, double farads) {
	double const before = *held, goes = HALF * siemens / farads;
	*held = (before * (1 - goes) + 2 * HALF * current / farads) / (1 + goes);
	return (before + *held) / 2;
}

// An amplifier with a resistor and a capacitor from its output to its - input, into which so much more flows than into the +
static double amplifier(double* out, double current, double ohms, double farads) {
	double const goes = HALF / (ohms * farads);
	*out = greater(LOWEST, (*out * (1 - goes) + 2 * HALF / farads * (DIODE / ohms - current)) / (1 + goes));
	return lesser(*out, HIGHEST);
}

// "Rullante" and "cassa", the snare and the bass drum: 4G's first channel, switched to two amplifiers. The second one's output goes through 16 Hz, which
// leaves a thump of each time that it is switched on.
struct Drums { double first, c61, c68; };
static void drumsStep(struct ArcNode* n) {
	struct Drums* const d = n->state;
	unsigned const pins = (unsigned) IN(1);
	unsigned const on = !!(pins & BASS_DRUM) + !!(pins & SNARE);
	double const siemens = 1 + on / 2.0;                     // of its load, in thousandths: a switch and 1 k more for each
	double const level = IN(0) > 0 ? SUPPLY / (1 + (SUPPLY / IN(0) - 1) * siemens) / 2 : 0;
	double const snare = FEED(pins & SNARE ? level : 0, RES_K(150));
	double const bass = FEED(pins & BASS_DRUM ? level : 0, RES_K(56)) + FEED(SUPPLY, RES_K(470)) + FEED(0, RES_K(100));
	double const first = amplifier(&d->first, bass, RES_K(560), CAP_P(1000));
	double const through = row(&d->c68, d->c61 - DIODE, RES_K(33), CAP_U(0.1));
	ground(&d->c61, first / (RES_K(1) + OUTPUT) - through, 1 / (RES_K(1) + OUTPUT), CAP_U(10));
	SET(0, within(DIODE - RES_K(33) * snare));
	SET(1, within(DIODE + RES_K(120) * (FEED(SUPPLY * 1.5 / 11.5, RES_K(10) + RES_2_PARALLEL(RES_K(10), RES_K(1.5))) - through)));
}

// "Basso": 4G's second channel
struct Bass { double c29, first, c53, c54, second; };
static void bassStep(struct ArcNode* n) {
	struct Bass* const b = n->state;
	double const source = LOAD * (1 - IN(0) / SUPPLY);       // the output's own resistor beside its load
	double const in = row(&b->c29, IN(0) - DIODE, source + RES_K(2.2), CAP_U(0.1));
	double const first = amplifier(&b->first, in - FEED(SUPPLY / 5.7, RES_K(47) + RES_2_PARALLEL(RES_K(4.7), RES_K(1))), RES_K(180), CAP_U(0.022));
	double const on = row(&b->c53, first - b->c54, RES_K(33) + OUTPUT, CAP_U(0.022));
	double const held = ground(&b->c54, on + DIODE / RES_K(2.2), 1 / RES_K(2.2), CAP_U(2.2));
	SET(0, amplifier(&b->second, FEED(held, RES_K(2.2)) - FEED(SUPPLY * 15 / 48, RES_K(100) + RES_2_PARALLEL(RES_K(33), RES_K(15))), RES_K(120),
		CAP_P(1000)));
}

// "Piano": 4H's first channel
struct Piano { double c41, out; };
static void pianoStep(struct ArcNode* n) {
	struct Piano* const p = n->state;
	double const in = row(&p->c41, IN(0) - DIODE, LOAD * (1 - IN(0) / SUPPLY) + RES_K(47), CAP_U(0.1));
	SET(0, amplifier(&p->out, in - FEED(SUPPLY * 12 / 45, RES_K(100) + RES_2_PARALLEL(RES_K(33), RES_K(12))), RES_K(100), CAP_U(0.01)));
}

// "Tromba": each time that 4H's second channel falls, a flip-flop closes a switch across a capacitor for as long as it takes to reset itself, and from
// then on the capacitor is charged evenly: a saw tooth. How fast, and which way, two resistors and a pin say.
#define PULSE 0.00017
#define AGAIN 0.00034                                        // when the flip-flop can be set the next time
#define SWITCHES 0.65                                         // the voltage at which the transistor before it does
struct Trumpet { double since, out, before; };
static double trumpetRun(struct Trumpet* t, double time, double current) {
	double const held = greater(0, lesser(PULSE - t->since, time)), before = held > 0 ? DIODE : t->out;
	t->out = within(before + (time - held) * (current - FEED(before, RES_M(1))) / CAP_P(1000));
	t->since = lesser(t->since + time, 1);
	return held * DIODE + (time - held) * (before + t->out) / 2;
}
static void trumpetStep(struct ArcNode* n) {
	struct Trumpet* const t = n->state;
	double const level = IN(0), pin = (unsigned) IN(1) & TRUMPET_LOUD ? SUPPLY : 0;
	double const third = RES_K(10) / 3;
	double const current = FEED((SUPPLY + pin) / 3, RES_K(100) + third) - FEED(SUPPLY * 8.2 / 18.2, RES_K(100) + RES_2_PARALLEL(RES_K(10), RES_K(8.2)));
	double const first = t->before >= SWITCHES && level < SWITCHES ? level / t->before * sampleTime : sampleTime;  // until it falls
	double sum = trumpetRun(t, first, current);
	if (first < sampleTime) {
		t->since = t->since >= AGAIN ? 0 : t->since;
		sum += trumpetRun(t, sampleTime - first, current);
	}
	t->before = level;
	SET(0, sum / sampleTime);
}

// All of them, and 4G's third channel, which goes through capacitors only; the third of 4H isn't connected. A 74156 loads the trumpet with one of eight
// resistors.
struct Mixer { double c40, c44, c56, mixed; };
static void mixerStep(struct ArcNode* n) {
	static double const loads[TRUMPET_LEVEL + 1] = { RES_K(8.2), 820, RES_K(3.3), 150, RES_K(5.6), 390, RES_K(1.5), 47 };
	struct Mixer* const m = n->state;
	double const load = loads[(unsigned) IN(6) & TRUMPET_LEVEL];
	double const trumpet = row(&m->c40, IN(4) * load / (load + RES_K(4.7) + OUTPUT) - m->mixed, RES_K(150), CAP_U(0.1));
	double const before = 1 / (RES_K(10) + LOAD * (1 - IN(5) / SUPPLY)), after = 1 / (RES_K(20) + HALF / CAP_U(0.1));
	double const duller = (unsigned) IN(7) & DULLER ? 1 / (SWITCH + HALF / CAP_U(0.01)) : 0;
	double const point = (IN(5) * before + (m->c44 + m->mixed) * after + m->c56 * duller) / (before + after + duller);
	m->c56 += 2 * HALF * (point - m->c56) * duller / CAP_U(0.01);
	double const third = row(&m->c44, point - m->mixed, RES_K(20), CAP_U(0.1));
	double const all = IN(0) / RES_K(39) + IN(1) / RES_K(56) + IN(2) / RES_K(68) + IN(3) / RES_K(68) + DIODE / RES_K(10) + trumpet + third;
	m->mixed = all / (1 / RES_K(39) + 1 / RES_K(56) + 2 / RES_K(68) + 1 / RES_K(10));
	SET(0, within(DIODE + RES_K(82) * (FEED(m->mixed, RES_K(10)) - FEED(SUPPLY / 5.7, RES_K(47) + RES_2_PARALLEL(RES_K(4.7), RES_K(1))))));
}

// The speech, a current of 0 to 1.5 mA
struct Voice { double c31, c33, out; };
static void voiceStep(struct ArcNode* n) {
	struct Voice* const v = n->state;
	double const through = row(&v->c33, v->c31 - DIODE, RES_K(220) + RES_K(860), CAP_P(470));
	ground(&v->c31, 0.75e-3 + IN(0) * 1.5e-3 - through, 1 / RES_K(2.2), CAP_U(0.22));
	SET(0, amplifier(&v->out, through, RES_K(820), CAP_P(47)));
}

// The three trimmers, which stand in their middle, and what they lead to. The DAC sinks 0 to 2 mA from a transistor with 3.3 k to each side.
#define TRIMMER RES_K(5)
struct Speaker { double c20, held[3]; };
static void speakerStep(struct ArcNode* n) {
	struct Speaker* const s = n->state;
	bool const softer = (unsigned) IN(1) & SOFTER;
	double const first = RES_K(4.7) + OUTPUT, share = softer ? RES_K(10) / (first + RES_K(10)) : 1;
	double const dac = ground(&s->c20, SUPPLY / RES_K(3.3) - (1 + IN(3)) * 1e-3, 2 / RES_K(3.3) + 1 / RES_K(12.2), CAP_U(0.01));
	double const levels[3] = { IN(0) * share, IN(2), dac };
	double const behind[3] = { softer ? RES_2_PARALLEL(first, RES_K(10)) : first, RES_K(2.2) + OUTPUT, RES_K(2.2) };
	double volts[3], siemens[3], current = 0, all = 1 / RES_K(100);
	for (unsigned i = 0; i < 3; i++) {
		double const ohms = behind[i] + TRIMMER;
		volts[i] = levels[i] * TRIMMER / (ohms + TRIMMER) - s->held[i];
		siemens[i] = 1 / (RES_2_PARALLEL(ohms, TRIMMER) + RES_K(10) + HALF / CAP_U(0.1));
		current += volts[i] * siemens[i], all += siemens[i];
	}
	double const out = current / all;
	for (unsigned i = 0; i < 3; i++) {
		s->held[i] += 2 * HALF * (volts[i] - out) * siemens[i] / CAP_U(0.1);
	}
	SET(0, out);
}

// Its capacitors are as they are once everything has been still for a while.
#define SETTLES (ARC_DISCRETE_RATE / 2)
#define KIND(name, Struct, count) \
	static void name##Reset(struct ArcNode* n) { \
		for (unsigned i = 0; i < SETTLES; i++) { \
			name##Step(n); \
		} \
	} \
	static const struct ArcNodeKind arcNode_##name = { .step = name##Step, .reset = name##Reset, .outputs = count, .state = sizeof(struct Struct) }
KIND(drums, Drums, 2);
KIND(bass, Bass, 1);
KIND(piano, Piano, 1);
KIND(trumpet, Trumpet, 1);
KIND(mixer, Mixer, 1);
KIND(voice, Voice, 1);
KIND(speaker, Speaker, 1);

#define PINS_4G NODE_01
#define PINS_4H NODE_02
DISCRETE_SOUND_START(circuit)
	DISCRETE_INPUT_DATA(PINS_4G)
	DISCRETE_INPUT_DATA(PINS_4H)
	DISCRETE_INPUTX_STREAM(NODE_10, 0, 1, 0)
	DISCRETE_INPUTX_STREAM(NODE_11, 1, 1, 0)
	DISCRETE_INPUTX_STREAM(NODE_12, 2, 1, 0)
	DISCRETE_INPUTX_STREAM(NODE_13, 3, 1, 0)
	DISCRETE_INPUTX_STREAM(NODE_14, 4, 1, 0)
	DISCRETE_INPUTX_STREAM(NODE_16, 6, 1, 0)
	DISCRETE_INPUTX_STREAM(NODE_17, 7, 1, 0)
	DISCRETE_CUSTOM2(NODE_20, drums, NODE_10, PINS_4G, NULL)
	DISCRETE_CUSTOM1(NODE_21, bass, NODE_11, NULL)
	DISCRETE_CUSTOM1(NODE_22, piano, NODE_13, NULL)
	DISCRETE_CUSTOM2(NODE_23, trumpet, NODE_14, PINS_4H, NULL)
	DISCRETE_CUSTOM8(NODE_24, mixer, NODE_20, NODE_20_01, NODE_21, NODE_22, NODE_23, NODE_12, PINS_4G, PINS_4H, NULL)
	DISCRETE_CUSTOM1(NODE_25, voice, NODE_16, NULL)
	DISCRETE_CUSTOM4(NODE_30, speaker, NODE_24, PINS_4H, NODE_25, NODE_17, NULL)
	DISCRETE_OUTPUT(NODE_30, 3000.0 * 10)
DISCRETE_SOUND_END
const struct SmallCircuit zacCircuit = { circuit, 1.0, false };

// --- The chips ---

static uint8_t melodyPins(unsigned port) {                   // 4G's port B has the command
	return port == PORT_B ? board.melody : 0xFF;
}

static void pins4g(unsigned port, uint8_t data) {
	if (port == PORT_A) {
		smallSoundNode(PINS_4G, data);
	}
}

static void pins4h(unsigned port, uint8_t data) {
	board.more = port == PORT_A ? (uint8_t) ((board.more & DULLER) | (data & 3)) : (uint8_t) ((board.more & 3) | (data & 1 ? DULLER : 0));
	smallSoundNode(PINS_4H, board.more);
}

static const struct Tms5220Wiring speechWiring = { .kind = TI_5200 };

static void speechRun(struct ArcStream* to, int64_t clocks) {
	tms5220To(&board.speech, &speechWiring, board.speech.at + clocks, to);
	tms5220Frame(&board.speech, board.speech.at);
}

const struct SmallChip zacChips[] = {
	[AY_4G] = { .kind = SMALL_S_PSG, .hertz = CRYSTAL / 2, .gain = SUPPLY / 32768, .load = 1000, .curve = true, .fine = true, .stream = 1, .in = melodyPins, .out = pins4g },
	[AY_4H] = { .kind = SMALL_S_PSG, .hertz = CRYSTAL / 2, .gain = SUPPLY / 32768, .load = 1000, .curve = true, .fine = true, .stream = 4, .out = pins4h },
	[SPEECH] = { .kind = SMALL_S_OWN, .hertz = SPEECH_HERTZ, .clocks = TMS5220_CLOCKS, .run = speechRun, .gain = 1.0 / 32768, .stream = 7 },
	[DAC] = { .kind = SMALL_S_DAC, .hertz = 32 * ZAC_RATE, .gain = 1.0 / 32768, .stream = 8 },
	{ .kind = SMALL_S_END },
};

// --- The first 6802: the speech, the DAC and the host ---

static uint8_t driven(const struct Pia* p) {               // what port B says, and 0 where it says nothing
	return piaPins(p, PORT_B) & p->direction[PORT_B];
}

static uint8_t speechIn(unsigned port);
static void speechOut(unsigned port, uint8_t data, uint8_t drives);
static const struct PiaBus speechBus = { .in = speechIn, .out = speechOut };

static void speechLines(void) {                              // READY and its interrupt, both low when they are on
	piaSecond(&board.speechPia, &speechBus, PORT_A, !tms5220Ready(&board.speech));
	piaFirst(&board.speechPia, &speechBus, PORT_B, !tms5220Irq(&board.speech));
}

static void speechTo(void) {
	smallSoundTo(SPEECH);
	speechLines();
}

static uint8_t speechIn(unsigned port) {
	return port == PORT_A ? tms5220Read(&board.speech) : 0xFF;
}

static void speechOut(unsigned port, uint8_t data, uint8_t drives) {
	if (port == PORT_A) {
		tms5220Write(&board.speech, &speechWiring, data);
	} else {
		data &= drives;
		tms5220Strobes(&board.speech, (uint8_t) ((data & 1 ? TMS5220_RS : 0) | (data & 2 ? TMS5220_WS : 0)));
	}
}

uint8_t zacAudioRead(uint16_t at) {
	if (at < RAM_SIZE) {
		return board.ram[0][at];
	}
	if ((at & 0x7090) == 0x0090) {
		speechTo();
		uint8_t const data = piaRead(&board.speechPia, &speechBus, at & 3);
		speechLines();
		return data;
	}
	return (at & 0x3C00) == 0x1800 ? board.command : 0xFF;
}

static void melodyCommand(uint8_t data);

void zacAudioWrite(uint16_t at, uint8_t data) {
	if (at < RAM_SIZE) {
		board.ram[0][at] = data;
	} else if ((at & 0x7090) == 0x0090) {
		speechTo();
		piaWrite(&board.speechPia, &speechBus, at & 3, data);
		speechLines();
	} else if ((at & 0x7C00) == 0x1000) {
		smallSoundWrite(DAC, 0, data);
	} else if ((at & 0x3C00) == 0x1400) {
		melodyCommand(data);
	}
}

void zacCommand(uint8_t data) {
	smallTo(ZAC_AUDIO);
	board.command = data;
	smallIrq(ZAC_AUDIO, !(data & 0x80));
}

bool zacAnswer(void) {
	smallTo(ZAC_AUDIO);
	return !(driven(&board.speechPia) & 0x08);
}

// --- The second: two AY-3-8910s, whose bus and control lines hang on a PIA ---

static uint8_t melodyIn(unsigned port) {
	unsigned const control = driven(&board.melodyPia);
	uint8_t data = 0xFF;
	if (port == PORT_A) {
		data &= (control & 0x03) == 0x01 ? smallSoundRead(AY_4G, 0) : 0xFF;
		data &= (control & 0x0C) == 0x04 ? smallSoundRead(AY_4H, 0) : 0xFF;
	}
	return data;
}

static void melodyOut(unsigned port, uint8_t data, uint8_t drives) {
	unsigned const control = port == PORT_B ? data & drives : driven(&board.melodyPia);
	uint8_t const bus = port == PORT_B ? piaPins(&board.melodyPia, PORT_A) : data;
	if (control & 0x02) {
		smallSoundWrite(AY_4G, !(control & 0x01), bus);
	}
	if (control & 0x08) {
		smallSoundWrite(AY_4H, !(control & 0x04), bus);
	}
}

static void melodyAsks(void) {
	smallNmi(ZAC_MELODY, piaAsks(&board.melodyPia, PORT_A));
	smallIrq(ZAC_MELODY, piaAsks(&board.melodyPia, PORT_B));
}
static const struct PiaBus melodyBus = { .in = melodyIn, .out = melodyOut, .asks = melodyAsks };

static void melodyCommand(uint8_t data) {
	smallTo(ZAC_MELODY);
	piaFirst(&board.melodyPia, &melodyBus, PORT_A, data >> 7);
	board.melody = data;
}

void zacBeat(void) {
	board.beat ^= 1;
	piaFirst(&board.melodyPia, &melodyBus, PORT_B, board.beat);
}

uint8_t zacMelodyRead(uint16_t at) {
	return at < RAM_SIZE ? board.ram[1][at] : (at & 0xE00C) == 0x400C ? piaRead(&board.melodyPia, &melodyBus, at & 3) : 0xFF;
}

void zacMelodyWrite(uint16_t at, uint8_t data) {
	if (at < RAM_SIZE) {
		board.ram[1][at] = data;
	} else if ((at & 0xE00C) == 0x400C) {
		piaWrite(&board.melodyPia, &melodyBus, at & 3, data);
	}
}

// --- Loading ---

uint8_t* zacRam(unsigned cpu) {
	return board.ram[cpu - ZAC_AUDIO];
}

void zacMap(void) {
	for (unsigned at = 0; at < 0x10000; at += 0x2000) {
		if ((at & 0x2000) && smallRom(ZAC_AUDIO, at & 0x7FFF, 0x2000)) {
			smallMap(ZAC_AUDIO, at, at + 0x1FFF, smallRom(ZAC_AUDIO, at & 0x7FFF, 0x2000), NULL);
		}
		if ((at & 0x8000) && smallRom(ZAC_MELODY, at & 0xDFFF, 0x2000)) {
			smallMap(ZAC_MELODY, at, at + 0x1FFF, smallRom(ZAC_MELODY, at & 0xDFFF, 0x2000), NULL);
		}
	}
}

void zacLoad(void) {
	arcStatePart(&board, sizeof(board), NULL);
}

void zacPower(void) {
	memset(&board, 0, sizeof(board));
	piaPower(&board.speechPia);
	piaPower(&board.melodyPia);
	tms5220Power(&board.speech);
	pins4g(PORT_A, 0xFF);                                    // (its ports are inputs until the program says otherwise)
	pins4h(PORT_A, 0xFF);
	pins4h(PORT_B, 0xFF);
}

void zacLoaded(void) {
	piaLoaded(&board.speechPia);
	piaLoaded(&board.melodyPia);
	tms5220Loaded(&board.speech, &speechWiring);
	board.beat &= 1;
}

#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later

"""Makes src/sets.inc, the sets arqCADE knows, from the lists in a MAME source tree.

    tools/mksets.py MAME_SOURCE > src/sets.inc

From each driver below it takes facts: what a set is called, which files it has, their sizes and
checksums and where they go, and what the cabinet's ports are wired to. A new board is a line in its family's boards.inc
and, if it brings any, new load macros in LOADS. Whatever the tool doesn't know stops it, so that nothing
is dropped quietly.

Behind them come the sets that MAME doesn't have, from src/altered.txt, each after one that it has (that file's head says how).
"""

import re
import sys
import zlib

MAME = "0.289"
ALTERED = "src/altered.txt"

# The boards: arqCADE's name for each (enum ArcBoardId) and the MAME files that list its sets.
def drivers():
	"""Every board's name and MAME's files that list its sets, from src/boards.inc and the families' lists"""
	out = []
	for family in re.findall(r'^#include "(.*)"', open("src/boards.inc", encoding="utf-8").read(), re.M):
		for name, files in re.findall(r'^ARC_BOARD\((\w+), \w+, "(.*)"\)', open("src/" + family, encoding="utf-8").read(), re.M):
			out.append((name, ["src/mame/" + f for f in files.split()]))
	return out


DRIVERS = drivers()

# Headers whose macros the drivers use
SHARED = ["src/mame/sega/segaipt.h", "src/mame/taito/taitoipt.h", "src/mame/konami/konamipt.h", "src/mame/toaplan/toaplipt.h", "src/mame/kaneko/galpnipt.h",
	"src/mame/irem/iremipt.h", "src/mame/igs/igsmahjong.h", "src/mame/midw8080/mw8080bw.h", "src/mame/midw8080/8080bw.h", "src/mame/atari/atarijsa.h", "src/mame/alpha/alpha68k.h",
	"src/mame/shared/seibusound.h"]
# And a file whose input lists they include
SHARED_INPUTS = ["src/mame/shared/mahjong.cpp"]
# Drivers whose input lists are partly in other files
MORE_INPUTS = {
	"src/mame/igs/pgm.cpp": ["src/mame/igs/pgmprot_%s.cpp" % f for f in ("orlegend", "igs025_igs012", "igs025_igs022", "igs025_igs028", "igs027a_type1", "igs027a_type2", "igs027a_type3")],
	"src/mame/igs/igs011.cpp": ["src/mame/igs/igsmahjong.cpp"],
	"src/mame/sega/segas16b_isgsm.cpp": ["src/mame/sega/segas16b.cpp"],
	"src/mame/irem/m62_bkungfu.cpp": ["src/mame/irem/m62.cpp"],
	**{"src/mame/capcom/%s.cpp" % f: ["src/mame/capcom/cps1.cpp"] for f in ("fcrash", "cps1bl_5205", "cps1bl_pic", "kenseim")},
	"src/mame/atari/badlands.cpp": ["src/mame/atari/badlands_m.cpp"],
	"src/mame/tatsumi/tx1.cpp": ["src/mame/tatsumi/tx1_a.cpp"],
}
# A file's machines that aren't boards of ours: drivedge draws in three dimensions, with two TMS320C31s
NOT_OURS = {("src/mame/itech/itech32.cpp", "drivedge")}
# And those that another of our boards runs than the rest of their file
OTHER_BOARD = {("src/mame/midw8080/mw8080bw.cpp", "invaders"): "INVADERS", ("src/mame/atlus/cave.cpp", "ppsatan"): "PPSATAN", ("src/mame/konami/combatsc.cpp", "combatscb"): "COMBATSCB"}
# Machines whose inputs all belong to their sound board: by which list of it
DEVICE_INPUTS = {("src/mame/tatsumi/tx1.cpp", "tx1"): "tx1_inputs", ("src/mame/tatsumi/tx1.cpp", "buggyboy"): "buggyboy_inputs", ("src/mame/tatsumi/tx1.cpp", "buggybjr"): "buggyboyjr_inputs"}
# What an input list of a file has here besides MAME's: things that are put into the cabinet and that are no inputs to MAME
OUR_INPUTS = {
	("src/mame/igs/pgm2.cpp", "pgm2"): """
		PORT_START("CARDS")
		PORT_CONFNAME( 0x01, 0x00, "Memory Cards" )
		PORT_CONFSETTING( 0x00, "Out" )
		PORT_CONFSETTING( 0x01, "In" )
	""",
	# kokoroj2's music is on its CD, which it plays with this switch on: it is here from the start, and in MAME off
	("src/mame/sega/segas32.cpp", "kokoroj2"): """
		PORT_MODIFY("mainpcb:SERVICE34_A")
		PORT_DIPNAME( 0x08, 0x08, "CD & Printer" ) PORT_DIPLOCATION("SW1:4")
		PORT_DIPSETTING(    0x00, DEF_STR( Off ) )
		PORT_DIPSETTING(    0x08, DEF_STR( On ) )
	""",
	# The betting table under setaroul's screen is a touch panel, whose fields MAME has as keys: here it is pointed at
	("src/mame/seta/seta.cpp", "setaroul"): """
		PORT_START("TABLE_X")
		PORT_BIT( 0xffff, 0x8000, IPT_LIGHTGUN_X ) PORT_CROSSHAIR(X, 1.0, 0.0, 0)
		PORT_START("TABLE_Y")
		PORT_BIT( 0xffff, 0x8000, IPT_LIGHTGUN_Y ) PORT_CROSSHAIR(Y, 1.0, 0.0, 0)
		PORT_START("TABLE")
		PORT_BIT( 0x01, IP_ACTIVE_HIGH, IPT_BUTTON1 ) PORT_NAME("Touch the Table")
	""",
	# And what a device brings to its cabinets: the T5182 reads the coins itself
	**{("src/mame/seibu/%s.cpp" % f, f): """
		PORT_START("T5182_COIN")
		PORT_BIT( 0x01, IP_ACTIVE_HIGH, IPT_COIN1 ) PORT_IMPULSE(2)
		PORT_BIT( 0x02, IP_ACTIVE_HIGH, IPT_COIN2 ) PORT_IMPULSE(2)
	""" for f in ("mustache", "darkmist", "metlfrzr")},
}
# Boards with a part that has inputs like a cabinet, as a sound board that the coin slots are on: which of its lists goes with which of theirs
SOUND_BOARDS = {
	"src/mame/atari/atarisac.cpp": {"src/mame/atari/cyberbal.cpp": {"cyberbal": "sac_ioports"}},
	"src/mame/namco/funcube_touchscreen.cpp": {"src/mame/namco/funcube.cpp": {"funcube": "funcube_touchscreen"}},
	"src/mame/atari/atarijsa.cpp": {
		"src/mame/atari/vindictr.cpp": {"vindictr": "jsa_i_ioports"},
		"src/mame/atari/blstroid.cpp": {"blstroid": "jsa_i_ioports"},
		"src/mame/atari/xybots.cpp": {"xybots": "jsa_i_ioports_swapped_coins"},
		"src/mame/atari/toobin.cpp": {"toobin": "jsa_i_ioports"},
		"src/mame/atari/eprom.cpp": {"eprom": "jsa_i_ioports", "klaxp": "jsa_ii_ioports", "guts": "jsa_ii_ioports"},
		"src/mame/atari/thunderj.cpp": {"thunderj": "jsa_ii_ioports"},
		"src/mame/atari/batman.cpp": {"batman": "jsa_iii_ioports"},
		"src/mame/atari/offtwall.cpp": {"offtwall": "jsa_iii_ioports"},
		"src/mame/atari/skullxbo.cpp": {"skullxbo": "jsa_ii_ioports"},
		"src/mame/atari/atarig1.cpp": {"hydra": "jsa_ii_ioports", "pitfight": "jsa_ii_ioports", "pitfightp2": "jsa_ii_ioports"},
		"src/mame/atari/marblmd2.cpp": {"marblmd2": "jsa_iii_ioports_swapped_coins"},
		"src/mame/atari/cyberbal.cpp": {"cyberbal2p": "jsa_ii_ioports"},
		"src/mame/atari/atarig42.cpp": {"roadriot": "jsa_iii_ioports", "dangerex": "jsa_iii_ioports", "guardian": "jsa_iii_ioports"},
		"src/mame/atari/atarigx2.cpp": {"spclords": "jsa_iii_ioports", "motofren": "jsa_iii_ioports", "rrreveng": "jsa_iii_ioports"},
	},
	"src/mame/shared/gottlieb_a.cpp": {
		"src/mame/gottlieb/gottlieb.cpp": {
			**{name: "gottlieb_sound_r1" for name in ("insector", "argusg", "mplanets", "krull", "kngtmare", "curvebal")},
			**{name: "gottlieb_sound_speech_r1" for name in ("reactor", "qbert", "tylz", "qbertqub")},
			**{name: "gottlieb_sound_r2" for name in ("screwloo", "3stooges", "vidvince", "wizwarz")},
		},
	},
}
for listed, drivers_ in SOUND_BOARDS.items():
	for path_, lists_ in drivers_.items():
		MORE_INPUTS[path_] = MORE_INPUTS.get(path_, []) + [listed]
		OUR_INPUTS |= {(path_, name_): "PORT_INCLUDE( %s )\n" % included for name_, included in lists_.items()}

# How each load macro spreads a file: bytes at a time, reversed or not, bytes passed over after each group.
LOADS = {
	"ROM_LOAD": (1, False, 0), "ROM_LOAD_NIB_HIGH": (1, False, 0), "ROM_LOAD_NIB_LOW": (1, False, 0), "ROM_LOAD16_BYTE": (1, False, 1), "ROM_LOAD16_WORD": (2, False, 0),
	"ROM_LOAD16_WORD_SWAP": (2, True, 0), "ROM_LOAD32_BYTE": (1, False, 3), "ROM_LOAD64_BYTE": (1, False, 7),
	"ROM_LOAD64_WORD": (2, False, 6), "ROM_LOAD64_WORD_SWAP": (2, True, 6), "ROM_LOAD32_WORD": (2, False, 2), "ROM_LOAD32_WORD_SWAP": (2, True, 2),
}

# Memories that hold logic chips' equations or a protection chip's unread program: listed, not needed.
OPTIONAL = re.compile(r"plds?$|^pal$|^protection_pic$")

KINDS = {
	"JOYSTICK_UP": "UP", "JOYSTICK_DOWN": "DOWN", "JOYSTICK_LEFT": "LEFT", "JOYSTICK_RIGHT": "RIGHT",
	"UNKNOWN": "FIXED", "UNUSED": "FIXED", "OUTPUT": "FIXED", "CUSTOM": "DEVICE", "DIAL": "DIAL", "DIAL_V": "DIAL",
	"POSITIONAL": "POSITION", "POSITIONAL_V": "POSITION", "SELECT": "SELECT", "SERVICE": "TEST", "VOLUME_DOWN": "FIXED", "VOLUME_UP": "FIXED", "DOOR": "FIXED",
}
KINDS.update({"JOYSTICKRIGHT_" + d: d + "2" for d in ("UP", "DOWN", "LEFT", "RIGHT")})
# What moves on an axis: the kind and the axis (sets.h enum ArcAxis)
AXES = {
	"TRACKBALL_X": ("TRACK", 0), "TRACKBALL_Y": ("TRACK", 1), "AD_STICK_X": ("STICK", 0), "AD_STICK_Y": ("STICK", 1), "AD_STICK_Z": ("STICK", 2),
	"PEDAL": ("STICK", 3), "PEDAL1": ("STICK", 3), "PEDAL2": ("STICK", 4), "PADDLE": ("STICK", 0), "PADDLE_V": ("STICK", 1),
	"LIGHTGUN_X": ("GUN", 0), "LIGHTGUN_Y": ("GUN", 1),
}
REVERSE = 0x80
STEP = 0x40    # a trackball or a dial that reads as how far it has moved since the frame before (sets.h ARC_TRACK_STEP)
DS5002 = {"DS5002FP_SET_MON": 0xC6, "DS5002FP_SET_RPCTL": 0xD8, "DS5002FP_SET_CRCR": 0xC1}  # registers of that chip, among its RAM
UNSEEN = 0x40  # a gun whose aim the game doesn't show (sets.h ARC_GUN_UNSEEN): MAME has a crosshair for those
GUN_CABINETS = ("alien3", "jpark")  # whose guns MAME lists as sticks, and whose games show where they point
MAHJONG = list("ABCDEFGHIJKLMN") + ["KAN", "PON", "CHI", "REACH", "RON", "BET", "LAST_CHANCE", "SCORE", "DOUBLE_UP", "FLIP_FLOP", "BIG", "SMALL"]
# A rare one, as what it is used like: a slot for bank notes
LIKE = {"BILL1": "COIN2", "START": "START1"}  # (a reader for banknotes: only where there is no second slot, see billed)
# Controls that no board here reads yet, at rest: the set starts, and these don't move (docs/PLAN.md).
AT_REST = re.compile(r"LIGHTGUN_Z$|TILT$")
# A gambling cabinet's keys: the player's next free buttons, and those of who runs it: the next free service switches. Each has this name unless
# the list gives it one.
PANEL = {"GAMBLE_PAYOUT": "Payout", "GAMBLE_KEYIN": "Key In", "GAMBLE_KEYOUT": "Key Out", "GAMBLE_BET": "Bet", "GAMBLE_DEAL": "Deal", "GAMBLE_TAKE": "Take Score",
	"GAMBLE_D_UP": "Double Up", "GAMBLE_HALF": "Half Gamble", "GAMBLE_HIGH": "High", "GAMBLE_LOW": "Low", "GAMBLE_STAND": "Stand", "POKER_CANCEL": "Cancel"}
PANEL.update({"POKER_HOLD%d" % n: "Hold %d" % n for n in range(1, 6)})
PANEL.update({"SLOT_STOP%d" % n: "Stop Reel %d" % n for n in range(1, 6)})
STAYS = 0xFFFF  # a button that stays in (sets.h ARC_STAYS)
CLERK = {"GAMBLE_BOOK": "Bookkeeping", "GAMBLE_SERVICE": "Service", "GAMBLE_DOOR": "Door", "DOOR": "Door", "MEMORY_RESET": "Memory Reset", "KEYPAD": "Keypad"}
# Controls of no kind that MAME has are switches inside the cabinet, at rest here. In these files, those that have names are the player's buttons.
OTHERS_ARE_BUTTONS = ("src/mame/atlus/cave.cpp", "src/mame/exidy/circus.cpp")

# (A screen seen in a mirror is its board's to turn over.)
ROTATIONS = {"0": 0, "ROT0": 0, "ROT90": 3, "ROT180": 2, "ROT270": 1, "ORIENTATION_FLIP_Y": 0, "ORIENTATION_FLIP_X": 0, "ORIENTATION_FLIP_Y ^ ORIENTATION_FLIP_X": 0, "ORIENTATION_FLIP_X ^ ROT270": 1,
	"ROT0 | ORIENTATION_FLIP_X": 0, "ROT270 | ORIENTATION_FLIP_X": 1, "ORIENTATION_SWAP_XY": 3, "ROT90 ^ ORIENTATION_FLIP_Y": 3}

# A port that only chooses which switches MAME shows: nothing on the board reads it.
NOT_WIRED = "HW_TYPE"


def crc(text):
	check = zlib.crc32(text.lower().encode())
	spelled[check] = text
	return check


spelled = {}  # every file's name by its checksum, which is all that the tables keep of it


def without_comments(text):
	keep = re.compile(r'("(?:\\.|[^"\\])*")|/\*.*?\*/|//[^\n]*', re.S)
	text = keep.sub(lambda m: m.group(1) or "\n" * m.group(0).count("\n"), text)
	out, stack = [], []  # (without what an "#if 0" leaves out, too)
	for line in text.split("\n"):
		word = re.match(r"[ \t]*#[ \t]*(if|ifdef|ifndef|elif|else|endif)\b[ \t]*(.*)", line)
		if word and word.group(1).startswith("if"):
			stack.append(word.group(1) == "if" and word.group(2).strip() == "0")
		elif word and word.group(1) == "endif" and stack:
			stack.pop()
		elif word and stack:
			stack[-1] = False
		out.append("" if any(stack) else line)
	return "\n".join(out)


def compiled(text):
	"""The text without the branches that a compiler leaves out: #if 0, and #if, #ifdef and #ifndef of names that the file itself defines (all others
	count as 0). The lines that say so are left where they are."""
	names, open_, out = {}, [], []            # of each #if: whether the lines are seen now, whether they are outside, whether one of its branches was

	def holds(what, rest):
		if what != "if":
			return (rest.split()[0] in names) == (what == "ifdef")
		words = re.sub(r"\bdefined\s*\(?\s*(\w+)\s*\)?", lambda m: str(int(m.group(1) in names)), rest)
		for _ in range(8):
			words = re.sub(r"\b[A-Za-z_]\w*\b", lambda m: "(%s)" % (names.get(m.group(0), "").strip() or "0"), words)
		if not re.fullmatch(r"[0-9a-fA-Fx\s()!&|<>=+*-]+", words):
			sys.exit("mksets: a condition it can't read: " + rest)
		return bool(eval(re.sub(r"!(?!=)", " not ", words.replace("&&", " and ").replace("||", " or ")), {"__builtins__": {}}))

	for line in text.split("\n"):
		m = re.match(r"\s*#\s*(if|ifdef|ifndef|elif|else|endif|define|undef)\b\s*(.*)", line)
		what, rest = m.groups() if m else ("", "")
		seen = not open_ or open_[-1][0]
		if what in ("if", "ifdef", "ifndef"):
			now = seen and holds(what, rest)
			open_.append([now, seen, now])
		elif what in ("else", "elif") and open_:
			now, outside, before = open_[-1]
			now = outside and not before and (what == "else" or holds("if", rest))
			open_[-1] = [now, outside, before or now]
		elif what == "endif" and open_:
			open_.pop()
		elif what == "define" and seen and (d := re.match(r"(\w+)(?!\()\s*(.*)", rest)):
			names[d.group(1)] = d.group(2)
		elif what == "undef" and seen:
			names.pop(rest.strip(), None)
		out.append(line if m or seen else "")
	return "\n".join(out)


def arguments(text, start):
	"""The arguments of the call whose opening parenthesis is just before start, and where it ends."""
	out, depth, quoted, begin, i = [], 0, False, start, start
	while True:
		c = text[i]
		if c == '"' and text[i - 1] != "\\":
			quoted = not quoted
		elif quoted:
			pass
		elif c in "([":
			depth += 1
		elif c in ")]" and depth:
			depth -= 1
		elif c == ")":
			last = text[begin:i].strip()
			return out + ([last] if last or out else []), i + 1
		elif c == "," and not depth:
			out.append(text[begin:i].strip())
			begin = i + 1
		i += 1


def macros_of(text, known={}):
	"""The file's own macros: those with arguments, and those without that stand for ports or a name (their arguments are None), if only by way of
	another, which may be one of the known."""
	found, plain = {}, {}
	for m in re.finditer(r"^[ \t]*#[ \t]*define[ \t]+(\w+)\(([^)]*)\)((?:[^\n]*\\\n)*[^\n]*)", text, re.M):
		found[m.group(1)] = ([p.strip() for p in m.group(2).split(",")], m.group(3).replace("\\\n", "\n"))
	for m in re.finditer(r"^[ \t]*#[ \t]*define[ \t]+(\w+)(?=[ \t\\])((?:[^\n]*\\\n)*[^\n]*)", text, re.M):
		plain[m.group(1)] = m.group(2).replace("\\\n", "\n")
		plain[m.group(1)] = re.sub(r'^\s*\(\s*("\w+")\s*\)\s*$', r"\1", plain[m.group(1)])  # (a name in brackets)
	grew = True
	while grew:
		grew = False
		for name, body in plain.items():
			if name not in found and ("PORT_" in body or "ROM_" in body or re.fullmatch(r'\s*(?:"\w+"|IPT_\w+)\s*', body) or any(w in found or w in known for w in re.findall(r"\w+", body))):
				found[name], grew = (None, body), True
	return found


def calls(text, macros):
	"""The macro calls in a block in order, the file's own ones replaced by what they stand for."""
	bare = [name for name, (names, _) in macros.items() if names is None]
	before = None
	while bare and text != before:  # (what is in quotes is no macro, whatever its name)
		before = text
		text = re.sub(r'"(?:[^"\\\n]|\\.)*"|\b(?:%s)\b' % "|".join(bare), lambda m: m.group() if m.group()[0] == '"' else macros[m.group()][1], text)
	at = 0

	def nothing_left(until):
		if re.search(r"\w", text[at:until]):
			sys.exit("mksets: something it can't read: " + text[at:until].strip())

	# (What says something about a port without having anything to add, PORT_REVERSE for one, has no brackets.)
	call = re.compile(r"\b(?:([A-Z_][A-Z0-9_]*(?:_x\d+)?)\s*\(|(PORT_\w+))")
	for m in iter(lambda: call.search(text, at), None):
		nothing_left(m.start())
		if m.group(2):
			at = m.end()
			yield m.group(2), []
			continue
		args, at = arguments(text, m.end())
		if m.group(1) in macros:
			names, body = macros[m.group(1)]
			values = dict(zip(names, args))
			body = re.sub(r"\b\w+\b", lambda w: values.get(w.group(0), w.group(0)), body) if values else body
			yield from calls(re.sub(r"\s*##\s*", "", body), macros)
		else:
			yield m.group(1), args
	nothing_left(len(text))


def number(text, constants):
	constants = {"IP_ACTIVE_LOW": "0xFFFFFFFF", "IP_ACTIVE_HIGH": "0"} | constants
	text = re.sub(r"\b[A-Z_]\w*\b", lambda m: str(constants.get(m.group(0), m.group(0))), text)
	if not re.fullmatch(r"[0-9a-fA-Fx+*/() <^|&~\-]+", text):
		sys.exit("mksets: not a number: " + text)
	return int(eval(text.replace("/", "//")))


def ratio(text, constants={}):
	"""A number with a fraction, or a sum of them: 1.0, -8.0/256"""
	text = re.sub(r"\b[A-Z_]\w*\b", lambda m: str(constants.get(m.group(0), m.group(0))), text).replace("(float)", "")
	if not re.fullmatch(r"[0-9a-fx.+*/() \-]+", text):
		sys.exit("mksets: not a number: " + text)
	return float(eval(text))


def text_of(argument):
	"""A string argument: literals side by side, or a DEF_STR. (A board that MAME has as a device puts its name before its tags.)"""
	m = re.fullmatch(r"DEF_STR\(\s*(\w+)\s*\)", argument)
	if m:
		word = m.group(1)
		coins = re.fullmatch(r"(\d+)C_(\d+)C", word)
		if coins:
			a, b = coins.groups()
			return "%s Coin%s / %s Credit%s" % (a, "s" * (a != "1"), b, "s" * (b != "1"))
		return word.replace("_", " ")
	return "".join(re.findall(r'"((?:\\.|[^"\\])*)"', argument)).removeprefix("mainpcb:")


class Pool:
	"""Lists that sets share: the same list is stored once."""
	def __init__(self):
		self.items, self.known = [], {}

	def add(self, rows):
		key = tuple(rows)
		if key not in self.known:
			self.known[key] = len(self.items)
			self.items += rows
		return self.known[key]


class Strings:
	def __init__(self, *first):
		self.items = list(first)

	def add(self, text):
		if text not in self.items:
			self.items.append(text)
		return self.items.index(text)


tags, strings = Strings(), Strings("")
roms, settings, fields, ports = Pool(), Pool(), Pool(), Pool()


def hash_of(argument):
	m = re.search(r"CRC\s*\(\s*([0-9a-fA-F]+)\s*\)", argument)
	flags = [f for f, word in (("NODUMP", "NO_DUMP"), ("BADDUMP", "BAD_DUMP")) if word in argument]
	if not m and "NODUMP" not in flags:
		sys.exit("mksets.py: no checksum in %r" % argument)
	return int(m.group(1), 16) if m else 0, ["ARC_ROM_" + f for f in flags]


def memories(body, macros, constants):
	"""A set's memories: (tag, size, fill, optional, its rows in arcRoms, inverted)."""
	out, rows, last, seen = [], None, None, 0

	def value(text):
		return number(text, constants)

	listed = list(calls(body, macros))
	choices = {text_of(args[1]): value(args[0]) for name, args in listed if name == "ROM_SYSTEM_BIOS"}
	chosen = next((choices[text_of(args[0])] for name, args in listed if name == "ROM_DEFAULT_BIOS"), min(choices.values(), default=0))
	for name, args in listed:
		if name in ("ROM_REGION", "ROM_REGION16_BE", "ROM_REGION16_LE", "ROM_REGION32_BE", "ROM_REGION32_LE", "ROM_REGION64_BE"):
			tag, rows = text_of(args[1]), []
			out.append([tag, value(args[0]), 255 if "ERASEFF" in args[2] else 0, bool(OPTIONAL.search(tag)), rows, "INVERT" in args[2]])
		elif name == "DISK_REGION":
			rows = []
			out.append([text_of(args[0]), 0, 0, False, rows, False])
		elif name in ("DISK_IMAGE", "DISK_IMAGE_READONLY"):
			check = re.search(r"SHA1\((\w{8})", args[2])
			rows.append([int(check.group(1), 16) if check else 0, strings.add(text_of(args[0])), 0, 0, 0, "DISC", 1, 0, "0" if check else "ARC_ROM_NODUMP"])
		elif name in LOADS or name == "ROMX_LOAD":
			group, swap, skip = LOADS[name] if name in LOADS else (1, False, 0)
			half, ours = name[13:] if "_NIB_" in name else None, True
			for flag in re.split(r"\s*\|\s*", args[4]) if name == "ROMX_LOAD" else ():
				if re.match(r"ROM_SKIP\(", flag):
					skip = value(flag[9:-1])
				elif re.match(r"ROM_GROUPSIZE\(", flag):
					group = value(flag[14:-1])
				elif flag in ("ROM_GROUPBYTE", "ROM_GROUPWORD", "ROM_GROUPDWORD"):
					group = {"ROM_GROUPBYTE": 1, "ROM_GROUPWORD": 2, "ROM_GROUPDWORD": 4}[flag]
				elif flag == "ROM_REVERSE":
					swap = True
				elif flag in ("ROM_SHIFT_NIBBLE_HI", "ROM_SHIFT_NIBBLE_LO"):
					half = {"HI": "HIGH", "LO": "LOW"}[flag[-2:]]
				elif re.match(r"ROM_BIOS\(", flag):  # one of several system programs: a set has the one that MAME starts with
					ours = value(flag[9:-1]) == chosen
				elif flag != "ROM_NIBBLE":
					sys.exit("mksets: a way to load a file it doesn't know: " + flag)
			check, flags = hash_of(args[3])
			last = [check, crc(text_of(args[0])), value(args[1]), value(args[2]), value(args[2]), "LOAD", group, skip,
				"|".join((["ARC_ROM_SWAP"] if swap else []) + (["ARC_ROM_" + half] if half else []) + flags) or "0"]
			if not ours:
				last = None
				continue
			rows.append(last)
			seen = last[4]
		elif name in ("ROM_CONTINUE", "ROM_RELOAD", "ROM_IGNORE"):
			if last is None:
				continue  # (of a choice that isn't taken)
			at, length = (0, value(args[0])) if name == "ROM_IGNORE" else (value(args[0]), value(args[1]))
			rows.append([0, 0, at, length, 0, name[4:]] + last[6:])
			seen = length if name == "ROM_RELOAD" else seen + length  # (which begins the file again)
			last[4] = max(last[4], seen)  # the file is as long as what is read or passed over in all
		elif name == "ROM_FILL":
			rows.append([value(args[2]), 0, value(args[0]), value(args[1]), 0, "FILL", 1, 0, "0"])
		elif name in DS5002:
			rows.append([value(args[0]), 0, DS5002[name], 1, 0, "FILL", 1, 0, "0"])
		elif name == "ROM_COPY":
			rows.append([value(args[1]), crc(text_of(args[0])), value(args[2]), value(args[3]), 0, "COPY", 1, 0, "0"])
		elif name not in ("CRC", "SHA1", "BAD_DUMP", "NO_DUMP", "ROM_SYSTEM_BIOS", "ROM_DEFAULT_BIOS"):
			sys.exit("mksets: a ROM macro it doesn't know: " + name)
	return out


def ports_of(name, blocks, constants, have=None):
	"""A cabinet's ports by tag, each a list of fields, following the lists it builds on. A list may only change one named before it: have."""
	have, port, dip = have or {}, None, None
	level = {"IP_ACTIVE_LOW": True, "IP_ACTIVE_HIGH": False}

	def put(mask, rest, kind, number_=0, label=""):
		nonlocal dip
		have[port].append(dict(mask=mask, value=rest & mask, kind=kind, player=0, number=number_, name=label, settings=[]))
		dip = have[port][-1]

	def rest_of(mask, text):
		return (mask if level[text] else 0) if text in level else number(text, constants)

	target = None  # what a PORT_CONDITION applies to: a field or one of its settings
	for macro, args in calls(*blocks[name]):
		if macro == "PORT_INCLUDE":
			have = ports_of(args[0], blocks, constants, have)
		elif macro in ("PORT_START", "PORT_MODIFY"):
			port = text_of(args[0])
			if not port:
				sys.exit("mksets: a port without a name: " + args[0])
			if macro == "PORT_START":
				have[port] = []
		elif macro == "PORT_BIT":
			mask, word = number(args[0], constants), args[2].replace("IPT_", "").replace("JOYSTICKLEFT", "JOYSTICK")
			word = "UNUSED" if AT_REST.match(word) else word
			word = LIKE.get(word, word)
			is_players = word == "START"  # (a start button by its player, as consoles have them)
			word = "START1" if is_players else word
			m = re.fullmatch(r"(BUTTON|START|COIN|SERVICE)(\d+)", word)
			key = word[8:] if word.startswith("MAHJONG_") else None
			if not m and word not in KINDS and word not in AXES and key not in MAHJONG and word not in PANEL and word not in CLERK and word != "OTHER":
				sys.exit("mksets: a kind of input it doesn't know: " + word)
			if word in AXES:
				kind, axis = AXES[word]
				put(mask, rest_of(mask, args[1]), kind, axis)
				if kind in ("STICK", "GUN"):
					dip["settings"] = [dict(value=0, name=""), dict(value=mask // (mask & -mask), name="")]
			elif key:
				put(mask, rest_of(mask, args[1]), "KEY", MAHJONG.index(key))
			elif word in PANEL or word in CLERK or word == "OTHER":
				put(mask, rest_of(mask, args[1]), "PANEL" if word in PANEL else "CLERK" if word in CLERK else word, 0, PANEL.get(word) or CLERK.get(word) or "")
			else:
				put(mask, rest_of(mask, args[1]), m.group(1) if m else KINDS[word], int(m.group(2)) if m else 0)
				dip["idle"] = args[2] in ("IPT_UNUSED", "IPT_UNKNOWN")
				dip["upright"] = word == "POSITIONAL_V"
			target = dip
			if m and m.group(1) in ("START", "COIN"):
				dip["player"] = int(m.group(2)) - 1
			dip["players"] = is_players
			dip["bill"] = args[2] == "IPT_BILL1"
		elif macro == "PORT_PLAYER":
			dip["player"] = number(args[0], constants) - 1
			dip["number"] = dip["player"] + 1 if dip.get("players") else dip["number"]
		elif macro == "PORT_NAME":
			dip["name"] = re.sub(r"^P\d |^subpcb:", "", text_of(args[0]))
		elif macro == "PORT_COCKTAIL":  # (the other side of a table's; its starts are for one player and two as well)
			dip["player"] = 1 if dip["kind"] != "START" else dip["player"]
		elif macro == "PORT_TOGGLE":
			dip["stays"] = STAYS if dip["kind"] == "BUTTON" else 0
		elif macro == "PORT_IMPULSE" and dip["kind"] in ("COIN", "BUTTON", "START", "SERVICE"):
			dip["stays"] = int(args[0])
		elif macro in ("PORT_READ_LINE_MEMBER", "PORT_READ_LINE_DEVICE_MEMBER", "PORT_CUSTOM_MEMBER") and dip["kind"] == "DEVICE":  # (who answers it)
			who = re.search(r"::(\w+(?:<[^<>]*>)?)\s*\)*$", args[-1])
			dip["name"] = "%s%s" % (text_of(args[0]) + ":" if len(args) > 1 and args[0].startswith('"') else "", who.group(1)) if who else ""
		elif macro == "PORT_CROSSHAIR" and dip["kind"] in ("STICK", "GUN"):  # (a stick with one is a gun)
			dip["kind"], dip["scale"], dip["above"] = "GUN", ratio(args[1], constants), ratio(args[2], constants)
			dip["number"] |= UNSEEN
		elif macro == "PORT_REVERSE" and dip["kind"] in ("STICK", "TRACK", "GUN", "DIAL"):
			dip["number"] |= REVERSE
		elif macro == "PORT_RESET" and dip["kind"] in ("TRACK", "DIAL"):
			dip["number"] |= STEP
		elif macro in ("PORT_WRAPS", "PORT_INVERT", "PORT_REVERSE") and dip["kind"] == "POSITION":
			dip[macro] = True
		elif macro == "PORT_MINMAX" and dip and dip["kind"] in ("STICK", "GUN"):
			dip["settings"] = [dict(value=number(a, constants), name="") for a in args]
		elif macro == "PORT_CROSSHAIR" and dip["kind"] == "POSITION":
			dip["scale"], dip["above"] = ratio(args[1], constants), ratio(args[2], constants)
		elif macro == "PORT_POSITIONS":
			dip["number"], dip["place"] = int(args[0]), dip["value"]
		elif macro == "PORT_REMAP_TABLE" and dip["kind"] == "POSITION":  # what each position reads as, from the one at rest on
			name_, _, from_ = args[0].partition("+")  # (some start further on in a table)
			table = [number(v, constants) for v in constants[name_.strip()][int(from_ or 0):]]
			table = table[:dip.get("number", len(table))]
			at, step = dip["value"] // (dip["mask"] & -dip["mask"]), dip["mask"] & -dip["mask"]
			first = at % len(table)  # (its value at rest is which position that is, not what it reads as)
			dip["value"] = table[first] * step & dip["mask"]
			dip["settings"] = [dict(value=v, name="") for v in table[first:] + table[:first]]
		elif macro in ("PORT_DIPNAME", "PORT_CONFNAME"):
			mask = number(args[0], constants)
			put(mask, number(args[1], constants), "DIP", 0, text_of(args[2]))
			target = dip
		elif macro in ("PORT_SPECIAL_ONOFF", "PORT_SPECIAL_ONOFF_DIPLOC"):
			mask, off = number(args[0], constants), number(args[1], constants)
			put(mask, off, "DIP", 0, text_of("DEF_STR(%s)" % args[2]))
			dip["settings"] = [dict(value=off & mask, name=text_of("DEF_STR(Off)")), dict(value=~off & mask, name=text_of("DEF_STR(On)"))]
			target = dip
		elif macro in ("PORT_DIPSETTING", "PORT_CONFSETTING"):
			target = dict(value=number(args[0], constants), name=text_of(args[1]))
			dip["settings"].append(target)
		elif macro in ("PORT_DIPUNUSED", "PORT_DIPUNKNOWN", "PORT_DIPUNUSED_DIPLOC", "PORT_DIPUNKNOWN_DIPLOC"):
			mask = number(args[0], constants)
			put(mask, rest_of(mask, args[1]), "FIXED")
			target = dip
		elif macro in ("PORT_SERVICE", "PORT_SERVICE_NO_TOGGLE", "PORT_SERVICE_DIPLOC"):
			mask = number(args[0], constants)
			put(mask, rest_of(mask, args[1]), "TEST")
			target = dip
		elif macro == "PORT_4WAY":
			dip["four"] = True
		elif macro == "PORT_CONDITION":
			target["when"] = (text_of(args[0]), number(args[1], constants), args[2], number(args[3], constants))
		elif macro not in ("PORT_16WAY", "PORT_8WAY", "PORT_2WAY", "PORT_CROSSHAIR", "PORT_CODE", "PORT_DIPLOCATION", "PORT_SENSITIVITY", "PORT_KEYDELTA", "PORT_CENTERDELTA",
				"PORT_CODE_DEC", "PORT_CODE_INC", "PORT_WRITE_LINE_DEVICE_MEMBER", "PORT_WRITE_LINE_MEMBER", "PORT_READ_LINE_DEVICE_MEMBER", "PORT_READ_LINE_MEMBER", "PORT_REMAP_TABLE",
				"PORT_ADJUSTER", "PORT_IMPULSE", "PORT_WRAPS", "PORT_REVERSE", "PORT_RESET", "PORT_MINMAX", "PORT_INVERT", "PORT_FULL_TURN_COUNT", "PORT_CUSTOM_MEMBER",
				"PORT_CHANGED_MEMBER", "DEF_STR", "FUNC"):
			sys.exit("mksets: a port macro it doesn't know: " + macro)
	return have


def settled(have):
	"""A field takes the place of an earlier one that has a bit of its own, unless they hang on another switch in different ways. Of one that is unused or
	unknown it takes only those bits, and the others stay (emu/ioport.cpp's insert_field)."""
	for tag, all_ in have.items():
		kept = []
		for new in all_:
			left = []
			for f in kept:
				if not f["mask"] & new["mask"] or (f.get("when") and new.get("when") and f["when"] != new["when"]):
					left.append(f)
				elif f.get("idle") and f["mask"] & ~new["mask"]:
					left.append(dict(f, mask=f["mask"] & ~new["mask"], value=f["value"] & ~new["mask"]))
			kept = left + [new]
		have[tag] = kept
	return have


def as_delivered(have):
	"""Fields and settings that hang on another switch, kept as they are with the switches as delivered."""
	def holds(when):
		tag, mask, how, value = when
		rest = sum(f["value"] for f in have.get(tag, []) if not f.get("when")) & mask
		return {"EQUALS": rest == value, "NOTEQUALS": rest != value, "GREATERTHAN": rest > value, "NOTGREATERTHAN": rest <= value,
			"LESSTHAN": rest < value, "NOTLESSTHAN": rest >= value}[how]

	for tag in have:
		have[tag] = [f for f in have[tag] if not f.get("when") or holds(f["when"])]
		for f in have[tag]:
			f["settings"] = [s for s in f["settings"] if not s.get("when") or holds(s["when"])]
	return have


def at_rest(f):
	"""A lever or pedal where MAME has it untouched (emu/ioport.cpp's analog_field): a pedal at its least, or its most if it's reversed, and a lever
	that its list puts at one end halfway."""
	step = f["mask"] & -f["mask"]
	least, most = (s["value"] for s in f["settings"])
	if f["number"] & ~REVERSE >= 3:
		return dict(f, value=(most if f["number"] & REVERSE else least) * step, number=f["number"] & ~REVERSE)
	return dict(f, value=(least + (most - least + 1) // 2) * step) if f["value"] // step in (least, most) else f


def numbered(have, others):
	"""The keys that MAME has kinds of their own for, as buttons and service switches: the next numbers that are free. others: OTHERS_ARE_BUTTONS"""
	all_ = [f for list_ in have.values() for f in list_]
	for f in all_:
		if f["kind"] == "OTHER":
			f["kind"] = "PANEL" if others and f["name"] else "FIXED"
		if f["kind"] in ("PANEL", "CLERK"):
			f["kind"] = "BUTTON" if f["kind"] == "PANEL" else "SERVICE"
			f["number"] = 1 + max(g["number"] for g in all_ if g["kind"] == f["kind"] and g["player"] == f["player"])
	return have


def billed(have):
	"""Where a cabinet has a second coin slot, its reader for banknotes is the slot behind the last one."""
	coins = [f for list_ in have.values() for f in list_ if f["kind"] == "COIN"]
	slots = [f["number"] for f in coins if not f.get("bill")]
	for f in coins:
		if f.get("bill") and 2 in slots:
			f["number"], f["player"] = max(slots) + 1, max(slots)
	return have


def cabinet(name, blocks, constants, others):
	"""A cabinet's rows in arcPorts."""
	rows = []
	have = numbered(as_delivered(settled(billed(ports_of(name, blocks, constants)))), others)
	levers = [f["player"] for list_ in have.values() for f in list_ if f.get("upright")]
	for tag, list_ in have.items():
		if tag == NOT_WIRED:
			continue
		out = []
		for f in list_:
			if name in GUN_CABINETS and f["kind"] == "STICK" and f["number"] & ~REVERSE < 2:
				f["kind"] = "GUN"
			if f.get("upright") and levers.count(f["player"]) > 1:  # (several levers that one player moves up and down: there is no stick for each, so they rest halfway)
				half = f["settings"][f["number"] // 2]["value"] if f["settings"] else f["number"] // 2
				f = dict(f, kind="FIXED", value=half * (f["mask"] & -f["mask"]) & f["mask"], settings=[], number=0)
			if f["kind"] == "POSITION" and not f.get("PORT_WRAPS"):  # a handle that doesn't go round: a lever, or a gun. (The board knows what a place reads as.)
				sighted = "scale" in f
				places = f["number"] if "place" in f else f["mask"] // (f["mask"] & -f["mask"]) + 1
				f = dict(f, kind="GUN" if sighted else "STICK", value=f.get("place", f["value"]), settings=[dict(value=v, name="") for v in (0, places - 1)],
					number=UNSEEN if sighted else int(f["upright"]) | (REVERSE if f.get("PORT_REVERSE") else 0))
			if f["kind"] == "GUN":  # what it reads at the picture's left or top edge, and at the other
				ends = [s["value"] for s in f["settings"]][::-1 if f["number"] & REVERSE else 1]
				off, size = round(f.get("above", 0) * (ends[1] - ends[0])), abs(f.get("scale", 1))
				if size not in (0, 1):  # (the picture shows less than all that it can read, or more)
					ends[1] = ends[0] + round((ends[1] - ends[0]) / size)
					off = round(off / size)
				f = dict(f, number=f["number"] & ~REVERSE, settings=[dict(value=e - off & 0xFFFFFFFF, name="") for e in ends])
			if f["kind"] == "STICK":
				f = at_rest(f)
			if f["kind"] == "POSITION":
				most = f["mask"] // (f["mask"] & -f["mask"])
				reads = [s["value"] for s in f["settings"]] or list(range(f["number"]))
				reads = [v ^ most for v in reads] if f.get("PORT_INVERT") else reads
				reads = reads[:1] + reads[:0:-1] if f.get("PORT_REVERSE") else reads
				if f["settings"] or reads != list(range(most + 1)):
					f = dict(f, settings=[dict(value=v, name="") for v in reads])
			if len(f["settings"]) > 255:  # (a knob inside the cabinet that is set once: as it was delivered)
				f = dict(f, kind="FIXED", name="", settings=[], number=0)
			choices = [(s["value"], strings.add(s["name"])) for s in f["settings"]]
			first = settings.add(choices) if choices else int(f.get("stays", False))
			out.append((f["mask"], f["value"], strings.add(f["name"]), first, len(choices), f["kind"], f["player"], f["number"]))
		rows.append((strings.add(tag), fields.add(out), len(out)))
	# (a 4-way stick is one whose directions all say so, at a cabinet that has no other)
	ways = [bool(f.get("four")) for list_ in have.values() for f in list_ if re.fullmatch("(UP|DOWN|LEFT|RIGHT)2?", f["kind"])]
	return ports.add(rows), len(rows), bool(ways) and all(ways)


def quoted(text):
	return '"%s"' % text


def altered_sets(text):
	"""The sets of src/altered.txt: (what its first line says, its other lines as words)"""
	out = []
	for line in text.split("\n"):
		if not line.strip() or line.startswith("#"):
			continue
		if line[0] != "\t":
			words = [w.strip() for w in line.split("|")]
			if len(words) not in (6, 7):
				sys.exit("mksets: %s: not a set's first line: %s" % (ALTERED, line))
			more = dict(w.split("=", 1) for w in words[6].split()) if len(words) == 7 else {}
			if set(more) - {"machine", "board", "init", "inputs", "turn", "named", "flags"}:
				sys.exit("mksets: %s: something it doesn't know: %s" % (ALTERED, line))
			out.append((dict(zip(("name", "title", "maker", "year", "parent", "like"), words)) | {"more": more}, []))
		else:
			out[-1][1].append([w.replace("%20", " ") for w in line.split()])
	return out


def altered_rows(name, lines, held):
	"""A set's memories from those of the one that it is like, held (tag: [size, fill, optional, inverted, rows]), and the lines on what it has otherwise."""
	def wrong(words):
		sys.exit("mksets: %s: %s: %s" % (ALTERED, name, " ".join(words)))

	rows, last, used = None, None, set()
	for words in lines:
		what, rest = words[0], words[1:]
		if what == "region":
			size, more = int(rest[1], 0), rest[2:]
			if set(more) - {"ff", "invert"}:
				wrong(words)
			rows = []
			held[rest[0]] = [size, 255 if "ff" in more else 0, 0, int("invert" in more), rows]
		elif what == "larger":  # TAG SIZE: with what it has, and what follows
			rest[0] in held or wrong(words)
			held[rest[0]][0], rows = int(rest[1], 0), held[rest[0]][4]
		elif what == "drop":  # FILE… that it does without
			for held_ in held.values():
				held_[4][:] = [row for row in held_[4] if row[1] not in [crc(f) for f in rest] or row[5] != "LOAD"]
		elif what == "without":
			held.pop(rest[0], None) or wrong(words)
		elif what == "load":  # OFFSET LENGTH NAME CRC and how it is spread
			more = dict(w.split("=") if "=" in w else (w, "1") for w in rest[4:])
			if set(more) - {"group", "skip", "swap", "high", "low", "xor", "size"}:
				wrong(words)
			length = int(rest[1], 0)
			last = [int(rest[3], 16), crc(rest[2]), int(rest[0], 0), length, int(more.get("size", str(length)), 0), "LOAD", int(more.get("group", 1)), int(more.get("skip", 0)),
				"|".join("ARC_ROM_" + w.upper() for w in ("swap", "high", "low", "xor") if w in more) or "0"]
			rows.append(tuple(last))
		elif what in ("continue", "reload", "ignore"):
			at, length = (0, int(rest[0], 0)) if what == "ignore" else (int(rest[0], 0), int(rest[1], 0))
			rows.append((0, 0, at, length, 0, what.upper()) + tuple(last[6:]))
		elif what == "fill":
			rows.append((int(rest[2], 0), 0, int(rest[0], 0), int(rest[1], 0), 0, "FILL", 1, 0, "0"))
		elif what == "copy":  # TAG FROM TO LENGTH
			rows.append((int(rest[1], 0), crc(rest[0]), int(rest[2], 0), int(rest[3], 0), 0, "COPY", 1, 0, "0"))
		elif len(rest) >= 3 and rest[1] == "for":  # NAME CRC for OLD, or for REGION:OLD
			found = 0
			for old in rest[2:]:
				region, _, file = old.rpartition(":")
				for tag, held_ in held.items():
					for i, row in enumerate(held_[4]):
						if row[5] == "LOAD" and row[1] == crc(file) and region in ("", tag) and (tag, i) not in used:
							flags = [f for f in row[8].split("|") if f not in ("0", "ARC_ROM_NODUMP", "ARC_ROM_BADDUMP")]
							held_[4][i] = (int(rest[0], 16), crc(what)) + row[2:8] + ("|".join(flags) or "0",)
							used.add((tag, i))
							found += 1
			found or wrong(words)
		else:
			wrong(words)
	return held


def main():
	if len(sys.argv) != 2:
		sys.exit(__doc__)
	sets, regions, cabinets, cabinet_rows = read(sys.argv[1])
	index = {s["name"]: i for i, s in enumerate(sets)}
	likes = []
	for first, lines in altered_sets(open(ALTERED, encoding="utf-8").read()):
		name, more = first["name"], first["more"]
		if name in index:
			sys.exit("mksets: %s: %s is in the list already" % (ALTERED, name))
		for other in [first["like"], more.get("inputs", first["like"])] + [first["parent"]] * (first["parent"] != "0"):
			if other not in index:
				sys.exit("mksets: %s: %s: no set %s" % (ALTERED, name, other))
		like = sets[index[first["like"]]]
		held = {tags.items[tag]: [size, fill, optional, inverted, roms.items[at:at + count]] for size, at, count, tag, fill, optional, inverted in
			regions.items[like["first"]:like["first"] + like["regions"]]}
		rows = [(size, roms.add([tuple(r) for r in list_]), len(list_), tags.add(tag), fill, optional, inverted)
			for tag, (size, fill, optional, inverted, list_) in altered_rows(name, lines, held).items()]
		marks = [m for m in like["flags"].split("|") if m not in ("0", "ARC_SET_NOT_WORKING", "ARC_SET_NOT_MAMES")] + ["ARC_SET_NOT_MAMES"]
		marks += ["ARC_SET_" + f for f in more.get("flags", "").split(",") if f]
		index[name] = len(sets)
		likes.append((len(sets), more.get("named", first["like"])))
		sets.append(like | dict(name=name, title=first["title"].replace("\\", "\\\\").replace('"', '\\"'), maker=first["maker"].replace('"', '\\"'), parent=first["parent"],
			machine=more.get("machine", like["machine"]), board=more.get("board", like["board"]), init=more.get("init", like["init"]), turn=int(more.get("turn", like["turn"])),
			first=regions.add(rows), regions=len(rows), year=int(re.sub(r"\D", "0", first["year"][:4]) or 0),
			inputs=sets[index[more["inputs"]]]["inputs"] if "inputs" in more else like["inputs"], flags="|".join(marks)))
	written(sets, regions, cabinet_rows, [(at, index[name] if name in index else sys.exit("mksets: %s: no set %s" % (ALTERED, name))) for at, name in likes])


def read(source):
	"""MAME's sets: them, the pool of their memories, and the cabinets"""
	sets, regions, cabinets, cabinet_rows = [], Pool(), {}, []
	for board, files in DRIVERS:
		for path in files:
			text = compiled(without_comments(open("%s/%s" % (source, path), encoding="utf-8").read()))
			macros, common = {}, {}
			for shared in SHARED:  # (what drivers of one family have in common)
				header = without_comments(open("%s/%s" % (source, shared), encoding="utf-8").read())
				macros |= macros_of(header)
				for m in re.finditer(r"^#define[ \t]+(\w+)[ \t]+(\([\w +*\-]+\)|\w+)[ \t]*$", header, re.M):  # numbers, and sums of those before them
					if all(re.fullmatch(r"0x[0-9a-fA-F]+|\d+", w) or w in common for w in re.findall(r"\w+", m.group(2))):
						common[m.group(1)] = "(%s)" % re.sub(r"[A-Za-z_]\w*", lambda w: common.get(w.group(0), w.group(0)), m.group(2).replace("0x", "0X")).replace("0X", "0x")
			macros |= macros_of(text, macros)
			constants = common | {m.group(1): m.group(2) for m in re.finditer(r"^[ \t]*#[ \t]*define[ \t]+(\w+)[ \t]+(0x[0-9a-fA-F]+|\d+|\(\d+\))[ \t]*$", text, re.M)}
			for m in re.finditer(r"\bioport_value\s+(\w+)\[\d*\]\s*=\s*\{([^}]*)\}", text):
				constants[m.group(1)] = [v for v in map(str.strip, m.group(2).split(",")) if v]
			body = re.sub(r"^[ \t]*#(?:[^\n]*\\\n)*[^\n]*", "", text, flags=re.M)
			lists = {m.group(1): m.group(2) for m in re.finditer(r"ROM_START\s*\(\s*(\w+)\s*\)(.*?)\bROM_END\b", body, re.S)}
			blocks = {}
			for shared in SHARED_INPUTS + MORE_INPUTS.get(path, []) + [None]:  # (each file's lists with its own macros)
				listing = without_comments(open("%s/%s" % (source, shared), encoding="utf-8").read()) if shared else body
				theirs = macros | macros_of(listing, macros) if shared else macros
				blocks |= {m.group(1): (m.group(2) + OUR_INPUTS.get((path, m.group(1)), ""), theirs) for m in re.finditer(r"INPUT_PORTS_START\s*\(\s*(\w+)\s*\)(.*?)\bINPUT_PORTS_END\b", listing, re.S)}
			for m in re.finditer(r"^[ \t]*(GAMEL?|CONS)\(", body, re.M):  # (some stand after a comment)
				a, _ = arguments(body, m.end())
				if m.group(1) != "CONS":
					year, name, parent, machine, inputs, _, init, turn, maker, title, flags = a[:11]
				else:
					year, name, parent, _, machine, inputs, _, init, maker, title, flags = a
					turn = "ROT0"
				if (path, machine) in NOT_OURS:
					continue
				inputs = DEVICE_INPUTS.get((path, machine), inputs)
				if (path, inputs) not in cabinets:  # (a file's names for them are its own)
					cabinets[path, inputs] = len(cabinet_rows)
					cabinet_rows.append(cabinet(inputs, blocks, constants, path in OTHERS_ARE_BUTTONS))
				rows = []
				for tag, size, fill, optional, list_, inverted in memories(lists[name], macros, constants):
					rows.append((size, roms.add([tuple(r) for r in list_]), len(list_), tags.add(tag), fill, int(optional), int(inverted)))
				marks = [w for w, word in (("NOT_WORKING", "MACHINE_NOT_WORKING"), ("IMPERFECT", "MACHINE_IMPERFECT_GRAPHICS")) if word in flags]
				marks += ["FOUR_WAYS"] if cabinet_rows[cabinets[path, inputs]][2] else []
				sets.append(dict(name=name, title=text_of(title), maker=text_of(maker), machine=machine,
					init="" if init == "empty_init" else init.replace("init_", ""), first=regions.add(rows), regions=len(rows), parent=parent,
					year=int(re.sub(r"\D", "0", year)) if "?" not in year else 0, inputs=cabinets[path, inputs], board=OTHER_BOARD.get((path, machine), board), turn=ROTATIONS[turn],
					flags="|".join("ARC_SET_" + w for w in marks) or "0"))
	return sets, regions, cabinets, cabinet_rows


def written(sets, regions, cabinet_rows, likes):
	"""src/sets.inc on the standard output"""
	index = {s["name"]: i for i, s in enumerate(sets)}
	if len(index) != len(sets):
		names = [s["name"] for s in sets]
		sys.exit("mksets: sets that are in the list twice: " + " ".join(sorted({n for n in names if names.count(n) > 1})))
	for what, values, most in (  # what src/sets.h has room for
			("names of memories", [len(tags.items)], 0xffff), ("strings", [len(strings.items)], 0xffff), ("switches' settings", [len(settings.items)], 0xffff),
			("ports", [len(ports.items)], 0xffff), ("cabinets", [len(cabinet_rows)], 0xffff), ("sets", [len(sets)], 0x7fff), ("boards", [len(DRIVERS)], 0xffff),
			("a memory's files", [r[2] for r in regions.items], 0xffff), ("a set's memories", [s["regions"] for s in sets], 255),
			("a switch's settings", [f[4] for f in fields.items], 255), ("a port's fields", [p[2] for p in ports.items], 255),
			("a cabinet's ports", [c[1] for c in cabinet_rows], 255)):
		if max(values) > most:
			sys.exit("mksets: %s: %d, and src/sets.h has room for %d" % (what, max(values), most))

	print("// Made by tools/mksets.py from MAME %s's lists. Change the tool, not this." % MAME)
	print("\nconst char* const arcTags[] = {%s};" % ", ".join(map(quoted, tags.items)))
	print("\nconst struct ArcRom arcRoms[] = {")
	for check, name, offset, length, size, op, group, skip, flags in roms.items:
		print("\t{0x%08x, 0x%08x, 0x%06x, 0x%06x, 0x%06x, ARC_ROM_%s, %d, %d, %s}," % (check, name, offset, length, size, op, group, skip, flags))
	print("};\n\nconst struct ArcRegion arcRegions[] = {")
	for row in regions.items:
		print("\t{0x%06x, %d, %d, %d, %d, %d, %d}," % row)
	print("};\n\nconst char* const arcStrings[] = {\n\t%s\n};" % ",\n\t".join(map(quoted, strings.items)))
	print("\nconst struct ArcSetting arcSettings[] = {")
	for value, name in settings.items:
		print("\t{0x%02x, %d}," % (value, name))
	print("};\n\nconst struct ArcField arcFields[] = {")
	for mask, value, name, first, count, kind, player, number_ in fields.items:
		print("\t{0x%04x, 0x%04x, %d, %d, %d, ARC_FIELD_%s, %d, %d}," % (mask, value, name, first, count, kind, player, number_))
	print("};\n\nconst struct ArcPort arcPorts[] = {")
	for row in ports.items:
		print("\t{%d, %d, %d}," % row)
	print("};\n\nconst struct ArcInputList arcInputs[] = {")
	for row in cabinet_rows:
		print("\t{%d, %d}," % row[:2])
	print("};\n\nconst struct ArcSet arcSets[] = {")
	for s in sets:
		print("\t{%s, %s, %s, %s, %s, %s, %d, %d, %d, %d, ARC_BOARD_%s, %d, %d, %s}," % (quoted(s["name"]), quoted(s["title"]), quoted(s["maker"]),
			quoted(s["machine"]), quoted(s["init"]), quoted("" if s["parent"] == "0" or s["parent"] in index else s["parent"]), s["first"],
			index.get(s["parent"], -1), s["year"], s["inputs"], s["board"], s["regions"], s["turn"], s["flags"]))
	print("};\n\nconst int arcSetCount = %d;" % len(sets))
	print("\nstatic const struct { int16_t set, like; } altered[] = {  // whose board a set has that MAME doesn't know")
	for row in likes:
		print("\t{%d, %d}," % row)
	print("};")
	print("mksets: %d sets, %d memories, %d files, %d cabinets" % (len(sets), len(regions.items), len(roms.items), len(cabinet_rows)), file=sys.stderr)


if __name__ == "__main__":
	main()

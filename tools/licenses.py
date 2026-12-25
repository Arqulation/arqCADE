#!/usr/bin/env python3
"""Lists the MAME files that arqCADE's sources are after, with their copyright holders, for LICENSES.

    python3 tools/licenses.py /path/to/mame       (from the repo's folder)

Every source names its MAME files in its first comment. This looks each up in MAME's tree, reads its license and holders from its own
first lines, and rewrites the lists in LICENSES/*-MAME.txt, one for each license; what follows a list there stays. A name that MAME's
tree lacks, or a holder that the source leaves out, stops it, so that nobody is forgotten quietly.
"""

import glob
import os
import re
import sys

def drivers():
	"""The files that tools/mksets.py makes the sets from: the third part of every board's line"""
	lines = "".join(open(p, encoding="utf-8").read() for p in sorted(glob.glob("src/*/boards.inc")))
	return ["src/mame/" + f for files in re.findall(r'^ARC_BOARD\(\w+, \w+, "(.*)"\)', lines, re.M) for f in files.split()]

ROOT = sys.argv[1] + "/src"
FILES = {"BSD-3-Clause": "LICENSES/BSD-3-Clause-MAME.txt", "GPL-2.0+": "LICENSES/GPL-2.0-or-later-MAME.txt",
	"LGPL-2.1+": "LICENSES/LGPL-2.1-or-later-MAME.txt", "CC0-1.0": "LICENSES/CC0-1.0-MAME.txt"}
END = "\n---- The end of the list ----\n"
# What a source's own comment doesn't say
ALSO = {"src/sets": ("made from its lists by tools/mksets.py", drivers()),
	"src/capcom/cps1-games": ("made from its lists by tools/mkcps1.py", ["src/mame/capcom/cps1.cpp", "src/mame/capcom/cps1_v.cpp"]),
	"src/capcom/cpsvideo": ("docs/cpsvideo.md says which parts", ["src/mame/capcom/cps1_v.cpp"]),
	"src/capcom/cpsraster": ("", ["src/mame/capcom/cps1.cpp"])}

index = {}
for tree in ("mame", "devices", "emu", "lib/util"):
	for folder, _, names in os.walk(ROOT + "/" + tree):
		for name in names:
			index.setdefault(name, []).append("src/" + os.path.relpath(os.path.join(folder, name), ROOT))

def look(name, near, path):
	"""A name as a comment has it, perhaps with some of its folders; without any it is in the folder of the one before it."""
	found = [p for p in index.get(os.path.basename(name), []) if ("/" + p).endswith("/" + name)]
	if len(found) > 1 and near:
		found = [p for p in found if os.path.dirname(p) == near] or found
	if len(found) != 1:
		sys.exit("%s: %s is %s in MAME" % (path, name, " and ".join(found) or "nowhere"))
	return found[0]

def said(path):
	"""What a MAME file says of itself: its license and its holders."""
	head = open(sys.argv[1] + "/" + path, encoding="utf-8", errors="replace").read(800)
	return re.search(r"license\s*:\s*(\S+)", head).group(1), re.search(r"copyright-holders[ \t]*:[ \t]*(.*)", head).group(1).strip().rstrip(",.")

parts, missing = {}, []
ours = {os.path.basename(p) for p in glob.glob("src/**/*", recursive=True)}
for path in sorted(glob.glob("src/**/*.[ch]", recursive=True) + glob.glob("src/**/*.inc", recursive=True)):
	head = re.split(r"^(?:#|static |const |enum )", open(path, encoding="utf-8").read(6000), maxsplit=1, flags=re.M)[0]
	plain = re.sub(r"\s*\n(?: \*|//)\s*", " ", head)
	stem = os.path.splitext(path)[0]
	note, extra = ALSO.get(stem, ("", []))
	names, near = list(extra), None
	if "MAME" in head:
		for name in re.findall(r"[\w/-]*\w+\.(?:cpp|hxx|ipp|h)\b", head[head.index("MAME"):]):
			if os.path.basename(name) in ours and os.path.basename(name) not in index:
				continue
			if name.startswith("src/") and os.path.exists(name):  # (one of ours by its whole path)
				continue
			if "/" not in name and os.path.exists(os.path.join(os.path.dirname(path), name)):  # (a header beside it)
				continue
			full = look(name, near, path)
			near = os.path.dirname(full)
			names.append(full)
		if not names and re.search(r"[Aa]fter MAME", head):
			sys.exit("%s names no file of MAME's" % path)
		for name in names:
			for who in re.split(r"\s*,\s*", said(name)[1]):
				if who not in plain and re.search(r"Copyright \(c\) [A-Za-z]", head):  # (one that names nobody leaves it to the list)
					missing.append("%s leaves out %s, of %s" % (path, who, name))
	if names:
		part = parts.setdefault(stem, [[], note, []])
		part[0].append(path)
		part[2] += [n for n in names if n not in part[2]]

if missing:
	sys.exit("\n".join(missing))
for license, path in FILES.items():
	lines = []
	for stem, (paths, note, names) in parts.items():
		mine = [n for n in names if said(n)[0] == license]
		if mine:
			lines.append(" and ".join(paths) + (" (%s)" % note if note else "") + ":")
			lines += ["  %-45s Copyright %s" % (n, re.sub(r"\s*,\s*", ", ", said(n)[1])) for n in mine]
	old = open(path, encoding="utf-8").read()
	top, rest = old.split("\n\n", 1)[0], old.split(END, 1)[1]
	open(path, "w", encoding="utf-8").write(top + "\n\n" + "\n".join(lines) + "\n" + END + rest)
	print("%s: %d sources, %d of MAME's files" % (path, sum(not l.startswith(" ") for l in lines), sum(l.startswith(" ") for l in lines)))
other = {said(n)[0] for _, _, names in parts.values() for n in names} - set(FILES)
if other:
	sys.exit("licenses without a list: " + ", ".join(sorted(other)))

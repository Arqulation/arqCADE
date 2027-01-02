#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later

"""Writes the lines of src/altered.txt for sets that MAME doesn't have, from a published list of them (a "Logiqx" file: names, sizes, checksums).

    tools/altered.py MAME_SOURCE LIST SET[=LIKE]… [-roms FOLDER…] > lines

Such a list doesn't say where a file goes. So each set is laid beside the sets of its family that MAME has: what they have in common stays, and the
files that are new take the places of those that are gone. A place is given only to a file of its size. Where several would fit, the files' contents
decide, if the sets' zips are in one of the folders (a changed file is still mostly like the one it was made from), and else their names. What was
decided how is said on the standard error, and a set whose files don't all find a place is left out and said so: its memories have to be written by hand.
"""

import difflib
import html
import os
import re
import sys
import zipfile
import zlib

import numpy

import mksets


def published(path):
	"""The list's sets: name -> parent, title, maker, year and files (name, size, checksum)"""
	out = {}
	for m in re.finditer(r'<game ([^>]*)>(.*?)</game>', open(path, encoding="utf-8", errors="replace").read(), re.S):
		said = dict(re.findall(r'(\w+)="([^"]*)"', m[1]))
		files = []
		for rom in re.findall(r"<rom ([^>]*)/>", m[2]):
			r = dict(re.findall(r'(\w+)="([^"]*)"', rom))
			if int(r["size"]) and r.get("status") != "nodump" and "crc" in r:
				files.append((html.unescape(r["name"]), int(r["size"]), int(r["crc"], 16)))
		text = {k: html.unescape(v).replace("|", "/") for k, v in re.findall(r"<(description|year|manufacturer)>(.*?)</", m[2], re.S)}
		out[said["name"]] = dict(parent=said.get("cloneof", "0"), title=text["description"], maker=text.get("manufacturer", ""), year=text.get("year", "0"), files=files)
	return out


class Contents:
	"""Files by their checksum, from the zips of sets"""
	def __init__(self, folders):
		self.folders, self.at, self.seen = folders, {}, set()

	def look(self, name):
		for folder in self.folders if name not in self.seen else ():
			path = os.path.join(folder, name + ".zip")
			if os.path.exists(path):
				for i in zipfile.ZipFile(path).infolist():
					self.at.setdefault((i.CRC, i.file_size), (path, i.filename))
		self.seen.add(name)

	def get(self, check, size):
		if (check, size) not in self.at:
			return None
		path, name = self.at[check, size]
		return numpy.frombuffer(zipfile.ZipFile(path).read(name), numpy.uint8)


def files_of(s, tables):
	"""A set's files, each once: (name, size, checksum, optional) -> the memories that it is in"""
	regions, roms, tags = tables
	out = {}
	for size, at, count, tag, fill, optional, inverted in regions[s["first"]:s["first"] + s["regions"]]:
		for row in roms[at:at + count]:
			if row[5] == "LOAD":
				out.setdefault((mksets.spelled[row[1]], row[4], row[0], bool(optional), "NODUMP" in row[8]), []).append(tags[tag])
	return out


def alike(a, b):
	"""How alike two files' names are, 0 to 1: whether they share a word (as where the chip is on the board), what is behind the dot, and the rest"""
	a, b = a.lower(), b.lower()
	words = [{w for w in re.split(r"[^a-z0-9]+", s) if re.search(r"[0-9]", w)} for s in (a, b)]
	(x, p), (y, q) = os.path.splitext(a), os.path.splitext(b)
	numbers = [re.match(r"\.0*(\d+)", s) for s in (p, q)]
	return 0.5 * bool(words[0] & words[1] or numbers[0] and numbers[1] and numbers[0][1] == numbers[1][1]) + 0.25 * (p == q) + 0.15 * difflib.SequenceMatcher(None, a[::-1], b[::-1]).ratio() + 0.1 * difflib.SequenceMatcher(None, p, q).ratio()


def placed(new, gone, contents):
	"""Which of the files that are gone each new one takes the place of: [(new, old, how)], those without a place, and the places left"""
	out, left = [], []
	gone = list(gone)
	for size in sorted({f[1] for f in new}):
		ours, places = [f for f in new if f[1] == size], [g for g in gone if g[1] == size]
		data = [contents.get(f[2], size) for f in ours], [contents.get(g[2], size) for g in places]
		pairs = []
		for i, f in enumerate(ours):
			for k, g in enumerate(places):
				x, y = data[0][i], data[1][k]
				same = float((x == y).mean()) if x is not None and y is not None else None
				pairs.append((same, alike(f[0], g[0]), i, k))
		names = {}
		for _, _, i, k in sorted(pairs, key=lambda p: -p[1]):
			if i not in names and k not in names.values():
				names[i] = k
		known = all(p[0] is not None for p in pairs)
		taken = {}
		for same, name, i, k in sorted(pairs, key=lambda p: -((2 if p[0] > 0.6 else 0.5) * p[0] if known else 0) - p[1]):
			if i not in taken and k not in taken.values():
				taken[i] = k
				how = "only place" if len(ours) == len(places) == 1 else "contents" if known else "name"
				if known:
					how += " %d%%" % (same * 100)
					other = max([p[0] for p in pairs if p[2] == i and p[3] != k], default=0)
					if len(places) > 1 and same - other < 0.1 and names.get(i) != k:  # (too near to tell, and the names say otherwise)
						how += " UNSURE, names say " + places[names[i]][0] if i in names else " UNSURE"
				out.append((ours[i], places[k], how))
		left += [f for i, f in enumerate(ours) if i not in taken]
		gone = [g for g in gone if g not in [p[1] for p in out]]
	return out, left, gone


def main():
	args, folders = sys.argv[1:], []
	if "-roms" in args:
		args, folders = args[:args.index("-roms")], args[args.index("-roms") + 1:]
	why = "-why" in args
	args = [a for a in args if a != "-why"]
	if len(args) < 3:
		sys.exit(__doc__)
	sets, regions, cabinets, rows = mksets.read(args[0])
	listed = published(args[1])
	tables = regions.items, mksets.roms.items, mksets.tags.items
	index = {s["name"]: s for s in sets}

	def root(name):
		while name in index and index[name]["parent"] in index:
			name = index[name]["parent"]
		return name

	# (logic chips' equations and the like, which no board here needs)
	chips = {(f[1], f[2]) for s in sets for f in files_of(s, tables) if f[3]}
	families = {}
	for s in sets:
		families.setdefault(root(s["name"]), []).append(s["name"])
	for word in args[2:]:
		name, _, like = word.partition("=")
		g = listed[name]
		parent = g["parent"]
		best = None
		family = [b for b in families.get(root(parent), []) if b in listed]
		ours = {(f[1], f[2]) for b in family for f in files_of(index[b], tables)}
		more = {(f[1], f[2]) for b in family for f in listed[b]["files"]} - ours | chips  # (what that list has for the sets that MAME has too, and MAME hasn't)
		for b in [like] if like else families.get(root(parent), []):
			theirs = files_of(index[b], tables)
			known = {(f[1], f[2]) for f in theirs if not f[4]}
			new = [f for f in g["files"] if (f[1], f[2]) not in known | more | ({(f[1], f[2]) for f in listed[b]["files"]} if b in listed else set())]
			less = {(f[1], f[2]) for f in theirs} - {(f[1], f[2]) for f in listed[b]["files"]} if b in listed else set()  # (and the other way round)
			here = {(f[1], f[2]) for f in g["files"]}
			gone = [f for f in theirs if not f[3] and not f[4] and (f[1], f[2]) not in here | less]
			sizes = [f[1] for f in gone]
			without = 0
			for f in new:
				if f[1] in sizes:
					sizes.remove(f[1])
				else:
					without += 1
			score = (without, len(sizes), len(new), b != parent, "bootleg" in index[b]["maker"] and "bootleg" not in g["maker"])
			if why:
				print("  ? %s %s: no place %s; empty %s" % (b, score, " ".join("%s:%x" % f[:2] for f in new), " ".join("%s:%x" % f[:2] for f in gone)), file=sys.stderr)
			if best is None or score < best[0]:
				best = score, b, new, gone, theirs
		if best is None:
			print("%s: no family" % name, file=sys.stderr)
			continue
		score, b, new, gone, theirs = best
		for s in (name, parent, root(parent), b, index[b]["parent"]):
			contents_of.look(s)
		pairs, left, places = placed(new, gone, contents_of)
		have = all(contents_of.get(f[2], f[1]) is not None for f in new) if folders else False
		print("%s like %s: %d new%s%s%s" % (name, b, len(new), "" if have else ", NOT ALL HERE", "".join("; %s for %s (%s)" % (p[0][0], p[1][0], p[2]) for p in pairs), ""), file=sys.stderr)
		if left or places:
			print("  LEFT OUT: no place for %s; empty places %s" % (" ".join("%s:%x" % f[:2] for f in left), " ".join("%s:%x(%s)" % (f[0], f[1], ",".join(theirs[f])) for f in places)), file=sys.stderr)
			continue
		if not new:
			print("  LEFT OUT: the same files as %s" % b, file=sys.stderr)
			continue
		print("%s | %s | %s | %s | %s | %s" % (name, g["title"], g["maker"], g["year"], parent if parent in index else root(parent) if root(parent) in index else "0", b))
		for (file, size, check), old, how in pairs:
			print("\t%s %08x for %s" % (file.replace(" ", "%20"), check, old[0].replace(" ", "%20")))


if __name__ == "__main__":
	contents_of = Contents(sys.argv[sys.argv.index("-roms") + 1:] if "-roms" in sys.argv else [])
	main()

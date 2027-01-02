#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""names.py : whether the names that the boards ask for (a set's, its machine's, what is done to it at load) are in src/sets.inc. One that
isn't never matches, and nothing else says so. Prints those, and ends with 1 if there are any."""
import pathlib
import re
import sys

root = pathlib.Path(__file__).resolve().parent.parent / "src"
known = {"name": set(), "machine": set(), "init": set()}
row = re.compile(r'^\t\{"([^"]*)", "(?:[^"\\]|\\.)*", "(?:[^"\\]|\\.)*", "([^"]*)", "([^"]*)", "[^"]*", \d+, -?\d+, ')
for line in (root / "sets.inc").open():
	found = row.match(line)
	if found:
		for key, value in zip(known, found.groups()):
			known[key].add(value)
missing = 0
for path in sorted(root.glob("**/*.c")):
	text = path.read_text()
	for found in re.finditer(r'str(n?)cmp\(([^,"]*), "([^"]*)"(?:, (\d+))?\)', text):
		part, what, name = found[1], found[2].strip(), found[3]
		key = next((k for k in known if re.search(r"(?:->|\.|\b)%s$" % k, what)), None)
		if key == "name" and "set" not in what and "wiredAs" not in what:
			continue
		if key and name and not (any(k.startswith(name) for k in known[key]) if part else name in known[key]):
			print("%s:%d: no set has the %s \"%s\"" % (path.relative_to(root.parent), text.count("\n", 0, found.start()) + 1, key, name))
			missing += 1
sys.exit(missing > 0)

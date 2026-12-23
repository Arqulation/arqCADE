#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""Runs the test programs on their boards: boards.py builddir workdir [--update]

Each is packed as a made-up set, then run in Exact, Balanced, Fast and Fast without its thread, with a state saved, loaded in
another mode and played again. All have to give the same pictures and sound, and those in boards.txt. The pictures in
boards.txt were compared with MAME 0.264's (tools/mamecmp.sh; README.md, Status). Needs neither compiler: the programs are in
rom/ready.
"""
import os, re, subprocess, sys

here = os.path.dirname(os.path.abspath(__file__))
build, work = sys.argv[1:3]
kinds = {"cps1": ("sf2ce", "maincpu audiocpu gfx oki"), "stars": ("forgottn", "maincpu audiocpu gfx oki"),
         "qsound": ("dino", "maincpu audiocpu gfx qsound dl-1425"),
         "cps2": ("ssf2", "maincpu audiocpu gfx qsound dl-1425 key")}
listed = dict(line.split(" ", 1) for line in open(here + "/boards.txt")) if os.path.exists(here + "/boards.txt") else {}
os.makedirs(work, exist_ok=True)
good, found = True, {}
for kind, (name, memories) in kinds.items():
    folder = "%s/%s" % (work, kind)
    subprocess.run([sys.executable, here + "/rom/build.py", folder, kind, "--ready"], check=True)
    zipped = "%s/%s.zip" % (folder, name)
    subprocess.run([build + "/mkset", name, zipped] + ["%s=%s/%s.bin" % (m, folder, m) for m in memories.split()], check=True)
    runs = [subprocess.Popen([build + "/arcrun", "-mode", mode, "-f", "600", "-state", "250", "-statemode", other,
                              "-press", "right+b1@100-400", "-press", "coin+b2:2@300-320", zipped], stdout=subprocess.PIPE, text=True)
            for mode, other in (("exact", "fast"), ("balanced", "exact"), ("fast", "exact"), ("fast1", "fast"))]
    results = []
    for run in runs:
        text = run.communicate()[0]
        replayed = run.returncode == 0 and "replays the same" in text
        results.append(re.search(r"pictures (\w+), sound (\w+)", text).groups() if replayed else text)
    found[kind] = " ".join(results[0]) if isinstance(results[0], tuple) else "failed"
    same = all(r == results[0] for r in results) and isinstance(results[0], tuple)
    right = same and (listed.get(kind, "").strip() == found[kind] or "--update" in sys.argv)
    print(kind, "good" if right else "WRONG: %s, listed %s" % (results, listed.get(kind)))
    good &= right
if "--update" in sys.argv:
    with open(here + "/boards.txt", "w") as f:
        f.writelines("%s %s\n" % item for item in found.items())
sys.exit(not good)

#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""Runs real sets in arqCADE and in MAME and reports on each: realsets.py folder [--mame mame] [--jobs n] [--frames n]
[--only a,b] [--out folder]. README.md says what the report means."""
import argparse, os, platform, re, shutil, struct, subprocess, sys, tempfile, zlib
from concurrent.futures import ThreadPoolExecutor

here = os.path.dirname(os.path.abspath(__file__))
args = argparse.ArgumentParser()
args.add_argument("folder"), args.add_argument("--mame", default="mame"), args.add_argument("--jobs", type=int, default=2)
args.add_argument("--frames", type=int, default=1800), args.add_argument("--only", default=""), args.add_argument("--out", default="report")
args.add_argument("--arcrun", default="%s/arcrun-%s" % (here, platform.machine()))
args = args.parse_args()
os.makedirs(args.out, exist_ok=True)
only = set(filter(None, args.only.split(",")))
PRESS = ["-press", "coin@600-606", "-press", "start@700-706"]  # (for the second run only: MAME isn't sent any)


def png(path, frames, width, height):
    """The frames (raw XRGB8888) side by side"""
    rows = []
    for y in range(height):
        row = b"\0"
        for frame in frames:
            line = frame[y * width * 4:(y + 1) * width * 4]
            rgb = bytearray(width * 3)
            rgb[0::3], rgb[1::3], rgb[2::3] = line[2::4], line[1::4], line[0::4]
            row += bytes(rgb)
        rows.append(row)
    chunk = lambda name, data: struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width * len(frames), height, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b""))


def frames_of(path, size):
    with open(path, "rb") as f:
        while len(frame := f.read(size)) == size:
            frame = bytearray(frame)
            frame[3::4] = bytes(size // 4)
            yield bytes(frame)


def one(name):
    path = "%s/%s.zip" % (args.folder, name)
    listed = subprocess.run([args.arcrun, "-list", path], capture_output=True, text=True).stdout
    if not listed:
        return None
    work = tempfile.mkdtemp(prefix="arqcade-")
    try:
        run = subprocess.run([args.arcrun, "-mame", "-f", str(args.frames), "-raw", work + "/ours", path], capture_output=True, text=True)
        if run.returncode:
            return name, run.stderr.strip().replace("arcrun: ", ""), "", "", ""
        title = run.stdout.split(": ", 1)[1].split("\n")[0]
        state = subprocess.run([args.arcrun, "-mode", "fast", "-f", "900", "-state", "720", "-statemode", "exact", *PRESS, path], capture_output=True, text=True)
        state = "good" if state.returncode == 0 else "WRONG: " + state.stdout.strip().split("\n")[-1]
        environment = dict(os.environ, ARC_FRAMES=work + "/mame", ARC_COUNT=str(args.frames))
        subprocess.run([args.mame, name, "-rompath", args.folder, "-video", "none", "-sound", "none", "-nothrottle", "-skip_gameinfo",
                        "-seconds_to_run", str(args.frames // 59 + 5), "-autoboot_delay", "0", "-autoboot_script", here + "/mameframes.lua",
                        "-cfg_directory", work + "/cfg", "-nvram_directory", work + "/nvram"], env=environment, capture_output=True)
        width, height = 384, 224
        size = width * height * 4
        ours = [(zlib.crc32(f), None) for f in frames_of(work + "/ours", size)]
        there = os.path.exists(work + "/mame")
        when = {}
        for i, frame in enumerate(frames_of(work + "/mame", size) if there else ()):
            when.setdefault(zlib.crc32(frame), []).append(i)
        same = sum(any(abs(k - i) < 120 for k in when.get(c, ())) for i, (c, _) in enumerate(ours))
        with open(work + "/ours", "rb") as a, open(work + "/mame" if there else os.devnull, "rb") as b:
            shots = []
            for i in (args.frames // 4, args.frames // 2, args.frames - 10):
                for f in a, b:
                    f.seek(i * size)
                    shots.append(f.read(size).ljust(size, b"\0"))
        png("%s/%s.png" % (args.out, name), shots, width, height)
        return name, title, "%d%%" % (100 * same // len(ours)) if when else "MAME didn't run it", str(len({c for c, _ in ours})), state
    finally:
        shutil.rmtree(work, ignore_errors=True)


names = sorted(f[:-4] for f in os.listdir(args.folder) if f.endswith(".zip") and f != "qsound.zip")
names = [n for n in names if not only or n in only]
lines, others = [], 0
with ThreadPoolExecutor(args.jobs) as pool:
    for result in pool.map(one, names):
        if not result:
            others += 1
            continue
        lines.append("| %s | %s | %s | %s | %s |" % result)
        print("  ".join(result), flush=True)
with open(args.out + "/report.md", "w") as f:
    f.write("# arqCADE on real sets\n\n%d sets, %d frames each. In each picture: arqCADE and MAME at a quarter, half and the end of that.\n\n"
            "| Set | Loads | As MAME | Moving | State |\n|---|---|---|---|---|\n%s\n\nZips that hold no set arqCADE knows: %d\n" %
            (len(lines), args.frames, "\n".join(lines), others))
print("the report is %s/report.md" % args.out)

#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""Runs real sets in arqCADE and in MAME and reports on each: realsets.py [folder ...] [--mame mame] [--jobs n]
[--frames n] [--only a,b] [--out folder]. With no folder it looks for one. README.md says what the report means."""
import argparse, glob, os, platform, shutil, struct, subprocess, sys, tempfile, threading, time, zlib
from concurrent.futures import ThreadPoolExecutor
import apart

here = os.path.dirname(os.path.abspath(__file__))
args = argparse.ArgumentParser()
args.add_argument("folder", nargs="*"), args.add_argument("--mame", default=""), args.add_argument("--jobs", type=int, default=2)
args.add_argument("--frames", type=int, default=1800), args.add_argument("--only", default=""), args.add_argument("--out", default="report")
args.add_argument("--arcrun", default="%s/arcrun-%s" % (here, platform.machine()))
args = args.parse_args()
WIDTH, HEIGHT, SIZE = apart.WIDTH, apart.HEIGHT, apart.SIZE
SHOTS = (args.frames // 3, 2 * args.frames // 3, args.frames - 10)
STEP = 30  # (of the frames, one in so many is compared dot by dot)
PRESS = ["-press", "coin@900-906", "-press", "start@1000-1006", "-press", "start@1200-1206", "-press", "b1@1300-1306"]
HOPES = ["/var/media/*/roms", "/storage/roms", "/storage/games-*/roms", "/userdata/roms", "/roms", "/home/*/roms", "/home/*/ROMs",
         "/mnt/*/roms", "/media/*/*/roms"] + os.environ.get("ROMS", "").split()
MAMES = ["mame", "/usr/games/mame", "/usr/bin/mame", "/usr/local/bin/mame", "/usr/lib/mame/mame", "/opt/mame/mame"]
COLUMNS = "set verdict same first_apart apart pictures state mame seconds file title".split()


def png(path, rows, width):
    """Rows of RGB as a PNG file"""
    chunk = lambda name, data: struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, len(rows), 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(b"".join(b"\0" + r for r in rows))) + chunk(b"IEND", b""))


def beside(frames, step):
    """Frames (raw XRGB8888, or None) side by side as rows of RGB, one dot in step each way"""
    rows = []
    for y in range(0, HEIGHT, step):
        row = b""
        for frame in frames:
            line = (frame or bytes(SIZE))[y * WIDTH * 4:(y + 1) * WIDTH * 4]
            rgb = bytearray(WIDTH // step * 3)
            rgb[0::3], rgb[1::3], rgb[2::3] = line[2::4 * step], line[1::4 * step], line[0::4 * step]
            row += bytes(rgb)
        rows.append(row)
    return rows


class Watch(threading.Thread):
    """Reads one side's frames from a pipe as they are made: only each one's CRC and a few whole ones are kept"""

    def __init__(self, path):
        super().__init__(daemon=True)
        self.path, self.crcs, self.kept = path, [], {}
        os.mkfifo(path)
        self.start()

    def run(self):
        with open(self.path, "rb") as f:
            while len(frame := f.read(SIZE)) == SIZE:
                frame = bytearray(frame)
                frame[3::4] = bytes(SIZE // 4)
                i = len(self.crcs)
                self.crcs.append(zlib.crc32(frame))
                if i % STEP == 0 or i in SHOTS:
                    self.kept[i] = zlib.compress(bytes(frame), 1)

    def close(self):
        try:  # (when the program never opened it, this end of the pipe still waits)
            os.close(os.open(self.path, os.O_WRONLY | os.O_NONBLOCK))
        except OSError:
            pass
        self.join(30)

    def frame(self, i):
        return zlib.decompress(self.kept[i]) if i in self.kept else None


def call(command, seconds, **more):
    try:
        done = subprocess.run(command, capture_output=True, text=True, errors="replace", timeout=seconds, **more)
        return done.returncode, done.stdout, done.stderr
    except subprocess.TimeoutExpired:
        return 124, "", "it was still running after %d seconds" % seconds
    except OSError as e:
        return 127, "", str(e)


# KIT_VIEW: of a cabinet with some screens, the name of MAME's view that has them side by side; KIT_GAP: the dots it leaves between two
# (its picture has to be that much wider for each of them to have its own size)
VIEW = ["-snapview", os.environ["KIT_VIEW"], "-snapsize", "%dx%d" % (WIDTH + int(os.environ.get("KIT_GAP", "0")), HEIGHT), "-nosnapbilinear"] if os.environ.get("KIT_VIEW") else ["-snapview", "native"]


def in_mame(name, folder, work, **more):
    os.makedirs(work + "/cfg", exist_ok=True)
    with open("%s/cfg/%s.cfg" % (work, name), "w") as f:  # (without the marks that MAME draws where a light gun points)
        f.write('<?xml version="1.0"?><mameconfig version="10"><system name="%s"><crosshairs>%s</crosshairs></system></mameconfig>'
                % (name, "".join('<crosshair player="%d" mode="0" />' % n for n in range(4))))
    environment = dict(os.environ, ARC_COUNT=str(args.frames), HOME=work, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", **more)
    return call([mame, name, "-noreadconfig", "-rompath", ";".join([folder] + [p for p in folders if p != folder]), "-homepath", work, "-video", "none", "-sound", "none", "-nothrottle",
                 "-skip_gameinfo", *VIEW, "-norotate", "-seconds_to_run", str(args.frames // 59 + 5), "-autoboot_delay", "0",
                 "-autoboot_script", here + "/mameframes.lua", "-cfg_directory", work + "/cfg", "-nvram_directory", work + "/nvram"], 900, env=environment, cwd=work)


def part(name, path, system):
    """Both again, with their memories: where they part, as text"""
    work = tempfile.mkdtemp(prefix="arqcade-")
    try:
        kept = {}
        streams = [apart.Stream(work + "/" + n, size, page, page == 0, kept) for n, size, page in
                   (("ours", SIZE, 0), ("mame", SIZE, 0), ("ours.memory", apart.MEMORY, apart.PAGE), ("mame.memory", apart.MEMORY, apart.PAGE))]
        call([args.arcrun, "-mame", *system, "-set", name, "-f", str(args.frames), "-raw", work + "/ours", "-memory", work + "/ours.memory", path], 600)
        in_mame(name, next((p for p in folders if path.startswith(p)), os.path.dirname(path)), work, ARC_FRAMES=work + "/mame", ARC_MEMORY=work + "/mame.memory")
        for stream in streams:
            stream.close()
        shots = []
        text = apart.compare(streams[:2], streams[2:], shots)
        if shots:  # ours, MAME's, and where they differ
            frames = [f for _, a, b in shots for f in (a, b, bytes(v for k in range(0, SIZE, 4) for v in (b"\0\0\0\0" if a[k:k + 3] == b[k:k + 3] else b"\xff\xff\xff\0")))]
            png("%s/%s-apart.png" % (args.out, name), beside(frames, 1), WIDTH * len(frames))
        return text
    except Exception as e:
        return ["the comparison failed: " + repr(e)[:300]]
    finally:
        shutil.rmtree(work, ignore_errors=True)


def one(job):
    name, path = job
    began, out = time.time(), dict.fromkeys(COLUMNS, "")
    out.update(set=name, file=path)
    work = tempfile.mkdtemp(prefix="arqcade-")
    folder = os.path.dirname(path)
    folder = os.path.dirname(folder) if path.lower().endswith(".chd") else folder
    try:
        ours = Watch(work + "/ours")
        system = next((["-system", p] for p in [folder] + folders if os.path.exists(p + "/qsound.zip")), [])
        code, text, error = call([args.arcrun, "-mame", *system, "-set", name, "-f", str(args.frames), "-raw", work + "/ours", path], 600)
        ours.close()
        if code:
            out["verdict"] = "doesn't load" if code == 1 else "arqCADE stopped (%d)" % code
            out["title"] = error.strip().replace("arcrun: ", "")[:600]
            return out, None
        out["title"] = text.split("\n")[0].split(": ", 1)[-1]
        pictures = len(set(ours.crcs))
        out["pictures"] = str(pictures)
        code, text, error = call([args.arcrun, *system, "-set", name, "-mode", "fast", "-f", "1800", "-state", "1500", "-statemode", "exact", "-ppm", work + "/played",
                                  *PRESS, path], 600)
        out["state"] = "good" if code == 0 else (text.strip().split("\n")[-1] or error.strip() or "stopped (%d)" % code)[:200]
        played = None
        if os.path.exists(work + "/played.ppm"):
            with open(work + "/played.ppm", "rb") as f:
                size = [int(n) for n in (f.readline(), f.readline())[1].split()]
                f.readline()
                rows = [f.read(size[0] * 3)[:WIDTH * 3].ljust(WIDTH * 3, b"\0") for _ in range(size[1])][:HEIGHT]  # (a board may have another size now)
                rgb = b"".join(rows).ljust(WIDTH * HEIGHT * 3, b"\0")
            played = bytearray(SIZE)
            played[2::4], played[1::4], played[0::4] = rgb[0::3], rgb[1::3], rgb[2::3]
        theirs = None
        if mame:
            theirs = Watch(work + "/mame")
            code, text, error = in_mame(name, folder, work, ARC_FRAMES=work + "/mame")
            theirs.close()
        if theirs and theirs.crcs:
            when = {}
            for i, c in enumerate(theirs.crcs):
                when.setdefault(c, []).append(i)
            # MAME can start later, as while it decrypts a program: the last pictures of ours that it then never came to don't count
            nearest = [min((k - i for k in when.get(c, ()) if abs(k - i) < 120), key=abs, default=None) for i, c in enumerate(ours.crcs)]
            late = sorted(n for n in nearest[len(nearest) // 2:] if n is not None)
            late = max(0, late[len(late) // 2]) if late else 0
            same = [n is not None for n in nearest[:len(nearest) - late]]
            share = 100 * sum(same) / len(same)
            out["same"] = "%.1f" % share
            out["first_apart"] = "" if all(same) else str(same.index(False) + 1)
            dots_apart = []
            for i in range(0, min(len(ours.crcs), len(theirs.crcs)), STEP):
                a, b = ours.frame(i), theirs.frame(i)
                dots = range(0, SIZE, 4 * 37)
                dots_apart.append(sum(a[k:k + 3] != b[k:k + 3] for k in dots) / len(dots))
            out["apart"] = "%.1f" % (100 * sum(dots_apart) / len(dots_apart))
            out["mame"] = "%d pictures" % len(set(theirs.crcs))
            still = pictures <= 3
            out["verdict"] = ("stands still" if len(set(theirs.crcs)) > 10 else "still in both") if still else "as MAME" if share >= 95 else "near MAME" if share >= 50 or sum(dots_apart) / len(dots_apart) < 0.05 else "differs"
            if (share < 95 and not still) or os.environ.get("KIT_ALL"):
                with open("%s/%s.txt" % (args.out, name), "w") as f:
                    f.write("%s: %s, %s%% as MAME\n%s\n" % (name, out["verdict"], out["same"], "\n".join(part(name, path, system))))
        else:
            out["mame"] = "not here" if not mame else "didn't run it: " + (error.strip().split("\n")[-1] or "no picture")[:200]
            out["verdict"] = "stands still" if pictures <= 3 else "runs"
        shots = [side.frame(i) if side else None for i in SHOTS for side in (ours, theirs)] + [bytes(played) if played else None]
        png("%s/%s.png" % (args.out, name), beside(shots, 1), WIDTH * len(shots))
        return out, beside(shots, 2)
    except Exception as e:  # (one set's trouble leaves the others alone)
        out["verdict"], out["title"] = "the kit failed", repr(e)[:300]
        return out, None
    finally:
        out["seconds"] = "%d" % (time.time() - began)
        shutil.rmtree(work, ignore_errors=True)


def files(folder):
    try:
        inside = [e for e in os.scandir(folder) if not e.name.startswith(".")]
        discs = [os.path.join(e.path, f) for e in inside if e.is_dir() for f in os.listdir(e.path) if f.lower().endswith(".chd")]
        return sorted(e.path for e in inside if e.name.lower().endswith((".zip", ".7z"))) + sorted(discs)
    except OSError:
        return []


def look():
    """The folders below the usual places that hold sets by the names arqCADE knows, with the most first"""
    with open(here + "/names.txt") as f:
        names = set(f.read().split())
    found = {}
    for top in sorted({os.path.realpath(p) for hope in HOPES for p in glob.glob(hope)}):
        for at, below, inside in os.walk(top):
            if at.count("/") - top.count("/") >= 2:
                below[:] = []
            count = sum(f.lower().endswith((".zip", ".7z")) and f.rsplit(".", 1)[0] in names for f in inside)
            if count >= 3:
                found[at] = count
    return sorted(found, key=lambda p: -found[p]), found


os.makedirs(args.out, exist_ok=True)
os.chmod(args.arcrun, 0o755) if not os.access(args.arcrun, os.X_OK) else None
mame = next((p for p in map(shutil.which, [args.mame] if args.mame else MAMES) if p), "")
version = call([mame, "-version"], 60)[1].strip() if mame else ""
folders, found = ([os.path.abspath(p) for p in args.folder], {}) if args.folder else look()
print("folders: %s" % (", ".join("%s (%d by name)" % (p, found[p]) if p in found else p for p in folders) or "none found, so name one"), flush=True)
print("MAME: %s" % ("%s, %s" % (mame, version) if mame else "none on this machine, so only arqCADE runs"), flush=True)
if not folders:
    sys.exit(6)
only = set(filter(None, args.only.split(",")))
jobs, others = {}, 0
with ThreadPoolExecutor(max(args.jobs, 1)) as pool:
    paths = [p for folder in folders for p in files(folder) if os.path.basename(p).rsplit(".", 1)[0] not in ("qsound", "neogeo")]
    for path, (code, text, _) in zip(paths, pool.map(lambda p: call([args.arcrun, "-list", p], 120), paths)):
        sets = [line.split()[0] for line in text.splitlines() if line.strip()] if code == 0 else []
        others += not sets
        stem = os.path.basename(path).rsplit(".", 1)[0]
        if path.lower().endswith(".chd"):  # (a disc's list has every set that uses it; the one its folder is called is what it is here)
            stem = os.path.basename(os.path.dirname(path))
            sets = [name for name in sets if name == stem and name not in jobs]
        for name in sets:  # (a set's own file before one that only holds it too, and an earlier folder before a later one)
            if (not only or name in only) and (name not in jobs or (stem == name and os.path.basename(jobs[name]).rsplit(".", 1)[0] != name)):
                jobs[name] = path
    print("%d sets in %d files, and %d files that hold none arqCADE knows" % (len(jobs), len(paths) - others, others), flush=True)
    done, strips = [], []
    for out, strip in pool.map(one, sorted(jobs.items())):
        done.append(out)
        if strip:
            strips.append((out["set"], strip))
        print("  ".join(filter(None, (out[c] for c in COLUMNS[:8]))), flush=True)
sheets = []
for i in range(0, len(strips), 8):
    part = strips[i:i + 8]
    png("%s/sheet-%02d.png" % (args.out, i // 8 + 1), [r for _, strip in part for r in strip], WIDTH // 2 * (2 * len(SHOTS) + 1))
    sheets.append("sheet-%02d.png, top to bottom: %s" % (i // 8 + 1, ", ".join(n for n, _ in part)))
with open(args.out + "/results.tsv", "w") as f:
    f.write("\n".join("\t".join(" ".join(row[c].split()) for c in COLUMNS) for row in [dict(zip(COLUMNS, COLUMNS))] + done) + "\n")
texts = [open("%s/%s.txt" % (args.out, out["set"])).read() for out in done if os.path.exists("%s/%s.txt" % (args.out, out["set"]))]
with open(args.out + "/apart.txt", "w") as f:
    f.write("\n".join(texts))
counts = {}
for out in done:
    counts[out["verdict"]] = counts.get(out["verdict"], 0) + 1
with open(args.out + "/report.md", "w") as f:
    f.write("# arqCADE on real sets\n\n%d sets, %d frames each. MAME: %s.\n\n%s\n\n" % (
        len(done), args.frames, version or "none here", "\n".join("- %s: %d" % c for c in sorted(counts.items(), key=lambda c: -c[1]))))
    f.write("Each set has a picture, and the sheets hold eight sets each. From left to right: arqCADE and MAME at frames %s, then arqCADE at frame "
            "1,800 of a second run that puts in a coin and presses start.\n\n%s\n\n" % (", ".join("%d" % (s + 1) for s in SHOTS), "\n".join("- " + s for s in sheets)))
    f.write("| Set | Verdict | As MAME, % | First apart | Dots apart, % | Pictures | State | MAME | What it is |\n|---|---|---|---|---|---|---|---|---|\n")
    for out in done:
        f.write("| %s |\n" % " | ".join(out[c].replace("|", "/").replace("\n", " ") for c in "set verdict same first_apart apart pictures state mame title".split()))
print("\n".join("%5d  %s" % (n, v) for v, n in sorted(counts.items(), key=lambda c: -c[1])))
print("the report is %s/report.md" % args.out)

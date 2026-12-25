#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""Runs real sets in arqCADE and in MAME and reports on each: realsets.py [folder ...] [--mame mame] [--jobs n]
[--frames n] [--only a,b] [--out folder] [--keys [keys@from-to ...]]. With no folder it looks for one. README.md says what the report means.
--keys has both press the same, by arcrun's -press; alone, it plays a game for two with everything that a cabinet may have."""
import argparse, glob, os, platform, shutil, struct, subprocess, sys, tempfile, threading, time, zlib
from concurrent.futures import ThreadPoolExecutor
import apart

here = os.path.dirname(os.path.abspath(__file__))
args = argparse.ArgumentParser()
args.add_argument("folder", nargs="*"), args.add_argument("--mame", default=""), args.add_argument("--jobs", type=int, default=2)
args.add_argument("--frames", type=int, default=1800), args.add_argument("--only", default=""), args.add_argument("--out", default="report")
args.add_argument("--arcrun", default="%s/arcrun-%s" % (here, platform.machine())), args.add_argument("--keys", nargs="?", const="play", default="")
args = args.parse_args()
WIDTH, HEIGHT, SIZE = apart.WIDTH, apart.HEIGHT, apart.SIZE
SHOTS = (args.frames // 3, 2 * args.frames // 3, args.frames - 10)
STEP = 30  # (of the frames, one in so many is compared dot by dot)
PRESS = ["-press", "coin@900-906", "-press", "start@1000-1006", "-press", "start@1200-1206", "-press", "b1@1300-1306"]
# Coins and starts for two, again for games that are slow to start, and then all the controls. (It takes 2,100 frames.)
PLAY = """coin@600-605 coin:2@610-615 coin@640-645 coin:2@650-655 coin@680-685 coin:2@690-695 start@760-765 b1@800-805 start@840-845 b1@880-885
    coin@1000-1005 coin:2@1010-1015 coin@1040-1045 coin:2@1050-1055 start@1120-1125 start:2@1160-1165 b1@1200-1205 b1:2@1210-1215 start@1240-1245
    start:2@1250-1255 rt=32767+rt=32767:2@1300-2050 gx=-16000+gy=8000@1300-1600 gx=12000+gy=-9000@1601-2050 gx=8000:2+gy=4000:2@1300-2050
    right@1310-1340 left@1350-1380 up@1390-1410 down@1420-1440 b1@1320-1323 b1@1350-1353 b2@1380-1383 b3@1410-1413 b4@1440-1443 b5@1450-1453
    b6@1460-1463 right@1480-1560 b1@1490-1493 turn=2+turn=-2:2@1480-1520 turn=-2+turn=2:2@1530-1560 right:2@1500-1530 left:2@1540-1570
    up:2@1580-1600 down:2@1610-1640 b1:2@1510-1513 b2:2@1540-1543 b3:2@1570-1573 rx=32767+rx=32767:2@1600-1620 ry=-32767+ry=-32767:2@1630-1650
    lt=32767+lt=32767:2@1660-1690 up@1700-1720 b1@1700-1703 b1@1720-1723 b1@1740-1743 b1:2@1750-1753 left@1760-1800 b1@1780-1783 b2@1800-1803
    down@1820-1850 b1@1830-1833 b1:2@1840-1843 right@1860-1900 b1@1870-1873 b3@1890-1893"""
KEYS = (PLAY if args.keys == "play" else args.keys).split()
PRESSED = [word for key in KEYS for word in ("-press", key)]
# KIT_PATCHES: a file (kit/patches.txt) of bytes that both emulators put into some sets' memories, as where a program takes a random number from what no two emulators have alike
PATCHES = {}
for line in open(os.environ["KIT_PATCHES"]) if os.environ.get("KIT_PATCHES") else []:
    if line.strip() and line[0] != "#":
        PATCHES[line.split()[0]] = [word for place in line.split()[1:] if not place.startswith("mame/") for word in ("-patch", place.removeprefix("ours/"))]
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
            line = (frame or bytes(SIZE))[y * WIDTH * 4:(y * WIDTH + WIDTH // step * step) * 4]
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


# KIT_VIEW: of a cabinet with some screens, the name of MAME's view that has them side by side, or "screens" for their own dots, the left one's and the right one's; KIT_GAP: the dots it leaves between two
# (its picture has to be that much wider for each of them to have its own size)
VIEW = ["-snapview", os.environ["KIT_VIEW"], "-snapsize", "%dx%d" % (WIDTH + int(os.environ.get("KIT_GAP", "0")), HEIGHT), "-nosnapbilinear"] if os.environ.get("KIT_VIEW") not in (None, "", "screens") else ["-snapview", "native"]


# KIT_KEPT: a folder with what batteries keep at the start: NAME.kept for arcrun's -kept, and NAME/ with MAME's files of the same
KEPT = os.environ.get("KIT_KEPT", "")


# Random numbers from the same series in both (tools/places.py: "random")
EVEN = ["-even"] if apart.LISTED and apart.LISTED.get("random") else []


def battery(name, work):
    if not os.path.exists("%s/%s.kept" % (KEPT, name)):
        return []
    shutil.copy("%s/%s.kept" % (KEPT, name), work + "/battery")
    return ["-kept", work + "/battery"]


def in_mame(name, folder, work, **more):
    os.makedirs(work + "/cfg", exist_ok=True)
    shutil.rmtree(work + "/nvram", ignore_errors=True)  # (of a run before)
    if KEPT and os.path.isdir("%s/%s" % (KEPT, name)):
        shutil.copytree("%s/%s" % (KEPT, name), "%s/nvram/%s" % (work, name))
    with open("%s/cfg/%s.cfg" % (work, name), "w") as f:  # (without the marks that MAME draws where a light gun points)
        f.write('<?xml version="1.0"?><mameconfig version="10"><system name="%s"><crosshairs>%s</crosshairs></system></mameconfig>'
                % (name, "".join('<crosshair player="%d" mode="0" />' % n for n in range(4))))
    # A recording with nothing in it but its date, which MAME then starts at: 2000-01-01, as arcrun does. (No dot in its name: the libretro core takes
    # what has one for a file beside the set.)
    with open(work + "/start", "wb") as f:
        f.write(struct.pack("<8sQBB2x12s32s", b"MAMEINP", 946684800, 3, 0, name[:11].encode(), b"") + zlib.compress(b""))
    if more.get("ARC_KEYS"):  # what MAME has no numbers for, such as a gambling machine's buttons, is pressed by the ones it has in arqCADE
        with open(work + "/wires", "w") as f:
            f.write(call([args.arcrun, "-set", name, "-wires", "%s/%s.zip" % (folder, name)], 60)[1])
        more["KIT_WIRES"] = work + "/wires"
    environment = dict(os.environ, ARC_COUNT=str(args.frames), HOME=work, TZ="UTC0", SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", **more)
    return call([mame, name, "-noreadconfig", "-rompath", ";".join([folder] + [p for p in folders if p != folder]), "-samplepath", folder + "/samples", "-homepath", work, "-video", "none", "-sound", "none", "-nothrottle",
                 "-skip_gameinfo", *VIEW, "-norotate", "-noflipx", "-noflipy", "-seconds_to_run", str(args.frames // 30 + 5), "-autoboot_delay", "0",
                 "-autoboot_script", here + "/mameframes.lua", "-cfg_directory", work + "/cfg", "-nvram_directory", work + "/nvram", "-input_directory", work,
                 "-playback", "start", *os.environ.get("KIT_MAME", "").split()], 900, env=environment, cwd=work)


def part(name, path, system, more):
    """Both again, with their memories: where they part, as text"""
    work = tempfile.mkdtemp(prefix="arqcade-")
    try:
        kept = {}
        streams = [apart.Stream(work + "/" + n, size, page, page == 0, kept) for n, size, page in
                   (("ours", SIZE, 0), ("mame", SIZE, 0), ("ours.memory", apart.MEMORY, apart.PAGE), ("mame.memory", apart.MEMORY, apart.PAGE))]
        call([args.arcrun, "-mame", *EVEN, *system, "-set", name, "-f", str(args.frames), "-raw", work + "/ours", "-memory", work + "/ours.memory", *PRESSED, *PATCHES.get(name, []), *battery(name, work), path], 600)
        _, said, error = in_mame(name, next((p for p in folders if path.startswith(p)), os.path.dirname(path)), work, ARC_FRAMES=work + "/mame", ARC_MEMORY=work + "/mame.memory", **more)
        for stream in streams:
            stream.close()
        shots = []
        lacks = [line for line in said.split("\n") if line.startswith("nothing to compare")]
        said = [line for line in said.split("\n") if line.startswith("MAME reset")]
        text = apart.compare(streams[:2], streams[2:], shots, [int(line.split()[-1]) for line in said] + [int(more.get("ARC_KEYS_LAG", 0))]) + said + lacks
        text += [line for line in error.split("\n") if "mameframes.lua" in line][:1]  # (a fault in the script, such as a place that MAME doesn't have)
        pictures, memories = len(streams[0].crcs), len(streams[2].crcs)
        if memories != pictures:
            text.insert(0, "arqCADE's memories (arcWatched) aren't as long as kit/watch has them: %d times that for %d pictures" % (memories, pictures))
        text += [line for line in error.split("\n") if "mameframes.lua" in line][:1]  # (a fault in the script, such as a place that MAME doesn't have)
        if shots:  # ours, MAME's, and where they differ
            frames = [f for _, a, b in shots for f in (a, b, bytes(v for k in range(0, SIZE, 4) for v in (b"\0\0\0\0" if a[k:k + 3] == b[k:k + 3] else b"\xff\xff\xff\0")))]
            png("%s/%s-apart.png" % (args.out, name), beside(frames, 1), WIDTH * len(frames))
        return text
    except Exception as e:
        return ["the comparison failed: " + repr(e)[:300]]
    finally:
        shutil.rmtree(work, ignore_errors=True)


def later(ours, theirs, until):
    """By how many frames MAME comes later to the same changes of the picture, of those before a frame"""
    def changes(crcs):
        at = {}
        for i, pair in enumerate(zip(crcs[:until], crcs[1:until])):
            if pair[0] != pair[1]:
                at.setdefault(pair, []).append(i)
        return {pair: places[0] for pair, places in at.items() if len(places) == 1}
    a, b = changes(ours), changes(theirs)
    apart = sorted(b[pair] - i for pair, i in a.items() if pair in b and i > until // 3)
    return apart[len(apart) // 2] if apart else 0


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
        code, text, error = call([args.arcrun, "-mame", *EVEN, *system, "-set", name, "-f", str(args.frames), "-raw", work + "/ours", *PRESSED, *PATCHES.get(name, []), *battery(name, work), path], 600)
        ours.close()
        if code:
            out["verdict"] = "doesn't load" if code == 1 else "arqCADE stopped (%d)" % code
            out["title"] = error.strip().replace("arcrun: ", "")[:600]
            return out, None
        out["title"] = text.split("\n")[0].split(": ", 1)[-1]
        pictures = len(set(ours.crcs))
        out["pictures"] = str(pictures)
        code, text, error = call([args.arcrun, *system, "-set", name, "-mode", "fast", "-f", "1800", "-state", "1500", "-statemode", "exact", "-ppm", work + "/played",
                                  *(PRESSED or PRESS), *PATCHES.get(name, []), *battery(name, work), path], 600)
        said = [line for line in text.split("\n") if "state" in line and "replays the same" not in line]
        out["state"] = "good" if code == 0 else ("; ".join(said) or error.strip() or "stopped (%d)" % code)[:200]
        played = None
        if os.path.exists(work + "/played.ppm"):
            with open(work + "/played.ppm", "rb") as f:
                size = [int(n) for n in (f.readline(), f.readline())[1].split()]
                f.readline()
                rows = [f.read(size[0] * 3)[:WIDTH * 3].ljust(WIDTH * 3, b"\0") for _ in range(size[1])][:HEIGHT]  # (a board may have another size now)
                rgb = b"".join(rows).ljust(WIDTH * HEIGHT * 3, b"\0")
            played = bytearray(SIZE)
            played[2::4], played[1::4], played[0::4] = rgb[0::3], rgb[1::3], rgb[2::3]
        theirs, share = None, -1
        # (What is pressed reaches a program in the same frame or the one after, by when in the frame it looks. And one of the two may
        # have started sooner: then it is pressed as much sooner there.)
        # (KIT_LAG says how much where it can't be seen in the pictures.)
        first = int(os.environ.get("KIT_LAG") or 0)
        lags = [first, first + 1, first - 1][:3 if KEYS else 1] if mame else []
        while lags:
            lag = lags.pop(0)
            watch, more = Watch("%s/mame%d" % (work, lag)), dict(ARC_KEYS=" ".join(KEYS), ARC_KEYS_LAG=str(lag))
            code, text, error = in_mame(name, folder, work, ARC_FRAMES=watch.path, **more)
            watch.close()
            watch.resets = [line.split()[-1] for line in text.split("\n") if line.startswith("MAME reset")]
            if not watch.crcs:
                theirs = theirs or watch
                break
            when = {}
            for i, c in enumerate(watch.crcs):
                when.setdefault(c, []).append(i)
            # MAME can start later, as while it decrypts a program: the last pictures of ours that it then never came to don't count
            reach = 120 + abs(lag) + max([int(n) for n in watch.resets if int(n) < args.frames // 2], default=0)  # (or its watchdog began it anew)
            nearest = [min((k - i for k in when.get(c, ()) if abs(k - i) < reach), key=abs, default=None) for i, c in enumerate(ours.crcs)]
            late = sorted(n for n in nearest[len(nearest) // 2:] if n is not None)
            late = max(0, late[len(late) // 2]) if late else 0
            as_theirs = [n is not None for n in nearest[:len(nearest) - late]]
            if 100 * sum(as_theirs) / len(as_theirs) > share:
                theirs, same, share, best = watch, as_theirs, 100 * sum(as_theirs) / len(as_theirs), more
            if share >= 95:
                break
            if KEYS and lag == 0 and not first:
                started = later(ours.crcs, watch.crcs, min(int(key.split("@")[1].split("-")[0]) for key in KEYS))
                lags = [n for n in (started, started + 1, started - 1) if n] if started else lags
        if theirs and theirs.crcs:
            out["same"] = "%.1f" % share
            out["first_apart"] = "" if all(same) else str(same.index(False) + 1)
            dots_apart = []
            for i in range(0, min(len(ours.crcs), len(theirs.crcs)), STEP):
                a, b = ours.frame(i), theirs.frame(i)
                dots = range(0, SIZE, 4 * 37)
                dots_apart.append(sum(a[k:k + 3] != b[k:k + 3] for k in dots) / len(dots))
            out["apart"] = "%.1f" % (100 * sum(dots_apart) / len(dots_apart))
            out["mame"] = "%d pictures" % len(set(theirs.crcs)) + (", pressed %+d" % int(best["ARC_KEYS_LAG"]) if best["ARC_KEYS_LAG"] != "0" else "") + "".join(", reset after %s" % n for n in theirs.resets[:4])
            still = pictures <= 3
            out["verdict"] = ("stands still" if len(set(theirs.crcs)) > 10 else "still in both") if still else "as MAME" if share >= 95 else "near MAME" if share >= 50 or sum(dots_apart) / len(dots_apart) < 0.05 else "differs"
            if (share < 95 and not still) or os.environ.get("KIT_ALL"):
                with open("%s/%s.txt" % (args.out, name), "w") as f:
                    f.write("%s: %s, %s%% as MAME\n%s\n" % (name, out["verdict"], out["same"], "\n".join(part(name, path, system, best))))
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

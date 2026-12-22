#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compares two files of raw XRGB8888 frames: framecmp.py ours theirs width height

Finds how many frames apart the two run (-3 to 3), then says how many of the frames are the same exactly, and how
many but for small differences of color. Two boards can also drift: so it says how many frames are MAME's exactly at
any time within two seconds, too. Writes one of the others as ours.ppm and mame.ppm.
"""
import sys

width, height = int(sys.argv[3]), int(sys.argv[4])
size = width * height * 4
def dots(data):
    data = bytearray(data)  # (the fourth byte is nothing of the picture's)
    data[3::4] = bytes(len(data) // 4)
    return bytes(data)


ours, theirs = (dots(open(name, "rb").read()) for name in sys.argv[1:3])
a = [ours[i:i + size] for i in range(0, len(ours) - size + 1, size)]
b = [theirs[i:i + size] for i in range(0, len(theirs) - size + 1, size)]


def distance(x, y, step):
    """The share of the dots looked at that differ by more than 8 of 255"""
    places = range(0, size, 4 * step)
    return sum(abs(x[i] - y[i]) > 8 or abs(x[i + 1] - y[i + 1]) > 8 or abs(x[i + 2] - y[i + 2]) > 8 for i in places) / len(places)


some = range(3, min(len(a), len(b)) - 3, max(1, len(a) // 40))
shift = min(range(-3, 4), key=lambda s: (sum(distance(a[i], b[i + s], 61) for i in some), abs(s)))
pairs = [(i, a[i], b[i + shift]) for i in range(len(a)) if 0 <= i + shift < len(b)]
exact = [x == y for _, x, y in pairs]
off = [0 if same else distance(x, y, 1) for same, (_, x, y) in zip(exact, pairs)]
near = sum(o == 0 for o in off)
print("%d frames, MAME's %d later: %d the same, %d more but for small differences of color, %d not" %
      (len(pairs), shift, sum(exact), near - sum(exact), len(pairs) - near))
when = {}
for i, frame in enumerate(b):
    when.setdefault(frame, []).append(i)
print("%d of the %d are a frame of MAME's within two seconds" % (sum(any(abs(k - i) < 120 for k in when.get(x, ())) for i, x in enumerate(a)), len(a)))
bad = [(o, i) for (i, _, _), o in zip(pairs, off) if o]
if bad:
    print("the dots that differ: %.2f%% in those, at worst %.2f%% in frame %d" % (100 * sum(o for o, _ in bad) / len(bad), 100 * max(bad)[0], max(bad)[1]))
    print("their frames:", " ".join(str(i) for _, i in bad[:20]), "..." if len(bad) > 20 else "")
    i = bad[len(bad) // 2][1]
    for name, frame in ("ours", a[i]), ("mame", b[i + shift]):
        with open(name + ".ppm", "wb") as f:
            f.write(b"P6\n%d %d\n255\n" % (width, height) + b"".join(frame[k + 2:k + 3] + frame[k + 1:k + 2] + frame[k:k + 1] for k in range(0, size, 4)))
    print("frame %d is in ours.ppm and mame.ppm" % i)

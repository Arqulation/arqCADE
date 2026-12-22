# arqCADE's checks on real sets

For a computer with your own CPS1 sets and MAME, and for the handhelds. Nothing here downloads anything or sends anything anywhere: it reads a folder of sets and writes a report beside itself.

First, in the kit's folder: `chmod +x arcrun-*`

## 1. Which sets run, and how their pictures compare with MAME's

On a computer with MAME and Python 3:

```
python3 realsets.py /path/to/sets --mame mame --jobs 4
```

It looks at every set of arqCADE's list whose zip is in the folder, runs each for 30 seconds of game time in arqCADE and in MAME, and writes `report/report.md` with a line for each, and pictures of both side by side in `report/`. It needs about 700 MB of temporary space for each job. `--only name,name` picks sets, and `--frames n` runs longer or shorter. `qsound.zip` has to be in the folder for the QSound games.

What the columns say:

- **Loads**: the set was found whole, or what was missing.
- **As MAME**: how many of its pictures are MAME's to the dot, at the same moment or within two seconds.
- **Moving**: how many different pictures it drew. A few mean that it hangs.
- **State**: whether a saved state plays the same again, in another mode.

A set that shows its title in the side by side pictures reaches it. No test can tell that by itself.

## 2. Speed on the RG353M and the Pi 5

On the device, with a few heavy sets in a folder:

```
sh speed.sh /path/to/sets
```

It runs each for 3,000 frames in Exact, Balanced and Fast and prints how many times full speed that is, and the slowest set last.

## What is in the kit

`arcrun-x86_64` and `arcrun-aarch64` are arqCADE without a frontend, built static from the commit in `COMMIT`. `realsets.py`, `speed.sh`, `mameframes.lua` and `framecmp.py` are the scripts.

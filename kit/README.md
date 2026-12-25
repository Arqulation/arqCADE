# arqCADE's checks on real sets

For a computer with your own sets and MAME, and for the handhelds. Nothing here downloads anything: it reads a folder of sets and writes a report beside itself.

First, in the kit's folder: `chmod +x arcrun-*`

## 1. Which sets run, and how their pictures compare with MAME's

Through arqlab, on the machine that holds the sets:

```
python3 run.py HOST LOOK=1
python3 run.py HOST
```

The first only says which folders of sets and which MAME that machine has. The second runs every set, four at a time, and brings the report back to `report-HOST/` beside it. `SETS=/path` and `MAME=/path` name them when they aren't found, and `CORES=n` takes another number of cores. Without arqlab, on the machine itself with Python 3:

```
python3 realsets.py /path/to/sets --jobs 4
```

It runs each set for 30 seconds of game time in arqCADE and in MAME, and once more in arqCADE with a coin and start pressed. The frames go through pipes, so it needs next to no disk. Without MAME it runs arqCADE only. Every set a merged file holds is run. Without `qsound.zip` in one of the folders, the QSound games run with tables of our own in place of the chip's, and MAME can't run them.

Where a machine has only MAME's libretro core, as RetroArch and most handhelds do, `mamecore.sh` runs that with the options of MAME's own program: `python3 realsets.py /path/to/sets --mame ./mamecore.sh`. Its first lines say what it needs. The core's version decides what is compared, and arqCADE's lists are those of MAME 0.289.

It writes `report.md`, the same as `results.tsv`, a picture of each set, and `sheet-NN.png` with eight sets each. What the columns say:

- **Verdict**: `as MAME` when at least 95% of the pictures are MAME's, `near MAME` from 50% or when hardly a dot differs, else `differs`. `stands still` when the picture hardly ever changes and MAME's does, `still in both`, `runs` when there is no MAME to compare with, and `doesn't load` with what is missing.
- **As MAME**: how many of its pictures are MAME's to the dot, at the same moment or within two seconds.
- **First apart**: the first frame that isn't.
- **Dots apart**: how many dots differ at the same moment, on average. A game that runs a frame ahead of MAME's has many, and is still right.
- **Pictures**: how many different ones it drew.
- **State**: whether a saved state plays the same again in another mode.

For each set below 95% it runs both once more with their memories written out, and `NAME.txt` says where they part: which of the RAMs and video registers differ, in which frames, and which pictures differ though nothing they are drawn from does. `apart.txt` has all of those together. It holds addresses and values from RAM, and no pictures and nothing out of a ROM.

A set that shows its title in the pictures reaches it. No test can tell that by itself.

### More of it

- **What is compared.** `watch/*.py` has a list for each board: the picture's size, and up to eight of its memories with their places in MAME. `tools/places.py` turns them into `places.lua` and `parts.json` for the two scripts that read them, and explains the forms that a place can have.
- **`--keys`** presses a coin, start and the controls in both, or what is given, as `"coin@600-605 start@760-765 right@900-1000"`. MAME has the presses by the names of its own lists. Where those have no number for a button, as on a gambling machine, it is pressed where `arcrun -wires` says that arqCADE has it.
- **`--frames`** (1,800), **`--only set,set`**, **`--jobs`**, **`--out`**.
- **`KIT_PATCHES=patches.txt`**: bytes that both emulators put into a program before it starts, where that takes random numbers from what no two emulators have alike: the Z80's R register, or the rounds of a loop that waits. Where a program is encrypted, a line has other bytes for either (`ours/`, `mame/`).
- **`KIT_VIEW`, `KIT_GAP`**: the name of MAME's view that has a cabinet's screens side by side, and the dots between them.
- **MAME starts each set anew**: without its configuration and saved memories, at the same date and hour as arqCADE, and what a watchdog resets is noted ("reset after 201").
- **Cabinets with a mirror** are compared unturned, as the board draws them. **Vector monitors** are compared by the lines' ends in a picture of 640 by 480.
- **Chips that are zips of their own** in MAME have to be in one of the folders: `qsound`, `m68705p3`, `m68705p5`, `m68705r3`, `ym2413`, and the packs of recorded sounds in a folder `samples`.

`states.sh` looks at every set's saved state by itself, and `sound.sh` plays the same presses in both and compares the sound with `tools/soundlike.c`: how alike, how loud, at which pitch, and by which bands.

## 2. Speed on the RG353M and the Pi 5

On the device, with a few heavy sets in a folder:

```
sh speed.sh /path/to/sets
```

It runs each for 3,000 frames in Exact, Balanced and Fast and prints how many times full speed that is, and the slowest set last.

## What is in the kit

`arcrun-x86_64` and `arcrun-aarch64` are arqCADE without a frontend, built static from the commit in `COMMIT`. `apart.py` writes `apart.txt`. `run.py` and `job.sh` are the arqlab job around `realsets.py`. `names.txt` has the names of the sets arqCADE knows. `patches.txt` and `watch` are as above. `speed.sh`, `mameframes.lua` and `framecmp.py` are the other scripts.

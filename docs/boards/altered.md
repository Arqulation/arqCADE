# Sets that MAME doesn't have

`src/altered.txt` lists them: sets of MAME's that others have changed, translated or put on another board, and a few games that were written for these boards later. Each line says which of MAME's sets it is like and where it isn't. `tools/altered.py` makes the lines for a new set, `tools/mksets.py` puts all of them behind MAME's in `src/sets.inc` with a flag that says so.

There is nothing to compare them with. Each one that was run has been seen to load with all its files, to show its own pictures, to go on for some thousand frames with coins, starts and controls pressed, and to go on the same from a saved state. That shows that it works, not that it is exact. What a changed set needs beyond the board that it is like is a rule of the driver about the hardware that it was made for (`cps1`'s boards of the copies, `igs027`'s wires, `pgm2module`'s plain ROMs). Some were only ever run on emulators and use words at odd addresses, which stops a real 68000; `cpu68k` lets those that are marked so do it, as a PC's memory has the bytes there.

## Guesses that a real board, or a video of one, would settle

- **`kov3d`, `kov3d_100`, `kov3d_101`, `kov3d_102`**: how their picture ROMs are wired. Their programs want the module to answer with the sums of ROMs that aren't scrambled, and the closed module to show them scrambled.
- **`kovfyzq4in1`**: what chooses among its four programs.
- **`dinoh`, `dinot`**: whether their boards have a sound processor. Their lists have no program for one, so they are silent here.
- **`wofsjb`, `mwalkbl2`**: silent for the same reason. What is missing in their lists is the sound's program or its samples.

## Pictures that look wrong and are right

- **`sf2b4`** is dim: its program sets the brightness once and never again, as `sf2rk`'s does.
- **`dinoplus`** has stages with a black ground: its program makes those colors black.
- **`sinistarsm`, `sinistarcsm`** are black until the test button is pressed once: they leave out the routine that makes the letters, and with it the text that asks for the button.

## Those that need a button first

- **`nbamhtx`, `umk3te`** start with "errors detected, any button to continue" the first time, because their settings memory is empty: press a button once. With `wwfmanac` they play (looked at up to the first fight, and in `nbamhtx` up to entering a name).

## Those that don't go on

- **`kovplusq`** stops when its first stage starts, as its settings are at first: its program then branches to the middle of an instruction.
- **`kov2pfwll`** stops at the first stage with a line of its program's own about its list of objects. `kov2pfwlys`, a later one of the same, goes on.
- **`kovp12dw`** stands still when its first stage starts. Why isn't known.
- **`ottopz`** uses its stack before it is set, where the board has no RAM.

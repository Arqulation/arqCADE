# Kaneko's boards, and those that have its chips

The drivers are in `src/toaplan`: `snowbros` (Toaplan's board and its copies, winbobl, hyperpac and those after them), `kaneko16` (68000 boards of 1991 to 1996), `panic` (galpanic, expro02 and their kin), `trio` (airbustr, hvyunit, djboy), `sandscrp`, `skns` (the Super Nova), `jchan` and `galpani3`. Their chips are files of their own: `view2` (two maps), `kanspr` (sprites), `pandora` (sprites of the 8-bit kind), `rlespr` (sprites packed by runs), `calc` (CALC1 and CALC3), `kanguard` (TOYBOX), and `src/msm6242` (the clock).

## Guesses that a real board, or a video of one, would settle

- **How many frames a second**: `sandscrp`, taken for 60; `galpanic` and those like it, taken for 262 lines at 15.625 kHz; `galpani3`, taken for `jchan`'s, whose board is of the same year.
- **How long a watchdog waits.** `galpanicb`, `galsnew`, `airbustr` and `sandscrp` need theirs to start: the program looks for a mark in its RAM, writes it if it isn't there, and goes round in a loop until it is reset. MAME's three seconds are taken.
- **How the CALC1 and the CALC3 make their random numbers.** These are the ones that MAME gives.
- **`skns`**: where the 2 ms and 8 ms timers come from, and why its sprites sit a few dots elsewhere from game to game (a table, as in MAME).
- **`jchan`**: what bit 15 of F00000 does. MAME lets the second 68000's interrupts through with it, and so does this.
- **`berlwall` and its clones**: what the board's sprite memory does. Later on in the game its program tests it for more than the crossed lines that are known, and takes any other answer for a copy of the board. As on MAME, that test is skipped.
- **The copies' pictures**: on several of them the places of the maps are as MAME's authors found them by eye.
- **What the controllers of some copies of `snowbros` do** (`snowbro3`, `3in1semi` and those like it): their programs haven't been read out. What they write into the main RAM comes from the RAM of a running board.

## On purpose not as MAME has it

- **The number of lines and dots**, wherever a crystal and a measured rate give one: `snowbros` and its kin, `airbustr` and `djboy` 272 lines of 384 dots at 6 MHz (57.44 frames a second were measured), the 16-bit boards 264 lines of 512 at 8 MHz (59.19 frames and 15.625 kHz), `jchan` and `skns` 261 lines of 2143 cycles of 33.3333 MHz (59.60 and 59.597 frames). MAME has the frames a second, with other lines.
- **`skns`'s interrupts are latched**, and a 0 in the byte at 0040000E takes one back: bit n for the levels 2n and 2n + 1, as the BIOS's handlers write it. MAME holds each line until it is taken.
- **`skns`'s mixing of colors**: the factors of red and blue aren't exchanged. MAME has them the wrong way round where it adds a sprite's color to what is behind it.
- **A phrase of a single byte** is played by the MSM6295: `newfant`'s program starts such ones and waits until the chip says that it plays. MAME's doesn't play them, and gives random numbers for the answer.
- **`honeydol`, `twinadv`**: the blank's bit lasts as long as the blank.

## Pictures that part from MAME's and need nothing done

- **`fantsy95`, `hotnight`, `fantasian`, `fantasiaa`, `missmw96`**: a single dot in up to 27 of 900 pictures. The program draws its lines dot by dot, and the last one before a picture is shown is on one side of that moment or on the other.
- **`djboy`, `hvyunit` and their clones** are seven to twenty frames ahead of MAME after they start. Two processors hand over some hundred bytes there, one at a time, each waiting for the other; here either sees at once what the other has done, and in MAME up to 170 microseconds later.

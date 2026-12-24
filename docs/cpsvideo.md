# The CPS1's picture: what each part is based on

`cpsvideo.c` is written from hardware documents first, and from MAME where they say nothing. No code was copied from either.

- **Study**: Loic Petit's CPS2 Reverse Engineering Project (gitlab.com/loic.petit/cps2-reverse, commit cbd37b3, CC BY 4.0), pages DLs/DL-0311/doc (CPS-A-01) and DLs/DL-0921/doc (CPS-B-21). It was made from the chips' silicon. Its author must be credited.
- **MAME**: src/mame/capcom/cps1_v.cpp and cps1.cpp at 5b56a9f (BSD-3-Clause), read for facts. These are unconfirmed until a hardware test or document agrees.

The study's sprite memory page shows a picture from leaked schematics. Nothing here is based on it.

| Part | Based on |
|---|---|
| Registers of the CPS-A, their masks and the map of each tile layer | Study: scroll.md, sprites.md, stars.md, wstlut.md |
| ROM addresses, flips, the two halves of 32x32 tiles | Study: scroll.md, sprites.md |
| Row scroll | Study: scroll.md |
| Sprite sizes, digits that wrap without a carry, the color table, 256 blocks a frame, one frame late | Study: sprites.md, vram.md |
| Layer order, clear pen 15, tiles over sprites | Study: layer-assembly.md |
| Stars and their two color counters | Study: stars.md, star-raster.md |
| Palette copy, its first page rule, one-section copies, waiting for the blank | Study: palette-copy.md, wstlut.md |
| Color levels | Study: wstlut.md, which calls its formula rough |
| How long the CPS-A holds the bus | Study: bus-requests.md gives lines and shares of a frame; the periods for each request are worked out from those |
| Bit planes in the ROM's bytes, which half an 8x8 tile uses | MAME, unconfirmed |
| Which sprite is in front, and the end of the list (0xFF00) | MAME, unconfirmed |
| Color 0xBFF where nothing is drawn | MAME, unconfirmed |
| Scroll 2 and 3 switched off by the CPS-A's control register | MAME's notes of a test on a Magic Sword board |
| ID and product registers; every CPS-B's offsets (given by the board's tables) | Study for the CPS-B-21's defaults, MAME for the rest |
| Lines 16 to 239 are seen | MAME. The study's counts read as 17 to 240 |

## Where the sources disagree (for Jacob)

The code follows the study in each. Real games would show which is right.

1. **Row scroll values**: 9 bits in the study, 16 in MAME. A negative value would move a line by 512 dots less.
2. **Sprite list address**: rounded down to 16 KB in the study, to 2 KB in MAME.
3. **Blocks a frame**: 256 in the study; MAME draws every block of 256 list entries.
4. **Sprite tile rows**: wrap within the digit in the study, carry in MAME.
5. **When the palette is copied**: in the vertical blank in the study, at once in MAME, whose authors say that it fixed glitches in one game's introduction.
6. **One-section palette copies**: one page is copied in the study; a note in MAME says none seems to be.
7. **Brightness**: the lowest level is 1/3.2 of the highest in the study, 1/3 in MAME.

## Not done

- The CPS-B-21's raster counters, which the study says CPS1 boards don't connect.
- The CPS-B-21's lock, which blanks the picture after a wrong check value, and its signed product mode.
- Scroll 1's repeated rows when the CPS-A stops fetching it.
- The sprite frame buffer's own timing. The list is read at once when the blank starts.

## Using it

The board calls `cpsVideoStep` for each of the 262 lines, which replaces the `cpsVideoFrame` first proposed, because a palette copy asked for during the blank has to happen in that same blank. It returns the 4 MHz periods that the 68000 is held for, which Exact can take off its time. `cpsVideoLine` takes a const state, so a second thread can draw from a copy of the state and the graphics RAM.

The state has no pointers. Call `cpsVideoLoaded` with the game's own config after loading one.

`cpsvideotest.c` checks scenes with known dots, then compares the drawing with a second, dot at a time version of the rules on random data. Both were written by the same hand, so it finds slips in the code and not mistakes about the hardware.

Copies of the board (`cpscopy.c`) are drawn by the same code. Their places of the layers, the end of the sprite list and what is in front of what come from registers and tables of their own, which are after MAME's drivers for them (`cps1bl_5205.cpp`, `cps1bl_pic.cpp`, `fcrash.cpp`) and not after the study.

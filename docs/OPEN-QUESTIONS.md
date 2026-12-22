# Open questions

## For Jacob: a document says one thing and MAME another

The code follows the document in each but the last. A real board, or a video of one, would settle them.

1. **Row scroll**: 9 bits count in the silicon study, 16 in MAME.
2. **The sprite list's address**: rounded down to 16 KB in the study, to 2 KB in MAME.
3. **Sprite blocks in a frame**: at most 256 in the study. MAME draws every block of 256 entries, so big scenes keep more.
4. **A sprite of several blocks**: the tile's row number wraps inside its digit in the study, and carries in MAME.
5. **When the palette is copied**: in the vertical blank in the study, at once in MAME, whose authors say that it fixed glitches in one introduction.
6. **A palette copy of one section**: one page in the study; a note in MAME says none seems to be copied.
7. **Brightness**: the lowest level is 1/3.2 of the highest in the study, 1/3 in MAME.
8. **The CPS-B-21's ID when a game sets none**: 0 in the study, all ones in the table made from MAME.
9. **The star fields' height**: 512 lines in the study, the lower half from another place in the ROM; 256 lines, repeated, in MAME.
10. **When an MSM6295 voice starts and stops**: OKI's 1994 data book, as another project quotes it, has a voice stop at the next sample, report itself busy 60 or 75 clocks after the command, and sound 192 or 240 clocks after it. Here, as in MAME, both happen at once. The code follows MAME in this one until the book itself has been read.

`arcrun -mame` puts MAME's way in for 5 and 7, takes out the CPS-A's hold on the bus, which MAME hasn't, and draws all of a picture at its end as MAME does, not line by line, so that the rest can be compared.

## Not known

- **Reads that nothing answers** give 0 here on the 68000's side. A real board gives whatever is left on the bus.
- **Waiting states**: whether the ROM boards or the work RAM make the 68000 wait. A speed test on a board would say.
- **How loud the MSM6295 is against the YM2151**, and what the MSM6295 does when four voices add up past its 12 bits.
- **The QSound Z80's shared RAM**: whether an access from the 68000 makes either processor wait.
- **When the stars' color count starts**: at power here, a frame away from MAME's, so one frame in 16 has other star colors than MAME's.
- **What the video leaves out**: `docs/cpsvideo.md`, "Not done".

## Licenses

- The older CPS-B chips' register places come from MAME's table. The study (its versions page) only says that they are fixed in each version.
- A set whose driver is GPL-2.0-only or GPL-3 needs a decision before its board is written. None of CPS1's is.

# Seta's boards

The boards with an X1-001 and X1-012, those of `kiwame`, those with an X1-020 (a DX-101 or DX-102) and the SSV. No maker's document was found but Toshiba's for the TMP68301 and NEC's for the processors; what follows is what MAME's authors guessed, or what is done another way here and why. `arcrun -mame` puts MAME's way in for the second list.

## Guesses that a real board, or a video of one, would settle

- **All of them, the picture rate**: 8 MHz through 512 clocks and 264 lines is 59.19 Hz, and through 272 lines 57.45 Hz. These fit the rates that were measured, so the boards that are taken for 60 Hz probably have one of them too.
- **`atehate`, `blandia`, `wrofaero` and others with two interrupts**: that they come at lines 240 and 112.
- **The X1-010 with a pitch of 0**: plays like a pitch of 4 here, as in MAME. Two early boards use it.
- **`blandia`**: how the second palette goes into the layers' six-bit tiles.
- **`extdwnhl`, `sokonuke`**: a read of the watchdog's place must give ones there. Whether it does on the other boards isn't known.
- **`jockeyc`**: its watchdog's time (its own test wants less than 2.5 seconds).
- **`inttoote`**: its protection. The program's test of it is left out, and one wait changed, as in MAME.
- **`calibr50`**: what asks its 65C02 for interrupts: 4 a picture here, 240 a second in MAME.
- **`grdians`, `penbros` and all with an X1-020**: when the chip takes the list of sprites, and that the blank lasts 2,500 microseconds.
- **`pzlbowl`**: that bit 7 of its coin port shows the blank. MAME gives random numbers.
- **SSV, interrupts**: cause 3 is the blank. Cause 2 (`pastelis`) is taken at line 120 and cause 1 (`twineag2`, `ultrax`) at line 0. Which cause the sound chip has on `srmp7` isn't known.
- **`drifto94`, `twineag2`, `stmblade`**: the DSP's clock, 10 MHz here, and what `drifto94` and `stmblade` read at 510000 and 520000, which gives random numbers here as in MAME.
- **`sxyreact`, `sxyreac2`, `gdfs`**: the clocks of the converters that read the dial and the guns.
- **SSV, the picture**: which bits of a layer's register move it by how much, `vasara`'s 16 dots when it is turned over, and how the shown window follows from the registers.
- **`jsk`**: the clock of its V810 and how the two processors wait for each other's words.
- **`setaroul`, `endrichs`, `reelquak`, `telpacfl`, `namcostr`, `staraudi`, `blnctry`, `meosism`** and their kin: have no board here; most need a flash memory, a hopper or a camera.

## On purpose not as MAME has it

- **All of them**: what a program changes in the middle of a picture shows from that line on.
- **Boards with an X1-020**: a tile that is drawn smaller or larger has no gaps between it and the next, and a tile at the edge of a window is cut there. MAME draws it whole.
- **`deerhunt`, `turkhunt`, `wschamp`, `trophyh`**: the second row of switches is read through the TMP68301's port. MAME has them at the lines that are written, so they do nothing there.
- **`gdfs`**: a sprite of the ST-0020 is grown or shrunk as a whole and not tile by tile; its gun converter starts when its line falls.
- **SSV, the interrupts' enable register**: a cause that came while it was off isn't heard of as soon as it is let in, only with the next event. That is MAME's guess, and `koikois2` and three more need it.
- **SSV**: a strip of a layer is 64 lines high. MAME draws one more. Only the causes that a program lets in ask for an interrupt.


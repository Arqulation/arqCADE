# Incredible Technologies' boards

The drivers are in `src/itech`: `capbowl`, `itech8` and `itech32`. `itech` is the TMS34061 of the first two, `sensors` what tells the 8-bit boards of a ball, and `it42` the picture generator of the 32-bit ones.

`drivedge` isn't here: it draws in three dimensions, with two TMS320C31s.

## A document says one thing and MAME another

- **`capbowl`**: its program asks the TMS34061 for 506 dots by 263 lines at 8 MHz, which are 60.11 pictures a second. MAME has 57.
- **`itech8`**: the programs ask for 382 clocks by 263 lines at 6 MHz on the narrow boards, and for 255 clocks of two dots at 8 MHz on the wide ones: 59.72 and 59.64 a second. MAME has 60.
- **`itech32`**: 15.657 kHz and 59.7612 Hz have been measured. That is a line of 511 dots, where the programs' numbers and MAME say 508.

## Guesses that a real board, or a video of one, would settle

- **`itech8`**: how long the blitter takes. MAME's table of measured times fits a few clocks less than its formula.
- **`itech32`**: how long the IT42 takes. It is done at once, as in MAME.
- **`shoottv`**: when its two interrupts for the guns come. MAME's lines are taken.

## On purpose not as MAME has it

- **`stratabs`**: MAME doesn't know how its controls are wired. Its Z80's program reads a trackball, and it is given one.
- **`slikshot` and its kin**: the Z80 is told that it may send by the board's own pulse. MAME goes by where the Z80's program is.
- **`itech8`**: the ticket machine's switch is at the bit that the sound programs read.

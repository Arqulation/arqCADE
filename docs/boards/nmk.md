# NMK's and UPL's boards, and their copies

The driver is `src/toaplan/nmk16` with `nmkvideo` (the picture), `nmkside` (what makes the sound) and `nmkguard` (the controllers). The controllers' processor, a TLCS-90, is `src/tlcs90`; the bank chip of the samples is `src/nmk112.h`.

## A document says one thing and MAME another

- **The sprites' chip**: UPL's manual counts 128 clocks for each tile of 16 by 16 dots, and the time of the list's copy, 694 microseconds, in which the 68000 stands still. The code follows it. MAME counts one column and one row less, and leaves the 68000 running.
- **The TLCS-90**: Toshiba's data book is followed for the second pair of timers, the prescalers, when the NMI comes, CPIR, DAA's flags and what the output ports read as. `arcrun -mame` puts MAME's way in.
- **Interrupts out of a PROM** (the boards whose NMK902 counts by one): MAME's notes and its code start at different places of that PROM. The notes' lines are taken (16, 68, 196, 240, and the copy at 242); by the code the blank's interrupt would come at line 28.

## Guesses that a real board, or a video of one, would settle

- **`tharrier`**: what its controller does. Its program hasn't been read out. What the 68000 says to it and waits for is plain from the 68000's program, and the controller here follows that exchange. MAME gives 15 bytes in turn.
- **`powerinsb`, `powerinsc`, `tdragon3h`**: what plays their music. Their sound programs are the originals', which go by the timer of a YM2203 that these boards haven't got. The program asks for 67.64 interrupts a second, and gets them here. MAME gives 120 to the first two and none to the third, which is silent there.
- **Whether both halves of a controller's byte in the 68000's RAM are written.** They are here.
- **`acrobatmbl`**: two calls of its program go into RAM that a PIC writes. That PIC hasn't been read out; what stands there is MAME's.
- **How loud the parts are against each other**, on every board with a YM2203 and two MSM6295s: MAME's shares.

## On purpose not as MAME has it

- **`powerinsc`** is drawn. The four planes of its sprites are in the two bytes of the words of the ROM's lower and upper half, with all bits turned over; the background has its nibbles exchanged, and the characters of the text are behind the background's. After that all tiles but 113 are those of `powerins`. MAME doesn't have this set working.
- **The guard's bus requests** are granted when it asks for the 68000's bus, and not at every other look.

## Pictures that part from MAME's and need nothing done

- **`hardhea2b`, `macrossbl` and `tdragonb2`** don't work in MAME, and no better here: the second has wrong tiles and the third no sound.
- **`vandykeb`** and **`tdragon3h`** have no sound in MAME.

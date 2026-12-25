# Toaplan's boards, and those of its successors with the same chips

The drivers are in `src/toaplan`: `tp2` with `tp2sound` and `gp9001` (the boards with one or two GP9001s), `toaplan1` with `scu` (those of 1988 to 1991), `twincobr` (those with a TMS320C10 for their enemies' sums) with `dsp`, and `slapfght`. All sets that MAME has working run, with the same pictures as there but for those named below.

## Guesses that a real board, or a video of one, would settle

- **`bbakraid`**: how often its sound program is interrupted. 32 MHz / 6 / 12000 is taken, as in MAME, which calls the divider unverified.
- **`twincobr`, `ktiger`**: how many lines a second. MAME's note says 15,282, and what the program writes into the CRTC gives 15,695, which is taken here.
- **`getstarb1`**: what holds its first Z80 up. In place of the sum over its whole ROM this copy looks 16 times at two bits of a PAL, and then asks at once what the sound's Z80 has found of its own ROM, which takes that one 0.11 seconds. So the PAL's bits must go on slowly, at least 7 ms each, or something else holds the Z80. Here, as in MAME, one byte of the program (6D56) is changed instead.
- **`tigerhb4`**: how its 68705 is wired. The chip's program is known, and answers what the main program asks first. Then the program says that the hardware is bad. MAME doesn't run it either.
- **`fshark`**: what the latch behind the TMS320C10's interrupt holds at power. It is taken as high: were it low, the chip would do sums all through the 68000's memory test and spoil it, and the program's first order would be no fall of the line and get lost.
- **How long a GP9001 takes over its list of sprites.** 32 clocks for each tile are taken, as in MAME, which asks for a measurement.
- **`perfrman`, `perfrmanu`**: the clocks of both Z80s. The crystal has 16 MHz; that they get a quarter and an eighth of it is a guess, as in MAME.
- **`pipibibsbl` and those like it**: how many lines and dots their picture has. 28.322 MHz / 4, 450 dots and 262 lines are taken, as in MAME, which calls them a guess.
- **`enmadaio`**: what its sensor measures. It is a dial here, as in MAME. How its MSM6295's pin 7 is wired isn't known either; it is taken as low.
- **`truxton2` and the other boards with samples**: how loud the MSM6295 is against the YM2151. MAME's shares are taken.

## On purpose not as MAME has it

- **What the 68000 does while the TMS320C10 works** (`twincobr`, `fshark`, `wardner`, `demonwld`): it stands still only while that chip has its bus. In MAME it stands still for the whole job.
- **The TMS320C10**: the overflow of ADDH, the flag of SUBC and the cycles of a branch that isn't taken follow TI's manual.
- **The HD647180X's Z180**: its cycles follow Hitachi's manual of January 1988. MAME's differ for RETI, repeated LDIR and its like, OTIM, the TST instructions, and interrupts.
- **`batrider` and `bbakraid`** have the GP9001's own buffer for its sprites, as every board with that chip does. MAME draws these two without it, a frame sooner.
- **Colors and scroll registers that change while the picture is drawn** act from the line on where the beam is.
- **The GP9001's interrupt** comes with the first line of the blank, where the chip takes its list of sprites too. MAME's blank begins ten lines later than the interrupt.
- **`truxton2` and the boards with its text layer**: a line of the text is turned by its own word. MAME turns all lines by the first one's.
- **`perfrman`**: turned by its switch, its sprites stand where the picture is. MAME turns them round the middle of a wider one.
- **`twincobr`'s coin locks** are locks. MAME has them as counters.
- **`wardner`, `wardnerb`, `wardnerj`, `pyros`**: the lower map shows what was written into its second bank. MAME marks a cell outside of the map as changed then, and goes on showing the old one during the memory test.

## Pictures that part from MAME's and need nothing done

- **`outzoneb`**: its sound's Z80 reads the controls in the YM3812's timer interrupt, which isn't tied to the picture. By MAME's long turns a press is seen a frame sooner or later now and then. With short turns in MAME too, all pictures are the same.
- **`fsharkb`**: the 68000 clears its sprites in the blank once the TMS320C10 is done, and whether the blank is still on then decides over a frame. With short turns in MAME too, all pictures are the same.
- **Random numbers from the Z80's R**, which counts the opcodes: `slapfigh`, `tigerh`, `getstarj`, `perfrman` and those like them.
- **`pipibibsbl2`** and **`tigerhb4`** stand still, here and there. `nprobowl` and `probowl2` don't work in MAME and aren't here.

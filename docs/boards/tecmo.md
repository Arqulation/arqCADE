# Tehkan's and Tecmo's boards

The drivers are in `src/dataeast`: `senjyo` (also starforc and baluba), `tehkan` (bombjack, solomon, pbaction), `tehkanwc` (also gridiron and teedoff), `tecmo` (rygar, silkworm, gemini, backfirt), `gaiden` (also wildfang, raiga, drgnbowl and copies of the first), `tecmo16`, `tbowl`, `spbactn`, `wc90`, `wc90b` and `tecmosys` (deroon, tkdensho). `tecmospr` draws their chained sprites, `tecmomix` adds the light of two pictures, and `crossed` puts copies' ROMs right whose wires are crossed.

## Guesses that a real board, or a video of one, would settle

- **`solomon`**: what is at E603. The program reads it in two places. MAME gives 0 at one and a bit of the BC pair at the other, so that the title and some scores don't clear the screen. So does this.
- **`shadoww`, `wildfang`, `raiga`**: the program of their guard, an 8749, hasn't been read out. It gives the addresses that the game jumps to, and those are known only for the codes that somebody has seen.
- **`deroon`, `tkdensho`**: the program of their microcontroller hasn't been read out either. Its answers are MAME's. Their watchdog resets the board after 400 frames, which is MAME's guess; `tkdensho` waits for that once after it has filled an empty EEPROM.
- **`bombjack`, `solomon`, `pbaction`**: their frames have 264 lines of 384 dots at 6 MHz, 59.19 a second. MAME has 60 for the last two.
- **`tbowl`, `wc90b`**: how many frames they have a second. MAME's 60 is taken.
- **`spbactn`'s MSM6295**: its clock and the pin that halves it. MAME's are taken.

## Pictures that part from MAME's and need nothing done

- **`gemini`, `geminij`, `tbowl`, `twcup90` and its clones** take their random numbers from the Z80's R register, which no two emulators have alike.
- **`spbactnp`**: a board with two screens, whose pictures MAME shows a frame later than those of others.

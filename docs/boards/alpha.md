# Alpha Denshi's boards

The drivers are in `src/dataeast`: `champbas` (also talbot and exctsccr), `equites` (also gekisou, bullfgtr, kouyakyu, bngotime, splndrbt and hvoltage), `alpha68n` (kyros, sstingry, jongbou, paddlema, tnextspc), `alpha68k` (timesold, btlfield, skysoldr, goldmedl, skyadvnt, gangwars, sbasebal) and `meijinsn`. `adsound` makes the sound of `equites`' boards, `src/alpha8201` is the microcontroller that `champbas`, `equites` and their kin have, and `src/i8155` a chip with ports, a timer and RAM. The sprites in columns are in `alphaspr`, on `src/alpha/columns.h`.

## Guesses that a real board, or a video of one, would settle

- **`champbas`, `talbot`, `exctsccr`**: 264 lines of 192 ticks at 3.072 MHz, 60.6 frames. MAME has rounder rates.
- **`exctsccr`**: how often its sound's processor is interrupted, which is the tempo of its music. MAME's 75 times a second are taken.
- **`equites`, `gekisou`, `bullfgtr`, `kouyakyu`, `splndrbt`, `hvoltage`**: how far the trimmer is turned that sets the MSM5232's clock. MAME has it from a recording of each game. Their cymbals are the same chip's noise through circuits that nobody has measured: MAME's guess.
- **`bngotime`**: the clocks of its sound.
- **`splndrbt`**: what makes its large sprites narrower isn't known, so that is spread evenly, as in MAME. A ROM says which lines are left out of their height.
- **`timesold`, `btlfield`, `skysoldr`, `goldmedl`, `skyadvnt`, `gangwars`, `sbasebal`, `kyros`, `jongbou`**: the programs of their microcontrollers haven't been read out. What they answer about the coins, and by which number the program knows that it has the right one, is MAME's. `sbasebal`'s program finds that it hasn't, and MAME's way around that is taken. (`sstingry`'s 8748 has been read out and runs its own program.)

## On purpose not as MAME has it

- **`jongbou`**: one of its switches says how many credits a coin gives, as its own list has it. MAME takes three switches for that, as on the other boards.

## Pictures that part from MAME's and need nothing done

- **`champbasj`, `champbb2`, `champbb2j`** take their random numbers from the Z80's R register, which no two emulators have alike.

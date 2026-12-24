# SNK's boards before the Neo Geo

The drivers are in `src/dataeast`: `miconkit` (1978), `snk6502` (1980 to 1983), `lasso`, `munchmo`, `mainsnk`, `snkz80` (all with two Z80s for the game, from marvins to ikari and its kin), `snk68k` (ikari3, pow, streetsm, searchar, prehisle, bbusters, mechatt) with `snksound`, and `midas`, which is Andamiro's. `alphaspr` draws the sprites in columns that SNK's and Alpha's boards have in common, on `src/alpha/columns.h`.

## Guesses that a real board, or a video of one, would settle

- **`lasso`, `chameleo`, `wwjgtin`, `pinbo`**: how many frames they have a second. MAME's rates are taken, which it has from how long a tune takes.
- **`mainsnk`, `miconkit`**: MAME's 60 frames, and for the second one its blank of 2.5 milliseconds.
- **`bbusters`, `mechatt`**: taken for the same 264 lines of 384 dots at 6 MHz as `ikari3` and `prehisle`, 59.19 frames. MAME has 60.
- **`sasuke`, `satansat`, `vanguard`, `fantasyu`, `pballoon`, `nibbler`**: the ROM of the chip that speaks hasn't been read out, and most of the noises haven't been measured. Both are played from the recordings that MAME uses. Without that pack a game has its tunes, and the noises that are known.
- **`livequiz`**: two PIC12C508s watch over it. How they are wired isn't known, so the program's question to them is left out, as in MAME.
- **`hammer`**: how long its motors take from one change of their switches to the next. MAME's five seconds for a prize, and a fifth of one for a ticket, are taken.

## On purpose not as MAME has it

- **`jcross`, `sgladiat`, `hal21`**: the command for the sound's processor. One flip-flop asks for its NMI and is the bit by which the main program sees that the last command hasn't been read yet; reading the command clears it. MAME clears that bit too early, at a read of another address by which the NMI's routine begins. A command that comes in between would be lost.
- **`sasuke`, `satansat`, `vanguard`, `fantasyu`, `pballoon`, `nibbler`**: what is written to the voices counts from that moment. MAME brings the voices up to date a few thousand times a second.
- **`midas`**: tile numbers past the end of the ROM begin again at its start. MAME reads what lies behind it.

## Pictures that part from MAME's and need nothing done

- **`alphamis`, `arian`** take their random numbers from the Z80's R register, which no two emulators have alike.
- **`ikari`, `victroad`, `fsoccer`, `dogosokb`**: while the program tests its memory, one or two pictures show other sprites than MAME's, for the sprites are shown as the test leaves them.

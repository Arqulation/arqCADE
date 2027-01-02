# Universal's boards

The drivers are in `src/universal`: `ladybug` (also `sraider`), `zerohour` (also `redclash`), `mrdo`, `docastle` and `cheekyms`. `src/classic/cosmic` has the older ones with a TMS9980 or a Z80: panic, cosmica, magspot, devzone and nomnlnd.

## A document says one thing and MAME another

- **`docastle`**: its schematics take the interrupt from the 6845's CURSOR pin, and MAME from the blank. MAME's way is taken.

## Guesses that a real board, or a video of one, would settle

- **`redclash`**: its beeper and what moves its background.
- **`mrdo`**: its PAL's dump can't answer as the program expects: two outputs are always 1, and five have no products. The sets with a PAL have MAME's rule, and those with a GAL their own fuses.
- **`cosmica`, `panic`**: how they sound. Recordings are played where the player has them, as in MAME; otherwise they are silent.
- **`cheekyms`**: what bits 3 and 7 of its color PROMs are for.

## Pictures that part from MAME's and need nothing done

- **`kickridr`**: two Z80s take turns of other lengths here, and a random number of the game hangs on that.

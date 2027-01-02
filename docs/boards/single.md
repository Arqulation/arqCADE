# Boards with a driver of their own

One board, or a maker's few, to a driver. In `src/misc`: `alinvade`, `bloodbrom`, `cchasm`, `efg8080`, `flipjack`, `kontest`, `laserbat`, `lazercmd`, `mugsmash`, `shougi`, `tatsumi`, `tattack`, `tiamc1`. `src/pgm/igsfear`, `src/taito/galastrm` and `src/irem/m62blit` (the part of `bkungfu`'s board that `m62` hasn't) belong here too. `src/cpuxa` is Philips's XA for any board, `src/misc/tzbx15` Tatsumi's sprites.

## Guesses that a real board, or a video of one, would settle

- **How many pictures a second**: 60 is taken for most of them, as in MAME, since nobody has measured one.
- **`alinvade`**: where the strips of colored glass lie, and what is in its PROM, which nobody has read.
- **`tiamc1`**: the lock of its coin slot, and how its two 8253s are mixed.
- **`laserbat`, `lazarian`**: the SN76477. Nobody has worked out how the board sets it, so it is silent, as on MAME. The bit of the S2636 that tells of its blank is a guess too.
- **`tattack`**: what makes its sounds. Recordings take their place.
- **`foolrace`**: its sound, which nobody has traced.
- **`cchasm`**: the clock of the sound board's 6840.
- **`apache3`, `roundup5`, `cyclwarr`**: what some inputs are wired to that their programs read and do nothing with.
- **`fearless`**: when the sound's processor is interrupted by the main one.
- **`galastrm`**: how its picture turns as a whole, and which of the TC0610's two halves lies in front where its registers don't say.

## On purpose not as MAME has it

- **`mugsmash`**: the front map moves with the picture that its registers were written for. MAME sets its scroll when the back map's registers are written, so it is a picture late.

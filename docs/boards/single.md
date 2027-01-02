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
- **`galastrm`** is 11 dB louder: its volume chip is counted once, as `src/taito/en.c` explains.
- **`lazercmd`** sounds the same but up to 5 dB louder: four outputs of nearly full loudness are added, which MAME's output clips.

## Where the pictures part from MAME's

Each of these shows the same pictures as MAME for a while, and then goes its own way since something takes a little longer or shorter there. Which of the two is nearer to the board isn't known.

- **`bbonk`** (after 1,440 pictures in play), **`galastrm`** (1,445), **`cyclwarrb`** (1,355), **`cyclwarr`** (768): a picture more or less, and the program's chance numbers follow.
- **`mjzb`** (870): its tiles are shuffled by the time that has gone by.
- **`apache3`** (540): MAME needs two or three pictures for each one of the title, ours needs one.
- **`roundup5`, `icescape`**: from early on. MAME marks both, and `apache3`, as not working.

# Psikyo's boards

The drivers are in `src/toaplan`: `psikyo` (the 68EC020 boards) and `psikyosh` (those with an SH-2), whose pictures `ps6406` and `ps6807` make. The YMF278B is `src/ymf278b`, the PIC16C57 `src/pic16c5x`, and the SH-2 is Arqulators', through `src/cpush2`.

## Guesses that a real board, or a video of one, would settle

- **`s1945`, `tengai` and their clones**: what bit 2 of C00003 says. Probably that the sprites' chip is copying its list. It is the other way round at every read here, as in MAME; the programs only wait for it to change.
- **`tengai`**: what port C of its PIC16C57 is wired to. Its program never needs an answer from there.
- **`tengaij`**: its first screen is black here, as in MAME. On the board it is said to have a blue gradient.
- **The PS6406B's bits that turn the picture round** (C000 of its register 3). They do nothing here, as in MAME.
- **How long a DRAM's refresh holds the SH-2.** 6 of 456 cycles by its registers; it isn't counted.
- **`s1945bl`**: how many frames a second this copy's screen has. 59.3 are taken, as in MAME.
- **How loud the YMF278B's FM half is against its samples.** MAME's shares are taken.

## On purpose not as MAME has it

- **The SH-2's bus.** Every access costs what the SH7604's manual says for the kind of memory that the program has set up in BCR1, BCR2, WCR and MCR: 5 or 6 cycles for a word of the DRAM, 14 or 15 for a line of the cache. In MAME they cost nothing, so that the memory tests are over sooner there and a crowded scene slows down less.
- **The YMF278B's envelopes** go at the speed that its manual gives, 89.2 seconds for 90 dB at rate 4. In MAME they are twice as fast. `arcrun -mame` has them so too.
- **`tengai`'s guard**: its PIC runs its own program. MAME plays its part by what the main program asks for. The sets whose PIC nobody has read out (`s1945` and its clones) have that here as well.
- **The PS6406B's first sprite** can hide others and be hidden, as every other one. MAME counts them from 0, and 0 means "none" there.
- **Two screens on one board** (`hotgmck` and those like it): an option shows one of them alone.

## Pictures that part from MAME's and need nothing done

- **Random numbers.** Every program of these boards counts how often its loop that waits for the blank went round, and makes its random numbers from that. No two emulators count the same. With one number for that count in both (`kit/patches.txt`), the games are played alike.
- **`soldivid`, `s1945ii`, `sbomber`, `gunbird2`, `loderndf` and their clones**: in play some scenes come a frame earlier or later than in MAME, and a fade a step sooner or later. That is the SH-2's bus alone. With the processor 12 to 25% quicker here, which is about what MAME leaves out, 97 to 100% of the pictures are the same.
- **`s1945bl`** sounds sharper than in MAME: its MSM6295 makes 6,060 samples a second, and the way from one to the next is a straight line here and a curve there.
- **`tengaibl`, `s1945iiibl` and `s1945iiibla`** don't work in MAME and aren't here.

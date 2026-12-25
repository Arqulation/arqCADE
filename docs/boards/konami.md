# Konami's boards

The drivers are in `src/konami`, a file for each group of boards that share their chips; `src/konami/boards.inc` says which of MAME's files each stands for. The chips have files of their own beside them: the 052001 and 053248 (`cpukonami`), the 007232, 053260, 054539, 051649 and 005289 for the sound, and the picture's chips from the 005885 to the 055555. `small` and `smallsound` are the common part of the small boards, `k16` that of the 68000's.

`combatscb` and `dbz2bl` have no board: both are copies on hardware of their own, and MAME has them as not working.

## A document or a PROM says one thing and MAME another

- **The priority PROMs of the 051960's boards** are dumped, and they can be read: their lines are a dot of each layer, some bits of the sprite's color, and the shadow. `mixprom` uses them. They agree with MAME's rules nearly everywhere. They differ on `aliens` and `crimfght` (sprites with the color bytes 3x, 5x and 7x stand before a text's dot), on `blockhl` (six orders, of which MAME has the two that one bit chooses), on `spy` (MAME takes one map as solid), and on `tmnt` and `mia` (which layer's color 0 is seen where nothing has a dot).
- **Frame rates**: the programs of `moo` and `bucky` ask for 59.185 a second (MAME: 60), and those of `dbz` for 54.07 (MAME: 55).
- **`moo`'s family, `mystwarr`'s family, `dbz`, `xexex`, `hexion`**: the picture's timing is what the program writes to the 053252, from the start on. MAME begins with another and changes over.

## Guesses that a real board, or a video of one, would settle

- **052001**: how long its instructions take. MAME's numbers are taken, and they are a 6309's.
- **051550**: the watchdog's three seconds.
- **052591 (`thunderx`, `spy`, `hexion`)**: what its programs do is simulated as MAME does it. Its interrupt comes 100 cycles later on `thunderx` and at once on `spy`; nobody has measured either.
- **`bottom9`, `88games`**: what line 7 of the first one's priority PROM and line 5 of the other's are.
- **`chqflag`**: the levels of light and dimming, and which half of the volume byte is the left side's.
- **`simpsons`, `vendetta`**: how long the copy of the sprites' list takes.
- **`surpratk`, `lethalen`**: a shadow lowers only red.
- **`tmnt2`, `ssriders`**: the Z80's waits, and the 053990's curve of zooms.
- **`glfgreat`, `prmrsocr`**: the 8 that is added to a map's colors.
- **`punkshot`**: what an address without anything behind it reads as.
- **`xmen6p`**: how the 053253 shows its two screens.
- **`gijoe`**: what its 054157 goes by for the ranges of banked tiles, and why its maps lie elsewhere while the first one's scroll is 2.
- **`xexex`, `moo`, `asterix`**: which bits or addresses are the watchdog's.
- **`martchmp`**: a shadow of -80, two commands of the 055550, and how long that chip takes.
- **`mtlchamp`**: how the 054338 adds two dots while its bit 1 is off. One scene of the program fits only the way that is taken, and another one speaks against it.
- **`dbz`**: MAME draws a third map with the sprites' number, which is probably not wired.
- **`mystwarr`'s family, `moo`**: which of two maps keeps a page that both have; how a map of lines lies when the picture is turned.
- **The 054539**: its shortest echo. **The VLM5030**: its noise.
- **`hcastle`, `bladestl`, `nemesis`**: the resistors and filters behind their voices.
- **`nemesis`**: whether sprites come a frame later. **`bubsys`**: how long the bubble memory takes for a page. **`hcrash`**: its converter's clock.
- **`twin16`**: how long the sprite chip is busy, and how dark a shadow is.
- **`wecleman`**: the picture's timing (60 a second, 256 lines), when its interrupts come, what moves the clouds, and how they blend.
- **`combatsc`**: the PROM for the targets, and the trackball's counters.
- **`jackal`**: the halves of small sprites. **`ddribble`**: the speech chip's busy line, which is a random number in MAME.
- **`jailbrek`**: how wide a column that scrolls is. 8 dots are taken; MAME has 16.
- **`hexion`**: its dot clock, 12 MHz. **`pooyan`**: 264 lines. **`rocnrope`**: the byte at 703d. **`psurge`**: the chip at 6004.
- **`junofrst`**: its blitter takes no time here. **`tutankhm`**: whether its stars stand behind a dot on their left.
- **`yiear`**: sprites from entry 26 on lie a line lower, as MAME has it. **`sbasketb`**: whether its interrupt is held until it is taken.
- **`hyprolyb`, `hypersptb`, `merlinmm`, `divebomb`, `gberetb`**: copies whose clocks are guesses. The colors of `mastkin` are made up: its PROMs aren't dumped.

## On purpose not as MAME has it

- **`ssriders2`, `ssridersb`**: copies that don't work in MAME. Their programs say where their chips' registers are and how the sprites' ROMs are laid out, and they run by that. Three sprite ROMs of `ssridersb` are bad dumps.
- **`farwest`**, a copy of `ironhors`: the same. Its ROM 001 holds the lowest bit of a sprite's dot, and its color PROMs' address lines are turned over.
- **`xmenabl`**, a copy of `xmen`: a word in its list of sprites is a mask of the lines or columns that are drawn. With that its sprites are whole.
- **`gberetb`**, a copy of `gberet`: its PROMs hold the original's tables with lines and bits turned over. Read so, its colors are the original's.
- **`moomesabl`**, a copy of `moomesa`: its interrupt of level 4 copies the list of sprites and has to come before level 5. In MAME it comes after it, and no sprite is seen. Its own sprites aren't dumped, and the original's are taken.
- **`combatsct`**: the second player's trackball is read like the first one's. MAME leaves it out.
- **`lethalen`, `dbz`, `dbz2`**: the processor can read the tiles' and sprites' ROMs, as the programs' tests expect, and the tests say that all is well.
- **`mystwarr`'s family** has watchdogs, which MAME leaves out.
- **`martchmp`**: its maps and sprites lie seven lines higher and lower than in MAME, whose picture cuts its last line of text in half.
- **`mystwarr`'s family**: how bright sprites are is what the program writes for them. In MAME they are as bright as the map that was drawn last.
- **`metamrph`, `viostorm`, `dbz`**: the interrupts that stand at guessed lines in MAME come when the chips say so: with the blank, and when the list of sprites has been copied.
- **`glfgreat`**: the board asks which dot of the ground the ball is over. MAME looks 96 dots too far right.
- **`nemesis`' boards**: a scaled sprite of a turned picture has its place by the size that is drawn. MAME rounds the two differently.

## Pictures that part from MAME's and need nothing done

- **`reaktor`**: its stars stand where a count says that its main loop makes while it waits.
- **`ddribble`**: its three programs hand each other a short flag. In MAME, which lets them run in turns, one misses it and the game stands still. With shorter turns it shows the same as here.
- **`konamigt`**: MAME draws a gear lever into the corner of the picture.
- **`devilw`, `majuu`**: two 68000s watch each other's memory. How finely they take turns decides in which frame one sees what the other wrote; with turns of the same fineness every picture is MAME's.
- **`cashquiz`**: its sprites' ROM isn't dumped. MAME shows them as noise out of memory that nothing was loaded into; here they aren't seen.
- **`chqflag`, `mia`, `tmht2p`, `jackal`, `combatsc`, `viostorm`, `bishi`**: where a round of the main loop takes about as long as a frame, a few cycles decide whether it is done in time. From there on the game is a frame apart, and each picture is one that MAME shows too, or would.
- **`hotchase`**: its program starts anew once in the attract mode, here a frame earlier than in MAME.
- **`mystwarr`'s family**: a few dots of the first line.
- **`ultraman`**: where no map lies, MAME leaves what the picture of two frames before had there.
- **The sound of all boards with a YM2151**: from 5 to 10 kHz it is 3 to 5 dB louder here. MAME takes the mean of each two samples first, which costs the highest octave.

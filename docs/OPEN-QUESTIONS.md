# Open questions

## A document says one thing and MAME another

The code follows the document in each but the last. A real board, or a video of one, would settle them.

1. **Row scroll**: 9 bits count in the silicon study, 16 in MAME.
2. **The sprite list's address**: rounded down to 16 KB in the study, to 2 KB in MAME.
3. **Sprite blocks in a frame**: at most 256 in the study. MAME draws every block of 256 entries, so big scenes keep more.
4. **A sprite of several blocks**: the tile's row number wraps inside its digit in the study, and carries in MAME.
5. **When the palette is copied**: in the vertical blank in the study, at once in MAME, whose authors say that it fixed glitches in one introduction.
6. **A palette copy of one section**: one page in the study; a note in MAME says none seems to be copied.
7. **Brightness**: the lowest level is 1/3.2 of the highest in the study, 1/3 in MAME.
8. **The CPS-B-21's ID when a game sets none**: 0 in the study, all ones in the table made from MAME.
9. **The star fields' height**: 512 lines in the study, the lower half from another place in the ROM; 256 lines, repeated, in MAME.
10. **When an MSM6295 voice starts and stops**: OKI's 1994 data book, as another project quotes it, has a voice stop at the next sample, report itself busy 60 or 75 clocks after the command, and sound 192 or 240 clocks after it. Here, as in MAME, both happen at once. The code follows MAME in this one until the book itself has been read.

`arcrun -mame` puts MAME's way in for 5 and 7, takes out the CPS-A's hold on the bus, which MAME hasn't, and draws all of a picture at its end as MAME does, not line by line, so that the rest can be compared.

## Not known

- **Reads that nothing answers** give 0 here on the 68000's side. A real board gives whatever is left on the bus.
- **Waiting states**: whether the ROM boards or the work RAM make the 68000 wait. A speed test on a board would say.
- **How loud the MSM6295 is against the YM2151**, and what the MSM6295 does when four voices add up past its 12 bits.
- **The QSound Z80's shared RAM**: whether an access from the 68000 makes either processor wait.
- **When the stars' color count starts**: at power here, a frame away from MAME's, so one frame in 16 has other star colors than MAME's.
- **What the video leaves out**: `docs/cpsvideo.md`, "Not done".

## Sega's and Taito's boards

No maker's document was found for any of these, so each of the lists below is what MAME's authors guessed, or what we did another way than MAME and why. `arcrun -mame` puts MAME's way in for most of the second list.

### Guesses that a real board, or a video of one, would settle

- **How many frames a second**, taken for 60: `lkage`, `buggychl`, `40love`, `bigevglf`, `exzisus`, `lsasquad`, `bking`, `ashnojoe`, `ksayakyu`, `superqix`, `gladiatr`, `nycaptor` and those on boards like theirs. For `flstory` and `ppking` a crystal and the usual counts were taken instead. `retofinv` was measured at 60.58 and `halleysc` at 59.5. The boards of `qix` follow what their programs write to the display chip.
- **Clocks**: every one of `exzisus`; the Z80s and sound chips of `ksayakyu`; the converter that reads pedals on the boards with two 68000s; the SN76489s' board of `slither`, whose picture may be made from its 21.3 MHz crystal too (59.5 frames a second and not 55.8).
- **How often a sound program is interrupted**: the boards of `flstory`, `bigevglf` (two a frame give a good tempo, but its own test then says that the sound is bad), `ksayakyu`, `retofinv` and the second board of `superqix`.
- **`benberob` and `halleysc`**: at which lines of the picture their three interrupts come, how the first of the two keeps one of them waiting while its chip draws, which bytes the chip's orders for tiles take their places from, and what the fourth sound chip was for, which no program known reaches.
- **What a write to F404 does** on `exzisus`: here, as on MAME, it starts the third Z80 anew, without which the RAM test fails.
- **Roads**: what is in front of what, line by line, is worked out from what the games look like. So are the heights, sizes and places of the TC0080VCO's backgrounds, and what the X1-001's RAMs hold at power.
- **The TC0360PRI**: its two numbers for the backgrounds go by which background it is, not by which is in front.
- **Taito's L System**: what the chip does with interrupts that are turned on before their vectors are there; its first two sources of interrupts; what B801 is for on `puzznic`.
- **How dark the unlit part of `pitnrun` is**, and its engine, which is an analog circuit that nobody has modeled.
- **Undumped chips**, for which the programs that talk to them had to say what they do: the 8741s of `ppking`, the 8742 of one of the `arknoid2` sets, the 68705 of `msisaac`, a V25's table of instructions, and half of the two tables that `krame` is scrambled with. Where nobody has worked them out, the 6809s get the byte 63 here, as on MAME, which is hardly ever the right instruction.
- **`wgp`**: how far its picture leans was worked out from the program's own routine. What three of the chip's registers do, how it tells small sprites from large ones and what its pan chip does isn't known. MAME says that none of its sets work.
- **The volume chip on the sound side of the F3 and the SZ boards**: it is counted once here, as an analog chip after everything else, and twice on MAME. That makes most of them 7.5 dB louder here, and a few whose programs turn it further down 15 to 21 dB. `cbombers` sets it to a third by itself, whatever its cabinet's knob says.
- **Analog filters** behind the sound chips are left out nearly everywhere, as they are on MAME. System 16B's output stage is there, by the parts that MAME's circuit of it lists. Its author marks two of the capacitors and the volume knob as not verified.

### On purpose not as MAME has it

- **When things happen in a frame.** A frame here begins at the blank and the picture is made as the beam goes where a board can change it on the way. MAME makes most of these pictures at once.
- **How often processors take turns.** Where two share RAM they take turns of 60 to 250 clocks here, and on MAME often of 1/6000 of a second. On `exzisus` nothing longer than about 140 clocks works properly: a processor clears a flag and looks for the answer that soon. This moves what a board does by a frame here and there: `bshark`, `pbobble`, `ninjaw`, `bublbobl`, `tokio`, `flstory`, `nycaptor`, `40love`, `fieldday`, `undoukai`.
- **`arkanoidj` and `arkanoidja`** have their guard check the whole program at the start, a byte at a time. By MAME's longer turns that takes 140 frames more.
- **`halleysc`**: the chip interrupts the 6809 when it draws an object onto one of the other side, with its number in FF8B, which is what the program's routine for that interrupt reads. MAME keeps a list for the program's main loop, and leaves the ship's flame out of it. With the flame left out here too, 3,000 frames played with the same presses had the same hits both ways and ended on the same picture with the same sound. It counts here: the program finds nothing near the ship then and goes on.
- **`benberob` and `halleysc`**: their sound program can shut out the interrupt that says a command is there. One that comes meanwhile waits here.
- **`sz.c`**: the boards of `groundfx` and `undrfire` mix their backgrounds and sprites by a RAM at B00000 that MAME leaves alone. The rules here come from what the two games write there, and MAME has one for each of their scenes. The landscape at the start of a race is seen here and not on MAME.
- **`wgp`**: the picture leans, and is as large as the program asks.
- **`bking`**: its objects are lines to one PROM of colors, which decides what is seen where several are. MAME draws one over the other. Its blue goes through its own resistors.
- **`ksayakyu`**: its screen is seen in a mirror. The picture is the right way round here.
- **`ashnojoe`**: bit 0 of 04A00A says that the sound's Z80 hasn't taken the last command yet.
- **`gladiatr`**: the blank sets a latch that asks the second Z80 for its interrupt and that its program clears. The main program can reset that Z80 when it doesn't answer.
- **`superqix`**: the plunger's switch and the way it counts.
- **The SJ system**: two sprites that touch across the middle of the screen do touch. The guard's first port starts high: on MAME it reads as 0 at the first start, so that the guard goes into its test and the watchdog has to start everything again 130 to 178 frames later.
- **The ES5510**: registers of 16 bits are 24 bits to a sum, so that a carry isn't lost.
- **The F3's sprites** come one or two frames late by a table with the name of each game, as on MAME. What on the board makes the difference isn't known.
- **`pbobble2`**: one bit that its dump has lost is put right. Another set has the program whole.
- **`sharrier`**: its controller clears a mark in the 68000's RAM 0.3 seconds after power is on, and gives the game no stick when the mark isn't there. MAME leaves that one write out. Here the controller resets the 68000 while it has AF on its port 1, which it does once, just before, for a tenth of a second, and then waits for longer than the 68000's program takes to set the mark. What that port is wired to isn't known from any document.
- **`topspeed`**'s volume chips follow the curve that was measured on a TC0060DCA, as `opwolf`'s do on MAME, where this one has a straight line.
- **`arescue` and `f1en`**: the sound of both cabinets is heard, not only the first one's.
- **`hexa` and `brixian`** have their sound chip at 3 MHz, as in MAME 0.289. In 0.285 it is an octave lower.
- **Sega's sample chip** plays the last page of a sample too, as it did in MAME 0.285. In 0.289 it stops before it.
- **A save chip** only takes a clock that rises while it is selected, not one that rises with its select.

### Pictures that part from MAME's and need nothing done

- **Random numbers from the Z80's R**, which counts instructions: one more or less before an interrupt and they are others. `hwrace`, `bking3`, `kicknrun`, `mexico86`, `lsasquad`, `exzisus`, `ppking`, `gladiatr`.
- **Loops that count while they wait** and use the count: `pdrift`, `gforce2`, `gloc`, `strkfgtr`, `outrun`, `benberob` and `halleysc`, and `rachero`, which reads its wheel by a timer.
- **`bonzeadv`** picks one of several demonstrations by chance.
- **`landmakr`** clears its save chip at the very first start, while another part of the program is already using it. Which comes first is a matter of a few clocks, on a real board too.
- **`gunbustr`**: MAME 0.285, which the sets are compared with, shows its tiles a line higher than 0.289.
- **`hexaa`**: MAME takes its second Z80's clock chip for a guard, and the set doesn't run there.
- **`opwolf3`** with an empty battery RAM is upside down until its test menu has put the factory's settings in: on MAME too.
- **`bubsymphb`** shows nothing, here and there.

## Sound that parts from MAME's and needs nothing done

`tools/soundlike.c` compares two recordings: how alike they are, how loud, at which pitch and by which bands.

- **Above 8 kHz** everything has 2 to 6 dB more here. MAME's way from a chip's own rate to the mix's is duller.
- **Two voices of a sound chip on the same note** add up or cancel, by the moment at which a write reaches the chip. A list of `gladiatr`'s writes gave the same notes here and in ymfm, the canceled ones too. Played at 60 slightly different moments, 94 of 100 of them added up and 3 canceled. So its bass is a matter of chance.
- **Samples started anew without their decoder being cleared**, as the gunshot of `opwolfp` and `opwolfb` is: what is left in the decoder is another each time.
- **`hotsmash` and `pbillian`** play samples at 4 kHz, which are heard here as the steps that they are.
- **`slither`**: MAME has noise in its first two seconds.
- **A constant offset** in MAME's recordings, as `kabukiz` has from its converter, or a thump at the start, makes them look louder than they are.

## Licenses

- The older CPS-B chips' register places come from MAME's table. The study (its versions page) only says that they are fixed in each version.
- A set whose driver is GPL-2.0-only or GPL-3 needs a decision before its board is written. None so far is. Some of Taito's are GPL-2.0-or-later and one chip is LGPL-2.1-or-later, which go with this repo's own.
- The V25's table and the two tables of `krame` are work of MAME's authors, not something read out of a chip.

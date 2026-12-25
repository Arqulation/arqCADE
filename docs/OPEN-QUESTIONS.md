# Open questions

Capcom's, Sega's, Taito's and the small makers' boards are here, with the shared processors and sound chips. The other makers' are in `docs/boards`, one file each.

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

## Capcom's boards before the CPS, copies of the CPS1, and boards beside one

### Guesses that a real board, or a video of one, would settle

- **How long the hardware holds a processor**: while it copies the objects' list on the boards of `lwings`, `sidearms` and `tigeroad`, and when a program and the picture want the same memory. MAME leaves most of it out, and so does this.
- **`gng`**: what its color RAM holds at power. Shades are there here, so that the first test's text can be read.
- **`blktiger`**: how many of a color's dots are over the objects. Nobody has read that from a PROM.
- **`gunsmoke`**: bit 5 of its control byte. **`avengers`**: what E006 does. **`srumbler`**: how many frames a second.
- **`1942`**: how loud its PSGs are against each other. MAME has them at a tenth, through a resistor of 10 kilohms.
- **`fball`**: which half of its program runs, and its MSM6295's clock.
- **`sf`**: the clock of its 8751, and whether its second Z80 really comes 8,000 times a second. **`pushman`**: how long its guard takes. **`bionicc`** and `tigeroad`: how long the 8751 holds the 68000.
- **`supduck`**: whether the bit for the blank is on during it or outside, and what its other interrupt is for. **`madgear`**: a PROM for what is in front of what, which nobody has found a use for.
- **Copies of the CPS1**: for some, the tables of which layer is in front are guessed from what the game looks like (`wofr1bl`, `knightsb`, `sf2m1`). The PICs that play the voices were never read out. `fcrash` has two bits at its MSM5205s that MAME takes for their volume; here they stop them.
- **`kenseim`**: what the wires between its Z80 and the moles say, and which of its strobes does what. The strip under the picture shows the moles by the names that MAME gives them.

### On purpose not as MAME has it

- **When a program changes the picture**, the lines that the beam has passed stay as they were. `arcrun -mame` draws it whole.
- **Objects of the copies** end at the list's end mark wherever that is. MAME looks at a fixed number of them, and on `fcrash` and `ffightblb` at a place that it writes the mark to itself.
- **MAME changes the programs** of some copies as it loads them. The boards run their own programs here.

## Sega's boards before System 16, and copies of System 16

### Guesses that a real board, or a video of one, would settle

- **System 1 and 2**: whether the moving map stands half a dot aside of the fixed one, how the Z80 PIO's ready line behaves in its first mode, and why `nob`'s guard answers as it does.
- **VIC Dual**: when the sea's edge falls inside a character; the 555 of the play counter; the resistors of the second game on the boards that hold two.
- **`blockade`**: its noise, and how long a coin holds the processor.
- **`suprloco`**: 60 frames a second, its color resistors, and why everything is purple for a moment at a tunnel. **`angelkds`**: what its two bits that turn the halves off show instead. **`deniam`**: why the picture is darker for a moment when a coin falls, as on MAME.
- **`zaxxon`'s boards**: how long the chip that copies objects takes, and `razmataz`'s counter at C80A, which goes on with every read here, as on MAME.
- **`turbo`'s three boards**: the curve of the oscillators that make an object wider, by the data sheet's drawing; the first board's trimmers, set as on the one that was measured; the sound of the engines, which are recordings at several speeds.
- **The G-80**: whether an opcode waits for two cycles or three. MAME counts them twice where the program isn't encrypted. Whether `spaceod` finds what its ship touches by the color or by the shape. Two ports of `pignewt`, one bit of `monsterb`.
- **The G-80 with lines**: a bang as two ships meet and the engines' loudness, which nobody has recorded; the clock and the noise filter of the sound board that has a program sent to it.
- **Copies of System 16 and 18**: how far each map is aside of the original's, and what they do with the bits that say which object is in front of which map.

### On purpose not as MAME has it

- **The copies' maps scroll** where their programs ask for it. On MAME two of the System 18 ones don't, and `eswatbl2` shows tiles there that have already been written over.
- **`eswatbl` and `bloxeedbl`**: a register at 3E2000 and a guard, which MAME goes round.

### Pictures that part from MAME's and need nothing done

- **Random numbers**: a program that takes them from a Z80's count of opcodes gets others here than on MAME, whose count begins elsewhere. The comparison puts a constant in both (`kit/patches.txt`).
- **`005`** steps its random number in a loop that waits for an interrupt, so a cycle's difference makes it another game.

## Taito's boards of 1980 to 1985

### Guesses that a real board, or a video of one, would settle

- **How many frames a second**, taken for 60: `gsword`, `scyclone`, `rollrace`, `suprridr`, `ssrj`, `cyclemb`, `minivadr`.
- **`scyclone`** and **`rollrace`**: what is wired to the two SN76477s of the first, and what makes the noise of the skates on the second. Both are silent there.
- **`suprridr`**: a noise that the board makes by itself, and the second bank of its colors. **`fspiderb`**: what a shot looks like.
- **`ssrj`**: its colors. The PROMs were never read out. Also how wide its picture is.
- **`gsword`**: two bits that its sound chip reads. **`wyvernf0`**: what three of its latches do.
- **`cyclemb`** and `skydest`: what their four controllers do beyond what the programs ask for, for none was read out.
- **`sbowling`**: how its crystal is divided, and which wire each coin switch has. **`roundup`**: how much each bit of the PROM behind the characters is worth.

## The small makers' boards

### Guesses that a real board, or a video of one, would settle

- **Sounds that nobody has measured**: `beaminv` and `dorachan` have circuits that are silent here. The three tones of `cvs` stand in for what an XP8038 makes. `flower`'s own chip: when a note repeats, how it ends, and which bits choose the volumes.
- **Clocks and dividers**: `freekick`, `usgames`, `news`, `aquarium`, `blackt96`, `speedspn`, `mrflea`, `megaphx`'s sound, `fantland` and those like it, the rate of `littlerb`'s samples, the interrupts of `skyarmy`, and `timelimt`'s, which come with every second frame.
- **Guards**: `mole`'s answers are known only for what its program asks, and one of them by where it asks from. So are `cvs`'s, `wink`'s, `pirates`' and `freekick`'s (an 8748 that was never read out), the sums of `artmagic`'s and the words of `mosaic`'s. `epos`: the fourth of its ways to encrypt.
- **PICs that were never read out**: the one behind the voices of `actionhw`, of which this has what is known from `kickgoal`'s and from the program's side. The one in the Z80's place in `fantstry`, which is silent here and in MAME.
- **Colors**: `dday`'s back map, which MAME has from a picture of it; `carjmbre`'s backdrop; the colors above 256 of `efdt`.
- **Turning the picture over** for a player on the other side: `mirax`, `taxidriv`, `vampire` and `battlex` have a bit for it that no known program sets, or that does something else.
- **`vampire`**: what puts the addresses of two of its interrupts on the bus: they aren't where a 6809 looks for them. Also what is at 0814 and 0815.
- **`sstrangr`**: which of two ports turns its SN76477 on. **`topdrive`**: its wheel's port, and what interrupt 6 is for. **`amspdwy`**: how far its wheel turns in a frame. **`wallc`**: the clock of its converter.
- **`thief`**: how long the helper takes that copies shapes. **`megaphx`**: how a row that the picture chip has taken comes to be shown (`indervid.c`). **`littlerb`**: MAME runs its TMS34010 a fifth faster than its crystal, for some scenes flicker otherwise.
- **`borntofi`** with trackballs: how many steps a turn has.
- **`ultennis`**: what gives the interrupt that its program waits for after it has read a stick. Here it comes when the program reads that port, as in MAME.
- **`pkscram`**: whether an interrupt that its YM2203 asks for while the program has it masked is lost, as in MAME, or comes when the mask is taken off, as here.
- **`galgame`**: how fast its program ran on the PDP-11/20. Here and in MAME a T-11 at 3 MHz runs it.

### On purpose not as MAME has it

- **`dribling`'s circuits** (`driblesound.c`) have the schematic's values where MAME has others: two capacitors of the kicks, the loudness of the kicks, 3.75 volts out of its timers.
- **`r2dtank`**: the 6802 answers FF when a tune has ended. MAME makes 0 of it, for the game stopped there. It hasn't stopped here so far.
- **`borntofi`**: all four of its voices are heard. MAME sends the third one out twice and the fourth not at all.
- **`carjmbre`**, `popper`, `flower`: their processors take turns more often than on MAME.
- **`pengadvb`**: a register that is written while a line is drawn counts from the next one. MAME draws eight dots at a time from what it was.

### Pictures that part from MAME's and need nothing done

- **`r2dtank`** (93.8%): single frames in which a shot was drawn before the one emulator looked and after the other.
- **`popper`** (44.6%): MAME 0.289 can stop its Z80s in the middle of an instruction, and here they finish it. From the first such place on the demonstration goes another way.
- **`carjmbre`** (81.1%), `pengadvb` (83.6%): MAME's way to draw, as above.
- **`eswatbl2`** (70.4%): tiles that MAME should have drawn anew.

## The classics, with the later boards of Atari, Namco and Midway

### Guesses that a real board, or a video of one, would settle

- **When two of a machine's parts meet** (`starwars`, `esb`): MAME's lists for the beam part from ours by a dot or so. The first difference is one word that the program has or hasn't cleared yet as the frame ends.
- **`rolcrush`, `rolcrusha`** finish loading a frame apart from MAME, whose times for the 68EC020 differ from ours.
- **`gunfight`, `280zzzap`, `lagunar`**, `mario`: their sound circuits are calculated part by part (`mw8080netlists.c`, `mariosound.c`), but each stage by itself. Beside MAME the engines of the two races rise and fall at about a tenth other times, and the noises are a little brighter, for the capacitors are followed by the trapezoidal rule.
- **`kinst`, `kinst2`**: the R4600 has no caches here, and each access to a ROM costs what MAME gives it. How long a real one takes to load isn't known. Other versions of these two programs are left out: MAME has them as choices of one set.
- **`funcube`** and its followers: how long the picture's blank is (2.5 ms is MAME's guess), and what the later boards read over I2C: nothing answers there.
- **`copsnrob`**: where on their way the guns stand at each of the codes.
- **The clocks of `cloak`**: two processors that wait for each other through shared memory. MAME marks both speeds as guesses, and lets either run ahead by up to a millisecond. Three of its versions are the same here as there, the others part by under one dot in forty; `jedi`, which has two processors as well, by at most one in fourteen.

### On purpose not as MAME has it

- **The random numbers of a POKEY**: MAME's chip only runs between two of its time slices, so a program may read an old number, or the same one twice. Ours gives the number of the moment. `arcrun -mame` does as MAME.
- **`funcube2` to `funcube5`**: a masked interrupt stays masked in the ColdFire. MAME lets those from outside through. An I2C transfer ends at once and without an answer, where MAME returns random bits.
- **`funcube`'s hopper, and its followers'**: a medal that is passing the eye as the motor stops goes on past it. In MAME the eye sees nothing the moment the motor stops, and paying out ends in an "unknown error".
- **`funcube2` to `funcube5` skip what their programs ask of a small processor** that nobody has read. MAME changes the same places.
- **Levers without a spring** (`spcenctr`'s height, for one): MAME starts them at one end; here they start halfway, where a pad's stick rests.
- **The outlines of the NA-1's tiles** (`zelost`): MAME keeps those a tile had when it was last written to a map, so its title lacks the upper and lower edge of its frame. Here an outline counts from the moment it changes.

## Processors, and circuits that are calculated

- **8088** (`cpu8088.c`): as in MAME, whole words, the queue and an interrupt's entry cost no more than Intel's table for the 8086 says, which is too fast for an 8088. Otherwise than in MAME: XOR of a register into memory takes 16 cycles, not 9; opcode 82 has a carry; "less than" doesn't look at the zero flag; IMUL's flags say whether the upper half is needed; the overflow flag after a shift by CL is the last step's; HLT wakes for an interrupt that already waits.
- **TMS34010** (`cpu34010.c`): some twenty places where MAME parts from TI's manual. `tests/mame/tms34010/patch.py` lists them at its top.
- **MAME's list of circuits** (`discrete`): three of its nodes may be a step late by their rounding, and one filter's table stays empty at one setting. Ours has neither. The comparison keeps both.
- **V30**: MAME stops a processor's turn now and then for the sound's sake, and a repeated instruction then takes two cycles more. `arcrun -mame` does the same.

## Sound that parts from MAME's and needs nothing done

`tools/soundlike.c` compares two recordings: how alike they are, how loud, at which pitch and by which bands.

- **Above 8 kHz** everything has 2 to 6 dB more here. MAME's way from a chip's own rate to the mix's is duller.
- **Two voices of a sound chip on the same note** add up or cancel, by the moment at which a write reaches the chip. A list of `gladiatr`'s writes gave the same notes here and in ymfm, the canceled ones too. Played at 60 slightly different moments, 94 of 100 of them added up and 3 canceled. So its bass is a matter of chance.
- **Samples started anew without their decoder being cleared**, as the gunshot of `opwolfp` and `opwolfb` is: what is left in the decoder is another each time.
- **`hotsmash` and `pbillian`** play samples at 4 kHz, which are heard here as the steps that they are.
- **`slither`**: MAME has noise in its first two seconds.
- **A constant offset** in MAME's recordings, as `kabukiz` has from its converter, or a thump at the start, makes them look louder than they are.

## Sets in the table that don't run yet

8 that MAME doesn't mark as not working. arqCADE says so when one is opened.

- **`bonkadv`**: its protection chip was never read out. MAME has tables of what it answers, about 4 KB, and whether to build those in isn't decided.
- **Pictures from a laserdisc:** `mach3`, `mach3a`, `mach3b`, `cobram3`, `cobram3a`, `usvsthem`.
- **`skns`** is a BIOS and no game.

## Boards that run since December 31, 2026, and what isn't known of them

- **`realpunc`**: the game puts a photo of the player, from a camera on the cabinet, onto its characters. No camera is emulated, so their heads are black. MAME 0.289 has a routine for this layer (`screen_update_realpunc`) but its machine doesn't call it, so there the heads are missing.
- **`kokoroj2`**: it waits for its printer before it plays its CD. Here a printer is there that is always ready and prints nothing. MAME has none, and leaves the switch for both off.
- **`wbeachvla`**: MAME's sample bank and timer for its 87C751 don't fit its program, so the sound is ours, by the chip's sheet. It wasn't compared with a board.
- **`cninja` and its copies** drift from MAME in play after about 1,200 frames, all in the same way. The cause isn't known.
- **`prosoccr`** drifts from MAME after about 900 frames of play.
- **`setaroul`**: its table is a touch panel, which is pointed at here. MAME has its fields as keys.

## Licenses

- The older CPS-B chips' register places come from MAME's table. The study (its versions page) only says that they are fixed in each version.
- A set whose driver is GPL-2.0-only or GPL-3 needs a decision before its board is written. None so far is. Some of Taito's are GPL-2.0-or-later and one chip is LGPL-2.1-or-later, which go with this repo's own.
- The V25's table and the two tables of `krame` are work of MAME's authors, not something read out of a chip.

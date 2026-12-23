# What each piece is based on

Hardware documentation comes first and MAME second. Code is adapted, never copied; facts that have to be exact (sizes, checksums, addresses, clocks, keys, a chip's tables) stay exact. **Unconfirmed** marks what rests on MAME alone: no maker's document, silicon study or hardware test was found for it.

FBNeo's code, SiliconRE's work and anything from leaked schematics were not used.

## This repo

| Piece | Based on | Why, and what is unconfirmed |
|---|---|---|
| `src/capcom/cpsvideo.c`: the CPS-A-01 and CPS-B-21 | Loic Petit's silicon study, cps2-reverse (CC BY 4.0) | `docs/cpsvideo.md` has it part by part. From MAME, unconfirmed: the bit planes' order in the ROM, which sprite is in front, the end of the sprite list, the color where nothing is drawn, every older CPS-B's register places |
| `cpsthread.c`: Fast's drawing thread | Our own | |
| `cps1.c`: 68000 and Z80 memory maps, the inputs' places, the sound latches, the interrupt levels and their acknowledge | MAME, capcom/cps1.cpp | No document found. Unconfirmed |
| The clocks: 68000 at 10 or 12 MHz, Z80 and YM2151 at 3.579545 MHz, MSM6295 at 1 MHz, QSound's Z80 at 8 MHz with 250 interrupts a second | MAME, capcom/cps1.cpp | Its notes read crystals off boards and measured the 250. Not checked again |
| The picture's timing: 8 MHz dots, 512 by 262 | The study (video timing page) | The first line seen, 16, is MAME's; the study's counts read as 17 |
| The 68000 kept waiting while the CPS-A has the bus | The study (bus requests page) | The study gives lines and shares of a frame. The time for each request is worked out from those |
| Waiting states for ROM and RAM | None | Not modeled, nor in MAME. Unconfirmed |
| The raster counters (one kiddie ride board) | MAME, capcom/cps1.cpp | The study names them but says that they aren't fully understood. Unconfirmed |
| `cps1-games.inc`: each game's CPS-B and graphics PAL | MAME, capcom/cps1_v.cpp, by `tools/mkcps1.py` | MAME has the PALs' equations from dumps of the chips. The table is unconfirmed here. The size of a bank on the bootleg `pang3b5` is ours, from the note on its PAL |
| What bootleg boards do otherwise | MAME, capcom/cps1.cpp and cps1_v.cpp | Unconfirmed |
| `cps2.c`: the CPS2's memory map, inputs, sprite RAM and its registers | MAME, capcom/cps2.cpp and cps1_v.cpp | Unconfirmed |
| `cps2crypt.c`: the 68000 program's encryption | MAME, capcom/cps2crypt.cpp | Unconfirmed but by the sets that run |
| `cps3.c`: the CPS3's map, registers, encryption, DMA, timing and sound | MAME, capcom/cps3.cpp and cps3_a.cpp | No document found. The length of a DMA and of a sprite list's copy are MAME's guesses. Unconfirmed |
| `cps3video.c` | MAME, capcom/cps3.cpp | Unconfirmed |
| `cps3scsi.c`: the WD33C93A and its drive | Western Digital's data sheet for the chip and the SCSI-2 commands, as known, not opened here | As far as the boot program needs it. To be checked against the sheet |
| What a CPS3 disc holds | Our own comparison: the files of three discs are, byte for byte, the flash chips of the same games' sets without a disc | The other discs were only seen to start |
| `kabuki.c` | MAME, capcom/kabuki.cpp | No document found. Unconfirmed until a real set runs |
| `eeprom.c`: the 93C46 | The command set in makers' data sheets for the part (Microchip DS21749), as known, not opened here | To be checked against the sheet |
| `m48t35.c`: the calendar and its RAM | ST's M48T35 data sheet's register table, as known, not opened here | To be checked against the sheet |
| How loud each sound chip is in the mix | MAME, capcom/cps1.cpp | No measurement found. Unconfirmed |
| `sets.inc`: sets, files, checksums, cabinets' inputs and switches | MAME 0.289's lists, by `tools/mksets.py` | Facts |
| The rest of `src`, `libretro`, `tools`, `tests` | Our own, in the family's style | |

## Arqulators' chips that it uses

| Chip | Based on | What that leaves |
|---|---|---|
| 68000 | Arqulators' core, from ares | How long an interrupt's acknowledge takes (`cpu68k.c`) follows the 6800 cycles of Motorola's M68000 User's Manual, as known, not opened here |
| Z80 | Arqulators' core, from ares | |
| YM2151 | ymfm (BSD-3-Clause), whose model comes from die shots and measurements | Yamaha's data sheet (1991) has the pins and the bus and no register detail; its application manual has only been found as an unreadable scan. No fact was checked against either |
| MSM6295 | MAME, okim6295.cpp and okiadpcm.cpp | Compared with OKI's data books of 1987 and 1994 as rmonic79's rmOKI_MSM_ADPCM quotes them page by page (github.com/rmonic79/rmOKI_MSM_ADPCM; GPL-3, read for facts only, no code used), not with the books themselves, which couldn't be opened from here. **Confirmed**: the nine volume levels, the two rates, the order of the two codes in a byte, a converter of 12 bits. That project also measured the 49 steps and their arithmetic at the pins of the MSM5205 and MSM6258: the same as here. **Differs**: when a voice starts and stops (`docs/OPEN-QUESTIONS.md`, 10). **In no document**: volume codes 9 to 15, a start on a voice that is playing, a sum past 12 bits |
| QSound's stand-in tables, for players without its program (`src/capcom/qsoundstand.c`) | Our own: a curve of equal power, Yamaha's published ADPCM steps, and filters that let everything through | How loud each place is on the chip, and its filters, are in `dl-1425.bin` alone |
| QSound | MAME, qsoundhle.cpp, which was made from the chip's own program | AT&T's DSP16A manual describes the processor and not Capcom's program |

## Where a document and MAME disagree

`docs/OPEN-QUESTIONS.md` lists these. The code follows the document until they are settled.

## Was anything copied?

`tools/similar.py` compares the code with the MAME files it draws on, and the three sound chips with theirs and ymfm's: lines of 20 characters or more that are the same, runs of 18 words of code, runs of 45 with every name blanked, and 8 words in a row of a comment. On December 22, 2026:

- This repo's code against capcom/cps1.cpp, cps1_v.cpp, cps1.h and kabuki.cpp, eepromser.cpp and timekpr.cpp: none.
- The YM2151: its three tables (phase steps, attack steps and detune), which are read out of the chip and have to be the same. Nothing else.
- The MSM6295: OKI's list of eight step moves. QSound: two loops that clear arrays.

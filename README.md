# arqCADE

An emulator for 2D arcade boards, for ARM and x86 handhelds and desktops. It has boards of Capcom, Sega, Taito, Konami, Data East, Irem, Toaplan, Psikyo, Cave, IGS, Namco, Atari and many smaller makers, of 1971 to 2023: it knows 7,986 sets, which are versions of about 2,450 games. MAME marks 330 of them as not working, and 8 more don't run here yet (`docs/OPEN-QUESTIONS.md` lists them). The plan is every arcade system that FBNeo runs, but for those another arq emulator has (`docs/PLAN.md`).

## Status

**On real sets:** `kit/` runs the sets beside MAME, from power on, and counts the pictures that are MAME's to the dot. The numbers of the three CPS boards below are against MAME 0.285, 30 seconds each. The other boards were compared with 0.289, whose source they are written after.

**CPS1**, December 22, 2026: 233 sets at commit 8ff79a1, 30 seconds each. In 227 at least 95% of the pictures were MAME's to the dot. The others:

- Near MAME: `sf2dongb` (94.3%), `mbomberj` (93.2%) and `sf2v004` (53.3%). They run as MAME's do until a moment when the 68000 has more to do than a frame has time for. There a small difference in its timing puts a step one frame off, and the demonstration goes another way from then on.
- Differs: `sf2amf` (43.0%). Half of its program was never read out of a board, and MAME fills the gap with random bytes, so no two runs are the same there.
- `varthb3` stands still in both, and `sf2stt` runs nowhere: the start of its program was never read out of a board.

The 19 QSound sets ran with the chip's real program (`qsound.zip`).

**CPS2**, December 22 and 23, 2026: 324 sets. In 307 at least 95% of the pictures were MAME's. The others:

- The four `avsp` sets (94.7%) and eleven of `sfa3` and `sfz3` (94.5%) differ in the first second and a half, where the board's own test shows black in MAME and blue here. After that they are the same.
- `xmcotar1d` (85.2%) goes another way from frame 1,382 on. Its RAM first differs in a few words at frame 435, and the difference grows from there, which looks like the 68000's timing, as in the CPS1 sets above. That isn't proven.
- `dstlkb` runs. MAME 0.285 doesn't have it, so there was nothing to compare it with.

**CPS3**, December 23, 2026: 61 sets, and all start. The 23 without a disc are the same as MAME in every picture. The 38 with one all get to their warning, title or menu, and one set for each disc was watched into its demonstration, but they weren't compared: MAME first spends minutes installing the disc, where arqCADE starts with it installed. Arqulators' recompiler runs the CPS3's processor. An earlier build with an interpreter ran at 3.9 to 4.1 times full speed on a Retroid Pocket Classic 6's big core, in Fast.

**The others**, December 2026. **Not all of them have been checked.** The boards written first were put beside MAME at rest and with coins, start and the controls pressed, and their sound against MAME's. Those that came last have been compared at rest only, or not at all: most of the classics after the maze, space and ladder games, Seibu's, Jaleco's, Nichibutsu's, UPL's and Video System's, the Korean makers', Metro's and Seta's, the `itech32` and `btoads` boards, and Namco's System 2, which has never been run. A run of all of them at one commit is still to come, and its table will be here. What is known to differ, and why, is in `docs/OPEN-QUESTIONS.md` and `docs/boards`.

| Boards of | Sets | Games | Which |
|---|---|---|---|
| The classics | 1,823 | 564 | Makers of 1978 to 1986 such as Namco, Nintendo, Midway, Williams and Atari, with Atari's later boards and Namco's System 2 |
| Irem, Jaleco, Seibu and others | 855 | 274 | Irem from the M27 to the M107; Jaleco, Seibu, Nichibutsu, Video System, UPL and small makers |
| Capcom | 844 | 137 | The CPS1, CPS2 and CPS3; copies of the CPS1; everything before it, from 1984 on; a cabinet with moles |
| Data East, Technos, Tecmo, SNK and Alpha | 800 | 247 | Data East from its cassette system of 1980 to the ARM boards; SNK before the Neo Geo |
| Toaplan, Psikyo, Kaneko, NMK and Korean makers | 700 | 263 | With a 68000, a Z80, an SH-2 or a Hyperstone |
| Taito | 694 | 242 | The F2, B, Z, H, X, L, SZ and F3 systems, the boards with several screens, and most of the smaller ones from 1980 on |
| Sega | 690 | 203 | System 16A, 16B, 18, 24, 32 and Multi 32, the boards with scaled sprites and copies of them; System 1 and 2, VIC Dual, the G-80 with dots and with lines, and others from 1976 on |
| Konami and others | 666 | 194 | From 1982 to its last boards for sprites, and boards of American makers |
| IGS, Cave, Metro and Seta | 519 | 183 | The PGM and PGM2, IGS's boards before them, Cave's with a 68000 and with an SH-3, the SSV |
| Small makers | 395 | 175 | 70 boards of 1971 to 2002 |

**The Neo Geo** is arqNEO's: its version 1.4 is built in, from the submodule `arqneo`, with its own options, controls, saves and high scores. The core gives it every zip that is named as one of MAME's Neo Geo sets, `.neo` files and the `.mvs` lists of a cabinet with several slots. It needs `neogeo.zip`, the BIOS. Neo Geo CD discs stay with arqNEO itself.

Sets that don't load yet say what is missing. Among them are `rascot` (several boards linked together), `kokoroj` and `kokoroja` (their CDs were never copied), and `footchmpbl` (a copy with another picture chip). `kokoroj2` plays its music from its CD: `kokoroj2.chd`, in a folder called `kokoroj2` beside the zip. The three `gprider` sets show both of their linked cabinets side by side.

An earlier run of 218 FBNeo sets, without MAME, had all but those of QSound and `sf2stt` reach a title or a game.

| Part | State | Checked | Not checked |
|---|---|---|---|
| Set loading | The sets of MAME 0.289's drivers for these boards, found by checksum in a zip or 7z: split, merged (in folders or not) or non-merged. A file with the right name and size but another checksum is used, and that is said. What is in a zip decides which set it is, so it may have any name; its name decides between sets with the same files, and which version of a merged zip comes first | All 7,833 sets without a disc by themselves, split and merged (with and without folders), made up with the listed checksums: the same data each time. A system program that games share (`pgm`, `skns`, `decocass`, `atarisy1`) stays in its own zip; every set of every board loads and starts on made-up data, or says why it can't; one set as a 7z; each real set in its own zip, split | Real merged sets. The 204 of FBNeo's 437 CPS1 sets that aren't here: 184 that MAME doesn't have, the rest in MAME's drivers for bootleg sound boards |
| Version picker | A screen that lists the versions a file holds. Off by option, or a version named in the path (`game.zip#name`) | Through the libretro core, with 14 versions in one file | In RetroArch itself |
| The picture | The CPS-A and CPS-B: three tile layers, row scroll, stars, sprites, priorities, the palette | Three test programs beside MAME 0.264, with MAME's way of drawing, palette timing, brightness and bus use put in: all of 1,100 frames the same to the dot, 1,068 of 1,100 with stars (the other 32 differ in when star colors change), and on the QSound board all but a number that the sound program writes and the start | The places where the chips' study and MAME disagree (`docs/OPEN-QUESTIONS.md`). Flipped screens beside MAME |
| The 68000 and Z80 | Arqulators', with the bus time that the CPS-A takes from the 68000 | By the test programs | Speed against a real board. ROM and RAM waiting states aren't modeled |
| YM2151, MSM6295 | Arqulators' new cores, adapted from ymfm and MAME | Against those two, sample by sample; the board's mix beside MAME 0.264's: the same level within 0.3% where notes line up | The YM2151 against any document of Yamaha's. The MSM6295 against OKI's data books directly: another project's quotes from them confirm its levels and rates and differ on when a voice starts (`docs/SOURCES.md`) |
| QSound | Arqulators' new core, adapted from MAME's | Against MAME's, sample by sample, and heard through the board with a made-up chip program | How it sounds with the chip's real program (`qsound.zip`), which players bring, beside MAME's: the sets run with it, and only their pictures were compared. Without it, tables of our own stand in: the notes, their place and the echo are there, and the wide sound isn't |
| Encrypted sound programs | Capcom's Kabuki, four games' keys | A program of ours encrypted for one key runs, and the real sets of all four | |
| CPS2 | The second kind of sprites, the encrypted 68000 program with each set's key, QSound, boards whose battery died | A program of our own, encrypted with a key of its own, in all modes and beside MAME: 1,100 frames the same | Speed on handhelds |
| CPS3 | The encrypted SH-2 program, the flash chips with their commands, sprites, zoom, tile layers, the 16 voices, the SCSI disc drive | Every set starts; those with a disc also on a disc image of our own | The sound more closely than this: in 30 seconds of three games it kept a constant distance from MAME's, with most pieces 0.8 to 0.99 alike and 0.87 to 1.03 times as loud. The board installing a disc by itself. Speed on weaker handhelds |
| Bootlegs, the kiddie ride board | Their memory maps, protection answers, scroll offsets, the raster counters, the calendar | They load and start, and the pictures of all but the sets above are MAME's | Play beyond the first 30 seconds |
| Save states | Yes | Load in every mode and play the same again: pictures and sound over 350 frames of each program | |
| Modes | Exact, Balanced and Fast. Fast draws on a thread of its own. Balanced does what Exact does, for now | The same pictures and sound in all three, on x86-64 and AArch64 (a Pi 5, at commit f0c2593) | |
| Speed | About 20 times full speed on the x86-64 machine this was made on | On an overclocked Pi 5, one game of each of 483 boards in Fast: all average more than five times full speed, and most more than ten | The RG353M, but for a few games: of the heaviest, `f1en` averaged 1.1 times full speed there and fell to 0.8 at its slowest |
| Controls | Joysticks, up to four players, on the D-pad or the left stick (an option, on by default, for games with no use of their own for the stick), dials, trackballs, pedals, wheels, light guns, the keys of mahjong and card games, and each board's DIP switches as options | The options and the inputs of one set | The rest |
| A machine's first start | As on the real board, whose memory is empty then: `funcube` and `funcube3` stop with a memory error until their reset key is pressed (the service key, L3 on the first player's pad). It is kept from then on. `zookeep`, `joust2` and `opwolf3` play once they have set their memory up and are restarted, and `qtono1` and `qsangoku` wait for the second player's start the first time. The core says on the screen what to do, as long as nothing is saved yet | All of these play after it | |
| Sounds that a board makes by circuits | Worked out from the circuit's parts where that is known (`src/discrete`, `src/nodal.c`). Elsewhere recordings stand in, as in MAME: the packs that MAME's and FBNeo's players have, one for each game, in a folder `samples` beside the sets, or in the system folder's `samples`, `arqcade/samples` or `fbneo/samples` | 92 circuits beside MAME's; the packs' rates and loops by a test of its own | Against boards |
| Monitors with lines instead of dots | Drawn at any size, with the lines' width and glow as options | 14 sets beside MAME, line by line | On a handheld |
| Lamps and digits of a cabinet | A strip under the picture, which an option turns off | By eye | |
| High scores | Kept in a `.hi` file beside the saves, for games whose board forgets them without power. This needs MAME's `hiscore.dat` in the system folder, and has an option | All 1,231 games that have a table there were tried: 1,050 find it and get their scores back after a new start | 173 don't find theirs, among them `donpachi`, `lightbr`, `outrun` and `skullfng`. 4 find it but don't get it back: `drgnbstr`, `nsub`, `clubpacm`, `invinco`. `brickzn` and `gprider` weren't tried, and `bonkadv` and `lockload` don't run |
| Cheats | The frontend's own: values that are put into the main memory before each frame | | Cheats that change a program which runs from RAM may do nothing with a recompiler |
| The standalone app | Arqulators', with this core in it: AppImages for x86-64 and 64-bit ARM Linux, an APK for Android. It lists sets by their file names | See the release's notes | |

## Building

```sh
git submodule update --init
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

`-DARQ_CADE_SANITIZE=ON` builds with the memory and arithmetic checkers. The `arqulators` submodule is Arqulators, the code the Arqulation emulators share. The `arqneo` submodule is arqNEO at a release of its own; it is built with this repo's Arqulators, so its own submodule isn't needed. `-DARQ_CADE_NEOGEO=OFF` leaves it out. `arqneo/LICENSES` has the licenses of what arqNEO is after.

The standalone app is built with `-DARQ_CADE_APP=ON` where SDL2 is installed. `arqulators/package/appimage/build.sh` and `package.sh` make the AppImages, and `arqulators/package/android/build.sh` the APK.

`arcrun` runs a set without a frontend (`tools/arcrun.c` lists its options). `tools/mamecmp.sh` compares its pictures with MAME's.

The tables are made from MAME's source:

```sh
python3 tools/mksets.py <MAME 0.289 source folder> > src/sets.inc
python3 tools/mkcps1.py <MAME 0.289 source folder> > src/capcom/cps1-games.inc
```

The test programs in `tests/rom` are built by its `build.py` with `m68k-linux-gnu-gcc` and SDCC. The built ones are in `tests/rom/ready`, so the tests need neither. `tests/mkset.c` packs a program as one of the sets: a CRC-32 can be given any value by choosing four bytes, so it carries the listed checksums with nothing of a game's in it.

## Where it comes from

Hardware documentation first, MAME second, adapted and never copied. `docs/SOURCES.md` says what each piece is based on and what is unconfirmed.

## License

GPL-2.0-or-later (`LICENSE`). Parts are adapted from MAME, most of it under the BSD-3-Clause license, some under the GPL-2.0-or-later, one chip under the LGPL-2.1-or-later and some circuits under CC0: `LICENSES` has a list of the files for each, made by `tools/licenses.py`. The video chips' behavior is from Loic Petit's CPS2 Reverse Engineering Project (CC BY 4.0, `LICENSES/CC-BY-4.0-cps2-reverse.txt`). Arqulators' own notices are in `arqulators/LICENSES`.

# arqCADE

An emulator for 2D arcade boards, for ARM and x86 handhelds and desktops. It is at its start: Capcom's CPS1 is its first board, and the plan is every arcade system that FBNeo runs, but for those another arq emulator has (`docs/PLAN.md`).

## Status

**On real sets:** on December 22, 2026, `kit/` ran FBNeo's sets for CPS1 at commit 18e9457, without a MAME beside it. Of 218 sets, 198 ran, reached a title or game picture and replayed a saved state the same. The other 20, and what changed since:

- 19 with QSound wouldn't load without `qsound.zip`, which FBNeo doesn't need. They load without it now, but no real one has been run yet.
- `sf2stt` stayed black: the start of its program was never read out of a board, so it runs nowhere. It is refused with that reason now.
- `pang3b5` ran without its backgrounds: half of its graphics ROMs were looked for in the wrong place. Changed, not run since.
- To be looked at beside MAME: parts of the attract modes of Strider and 1941, and the long self test of Ghouls'n Ghosts (World).

No picture of a real game has been compared with MAME's yet. The rest of the table was checked with made-up sets and test programs of our own.

| Part | State | Checked | Not checked |
|---|---|---|---|
| Set loading | MAME 0.289's 233 sets of capcom/cps1.cpp, found by checksum in a zip or 7z: split, merged (in folders or not) or non-merged. A file with the right name and size but another checksum is used, and that is said | All three styles on two families, made up with the listed checksums; 232 of the 233 load and start on made-up data (the program of `sf2stt` isn't whole), also under the memory checker; one set as a 7z; 218 real sets, each in its own zip | Real merged sets. The 204 of FBNeo's 437 CPS1 sets that aren't here: 184 that MAME doesn't have, the rest in MAME's drivers for bootleg sound boards |
| Version picker | A screen that lists the versions a file holds. Off by option, or a version named in the path (`game.zip#name`) | Through the libretro core, with 14 versions in one file | In RetroArch itself |
| The picture | The CPS-A and CPS-B: three tile layers, row scroll, stars, sprites, priorities, the palette | Three test programs beside MAME 0.264, with MAME's palette timing, brightness and bus use put in: 1,099 of 1,100 frames the same to the dot, 1,068 of 1,100 with stars (the other 32 differ in when star colors change), and on the QSound board all but a number that the sound program writes and the start | The places where the chips' study and MAME disagree (`docs/OPEN-QUESTIONS.md`). Bootleg boards' differences. Flipped screens beside MAME |
| The 68000 and Z80 | Arqulators', with the bus time that the CPS-A takes from the 68000 | By the test programs | Speed against a real board. ROM and RAM waiting states aren't modeled |
| YM2151, MSM6295 | Arqulators' new cores, adapted from ymfm and MAME | Against those two, sample by sample; the board's mix beside MAME 0.264's: the same level within 0.3% where notes line up | The YM2151 against any document of Yamaha's. The MSM6295 against OKI's data books directly: another project's quotes from them confirm its levels and rates and differ on when a voice starts (`docs/SOURCES.md`) |
| QSound | Arqulators' new core, adapted from MAME's | Against MAME's, sample by sample, and heard through the board with a made-up chip program | With the chip's real program (`qsound.zip`), which players bring. Without it, tables of our own stand in: the notes, their place and the echo are there, and the wide sound isn't |
| Encrypted sound programs | Capcom's Kabuki, four games' keys | A program of ours encrypted for one key runs | Real sets |
| Bootlegs, the kiddie ride board | Their memory maps, protection answers, scroll offsets, the raster counters, the calendar | They load and start | Everything else |
| Save states | Yes | Load in every mode and play the same again: pictures and sound over 350 frames of each program | |
| Modes | Exact, Balanced and Fast. Fast draws on a thread of its own. Balanced does what Exact does, for now | The same pictures and sound in all three, on x86-64 and AArch64 (under QEMU) | |
| Speed | About 20 times full speed on the x86-64 machine this was made on | | The RG353M and the Pi 5 |
| Controls | Joysticks, up to four players, the dials, and each board's DIP switches as options | The options and the inputs of one set | The rest |
| Not there yet | High scores, cheats, the standalone app | | |

## Building

```sh
git submodule update --init
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

`-DARQ_CADE_SANITIZE=ON` builds with the memory and arithmetic checkers. The `arqulators` submodule is Arqulators, the code the Arqulation emulators share. The YM2151, MSM6295 and QSound cores are on its branch `arqcade-chips`, not on its main yet.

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

GPL-2.0-or-later (`LICENSE`). Parts are adapted from MAME (BSD-3-Clause, `LICENSES/BSD-3-Clause-MAME.txt`). The video chips' behavior is from Loic Petit's CPS2 Reverse Engineering Project (CC BY 4.0, `LICENSES/CC-BY-4.0-cps2-reverse.txt`). Arqulators' own notices are in `arqulators/LICENSES`.

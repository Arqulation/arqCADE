# Plan

arqCADE is to run every arcade system that FBNeo does, but for those another arq emulator has. The scope Doc has the order; CPS1, CPS2 and CPS3 are first.

## How a board fits

- **A board** (`struct ArcBoard`, `src/board.h`) is a set of functions: load, power, frame. It registers what a save state keeps, maps its processors' memory, and gives the picture's size and the rates.
- **Processors** are compiled once each (`cpu68k.c`, `cpuz80.c`), however many a board has: running another swaps the registers. A new kind of processor is one file more.
- **Time** is counted in ticks of the board's choosing, from the start of the frame. Each part has a clock that turns ticks into its own cycles and carries what is left over, so nothing drifts.
- **Sound chips** run when somebody looks at them, into a stream each, which the mix reads at the board's rate.
- **Sets** are tables made by `tools/mksets.py`. A new board's driver is a line in the tool; files, memories, inputs and switches are shared between sets.
- **Inputs** go to ports by the table, so a board reads its ports and knows nothing of players.

## Milestones

1. **CPS1** (done): the board, its video, both sound boards, every set in MAME's list, the version picker, three modes, save states. Left: real sets on real machines (`kit/`).
2. **CPS2** (done): the same video chips with a second set of sprites, QSound, the encrypted program.
3. **CPS3** (done): an SH-2, flash chips and a disc, with Arqulators' SH-2 recompiler.
4. **Sega** (runs): System 16A, 16B and 18, the boards with scaled sprites (`hangon`, `outrun`, X and Y), System 24, System 32 and Multi 32, other makers' copies of System 16 and 18, and the boards of 1976 to 1987: `blockade`, VIC Dual, the G-80, `zaxxon`, `turbo`, System 1 and 2 and some smaller ones. Left: several boards linked together (`gprider`, `rascot`), speed on handhelds.
5. **Taito** (runs): the F2, B, Z, H, X, L, SZ and F3 systems, `slapshot`'s board, the boards with several screens, those with one 68000 before the F2, and the smaller ones of 1980 to 1990. Left: `realpunc`, and a dozen boards that FBNeo hasn't got either.
6. **Capcom before the CPS** and copies of the CPS1 (run).
7. **Irem, Data East, Konami, Toaplan, Psikyo, Cave and IGS** (under way): the larger boards run. Then Seibu, Jaleco, Nichibutsu, Video System, UPL, Technos, Tecmo, SNK before the Neo Geo, Alpha, Kaneko, NMK, Atlus, Metro, Seta, Gaelco and the Korean makers.
8. **The boards of 1978 to 1986** (under way): Namco, Nintendo, Midway, Williams, Bally, Exidy, Gottlieb, Cinematronics, Atari, Universal, Stern, Zaccaria, and the many that ran on copies of their boards.
9. **Small makers** with a board or two each (70 of them have a driver).

10. **Boards still missing that are known well** (to do, in about this order; named by MAME's drivers):
    - `konami/konamigx.cpp` (41 sets; several of its chips are here already), `cinematronics/leland.cpp`, `tatsumi/tx1.cpp`, `atari/cyberbal.cpp`
    - `cinematronics/cinemat.cpp` (lines), `atari/atarigt.cpp`, `bally/balsente.cpp`, `nintendo/n8080.cpp`, `universal/cosmic.cpp`
    - Atari's first ones: `atari/pong.cpp`, `atari/sprint2.cpp`, `atari/firetrk.cpp`
    - `cinematronics/dlair.cpp`, which needs images of laserdiscs
11. **What FBNeo has beyond those**: `atari/atarig42.cpp`, `atarigx2.cpp`, `liberatr.cpp`, `dragrace.cpp`, `skyraid.cpp`, `tunhunt.cpp`, `tomcat.cpp` and `videopin.cpp`; `tatsumi/cyclwarr.cpp`, `apache3.cpp` and `roundup5.cpp`; `ussr/tiamc1.cpp`, `meadows/lazercmd.cpp`, `igs/igs_fear.cpp`, `zaccaria/laserbat.cpp`, `alpha/shougi.cpp`, `cinematronics/cchasm.cpp`, `konami/kontest.cpp`, `taito/galastrm.cpp`, `irem/m62_bkungfu.cpp`, `edevices/mugsmash.cpp`, `misc/alinvade.cpp`, `flipjack.cpp`, `tattack.cpp` and `esripsys.cpp`; `seibu/bloodbro_ms.cpp`; and the next point.
12. **What FBNeo alone has**: 29 games that MAME doesn't have, and about 660 altered versions (hacks, translations) of games that are here already, most of them on CPS1, CPS2 and PGM. First those with the same ROM sizes as a set that is here (436), then those with others (192), then those that need more of the board (35). MAME can't be their reference: each has to start, play and go on from a state, with its parent matching MAME.

Not part of it: consoles and arcade boards made of console hardware, which stay with the emulators of those consoles; and boards with 3D pictures. Other arq emulators have them.

The Neo Geo is built in from arqNEO (the submodule `arqneo`, at a release of its own): it is worked on there, and a new release comes in by moving the submodule. `libretro/both.c` hands a game to one of the two.

Not started: points 11 and 12, and point 10 but for a part of Konami GX.

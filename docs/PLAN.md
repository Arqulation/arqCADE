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
4. **Sega** (runs): System 16A, 16B and 18, the boards with scaled sprites (`hangon`, `outrun`, X and Y), System 24, System 32 and Multi 32. Left: two boards linked together (`gprider`, `rascot`), the bootlegs that MAME has in files of their own, speed on handhelds.
5. **Taito** (under way): the F2, B, Z, H, X, L, SZ and F3 systems, `slapshot`'s board, the boards with several screens, those with one 68000 before the F2, and the smaller ones of 1981 to 1990 that `src/sets.h` lists. Left: the rest of the small ones, `halleys`, `2mindril`, `realpunc`, and the O system at the very end.
6. Then Irem, Data East, Konami, Toaplan, Cave, Psikyo and PGM, and after them the classic boards of 1978 to 1986.

Not part of it: consoles and arcade boards made of console hardware, which stay with the emulators of those consoles; boards with 3D pictures; and the Neo Geo. Other arq emulators have them.

Not started: cheats and high scores (arqNEO has both), the standalone app, FBNeo's own sets that MAME doesn't have.

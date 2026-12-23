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
3. **CPS3** (runs): an SH-2, flash chips and a disc. Left: speed on weaker handhelds, which may need Arqulators' SH-2 recompiler. It expects its RAM where this board has flash.
4. The rest in the scope Doc's order.

Not started: cheats and high scores (arqNEO has both), the standalone app, FBNeo's own sets that MAME doesn't have.

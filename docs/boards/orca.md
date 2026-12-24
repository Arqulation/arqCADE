# Orca's boards

The drivers are in `src/orca`; `src/konami/boards.inc` says which of MAME's files each stands for. They are built on `src/konami/small`.

## Guesses that a real board, or a video of one, would settle

- **The boards with a 40C**: 396 dots by 256 lines are MAME's numbers. `vastar` was measured at 60.58 pictures a second, and has 60.61 here.
- **`sub`**: the sound processor's interrupt comes twice a picture, as in MAME.
- **`bounty2`**: it doesn't work here, and not in MAME.

## On purpose not as MAME has it

- **`espial`**: its program can switch the interrupt off. In MAME the switch does nothing, by a slip.

## Pictures that part from MAME's and need nothing done

- **`99lstwarb`, `buzzard`, `gyrodine`**: their two Z80s take turns of other lengths here, and what one finds of the other's differs by that.

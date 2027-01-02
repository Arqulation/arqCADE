# Cinematronics' boards

The drivers are in `src/classic`: `cinemat` with the processor `cpuccpu`, which is made of plain chips and draws lines, and `leland` with its sound board `lelandsound`, an 80186 (`src/cpu80186`) and up to eight converters.

`dlair` isn't here: it needs the pictures of a laserdisc.

## Guesses that a real board, or a video of one, would settle

- **All of `cinemat` but demon and qb3**: how they sound. Each has a circuit of its own, which MAME calculates part by part. They are silent here.
- **`wsf`**: what sets the volume of the converter that reads by itself. Full volume is taken, as in MAME.

## On purpose not as MAME has it

- **`offroad`, `redlin2p`**: they are heard. In MAME 0.289 their output stays at one level.

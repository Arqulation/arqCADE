# Stern's boards

The driver is `src/stern/berzerk`, for berzerk, frenzy and moonwarp. Their speech is an S14001A (`src/s14001a`), their effects are Exidy's (`src/classic/exidysfx`).

## Guesses that a real board, or a video of one, would settle

- **All**: by a note in MAME a read of port 4E takes back an interrupt that is waiting. It isn't done in MAME, and not here.

## On purpose not as MAME has it

- **`moonwarp`**: its dial moves once a picture. In MAME it moves with each read.

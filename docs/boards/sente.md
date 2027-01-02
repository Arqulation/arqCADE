# Bally's and Sente's board

The driver is `src/classic/balsente`, with the sound board `sente6vb`: a 6809 and six CEM3394s (`src/cem3394`), a synthesizer's voice each. The 6809's program has to be there as `sente6vb.zip`.

## Guesses that a real board, or a video of one, would settle

- **`shrike`**: how its game is begun. It asks for both buttons of the seat, and none of its five buttons together begin it, here or in MAME.
- **`triviaes4`, `triviaes5`**: what is on the sound board of the copies from Maibesa, and at which clocks. They are silent, as in MAME, which marks them as not working.
- **All**: how sharp the filter of a CEM3394 is above 10 kHz. Ours leaves 3 dB more than MAME's.

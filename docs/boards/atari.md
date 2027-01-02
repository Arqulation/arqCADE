# Atari's later additions

The drivers are in `src/classic`: `sprint2` (also sprint1 and dominos), `firetrk` (also superbug and montecar), `dragrace`, `skyraid`, `videopin`, `liberatr`, `tunhunt`, `tomcat`, `cyberbal`, `atarig42` (also the GX2's games) and `atarigt`. `src/cage` is the sound board of the GT, and `src/cpu320c31` its processor, whose own program has to be there as `tms320c31.zip`.

The sets of pong, and those like it, aren't here: they have no processor, and MAME calculates their whole circuit.

## Guesses that a real board, or a video of one, would settle

- **`tomcat`**: how it sounds. The sound board's program is lost, so it is silent, as in MAME.
- **`liberatr`**: where its stars stand. They hang on the POKEY's random numbers, and so on when the program reads them.
- **`rrreveng`**: what the table at CA0000 holds. MAME marks the sets as not working.
- **`primrage`**: whether all four of CAGE's channels are heard. Its sound board has only one of the two converters, as a note in MAME says. All four are mixed, as in MAME.

## On purpose not as MAME has it

- **`tmek`**: its four speakers, two of them in the headrest, are mixed to the left and the right.

## Pictures that part from MAME's and need nothing done

- **`tunhunt`**: explosions and stars, by the POKEY's random numbers.
- **`liberatr`**: the stars, for the same reason.

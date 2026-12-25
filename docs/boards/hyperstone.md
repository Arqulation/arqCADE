# Boards with a Hyperstone

F2 System's, SemiCom's, Omega System's and others' boards of 1999 to 2002 (`vamphalf`), Eolith's (`eolith`), Limenko's (`limenko`) and Dong Sung's (`pasha2`). The drivers are in `src/toaplan`. The E1-16 and E1-32 are `src/e132`, the QS1000 is `src/qs1000`, and the 8052 inside it and beside it `src/cpu8051`. `gstream`, `x2222` and `mosaicf2` have a Hyperstone too, and are in [small.md](small.md) with what is to be said about the processor.

## A document says one thing and MAME another

- **The memories' waits**: Hyperstone's manual gives them all, and the programs set them in the BCR for each of four areas. MAME doesn't count them, and neither does arqCADE yet, so every program here has more time than on its board. `raccoon`'s clocks and movements seem too quick for that reason (MAME lists it as not working), and the EEPROMs of these boards have to be done sooner than a real one is, because some programs wait for them by counting.

## Guesses that a real board, or a video of one, would settle

- **The QS1000**: its samples end where they end, and are as loud as the registers say. What it does with loops, envelopes and its filter isn't known, here or in MAME.
- **`misncrft`, `wivernwg`, `worldadv`**: what their FPGAs answer to other numbers than the few that the programs are known to send, some of them after a quarter of an hour or later. The known answers were worked out from the programs by MAME's authors.
- **`boonggab`**: how its seven photo sensors follow each other when the figure is hit. One of them at a time is taken, which says how far it went.
- **Eolith's blank**: how long its bit is there. 22 of 262 lines are taken, from the picture's end on.
- **Eolith's register at FC400000**: what bit 8 does. `puzzlekg` sets it.
- **The gradation boards' AT89C52** (`landbrka`, `landbrkb`, `hidctch2`, `hidnc2k`): what bits 8 and 9 of the port at FC000000 say. They seem to be its answers when the program hands it a byte. Its program isn't read out, another set's runs in its place, and the two bits change by chance, as in MAME.
- **`klondkp`** draws two pictures in turn. The first one is always shown, as in MAME.
- **`pasha2`**: its music. An AT89C52 plays it on an Atmel DREAM, of which nobody knows enough. It is silent here, as in MAME.
- **`yorijori`** doesn't work in MAME, and not here either.

## On purpose not as MAME has it

- **Eolith's dots that are clear** (`candy` and all others with 16 bits a dot): a dot with its highest bit set isn't written, but only while bit 6 of the register at FC400000 is set. Every program sets it before it draws something over a picture, and clears it before it fills one. MAME always leaves such dots out, and notes that `candy`'s screens keep things which a real board wipes out.
- **The banks of the QS1000's program** lie 64 KiB apart on every board. MAME has them 7F00h apart on `misncrft`, `wivernwg` and `yorijori`, so that all but the first are read from the wrong place. That `misncrft`'s sound stops in its fifth stage, as MAME notes, may come from there.
- **`pasha2`** shows a picture for two blanks, as its program's loop asks. MAME has the processor sleep until the next interrupt after each look at the count, and shows each picture for three.

# Boards of smaller makers

Dooyong, SunA, Unico, Yun Sung, Comad, Playmark, Oriental Soft, SemiCom, and single boards of Face and others. The drivers are in `src/toaplan`: `dooyong`; `suna8`, `suna16`; `unico`, `drgnmst`, `silkroad`, `goori`; `yunsung8`, `yunsun16`, `nmg5`; `galspnbl`, `zerozone`; `playmark`, `powerbal`, `sderby`, `drtomy`; `promat`, `f32`, `gstream`; `goindol`, `funybubl`, `cultures`, `macrossp`. Most are one processor and simple pictures, and share `plain`. The Hyperstone E1-32 of `gstream` is `src/e132`, the ES5506 of `macrossp` `src/es5506`.

## A document says one thing and MAME another

- **The E1-32**: Hyperstone's manual of 1996 is followed for SETADR's carry, ADDC, SUBC, the cycles of MUL, MULS and MULU, and which value of FCR the timer's interrupt goes by. `arcrun -mame` puts MAME's way in where a program could show it.

## Guesses that a real board, or a video of one, would settle

- **How many frames a second**: most of these boards are taken for 60, as in MAME, since nobody has measured one. Measured ones have what fits their crystals: `bestbest` 264 lines at 15.62 kHz, `hardhead` 59.1 frames, `powerbal` 61, `shinygld` 57.47, `searchp2` a slower one than its kin.
- **`rshark`, `superx`, `popbingo`**: what interrupts the 68000 in the middle of the picture. Line 120 is taken.
- **`drgnmst`**: what its register for the order of the maps says bit by bit. A list of the values that have been seen stands in for it, as in MAME.
- **`nmg5`**: three of the eight orders of its maps and sprites, which no program has been seen to ask for.
- **`uballoon`, `goindol`, `hardhea2`, `starfigh`, `sparkman`, `sranger`**: what the protection blocks beside their processors do beyond the answers that the programs are known to want. As on MAME, some of the questions are taken out of the programs.
- **`sderby` and those like it**: the hopper, and what takes notes. The programs start over if they hear of a fault there.
- **The MSM6295s of the copies**: which clock and which setting of its pin 7, where MAME asks for it.

## On purpose not as MAME has it

- **`macrossp`**: the loop in which its program waits runs, and the second processor is asked without holding the main one for 50 microseconds. What a fade darkens is darker in the picture too, not only on MAME's screen.
- **`suna8`** turned round by its switch stands where the picture is, not half in the blank.
- **`yunsun16`**: a sample of one byte that the program sends all the time is played.
- **The blank's bit** lasts as long as the blank on `gulfstrm`, `pollux`, `magicstk` and `3x3puzzl`. MAME gives it 2.5 ms.

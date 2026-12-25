# Cave's and IGS's boards

Cave's 68000 boards, IGS's PGM, the boards of the IGS011, `lordgun`, `iqblock`, Cave's SH-3 boards and the PGM2. No maker's document was found for the picture and sound chips; what follows is what MAME's authors guessed, or what is done another way here and why. `arcrun -mame` puts MAME's way in for the second list.

## Guesses that a real board, or a video of one, would settle

- **`sailormn` and the other Cave boards with a Z80**: what the flags at offset 6C of the sound latch mean, whether the Z80's port 20 and the 50 microseconds' stop after a command are the hardware's, and how long before the blank the interrupt before it comes.
- **`sailormn`, `agallet`**: whether the 68000 gets a second reset 1 ms after power, as MAME has it. It is left out here.
- **`pwrinst2a`**: whether the word at D46C of its program is a bad dump. MAME reads D482 there, and so does this.
- **`donpachi` and every board with a YMZ280B**: how a voice goes to silence at its end.
- **PGM, interrupt 3**: MAME never asks for it, but the BIOS and `orlegend` have a handler that answers a latch with it. Whether the Z80 asks for it by writing one of its latches isn't known.
- **`kovbl`, `kovplusbl`**: MAME deciphers their programs though they are plain, and shows only the BIOS. They run here.
- **`kovgsyx`, `kovlsqh`, `kovlsqh2`, `kovlsjb`, `kovlsjba`**: their protection chips are other makers' and not dumped. They stop with an error, as in MAME.
- **`svg`, `svghk`, `happy6`**: what bits 11 to 15 of the IGS023's register for the background's size do. The programs change them with the scene.
- **`happy6100cn`**: the region word in its ROM is 3586, unlike the others'.
- **`drgnwrld`** and the other boards of the IGS011: the picture rate (60 is taken), what asks for interrupt 5 and how often, and which bit of A38000 is which interrupt.
- **CV1K**: the costs of the SH-3's memory follow MAME 0.289, whose authors call them experimental. What the drawing chip does with a rectangle beyond its memory's right edge, and how a YMZ770 plays a phrase of another rate, isn't known.
- **PGM2**: the ARM's clock and the times of its memories. 100 MHz is taken. The card reader's processor isn't dumped; its orders are answered as MAME does.
- **PGM2**: where a flipped sprite that is also drawn larger begins.

## On purpose not as MAME has it

- **PGM, interrupt 4**: MAME asks for it once a picture. The IGS023 has a bit for a request every 62 lines and one for each blank, and `dw2001`, `theglad`, `dmnfrnt`, `happy6`, `svg` and `killbldp` set the first. The register is followed here.
- **`py2k2`, `pgm3in1`**: the orders that choose a column keep it here, as on `kov`; in MAME it stays 0.
- **PGM, the clock chip**: the day of the week is counted from the date; MAME makes one up.
- **`dwpc`**: starts and can be played; in MAME its protection chip isn't found.
- **`drgw2100hk`, `drgw3100`, `drgw3103`**: take the only region that their programs hold.
- **`vbowl`, `vbowlj`**: interrupt 3 is the ICS2115's own line. MAME calls the routine 240 times a second where the chip's timer runs at 262.5, so its music is 9 % too slow.
- **`iqblock`, `grndtour`**: the picture is black while the program has it switched off. MAME keeps the last one.
- **CV1K, drawing mode 2 of the destination**: MAME multiplies all three colors by the red one's factor.
- **CV1K, instructions**: every fetch goes through the cache, as on the chip. In MAME's recompiler nearly all are free, so only its interpreter can be compared.

## Pictures that part from MAME's and need nothing done

- **`metmqstr`, `sailormnu`, `guwange`, `hotdogst`**: a dot at the edges of sprites that are drawn smaller, against MAME before 0.289, which picked the dots by other arithmetic.
- **`kov2`, `kov2p`, `ddp2`**: the 68000 waits for an answer of the ARM. In MAME it sees it only in its next turn; with shorter turns MAME's pictures come to be the same as these.
- **`ibara`, `ibarablk`, `pinkswts`, `mmpork`** and their copies: a counter of milliseconds in the work RAM drifts by up to a frame, and what scrolls is a frame apart. Why isn't known.

# Data East's boards

The drivers are in `src/dataeast`: `dec0` (68000 boards of 1987 to 1990), `actfancr` (also stadhero and madmotor), `dec8`, `karnov`, `brkthru` (also sidepckt, exprraid, shootout, pcktgal, firetrap, compgolf, chanbara, metlclsh and thedeep), `btime` (also progolf), `kchamp`, `kingofb`, `bwing`, `liberate`, `decocass`, `cninja` (all 68000 boards with the later picture chips), `tumbleb` (the copies of one of them), `lemmings`, `decoarm` (those with an ARM) and `decomlc`. Their chips are files of their own: `bac06`, `deco16`, `deco52`, `deckarn`, `decoace` and `decolines` (pictures), `deco146` (inputs and guard), `decocrypt`, and `decosound` (the part that makes the sound, for all of them). `slices.h` and `fmtimers.h` are only for comparisons with MAME.

These sets refuse to load: `automat`, `mastbond`, `secretab`, `funkyjetb` and `cninjabl2`, which don't work in MAME either, and `prosoccr`, `prosport`, `prosporta`, `lockload`, `lockloadu` and `gunhard`, whose boards have parts that aren't written yet.

## A document says one thing and MAME another

- **The timers of a YM2203, YM3526 and YM3812**: by Yamaha's manuals they count samples, or groups of samples, that no write moves. MAME starts them anew at each write, a little early or late. The chips' way is taken, and MAME's for comparisons. `sidepckt`'s music, which starts its timer again at every interrupt, is 0.6 % faster by it than MAME's.

## Guesses that a real board, or a video of one, would settle

- **How many frames a second**: `sidepckt`, `pcktgal`, `compgolf`, `thedeep`, `karnov`, `actfancr` and `liberate`, with their clones and the boards like them, are taken for 272 lines of 384 dots at 6 MHz, 57.44 frames, as the other boards of those years with a crystal of 12 MHz. That rate was measured on a board of Technos with the same parts. MAME has 58 or 60 for these.
- **The clock of a HuC6280 that plays the sound**: a third of its crystal's rate, as was measured on `captaven`, `dietgo` and `rohga`. For `funkyjet`, `supbtime` and `boogwing` MAME has a quarter.
- **`twocrude`'s YM2203**: 1.3425 MHz was measured on the chip, and its music has the right pitch only at three times that. The second is taken, as in MAME.
- **`kingofb`** has one crystal of 18 MHz, and MAME runs its four Z80s at 4 MHz. So does this.
- **The register that sets up a 104**: said to be at C. MAME uses 8 for both this chip and the 146, and so does this.
- **How fast the ARMs run**: 7 MHz was measured on the board of `simpl156`, whose games need about 28 as MAME counts cycles. 28 MHz is taken there, and 14 on `skullfng`'s board. Either MAME's times for the instructions are too long, or the memory is faster than thought.
- **`skullfng` and its kin**: what two bits that the program waits for stand for (at 200070 and 44001C). They change at each read, as in MAME. And whether the upper bits of a list of tiles count for blocks that are in the ROM.
- **`dragngun`**: its films come out of a video processor of Intel's that nobody has emulated. The program's test of it is left out.
- **`karnovjbl`**: its microcontroller hasn't been read out. The game starts, and its first scene stands still, as in MAME.
- **`liberate` and `dualaslt`**: how the 6502 behind Data East's logic gets from the reset vector to the program's first instruction. A few bytes before it hold opcodes that a 6502 hasn't got. They pass in a cycle each, as in MAME. The logic may leave those first bytes as they are: read so, they are a program.

## On purpose not as MAME has it

- **`rundeep` and `thedeep`**: the program writes a command and counts on the answer about 106 microseconds later, and its guard takes 99 to 105 for it. After each command both go on in small steps for 200 microseconds. A second command that comes while the first one's flip-flop is still held down doesn't ask again.
- **`hippodrm`, `ffantasy`, `robocop` and the boards with an i8751**: the 68000 and the processor beside it take short turns while the one waits for the other. MAME lets each run for a 300th of a second at a time on some of them.
- **The bit that says that the picture is blank** is given for the cycle in which the program reads it. `ghostb` and `meikyuh` go on only if it comes within a certain instruction.
- **The MSM6295's samples are held** between two of its own, as the chip does it. MAME smooths them, so at 10 kHz `joemacr`, `osman`, `charlien`, `hvysmsh` and `captaven` are 3 to 6 dB louder here.

## Pictures that part from MAME's and need nothing done

- **`stadhero`**: its dice are a counter that goes on until the program sees the blank. Coins and buttons reach it an instant earlier in MAME, so it plays another match there.
- **`hippodrm` and `ffantasy`**: their random numbers count how long the 68000 waits for the HuC6280. With that count taken out of both, all pictures are the same.
- **`firetrap`** takes its random numbers from the Z80's R register, which no two emulators have alike.
- **`metlclsh`**: its two processors change the same RAM, and MAME lets one run for longer before the other. One picture in seventy differs a little.
- **`avengrgs`**: its memories are the same throughout. In its fades the new colors begin at line 8 here and at line 4 in MAME, for the SH-2 comes to them a little later.
- **`semibase`**: MAME's random numbers have already filled in for a microcontroller's program that nobody has read out.
- **`stoneage` and `backfire`** stop MAME 0.289 by faults of its own. Beside 0.285 they are the same.
- **`wtennis`** begins with a test of itself and stays there until a coin is put in, in MAME as well.

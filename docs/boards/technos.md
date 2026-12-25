# Technos' boards

The drivers are in `src/dataeast`: `mystston` (the boards with a 6502 and Data East's picture parts: mystston, bogeyman, tagteam, ssozumo, dogfgt, matmania, maniach), `renegade`, `xain`, `ddragon` (also ddragon2, chinagat and what was made after them), `ddragon3` (also ctribe and wwfsstar), `blockout`, `shadfrce`, `vball`, `spdodgeb` and `battlane`. `msmpair` and `msmplayer` are the parts beside some of the MSM5205s, and `decosound` makes the sound of the boards with a YM2151 and an MSM6295.

`ddragon6809` and its three clones refuse to load. They are copies with three 6809s that don't work in MAME either.

## A document says one thing and MAME another

- **`tagteam`**: its schematic has a transistor behind each color, with 47 ohms up and 470 ohms down. By MAME's note that gives a bad picture. So MAME works the colors out without it, makes the darkest one black and the brightest one white, and lets the others go along. This does the same.

## Guesses that a real board, or a video of one, would settle

- **`battlane`**: how many frames it has a second, and how long its blank is. MAME's 60 and 2.5 milliseconds are taken. Its processors may be 6809s or 6809Es; what is printed on both was scratched off.
- **`blockout`'s sets `agress` and `agressb`**: the program's first instruction also sets the 68000's trace bit, which leads into its routine for errors. What keeps the board from that isn't known. The bit is taken out of the instruction, as in MAME.
- **`xsleena`, `shadfrce`**: the program looks for the blank's bit in a loop, and its interrupt must not come first. So the bit comes a line before the interrupt, as in MAME. How the boards do it isn't known.
- **`shadfrce`, `ddragon3`, `ctribe`**: 448 dots by 272 lines are guesses of MAME's.
- **`bogeyman`, `dogfgt`**: nobody has looked at the resistors behind their palettes, so the bits' weights are even ones.
- **`tstrike`**: its guard's program belongs to another version. `tstrikea`'s answers are given in its place, as in MAME.

## On purpose not as MAME has it

- **`ddragon3`, `ctribe`, `wwfsstar`**: a change of the scroll registers shows from the next line on. MAME draws 16 lines at a time.
- **`vball`**: each line scrolls by what the register holds when it is drawn. MAME scrolls the map in strips of 16 lines, by what the register held in the frame's last 32 lines.
- **`shadfrce`**: the brightness is the upper five bits of its register. MAME takes all eight.

## Pictures that part from MAME's and need nothing done

- **`maniach`, `maniach2`**: their random numbers count how often a loop runs that waits for the 68705, and the two processors take turns of other lengths here.
- **`dogfgt`**: it changes a sprite while the picture is made, so a row of its dots differs in one picture of a hundred.
- **`blockout`**: it draws its picture while the frame ends, so a few pictures show a part of a piece more or less.

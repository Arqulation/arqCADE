# Fuuki's boards

The FG-2 and the FG-3. No maker's document was found; what follows is what MAME's authors guessed. No set parts from MAME's pictures.

## Guesses that a real board, or a video of one, would settle

- **All of them**: that interrupt 1 comes at line 248, and how many frames the sprites are behind the maps.
- **`asurabld`, `asurabus`**: how loud the YMF278B's outputs are against each other.

## On purpose not as MAME has it

- **Both boards**: a sprite that is drawn smaller is shrunk as a whole. MAME shrinks each tile by itself and leaves it a dot or two too large.
- **Both boards**: a line of the picture is made with what the registers held at its start. MAME looks at them at the line's interrupt only.

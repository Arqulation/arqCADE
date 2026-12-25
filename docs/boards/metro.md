# Imagetek's boards (Metro and others)

The boards with an I4100, I4220, I4300 or I5000. No maker's document was found; what follows is what MAME's authors guessed, or what is done another way here and why. `arcrun -mame` puts MAME's way in for the second list.

## Guesses that a real board, or a video of one, would settle

- **All of them**: how long the unit that unpacks maps works. MAME has 500 microseconds whatever it does.
- **`vmetal` and others with interrupt 4**: that it comes 480 times a second, and what asks for it.
- **`hyprduel`, `magerror`**: the picture rate, taken for 60.
- **`bangball`, `batlbubl`**: the picture rate. MAME takes 60, since they don't seem to like the other boards' 58.2.
- **`rabbit`**: everything about the I5000's sound but the ADPCM's form; when its unit for maps is done; and which of its registers gives a map's place before another.
- **`puzzlet`, `metabee`**: need an H8 and have no board here.

## On purpose not as MAME has it

- **The unit that unpacks maps** takes time by its work: 10 microseconds and 150 nanoseconds for each byte it reads and each place it fills. These numbers are guesses too.
- **`rabbit`**: the grown sprites' picture has no gaps, and each of its dots is chosen from the picture's side.

# What arqCADE offers beside MAME and FBNeo

Looked at on 2026-12-25: MAME 0.289's source with its libretro core, and libretro's documentation page of FBNeo (never its code, whose license is not
for us). "Here" is this tree; what is marked untested was written that day.

| | MAME's libretro core | FBNeo's | Here |
|---|---|---|---|
| Pads: named buttons that the frontend can remap | yes | yes | yes |
| The left stick as the D-pad | not checked | not checked | yes, an option, on by default; dials, wheels, guns and second sticks keep the stick |
| Button layouts to choose from | yes | Classic, Modern, 6-Panel | Pad, Modern, Panel (untested) |
| 4-way sticks | yes | not documented | yes, by itself for the 860 sets whose cabinet had one in MAME's lists, or as chosen (untested) |
| Turbo buttons | a plugin | by the frontend | yes (untested) |
| Light guns, touch, mouse, analog aim | yes | yes | yes; a mouse for each player, which aims guns as well (tried in 3 games) |
| Dials, trackballs, pedals, second sticks | yes | yes | yes, with a mouse for each player (untested beyond the first) |
| Mahjong panels | keyboard | not documented | keyboard, or a cursor along the keys on a pad, with buttons for the calls (tried in 4 games) |
| DIP switches as options, test and service switches | its own menu | yes | yes |
| Save states, rewind | yes, by game | yes | yes; 313 games of 144 board files went on from one as without it, to the byte (tests/skiptest.c) |
| Run-ahead, preemptive frames, netplay | not documented | yes | run-ahead of two frames, also with a second instance, shows the right picture in RetroArch 1.22.2 (8 games); preemptive frames ran without input only; netplay kept in step for 2,500 frames (3 games, checked every 30 frames); hidden frames are not drawn on Neo Geo and 153 board files (tests/skiptest.c), and are on some 50 others |
| High scores by hiscore.dat | a plugin | yes | yes, in any memory the main processor writes to: 143 of 157 games of as many boards found theirs and had it back |
| Cheats from the frontend | its own | yes, and its own | yes, in any memory the main processor writes to |
| Main processor's clock | yes | yes | 25 to 400% |
| Sound processor's clock | yes | not documented | no: it would change the music's speed on many boards |
| Samples | yes | yes | yes |
| Sets known by their contents, split, merged or not | by name | by name | both |
| Patched sets, IPS | no | yes | a set whose files were changed loads, by their names and sizes; IPS patches as FILE.ips in its zip or in SET.patch.zip beside it |
| Achievements' memory map | not documented | yes | yes, the main memory |
| Choice of a version in a merged set | no | no | yes |

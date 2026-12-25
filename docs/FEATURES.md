# What arqCADE offers beside MAME and FBNeo

Looked at on 2026-12-25: MAME 0.289's source with its libretro core, and libretro's documentation page of FBNeo (never its code, whose license is not
for us). "Here" is this tree; what is marked untested was written that day.

| | MAME's libretro core | FBNeo's | Here |
|---|---|---|---|
| Pads: named buttons that the frontend can remap | yes | yes | yes |
| Button layouts to choose from | yes | Classic, Modern, 6-Panel | Pad, Modern, Panel (untested) |
| 4-way sticks | yes | not documented | yes, by itself for the 860 sets whose cabinet had one in MAME's lists, or as chosen (untested) |
| Turbo buttons | a plugin | by the frontend | yes (untested) |
| Light guns, touch, mouse, analog aim | yes | yes | yes; the mouse aims no gun yet |
| Dials, trackballs, pedals, second sticks | yes | yes | yes, with a mouse for each player (untested beyond the first) |
| Mahjong panels | keyboard | not documented | keyboard only: **a pad can't play them** |
| DIP switches as options, test and service switches | its own menu | yes | yes |
| Save states, rewind | yes, by game | yes | yes, the same every time |
| Run-ahead, preemptive frames, netplay | not documented | yes | the states allow it; **not yet checked in RetroArch**, and hidden frames are drawn all the same |
| High scores by hiscore.dat | a plugin | yes | yes, in any memory the main processor writes to: 143 of 157 games of as many boards found theirs and had it back |
| Cheats from the frontend | its own | yes, and its own | yes, in any memory the main processor writes to |
| Main processor's clock | yes | yes | 25 to 400% |
| Sound processor's clock | yes | not documented | no |
| Samples | yes | yes | yes |
| Sets known by their contents, split, merged or not | by name | by name | both |
| Patched sets, IPS | no | yes | no: a patched file isn't recognised |
| Achievements' memory map | not documented | yes | yes, the main memory |
| Choice of a version in a merged set | no | no | yes |

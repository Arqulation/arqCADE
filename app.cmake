# What the standalone app (Arqulators' app/) is for this core: its names, Android package, look and the
# games it opens. CMake writes them into app-info.h for the C code.
set(APP_ID arq_cade)
set(APP_NAME arqCADE)
set(APP_WORDMARK ARQCADE)
set(APP_ACCENT Red)
set(APP_JAVA_PACKAGE org.arq_cade.app)
set(APP_JAVA_CLASS Arq_cade)
# Its version, and how it's built: the CMake option that turns it on, and its target.
set(APP_VERSION 0.1)
set(APP_BUILD_OPTION ARQ_CADE_APP)
set(APP_BUILD_TARGET arq_cade-app)
# For the desktop: what it is, and the files it opens.
set(APP_COMMENT "Arcade emulator")
set(APP_MIME application/zip application/x-7z-compressed application/x-chd)
# The screen: the window is a multiple of it.
set(APP_WINDOW 384 224)
# The game list's files: each set is a zip or a 7z, which the core opens itself; a CPS3 disc is a chd, a Neo Geo cartridge also a .neo or .mvs file.
set(APP_EXTENSIONS zip 7z chd neo mvs)
set(APP_ARCHIVED)
# The systems: each one's key (its folder setting is <key>_folder), name, and the folder names it's
# found by in the Games folder (its key and these, any case). The keys are ROCKNIX's and ES-DE's folders.
set(APP_SYSTEMS arcade mame fbneo cps1 cps2 cps3 neogeo)
set(APP_SYSTEM_arcade "Arcade" "arcades")
set(APP_SYSTEM_mame "MAME" "mame-libretro" "mame-advmame" "mame-mame4all" "mame2003-plus" "mame current")
set(APP_SYSTEM_fbneo "FinalBurn Neo" "fbn" "fba" "final burn neo")
set(APP_SYSTEM_cps1 "Capcom Play System" "cps")
set(APP_SYSTEM_cps2 "Capcom Play System II" "cps-2")
set(APP_SYSTEM_cps3 "Capcom Play System III" "cps-3")
set(APP_SYSTEM_neogeo "SNK Neo Geo" "neo geo" "neo-geo" "mvs" "aes")
# The keyboard's default keys, as SDL names them (NONE for none), in libretro's order: B, Y, Select,
# Start, Up, Down, Left, Right, A, X, L, R, L2, R2, L3, R3. APP_BUTTON_NAMES names them in the menus,
# and APP_BUTTON_ORDER lists them by libretro's numbers. Which of the game's buttons each one is
# differs from game to game, so they have the pad's names; Select is the coin, L3 the service button and R3 the test switch.
set(APP_KEYS Z A BACKSPACE RETURN UP DOWN LEFT RIGHT X S Q W E R F1 F2)
set(APP_BUTTON_NAMES B Y Coin Start Up Down Left Right A X L R L2 R2 Service Test)
set(APP_BUTTON_ORDER 0 8 1 9 10 11 12 13 3 2 4 5 6 7 14 15)

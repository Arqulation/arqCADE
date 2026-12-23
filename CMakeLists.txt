# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later

cmake_minimum_required(VERSION 3.16)
project(arqCADE C)
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
# Android: libraries aligned for 16 KB memory pages, which Android 15 devices with them need to load
# them; they load on 4 KB devices as before.
if(ANDROID)
	add_link_options(-Wl,-z,max-page-size=16384)
endif()

set(ARQULATORS_TOOLS ON)
add_subdirectory(arqulators)

# What every board shares (src), and each family of boards in a folder of its own.
add_library(arq_cade STATIC src/arcade.c src/archive.c src/sets.c src/ports.c src/sound.c src/cpu68k.c src/cpu68020.c src/cpuv60.c src/cpuz80.c src/eeprom.c src/m48t35.c
	src/capcom/cps1.c src/capcom/cps2.c src/capcom/cps2crypt.c src/capcom/cps3.c src/capcom/cps3scsi.c src/capcom/cps3video.c src/capcom/cpsq.c src/capcom/cpsthread.c src/capcom/cpsvideo.c src/capcom/kabuki.c src/capcom/qsoundstand.c
	src/cpu8051.c src/ppi.c src/rf5c68.c src/sega/s16a.c src/sega/s16b.c src/sega/s16video.c src/sega/segacrp2.c src/sega/upd7759.c
	src/sega/s16cipher.c src/sega/s5195.c src/sega/s5296.c src/sega/s18.c src/sega/outrun.c src/sega/xboard.c src/sega/yboard.c src/sega/s24.c src/sega/s24video.c src/sega/s32.c src/sega/s32mcu.c src/sega/s32video.c src/sega/maths.c src/sega/segasound.c src/sega/hangon.c src/ym2203.c src/sega/s16road.c src/sega/scaler.c src/sega/segapcm.c src/sega/vdp5313.c src/sega/fd1089.c src/sega/fd1094.c src/sega/mc8123.c
	src/msm5205.c src/rp5c01.c src/ym2610.c src/taito/b.c src/taito/cchip.c src/taito/f2.c src/taito/f2video.c src/taito/pc080sn.c src/taito/pc090oj.c src/taito/rastan.c src/taito/taitosound.c src/taito/tc0100scn.c src/taito/tc0150rod.c src/taito/tc0180vcu.c src/taito/tc0480scp.c
	src/cpu6805.c src/taito/tc0090lvc.c src/taito/l.c src/upi41.c src/taito/p0.c src/x1001.c src/taito/x.c src/taito/tc0080vco.c src/taito/h.c src/taito/wide.c src/taito/z.c src/cpu6801.c src/taitoguard.c src/ym3526.c src/taito/bublbobl.c src/es5505.c src/es5510.c src/mc68681.c src/taito/en.c src/taito/tc0630fdp.c src/taito/f3.c)
target_include_directories(arq_cade PUBLIC src PRIVATE arqulators/deps arqulators/deps/libchdr/deps/miniz-3.1.1)
find_package(Threads REQUIRED)
target_link_libraries(arq_cade PUBLIC m Threads::Threads arqulators-m68k arqulators-m68020 arqulators-z80 PRIVATE arqulators-mcs48 arqulators-sh2 arqulators-disc miniz arqulators-archive arqulators-common
	arqulators-opm arqulators-opn arqulators-ay8910 arqulators-msm6295 arqulators-multipcm arqulators-nec arqulators-opl arqulators-opll arqulators-qsound arqulators-upd7810 arqulators-v60)
target_compile_options(arq_cade PRIVATE -O2 -Wall -Wextra -Wno-unused-function -Wno-psabi)
# (the V60's floating point the same on every machine)
set_source_files_properties(src/cpuv60.c PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
# (its loops over the dots of a line, in vectors)
set_source_files_properties(src/taito/tc0630fdp.c PROPERTIES COMPILE_OPTIONS "-O3")

# ARQ_CADE_SANITIZE checks the memory and the arithmetic of all but the processors' generated code (memory only there, as
# the other checks take the compiler many minutes).
option(ARQ_CADE_SANITIZE "Build with the address and undefined behavior sanitizers" OFF)
if(ARQ_CADE_SANITIZE)
	target_compile_options(arq_cade PUBLIC -g -fsanitize=address,undefined)
	target_link_options(arq_cade PUBLIC -fsanitize=address,undefined)
	set_source_files_properties(src/cpu68k.c src/cpu68020.c PROPERTIES COMPILE_OPTIONS "-O1;-fno-sanitize=undefined")
endif()

# arcrun runs a set without a frontend.
add_executable(arcrun tools/arcrun.c)
target_link_libraries(arcrun PRIVATE arq_cade)

# The libretro core, with Arqulators' libretro pieces.
add_library(arq_cade_libretro SHARED libretro/libretro.c libretro/picker.c)
target_link_libraries(arq_cade_libretro PRIVATE arq_cade arqulators-libretro)
set_target_properties(arq_cade_libretro PROPERTIES PREFIX "" C_VISIBILITY_PRESET hidden)
# RetroArch for Android lists cores by the _android ending.
if(ANDROID)
	set_target_properties(arq_cade_libretro PROPERTIES OUTPUT_NAME arq_cade_libretro_android)
endif()
target_link_options(arq_cade_libretro PRIVATE -Wl,--version-script=${ARQULATORS_LINK_SCRIPT} -Wl,--no-undefined)

enable_testing()
add_executable(cpsvideotest tests/cpsvideotest.c)
target_include_directories(cpsvideotest PRIVATE src/capcom)
target_link_libraries(cpsvideotest PRIVATE arq_cade)
target_compile_options(cpsvideotest PRIVATE -O2 -Wall -Wextra)
add_test(NAME cpsvideo COMMAND cpsvideotest)

# Made-up sets (tests/madeset.h): mkset packs a program of our own as one
add_library(madeset STATIC tests/madeset.c)
target_include_directories(madeset PUBLIC tests)
target_link_libraries(madeset PUBLIC arq_cade)
target_compile_options(madeset PRIVATE -O2 -Wall -Wextra)
add_executable(mkset tests/mkset.c)
target_link_libraries(mkset PRIVATE madeset)
target_compile_options(mkset PRIVATE -O2 -Wall -Wextra)
add_executable(settest tests/settest.c)
target_link_libraries(settest PRIVATE madeset)
target_compile_options(settest PRIVATE -O2 -Wall -Wextra)
add_test(NAME sets COMMAND settest ${CMAKE_CURRENT_BINARY_DIR}/settest-sets)
foreach(part 0 1 2 3)
	add_test(NAME every-set-${part} COMMAND settest ${CMAKE_CURRENT_BINARY_DIR}/settest-${part} all ${part} 4)
endforeach()
add_executable(coretest tests/coretest.c)
target_link_libraries(coretest PRIVATE madeset arqulators-libretro ${CMAKE_DL_LIBS})
target_compile_options(coretest PRIVATE -O2 -Wall -Wextra)
add_test(NAME core COMMAND coretest $<TARGET_FILE:arq_cade_libretro> ${CMAKE_CURRENT_BINARY_DIR}/coretest-folder)
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
	add_test(NAME boards COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/boards.py ${CMAKE_CURRENT_BINARY_DIR}
		${CMAKE_CURRENT_BINARY_DIR}/boards)
endif()

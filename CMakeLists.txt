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
file(GLOB ARC_SOURCES CONFIGURE_DEPENDS src/*.c src/*/*.c)
add_library(arq_cade STATIC ${ARC_SOURCES})
target_include_directories(arq_cade PUBLIC src PRIVATE arqulators/deps arqulators/deps/libchdr/deps/miniz-3.1.1)
find_package(Threads REQUIRED)
target_link_libraries(arq_cade PUBLIC m Threads::Threads arqulators-m68k arqulators-m68020 arqulators-z80 PRIVATE arqulators-mcs48 arqulators-m6809 arqulators-sh2 arqulators-disc miniz arqulators-archive arqulators-common
	arqulators-opm arqulators-opn arqulators-ay8910 arqulators-sn76489 arqulators-msm6295 arqulators-multipcm arqulators-nec arqulators-opl arqulators-opll arqulators-qsound arqulators-sp0256 arqulators-tms9918 arqulators-upd7810 arqulators-v60 arqulators-arm arqulators-m6502)
# (-ffp-contract=off: arithmetic in doubles, as the V60's and the sound circuits', the same on every machine)
target_compile_options(arq_cade PRIVATE -O2 -Wall -Wextra -Wno-unused-function -Wno-psabi -ffp-contract=off)
# (its loops over the dots of a line, in vectors)
set_source_files_properties(src/taito/tc0630fdp.c src/pgm/cv1kdraw.c PROPERTIES COMPILE_OPTIONS "-O3")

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

# The Neo Geo: arqNEO, pinned as the submodule arqneo and built with this repo's Arqulators, not with its own. Its machine is a library, as in its own build,
# and its frontend goes into the core beside arqCADE's (libretro/both.c). -DARQ_CADE_NEOGEO=OFF leaves it out.
option(ARQ_CADE_NEOGEO "Build arqNEO in, for the Neo Geo" ON)
if(ARQ_CADE_NEOGEO AND NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/arqneo/src/neo.c)
	message(FATAL_ERROR "arqneo is empty: run git submodule update --init, or leave the Neo Geo out with -DARQ_CADE_NEOGEO=OFF")
endif()
if(ARQ_CADE_NEOGEO)
	file(GLOB ARC_NEO_SOURCES CONFIGURE_DEPENDS arqneo/src/*.c)
	add_library(arq_neo STATIC ${ARC_NEO_SOURCES})
	target_include_directories(arq_neo PRIVATE arqneo/src arqulators/deps/libchdr/deps/miniz-3.1.1 arqulators/common)
	target_link_libraries(arq_neo PUBLIC miniz m arqulators-disc Threads::Threads ZLIB::ZLIB PRIVATE arqulators-m68k arqulators-z80 arqulators-opn)
	add_library(arq_neo_frontend STATIC arqneo/libretro/libretro.c arqneo/libretro/hiscore.c)
	target_include_directories(arq_neo_frontend PRIVATE arqneo/src)
	target_link_libraries(arq_neo_frontend PRIVATE arq_neo arqulators-libretro)
	set_target_properties(arq_neo_frontend PROPERTIES C_VISIBILITY_PRESET hidden)
	# (arqNEO's own build is optimized across its files, for up to 6% on ARM)
	include(CheckIPOSupported)
	check_ipo_supported(RESULT ARC_IPO LANGUAGES C OUTPUT ARC_IPO_WHY)
	foreach(part arq_neo arq_neo_frontend)
		target_compile_options(${part} PRIVATE -O2 -Wall -Wextra -Wno-unused-function)
		if(ARC_IPO AND CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT ARQ_CADE_SANITIZE)
			set_target_properties(${part} PROPERTIES INTERPROCEDURAL_OPTIMIZATION ON)
		endif()
	endforeach()
	foreach(name api_version cheat_reset cheat_set deinit get_memory_data get_memory_size get_region get_system_av_info get_system_info init load_game
			load_game_special reset run serialize serialize_size set_audio_sample set_audio_sample_batch set_controller_port_device set_environment
			set_input_poll set_input_state set_video_refresh unload_game unserialize)
		target_compile_definitions(arq_neo_frontend PRIVATE retro_${name}=neo_retro_${name})
		set_property(SOURCE libretro/libretro.c APPEND PROPERTY COMPILE_DEFINITIONS retro_${name}=cade_retro_${name})
	endforeach()
	target_sources(arq_cade_libretro PRIVATE libretro/both.c)
	target_link_libraries(arq_cade_libretro PRIVATE arq_neo_frontend arq_neo)
endif()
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
add_executable(samplestest tests/samplestest.c)
target_link_libraries(samplestest PRIVATE madeset)
target_compile_options(samplestest PRIVATE -O2 -Wall -Wextra)
add_test(NAME samples COMMAND samplestest ${CMAKE_CURRENT_BINARY_DIR}/samplestest-folder)
add_executable(partstest tests/partstest.c)
target_link_libraries(partstest PRIVATE arq_cade)
target_compile_options(partstest PRIVATE -O2 -Wall -Wextra)
add_test(NAME parts COMMAND partstest)
add_executable(z80waittest tests/z80waittest.c)
target_link_libraries(z80waittest PRIVATE arq_cade)
target_compile_options(z80waittest PRIVATE -O2 -Wall -Wextra)
add_test(NAME z80wait COMMAND z80waittest)

add_executable(cpur4600test tests/cpur4600test.c)
target_link_libraries(cpur4600test PRIVATE arq_cade)
target_compile_options(cpur4600test PRIVATE -O2 -Wall -Wextra)
add_test(NAME cpur4600 COMMAND cpur4600test)
add_executable(cpu34010test tests/cpu34010test.c)
target_link_libraries(cpu34010test PRIVATE arq_cade)
target_compile_options(cpu34010test PRIVATE -O2 -Wall -Wextra)
add_test(NAME cpu34010 COMMAND cpu34010test)
add_executable(coretest tests/coretest.c)
target_link_libraries(coretest PRIVATE madeset arqulators-libretro ${CMAKE_DL_LIBS})
target_compile_options(coretest PRIVATE -O2 -Wall -Wextra)
add_test(NAME core COMMAND coretest $<TARGET_FILE:arq_cade_libretro> ${CMAKE_CURRENT_BINARY_DIR}/coretest-folder)
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
	add_test(NAME boards COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/boards.py ${CMAKE_CURRENT_BINARY_DIR}
		${CMAKE_CURRENT_BINARY_DIR}/boards)
endif()

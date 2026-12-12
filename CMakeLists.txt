cmake_minimum_required(VERSION 3.20)
project(NewYearLemmings C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

find_package(SDL3 REQUIRED CONFIG)

# Native Amiga chip layer (shared by the harness and the native build)
add_library(amiga STATIC
  src/amiga/mem.c src/amiga/custom.c src/amiga/cia.c src/amiga/paula.c src/amiga/gamedata.c)
target_include_directories(amiga PUBLIC src/amiga)
target_compile_options(amiga PRIVATE -Wall -Wextra -Wno-unused-parameter)

# Host front end (SDL3 window, audio, input, test tooling)
add_library(frontend STATIC src/frontend/frontend.c)
target_include_directories(frontend PUBLIC src/frontend)
target_link_libraries(frontend PUBLIC amiga SDL3::SDL3)

set(MUSASHI ${CMAKE_SOURCE_DIR}/third_party/musashi)
set(MUSASHI_SRC ${MUSASHI}/m68kcpu.c ${MUSASHI}/m68kops.c ${MUSASHI}/m68kdasm.c ${MUSASHI}/softfloat/softfloat.c)

# Internal emulator harness (development only, never shipped)
add_executable(lemmings_harness src/harness/main.c ${MUSASHI_SRC})
target_include_directories(lemmings_harness PRIVATE src/harness ${MUSASHI})
target_compile_definitions(lemmings_harness PRIVATE MUSASHI_CNF="m68kconf_hl.h")
target_link_libraries(lemmings_harness PRIVATE frontend)

# Static recompiler (host tool)
add_executable(recomp tools/recomp/recomp.c ${MUSASHI_SRC})
target_include_directories(recomp PRIVATE src/harness ${MUSASHI})
target_compile_definitions(recomp PRIVATE MUSASHI_CNF="m68kconf_hl.h")

# Generated C for the game code. Inputs come from the game disk via the harness
# (tools/recomp/capture.sh) and are never committed.
set(CODE_IMAGE ${CMAKE_SOURCE_DIR}/gamefiles/analysis/code_image.bin)
file(GLOB COVERAGE ${CMAKE_SOURCE_DIR}/gamefiles/analysis/cov/*.txt)
add_custom_command(
  OUTPUT ${CMAKE_BINARY_DIR}/game_code.c
  COMMAND recomp ${CODE_IMAGE} ${CMAKE_BINARY_DIR}/game_code.c ${COVERAGE}
  DEPENDS recomp ${CODE_IMAGE} ${COVERAGE}
  COMMENT "Recompiling 68000 game code to C")

# Native build: recompiled game code + chip layer, no CPU emulator
add_executable(newyear_lemmings src/native/runtime.c ${CMAKE_BINARY_DIR}/game_code.c)
target_include_directories(newyear_lemmings PRIVATE src/native)
target_link_libraries(newyear_lemmings PRIVATE frontend)
set_source_files_properties(${CMAKE_BINARY_DIR}/game_code.c PROPERTIES COMPILE_OPTIONS "-O1;-Wno-unused-label;-Wno-unused-variable;-Wno-parentheses-equality")

# Verification build (development only): every recompiled block is re-run on Musashi
# from the same state and compared (registers, flags, memory accesses).
add_executable(newyear_lemmings_verify src/native/runtime.c src/native/verify.c ${CMAKE_BINARY_DIR}/game_code.c ${MUSASHI_SRC})
target_include_directories(newyear_lemmings_verify PRIVATE src/native ${MUSASHI})
target_compile_definitions(newyear_lemmings_verify PRIVATE RT_VERIFY MUSASHI_CNF="m68kconf_verify.h")
target_link_libraries(newyear_lemmings_verify PRIVATE frontend)

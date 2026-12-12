cmake_minimum_required(VERSION 3.20)
project(NewYearLemmings C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

find_package(SDL3 REQUIRED CONFIG)

# Native Amiga chip layer (shared by the harness and the recompiled build)
add_library(amiga STATIC
  src/amiga/mem.c src/amiga/custom.c src/amiga/cia.c src/amiga/floppy.c src/amiga/paula.c)
target_include_directories(amiga PUBLIC src/amiga)
target_compile_options(amiga PRIVATE -Wall -Wextra -Wno-unused-parameter)

# Internal emulator harness (development only, never shipped)
set(MUSASHI third_party/musashi)
add_executable(lemmings_harness
  src/harness/main.c
  ${MUSASHI}/m68kcpu.c ${MUSASHI}/m68kops.c ${MUSASHI}/m68kdasm.c ${MUSASHI}/softfloat/softfloat.c)
target_include_directories(lemmings_harness PRIVATE src/harness ${MUSASHI})
target_compile_definitions(lemmings_harness PRIVATE MUSASHI_CNF="m68kconf_hl.h")
target_link_libraries(lemmings_harness PRIVATE amiga SDL3::SDL3)

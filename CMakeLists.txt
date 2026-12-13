cmake_minimum_required(VERSION 3.20)

# APP_BUNDLE=ON builds the shippable app (named by APP_NAME, default "Christmas Lemmings 2026"): universal (arm64 + x86_64), SDL3
# built from source and linked statically, game files in Contents/Resources/data. Use a separate
# build folder (tools/app/build_app.sh). OFF (default) is the development build: Homebrew SDL3,
# plus the internal harness and the verification build.
option(APP_BUNDLE "Build the universal macOS app bundle" OFF)
if(APP_BUNDLE)
  set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
  set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
endif()

project(NewYearLemmings VERSION 1.0.0 LANGUAGES C)
set(APP_NAME "Christmas Lemmings 2026" CACHE STRING "Application name (app bundle, window title, dialogs)")

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

if(APP_BUNDLE)
  include(FetchContent)
  set(SDL_SHARED OFF CACHE BOOL "" FORCE)
  set(SDL_STATIC ON CACHE BOOL "" FORCE)
  set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
  set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(SDL3
    URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22.tar.gz
    URL_HASH SHA256=60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  FetchContent_MakeAvailable(SDL3)
  set(SDL_LIB SDL3::SDL3-static)
else()
  find_package(SDL3 REQUIRED CONFIG)
  set(SDL_LIB SDL3::SDL3)
endif()

# Native Amiga chip layer (shared by the harness and the native build)
add_library(amiga STATIC
  src/amiga/mem.c src/amiga/custom.c src/amiga/cia.c src/amiga/paula.c src/amiga/gamedata.c)
target_include_directories(amiga PUBLIC src/amiga)
target_compile_options(amiga PRIVATE -Wall -Wextra -Wno-unused-parameter)

# Host front end (SDL3 window, audio, input, test tooling)
add_library(frontend STATIC src/frontend/frontend.c)
target_include_directories(frontend PUBLIC src/frontend)
target_link_libraries(frontend PUBLIC amiga ${SDL_LIB})

set(MUSASHI ${CMAKE_SOURCE_DIR}/third_party/musashi)
set(MUSASHI_SRC ${MUSASHI}/m68kcpu.c ${MUSASHI}/m68kops.c ${MUSASHI}/m68kdasm.c ${MUSASHI}/softfloat/softfloat.c)

# Static recompiler (host tool)
add_executable(recomp tools/recomp/recomp.c ${MUSASHI_SRC})
target_include_directories(recomp PRIVATE src/harness ${MUSASHI})
target_compile_definitions(recomp PRIVATE MUSASHI_CNF="m68kconf_hl.h")

# Generated C for the game code. Inputs come from the game files via the harness
# (tools/recomp/capture.sh) and are never committed.
set(CODE_IMAGE ${CMAKE_SOURCE_DIR}/gamefiles/analysis/code_image.bin)
file(GLOB COVERAGE ${CMAKE_SOURCE_DIR}/gamefiles/analysis/cov/*.txt)
add_custom_command(
  OUTPUT ${CMAKE_BINARY_DIR}/game_code.c
  COMMAND recomp ${CODE_IMAGE} ${CMAKE_BINARY_DIR}/game_code.c ${COVERAGE}
  DEPENDS recomp ${CODE_IMAGE} ${COVERAGE}
  COMMENT "Recompiling 68000 game code to C")
set_source_files_properties(${CMAKE_BINARY_DIR}/game_code.c PROPERTIES COMPILE_OPTIONS "-O1;-Wno-unused-label;-Wno-unused-variable;-Wno-parentheses-equality")

if(APP_BUNDLE)
  # Game files to bundle: the originals, or e.g. gamefiles/data_mod from the mod kit
  set(GAME_DATA_DIR ${CMAKE_SOURCE_DIR}/gamefiles/data CACHE PATH "Game files to put in the app")
  set(APP_BUNDLE_ID "com.example.christmaslemmings2026" CACHE STRING "CFBundleIdentifier")
  if(NOT EXISTS ${GAME_DATA_DIR}/loader.bin)
    message(FATAL_ERROR "${GAME_DATA_DIR} has no game files: run tools/unpack_disk.py first")
  endif()
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  set(ICON ${CMAKE_BINARY_DIR}/AppIcon.icns)
  add_custom_command(
    OUTPUT ${ICON}
    COMMAND Python3::Interpreter -I ${CMAKE_SOURCE_DIR}/tools/app/make_icon.py ${GAME_DATA_DIR} ${ICON}
    DEPENDS ${CMAKE_SOURCE_DIR}/tools/app/make_icon.py ${GAME_DATA_DIR}/Icons
    COMMENT "Making the app icon")
  set_source_files_properties(${ICON} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)

  add_executable(newyear_lemmings MACOSX_BUNDLE src/native/runtime.c ${CMAKE_BINARY_DIR}/game_code.c ${ICON})
  target_include_directories(newyear_lemmings PRIVATE src/native)
  target_compile_definitions(newyear_lemmings PRIVATE "APP_NAME=\"${APP_NAME}\"")
  target_link_libraries(newyear_lemmings PRIVATE frontend)
  set_target_properties(newyear_lemmings PROPERTIES
    OUTPUT_NAME "${APP_NAME}"
    MACOSX_BUNDLE_BUNDLE_NAME "${APP_NAME}"
    MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/tools/app/Info.plist.in
    MACOSX_BUNDLE_GUI_IDENTIFIER ${APP_BUNDLE_ID}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION})
  add_custom_command(TARGET newyear_lemmings POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E rm -rf $<TARGET_BUNDLE_CONTENT_DIR:newyear_lemmings>/Resources/data
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${GAME_DATA_DIR} $<TARGET_BUNDLE_CONTENT_DIR:newyear_lemmings>/Resources/data
    COMMENT "Copying game files into the app")
else()
  # Native build: recompiled game code + chip layer, no CPU emulator
  add_executable(newyear_lemmings src/native/runtime.c ${CMAKE_BINARY_DIR}/game_code.c)
  target_include_directories(newyear_lemmings PRIVATE src/native)
  target_compile_definitions(newyear_lemmings PRIVATE "APP_NAME=\"${APP_NAME}\"")
  target_link_libraries(newyear_lemmings PRIVATE frontend)

  # Internal emulator harness (development only, never shipped)
  add_executable(lemmings_harness src/harness/main.c ${MUSASHI_SRC})
  target_include_directories(lemmings_harness PRIVATE src/harness ${MUSASHI})
  target_compile_definitions(lemmings_harness PRIVATE MUSASHI_CNF="m68kconf_hl.h")
  target_link_libraries(lemmings_harness PRIVATE frontend)

  # Verification build (development only): every recompiled block is re-run on Musashi
  # from the same state and compared (registers, flags, memory accesses).
  add_executable(newyear_lemmings_verify src/native/runtime.c src/native/verify.c ${CMAKE_BINARY_DIR}/game_code.c ${MUSASHI_SRC})
  target_include_directories(newyear_lemmings_verify PRIVATE src/native ${MUSASHI})
  target_compile_definitions(newyear_lemmings_verify PRIVATE RT_VERIFY MUSASHI_CNF="m68kconf_verify.h")
  target_link_libraries(newyear_lemmings_verify PRIVATE frontend)
endif()

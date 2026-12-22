cmake_minimum_required(VERSION 3.20)

# APP_BUNDLE=ON builds the shippable app (named by APP_NAME, default "Christmas Lemmings 2026"): universal (arm64 + x86_64), SDL3
# built from source and linked statically, game files in Contents/Resources/data. Use a separate
# build folder (tools/app/build_app.sh). OFF (default) is a local build with Homebrew SDL3.
# Windows (cross-compiled with MinGW-w64, tools/windows/build_windows.sh): one .exe with SDL3
# linked in, game files in a data folder next to it; RECOMP_HOST names a recompiler built for the
# build machine, since the one built for Windows cannot run here.
option(APP_BUNDLE "Build the universal macOS app bundle" OFF)
if(APP_BUNDLE)
  set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
  set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
endif()

project(NewYearLemmings VERSION 1.0.0 LANGUAGES C)
if(WIN32)
  enable_language(RC)
endif()
set(APP_NAME "Christmas Lemmings 2026" CACHE STRING "Application name (app bundle, window title, dialogs)")

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

set(MUSASHI ${CMAKE_SOURCE_DIR}/third_party/musashi)
set(MUSASHI_SRC ${MUSASHI}/m68kcpu.c ${MUSASHI}/m68kops.c ${MUSASHI}/m68kdasm.c ${MUSASHI}/softfloat/softfloat.c)

# Static recompiler (host tool; uses Musashi's disassembler and cycle table only)
set(RECOMP_HOST "" CACHE FILEPATH "Recompiler built for the build machine (when cross-compiling)")
if(RECOMP_HOST)
  set(RECOMP_CMD ${RECOMP_HOST})
else()
  add_executable(recomp tools/recomp/recomp.c ${MUSASHI_SRC})
  target_include_directories(recomp PRIVATE tools/recomp ${MUSASHI})
  target_compile_definitions(recomp PRIVATE MUSASHI_CNF="m68kconf_recomp.h")
  set(RECOMP_CMD recomp)
endif()

# RECOMP_ONLY=ON configures just the recompiler (the host tool for a cross build: no SDL3 needed)
option(RECOMP_ONLY "Configure only the recompiler" OFF)
if(RECOMP_ONLY)
  return()
endif()

if(APP_BUNDLE OR WIN32)
  include(FetchContent)
  set(SDL_SHARED OFF CACHE BOOL "" FORCE)
  set(SDL_STATIC ON CACHE BOOL "" FORCE)
  set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
  set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
  if(WIN32)
    set(SDL_HIDAPI_LIBUSB OFF CACHE BOOL "" FORCE)   # cross build: don't pick up the build machine's libusb
  endif()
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

# Native Amiga chip layer
add_library(amiga STATIC
  src/amiga/mem.c src/amiga/custom.c src/amiga/cia.c src/amiga/paula.c src/amiga/gamedata.c)
target_include_directories(amiga PUBLIC src/amiga)
target_compile_options(amiga PRIVATE -Wall -Wextra -Wno-unused-parameter)

# Host front end (SDL3 window, audio, input)
add_library(frontend STATIC src/frontend/frontend.c)
target_include_directories(frontend PUBLIC src/frontend)
target_link_libraries(frontend PUBLIC amiga ${SDL_LIB})


# Generated C for the game code, from the recompiler inputs in gamefiles/analysis (the game's code
# image and the executed-address lists used as discovery seeds).
set(CODE_IMAGE ${CMAKE_SOURCE_DIR}/gamefiles/analysis/code_image.bin)
file(GLOB COVERAGE ${CMAKE_SOURCE_DIR}/gamefiles/analysis/cov/*.txt)
add_custom_command(
  OUTPUT ${CMAKE_BINARY_DIR}/game_code.c
  COMMAND ${RECOMP_CMD} ${CODE_IMAGE} ${CMAKE_BINARY_DIR}/game_code.c ${COVERAGE}
  DEPENDS ${RECOMP_CMD} ${CODE_IMAGE} ${COVERAGE}
  COMMENT "Recompiling 68000 game code to C")
set_source_files_properties(${CMAKE_BINARY_DIR}/game_code.c PROPERTIES COMPILE_OPTIONS "-O1;-Wno-unused-label;-Wno-unused-variable;-Wno-parentheses-equality")

if(APP_BUNDLE)
  # Game files to bundle
  set(GAME_DATA_DIR ${CMAKE_SOURCE_DIR}/gamefiles/data_mod CACHE PATH "Game files to put in the app")
  set(APP_BUNDLE_ID "com.example.christmaslemmings2026" CACHE STRING "CFBundleIdentifier")
  if(NOT EXISTS ${GAME_DATA_DIR}/loader.bin)
    message(FATAL_ERROR "${GAME_DATA_DIR} has no game files")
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
elseif(WIN32)
  # Windows: one .exe (no console window), icon and version info, game files in data/ beside it
  set(GAME_DATA_DIR ${CMAKE_SOURCE_DIR}/gamefiles/data_mod CACHE PATH "Game files to ship")
  if(NOT EXISTS ${GAME_DATA_DIR}/loader.bin)
    message(FATAL_ERROR "${GAME_DATA_DIR} has no game files")
  endif()
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  set(ICON ${CMAKE_BINARY_DIR}/app.ico)
  add_custom_command(
    OUTPUT ${ICON}
    COMMAND Python3::Interpreter -I ${CMAKE_SOURCE_DIR}/tools/app/make_icon.py ${GAME_DATA_DIR} ${ICON}
    DEPENDS ${CMAKE_SOURCE_DIR}/tools/app/make_icon.py ${GAME_DATA_DIR}/Icons
    COMMENT "Making the app icon")
  configure_file(${CMAKE_SOURCE_DIR}/tools/windows/app.rc.in ${CMAKE_BINARY_DIR}/app.rc @ONLY)
  set_source_files_properties(${CMAKE_BINARY_DIR}/app.rc PROPERTIES OBJECT_DEPENDS ${ICON})

  add_executable(newyear_lemmings WIN32 src/native/runtime.c ${CMAKE_BINARY_DIR}/game_code.c ${CMAKE_BINARY_DIR}/app.rc)
  target_include_directories(newyear_lemmings PRIVATE src/native)
  target_compile_definitions(newyear_lemmings PRIVATE "APP_NAME=\"${APP_NAME}\"")
  target_link_libraries(newyear_lemmings PRIVATE frontend)
  target_link_options(newyear_lemmings PRIVATE -static)
  set_target_properties(newyear_lemmings PROPERTIES OUTPUT_NAME "${APP_NAME}")
  add_custom_command(TARGET newyear_lemmings POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E rm -rf $<TARGET_FILE_DIR:newyear_lemmings>/data
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${GAME_DATA_DIR} $<TARGET_FILE_DIR:newyear_lemmings>/data
    COMMENT "Copying game files next to the .exe")
else()
  # Native build: recompiled game code + chip layer, no CPU emulator
  add_executable(newyear_lemmings src/native/runtime.c ${CMAKE_BINARY_DIR}/game_code.c)
  target_include_directories(newyear_lemmings PRIVATE src/native)
  target_compile_definitions(newyear_lemmings PRIVATE "APP_NAME=\"${APP_NAME}\"")
  target_link_libraries(newyear_lemmings PRIVATE frontend)
endif()

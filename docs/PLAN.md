# Plan — native macOS port of New Year Lemmings 1992 (Amiga)

Goal: the original game, statically recompiled from 68000 code to C, running natively on
macOS (arm64 + x86_64), shipped as a signed, notarised `.dmg` with the game files bundled (unpacked once from the disk image; no `.adf` at runtime).

## Steps

1. **Chip layer + internal emulator harness**
   Native C reimplementation of the Amiga parts the game uses (chip RAM, CIA timers/keyboard,
   interrupts, Copper, Blitter, bitplanes + sprites, Paula audio, floppy controller with MFM
   generated from the ADF). Musashi 68000 core plugged in **as an internal dev tool only**.
   No Kickstart: the harness does the boot block's job (load 0x1000 bytes from disk offset
   0xBB200 to 0x70000, set D0/D1/D2, jump).
   *Check:* boots to the menu and plays; screenshots match the FS-UAE reference.
2. **Code capture**
   Run the game in the harness, record every executed instruction address and dump memory
   once the game code is loaded/unpacked. Combine with REA (Ghidra) analysis to get full
   function boundaries and jump tables. Report any code generated at run time.
3. **Static recompiler (68000 → C)**
   Generator turns the captured code into C functions over the same CPU-state struct and
   memory interface. Lockstep comparison against the harness (registers + memory per
   block) until identical over recorded play sessions.
4. **Native app + release**
   SDL3 front end (Retina scaling, full screen, mouse capture, audio, pause), game files
   (`tools/unpack_disk.py`) bundled in Resources/data and checked at start-up, universal binary, Developer ID signing,
   notarisation, `.dmg`. Tested by you on your Mac before any commit.

## Dropped
- Holiday Lemmings 1993 (out of scope).
- Launcher / import / download flow (game files are bundled).
- Floppy controller emulation and the `.adf` at runtime (2026-12-12): the game's disk routine
  ($6638, and the boot loader's copy at $7945C) is replaced by native code serving the files.
- Offline file-table/decompression tools and PNG previews (the harness runs the real loader).
- Removing crack marks ("FLT RULEZ!" sign and loading picture stay).

## App bundle (step 4, in progress)

`tools/app/build_app.sh` builds `Christmas Lemmings 2026.app` (name set by APP_NAME; universal arm64 + x86_64, macOS 11+,
SDL3 3.4.22 built from source and linked statically, icon made at build time from the game's
menu art, game files in Contents/Resources/data), signs it and makes `dist/ChristmasLemmings2026-<v>.dmg`.
Build folder: ~/Library/Caches/NewYearLemmings/build-app (outside iCloud: an SDL source tree and
a .dmg written into the iCloud-synced project folder were damaged). Signing is ad hoc until a
Developer ID Application certificate exists; then SIGN_IDENTITY + NOTARY_PROFILE notarise and
staple. Bundled files: GAME_DATA_DIR (default gamefiles/data; gamefiles/data_mod for a modded build).
Front end: window sized to the screen, Cmd+F / Cmd+Return / F11 full screen, Cmd shortcuts go to
macOS, F12 frees the mouse and a click takes it back, error dialog when game files are missing.
Mod kit (`tools/modkit`, data in gamefiles/mod -> gamefiles/data_mod): level settings, menu and
loading pictures, and the menu banner (`banner.txt`, the whole message list).

## Trimmed to the modded build (2026-12-13)

At the user's request the repository now holds only what the modded build needs to build and run:
the chip layer, front end, runtime, recompiler (with the parts of Musashi it uses for decoding and
cycle counts), the recompiler inputs (gamefiles/analysis/code_image.bin, cov/), the modded game
files (gamefiles/data_mod) and the app build (tools/app). Removed, and still in commit ce00afa: the
Musashi harness and the verification build, the front end's test options (headless, screenshots,
WAV, dumps, pokes, level skip, scripted clicks), capture.sh, covdis, the disk/unpack tools, the mod
kit, the original game files (gamefiles/data) and the mod sources (gamefiles/mod). The sections
above describe the project as it was built and checked with those tools.

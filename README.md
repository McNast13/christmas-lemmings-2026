# Christmas Lemmings 2026

A native port of the Amiga game **New Year Lemmings 1992** (DMA Design / Psygnosis) for macOS and
Windows, with new Christmas menu and loading art.

There is no emulator in the shipped game. The original 68000 machine code is translated to C ahead
of time by a static recompiler (`tools/recomp`), and the Amiga hardware the game uses (blitter,
copper, display, sprites, Paula audio, CIA timers and keyboard) is reimplemented in C
(`src/amiga`). Disk access is replaced by loading plain files, so no disk image is needed.

## Download and run

**macOS** (11 Big Sur or later, Apple Silicon and Intel): open the `.dmg` and drag the game into
Applications. The app is not signed by Apple, so macOS blocks the first launch: open it once, then
go to System Settings > Privacy & Security and click **Open Anyway**. The `.dmg` contains a note
with the full steps.

**Windows** (64-bit): use the installer, or extract the whole portable zip and run the `.exe`.
The game is not code-signed, so SmartScreen may say "Windows protected your PC": click
**More info**, then **Run anyway**. Windows 11's Smart App Control can block unsigned apps
outright, with no override.

## Controls

Mouse as on the Amiga. F11 (or Cmd+F, Cmd+Return, Alt+Return) toggles full screen; F12 releases
the mouse. Keyboard keys are passed to the game as Amiga keys.

## Building

Needs CMake 3.20+, a C compiler and Python 3.

- **macOS, local build** (Homebrew `sdl3`): `cmake -B build && cmake --build build`, then run
  `build/newyear_lemmings` from the repository folder (it reads `gamefiles/data_mod`; `--data <dir>`
  picks another folder).
- **macOS app and .dmg**: `tools/app/build_app.sh` (universal; SDL3 is downloaded and built in).
  Ad-hoc signed by default; set `SIGN_IDENTITY` and `NOTARY_PROFILE` for a notarised build.
- **Windows, cross-compiled on a Mac**: `tools/windows/build_windows.sh` (needs
  `brew install mingw-w64 nsis`). Makes an installer and a portable zip.

The recompiler's inputs are in `gamefiles/analysis`: the game's code image and lists of executed
addresses recorded from the original running in an emulator, used as starting points for finding
code.

## Game files and copyright

Lemmings and New Year Lemmings are © DMA Design / Psygnosis (now Sony Interactive
Entertainment). This repository includes the game's data files (`gamefiles/data_mod`, with the
new art) and its code image, taken from the 1992 Amiga release. They are not covered by any
licence here and remain the property of their owners. This is a non-commercial fan project; if
you are a rights holder and want them removed, please open an issue.

Musashi (`third_party/musashi`, by Karl Stenerud) is used only for its 68000 disassembler and
cycle tables in the recompiler; see its readme for its licence.

## How this was made, and its limits

The recompiler, the Amiga hardware layer, the front end and the build scripts were written by
an AI (Anthropic's Claude, via Claude Code), directed and play-tested by a human. Keep that in
mind when reading or reusing the code:

- The hardware layer implements only what this one game uses. It is not a general Amiga
  emulator and won't run other games.
- The recompiler finds code from recorded play plus static discovery (including jump tables).
  Code paths never reached while recording could be missing; the game would stop with an error
  if one were hit.
- Testing has been by playing the game, not with an automated test suite. The Mac build has been
  played on the developer's Mac; the Windows build has not yet been tested on a real PC.

#!/bin/sh
# Build the Windows version on a Mac: cross-compile a 64-bit .exe with MinGW-w64 and wrap it in an
# installer with NSIS, plus a portable .zip.
#
#   tools/windows/build_windows.sh        (needs: brew install mingw-w64 nsis)
#
# Environment (all optional):
#   APP_NAME        application name (default "Christmas Lemmings 2026")
#   GAME_DATA_DIR   game files to ship (default gamefiles/data_mod)
#   WIN_BUILD_DIR   build folder (default ~/Library/Caches/NewYearLemmings/build-win, outside iCloud)
# Output: dist/<name without spaces>-<version>-Setup.exe and dist/<name>-<version>-Windows.zip
set -e
cd "$(dirname "$0")/../.."
ROOT=$(pwd)
B=${WIN_BUILD_DIR:-$HOME/Library/Caches/NewYearLemmings/build-win}
DATA=${GAME_DATA_DIR:-$ROOT/gamefiles/data_mod}
NAME=${APP_NAME:-Christmas Lemmings 2026}
FILE=$(printf %s "$NAME" | tr -d ' ')
command -v x86_64-w64-mingw32-gcc >/dev/null || { echo "needs MinGW-w64: brew install mingw-w64"; exit 1; }
command -v makensis >/dev/null || { echo "needs NSIS: brew install nsis"; exit 1; }

# 1. the recompiler runs here during the build, so build it for this Mac
cmake -S . -B "$B/host" -DCMAKE_BUILD_TYPE=Release -DRECOMP_ONLY=ON >/dev/null
cmake --build "$B/host" -j"$(sysctl -n hw.ncpu)" --target recomp

# 2. the game for Windows
cmake -S . -B "$B/win" -DCMAKE_TOOLCHAIN_FILE="$ROOT/tools/windows/mingw-w64.cmake" \
      -DCMAKE_BUILD_TYPE=Release -DRECOMP_HOST="$B/host/recomp" -DGAME_DATA_DIR="$DATA" \
      -DAPP_NAME="$NAME" >/dev/null
cmake --build "$B/win" -j"$(sysctl -n hw.ncpu)" --target newyear_lemmings
EXE="$B/win/$NAME.exe"
VERSION=$(sed -n 's/^project([^ ]* VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
echo "built: $(file -b "$EXE")"
x86_64-w64-mingw32-objdump -p "$EXE" | sed -n 's/^\tDLL Name: /  needs DLL: /p'

# 3. stage, installer, portable zip
STAGE="$B/stage"
rm -rf "$STAGE" && mkdir -p "$STAGE"
cp "$EXE" "$STAGE/"
cp -R "$B/win/data" "$STAGE/data"
cp "$B/win/app.ico" "$B/app.ico"
mkdir -p dist
makensis -V2 -DAPP_NAME="$NAME" -DAPP_VERSION="$VERSION" -DSTAGE="$STAGE" -DICON="$B/app.ico" \
         -DOUTFILE="$ROOT/dist/$FILE-$VERSION-Setup.exe" tools/windows/installer.nsi
# the .exe is not code-signed: tell zip users how to get past SmartScreen (CRLF for Notepad).
# The installer can't carry this (SmartScreen stops it before it runs): put it on the download page.
cat <<EOF | perl -pe 's/\n/\r\n/' > "$STAGE/If Windows blocks the game.txt"
$NAME is not signed with a code-signing certificate, so Windows may warn
about it the first time it is run.

1. Extract the whole zip first (right-click it, Extract All...). Running the game
   from inside the zip does not work: it needs the data folder next to it.
2. Open "$NAME.exe". If a blue "Windows protected your PC" box appears,
   click "More info", then "Run anyway". Windows remembers this, so it only
   happens once.

If Windows 11 says "Smart App Control blocked an app that may be unsafe", there is
no Run anyway button: Smart App Control only allows signed apps, and turning it
off (Windows Security > App & browser control) cannot be undone without
resetting Windows. Don't turn it off just for this game.
EOF
rm -f "dist/$FILE-$VERSION-Windows.zip"
(cd "$B" && rm -rf "$NAME" && cp -R stage "$NAME" && zip -qr "$ROOT/dist/$FILE-$VERSION-Windows.zip" "$NAME" && rm -rf "$NAME")
ls -l "dist/$FILE-$VERSION-Setup.exe" "dist/$FILE-$VERSION-Windows.zip"

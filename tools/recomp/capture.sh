#!/bin/sh
# Regenerate the recompiler inputs from the game disk using the internal harness:
#   gamefiles/analysis/code_image.bin  (loader area from boot, game area from gameplay)
#   gamefiles/analysis/cov/*.txt       (executed instruction addresses, seeds for discovery)
# Usage: tools/recomp/capture.sh   (after building lemmings_harness)
set -e
cd "$(dirname "$0")/../.."
H=./build/lemmings_harness
A=gamefiles/analysis
mkdir -p $A/cov
$H --headless --frames 4400 --click 1300:40:160 --click 2100:150:120 --click 3600:150:120 \
   --coverage $A/cov/l1.txt --dump 2:$A/mem_boot.bin --dump 2600:$A/mem_game.bin 2>/dev/null &
for L in 2 3 4; do
  $H --headless --frames 4000 --level $L --click 1300:40:160 --click 2100:150:120 --coverage $A/cov/l$L.txt 2>/dev/null &
done
$H --headless --frames 1700 --click 1300:105:160 --coverage $A/cov/quit.txt 2>/dev/null &
$H --headless --frames 1800 --click 1300:230:160 --coverage $A/cov/level_sign.txt 2>/dev/null &
$H --headless --frames 1800 --click 1300:290:160 --coverage $A/cov/music_sign.txt 2>/dev/null &
wait
python3 -I - "$A" <<'PY'
import sys
A = sys.argv[1]
boot = open(A + '/mem_boot.bin', 'rb').read()
game = open(A + '/mem_game.bin', 'rb').read()
img = bytearray(game)
img[0x60000:0x80000] = boot[0x60000:0x80000]   # boot loader + its relocated copy live here
open(A + '/code_image.bin', 'wb').write(img)
PY
echo "capture done: $(cat $A/cov/*.txt | sort -u | wc -l) unique executed addresses"

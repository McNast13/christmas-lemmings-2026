# New Year Lemmings 1992 (FLT crack) — analysis notes

Disk: `newyear1992.adf`, sha1 `281d3980ded41ec39af00c09ddf56a600f16bd3a` (TOSEC `[cr FLT]`).
Bootable "DOS" bootblock but **no AmigaDOS filesystem** — custom layout.

## Boot block (offset 0x0c)

1. trackdisk `DoIO` CMD_READ: 0x1000 bytes from disk offset **0xBB200** to **0x70000**.
2. Probes memory with `AllocMem` (0xCF850 bytes any/fast, then 0x9EB10 chip, then 0x61A80 any)
   and jumps to 0x70000 with D1 = size, D2 = a flag word (0xF0 / 0xF00 / 0x0F / 0) describing
   which allocation succeeded.

## Second stage (0x70000, 4 KB, `analysis/ny1992_loader_70000.bin`)

Contains names `dmalogo`, `loadpic`, `rampic` (a file table) and is a **hardware trackloader**:
it drives the floppy directly through CIA-B PRB ($BFD100: motor/select/step/direction),
reads CIA-A PRA ($BFE001: track 0 / disk ready) and decodes MFM (`$55555555` masks).
It also takes over interrupts (INTREQ $DFF09C, CIA ICRs).

## Consequence for the runtime

Unlike Holiday 1993, files cannot be served through dos.library HLE. Two options:

- **A. Floppy-controller emulation (preferred):** generate standard AmigaDOS MFM tracks from the
  ADF on the fly, emulate DSKPTH/DSKLEN/DSKSYNC/ADKCON disk DMA, the DSKBLK interrupt and
  the CIA drive signals. Well-documented, generic, no game patching.
- **B. HLE patch:** replace the loader's read-file routine with a native call. Smaller,
  but per-disk patching; kept as a fallback if A has timing problems.

Next: find where the trackloader is reused by the game proper (level loading) and how the
crack intro hands over, and decode the file table so assets can be extracted for the PNG check.

## Reference boot in FS-UAE (A1200, Kickstart 3.1), 2026-12-12

- ~0–7 s: blank screen while the boot block and loader run.
- ~14 s: loading picture "NEW YEAR Lemmings 1992" (mountains, rough hand-drawn lettering).
  Unknown whether this is the original Psygnosis `loadpic` or a cracker's replacement.
- ~21 s: main menu. Signs: 1 PLAYER, QUIT, LEVEL, music note, **"FLT RULEZ!"**; scroller
  "This version written by Dave Jones … New Year Le…".
- **No separate crack intro.** The visible crack marks are the "FLT RULEZ!" menu sign (and
  possibly the loading picture). The `FLT` bytes at disk offset 0x847b6 are a lead for where the sign lives.

## Harness status (2026-12-12)

Internal harness (`build/lemmings_harness`, Musashi + native chip layer, no Kickstart) boots the
disk through the real loader and floppy emulation: loading picture → menu → "1 PLAYER" →
Level 1 briefing → gameplay → level complete with access code. Runs ~8x real time headless.

Known issues: thin red line at the left/right ends of the menu scroller (likely copper
colour-change timing); audio not yet verified by ear.

## Game facts found with the harness

- Game code: $000400–$006AEA and $01561A–$015ED4, unchanged from load to gameplay; no
  self-modifying code seen; the boot loader is never called after start-up (the game has its own disk routine).
- QUIT (menu) runs $0030B4: disables interrupts/DMA and `jmp $FC0002` (Kickstart reboot).
  Native behaviour: quit the app.
- $00822B = current level, 0-based (harness `--level N` pokes it on the menu).
- Levels 3 and 4 load and play (checked via the level variable).

## Disk files and modding (tools/modkit/modkit.py; now works on gamefiles/data)

- File table at 0x400: 12-byte name + 4-byte length, files back to back in table order. The first
  entry (`GASTONSPLATT`, 0x32C00) covers boot block, table, levels and blank space. Loader and game
  both look files up by name; tested: files can move (shifted by 0x100, or moved down to 0x4000).
- Levels: uncompressed, 2048 bytes each from 0xC00 (5 entries; 4 played). Standard Lemmings LVL
  header: release rate, lemmings, to save, minutes, then 8 skill counts (climber, floater, bomber,
  blocker, builder, basher, miner, digger); title in the last 32 bytes. Edits show up in game.
- IFF ILBM pictures: Icons (menu, 640x192x16), loadpic (no FORM header), Psygnosis, dmalogo, rampic.
  The game's decoder ($3760) scans for BODY, decodes exactly BODY-length bytes with fixed dimensions,
  and ignores CMAP (palette changes have no effect, tested) and the other chunks (stripping them,
  tested: identical screenshots). Icons has animation frames after the FORM, used from a hard-coded
  address ($45E0C = load address $39CB0 + $C15C): picture files must keep their size and layout.
- Ground1-4, Objects1-4 (level terrain/objects), panel1/2, tunes and Code are packed in a custom
  format (high entropy, no known header); not editable yet.

## No disk image at runtime (2026-12-12)

The disk is unpacked once (`tools/unpack_disk.py` -> `gamefiles/data/`: 41 files, level1-5.lvl,
loader.bin). The game's disk routine at $6638 and the boot loader's copy at $7945C (same API:
command in D1, status in D0, work area at A5) are replaced by `src/amiga/gamedata.c`, called from
the recompiled code (recomp hook) and from the harness (instruction hook). Commands used: 5 set
up + read table, 0 load file by name (D1 = size), 1 load level D0 (D1 = disk offset), 2 read
table. The rebuilt table is byte-identical to disk 0x400-0x13FF (checked by the unpack tool).
Floppy emulation removed. Checks: return values match a trace of the real routine; game code,
table, Icons and panel1 in memory identical at the menu; levels 1-4 and QUIT play; verify build
0 mismatches over boot, menu, Level 1, Level 2 briefing (22.8M blocks). Loading is now instant.

## Jump tables missed by coverage (2026-12-13)

Found by play: setting off a bomber stopped the native build with "no recompiled code at 0040bc".
The capture sessions never exploded a bomber, and static flow cannot follow computed jumps, so
three BRA.W tables had entries that were never compiled: $4080 (bomber particle plotter,
`jmp (A4,D3.w)`, 16/16 missing), $1561A (music/sound player entry points, 8/18 missing) and
$15CEA (music command handlers after `jmp (2,PC,D1.w)`, 24/28 missing). The recompiler now treats
a run of BRA.W at 4-byte stride as a table when discovered code takes its address with
LEA (d16,PC) / LEA abs.l or jumps there with JMP/JSR (d8,PC,Xn), adds every entry and target, and
repeats discovery: 20 tables, 307 more instructions (all inside those three tables), 0
undecodable. All 11 JMP/JSR through a register in the code go into one of these three tables
(base loaded just before the jump); the new code adds none. Immediates that look like code addresses
were checked and are data pointers. Check: a scripted Level 1 session with bombers (test copy of the
game files with 10 bombers) executes 4342 addresses, 114 of them missing from the old build and
0 from the new; verify build 0 mismatches (19.8M blocks). Front-end test option `--clickrel
F:DX:DY` moves the pointer relative to where it is, without the top-left parking that scrolls
the level view.

## Menu banner (2026-12-13)

The scrolling banner on the menu is a list inside the packed Code file, unpacked to $7D87-$801A
(15 messages of 44 bytes: x byte, y byte, 40 characters, 00, FF) with end marker $FE at $801B.
The game keeps current/next message pointers at $82D2/$82D6 (A5 = $81E6, +$EC/+$F0; set at $32D0,
advanced at $487E, back to $7D87 on $FE), renders with $1516 (pairs of x,y + text up to 00, FF ends
the message) and repaints the banner background ($32EC) before each message, so trailing spaces
are not needed. `banner.txt` in the data folder (mod kit) gives the whole list; gamedata.c writes
it compactly over the game's list with its own $FE. Check: all 15 messages shown centred in order
and wrapping to the first; verify build 0 mismatches (32.3M blocks).

Correction (found by the user): the list was first written from the per-frame hook as soon as it
appeared in memory. The game unpacks Code over several frames and its unpacker copies from bytes
it has already written, so banner text leaked into later-unpacked text: the level-results screen
showed "not1even one poor Lemming saved. Tr" and "Press left button to tr", with "Press right
button for menu" missing. A/B runs (each mod change alone on the original files) showed only the
banner caused it; the reference harness showed the same, so it was not the recompiler. Now the
list is written from the recompiled code at $32D0 (menu set-up, just before the first message is
drawn), after unpacking. Checks: level 2 + Escape results screen identical to the original files
with the banner change; menu memory differs from the original only in the list, the banner
pointers and the drawn banner; verify 0 mismatches (17.6M blocks).

## Trimmed to the modded build (2026-12-13)

At the user's request the repository now holds only what the modded build needs to build and run:
the chip layer, front end, runtime, recompiler (with the parts of Musashi it uses for decoding and
cycle counts), the recompiler inputs (gamefiles/analysis/code_image.bin, cov/), the modded game
files (gamefiles/data_mod) and the app build (tools/app). Removed, and still in commit ce00afa: the
Musashi harness and the verification build, the front end's test options (headless, screenshots,
WAV, dumps, pokes, level skip, scripted clicks), capture.sh, covdis, the disk/unpack tools, the mod
kit, the original game files (gamefiles/data) and the mod sources (gamefiles/mod). The sections
above describe the project as it was built and checked with those tools.

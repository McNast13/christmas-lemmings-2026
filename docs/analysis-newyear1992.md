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

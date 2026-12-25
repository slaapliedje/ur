# src/msx — MSX1 platform bits (Z80 / z88dk)

> **Status: playable locally in MAME; online built but untested** (no FujiNet MSX
> to test with). `make msx` → `build/msx/ur.rom`, a 32 KB cartridge for any MSX1
> or later with 16 KB of RAM. `make msx ONLINE=1` → `build/msx/ur-fujinet.rom`.

The MSX shares the Adam/ColecoVision layer: **`src/adam/main.c` built with
`-DUR_MSX`**. Same Z80, and the MSX1 video chip (TMS9918A) is the same family as
the ColecoVision's, so the carved Graphics II board, the PixelLab title splash
(`src/adam/title_pic.h`) and the online code all carry over. This directory only
holds what differs:

- **`sound.c` — AY-3-8910 PSG** (ports `0xA0` address / `0xA1` data), with the
  same API as the Adam's `src/adam/sound.h`. The AY's clock / 16n gives the same
  pitch as the SN76489's clock / 32n, so the period tables carry over unchanged;
  volume runs the other way (15 = loudest). Register 7 also sets the AY I/O port
  directions: on the MSX bits 7..6 must stay `1,0` (port A in, port B out).

## Build settings that make the shared layer work (`makefiles/msx.mk`)

- **`-subtype=rom`**: a 32 KB cartridge at `$4000-$BFFF`; RAM (BSS, stack) is in
  page 3 (`$C000+`).
- **`-pragma-define:CLIB_DEFAULT_SCREEN_MODE=2`**: start in Graphics II. The MSX
  crt0 otherwise leaves the BIOS text screen alone.
- **`-pragma-redirect:fputc_cons=fputc_cons_generic`**: print through z88dk's
  generic TMS9918 console (as on the ColecoVision). The default MSX console
  prints through the BIOS (`CHPUT`), which does not draw in Graphics II, and
  the title picture then came out as three flat colour bands.

## Input (in `src/adam/main.c`, `UR_MSX` branches)

- **Keyboard** through the BIOS key buffer: `kbd_poll()` = z88dk `getk()`
  (non-blocking `CHSNS`/`CHGET`). Digits pick menu items and moves, SPACE or
  RETURN confirms, the cursor keys (codes 28-31) step the move chooser. The
  buffer means one press = one key, so the Adam's `settle()` debounce is skipped
  (`KBD_SETTLE()`).
- **Joystick port 1**: `PAD_READ()` = `joystick(2)`; FIRE (either trigger) rolls
  and confirms, the stick steps the chooser. (`joystick(1)` would be the cursor
  keys + SPACE read from the key matrix, which double-counts with the buffer.)
- **Text entry** (Set name / Set server): the Adam's `edit_field()` with a
  blocking `getk()` loop for `get_raw_key()`. RETURN ends, BS/DEL erases.

## Online (`ONLINE=1`, `-DUR_MSX_NET`)

- fujinet-lib **5.1.1** `msx` target (first release with it; the Adam stays on
  `FNLIB_VERSION`). It reaches the FujiNet MSX through **MSX-UNAPI**: EXTBIO
  discovery finds the implementation's slot, then each call is an inter-slot
  `CALSLT`. The implementation may page itself over pages 1 and 2, so the
  library bounces any buffer that lives in our ROM (page 1/2) through page 3.
- **Presence:** `fuji_unapi_slot()` returns `0xFF` when no FujiNet is
  installed; `NET_CHECK()` and `online_game()` test it so a plain MSX says "No
  FujiNet found." at once.
- Same menu as the Adam: 1/2 local, 3) Online, 4) Set name, 5) Set server; same
  `N:TCP` protocol, profile AppKey and lobby handoff.
- ~2.8 KB of the 32 KB ROM is left in the online build (~9.6 KB in the local one).
- **Not tested online.** The FujiNet MSX ("Fujiversal") board is a prototype as of
  Dec 2026 and no emulator here runs it.

## Run / test (MAME)

- `mame hb75p -cart1 build/msx/ur.rom` (Sony HB-75P, MSX1, PAL). The romsets for
  `hb75p`, `hb10`, `canonv20`, `svi738`, `fs4500`, `nms8250` and `hbf1xd` are
  installed here. Other MSX1/2 machines work too.
- Automation: post typed keys with `manager.machine.natkeyboard:post(...)` in a
  MAME Lua script; joystick fields are `P1 Button 1`, `P1 Up`… in
  `:gen1:joystick:JOY`, cursor keys are `Cursor Up`… in `:KEY8`.
- The splash ignores input for about a second, then any key or FIRE skips the
  hymn to the menu.

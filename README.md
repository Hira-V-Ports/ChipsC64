# Chips C64

`ChipsC64.app` ("Chips C64"): a PAL Commodore 64 in a window, for Hira-V. It is Andre Weissflog's
(floooh's) cycle-accurate chips emulators with a Hira-V frontend: the cycle-accurate alternative to
`FrodoC64.app`, meant for faster hardware such as the Blackhole.

This repository is one of the "Hira-V Ports": a program another project wrote, made to run on
Hira-V as an app bundle. Hira-V's `software/ports/README.md` describes them all.

## Upstream

| | |
|---|---|
| Project | floooh's chips: <https://github.com/floooh/chips> |
| Commit | `9e88298ce56319953ac7a43213a1120359f7a3a6` (2026-09-26) |
| Taken | `chips/{chips_common,m6502,m6526,m6569,m6581,kbd,mem,clk,m6522}.h`, `systems/{c64,c1530,c1541}.h`, `LICENSE` (all in `chips/`) |

## Licence

zlib: [LICENSE.txt](LICENSE.txt) has the full text (upstream's, also kept as
[chips/LICENSE](chips/LICENSE)) and notes on the parts. Hira-V's own files here (the table below) are under the Mozilla Public License 2.0 (MPL-2.0), as is the Hira-V SDK the port builds against; each of their source files carries MPL-2.0's notice, and the MPL-2.0 text is at the end of LICENSE.txt.

## What Hira-V changed and added

Seven changes inside `chips/` (the SID, VIC and CIAs made cheaper, a snapshot loader compiled out, a
keymap fix), each marked `Hira-V:` in the source and described in
[README.hira-v.md](README.hira-v.md), "Local changes to chips/". Hira-V added:

| File | What |
|---|---|
| `c64.cpp` | the frontend: the window, palette, keyboard and joysticks, sound, pacing, settings, loading |
| `hirav/core.c` | the one `CHIPS_IMPL` unit (compiled as C), with `c64h_run`, setup, `.prg` loading and the READY check |
| `hirav/core.h` | what the frontend sees, and the clock's numbers; shared with the host reference |
| `hirav/roms.h` | the names the three ROMs are looked for under |
| `host/c64host.c` | the same core built for a PC: the reference |
| `ChipsC64.app/`, `icon.txt` | the bundle's skeleton (`info.cfg`, strings) and its icon |

## Building

Not on its own: this repository is a submodule of Hira-V, at `software/ports/ChipsC64`, and is
built only as part of Hira-V. It needs Hira-V's headers (`software/include/`), its libraries
(`software/lib/NAME/`, included as `"NAME/NAME.hpp"`) and its `software/Makefile`.

- Fetch it with Hira-V: `git clone --recurse-submodules`, or `git submodule update --init
  software/ports` in a clone. A port that is not checked out is left out of the build
  (`PORTS_ABSENT`).
- Hira-V's `software/Makefile` builds it with the other apps (`make -C software apps`; also
  `all`, `disk`, `install-apps`, `install-disk`). There it is the program `c64`
  (`PORT_PROGS`: `c64:ChipsC64`) and the bundle `ChipsC64.app`; its rules are the section headed
  C64.
- Products: `software/build_out/<config>/ports/ChipsC64/` (the objects, `c64.elf`, `c64.bin`,
  the bundle `ChipsC64.app`), and the zar bundle the installs put on a card,
  `software/build_out/<config>/apps/packed/ChipsC64.app`.
- Its base settings are Hira-V's `software/disk/config/ChipsC64/app.base.cfg`; the test program
  generator is `emu/tests/c64_prg.py`.

## Machines

Built for every Hira-V machine (`DYN_APPS` in Hira-V's `software/Makefile`): the Tang (Andes A25, RV32), the Blackhole (X280), the Pioneer (SG2042), the VisionFive 2 (JH7110) and the SpacemiT K3. Hira-V's `software/ports/README.md` records it as tested working on the Tang and the Blackhole (2026-10-26). On the Tang it is real time in the emulator with a margin (a display
frame's emulation takes 8.2 to 9.9 ms of its 16.7); on the Blackhole it boots the free Open ROMs to
READY (2026-10-23). See [README.hira-v.md](README.hira-v.md), "Status".

## ROMs and data

A C64's BASIC (8 KiB), KERNAL (8 KiB) and character (4 KiB) ROMs. Commodore's are not free to
redistribute, and none are in this repository (`.gitignore` keeps out `roms/` and `*.prg`). They
are looked for in the settings' `roms` folders, `/net/data/roms/c64/` then `/local/disks/sys/data/roms/c64/`,
under the names in `hirav/roms.h` (`basic`, `kernal`, `chargen` with `.bin` or `.rom`, VICE's names,
or the MEGA65 project's free [Open ROMs](https://github.com/MEGA65/open-roms)). Programs (`.prg`)
in `/net/data/assets/c64/`, then `/local/disks/sys/data/assets/c64/`.

ROMs, disk images and game data are never committed to this repository.

## Status and limits

- Programs come in as `.prg` files only: upstream's 1541 is not finished, and the tape and drive
  are not switched on.
- Open ROMs boot and run simple BASIC, but their BASIC is incomplete; games want Commodore's ROMs.
- Its margin on the Tang board is not measured (the board has caches and memory latency the
  emulator does not model).
- Not yet: an `emu/tests/c64.sh` checking the app against the host reference.

## Using it

```
ChipsC64                    BASIC's READY prompt
ChipsC64 GAME.prg           the program loaded once BASIC is up, and RUN if it is BASIC
ChipsC64 --3x GAME.prg      the picture 1 to 4 times as big (--1x .. --4x); --no-border: the screen alone
```

### Settings

`/local/disks/sys/config/ChipsC64/app.cfg` over `app.base.cfg`: `roms` (folders the BASIC, KERNAL and
character ROMs are looked for in), `prg` (folders a bare program name is looked for in),
`keyboard` (`characters` or `positions`, below).

### The keyboard

Both C64s type through one keyboard (`software/apps/common/c64keyboard.hpp`), into the C64's key
matrix, two ways (the setting `keyboard`):

- **characters** (the default): what the PC's key types is what the C64 gets. Shift+' types `"`
  (the C64's Shift+2); Shift+2 types `@`. The C64's Shift is pressed for a character that needs
  it, and the PC's own Shift is not passed on. Letters are the other way round, as on every
  PC-hosted C64: unshifted they type the C64's capitals, shifted its graphics. `\` is the pound,
  `^` the up arrow, `` ` `` and `_` the left arrow. A key typing no character the C64 has goes by
  position.
- **positions**: the C64's key where the PC's is (Shift+2 types `"`, as printed on a C64), and
  Shift is the C64's.

Either way: Return, Space, Backspace (DEL; Shift: INST), Insert (INST), Delete (DEL), and the arrows
(the C64's cursor keys).

### The controls

The C64's own keys and both joysticks are game controls (Hira-V's docs/Gamepads.md, "The C64s"), each
bound to keys and/or a game controller's controls, in `/local/disks/sys/config/ChipsC64/controls.cfg` over
`controls.base.cfg`. **Ctrl+F2** opens the Controls dialog. A key bound to a function is the
function's, not typed; the PC's Shift held goes with a function's key (Shift+RUN/STOP is RUN).

| Function | Default key |
|---|---|
| RUN/STOP | Esc |
| RESTORE | Page Up |
| C= (Commodore) | Left Alt, Right Alt |
| CTRL | Tab, Left Ctrl |
| F1 – F8 | F1 – F8 |
| CLR/HOME | Home |
| Pound | End |
| Left arrow | `` ` `` |
| Up arrow | Page Down |
| Joystick 1 up, down, left, right, fire | none |
| Joystick 2 up, down, left, right, fire | keypad 8, 2, 4, 6, 0 |

A function can have up to four bindings: the `+` beside its key box in the dialog adds one.

### The app's own keys

| Key | |
|---|---|
| Ctrl+F2 | the Controls dialog |
| F12 | reset |
| Pause | pause |
| Ctrl+F11 / Ctrl+F12 | the picture a whole size smaller / bigger |

## More

- [README.hira-v.md](README.hira-v.md): how it was ported, how it runs, its speed and history
- [docs/ChipsC64_Porting.md](docs/ChipsC64_Porting.md): what the port taught

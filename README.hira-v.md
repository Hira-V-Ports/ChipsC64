# A Commodore 64 on Hira-V

`C64.app`: a PAL Commodore 64 in a window. floooh's chips emulators, with a
Hira-V frontend, ported the way `docs/QuickNES_Porting.md` describes.

```
C64                        BASIC's READY prompt
C64 GAME.prg               the program loaded once BASIC is up, and RUN if it is BASIC
launch C64 GAME.prg
```

**Status: it works, but too slowly.** It boots, loads and runs programs, and
draws and plays correctly. But it needs more instructions than an 800 MHz A25
has: about 880 RV32 instructions per C64 clock tick, about 14.5 million per
display frame against a budget of 13.3 million. In the emulator it runs at
about 76% of real time, and the audio has gaps. See [Speed](#speed).

## Where it came from

| | |
|---|---|
| Upstream | <https://github.com/floooh/chips> |
| Commit | `9e88298ce56319953ac7a43213a1120359f7a3a6` (2026-09-26) |
| Taken | `chips/{chips_common,m6502,m6526,m6569,m6581,kbd,mem,clk,m6522}.h`, `systems/{c64,c1530,c1541}.h`, `LICENSE` |
| License | zlib (`chips/LICENSE`) |

The C1530 (tape) and C1541 (drive) headers are taken only because `c64.h`
includes them; neither is switched on. Upstream's 1541 is not finished, so
programs come in as `.prg` files.

### Local changes to `chips/`

Each one is marked `Hira-V:` in the source.

1. **`systems/c64.h`, `c64_load_snapshot`, compiled out** (`HIRAV_NO_SNAPSHOT_LOAD`,
   set by `hirav/core.c`). It keeps a `static c64_t`, which is 800 KiB of
   `.bss`. A dynamic program's `.bss` is part of its image (`user/dyn.ld`), so
   `c64.bin` was 944 KB, almost all of it zeros. Without the function it is
   142 KB. The app doesn't use snapshots.

## The files

| File | What |
|---|---|
| `c64.cpp` | The app: window, palette, keyboard and joystick, sound, pacing, settings, loading. |
| `hirav/core.c` | The one `CHIPS_IMPL` unit, compiled as C (`c64.h` uses compound literals). Adds `c64h_run` (ticks, stopping at the VIC's vertical retrace), setup, `.prg` loading and the READY check. |
| `hirav/core.h` | What the frontend sees, and the clock's numbers. Shared with the host reference. |
| `hirav/roms.h` | The names the three ROMs are looked for under. |
| `hirav/compat.c` | `__udivdi3`, the core's only need beyond libu's `mem*`. |
| `host/c64host.c` | The same core on the host, run as the app runs it: the reference. |
| `roms/` | Your ROMs and programs for testing. Ignored by git; never commit them. |

Built by `payload/Makefile` (`C64`): the core into `ChipsC64/obj/libc64.a`,
the app as a dynamic program (the 6502's opcode switch is a jump table, and
the chips are wired by function pointers). Its base settings are
`payload/sd/config/C64/app.base.cfg`; the test program generator is
`emu/tests/c64_prg.py`.

## The ROMs

A C64 needs its BASIC (8 KiB), KERNAL (8 KiB) and character (4 KiB) ROMs.
Commodore's are not free to redistribute, so none ship with the app. It looks
for them in each `roms` folder of its settings (`/sd/roms/c64/`, then
`/net/roms/c64/`), under the names in `hirav/roms.h`: `basic`, `kernal`,
`chargen`, with `.bin` or `.rom`, VICE's dump names, or the names of the MEGA65
project's free [Open ROMs](https://github.com/MEGA65/open-roms)
(`basic_generic.rom`, `kernal_generic.rom`, `chargen_openroms.rom`).

Open ROMs boot to READY in a sixth of a second and run simple BASIC. Their
BASIC is still missing pieces, though: no arithmetic in a `POKE` address and
no `GET`, for a start. Games want Commodore's.

## How it runs

**The clock.** The SID makes a sample every 328/16 = 20.5 ticks at 48 kHz. Its
sample period is `985248 * 16 / 48000` truncated, so 328 rather than 328.416.
Exactly 16,400 ticks therefore make exactly 800 samples, which is what the
audio service takes each 60 Hz display frame. One display frame is 16,400
ticks: the machine runs at 984,000 Hz instead of 985,248, which is 0.127% slow
and about two cents flat, and sound and picture never drift. The host
reference makes exactly 800 samples a frame, and a 440 Hz tone (frequency
register 7493) measures 439.47 Hz, which is 7493 × 984000 / 2²⁴.

**The display is the clock**, as in QuickNES: one `WM_EV_FRAME` runs one
display frame's ticks. The audio ring starts 3 frames ahead and its level is
only a guard.

**The picture.** The VIC draws 4-bit colour numbers into its 504-wide frame
buffer, with the visible 392 × 272 at the top-left, 50 times a second.
`c64h_run` stops where the VIC's beam goes back to the top (`crt.y` wraps, at
raster line 303). The picture is whole there, so it is copied into a free
window buffer and presented. About one display frame in six shows a picture
twice, as a 50 Hz machine must on a 60 Hz screen. The window is `WM_INDEXED8`
with the VIC's 16 colours as a fixed palette, so there's no per-frame palette
work. A smaller window shows the middle of the picture, and a bigger one
centres it.

**Loading.** A program is put into memory when `c64h_ready` says BASIC is
waiting: `READY.` at the start of a screen line, an empty keyboard buffer
(`$C6`) and the cursor blinking (`$CC`). If that hasn't happened after 600
display frames, it's loaded anyway. A program at `$0801` gets `RUN` typed into
the keyboard buffer. For one elsewhere, its `SYS` address is printed.

**The keyboard** sends characters, as chips's keyboard matrix expects: a
layout's symbols land where the C64 has them, and letters are swapped in case
(unshifted keys type the C64's capitals). A release goes to the key its press
went to, since releases carry no character. The special keys are listed at the
top of `c64.cpp`. F9 turns on the keyboard joystick (arrows, with Space, Right
Ctrl or Right Alt as fire) in the port the `joystick` setting names.

## Speed

`rv32emu --profile`, 10 s with the app running, Open ROMs, a held tone:

| Where | Share of all instructions |
|---|---|
| `m6581_tick` (SID) | 21% |
| `m6526_tick` + `_m6526_tick_timer` (both CIAs) | 20% |
| `_m6569_decode_pixels` + `m6569_tick` (VIC) | 23% |
| `_c64_tick` (the glue: memory map, pins) | 12% |
| `m6502_tick` (the CPU) | 5% |
| the kernel, idle included | 16% (idle 6%) |

The app takes everything it can get. `-O3` changes nothing. The cost is spread
across every chip, because each one is ticked every cycle, and chips passes a
64-bit pin mask through every tick, which costs two instructions per operation
on RV32. Even the instruction count, which is the emulator's whole measure,
doesn't fit. The board will be slower still, because the emulator has no
caches.

Where to look, roughly in order of payoff for the change:

- **The SID's output once per sample, not once per tick.** `_m6581_tick`
  computes the waveforms, the filter and the mix every tick, and accumulates
  a float average. Only the oscillators and envelopes need every tick.
- **The VIC's pixel decode.** A fast path when no sprites are on a line.
- **The CIAs.** Skipping a CIA tick when its timers aren't running and nothing
  is pending.
- **The glue's 64-bit pins**, where a 32-bit view would do.

Each of these changes upstream code, so each would be a `Hira-V:` change.

## Testing

`host/c64host.c` builds the same core for the host and runs it exactly as the
app does:

```sh
gcc -O2 -std=gnu11 -IChipsC64/chips -IChipsC64/hirav ChipsC64/host/c64host.c ChipsC64/hirav/core.c -o c64host
./c64host ROMDIR FRAMES [PROG.prg] [OUT]   # OUT.ppm (the last picture), OUT.raw (48 kHz mono)
```

`emu/tests/c64_prg.py OUT.prg` writes the test program: border and screen
colours, a line printed, a 440 Hz triangle held on voice 1, then READY.

Not yet written: an `emu/tests/c64.sh` like `quicknes.sh`. That waits on
speed, since frames can't be checked against the host while the app falls
behind. It also needs a Linux way to make card images: `quicknes.sh` uses
macOS's `hdiutil`.

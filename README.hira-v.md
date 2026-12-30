# A Commodore 64 on Hira-V

`ChipsC64.app` ("Chips C64"; `C64.app` until 2026-10-28): a PAL Commodore 64 in a window. floooh's chips emulators, with a
Hira-V frontend, ported the way `software/ports/QuickNES/docs/QuickNES_Porting.md` describes. It is the
cycle-accurate alternative to `FrodoC64.app`, meant for faster hardware such as
the Blackhole; on the Tang, Frodo is the everyday C64.

```
ChipsC64                   BASIC's READY prompt
ChipsC64 GAME.prg          the program loaded once BASIC is up, and RUN if it is BASIC
launch ChipsC64 GAME.prg
```

**Status.** Built for every machine (`DYN_APPS` in `software/Makefile`), and tested
working on the Tang and the Blackhole (2026-10-26).
- **The Tang** (A25, RV32): real time in the emulator, with a margin. It boots,
  loads and runs programs, and draws and plays correctly. A display frame's
  emulation takes 8.2 to 9.9 ms of the 16.7 ms it has (49% to 59% of the
  A25's instructions at 800 MHz), with no display frame missed and no audio
  gap. It works on the board (2026-10-26), but the board has caches and memory
  latency the emulator doesn't model, so its margin is still to be measured. See [Speed](#speed).
- **The Blackhole** (X280, RV64): boots the free Open ROMs to READY
  (2026-10-23, `hw_platform/blackhole/docs/Porting.md` §14).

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
   `.bss`. A dynamic program's `.bss` is part of its image (`software/lib/libu/dyn.ld`), so
   `c64.bin` was 944 KB, almost all of it zeros. Without the function it is
   142 KB. The app doesn't use snapshots.
2. **`chips/m6581.h`, the SID: output once per sample.** Upstream computed the
   waveforms, the mix and the filter every tick and averaged the ticks into
   each sample, in float. Now they're computed once per sample, as a point
   sample. The filter, which ran a step per tick, runs two steps per sample
   with the coefficient scaled to the ticks each step stands for, so the
   cutoff is unchanged. It also updates the band-pass from the freshly
   computed high-pass (Chamberlin's order): with steps this long, upstream's
   order rang up and diverged at high cutoffs with resonance. Against
   upstream on the host: a plain tone within 72 of 7,613; a filtered sawtooth
   within 1 dB at every harmonic; a cutoff sweep through noise at the same
   level and peak.
3. **`chips/m6581.h`, the SID: ticks run in batches.** The SID's state shows
   only at a register access and at a sample, so `_m6581_tick` just counts
   ticks, and `_m6581_catch_up` runs them there (20 or 21 at most):
   - each oscillator jumps `n × freq`, and its noise LFSR is clocked once for
     each rising edge of bit 19, counted in closed form;
   - each envelope's rate counter is kept as its place in the 15-bit LFSR's
     sequence rather than as the LFSR's state, so "ticks until the rate
     period" is a subtraction;
   - a voice with no waveform (its output shifts the accumulator every tick),
     and all three voices when any has sync on, go tick by tick in upstream's
     order.

   The result is bit-identical to ticking one tick at a time. Build with
   `-DHIRAV_SID_TICK_BY_TICK` for that check. The index and the LFSR were
   also checked against each other over 3 million ticks of random rate
   changes.
4. **`chips/m6569.h`, the VIC: a tick's 8 pixels in one step when no sprite
   is on** (`_m6569_hirav_pixels8`). The sprite units then give no colour,
   there's no collision, and the multiplexer passes the graphics colour
   through, so a pixel is the graphics unit's colour or the border's. The
   graphics unit's counter only holds `xscroll` (0–7), so the character load
   comes exactly once per tick, at pixel `count`. That gives a closed form for
   the border and the one-bit-per-pixel modes (standard text, standard bitmap,
   extended background colour):
   - the 8 pixels' on/off bits are one byte: the shifter's leftover top bits,
     then the loaded byte shifted down by `count`;
   - a 16-entry table expands each nibble into byte masks that select between
     foreground and background words, whose colours change from the old
     character's to the new one's at byte `count`;
   - the exit state is a few shifts of the loaded byte.

   The two multicolour modes are clocked a pixel at a time, but in locals,
   with the pixels stored once. Upstream's per-pixel stores through a
   `uint8_t*` made the compiler reload the unit's state after every pixel.
   Checked exhaustively against upstream's per-pixel tick and decode (every
   mode, counter, shifter value and data byte, in and out of the border: 4.46
   million cases, pixels and state identical). Every picture is identical on
   the host too, across all five modes, several scroll values and two sprites
   drawing.

5. **`chips/m6526.h`, the CIAs: quiet ticks.** Most of a CIA's ticks do one
   thing: its running timers count down. That's the case when:
   - nothing is in the interrupt pipeline, no flag is both set and enabled,
     and the mask has settled;
   - each timer is either counting steadily (started, clocked, its count
     pipeline holding exactly bits 0 and 1, nothing loading) with its counter
     at 2 or more, or not counting at all;
   - the tick just run had no underflow or reload;
   - there's no register access and the input pins are unchanged.

   Then a tick decrements the counting timers and changes nothing else: not
   the pipelines, the port pins or the IRQ line. After each full tick,
   `_m6526_hirav_quiet` works out how many such ticks follow (up to the tick
   before a counter would reach 1). For those, `m6526_tick` returns the
   cached output pins and counts the tick as owed. `_m6526_hirav_settle`
   counts the timers down by what's owed before the next full tick.

   Checked on the host against upstream's CIA, picture by picture and
   sample by sample, with a machine-code loop that runs CIA 2's timers in
   continuous and one-shot (cascaded) modes, keeps restarting the one-shot,
   and reads both CIAs' timers and ICRs at constantly shifting cycles, while
   the KERNAL's interrupt runs on CIA 1. 499 of the 500 pictures are
   distinct, and all are identical to upstream's, as are all the other test
   programs' pictures and sound.

6. **`systems/c64.h`, the glue: a quiet CIA is skipped whole.** While a CIA is
   in its quiet ticks and not selected, `_c64_tick` doesn't build its input
   pins, call it, or unpack its outputs (the keyboard lines, the VIC bank).
   It counts the tick as owed and passes on the IRQ (or NMI) line. Its inputs
   can't have changed:
   - the keyboard matrix and joysticks change only between runs, and
     `c64h_run` gives both CIAs a full tick at the start of each run;
   - CIA 1's port A output is the one its last full tick gave;
   - the cassette's FLAG could only change with a datasette ticking, so with
     the C1530 switched on the CIAs always take the full tick.

   Checked on the host against upstream's CIA and glue, with text typed into
   BASIC (750 pictures), and the other test programs: identical.
7. **`systems/c64.h`, the keymap: `0` was typed as Shift+0.** The shifted layer
   listed `0` too, and being registered after the unshifted one, it won: `0`
   reached the C64 with Shift held, which Open ROMs ignores. That `0` is
   removed.

`hirav/core.c` sets the core's joystick type to `C64_JOYSTICKTYPE_NONE`. With a
keyboard joystick type, upstream's `c64_key_down` sends Space and the cursor
keys to the stick instead of the keyboard, so the space bar and the cursor
keys didn't work. The frontend drives the joysticks itself with `c64_joystick`,
which works with any type.

`hirav/core.c` also gives `c64h_run` GCC's `flatten` attribute, so every
chip's tick is inlined into the loop. That's not a change to `chips/`, but it
matters: the calls' entries and exits were a fifth of their profile.

## The files

| File | What |
|---|---|
| `c64.cpp` | The app: window, palette, keyboard and joystick, sound, pacing, settings, loading. |
| `hirav/core.c` | The one `CHIPS_IMPL` unit, compiled as C (`c64.h` uses compound literals). Adds `c64h_run` (ticks, stopping at the VIC's vertical retrace), setup, `.prg` loading and the READY check. |
| `hirav/core.h` | What the frontend sees, and the clock's numbers. Shared with the host reference. |
| `hirav/roms.h` | The names the three ROMs are looked for under. |
| `host/c64host.c` | The same core on the host, run as the app runs it: the reference. |
| `roms/` | Your ROMs and programs for testing (make it yourself). Ignored by git; never commit them. |

Built by `software/Makefile` (C64): the core into
`software/build_out/<config>/ports/ChipsC64/libc64.a`, the app as a dynamic program (the 6502's opcode switch is a jump table, and
the chips are wired by function pointers). Its base settings are
`software/disk/config/ChipsC64/app.base.cfg`; the test program generator is
`emu/tests/c64_prg.py`.

## The ROMs

A C64 needs its BASIC (8 KiB), KERNAL (8 KiB) and character (4 KiB) ROMs.
Commodore's are not free to redistribute, so none ship with the app. It looks
for them in each `roms` folder of its settings (`/net/data/roms/c64/`, then
`/local/disks/sys/data/roms/c64/`; programs in `/net/data/assets/c64/`, then
`/local/disks/sys/data/assets/c64/`), under the names in `hirav/roms.h`: `basic`, `kernal`,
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
Audio Service takes each 60 Hz display frame. One display frame is 16,400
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
work. The picture is a canvas view of the machine's own size, drawn by the window manager at the
window's size, box-filtered (`software/apps/common/picture.hpp`). Drag the frame to any size: the
picture fits inside, centred, with its proportions kept; let go and the window shrinks round it.
Ctrl+F11 / Ctrl+F12 step to the next whole size down / up (¼ to 4×); it never goes below ¼ or
above 4×. It opens at the size it last had (`state.cfg` `main.w`/`main.h`), or with
`--size=WxH`, `--size=I:O` (input to output pixels: `2:1` half, `1:3` three times) or
`--size=auto` (the biggest whole size that fits the screen, 2× at most; also the first time). `--no-border` shows the 320 × 200 screen alone (`a136aad`).

**Loading.** A program is put into memory when `c64h_ready` says BASIC is
waiting: `READY.` at the start of a screen line, an empty keyboard buffer
(`$C6`) and the cursor blinking (`$CC`). If that hasn't happened after 600
display frames, it's loaded anyway. A program at `$0801` gets `RUN` typed into
the keyboard buffer. For one elsewhere, its `SYS` address is printed.

**The keyboard** is the C64s' own, shared with Frodo C64 (`software/apps/common/c64keyboard.hpp`;
docs/Gamepads.md, "The C64s"): by characters (the default: a layout's symbols land where the C64
has them, letters swapped in case) or, with `keyboard = positions`, by position. Its keys go to
chips's keyboard as the matrix's own 64 (registered by the frontend as 0x80 + row × 8 + column).
A release goes to the key its press went to. The C64's own keys (RUN/STOP, RESTORE, C=, CTRL,
F1–F8, CLR/HOME, pound, the arrows) and both joysticks are game controls, edited with Ctrl+F2;
their defaults are listed at the top of `c64.cpp`. (The F9 keyboard joystick and the `joystick`
setting gave way to them, 2026-10-28.)

## Speed

`rv32emu --profile` (the Tang's A25 at 800 MHz), 20 s with the app running a
program that keeps all three voices busy (sync and ring modulation included),
Open ROMs: **8,377 µs** a display frame, of a 16,667 µs budget (2026-10-17; the
steps that got it there are in [History](#history)). The heaviest program tried so far switches between all five display modes and
four scroll values in a tight BASIC loop with two sprites on. It takes 9,888
µs. The CIA stress test (machine code, `ciamc` in the checks above) takes
8,174 µs. No display frame was missed in any of them.

Where the loop's time goes now, by the function each instruction was inlined
from:

| Where | Share of `c64h_run` |
|---|---|
| VIC (`_m6569_*`) | about 32% (13% of it the pixels) |
| `_c64_tick` (the glue: decoding, pins, memory) | 23% |
| `m6502_tick` (the CPU) | 14% |
| SID (`_m6581_*`) | about 14% |
| CIAs | under 1% (their full ticks only) |

**Andes instructions.** GCC already uses the A25's performance extension
(`-mcpu=a25`): bit-test branches, bit-field extracts and the like. They're the
3,905 instructions in `c64.elf` that `objdump` shows as `.insn`. The DSP
(P-extension) has nothing to do here. What's left is per-tick state machines
(the CIAs' pipelines and timers, the VIC's bit-serial shifter) and the
6502's opcode switch: no packed arithmetic, which is what the P-extension
speeds up. `software/ports/QuickNES/docs/QuickNES_Porting.md` §9 came to the same conclusion for the
NES.

**Next, if the board needs more margin:**

- **The glue** (`_c64_tick`): what's left is spread thin. Address decoding,
  the 64-bit pin masks copied for each chip, and memory reads are each 1–2%.
- **The VIC's sprites.** A tick with a sprite on still takes upstream's
  per-pixel path.
- **The C2 GPU.** It could draw the VIC's picture: indexed textures through a
  palette, several layers per row with alpha-0 transparency, and a row's own
  palette per command. But an app can't reach it. The window manager gives a
  window one canvas and one palette and makes the commands itself
  (`software/system/kernel/wm_svc.hpp`, `kRowCmds`). Using it would need a new interface,
  for example app-supplied per-row layers. Sprite collisions would still need
  the CPU to evaluate the pixels.

## Testing

`host/c64host.c` builds the same core for the host and runs it exactly as the
app does:

```sh
gcc -O2 -std=gnu11 -IChipsC64/chips -IChipsC64/hirav ChipsC64/host/c64host.c ChipsC64/hirav/core.c -o c64host
./c64host ROMDIR FRAMES [PROG.prg|-] [OUT] [TYPE]   # OUT.ppm (the last picture), OUT.raw (48 kHz mono)
C64HOST_SCREEN=1 ./c64host ...                      # ...and the text screen at the end
```

TYPE is typed once BASIC is up, between runs as the app sends keys, with `|`
for RETURN: `./c64host ROMS 600 - out 'PRINT "HI"|'`.

`emu/tests/c64_prg.py OUT.prg` writes the test program: border and screen
colours, a line printed, a 440 Hz triangle held on voice 1, then READY.

Not yet written: an `emu/tests/c64.sh` like `quicknes.sh`, checking every
frame and sample against the host now that the app keeps up. The card images
are no longer a blocker: the tests make them with `emu/tests/fixture.sh`
(`tools/mkdisk.py` and mtools), on Linux as on the Mac.

## History

**Speed, step by step** (2026-10-17, `rv32emu --profile`, the same program as
in [Speed](#speed)):

| Step | A display frame's emulation (budget 16,667 µs) |
|---|---|
| upstream, as first ported | ~22,000 µs (falling behind) |
| SID output once per sample | 22,264 µs |
| every chip inlined into the loop (`flatten`) | 19,478 µs |
| VIC fast path, no sprite on | 17,090 µs |
| SID ticks in batches | 14,349 µs |
| VIC: 8 pixels in one step | 13,262 µs |
| CIAs: quiet ticks | 10,004 µs |
| glue: a quiet CIA skipped whole | **8,377 µs** |

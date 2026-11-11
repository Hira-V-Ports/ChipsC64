# Porting floooh's chips C64 to Hira-V: what we learned

`ChipsC64.app` is a PAL Commodore 64 built from Andre Weissflog's
[chips](https://github.com/floooh/chips) emulators, with a Hira-V frontend: the
cycle-accurate alternative to FrodoC64, meant for faster hardware such as the
Blackhole (on the Tang, Frodo is the everyday C64).
In the emulator it boots, loads and runs programs, and draws and plays
correctly. A display frame's emulation takes 8.2 to 9.9 ms of the 16.7 ms it
has, which is 49% to 59% of the A25's instructions at 800 MHz. The first port
took about 22 ms and couldn't keep up. Commits: `a83511f` (the port), `d0c2c87`
(SID, VIC and CIAs), `d1f94aa` (the glue, the keyboard). The code and its
README are in `software/ports/ChipsC64/`.

**Status (2026-10-26).** Built for both machines, the Tang (A25, RV32) and the
Blackhole (X280, RV64), and tested working on both (2026-10-26). On the
Blackhole it first booted the free Open ROMs to READY on 2026-10-23
(`hw_platform/blackhole/docs/Porting.md` §14). The figures here are the Tang's,
measured in the emulator; none has been measured on the Tang board yet. Open
items in §10.

This is the record of what we found: what the platform needed, how a
cycle-exact emulator was made to fit, how each change was proved exact, and
the rules worth keeping. `software/ports/QuickNES/docs/QuickNES_Porting.md` is the companion; where its
lessons applied unchanged, this says so rather than repeating them.

---

## 1. Bringing in a single-file C library

**chips is header-only C.** Each chip is a header, and one unit defines
`CHIPS_IMPL` to get the code. That unit is `hirav/core.c`, compiled as C,
because `c64.h` uses compound literals (`&(m6502_desc_t){ ... }`), which C++
doesn't have. The frontend (`c64.cpp`) is C++ and sees only `hirav/core.h`.

**It needed almost nothing.** Compile it, then `nm -u`, as the QuickNES port
did. The whole machine asked for `memcpy` and `memset` (libu has them) and
`__udivdi3`, which comes from `clk.h`'s microseconds-to-ticks conversion.
libgcc's `__udivdi3` reads `__clz_tab` by absolute address, which hvlink
refuses, so `hirav/compat.c` had the same shift-and-subtract version as
QuickNES and zar.lib (since replaced by libu's `software/lib/libu/div64.cpp`,
which every program links, and `compat.c` removed). No libm: the SID's cutoff table is a polynomial.

**Three small compile issues:**
- `m6502.h` calls plain `assert(false)` in its impossible opcode cases, so the
  unit defines `NDEBUG` (and `CHIPS_ASSERT` as nothing).
- `m6581.h` uses `M_PI`, which `-std=c11` hides. The unit is built
  `-std=gnu11`.
- The 6502's opcode switch is a jump table, and the chips are wired by
  function pointers, so it has to be a dynamic program, as QuickNES does.

**A dynamic program's `.bss` is in its image.** `software/lib/libu/dyn.ld` puts it inside
`.image`, and hvlink writes it out as zeros. Upstream's `c64_load_snapshot`
keeps a `static c64_t`, which is 800 KiB, so `c64.bin` came out at 944 KB,
almost all zeros. Compiling that function out (it's unused) took it to 142 KB.
**Rule: check a dynamic program's size against its code; a large static
buffer costs its size on the card and at every load.**

## 2. The ROMs

Commodore's BASIC, KERNAL and character ROMs aren't free to redistribute, so
the app loads them from its settings' `roms` folders and none are committed.
`hirav/roms.h` lists the names it tries, including VICE's dump names.

**The MEGA65 project's Open ROMs** (`open-roms`, `bin/`) are free and boot a
C64 to READY in about a sixth of a second. They made all the testing possible
without Commodore's code. Their BASIC is incomplete, though, and that changed
how tests had to be written:

- no arithmetic in a `POKE` address (`POKE S+24,15` is NOT IMPLEMENTED);
- no `GET`, and no `PRINT PEEK(...)`.

So the test programs use plain numbers, and anything that needs to read the
machine's state is machine code behind a `SYS 4096` stub (§7).

## 3. The clock: 16,400 ticks, exactly 800 samples

The display runs at 60 Hz and the Audio Service takes exactly 800 samples
(48 kHz) a display frame, as for QuickNES. QuickNES needed a steered clock
(FrameClock), because Blip_Buffer's rate factor is fixed-point. chips needed
nothing like that:

- The SID's sample period is `985248 * 16 / 48000` truncated, so 328
  sixteenths of a tick, or 20.5 ticks a sample.
- So exactly **16,400 ticks make exactly 800 samples.**

One display frame is 16,400 ticks. The machine runs at 984,000 Hz instead of
985,248, which is 0.127% slow and about two cents flat, and sound and picture
can't drift. The host reference makes exactly 800 samples every frame, and a
440 Hz tone (frequency register 7493) measures 439.472 Hz, which is
7493 × 984000 / 2²⁴, through the emulator's DAC too.

**The picture is presented at the VIC's vertical retrace.** `c64h_run` stops
when `vic.crt.y` wraps (raster line 303), so the frame buffer holds a whole
picture. It's copied into a free window buffer there. A 50 Hz machine on a
60 Hz display shows about one picture in six twice; that's inherent.

**The display is the clock**, as §4 of the QuickNES write-up concluded, and
that held here unchanged.

## 4. Loading and keys

**When BASIC is ready.** The app loads a program once `READY.` is at the start
of a screen line, the keyboard buffer is empty (`$C6`) and the cursor is
blinking (`$CC`), or after 600 frames at the latest. That works for any ROM.
Open ROMs are ready at frame 10, and Commodore's KERNAL after its RAM test.

**Two keyboard bugs, both found only by typing on the host** (§7):

- **Space and the cursor keys never reached BASIC.** The core had been given
  a keyboard-joystick type, and with any type but `NONE`, chips's
  `c64_key_down` sends Space and the cursor keys to the stick. The frontend
  drives the joysticks itself (`c64_joystick`), so the type is `NONE` now.
- **`0` was typed as Shift+0.** chips's keymap lists `0` on the shifted layer
  as well, and that later entry overrode the unshifted one. Open ROMs ignore
  Shift+0. One character changed upstream, marked `Hira-V:`.

**Rule: test typing end to end, through the ROM, on the host.** Neither bug
shows up in a picture or a sound test.

## 5. Performance: from 22 ms to 8.4 ms a frame

chips ticks every chip on every clock cycle, passing a 64-bit pin mask
between them, and that's the cost on a 32-bit in-order core. The first
profile was spread across every chip: SID 21%, CIAs 20%, VIC 23%, glue 12%,
6502 only 5%. There was no single hot spot, so each chip got its own change:

| Step | ms a display frame (budget 16.7) |
|---|---|
| upstream, as ported | ~22 (falling behind) |
| SID: output once a sample | 22.3 |
| every chip's tick inlined into the loop (`flatten`) | 19.5 |
| VIC: fast path with no sprite on | 17.1 |
| SID: ticks run in batches | 14.3 |
| VIC: 8 pixels in one step | 13.3 |
| CIAs: quiet ticks | 10.0 |
| glue: a quiet CIA skipped whole | **8.4** |

Each change, and what made it worth doing:

**Inline everything into the tick loop.** `__attribute__((flatten))` on
`c64h_run`, the loop the frontend calls, inlines every chip's tick without
touching upstream. The entries and exits of `m6526_tick`, `_c64_tick` and
the others had been a fifth of their profile: registers saved and restored,
and 64-bit pins passed in pairs. GCC wouldn't inline them on its own, even
with very large inline limits. Once flattened, the profile is one function,
so §6's per-line profiling became necessary.

**SID: output once per sample, not once per tick.** Upstream computed the
waveforms, the mix and the filter every tick and averaged them in float.
Only the oscillators and envelopes need every tick. The filter is a
state-variable filter stepped once per tick. Stepping it once per sample
with the coefficient scaled went unstable at high cutoffs with resonance,
because a step that long is past what upstream's explicit update order can
take. Two steps per sample in Chamberlin's order (the band-pass updated from
the freshly computed high-pass) is stable everywhere, and within about 8% of
the per-tick filter's level. Python simulated both orders at every cutoff and
resonance before any C changed. **Rule: when a filter's step gets longer,
check its stability numerically first.**

**SID: batches, in closed form.** The SID's state shows only at a register
access or a sample, so ticks are counted and run there, 20 or 21 at most:

- an oscillator jumps `n × freq`;
- its noise LFSR clocks once per rising edge of bit 19, counted as
  `floor((x + 2^19) / 2^20)` before and after;
- the envelope's rate counter, a 15-bit LFSR compared against a period, is
  kept as its *place in the LFSR's sequence*, so "ticks until the period" is
  a subtraction;
- hard sync, and a voice with no waveform (whose output shifts the
  accumulator every tick), go tick by tick, in upstream's order.

**VIC: 8 pixels in one step.** With no sprite on, which is most ticks even
in games since a sprite covers only its own lines, the sprite, collision and
multiplex work changes nothing. The graphics unit's counter only holds
`xscroll` (0–7), so the character load comes exactly once per tick, at pixel
`count`. That gives a closed form: the 8 pixels' bits are one byte, and a
16-entry table expands it into byte masks that select colours.

A finding worth keeping: **upstream's per-pixel `dst[i] = ...` through a
`uint8_t*` made the compiler reload the graphics unit's state after every
pixel**, because a `uint8_t*` may alias anything. Keeping the state in locals
and storing the 8 pixels as two words at the end was half the gain.

**CIAs: quiet ticks.** Most of a CIA's ticks only count its running timers
down. After each full tick, the CIA works out how many such ticks follow:
up to the tick before a counter would reach 1, and only if nothing is in the
interrupt pipeline, no flag is both set and enabled, and no register is
accessed. For those ticks it returns the cached pins and counts the tick as
owed, and the counters are settled before the next full tick. The steady
pipeline values had to be worked out from the shift-and-mask code: a running
timer's count pipeline is exactly `0b11`, and a one-shot's sits at bit 8.

**Glue: skip a quiet CIA entirely.** While a CIA is quiet its inputs can't
change: the keyboard and joysticks change only between runs, and each run
starts with a full tick. So `_c64_tick` skips building its pins, the call and
unpacking its outputs. Only a datasette, which isn't switched on, could
change its FLAG mid-run.

**Where it stands:** the VIC about 32% of the loop, the glue 23% (spread
thin, 1–2% a line), the 6502 14%, the SID 14%, the CIAs under 1%.

## 6. Measuring

**Profile by the inlined function, not the symbol.** After `flatten`,
`emu-profile` says "86% `c64h_run`". Mapping each sampled pc through
`addr2line -f` gives the innermost inlined function and the source line.
That's what showed the call overhead, the aliasing reloads and the CIA
pipeline lines.

**The app reports itself.** Every 600 display frames it prints its
emulation time per frame against the 16,667 µs budget, and how many display
frames it missed. In a `--profile` run that's the number that matters, and
it needs no window close to read.

**`--async-hw` doesn't measure the app.** It keeps the guest's clock on real
time, but `rv32emu` interprets only about 180–200 M instructions a second on
a Ryzen 9 7950X3D, roughly a quarter of the A25. A raster-bar demo took about
40 ms a frame there, against the 8 to 10 ms the instruction-counted runs give
for this kind of load, so the C64 ran at under half speed with choppy sound.
The board numbers come from instruction-counted runs; the board itself, with
caches and memory latency, is still to be measured.

## 7. Proving each change exact

Every speed change was meant to change nothing the machine does, and each was
held to that before it was measured:

- **A host build against upstream.** `host/c64host.c` builds the core for
  the host and runs it exactly as the app does. It hashes every picture and
  writes every sample, can type text into BASIC (`TYPE`, `|` for RETURN) and
  can print the text screen. Each change was compared with the previous
  version or with upstream's files, picture by picture and sample by sample.
- **A tick-by-tick switch.** `-DHIRAV_SID_TICK_BY_TICK` makes the SID's
  catch-up run one tick at a time. Bit-identical output on four programs,
  including sync and ring modulation, proves the closed forms.
- **Exhaustive tests where the space is small.** The VIC's 8-pixel step
  against upstream's per-pixel tick and decode: every mode, counter, shifter
  value and data byte, in and out of the border, 4.46 million cases, pixels
  and state identical. The envelope's LFSR index against the LFSR over 3
  million ticks of random rate changes.
- **Machine code where BASIC can't reach.** The CIA test is a hand-assembled
  loop behind `SYS 4096`. It runs CIA 2's timers in continuous and cascaded
  one-shot modes, keeps restarting the one-shot, and writes both CIAs'
  timers and ICRs to the screen at constantly shifting cycles. 499 of its
  500 pictures are distinct, so any difference in CIA state shows.
- **Test programs that exercise the corners**: all five display modes and
  several scroll values switched mid-frame, with two sprites drawing (from the
  character ROM, since sprites pointed at empty RAM draw nothing and test
  nothing); a cutoff sweep through noise; a filtered sawtooth at full
  resonance.

**Rule: an optimisation of an emulator is a claim of equivalence; write the
test that would catch it being false before measuring the speed.** It was
also these tests, not the profile, that found the keyboard bugs.

**A measuring pitfall:** a pitch estimate from zero crossings is wrong when
the waveform crosses zero twice a cycle, as a resonant filter's does. Compare
harmonic amplitudes at the known fundamental instead.

## 8. The Andes extensions, and the C2 GPU

**The A25's performance extension is already in use.** `-mcpu=a25` makes
GCC emit `xandesperf` instructions (bit-test branches, bit-field extracts):
3,905 of them in `c64.elf`, shown by `objdump` as `.insn`. **The DSP
(P-extension) has nothing to do here.** The hot code is per-tick state
machines, a bit-serial shifter and an opcode switch, with no packed
arithmetic. That's QuickNES §9's conclusion again.

**The C2 GPU could draw the C64's picture, but an app can't reach it.** The
hardware has what a VIC renderer needs: indexed textures through palettes, a
palette per `RENDER` command so per row, several layers per row with alpha-0
transparency, and textures that persist across frames. But a window gets one
canvas and one palette, and the window manager makes the commands itself
(`software/system/kernel/wm_svc.hpp`, `kRowCmds`). Since then the window
manager has gained row palettes (`WM_INDEXED1/2/4`, `WM_INDEXED8_ROWS`) and
magnify, but still no app-supplied layers. Using the GPU would need a new
window-manager interface, such as per-row layers an app supplies. Sprite
collisions would still need the CPU to evaluate the pixels.

## 9. Linux

The C64 work was the first done entirely on Linux. What that needed:

- **Card images without `hdiutil`.** `mkfs.vfat --offset=2048` formats the
  partition inside an image file (after `sfdisk` writes the MBR), and
  `udisksctl loop-setup` / `mount` attach it without root in a desktop
  session. `emu/run-remote.sh` uses `udisksctl`. The test-card script stayed
  in a scratch directory. The shared `emu/tests/*.sh` make their drives with
  `emu/tests/fixture.sh` (`tools/mkdisk.py` and mtools: no `hdiutil`, no root).
- `emu/run-remote.sh --keep-sd` keeps the machine's card between runs while
  taking a fresh copy of `/net`.

## 10. Open items

- **The Tang board's margin.** It works there (2026-10-26), but the margin is
  measured in instructions; the A25's caches and DDR latency may take some of it.
- **An `emu/tests/c64.sh`**, checking the app's frames and samples against
  the host reference as `quicknes.sh` does. Not written. Card images on Linux
  are no longer the obstacle (`emu/tests/fixture.sh`).
- **Ticks with a sprite on** still take upstream's per-pixel VIC path.
- **The glue**: address decoding and the 64-bit pin copies, a few percent.
- **No drive.** chips's 1541 isn't finished, so programs come in as `.prg`.
  FrodoC64.app (`software/ports/FrodoC64/`, `software/ports/FrodoC64/docs/FrodoC64_Porting.md`) has a 1541
  for `.d64`.
- **Commodore's ROMs untested here.** Everything in this doc ran on Open ROMs.
  A Commodore set was staged for FrodoC64 on 2026-10-18 (same `roms` folder,
  now `/net/data/roms/c64/`); no ChipsC64.app run on it is recorded.

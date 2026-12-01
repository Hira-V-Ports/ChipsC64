// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
#pragma once
// core.h -- the C64 core as the frontend sees it (Hira-V; not part of chips):
// upstream's c64.h interface, and the two things hirav/core.c adds.
#include "chips/chips_common.h"
#include "chips/m6502.h"
#include "chips/m6526.h"
#include "chips/m6569.h"
#include "chips/m6581.h"
#include "chips/kbd.h"
#include "chips/mem.h"
#include "chips/clk.h"
#include "systems/c1530.h"
#include "chips/m6522.h"
#include "systems/c1541.h"
#include "systems/c64.h"

#ifdef __cplusplus
extern "C" {
#endif

// THE CLOCK. The SID makes a sample every 328/16 = 20.5 ticks at 48 kHz (its
// sample period is C64_FREQUENCY * 16 / 48000 in whole sixteenths: 328, not
// 328.416), so exactly 16400 ticks make exactly 800 samples -- what the audio
// service takes each 60 Hz display frame. So a display frame is 16400 ticks:
// the machine runs at 984000 Hz instead of 985248, 0.127% slow (about two
// cents flat), and sound and picture can never drift apart.
#define C64H_TICKS      16400u
#define C64H_RATE       48000
#define C64H_FRAME_US   16667u      // a display frame, for the keyboard's timers
// The picture: the VIC's visible area, at sys->fb's top-left, M6569_FRAMEBUFFER_WIDTH apart.
#define C64H_W          392u
#define C64H_H          272u
// At most this many display frames from power-on to BASIC's READY: a program
// is loaded at c64h_ready, or here at the latest. (Commodore's KERNAL takes
// about 2.5 s, the RAM test most of it; Open ROMs, a sixth of a second.)
#define C64H_BOOT_FRAMES 600u

// Up to `ticks` ticks of the machine; fewer, and *frame_end set, if the VIC's
// beam went back to the top on the way -- sys->fb then holds a whole picture.
// The number run.
uint32_t c64h_run(c64_t* sys, uint32_t ticks, bool* frame_end);

// The machine, from its three ROMs (8, 8 and 4 KiB): a PAL C64 with no tape
// and no drive, joysticks driven by c64_joystick, its sound at C64H_RATE to
// `audio` (C64H_SAMPLES at a time).
#define C64H_SAMPLES    200
void c64h_init(c64_t* sys, const uint8_t* basic, const uint8_t* kernal, const uint8_t* chars,
               void (*audio)(const float* samples, int n, void* user), void* user);

// A .prg (two bytes of load address, then the bytes) into memory, with BASIC's
// pointers set past it. 1 if it loads at $0801 -- a BASIC program -- and RUN
// was typed for it; 0 for one elsewhere (machine code: SYS it); -1 if too short.
int c64h_load_prg(c64_t* sys, const uint8_t* data, uint32_t size);

// BASIC is up and waiting for a line: "READY." on the screen (at $0400), the
// keyboard buffer empty ($C6) and the cursor blinking ($CC). The moment to
// load a program and type RUN.
bool c64h_ready(const c64_t* sys);

// A SID sample (about -1..1) as a 16-bit one.
int16_t c64h_sample(float s);

// The VIC's 16 colours, 0xAABBGGRR (the first 16 entries of m6569_dbg_palette).
const uint32_t* c64h_palette(void);

#ifdef __cplusplus
}
#endif

// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// core.c -- floooh's chips C64 (ChipsC64/chips/), built once, with what the
// frontend needs that upstream does not give (Hira-V; not part of chips).
//
// The chips headers are single-file libraries: this is the one unit that
// defines CHIPS_IMPL, so the whole machine -- the 6510, both CIAs, the VIC-II,
// the SID, the keyboard matrix, the memory map -- is compiled here, as C (c64.h
// uses compound literals, which C++ does not have). The frontend (c64.cpp)
// sees only hirav/core.h.
//
// CHIPS_ASSERT is compiled out, and so is the plain assert m6502.h puts in the
// opcode cases that cannot happen (NDEBUG): an assert would need a C library to
// report to, and upstream's are argument checks the frontend's calls already
// meet. Built -std=gnu11, for M_PI (m6581.h's filter setup).
#define CHIPS_IMPL
#define CHIPS_ASSERT(c) ((void)0)
#define NDEBUG
#include <assert.h>
// c64_load_snapshot, compiled out (the local change in systems/c64.h, README):
// its static copy of the machine would be 800 KiB of zeros in the image.
#define HIRAV_NO_SNAPSHOT_LOAD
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
#include "core.h"

// c64_exec, by ticks rather than microseconds (c64_exec rounds a time to whole
// ticks, which drifts), and stopping where the VIC's beam goes back to the top:
// the picture in sys->fb is then whole, until the next tick starts the next one.
// The keyboard's timers (kbd_update) are the caller's: once a display frame.
// flatten: every chip's tick inlined into this loop. Called a million times a
// second, m6502_tick, m6526_tick (twice), m6569_tick, m6581_tick and _c64_tick
// were each a call -- registers saved and restored, the 64-bit pins passed in a
// pair -- and their entries and exits were a fifth of their profile.
__attribute__((flatten))
uint32_t c64h_run(c64_t* sys, uint32_t ticks, bool* frame_end) {
    uint64_t pins = sys->pins;
    uint16_t y = sys->vic.crt.y;
    /* The CIAs' quiet ticks assume their inputs unchanged (c64.h, _c64_tick);
       between runs the frontend may have pressed a key or moved a joystick, so
       each starts this run with a full tick. */
#ifdef M6526_HIRAV_QUIET
    sys->cia_1.hirav_quiet = 0;
    sys->cia_2.hirav_quiet = 0;
#endif
    uint32_t n = 0;
    *frame_end = false;
    while (n < ticks) {
        pins = _c64_tick(sys, pins);
        ++n;
        const uint16_t y2 = sys->vic.crt.y;
        if (y2 < y) { *frame_end = true; break; }
        y = y2;
    }
    sys->pins = pins;
    return n;
}

const uint32_t* c64h_palette(void) {
    return (const uint32_t*)m6569_dbg_palette().ptr;
}

void c64h_init(c64_t* sys, const uint8_t* basic, const uint8_t* kernal, const uint8_t* chars,
               void (*audio)(const float* samples, int n, void* user), void* user) {
    c64_desc_t d;
    memset(&d, 0, sizeof d);
    // No keyboard joystick in the core: with one, c64_key_down sends Space and
    // the cursor keys to the stick instead of the keyboard. The frontend drives
    // the joysticks itself (c64_joystick), which works with any type.
    d.joystick_type = C64_JOYSTICKTYPE_NONE;
    d.audio.callback.func = audio;
    d.audio.callback.user_data = user;
    d.audio.num_samples = C64H_SAMPLES;
    d.audio.sample_rate = C64H_RATE;
    d.audio.volume = 1.0f;
    d.roms.basic.ptr = (void*)basic;   d.roms.basic.size = 0x2000;
    d.roms.kernal.ptr = (void*)kernal; d.roms.kernal.size = 0x2000;
    d.roms.chars.ptr = (void*)chars;   d.roms.chars.size = 0x1000;
    c64_init(sys, &d);
}

int c64h_load_prg(c64_t* sys, const uint8_t* data, uint32_t size) {
    if (size < 3) return -1;
    c64_quickload(sys, (chips_range_t){ .ptr = (void*)data, .size = size });
    if ((data[0] | data[1] << 8) != 0x0801) return 0;
    c64_basic_run(sys);
    return 1;
}

int16_t c64h_sample(float s) {
    const float v = s * 32767.0f;
    return (int16_t)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : (int)v);
}

bool c64h_ready(const c64_t* sys) {
    static const uint8_t ready[6] = { 0x12, 0x05, 0x01, 0x04, 0x19, 0x2E };   // READY. in screen codes
    if (sys->ram[0xC6] != 0 || sys->ram[0xCC] != 0) return false;
    for (uint32_t a = 0x0400; a + sizeof ready <= 0x07E8; a += 40)        // at the start of a line
        if (memcmp(sys->ram + a, ready, sizeof ready) == 0) return true;
    return false;
}

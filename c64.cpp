// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// c64 -- ChipsC64.app ("Chips C64"): a Commodore 64 (PAL) in a window.
//
//   ChipsC64                  BASIC's READY prompt
//   ChipsC64 GAME.prg         the program loaded, and RUN if it is BASIC
//   launch ChipsC64 GAME.prg  (the terminal: a word that is a program runs it)
//   ... --1x .. --4x           the picture 1 to 4 times as big (2x if not given),
//                                cut to what the screen holds
//   ... --no-border            the VIC's 320 x 200 screen alone, its border cropped
//
// THE CORE is floooh's chips (ChipsC64/chips/, ChipsC64/README.hira-v.md): the
// 6510, two 6526 CIAs, the 6569 VIC-II and the 6581 SID, each ticked once a
// clock cycle. hirav/core.c builds it; this file is its frontend. A program is
// a .prg -- the path given (the shell makes a relative one absolute), or a bare
// name, NAME or NAME.prg, in each `prg` folder of the settings in turn -- put
// into memory once BASIC is up (hirav/core.h, c64h_ready) and RUN if it loads
// at $0801; a machine-code program elsewhere is left for you to SYS (its
// address is said on the console). No tape, no drive (upstream's 1541 is not
// finished): .prg files are how programs come in.
//
// THE ROMS. A C64 needs its BASIC, KERNAL and character ROMs, and Commodore's
// are not free to give away: put them in a `roms` folder (hirav/roms.h lists the
// names they are looked for under). The MEGA65 project's Open ROMs, free, boot
// too -- a BASIC still missing pieces, but enough to see the machine run.
//
// THE SETTINGS, /sd/config/ChipsC64/app.cfg over app.base.cfg (ucfg):
//
//   roms = /sd/data/roms/c64/   where the three ROMs are; one line a folder, in order
//   prg = /sd/data/assets/c64/  where a bare program name is looked for; likewise
//   keyboard = characters       how the PC's keys type: characters (what a key types is what
//                               the C64 gets) or positions (the C64's key where the PC's is)
//
// THE CLOCK. A display frame (60 Hz) is exactly 16400 machine ticks, which make
// exactly 800 samples -- what the Audio Service takes a display frame -- so the
// sound and the picture never drift (hirav/core.h). The machine runs 0.127%
// slow for it. The window asks for WM_EV_FRAME, one a display frame, and runs
// that frame's ticks: the display is the clock, as in QuickNES.app.
//
// THE PICTURE. The VIC draws 4-bit colour numbers into its frame buffer, 392 x
// 272 visible, 50 pictures a second. Where its beam goes back to the top (a
// picture whole, hirav/core.c) the picture is copied into a window buffer the
// window manager has given back, and presented: so about one display frame in
// six shows a picture twice, which a 50 Hz machine on a 60 Hz screen must.
// The window is WM_INDEXED8, its palette the VIC's 16 colours, fixed. It opens
// at 392 x 272, where it was last, fitted to the screen; a smaller window shows
// the middle (the border's edges go first), a bigger one centres the picture.
//
// THE KEYBOARD is the C64s' own (apps/common/c64keyboard.hpp, Frodo C64's too): by
// characters (the setting's default: Shift+' types ", the C64's Shift+2) or by positions.
// Return, Space, Backspace (DEL; Shift: INST), Insert, Delete and the arrows (the cursor keys)
// either way. The matrix keys go to chips's keyboard as keys of their own (0x80 + the key's
// place), and a tap between two frames is held long enough for the machine to see it (chips's
// keyboard keeps a key down a frame at least).
//
// THE C64'S OWN KEYS AND ITS JOYSTICKS are game controls (lib/libu/upadmap.hpp; docs/Gamepads.md
// "The C64s"): RUN/STOP, RESTORE, C=, CTRL, F1..F8, CLR/HOME, the pound, the arrows <- and ^, and
// both joysticks, each bound to keys and/or a game controller's controls, in
// /sd/config/ChipsC64/controls.cfg over controls.base.cfg (Esc, Page Up, the Alts, Tab and Left Ctrl, F1..F8,
// Home, End, `, Page Down; joystick 2 on the keypad). Ctrl+F2 opens the system's dialog for them.
// A key bound to one is the function's, not typed. And the app's own:
//
//   F12            reset                   Pause         pause
//
// Every 10 s it says what a display frame's emulation took, against the 16667
// us a display frame has; on closing, what it measured: display frames,
// pictures, pictures the window manager was not ready for (dropped), audio
// underruns, and the emulation's time.
#include "libu.hpp"
#include "audiostream.hpp"         // the sound: a planar stream (u::audio::Stream, docs/Audio-Graph.md §9)
#include "picture.hpp"
#include "ucfg.hpp"
#include "hirav/core.h"
#include "hirav/roms.h"
#include "c64keyboard.hpp"                 // apps/common: the C64s' keyboard and controls
#include "upadmap.hpp"                     // the game controls (lib/libu)
#include "ui/fit.hpp"

using namespace u;

HIRAV_STACK(32768);
// The machine (about 800 KiB: its frame buffer, 64 KiB of RAM, the ROMs and the
// unused drive's), a program, and the ROM files while they are read.
HIRAV_HEAP(4194304);

extern "C" char __image_start[];          // user/dyn.ld: where the loader put this image
namespace {

using i16 = int16_t;

constexpr u32 kW = C64H_W, kH = C64H_H;
constexpr u32 kFbStride = M6569_FRAMEBUFFER_WIDTH;
constexpr u32 kBuffers = 4;                // on screen, taken, waiting, and one drawn: one always free
constexpr u32 kLead = 3;                  // frames of sound ahead of the mixer, put there at open
constexpr u32 kLow = 1, kHigh = 5;        // the guard: past these, a frame more or less
constexpr u32 kCatchUpMax = 4;            // display frames run at one wake, at most
constexpr u32 kRing = 4096;               // samples (mono): over 5 frames
constexpr u32 kPath = 256;
constexpr u8  kBlack = 0;                 // the VIC's colour 0

c64_t*    g_c64 = nullptr;
constinit u::audio::Stream g_snd;   // the sound: mono, 16-bit, a planar stream
u32       g_per = 0;

// The window.
i32  g_win = -1;
u8*  g_canvas = nullptr;
u32  g_stride = 0;
u32  g_px = 0, g_py = 0, g_pw = kW, g_ph = kH;  // the part of the picture shown (--no-border: the screen)
u32  g_cw = kW, g_ch = kH;                 // the client (canvas) size
usys::uaddr_t g_canvas_id = 0;             // the canvas view's texture: what a present names
picture::Window g_pic;                      // the window: the picture's view and its size
i32  g_ox = 0, g_oy = 0;                   // the picture's top-left in it (negative: cropped)
u32  g_clear = 0;                          // buffers to clear to black before drawing (bit b)
i32  g_shown = -1;                         // the buffer on screen
u32  g_queue[kBuffers] = {};               // presented, not yet seen, oldest first
u32  g_queued = 0;

// Input and state.
c64kbd::Keyboard g_kbd;                     // the PC's keys as the C64's
upadmap::Input*  g_controls = nullptr;      // the C64's own keys and its joysticks (game controls)
upadmap::Edges   g_edges;
constexpr int kRawKey = 0x80;              // chips's keyboard: 0x80 + a matrix key, as itself
bool g_paused = false;
bool g_quit = false;

// The program to load once BASIC is up.
u8*  g_prg = nullptr;
u32  g_prg_size = 0;
u32  g_boot = 0;                           // display frames since power-on, until it is loaded

// Measured.
u32 g_frames = 0, g_pictures = 0, g_drops = 0, g_extra = 0, g_skipped = 0, g_late = 0;
u64 g_emu_us = 0;
u32 g_emu_max = 0;
constexpr u32 kReportFrames = 600;        // the periodic line: every 10 s
u64 g_span_us = 0;                         // ...the emulation's time since the last one
u32 g_span_late = 0;

// ---------------------------------------------------------------------------
//  The picture
// ---------------------------------------------------------------------------
// The picture's place in a client of g_cw x g_ch: centred, 1:1 -- its left on
// a word, so rows go a word at a time.
void layout() {
    g_ox = (i32(g_cw) - i32(g_pw)) / 2;
    g_oy = (i32(g_ch) - i32(g_ph)) / 2;
    if (g_ox > 0) g_ox &= ~3;
    g_clear = (1u << kBuffers) - 1u;
}

bool busy(u32 b) {
    if (i32(b) == g_shown) return true;
    for (u32 i = 0; i < g_queued; ++i) if (g_queue[i] == b) return true;
    return false;
}

// A buffer to draw into: not on screen, not waiting to be. kBuffers if none -- which
// cannot be: a present replaces the one waiting (present()), so at most three are.
u32 free_buffer() {
    u32 b = 0;
    while (b < kBuffers && busy(b)) ++b;
    return b;
}

void on_shown(u32 b) {
    u32 k = 0;
    while (k < g_queued && g_queue[k] != b) ++k;
    if (k == g_queued) return;
    for (u32 j = k + 1; j < g_queued; ++j) g_queue[j - k - 1] = g_queue[j];
    g_queued -= k + 1;
    g_shown = i32(b);
}

// Presented as the LATEST: it replaces a picture still waiting (never seen: that buffer is
// ours again, the picture counted dropped), so a frame late or a burst of them shows the
// newest picture, not one older -- the least latency.
i32 present_latest(u32 b) {
    const i32 dropped = wm_present(g_win, b | usys::WM_PRESENT_LATEST, g_canvas_id);
    if (dropped <= 0) return dropped;
    u32 k = 0;
    for (u32 j = 0; j < g_queued; ++j)
        if (!(u32(dropped) & (1u << g_queue[j]))) g_queue[k++] = g_queue[j];
    g_drops += g_queued - k;
    g_queued = k;
    return 0;
}

void present(u32 b) {
    if (present_latest(b) < 0) { ++g_drops; return; }
    g_queue[g_queued++] = b;
}

// The VIC's picture, whole (its beam just went back to the top), into a free
// buffer and presented, replacing one still waiting (there is always one free).
void picture() {
    ++g_pictures;
    const u32 b = free_buffer();
    if (b == kBuffers) { ++g_drops; return; }
    u8* base = g_canvas + b * g_stride * g_ch;
    if (g_clear >> b & 1u) { memset(base, kBlack, g_stride * g_ch); g_clear &= ~(1u << b); }
    // The rows and columns of the picture the client shows.
    const u32 sx = g_ox < 0 ? u32(-g_ox) : 0u, sy = g_oy < 0 ? u32(-g_oy) : 0u;
    const u32 dx = g_ox > 0 ? u32(g_ox) : 0u, dy = g_oy > 0 ? u32(g_oy) : 0u;
    const u32 w = g_pw - sx < g_cw - dx ? g_pw - sx : g_cw - dx;
    const u32 h = g_ph - sy < g_ch - dy ? g_ph - sy : g_ch - dy;
    const u8* src = g_c64->fb + (g_py + sy) * kFbStride + g_px + sx;
    u8* dst = base + dy * g_stride + dx;
    for (u32 y = 0; y < h; ++y, src += kFbStride, dst += g_stride) memcpy(dst, src, w);
    present(b);
}

// ---------------------------------------------------------------------------
//  The sound
// ---------------------------------------------------------------------------
// n samples (null: silence) into the ring, as many as there is room for.
void sound_out(u32 n, const i16* from) {
    usys::AudioRing& h = g_snd.header();
    const u32 room = audio_space(&h, kRing);
    if (n > room) n = room;
    const u32 w = h.write;
    int16_t* const plane = g_snd.s16(0);
    for (u32 i = 0; i < n; ++i) plane[(w + i) % kRing] = from ? from[i] : i16(0);
    __atomic_store_n(&h.write, w + n, __ATOMIC_RELEASE);
}

// The SID's samples, C64H_SAMPLES at a time, as the machine makes them.
extern "C" void on_audio(const float* s, int n, void*) {
    i16 out[C64H_SAMPLES];
    if (n > int(C64H_SAMPLES)) n = int(C64H_SAMPLES);
    for (int i = 0; i < n; ++i) out[i] = c64h_sample(s[i]);
    sound_out(u32(n), out);
}

void controls_frame();                     // (Keys, below)

// ---------------------------------------------------------------------------
//  One display frame
// ---------------------------------------------------------------------------
void run_frame() {
    const Clock t0 = clock();
    // The program, once BASIC is up (or the boot has taken too long to wait for).
    if (g_prg && (c64h_ready(g_c64) || g_boot >= C64H_BOOT_FRAMES)) {
        const u32 at = u32(g_prg[0]) | u32(g_prg[1]) << 8;
        const int r = c64h_load_prg(g_c64, g_prg, g_prg_size);
        if (r == 1) Line().s("c64: loaded at $0801, RUN").out();
        else if (r == 0) Line().s("c64: loaded at $").x(at).s(": SYS ").d(at).s(" to start it").out();
        free(g_prg); g_prg = nullptr;
    }
    ++g_boot;
    // The game controls: the C64's keys pressed and let go, and the joysticks as they are.
    controls_frame();
    // The frame's ticks, a picture wherever the VIC finishes one.
    for (u32 left = C64H_TICKS; left;) {
        bool end = false;
        left -= c64h_run(g_c64, left, &end);
        if (!end) break;
        picture();
    }
    kbd_update(&g_c64->kbd, C64H_FRAME_US);
    ++g_frames;
    const u32 e = us_between(t0, clock());
    g_emu_us += e;
    g_span_us += e;
    if (e > g_emu_max) g_emu_max = e;
    if (g_frames % kReportFrames == 0) {
        Line().s("c64: ").d(g_frames).s(" frames: emulation ").d(u32(g_span_us / kReportFrames))
              .s(" us a frame of 16667, ").d(g_late - g_span_late).s(" display frames missed").out();
        g_span_us = 0; g_span_late = g_late;
    }
}

// ---------------------------------------------------------------------------
//  Keys
// ---------------------------------------------------------------------------

// A matrix key into chips's keyboard (its own keycode: kRawKey + the key).
void matrix(int m, bool down) {
    if (down) c64_key_down(g_c64, kRawKey + m); else c64_key_up(g_c64, kRawKey + m);
}

// Once a frame: each function pressed or let go -- a C64 key held while it is, RESTORE the NMI
// -- and each joystick as its functions are held.
void controls_frame() {
    if (!g_controls) return;
    g_controls->poll();
    g_edges.each(*g_controls, 0, [](u32 f, bool down) {
        const c64kbd::Function& fn = c64kbd::kFunctions[f];
        if (fn.m == c64kbd::kRestore) { if (down) c64_key_down(g_c64, C64_KEY_RESTORE); else c64_key_up(g_c64, C64_KEY_RESTORE); }
        else if (fn.m >= 0) g_kbd.press(c64kbd::Key{fn.m, fn.shift}, down, matrix);
    });
    u8 j[3] = {};
    for (u32 f = 0; f < c64kbd::kFunctionCount; ++f)
        if (c64kbd::kFunctions[f].port && g_controls->down(0, f)) j[c64kbd::kFunctions[f].port] |= c64kbd::kFunctions[f].joy;
    g_controls->end_frame();
    // (c64kbd's JOY_* bits are chips's C64_JOYSTICK_*: up, down, left, right, fire)
    c64_joystick(g_c64, j[1], j[2]);
}

void key(const usys::WmEvent& e) {
    if (g_pic.key(e)) return;                         // Ctrl+F11 / Ctrl+F12: the next whole size (picture.hpp)
    if (upadmap::dialog_key(e)) {                     // Ctrl+F2: the game controls' dialog
        if (g_controls && g_controls->open_dialog("Chips C64", nullptr, 0) <= 0) Line().s("c64: the controls dialog would not start").out();
        return;
    }
    if (g_controls) g_controls->key(e);
    const bool down = e.y & usys::KEY_PRESSED;
    const u8 code = u8(usys::key_usage(e.a));
    if (down && !(e.y & usys::KEY_REPEAT)) {
        if (e.x == usys::KEY_PAUSE) {
            g_paused = !g_paused;
            Line().s("c64: ").s(g_paused ? "paused" : "running").out();
            return;
        }
        if (e.x == usys::KEY_F12) {
            c64_reset(g_c64);
            Line().s("c64: reset").out();
            return;
        }
    }
    if (down && (e.y & usys::KEY_REPEAT)) return;     // the C64 repeats keys itself
    if (down && g_controls && g_controls->key_bound(0, code)) return;   // a function's key (controls_frame)
    g_kbd.key(code, down ? e.b : 0, (e.y & usys::MOD_SHIFT) != 0, down, matrix);
}

// Every key let go: losing the focus, or events lost.
void release_all() {
    g_kbd.release_all(matrix);
    if (g_controls) g_controls->all_up();
    g_edges.release(0, [](u32 f, bool) { if (c64kbd::kFunctions[f].m == c64kbd::kRestore) c64_key_up(g_c64, C64_KEY_RESTORE); });
}

// A display frame (or several, if a WM_EV_FRAME replaced an unread one).
u32  g_due = 0;
bool g_ticked = false;
u16  g_fc = 0;
void tick(u16 fc) {
    g_due += g_ticked ? u16(fc - g_fc) : 1u;
    g_fc = fc; g_ticked = true;
}

// Every event waiting; with `block`, sleeping first until there is one (the
// next WM_EV_FRAME at the latest).
void events(bool block) {
    usys::WmEvent ev[16];
    for (u32 flags = block ? usys::WM_WAIT_BLOCK : 0u;; flags = 0) {
        const i32 n = g_pic.wait(ev, 16, flags);   // (less the toolkit's: picture.hpp)
        if (n <= 0) return;
        for (i32 i = 0; i < n; ++i) {
            const usys::WmEvent& e = ev[i];
            switch (e.type) {
            case usys::WM_EV_KEY:   key(e); break;
            case usys::WM_EV_SHOWN: on_shown(u32(e.x)); break;
            case usys::WM_EV_FRAME: tick(u16(e.x)); break;
            case usys::WM_EV_RESIZED: g_pic.resized(e); break;
            case usys::WM_EV_CLOSE: g_quit = true; break;
            case usys::WM_EV_FOCUS: if (!e.a) release_all(); break;
            case usys::WM_EV_LOST:  release_all(); break;
            }
        }
        if (n < 16) return;
    }
}

// ---------------------------------------------------------------------------
//  Files
// ---------------------------------------------------------------------------
// The whole of the file at `path`, into the heap: its bytes, or null.
u8* slurp(const char* path, u32* size) {
    const i32 fd = open(ustr(path), usys::OPEN_RDONLY);
    if (fd < 0) return nullptr;
    const i64 n = lseek(fd, 0, usys::WHENCE_END);
    u8* data = nullptr;
    if (n > 0 && n < (1 << 20) && lseek(fd, 0, usys::WHENCE_SET) == 0) {
        data = static_cast<u8*>(malloc(u32(n)));
        if (data && read(fd, data, u32(n)) != i32(n)) { free(data); data = nullptr; }
    }
    close(fd);
    *size = data ? u32(n) : 0u;
    return data;
}

bool has_slash(const char* s) { for (; *s; ++s) if (*s == '/') return true; return false; }
bool ends_with(const char* s, const char* t) {
    const u32 n = u::strlen(s), m = u::strlen(t);
    if (m > n) return false;
    for (u32 i = 0; i < m; ++i) {
        char a = s[n - m + i];
        if (a >= 'A' && a <= 'Z') a = char(a - 'A' + 'a');
        if (a != t[i]) return false;
    }
    return true;
}
void cat(char* d, u32 cap, const char* a, const char* b = "", const char* c = "") {
    u32 n = 0;
    for (const char* s : { a, b, c }) while (*s && n + 1 < cap) d[n++] = *s++;
    d[n] = 0;
}
// `dir` and `name` as one path, one '/' between them.
void join(char* d, u32 cap, const char* dir, const char* name, const char* ext = "") {
    const u32 n = u::strlen(dir);
    cat(d, cap, dir, n && dir[n - 1] == '/' ? "" : "/", name);
    cat(d + u::strlen(d), cap - u::strlen(d), ext);
}

ucfg::Cfg g_config;                         // /sd/config/ChipsC64/app[.base].cfg

// Each of the settings' `key` folders in turn -- with none (a card the base
// settings have not reached), `deflt`'s two -- until `look` finds something.
template <class F> void each_folder(const char* key, const char* d1, const char* d2, F&& look) {
    if (g_config.each(key, [&](const char* dir, u32) { look(dir); }) == 0) { look(d1); look(d2); }
}

// One of the three ROMs: the first of `names` of `size` bytes in a `roms` folder.
u8* load_rom(const char* const* names, u32 size, const char* what) {
    u8* found = nullptr;
    each_folder("roms", "/net/data/roms/c64/", "/sd/data/roms/c64/", [&](const char* dir) {
        for (const char* const* n = names; *n && !found; ++n) {
            char path[kPath];
            join(path, kPath, dir, *n);
            u32 got = 0;
            u8* d = slurp(path, &got);
            if (d && got == size) found = d;
            else free(d);
        }
    });
    if (!found) Line().s("c64: no ").s(what).s(" ROM (").d(size).s(" bytes) in the settings' roms folders").out();
    return found;
}

// The program `arg` names: a path as given, or a bare name (NAME or NAME.prg)
// in each `prg` folder of the settings in turn. Its path into `path`.
u8* load_prg(const char* arg, char* path, u32* size) {
    if (has_slash(arg)) { cat(path, kPath, arg); return slurp(path, size); }
    u8* found = nullptr;
    each_folder("prg", "/net/data/assets/c64/", "/sd/data/assets/c64/", [&](const char* dir) {
        if (found) return;
        join(path, kPath, dir, arg);
        found = slurp(path, size);
        if (!found && !ends_with(arg, ".prg")) { join(path, kPath, dir, arg, ".prg"); found = slurp(path, size); }
    });
    if (!found) { cat(path, kPath, arg); found = slurp(path, size); }
    return found;
}

// ---------------------------------------------------------------------------
//  Setting up
// ---------------------------------------------------------------------------
bool open_window(const char* title, const ucfg::State& state, const Args& args) {
    usys::WmCreate req{};
    // The picture: the machine's own size (--no-border: its screen alone), a canvas view the window
    // manager draws at the window's size (apps/common/picture.hpp).
    if (picture::no_border(args)) { g_px = 32; g_py = 36; g_pw = 320; g_ph = 200; }
    req.bg = 0xFF000000u;                                           // the filler: the bars while it is resized
    req.flags = usys::WM_FRAME_EVENTS;
    if (!picture::no_border(args)) g_pic.crop(16, 20, 352, 232);        // what a TV shows: the screen (32, 36) and 16 px of border round it
    if (!g_pic.open(req, g_pw, g_ph, state, args, "c64")) return false;
    g_win = g_pic.win;
    usys::WmCanvas cq{};
    cq.w = g_pw; cq.h = g_ph; cq.flags = usys::WM_INDEXED8; cq.buffers = kBuffers;
    if (!g_pic.canvas(cq, "c64")) return false;
    g_canvas = reinterpret_cast<u8*>(uintptr_t(cq.canvas));
    g_canvas_id = cq.canvas;
    g_stride = cq.stride;
    g_cw = g_pw; g_ch = g_ph;
    layout();
    u32* pal = reinterpret_cast<u32*>(uintptr_t(cq.palette));
    const u32* vic = c64h_palette();
    for (u32 i = 0; i < 256; ++i) pal[i] = i < 16 ? vic[i] : 0xFF000000u;
    g_pic.title(title);                    // shaped in the theme's UI font (ui.lib)
    memset(g_canvas, kBlack, g_stride * g_ch);
    g_clear &= ~1u;
    present(0);
    wm_present(g_win);                                              // and the window
    return true;
}

bool open_sound() {
    u::audio::Stream::Config sc;
    sc.channels = 1; sc.sample = u::audio::Sample::S16; sc.samples = kRing;
    const i32 e = g_snd.open(sc);
    g_per = g_snd.per_frame();
    if (e < 0) { Line().s("c64: no sound: ").d(e).out(); return false; }
    if (g_per != 800) Line().s("c64: the mixer takes ").d(g_per).s(" samples a frame, not 800").out();
    return true;
}

void report(u32 underruns) {
    const u32 frames = g_frames ? g_frames : 1u;
    Line().s("c64: ").d(g_frames).s(" display frames, ").d(g_pictures).s(" pictures, ").d(g_drops)
          .s(" dropped, ").d(underruns).s(" audio underruns").out();
    Line().s("c64: pacing: ").d(g_extra).s(" frames added, ").d(g_skipped).s(" let go (the ring's guard), ")
          .d(g_late).s(" display frames missed").out();
    Line().s("c64: emulation ").d(u32(g_emu_us / frames)).s(" us a display frame (max ").d(g_emu_max).s(")").out();
}

}  // namespace

int umain(const Args& args) {
    g_config = ucfg::load_cfg(args);
    ucfg::State* state = new ucfg::State(args);
    char mode[16] = {};
    if (g_config.get("keyboard", mode, sizeof mode) && ustr(mode) == ustr("positions")) g_kbd.mode = c64kbd::Keyboard::Positions;

    u8* basic = load_rom(c64h_basic_names, 0x2000, "BASIC");
    u8* kernal = load_rom(c64h_kernal_names, 0x2000, "KERNAL");
    u8* chars = load_rom(c64h_chargen_names, 0x1000, "character");
    if (!basic || !kernal || !chars) return 1;

    static char path[kPath];
    char arg[kPath] = {};
    if (const u32 i = picture::plain(args)) args[i].copy_to(arg, kPath - 1);
    if (arg[0]) {
        g_prg = load_prg(arg, path, &g_prg_size);
        if (!g_prg || g_prg_size < 3) { Line().s("c64: no such program: ").s(arg).out(); return 1; }
        Line().s("c64: ").s(path).s(" (").d(g_prg_size).s(" bytes), loaded once BASIC is up").out();
    }

    g_c64 = static_cast<c64_t*>(aligned_alloc(64, sizeof(c64_t)));
    if (!g_c64) { Line().s("c64: out of memory").out(); return 1; }
    c64h_init(g_c64, basic, kernal, chars, on_audio, nullptr);
    free(basic); free(kernal); free(chars);           // c64_init keeps its own copies
    // The matrix's 64 keys as keys of chips's keyboard (c64keyboard.hpp's: kRawKey + row * 8 + column).
    for (int m = 0; m < 64; ++m) kbd_register_key(&g_c64->kbd, kRawKey + m, m & 7, m >> 3, 0);
    {
        // The game controls: controls.cfg beside the settings, over its base (upadmap).
        static char name[96], cpath[kPath];
        static const char* names[c64kbd::kFunctionCount];
        for (u32 f = 0; f < c64kbd::kFunctionCount; ++f) names[f] = c64kbd::kFunctions[f].name;
        ucfg::app_name(args, name, sizeof name);
        cat(cpath, kPath, "/sd/config/", name, "/controls.cfg");
        g_controls = new upadmap::Input();
        g_controls->begin(cpath, names, c64kbd::kFunctionCount, 1);
        if (!g_controls->load()) Line().s("c64: controls: neither ").s(cpath).s(" nor its .base.cfg").out();
    }
    Line().s("c64: keyboard by ").s(g_kbd.mode == c64kbd::Keyboard::Positions ? "positions" : "characters").out();
    // Where it runs: a fault's pc, or rv32emu --profile's, minus this is an
    // address in user/c64.elf (emu/tools/emu-profile).
    Line().s("c64: image at ").x(u32(uintptr_t(__image_start))).out();

    // The title: the program's name without its folder or ".prg"; else "Chips C64".
    char title[usys::kTitleMax] = "Chips C64";
    if (arg[0]) {
        const char* name = path;
        for (const char* s = path; *s; ++s) if (*s == '/') name = s + 1;
        const u32 end = ends_with(name, ".prg") ? u::strlen(name) - 4 : u::strlen(name);
        u32 n = 0;
        for (u32 i = 0; i < end && n + 1 < sizeof title; ++i) title[n++] = name[i];
        title[n] = 0;
    }
    if (!open_window(title, *state, args)) return 1;
    if (!open_sound()) { wm_destroy(g_win); return 1; }

    usys::AudioRing& h = g_snd.header();
    sound_out(kLead * g_per, nullptr);                // the lead: kLead frames of silence
    while (!g_quit) {
        events(true);
        if (g_due > kCatchUpMax) { g_late += g_due - kCatchUpMax; g_due = kCatchUpMax; }
        // The guard: the ring's level, as the mixer has left it.
        audio_space(&h, kRing);
        const u32 ahead = h.write - __atomic_load_n(&h.read, __ATOMIC_ACQUIRE);
        if (g_due && ahead > kHigh * g_per) { --g_due; ++g_skipped; }
        else if (ahead < kLow * g_per) { ++g_due; ++g_extra; }
        for (; g_due && !g_quit; --g_due) {
            if (g_paused) { sound_out(g_per, nullptr); continue; }   // the stream fed silence, not starved
            run_frame();
        }
    }

    const u32 underruns = g_snd.header().underruns;
    g_snd.close();
    g_pic.save(*state);                               // where it was and how big, for next time
    report(underruns);
    wm_destroy(g_win);
    return 0;
}

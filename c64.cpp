// c64 -- C64.app: a Commodore 64 (PAL) in a window.
//
//   C64                       BASIC's READY prompt
//   C64 GAME.prg              the program loaded, and RUN if it is BASIC
//   launch C64 GAME.prg       (the terminal: a word that is a program runs it)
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
// THE SETTINGS, /sd/config/C64/app.cfg over app.base.cfg (ucfg):
//
//   roms = /sd/data/roms/c64/   where the three ROMs are; one line a folder, in order
//   prg = /sd/data/assets/c64/  where a bare program name is looked for; likewise
//   joystick = 2                the port the keyboard's joystick is in: 1, 2, or 0 (none)
//
// THE CLOCK. A display frame (60 Hz) is exactly 16400 machine ticks, which make
// exactly 800 samples -- what the audio service takes a display frame -- so the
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
// THE KEYBOARD types what the keys say: a character goes to the C64 as that
// character, so a layout's own symbols land where the C64 has them (the
// machine's own shift is added where it needs one). Letters are swapped in
// case, as on every PC-hosted C64: unshifted they type the C64's capitals,
// shifted its graphics. And:
//
//   Esc            RUN/STOP (Shift: RUN)   Tab, Ctrl     CTRL
//   Backspace      DEL (Shift: INST)       Alt, Win      C= (the Commodore key)
//   Home           HOME (Shift: CLR)       Page Up       RESTORE
//   arrows         the cursor keys         F1..F8        F1..F8
//   F9             the keyboard joystick on or off (it starts off)
//   F12            reset                   Pause         pause
//
// With the joystick on, the arrows are the stick and Space, Right Ctrl and
// Right Alt its fire button, in the port `joystick` says. A key's release goes
// to the key its press went to (a release carries no character), and a tap
// between two frames is held long enough for the machine to see it (chips's
// keyboard keeps a key down a frame at least).
//
// Every 10 s it says what a display frame's emulation took, against the 16667
// us a display frame has; on closing, what it measured: display frames,
// pictures, pictures the window manager was not ready for (dropped), audio
// underruns, and the emulation's time.
#include "libu.hpp"
#include "magnify.hpp"
#include "ucfg.hpp"
#include "hirav/core.h"
#include "hirav/roms.h"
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
constexpr u32 kBuffers = 3;
constexpr u32 kLead = 3;                  // frames of sound ahead of the mixer, put there at open
constexpr u32 kLow = 1, kHigh = 5;        // the guard: past these, a frame more or less
constexpr u32 kCatchUpMax = 4;            // display frames run at one wake, at most
constexpr u32 kRing = 4096;               // samples (mono): over 5 frames
constexpr u32 kPath = 256;
constexpr u8  kBlack = 0;                 // the VIC's colour 0

struct alignas(16) AudioBuf {
    usys::AudioRing h;
    i16 s[kRing];
};

c64_t*    g_c64 = nullptr;
AudioBuf* g_abuf = nullptr;
i32       g_stream = -1;
u32       g_per = 0;

// The window.
i32  g_win = -1;
u8*  g_canvas = nullptr;
u32  g_stride = 0;
u32  g_px = 0, g_py = 0, g_pw = kW, g_ph = kH;  // the part of the picture shown (--no-border: the screen)
u32  g_cw = kW, g_ch = kH;                 // the client (canvas) size
u32  g_canvas_id = 0;                      // after a resize: the canvas to present (WM_EV_RESIZED's a)
i32  g_ox = 0, g_oy = 0;                   // the picture's top-left in it (negative: cropped)
u32  g_clear = 0;                          // buffers to clear to black before drawing (bit b)
i32  g_shown = -1;                         // the buffer on screen
u32  g_queue[kBuffers] = {};               // presented, not yet seen, oldest first
u32  g_queued = 0;

// Input and state.
u8   g_joy = 0;                            // C64_JOYSTICK_* held
u8   g_joy_taps = 0;                       // ...pressed since the last frame: held for it
bool g_joy_on = false;                     // F9: the arrows and fire are the joystick
u32  g_joy_port = 2;                       // the settings' joystick: 1, 2 or 0
int  g_sent[0x100];                        // by key (its usage): the C64 key a press sent, 0 if none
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

// A buffer to draw into: not on screen, not waiting to be, and room in the
// queue for its present. kBuffers if none.
u32 free_buffer() {
    if (g_queued >= kBuffers - 1) return kBuffers;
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

void present(u32 b) {
    if (wm_present(g_win, b, g_canvas_id) < 0) { ++g_drops; return; }
    g_queue[g_queued++] = b;
}

// The VIC's picture, whole (its beam just went back to the top), into a free
// buffer and presented. None free: this picture is dropped -- the next is 20 ms
// away.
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
    usys::AudioRing& h = g_abuf->h;
    const u32 room = audio_space(&h, kRing);
    if (n > room) n = room;
    const u32 w = h.write;
    for (u32 i = 0; i < n; ++i) g_abuf->s[(w + i) % kRing] = from ? from[i] : i16(0);
    __atomic_store_n(&h.write, w + n, __ATOMIC_RELEASE);
}

// The SID's samples, C64H_SAMPLES at a time, as the machine makes them.
extern "C" void on_audio(const float* s, int n, void*) {
    i16 out[C64H_SAMPLES];
    if (n > int(C64H_SAMPLES)) n = int(C64H_SAMPLES);
    for (int i = 0; i < n; ++i) out[i] = c64h_sample(s[i]);
    sound_out(u32(n), out);
}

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
    // The joystick: what is held, and what was tapped since the last frame.
    const u8 j = g_joy_on ? u8(g_joy | g_joy_taps) : u8(0);
    g_joy_taps = 0;
    c64_joystick(g_c64, g_joy_port == 1 ? j : u8(0), g_joy_port == 2 ? j : u8(0));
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

// The joystick bit a key is, with the joystick on; 0 if none.
u8 stick_of(const usys::WmEvent& e) {
    switch (e.x) {
    case usys::KEY_ARROW_UP:    return C64_JOYSTICK_UP;
    case usys::KEY_ARROW_DOWN:  return C64_JOYSTICK_DOWN;
    case usys::KEY_ARROW_LEFT:  return C64_JOYSTICK_LEFT;
    case usys::KEY_ARROW_RIGHT: return C64_JOYSTICK_RIGHT;
    case usys::KEY_RCTRL: case usys::KEY_RALT: return C64_JOYSTICK_BTN;
    }
    if (e.x == 0 && usys::key_usage(e.a) == usys::HID_KEY_SPACE) return C64_JOYSTICK_BTN;
    return 0;
}

// The C64 key a press is (c64.h's C64_KEY_*, or a character its keyboard has);
// 0 if none.
int c64_key_of(const usys::WmEvent& e) {
    const bool shift = e.y & usys::MOD_SHIFT;
    switch (e.x) {
    case usys::KEY_ESCAPE:      return shift ? C64_KEY_RUN : C64_KEY_STOP;
    case usys::KEY_ENTER:       return C64_KEY_RETURN;
    case usys::KEY_BACKSPACE:   return shift ? C64_KEY_INST : C64_KEY_DEL;
    case usys::KEY_INSERT:      return C64_KEY_INST;
    case usys::KEY_DELETE:      return C64_KEY_DEL;
    case usys::KEY_HOME:        return shift ? C64_KEY_CLR : C64_KEY_HOME;
    case usys::KEY_PAGEUP:      return C64_KEY_RESTORE;
    case usys::KEY_ARROW_UP:    return C64_KEY_CSRUP;
    case usys::KEY_ARROW_DOWN:  return C64_KEY_CSRDOWN;
    case usys::KEY_ARROW_LEFT:  return C64_KEY_CSRLEFT;
    case usys::KEY_ARROW_RIGHT: return C64_KEY_CSRRIGHT;
    case usys::KEY_TAB: case usys::KEY_LCTRL: case usys::KEY_RCTRL: return C64_KEY_CTRL;
    case usys::KEY_LALT: case usys::KEY_RALT: case usys::KEY_LGUI: case usys::KEY_RGUI: return C64_KEY_CBM;
    case usys::KEY_F1: return C64_KEY_F1;  case usys::KEY_F2: return C64_KEY_F2;
    case usys::KEY_F3: return C64_KEY_F3;  case usys::KEY_F4: return C64_KEY_F4;
    case usys::KEY_F5: return C64_KEY_F5;  case usys::KEY_F6: return C64_KEY_F6;
    case usys::KEY_F7: return C64_KEY_F7;  case usys::KEY_F8: return C64_KEY_F8;
    }
    u32 c = e.b;
    if (c == ' ') return C64_KEY_SPACE;
    if (c >= 'a' && c <= 'z') return int(c - 'a' + 'A');          // the C64's capitals, unshifted
    if (c >= 'A' && c <= 'Z') return int(c - 'A' + 'a');          // ...and its graphics, shifted
    if (c == '`') return C64_KEY_LEFT;                              // the left-arrow key, where ` is
    if (c == '\\') return '~';                                      // the pound sign, where \ is
    if (c > 0x20 && c < 0x7F) return int(c);                        // a symbol: where the C64 has it
    return 0;
}

void key(const usys::WmEvent& e) {
    const bool down = e.y & usys::KEY_PRESSED;
    const u32 code = usys::key_usage(e.a);
    if (g_joy_on) {
        if (const u8 bit = stick_of(e)) {
            if (down) { g_joy |= bit; g_joy_taps |= bit; } else g_joy &= u8(~bit);
            return;
        }
    }
    if (!down) {                                       // to the key its press went to
        if (g_sent[code]) { c64_key_up(g_c64, g_sent[code]); g_sent[code] = 0; }
        return;
    }
    if (e.y & usys::KEY_REPEAT) return;                // the C64 repeats keys itself
    if (e.x == usys::KEY_PAUSE) {
        g_paused = !g_paused;
        Line().s("c64: ").s(g_paused ? "paused" : "running").out();
        return;
    }
    if (e.x == usys::KEY_F9) {
        g_joy_on = !g_joy_on;
        g_joy = g_joy_taps = 0;
        Line().s("c64: keyboard joystick ").s(g_joy_on ? "on, port " : "off").d(g_joy_on ? i32(g_joy_port) : 0).out();
        return;
    }
    if (e.x == usys::KEY_F12) {
        c64_reset(g_c64);
        Line().s("c64: reset").out();
        return;
    }
    if (const int k = c64_key_of(e)) {
        if (g_sent[code]) c64_key_up(g_c64, g_sent[code]);
        c64_key_down(g_c64, k);
        g_sent[code] = k;
    }
}

// Every key let go: losing the focus, or events lost.
void release_all() {
    for (u32 i = 0; i < 0x100; ++i) if (g_sent[i]) { c64_key_up(g_c64, g_sent[i]); g_sent[i] = 0; }
    g_joy = g_joy_taps = 0;
}

// A new canvas (WM_EV_RESIZED): drawn from the next picture on, cleared to
// black around it. The old canvas's buffers are the window manager's to
// retire; what was queued on it is forgotten.
void resized(const usys::WmEvent& e) {
    g_canvas = reinterpret_cast<u8*>(uintptr_t(e.a));
    g_canvas_id = e.a;
    g_stride = e.b & ~usys::WM_RESIZE_DONE;
    g_cw = u32(e.x); g_ch = u32(e.y);
    layout();
    g_queued = 0; g_shown = -1;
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
        const i32 n = wm_wait(ev, 16, flags);
        if (n <= 0) return;
        for (i32 i = 0; i < n; ++i) {
            const usys::WmEvent& e = ev[i];
            switch (e.type) {
            case usys::WM_EV_KEY:   key(e); break;
            case usys::WM_EV_SHOWN: on_shown(u32(e.x)); break;
            case usys::WM_EV_FRAME: tick(u16(e.x)); break;
            case usys::WM_EV_RESIZED: resized(e); break;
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

ucfg::Cfg g_config;                         // /sd/config/C64/app[.base].cfg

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
    usys::WmGeometry geo{};
    const bool have_geo = wm_geometry(-1, &geo) == 0;
    // 2x unless --1x .. --4x, cut to what the screen holds (apps/common/magnify.hpp)
    if (magnify::no_border(args)) { g_px = 32; g_py = 36; g_pw = 320; g_ph = 200; }
    const u32 mag = magnify::choose(args, g_pw, g_ph, 2, have_geo ? &geo : nullptr);
    req.w = g_pw; req.h = g_ph;
    req.bg = 0xFF000000u;
    req.flags = usys::WM_INDEXED8 | usys::WM_FRAME_EVENTS | magnify::flag(mag);
    req.buffers = kBuffers;
    if (have_geo) {
        // Where it was (state.cfg), fitted to this screen; the first time, centred.
        ui::fit::Place p{-1, -1, i32(g_pw * mag), i32(g_ph * mag)};      // the window: magnified
        state.get("main.x", p.x); state.get("main.y", p.y);
        if (p.x < 0 && p.y < 0) {
            p.x = (geo.screen_w - (p.w + geo.left + geo.right)) / 2;
            p.y = (geo.screen_h - (p.h + geo.top + geo.bottom)) / 2;
        }
        p = ui::fit::window(p, ui::fit::Screen{geo.screen_w, geo.screen_h, geo.left, geo.top, geo.right, geo.bottom});
        req.x = p.x; req.y = p.y;                                    // the canvas stays g_pw x g_ph
    } else {
        req.flags |= usys::WM_PLACE_AUTO;
    }
    g_win = wm_create(&req);
    if (g_win < 0) { Line().s("c64: no window: ").d(g_win).out(); return false; }
    g_canvas = reinterpret_cast<u8*>(uintptr_t(req.canvas));
    g_stride = req.stride;
    g_cw = req.w; g_ch = req.h;
    layout();
    u32* pal = reinterpret_cast<u32*>(uintptr_t(req.palette));
    const u32* vic = c64h_palette();
    for (u32 i = 0; i < 256; ++i) pal[i] = i < 16 ? vic[i] : 0xFF000000u;
    wm_title(g_win, ustr(title));
    memset(g_canvas, kBlack, g_stride * g_ch);
    g_clear &= ~1u;
    present(0);
    return true;
}

bool open_sound() {
    g_abuf = static_cast<AudioBuf*>(aligned_alloc(16, sizeof(AudioBuf)));
    if (!g_abuf) return false;
    g_abuf->h = usys::AudioRing{};
    usys::AudioOpen ao{};
    ao.ring = uintptr_t(g_abuf);
    ao.samples = kRing;
    ao.channels = 1;
    ao.volume = usys::AUDIO_UNITY;
    ao.pan = 0;
    g_stream = audio_open(&ao);
    g_per = ao.per_frame;
    if (g_stream < 0) { Line().s("c64: no sound: ").d(g_stream).out(); return false; }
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
    char port[8] = {};
    if (g_config.get("joystick", port, sizeof port) && port[0] >= '0' && port[0] <= '2' && !port[1])
        g_joy_port = u32(port[0] - '0');

    u8* basic = load_rom(c64h_basic_names, 0x2000, "BASIC");
    u8* kernal = load_rom(c64h_kernal_names, 0x2000, "KERNAL");
    u8* chars = load_rom(c64h_chargen_names, 0x1000, "character");
    if (!basic || !kernal || !chars) return 1;

    static char path[kPath];
    char arg[kPath] = {};
    if (const u32 i = magnify::plain(args)) args[i].copy_to(arg, kPath - 1);
    if (arg[0]) {
        g_prg = load_prg(arg, path, &g_prg_size);
        if (!g_prg || g_prg_size < 3) { Line().s("c64: no such program: ").s(arg).out(); return 1; }
        Line().s("c64: ").s(path).s(" (").d(g_prg_size).s(" bytes), loaded once BASIC is up").out();
    }

    g_c64 = static_cast<c64_t*>(aligned_alloc(64, sizeof(c64_t)));
    if (!g_c64) { Line().s("c64: out of memory").out(); return 1; }
    c64h_init(g_c64, basic, kernal, chars, on_audio, nullptr);
    free(basic); free(kernal); free(chars);           // c64_init keeps its own copies
    // Where it runs: a fault's pc, or rv32emu --profile's, minus this is an
    // address in user/c64.elf (emu/tools/emu-profile).
    Line().s("c64: image at ").x(u32(uintptr_t(__image_start))).out();

    // The title: the program's name without its folder or ".prg"; else "C64".
    char title[usys::kTitleMax] = "C64";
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

    usys::AudioRing& h = g_abuf->h;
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

    const u32 underruns = g_abuf->h.underruns;
    audio_close(g_stream);
    usys::WmGeometry geo{};                           // where it was, for next time
    if (wm_geometry(g_win, &geo) == 0) {
        state->set("main.x", geo.x); state->set("main.y", geo.y);
        state->save();
    }
    report(underruns);
    wm_destroy(g_win);
    return 0;
}

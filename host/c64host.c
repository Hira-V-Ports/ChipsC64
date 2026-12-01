// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// c64host.c -- the C64 core (ChipsC64/chips/, hirav/core.c) on the host, run
// as the app runs it (Hira-V; not part of chips): 16400 ticks a display frame,
// sound at 48 kHz, a picture whenever the VIC's beam goes back to the top. The
// reference the app is held to.
//
//   c64host ROMDIR FRAMES [PROG.prg|-] [OUT] [TYPE]
//
// ROMDIR holds basic, kernal and chargen (any of the names hirav/roms.h knows).
// FRAMES display frames are run; a PROG is loaded (and RUN, if it loads at
// $0801) once BASIC is up (c64h_ready), as the app does. Written to OUT (default c64host):
// OUT.ppm, the last picture (392 x 272), OUT.raw, every sample (mono s16le,
// 48 kHz), and on stdout one line a picture, its display frame and a hash.
// TYPE, if given, is typed once BASIC is up (after the program, if there is
// one): a key down for 2 display frames, up for 2, as the app sends keys --
// between runs -- with '|' for RETURN.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core.h"
#include "roms.h"

static int16_t g_samples[1 << 22];
static uint32_t g_nsamples = 0;

static void audio_cb(const float* s, int n, void* user) {
    (void)user;
    for (int i = 0; i < n && g_nsamples < sizeof g_samples / sizeof g_samples[0]; ++i)
        g_samples[g_nsamples++] = c64h_sample(s[i]);
}

static uint8_t* slurp(const char* path, size_t* size) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* d = malloc(n > 0 ? (size_t)n : 1);
    if (d && fread(d, 1, (size_t)n, f) != (size_t)n) { free(d); d = NULL; }
    fclose(f);
    *size = d ? (size_t)n : 0;
    return d;
}

static uint8_t* rom(const char* dir, const char* const* names, size_t want) {
    char path[1024];
    for (; *names; ++names) {
        snprintf(path, sizeof path, "%s/%s", dir, *names);
        size_t n = 0;
        uint8_t* d = slurp(path, &n);
        if (d && n == want) return d;
        free(d);
    }
    fprintf(stderr, "c64host: no %s in %s\n", names[-1], dir);
    exit(1);
}

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: c64host ROMDIR FRAMES [PROG.prg] [OUT]\n"); return 2; }
    const char* dir = argv[1];
    const unsigned frames = (unsigned)atoi(argv[2]);
    const char* prog = argc > 3 && strcmp(argv[3], "-") ? argv[3] : NULL;
    const char* out = argc > 4 ? argv[4] : "c64host";
    const char* type = argc > 5 ? argv[5] : NULL;
    unsigned type_from = 0;
    uint8_t* basic = rom(dir, c64h_basic_names, 0x2000);
    uint8_t* kernal = rom(dir, c64h_kernal_names, 0x2000);
    uint8_t* chars = rom(dir, c64h_chargen_names, 0x1000);
    size_t prog_n = 0;
    uint8_t* prog_d = prog ? slurp(prog, &prog_n) : NULL;
    if (prog && !prog_d) { fprintf(stderr, "c64host: no %s\n", prog); return 1; }

    static c64_t sys;
    c64h_init(&sys, basic, kernal, chars, audio_cb, NULL);
    static uint8_t pic[C64H_W * C64H_H];
    unsigned pictures = 0;
    for (unsigned f = 0; f < frames; ++f) {
        if (prog_d && (c64h_ready(&sys) || f == C64H_BOOT_FRAMES)) {
            const int r = c64h_load_prg(&sys, prog_d, prog_n);
            printf("load: %s at $%04x%s, display frame %u\n", prog, (unsigned)(prog_d[0] | prog_d[1] << 8),
                   r == 1 ? ", RUN" : "", f);
            free(prog_d); prog_d = NULL;
        }
        if (type && !type_from && !prog_d && (c64h_ready(&sys) || f == C64H_BOOT_FRAMES)) {
            type_from = f + 30;
        }
        if (type && type_from && f >= type_from) {
            const unsigned k = (f - type_from) / 4, phase = (f - type_from) % 4;
            if (k < strlen(type)) {
                const int key = type[k] == '|' ? C64_KEY_RETURN : type[k];
                if (phase == 0) c64_key_down(&sys, key);
                if (phase == 2) c64_key_up(&sys, key);
            }
        }
        uint32_t left = C64H_TICKS;
        while (left) {
            bool end = false;
            left -= c64h_run(&sys, left, &end);
            if (!end) break;
            for (unsigned y = 0; y < C64H_H; ++y) memcpy(pic + y * C64H_W, sys.fb + y * M6569_FRAMEBUFFER_WIDTH, C64H_W);
            uint32_t h = 2166136261u;
            for (unsigned i = 0; i < sizeof pic; ++i) h = (h ^ pic[i]) * 16777619u;
            printf("pic %u frame %u %08x\n", pictures++, f, h);
        }
        kbd_update(&sys.kbd, C64H_FRAME_US);
    }
    if (getenv("C64HOST_SCREEN")) {   // the text screen ($0400), as screen codes -> ASCII-ish
        for (int row = 0; row < 25; row++) {
            char line[41];
            for (int col = 0; col < 40; col++) {
                const uint8_t c = sys.ram[0x0400 + row * 40 + col] & 0x7F;
                line[col] = c == 0x20 ? ' ' : c < 0x20 ? (char)('@' + c) : (char)c;
            }
            line[40] = 0;
            for (int i = 39; i >= 0 && line[i] == ' '; i--) line[i] = 0;
            if (line[0]) printf("screen %2d |%s\n", row, line);
        }
    }
    char path[1024];
    snprintf(path, sizeof path, "%s.ppm", out);
    FILE* p = fopen(path, "wb");
    fprintf(p, "P6\n%d %d\n255\n", C64H_W, C64H_H);
    const uint32_t* pal = c64h_palette();
    for (unsigned i = 0; i < sizeof pic; ++i) {
        const uint32_t c = pal[pic[i] & 15];
        const uint8_t rgb[3] = { (uint8_t)c, (uint8_t)(c >> 8), (uint8_t)(c >> 16) };
        fwrite(rgb, 1, 3, p);
    }
    fclose(p);
    snprintf(path, sizeof path, "%s.raw", out);
    FILE* r = fopen(path, "wb");
    fwrite(g_samples, 2, g_nsamples, r);
    fclose(r);
    printf("samples %u (%u frames x 800 = %u)\n", g_nsamples, frames, frames * 800);
    return 0;
}

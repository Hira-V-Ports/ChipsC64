// compat.c -- what the C64 core (hirav/core.c) calls that libu does not supply
// (Hira-V; not part of chips). The core needs memcpy and memset, which libu
// has, and 64-bit division (clk.h's microseconds-to-ticks): libgcc's reads a
// table (__clz_tab) by ABSOLUTE address, which hvlink refuses in a module the
// loader moves (QuickNES/hirav/compat.cpp, zar.lib: the same). Only
// c64_exec's conversion divides this wide, and the app does not call it, so
// shift and subtract is plenty, with the hardware's 32-bit divide when both
// halves fit.
unsigned long long __udivdi3(unsigned long long n, unsigned long long d) {
    if (!d) return ~0ull;
    if (!(n >> 32) && !(d >> 32)) return (unsigned)n / (unsigned)d;
    unsigned long long q = 0, r = 0;
    for (int i = 63; i >= 0; --i) {
        r = (r << 1) | ((n >> i) & 1u);
        if (r >= d) { r -= d; q |= 1ull << i; }
    }
    return q;
}

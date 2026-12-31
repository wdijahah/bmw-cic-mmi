/*
 * kernels: run the shim's picture conversion kernels of two blobs on the same random input; the outputs must agree,
 * the cycles are printed. usage: kernels DIR_A DIR_B [N]      (N: an interrupt about every N cycles ; one is the TI blob: it is the reference)
 */
#include "blob.h"
#include <random>
struct Side { Sim m; std::map<std::string, u32> s; };
static Side A, B; static int bad;

template <class F> static void both(const char *name, double unit, const char *per, u32 out, u32 n, F f)
{
    u64 c[2]; int i = 0;
    for (Side *s : {&A, &B}) { S = s->s; u64 c0 = s->m.cyc; f(s->m); c[i++] = s->m.cyc - c0; }
    bool ok = !memcmp(A.m.p(out, n), B.m.p(out, n), n); bad += !ok;
    printf("%-34s %s  %8.2f %8.2f cycles/%s  x%.1f\n", name, ok ? "same" : "DIFFERENT", (double)c[0] / unit, (double)c[1] / unit, per, (double)c[1] / (double)c[0]);
}

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: kernels DIR_A DIR_B\n"); return 1; }
    for (int i = 0; i < 2; i++) { Side &s = i ? B : A; S.clear(); load(s.m, argv[1 + i]); s.s = S; s.m.host = [](Sim &m, u32 pc) { m.r[4] = 0; return pc >= 0x81900000u && pc < 0x82000000u; }; s.m.call(sym("blob_init"), {}); }
    if (argc > 3) A.m.irq = B.m.irq = (u32)atoi(argv[3]);
    const u32 Y = 0x80200000u, UV = 0x80300000u, D = 0x80400000u, T = 0x80500000u, SUM = 0x80600000u; const u32 w = 800, h = 32;
    std::mt19937 g(1); for (u32 i = 0; i < 0x200000; i += 4) { u32 v = g(); *(u32 *)A.m.p(Y + i, 4) = v; *(u32 *)B.m.p(Y + i, 4) = v; }
    char nm[80];
    for (int full = 0; full < 2; full++) for (int m709 = 0; m709 < 2; m709++) for (int lim = 0; lim < 2; lim++) {
        snprintf(nm, sizeof nm, "yuvpack_rows full=%d 709=%d lim=%d", full, m709, lim);
        both(nm, w * h, "pixel", D, w * h * 2, [&](Sim &m) { u32 t = m.call(sym("yuvpack_xform"), {(u32)full, (u32)m709, (u32)lim, SUM + 64}); m.call(sym("yuvpack_rows"), {Y, UV, w, w, w, h, D, w * 2, t, 0}); });
        snprintf(nm, sizeof nm, "yuvpack_rows_sum full=%d 709=%d lim=%d", full, m709, lim);
        both(nm, w * h, "pixel", D, w * h * 2, [&](Sim &m) { u32 t = m.call(sym("yuvpack_xform"), {(u32)full, (u32)m709, (u32)lim, SUM + 64}); memset(m.p(SUM, 16), 0, 16); m.call(sym("yuvpack_rows_sum"), {Y + 1, UV + 2, w, w, w, h, D, w * 2, t, 0, SUM}); });
        both("  its sums", 1e18, "-", SUM, 16, [](Sim &) {});
    }
    both("hscale 1280 -> 720 table + luma row", 720, "pixel", D, 720, [&](Sim &m) { m.call(sym("hscale_init"), {T, 1280, 720}); m.cyc += 0; m.call(sym("hscale_row_y"), {Y, D, T}); });
    both("hscale luma row again", 720, "pixel", D, 720, [&](Sim &m) { m.call(sym("hscale_row_y"), {Y, D, T}); });
    both("hscale chroma row", 720, "pixel", D, 4096, [&](Sim &m) { m.call(sym("hscale_row_uv"), {UV, D, D + 2048, T}); });
    if (A.s.count("hup_tile") && B.s.count("hup_tile")) for (u32 sw : {720u, 800u}) {      /* only with shim/c64x/hup.c */
        both(sw == 720 ? "hup_tile 720 (first call: tables)" : "hup_tile 800 (first call: tables)", 256, "pixel", D, 512, [&](Sim &m) { m.call(sym("hup_tile"), {sw, 1, Y, D}); });
        both("hup_tile again", 256, "pixel", D, 512, [&](Sim &m) { m.call(sym("hup_tile"), {sw, 2, Y, D}); });
    }
    both("memcpy 1504 B, unaligned", 1504, "byte", D, 1600, [&](Sim &m) { m.call(sym("memcpy"), {D + 3, Y + 1, 1504}); });
    both("memset 1500 B, unaligned", 1500, "byte", D, 1600, [&](Sim &m) { m.call(sym("memset"), {D + 3, 0x5a, 1500}); });
    printf(bad ? "%d DIFFERENT\n" : "all the same\n", bad);
    return bad != 0;
}

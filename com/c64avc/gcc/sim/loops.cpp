/*
 * loops: the hand-written loops of one blob against the compiled C of another on many inputs (all of memory they may write
 * is compared, so a byte too many shows). The C blob comes from ../build.sh with C_LOOPS=1.
 * usage: loops DIR_C DIR_KERNELS [seed] [N]      N: an interrupt about every N cycles
 */
#include "blob.h"
#include <random>
struct Side { Sim m; std::map<std::string, u32> s; };
static Side A, B; static long n, bad; static std::mt19937 g;
static const u32 SRC = 0x80200000u, SPAN = 0x40000u, DST = 0x80400000u, OUT = 0x20000u, T = 0x80500000u, SUM = 0x80600000u;
enum { OFF_LW = 15150, OFF_LO = 15182, OFF_LD = 15148, OFF_CW = 15214, OFF_CO = 15278, OFF_CD = 15149 };      /* offsetof(c64avc_dec_t, sh.luma_weight) ... */

template <class F> static void both(const char *what, F f)
{
    u32 r[2]; int i = 0;
    for (Side *s : {&A, &B}) { S = s->s; r[i++] = f(s->m); }
    bool ok = r[0] == r[1] && !memcmp(A.m.p(DST, OUT), B.m.p(DST, OUT), OUT) && !memcmp(A.m.p(SUM, 64), B.m.p(SUM, 64), 64) && !memcmp(A.m.p(SRC, SPAN), B.m.p(SRC, SPAN), SPAN);
    n++; if (!ok && bad++ < 20) { u32 k = 0; while (k < OUT && *A.m.p(DST + k, 1) == *B.m.p(DST + k, 1)) k++; printf("DIFFERENT: %s, output byte %u\n", what, k); }
    if (!ok) { memcpy(B.m.p(DST, OUT), A.m.p(DST, OUT), OUT); memcpy(B.m.p(SRC, SPAN), A.m.p(SRC, SPAN), SPAN); memcpy(B.m.p(SUM, 64), A.m.p(SUM, 64), 64); }
}
static u32 rnd(u32 k) { return g() % k; }
static void fill(u32 at, u32 len) { int kind = (int)rnd(4); for (u32 i = 0; i < len; i++) { u8 v = (u8)(kind == 0 ? (g() & 1 ? 255 : 0) : kind == 1 ? 255 : g()); *A.m.p(at + i, 1) = v; *B.m.p(at + i, 1) = v; } }

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: loops DIR_C DIR_KERNELS [seed] [N]\n"); return 1; }
    g.seed(argc > 3 ? (unsigned)atoi(argv[3]) : 1u);
    for (int i = 0; i < 2; i++) { Side &s = i ? B : A; S.clear(); load(s.m, argv[1 + i]); s.s = S; s.m.host = [](Sim &m, u32 pc) { m.r[4] = 0; return pc >= 0x81900000u && pc < 0x82000000u; }; s.m.call(sym("blob_init"), {}); }
    if (argc > 4) A.m.irq = B.m.irq = (u32)atoi(argv[4]);
    char w_[160]; long at = 0; auto part = [&](const char *p) { printf("%-10s %5ld cases, %ld different so far\n", p, n - at, bad); at = n; };
    /* every byte order and colour conversion, whole and broken widths, both entry points */
    for (u32 layout = 0; layout < 8; layout++) for (u32 full = 0; full < 2; full++) for (u32 m709 = 0; m709 < 2; m709++) for (u32 lim = 0; lim < 2; lim++) {
        u32 ws[] = {2 + 2 * rnd(20), 8, 8 * (1 + rnd(9)), 176, 800, 1280, 8 * (100 + rnd(12)) + 2 * rnd(4)};
        for (u32 w : ws) { u32 sum = rnd(3) != 0, a = rnd(8), b = rnd(8), rows = 2 + 2 * rnd(2), l2 = rnd(3) ? 8 : 0, ds = (w * 2 + 15) & ~7u; fill(SRC, 0x3000); snprintf(w_, sizeof w_, "yuvpack layout %u full %u 709 %u lim %u w %u sum %u", layout, full, m709, lim, w, sum);
            both(w_, [&](Sim &m) { u32 t = m.call(sym("yuvpack_xform"), {full, m709, lim, SUM + 32}); std::vector<u32> v = {SRC + a, SRC + 0x2000 + b, 0x800, 0x800, w, rows, DST + 64, ds, t, layout | l2}; if (sum) v.push_back(SUM); m.call(sym(sum ? "yuvpack_rows_sum" : "yuvpack_rows"), v); return 0u; }); } }
    part("yuvpack");
    /* weighted prediction: every size, weights and offsets to their limits and one beyond, the default weights */
    for (int i = 0; i < 1200; i++) {
        u32 w = i % 4 ? 4u << rnd(3) : 16 * (1 + rnd(4)), h = 2u << rnd(4), ld = rnd(8), at_ = SRC + 0x1000 + 4 * rnd(64); if (h > 16) h = 16;
        auto wt = [&] { int k = (int)rnd(6); return k == 0 ? 127 : k == 1 ? -128 : k == 2 ? 1 << ld : k == 3 && rnd(8) == 0 ? 128 : (int)rnd(256) - 128; }; auto of = [&] { int k = (int)rnd(5); return k == 0 ? 127 : k == 1 ? -128 : k == 2 ? 0 : (int)rnd(256) - 128; };
        int w0 = wt(), w1 = wt(), o0 = of(), o1 = of(); fill(SRC, 0xd800); snprintf(w_, sizeof w_, "wp %ux%u w %d %d o %d %d log2 %u", w, h, w0, w1, o0, o1, ld);
        /* through c64avc_mc_job_cold_wp: the job's offsets are checked in c64avc_mc.c, the slice header's are OFF_* here */
        u32 lw = i % 3 ? w : 4u << rnd(3); int w2 = wt(), o2 = of(); u32 ld2 = i % 3 ? ld : rnd(8);
        both(w_, [&](Sim &m) {
            const u32 J = SUM + 256, D = 0x80700000u; auto w32 = [&](u32 a, u32 v) { *(u32 *)m.p(a, 4) = v; }; auto w16 = [&](u32 a, int v) { *(int16_t *)m.p(a, 2) = (int16_t)v; };
            w32(J, at_); w32(J + 4, at_ + 0x6800); w32(J + 24, lw); w32(J + 28, h); w32(J + 32, w / 2); w32(J + 36, h); w32(J + 64, 2);
            w16(D + OFF_LW + 4, w2); w16(D + OFF_LO + 4, o2); *m.p(D + OFF_LD, 1) = (u8)ld2; w16(D + OFF_CW + 8, w0); w16(D + OFF_CW + 10, w1); w16(D + OFF_CO + 8, o0); w16(D + OFF_CO + 10, o1); *m.p(D + OFF_CD, 1) = (u8)ld;
            m.call(sym("c64avc_mc_job_cold_wp"), {D, J}); return 0u; });
    }
    part("weighted");
    /* the scaler: ratios in (1, 2] */
    for (int i = 0; i < 40; i++) {
        u32 out = i == 0 ? 720 : i == 1 ? 800 : 16 + rnd(1000), in = i < 2 ? 1280 : out + 1 + rnd(out); fill(SRC, 0x3000); snprintf(w_, sizeof w_, "hscale %u -> %u", in, out);
        both(w_, [&](Sim &m) { memset(m.p(T, 8224), 0, 8224); u32 r = m.call(sym("hscale_init"), {T, in, out}); if (r) return r; m.call(sym("hscale_row_y"), {SRC + 3, DST + 5, T}); m.call(sym("hscale_row_uv"), {SRC + 6, DST + 0x4001, DST + 0x8002, T}); return r; });
    }
    part("hscale");
    for (int i = 0; i < 400; i++) { u32 len = rnd(4) ? rnd(200) : rnd(9000), a = rnd(16), b = rnd(16), c = rnd(256); if (!(i & 15)) fill(SRC, 0x3000);
        snprintf(w_, sizeof w_, "memcpy %u", len); both(w_, [&](Sim &m) { return m.call(sym("memcpy"), {DST + 64 + a, SRC + b, len}); });
        snprintf(w_, sizeof w_, "memset %u", len); both(w_, [&](Sim &m) { return m.call(sym("memset"), {DST + 0x8040 + a, c, len}); }); }
    part("memory");
    /* plane prediction (any stride: the kernel takes multiples of 8), contexts, the start code scan */
    for (int i = 0; i < 400; i++) { u32 st_ = i % 8 ? 1280 : 16 + rnd(64), tl = rnd(256), tr = rnd(256), a = 8 * rnd(8) + (i % 5 ? 0 : rnd(8)); fill(SRC, 64); snprintf(w_, sizeof w_, "plane, stride %u", st_);
        both(w_, [&](Sim &m) { m.call(sym("c64avc_intra_pred_16x16_plane"), {DST + a, st_, SRC, SRC + 16, tl}); m.call(sym("c64avc_intra_pred_chroma_plane"), {DST + 0x8000 + a, st_, SRC + 32, SRC + 48, tl, tr}); return 0u; }); }
    part("plane");
    for (u32 qp = 0; qp < 54; qp++) for (u32 ty = 0; ty < 4; ty++) { snprintf(w_, sizeof w_, "contexts, type %u qp %d", ty, (int)qp - 1);
        both(w_, [&](Sim &m) { m.call(sym("c64avc_cabac_init"), {DST, SRC, 64, ty ? 0u : 2u, qp - 1u, ty ? ty - 1 : 0u}); return 0u; }); }
    part("contexts");
    for (int i = 0; i < 1500; i++) { u32 len = i % 3 ? rnd(3000) : rnd(200), at_ = SRC + rnd(16), pos = rnd(4) ? 0 : rnd(len + 2), n0 = rnd(6);
        for (u32 k = 0; k < len + 64; k++) { u8 v = (u8)(1 + rnd(255)); *A.m.p(at_ + k, 1) = v; *B.m.p(at_ + k, 1) = v; }
        for (u32 z = 0; z < n0 && len > 8; z++) { u32 o = rnd(3) ? rnd(len + 2) : (512 * (1 + rnd(5)) + pos + rnd(8)) % (len + 2), kind = rnd(4); const u8 pat[4][4] = {{0, 0, 1, 9}, {0, 0, 3, 1}, {0, 7, 0, 1}, {0, 0, 0, 1}}; for (u32 k = 0; k < 4; k++) { *A.m.p(at_ + o + k, 1) = pat[kind][k]; *B.m.p(at_ + o + k, 1) = pat[kind][k]; } }
        snprintf(w_, sizeof w_, "start code, %u bytes from %u", len, pos); both(w_, [&](Sim &m) { return m.call(sym("find_start_code"), {at_, len, pos}); }); }
    part("scan");
    printf("%ld cases, %ld different; interrupts %llu / %llu\n", n, bad, (unsigned long long)A.m.irqs, (unsigned long long)B.m.irqs);
    return bad != 0;
}

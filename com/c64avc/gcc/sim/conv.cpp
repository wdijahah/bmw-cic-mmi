/*
 * conv: the picture conversion of two blobs as the shim calls it with each decoded row (yuvpack_rows_sum, rgbout.c), with the cache model.
 * usage: conv DIR_A DIR_B [layout] [full] [709] [lim]
 * Pictures of 800x320 and 1280x480: two rows at a time, from L2 to L2. The caches are emptied after every 16 rows, as decoding a macroblock row does. Prints cycles per picture; the outputs must be the same.
 */
#include "blob.h"
struct Side { Sim m; std::map<std::string, u32> s; };
static Side A, B;
int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: conv DIR_A DIR_B [layout] [full] [709] [lim]\n"); return 1; }
    auto arg = [&](int i, u32 d) { return argc > i ? (u32)atoi(argv[i]) : d; }; const u32 lay = arg(3, 0), full = arg(4, 1), m709 = arg(5, 0), lim = arg(6, 1);
    for (int i = 0; i < 2; i++) { Side &s = i ? B : A; S.clear(); load(s.m, argv[1 + i]); s.s = S; s.m.host = [](Sim &m, u32 pc) { m.r[4] = 0; return pc >= 0x81900000u && pc < 0x82000000u; }; s.m.call(sym("blob_init"), {}); s.m.cache = true; s.m.profile = true; }
    const u32 SRC = 0x500, UV = 0x5500, STRIP = 0xb300, SUM = 0x81800000u, L2 = 8; int bad = 0;
    for (int big = 0; big < 2; big++) {
        double r[2][4]; std::vector<u8> out[2]; std::string top[2]; int i = 0;
        for (Side *s : {&A, &B}) {
            S = s->s; Sim &m = s->m; u32 w = big ? 1280 : 800, h = big ? 480 : 320, t = m.call(sym("yuvpack_xform"), {full, m709, lim, SUM + 64}), rb = 2560;
            auto pic = [&] { for (u32 y = 0; y < h; y += 2) {
                const u32 DST = STRIP + (y & 2) * rb, SY = SRC + (y & 15) * 1280, SC = UV + (y & 15) / 2 * 1280;
                if (y % 16 == 0) { memset(m.l1p, 0, sizeof m.l1p); memset(m.l1d, 0, sizeof m.l1d); }
                if (y % 16 == 0) for (u32 k = 0; k < 0x7800; k++) *m.p(SRC + k) = (u8)((k * 2654435761u + y * 40503u) >> 13);
                memset(m.p(SUM, 16), 0, 16);
                m.call(sym("yuvpack_rows_sum"), {SY, SC, 1280, 1280, w, 2, DST, rb, t, lay | L2, SUM});
                u8 *p = m.p(DST, 2 * rb); out[i].insert(out[i].end(), p, p + 2 * rb); p = m.p(SUM, 16); out[i].insert(out[i].end(), p, p + 16); } };
            pic(); out[i].clear();                        /* tables, the L2 cache */
            u64 c = m.cyc, x = m.xstall + m.bstall, sp = m.stp, sd = m.std_; m.prof.clear(); m.cprof.clear(); pic();
            r[i][0] = (double)(m.cyc - c); r[i][1] = (double)(m.xstall + m.bstall - x); r[i][2] = (double)(m.stp - sp); r[i][3] = (double)(m.std_ - sd);
            std::vector<std::pair<u64, u32>> v; for (auto &k : m.prof) v.push_back({k.second, k.first}); std::sort(v.rbegin(), v.rend());
            for (size_t k = 0; k < v.size() && k < 8; k++) { char b[160]; snprintf(b, sizeof b, "    %8llu + %7llu code + %6llu data  %s\n", (unsigned long long)v[k].first, (unsigned long long)m.cprof[v[k].second].first, (unsigned long long)m.cprof[v[k].second].second, m.syms[v[k].second].c_str()); top[i] += b; } i++;
        }
        bool ok = out[0] == out[1]; bad += !ok; printf("%s: %s\n", big ? "1280x480" : "800x320", ok ? "same" : "DIFFERENT");
        for (i = 0; i < 2; i++) printf("  %s: core %.0f, stalls: branch and cross path %.0f, code %.0f, data %.0f; all %.0f\n%s", argv[1 + i], r[i][0], r[i][1], r[i][2], r[i][3], r[i][0] + r[i][1] + r[i][2] + r[i][3], top[i].c_str());
    }
    return bad;
}

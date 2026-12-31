/*
 * decode: run a blob's own avcd_create / avcd_decode on the simulator over an Annex-B clip.
 * usage: decode DIR CLIP.264 [REF.yuv] [frames] [-p] [-i N]      DIR: from prepare.py; REF: I420 from FFmpeg; -p: profile;
 * -i N: an interrupt about every N cycles;
 * -t FUNCTION: cycles/frame at every packet of it;
 * -T FILE: write the instruction lines fetched, for layout.cpp; -c: count cache misses, estimated stalls in the profile's last columns
 */
#include "blob.h"

int main(int argc, char **argv)
{
    std::vector<std::string> a; const char *heat = 0, *tr = 0; bool prof = false, cache = false; u32 irq = 0; for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "-p")) prof = true; else if (!strcmp(argv[i], "-c")) cache = true; else if (!strcmp(argv[i], "-T")) tr = argv[++i]; else if (!strcmp(argv[i], "-t")) heat = argv[++i]; else if (!strcmp(argv[i], "-i")) irq = (u32)atoi(argv[++i]); else a.push_back(argv[i]);
    if (a.size() < 2) { fprintf(stderr, "usage: decode DIR CLIP.264 [REF.yuv] [frames] [-p]\n"); return 1; }
    static Sim m; load(m, a[0]); m.profile = prof; if (heat) m.heat.assign(m.code.size(), 0); m.cache = cache || tr; std::vector<u32> lines; if (tr) m.trace = &lines; m.irq = irq;
    std::vector<u8> clip = slurp(a[1]), ref; if (a.size() > 2) ref = slurp(a[2]); int maxf = a.size() > 3 ? atoi(a[3].c_str()) : 1 << 30;
    const u32 ALLOC = 0x9e000000u, FREE = 0x9e000010u; u32 heap = 0x80100000u; std::map<u32, u64> stubs;
    m.host = [&](Sim &s, u32 pc) {
        stubs[pc]++;
        if (pc == ALLOC) { u32 al = s.r[36], n = s.r[6]; bool internal = n == 15872u; u32 q = internal ? 0xfe00u : (heap + (al & 0xfff) - 1) & ~((al & 0xfff) - 1); if (!internal) heap = q + n; s.r[4] = q; return true; }
        if (pc >= 0x81900000u && pc < 0x82000000u) { s.r[4] = 0; return true; }     /* cache, log, semaphore ... of the image */
        return pc == FREE; };
    m.call(sym("blob_init"), {});
    const u32 D = 0x80010000u, OUT = 0x80010100u, BUF = 0x81000000u;
    u32 e = m.call(sym("avcd_create"), {D, ALLOC, FREE, 0, 0}); if (e) { printf("avcd_create: %08x\n", e); return 1; }
    /* one access unit per call: cut before every AUD / SPS / first slice of a picture */
    std::vector<size_t> nal; for (size_t i = 0; i + 4 < clip.size(); i++) if (!clip[i] && !clip[i + 1] && clip[i + 2] == 1) nal.push_back(i);
    std::vector<size_t> cut; bool vcl = true;
    for (size_t i : nal) { int t = clip[i + 3] & 31; bool first = (t == 1 || t == 5) && (clip[i + 4] & 0x80); if (vcl && (t == 7 || t == 9 || t == 6 || first)) { cut.push_back(i); vcl = false; } if (t == 1 || t == 5) vcl = true; }
    cut.push_back(clip.size());
    int frames = 0, bad = 0; u64 c0 = m.cyc, i0 = m.insns, worst = 0;
    for (size_t k = 0; k + 1 < cut.size() && frames < maxf; k++) {
        u32 n = (u32)(cut[k + 1] - cut[k]); memcpy(m.p(BUF, n + 16), &clip[cut[k]], n); memset(m.p(BUF + n, 16), 0, 16);
        m.call(sym("avcd_c64avc_set_scratch"), {D, 0x500, 63488});
        u64 c = m.cyc; u32 rc = m.call(sym("avcd_decode"), {D, BUF, n, (u32)k, 0, 0, OUT}); worst = std::max(worst, m.cyc - c);
        u32 *o = (u32 *)m.p(OUT, 88);
        if (rc || !o[3]) { printf("unit %zu: rc %u error %08x output %u\n", k, rc, o[0], o[3]); bad++; if (bad > 4) break; continue; }
        u32 w = o[5], h = o[6], sy = o[18], suv = o[19], ys = o[20], us = o[21];
        if (!ref.empty()) {
            size_t fs = w * h * 3 / 2, off = fs * (size_t)frames; std::vector<u8> g; g.reserve(fs);
            for (u32 y = 0; y < h; y++) { u8 *q = m.p(sy + y * ys, w); g.insert(g.end(), q, q + w); }
            for (int c_ = 0; c_ < 2; c_++) for (u32 y = 0; y < h / 2; y++) { u8 *q = m.p(suv + y * us, w); for (u32 x = 0; x < w / 2; x++) g.push_back(q[2 * x + c_]); }
            if (off + fs > ref.size() || memcmp(g.data(), &ref[off], fs)) { size_t i = 0; while (off + fs <= ref.size() && g[i] == ref[off + i]) i++; printf("frame %d differs, first at %zu (x %zu y %zu)\n", frames, i, i % w, i / w); if (++bad > 3) break; }
        }
        frames++;
    }
    u64 cy = m.cyc - c0;
    printf("%s: %d frames, %d bad; %.0f cycles/frame (worst %.0f), +stalls: cross path %.0f, branch %.0f; %.2f insn/cycle\n", a[0].c_str(), frames, bad,
           (double)cy / std::max(frames, 1), (double)worst, (double)m.xstall / std::max(frames, 1), (double)m.bstall / std::max(frames, 1), (double)(m.insns - i0) / (double)cy);
    printf("  stack: %u bytes; interrupts: %llu\n", 0x81ff0000u - 128 - m.min_sp, (unsigned long long)m.irqs);
    if (tr) { FILE *f = fopen(tr, "wb"); if (!f || fwrite(lines.data(), 4, lines.size(), f) != lines.size()) { perror(tr); return 1; } fclose(f); }
    if (cache) { double f = std::max(frames, 1); printf("  misses/frame: L1P %.0f (%.0f to SDRAM), L1D %.0f (%.0f to SDRAM); estimated stalls: code %.0f, data %.0f; all with them %.0f\n", (double)m.mp / f, (double)m.mp2 / f,
        (double)m.md / f, (double)m.md2 / f, (double)m.stp / f, (double)m.std_ / f, (double)(cy + m.xstall + m.bstall + m.stp + m.std_) / f); }
    if (heat) { u32 a = sym(heat), e = m.syms.upper_bound(a)->first; for (size_t i = 0; i < m.code.size(); i++) if (m.heat[i] && m.code[i].addr >= a && m.code[i].addr < e) printf("  %08x %8.0f\n", m.code[i].addr, (double)m.heat[i] / std::max(frames, 1)); }
    if (prof) { std::vector<std::pair<u64, u32>> v; for (auto &k : m.bst) v.push_back({k.second, k.first}); std::sort(v.rbegin(), v.rend());
        for (size_t i = 0; i < v.size() && i < 25; i++) { auto s = m.syms.upper_bound(v[i].second); if (s == m.syms.begin()) continue; --s; printf("  branch stalls %7.0f  %08x %s+0x%x\n", (double)v[i].first / std::max(frames, 1), v[i].second, s->second.c_str(), v[i].second - s->first); } }
    if (prof) { std::vector<std::pair<u64, u32>> v; for (auto &x : m.prof) v.push_back({x.second, x.first}); std::sort(v.rbegin(), v.rend()); for (size_t i = 0; i < v.size() && i < 200; i++) { auto c = m.cprof[v[i].second]; printf("%10.0f  %4.1f%%  %9.0f %9.0f  %s\n", (double)v[i].first / std::max(frames, 1), 100.0 * (double)v[i].first / (double)cy, (double)c.first / std::max(frames, 1), (double)c.second / std::max(frames, 1), m.syms[v[i].second].c_str()); } }
    return bad != 0;
}

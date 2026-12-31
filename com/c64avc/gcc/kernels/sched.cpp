/*
 * sched: software-pipelines the hand-written loop bodies of kernels.la (gen_la.py writes it) for the plain C64x, which GCC cannot do.
 * Our own program (GPLv3 as the decoder); it knows the C64x from TI's public instruction set guide (SPRU732).
 *
 *   c++ -std=c++17 -O2 sched.cpp -o sched && ./sched kernels.la [seconds per try] > kernels.s
 *
 * For each kernel it looks for a modulo schedule (sides, cycles, units, then registers) at the smallest initiation
 * interval it can find by randomised search with a fixed seed. The wall-clock limit only decides when it gives up on an
 * interval, so kernels.s is committed, not made by the build. The output of every kernel:
 *
 *   void NAME(uint32_t *k, int32_t n);     n >= 1 iterations; k = the live-ins in the order they are declared;
 *                                          the "var"s are written back to k
 *
 * with interrupts off from entry to exit (values in flight reuse registers), a prolog / loop / epilog for n >= the number
 * of overlapped iterations, and a plain loop of the same schedule for smaller n. The language is described in gen_la.py.
 */
#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>
using std::string; using std::vector;

enum { L = 1, S = 2, D = 4, M = 8 };
/* x: the operand that can come over the cross path (-1 none); comm: the first two operands may be exchanged */
struct OpInfo { int units, lat, x; bool comm, pairdst; };
static const std::map<string, OpInfo> OPS = {
    {"add", {L | S | D, 1, 1, true, false}}, {"add2", {L | S | D, 1, 1, true, false}}, {"sub", {L | S | D, 1, 1, false, false}},
    {"or", {L | S | D, 1, 1, true, false}}, {"and", {L | S | D, 1, 1, true, false}}, {"mv", {L | S | D, 1, 0, false, false}},
    {"shl", {S, 1, 0, false, false}}, {"shr", {S, 1, 0, false, false}}, {"shru", {S, 1, 0, false, false}},
    {"xor", {L | S | D, 1, 1, true, false}}, {"cmpeq4", {S, 1, 1, true, false}}, {"max2", {L, 1, 1, true, false}},
    {"min2", {L, 1, 1, true, false}}, {"shr2", {S, 1, 0, false, false}}, {"extu", {S, 1, -1, false, false}},
    {"pack2", {L | S, 1, 1, false, false}}, {"packh2", {L | S, 1, 1, false, false}},
    {"packl4", {L, 1, 1, false, false}}, {"packh4", {L, 1, 1, false, false}}, {"spacku4", {S, 1, 1, false, false}},
    {"unpklu4", {L | S, 1, 0, false, false}}, {"unpkhu4", {L | S, 1, 0, false, false}}, {"swap4", {L, 1, 0, false, false}},
    {"rotl", {M, 2, 0, false, false}}, {"dotp2", {M, 4, 1, true, false}}, {"dotpu4", {M, 4, 1, true, false}},
    {"dotpsu4", {M, 4, 1, false, false}}, {"mpylir", {M, 4, 1, false, false}}, {"mpyhir", {M, 4, 1, false, false}},
    {"mpyu4", {M, 4, 1, true, true}}, {"mpy2", {M, 4, 1, true, true}}, {"mpysu4", {M, 4, 1, false, true}},
    {"ldndw", {D, 5, -1, false, true}}, {"lddw", {D, 5, -1, false, true}}, {"ldnw", {D, 5, -1, false, false}},
    {"ldw", {D, 5, -1, false, false}}, {"ldbu", {D, 5, -1, false, false}},
    {"stdw", {D, 0, -1, false, true}}, {"stndw", {D, 0, -1, false, true}}, {"stnw", {D, 0, -1, false, false}},
    {"stb", {D, 0, -1, false, false}},
};
static int msize(const string &m) { return m == "ldbu" || m == "stb" ? 1 : m == "ldnw" || m == "ldw" || m == "stnw" ? 4 : 8; }

enum Kind { VAL, INV, PTR, VAR };
struct Ent { string name; Kind kind = VAL; bool pair = false; int def[2] = {-1, -1}; };
struct Src { bool imm = false; int e = -1, h = 0; string text; };           /* a register operand or a constant */
struct Op {
    string mn; OpInfo i{}; int line = 0; vector<Src> src; int de = -1, dh = 0;  /* destination; dh 2 = the pair */
    bool mem = false, store = false, nonal = false, post = false; int base = -1, data = -1; Src idx; int off = 0; string tag;
};
struct Kernel { string name; vector<Ent> e; vector<Op> op; vector<int> live; int minii = 1; std::map<string, int> id; };

[[noreturn]] static void die(const string &m) { fprintf(stderr, "sched: %s\n", m.c_str()); exit(1); }
static std::mt19937 rng(11);
static int rnd(int n) { return (int)(rng() % (unsigned)n); }

static Src operand(Kernel &k, string t)
{
    Src s; s.text = t;
    if (isdigit(t[0]) || t[0] == '-') { s.imm = true; return s; }
    size_t d = t.find('.'); if (d != string::npos) { s.h = t.substr(d + 1) == "h"; t = t.substr(0, d); }
    auto it = k.id.find(t); if (it == k.id.end()) die(k.name + ": unknown name " + t);
    s.e = it->second; return s;
}
static int name_(Kernel &k, string t, bool create, bool pair)
{
    size_t d = t.find('.'); bool half = d != string::npos; if (half) t = t.substr(0, d);
    auto it = k.id.find(t); if (it != k.id.end()) return it->second;
    if (!create) die(k.name + ": unknown name " + t);
    Ent e; e.name = t; e.pair = pair || half; k.e.push_back(e); return k.id[t] = (int)k.e.size() - 1;
}
static void address(Kernel &k, Op &o, string a)
{
    if (a[0] != '*') die(k.name + ": address " + a);
    size_t p = a.find_first_of("([+"); string b = a.substr(1, p - 1); o.base = operand(k, b).e;
    if (a[p] == '+') { o.post = true; p += 2; }
    string in = a.substr(p + 1, a.size() - p - 2); Src x = operand(k, in);
    if (x.imm) o.off = atoi(in.c_str()); else { o.idx = x; if (a[p] == '[' && !o.post) die("scaled index"); }
    if (o.post && k.e[(size_t)o.base].kind != PTR) die(k.name + ": post-increment of " + b);
    if (!o.post && x.imm == false && k.e[(size_t)o.base].kind == PTR) die(k.name + ": index on a pointer");
}
static vector<Kernel> parse(const char *path)
{
    std::ifstream f(path); if (!f) die(string("cannot read ") + path);
    vector<Kernel> ks; string line; int ln = 0;
    while (std::getline(f, line)) {
        ln++; line = line.substr(0, line.find('#')); std::istringstream is(line); string w; if (!(is >> w)) continue;
        if (w == "kernel") { ks.emplace_back(); is >> ks.back().name; continue; }
        Kernel &k = ks.back();
        if (w == "minii") { is >> k.minii; continue; }
        if (w == "in" || w == "ptr" || w == "var") {
            string n; while (is >> n) { int e = name_(k, n, true, false); k.e[(size_t)e].kind = w == "in" ? INV : w == "ptr" ? PTR : VAR; k.live.push_back(e); } continue; }
        Op o; o.mn = w; auto it = OPS.find(w); if (it == OPS.end()) die("line " + std::to_string(ln) + ": " + w); o.i = it->second; o.line = ln;
        string rest, all; while (is >> rest) { if (rest[0] == '@') o.tag = rest; else all += rest; }
        vector<string> a; std::istringstream cs(all); while (std::getline(cs, rest, ',')) a.push_back(rest);
        int me = (int)k.op.size();
        if (o.i.units == D) {
            o.mem = true; o.store = w[0] == 's'; o.nonal = w[2] == 'n'; if (a.size() != 2) die("line " + std::to_string(ln));
            address(k, o, a[o.store ? 1 : 0]);
            if (o.store) { Src s = operand(k, a[0]); if (k.e[(size_t)s.e].pair != o.i.pairdst) die("line " + std::to_string(ln) + ": width"); o.data = s.e; }
        } else for (size_t i = 0; i + 1 < a.size(); i++) o.src.push_back(operand(k, a[i]));
        if (!o.store) {
            int e = name_(k, a.back(), true, o.i.pairdst); Ent &E = k.e[(size_t)e]; o.de = e;
            size_t d = a.back().find('.'); if (o.i.pairdst && d != string::npos) die("pair half");
            o.dh = o.i.pairdst ? 2 : d != string::npos && a.back()[d + 1] == 'h' ? 1 : 0;
            if (E.kind == INV || E.kind == PTR) die("line " + std::to_string(ln) + ": writes " + E.name);
            for (int h = 0; h < 2; h++) if (o.dh == 2 || o.dh == h) { if (E.def[h] >= 0) die("line " + std::to_string(ln) + ": second definition of " + E.name); E.def[h] = me; }
        }
        k.op.push_back(o);
    }
    return ks;
}

/* ---- the search ---- */
struct Use { int op, e, h; bool old; };        /* old: reads a var's value of the iteration before */
struct Sol { int ii = 0, sc = 0, len = 0, bside = 0; vector<int> eside, oside, t, unit; vector<vector<int>> reg; int breg = 0; vector<bool> swapped; };
struct Search {
    const Kernel &k; int ii; int N, E; vector<Use> uses; vector<int> eside, oside, t, unit; vector<bool> swp; int bside = 0; vector<int> W;
    vector<vector<int>> atslot;
    Search(const Kernel &K, int I) : k(K), ii(I), N((int)K.op.size()), E((int)K.e.size()), eside((size_t)E), oside((size_t)N), t((size_t)N), unit((size_t)N), swp((size_t)N)
    {
        for (int o = 0; o < N; o++) {
            const Op &p = k.op[(size_t)o];
            auto use = [&](int e, int h) { if (k.e[(size_t)e].kind == INV || k.e[(size_t)e].kind == PTR) return; uses.push_back({o, e, h, k.e[(size_t)e].kind == VAR && k.e[(size_t)e].def[0] >= o}); };
            for (auto &s : p.src) if (!s.imm) use(s.e, s.h);
            if (p.data >= 0) { use(p.data, 0); if (k.e[(size_t)p.data].pair) use(p.data, 1); }
            if (p.mem) { use(p.base, 0); if (p.idx.e >= 0) use(p.idx.e, p.idx.h); }
        }
        for (auto &u : uses) if (k.e[(size_t)u.e].def[u.h] < 0) die(k.name + ": " + k.e[(size_t)u.e].name + " is never written");
    }
    bool inv(int e) const { return k.e[(size_t)e].kind == INV; }
    /* the operand crossing for op o: -1 none, -2 impossible */
    int cross(int o, bool &sw) const
    {
        const Op &p = k.op[(size_t)o]; sw = false; int c = -1, side = oside[(size_t)o];
        if (p.mem) return -1;
        for (size_t i = 0; i < p.src.size(); i++) if (!p.src[i].imm && !inv(p.src[i].e) && eside[(size_t)p.src[i].e] != side) { if (c >= 0) return -2; c = (int)i; }
        if (c < 0) return -1;
        if (c == p.i.x) return c;
        if (p.i.comm && c < 2) { sw = true; return c; }
        return -2;
    }
    void derive() { for (int o = 0; o < N; o++) if (!k.op[(size_t)o].mem) oside[(size_t)o] = eside[(size_t)k.op[(size_t)o].de]; }
    int hard = 0;      /* cost(): the violated limits; the rest of the cost is preference */
    long cost()
    {
        derive(); hard = 0; long c = 0; int m[2] = {}, d[2] = {}, x[2] = {}, s[2] = {}, l[2] = {}, ls[2] = {}, all[2] = {}, regs[2] = {}, tp[2] = {}; vector<char> need((size_t)E * 2);
        for (int o = 0; o < N; o++) {
            const Op &p = k.op[(size_t)o]; int a = oside[(size_t)o]; bool sw; int cr = cross(o, sw); if (cr == -2) { c += 400; hard++; } if (cr >= 0) x[a]++;
            for (auto &q : p.src) if (!q.imm && inv(q.e)) need[(size_t)(q.e * 2 + a)] = 1;
            if (p.mem) {
                d[a]++; all[a]++; int dt = p.store ? p.data : p.de; tp[eside[(size_t)dt]]++;
                if (inv(p.base)) need[(size_t)(p.base * 2 + a)] = 1; else if (eside[(size_t)p.base] != a) { c += 400; hard++; }
                if (p.idx.e >= 0) { if (inv(p.idx.e)) need[(size_t)(p.idx.e * 2 + a)] = 1; else if (eside[(size_t)p.idx.e] != a) { c += 400; hard++; } }
            } else if (p.i.units == M) m[a]++; else { all[a]++; if (p.i.units == S) s[a]++; else if (p.i.units == L) l[a]++; if (!(p.i.units & D)) ls[a]++; }
        }
        s[bside]++; ls[bside]++; all[bside]++;
        for (size_t i = 0; i < need.size(); i++) regs[i & 1] += need[i];
        c += 5L * (regs[0] + regs[1]);      /* a constant used on both sides takes two registers */
        for (int e = 0; e < E; e++) if (!inv(e)) regs[eside[(size_t)e]] += k.e[(size_t)e].pair ? 2 : 1;
        for (int a = 0; a < 2; a++) {
            auto over = [&](int v, int lim) { if (v > lim) { c += 150L * (v - lim); hard++; } };
            over(m[a], ii); over(d[a], ii); over(x[a], ii); over(s[a], ii); over(l[a], ii); over(ls[a], 2 * ii); over(all[a], 3 * ii); over(tp[a], ii);
            if (x[a] * 10 > ii * 7) c += x[a] * 10 - ii * 7;
            c += 3 * x[a] + all[a] * all[a] / (2 * ii) + m[a] * m[a] / ii;
        }
        c += std::abs(regs[0] - regs[1]); return c;
    }
    bool sides()
    {
        for (auto &v : eside) v = rnd(2); for (auto &v : oside) v = rnd(2); bside = rnd(2);
        long c = cost(); double T = 150; int steps = 4000 + 150 * E;
        vector<int> mo; for (int o = 0; o < N; o++) if (k.op[(size_t)o].mem) mo.push_back(o);
        for (int i = 0; i < steps; i++, T *= 0.9995) {
            if (i == steps - 1500) T = 2;
            int r = rnd(20); int *v, *v2 = nullptr;
            if (r == 0) v = &bside; else if (r < 6) { int o = mo[(size_t)rnd((int)mo.size())]; v = &oside[(size_t)o]; if (r < 4) v2 = &eside[(size_t)k.op[(size_t)o].base]; } else v = &eside[(size_t)rnd(E)];
            int a = *v, b = v2 ? *v2 : 0; *v ^= 1; if (v2) *v2 = *v;
            long n = cost(); if (n <= c || (double)(rng() & 0xffffff) / 0x1000000 < exp2(-(double)(n - c) / T)) c = n; else { *v = a; if (v2) *v2 = b; }
        }
        cost(); return hard == 0;
    }
    static double exp2(double x) { return __builtin_exp(x); }

    static constexpr int NO = INT_MIN / 4, NA = 32, NB = 29;
    bool graph()       /* W[a][b]: t[b] - t[a] >= W */
    {
        W.assign((size_t)(N * N), NO); auto edge = [&](int a, int b, int w) { int &q = W[(size_t)(a * N + b)]; q = std::max(q, w); };
        for (int o = 0; o < N; o++) edge(o, o, 0);
        for (auto &u : uses) {
            int d = k.e[(size_t)u.e].def[u.h], lat = k.op[(size_t)d].i.lat; bool ld = k.op[(size_t)d].mem;
            const Op &p = k.op[(size_t)u.op]; int x = !p.mem && eside[(size_t)u.e] != oside[(size_t)u.op] && !ld;
            if (u.old) { if (u.op == d) { if (lat + x > ii) return false; continue; } edge(u.op, d, 1 - lat); edge(d, u.op, lat + x - ii); }
            else { edge(d, u.op, lat + x); edge(u.op, d, 1 - lat - ii); }
        }
        /* offsets of the other uses of an auto-incremented pointer: known only while at most one step behind */
        for (int a = 0; a < N; a++) if (k.op[(size_t)a].post) for (int b = 0; b < N; b++) if (b != a && k.op[(size_t)b].mem && k.op[(size_t)b].base == k.op[(size_t)a].base) edge(a, b, 1 - ii);
        for (int m = 0; m < N; m++) for (int a = 0; a < N; a++) { int q = W[(size_t)(a * N + m)]; if (q == NO) continue; for (int b = 0; b < N; b++) { int r = W[(size_t)(m * N + b)]; if (r != NO) { int &z = W[(size_t)(a * N + b)]; z = std::max(z, q + r); } } }
        for (int a = 0; a < N; a++) if (W[(size_t)(a * N + a)] > 0) return false;
        return true;
    }
    bool match(const vector<int> &v, size_t i, int *used)
    {
        if (i == v.size()) return true;
        int o = v[i], a = oside[(size_t)o], can = k.op[(size_t)o].i.units & ~used[a];
        for (int u : {M, L, S, D}) if (can & u) { used[a] |= u; unit[(size_t)o] = u; if (match(v, i + 1, used)) return true; used[a] &= ~u; }
        return false;
    }
    bool fits(int o, int c)
    {
        int s = ((c % ii) + ii) % ii; vector<int> &v = atslot[(size_t)s]; const Op &p = k.op[(size_t)o]; if (v.size() >= 8) return false;
        int xr[2] = {-1, -1}, tp[2] = {}, mem = 0, non = 0; v.push_back(o); bool ok = true; std::map<int, int> reads;
        for (int q : v) {
            const Op &z = k.op[(size_t)q]; int a = oside[(size_t)q]; bool sw; int cr = cross(q, sw);
            if (cr >= 0) { int r = z.src[(size_t)cr].e * 2 + z.src[(size_t)cr].h; if (xr[a] >= 0 && xr[a] != r) ok = false; xr[a] = r; }
            for (auto &y : z.src) if (!y.imm && !inv(y.e) && ++reads[y.e * 2 + y.h] > 4) ok = false;
            if (z.mem) { mem++; non += z.nonal; if (tp[eside[(size_t)(z.store ? z.data : z.de)]]++) ok = false; }
            if (q != o && !z.tag.empty() && z.tag == p.tag) ok = false;
        }
        if (non && mem > 1) ok = false;
        if (ok) { int used[2] = {}; if (s == (((ii - 6) % ii) + ii) % ii) used[bside] = S; vector<int> w = v; std::sort(w.begin(), w.end(), [&](int a, int b) { return __builtin_popcount((unsigned)k.op[(size_t)a].i.units) < __builtin_popcount((unsigned)k.op[(size_t)b].i.units); }); ok = match(w, 0, used); }
        if (ok && p.i.units == M) for (int q = 0; q < N; q++) if (q != o && t[(size_t)q] != NO && k.op[(size_t)q].i.units == M && oside[(size_t)q] == oside[(size_t)o] && (t[(size_t)q] + k.op[(size_t)q].i.lat - c - p.i.lat) % ii == 0) ok = false;
        if (!ok) v.pop_back();
        return ok;
    }
    void unplace(int o) { auto &v = atslot[(size_t)(((t[(size_t)o] % ii) + ii) % ii)]; v.erase(std::find(v.begin(), v.end(), o)); t[(size_t)o] = NO; }
    bool place()
    {
        std::fill(t.begin(), t.end(), NO); atslot.assign((size_t)ii, {}); int left = N, budget = 6 * N;
        auto at = [&](int a, int b) { return W[(size_t)(a * N + b)]; };
        while (left) {
            if (budget-- <= 0) return false;
            int best = -1, blo = 0, bhi = 0, bs = INT_MAX; bool bup = true;
            for (int o = 0; o < N; o++) if (t[(size_t)o] == NO) {
                int lo = NO, hi = -NO; for (int q = 0; q < N; q++) if (t[(size_t)q] != NO) { if (at(q, o) != NO) lo = std::max(lo, t[(size_t)q] + at(q, o)); if (at(o, q) != NO) hi = std::min(hi, t[(size_t)q] - at(o, q)); }
                int sl = lo == NO && hi == -NO ? 500 : lo == NO || hi == -NO ? 100 : hi - lo + 1; if (sl < 0) sl = 0;
                sl = sl * 16 + rnd(24) + 6 * __builtin_popcount((unsigned)k.op[(size_t)o].i.units);
                if (sl < bs) { bs = sl; best = o; blo = lo; bhi = hi; }
            }
            int lo = blo, hi = bhi; if (lo == NO && hi == -NO) { lo = 0; hi = ii - 1; } else if (lo == NO) { lo = hi - ii + 1; bup = false; } else if (hi == -NO) hi = lo + ii - 1; else { bup = rnd(2); if (bup) hi = std::min(hi, lo + ii - 1); else lo = std::max(lo, hi - ii + 1); }
            bool ok = false; for (int i = 0; i <= hi - lo && !ok; i++) { int c = bup ? lo + i : hi - i; if (fits(best, c)) { t[(size_t)best] = c; ok = true; left--; } }
            if (!ok) { /* take back a few related or random ones */
                int n = 2 + rnd(4); for (int i = 0; i < n * 4 && n; i++) { int q = rnd(N); if (t[(size_t)q] == NO) continue; if (i < n * 3 && at(q, best) == NO && at(best, q) == NO) continue; unplace(q); left++; n--; } }
        }
        return units();       /* match() left the last trial's */
    }
    /* the cycles registers are held, over all values */
    int held()
    {
        int n = 0;
        for (int e = 0; e < E; e++) if (k.e[(size_t)e].kind == VAL) for (int h = 0; h < 2; h++) if (k.e[(size_t)e].def[h] >= 0) { int d = k.e[(size_t)e].def[h]; lastuse[(size_t)(e * 2 + h)] = t[(size_t)d] + k.op[(size_t)d].i.lat; n -= lastuse[(size_t)(e * 2 + h)] - 1; }
        for (auto &u : uses) { int &q = lastuse[(size_t)(u.e * 2 + u.h)]; q = std::max(q, t[(size_t)u.op]); }
        for (int e = 0; e < E; e++) if (k.e[(size_t)e].kind == VAL) for (int h = 0; h < 2; h++) if (k.e[(size_t)e].def[h] >= 0) n += lastuse[(size_t)(e * 2 + h)];
        return n;
    }
    vector<int> lastuse;
    /* move single instructions about while that shortens the values' lives */
    void compact()
    {
        lastuse.assign((size_t)E * 2, 0); int h0 = held(); auto at = [&](int a, int b) { return W[(size_t)(a * N + b)]; };
        for (int i = 0; i < 400 * N; i++) {
            int o = rnd(N), old = t[(size_t)o], lo = NO, hi = -NO;
            for (int q = 0; q < N; q++) if (q != o) { if (at(q, o) != NO) lo = std::max(lo, t[(size_t)q] + at(q, o)); if (at(o, q) != NO) hi = std::min(hi, t[(size_t)q] - at(o, q)); }
            if (lo == NO) lo = std::max(old, hi == -NO ? old : hi) - ii + 1; if (hi == -NO) hi = lo + ii - 1; if (hi <= lo) continue;
            int c = lo + rnd(hi - lo + 1); if (c == old) continue;
            unplace(o); if (!fits(o, c)) { atslot[(size_t)(((old % ii) + ii) % ii)].push_back(o); t[(size_t)o] = old; continue; }
            t[(size_t)o] = c; int h = held(); if (h <= h0) h0 = h; else { unplace(o); atslot[(size_t)(((old % ii) + ii) % ii)].push_back(o); t[(size_t)o] = old; }
        }
        units();
    }
    bool units()
    {
        for (int s = 0; s < ii; s++) { int used[2] = {}; if (s == (((ii - 6) % ii) + ii) % ii) used[bside] = S; vector<int> w = atslot[(size_t)s]; std::sort(w.begin(), w.end(), [&](int a, int b) { return __builtin_popcount((unsigned)k.op[(size_t)a].i.units) < __builtin_popcount((unsigned)k.op[(size_t)b].i.units); }); if (!match(w, 0, used)) return false; }
        return true;
    }
    /* registers: a value lives from the cycle it is written to its last read, on the circle of ii cycles */
    bool alloc(Sol &z)
    {
        struct It { int e, side, need; vector<char> m[2]; }; vector<It> v; vector<char> full((size_t)ii, 1);
        for (int e = 0; e < E; e++) {
            const Ent &x = k.e[(size_t)e];
            if (x.kind == INV) { bool nd[2] = {}; for (int o = 0; o < N; o++) { const Op &p = k.op[(size_t)o]; bool u = p.base == e || p.idx.e == e; for (auto &s : p.src) u |= s.e == e; if (u) nd[oside[(size_t)o]] = true; if (p.data == e) nd[eside[(size_t)e]] = true; }
                for (int a = 0; a < 2; a++) if (nd[a]) v.push_back({e, a, ii, {full, {}}}); continue; }
            if (x.kind != VAL) { v.push_back({e, eside[(size_t)e], ii, {full, {}}}); continue; }
            It i{e, eside[(size_t)e], 0, {vector<char>((size_t)ii), vector<char>()}}; if (x.pair) i.m[1].assign((size_t)ii, 0);
            for (int h = 0; h < 1 + x.pair; h++) { if (x.def[h] < 0) continue; int w = t[(size_t)x.def[h]] + k.op[(size_t)x.def[h]].i.lat, last = w; for (auto &u : uses) if (u.e == e && u.h == h) last = std::max(last, t[(size_t)u.op]); if (last - w >= ii) return false; for (int c = w; c <= last; c++) i.m[h][(size_t)(((c % ii) + ii) % ii)] = 1; i.need += last - w + 1; }
            v.push_back(i);
        }
        v.push_back({-1, bside, ii, {full, {}}});
        for (int a = 0; a < 2; a++) { vector<int> sum((size_t)ii); for (auto &i : v) if (i.side == a) for (int h = 0; h < 2; h++) for (size_t c = 0; c < i.m[h].size(); c++) sum[c] += i.m[h][c]; for (int s : sum) if (s > (a ? NB : NA)) return false; }
        for (int tr = 0; tr < 60; tr++) {
            vector<std::pair<int, It *>> q; for (auto &i : v) q.push_back({-(i.m[1].empty() ? 0 : 1000) - i.need * 10 - rnd(tr * 6 + 1), &i}); std::sort(q.begin(), q.end(), [](auto &a, auto &b) { return a.first < b.first; });
            vector<vector<char>> busy(64, vector<char>((size_t)ii)); z.reg.assign((size_t)E, {-1, -1}); bool ok = true;
            /* callee-saved registers last; b2, b14 (the image's data page) and b15 (stack) are not for values */
            static const int A[] = {4, 6, 8, 16, 18, 20, 22, 24, 26, 28, 30, 2, 10, 12, 14, 5, 7, 9, 17, 19, 21, 23, 25, 27, 29, 31, 3, 1, 0, 11, 13, 15}; static const int B[] = {4, 6, 8, 16, 18, 20, 22, 24, 26, 28, 30, 10, 12, 5, 7, 9, 17, 19, 21, 23, 25, 27, 29, 31, 11, 13, 0, 1, 3};
            for (auto &w : q) {
                It &i = *w.second; bool pr = !i.m[1].empty(); int got = -1, gs = INT_MAX; const int *R = i.side ? B : A; int n = i.side ? NB : NA;
                for (int j = 0; j < n; j++) { int r = R[j] + 32 * i.side; if (pr && (R[j] & 1)) continue; if (pr && i.side && R[j] == 2) continue; bool free = true; int used = 0; for (int h = 0; h < 1 + pr && free; h++) for (int c = 0; c < ii; c++) { if (busy[(size_t)(r + h)][(size_t)c]) { used++; if (i.m[h][(size_t)c]) { free = false; break; } } }
                    if (!free) continue; int sc = (pr ? 0 : (R[j] & 1 ? 0 : 3)) + (R[j] >= 10 && R[j] <= 15 && !used ? 20 : 0) - used; if (sc < gs) { gs = sc; got = r; } }
                if (got < 0) { ok = false; break; }
                for (int h = 0; h < 1 + pr; h++) for (int c = 0; c < ii; c++) busy[(size_t)(got + h)][(size_t)c] |= i.m[h][(size_t)c];
                if (i.e < 0) z.breg = got; else if (inv(i.e)) z.reg[(size_t)i.e][(size_t)i.side] = got; else z.reg[(size_t)i.e][0] = got;
            }
            if (ok) return true;
        }
        return false;
    }
};
static int resmii(const Kernel &k)
{
    int m = 0, s = 1, l = 0, all = 1, al = 0, na = 0; for (auto &o : k.op) { if (o.i.units == M) m++; else { all++; if (o.i.units == S) s++; if (o.i.units == L) l++; } if (o.mem) { if (o.nonal) na++; else al++; } }
    return std::max({k.minii, (m + 1) / 2, (s + 1) / 2, (l + 1) / 2, (all + 5) / 6, na + (al + 1) / 2, 1});
}

/* ---- the output ---- */
static string rn(int r) { return (r < 32 ? "a" : "b") + std::to_string(r & 31); }
struct Emit {
    const Kernel &k; const Sol &z;
    int fl(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
    string reg(const Src &s, int side) { if (s.imm) return s.text; int e = s.e; return rn(k.e[(size_t)e].kind == INV ? z.reg[(size_t)e][(size_t)side] : z.reg[(size_t)e][0] + s.h); }
    string pr(int r) { return rn(r + 1) + ":" + rn(r); }
    string insn(int o, bool flat)
    {
        const Op &p = k.op[(size_t)o]; int a = z.oside[(size_t)o]; string u = z.unit[(size_t)o] == L ? "l" : z.unit[(size_t)o] == S ? "s" : z.unit[(size_t)o] == M ? "m" : "d"; u += a ? "2" : "1"; char b[200];
        if (p.mem) {
            int dt = p.store ? p.data : p.de, sz = msize(p.mn); const Ent &B = k.e[(size_t)p.base]; string base = rn(B.kind == INV ? z.reg[(size_t)p.base][(size_t)a] : z.reg[(size_t)p.base][0]), adr;
            if (p.idx.e >= 0) adr = p.post ? "*" + base + "++[" + reg(p.idx, a) + "]" : "*+" + base + "(" + reg(p.idx, a) + ")";
            else if (p.post) { if (p.off % sz || p.off / sz > 31) die(k.name + ": step"); adr = "*" + base + "++[" + std::to_string(p.off / sz) + "]"; }
            else {
                int off = p.off; for (int q = 0; q < (int)k.op.size(); q++) if (k.op[(size_t)q].post && k.op[(size_t)q].base == p.base) { if (k.op[(size_t)q].idx.e >= 0) die("offset with a register step"); int d = z.t[(size_t)o] - 1 - z.t[(size_t)q]; off -= k.op[(size_t)q].off * (flat ? (d >= 0) : fl(d, z.ii) + 1); }
                if (off % sz || std::abs(off) / sz > 31) die(k.name + ": offset"); adr = string("*") + (off < 0 ? "-" : "+") + base + "[" + std::to_string(std::abs(off) / sz) + "]"; }
            int dr = k.e[(size_t)dt].kind == INV ? z.reg[(size_t)dt][(size_t)z.eside[(size_t)dt]] : z.reg[(size_t)dt][0]; string dd = k.e[(size_t)dt].pair ? pr(dr) : rn(dr + (p.dh == 1)); string T = z.eside[(size_t)dt] ? "t2" : "t1";
            snprintf(b, sizeof b, "%s\t.%s%s\t%s, %s", p.mn.c_str(), u.c_str(), T.c_str(), p.store ? dd.c_str() : adr.c_str(), p.store ? adr.c_str() : dd.c_str()); return b;
        }
        string args; vector<Src> s = p.src; bool x = false; for (auto &q : s) if (!q.imm && k.e[(size_t)q.e].kind != INV && z.eside[(size_t)q.e] != a) x = true;
        if (z.swapped[(size_t)o]) std::swap(s[0], s[1]);
        for (auto &q : s) args += reg(q, a) + ", "; int d = z.reg[(size_t)p.de][0]; args += p.dh == 2 ? pr(d) : rn(d + p.dh);
        return p.mn + "\t." + u + (x ? "x" : "") + "\t" + args;
    }
    struct Pk { vector<string> i; };
    static void packets(const vector<Pk> &v) { int nop = 0; auto fl_ = [&] { while (nop) { int n = std::min(nop, 9); printf("\tnop\t%d\n", n); nop -= n; } }; for (auto &p : v) { if (p.i.empty()) { nop++; continue; } fl_(); for (size_t j = 0; j < p.i.size(); j++) printf("%s\t%s\n", j ? "||" : "", p.i[j].c_str()); } fl_(); }
    static size_t words(const vector<Pk> &v) { size_t n = 0; bool nop = false; int run = 0; for (auto &p : v) { if (p.i.empty()) { if (!nop || ++run > 9) { n++; run = 1; } nop = true; } else { n += p.i.size(); nop = false; } } return n; }
    void run(double secs)
    {
        const char *nm = k.name.c_str(); int ii = z.ii, sc = z.sc, N = (int)k.op.size(), tb = sc * ii - 6, nmem = 0; for (auto &o : k.op) nmem += o.mem;
        printf("\n; %s: %d instructions, %d cycles per iteration (the units allow %d), %d iterations overlap\n;   k:", nm, N + 1, ii, resmii(k), sc); (void)secs; (void)nmem;
        for (int e : k.live) printf(" %s", k.e[(size_t)e].name.c_str());
        printf("\n\t.global\t%s\n\t.section .text.%s,\"ax\",@progbits\n\t.align\t5\n%s:\n", nm, nm, nm);
        vector<int> save; { vector<char> u(64); auto mark = [&](int r, int n) { if (r >= 0) for (int i = 0; i < n; i++) u[(size_t)(r + i)] = 1; }; for (size_t e = 0; e < k.e.size(); e++) { mark(z.reg[e][0], 1 + k.e[e].pair); mark(z.reg[e][1], 1); } mark(z.breg, 1); for (int r = 0; r < 64; r++) if (u[(size_t)r] && (((r & 31) >= 10 && (r & 31) <= 15) || r == 35)) save.push_back(r); }
        int frame = (int)(save.size() + 3) / 2 * 8; string bdec = string("bdec\t.s") + (z.bside ? "2" : "1") + "\t";
        vector<Pk> h; h.push_back({{"mv\t.s1\ta4, a0", "mv\t.l2x\ta4, b1", "mvc\t.s2\tcsr, b2"}}); h.push_back({{"and\t.l2\t-2, b2, b5", "addk\t.s2\t-" + std::to_string(frame) + ", b15"}});
        h.push_back({{"mvc\t.s2\tb5, csr", "stw\t.d2t2\tb2, *+b15[1]"}}); h.push_back({{"mv\t.s2\tb4, b2", "cmpgt\t.l2\t" + std::to_string(sc) + ", b4, b0", "stw\t.d2t1\ta0, *+b15[2]"}});
        for (size_t i = 0; i < save.size(); i++) h.push_back({{string("stw\t.d2") + (save[i] < 32 ? "t1" : "t2") + "\t" + rn(save[i]) + ", *+b15[" + std::to_string(i + 3) + "]"}});
        vector<std::pair<int, string>> la, lb; for (size_t i = 0; i < k.live.size(); i++) { int e = k.live[i]; for (int j = 0; j < 2; j++) { int r = z.reg[(size_t)e][(size_t)j]; if (r < 0) continue; if (r < 32) la.push_back({r == 0, "ldw\t.d1t1\t*+a0[" + std::to_string(i) + "], " + rn(r)}); else lb.push_back({r == 33 ? 2 : r == 32, "ldw\t.d2t2\t*+b1[" + std::to_string(i) + "], " + rn(r)}); } }
        /* a0, b0 and b1 are read until the last load and the branch: their own loads come last */
        std::stable_sort(la.begin(), la.end(), [](auto &x, auto &y) { return x.first < y.first; }); std::stable_sort(lb.begin(), lb.end(), [](auto &x, auto &y) { return x.first < y.first; });
        size_t nl = std::max(la.size(), lb.size()); size_t brk = nl > 1 ? nl - 1 : 0;   /* the branch to the plain loop with the last loads */
        for (size_t i = 0; i < std::max<size_t>(nl, 1); i++) { Pk p; if (i + la.size() >= nl) p.i.push_back(la[i + la.size() - nl].second); if (i + lb.size() >= nl) p.i.push_back(lb[i + lb.size() - nl].second); if (i == brk) p.i.push_back("[b0]\tb\t.s2\t.Lflat_" + k.name); h.push_back(p); }
        auto cnt = [&](int c) { return z.bside ? "add\t.l2\t" + std::to_string(c) + ", b2, " + rn(z.breg) : "add\t.l1x\t" + std::to_string(c) + ", b2, " + rn(z.breg); };
        for (int i = 0; i < 4; i++) h.push_back({}); h.push_back({{cnt(-sc - 1)}});
        size_t w0 = words(h); vector<Pk> pro; int P = (sc - 1) * ii;
        for (int g = 0; g < P; g++) { Pk p; for (int o = 0; o < N; o++) if (z.t[(size_t)o] <= g && (g - z.t[(size_t)o]) % ii == 0) p.i.push_back(insn(o, false)); if (g >= tb && (g - tb) % ii == 0) p.i.push_back(bdec + ".Lloop_" + k.name + ", " + rn(z.breg)); pro.push_back(p); }
        /* parallel NOPs so that the loop starts a fetch packet */
        size_t pad = (8 - (w0 + words(pro)) % 8) % 8; for (auto &p : pro) while (pad && !p.i.empty() && p.i.size() < 8) { p.i.push_back("nop"); pad--; }
        for (auto &p : h) while (pad && !p.i.empty() && p.i.size() < 8) { p.i.push_back("nop"); pad--; }
        packets(h); packets(pro); printf(".Lloop_%s:\n", nm);
        vector<Pk> ker, epi, flat; for (int c = 0; c < ii; c++) { Pk p; for (int o = 0; o < N; o++) if (z.t[(size_t)o] % ii == c) p.i.push_back(insn(o, false)); if ((tb % ii + ii) % ii == c) p.i.push_back(bdec + ".Lloop_" + k.name + ", " + rn(z.breg)); if (p.i.empty()) p.i.push_back("nop"); ker.push_back(p); } packets(ker);
        int end = 0; for (int o = 0; o < N; o++) end = std::max(end, z.t[(size_t)o] + std::max(1, k.op[(size_t)o].i.lat));
        for (int e = ii; e < end; e++) { Pk p; for (int o = 0; o < N; o++) if (z.t[(size_t)o] >= e && (z.t[(size_t)o] - e) % ii == 0) p.i.push_back(insn(o, false)); epi.push_back(p); }
        printf("; epilog\n"); packets(epi); printf(".Ldone_%s:\n", nm);
        vector<Pk> f; f.push_back({{"ldw\t.d2t2\t*+b15[2], b2"}}); for (int i = 0; i < 4; i++) f.push_back({}); for (size_t i = 0; i < k.live.size(); i++) { int e = k.live[i]; if (k.e[(size_t)e].kind != VAR) continue; int r = z.reg[(size_t)e][0]; f.push_back({{string("stw\t.d2") + (r < 32 ? "t1\t" : "t2\t") + rn(r) + ", *+b2[" + std::to_string(i) + "]"}}); }
        for (size_t i = 0; i < save.size(); i++) f.push_back({{string("ldw\t.d2") + (save[i] < 32 ? "t1" : "t2") + "\t*+b15[" + std::to_string(i + 3) + "], " + rn(save[i])}});
        f.push_back({{"ldw\t.d2t2\t*+b15[1], b2"}}); f.push_back({});
        for (size_t i = 0; i < save.size(); i++) if (save[i] == 35) for (size_t w = save.size() - i + 2; w < 5; w++) f.push_back({});       /* b3 itself may have been saved: it arrives 5 cycles after its load */
        f.push_back({{"b\t.s2\tb3"}}); f.push_back({}); f.push_back({}); f.push_back({{"mvc\t.s2\tb2, csr"}}); f.push_back({{"addk\t.s2\t" + std::to_string(frame) + ", b15"}}); f.push_back({}); packets(f);
        int len = std::max(end, 6); auto busy = [&](int c) { int n = 0; for (int o = 0; o < N; o++) if (z.t[(size_t)o] == c) { n++; if (z.unit[(size_t)o] == S && z.oside[(size_t)o] == z.bside) return true; } return n > 7; }; while (busy(len - 6)) len++;
        printf(".Lflat_%s:\t\t; n < %d\n", nm, sc); vector<Pk> g; g.push_back({{cnt(-2)}}); packets(g); printf(".Lfl_%s:\n", nm);
        for (int c = 0; c < len; c++) { Pk p; for (int o = 0; o < N; o++) if (z.t[(size_t)o] == c) p.i.push_back(insn(o, true)); if (c == len - 6) p.i.push_back(bdec + ".Lfl_" + k.name + ", " + rn(z.breg)); flat.push_back(p); }
        packets(flat); printf("\tb\t.s2\t.Ldone_%s\n\tnop\t5\n", nm);
    }
};

int main(int c, char **v)
{
    if (c < 2) die("usage: sched kernels.la [seconds] [kernel]"); double lim = c > 2 ? atof(v[2]) : 20; string only = c > 3 ? v[3] : ""; bool bad = false;
    printf("; Made by make.sh here (gen_la.py, then sched.cpp). Do not edit: change gen_la.py and run make.sh.\n");
    for (Kernel &k : parse(v[1])) {
        if (!only.empty() && k.name != only) continue;
        rng.seed(1); Sol z; bool ok = false; int lo = resmii(k);
        for (int ii = lo; ii < lo + 12 && !ok; ii++) {
            Search s(k, ii); auto t0 = std::chrono::steady_clock::now(); long nside = 0, nplace = 0, nsched = 0; int bestlen = INT_MAX; double found = 0;
            for (;;) {
                double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); if (el > lim || (ok && el > found * 1.5 + lim / 20)) break;
                if (!s.sides()) continue; nside++; if (!s.graph()) continue;
                for (int tr = 0; tr < 12; tr++) {
                    nplace++; if (!s.place()) continue; nsched++; s.compact(); int mn = *std::min_element(s.t.begin(), s.t.end()); vector<int> keep = s.t;
                    for (int &x : s.t) x -= mn; int len = 0; for (int o = 0; o < s.N; o++) len = std::max(len, s.t[(size_t)o] + k.op[(size_t)o].i.lat + 1);
                    Sol y; y.ii = ii; if (len >= bestlen) continue;
                    /* the branch slot is fixed at (ii - 6) mod ii: rotate the origin only by whole intervals */
                    int sh = ((mn % ii) + ii) % ii; for (int &x : s.t) x += sh; if (!s.alloc(y)) continue;
                    y.sc = std::max(*std::max_element(s.t.begin(), s.t.end()) / ii + 1, (6 + ii - 1) / ii); y.eside = s.eside; y.oside = s.oside; y.t = s.t; y.unit = s.unit; y.bside = s.bside; y.swapped.resize((size_t)s.N);
                    for (int o = 0; o < s.N; o++) { bool sw; s.cross(o, sw); y.swapped[(size_t)o] = sw; } z = y; bestlen = len; if (!ok) found = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); ok = true;
                }
            }
            fprintf(stderr, "%-10s ii %2d (min %2d): %s  sides %ld, placed %ld of %ld, length %d, overlap %d, %.1f s\n", k.name.c_str(), ii, lo, ok ? "found" : "-", nside, nsched, nplace, ok ? bestlen : 0, z.sc, found);
        }
        if (!ok) { fprintf(stderr, "%s: no schedule\n", k.name.c_str()); bad = true; continue; }
        Emit{k, z}.run(lim);
    }
    return bad;
}

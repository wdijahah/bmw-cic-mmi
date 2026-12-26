/*
 * c64sim: an instruction-level simulator of the plain C64x core, enough to run a decoder blob on a PC.
 *
 * It reads GNU objdump's text ("-D -b binary -m tic6x --adjust-vma=..."), so the instruction decoding is binutils'.
 * Modelled: execute packets, delay slots of every result, predicates, branches (with multi-cycle NOPs cut short),
 * the QDMA as an instant copy, the cross-path stall and the stall of a branch to a packet that spans two fetch
 * packets. NOT modelled in the cycle counts: caches, SDRAM and L2 wait states, memory bank conflicts (Sim::cache counts
 * cache misses apart, with rough costs). Interrupts can be injected (Sim::irq). Its cycle counts are
 * therefore the core's own work only: good for comparing two builds, not a statement about the car.
 */
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>
#include <fstream>
#include <regex>

namespace c64 {
typedef uint32_t u32; typedef int32_t i32; typedef uint64_t u64; typedef int64_t i64; typedef uint8_t u8;

#define C64_OPS(X) X(nop) X(mvk) X(mvkh) X(addk) X(mv) X(neg) X(zero) X(not_) X(add) X(addu) X(sub) X(subu) X(and_) X(or_) X(xor_) \
 X(andn) X(cmpeq) X(cmpgt) X(cmpgtu) X(cmplt) X(cmpltu) X(shl) X(shr) X(shru) X(ext) X(extu) X(clr) X(set) X(abs_) X(lmbd) X(norm) \
 X(subc) X(sadd) X(ssub) X(addab) X(addah) X(addaw) X(addad) X(subab) X(subah) X(subaw) \
 X(add2) X(sub2) X(add4) X(sub4) X(sadd2) X(saddu4) X(avgu4) X(avg2) X(max2) X(min2) X(maxu4) X(minu4) X(subabs4) X(abs2) \
 X(cmpeq2) X(cmpeq4) X(cmpgt2) X(cmpgtu4) X(shr2) X(shru2) X(shlmb) X(shrmb) X(swap2) X(swap4) X(rotl) X(bitr) X(deal) X(shfl) X(xpnd2) X(xpnd4) \
 X(pack2) X(packh2) X(packlh2) X(packhl2) X(packl4) X(packh4) X(unpklu4) X(unpkhu4) X(spack2) X(spacku4) X(mvd) \
 X(mpy) X(mpyu) X(mpysu) X(mpyus) X(mpyh) X(mpyhu) X(mpyhl) X(mpyhlu) X(mpylh) X(mpylhu) X(mpyhsu) X(mpyhuls) X(mpyhslu) X(mpyluhs) X(mpylshu) X(mpy2) X(mpyu4) X(mpysu4) \
 X(mpyhi) X(mpyli) X(mpyhir) X(mpylir) X(dotp2) X(dotpn2) X(dotpu4) X(dotpsu4) X(smpy) X(sshl) \
 X(ldb) X(ldbu) X(ldh) X(ldhu) X(ldw) X(lddw) X(ldnw) X(ldndw) X(stb) X(sth) X(stw) X(stdw) X(stnw) X(stndw) \
 X(b) X(bnop) X(bdec) X(bpos) X(addkpc) X(mvc) X(BAD)
enum Op {
#define X(n) OP_##n,
C64_OPS(X)
#undef X
};
static const char *const op_names[] = {
#define X(n) #n,
C64_OPS(X)
#undef X
};

struct Opnd { enum K : u8 { NONE, REG, PAIR, IMM, CTRL } k = NONE; u8 r = 0; i64 v = 0; };
struct Mem { u8 base = 0, mode = 0; bool regoff = false; u8 roff = 0; i32 off = 0; };   /* mode 0 +off, 1 pre, 2 post */
struct Insn {
    u32 addr = 0; Op op = OP_BAD; int8_t cond = -1; bool condz = false, par = false; Opnd a, b, c, d; Mem m; u8 xreg = 255; u8 scale = 1;
};

struct Sim {
    std::vector<u8> l2 = std::vector<u8>(0x40000), sdram = std::vector<u8>(0x02000000);
    u32 r[64] = {}; u32 csr = 1;
    u64 cyc = 0, eps = 0, insns = 0, xstall = 0, bstall = 0, qdma_bytes = 0, qdma_n = 0;
    u32 q[5] = {};
    std::vector<Insn> code; std::unordered_map<u32, u32> at;
    std::vector<i32> i_l2, i_sd;                        /* address / 4 -> first instruction */
    std::function<bool(Sim &, u32)> host;                 /* a call outside the code: false = unknown */
    std::map<u32, u64> prof; bool profile = false; std::map<u32, std::string> syms; std::vector<u64> heat; size_t heat_i = 0; u64 heat_c = 0; std::map<u32, u64> bst;      /* bst: branch stalls by target */

    struct Pend { u8 r; u32 v; }; Pend pend[16][24]; int np[16] = {};
    u64 wrote[64] = {};
    /* irq: about every irq-th cycle that may take an interrupt (GIE set, no branch in flight) one is taken: all
     * results in flight arrive before the next packet, as on the chip. Code that reuses a register while its old value
     * is still needed breaks. min_sp: the deepest stack pointer. */
    u32 irq = 0, rng = 12345, min_sp = 0xffffffffu; u64 irqs = 0;
    /* cache: count misses of a DM642-like memory: L1P 16 KB direct-mapped, 32-byte lines; L1D 16 KB 2-way, 64; the part of
     * L2 that is cache, 64 KB 4-way, 128 (its size in the car is an assumption). Data moved by QDMA is not seen. The costs
     * (cycles) are round guesses: they rank layouts and say nothing exact about the car. */
    bool cache = false; enum { C_P2 = 8, C_PSEQ = 3, C_D2 = 7, C_SD = 80 };
    u32 l1p[512] = {}, l1d[128][2] = {}, l2c[128][4] = {}, last_p = 0; u64 mp = 0, md = 0, mp2 = 0, md2 = 0, stp = 0, std_ = 0;
    std::map<u32, std::pair<u64, u64>> cprof; std::pair<u64, u64> *cp = nullptr;
    bool l2hit(u32 a) { u32 t = a >> 7 | 1u << 31, *w = l2c[a >> 7 & 127]; for (int i = 0; i < 4; i++) if (w[i] == t) { for (; i; i--) w[i] = w[i - 1]; w[0] = t; return true; } for (int i = 3; i; i--) w[i] = w[i - 1]; w[0] = t; return false; }
    std::vector<u32> *trace = nullptr;       /* the lines fetched, in order (layout.cpp) */
    void fetch(u32 a, u32 e) {
        for (a &= ~31u; a <= e; a += 32) { if (trace && (trace->empty() || trace->back() != a)) trace->push_back(a); u32 t = a >> 5 | 1u << 31, &w = l1p[a >> 5 & 511]; if (w == t) continue; w = t; mp++; u32 c = last_p + 32 == a ? C_PSEQ : C_P2; last_p = a;
            if (a >= 0x80000000u && !l2hit(a)) { mp2++; c += C_SD; } stp += c; if (cp) cp->first += c; } }
    void data(u32 a, bool store) {
        if (a >= 0x01800000u && a < 0x80000000u) return; u32 t = a >> 6 | 1u << 31, *w = l1d[a >> 6 & 127]; if (w[0] == t) return; if (w[1] == t) { std::swap(w[0], w[1]); return; }
        u32 c = store ? 0 : C_D2; if (a >= 0x80000000u && !l2hit(a)) { md2++; c += C_SD; } if (!store) { w[1] = w[0]; w[0] = t; md++; } std_ += c; if (cp) cp->second += c; }
    struct St { Op op; u32 a, v, h; } st[2]; int nst = 0;

    [[noreturn]] void die(u32 pc, const std::string &m) {
        fprintf(stderr, "c64sim: pc %08x cycle %llu: %s (B3 %08x B15 %08x)\n", pc, (unsigned long long)cyc, m.c_str(), r[35], r[47]);
        exit(2);
    }
    u8 *p(u32 a, u32 n = 1) {
        if (a + n <= l2.size()) return &l2[a];
        if (a >= 0x80000000u && a - 0x80000000u + n <= sdram.size()) return &sdram[a - 0x80000000u];
        fprintf(stderr, "c64sim: bad address %08x\n", a); die(cur, "memory");
    }
    u32 cur = 0;
    template <class T> T rd(u32 a) { T v; memcpy(&v, p(a, sizeof(T)), sizeof(T)); return v; }
    template <class T> void wr(u32 a, T v) { memcpy(p(a, sizeof(T)), &v, sizeof(T)); }

    /* ---- objdump text -> instructions ---- */
    static int reg(const std::string &s) {
        if (s.size() < 2 || (s[0] != 'a' && s[0] != 'b') || !isdigit(s[1])) return -1;
        for (size_t i = 1; i < s.size(); i++) if (!isdigit(s[i])) return -1;
        int n = atoi(s.c_str() + 1); return n < 32 ? n + (s[0] == 'b' ? 32 : 0) : -1;
    }
    static Opnd opnd(const std::string &s) {
        Opnd o; size_t c = s.find(':');
        if (c != std::string::npos) { o.k = Opnd::PAIR; o.r = (u8)reg(s.substr(c + 1)); return o; }
        int n = reg(s);
        if (n >= 0) { o.k = Opnd::REG; o.r = (u8)n; return o; }
        if (s == "csr") { o.k = Opnd::CTRL; return o; }
        char *e; o.k = Opnd::IMM; o.v = strtoll(s.c_str(), &e, 0); if (*e && *e != ' ') o.k = Opnd::NONE; return o;
    }
    void load_dis(const char *path) {
        static std::map<std::string, Op> names;
        if (names.empty()) for (int i = 0; i <= OP_BAD; i++) { std::string n = op_names[i]; if (n.back() == '_') n.pop_back(); names[n] = (Op)i; }
        std::ifstream f(path); std::string l; if (!f) { perror(path); exit(1); }
        while (std::getline(f, l)) {
            size_t c = l.find(":\t"); if (c == std::string::npos) continue;
            Insn in; in.addr = (u32)strtoul(l.c_str(), 0, 16);
            size_t t = l.find('\t', c + 2); if (t == std::string::npos) continue;
            u32 word = (u32)strtoul(l.c_str() + c + 2, 0, 16); in.par = word & 1;
            std::string s = l.substr(t + 1);
            if (!s.compare(0, 3, "|| ")) s = s.substr(3);
            if (s[0] == '[') { size_t e = s.find(']'); bool z = s[1] == '!'; in.cond = (int8_t)reg(s.substr(z ? 2 : 1, e - (z ? 2 : 1))); in.condz = z; s = s.substr(e + 2); }
            size_t sp = s.find(' '); std::string m = s.substr(0, sp), rest = sp == std::string::npos ? "" : s.substr(sp + 1);
            std::string unit; if (rest[0] == '.') { size_t e = rest.find(' '); unit = rest.substr(1, e - 1); rest = e == std::string::npos ? "" : rest.substr(e + 1); }
            auto it = names.find(m); in.op = it == names.end() ? OP_BAD : it->second;
            std::vector<std::string> a; int depth = 0; std::string w;
            for (char ch : rest) { if (ch == '(' || ch == '[') depth++; if (ch == ')' || ch == ']') depth--; if (ch == ',' && !depth) { a.push_back(w); w.clear(); } else w += ch; }
            if (!w.empty()) a.push_back(w);
            if (in.op >= OP_ldb && in.op <= OP_stndw) {
                bool st = in.op >= OP_stb; if (a.size() != 2) in.op = OP_BAD;
                else { in.d = opnd(a[st ? 0 : 1]); if (!mem(a[st ? 1 : 0], in)) in.op = OP_BAD; }
            } else if (in.op == OP_nop) { in.a.v = a.empty() ? 1 : atoi(a[0].c_str()); }
            else {
                if (a.size() > 0) in.a = opnd(a[0]); if (a.size() > 1) in.b = opnd(a[1]); if (a.size() > 2) in.c = opnd(a[2]); if (a.size() > 3) in.d = opnd(a[3]);
                if (a.size() > 4) in.op = OP_BAD;
            }
            if (word == 0 || word == 1) { in.op = OP_nop; in.a.v = 1; }
            if (unit.size() == 3 && (unit[2] == 'X')) {   /* the operand from the other side */
                u8 side = unit[1] == '1' ? 0 : 32;
                for (Opnd *o : {&in.a, &in.b}) if ((o->k == Opnd::REG || o->k == Opnd::PAIR) && (o->r & 32) != side) { if (o == &in.a || a.size() > 2 || in.op == OP_mv) in.xreg = o->r; }
            }
            at[in.addr] = (u32)code.size(); code.push_back(in);
        }
    }
    bool mem(std::string s, Insn &in) {
        Mem &m = in.m; if (s[0] != '*') return false; s = s.substr(1); int sign = 1; m.mode = 0;
        static const std::map<Op, int> sz = {{OP_ldb,1},{OP_ldbu,1},{OP_stb,1},{OP_ldh,2},{OP_ldhu,2},{OP_sth,2},{OP_ldw,4},{OP_stw,4},{OP_ldnw,4},{OP_stnw,4},{OP_lddw,8},{OP_stdw,8},{OP_ldndw,8},{OP_stndw,8}};
        if (!s.compare(0, 2, "++")) { m.mode = 1; s = s.substr(2); } else if (!s.compare(0, 2, "--")) { m.mode = 1; sign = -1; s = s.substr(2); }
        else if (s[0] == '+') s = s.substr(1); else if (s[0] == '-') { sign = -1; s = s.substr(1); }
        size_t e = 1; while (e < s.size() && isdigit(s[e])) e++;
        int b = reg(s.substr(0, e)); if (b < 0) return false; m.base = (u8)b; s = s.substr(e);
        if (!s.compare(0, 2, "++")) { m.mode = 2; s = s.substr(2); } else if (!s.compare(0, 2, "--")) { m.mode = 2; sign = -1; s = s.substr(2); }
        int scale = 1; if (s.empty()) { m.off = 0; return true; }
        if (s[0] == '[') scale = sz.at(in.op);
        std::string o = s.substr(1, s.size() - 2); int rr = reg(o);
        if (rr >= 0) { m.regoff = true; m.roff = (u8)rr; m.off = sign * scale; } else m.off = sign * scale * atoi(o.c_str());
        return true;
    }
    i32 find(u32 pc) { u32 w = pc >> 2; if (w < i_l2.size()) return i_l2[w]; w = (pc - 0x80000000u) >> 2; return w < i_sd.size() ? i_sd[w] : -1; }
    void index() {
        i_l2.assign(l2.size() / 4, -1); i_sd.assign(sdram.size() / 4, -1);
        for (size_t i = 0; i < code.size(); i++) { u32 a = code[i].addr; if (a < l2.size()) i_l2[a >> 2] = (i32)i; else if (a >= 0x80000000u && (a & 0x7fffffffu) < sdram.size()) i_sd[(a & 0x7fffffffu) >> 2] = (i32)i; }
    }

    /* ---- execution ---- */
    u32 V(const Opnd &o) { return o.k == Opnd::REG || o.k == Opnd::PAIR ? r[o.r] : (u32)o.v; }
    i64 L(const Opnd &o) { if (o.k == Opnd::PAIR) return (i64)((((u64)r[o.r + 1] & 0xff) << 32 | r[o.r]) << 24) >> 24; if (o.k == Opnd::REG) return (i32)r[o.r]; return o.v; }
    u64 UL(const Opnd &o) { if (o.k == Opnd::PAIR) return ((u64)r[o.r + 1] & 0xff) << 32 | r[o.r]; if (o.k == Opnd::REG) return r[o.r]; return (u32)o.v; }
    void W(u8 reg_, u32 v, int delay) { int s = (int)((cyc + 1 + delay) & 15); pend[s][np[s]++] = {reg_, v}; }
    void WL(const Opnd &o, u64 v, int d) { W(o.r, (u32)v, d); if (o.k == Opnd::PAIR) W(o.r + 1, (u32)(v >> 32) & 0xff, d); }
    void WD(const Opnd &o, u64 v, int d) { W(o.r, (u32)v, d); W(o.r + 1, (u32)(v >> 32), d); }
    static u32 B(u32 x, int i) { return x >> (8 * i) & 255; } static i32 H(u32 x, int i) { return (int16_t)(x >> (16 * i)); } static u32 HU(u32 x, int i) { return x >> (16 * i) & 0xffff; }
    static u32 P2(u32 h, u32 l) { return h << 16 | (l & 0xffff); }
    static i32 S16(i64 v) { return (i32)(v < -32768 ? -32768 : v > 32767 ? 32767 : v); } static u32 U8(i32 v) { return v < 0 ? 0 : v > 255 ? 255 : (u32)v; }
    static u32 satw(i64 v) { return (u32)(i32)(v > INT32_MAX ? INT32_MAX : v < INT32_MIN ? INT32_MIN : v); }
    template <class F> static u32 b4(F f) { u32 v = 0; for (int i = 0; i < 4; i++) v |= (f(i) & 255u) << (8 * i); return v; }
    template <class F> static u32 h2(F f) { return P2((u32)f(1), (u32)f(0)); }

    void qdma(u32 opt) {
        u32 es = opt >> 27 & 3, sz = es == 0 ? 4 : es == 1 ? 2 : 1, rows = (q[1] >> 16) + 1, n = q[1] & 0xffff, src = q[0], dst = q[2]; i32 idx = (int16_t)(q[3] >> 16);
        bool s2 = opt >> 26 & 1, d2 = opt >> 23 & 1; u32 sum = opt >> 24 & 3, dum = opt >> 21 & 3;
        if ((src | dst) & (sz - 1)) die(cur, "QDMA alignment");
        for (u32 y = 0; y < rows; y++) {
            for (u32 x = 0; x < n; x++) { memcpy(p(dst, sz), p(src, sz), sz); if (sum == 1) src += sz; if (dum == 1) dst += sz; }
            if (s2) src += idx; if (d2) dst += idx;
        }
        qdma_bytes += (u64)rows * n * sz; qdma_n++;
    }
    void store_io(u32 a, u32 v) { if (a >= 0x02000000u && a < 0x02000014u) { q[(a - 0x02000000u) / 4 - 1] = v; } else if (a == 0x02000020u) qdma(v); else if (a >= 0x02000000 && a < 0x02000030) die(cur, "EDMA register"); }
    static bool io(u32 a) { return a >= 0x01800000u && a < 0x03000000u; }

    /* call fn(args...) on the simulated core; returns A4 */
    u32 call(u32 fn, std::vector<u32> a) {
        static const u8 ar[10] = {4, 36, 6, 38, 8, 40, 10, 42, 12, 44};
        const u32 RET = 0x9ffffff0u; u32 sp = 0x81ff0000u - 8 * 16;
        u32 keep[64]; for (int i = 10; i < 16; i++) { r[i] = 0xA0000000u + i; r[32 + i] = 0xB0000000u + i; }
        r[47] = sp; r[46] = 0xB1400000u; memcpy(keep, r, sizeof r);
        for (size_t i = 0; i < a.size(); i++) if (i < 10) { r[ar[i]] = a[i]; } else wr<u32>(sp + 4 * (u32)(i - 9), a[i]);
        memcpy(keep, r, sizeof r); r[35] = RET; run(fn, RET);
        for (int i = 10; i < 16; i++) for (int s = 0; s < 64; s += 32) if (r[s + i] != keep[s + i]) { fprintf(stderr, "%c%d: %08x, was %08x\n", s ? 'B' : 'A', i, r[s + i], keep[s + i]); die(fn, "callee-saved register changed"); }
        return r[4];
    }
    void run(u32 pc, u32 stop);
};
}

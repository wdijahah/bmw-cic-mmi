#include "c64sim.h"
namespace c64 {
void Sim::run(u32 pc, u32 stop)
{
    struct Br { u64 due; u32 to; } br[8]; int nb = 0; u32 nops = 0; u64 prof_c = cyc; u32 prof_f = pc;
    for (;;) {
        int s = (int)(cyc & 15);
        for (int i = 0; i < np[s]; i++) { r[pend[s][i].r] = pend[s][i].v; }
        np[s] = 0;
        bool taken = false;
        for (int i = 0; i < nb; i++) if (br[i].due == cyc) {
            pc = br[i].to; nops = 0; taken = true;
            for (int k = i + 1; k < nb; k++) br[k - 1] = br[k]; nb--; break;
        }
        if (taken) {
            if (profile) { auto it = syms.upper_bound(pc); if (it != syms.begin()) { --it; if (it->first != prof_f) { prof[prof_f] += cyc - prof_c; prof_c = cyc; prof_f = it->first; if (cache) cp = &cprof[prof_f]; } } }
            if (pc == stop) { if (nb) die(pc, "return with a branch pending"); for (int k = 0; k < 16; k++) { cyc++; int z = (int)(cyc & 15); for (int i = 0; i < np[z]; i++) r[pend[z][i].r] = pend[z][i].v; np[z] = 0; } prof[prof_f] += cyc - prof_c; return; }
            if (find(pc) < 0) {
                /* a function of the car's DSP image: the host's stand-in, then back to B3 */
                if (nb || !host || !host(*this, pc)) die(pc, "call outside the blob");
                br[nb++] = {cyc + 1, r[35]}; cyc++; continue;
            }
        }
        if (nops) { nops--; cyc++; continue; }
        if (irq && (csr & 1) && !nb && (rng = rng * 1664525u + 1013904223u, (rng >> 8) % irq == 0)) {
            irqs++;
            for (int k = 0; k < 8; k++) { cyc++; int z = (int)(cyc & 15); for (int i = 0; i < np[z]; i++) r[pend[z][i].r] = pend[z][i].v; np[z] = 0; }
        }
        if (r[47] < min_sp) min_sp = r[47];
        i32 ix = find(pc); if (ix < 0) die(pc, "no code");
        const Insn *I = &code[(size_t)ix]; int n = 1; while (I[n - 1].par) n++;
        if (n > 8) die(pc, "packet of more than 8");
        if (taken && ((pc >> 2) & 7) + n > 8) { bstall++; if (profile) bst[pc]++; }
        if (cache) fetch(pc, pc + 4u * (u32)n - 1);
        if (!heat.empty()) { heat[heat_i] += cyc - heat_c; heat_c = cyc; heat_i = (size_t)ix; }
        cur = pc; eps++; u32 maxnop = 0; bool xs = false;
        for (int k = 0; k < n; k++) {
            const Insn &in = I[k]; insns++;
            if (in.xreg != 255 && wrote[in.xreg] == cyc && cyc) xs = true;
            if (in.cond >= 0 && (r[in.cond] == 0) != in.condz) { if (in.op == OP_bnop) maxnop = std::max(maxnop, (u32)in.b.v); if (in.op == OP_addkpc) maxnop = std::max(maxnop, (u32)in.c.v); continue; }
            u32 a = V(in.a), b = V(in.b); u8 c = in.c.r, d2 = in.b.r;       /* 3-operand result, 2-operand result */
#define R3(e) W(c, (u32)(e), 0); wrote[c] = cyc + 1; break
#define R2(e) W(d2, (u32)(e), 0); wrote[d2] = cyc + 1; break
#define M3(e, t) W(c, (u32)(e), t); wrote[c] = cyc + 1 + t; break
#define D3(e, t) WD(in.c, (u64)(e), t); wrote[c] = cyc + 1 + t; break
            bool lng = in.c.k == Opnd::PAIR || in.a.k == Opnd::PAIR || in.b.k == Opnd::PAIR;
            switch (in.op) {
            case OP_nop: maxnop = std::max(maxnop, (u32)in.a.v - 1); break;
            case OP_mvk: R2(a); case OP_mv: R2(a); case OP_neg: R2(0 - a); case OP_not_: R2(~a); case OP_zero: W(in.a.r, 0, 0); break;
            case OP_mvkh: R2((a & 0xffff0000u) | (r[d2] & 0xffffu)); case OP_addk: R2(r[d2] + a);
            case OP_add: if (lng) { WL(in.c, (u64)(L(in.a) + L(in.b)), 0); break; } R3(a + b);
            case OP_addu: if (lng) { WL(in.c, UL(in.a) + UL(in.b), 0); break; } R3(a + b);
            case OP_sub: if (lng) { WL(in.c, (u64)(L(in.a) - L(in.b)), 0); break; } R3(a - b);
            case OP_subu: if (lng) { WL(in.c, UL(in.a) - UL(in.b), 0); break; } R3(a - b);
            case OP_and_: R3(a & b); case OP_or_: R3(a | b); case OP_xor_: R3(a ^ b); case OP_andn: R3(a & ~b);
            case OP_cmpeq: R3(L(in.a) == L(in.b)); case OP_cmpgt: R3(L(in.a) > L(in.b)); case OP_cmplt: R3(L(in.a) < L(in.b));
            case OP_cmpgtu: R3(UL(in.a) > UL(in.b)); case OP_cmpltu: R3(UL(in.a) < UL(in.b));
            case OP_shl: { u32 sh = b & 63; if (lng) { u64 v = in.a.k == Opnd::PAIR ? UL(in.a) : a; WL(in.c, sh > 39 ? 0 : v << sh, 0); break; } R3(sh > 31 ? 0 : a << sh); }
            case OP_shr: { u32 sh = b & 63; if (lng) { WL(in.c, (u64)(L(in.a) >> (sh > 39 ? 39 : sh)), 0); break; } R3((i32)a >> (sh > 31 ? 31 : sh)); }
            case OP_shru: { u32 sh = b & 63; if (lng) { WL(in.c, sh > 39 ? 0 : UL(in.a) >> sh, 0); break; } R3(sh > 31 ? 0 : a >> sh); }
            case OP_ext: case OP_extu: case OP_clr: case OP_set: {
                u32 x, y; u8 dst; if (in.d.k == Opnd::NONE) { x = b >> 5 & 31; y = b & 31; dst = c; } else { x = (u32)in.b.v; y = (u32)in.c.v; dst = in.d.r; }
                u32 v; if (in.op == OP_ext) v = (u32)((i32)(a << x) >> y); else if (in.op == OP_extu) v = (a << x) >> y;
                else { u32 m = x > y ? 0 : (0xffffffffu >> (31 - (y - x))) << x; v = in.op == OP_clr ? a & ~m : a | m; }
                W(dst, v, 0); wrote[dst] = cyc + 1; break; }
            case OP_abs_: R2(a == 0x80000000u ? 0x7fffffffu : (i32)a < 0 ? 0 - a : a);
            case OP_lmbd: { u32 v = (a & 1) ? b : ~b; R3(v ? (u32)__builtin_clz(v) : 32); }
            case OP_norm: { u32 v = (i32)a < 0 ? ~a : a; R2(v ? (u32)__builtin_clz(v) - 1 : 31); }
            case OP_subc: { u32 v = a - b; R3(a >= b ? (v << 1) + 1 : a << 1); }
            case OP_sadd: R3(satw((i64)(i32)a + (i32)b)); case OP_ssub: R3(satw((i64)(i32)a - (i32)b));
            case OP_sshl: R3(satw((i64)(i32)a << (b & 31)));
            case OP_addab: R3(a + b); case OP_addah: R3(a + 2 * b); case OP_addaw: R3(a + 4 * b); case OP_addad: R3(a + 8 * b);
            case OP_subab: R3(a - b); case OP_subah: R3(a - 2 * b); case OP_subaw: R3(a - 4 * b);
            case OP_add2: R3(h2([&](int i) { return HU(a, i) + HU(b, i); })); case OP_sub2: R3(h2([&](int i) { return HU(a, i) - HU(b, i); }));
            case OP_add4: R3(b4([&](int i) { return B(a, i) + B(b, i); })); case OP_sub4: R3(b4([&](int i) { return B(a, i) - B(b, i); }));
            case OP_sadd2: R3(h2([&](int i) { return S16(H(a, i) + H(b, i)); })); case OP_saddu4: R3(b4([&](int i) { return U8((i32)(B(a, i) + B(b, i))); }));
            case OP_max2: R3(h2([&](int i) { return std::max(H(a, i), H(b, i)); })); case OP_min2: R3(h2([&](int i) { return std::min(H(a, i), H(b, i)); }));
            case OP_maxu4: R3(b4([&](int i) { return std::max(B(a, i), B(b, i)); })); case OP_minu4: R3(b4([&](int i) { return std::min(B(a, i), B(b, i)); }));
            case OP_subabs4: R3(b4([&](int i) { return (u32)abs((int)B(a, i) - (int)B(b, i)); })); case OP_abs2: R2(h2([&](int i) { return S16(abs(H(a, i))); }));
            case OP_cmpeq2: R3((H(a, 0) == H(b, 0)) | (H(a, 1) == H(b, 1)) << 1); case OP_cmpgt2: R3((H(a, 0) > H(b, 0)) | (H(a, 1) > H(b, 1)) << 1);
            case OP_cmpeq4: { u32 v = 0; for (int i = 0; i < 4; i++) v |= (u32)(B(a, i) == B(b, i)) << i; R3(v); } case OP_cmpgtu4: { u32 v = 0; for (int i = 0; i < 4; i++) v |= (u32)(B(a, i) > B(b, i)) << i; R3(v); }
            case OP_shr2: { u32 sh = std::min(b & 31, 15u); R3(h2([&](int i) { return H(a, i) >> sh; })); } case OP_shru2: { u32 sh = b & 31; R3(h2([&](int i) { return sh > 15 ? 0 : HU(a, i) >> sh; })); }
            case OP_shlmb: R3(b << 8 | a >> 24); case OP_shrmb: R3(b >> 8 | a << 24);
            case OP_swap2: R2(a << 16 | a >> 16); case OP_swap4: R2((a & 0xff00ffu) << 8 | (a >> 8 & 0xff00ffu));
            case OP_pack2: R3(P2(a, b)); case OP_packh2: R3(P2(a >> 16, b >> 16)); case OP_packlh2: R3(P2(a, b >> 16)); case OP_packhl2: R3(P2(a >> 16, b));
            case OP_packl4: R3(B(a, 2) << 24 | B(a, 0) << 16 | B(b, 2) << 8 | B(b, 0)); case OP_packh4: R3(B(a, 3) << 24 | B(a, 1) << 16 | B(b, 3) << 8 | B(b, 1));
            case OP_unpklu4: R2(B(a, 1) << 16 | B(a, 0)); case OP_unpkhu4: R2(B(a, 3) << 16 | B(a, 2));
            case OP_spack2: R3(P2((u32)S16((i32)a), (u32)S16((i32)b))); case OP_spacku4: R3(U8(H(a, 1)) << 24 | U8(H(a, 0)) << 16 | U8(H(b, 1)) << 8 | U8(H(b, 0)));
            /* .M, one delay slot */
            case OP_avgu4: M3(b4([&](int i) { return (B(a, i) + B(b, i) + 1) >> 1; }), 1); case OP_avg2: M3(h2([&](int i) { return (H(a, i) + H(b, i) + 1) >> 1; }), 1);
            case OP_rotl: { u32 sh = b & 31; M3(sh ? a << sh | a >> (32 - sh) : a, 1); }
            case OP_bitr: { u32 v = 0; for (int i = 0; i < 32; i++) v |= (a >> i & 1) << (31 - i); W(d2, v, 1); wrote[d2] = cyc + 2; break; }
            case OP_deal: { u32 v = 0; for (int i = 0; i < 16; i++) v |= (a >> 2 * i & 1) << i | (a >> (2 * i + 1) & 1) << (16 + i); W(d2, v, 1); wrote[d2] = cyc + 2; break; }
            case OP_shfl: { u32 v = 0; for (int i = 0; i < 16; i++) v |= (a >> i & 1) << 2 * i | (a >> (16 + i) & 1) << (2 * i + 1); W(d2, v, 1); wrote[d2] = cyc + 2; break; }
            case OP_xpnd4: { u32 v = 0; for (int i = 0; i < 4; i++) if (a >> i & 1) v |= 255u << 8 * i; W(d2, v, 1); wrote[d2] = cyc + 2; break; }
            case OP_xpnd2: { u32 v = (a & 1 ? 0xffffu : 0) | (a & 2 ? 0xffff0000u : 0); W(d2, v, 1); wrote[d2] = cyc + 2; break; }
            case OP_mpy: M3(H(a, 0) * H(b, 0), 1); case OP_mpyu: M3(HU(a, 0) * HU(b, 0), 1); case OP_mpysu: M3(H(a, 0) * (i32)HU(b, 0), 1); case OP_mpyus: M3((i32)HU(a, 0) * H(b, 0), 1);
            case OP_mpyh: M3(H(a, 1) * H(b, 1), 1); case OP_mpyhu: M3(HU(a, 1) * HU(b, 1), 1); case OP_mpyhl: M3(H(a, 1) * H(b, 0), 1); case OP_mpyhlu: M3(HU(a, 1) * HU(b, 0), 1);
            case OP_mpylh: M3(H(a, 0) * H(b, 1), 1); case OP_mpylhu: M3(HU(a, 0) * HU(b, 1), 1); case OP_mpyhsu: M3(H(a, 1) * (i32)HU(b, 1), 1);
            case OP_mpyhuls: M3((i32)HU(a, 1) * H(b, 0), 1); case OP_mpyhslu: M3(H(a, 1) * (i32)HU(b, 0), 1); case OP_mpyluhs: M3((i32)HU(a, 0) * H(b, 1), 1); case OP_mpylshu: M3(H(a, 0) * (i32)HU(b, 1), 1);
            case OP_smpy: M3(satw((i64)H(a, 0) * H(b, 0) * 2), 1);
            /* .M, three delay slots */
            case OP_mvd: W(d2, a, 3); wrote[d2] = cyc + 4; break;
            case OP_mpy2: D3((u64)(u32)(H(a, 1) * H(b, 1)) << 32 | (u32)(H(a, 0) * H(b, 0)), 3);
            case OP_mpyu4: D3((u64)(B(a, 3) * B(b, 3) << 16 | B(a, 2) * B(b, 2)) << 32 | (B(a, 1) * B(b, 1) << 16 | B(a, 0) * B(b, 0)), 3);
            case OP_mpysu4: { auto m = [&](int i) { return (u32)((i32)(int8_t)B(a, i) * (i32)B(b, i)); }; D3((u64)P2(m(3), m(2)) << 32 | P2(m(1), m(0)), 3); }
            case OP_mpyhi: D3((i64)H(a, 1) * (i32)b, 3); case OP_mpyli: D3((i64)H(a, 0) * (i32)b, 3);
            case OP_mpyhir: M3(((i64)H(a, 1) * (i32)b + 0x4000) >> 15, 3); case OP_mpylir: M3(((i64)H(a, 0) * (i32)b + 0x4000) >> 15, 3);
            case OP_dotp2: M3(H(a, 0) * H(b, 0) + H(a, 1) * H(b, 1), 3); case OP_dotpn2: M3(H(a, 1) * H(b, 1) - H(a, 0) * H(b, 0), 3);
            case OP_dotpu4: { u32 v = 0; for (int i = 0; i < 4; i++) v += B(a, i) * B(b, i); M3(v, 3); } case OP_dotpsu4: { i32 v = 0; for (int i = 0; i < 4; i++) v += (int8_t)B(a, i) * (i32)B(b, i); M3(v, 3); }
            /* control */
            case OP_mvc: if (in.a.k == Opnd::CTRL) { R2(csr); } if (in.b.k != Opnd::CTRL) die(pc, "control register"); csr = a; break;
            case OP_b: case OP_bnop: {
                if (nb == 8) die(pc, "branches"); br[nb++] = {cyc + 6, a & ~3u}; if (in.op == OP_bnop) maxnop = std::max(maxnop, (u32)in.b.v); break; }
            case OP_bdec: if ((i32)r[d2] >= 0) { W(d2, r[d2] - 1, 0); br[nb++] = {cyc + 6, a}; } break;
            case OP_bpos: if ((i32)r[d2] >= 0) br[nb++] = {cyc + 6, a}; break;
            case OP_addkpc: W(d2, a, 0); maxnop = std::max(maxnop, (u32)in.c.v); break;
            default: {
                if (in.op == OP_BAD) die(pc, "instruction not modelled, see the .dis file");
                /* loads and stores: a store of this packet is seen by later packets only */
                u32 base = r[in.m.base], off = in.m.regoff ? r[in.m.roff] * (u32)in.m.off : (u32)in.m.off, ad = in.m.mode == 2 ? base : base + off; u8 d = in.d.r;
                if (in.m.mode) W(in.m.base, base + off, 0);
                if (cache) data(ad, in.op >= OP_stb);
#define ALN(z) if (ad & (z - 1)) die(pc, "misaligned access")
#define LDR(v) W(d, (u32)(v), 4); wrote[d] = cyc + 5; break
#define LDD(v) { u64 t_ = v; WD(in.d, t_, 4); wrote[d] = cyc + 5; wrote[d + 1] = cyc + 5; break; }
                switch (in.op) {
                case OP_ldb: LDR((i32)rd<int8_t>(ad)); case OP_ldbu: LDR(rd<u8>(ad)); case OP_ldh: ALN(2); LDR((i32)rd<int16_t>(ad)); case OP_ldhu: ALN(2); LDR(rd<uint16_t>(ad));
                case OP_ldw: ALN(4); if (io(ad)) { LDR(ad >= 0x01940000u && ad < 0x01940010u ? (u32)(cyc / 8) : 0); } LDR(rd<u32>(ad));
                case OP_ldnw: LDR(rd<u32>(ad)); case OP_lddw: ALN(8); LDD(rd<u64>(ad)) case OP_ldndw: LDD(rd<u64>(ad))
                default: st[nst++] = {in.op, ad, r[d], r[d | 1]}; if (in.op == OP_stdw || in.op == OP_stndw) { st[nst - 1].v = r[d]; st[nst - 1].h = r[d + 1]; } if (in.op == OP_sth) ALN(2); if (in.op == OP_stw) ALN(4); if (in.op == OP_stdw) ALN(8); break;
                } }
            }
        }
        for (int i = 0; i < nst; i++) { const St &t = st[i]; switch (t.op) {
            case OP_stb: wr<u8>(t.a, (u8)t.v); break; case OP_sth: wr<uint16_t>(t.a, (uint16_t)t.v); break;
            case OP_stw: if (io(t.a)) store_io(t.a, t.v); else wr<u32>(t.a, t.v); break;
            case OP_stnw: wr<u32>(t.a, t.v); break; default: wr<u64>(t.a, (u64)t.h << 32 | t.v); } }
        nst = 0; if (xs) xstall++;
        nops = maxnop; pc += 4u * (u32)n; cyc++;
    }
}
}

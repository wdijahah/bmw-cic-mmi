#ifndef HK_SCAN_H
#define HK_SCAN_H
/* Runtime discovery of a main-menu hardkey's function (TEL outside CarPlay's page), with no per-build address table.
 *
 * Outside CarPlay's own page an iDrive hardkey never reaches CTerminalUIInputHandler. It goes:
 *   CHmiMainMenuL6::controllerEvent(const CHmiEvent*)   exported; offers the key to the focused input handler, and
 *     -> CHmiMainMenuL6 hardkey switch(this, key)        if that does not take it (pressed only): key 6 (TEL) ->
 *       -> the key's function(this)                        which opens its application with
 *            CHmiApplicationManager::getInstance()->setActiveApp(imm)   (vtable +0x14)
 * B1107-501-1121A: controllerEvent 0x0821dc54, switch 0x0821d710, TEL function 0x0821fa5c (its one setActiveApp(3),
 * the BMW phone, returns to 0x0821fb02; with the phone already in front it opens none), NAV function 0x0821f5d0.
 *
 * hk_key_scan() finds the return addresses of the key function's setActiveApp calls. CPPlugin hooks the application
 * manager's setActiveApp entry and acts only on a call that returns to one of them. Anything not found exactly as
 * expected: no sites, no hook, the key stays stock.
 *
 * Steps:
 *   1. Every "mov.l/mov.w @(disp,PC),Rn ... bsrf Rn" call in controllerEvent's first HK_CE_SCAN_INSNS instructions is
 *      a candidate switch. In its first HK_SW_SCAN_INSNS instructions the key's case is one of:
 *        a. "cmp/eq #key,r0; bf/bf.s": the equal case falls through, a bsrf within 4 instructions (NAV on B1107);
 *        b. "cmp/eq #other,r0; bf.s X; cmp/eq #key,r0" (the compare in the delay slot of the branch taken when the key
 *           is not other), and at X "bf/bf.s": the equal case falls through, a bsrf within 4 instructions (TEL);
 *      that bsrf's target is the key's function. All candidates must agree on one function.
 *   2. The function ends at its first "rts; mov.l @r15+,Rn".
 *   3. In it, each "jsr @Rn" whose delay slot is "mov #imm,r5", with "mov.l @(20,Rm),Rn" (vtable +0x14) up to 3
 *      instructions before and a bsrf to CHmiApplicationManager::getInstance() up to 8 instructions before, is a
 *      setActiveApp(imm) site. 1..HK_MAX_SITES of them.
 *
 * Reads only inside the window [mem->va, mem->va + mem->len). Plain freestanding C for gcc 3.3.5 C++ (SH4) and host
 * tests; no integer division or modulo (SH4 libgcc sfuncs). Addresses are kept to 32 bits (host tests). */

enum {
    HK_SCAN_OK        = 0,
    HK_SCAN_NO_SWITCH = 1,  /* no hardkey switch with a call for the key reached from controllerEvent */
    HK_SCAN_AMBIG     = 2,  /* candidates disagree on the key's function */
    HK_SCAN_NO_END    = 3,  /* no epilogue in the function */
    HK_SCAN_NO_SITE   = 4,  /* no getInstance()->setActiveApp(imm) call in it */
    HK_SCAN_TOO_MANY  = 5,  /* more than HK_MAX_SITES such calls */
    HK_SCAN_BAD_ARGS  = 6
};
#define HK_CE_SCAN_INSNS 1024   /* controllerEvent is 1556 bytes on B1107 */
#define HK_SW_SCAN_INSNS 64     /* keys 7 and 6 are compared at instructions 21 and 23 of the switch on B1107 */
#define HK_FN_MAX_INSNS  1024   /* the TEL function is 0xb8 bytes, NAV's 0x462 on B1107 */
#define HK_MAX_SITES     4

struct hk_mem { const unsigned char* p; unsigned long va, len; };
struct hk_site { unsigned long ra; int app; };
struct hk_scan_result {
    unsigned long hk_switch, fn, fn_end;   /* for the log */
    int nsites;
    struct hk_site site[HK_MAX_SITES];
};

static int hk_in(const struct hk_mem* m, unsigned long a, unsigned long n) {
    return a >= m->va && a - m->va <= m->len && n <= m->len - (a - m->va);
}
static unsigned hk_rd16(const struct hk_mem* m, unsigned long a) {
    const unsigned char* p = m->p + (a - m->va);
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}
static unsigned long hk_rd32(const struct hk_mem* m, unsigned long a) {
    const unsigned char* p = m->p + (a - m->va);
    return ((unsigned long)p[0] | ((unsigned long)p[1] << 8) | ((unsigned long)p[2] << 16) |
            ((unsigned long)p[3] << 24)) & 0xffffffffUL;
}
/* Target of the bsrf at address a (0x0n03), its Rn loaded by mov.l/mov.w @(disp,PC) up to 3 instructions before.
   0 if a is not such a call. */
static unsigned long hk_bsrf_target(const struct hk_mem* m, unsigned long a) {
    unsigned op, n, k;
    if (!hk_in(m, a, 2)) return 0;
    op = hk_rd16(m, a);
    if ((op & 0xf0ff) != 0x0003) return 0;
    n = (op >> 8) & 15;
    for (k = 1; k <= 3; ++k) {
        unsigned long pc = a - 2 * k, la, v;
        unsigned lop;
        if (!hk_in(m, pc, 2)) return 0;
        lop = hk_rd16(m, pc);
        if (((lop >> 8) & 15) != n) continue;
        if ((lop & 0xf000) == 0xd000) {                    /* mov.l @(disp,PC),Rn */
            la = (pc & ~3UL) + 4 + ((unsigned long)(lop & 0xff) << 2);
            if (!hk_in(m, la, 4)) return 0;
            v = hk_rd32(m, la);
        } else if ((lop & 0xf000) == 0x9000) {             /* mov.w @(disp,PC),Rn, sign-extended */
            la = pc + 4 + ((unsigned long)(lop & 0xff) << 1);
            if (!hk_in(m, la, 2)) return 0;
            v = hk_rd16(m, la);
            if (v & 0x8000UL) v |= 0xffff0000UL;
        } else {
            return 0;                                      /* Rn written by something else */
        }
        return (a + 4 + v) & 0xffffffffUL;
    }
    return 0;
}
static int hk_is_bf(unsigned op) { return (op & 0xfb00) == 0x8b00; }   /* bf / bf.s */
/* The bsrf of an equal case that falls through a bf/bf.s at b: one of the 4 instructions after it, 0 none. */
static unsigned long hk_case_call(const struct hk_mem* m, unsigned long b) {
    unsigned k;
    for (k = 1; k <= 4; ++k) {
        unsigned long t = hk_bsrf_target(m, b + 2 * k);
        if (t) return t;
    }
    return 0;
}
/* The key's function called by a hardkey switch at sw, 0 if sw is not one (step 1's shapes a and b). */
static unsigned long hk_switch_target(const struct hk_mem* m, unsigned long sw, unsigned key) {
    unsigned i, cmp = 0x8800 | key;
    for (i = 0; i + 1 < HK_SW_SCAN_INSNS; ++i) {
        unsigned long a = sw + 2 * i, t;
        if (!hk_in(m, a, 4)) return 0;
        if (hk_rd16(m, a) != cmp) continue;
        if (hk_is_bf(hk_rd16(m, a + 2)) && (t = hk_case_call(m, a + 2)) != 0) return t;       /* a */
        if (i >= 2) {                                                                          /* b */
            unsigned br = hk_rd16(m, a - 2), prev = hk_rd16(m, a - 4);
            unsigned long x;
            long d;
            if ((br & 0xff00) != 0x8f00 || (prev & 0xff00) != 0x8800 || prev == cmp) continue;
            d = (long)(br & 0xff);
            if (d & 0x80) d -= 0x100;
            x = (a - 2 + 4 + (unsigned long)(d * 2L)) & 0xffffffffUL;
            if (hk_in(m, x, 2) && hk_is_bf(hk_rd16(m, x)) && (t = hk_case_call(m, x)) != 0) return t;
        }
    }
    return 0;
}
static int hk_key_scan(const struct hk_mem* m, unsigned long ce, unsigned long get_appmgr, unsigned key,
                       struct hk_scan_result* r) {
    unsigned i, j, k, end;
    unsigned long fn = 0, sw_found = 0;
    if (!r) return HK_SCAN_BAD_ARGS;
    r->hk_switch = r->fn = r->fn_end = 0;
    r->nsites = 0;
    if (!m || !m->p || !ce || !get_appmgr || key > 0x7f) return HK_SCAN_BAD_ARGS;
    /* 1. the switch and the key's function */
    for (i = 0; i < HK_CE_SCAN_INSNS; ++i) {
        unsigned long sw = hk_bsrf_target(m, ce + 2 * i), t;
        if (!sw || sw == ce || sw == get_appmgr) continue;
        t = hk_switch_target(m, sw, key);
        if (!t) continue;
        if (fn && t != fn) return HK_SCAN_AMBIG;
        fn = t; sw_found = sw;
    }
    if (!fn) return HK_SCAN_NO_SWITCH;
    r->hk_switch = sw_found; r->fn = fn;
    /* 2. its end */
    end = 0;
    for (j = 0; j + 1 < HK_FN_MAX_INSNS; ++j) {
        unsigned long a = fn + 2 * j;
        if (!hk_in(m, a, 4)) return HK_SCAN_NO_END;
        if (hk_rd16(m, a) == 0x000b && (hk_rd16(m, a + 2) & 0xf0ff) == 0x60f6) { end = j + 2; break; }
    }
    if (!end) return HK_SCAN_NO_END;
    r->fn_end = fn + 2 * end;
    /* 3. getInstance()->setActiveApp(imm) */
    for (j = 1; j + 1 < end; ++j) {
        unsigned long a = fn + 2 * j;
        unsigned op = hk_rd16(m, a), ds = hk_rd16(m, a + 2), n;
        int vt14 = 0, inst = 0;
        if ((op & 0xf0ff) != 0x400b || (ds & 0xff00) != 0xe500) continue;   /* jsr @Rn; mov #imm,r5 */
        n = (op >> 8) & 15;
        for (k = 1; k <= 3 && k <= j; ++k) {
            unsigned p = hk_rd16(m, a - 2 * k);
            if ((p & 0xf00f) == 0x5005 && ((p >> 8) & 15) == n) { vt14 = 1; break; }   /* mov.l @(20,Rm),Rn */
        }
        for (k = 1; k <= 8 && k <= j && vt14; ++k)
            if (hk_bsrf_target(m, a - 2 * k) == get_appmgr) { inst = 1; break; }
        if (!vt14 || !inst) continue;
        if (r->nsites >= HK_MAX_SITES) return HK_SCAN_TOO_MANY;
        r->site[r->nsites].ra = (a + 4) & 0xffffffffUL;
        r->site[r->nsites].app = (int)(signed char)(ds & 0xff);
        ++r->nsites;
    }
    return r->nsites ? HK_SCAN_OK : HK_SCAN_NO_SITE;
}
#endif

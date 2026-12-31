#ifndef CC_MSG_H
#define CC_MSG_H
/* BMW's check control messages (HmiMain's CVehCCMController), only read: is one on screen?
 *
 * Some of them (the key warning, issue #174) close page 410 and leave the stock AUX screen behind when they go. The
 * controller keeps the number of the message on screen, and CVehCCMController::onCCDetailVisible(component, false) clears
 * it. The controller itself is an entry of HmiMain's controller directory, a hash table of name, controller, application.
 * It is found by its vtable there, without a call: HmiMain's own lookup would load the controller's application.
 *
 * No addresses per build: the symbols are exported, and the code that uses these two layouts must be exactly the one
 * that was read (the same in B1107-501-1123B / 1123O / 1123S and B1203-490-1203A). Anything else: not used.
 *
 * For gcc 3.3.5 C++ (SH4) and host tests. */

typedef unsigned (*CcRead16)(unsigned long va);
typedef unsigned long (*CcRead32)(unsigned long va);

enum {
    CC_SCAN_OK = 0,
    CC_SCAN_VISIBLE = 1,   /* onCCDetailVisible is another one: where the number is, is not known */
    CC_SCAN_CALLS = 2,     /* the calls to the directory's lookup were not found */
    CC_SCAN_LOOKUP = 3     /* the lookup is another one: the directory's layout is not known */
};
#define CC_VISIBLE_INSNS 14
#define CC_VISIBLE_SUM   0xf4a2a35bUL
#define CC_LOOKUP_INSNS  28
#define CC_LOOKUP_SUM    0x706b4668UL
#define CC_FIND_INSNS    60
#define CC_FIND_SUM      0x3b857ee1UL
#define CC_NUMBER_OFFSET 0xbcUL     /* u16 in the controller, 0 no message on screen */

static int cc_text(unsigned long va) { return va >= 0x08000000UL && va < 0x0a000000UL && !(va & 1UL); }
static int cc_ptr(unsigned long va) { return va >= 0x08000000UL && va < 0x80000000UL && !(va & 3UL); }

/* FNV-1a over n instructions. */
static unsigned long cc_sum(CcRead16 rd, unsigned long va, unsigned n) {
    unsigned long h = 2166136261UL;
    unsigned i;
    for (i = 0; i < n; ++i) {
        unsigned op = rd(va + 2UL * i);
        h = ((h ^ (op & 0xff)) * 16777619UL) & 0xffffffffUL;
        h = ((h ^ (op >> 8)) * 16777619UL) & 0xffffffffUL;
    }
    return h;
}

/* The target of the nth call (from 0) among the first n instructions at va: bsrf Rn after mov.l @(disp,PC),Rn. 0: none. */
static unsigned long cc_call(CcRead16 rd, CcRead32 rd4, unsigned long va, unsigned n, int nth) {
    unsigned long lit[16];
    unsigned have = 0, i;
    for (i = 0; i < 16; ++i) lit[i] = 0;
    for (i = 0; i < n; ++i) {
        unsigned long pc = va + 2UL * i;
        unsigned op = rd(pc), r = (op >> 8) & 15;
        if ((op & 0xf000) == 0xd000) {
            lit[r] = rd4((pc & ~3UL) + 4UL + (unsigned long)(op & 0xff) * 4UL);
            have |= 1u << r;
        } else if ((op & 0xf0ff) == 0x0003 && (have & (1u << r))) {
            unsigned long t = (pc + 4UL + lit[r]) & 0xffffffffUL;
            if (nth-- == 0) return cc_text(t) ? t : 0;
        }
    }
    return 0;
}

/* close_timer: CVehCCMController::onCloseCCMessageTimer, whose first call is HmiMain's "controller by name". */
static int cc_check(CcRead16 rd, CcRead32 rd4, unsigned long visible, unsigned long close_timer) {
    unsigned long by_name, lookup, find;
    if (!cc_text(visible) || cc_sum(rd, visible, CC_VISIBLE_INSNS) != CC_VISIBLE_SUM) return CC_SCAN_VISIBLE;
    by_name = cc_text(close_timer) ? cc_call(rd, rd4, close_timer, 20, 0) : 0;
    lookup = by_name ? cc_call(rd, rd4, by_name, 40, 1) : 0;
    find = lookup ? cc_call(rd, rd4, lookup, 20, 0) : 0;
    if (!find) return CC_SCAN_CALLS;
    if (cc_sum(rd, lookup, CC_LOOKUP_INSNS) != CC_LOOKUP_SUM || cc_sum(rd, find, CC_FIND_INSNS) != CC_FIND_SUM) return CC_SCAN_LOOKUP;
    return CC_SCAN_OK;
}

/* The controller whose vtable pointer is vptr, 0 not there. Directory: +4 the buckets, +8 how many; an entry: +0 the next
 * one, +8 the name, +0xc the controller, +0x10 its application. On the HMI thread, which changes it. */
static unsigned long cc_controller(CcRead32 rd4, unsigned long directory, unsigned long vptr) {
    unsigned long buckets = rd4(directory + 4UL), n = rd4(directory + 8UL), i;
    int left = 4096;
    if (!cc_ptr(buckets) || n == 0 || n > 4096UL) return 0;
    for (i = 0; i < n; ++i) {
        unsigned long e = rd4(buckets + 4UL * i);
        while (e) {
            unsigned long c;
            if (!cc_ptr(e) || --left < 0) return 0;
            c = rd4(e + 0xcUL);
            if (cc_ptr(c) && rd4(c) == vptr) return c;
            e = rd4(e);
        }
    }
    return 0;
}

/* ---- back to CarPlay after a message that closed page 410 ----
 * Watched from the moment CarPlay lost the screen without the user leaving it (cc_left). A message is on screen then: wait
 * until it is gone, and if HmiMain is still in the application CarPlay was in and has not shown page 410 itself, open it.
 * Another application meanwhile (MENU) ends it, also when the user is back in the first one before the message goes. */
enum { CC_IDLE = 0, CC_ASK = 1 /* left just now: is it a message? */, CC_UP = 2 /* on screen */, CC_SETTLE = 3 /* just gone */ };
enum { CC_NOTHING = 0, CC_SEEN, CC_NONE, CC_CLOSED, CC_OPEN, CC_BACK, CC_AWAY, CC_LONG };
#define CC_ASK_MS    1500L     /* the number is there before the page goes; some ticks come late */
#define CC_SETTLE_MS 750L      /* HmiMain gives the focus back itself after messages that left the page open */
#define CC_MAX_MS    300000L
#define CC_OTHER_MS  1000L     /* a view changes the application too, and its own signs can come a moment later */
struct CcWatch { int st, home; long left, since, other; /* since when another application is active, 0 none */ };
struct CcNow {
    int number;                /* of the message on screen, 0 none */
    int app;                   /* HmiMain's active application, -1 not known */
    int user;                  /* CarPlay is wanted on screen (it came back, or the user opened it) */
    int page;                  /* page 410 is shown */
    int gone;                  /* the session has ended, or another audio source took over */
    int view;                  /* a camera or parking view is up */
};
static int cc_step(CcWatch* w, const CcNow* s, long now) {
    if (w->st == CC_IDLE) return CC_NOTHING;
    if (s->gone) { w->st = CC_IDLE; return CC_AWAY; }
    if (s->user) { w->st = CC_IDLE; return CC_BACK; }
    if (now - w->left > CC_MAX_MS) { w->st = CC_IDLE; return CC_LONG; }
    if (w->st == CC_ASK || s->view || s->app < 0 || s->app == w->home) w->other = 0;
    else if (!w->other) w->other = now ? now : 1;
    else if (now - w->other >= CC_OTHER_MS) { w->st = CC_IDLE; return CC_AWAY; }
    if (s->number) {
        int first = w->st == CC_ASK;
        w->st = CC_UP;
        return first ? CC_SEEN : CC_NOTHING;
    }
    if (w->st == CC_ASK) {
        if (now - w->left <= CC_ASK_MS) return CC_NOTHING;
        w->st = CC_IDLE;
        return CC_NONE;
    }
    if (w->st == CC_UP) { w->st = CC_SETTLE; w->since = now; return CC_CLOSED; }
    if (s->view) { w->since = now; return CC_NOTHING; }
    if (now - w->since < CC_SETTLE_MS) return CC_NOTHING;
    w->st = CC_IDLE;
    if (s->page) return CC_BACK;
    return s->app >= 0 && s->app == w->home ? CC_OPEN : CC_AWAY;
}

#endif

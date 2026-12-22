/* TEST: one arrow in the instrument cluster (cpl/CLUSTER_NOTES.md, "Plan for the first drawing test").
 *
 * The logic only; cpl_hmi.cpp calls cd_tick() on the HMI thread. Everything outside comes in through CdEnv, so that the
 * whole sequence runs in the simulator. Once:
 *   wait    display object connected, the car standing still, 2 minutes after the CIC's start, all for 10 s
 *   listen  our receivers are in place for 10 s: an answer meant for somebody else = BMW is drawing -> nothing is sent
 *   ask     two values of the cluster (changes nothing): does an answer come back at all? Then the same kind of question to
 *           four drawing functions. They have no value to give, so an error answer is expected: it shows that the
 *           cluster knows the function and how it refuses. Silence would mean the request is lost or dropped.
 *   draw    frame, picture, arrow, one message at a time, each after the answer to the one before (or 2 s). The frame is
 *           asked for the normal way and, without a number, once more "unchanged" (see cpl/CLUSTER_NOTES.md: BMW's navigation
 *           computer replaces the first two bytes of every normal request, which are the object's number in all later ones).
 *           Still no number: one question about BMW's own frame, both ways, then one frame asked for with
 *           type 2 (the answer needs no sender's number, so none is in front), only to see an answer, then the end. A
 *           number from that one is never used. All later messages go unchanged.
 *   show    20 s, less if the car moves or BMW starts drawing
 *   clean   hide, then destroy OUR two objects. Never object 0 (BMW's "all"), never a number the cluster did not give us;
 *           after an error or an unanswered create only if the cluster confirms by name that the frame is still ours */
#ifndef CPL_CLUSTER_DRAW_H
#define CPL_CLUSTER_DRAW_H

/* MOST operation type: 6 = do it and send the result (what BMW's navigation sends). Type 8 = do it, answer only errors:
 * with 8 the create was never answered (third car test). */
enum { CD_OP = 6, CD_OP_GET = 1, CD_OP_START = 2 };
enum { CD_ID_FRAME = 0x7c01, CD_ID_PIC = 0x7c02, CD_ID_FIND = 0x7c03, CD_ID_FRAME2 = 0x7c04,      /* BMW uses 1..16 */
       CD_ID_BMW = 0x7c05, CD_ID_BMW2 = 0x7c06 };
enum { CD_FN_LIST = 0x000, CD_FN_SET = 0xc01 };      /* the block's list of functions; a value HmiMain itself reads */
enum { CD_WAIT = 0, CD_LISTEN, CD_STEPS, CD_SHOW, CD_LATE, CD_DONE };
enum { CDS_ASK_LIST = 0, CDS_ASK_SET, CDS_ASK_NEW, CDS_ASK_FIND, CDS_ASK_SHOW, CDS_ASK_POLY,
       CDS_FRAME, CDS_FRAME2, CDS_BMW, CDS_BMW2, CDS_START, CDS_PIC, CDS_ITEM, CDS_COLOUR, CDS_MODE, CDS_WIDTH, CDS_ARROW, CDS_PIC_ON, CDS_FRAME_ON,
       CDS_HIDE, CDS_FIND, CDS_DEL_PIC, CDS_DEL_FRAME, CDS_DEL_EXTRA, CDS_END };
enum { CD_STANDING = 1, CD_MOVING = 0, CD_SPEED_UNKNOWN = -1 };

struct CdEnv {
    int (*hook)(int on);                                             /* our receivers in (1) or out (0); 0 = refused */
    /* op: CD_OP, CD_OP_GET or CD_OP_START; unchanged: 1 = past the number swap. 0 = the message could not be made. */
    int (*send)(unsigned fn, unsigned op, int unchanged, const unsigned char* data, unsigned len);
    void (*say)(const char* what, int value);                        /* value < 0: none */
};
struct CdState {
    int st, step, sent, told;
    long at, quiet;                /* start of this state or step; since when all conditions hold (0: they do not) */
    unsigned frame, pic, extra;    /* numbers the cluster gave us, 0 = none; extra: both requests for a frame were met */
    int second;                    /* the frame in use is the one asked for "unchanged" */
    int hooked, trouble, confirmed, foreign, silent;
    unsigned want_fn, want_id; int answer;                  /* 0 none yet, 1 good, -1 error */
};

/* Answers we listen to: those to our own messages, and the last four only to notice BMW drawing (text, icons). */
static const unsigned short cd_functions[] = {0x200, 0x201, 0x203, 0x204, 0x219, 0x21b, 0x21c, 0x21d, 0x22b,
                                              0x20e, 0x210, 0x21e, 0x220};
enum { CD_FUNCTIONS = sizeof cd_functions / sizeof cd_functions[0] };
static const unsigned char cd_arrow[14] = {63,40, 82,62, 71,62, 71,107, 55,107, 55,62, 44,62};   /* BMW's straight on */

static unsigned cd_w(unsigned char* p, unsigned n, unsigned v) { p[n] = (unsigned char)(v >> 8); p[n + 1] = (unsigned char)v; return n + 2; }
static unsigned cd_name(unsigned char* p, unsigned n, const char* s) {
    p[n++] = 1; do p[n++] = (unsigned char)*s; while (*s++); return n;
}
/* The message of one step; returns its length, 0 = nothing to send for this step. */
static unsigned cd_message(const struct CdState* c, int step, unsigned* fn, unsigned char* p) {
    unsigned n = 0; int sure = !c->trouble || c->confirmed;
    switch (step) {
    case CDS_FRAME: *fn = 0x200; n = cd_w(p, n, CD_ID_FRAME); p[n++] = 8; p[n++] = 0; return cd_name(p, n, "CplFrame2");
    case CDS_FRAME2:
        if (c->frame) return 0;
        *fn = 0x200; n = cd_w(p, n, CD_ID_FRAME2); p[n++] = 8; p[n++] = 0; return cd_name(p, n, "CplFrame3");
    case CDS_BMW: case CDS_BMW2:       /* only whether an answer comes: the number in it is BMW's and is never used */
        if (c->frame) return 0;
        *fn = 0x201; n = cd_w(p, n, step == CDS_BMW ? CD_ID_BMW : CD_ID_BMW2); return cd_name(p, n, "TopFrame");
    case CDS_START:
        if (c->frame) return 0;
        *fn = 0x200; p[n++] = 8; p[n++] = 0; return cd_name(p, n, "CplFrame4");
    case CDS_PIC:
        if (!c->frame) return 0;
        *fn = 0x200; n = cd_w(p, n, CD_ID_PIC); p[n++] = 4; p[n++] = 0; return cd_name(p, n, "CplArrow");
    case CDS_FIND:
        if (!c->frame) return 0;
        *fn = 0x201; n = cd_w(p, n, CD_ID_FIND); return cd_name(p, n, c->second ? "CplFrame3" : "CplFrame2");
    case CDS_ITEM:
        if (!c->frame || !c->pic) return 0;
        *fn = 0x22b; n = cd_w(p, n, c->frame); n = cd_w(p, n, c->pic); p[n++] = 0; return cd_w(p, n, 4);
    case CDS_ARROW:
        if (!c->pic) return 0;
        *fn = 0x21d; n = cd_w(p, n, c->pic); n = cd_w(p, n, 0); p[n++] = 3; p[n++] = sizeof cd_arrow / 2;
        for (unsigned i = 0; i < sizeof cd_arrow; ++i) n = cd_w(p, n, cd_arrow[i]);
        return n;
    case CDS_FRAME_ON: case CDS_HIDE:
        if (!c->frame) return 0;
        *fn = 0x204; n = cd_w(p, n, c->frame); p[n++] = step == CDS_FRAME_ON; return n;
    case CDS_DEL_PIC:   if (!c->pic || !sure) return 0; *fn = 0x203; return cd_w(p, n, c->pic);
    case CDS_DEL_FRAME: if (!c->frame || !sure) return 0; *fn = 0x203; return cd_w(p, n, c->frame);
    case CDS_DEL_EXTRA: if (!c->extra || !sure) return 0; *fn = 0x203; return cd_w(p, n, c->extra);
    default: break;
    }
    if (!c->pic) return 0;
    n = cd_w(p, n, c->pic);
    if (step == CDS_COLOUR) { *fn = 0x21b; p[n++] = 4; }
    else if (step == CDS_MODE) { *fn = 0x21c; p[n++] = 3; }
    else if (step == CDS_WIDTH) { *fn = 0x219; p[n++] = 1; }
    else if (step == CDS_PIC_ON) { *fn = 0x204; p[n++] = 1; }
    else return 0;
    return n;
}
static void cd_go(struct CdState* c, int st, int step, long now) { c->st = st; c->step = step; c->sent = 0; c->at = now; c->quiet = 0; }
static void cd_end(struct CdState* c, const struct CdEnv* e, const char* why) {
    if (c->hooked) { e->hook(0); c->hooked = 0; }
    c->st = CD_DONE; e->say(why, -1);
}
/* An answer from the ring (HMI thread). op: 0xC/0xD good, 9/0xF error, anything else is not an answer. */
static void cd_answer(struct CdState* c, unsigned fn, unsigned op, const unsigned char* p, unsigned len) {
    int good = op == 0xc || op == 0xd, bad = op == 9 || op == 0xf;
    if (!good && !bad) return;
    if (fn == CD_FN_LIST || fn == CD_FN_SET) {                  /* no number in front */
        if (c->step <= CDS_ASK_SET && c->sent && fn == c->want_fn && !c->answer) c->answer = good ? 1 : -1;
        return;
    }
    if ((op == 0xc || op == 0xf) && c->sent && fn == c->want_fn && ((c->step >= CDS_ASK_NEW && c->step <= CDS_ASK_POLY) || c->step == CDS_START)) {
        if (!c->answer) c->answer = good ? 1 : -1;              /* to types 1 and 2: no number in front either */
        return;
    }
    if (len < 2) return;
    unsigned id = (unsigned)p[0] << 8 | p[1], val = len >= 4 ? (unsigned)p[2] << 8 | p[3] : 0;
    int ours = (id >= CD_ID_FRAME && id <= CD_ID_BMW2) || (id && (id == c->frame || id == c->pic || id == c->extra));
    if (!ours) { c->foreign = 1; return; }
    if (fn == 0x200 && good) {
        if (!val || val == 0xffff || val == c->frame || val == c->pic || val == c->extra) good = 0, bad = 1;    /* not a number to work with */
        else if ((id == CD_ID_FRAME || id == CD_ID_FRAME2) && c->frame) c->extra = val;
        else if (id == CD_ID_FRAME || id == CD_ID_FRAME2) { c->frame = val; c->second = id == CD_ID_FRAME2; }
        else if (id == CD_ID_PIC) c->pic = val;
    }
    if (fn == 0x201 && good && id == CD_ID_FIND && c->frame && val == c->frame) c->confirmed = 1;
    if (fn == c->want_fn && id == c->want_id && !c->answer) c->answer = good ? 1 : -1;
}
/* linked: the display object is there and connected, the same one as at the start. standing: CD_*. */
static void cd_tick(struct CdState* c, const struct CdEnv* e, long now, int linked, int standing) {
    if (c->st == CD_DONE) return;
    if (c->st == CD_WAIT) {
        int why = !linked ? 1 : now < 120000 ? 2 : standing == CD_SPEED_UNKNOWN ? 3 : standing == CD_MOVING ? 4 : 0;
        if (why) {
            c->quiet = 0;
            if (why != c->told) e->say(why == 1 ? "waiting: display not connected" : why == 2 ? "waiting: the CIC has just started" :
                                       why == 3 ? "waiting: the car's speed is not known yet" : "waiting: the car is moving", -1);
            c->told = why; return;
        }
        c->told = 0;
        if (!c->quiet) { c->quiet = now; return; }
        if ((unsigned long)(now - c->quiet) < 10000UL) return;
        if (!e->hook(1)) { cd_end(c, e, "stopped: receivers refused, nothing sent"); return; }
        c->hooked = 1; e->say("listening for 10 s", -1); cd_go(c, CD_LISTEN, 0, now); return;
    }
    unsigned long in = (unsigned long)(now - c->at);
    if (!linked) { cd_end(c, e, "stopped: display object gone or not connected, nothing more is sent"); return; }
    if (c->st == CD_LISTEN) {
        if (c->foreign) { cd_end(c, e, "stopped: BMW is drawing, nothing sent"); return; }
        if (standing != CD_STANDING) { cd_end(c, e, "stopped: the car moves, nothing sent"); return; }
        if (in >= 10000UL) { e->say("start", -1); cd_go(c, CD_STEPS, CDS_ASK_LIST, now); }
        return;
    }
    if (c->st == CD_LATE) { if (in >= 5000UL) cd_go(c, CD_STEPS, CDS_HIDE, now); return; }
    if (c->st == CD_SHOW) {
        if (in < 20000UL && !c->foreign && standing == CD_STANDING) return;
        e->say(c->foreign ? "BMW is drawing: hiding" : standing != CD_STANDING ? "the car moves: hiding" : "20 s over: hiding", -1);
        cd_go(c, CD_STEPS, CDS_HIDE, now); return;
    }
    if (c->step < CDS_HIDE && (c->foreign || standing != CD_STANDING) && (!c->sent || c->answer)) {
        e->say(c->foreign ? "BMW is drawing: cleaning up" : "the car moves: cleaning up", -1);
        cd_go(c, CD_STEPS, CDS_HIDE, now); return;
    }
    if (c->sent) {
        int create = c->step == CDS_PIC, early = c->step < CDS_PIC;      /* early: asking goes on, whatever the answer */
        if (!c->answer && in < (create || c->step == CDS_FRAME || c->step == CDS_FRAME2 ? 5000UL : 3000UL)) return;
        if (c->answer <= 0) {
            int late = !c->answer; if (late && !early) c->silent = 1;
            e->say(late ? "no answer at step" : "error answer at step", c->step);
            /* Without an answer the later steps go on: BMW sends them without waiting. CDS_FIND is only a question. */
            if ((!late || create) && !early && c->step != CDS_FIND) {
                c->trouble = 1;            /* a late answer to a create still tells us the number to clean up */
                if (c->step < CDS_HIDE) { cd_go(c, late ? CD_LATE : CD_STEPS, CDS_HIDE, now); return; }
            }
        }
        else if (early) e->say("answered: step", c->step);
        if (c->step == CDS_START) { c->trouble = 1; e->say("no frame: ending", -1); cd_go(c, CD_LATE, CDS_HIDE, now); return; }
        if (c->step == CDS_FRAME_ON) { e->say("shown: look at the cluster now", -1); cd_go(c, CD_SHOW, 0, now); return; }
        cd_go(c, CD_STEPS, c->step + 1, now);
    }
    while (c->step < CDS_END) {
        unsigned char p[64]; unsigned fn = 0, n = 0, op = CD_OP; int ask = c->step <= CDS_ASK_POLY;
        static const unsigned short asked[] = {CD_FN_LIST, CD_FN_SET, 0x200, 0x201, 0x204, 0x21d};      /* CDS_ASK_* in order */
        if (ask) { fn = asked[c->step]; op = CD_OP_GET; }
        else n = cd_message(c, c->step, &fn, p);
        if (c->step == CDS_START) op = CD_OP_START;
        if (n || ask) {
            c->want_fn = fn; c->want_id = n && op == CD_OP ? (unsigned)p[0] << 8 | p[1] : 0; c->answer = 0; c->at = now;
            if (!e->send(fn, op, op == CD_OP && c->step != CDS_FRAME && c->step != CDS_BMW, p, n)) { cd_end(c, e, "stopped: message not made"); return; }
            c->sent = 1; return;
        }
        ++c->step;
    }
    if (c->trouble && !c->confirmed && (c->frame || c->pic)) { cd_end(c, e, "finished with trouble; our objects stay hidden until the cluster sleeps"); return; }
    cd_end(c, e, c->trouble ? "finished with trouble" : c->silent ? "finished, but not every step was answered" : "finished, all answers good");
}
#endif

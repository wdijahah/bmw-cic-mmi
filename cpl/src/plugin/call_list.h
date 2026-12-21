#ifndef CPL_CALL_LIST_H
#define CPL_CALL_LIST_H
/* List mode for the steering wheel's skip and call buttons, as the stock CIC does it with its own phone list: the call
 * button (or the iDrive's TEL) opens CarPlay's Phone app, then for CPL_CALL_LIST_MS after the last such press the skip rocker moves through
 * the list (one CarPlay knob step a press: next = down, previous = up) and the call button sends Select (dials the
 * highlighted entry). CarPlay never tells the car what is on its screen (modesChanged only says who owns the screen
 * and the audio, and whether a call, Siri or directions run), so list mode starts from the driver's own press and
 * ends on a call, on another key, when CarPlay's picture is not up, or after the time without a press.
 *
 * The caller says, at each press, why list mode cannot run (why_not: CPL_CL_CALL a call rings or runs, CPL_CL_SCREEN
 * CarPlay is not on screen, CPL_CL_NONE it can). A skip key's state arrives more than once a press; a press that list
 * mode took stays its own until its release, also when list mode ends meanwhile, so neither BMW nor the phone gets
 * half of it.
 *
 * Plain freestanding C for gcc 3.3.5 C++ (SH4) and host C tests, as cpl_buttons.h. Times: mono_ms(), compared as
 * unsigned differences so a wrap does no harm. */
#include "cpl_buttons.h"

enum { CPL_CALL_LIST_MS = 10000 };

enum CplCallListWhy { CPL_CL_NONE = 0, CPL_CL_TIMEOUT, CPL_CL_CALL, CPL_CL_SCREEN, CPL_CL_KEY, CPL_CL_SELECT };

struct CplCallList {
    unsigned char on;      /* list mode runs */
    unsigned char held;    /* the skip press list mode took: 0 none, 1 next, 2 previous */
    unsigned char ended;   /* why it ended last (CplCallListWhy), until cpl_call_list_take_ended */
    long last_ms;          /* its start, or its last skip press */
};

/* Whether button btn's opening of the Phone app starts list mode: call_list on, the wheel's skip hooked at all
 * (mfl_skip=stock could not scroll: the button then stays as it was), and btn the wheel's telephone button set to call
 * or the iDrive's TEL set to phone or call. */
static int cpl_call_list_may_start(const struct CplButtonConfig* cfg, int btn) {
    int act;
    if (btn != CPL_BTN_MFL_TEL && btn != CPL_BTN_TEL) return 0;
    if (!cfg->call_list || !cpl_button_pair_on(cfg, CPL_BTN_MFL_SKIP)) return 0;
    act = cfg->action[btn];
    return act == CPL_ACT_CALL || (btn == CPL_BTN_TEL && act == CPL_ACT_PHONE);
}
static void cpl_call_list_start(struct CplCallList* cl, long now) {
    cl->on = 1;
    cl->ended = CPL_CL_NONE;
    cl->last_ms = now;
}
static void cpl_call_list_stop(struct CplCallList* cl, int why) {
    if (!cl->on) return;
    cl->on = 0;
    cl->ended = (unsigned char)why;
}
/* 1 while list mode runs; else 0, and a list mode that could not go on is ended here with its reason. */
static int cpl_call_list_live(struct CplCallList* cl, long now, int why_not) {
    if (!cl->on) return 0;
    if (why_not != CPL_CL_NONE) { cpl_call_list_stop(cl, why_not); return 0; }
    if ((unsigned long)now - (unsigned long)cl->last_ms >= (unsigned long)CPL_CALL_LIST_MS) {
        cpl_call_list_stop(cl, CPL_CL_TIMEOUT);
        return 0;
    }
    return 1;
}
/* Whether a skip key's message is to be taken from BMW: list mode runs, or one of its presses is still down. */
static int cpl_call_list_wants(struct CplCallList* cl, long now, int why_not) {
    int live = cpl_call_list_live(cl, now, why_not);
    return live || cl->held;
}
/* A skip key's state v (1 next, 2 previous, 0 released). 0: not list mode's, the key does what it always does.
 * -1: list mode's, nothing to send (the same state again, or the release of its press). CPL_ACT_KNOB_RIGHT or
 * CPL_ACT_KNOB_LEFT: a new press, one knob step that way. */
static int cpl_call_list_skip(struct CplCallList* cl, int v, long now, int why_not) {
    if (v == 0) {
        if (!cl->held) return 0;
        cl->held = 0;
        return -1;
    }
    if (v != 1 && v != 2) return 0;
    if (cl->held == v) return -1;
    if (!cpl_call_list_live(cl, now, why_not)) {
        cl->held = 0;              /* the key's own press now: its release is not list mode's either */
        return 0;
    }
    cl->held = (unsigned char)v;
    cl->last_ms = now;
    return v == 1 ? CPL_ACT_KNOB_RIGHT : CPL_ACT_KNOB_LEFT;
}
/* The call button: CPL_ACT_SELECT (and list mode ends) while it runs, else 0 (the button does what it always does). */
static int cpl_call_list_call(struct CplCallList* cl, long now, int why_not) {
    if (!cpl_call_list_live(cl, now, why_not)) return 0;
    cpl_call_list_stop(cl, CPL_CL_SELECT);
    return CPL_ACT_SELECT;
}
/* Why list mode ended since the last look (CPL_CL_NONE: it did not), for the log. */
static int cpl_call_list_take_ended(struct CplCallList* cl) {
    int why = cl->ended;
    cl->ended = CPL_CL_NONE;
    return why;
}
static const char* cpl_call_list_why(int why) {
    switch (why) {
    case CPL_CL_TIMEOUT: return "timeout";
    case CPL_CL_CALL: return "call";
    case CPL_CL_SCREEN: return "screen";
    case CPL_CL_KEY: return "key";
    case CPL_CL_SELECT: return "select";
    default: return "";
    }
}

#endif

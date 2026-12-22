/* BMW's track list in the instrument cluster for the steering wheel's scroll wheel (buttons.txt mfl_wheel=list).
 *
 * HmiMain (B1107-501-1123S) has a program for the cluster's menus, CHmiInstrumentClusterApp, in a thread of its own
 * (CHmiICProcUnit). A turn of the wheel goes to the open menu; if none is open, BMW opens the one of the audio source
 * (for CarPlay's AUX source: "AUX active. Steer. wheel switch controls inactive!") and then lets the menu have the turn.
 * Here: before BMW sees the turn, its Bluetooth track list (window 26240: button, title, button) is opened the way BMW
 * opens it, with the phone's title in it. Moving in the list, its 8 s on the screen and the push are then BMW's. Our
 * function is added to the two buttons' actions (BMW's own are there only while Bluetooth is the source), and sends
 * next / previous to the phone while CarPlay's sound is the source; otherwise it does nothing.
 *
 * Everything runs on the cluster thread (tl_app() is 0 on any other), out of the wheel's hook or BMW's timer. Nothing is
 * patched; on another HmiMain (first 32 bytes of each function, types of the objects) the wheel skips as before. The
 * library is never unloaded, so the two actions and the timer may stay when CarPlay ends. */
#ifndef CPL_TRACK_LIST_H
#define CPL_TRACK_LIST_H

enum { TLF_THREAD, TLF_SHOW, TLF_VISIBLE, TLF_CALL, TLF_CONNECT, TLF_TIMERS, TLF_TIMER_SET, TLF_TIMER_KILL, TLF_STR_NEW,
       TLF_STR_DEL, TLF_N };
static const CdCode kTlCode[TLF_N] = {
    {0x08d6e8f4UL, {0x2fc6,0x2fe6,0x4f22,0xc707,0xdc06,0x3c0c,0xd106,0x0103,0x6ef3,0xd106,0x0103,0x6403,0x6fe3,0x4f26,0x6ef6,0x000b}},
    {0x082c6390UL, {0x2f86,0x2f96,0x2fa6,0x2fb6,0x2fc6,0x2fd6,0x2fe6,0x4f22,0xc752,0xdc52,0x3c0c,0x7ffc,0x6ef3,0x6b43,0x6853,0x6d63}},
    {0x082c682cUL, {0x2f86,0x2f96,0x2fa6,0x2fb6,0x2fc6,0x2fd6,0x2fe6,0x4f22,0xc72f,0xdc2f,0x3c0c,0x544c,0x6142,0x9053,0x001e,0x9552}},
    {0x082df864UL, {0x2f86,0x2f96,0x2fa6,0x2fc6,0x2fe6,0x4f22,0xc73e,0xdc3e,0x3c0c,0x7fe4,0x6ef3,0x6923,0x6a43,0x64e3,0xd03b,0xd13c}},
    {0x082cd61cUL, {0x2fc6,0x2fe6,0x4f22,0xc708,0xdc07,0x3c0c,0x6ef3,0x6153,0x7ff8,0x2f62,0x6613,0xd105,0x0103,0x1f71,0x6fe3,0x4f26}},
    {0x081fbf3cUL, {0x2fe6,0x4f22,0x6ef3,0x2448,0x910b,0x6043,0x8f05,0x301c,0xd004,0x400b,0x0009,0x9104,0x301c,0x6fe3,0x4f26,0x000b}},
    {0x082c800cUL, {0x2f86,0x2f96,0x2fa6,0x2fb6,0x2fc6,0x2fd6,0x2fe6,0x4f22,0xc713,0xdc13,0x3c0c,0x6ef3,0x6b43,0x6d53,0x6963,0x6a73}},
    {0x082c7fdcUL, {0x2fc6,0x2fe6,0x4f22,0xc708,0xdc07,0x3c0c,0x6ef3,0x7ff8,0x51e3,0x2f12,0x51e4,0x1f11,0xd104,0x0103,0x0009,0x6fe3}},
    {0x08d6af2cUL, {0x2f86,0x2f96,0x2fc6,0x2fe6,0xffcb,0x4f22,0xc718,0xdc18,0x3c0c,0x6ef3,0x425a,0xfc0d,0xd116,0x0103,0x6943,0x6803}},
    {0x081f9430UL, {0x2f86,0x2f96,0x2fa6,0x2fe6,0x4f22,0x6ef3,0xda0e,0x4a0b,0x6943,0x6803,0xd00d,0x400b,0x0009,0x3800,0x890c,0x4a0b}},
};
/* Vtables by name (dlsym), + 8: what the objects' first word must be. */
static const char* const kTlVtable[3] = {"_ZTV14CHmiICProcUnit", "_ZTV24CHmiInstrumentClusterApp", "_ZTV22CICBluetoothController"};
enum { TLV_UNIT, TLV_APP, TLV_LIST };
enum { TL_UNIT_APP = 1756, TL_APP_CALLS = 208, TL_APP_LIST = 2000,          /* audio mode 30 of the menus at + 1880 */
       TL_MENU = 44, TL_WINDOW = 48, TL_FLAG = 64, TL_TITLE = 72, TL_NEXT = 76, TL_PREVIOUS = 80,   /* in the list's object */
       TL_WINDOW_ID = 26240, TL_AUX_INFO = 26202, TL_SOURCE_INFO = 26203,   /* the last two: "AUX active..." */
       TL_SHOW_MS = 8000, TL_TICK_MS = 500, TL_MAX_CHARS = 60 };
static unsigned long g_tl_vt[3];                 /* 0 = the list is not used */
static int g_tl_timer = -1;
static int g_tl_serial = -1;                     /* of the title in the list */
static int g_tl_lines = 0;
/* What the list's title shows: 0 the song (the wheel), 1 g_tl_text, a line of cluster_dirs.h. */
static int g_tl_mode = 0;
static char g_tl_text[128];
static int g_tl_text_serial = 0;

struct TlStr { unsigned long p; ~TlStr() {} };   /* BMW's string; the destructor makes the compiler return it by address */
struct TlCall { int state; unsigned short id; unsigned long rest; };

static void tl_log(const char* what, int v) {
    if (!g_logs || g_tl_lines >= 300) return;
    ++g_tl_lines;
    char t[96]; unsigned n = put_str(t, 0, "LIST "); n = put_str(t, n, what);
    if (v >= 0) { n = put_str(t, n, " "); n = put_int(t, n, v); }
    t[n] = 0; clog(t);
}
static int tl_install(void* self) {
    g_tl_vt[TLV_UNIT] = 0;
    if (!g_iba_profile || !self) return 0;
    for (unsigned f = 0; f < TLF_N; ++f) for (unsigned i = 0; i < 16; ++i)
        if (((const unsigned short*)kTlCode[f].at)[i] != kTlCode[f].sig[i]) { clog_val("track list: not this HmiMain, the wheel skips at once; function", (int)f); return 0; }
    unsigned long v[3];
    for (int i = 0; i < 3; ++i) {
        v[i] = (unsigned long)dlsym(self, kTlVtable[i]);
        if (!v[i]) { clog_val("track list: the wheel skips at once; no vtable", i); return 0; }
    }
    g_tl_vt[TLV_LIST] = v[TLV_LIST] + 8; g_tl_vt[TLV_APP] = v[TLV_APP] + 8; g_tl_vt[TLV_UNIT] = v[TLV_UNIT] + 8;
    g_tl_lines = 0;
    clog("track list: the wheel opens BMW's list in the cluster");
    return 1;
}
static unsigned long tl_word(unsigned long p, int at) { return *(const unsigned long*)(p + at); }
static unsigned long tl_virtual(unsigned long obj, int at) { return tl_word(tl_word(obj, 0), at); }
/* The cluster's program if this is its thread, else 0. */
static unsigned long tl_app() {
    if (!g_tl_vt[TLV_UNIT]) return 0;
    unsigned long unit = ((unsigned long (*)())kTlCode[TLF_THREAD].at)();
    if (!unit || tl_word(unit, 0) != g_tl_vt[TLV_UNIT]) return 0;
    unsigned long app = tl_word(unit, TL_UNIT_APP);
    return app && tl_word(app, 0) == g_tl_vt[TLV_APP] && tl_word(app, 48) ? app : 0;
}
/* BMW's object behind the list, complete, else 0. */
static unsigned long tl_list(unsigned long app) {
    unsigned long l = tl_word(app, TL_APP_LIST);
    return l && tl_word(l, 0) == g_tl_vt[TLV_LIST] && tl_word(l, TL_MENU) == TL_WINDOW_ID && tl_word(l, TL_WINDOW) &&
           tl_word(l, TL_TITLE) && tl_word(l, TL_NEXT) && tl_word(l, TL_PREVIOUS) ? l : 0;
}
static int tl_visible(unsigned long app) { return ((int (*)(unsigned long))kTlCode[TLF_VISIBLE].at)(app); }
/* UTF-8 to one word per character, for BMW's string; what is not valid or not in its 16 bits becomes '?'. */
static void tl_decode(const char* s, unsigned* out, unsigned max) {
    const unsigned char* p = (const unsigned char*)s; unsigned n = 0;
    while (*p && n + 1 < max) {
        unsigned c = *p++, more = c < 0x80 ? 0 : (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : (c & 0xf8) == 0xf0 ? 3 : 9;
        if (more == 9) c = '?';
        else if (more) {
            c &= 0x3f >> more;
            while (more && (*p & 0xc0) == 0x80) { c = c << 6 | (*p++ & 0x3f); --more; }
            if (more || c > 0xffff) c = '?';
        }
        out[n++] = c < 0x20 ? ' ' : c;
    }
    out[n] = 0;
}
static void tl_title(unsigned long list, int force) {
    char text[128]; unsigned wide[TL_MAX_CHARS + 1];
    int serial;
    if (g_tl_mode) { copy_str(text, g_tl_text, sizeof text); serial = 0x40000000 | (g_tl_text_serial & 0x3fffffff); }
    else serial = (g_cp_title ? g_cp_title(text, sizeof text) : 0) & 0x3fffffff;
    if (!force && serial == g_tl_serial) return;
    if (!g_tl_mode && (!g_cp_title || !text[0])) copy_str(text, "CarPlay", sizeof text);
    tl_decode(text, wide, TL_MAX_CHARS + 1);
    unsigned long label = tl_word(list, TL_TITLE);
    unsigned long model = ((unsigned long (*)(unsigned long))tl_virtual(label, 224))(label);
    if (!model) return;
    TlStr str = ((TlStr (*)(const unsigned*))kTlCode[TLF_STR_NEW].at)(wide);
    ((void (*)(unsigned long, const TlStr*, int))tl_virtual(model, 12))(model, &str, 1);
    ((void (*)(TlStr*))kTlCode[TLF_STR_DEL].at)(&str);
    g_tl_serial = serial;
}
/* BMW hides the buttons while no Bluetooth player is connected. */
static void tl_buttons_on(unsigned long list) {
    for (int at = TL_NEXT; at <= TL_PREVIOUS; at += 4) {
        unsigned long b = tl_word(list, at);
        if (!((int (*)(unsigned long))tl_virtual(b, 100))(b)) ((void (*)(unsigned long, int))tl_virtual(b, 92))(b, 1);
    }
}
static void tl_press(int button) {
    if (!tl_source_ok()) return;                           /* Bluetooth's list, or CarPlay has just gone */
    tl_log(button == AP_BUTTON_NEXT ? "next" : "previous", -1);
    if (g_cp_input(CICPLAY_IN_BUTTON, button, 1) == 0) g_cp_input(CICPLAY_IN_BUTTON, button, 0);
}
static void tl_next(void*, void*) { tl_press(AP_BUTTON_NEXT); }
static void tl_previous(void*, void*) { tl_press(AP_BUTTON_PREVIOUS); }
/* Every half second while our list is open: the title follows the song. */
static void tl_tick(void* obj, unsigned, unsigned, unsigned short) {
    unsigned long app = tl_app(), list = app ? tl_list(app) : 0;
    if (list && tl_visible(app) == TL_WINDOW_ID && (tl_source_ok() || g_tl_mode)) { tl_buttons_on(list); tl_title(list, 0); return; }
    if (!app || g_tl_timer == -1) return;
    void* timers = ((void* (*)(void*))kTlCode[TLF_TIMERS].at)(0);
    ((void (*)(void*, void*, unsigned long, int, int*, int))kTlCode[TLF_TIMER_KILL].at)(timers, obj, (unsigned long)&tl_tick, 0, &g_tl_timer, 0);
    g_tl_timer = -1;
    tl_log("closed", -1);
}
/* Before BMW gets a turn of the wheel. 1: the track list is open, 0: something of BMW's is, or it cannot be opened. */
static int tl_open(unsigned long app) {
    int now = tl_visible(app);
    if (now == TL_WINDOW_ID) return 1;
    if (now && now != TL_AUX_INFO && now != TL_SOURCE_INFO) { tl_log("BMW's menu is open:", now); return 0; }
    TlCall call = ((TlCall (*)(unsigned long))kTlCode[TLF_CALL].at)(app + TL_APP_CALLS);
    if (call.state >= 3 && call.state <= 14) { tl_log("a call, state", call.state); return 0; }
    unsigned long list = tl_list(app);
    if (!list) { tl_log("BMW's list is not there", -1); return 0; }
    for (int k = 0; k < 2; ++k) {                          /* a second time changes nothing */
        unsigned long b = tl_word(list, k ? TL_PREVIOUS : TL_NEXT);
        unsigned long actions = ((unsigned long (*)(unsigned long))tl_virtual(b, 260))(b);
        if (!actions) return 0;
        ((int (*)(unsigned long, unsigned long, unsigned long, int))kTlCode[TLF_CONNECT].at)(actions, list, (unsigned long)(k ? &tl_previous : &tl_next), 0);
    }
    tl_buttons_on(list);
    tl_title(list, 1);
    *(unsigned long*)(list + TL_FLAG) = 0;
    ((void (*)(unsigned long, unsigned, unsigned))kTlCode[TLF_SHOW].at)(app, TL_WINDOW_ID, TL_SHOW_MS);
    now = tl_visible(app);
    tl_log("opened, on the screen:", now);
    if (g_tl_timer == -1) {
        void* timers = ((void* (*)(void*))kTlCode[TLF_TIMERS].at)(0);
        g_tl_timer = ((int (*)(void*, void*, unsigned long, int, unsigned, unsigned, unsigned, unsigned))kTlCode[TLF_TIMER_SET].at)(
            timers, (void*)list, (unsigned long)&tl_tick, 0, TL_TICK_MS, TL_TICK_MS, 0, 0);
    }
    return now == TL_WINDOW_ID;
}
#endif

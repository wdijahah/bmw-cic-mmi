/* CarPlay's directions in the instrument cluster, as a line of text in BMW's track-list window (track_list.h).
 * Switch directions.on (and arrowtest.on for the arrow test); units.txt "km" or "mi" (default mi).
 *
 * The window belongs to the cluster's program (CHmiInstrumentClusterApp), which only works on its own thread. Our tick
 * runs on the HMI thread, so every half second it puts a small job into the cluster thread's executor, found the way
 * HmiMain finds it: the thread list 0x08d6dbac gives each thread's ProcUnit, and the cluster's is the one whose
 * vtable is CHmiICProcUnit's (as tl_app checks). The job then reads CarPlay's next turn (cicplay_direction) and:
 *   - opens the window with the line when a new turn is near, or the turn comes a step nearer (dir_step), for BMW's 8 s;
 *   - while it is open, keeps the line current (distance counting down);
 *   - leaves it alone when the window is open for the song (the wheel), BMW's menus are open or a call is on (tl_open),
 *     and while the cluster arrows (arrows.on) show the turn: the window covered the arrow in car test 13.
 * Arrow test (arrowtest.on): with no guidance, three rows of arrow characters, 8 s each, three times, so the owner can
 * say which ones BMW's cluster font draws. Nothing is sent on the ring; road names are never logged. */
#ifndef CPL_CLUSTER_DIRS_H
#define CPL_CLUSTER_DIRS_H
#include "dir_text.h"

enum { DIR_TICK_MS = 500, DIR_EPOCH = 0x44495231, DIR_FIRST_TEST_MS = 30000 };
static unsigned long g_dir_pu = 0;
static unsigned g_dir_exec = 0;
static int g_dir_state = 0;                       /* 0 not looked yet, 1 on, -1 off until the HMI restarts */
static volatile int g_dir_pending = 0;
static long g_dir_queued = 0, g_dir_last = 0, g_dir_started = 0;
static unsigned long g_dir_run[16], g_dir_run_vt[12];
static int g_dir_miles = 1, g_dir_test = 0, g_dir_on = 0;
static int g_dir_index = -1, g_dir_step = -1, g_dir_lines = 0;
static long g_dir_test_at = 0; static int g_dir_test_n = 0;
static void dir_noop(void*) {}

static void dir_log(const char* what, int v) {
    if (!g_logs || g_dir_lines >= 300) return;
    ++g_dir_lines;
    char t[120]; unsigned n = put_str(t, 0, "DIRECTIONS "); n = put_str(t, n, what);
    if (v != -1) { n = put_str(t, n, " "); n = put_int(t, n, v); }
    t[n] = 0; clog(t);
}
static const char* const kDirTest[3] = {
    "A \xe2\x86\x90 \xe2\x86\x91 \xe2\x86\x92 \xe2\x86\x96 \xe2\x86\x97 \xe2\x86\xb0 \xe2\x86\xb1",          /* ← ↑ → ↖ ↗ ↰ ↱ */
    "B \xe2\x96\xb2 \xe2\x96\xba \xe2\x97\x84 \xe2\x87\xa6 \xe2\x87\xa7 \xe2\x87\xa8 \xe2\x9e\xa1",          /* ▲ ► ◄ ⇦ ⇧ ⇨ ➡ */
    "C \xe2\xac\x85 \xe2\xac\x86 \xe2\x9e\xa4 \xe2\x86\xb6 \xe2\x86\xb7 \xe2\xa4\xb4 \xe2\xa4\xb5"};         /* ⬅ ⬆ ➤ ↶ ↷ ⤴ ⤵ */

static void dir_set_text(const char* s) {
    if (str_eq(s, g_tl_text)) return;
    copy_str(g_tl_text, s, sizeof g_tl_text); ++g_tl_text_serial;
}
/* Cluster thread. */
static void dir_show(unsigned long app, long now) {
    char road[80], line[128], dist[24]; int turn = 0, ex = 0; unsigned m = 0;
    int idx = g_dir_on && g_cp_direction ? g_cp_direction(road, sizeof road, &turn, &ex, &m, dist, sizeof dist) : -1;
    int vis = tl_visible(app), ours = vis == TL_WINDOW_ID && g_tl_mode == 1;
    if (idx == -2) return;                                     /* a new turn: its distance comes next */
    if (idx >= 0) {
        unsigned pm = dir_phone_m(dist);                       /* the phone's own text, when it sent one */
        if (pm != 0xffffffffU) m = pm;
        dir_line(line, sizeof line, turn, ex, m, road, g_dir_miles, dist);
        int st = dir_step(m, g_dir_miles), again = idx != g_dir_index || st > g_dir_step;
        if (idx != g_dir_index) { dir_log("next turn, type", turn); dir_log(dist[0] ? "  phone distance text, metres" : "  no phone distance text, metres", (int)m); }
        g_dir_index = idx; g_dir_step = st;
        if (ours) { dir_set_text(line); unsigned long list = tl_list(app); if (list) tl_title(list, 0); return; }
        if (!again || st == 0 || vis == TL_WINDOW_ID) return;  /* far away, nothing new, or the song's list is open */
        if (hud_drawing()) {                                   /* the arrow shows it: the box would cover the arrow (car test 13) */
            static int told = 0; if (!told) { told = 1; dir_log("not shown: the cluster arrow shows the turn", st); }
            return;
        }
        dir_set_text(line); g_tl_mode = 1;
        if (tl_open(app)) dir_log("shown, step", st);
        else { g_tl_mode = 0; g_dir_step = st - 1; }            /* again at the next tick */
        return;
    }
    g_dir_index = -1; g_dir_step = -1;
    if (!g_dir_test || g_dir_test_n >= 9 || now - g_dir_test_at < 0) return;
    if (vis && !ours && vis != TL_AUX_INFO && vis != TL_SOURCE_INFO) { g_dir_test_at = now + 5000; return; }
    dir_set_text(kDirTest[g_dir_test_n % 3]); g_tl_mode = 1;
    if (ours) { unsigned long list = tl_list(app); if (list) tl_title(list, 1); }
    else if (!tl_open(app)) { g_tl_mode = 0; g_dir_test_at = now + 5000; return; }
    dir_log("arrow test row", g_dir_test_n % 3);
    ++g_dir_test_n;
    g_dir_test_at = now + (g_dir_test_n % 3 == 0 ? 120000 : 10000);
}
static void dir_cb(void* epoch, int, void* runnable) {
    if ((unsigned long)epoch == DIR_EPOCH && runnable == (void*)g_dir_run && !auto_is_shutdown() && g_dir_state == 1) {
        unsigned long app = tl_app();
        if (app) dir_show(app, mono_ms());
        else { dir_log("off: the job did not run on the cluster's thread", -1); g_dir_state = -1; }
    }
    g_dir_pending = 0;
}
static int dir_is_exec(unsigned long pu, unsigned off) {
    unsigned long vt = cw_u32(pu + off);                 /* the executor is inside the ProcUnit: its vtable is here */
    return vt == iba_a(kExecVptr) && cw_u32(vt + 20) == iba_a(kExecLoop);
}
/* HMI thread, once: the cluster thread's ProcUnit and its executor. 0 = off. */
static int dir_start() {
    g_dir_on = file_exists(CPL_DIRECTIONS_ON); g_dir_test = file_exists(CPL_ARROWTEST_ON);
    if (!g_dir_on && !g_dir_test) return 0;
    if (!g_tl_vt[TLV_UNIT]) { dir_log("off: BMW's track list is not in use (buttons.txt mfl_wheel)", -1); return 0; }
    if (g_dir_on && !g_cp_direction) { dir_log("off: libcicplay has no cicplay_direction", -1); return 0; }
    for (unsigned i = 0; i < 16; ++i)
        if (((const unsigned short*)kCdCode[CDF_THREAD].at)[i] != kCdCode[CDF_THREAD].sig[i]) { dir_log("off: HmiMain is not the known one", -1); return 0; }
    unsigned long pu = 0;
    for (int tid = 1; tid <= 255 && !pu; ++tid) {
        unsigned long o = (unsigned long)((void* (*)(int))kCdCode[CDF_THREAD].at)(tid);
        if (o && cw_ptr_ok(o) && cw_u32(o) == g_tl_vt[TLV_UNIT]) pu = o;
    }
    if (!pu) { dir_log("off: the cluster's thread was not found", -1); return 0; }
    unsigned off = 0x3c8;
    if (!dir_is_exec(pu, off)) for (off = PU_SCAN_FROM; off < PU_SCAN_TO && !dir_is_exec(pu, off); off += 4) {}
    if (off >= PU_SCAN_TO) { dir_log("off: no executor in the cluster's ProcUnit", -1); return 0; }
    char u[8]; int f = open(CPL_UNITS_TXT, 0), n = f < 0 ? 0 : read(f, u, sizeof u - 1);
    if (f >= 0) close(f);
    g_dir_miles = !(n >= 2 && u[0] == 'k' && u[1] == 'm');
    g_dir_pu = pu; g_dir_exec = off;
    for (unsigned i = 0; i < 12; ++i) g_dir_run_vt[i] = (unsigned long)&dir_noop;
    dir_log(g_dir_miles ? "on, miles; executor at" : "on, km; executor at", (int)off);
    if (g_dir_test) dir_log("arrow test on", -1);
    return 1;
}
/* HMI thread, every tick while CarPlay runs. */
static void dir_tick(long now) {
    if (g_dir_state < 0 || pthread_self() != g_iba_tid) return;
    if (g_dir_last && now - g_dir_last < DIR_TICK_MS) return;
    g_dir_last = now ? now : 1;
    if (!g_dir_state) {
        g_dir_state = dir_start() ? 1 : -1;
        g_dir_started = now; g_dir_test_at = now + DIR_FIRST_TEST_MS;
        if (g_dir_state < 0) return;
    }
    if (g_dir_pending) {
        if (now - g_dir_queued > 30000) { dir_log("off: the cluster thread has not run our job for 30 s", -1); g_dir_state = -1; }
        return;
    }
    for (unsigned i = 0; i < 16; ++i) g_dir_run[i] = 0;
    g_dir_run[0] = (unsigned long)g_dir_run_vt;
    g_dir_pending = 1; g_dir_queued = now;
    typedef int (*Add)(void*, void*, void*, int, void*);
    int id = ((Add)iba_a(0x08d5f9a4UL))(iba_off((void*)g_dir_pu, g_dir_exec), (void*)DIR_EPOCH, (void*)&dir_cb, 0, (void*)g_dir_run);
    if (id == -1) { g_dir_pending = 0; dir_log("off: the cluster's executor refused the job", -1); g_dir_state = -1; }
}
#endif

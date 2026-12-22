/* cpl_hmi.cpp: HMI runtime for BMW CIC CarPlay, linked into libcicplay.so (HDD).
 *
 * Moved out of CPPlugin.so (NOR flash) so CPPlugin.so stays a small shim (~12-16 KB)
 * on tight /mnt/EFS_RO partitions. Contains everything that runs once libcicplay.so
 * is loaded: HmiMain build profiles, IBA display/audio/voice/L1 state machine,
 * key/PTT/Tel/TUI/GPS hooks and SH4 scanners, HSCT connection table resolver,
 * camera/PDC guard, and the auto-open / USB-hang reconnect loop.
 *
 * No bmw:: C++ types, no new/delete, no exceptions/RTTI: libcicplay.so keeps its
 * pure C runtime dependencies (libusbdi, libm, libc only). */
#include "cpl_messages.h"
#ifndef CPL_HMI_HOST_TEST
#include "cpl_paths.h"
#include "cpl_hmi_api.h"
#ifdef __QNX__
extern "C" {
int open(const char*, int, ...);
int write(int, const void*, unsigned int);
int close(int);
int read(int, void*, unsigned int);
long lseek(int, long, int);
int fsync(int);
int unlink(const char*);
int rename(const char*, const char*);
long lseek(int, long, int);
int mkdir(const char*, int);
int access(const char*, int);
struct timespec { long tv_sec; long tv_nsec; };
int clock_gettime(int, struct timespec*);
int nanosleep(const struct timespec*, struct timespec*);
unsigned int sleep(unsigned int);
int pthread_create(int*, const void*, void* (*)(void*), void*);
int pthread_detach(int);
int pthread_join(int, void**);
int pthread_self(void);
int pthread_mutex_init(void*, const void*);
int pthread_mutex_lock(void*);
int pthread_mutex_unlock(void*);
void* dlopen(const char*, int);
void* dlsym(void*, const char*);
int spawnl(int, const char*, const char*, ...);
int waitpid(int, int*, int);
int kill(int, int);
int shm_open(const char*, int, ...);
void* mmap(void*, unsigned int, int, int, int, long);
int munmap(void*, unsigned int);
int* __get_errno_ptr(void);
}
#define errno (*__get_errno_ptr())
#define ESRCH 3
#define ECHILD 10
#define EINTR 4
#define P_NOWAIT 1
#define WNOHANG 0x0040
#define O_WRONLY 0x0001
#define O_APPEND 0x0008
#define O_CREAT  0x0100
#define O_TRUNC  0x0200
#else
#include <errno.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifndef P_NOWAIT
#define P_NOWAIT 1
#endif
static int spawnl(int, const char*, const char*, ...) { return -1; }
static int host_mtx_init(void* m, const void* a) { return pthread_mutex_init((pthread_mutex_t*)m, (const pthread_mutexattr_t*)a); }
static int host_mtx_lock(void* m) { return pthread_mutex_lock((pthread_mutex_t*)m); }
static int host_mtx_unlock(void* m) { return pthread_mutex_unlock((pthread_mutex_t*)m); }
static int host_pth_create(int* t, const void* a, void* (*fn)(void*), void* arg) {
    pthread_t pt = 0; int rc = pthread_create(&pt, (const pthread_attr_t*)a, fn, arg);
    if (t) *t = (int)(unsigned long)pt;
    return rc;
}
static int host_pth_detach(int t) { return pthread_detach((pthread_t)(unsigned long)t); }
static int host_pth_join(int t, void** r) { return pthread_join((pthread_t)(unsigned long)t, r); }
static int host_pth_self(void) { return (int)(unsigned long)pthread_self(); }
#define pthread_mutex_init host_mtx_init
#define pthread_mutex_lock host_mtx_lock
#define pthread_mutex_unlock host_mtx_unlock
#define pthread_create host_pth_create
#define pthread_detach host_pth_detach
#define pthread_join host_pth_join
#define pthread_self host_pth_self
#endif

#if defined(__QNX__) || defined(__SH__) || defined(__i386__)
typedef char hmi_pointer_must_be_32_bits[sizeof(void*) == 4 ? 1 : -1];
#endif

extern "C" {
int cicplay_start(void);
int cicplay_busy(void);
int cicplay_video_ready(void);
const char* cicplay_status(void);
const char* cicplay_result(void);
int cicplay_input(int, int, int);
int cicplay_location(const struct cpl_location*);
void cicplay_car(int, int);
int cicplay_video_route(int);
int cicplay_watch_start(void);
void cicplay_watch_stop(void);
int cicplay_arrivals(void);
int cicplay_apple_present(void);
int cicplay_usb_hung(void);
int cicplay_dongle_lost(void);
void cicplay_screen_visible(int);
int cicplay_voice_wanted(void);
void cicplay_voice_connection(int);
int cicplay_prompt_wanted(void);
void cicplay_prompt_connection(int);
int cicplay_dra300_probe(void);
int cicplay_audio_state(void);
int cicplay_rgb_offered(void);
int cicplay_rgb_start(void);
int cicplay_rgb_poll(void);
void cicplay_rgb_stop(void);
int cicplay_l1_state(void);
int cicplay_l1_take(void);
void cicplay_l1_release(const char*);
void cicplay_l1_assert(const char*);
unsigned long cicplay_l1_hmi_shows(void);
void cicplay_l1_keep_list(int);
int cicplay_take_request_ui(void);
int cicplay_title(char* out, int size);
int cicplay_direction2(char* road, int size, int* turn, int* exit_no, unsigned* distance_m, char* dist, int dist_size);
int cicplay_lanes(struct cpl_lane* out, int max);
int cicplay_calls(int on);
int cicplay_is_wireless(void);
int cicplay_drop_bt(unsigned char*);
int cicplay_ringing(void);
int cicplay_ring_name(char*, int);
int cicplay_call_state(void);
void cicplay_night(int);
unsigned cicplay_now_playing(char*, unsigned, char*, unsigned, char*, unsigned);
int cicplay_queue(struct cpl_queue*);
int cicplay_queue_title(int, char*, unsigned);
int cicplay_guidance(struct cpl_guidance*);
}

namespace {
enum {
    MODEL_STATUS = 382,
    MODEL_SCREEN = 386,
    MODEL_DARK_LINE = 399,
    MODEL_PHONE_ROW = 451, MODEL_PHONES_LINE = 457, /* 451..456 */
    MODEL_PHONE_CONNECT = 458, MODEL_PHONE_MAIN = 459, MODEL_PHONE_REMOVE = 460, MODEL_PHONE_LINE = 461,
    MODEL_PAIR_TEXT = 653 /* an Info label: wraps */, MODEL_PAIR_CODE = 654, MODEL_PAIR_YES = 656, MODEL_PAIR_NO = 657,
    EVENT_OPEN_CP = 402, EVENT_MAIN = 406, EVENT_PHONES = 408, EVENT_PHONE = 409, EVENT_PAIR = 658
};
#endif /* !CPL_HMI_HOST_TEST */
/* enum airplay_button values (src/airplay/airplay.h), passed through cicplay_input. */
enum { AP_BUTTON_SELECT = 0, AP_BUTTON_HOME = 1, AP_BUTTON_BACK = 2,
       AP_BUTTON_PLAY = 3, AP_BUTTON_PAUSE = 4, AP_BUTTON_PLAY_PAUSE = 5,
       AP_BUTTON_NEXT = 6, AP_BUTTON_PREVIOUS = 7,
       AP_BUTTON_CALL_ACCEPT = 8, AP_BUTTON_CALL_END = 9,
       AP_BUTTON_MUTE = 10,
       AP_BUTTON_SIRI = 11 /* sent as requestSiri (down / up) */ };

/* ---------------- small helpers (no printf in the plugin) ---------------- */
static unsigned int put_int(char* buf, unsigned int pos, int v) {
    char tmp[12]; unsigned int n = 0;
    unsigned int u = v < 0 ? (unsigned int)(-v) : (unsigned int)v;
    if (v < 0) buf[pos++] = '-';
    do { tmp[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    while (n) buf[pos++] = tmp[--n];
    return pos;
}
static unsigned int put_str(char* buf, unsigned int pos, const char* s) {
    while (*s) buf[pos++] = *s++;
    return pos;
}
static unsigned int put_hex(char* b, unsigned int n, unsigned long v) {
    static const char d[] = "0123456789abcdef";
    for (int s = 28; s >= 0; s -= 4) b[n++] = d[(v >> s) & 15];
    return n;
}
static unsigned int str_eq(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}
static void copy_str(char* to, const char* from, unsigned cap) {
    unsigned i = 0; for (; from && from[i] && i + 1 < cap; ++i) to[i] = from[i]; to[i] = 0;
}
static long mono_ms() {
    struct timespec t; clock_gettime(2 /* CLOCK_MONOTONIC */, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}
static int file_exists(const char* p) { return access(p, 0) == 0; }
static int touch(const char* p, int sync) {
    int f = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (f < 0) return 0;
    if (sync) { if (write(f, "1\n", 2) != 2) { close(f); return 0; } fsync(f); }
    close(f); return 1;
}
static const char* snap(const char* src, char* buf, unsigned int cap) {
    unsigned int i = 0;
    if (src) for (; i + 1 < cap && src[i]; ++i) buf[i] = src[i];
    buf[i] = 0; return buf;
}

/* ---------------- logging: only while logs.on exists ---------------- */
#include "log_turn.h"
static volatile int g_logs = 0;
static int clog(const char* s) {
    if (!g_logs) return 1;
    int f = open(CPL_LOGDIR "/plugin.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (f >= 0 && lseek(f, 0, 2 /* SEEK_END */) > CPL_LOG_MAX && cpl_log_aside(CPL_LOGDIR "/plugin.log")) {
        close(f); f = open(CPL_LOGDIR "/plugin.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    }
    if (f < 0) return 1;
    /* monotonic ms first so display steps can be lined up with cicaalive's log,
       which counts from its spawn (logged here as "cicaalive pid") */
    char t[24]; unsigned k = put_int(t, 0, (int)mono_ms()); t[k++] = ' ';
    if (write(f, t, k) < 0) { close(f); return 1; }
    unsigned n = 0; while (s[n]) ++n;
    if (write(f, s, n) >= 0) { (void)!write(f, "\n", 1); }
    close(f);
    return 1;
}
static void clog_val(const char* tag, int value) {
    if (!g_logs) return;
    char b[128]; unsigned n = 0;
    while (tag[n] && n < sizeof(b) - 14) { b[n] = tag[n]; ++n; }   /* a longer tag is cut: "=", the value's 11 characters and the 0 always fit */
    b[n++] = '='; n = put_int(b, n, value); b[n] = 0; clog(b);
}

/* ---------------- host shim bridge (CPPlugin.so) ---------------- */
static cpl_hmi_host g_host;
static void* g_app = 0;
static int g_hmi_tid = -1;
static inline void ui(void* a, unsigned m, const char* v) { if (a && g_host.ui) g_host.ui(a, m, v ? v : ""); }
static inline void host_trigger(void* a, unsigned e) { if (a && g_host.trigger_event) g_host.trigger_event(a, e); }
static inline void location_activate(void* a) { if (a && g_host.location_activate) g_host.location_activate(a); }
static int spawn(void* (*fn)(void*)) {
    int tid = 0;
    int rc = pthread_create(&tid, 0, fn, 0);
    if (rc == 0) pthread_detach(tid);
    return rc;
}
static void status_line(void* app);
/* ---------------- libcicplay ---------------- */
typedef int (*fn_int)(void);
typedef void (*fn_void)(void);
typedef int (*fn_int1)(int);
typedef const char* (*fn_str)(void);
typedef int (*fn_input)(int, int, int);
typedef int (*fn_title)(char*, int);
typedef int (*fn_location)(const struct cpl_location*);
static fn_int g_cp_start = 0, g_cp_busy = 0, g_cp_video = 0;
static fn_str g_cp_status = 0, g_cp_result = 0;
static fn_input g_cp_input = 0;
static fn_location g_cp_location = 0;
typedef void (*fn_car)(int, int);
static fn_car g_cp_car = 0;              /* optional: cicplay_car, the status page's values (cardata.on) */
static fn_int1 g_cp_route = 0;
/* USB watch for auto-open; optional (auto-open is off without them). */
static fn_int g_cp_watch_start = 0, g_cp_arrivals = 0, g_cp_present = 0;
static fn_int g_cp_usb_hung = 0;         /* optional: no reconnect after a USB hang without it */
static fn_int g_cp_dongle_lost = 0;      /* optional: no reconnect when the wireless adapter comes back without it */
static fn_void g_cp_watch_stop = 0;
/* Voice (Siri, calls); optional: without both, no audio connection 0x31 and no
 * steering-wheel voice key (see the voice section). */
typedef void (*fn_void1)(int);
static fn_void1 g_cp_screen_vis = 0;     /* optional: CarPlay's picture shown or hidden (wdijahah's 2026.12.19 pre-release 2) */
static fn_int g_cp_voice_wanted = 0;
static fn_void1 g_cp_voice_conn = 0;
/* Prompts (stream 101 on FABNavi); optional: without both, no audio connection 0x58 and the prompts are not heard. */
static fn_int g_cp_prompt_wanted = 0;
static fn_void1 g_cp_prompt_conn = 0;
/* CarPlay's sound, the DRA300's decoder 3 (required: without both the library is refused as incompatible; there is
 * no other media sound path). Prompts play separately on FABNavi under 0x58 (prompt_tick). */
static fn_int g_cp_dra_probe = 0, g_cp_audio_state = 0;
/* Native 1280x480 route on L1 (libcicplay rgb_route.c, l1_layer.c): without all eight no display start
 * (rgb_missing()). See the native route section below. */
typedef void (*fn_vstr)(const char*);
static fn_int g_cp_rgb_offered = 0, g_cp_rgb_start = 0, g_cp_rgb_poll = 0;
static fn_void g_cp_rgb_stop = 0;
static fn_int g_cp_l1_state = 0, g_cp_l1_take = 0;
static fn_vstr g_cp_l1_release = 0, g_cp_l1_assert = 0;
typedef unsigned long (*fn_ulong)();
static fn_void1 g_cp_l1_keep_list = 0;   /* optional: popups.on, HmiMain's lists kept off while the picture is up */
static fn_ulong g_cp_l1_hmi_shows = 0;   /* optional: HmiMain's show lists so far; menu_hold re-shows only after one */
static fn_title g_cp_title = 0;         /* optional: the song's title for the cluster's track list */
typedef int (*fn_direction)(char*, int, int*, int*, unsigned*, char*, int);
static fn_direction g_cp_direction = 0; /* optional: CarPlay's next turn for the cluster (cluster_dirs.h) */
typedef int (*fn_lanes)(struct cpl_lane*, int);
static fn_lanes g_cp_lanes = 0;         /* optional: the lanes of the next turn, for the cluster (lanes.on) */
typedef int (*fn_calls)(int);
static fn_calls g_cp_calls = 0;         /* optional: the recent calls in the wheel list (calls-list.on) */
static int g_calls_shown = 0;           /* the phone button put the recent calls in the wheel list */
static fn_title g_cp_ring_name = 0;      /* optional: the caller, for the list's top line while it rings */
static fn_int g_cp_ringing = 0;         /* optional: an incoming call offered in the wheel list (caller, Accept, Decline) */
static int g_ring_list;                 /* the wheel list was opened for it */
static int g_ring_picked;               /* a row was picked: the list is not opened again for this call */
static int g_ring_mode;                 /* 1 it rings (caller, Accept, Decline), 2 a call is on (time and caller, End call) */
/* song-list.on: the wheel shows the songs as a list; without it BMW's own three rows (previous / song / next), as the
 * owner prefers (car test 20: the list played the wrong song). Read at each Connect. */
static volatile int g_song_list = 0;
/* 2027.1.28 looktest.on: the recent calls list in each list format (KIListInfo +60) in turn, LOOK_MS each, "Look N" in its
 * first row, for the owner to say which one is BMW's phone look. Formats 0 .. LOOK_LAST; then the list closes. */
enum { LOOK_MS = 6000, LOOK_LAST = 12 };
static int g_look_test = 0, g_look_n = 0; static unsigned long g_look_ms = 0;
static fn_int g_cp_take_request_ui = 0;  /* optional: phone -> car requestUI (OEM exit icon) */
static int (*g_cp_drop_bt)(unsigned char*) = 0;   /* optional: the phone asked to be taken off Bluetooth (bmw_bt.h) */
static fn_int g_cp_call_state = 0;       /* optional: CPL_CALL_* for steering-wheel telephone button */
#ifdef CPL_HMI_HOST_TEST
static unsigned long g_lib_mtx[16];
static int g_lib_ready = 0;
#endif
static volatile int g_cp_polling = 0;
static volatile int g_live_disp = 0;      /* CarPlay video on screen */
static void fs_off();                     /* page 410 back in its frame (popups.on); HMI thread */
static volatile int g_live_user = 0;      /* user wants CarPlay on screen */
static volatile int g_focus_left = 0;     /* picture left by a focus loss (MENU, PDC...) */
static long g_live_disp_ms = 0;
static volatile int g_session_shown = 0;  /* a DSP picture was on screen in this session */
/* Background audio (MENU keeps the sound). See "background audio" below. */
static int g_cam = 0;                         /* camera guard: a camera / PDC view has the screen, nothing of ours is shown */
static volatile int g_disp_hidden = 0;    /* HMI thread: picture hidden, route, 0x80 and cicaalive kept */
static volatile int g_disp_closed = 0;    /* HMI thread -> poll thread: the player ended (any reason) */


#ifdef CPL_HMI_HOST_TEST
/* app = 0: no status text (auto-open thread before the page was ever shown). */
static int load_lib(void* app) {
    if (g_lib_ready) pthread_mutex_lock(g_lib_mtx);
    int ok = g_cp_start != 0;
    if (!ok) {
        if (!file_exists(CPL_LIB)) { clog("install: " CPL_LIB " missing"); ui(app, MODEL_STATUS, CPL_MSG_LIB_MISSING); }
        else {
            void* h = dlopen(CPL_LIB, 2 /* RTLD_NOW */);
            if (!h) { clog("install: dlopen " CPL_LIB " failed"); ui(app, MODEL_STATUS, CPL_MSG_LIB_LOAD_FAILED); }
            else {
                fn_int start = (fn_int)dlsym(h, "cicplay_start");
                g_cp_busy = (fn_int)dlsym(h, "cicplay_busy");
                g_cp_video = (fn_int)dlsym(h, "cicplay_video_ready");
                g_cp_status = (fn_str)dlsym(h, "cicplay_status");
                g_cp_result = (fn_str)dlsym(h, "cicplay_result");
                g_cp_input = (fn_input)dlsym(h, "cicplay_input");
                g_cp_location = (fn_location)dlsym(h, "cicplay_location");
                g_cp_car = (fn_car)dlsym(h, "cicplay_car");
                g_cp_route = (fn_int1)dlsym(h, "cicplay_video_route");
                g_cp_watch_start = (fn_int)dlsym(h, "cicplay_watch_start");
                g_cp_watch_stop = (fn_void)dlsym(h, "cicplay_watch_stop");
                g_cp_arrivals = (fn_int)dlsym(h, "cicplay_arrivals");
                g_cp_present = (fn_int)dlsym(h, "cicplay_apple_present");
                g_cp_usb_hung = (fn_int)dlsym(h, "cicplay_usb_hung");
                g_cp_dongle_lost = (fn_int)dlsym(h, "cicplay_dongle_lost");
                g_cp_screen_vis = (fn_void1)dlsym(h, "cicplay_screen_visible");
                if (!(g_cp_watch_start && g_cp_watch_stop && g_cp_arrivals && g_cp_present))
                    g_cp_watch_start = 0;
                g_cp_voice_wanted = (fn_int)dlsym(h, "cicplay_voice_wanted");
                g_cp_voice_conn = (fn_void1)dlsym(h, "cicplay_voice_connection");
                if (!(g_cp_voice_wanted && g_cp_voice_conn)) {
                    g_cp_voice_wanted = 0; g_cp_voice_conn = 0;
                    clog("voice: libcicplay has no cicplay_voice_wanted/cicplay_voice_connection -> no 0x31, no voice key");
                } else clog("voice: libcicplay voice exports found");
                g_cp_prompt_wanted = (fn_int)dlsym(h, "cicplay_prompt_wanted");
                g_cp_prompt_conn = (fn_void1)dlsym(h, "cicplay_prompt_connection");
                if (!(g_cp_prompt_wanted && g_cp_prompt_conn)) {
                    g_cp_prompt_wanted = 0; g_cp_prompt_conn = 0;
                    clog("prompts: libcicplay has no cicplay_prompt_wanted/cicplay_prompt_connection -> no 0x58, prompts not heard");
                }
                g_cp_dra_probe = (fn_int)dlsym(h, "cicplay_dra300_probe");
                g_cp_audio_state = (fn_int)dlsym(h, "cicplay_audio_state");
                int dra_ok = g_cp_dra_probe && g_cp_audio_state;
                if (!dra_ok) {
                    g_cp_dra_probe = 0; g_cp_audio_state = 0;
                    clog("[cpl.lib.no_dra300] libcicplay has no cicplay_dra300_probe/audio_state: "
                         "incompatible (CarPlay's sound is the DRA300's only)");
                }
                g_cp_rgb_offered = (fn_int)dlsym(h, "cicplay_rgb_offered");
                g_cp_rgb_start = (fn_int)dlsym(h, "cicplay_rgb_start");
                g_cp_rgb_poll = (fn_int)dlsym(h, "cicplay_rgb_poll");
                g_cp_rgb_stop = (fn_void)dlsym(h, "cicplay_rgb_stop");
                g_cp_l1_state = (fn_int)dlsym(h, "cicplay_l1_state");
                g_cp_l1_take = (fn_int)dlsym(h, "cicplay_l1_take");
                g_cp_l1_release = (fn_vstr)dlsym(h, "cicplay_l1_release");
                g_cp_l1_assert = (fn_vstr)dlsym(h, "cicplay_l1_assert");
                g_cp_l1_hmi_shows = (fn_ulong)dlsym(h, "cicplay_l1_hmi_shows");
                g_cp_l1_keep_list = (fn_void1)dlsym(h, "cicplay_l1_keep_list");
                g_cp_take_request_ui = (fn_int)dlsym(h, "cicplay_take_request_ui");
                g_cp_title = (fn_title)dlsym(h, "cicplay_title");
                g_cp_direction = (fn_direction)dlsym(h, "cicplay_direction2");
                g_cp_lanes = (fn_lanes)dlsym(h, "cicplay_lanes");
                g_cp_calls = (fn_calls)dlsym(h, "cicplay_calls");
                g_cp_ringing = (fn_int)dlsym(h, "cicplay_ringing");
                g_cp_ring_name = (fn_title)dlsym(h, "cicplay_ring_name");
                g_cp_call_state = (fn_int)dlsym(h, "cicplay_call_state");
                g_cp_drop_bt = (int (*)(unsigned char*))dlsym(h, "cicplay_drop_bt");
                if (!g_cp_call_state)
                    clog("[cpl.lib.no_call_state] libcicplay has no cicplay_call_state -> steering-wheel tel opens Phone only");
                clog_val("L1: menu hold only after HmiMain's lists (cicplay_l1_hmi_shows; 0: every 500 ms)",
                         g_cp_l1_hmi_shows != 0);
                if (!(g_cp_rgb_offered && g_cp_rgb_start && g_cp_rgb_poll && g_cp_rgb_stop && g_cp_l1_state && g_cp_l1_take &&
                      g_cp_l1_release && g_cp_l1_assert)) {
                    g_cp_rgb_offered = 0; g_cp_rgb_start = 0; g_cp_rgb_poll = 0; g_cp_rgb_stop = 0;
                    g_cp_l1_state = 0; g_cp_l1_take = 0; g_cp_l1_release = 0; g_cp_l1_assert = 0;
                    clog("L1: libcicplay has no cicplay_rgb_* / cicplay_l1_* exports -> no picture");
                } else clog("L1: libcicplay native route exports found");
                if (start && g_cp_busy && g_cp_video && g_cp_status && g_cp_result && g_cp_input && g_cp_route && dra_ok) {
                    g_cp_start = start; ok = 1;
                } else { clog("install: libcicplay lacks an export this plugin needs (other version)"); ui(app, MODEL_STATUS, CPL_MSG_LIB_INCOMPATIBLE); }
            }
        }
    }
    if (g_lib_ready) pthread_mutex_unlock(g_lib_mtx);
    return ok;
}

#else
static void hmi_bind_cicplay() {
    g_cp_start = &cicplay_start;
    g_cp_busy = &cicplay_busy;
    g_cp_video = &cicplay_video_ready;
    g_cp_status = &cicplay_status;
    g_cp_result = &cicplay_result;
    g_cp_input = &cicplay_input;
    g_cp_location = &cicplay_location;
    g_cp_car = &cicplay_car;
    g_cp_route = &cicplay_video_route;
    g_cp_watch_start = &cicplay_watch_start;
    g_cp_watch_stop = &cicplay_watch_stop;
    g_cp_arrivals = &cicplay_arrivals;
    g_cp_present = &cicplay_apple_present;
    g_cp_usb_hung = &cicplay_usb_hung;
    g_cp_dongle_lost = &cicplay_dongle_lost;
    g_cp_screen_vis = &cicplay_screen_visible;
    g_cp_voice_wanted = &cicplay_voice_wanted;
    g_cp_voice_conn = &cicplay_voice_connection;
    g_cp_prompt_wanted = &cicplay_prompt_wanted;
    g_cp_prompt_conn = &cicplay_prompt_connection;
    g_cp_dra_probe = &cicplay_dra300_probe;
    g_cp_audio_state = &cicplay_audio_state;
    g_cp_rgb_offered = &cicplay_rgb_offered;
    g_cp_rgb_start = &cicplay_rgb_start;
    g_cp_rgb_poll = &cicplay_rgb_poll;
    g_cp_rgb_stop = &cicplay_rgb_stop;
    g_cp_l1_state = &cicplay_l1_state;
    g_cp_l1_take = &cicplay_l1_take;
    g_cp_l1_release = &cicplay_l1_release;
    g_cp_l1_assert = &cicplay_l1_assert;
    g_cp_l1_hmi_shows = &cicplay_l1_hmi_shows;
    g_cp_l1_keep_list = &cicplay_l1_keep_list;
    g_cp_take_request_ui = &cicplay_take_request_ui;
    g_cp_title = &cicplay_title;
    g_cp_direction = &cicplay_direction2;
    g_cp_lanes = &cicplay_lanes;
    g_cp_calls = &cicplay_calls;
    g_cp_ringing = &cicplay_ringing;
    g_cp_ring_name = &cicplay_ring_name;
    g_cp_call_state = &cicplay_call_state;
    g_cp_drop_bt = &cicplay_drop_bt;
    clog("voice: libcicplay voice exports found");
    clog_val("L1: menu hold only after HmiMain's lists (cicplay_l1_hmi_shows; 0: every 500 ms)", 1);
    clog("L1: libcicplay native route exports found");
}
static int load_lib(void*) { return g_cp_start != 0; }
#endif
/* ---------------- iDrive -> CarPlay knob ---------------- */
/* The direction key (9..12) whose tilt the phone was told to hold, 0 = none. The phone holds it until the release,
 * so whatever can swallow the key-up releases it: tilt_release(). Nothing limits how long it is held. HMI thread. */
static int g_tilt_key = 0;
static void tilt_release(const char* why) {
    if (!g_tilt_key) return;
    g_tilt_key = 0;
    int rc = g_cp_input ? g_cp_input(CICPLAY_IN_TILT, 0, 0) : -1;
    if (!g_logs) return;
    char b[80]; unsigned n = put_str(b, 0, "tilt released ("); n = put_str(b, n, why); n = put_str(b, n, "), rc"); b[n] = 0; clog_val(b, rc);
}
static void tui_keys_release(const char* why);
/* Down tilts (another direction replaces the held one), repeats of the held key send nothing, its up releases. */
static void tilt_key(int key, int down) {
    static const int tx[4] = {0, 0, -1, 1}, ty[4] = {-1, 1, 0, 0};
    if (!down) { if (key == g_tilt_key) tilt_release("key up"); return; }
    if (key == g_tilt_key) return;
    int rc = g_cp_input(CICPLAY_IN_TILT, tx[key - 9], ty[key - 9]);
    if (rc == 0) g_tilt_key = key;
    else clog_val("tilt not taken, rc", rc);
}
/* TerminalUI (car-verified in AAPlugin): field11 low16 = key, high16 = detents;
 * field12 != 0 = down. CIC keys: 8 push, 9 north, 10 south, 11 west, 12 east,
 * 13/14 rotary, 2 back. CarPlay takes them as its knob device. A direction is a held tilt (full
 * deflection from its down to its up); without field 12 it is not a down. */
static void cp_forward_key(const unsigned* v, unsigned valid) {
    unsigned key = (valid & (1u << 11)) ? v[11] & 0xffff : 0;
    int dir = key >= 9 && key <= 12;
    if (g_cam) { tilt_release("camera view"); tui_keys_release("camera view"); return; }   /* nothing of ours is on screen */
    if (!g_live_disp || !g_cp_input || !(valid & (1u << 11))) {
        if (dir) clog_val("KEY not sent, display off", (int)key);
        const char* why = (valid & (1u << 11)) ? "display off" : "key not decoded";
        tilt_release(why);
        tui_keys_release(why);
        return;
    }
    unsigned steps = v[11] >> 16; if (!steps) steps = 1;
    unsigned f12 = (valid & (1u << 12)) ? v[12] : !dir;
    int down = f12 != 0;
    if (g_logs) {
        char b[80]; unsigned n = put_str(b, 0, "KEY "); n = put_int(b, n, (int)key);
        n = put_str(b, n, " steps="); n = put_int(b, n, (int)steps); n = put_str(b, n, " down="); n = put_int(b, n, down); b[n] = 0; clog(b);
    }
    if (key == 13) g_cp_input(CICPLAY_IN_KNOB, (int)steps, 0);
    else if (key == 14) g_cp_input(CICPLAY_IN_KNOB, -(int)steps, 0);
    else if (key == 8) g_cp_input(CICPLAY_IN_BUTTON, AP_BUTTON_SELECT, down);
    else if (key == 2) g_cp_input(CICPLAY_IN_BUTTON, AP_BUTTON_BACK, down);
    else if (dir) tilt_key((int)key, down);
}

static int cam_page_event(int shown, int is_vis);
/* 2027.1.24: a loss of the page within 2 s of the display coming on was dropped. Car test 25: BMW took the screen for the
 * radio 0.3 s after CarPlay's page came back, and the picture stayed over BMW's screen. Now it is kept and done once
 * the 2 s are over, if the page is still not ours (hide_pending_tick). */
static long g_hide_pend_ms = 0;
static void msg_left();                    /* a BMW message may have taken the screen: watched (msg_tick) */
static int g_msg_page = 0;                 /* page 410 visible, as last told */
static void focus_event(int gained, int has_val) {
    if (g_logs && has_val) clog_val("focus event, gained", gained);
    if (cam_page_event(gained, 0)) return;
    tilt_release("focus event");   /* the key-up may go to another page */
    tui_keys_release("focus event");
    /* Parameter 4 (bool): 1 gained, 0 lost. Only the Map path uses it outside a view (not B1009). B1107's HmiMain
       withholds focus events around camera views and repeats "gained" afterwards: gained while shown is not a loss,
       lost while hidden is not a return. Without it: any event while shown is a loss. */
    if (has_val && (g_live_disp ? gained != 0 : gained == 0)) return;
    /* MENU / leaving our page while CarPlay is shown -> back to the car UI (session keeps running). */
    if (g_live_disp) {
        if ((unsigned long)(mono_ms() - g_live_disp_ms) > 2000UL) { msg_left(); g_live_user = 0; g_focus_left = 1; g_hide_pend_ms = 0; clog("focus lost -> leave CarPlay display"); }
        else { g_hide_pend_ms = mono_ms() | 1; clog("focus lost right after the display came on: done in 2 s if it stays"); }
        return;
    }
    /* Focus came back to the CarPlay page (end of PDC, BACK from the menu...): resume. */
    if (g_focus_left && g_cp_polling) { g_focus_left = 0; g_live_user = 1; clog("focus back -> resume CarPlay display"); }
}
static void key_event(int focus, const unsigned* values, unsigned valid) {
    if (!focus) {
        /* First key on the (empty) CarPlay page after a focus loss: bring the picture
           back instead of sending the key to the phone (as AAPlugin). */
        if (g_focus_left && !g_live_user && g_cp_polling) {
            tilt_release("key resumes the display");
            tui_keys_release("key resumes the display");
            g_live_user = 1; g_focus_left = 0; clog("key -> resume CarPlay display"); return;
        }
        cp_forward_key(values, valid);
        return;
    }
    int has_val = (valid & (1u << 4)) != 0;
    focus_event(has_val ? (values[4] != 0) : -1, has_val);
}
/* Visibility of page 410 (component 410, event 11, parameter 23 = bool visible).
 * Emitted by CAbstractContainer::onContainerVisible on both B1009 (1-byte Parcel) and B1107 (Map Variant 19),
 * and NOT withheld on B1107 while videoBuildUp is blocked (unlike event 1 focus). */
static void nav_note_cp_app();
static void visible_event(int vis) {
    if (g_logs) clog_val("page 410 visible (-1 not known)", vis);
    if (vis < 0) return;
    g_msg_page = vis != 0;
    if (vis) nav_note_cp_app();
    if (!vis) { tilt_release("page hidden"); tui_keys_release("page hidden"); }
    if (cam_page_event(vis, 1)) return;
    if (g_live_disp) {
        if (!vis && (unsigned long)(mono_ms() - g_live_disp_ms) > 2000UL) { msg_left(); g_live_user = 0; g_focus_left = 1; g_hide_pend_ms = 0; clog("page 410 hidden -> leave CarPlay display"); }
        else if (!vis) { g_hide_pend_ms = mono_ms() | 1; clog("page 410 hidden right after the display came on: done in 2 s if it stays"); }
        else g_hide_pend_ms = 0;
        return;
    }
    if (vis) g_hide_pend_ms = 0;
    if (vis && g_focus_left && g_cp_polling) { g_focus_left = 0; g_live_user = 1; clog("page 410 visible -> resume CarPlay display"); }
}
/* HMI thread. */
static void hide_pending_tick() {
    if (!g_hide_pend_ms) return;
    if (!g_live_disp) { g_hide_pend_ms = 0; return; }
    if ((unsigned long)(mono_ms() - g_live_disp_ms) <= 2000UL) return;
    g_hide_pend_ms = 0;
    msg_left();
    g_live_user = 0; g_focus_left = 1; clog("page 410 still not ours 2 s after the display came on -> leave CarPlay display");
}
/* ======================= native HMI services ======================= */
/* AAPlugin's, with its checks, without its video route: CarPlay's differences are the
 * busy check against a cicaalive that is not ours (foreign_live()) and telling libcicplay when the
 * display is ours (route_set()). */
#include "cpl_state.h"
#include "iba_firmware.h"
#include "iba_marshal.h"
#include "iba_profiles.h"
#include "ptt_scan.h"
#include "mfl_roller.h"
#include "dark_mode.h"
#include "ki_track.h"
#include "live_data.h"
#include "hud_arrow.h"
#include "tui_key_scan.h"
#include "nav_key_scan.h"
#include "cpl_buttons.h"
#include "hsct_resolve.h"
#include "cluster_watch.h"
#include "cluster_draw.h"
#include "../bt/bt_phones.h"
#include "cpl_clamp.h"
/* HmiMain build profile (iba_profiles.h). 0 until iba_profile_select() found one;
 * until then iba_a() returns the E9x address unchanged. */
static const IbaProfile* g_iba_profile = 0;
static int g_iba_profile_done = 0;
static unsigned long iba_xlat(const IbaProfile* p, unsigned long a) {
    for (unsigned i = 0; p && i < p->nxlat; ++i) if (p->xlat[i].from == a) return p->xlat[i].to;
    return a;
}
static unsigned long iba_a(unsigned long a) { return iba_xlat(g_iba_profile, a); }
static int iba_sig_ok(const IbaProfile* p, unsigned long a, const unsigned char* bytes) {
    for (unsigned i = 0; i < p->nfix; ++i) if (p->fix[i].from == a) { bytes = p->fix[i].bytes; break; }
    const unsigned char* code = (const unsigned char*)iba_xlat(p, a);
    for (unsigned j = 0; j < 32; ++j) if (code[j] != bytes[j]) return 0;
    return 1;
}
/* First profile whose anchors and marshal fingerprints all match the running HmiMain. */
static const IbaProfile* iba_profile_select() {
    if (g_iba_profile_done) return g_iba_profile;
    g_iba_profile_done = 1;
    for (unsigned p = 0; p < IBA_N(kIbaProfiles); ++p) {
        const IbaProfile* pr = &kIbaProfiles[p];
        int bad = 0;
        for (unsigned i = 0; !bad && i < IBA_N(kIbaAnchors); ++i) bad = !iba_sig_ok(pr, kIbaAnchors[i].address, kIbaAnchors[i].bytes);
        for (unsigned i = 0; !bad && i < IBA_N(kIbaMarshalSigs); ++i) bad = !iba_sig_ok(pr, kIbaMarshalSigs[i].address, kIbaMarshalSigs[i].bytes);
        if (!bad) { g_iba_profile = pr; return pr; }
    }
    return 0;
}
static int auto_busy_control();
static void auto_tick(void*);
static void live_tick(long);
static void dark_tick(long);
static void ki_tick(long);
static void tel_double_tick(unsigned long);
static void hud_tick(long);
static void msg_tick(long);
static void bb_tick(long);
static int msg_busy();
static int hud_needs_tick();
static void* volatile g_nav_obj = 0;               /* HmiMain's CPxyNavigation, from gps_hook */
static int auto_is_shutdown();
static void auto_fail_control(const char*);
static const char* volatile g_iba_msg = "";
static void iba_ui(void*, const char* s) { g_iba_msg = s; clog(s); }
static CplState g_iba;
static unsigned long g_iba_target[5];   /* CDelegateTarget: vptr + 16-byte list */
static int g_iba_target_live = 0, g_iba_checked = 0;
static int g_iba_tid = -1;
static int g_iba_sig_bad = 0;
static void *g_iba_cm = 0;
static void* g_iba_mgr = 0;
static unsigned g_iba_sequence = 0;
static int g_iba_layer = 0;               /* display up: show step done, hide step not yet */
static int g_iba_suspended = 0;
static const char* const kIbaNames[] = {"check", "request audio 0x80", "show picture", "hide picture",
 "release audio", "waiting for ACK", "display running", "finished", "failed"};
static void* iba_off(void* p, unsigned n) { return (char*)p + n; }
/* The connection master's members (and its listener properties) sit pxy_delta bytes off the offsets written here, and
 * COSQNXGFLayerMgr's SetAlpha / GetAlpha / commit lm_slot_delta slots off 14 / 15 / 18: both 0 but for
 * B1003-500-0947B (-8 and -1, iba_profiles.h). */
static void* iba_cm(unsigned n) { return iba_off(g_iba_cm, n + (g_iba_profile ? g_iba_profile->pxy_delta : 0)); }
static unsigned lm_slot(unsigned s) { return s + (g_iba_profile ? g_iba_profile->lm_slot_delta : 0); }
static int iba_before(const char* tag) {
    if (g_logs) { char b[112]; unsigned n = put_str(b, 0, "BEFORE "); n = put_str(b, n, tag); b[n] = 0; clog(b); }
    if (pthread_self() != g_iba_tid) { g_iba.failed = 1; return 0; }
    return 1;
}
static int iba_event(CplOp op, unsigned h, int ok) {
    if (pthread_self() != g_iba_tid) { g_iba_suspended = 1; return 0; }
    int accepted = g_iba.ack(op, h, ok);
    if (accepted) { clog_val(kIbaNames[op], ok); }
    return accepted;
}
/* The audio connection listeners (cm+0x754/0x6f4 request, cm+0x7ec/0x78c release)
 * report every request made through this proxy, by handle: the voice code's own
 * requests (0x31, and 0x80 again after voice) and the prompts' (0x58) are taken by voice_result() and
 * prompt_result() first. */
static int voice_result(int release, unsigned h, int ok);
static int prompt_result(int release, unsigned h, int ok);
static void voice_media_released();
static int voice_media_displaced();
static void clog_media(const char*, int);
static void iba_audio_ack(void*, unsigned short h) {
    if (!voice_result(0, h, 1) && !prompt_result(0, h, 1) && iba_event(CPL_OP_AUDIO, h, 1)) clog_media("answer, granted", 1);
}
static void iba_audio_err(void*, unsigned short h, unsigned char) {
    if (voice_result(0, h, 0) || prompt_result(0, h, 0)) return;
    if (!iba_event(CPL_OP_AUDIO, h, 0)) return;
    clog_media("answer, granted", 0);
    g_iba_msg = CPL_MSG_SOURCE_REFUSED;
}
static int ent_taken();   /* 0x80 is our source and another one has taken its place */
static void iba_release_ack(void*, unsigned short h) {
    if (voice_result(1, h, 1) || prompt_result(1, h, 1)) return;
    if (iba_event(CPL_OP_RELEASE, h, 1)) { clog_media("release answer, ok", 1); voice_media_released(); }
}
/* Releasing 0x80 while 0x31 or another source displaced it (or after the request that should have brought it back
 * was refused) may be refused: 0x80 is not ours then, so that is taken as released rather than leaving the player
 * blocked with "resources held". */
static void iba_release_err(void*, unsigned short h, unsigned char) {
    if (voice_result(1, h, 0) || prompt_result(1, h, 0)) return;
    if ((voice_media_displaced() || ent_taken()) && pthread_self() == g_iba_tid) {
        if (iba_event(CPL_OP_RELEASE, h, 1)) { clog("release of the media audio refused while displaced: taken as released"); voice_media_released(); }
        return;
    }
    if (iba_event(CPL_OP_RELEASE, h, 0)) clog_media("release answer, ok", 0);   /* sent again by media_unanswered */
}
static int iba_signatures() {
    const IbaProfile* pr = iba_profile_select();
    if (!pr) {   /* report the first anchor that differs from the E9x build */
        for (unsigned i = 0; i < IBA_N(kIbaAnchors); ++i)
            if (!iba_sig_ok(&kIbaProfiles[0], kIbaAnchors[i].address, kIbaAnchors[i].bytes)) {
                g_iba_sig_bad = (int)kIbaAnchors[i].address; clog_val("SIGNATURE_MISMATCH", g_iba_sig_bad); break;
            }
        return 0;
    }
    if (g_logs) { char b[112]; unsigned n = put_str(b, 0, "HmiMain profile "); n = put_str(b, n, pr->name); b[n] = 0; clog(b); }
    return 1;
}
static int iba_list(void* proxy, unsigned offset, void* cb, int property = 0) {
    typedef int (*AddListener)(void*, void*, void*, unsigned);
    if (!iba_before("register listener")) return 0;
    return ((AddListener)(property ? iba_a(0x082c2268UL) : iba_a(0x082c2148UL)))(iba_off(proxy, offset + (g_iba_profile ? g_iba_profile->pxy_delta : 0)), g_iba_target, cb, 0);
}
/* The connection master's HighSyncConnectionTableExt (cm+0x890): every audio connection
 * that is built, as 8-byte entries {u16 connection id, u16 pad, u32 state}; the entry
 * count is the byte at +116, the array pointer the word at +132. Resolved at run time via
 * dlsym (_ZTVN20CPxyConnectionMaster27CHighSyncConnectionTableExtE + 8) rather than per-build
 * address tables, and verified against the object at cm+0x890 before use. */
static unsigned long hsct_vptr_want(void* self = 0) {
    if (!g_iba_profile) return 0;
    if (!self) self = dlopen(0, 2);
    return self ? hsct_vptr_from_vtable(dlsym(self, HSCT_VTABLE_SYM)) : 0;
}
static int g_hsct_on = 0;
static char g_hsct_last[200];
static void hsct_log(const char* why) {
    if (!g_logs || !g_hsct_on || !g_iba_cm) return;
    void* prop = iba_cm(0x890);
    typedef int (*Valid)(void*);
    char b[200]; unsigned n = put_str(b, 0, "HSCT ");
    if (!((Valid)iba_a(0x08d1ae64UL))(prop)) n = put_str(b, n, "(not valid)");
    else {
        unsigned count = *((unsigned char*)prop + 116);
        const unsigned char* arr = *(const unsigned char* const*)((char*)prop + 132);
        n = put_str(b, n, "n="); n = put_int(b, n, (int)count);
        for (unsigned i = 0; arr && i < count && i < 16 && n < 170; ++i) {
            unsigned id = *(const unsigned short*)(arr + 8 * i);
            unsigned st = *(const unsigned*)(arr + 8 * i + 4);
            n = put_str(b, n, " 0x");
            static const char hx[] = "0123456789abcdef";
            for (int s = 8; s >= 0; s -= 4) b[n++] = hx[(id >> s) & 15];
            n = put_str(b, n, "/"); n = put_int(b, n, (int)st);
        }
    }
    b[n] = 0;
    if (str_eq(b, g_hsct_last)) return;
    copy_str(g_hsct_last, b, sizeof g_hsct_last);
    n = put_str(b, n, " ("); n = put_str(b, n, why); n = put_str(b, n, ")"); b[n] = 0;
    clog(b);
}
static void ent_renew_seen();
static void mute_pause_seen();
static void hsct_changed(void*, void*) { hsct_log("changed"); ent_renew_seen(); mute_pause_seen(); }
/* ---- CarPlay's sound: entertainment source 0x80 on the DRA300's decoder 3 ----
 * Connection 0x80: AUX IN of the head unit (FBlock 24.01, HmiMain source 17, entertainment). Its default input is the
 * analog AUX1; the helper auxsrc changes Second's name for it to DEC2, the DRA300's decoder 3, which libcicplay feeds
 * (aux_ensure, poll thread). Without that nothing is requested. cicaalive sends the DM642 video only. Only enabled
 * where the connection table and entData/irtData resolve at run time, because they report when another source is
 * picked. When decoder 3 fails the page says so and the picture goes on without sound. */
enum { CONN_ENT = 0x80 };
static int g_ent_seen = 0;                       /* 0x80 was listed in this display */
static int g_ent_stray = 0;                      /* a request was given up: 0x80 may still get connected */
static long g_ent_gone_ms = 0; static int g_ent_other = 0;
static volatile int g_aux = 0;                   /* AuxIn's input: 0 not set yet, 2 DEC2, -1 auxsrc failed (this session) */
/* Decoder 3 (poll thread): the probe at the session start, then cicplay_audio_state each second. Not working -> a note on
 * the status line and one log line with a stable code (aux_ensure); working again -> the note goes. */
static volatile int g_dra_fail = 0;              /* 0 works or not known yet, 1 the probe failed, 2 failed in a display */
static const char* volatile g_dra_note = "";     /* status line */
static const char* media_name() { return "0x80"; }
static void clog_media(const char* what, int v) {
    char b[112]; unsigned n = put_str(b, 0, "media audio "); n = put_str(b, n, media_name()); n = put_str(b, n, ": ");
    n = put_str(b, n, what); b[n] = 0; clog_val(b, v);
}
static unsigned long g_hsct_vptr = 0;            /* 0: table/vptr not resolved or not verified */
/* Entertainment connections on the speakers: resolved at run time from HmiMain's exported
 * CAudioSourceSinkData::entData minus irtData (with 0x12 mute excluded), bounded by each
 * symbol's ELF dynsym st_size via _r_debug (hsct_resolve.h). */
static unsigned short g_ent_conns[HSCT_MAX_ENT_CONNS];
static unsigned g_ent_conns_n = 0;
static int g_hsct_err = 0;                       /* last logged resolution failure, avoids repeat spam */
/* Discs: their player holds the DSP (writer_dm642) as long as its graph lives. */
static const unsigned short kDiscConns[] = {0x24, 0x27, 0x28, 0x86, 0xb4, 0xb7};
static int ent_conns_load(void* self) {
    if (g_ent_conns_n > 0) return HSCT_OK;
    if (!self) return HSCT_ERR_ARG;
    const char* ent_sym = HSCT_ENT_DATA_SYM;
    const unsigned char* ent = (const unsigned char*)dlsym(self, HSCT_ENT_DATA_SYM);
    const unsigned char* irt = (const unsigned char*)dlsym(self, HSCT_IRT_DATA_SYM);
    const struct HsctRDebug* rdbg = (const struct HsctRDebug*)dlsym(self, "_r_debug");
    int no_irt = 0;   /* B1003-500-0947B: neither table, one CAudioSourceSinkData::data with entData's rows, no IRT rows */
    if (!ent && !irt) { ent = (const unsigned char*)dlsym(self, HSCT_DATA_SYM); no_irt = ent != 0; if (no_irt) ent_sym = HSCT_DATA_SYM; }
    if (!ent || (!irt && !no_irt) || !rdbg) {
        if (g_hsct_err != 101) {
            g_hsct_err = 101;
            char b[160]; unsigned n = put_str(b, 0, "[cpl.hsct.no_ent_syms] missing entData=");
            n = put_hex(b, n, (unsigned long)ent); n = put_str(b, n, " irtData=");
            n = put_hex(b, n, (unsigned long)irt); n = put_str(b, n, " _r_debug=");
            n = put_hex(b, n, (unsigned long)rdbg); b[n] = 0; clog(b);
        }
        return HSCT_ERR_NO_SYM;
    }
    unsigned long ent_sz = 0, irt_sz = 0;
    int rc_e = hsct_elf_sym_size(rdbg, ent_sym, (unsigned long)ent, &ent_sz);
    int rc_i = rc_e == HSCT_OK && !no_irt ? hsct_elf_sym_size(rdbg, HSCT_IRT_DATA_SYM, (unsigned long)irt, &irt_sz) : HSCT_OK;
    int rc = rc_e != HSCT_OK ? rc_e : rc_i != HSCT_OK ? rc_i :
             hsct_parse_ent_conns(ent, ent_sz, irt, irt_sz, g_ent_conns, HSCT_MAX_ENT_CONNS, &g_ent_conns_n);
    if (rc != HSCT_OK) {
        g_ent_conns_n = 0;
        if (g_hsct_err != 200 + rc) {
            g_hsct_err = 200 + rc;
            char b[180]; unsigned n = put_str(b, 0, "[cpl.hsct.bad_ent_table] parse failed err=");
            n = put_int(b, n, rc); n = put_str(b, n, " ent_sz=0x"); n = put_hex(b, n, ent_sz);
            n = put_str(b, n, " irt_sz=0x"); n = put_hex(b, n, irt_sz); b[n] = 0; clog(b);
        }
        return rc;
    }
    if (g_logs) {
        char b[160]; unsigned n = put_str(b, 0, "HSCT: entConns=");
        n = put_int(b, n, (int)g_ent_conns_n); n = put_str(b, n, " (ent=");
        n = put_int(b, n, (int)(ent_sz >> 4)); n = put_str(b, n, " irt=");
        n = put_int(b, n, (int)(irt_sz >> 4)); n = put_str(b, n, ")"); b[n] = 0; clog(b);
    }
    return HSCT_OK;
}
/* Is one of the ids (but not skip) in the connection table: 1, 0, or -1 if the table cannot be read. */
static int hsct_has(const unsigned short* ids, unsigned cnt, unsigned skip, unsigned* state = 0) {
    typedef int (*Valid)(void*);
    if (!g_iba_cm || !g_hsct_vptr) return -1;
    void* prop = iba_cm(0x890);
    if (*(unsigned long*)prop != g_hsct_vptr || !((Valid)iba_a(0x08d1ae64UL))(prop)) return -1;
    unsigned count = *((unsigned char*)prop + 116);
    const unsigned char* arr = *(const unsigned char* const*)((char*)prop + 132);
    if (!arr) return count ? -1 : 0;
    for (unsigned i = 0; i < count; ++i) {
        unsigned id = *(const unsigned short*)(arr + 8 * i);
        for (unsigned k = 0; id != skip && k < cnt; ++k) if (ids[k] == id) { if (state) *state = *(const unsigned*)(arr + 8 * i + 4); return 1; }
    }
    return 0;
}
static int ent_listed() { static const unsigned short kMine[] = {CONN_ENT}; return hsct_has(kMine, 1, 0); }
static int ent_other_listed() {
    if (!g_ent_conns_n) return -1;
    return hsct_has(g_ent_conns, g_ent_conns_n, CONN_ENT);
}
static int ent_taken() { return g_ent_seen && ent_listed() == 0; }
static void hsct_subscribe(int need) {
    if ((g_hsct_on && g_hsct_vptr && g_ent_conns_n) || !g_iba_cm) return;
    if (!need && !g_logs) return;
    void* self = dlopen(0, 2);
    unsigned long want = hsct_vptr_want(self);
    if (!want) {
        if (g_hsct_err != 100) {
            g_hsct_err = 100;
            clog("[cpl.hsct.no_vtable] HSCT vtable symbol not found");
        }
        return;
    }
    unsigned long got = *(unsigned long*)iba_cm(0x890);
    if (got != want) {
        if (g_hsct_err != 102) {
            g_hsct_err = 102;
            char b[160]; unsigned n = put_str(b, 0, "[cpl.hsct.bad_vptr] HSCT: unexpected object at cm+0x890 got=");
            n = put_hex(b, n, got); n = put_str(b, n, " want="); n = put_hex(b, n, want); b[n] = 0; clog(b);
        }
        return;
    }
    if (ent_conns_load(self) != HSCT_OK) return;
    g_hsct_err = 0;
    g_hsct_vptr = want;
    if (!g_hsct_on) {
        g_hsct_on = iba_list(g_iba_cm, 0x890, (void*)&hsct_changed, 1);
        if (g_logs) {
            char b[112]; unsigned n = put_str(b, 0, "HSCT: watching the connection table vptr=0x");
            n = put_hex(b, n, want); n = put_str(b, n, " ok="); n = put_int(b, n, g_hsct_on); b[n] = 0; clog(b);
        }
        hsct_log("start");
    }
}
static int iba_check(void* app) {
    if (g_iba_checked) return g_iba.ready;
    if (g_iba_tid == -1) g_iba_tid = pthread_self();
    g_iba_checked = 1;
    if (!iba_before("firmware check")) { iba_ui(app, CPL_MSG_WRONG_HMI_THREAD); return 0; }
    if (!iba_signatures()) { iba_ui(app, CPL_MSG_HMIMAIN_DIFFERENT); return 0; }
    typedef void* (*Factory)(unsigned);
    typedef void (*Ctor)(void*);
    ((Ctor)iba_a(0x08201c58UL))(g_iba_target); g_iba_target_live = 1;
    g_iba_cm = ((Factory)iba_a(0x08b9d1b0UL))(0);
    if (!g_iba_cm) { iba_ui(app, CPL_MSG_AUDIO_SERVICE_MISSING); return 0; }
    if (*(unsigned long*)iba_cm(0x6c8) != iba_a(0x0920cbbcUL)) { iba_ui(app, CPL_MSG_SERVICE_LAYOUT); return 0; }
#define IBA_LIST(p, o, f) if (!iba_list(p, o, (void*)&f)) { iba_ui(app, CPL_MSG_LISTENER_FAILED); return 0; }
    IBA_LIST(g_iba_cm, 0x754, iba_audio_ack)
    IBA_LIST(g_iba_cm, 0x6f4, iba_audio_err)
    IBA_LIST(g_iba_cm, 0x7ec, iba_release_ack)
    IBA_LIST(g_iba_cm, 0x78c, iba_release_err)
#undef IBA_LIST
    hsct_subscribe(1);   /* 0x80's display reads the table, logs or not */
    g_iba.checked(); clog("CHECK_OK"); return 1;
}
static unsigned iba_handle() {
    typedef unsigned short (*Role)();
    unsigned h = ((((Role)iba_a(0x08d6ebbcUL))() & 0xffffU) << 4) | 0xf000U;
    return (h + (g_iba_sequence++ & 15U)) & 0xffffU;
}
static int g_dsp_pid = 0;
static int g_dsp_attempted = 0;
/* Another process reading a video ring: ours (/cpl_live, e.g. a cicaalive of an earlier HmiMain) or Android Auto's
 * (/cicaa_live): its pid, else 0. The ring header (aa_ring.h): magic, size, wpos, rpos, reader_pid (set by cicaalive
 * while attached, 0 when it leaves). A pid left behind by a killed cicaalive is not alive any more (kill(pid, 0) -> ESRCH). */
static int ring_reader(const char* name) {
    int fd = shm_open(name, 0 /* O_RDONLY */, 0);
    if (fd < 0) return 0;
    void* m = mmap(0, 4096, 0x100 /* QNX PROT_READ */, 1 /* MAP_SHARED */, fd, 0);
    close(fd);
    if (m == (void*)-1) return 0;
    const volatile unsigned* h = (const volatile unsigned*)m;
    int pid = h[0] == CPL_LIVE_MAGIC ? (int)h[4] : 0;
    munmap(m, 4096);
    if (pid <= 0 || pid == g_dsp_pid) return 0;
    if (kill(pid, 0) == 0 || errno != ESRCH) return pid;
    return 0;
}
static int foreign_live() {
    int pid = ring_reader(CPL_LIVE_RING);
    return pid ? pid : ring_reader(CPL_AA_LIVE_RING);
}
/* Video latency default: CPL_VLEAD_MS (cpl_paths.h, 150 ms), overridden by vlead_ms.txt. */
/* A whole-number file in [lo, hi] (unit: " ms", or "" for a plain number); missing -> def; anything else is
 * refused in the log and def used. */
static int read_num(const char* path, int def, int lo, int hi, const char* tag, const char* unit) {
    int f = open(path, 0 /* O_RDONLY */);
    if (f < 0) return def;
    char t[16]; int n = (int)read(f, t, sizeof(t) - 1), v = 0, i, digits = 0;
    close(f);
    for (i = 0; i < n && t[i] >= '0' && t[i] <= '9' && v < 100000; ++i, ++digits) v = v * 10 + (t[i] - '0');
    int junk = i < n && t[i] != '\n' && t[i] != '\r' && t[i] != ' ';
    if (!digits || junk || v < lo || v > hi) {
        char b[112]; unsigned k = put_str(b, 0, tag); k = put_str(b, k, " file refused (not a number in ");
        k = put_int(b, k, lo); k = put_str(b, k, ".."); k = put_int(b, k, hi); k = put_str(b, k, unit); k = put_str(b, k, "), default ");
        k = put_int(b, k, def); b[k] = 0; clog(b);
        return def;
    }
    return v;
}
/* read_num, and 0 (off) is allowed too */
static int read_num0(const char* path, int def, int lo, int hi, const char* tag, const char* unit) {
    int v = read_num(path, def, 0, hi, tag, unit);
    if (v && v < lo) { clog_val(tag, v); clog("  below its range: default used"); return def; }
    return v;
}
static int read_ms(const char* path, int def, int lo, int hi, const char* tag) { return read_num(path, def, lo, hi, tag, " ms"); }
/* cicaalive feeds the DM642 from its own process (never decoded in HmiMain). */
static int live_spawn() {
    int other = foreign_live();
    if (other) { clog_val("cicaalive already running (not ours), pid", other); return 0; }
    unlink(CPL_LIVE_STOP);
    if (!iba_before("spawn cicaalive")) return 0;
    int lead = read_ms(CPL_VLEAD_TXT, CPL_VLEAD_MS, 0, 2000, "vlead_ms.txt");
    char vlead[20]; { unsigned n = put_str(vlead, 0, "vlead="); n = put_int(vlead, n, lead); vlead[n] = 0; }
    /* DSP debug level 10 unless dbglvl.txt overrides it: the clock comes from the mailbox page's clock block, and
     * cicaalive raises the level to >= 80 if the block drops out. With logs enabled and no dbglvl.txt, level 10 stays
     * the baseline with 2 s bursts at level 80 every 60 s (dbgburst=60/2) to sample VBUF, ref lines, and DSP CPU
     * without flooding cicaalive.log. dbglvl.txt sets a fixed level with no bursts. */
    int dbg_fixed = file_exists(CPL_DBGLVL_TXT);
    int dbg = read_num(CPL_DBGLVL_TXT, 10, 1, 99, "dbglvl.txt", "");
    char dbg_arg[20]; { unsigned n = put_str(dbg_arg, 0, "dbglvl="); n = put_int(dbg_arg, n, dbg); dbg_arg[n] = 0; }
    const char* burst_arg = g_logs && !dbg_fixed ? "dbgburst=60/2" : "dbgburst=0";
    /* procs.on (with logs on): cicaalive logs per-process CPU every 5 s (procs=5) and the threads of io-usb,
     * dev-dspipc and HmiMain every 30 s (read-only via /proc). */
    int procs = g_logs && file_exists(CPL_PROCS_ON) ? 5 : 0;
    char procs_arg[20]; { unsigned n = put_str(procs_arg, 0, "procs="); n = put_int(procs_arg, n, procs); procs_arg[n] = 0; }
    /* DSP video flow control (0 = off): a picture counts as done once the DSP decoded it (the RGB block's decoded
     * count) or once shown, whichever comes first. */
    int vflow = read_num0(CPL_VFLOW_TXT, CPL_VFLOW_KB, 300, 950, "vflow_kb.txt", " KB");
    int vpics = read_num0(CPL_VPICS_TXT, CPL_VPICS, 2, 32, "vpics.txt", " pictures");
    int rtprio = read_num0(CPL_RTPRIO_TXT, CPL_RTPRIO, 11, 20, "rtprio.txt", "");
    char vflow_arg[20]; { unsigned n = put_str(vflow_arg, 0, "vflow="); n = put_int(vflow_arg, n, vflow); vflow_arg[n] = 0; }
    char vpics_arg[20]; { unsigned n = put_str(vpics_arg, 0, "vpics="); n = put_int(vpics_arg, n, vpics); vpics_arg[n] = 0; }
    char rtprio_arg[20]; { unsigned n = put_str(rtprio_arg, 0, "rtprio="); n = put_int(rtprio_arg, n, rtprio); rtprio_arg[n] = 0; }
    clog_val("cicaalive vflow KB (video sent to the DSP, not yet decoded, 0 off)", vflow);
    clog_val("cicaalive vpics (pictures sent to the DSP, not yet decoded, 0 off)", vpics);
    clog_val("cicaalive rtprio (main loop and libdspipc threads, 0 off)", rtprio);
    clog_val("cicaalive video lead ms", lead);
    /* cicaalive is video-only (audio goes through the DRA300): it holds DSP debug level 100 until the clock start is
     * known, reads the clock from the DSP clock block while libcicplay offers it, and never performs a fresh start or
     * backlog resync (which can stall the DM642).
     * dbglvl=N sets the level after the clock phase (10, or dbglvl.txt); kept while the clock block drives, else at
     * least 80 (avSync's "Vid Early"/"Vid Late" lines carry ref=). */
    clog_val("cicaalive dbglvl (DSP level after the clock phase)", dbg);
    clog_val("cicaalive level-80 bursts, 2 s in every 60 s (logs on, no dbglvl.txt)", g_logs && !dbg_fixed);
    clog_val("cicaalive procs s (process CPU lines, procs.on with logs on, 0 off)", procs);
    /* Do not pass vlate: stamping pictures late causes avSync to answer "Vid Late" with "Skip N frames" and freeze
     * display output after the initial PTS-0 pictures. */
    g_dsp_pid = spawnl(P_NOWAIT, CPL_LIVE, CPL_LIVE, "live", g_logs ? CPL_LOGDIR "/cicaalive.log" : "", vlead,
                       dbg_arg, vflow_arg, vpics_arg, rtprio_arg, burst_arg, (char*)0);   /* no procs=: cicaalive has none since 2026.12.16 */
    clog_val("cicaalive pid", g_dsp_pid);
    if (g_dsp_pid <= 0) { g_dsp_pid = 0; return 0; }
    return 1;
}
static void live_exit_seen(int st);   /* cicaalive's wait status: a stuck DSP is rebooted before the next session */
static int live_prepare(void* app) {
    if (!g_dsp_attempted) {
        g_dsp_attempted = 1;
        if (!live_spawn()) { g_iba.failed = 1; iba_ui(app, CPL_MSG_LIVE_START_FAILED); return 0; }
        return 0;   /* the next tick goes on with the show step */
    }
    if (!g_dsp_pid) return 0;
    int status = 0; int r = waitpid(g_dsp_pid, &status, WNOHANG);
    int error = r < 0 ? errno : 0;
    if (r == 0) return 1;
    if (r < 0 && error != ECHILD) { if (error != EINTR) g_iba.failed = 1; return 0; }
    if (r > 0) live_exit_seen(status);
    g_dsp_pid = 0; g_iba.failed = 1; iba_ui(app, CPL_MSG_LIVE_ENDED); return 0;
}
static int live_reap() {
    if (!g_dsp_pid) return 1;
    touch(CPL_LIVE_STOP, 0);
    int st = 0; int r = waitpid(g_dsp_pid, &st, WNOHANG);
    int error = r < 0 ? errno : 0;
    if (r < 0 && error != ECHILD) return 0;
    if (r == g_dsp_pid || r < 0) { g_dsp_pid = 0; clog_val("cicaalive exit status", st); if (r > 0) live_exit_seen(st); return 1; }
    return 0;
}
/* While CarPlay is shown the layermanager's list is {CPL_L1_CID_NONE} (nothing of the HMI on display 0; our
 * picture is on L1 below) and the logical layer of the HMI menu (cid 256) has alpha 0. */
typedef int (*LmgrShow)(int*, int, int);
static LmgrShow g_lmgr_show = 0;
static int g_menu_hidden = 0, g_menu_idx = -1, g_menu_reasserts = 0;
/* Native route state of the current display (see the native route section below). */
static int g_rgb_active = 0;     /* cicplay_rgb_start succeeded; not stopped */
static int g_rgb_shown = 0;      /* {CPL_L1_CID_NONE} is the show list (menu hidden, re-asserted), L1 taken or asked */
static int g_rgb_seen = 0;       /* this display had a DSP picture (SHOWING) */
static int g_rgb_pending = 0;    /* a stop waits for the DSP before the unregister: keep ticking */
static long g_rgb_pending_ms = 0, g_rgb_begin_ms = 0;
static int g_rgb_last = -9;      /* last cicplay_rgb_poll() result (logged on change) */
static int g_l1_last = -9;       /* last cicplay_l1_state() (logged on change) */
static void l1_release(const char* why);
static unsigned char g_menu_saved = 255;
static long g_menu_last = 0;
static unsigned long g_menu_hmi_seen = 0;   /* cicplay_l1_hmi_shows() at our last show */
static int g_hmi_alpha = 0;                 /* the menu layer's alpha over CarPlay: 255 with popups.on, else 0 */
static int menu_list_cid() { return g_hmi_alpha ? 256 : CPL_L1_CID_NONE; }
static int text_ptr(unsigned long v) { return v >= 0x08000000UL && v < 0x09000000UL; }
static LmgrShow lmgr_show_fn() {
    if (g_lmgr_show) return g_lmgr_show;
    void* h = dlopen("libproject_qnxapp_collect_srvlayermanager_client.so", 2);
    if (!h) h = dlopen("/usr/lib/libproject_qnxapp_collect_srvlayermanager_client.so", 2);
    if (h) g_lmgr_show = (LmgrShow)dlsym(h, "lmgrShowDisplayables");
    return g_lmgr_show;
}
static int menu_find_layer() {
    if (!g_iba_mgr) return -1;
    for (int i = 0; i < 28; i++) {
        unsigned char* e = (unsigned char*)g_iba_mgr + 16 * i;
        void* obj = *(void**)(e + 12); int cid = -1;
        if (obj) {
            unsigned long* vt = *(unsigned long**)obj;
            if (text_ptr((unsigned long)vt) || ((unsigned long)vt >= 0x09000000UL && (unsigned long)vt < 0x0a000000UL))
                if (text_ptr(vt[17])) { typedef int (*Cid)(void*); cid = ((Cid)vt[17])(obj); }
        }
        if (cid == 256) return i;
    }
    return -1;
}
/* ---------------- camera guard (B1107, B1009) ----------------
 * HmiMain's camera views and PDC would stay under our list {CPL_L1_CID_NONE}, and on B1107 leaving reverse lands on
 * page 20 (Connect) instead of page 410 unless CarPlay tracks the view and reopens page 410 afterwards.
 * Always on for builds in kCamBuilds. While the active application is 11..13 (parking /
 * PDC / rear / top view, side view, night vision), L1 is blocked by cid 28, or the layer 26 counter is not 0, the screen
 * is HmiMain's: L1 is handed back (capture bound back), menu alpha returns, and HmiMain re-applies its OWN list (never
 * {256} alone, which drops cid 28). The view's own focus/visibility events are not MENU (cam_page_event); whether the
 * user switched away during the view is told by the active application after it, and if still in CarPlay's application
 * page 410 is reopened (EVENT_OPEN_CP) and L1 is taken back. Failed checks degrade gracefully (note on the page).
 * need_tuiv: on B1009 page 410 asks for TUI video itself unless tuiv_hook is installed, so counter26 counts only
 * with the hook; on B1107 page 410 never asks for it (verified statically). A build without a row in kCamBuilds
 * has no guard. */
struct CamBuild { const char* profile; unsigned long appmgr, app_vptr, commit, commit_sig0, commit_sig1, draw_begin, draw_end; int need_tuiv; };
static CamBuild kCamBuilds[] = {
    {"B1107-501-1121A (E60 LCI)", 0x092dff88UL, 0x091e01b4UL, 0x08aec5ecUL, 0x4f222fe6UL, 0x88015041UL, 0x08aee7a0UL, 0x08aeb724UL, 0},
    {"B1009-500-1019C (US E9x, Build 91)", 0x08ffc438UL, 0x08f1a65cUL, 0x08a0724cUL, 0x4f222fe6UL, 0x88015041UL, 0x08a09400UL, 0x08a06384UL, 1},
    {"9283417A (E9x)", 0x092e1100UL, 0x091e1320UL, 0x08aed47cUL, 0x4f222fe6UL, 0x88015041UL, 0x08aef630UL, 0x08aec5b4UL, 0},
    {"B1107-501-1123S (F30 Rev 76617)", 0x092e1918UL, 0x091e1afcUL, 0x08aed884UL, 0x4f222fe6UL, 0x88015041UL, 0x08aefa38UL, 0x08aec9bcUL, 0},
    {"B1203-490-1135A (9278067A, China)", 0x092f2634UL, 0x091f1e0cUL, 0x08af81e0UL, 0x4f222fe6UL, 0x88015041UL, 0x08afa394UL, 0x08af7318UL, 0},
    {"B1203-490-1143A (E89 China)", 0x092f3f84UL, 0x091f3750UL, 0x08af8ca4UL, 0x4f222fe6UL, 0x88015041UL, 0x08afae58UL, 0x08af7ddcUL, 0},
    {"B1107-501-1123C (F-series Japan)", 0x092e0668UL, 0x091e0894UL, 0x08aeccd0UL, 0x4f222fe6UL, 0x88015041UL, 0x08aeee84UL, 0x08aebe08UL, 0},
    {"B1203-490-1215A (F-series China)", 0x092f5b34UL, 0x091f4ffcUL, 0x08af931cUL, 0x4f222fe6UL, 0x88015041UL, 0x08afb4d0UL, 0x08af8454UL, 0},
    {"L5 B1107-501-1121A (Rolls-Royce)", 0x092ddbc8UL, 0x091ddee0UL, 0x08ae61f4UL, 0x4f222fe6UL, 0x88015041UL, 0x08ae83a8UL, 0x08ae532cUL, 0},
    {"L5 B1203-490-1207A (Rolls-Royce China)", 0x092f28e4UL, 0x091f2164UL, 0x08af2d48UL, 0x4f222fe6UL, 0x88015041UL, 0x08af4efcUL, 0x08af1e80UL, 0},
    {"B1103-500-1048A (E9x LCI, C16A)", 0x0929c044UL, 0x091a1790UL, 0x08ac8d24UL, 0x4f222fe6UL, 0x88015041UL, 0x08acaed8UL, 0x08ac7e5cUL, 0},
    {"B1009-500-1023BJ (Build 106)", 0x08ffc020UL, 0x08f1a244UL, 0x08a06e84UL, 0x4f222fe6UL, 0x88015041UL, 0x08a09038UL, 0x08a05fbcUL, 1},
    {"B1009-500-1023C (Build 107)", 0x08ffb2b0UL, 0x08f19574UL, 0x08a06304UL, 0x4f222fe6UL, 0x88015041UL, 0x08a084b8UL, 0x08a0543cUL, 1},
    {"B1103-500-1049A (Build 44)", 0x0929c104UL, 0x091a1850UL, 0x08ac8df0UL, 0x4f222fe6UL, 0x88015041UL, 0x08acafa4UL, 0x08ac7f28UL, 0},
    {"B1009-500-1023AJ (Build 100)", 0x08ffc040UL, 0x08f1a264UL, 0x08a06e88UL, 0x4f222fe6UL, 0x88015041UL, 0x08a0903cUL, 0x08a05fc0UL, 1},
    {"B1009-500-1023B (Build 103)", 0x08ffb2b0UL, 0x08f19574UL, 0x08a06308UL, 0x4f222fe6UL, 0x88015041UL, 0x08a084bcUL, 0x08a05440UL, 1},
    {"B1107-501-1123B (F10 1107)", 0x092defa8UL, 0x091df1d4UL, 0x08aec610UL, 0x4f222fe6UL, 0x88015041UL, 0x08aee7c4UL, 0x08aeb748UL, 0},
    {"B1107-501-1123I (Build 23)", 0x092e0850UL, 0x091e0a78UL, 0x08aecebcUL, 0x4f222fe6UL, 0x88015041UL, 0x08aef070UL, 0x08aebff4UL, 0},
    {"B1107-501-1123Q (Build 41)", 0x092e18f8UL, 0x091e1adcUL, 0x08aed884UL, 0x4f222fe6UL, 0x88015041UL, 0x08aefa38UL, 0x08aec9bcUL, 0},
    /* B1003-500-0947B: commit is COSQNXGFLayerMgr slot 17 there (lm_slot); no TUI service to hook: its TUI page
     * (CAbstractTerminalUI) builds source 9 itself when shown, so counter26 counts only with a hook, as on B1009 */
    {"B1003-500-0947B (Build 51)", 0x08dc6f08UL, 0x08d005bcUL, 0x088a87e8UL, 0x4f222fe6UL, 0x88015041UL, 0x088ad380UL, 0x088a7920UL, 1},
};
static const CamBuild* g_cam_b = 0;   /* checked: the guard works */
/* g_cam: above, with the display's state */
static int g_cam_off = 0;             /* ticks since the last view */
static int g_cam_last = -1;           /* last logged state */
static int g_cam_open = 0;            /* the open of page 410 waits for the view's end (cam_event) */
static int g_cam_app = -1;            /* the application before the view, -1 not known */
static int g_cam_left = 0;            /* the user left CarPlay during the view (cam_leave) */
static const char* volatile g_cam_note = "";   /* status line */
static int tuiv_installed();
static int auto_request(int);
/* HMI thread, once g_iba_mgr and the draw object are known: verify the addresses; always returns 1 (degrades cleanly). */
static int cam_arm() {
    const CamBuild* b = 0;
    for (unsigned i = 0; i < IBA_N(kCamBuilds); ++i)
        if (g_iba_profile && str_eq(kCamBuilds[i].profile, g_iba_profile->name)) b = &kCamBuilds[i];
    if (!b || g_cam_b) return 1;
    typedef void* (*Draw)(); void* draw = ((Draw)iba_a(0x08ae34e4UL))();
    void* self = dlopen(0, 2);
    unsigned long* appvt = self ? (unsigned long*)dlsym(self, "_ZTV22CHmiApplicationManager") : 0;
    unsigned long* mvt = g_iba_mgr ? *(unsigned long**)g_iba_mgr : 0;
    unsigned long* dvt = draw ? *(unsigned long**)draw : 0;
    int ok = appvt && (unsigned long)appvt + 8 == b->app_vptr && *(unsigned long*)b->appmgr == b->app_vptr &&
             mvt && mvt[lm_slot(18)] == b->commit && *(const unsigned long*)b->commit == b->commit_sig0 &&
             *(const unsigned long*)(b->commit + 4) == b->commit_sig1 &&
             dvt && dvt[11] == b->draw_begin && dvt[9] == b->draw_end;
    clog_val("camera guard armed", ok ? 1 : 0);
    if (ok) g_cam_b = b;
    g_cam_note = "";
    if (!ok) { g_cam_note = CPL_MSG_NOTE_NO_CAMERA_GUARD; clog("camera guard: checks failed, CarPlay runs without it"); }
    return 1;
}
/* The active application (word at +60 of the static application manager), -1 if it is not what was checked. */
static int cam_app() {
    if (!g_cam_b || *(unsigned long*)g_cam_b->appmgr != g_cam_b->app_vptr) return -1;
    return (int)((unsigned long*)g_cam_b->appmgr)[15];
}
/* 1: a camera / PDC view has (or may have) the screen. Unknown appmgr counts as 0 (degrades cleanly). */
static int cam_view() {
    if (!g_cam_b) return 0;
    if (g_cp_l1_state && g_cp_l1_state() == CPL_L1ST_BLOCKED) return 1;
    int app = cam_app();
    if (app < 0) return 0;
    if (app >= 11 && app <= 13) return 1;
    return (!g_cam_b->need_tuiv || tuiv_installed()) && *(unsigned long*)iba_a(0x091fda28UL) != 0;
}
/* HmiMain re-applies its own list: the menu layer's alpha back, dirty flag (mgr + 4), commit. No list of ours. */
static void cam_give_back() {
    typedef void* (*Draw)(); void* draw = ((Draw)iba_a(0x08ae34e4UL))();
    if (!g_iba_mgr || !draw) return;
    unsigned long* vt = *(unsigned long**)g_iba_mgr; unsigned long* dvt = *(unsigned long**)draw;
    typedef int (*Begin)(void*); typedef void (*End)(void*); typedef void (*Commit)(void*);
    typedef int (*GetAlpha)(void*, unsigned, unsigned char*); typedef void (*SetAlpha)(void*, unsigned, unsigned);
    int d = ((Begin)dvt[11])(draw);
    int i = menu_find_layer(); if (i < 0) i = g_menu_idx;
    if (i >= 0) {
        unsigned char a = 0;
        if (((GetAlpha)vt[lm_slot(15)])(g_iba_mgr, (unsigned)i, &a) && a == 0)
            ((SetAlpha)vt[lm_slot(14)])(g_iba_mgr, (unsigned)i, g_menu_saved ? g_menu_saved : 255);
    }
    unsigned long* dirty = (unsigned long*)g_iba_mgr + 1;
    if (*dirty != 1) *dirty = 1;
    ((Commit)vt[lm_slot(18)])(g_iba_mgr);
    if (d == 1) ((End)dvt[9])(draw);
    if (*dirty == 1) {   /* not applied: at least menu and camera */
        LmgrShow f = lmgr_show_fn(); int cids[2] = {256, 28}; int rc = f ? f(cids, 2, 0) : -1;
        clog_val("camera guard: HmiMain did not re-apply, list {256, 28} rc", rc);
    }
    g_menu_idx = -1; g_menu_saved = 255;
}
/* keep: the user went to another page while a view was up. As a focus loss: the poll thread hides or stops the display,
 * and until it has, rgb_show does not bring the picture back. */
static void cam_leave(const char* why) { g_cam_left = 1; g_live_user = 0; g_focus_left = 1; clog(why); }
/* HMI thread, every tick before rgb_tick / menu_hold: 1 a view has the screen. */
static int cam_tick() {
    if (!g_cam_b || !g_iba_mgr) return 0;
    if (!g_iba_layer) { g_cam = 0; return 0; }   /* no display: nothing to guard */
    int v = cam_view();
    if (v != g_cam_last) { g_cam_last = v; clog_val("camera guard: view on screen", v); clog_val("  active application", cam_app());
        clog_val("  layer 26 counter", (int)*(unsigned long*)iba_a(0x091fda28UL)); }
    if (v) {
        g_cam_off = 0;
        if (!g_cam) { g_cam = 1; tilt_release("camera view"); tui_keys_release("camera view"); }
        /* also when our list came up in a moment the view was not known yet */
        l1_release("L1: camera guard, view on screen -> capture bound back");
        if (g_menu_hidden) {
            g_menu_hidden = 0; g_rgb_shown = 0;
            cam_give_back(); g_menu_reasserts = 0; g_menu_last = 0;
            clog("camera guard: picture off the screen, HmiMain's own list re-applied");
        }
        return 1;
    }
    if (!g_cam) { g_cam_app = cam_app(); return 0; }
    int app = cam_app();
    if (g_live_disp && g_live_user && g_cam_app >= 0 && app >= 0 && app != g_cam_app)
        cam_leave("camera guard: another application after the view -> leave CarPlay display");
    if (++g_cam_off >= 2) {
        g_cam = 0; clog("camera guard: view gone, the picture may show again");
        /* page 410 in front again whatever the view left there (e.g. B1107 returning to page 20 Connect), so keys and L1 restore */
        if (g_live_disp && g_live_user) { g_cam_open = 1; g_live_disp_ms = mono_ms(); }
        if (g_cam_open && g_live_disp && g_live_user && g_app) host_trigger(g_app, EVENT_OPEN_CP);
        g_cam_open = 0;
    }
    return g_cam;
}
/* HMI thread: focus (is_vis=0, shown=gained) or visibility (is_vis=1, shown=visible) of page 410 (1 on, 0 off, -1 unknown).
 * Returns 1 if handled by the camera/view guard (while a view is up or during its 2-tick cooldown).
 *  - display up: the view takes focus/visibility and gives it back, neither is MENU; if view is active now on the HMI
 *    thread, cam_tick() runs immediately so L1 hands back with 0 ms wait.
 *  - display hidden or off: off/unknown is no return; on resumes (picture still waits for the view's end). */
static int cam_page_event(int shown, int is_vis) {
    if (!g_cam_b) return 0;
    int view = cam_view();
    if (!view && !g_cam) return 0;
    if (view) {
        if (!auto_busy_control()) auto_request(0);   /* the guard needs the worker's ticks */
        if (g_iba_mgr && pthread_self() == g_iba_tid) cam_tick();   /* immediate hand-back on HMI thread */
    }
    if (!g_live_disp) return shown < 0 ? view : !shown;
    tilt_release(is_vis ? "page hidden" : "focus event");
    tui_keys_release(is_vis ? "page hidden" : "focus event");
    if (shown > 0 && g_cam_left && !g_live_user) {
        g_cam_left = 0; g_live_user = 1; g_focus_left = 0;
        clog(is_vis ? "page 410 visible after the view -> resume CarPlay display"
                    : "focus back after the view -> resume CarPlay display");
    } else if (!shown && !view && g_live_user) {
        int app = cam_app();
        if (!is_vis || (app >= 0 && g_cam_app >= 0 && app != g_cam_app))
            cam_leave(is_vis ? "page 410 hidden after the view -> leave CarPlay display"
                             : "focus lost after the view -> leave CarPlay display");
    }
    return 1;
}
/* Our pages (410 and the main page) open over whatever is up, so not over a view: the open of 410 waits for its end
 * (cam_tick), the main page is left out (the view's own end shows what was under it). */
static void cam_event(void* app, unsigned e) {
    if (g_cam_b && (g_cam || cam_view())) {
        g_cam_open = e == EVENT_OPEN_CP;
        clog_val("camera guard: page event held back", (int)e); return;
    }
    g_cam_open = 0; host_trigger(app, e);
}
/* Menu alpha 0 and the show list {CPL_L1_CID_NONE}, each followed by cicplay_l1_assert (a list without cid 28 disables
 * gf 6). menu_hold re-applies it at most every 500 ms only after HmiMain issues its own list (applyLayerSetup replaces
 * ours); unconditionally re-sending every 500 ms blanks L1 until the re-assert and causes a periodic black flash on
 * B1107-501-1121A. Falls back to periodic 500 ms re-assert if cicplay_l1_hmi_shows is absent.
 * Returns lmgrShowDisplayables' result (0 ok). */
static int menu_hide() {
    if (!g_menu_hidden) {
        g_menu_hidden = 1; g_menu_idx = -1;
        g_hmi_alpha = file_exists(CPL_POPUPS_ON) ? 255 : 0;
        if (g_hmi_alpha) clog("popups.on: HMI menu layer kept over CarPlay");
        if (g_iba_mgr) {
            int i = menu_find_layer();
            unsigned long* vt = *(unsigned long**)g_iba_mgr;
            if (i >= 0 && vt[lm_slot(14)] == iba_a(0x08af0210UL) && vt[lm_slot(15)] == iba_a(0x08af0278UL)) {
                typedef int (*GetAlpha)(void*, unsigned, unsigned char*);
                typedef void (*SetAlpha)(void*, unsigned, unsigned);
                unsigned char a = 255; if (((GetAlpha)vt[lm_slot(15)])(g_iba_mgr, (unsigned)i, &a)) g_menu_saved = a;
                ((SetAlpha)vt[lm_slot(14)])(g_iba_mgr, (unsigned)i, (unsigned)g_hmi_alpha); g_menu_idx = i;
                if (g_cam_b && !g_cam_b->need_tuiv) {   /* committed now on B1107, or HmiMain's next update would replace our list */
                    typedef void* (*Draw)(); void* draw = ((Draw)iba_a(0x08ae34e4UL))();
                    typedef int (*Begin)(void*); typedef void (*End)(void*); typedef void (*Commit)(void*);
                    unsigned long* dvt = draw ? *(unsigned long**)draw : 0;
                    int d = dvt ? ((Begin)dvt[11])(draw) : 0;
                    ((Commit)vt[lm_slot(18)])(g_iba_mgr);
                    if (d == 1) ((End)dvt[9])(draw);
                }
            }
        }
    }
    LmgrShow f = lmgr_show_fn();
    if (g_cp_l1_hmi_shows) g_menu_hmi_seen = g_cp_l1_hmi_shows();
    int cids[1] = {menu_list_cid()}, rc = f ? f(cids, 1, 0) : -1;
    if (f) clog_val(g_hmi_alpha ? "show list {0x100} (the HMI over L1): rc" : "show list {29} (nothing of display 0 but L1): rc", rc);
    else clog("show list: lmgrShowDisplayables not found");
    if (f && rc == 0) g_cp_l1_assert("own show");
    g_menu_last = mono_ms();
    return rc;
}
static void menu_hold(long now) {
    if (!g_menu_hidden || !g_lmgr_show || now - g_menu_last < 500) return;
    if (g_cp_l1_hmi_shows) {
        unsigned long n = g_cp_l1_hmi_shows();
        if (n == g_menu_hmi_seen) return;      /* no list of HmiMain's since ours: ours is still the one shown */
        g_menu_hmi_seen = n;
    }
    g_menu_last = now; int cids[1] = {menu_list_cid()}; g_lmgr_show(cids, 1, 0); g_menu_reasserts++;
    g_cp_l1_assert("menu hold");
}
/* Every way the screen goes back to the HMI passes here first: L1 off and the capture bound back (idempotent). */
static void l1_release(const char* why) {
    if (!g_cp_l1_release) return;
    if (g_rgb_shown) clog(why);
    g_cp_l1_release(why);
}
static void menu_restore() {
    l1_release("L1: screen back to the HMI -> capture bound back first");
    if (!g_menu_hidden) return;
    g_menu_hidden = 0;
    if (g_cam_b && (!g_cam_b->need_tuiv || cam_view())) {   /* a show list {256} would drop a camera's layer */
        cam_give_back();
        clog_val("HmiMain's own list re-applied, re-asserts", g_menu_reasserts);
        g_menu_reasserts = 0; g_menu_last = 0;
        return;
    }
    if (g_menu_idx >= 0 && g_iba_mgr) {
        unsigned long* vt = *(unsigned long**)g_iba_mgr;
        typedef void (*SetAlpha)(void*, unsigned, unsigned);
        ((SetAlpha)vt[lm_slot(14)])(g_iba_mgr, (unsigned)g_menu_idx, g_menu_saved); g_menu_idx = -1;
    }
    LmgrShow f = lmgr_show_fn();
    if (f) { int cids[1] = {256}; f(cids, 1, 0); }
    clog_val("show list {0x100} after the L1 picture, re-asserts", g_menu_reasserts);
    g_menu_reasserts = 0; g_menu_last = 0;
}
/* The CIC's system log (dev-videoctrl: "vcap disabled", "standard changed", ...) into the
 * log folder, which the stick collects. One unreaped ksh per call (at stop only). */
static void slog_dump(const char* tag) {
    if (!g_logs) return;
    struct timespec t; clock_gettime(0 /* CLOCK_REALTIME */, &t);
    clog_val("realtime s (sloginfo clock)", (int)t.tv_sec);
    char cmd[160]; unsigned n = put_str(cmd, 0, "sloginfo > " CPL_LOGDIR "/slog_");
    n = put_str(cmd, n, tag); n = put_str(cmd, n, ".txt 2>&1"); cmd[n] = 0;
    clog_val("sloginfo pid", spawnl(P_NOWAIT, "/bin/ksh", "ksh", "-c", cmd, (char*)0));
}
/* ======================= native 1280x480 route (L1) ======================= */
/* The only way to the screen.
 * libcicplay offers the phone 1280x480 when its mailbox is ready (cicplay_rgb_offered). At the show step (0x80 granted,
 * cicaalive spawned) cicplay_rgb_start() makes two UYVY surfaces on hardware layer L1 (gf 6) on this (HMI) thread and
 * gives the DSP their bus addresses through the mailbox; libcicplay's flip thread puts each DSP picture on L1. Here,
 * every tick (HMI thread):
 *  - first DSP picture (SHOWING): menu alpha 0, the show list {CPL_L1_CID_NONE} (re-asserted every 500 ms by
 *    menu_hold, each followed by cicplay_l1_assert), then cicplay_l1_take: the capture unbound, L1 ours. Until then
 *    nothing of ours is on screen and the capture is bound as always;
 *  - HmiMain shows cid 28 (camera, DVD/TV/AUX video: libcicplay's hook hands back before its list and BLOCKs) or the
 *    video layer 26 counter is on: our list released, the picture back once that is over (l1_lost, rgb_show);
 *  - every way the screen goes back to the HMI (menu_restore, cam_tick, destroy) hands L1 back first;
 *  - not offered, start failed (no L1), FAILED (no DSP picture within 8 s, an L1 error; the capture bound back by
 *    libcicplay), no picture within CPP_RGB_WAIT_MS, show list refused: the display stops with a status text and a
 *    log line. Nothing else is tried; the next start is the user's (Connect);
 *  - display stop: cicplay_rgb_stop() (L1 handed back, enable 0) and the HMI list back at once (rgb_hide), the
 *    surfaces freed later in cicplay_rgb_poll, after cicaalive ended and 0x80 is released, once the DSP is idle (kept
 *    ticking for it). */
#define CPP_RGB_WAIT_MS 20000   /* never shown this long after the start: libcicplay's 8 s do not run while it waits for the DSP of the last display */
static int rgb_lib() { return g_cp_rgb_offered && g_cp_rgb_start && g_cp_rgb_poll && g_cp_rgb_stop && g_cp_l1_state; }
static void rgb_stop_lib(const char* why) {
    clog(why);
    g_cp_rgb_stop();
    g_rgb_active = 0;
    g_rgb_pending = 1; g_rgb_pending_ms = mono_ms();
}
/* Why no display can start now; 0 if it can. */
static const char* rgb_missing() {
    if (!rgb_lib()) return CPL_MSG_PIC_LIB_OLD;
    if (g_cp_rgb_offered()) return 0;
    return CPL_MSG_PIC_NO_ROUTE;
}
static int rgb_show() {
    if (g_cam_b && (g_cam || cam_view() || (g_cam_left && !g_live_user))) return 1;   /* shown later: rgb_tick tries every tick */
    int l1 = g_cp_l1_state();
    /* not while HmiMain shows the camera / video (cid 28) or the video layer 26 is on, nor without a running route:
       later, by rgb_tick */
    if (l1 == CPL_L1ST_OFF || l1 == CPL_L1ST_BLOCKED || *(unsigned long*)iba_a(0x091fda28UL) != 0) return 1;
    if (menu_hide() != 0) return 0;
    g_rgb_shown = 1; g_session_shown = 1;
    /* popups.on: each of HmiMain's lists while the picture is up garbled it for a frame or two; ours stays instead */
    if (g_cp_l1_keep_list) g_cp_l1_keep_list(g_hmi_alpha ? 256 : 0);
    int rc = g_cp_l1_take();
    clog_val("L1: take (0 taken: capture unbound, picture on L1; 1 later by libcicplay; -1 failed -> display stops)", rc);
    return 1;   /* a failed take: libcicplay's route FAILED at its next poll (capture bound), rgb_tick stops the display */
}
/* L1 taken from us by HmiMain (cid 28: camera, video) or the video layer 26 on: our list goes, the menu alpha back,
 * no list of ours (HmiMain's own is on screen); the picture comes back by rgb_show once that is over. */
static void l1_lost(const char* why) {
    l1_release(why);
    g_rgb_shown = 0;
    if (!g_menu_hidden) return;
    g_menu_hidden = 0;
    if (g_cam_b) cam_give_back();
    else if (g_menu_idx >= 0 && g_iba_mgr) {
        unsigned long* vt = *(unsigned long**)g_iba_mgr;
        typedef void (*SetAlpha)(void*, unsigned, unsigned);
        ((SetAlpha)vt[lm_slot(14)])(g_iba_mgr, (unsigned)g_menu_idx, g_menu_saved); g_menu_idx = -1;
    }
    clog_val("L1: our list released, HmiMain's on screen; re-asserts", g_menu_reasserts);
    g_menu_reasserts = 0; g_menu_last = 0;
}
/* HMI list and menu alpha back (the route itself goes on). */
static void rgb_hide() { menu_restore(); g_rgb_shown = 0; }
/* Show step (HMI thread). 0 ok, else why not (status text). */
static const char* rgb_begin() {
    g_rgb_shown = 0; g_rgb_seen = 0; g_rgb_last = -9; g_rgb_begin_ms = mono_ms();
    g_cam_app = -1; g_cam_left = 0;
    const char* why = rgb_missing();
    if (why) return why;
    if (!lmgr_show_fn()) return CPL_MSG_PIC_NO_LAYERMGR;
    int rc = g_cp_rgb_start();
    clog_val("RGB: cicplay_rgb_start rc (0 ok; cicplay.log has the steps)", rc);
    if (rc != 0) return CPL_MSG_PIC_SETUP_FAILED;
    g_rgb_active = 1; g_rgb_pending = 0;   /* shown at the first DSP picture */
    return 0;
}
/* 0, or why the display has to stop (status text). */
static const char* rgb_tick() {
    if (!rgb_lib() || (!g_rgb_active && !g_rgb_pending)) return 0;
    int st = g_cp_rgb_poll();
    if (st != g_rgb_last) { clog_val("RGB: state (-1 failed, 0 idle, 1 wait, 2 showing, 3 stopping)", st); g_rgb_last = st; }
    if (g_rgb_active) {
        if (st == CPL_RGBST_FAILED)
            return g_rgb_seen ? CPL_MSG_PIC_LOST : CPL_MSG_PIC_NONE;
        int l1 = g_cp_l1_state();
        if (l1 != g_l1_last) { clog_val("L1: state (0 off, 1 ready, 2 taken, 3 blocked by cid 28, 4 paused: DSP stall)", l1); g_l1_last = l1; }
        if (g_rgb_shown) {
            if (l1 == CPL_L1ST_BLOCKED) l1_lost("L1: HmiMain shows cid 28 (camera / video) -> capture bound back (libcicplay)");
            else if (*(unsigned long*)iba_a(0x091fda28UL) != 0) l1_lost("L1: video layer 26 on -> capture bound back");
        }
        if (st == CPL_RGBST_SHOWING) {
            g_rgb_seen = 1;
            if (!g_rgb_shown && !g_disp_hidden && g_iba_layer && !rgb_show()) return CPL_MSG_PIC_LAYER_REFUSED;
        } else if (!g_rgb_seen && (unsigned long)(mono_ms() - g_rgb_begin_ms) > (unsigned long)CPP_RGB_WAIT_MS)
            return CPL_MSG_PIC_TIMEOUT;
        return 0;
    }
    if (st == CPL_RGBST_FAILED) { g_cp_rgb_stop(); return 0; }   /* failed after our stop: stop it too */
    if (st == CPL_RGBST_IDLE) { g_rgb_pending = 0; clog("RGB: L1 surfaces freed (DSP idle)"); return 0; }
    if ((unsigned long)(mono_ms() - g_rgb_pending_ms) > 10000UL) {
        g_rgb_pending = 0;
        clog("RGB: DSP still busy 10 s after the stop: L1 surfaces kept (the next start reuses them)");
    }
    return 0;
}
/* Display stop (or the player ended): L1 handed back and enable 0 now, the surfaces freed when the DSP is idle. */
static void rgb_end(const char* why) { if (g_rgb_active) rgb_stop_lib(why); }

/* One step of the native flow (HMI thread only). */
static void iba_do(void* app, int stopping) {
    if (pthread_self() != g_iba_tid) { iba_ui(app, CPL_MSG_ACTION_THREAD); return; }
    if (!g_iba.ready) { if (!stopping) iba_check(app); return; }
    if (g_iba_suspended) { iba_ui(app, CPL_MSG_CALLBACK_THREAD); return; }
    g_iba.expire(mono_ms());
    if (stopping) g_iba.stopping = 1;
    CplOp op = g_iba.next();
    /* Stop order: RGB route stopped and HMI list back (hide step), cicaalive reaped, 0x80
       released; the unregister follows in rgb_tick. */
    if (g_iba.stopping && op != CPL_OP_HIDE && !live_reap()) return;
    if (op >= CPL_OP_WAIT) return;
    if (op == CPL_OP_AUDIO) {
        if (!file_exists(CPL_LIVE)) { clog("install: " CPL_LIVE " missing"); iba_ui(app, CPL_MSG_LIVE_MISSING); return; }
        int other = foreign_live();   /* ours runs already when 0x80 comes after the picture */
        if (other && other != g_dsp_pid) { g_iba.failed = 1; iba_ui(app, CPL_MSG_LIVE_OTHER); return; }
    }
    if (op == CPL_OP_SHOW) {
        /* LayerToolkit's count of clients that have layer 26 (the CIC's video layer) on; we never enable it. */
        if (*(unsigned long*)iba_a(0x091fda28UL) != 0) { g_iba.failed = 1; iba_ui(app, CPL_MSG_LAYER_BUSY); return; }
        if (!live_prepare(app)) return;
        if (!iba_before("show picture")) return;
        typedef void* (*Draw)(); void* draw = ((Draw)iba_a(0x08ae34e4UL))();
        if (!draw) { g_iba.failed = 1; return; }
        unsigned long* vt = *(unsigned long**)draw;
        if (vt[20] != iba_a(kIbaLayerManagerGetter)) { g_iba.failed = 1; return; }
        typedef void* (*Manager)(void*); g_iba_mgr = ((Manager)vt[20])(draw);
        if (!g_iba_mgr) { g_iba.failed = 1; return; }
        vt = *(unsigned long**)g_iba_mgr;
        if (vt[lm_slot(14)] != iba_a(0x08af0210UL) || vt[lm_slot(15)] != iba_a(0x08af0278UL)) { g_iba.failed = 1; return; }
        cam_arm();   /* always returns 1 (degrades with status note if checks fail); a start under a view waits for its end */
        g_iba.issue(op, 0, mono_ms());
        g_iba_layer = 1;
        /* Our L1 surfaces, shown at their first DSP picture; a failure ends the display. */
        const char* why = rgb_begin();
        g_iba.ack(op, 0, why == 0);
        if (why) iba_ui(app, why);
        return;
    }
    if (op == CPL_OP_HIDE) {
        if (!iba_before("hide picture")) return;
        slog_dump("stop");
        rgb_end("RGB: display stop -> enable 0, unregister once the DSP is idle");
        if (!g_disp_hidden) rgb_hide();   /* hidden: disp_hide() already gave the screen back */
        g_iba_layer = 0; g_disp_hidden = 0;
        g_iba.issue(op, 0, mono_ms());
        g_iba.ack(op, 0, 1);
        return;
    }
    if (!iba_before(kIbaNames[op])) return;
    unsigned h = iba_handle();
    if (!g_iba.issue(op, h, mono_ms())) return;
    int rc = 0;
    typedef int (*Connection)(void*, unsigned short, unsigned short);
    if (op == CPL_OP_RELEASE && ent_taken()) {   /* another source has it already: nothing to remove */
        clog("release audio: 0x80 is not in the connection table any more, nothing sent");
        g_iba.ack(op, h, 1); voice_media_released();
        return;
    }
    if (op == CPL_OP_AUDIO) rc = ((Connection)iba_a(0x08b9d308UL))(iba_cm(0x6c8), (unsigned short)h, CONN_ENT);
    else if (op == CPL_OP_RELEASE) rc = ((Connection)iba_a(0x08b9d460UL))(iba_cm(0x760), (unsigned short)h, CONN_ENT);
    clog_media(op == CPL_OP_AUDIO ? "requested, rc" : "release requested, rc", rc);
    clog_val(kIbaNames[op], rc);
    /* A release that was not even sent stays unanswered: media_unanswered sends it again. */
    if (!rc && !(op == CPL_OP_RELEASE && g_iba.stopping)) g_iba.ack(op, h, 0);
}
static void iba_restart() {
    if (g_dsp_pid || g_iba_layer || g_iba_suspended) return;
    if (!g_iba.restart()) return;
    g_dsp_attempted = 0;
    g_iba_msg = "";   /* the last display's reason is not this one's */
}

/* HmiMain services are per thread: every native step is queued to the HMI ProcUnit
 * of the thread that ran plugin create, through the factory executor (as IBA does). */
static void* g_iba_pu = 0;
static int g_iba_marshal_ok = 0;
static volatile int g_iba_pending = 0;
static unsigned long g_iba_queue_mtx[16];
static int g_iba_queue_ready = 0;
static unsigned long g_iba_epoch = 0;
static unsigned long g_iba_run[16];
static void iba_run_noop(void*) {}
static unsigned long g_iba_run_vt[12];
static const unsigned long kExecVptr = 0x0922d2b8UL, kExecLoop = 0x08d5fce4UL;
typedef void* (*IbaCurrentPU)();
/* Where the executor sits in the ProcUnit: try 0x3c8 first, else scan
 * PU_SCAN_FROM..PU_SCAN_TO for the executor vtable with the executor loop in
 * slot 5 (handles builds such as B1009-500-1019C where the offset differs),
 * logging each outcome. */
static unsigned g_iba_pu_exec = 0x3c8;
static const unsigned PU_SCAN_FROM = 0x100, PU_SCAN_TO = 0x800;
static int iba_is_exec(void* pu, unsigned off) {
    unsigned long* ex = *(unsigned long**)iba_off(pu, off);
    return (unsigned long)ex == iba_a(kExecVptr) && ex[5] == iba_a(kExecLoop);
}
/* No profile for this HmiMain build: no display is possible, so Connect is refused with CPL_MSG_UNSUPPORTED_VERSION. */
static int g_iba_no_profile = 0;
static void iba_capture_pu() {
    if (g_iba_marshal_ok) return;
    g_iba_no_profile = !iba_profile_select();
    if (g_iba_no_profile) { clog("IBA: no HmiMain profile matched: display steps off"); return; }
    unsigned long cur_fn = iba_a(0x08d5c528UL);
    void* pu = 0;
    if (g_host.hmi_pu && g_host.hmi_pu_fn == cur_fn) pu = g_host.hmi_pu;
    else if (pthread_self() == g_hmi_tid) pu = ((IbaCurrentPU)cur_fn)();
    if (!pu) { clog("IBA: no HMI ProcUnit on the loading thread: display steps off"); return; }
    unsigned off = 0x3c8;
    if (!iba_is_exec(pu, off)) {
        clog_val("IBA: no executor at ProcUnit+0x3c8, word there", (int)*(unsigned long*)iba_off(pu, 0x3c8));
        for (off = PU_SCAN_FROM; off < PU_SCAN_TO && !iba_is_exec(pu, off); off += 4) {}
        if (off >= PU_SCAN_TO) { clog("IBA: executor vtable not found in the ProcUnit: display steps off"); return; }
    }
    clog_val("IBA: executor at ProcUnit offset", (int)off);
    g_iba_pu_exec = off;
    g_iba_pu = pu; g_iba_marshal_ok = 1;
}
/* How long each of our jobs waited in HmiMain's executor queue (queued -> run) and how long our tick then ran (HMI
 * thread), separating a starved executor from a slow tick. Logs one summary line per minute while jobs run, and
 * immediately on a wait >= 5 s or run >= 1 s. */
static long g_iba_queued_ms = 0;   /* under g_iba_queue_mtx */
static int g_in_auto_tick = 0;     /* HMI thread: auto_tick is running (ptt_hook must not tick inside it) */
static struct { long since; unsigned jobs, over2s; long wait_sum, wait_max, run_max; } g_ex;
static void exec_line(const char* head, long a, const char* mid, long b, const char* tail) {
    if (!g_logs) return;
    char t[160]; unsigned n = put_str(t, 0, head); n = put_int(t, n, (int)a); n = put_str(t, n, mid); n = put_int(t, n, (int)b);
    n = put_str(t, n, tail); t[n] = 0; clog(t);
}
/* a / b without libgcc: a division by a variable is __sdivsi3_i4 / __udivsi3_i4, sfuncs that bind to HmiMain's PLT
 * stub on B1107-501-1121A (r0/r1 clobbered); build.py refuses the import. */
static unsigned long udiv(unsigned long a, unsigned long b) {
    unsigned long q = 0, r = 0;
    if (!b) return 0;
    for (int i = 31; i >= 0; --i) {
        r = (r << 1) | ((a >> i) & 1);
        if (r >= b) { r -= b; q |= 1UL << i; }
    }
    return q;
}
/* Car test 17: CarPlay froze some seconds after the dongle came out (no log line said where). The HMI tick marks each
 * step; a thread of its own (it calls nothing of BMW's or libcicplay's) logs a step that takes over 8 s, again every
 * 30 s, and a session without a tick for over 20 s. */
static const char* volatile g_tw = "none";
static volatile long g_tw_at = 0, g_tw_in = 0, g_tw_end = 0;
#define TW(s) (g_tw = (s), g_tw_at = mono_ms())
static void* tick_watch_thread(void*) {
    long told_in = 0, told_at = 0, told_gap = 0;
    for (;;) {
        struct timespec ts = {2, 0}; nanosleep(&ts, 0);
        long now = mono_ms(), in = g_tw_in, at = g_tw_at;
        if (in && now - at > 8000 && (told_in != in || now - told_at > 30000)) {
            told_in = in; told_at = now;
            char b[120]; unsigned n = put_str(b, 0, "WATCH: the HMI tick is stuck in "); n = put_str(b, n, g_tw);
            n = put_str(b, n, " for "); n = put_int(b, n, (int)(now - at)); n = put_str(b, n, " ms"); b[n] = 0; clog(b);
        }
        long end = g_tw_end;
        if (!in && end && g_cp_polling && now - end > 20000 && end != told_gap) {
            told_gap = end;
            char b[120]; unsigned n = put_str(b, 0, "WATCH: no HMI tick for "); n = put_int(b, n, (int)(now - end));
            n = put_str(b, n, " ms (BMW's HMI thread busy elsewhere), last step "); n = put_str(b, n, g_tw); b[n] = 0; clog(b);
        }
    }
    return 0;
}
static void exec_timing(long queued, long start, long end) {
    long wait = queued && start > queued ? start - queued : 0, run = end - start;
    if (!g_ex.since) g_ex.since = start;
    ++g_ex.jobs; g_ex.wait_sum += wait;
    if (wait > g_ex.wait_max) g_ex.wait_max = wait;
    if (run > g_ex.run_max) g_ex.run_max = run;
    if (wait >= 2000) ++g_ex.over2s;
    if (wait >= 5000 || run >= 1000) exec_line("HMI executor: our job waited ", wait, " ms in the queue, our tick ran ", run, " ms");
    long span = end - g_ex.since;
    if (span < 60000) return;
    if (g_logs) {
        char t[200]; unsigned n = put_str(t, 0, "HMI executor ");
        n = put_int(t, n, (int)(span / 1000)); n = put_str(t, n, " s: "); n = put_int(t, n, (int)g_ex.jobs);
        n = put_str(t, n, " jobs, wait avg "); n = put_int(t, n, (int)udiv((unsigned long)g_ex.wait_sum, g_ex.jobs));
        n = put_str(t, n, " max "); n = put_int(t, n, (int)g_ex.wait_max);
        n = put_str(t, n, " ms, waits of 2 s or more "); n = put_int(t, n, (int)g_ex.over2s);
        n = put_str(t, n, "; our tick max "); n = put_int(t, n, (int)g_ex.run_max); n = put_str(t, n, " ms");
        t[n] = 0; clog(t);
    }
    g_ex.since = end; g_ex.jobs = g_ex.over2s = 0; g_ex.wait_sum = g_ex.wait_max = g_ex.run_max = 0;
}
static void iba_cb(void* epoch, int, void* runnable) {
    long start = mono_ms();
    pthread_mutex_lock(g_iba_queue_mtx);
    long queued = g_iba_queued_ms;
    if ((unsigned long)epoch != g_iba_epoch || auto_is_shutdown()) { g_iba_pending = 0; pthread_mutex_unlock(g_iba_queue_mtx); return; }
    pthread_mutex_unlock(g_iba_queue_mtx);
    int pu_ok = pthread_self() == g_hmi_tid && runnable == (void*)g_iba_run && ((IbaCurrentPU)iba_a(0x08d5c528UL))() == g_iba_pu;
    if (!pu_ok) { g_iba_msg = CPL_MSG_HMI_THREAD; auto_fail_control(CPL_MSG_CIC_THREAD); }
    else { g_iba_tid = pthread_self(); g_in_auto_tick = 1; auto_tick(g_app); g_in_auto_tick = 0; exec_timing(queued, start, mono_ms()); }
    pthread_mutex_lock(g_iba_queue_mtx); g_iba_pending = 0; pthread_mutex_unlock(g_iba_queue_mtx);
}
static int iba_queue() {
    static int told_marshal = 0, told_ready = 0, told_pending = 0;
    if (!g_iba_marshal_ok) { if (!told_marshal++) clog("IBA: queue refused: HMI executor not captured (see IBA: lines at load)"); return 0; }
    if (!g_iba_queue_ready) { if (!told_ready++) clog("IBA: queue refused: queue mutex not ready"); return 0; }
    pthread_mutex_lock(g_iba_queue_mtx);
    if (g_iba_pending) {
        pthread_mutex_unlock(g_iba_queue_mtx);
        if (!told_pending++) clog("IBA: queue refused: the last job has not run on the HMI thread yet");
        return 0;
    }
    for (unsigned i = 0; i < 16; ++i) g_iba_run[i] = 0;
    for (unsigned i = 0; i < 12; ++i) g_iba_run_vt[i] = (unsigned long)&iba_run_noop;
    g_iba_run[0] = (unsigned long)g_iba_run_vt;
    g_iba_pending = 1; g_iba_queued_ms = mono_ms();
    typedef int (*Add)(void*, void*, void*, int, void*);
    int id = ((Add)iba_a(0x08d5f9a4UL))(iba_off(g_iba_pu, g_iba_pu_exec), (void*)g_iba_epoch, (void*)&iba_cb, 0, (void*)g_iba_run);
    if (id == -1) g_iba_pending = 0;
    pthread_mutex_unlock(g_iba_queue_mtx);
    if (id == -1) clog("IBA: the HMI executor refused the job (add returned -1)");
    return id != -1;
}

/* libcicplay writes the ring that cicaalive reads, and decoder 3, only while the route is ours:
 * from the audio 0x80 request (after the busy checks) until the player stops. The
 * lock file says the same to anything else that looks (AAPlugin does not). */
static int g_route_on = 0;
static void route_set(int on) {
    if (on == g_route_on) return;
    g_route_on = on;
    if (on) touch(CPL_ROUTE_LOCK, 0); else unlink(CPL_ROUTE_LOCK);
    if (g_cp_route) g_cp_route(on);
    clog_val("route ours", on);
}

/* ---------------- automatic flow (start -> playing -> stop) ---------------- */
#include "auto_player.h"
static unsigned long g_auto_mtx[16];
static unsigned long g_hold_mtx[16];      /* hud_phone_hold only */
static int g_hold_ready = 0;
static int g_auto_ready = 0, g_auto_shutdown = 1, g_auto_worker = 0, g_auto_joinable = 0, g_auto_tid = 0;
static int g_auto_command = 0, g_auto_need_tick = 0, g_auto_abort = 0;
/* The player's phase as of the last tick (under g_auto_mtx): the worker does not give up while it was playing. */
static int g_auto_phase_seen = 0;
/* Work for the HMI thread besides the player (posted by hmi_post()). */
enum { JOB_CONNECT_AUTO = 1, JOB_VOICE = 2 /* only a tick: voice_tick() runs in every one */,
       JOB_CIC_HOME = 4 /* MFL button mapped to cic_home: switch to CIC Main Menu on HMI thread */,
       JOB_PAIR = 8 /* a Bluetooth pairing code came, or went: the pairing page (pair_job) */ };
static void pair_job(void* app);
static void pair_poll();
static int g_hmi_jobs = 0;
static char g_auto_text[160];
static AutoPlayer g_auto_player;
static int auto_is_shutdown() {
    if (!g_auto_ready) return 1;
    pthread_mutex_lock(g_auto_mtx); int v = g_auto_shutdown; pthread_mutex_unlock(g_auto_mtx); return v;
}
static int auto_busy_control() {
    if (!g_auto_ready) return 0;
    pthread_mutex_lock(g_auto_mtx); int v = g_auto_worker; pthread_mutex_unlock(g_auto_mtx); return v;
}
/* The worker is stopping a display (not only running posted jobs, voice or the cluster arrows' ticks). */
static int auto_stopping() {
    if (!g_auto_ready) return 0;
    pthread_mutex_lock(g_auto_mtx); int v = g_auto_worker && g_auto_command == 4; pthread_mutex_unlock(g_auto_mtx);
    return v || g_auto_player.phase == AUTO_STOPPING;
}
static void auto_publish(const char* s) {
    pthread_mutex_lock(g_auto_mtx);
    int changed = !str_eq(g_auto_text, s);
    copy_str(g_auto_text, s, sizeof g_auto_text);
    pthread_mutex_unlock(g_auto_mtx);
    if (changed) clog(s);
}
static void auto_fail_control(const char* s) {
    pthread_mutex_lock(g_auto_mtx); g_auto_abort = 1; g_auto_need_tick = 0; g_auto_command = 0; g_hmi_jobs = 0; g_auto_phase_seen = AUTO_IDLE; pthread_mutex_unlock(g_auto_mtx);
    auto_publish(s);
}
static int auto_pending() {
    pthread_mutex_lock(g_iba_queue_mtx); int p = g_iba_pending; pthread_mutex_unlock(g_iba_queue_mtx); return p;
}

/* ======================= voice: audio connection 0x31 ======================= */
/* HALLAZGOS.md section 7 (AA contributors, E9x LCI C16A, car-tested with their own
 * module): the call that requests the media connection (0x08b9d308 on cm+0x6c8, release
 * 0x08b9d460 on cm+0x760) with id 0x31 connects the car's microphone to FACBMIC and
 * makes FABSDS audible. It displaces the media (music mutes; with their C4, requested
 * right after it at the picture start it made C4 fail, and C4 did not come back by
 * itself after the release). 0x80 is an entertainment source: it stays listed under
 * 0x31 and comes back by itself (voice_tick asks again only when it is gone). libcicplay does the audio (cicplay_voice_wanted: the phone has the
 * mic open or voice audio is playing; cicplay_voice_connection: 0x31 granted / gone).
 * Here, HMI thread only (auto_tick through the executor):
 *  - 0x31 is requested when libcicplay wants voice, or for CPL_VOICE_PTT_MS from a
 *    voice-key press sent as Siri (before the phone opens the mic), and the player is idle (picture
 *    hidden or never shown: calls and Siri go on in the background) or playing,
 *    never while it is starting or stopping, never while a media request is in
 *    flight; kept CPL_VOICE_HOLD_MS after the last "wanted"; refused -> retried
 *    CPL_VOICE_TRIES times, CPL_VOICE_RETRY_MS apart, per voice episode.
 *  - released when not wanted any more or when the session ended. A display start while
 *    it is held leaves 0x31 intact so active voice audio is not cut off: the picture comes
 *    at once and 0x80 is requested after 0x31 is released (audio_later). Prompts never need
 *    0x31: they play on FABNavi under 0x58 (prompt_tick).
 *  - after the release, if the picture is playing, 0x80 was ours when 0x31 came and
 *    is gone from the connection table with no other source listed, 0x80 is requested
 *    again (CPL_MEDIA_TRIES times).
 *  - the display stopping (MENU, PDC...) during voice keeps 0x31: the stop releases
 *    0x80 as usual, a refusal of that release is taken as released (iba_release_err).
 * An answer by handle that never comes is taken as granted / released after
 * CPL_VOICE_ACK_MS (the call itself returned success). */
enum { V_IDLE = 0, V_REQ, V_ON, V_REL, V_MEDIA };
enum { CONN_VOICE = 0x31 };
static struct {
    int st; unsigned handle; long since;   /* request in flight (V_REQ, V_REL, V_MEDIA) */
    long last_want; int tries; long retry_at;
    int media_displaced, media_tries; long media_retry_at;
    int begin_wait, logged_want;
} g_v;                                     /* .bss: zero = V_IDLE */
static volatile long g_v_ptt_at = 0;       /* mono_ms of the last voice-key press sent as Siri down; 0 none. Written by ptt_hook only */
static const char* volatile g_voice_note = "";
static int voice_lib() { return g_cp_voice_wanted && g_cp_voice_conn; }
static int voice_session() { return g_cp_polling && g_cp_busy && g_cp_busy(); }
static int voice_in_flight() { return g_v.st == V_REQ || g_v.st == V_REL || g_v.st == V_MEDIA; }
/* 0x80 is ours per the player's state (requested, granted, not released). */
static int media_held() { return g_iba.ready && g_iba.result[CPL_OP_AUDIO] == 1 && !g_iba.sent[CPL_OP_RELEASE]; }
static int voice_media_displaced() { return g_v.media_displaced; }
/* The player's own 0x80 release went through: nothing of it is left to bring back. */
static void voice_media_released() { g_v.media_displaced = 0; g_v.media_tries = 0; g_voice_note = ""; }
static void voice_granted() {
    g_v.st = V_ON; g_v.tries = 0; g_v.media_tries = 0; g_v.media_retry_at = 0; g_voice_note = "";
    if (media_held()) g_v.media_displaced = 1;
    g_cp_voice_conn(1);
    clog_val("voice: 0x31 granted, media 0x80 displaced", g_v.media_displaced);
}
static void voice_refused(long now) {
    g_v.st = V_IDLE; ++g_v.tries; g_v.retry_at = now + CPL_VOICE_RETRY_MS;
    clog_val("voice: 0x31 refused, attempt", g_v.tries);
    if (g_v.tries >= CPL_VOICE_TRIES) { g_voice_note = CPL_MSG_NOTE_MIC_REFUSED; clog("voice: 0x31 given up for this voice episode"); }
}
static void voice_media_failed(long now) {
    g_v.st = V_IDLE; ++g_v.media_tries; g_v.media_retry_at = now + CPL_MEDIA_RETRY_MS;
    clog_val("voice: media 0x80 not back, attempt", g_v.media_tries);
    if (g_v.media_tries >= CPL_MEDIA_TRIES) g_voice_note = CPL_MSG_NOTE_SOUND_LOST;
}
/* Sends one request through the audio connection proxy; 1 if the call accepted it. */
static int voice_issue(int st, int conn, long now) {
    const char* tag = st == V_REL ? "release audio 0x31" : conn == CONN_VOICE ? "request audio 0x31" : "request audio 0x80 again";
    if (!iba_before(tag)) return 0;
    unsigned h = iba_handle();
    typedef int (*Connection)(void*, unsigned short, unsigned short);
    int rc = st == V_REL ? ((Connection)iba_a(0x08b9d460UL))(iba_cm(0x760), (unsigned short)h, (unsigned short)conn)
                         : ((Connection)iba_a(0x08b9d308UL))(iba_cm(0x6c8), (unsigned short)h, (unsigned short)conn);
    clog_val(tag, rc);
    if (!rc) return 0;
    g_v.st = st; g_v.handle = h; g_v.since = now;
    return 1;
}
/* From the audio connection listeners (see iba_audio_ack): 1 if the answer was ours. */
static int voice_result(int release, unsigned h, int ok) {
    if (!voice_in_flight() || h != g_v.handle || release != (g_v.st == V_REL)) return 0;
    if (pthread_self() != g_iba_tid) { g_iba_suspended = 1; return 1; }
    long now = mono_ms();
    if (g_v.st == V_REQ) { if (ok) voice_granted(); else voice_refused(now); }
    else if (g_v.st == V_REL) { g_v.st = V_IDLE; clog_val("voice: 0x31 released, ok", ok); }
    else if (ok) {
        g_v.st = V_IDLE; g_v.media_displaced = 0; g_voice_note = ""; clog_media("back after voice", 1);
        g_ent_seen = 0; g_ent_gone_ms = 0; g_ent_other = 0;   /* listed again by the next table update */
    }
    else voice_media_failed(now);
    return 1;
}
static int prompt_in_flight();
/* A display start waits for an answer on its way; 0x31 itself does not hold it (audio_later), nor does 0x58. */
static int voice_blocks_begin() { return voice_in_flight() || prompt_in_flight(); }
/* HMI thread. A voice-key press sent to the phone as Siri: request 0x31 immediately from the press for
 * CPL_VOICE_PTT_MS rather than waiting for the phone to open the mic, overlapping the CIC's 0x31 grant latency with
 * Siri activation so FACBMIC is live before the user speaks. */
static int voice_ptt_wanted(long now) {
    long at = g_v_ptt_at;
    return at && (unsigned long)(now - at) < (unsigned long)CPL_VOICE_PTT_MS;
}
/* The executor worker has to keep ticking for the voice code. */
static int voice_needs_tick() {
    if (!voice_lib()) return 0;
    if (g_v.st != V_IDLE || g_v.begin_wait) return 1;
    if (voice_session() && (g_cp_voice_wanted() || voice_ptt_wanted(mono_ms()))) return 1;
    return g_v.media_displaced && g_auto_player.phase == AUTO_PLAYING && g_v.media_tries < CPL_MEDIA_TRIES;
}
static void voice_tick(void* app, long now) {
    if (!voice_lib()) return;
    int session = voice_session();
    int phone = session && g_cp_voice_wanted();
    int wanted = phone || (session && voice_ptt_wanted(now));
    if (wanted) g_v.last_want = now;
    int say = phone ? 1 : wanted ? 2 : 0;
    if (say != g_v.logged_want) { g_v.logged_want = say; clog_val("voice wanted (1 phone, 2 voice key only)", say); }
    if (voice_in_flight()) {
        if ((unsigned long)(now - g_v.since) <= (unsigned long)CPL_VOICE_ACK_MS) return;
        if (g_v.st == V_REQ) { clog("voice: no answer to 0x31, taken as granted"); voice_granted(); }
        else if (g_v.st == V_REL) { clog("voice: no answer to the 0x31 release, taken as released"); g_v.st = V_IDLE; }
        else { clog("voice: no answer to audio 0x80 again"); voice_media_failed(now); }
        return;
    }
    /* Voice before the picture was ever shown: the check registers the listeners. */
    if (wanted && !g_iba_checked) iba_check(app);
    /* One request at a time through the proxy: the player's, the prompts' (0x58) and ours. */
    if (!g_iba.ready || g_iba_suspended || g_iba.pending() || prompt_in_flight()) return;
    int phase = g_auto_player.phase;
    if (g_v.st == V_ON) {
        int hold = session && (unsigned long)(now - g_v.last_want) < (unsigned long)CPL_VOICE_HOLD_MS;
        if (hold) return;
        clog(!session ? "voice: session ended -> release 0x31" : "voice: done -> release 0x31");
        g_cp_voice_conn(0);
        if (!voice_issue(V_REL, CONN_VOICE, now)) { clog("voice: 0x31 release not sent"); g_v.st = V_IDLE; }
        return;
    }
    if (g_iba.audio_later && session && !wanted && !g_iba.stopping) { g_iba.audio_later = 0; clog("voice: 0x31 is free -> audio 0x80 for the running display"); }
    if (!wanted) { g_v.tries = 0; g_v.retry_at = 0; if (g_v.media_tries < CPL_MEDIA_TRIES) g_voice_note = ""; }
    if (wanted && !g_v.begin_wait && (phase == AUTO_IDLE || phase == AUTO_PLAYING) &&
        g_v.tries < CPL_VOICE_TRIES && (long)(now - g_v.retry_at) >= 0) {
        if (!voice_issue(V_REQ, CONN_VOICE, now)) voice_refused(now);
        return;
    }
    if (!wanted && g_v.media_displaced && phase == AUTO_PLAYING && !g_iba.stopping && media_held() &&
        g_v.media_tries < CPL_MEDIA_TRIES && (long)(now - g_v.media_retry_at) >= 0) {
        /* An entertainment source stays listed under 0x31 (as 0xbe did) and comes back by itself; one that is gone
           while another is listed was replaced by the driver: not taken back (bg_tick ends the display). */
        int in = ent_listed();
        if (in == 1) { g_v.media_displaced = 0; clog("voice: 0x80 still listed after 0x31, not asked for again"); return; }
        if (in < 0) return;   /* not readable now: next tick */
        if (ent_other_listed() == 1) { g_v.media_displaced = 0; clog("voice: another source was picked meanwhile"); return; }
        clog_media("asked for again after voice, attempt", g_v.media_tries + 1);
        if (!voice_issue(V_MEDIA, CONN_ENT, now)) voice_media_failed(now);
    }
}
/* ======================= prompts: audio connection 0x58 ======================= */
/* CarPlay's prompts (stream 101: turn-by-turn, alerts) play on FABNavi, BMW's navigation voice output, under connection
 * 0x58. Second's connection table (0x09884724): 0x58 = eSRC_NAV_AUTO, source 52.00.1, sink 22.01.4, interrupt. Root plays
 * it on DSP sink 4 (NAV1), apart from the music on sink 2 and speech (0x31, SDSO) on sink 5, with the cross action
 * NAVI_AUTO over AUX_IN = 1 (both stay active): the DSP sums them, and calcEntVolume turns the music down to the NAV
 * volume minus its delta while it plays. Second's gate (canConnIDBeBuiltUp) counts a source without a device plugin as
 * ready, as for 0x31. Hardware mixing on FABNavi keeps the music queue in the DSP deep so transient SH4 stalls do not
 * cause audio gaps.
 * HMI thread only (auto_tick), as voice_tick:
 *  - 0x58 is requested while libcicplay has a prompt queued or playing (cicplay_prompt_wanted), in any phase of the
 *    player, never while another request (the player's, 0x31's) is in flight; kept CPL_PROMPT_HOLD_MS after the last
 *    "wanted"; refused -> retried CPL_PROMPT_TRIES times, CPL_PROMPT_RETRY_MS apart, per prompt.
 *  - released when not wanted any more or when the session ended.
 *  - 0x80 stays ours under it (cross action 1, read): nothing is asked for again after it.
 * An answer by handle that never comes is taken as granted / released after CPL_VOICE_ACK_MS. */
enum { P_IDLE = 0, P_REQ, P_ON, P_REL };
enum { CONN_PROMPT = 0x58 };
static struct {
    int st; unsigned handle; long since;   /* request in flight (P_REQ, P_REL) */
    long last_want; int tries; long retry_at; int logged_want;
} g_p;                                     /* .bss: zero = P_IDLE */
static int prompt_lib() { return g_cp_prompt_wanted && g_cp_prompt_conn; }
static int prompt_in_flight() { return g_p.st == P_REQ || g_p.st == P_REL; }
static int prompt_issue(int st, long now) {
    const char* tag = st == P_REL ? "release audio 0x58" : "request audio 0x58";
    if (!iba_before(tag)) return 0;
    unsigned h = iba_handle();
    typedef int (*Connection)(void*, unsigned short, unsigned short);
    int rc = st == P_REL ? ((Connection)iba_a(0x08b9d460UL))(iba_cm(0x760), (unsigned short)h, CONN_PROMPT)
                         : ((Connection)iba_a(0x08b9d308UL))(iba_cm(0x6c8), (unsigned short)h, CONN_PROMPT);
    clog_val(tag, rc);
    if (!rc) return 0;
    g_p.st = st; g_p.handle = h; g_p.since = now;
    return 1;
}
static void prompt_granted() {
    g_p.st = P_ON; g_p.tries = 0;
    g_cp_prompt_conn(1);
    clog("prompts: 0x58 granted (FABNavi, the CIC mixes it over the music)");
}
static void prompt_refused(long now) {
    g_p.st = P_IDLE; ++g_p.tries; g_p.retry_at = now + CPL_PROMPT_RETRY_MS;
    clog_val("prompts: 0x58 refused, attempt", g_p.tries);
    if (g_p.tries >= CPL_PROMPT_TRIES) clog("prompts: 0x58 given up for this prompt (it expires unheard)");
}
/* From the audio connection listeners (see iba_audio_ack): 1 if the answer was ours. */
static int prompt_result(int release, unsigned h, int ok) {
    if (!prompt_in_flight() || h != g_p.handle || release != (g_p.st == P_REL)) return 0;
    if (pthread_self() != g_iba_tid) { g_iba_suspended = 1; return 1; }
    if (g_p.st == P_REQ) { if (ok) prompt_granted(); else prompt_refused(mono_ms()); }
    else { g_p.st = P_IDLE; clog_val("prompts: 0x58 released, ok", ok); }
    return 1;
}
/* The executor worker has to keep ticking for the prompts. */
static int prompt_needs_tick() {
    if (!prompt_lib()) return 0;
    if (g_p.st != P_IDLE) return 1;
    return voice_session() && g_cp_prompt_wanted();
}
static void prompt_tick(void* app, long now) {
    if (!prompt_lib()) return;
    int session = voice_session();
    int wanted = session && g_cp_prompt_wanted();
    if (wanted) g_p.last_want = now;
    if (wanted != g_p.logged_want) { g_p.logged_want = wanted; clog_val("prompt wanted", wanted); }
    if (prompt_in_flight()) {
        if ((unsigned long)(now - g_p.since) <= (unsigned long)CPL_VOICE_ACK_MS) return;
        if (g_p.st == P_REQ) { clog("prompts: no answer to 0x58, taken as granted"); prompt_granted(); }
        else { clog("prompts: no answer to the 0x58 release, taken as released"); g_p.st = P_IDLE; }
        return;
    }
    /* A prompt before the picture was ever shown: the check registers the listeners. */
    if (wanted && !g_iba_checked) iba_check(app);
    if (!g_iba.ready || g_iba_suspended || g_iba.pending() || voice_in_flight()) return;
    if (g_p.st == P_ON) {
        if (session && (unsigned long)(now - g_p.last_want) < (unsigned long)CPL_PROMPT_HOLD_MS) return;
        clog(!session ? "prompts: session ended -> release 0x58" : "prompts: done -> release 0x58");
        g_cp_prompt_conn(0);
        if (!prompt_issue(P_REL, now)) { clog("prompts: 0x58 release not sent"); g_p.st = P_IDLE; }
        return;
    }
    if (!wanted) { g_p.tries = 0; g_p.retry_at = 0; return; }
    if (g_p.tries < CPL_PROMPT_TRIES && (long)(now - g_p.retry_at) >= 0 && !prompt_issue(P_REQ, now)) prompt_refused(now);
}
/* ======================= instrument cluster: log only ======================= */
/* With cluster.on and logs.on: is the cluster's display (MOST block 0x82) on this car's ring, does HmiMain have its
 * object for it, and is that connected? cluster_watch.h only reads; nothing is created, called or sent. HMI thread, from
 * the first CarPlay display on (the connection master is the way in), every 2 s, one log line per change. */
static int g_cw_state = 0;                       /* 0 not looked yet, 1 on, -1 given up until the HMI restarts */
static CwVptrs g_cw_v;
static char g_cw_last[256], g_cw_list[256];
static unsigned cw_put(char* b, unsigned n, const char* what, unsigned v, int digits) {
    static const char hx[] = "0123456789abcdef";
    n = put_str(b, n, what);
    for (int s = 4 * (digits - 1); s >= 0; s -= 4) b[n++] = hx[(v >> s) & 15];
    return n;
}
static unsigned cw_put_object(char* b, unsigned n, const char* name, const CwObject& o) {
    n = put_str(b, n, name);
    if (o.found == CW_OBJ_NONE) return put_str(b, n, " none");
    n = cw_put(b, n, " inst 0x", o.inst, 2);
    if (o.found != CW_OBJ_FOUND) return put_str(b, n, " of another type");
    n = cw_put(b, n, " addr 0x", o.addr, 4);
    n = put_str(b, n, " state "); n = put_int(b, n, o.state);
    return put_str(b, n, o.state == 2 ? " (connected)" : o.state == 1 ? " (waiting)" : o.state == 0 ? " (off)" : " (?)");
}
static void cw_log_list(const CwResult& r) {     /* all blocks as address.block.instance, 12 a line */
    char b[200]; unsigned n = 0;
    for (unsigned i = 0; i < r.reg_n; ++i) {
        const unsigned char* e = r.reg + 4 * i;
        if (!n) n = put_str(b, 0, "CLUSTER ring:");
        n = cw_put(b, n, " ", *(const unsigned short*)e, 4); n = cw_put(b, n, ".", e[2], 2); n = cw_put(b, n, ".", e[3], 2);
        if (i % 12 == 11 || i + 1 == r.reg_n) { b[n] = 0; clog(b); n = 0; }
    }
}
static void cluster_watch(long now) {
    static long last = 0;
    if (g_cw_state < 0 || !g_logs || !g_iba_cm || !g_iba_profile || pthread_self() != g_iba_tid) return;
    if (last && (unsigned long)(now - last) < 2000UL) return;
    last = now ? now : 1;
    if (!file_exists(CPL_CLUSTER_ON) && !file_exists(CPL_CARDATA_ON)) return;
    if (!g_cw_state) {
        /* The offsets are read from this one build. */
        if (!str_eq(g_iba_profile->name, "B1107-501-1123S (F30 Rev 76617)")) {
            clog("CLUSTER: not looked at: the layout is known for B1107-501-1123S only"); g_cw_state = -1; return;
        }
        void* self = dlopen(0, 2);
        if (self) {
            g_cw_v.master = hsct_vptr_from_vtable(dlsym(self, CW_SYM_MASTER));
            g_cw_v.manager = hsct_vptr_from_vtable(dlsym(self, CW_SYM_MANAGER));
            g_cw_v.map = hsct_vptr_from_vtable(dlsym(self, CW_SYM_MAP));
            g_cw_v.hud = hsct_vptr_from_vtable(dlsym(self, CW_SYM_HUD));
            g_cw_v.hudif = hsct_vptr_from_vtable(dlsym(self, CW_SYM_HUDIF));
            g_cw_v.vehicle = hsct_vptr_from_vtable(dlsym(self, CW_SYM_VEHICLE));
            g_cw_v.speed = hsct_vptr_from_vtable(dlsym(self, CW_SYM_SPEED));
            g_cw_v.kombi = hsct_vptr_from_vtable(dlsym(self, CW_SYM_KOMBI));
            g_cw_v.selection = hsct_vptr_from_vtable(dlsym(self, CW_SYM_SELECTION));
        }
        g_cw_state = 1; clog("CLUSTER: watching, read only");
    }
    CwResult r; char b[256]; unsigned n;
    if (cw_read((unsigned long)g_iba_cm, &g_cw_v, &r) != CW_OK) {
        clog_val("CLUSTER: not readable, given up, reason", r.err); g_cw_state = -1; return;
    }
    n = put_str(b, 0, "CLUSTER: display block 0x82 ");
    if (!r.reg_n) n = put_str(b, n, "unknown (no device list)");
    else if (!r.hud_listed) n = put_str(b, n, "NOT on the ring");
    else { n = cw_put(b, n, "on the ring, addr 0x", r.hud_addr, 4); n = cw_put(b, n, " inst 0x", r.hud_inst, 2); }
    if (r.hud_listed > 1) { n = put_str(b, n, " x"); n = put_int(b, n, r.hud_listed); }
    n = cw_put_object(b, n, "; HUD_Terminal", r.hud);
    n = cw_put_object(b, n, "; HUDInterface", r.hudif);
    b[n] = 0;
    if (!str_eq(b, g_cw_last)) { copy_str(g_cw_last, b, sizeof g_cw_last); clog(b); }
    static int s_selection = -2;
    int selection = cw_selection(&g_cw_v, &r);
    if (selection != s_selection) {
        s_selection = selection; n = put_str(b, 0, "CLUSTER: info display selection ");
        if (selection < 0) n = put_str(b, n, "not known");
        else { n = cw_put(b, n, "0x", selection, 4); n = put_str(b, n, selection & 0x400 ? ", Navigation ticked" : ", Navigation NOT ticked"); }
        b[n] = 0; clog(b);
    }
    /* The whole list when its length or a checksum of it changes. */
    unsigned long sum = 0;
    for (unsigned i = 0; i < 4 * r.reg_n; ++i) sum = ((sum << 5) | ((sum >> 27) & 31)) ^ r.reg[i];
    n = put_str(b, 0, "CLUSTER ring: blocks "); n = put_int(b, n, (int)r.reg_n);
    n = put_str(b, n, ", HmiMain objects "); n = put_int(b, n, (int)r.objects);
    n = put_str(b, n, ", list "); n = put_hex(b, n, sum); b[n] = 0;
    if (!str_eq(b, g_cw_list)) { copy_str(g_cw_list, b, sizeof g_cw_list); clog(b); cw_log_list(r); }
}
/* ======================= instrument cluster: one test arrow ======================= */
/* Only with clusterdraw.on, and only once cluster_watch (cluster.on, logs.on) has found the layout to be the known one.
 * Logic: cluster_draw.h. Here: HmiMain's own message code (addresses of B1107-501-1123S, each checked against its first
 * 32 bytes), and receivers of ours in the display object's function map for the answers. All on the HMI thread. */
struct CdCode { unsigned long at; unsigned short sig[16]; };
enum { CDF_CTOR, CDF_DTOR, CDF_WRITE, CDF_HEADER, CDF_SEND, CDF_FIND, CDF_ADD, CDF_REMOVE,
       CDF_OUT, CDF_TELEGRAM, CDF_LISTED, CDF_THREAD, CDF_PROXY, CDF_RESEND, CDF_N };
static const CdCode kCdCode[CDF_N] = {
    {0x08d1fcccUL, {0x2f86,0x2f96,0x2fc6,0x2fe6,0x4f22,0xc708,0xdc07,0x3c0c,0x6ef3,0x6843,0xd106,0x0103,0x6953,0x1899,0x6fe3,0x4f26}},
    {0x0820cc80UL, {0x2fe6,0x4f22,0x6ef3,0xd103,0x410b,0x740c,0x6fe3,0x4f26,0x000b,0x6ef6,0x4910,0x08d6,0x2f86,0x2f96,0x2fa6,0x2fe6}},
    {0x08d64c78UL, {0x2f86,0x2f96,0x2fa6,0x2fb6,0x2fc6,0x2fd6,0x2fe6,0x4f22,0xc722,0xdc22,0x3c0c,0x6ef3,0x6843,0x6d53,0x6963,0x6a73}},
    {0x08d1b770UL, {0x2f86,0x2f96,0x2fa6,0x2fc6,0x2fe6,0x4f22,0xc72e,0xdc2e,0x3c0c,0x6ef3,0x6943,0x6853,0x5145,0x2118,0x8f11,0x6a63}},
    {0x08d1b858UL, {0x2f86,0x2f96,0x2fc6,0x2fe6,0xffcb,0x4f22,0xc726,0xdc26,0x3c0c,0x7ffc,0x6ef3,0x6843,0x6953,0x64e3,0xd023,0xd124}},
    {0x08d16edcUL, {0x2fc6,0x2fe6,0x4f22,0xc70c,0xdc0b,0x3c0c,0x7ff8,0x6ef3,0x2e51,0xe100,0x1e11,0x743c,0x65e3,0x66e3,0xd107,0x0103}},
    {0x08d1707cUL, {0x2f86,0x2f96,0x2fc6,0x2fe6,0x4f22,0xc71c,0xdc1b,0x3c0c,0x7ffc,0x6ef3,0x6843,0x2e51,0xd119,0x0103,0x6963,0x2008}},
    {0x08d1711cUL, {0x2f86,0x2fc6,0x2fe6,0x4f22,0xc714,0xdc14,0x3c0c,0x7ffc,0x6ef3,0x6843,0xd112,0x0103,0x2e51,0x2008,0x8f0b,0x6483}},
    {0x08d094d0UL, {0x2f86,0x2f96,0x2fa6,0x2fb6,0x2fc6,0x2fd6,0x2fe6,0xffcb,0x4f22,0xc771,0xdc70,0x3c0c,0x7fe4,0x6ef3,0x6a43,0x6953}},
    {0x08d08484UL, {0x2f86,0x2f96,0x2fa6,0x2fb6,0x2fc6,0x2fe6,0x4f22,0xc721,0xdc20,0x3c0c,0x6ef3,0x6843,0x6b53,0x6a63,0xd11e,0x0103}},
    {0x082ac334UL, {0x2f86,0x2fc6,0x2fe6,0x4f22,0xc70b,0xdc0b,0x3c0c,0x7ffc,0x6ef3,0x6863,0xd109,0x0103,0x66e3,0x2008,0x8d03,0xe100}},
    {0x08d6dbacUL, {0x2f86,0x2f96,0x2fa6,0x2fc6,0x2fe6,0xffcb,0x4f22,0xc71b,0xdc1a,0x3c0c,0x7ff8,0x6ef3,0x6a43,0x64e3,0xd118,0x65c3}},
    {0x08d22880UL, {0x2f86,0x2f96,0x2fa6,0x2fc6,0x2fe6,0xffcb,0x4f22,0xc738,0xdc37,0x3c0c,0x7ffc,0x6ef3,0x6943,0x455a,0xfc0d,0x6a63}},
    {0x08d0a8bcUL, {0x2f86,0x2f96,0x2fa6,0x2fb6,0x2fc6,0x2fd6,0x2fe6,0xffcb,0x4f22,0xc775,0xdc74,0x3c0c,0x7ff0,0x6ef3,0x6b43,0x6d53}},
};
static CdState g_cd;
static int g_cd_sends = 0;                       /* messages sent */
static int g_cd_on = 0;                          /* 0 not looked yet, 1 on, -1 off until the HMI restarts */
static int g_cd_road = -1;                       /* the car's road speed (cw_road_speed), read with the display object */
static unsigned long g_cd_hud = 0;               /* the display object our receivers are in */
/* A CSvcFunctionBase of ours: +0 vptr, +20 owner, +24 message being handled, +28 u16 function id. Its vtable does nothing
 * except for the message slot (+24), whatever else BMW may call. */
static unsigned long g_cd_vt[34];
static unsigned long g_cd_fn[CD_FUNCTIONS + 1][40];    /* the last one only names the owner and function of what we send */
static void cd_log_bytes(const char* head, unsigned fn, unsigned op, const unsigned char* p, unsigned len) {
    static int lines = 0;
    if (++lines > 120) return;
    char b[200]; unsigned n = cw_put(b, put_str(b, 0, head), " 0x", fn, 3);
    n = cw_put(b, n, " op ", op, 1); n = cw_put(b, n, " len ", len, 2); n = put_str(b, n, ":");
    for (unsigned i = 0; i < len && i < 40; ++i) n = cw_put(b, n, i & 1 ? "" : " ", p[i], 2);
    b[n] = 0; clog(b);
}
/* Listening and sending at the two places where all ring messages pass, for block 0x82 only and only while the test runs:
 *   out  CSvcPlatformHB, virtual function +64 (and +96, BMW's "busy, send again"), on the thread "Platform"
 *   in   CSvcMultiNode, virtual function +16, on the HMI thread: "which object gets the messages of block X"
 * The two objects get a copy of their function table with ours in it, and their own table back at the end. The notes are
 * written by one thread each and read by cd_notes() on the HMI thread. */
enum { CD_PLATFORM_VT = 0x0922a6dc, CD_PLATFORM_VT2 = 0x0922a748, CD_NODE_VT = 0x0922b674 };
enum { CDN_OUT = 0, CDN_PLAIN, CDN_BUSY, CDN_IN, CDN_IN_UNKNOWN };
struct CdNote { unsigned char kind, inst, op, flags, n, data[48]; unsigned short addr, fn; unsigned len; int result; };
struct CdNotes { volatile unsigned put, got; CdNote a[32]; };
static CdNotes g_cd_out, g_cd_in;
static unsigned long g_cd_platform = 0, g_cd_node = 0;
static unsigned long g_cd_platform_vt[27], g_cd_node_vt[20];
static volatile unsigned long g_cd_plain = 0;    /* 1 << 31 | function << 16 | first two bytes: send this one unchanged */
static volatile unsigned g_cd_elsewhere = 0;     /* arrivals on another thread than the HMI's: not touched, only counted */
typedef int (*CdOut)(void*, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, const unsigned char*);
static void cd_note(CdNotes* q, int kind, unsigned addr, unsigned inst, unsigned fn, unsigned op, unsigned flags,
                    const unsigned char* data, unsigned len, int result) {
    if (q->put - q->got >= 32U) return;
    CdNote* c = &q->a[q->put & 31U];
    c->kind = (unsigned char)kind; c->addr = (unsigned short)addr; c->inst = (unsigned char)inst; c->fn = (unsigned short)fn;
    c->op = (unsigned char)op; c->flags = (unsigned char)flags; c->len = len; c->result = result;
    c->n = (unsigned char)(data ? len < sizeof c->data ? len : sizeof c->data : 0);
    for (unsigned i = 0; i < c->n; ++i) c->data[i] = data[i];
    ++q->put;
}
/* As HmiMain's 0x08d094d0 builds it, but with subtype 1 in place of 0: BMW's own mark for "do not touch the payload". */
static int cd_telegram(unsigned long platform, unsigned fb, unsigned inst, unsigned fn, unsigned op, unsigned len,
                       const unsigned char* data, unsigned* flags) {
    static unsigned char t[128];
    unsigned long key = (unsigned long)fb << 16 | ((fn << 4) & 0xffffU) | (op & 15U), found = 0;
    unsigned own = cw_u16(platform + 2288), total = len + 12;
    if (total > sizeof t) return 0;
    *flags = ((int (*)(void*, unsigned long*, unsigned long*))kCdCode[CDF_LISTED].at)((void*)(platform + 2708), &key, &found) == 0;
    t[0] = (unsigned char)(total >> 8); t[1] = (unsigned char)total; t[2] = 2; t[3] = 1;
    t[4] = (unsigned char)(own >> 8); t[5] = (unsigned char)own; t[6] = (unsigned char)fb; t[7] = (unsigned char)inst;
    t[8] = (unsigned char)(fn >> 8); t[9] = (unsigned char)fn; t[10] = (unsigned char)op; t[11] = (unsigned char)*flags;
    for (unsigned i = 0; i < len; ++i) t[12 + i] = data[i];
    return ((int (*)(void*, void*, unsigned))kCdCode[CDF_TELEGRAM].at)((void*)(platform + 2320), t, total);
}
static void dir_tick(long now);                  /* cluster_dirs.h, below the track list */
static volatile int g_cr_on = 0;                 /* the recorder below takes what passes the taps */
static void cr_out(unsigned to, unsigned fb, unsigned inst, unsigned fn, unsigned op, unsigned len, const unsigned char* data);
static void cr_in(unsigned addr, unsigned fb, unsigned inst);
/* What our tap passes messages on to: BMW's own entry, or the cluster arrows' gate (cpl_hud_gate, which then hands all but
 * its drawing commands to BMW's entry), whichever was in the table when the tap went in. */
extern "C" int cpl_hud_gate(void*, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, const unsigned char*);
static unsigned long g_cd_out_next = 0;
static int cd_tap_out(void* self, unsigned from, unsigned to, unsigned fb, unsigned inst, unsigned fn, unsigned op, unsigned len,
                      const unsigned char* data) {
    fb &= 255; inst &= 255; fn &= 0xffff; op &= 255;
    if (g_cr_on) cr_out(to & 0xffff, fb, inst, fn, op, len, data);
    if (fb != 0x82) return ((CdOut)g_cd_out_next)(self, from, to, fb, inst, fn, op, len, data);
    unsigned long want = g_cd_plain; unsigned flags = 0; int r;
    if (want && data && len >= 2 && op == (unsigned)CD_OP && want == (1UL << 31 | (unsigned long)fn << 16 | data[0] << 8 | data[1])) {
        g_cd_plain = 0;
        r = cd_telegram((unsigned long)self, fb, inst, fn, op, len, data, &flags);
        cd_note(&g_cd_out, CDN_PLAIN, to, inst, fn, op, flags, data, len, r);
        return 1;                                 /* 0 would only make BMW log an error */
    }
    r = ((CdOut)g_cd_out_next)(self, from, to, fb, inst, fn, op, len, data);
    cd_note(&g_cd_out, CDN_OUT, to, inst, fn, op, 0, data, len, r);
    return r;
}
static int cd_tap_busy(void* self, unsigned from, unsigned to, unsigned fb, unsigned inst, unsigned fn, unsigned op, unsigned len,
                       const unsigned char* data) {
    if ((fb & 255) == 0x82) cd_note(&g_cd_out, CDN_BUSY, to, inst, fn, op, 0, data, len, 0);
    return ((CdOut)kCdCode[CDF_RESEND].at)(self, from, to, fb, inst, fn, op, len, data);
}
static void* cd_tap_in(void* node, unsigned fb, unsigned inst, unsigned addr) {
    if (g_cr_on) cr_in(addr & 0xffff, fb & 255, inst & 255);
    if ((fb & 255) == 0x82 && pthread_self() != g_iba_tid) ++g_cd_elsewhere;
    else if ((fb & 255) == 0x82) {
        /* The message itself is not handed over; it is a local variable of the caller (0x08d22d0c), so a little further up
         * the stack. Only read: u16 address, +4 block, +5 instance, +6 function, +8 type, +16 data, +24 length. */
        unsigned long at = ((unsigned long)__builtin_frame_address(0) + 3) & ~3UL; unsigned i;
        for (i = 0; i < 64; ++i, at += 4)
            if (cw_u8(at + 4) == 0x82 && cw_u8(at + 5) == (inst & 255) && cw_u16(at) == (addr & 0xffff) &&
                cw_u8(at + 8) >= 9 && cw_u8(at + 8) <= 15 && cw_u32(at + 24) < 4096) break;
        if (i < 64) {
            unsigned long data = cw_u32(at + 16);
            cd_note(&g_cd_in, CDN_IN, addr, inst, cw_u16(at + 6), cw_u8(at + 8), 0,
                    data >= 0x10000UL && data < 0x7c000000UL ? (const unsigned char*)data : 0, (unsigned)cw_u32(at + 24), 0);
        }
        else cd_note(&g_cd_in, CDN_IN_UNKNOWN, addr, inst, 0, 0, 0, 0, 0, 0);
    }
    return ((void* (*)(void*, unsigned, unsigned, unsigned))kCdCode[CDF_PROXY].at)(node, fb, inst, addr);
}
/* Our tables in (1) or BMW's back (0). 0 = something is not as known, nothing was changed. */
static int cd_taps(int on, unsigned long node) {
    unsigned i;
    if (!on) {
        if (g_cd_platform && cw_u32(g_cd_platform) == (unsigned long)(g_cd_platform_vt + 2)) *(volatile unsigned long*)g_cd_platform = CD_PLATFORM_VT;
        if (g_cd_node && cw_u32(g_cd_node) == (unsigned long)(g_cd_node_vt + 2)) *(volatile unsigned long*)g_cd_node = CD_NODE_VT;
        g_cd_platform = g_cd_node = 0; g_cd_plain = 0; return 1;
    }
    unsigned long platform = 0;
    for (int tid = 1; tid <= 255 && !platform; ++tid) {        /* HmiMain's own list: thread number -> its object */
        unsigned long o = (unsigned long)((void* (*)(int))kCdCode[CDF_THREAD].at)(tid);
        if (o && cw_ptr_ok(o) && cw_u32(o) == CD_PLATFORM_VT2) platform = o - 4;
    }
    if (!platform || cw_u32(platform) != CD_PLATFORM_VT || !cw_ptr_ok(node) || cw_u32(node) != CD_NODE_VT ||
        (cw_u32(CD_PLATFORM_VT + 64) != kCdCode[CDF_OUT].at && cw_u32(CD_PLATFORM_VT + 64) != (unsigned long)&cpl_hud_gate) ||
        cw_u32(CD_PLATFORM_VT + 96) != kCdCode[CDF_RESEND].at ||
        cw_u32(CD_NODE_VT + 16) != kCdCode[CDF_PROXY].at) { clog("CLUSTER draw: the message objects are not as known"); return 0; }
    g_cd_out_next = cw_u32(CD_PLATFORM_VT + 64);
    if (g_cd_out_next != kCdCode[CDF_OUT].at) clog("CLUSTER rec: the cluster arrows' gate is in: passed on through it");
    for (i = 0; i < 27; ++i) g_cd_platform_vt[i] = cw_u32(CD_PLATFORM_VT - 8 + 4 * i);
    for (i = 0; i < 20; ++i) g_cd_node_vt[i] = cw_u32(CD_NODE_VT - 8 + 4 * i);
    g_cd_platform_vt[2 + 16] = (unsigned long)cd_tap_out; g_cd_platform_vt[2 + 24] = (unsigned long)cd_tap_busy;
    g_cd_node_vt[2 + 4] = (unsigned long)cd_tap_in;
    g_cd_out.got = g_cd_out.put; g_cd_in.got = g_cd_in.put; g_cd_plain = 0;
    g_cd_platform = platform; g_cd_node = node;
    *(volatile unsigned long*)platform = (unsigned long)(g_cd_platform_vt + 2);
    *(volatile unsigned long*)node = (unsigned long)(g_cd_node_vt + 2);
    return 1;
}
static int cd_nothing(void*) { return 0; }
static int cd_receive(void*, void* msg) {        /* 1 = handled */
    unsigned long m = (unsigned long)msg;
    if (pthread_self() != g_iba_tid) { ++g_cd_elsewhere; return 1; }
    unsigned fn = cw_u16(m + 6), op = cw_u8(m + 8); unsigned long data = cw_u32(m + 16), len = cw_u32(m + 24);
    if (!data || len > 4096) len = 0;
    cd_log_bytes("CLUSTER draw: got ", fn, op, (const unsigned char*)data, (unsigned)len);
    cd_answer(&g_cd, fn, op, (const unsigned char*)data, (unsigned)len);
    return 1;
}
static void cd_notes(CdNotes* q) {
    static const char* const what[] = {"ring out, normal   ", "ring out, unchanged", "ring says busy     ", "ring in            ", "ring in, unreadable"};
    static int lines = 0;
    while (q->got != q->put) {
        CdNote c = q->a[q->got & 31U]; ++q->got;
        if (c.kind == CDN_IN && (c.fn == CD_FN_SET || c.fn == CD_FN_LIST)) cd_answer(&g_cd, c.fn, c.op, 0, 0);    /* these go to receivers of BMW */
        if (++lines > 150) continue;
        char b[320]; unsigned n = cw_put(b, put_str(b, put_str(b, 0, "CLUSTER draw: "), what[c.kind]), " 0x", c.fn, 3);
        n = cw_put(b, n, " op ", c.op, 1); n = cw_put(b, n, " addr 0x", c.addr, 4); n = cw_put(b, n, " inst ", c.inst, 2);
        n = cw_put(b, n, " len ", c.len, 2);
        if (c.kind <= CDN_PLAIN) { n = cw_put(b, n, " flags ", c.flags, 1); n = put_str(b, n, " result "); n = put_int(b, n, c.result); }
        if (c.n) n = put_str(b, n, ":");
        for (unsigned i = 0; i < c.n; ++i) n = cw_put(b, n, i & 1 ? "" : " ", c.data[i], 2);
        b[n] = 0; clog(b);
    }
}
/* The display object now; *linked = connected. 0 = none. Read afresh every time, nothing is kept. */
static unsigned long cd_object(int* linked) {
    CwResult r; *linked = 0; g_cd_road = -1;
    if (g_cw_state != 1 || cw_read((unsigned long)g_iba_cm, &g_cw_v, &r) != CW_OK) return 0;
    g_cd_road = cw_road_speed(&g_cw_v, &r);
    if (r.hud.found != CW_OBJ_FOUND) return 0;
    *linked = r.hud.state == 2 && cw_u32(r.hud.ptr + 52) == cw_u32((unsigned long)g_iba_cm + 52);
    return r.hud.ptr;
}
static int cd_hook(int on) {
    typedef void* (*Find)(void*, unsigned); typedef void (*Add)(void*, unsigned, void*); typedef void (*Remove)(void*, unsigned);
    Find find = (Find)kCdCode[CDF_FIND].at; int linked; unsigned long hud = cd_object(&linked); unsigned i;
    if (!on) {
        if (hud && hud == g_cd_hud)
            for (i = 0; i < CD_FUNCTIONS; ++i)
                if (find((void*)hud, cd_functions[i]) == (void*)g_cd_fn[i]) ((Remove)kCdCode[CDF_REMOVE].at)((void*)hud, cd_functions[i]);
        g_cd_hud = 0; cd_taps(0, 0); return 1;
    }
    if (!linked) return 0;
    /* One arrow per stick: the switch goes first, so that a crash cannot repeat at every start. */
    if (unlink(CPL_CLUSTER_DRAW) != 0) { clog("CLUSTER draw: the switch file cannot be removed"); return 0; }
    for (i = 0; i < CD_FUNCTIONS; ++i) if (find((void*)hud, cd_functions[i])) return 0;      /* somebody has one already */
    if (!cd_taps(1, cw_u32(hud + 52))) return 0;
    g_cd_vt[1] = cw_u32(g_cw_v.hud - 4);         /* a valid type info, should BMW ask for it */
    for (i = 2; i < 34; ++i) g_cd_vt[i] = (unsigned long)cd_nothing;
    g_cd_vt[2 + 6] = (unsigned long)cd_receive;
    for (i = 0; i <= CD_FUNCTIONS; ++i) {
        unsigned long* f = g_cd_fn[i];
        f[0] = (unsigned long)(g_cd_vt + 2); f[5] = hud;
        if (i < CD_FUNCTIONS) { *(unsigned short*)(f + 7) = cd_functions[i]; ((Add)kCdCode[CDF_ADD].at)((void*)hud, cd_functions[i], f); }
    }
    g_cd_hud = hud; return 1;
}
static void cd_say(const char* what, int value);
static int cd_send(unsigned fn, unsigned op, int unchanged, const unsigned char* data, unsigned len) {
    typedef void (*Ctor)(void*, int); typedef void (*Dtor)(void*); typedef int (*Write)(void*, const void*, unsigned, unsigned*);
    typedef int (*Header)(void*, void*, unsigned); typedef int (*Send)(void*, void*);
    unsigned long msg[32]; unsigned long* prop = g_cd_fn[CD_FUNCTIONS]; int linked, ok;
    unsigned long hud = cd_object(&linked);
    if (!linked || hud != g_cd_hud || cw_u32(hud + 88) != 2) return 0;
    *(unsigned short*)(prop + 7) = (unsigned short)fn;
    ((Ctor)kCdCode[CDF_CTOR].at)(msg, -1);
    ok = ((Header)kCdCode[CDF_HEADER].at)(prop, msg, op) && (!len || ((Write)kCdCode[CDF_WRITE].at)(msg + 3, data, len, 0));
    if (ok && g_cd_plain) { cd_say("the unchanged message before was never sent", -1); ok = 0; }
    if (ok) {
        ++g_cd_sends; cd_log_bytes(unchanged ? "CLUSTER draw: send unchanged" : "CLUSTER draw: send normal   ", fn, op, data, len);
        g_cd_plain = unchanged ? 1UL << 31 | (unsigned long)fn << 16 | data[0] << 8 | data[1] : 0;
        ((Send)kCdCode[CDF_SEND].at)(prop, msg);
    }
    ((Dtor)kCdCode[CDF_DTOR].at)(msg);
    return ok;
}
static void cd_say(const char* what, int value) {
    char b[160]; unsigned n = put_str(b, put_str(b, 0, "CLUSTER draw: "), what);
    if (value >= 0) { n = put_str(b, n, " "); n = put_int(b, n, value); }
    b[n] = 0; clog(b);
}
static int cd_standing();                        /* below, with the position data */
static int cluster_draw_busy() { return g_cd_on == 1 && g_cd.st != CD_WAIT && g_cd.st != CD_DONE; }
static void cluster_draw(long now) {
    static const CdEnv env = {cd_hook, cd_send, cd_say};
    static long last = 0;
    if (g_cd_on < 0 || g_cw_state != 1 || pthread_self() != g_iba_tid) return;
    if (last && (unsigned long)(now - last) < 200UL) return;
    last = now ? now : 1;
    if (!g_cd_on) {
        if (!file_exists(CPL_CLUSTER_DRAW)) { g_cd_on = -1; return; }
        for (unsigned f = 0; f < CDF_N; ++f) for (unsigned i = 0; i < 16; ++i)
            if (((const unsigned short*)kCdCode[f].at)[i] != kCdCode[f].sig[i]) { cd_say("off: HmiMain is not the known one", (int)f); g_cd_on = -1; return; }
        g_cd_on = 1; cd_say("one test arrow is asked for", -1);
    }
    int linked; unsigned long hud = cd_object(&linked);
    if (g_cd_hud && hud != g_cd_hud) linked = 0;
    cd_notes(&g_cd_out); cd_notes(&g_cd_in);
    cd_tick(&g_cd, &env, now, linked, cd_standing());
    if (g_cd.st != CD_DONE) return;
    cd_notes(&g_cd_out); cd_notes(&g_cd_in); g_cd_on = -1;
    if (g_cd_elsewhere) cd_say("messages that came in on another thread:", (int)g_cd_elsewhere);
    if (!g_cd_sends && touch(CPL_CLUSTER_DRAW, 1)) cd_say("nothing was sent: it is tried again after the next start", -1);
}
/* The plugin goes away: our receivers must not stay behind. Nothing is sent. */
static void cluster_draw_leave() {
    if (g_cd_hud && pthread_self() == g_iba_tid) cd_hook(0);
    if (g_cd_on == 1) g_cd_on = -1;
}
/* ======================= instrument cluster: recorder (listens only) ======================= */
/* With clusterrec.on: the same two taps as the test arrow, but nothing is sent, nothing is changed in what passes, and no
 * receiver is added. Written down: every message to or from the ring addresses of the cluster and the head-up display, in
 * full (up to 48 bytes); everything else HmiMain sends, as counts per address, block, function and type, once a minute.
 * Ends after CR_LINES lines or CR_MS, and when the plugin goes; then BMW's tables are put back. */
enum { CR_ADDR_A = 0x0102, CR_ADDR_B = 0x0103, CR_Q = 256, CR_COUNTS = 128, CR_LINES = 3000, CR_MS = 45 * 60 * 1000 };
struct CrNote { unsigned short addr, fn; unsigned char fb, inst, op, n; unsigned len; unsigned char data[48]; };
struct CrQueue { volatile unsigned put, got, lost; CrNote a[CR_Q]; };
struct CrCount { unsigned long key; volatile unsigned n, told; };   /* key: address << 32 would not fit: addr<<16|fb<<8|op, fn apart */
static CrQueue g_cr_outq, g_cr_inq;
static CrCount g_cr_count[CR_COUNTS]; static unsigned short g_cr_count_fn[CR_COUNTS];
static volatile unsigned g_cr_count_n = 0, g_cr_count_full = 0;
static int g_cr_state = 0;                       /* 0 not looked yet, 1 recording, -1 off until the HMI restarts */
static int g_cr_live = 0;                        /* livedata.on: only block 0x05, summed (live_data.h) */
static int g_cr_quiet = 0;                       /* cardata.on without livedata.on: no LIVE lines, no time limit, for the status page */
static void live_in(const CrNote* c);             /* below, after dark mode */
static void live_summary();
static long g_cr_since = 0, g_cr_summary = 0; static int g_cr_lines = 0;
static int cr_ours(unsigned a) { return a == CR_ADDR_A || a == CR_ADDR_B; }
static void cr_put(CrQueue* q, unsigned addr, unsigned fb, unsigned inst, unsigned fn, unsigned op, unsigned len,
                   const unsigned char* data) {
    if (q->put - q->got >= (unsigned)CR_Q) { ++q->lost; return; }
    CrNote* c = &q->a[q->put % CR_Q];
    c->addr = (unsigned short)addr; c->fb = (unsigned char)fb; c->inst = (unsigned char)inst; c->fn = (unsigned short)fn;
    c->op = (unsigned char)op; c->len = len; c->n = (unsigned char)(data ? len < sizeof c->data ? len : sizeof c->data : 0);
    for (unsigned i = 0; i < c->n; ++i) c->data[i] = data[i];
    ++q->put;
}
/* Platform thread: one writer for the out queue and the counts. */
static void cr_out(unsigned to, unsigned fb, unsigned inst, unsigned fn, unsigned op, unsigned len, const unsigned char* data) {
    if (g_cr_live) return;                         /* live data: what comes in only */
    if (cr_ours(to)) { cr_put(&g_cr_outq, to, fb, inst, fn, op, len, data && cw_ptr_ok((unsigned long)data & ~3UL) ? data : 0); return; }
    unsigned long key = (unsigned long)to << 16 | fb << 8 | (op & 255); unsigned i, n = g_cr_count_n;
    for (i = 0; i < n; ++i) if (g_cr_count[i].key == key && g_cr_count_fn[i] == fn) { ++g_cr_count[i].n; return; }
    if (n >= (unsigned)CR_COUNTS) { ++g_cr_count_full; return; }
    g_cr_count[n].key = key; g_cr_count_fn[n] = (unsigned short)fn; g_cr_count[n].told = 0; g_cr_count[n].n = 1;
    g_cr_count_n = n + 1;
}
/* HMI thread: one writer for the in queue. Same reading of the caller's message as cd_tap_in, for any block. */
static void cr_in(unsigned addr, unsigned fb, unsigned inst) {
    if ((g_cr_live ? fb != 0x05 : !cr_ours(addr)) || pthread_self() != g_iba_tid) return;
    unsigned long at = ((unsigned long)__builtin_frame_address(0) + 3) & ~3UL; unsigned i;
    for (i = 0; i < 96; ++i, at += 4)
        if (cw_u8(at + 4) == fb && cw_u8(at + 5) == inst && cw_u16(at) == addr && cw_u8(at + 8) <= 15 && cw_u32(at + 24) < 4096) break;
    if (i == 96) { cr_put(&g_cr_inq, addr, fb, inst, 0xffff, 0, 0, 0); return; }
    unsigned long data = cw_u32(at + 16);
    cr_put(&g_cr_inq, addr, fb, inst, cw_u16(at + 6), cw_u8(at + 8), (unsigned)cw_u32(at + 24),
           data >= 0x10000UL && data < 0x7c000000UL ? (const unsigned char*)data : 0);
}
static void cr_line(const char* b) { if (g_cr_lines < CR_LINES) { ++g_cr_lines; clog(b); } }
/* The same message again and again is written once; how often it came follows when another one comes, and at least once a
 * minute (flush). */
static void cr_drain(CrQueue* q, const char* what, int flush) {
    static CrNote last[2]; static unsigned again[2]; static int have[2];
    int k = q == &g_cr_inq;
    for (;;) {
        int end = q->got == q->put; CrNote c;
        if (!end) { c = q->a[q->got % CR_Q]; ++q->got; }
        if (!end && g_cr_live) { live_in(&c); continue; }
        int same = !end && have[k] && c.addr == last[k].addr && c.fb == last[k].fb && c.inst == last[k].inst && c.fn == last[k].fn &&
                   c.op == last[k].op && c.len == last[k].len && c.n == last[k].n;
        for (unsigned i = 0; same && i < c.n; ++i) same = c.data[i] == last[k].data[i];
        if (same) { ++again[k]; continue; }
        char b[300]; unsigned n;
        if (again[k] && (!end || flush)) { n = put_str(b, 0, "CLUSTER rec:   the same "); n = put_int(b, n, (int)again[k]); n = put_str(b, n, " times more"); b[n] = 0; cr_line(b); again[k] = 0; }
        if (end) return;
        last[k] = c; have[k] = 1;
        n = put_str(b, put_str(b, 0, "CLUSTER rec: "), what);
        n = cw_put(b, n, " 0x", c.addr, 4); n = cw_put(b, n, " block 0x", c.fb, 2); n = cw_put(b, n, " inst ", c.inst, 2);
        if (c.fn == 0xffff) n = put_str(b, n, " (message not readable)");
        else { n = cw_put(b, n, " fn 0x", c.fn, 3); n = cw_put(b, n, " op ", c.op, 1); n = cw_put(b, n, " len ", c.len, 2); }
        if (c.n) n = put_str(b, n, ":");
        for (unsigned i = 0; i < c.n; ++i) n = cw_put(b, n, i & 1 ? "" : " ", c.data[i], 2);
        if (c.len > c.n) n = put_str(b, n, " ...");
        b[n] = 0; cr_line(b);
    }
}
static void cr_counts() {
    unsigned n = g_cr_count_n; char b[160]; unsigned k;
    for (unsigned i = 0; i < n; ++i) {
        unsigned c = g_cr_count[i].n; if (c == g_cr_count[i].told) continue;
        g_cr_count[i].told = c; unsigned long key = g_cr_count[i].key;
        k = cw_put(b, put_str(b, 0, "CLUSTER rec: count, to 0x"), "", (unsigned)(key >> 16) & 0xffff, 4);
        k = cw_put(b, k, " block 0x", (unsigned)(key >> 8) & 255, 2); k = cw_put(b, k, " fn 0x", g_cr_count_fn[i], 3);
        k = cw_put(b, k, " op ", (unsigned)key & 255, 1); k = put_str(b, k, ": "); k = put_int(b, k, (int)c); b[k] = 0; cr_line(b);
    }
    if (g_cr_count_full) { clog_val("CLUSTER rec: messages not counted (table full)", (int)g_cr_count_full); g_cr_count_full = 0; }
    unsigned lost = g_cr_outq.lost + g_cr_inq.lost;
    if (lost) { clog_val("CLUSTER rec: messages lost (queue full)", (int)lost); g_cr_outq.lost = g_cr_inq.lost = 0; }
}
static void cluster_rec_stop(const char* why) {
    if (g_cr_state != 1) return;
    g_cr_on = 0;
    if (!g_cd_hud) cd_taps(0, 0);
    cr_drain(&g_cr_outq, "out to", 1); cr_drain(&g_cr_inq, "in from", 1);
    if (g_cr_live) live_summary(); else cr_counts();
    g_cr_state = -1; clog("CLUSTER rec: ended"); clog(why);
}
/* HMI thread, every tick. Starts once cluster_watch is on and the test arrow (if any) is over. */
static void cluster_rec(long now) {
    if (g_cr_state < 0 || g_cw_state != 1 || pthread_self() != g_iba_tid) return;
    if (!g_cr_state) {
        if (g_cd_on == 1 || g_cd_on == 0) return;   /* the test arrow first: it puts the taps back when it ends */
        g_cr_live = !file_exists(CPL_CLUSTER_REC) && (file_exists(CPL_LIVE_DATA) || file_exists(CPL_CARDATA_ON));
        g_cr_quiet = g_cr_live && !file_exists(CPL_LIVE_DATA);
        if (!file_exists(CPL_CLUSTER_REC) && !g_cr_live) { g_cr_state = -1; return; }
        static const unsigned need[] = {CDF_OUT, CDF_RESEND, CDF_PROXY, CDF_THREAD};
        for (unsigned f = 0; f < sizeof need / sizeof need[0]; ++f) for (unsigned i = 0; i < 16; ++i)
            if (((const unsigned short*)kCdCode[need[f]].at)[i] != kCdCode[need[f]].sig[i]) { clog_val("CLUSTER rec: off, HmiMain is not the known one", (int)need[f]); g_cr_state = -1; return; }
        int linked; unsigned long hud = cd_object(&linked);
        if (!hud || !linked) return;                 /* again at the next tick */
        g_cr_outq.got = g_cr_outq.put; g_cr_inq.got = g_cr_inq.put; g_cr_outq.lost = g_cr_inq.lost = 0;
        if (!cd_taps(1, cw_u32(hud + 52))) { g_cr_state = -1; return; }
        g_cr_on = 1; g_cr_state = 1; g_cr_since = g_cr_summary = now;
        clog(g_cr_quiet ? "LIVE: quietly, for the status page (cardata.on): speed and g-forces" : g_cr_live ? "LIVE: listening to what the car's vehicle block (0x05) sends" : "CLUSTER rec: listening to what goes to and comes from 0x0102 and 0x0103 (nothing is sent)");
        return;
    }
    int minute = (unsigned long)(now - g_cr_summary) >= 60000UL;
    cr_drain(&g_cr_outq, "out to", minute); cr_drain(&g_cr_inq, "in from", minute);
    if (minute) { g_cr_summary = now; if (g_cr_live) { if (!g_cr_quiet) live_summary(); } else cr_counts(); }
    if (g_cr_quiet) return;                        /* the status page: for the whole drive */
    if (g_cr_lines >= CR_LINES) cluster_rec_stop("CLUSTER rec: the log has enough");
    else if ((unsigned long)(now - g_cr_since) >= (unsigned long)CR_MS) cluster_rec_stop("CLUSTER rec: 45 minutes are up");
}
/* ======================= background audio ======================= */
/* MENU (any focus loss) hides only the picture (HMI list and menu layer back) while 0x80 is ours and listed: the RGB
 * route, 0x80 and cicaalive stay, and the sound goes on, until another audio source is picked (0x80 gone from the
 * connection table: bg_tick ends the display) or the session ends. Without that (0x80 not listed yet or gone) MENU stops
 * the display. */
static int bg_audio_ok() { return media_held() && g_ent_seen && !ent_taken(); }
/* keeppic.on (test switch, CPL_KEEPPIC_ON): another source picked while playing keeps the player (bg_tick), its picture
 * hidden and shown as for background audio, with no 0x80 of our own: g_foreign. MEDIA on the CarPlay page sets
 * g_foreign_back; foreign_tick then asks for 0x80 again (as after voice) and resumes the media paused at the switch. */
static int g_keeppic = 0, g_foreign = 0, g_foreign_back = 0, g_foreign_paused = 0;
static void foreign_reset() { g_foreign = 0; g_foreign_back = 0; g_foreign_paused = 0; }
/* HMI thread: a press and release of a media key, to the phone. */
static int foreign_media_key(int button, const char* what) {
    int rc = g_cp_input ? g_cp_input(CICPLAY_IN_BUTTON, button, 1) : -1;
    if (rc == 0) g_cp_input(CICPLAY_IN_BUTTON, button, 0);
    clog_val(what, rc);
    return rc;
}
/* Leaving the page hides the picture (the player goes on) instead of stopping: 0x80 ours and listed, or, with
 * keeppic.on, granted to us even though another source has taken its place. */
static int bg_keep_ok() { return bg_audio_ok() || (g_keeppic && media_held()); }
/* HMI thread, player playing: picture off, everything else kept. */
static int disp_hide() {
    if (!g_iba_layer || !g_iba_mgr || g_disp_hidden) return 0;
    if (!iba_before("hide picture, audio kept")) return 0;
    rgb_hide();
    g_disp_hidden = 1; g_cam_left = 0;
    g_live_disp = 0;
    tilt_release("picture hidden");
    tui_keys_release("picture hidden");
    clog("display hidden: route, 0x80 and cicaalive kept (background audio)");
    return 1;
}
/* HMI thread: picture back (as the show step, without asking for anything new). */
static int disp_show(void* app, long now) {
    if (!g_disp_hidden) return 1;
    if (!iba_before("show picture again")) return 0;
    /* The RGB route went on (the flip thread kept flipping while hidden): its list again at
       once, or at its first picture (rgb_tick, which also ends the display if it fails). */
    if (g_rgb_active && g_rgb_last == CPL_RGBST_SHOWING) rgb_show();
    g_disp_hidden = 0;
    g_live_disp = 1; g_live_disp_ms = now;
    clog("display ON again (from background audio)");
    cam_event(app, EVENT_OPEN_CP);
    return 1;
}
struct NativeBackend {
    void* app;
    explicit NativeBackend(void* a) : app(a) {}
    CplState& state() { return g_iba; }
    bool held() { return g_dsp_pid || g_iba_layer || g_iba.owns_resources() || g_iba.pending(); }
    bool busy() { return held() || g_iba_suspended; }
    bool unlimited() { return true; }
    bool preflight(int) {
        if (!file_exists(CPL_LIVE)) { clog("install: " CPL_LIVE " missing"); message(CPL_MSG_LIVE_MISSING); return false; }
        if (foreign_live()) { message(CPL_MSG_LIVE_OTHER); return false; }
        const char* why = rgb_missing();
        if (why) { message(why); return false; }
        if (g_ent_stray && ent_listed() == 1) {   /* connected after all: a Build would change nothing, its input would stay */
            typedef int (*Connection)(void*, unsigned short, unsigned short);
            unsigned h = iba_handle();
            if (iba_before("release a late 0x80")) clog_val("late 0x80 released, rc", ((Connection)iba_a(0x08b9d460UL))(iba_cm(0x760), (unsigned short)h, CONN_ENT));
            message(CPL_MSG_SOURCE_LATE); return false;
        }
        g_ent_stray = 0;
        g_ent_seen = 0; g_ent_gone_ms = 0; g_ent_other = 0;
        /* CarPlay's sound is 0x80 on the DRA300's decoder 3, the only path. A failed decoder 3 does not stop the start
           (the page says so, the picture goes on: aux_ensure); a failed auxsrc does (AuxIn would play the analog socket). */
        if (!iba_check(app)) { message(last_message()); return false; }
        hsct_subscribe(1);
        int disc = g_ent_conns_n ? hsct_has(kDiscConns, sizeof kDiscConns / sizeof kDiscConns[0], 0) : -1;
        if (disc < 0) { message(CPL_MSG_SOURCE_NOT_POSSIBLE); return false; }
        if (disc) { message(CPL_MSG_DISC_PLAYING); return false; }
        /* Listed although ent_clear() released it: a Build would change nothing (already in the table), its input would stay. */
        if (ent_listed() == 1) { message(CPL_MSG_SOURCE_IN_USE); return false; }
        if (g_aux <= 0) {
            message(g_aux ? CPL_MSG_INPUT_FAILED : CPL_MSG_INPUT_NOT_READY);
            return false;
        }
        hsct_log("display start, entertainment source");
        clog("audio: DRA300 decoder 3 over 0x80 (AuxIn DEC2), prompts on FABNavi under 0x58");
        return true;
    }
    void select(int) {}
    void prepare() { iba_check(app); }
    bool restart() { iba_restart(); return g_iba.untouched() != 0; }
    /* One audio connection request at a time: a voice request in flight holds the player's next step. */
    void step(int stopping, long) { if (!voice_in_flight() && !prompt_in_flight()) iba_do(app, stopping); }
    const char* last_message() { return g_iba_msg[0] ? g_iba_msg : CPL_MSG_OPERATION_FAILED; }
    void message(const char* s) {
        /* CarPlay video on screen -> open our TerminalUI page (iDrive keys come to us).
           HMI thread: message() is only called from auto_tick(). */
        if (str_eq(s, CPL_MSG_PLAYER_STARTED)) {
            g_live_disp = 1; g_live_disp_ms = mono_ms();
            clog("display ON"); cam_event(app, EVENT_OPEN_CP);
        } else if (g_live_disp && (str_eq(s, CPL_MSG_PLAYER_STOPPED) || str_eq(s, CPL_MSG_PLAYER_ERROR) || str_eq(s, CPL_MSG_PLAYER_STOPPING))) {
            g_live_disp = 0; clog("display OFF");
            fs_off();
            tilt_release("display off");
            tui_keys_release("display off");
            if (g_live_user) cam_event(app, EVENT_MAIN);
        }
        auto_publish(s);
    }
    int helper_status() {
        if (!g_dsp_pid) return 2;
        int st = 0; int r = waitpid(g_dsp_pid, &st, WNOHANG); int error = r < 0 ? errno : 0;
        if (r == 0) return 0;
        if (r < 0 && error != ECHILD) return 0;
        g_dsp_pid = 0; clog_val("cicaalive exit", st);
        if (r > 0) live_exit_seen(st);
        return r < 0 || st != 0 ? 2 : 1;
    }
};
/* HMI thread, every executor tick while the player runs (background audio). */
static int g_show_pending = 0;   /* show asked (command 1 / 6) */
/* The state machine keeps an unanswered or refused request indefinitely, and while it holds audio Connect is refused.
 * Every wait is bounded and resolved here on the HMI thread,
 * before the player's tick, so before its 10 s expiry and before it sees a refused release as the end of the close.
 *  - request, 8 s: listed -> taken as granted; else taken back (Remove, its answer is nobody's) and counted as refused;
 *  - release, refused or 5 s without an answer: not listed any more -> released; else sent again, REL_TRIES times;
 *    then dropped. A connection that is still up after that does no harm to the next start: 0x80 is released first or
 *    the start is refused with a text (ent_clear, preflight). */
enum { REL_TRIES = 2, REL_WAIT_MS = 5000 };
static int g_rel_tries = 0;
static int media_listed() { return ent_listed(); }
static void media_unanswered(long now) {
    if (!g_iba.ready || pthread_self() != g_iba_tid) return;
    typedef int (*Connection)(void*, unsigned short, unsigned short);
    if (g_iba.sent[CPL_OP_AUDIO] && !g_iba.result[CPL_OP_AUDIO] && (unsigned long)(now - g_iba.issued_at[CPL_OP_AUDIO]) > 8000UL) {
        int in = media_listed();
        clog_media("no answer in 8 s, listed (1 taken as granted, else as refused)", in);
        if (in == 1) { iba_event(CPL_OP_AUDIO, g_iba.handles[CPL_OP_AUDIO], 1); return; }
        unsigned h = iba_handle(); g_ent_stray = 1;
        if (iba_before("take back the media audio"))
            clog_media("taken back, rc", ((Connection)iba_a(0x08b9d460UL))(iba_cm(0x760), (unsigned short)h, CONN_ENT));
        if (iba_event(CPL_OP_AUDIO, g_iba.handles[CPL_OP_AUDIO], 0))
            g_iba_msg = CPL_MSG_SOURCE_NO_ANSWER;
    }
    if (!g_iba.sent[CPL_OP_RELEASE]) { g_rel_tries = 0; return; }
    if (g_iba.result[CPL_OP_RELEASE] == 1) return;
    int refused = g_iba.result[CPL_OP_RELEASE] == -1;
    int late = (unsigned long)(now - g_iba.issued_at[CPL_OP_RELEASE]) > (unsigned long)REL_WAIT_MS;
    if (!refused && !late && !g_rel_tries) return;
    if (media_listed() == 0) {
        clog_media(refused ? "release refused, not listed any more: released" : "release not answered, not listed any more: released", 1);
        g_iba.release_drop(); voice_media_released(); return;
    }
    if (g_auto_player.phase != AUTO_STOPPING || (!refused && !late) || voice_in_flight() || prompt_in_flight()) return;
    if (g_rel_tries < REL_TRIES) {
        ++g_rel_tries;
        clog_media(refused ? "release refused, sent again, attempt" : "release not answered, sent again, attempt", g_rel_tries);
        unsigned h = iba_handle();
        if (!iba_before("release audio again")) return;
        g_iba.release_again(h, now);
        clog_media("release requested, rc", ((Connection)iba_a(0x08b9d460UL))(iba_cm(0x760), (unsigned short)h, CONN_ENT));
        return;
    }
    clog_media("release given up (the CIC does not confirm it); listed", media_listed());
    g_iba.release_drop(); voice_media_released();
}
/* Something of the last display is still held. Why Connect is refused then: the log line and the status text. */
static int close_left() { return g_dsp_pid || g_iba_layer || g_iba.owns_resources() || g_iba.pending() || g_auto_player.active(); }
static const char* close_left_text() {
    if (g_dsp_pid && g_iba.stopping && !g_iba_layer) return CPL_MSG_CLOSING_LIVE;
    if (g_iba.sent[CPL_OP_RELEASE]) return CPL_MSG_CLOSING_AUDIO;
    return CPL_MSG_CLOSING;
}
static int auto_request(int);
/* HMI thread, Connect or Disconnect with no session running: the close goes on, or is tried again if it had ended without
 * success (phase blocked), its worker had gone, or its stop request was lost. 1 if something was left to close. */
static int close_retry(void* app) {
    if (!close_left()) return 0;
    clog_val("close left over: player phase (0 idle, 1 starting, 2 playing, 3 stopping, 4 blocked)", g_auto_player.phase);
    clog_val("close left over: cicaalive pid", g_dsp_pid);
    clog_val("close left over: picture", g_iba_layer);
    clog_val("close left over: audio request sent/answer", g_iba.sent[CPL_OP_AUDIO] * 10 + g_iba.result[CPL_OP_AUDIO]);
    clog_val("close left over: audio release sent/answer", g_iba.sent[CPL_OP_RELEASE] * 10 + g_iba.result[CPL_OP_RELEASE]);
    clog_val("close left over: voice connection state", g_v.st);
    clog_val("close left over: callback off the HMI thread", g_iba_suspended);
    hsct_log("close left over");
    /* An answer that came on another thread was not taken; media_unanswered ends the wait for it. */
    g_iba_suspended = 0;
    if (g_auto_player.phase == AUTO_BLOCKED) g_rel_tries = 0;
    clog_val("close left over: tried again, worker", auto_request(4));
    ui(app, MODEL_STATUS, close_left_text());
    return 1;
}
/* Entertainment source (0x80), hidden or shown: another source picked -> 1. Another one listed instead for two ticks,
 * or ours gone for 3 s; not while 0x31 is in use or our source still has to come back after it. */
static int ent_lost(long now) {
    int in = ent_listed();
    if (in == 1) { if (!g_ent_seen) clog("0x80 listed in the connection table"); g_ent_seen = 1; }
    if (in != 0 || !g_ent_seen || g_v.st != V_IDLE || (g_v.media_displaced && g_v.media_tries < CPL_MEDIA_TRIES)) {
        g_ent_gone_ms = 0; g_ent_other = 0; return 0;
    }
    if (!g_ent_gone_ms) { g_ent_gone_ms = now; clog("0x80 is not in the connection table any more"); }
    if (ent_other_listed() == 1) ++g_ent_other; else g_ent_other = 0;
    return g_ent_other >= 2 || (unsigned long)(now - g_ent_gone_ms) > 3000UL;
}
/* A CIC that is about to sleep and woken again within seconds calls its shutdown off. 0x80 then stays in the connection
 * table (0x080/1 with mute 0x12 listed, a little later 0x080/0), but the head unit has dropped AUX as its source: the
 * picture comes back, the sound does not, and Connect only shows the running display again. Seen here, 0x80 is released
 * once the table has been quiet for CPL_RENEW_MS (the CIC's entertainment side is up again) and the picture is up; its
 * request goes through voice_tick's "0x80 again" step, with its retries. */
enum { CPL_RENEW_MS = 6000, CPL_RENEW_REL_MS = 5000 };
enum { R_IDLE = 0, R_SEEN, R_REL };
static struct { int st; long at; } g_renew;      /* .bss: zero = R_IDLE */
static int mute_listed() { static const unsigned short kMute[] = {HSCT_CONN_MUTE}; return hsct_has(kMute, 1, 0); }
static int ent_state(unsigned* state) { static const unsigned short kMine[] = {CONN_ENT}; return hsct_has(kMine, 1, 0, state); }
/* The volume knob's mute (connection 0x12 listed beside CarPlay's 0x80): the phone pauses, as newer BMWs do, and plays
 * again when the mute ends, if it was this that paused it. Not during a call. A CIC going to sleep looks the same; a pause
 * then does no harm. HMI thread (the table's listener). */
static int g_mute_paused = 0;
static int tel_call_state();
static void mute_pause_seen() {
    unsigned state = 0;
    int ent = ent_state(&state), muted = ent && mute_listed();
    if (!g_cp_input || !g_cp_busy || !g_cp_busy()) { g_mute_paused = 0; return; }
    if (muted && !g_mute_paused && tel_call_state() == CPL_CALL_IDLE) {
        if (g_cp_input(CICPLAY_IN_BUTTON, AP_BUTTON_PAUSE, 1) == 0) g_cp_input(CICPLAY_IN_BUTTON, AP_BUTTON_PAUSE, 0);
        g_mute_paused = 1; clog("mute: CarPlay paused");
    } else if (!muted && g_mute_paused) {
        g_mute_paused = 0;
        if (!ent) { clog("mute over, but CarPlay is not the source any more: stays paused"); return; }
        if (g_cp_input(CICPLAY_IN_BUTTON, AP_BUTTON_PLAY, 1) == 0) g_cp_input(CICPLAY_IN_BUTTON, AP_BUTTON_PLAY, 0);
        clog("mute over: CarPlay plays again");
    }
}
/* HMI thread, from the table's listener: the two states last too short for the tick. */
static void ent_renew_seen() {
    unsigned state = 0;
    if (g_auto_player.phase != AUTO_PLAYING || g_renew.st == R_REL) return;
    if (g_renew.st == R_IDLE && ent_state(&state) == 1 && state && mute_listed() == 1) {
        g_renew.st = R_SEEN; clog("the CIC was about to sleep: 0x80 will be renewed");
    }
    if (g_renew.st == R_SEEN) g_renew.at = mono_ms();
}
static int ent_renew_ready() {
    unsigned state = 1;
    return g_iba.ready && !g_iba.stopping && !g_iba_suspended && !g_iba.pending() && media_held() && g_v.st == V_IDLE &&
           !g_v.media_displaced && !g_v.begin_wait && !prompt_in_flight() && ent_state(&state) == 1 && !state &&
           mute_listed() == 0;
}
/* HMI thread, before voice_tick. */
static void ent_renew_tick(long now) {
    if (g_auto_player.phase != AUTO_PLAYING) { g_renew.st = R_IDLE; return; }
    unsigned long ms = (unsigned long)(now - g_renew.at);
    if (g_renew.st == R_SEEN && !g_disp_hidden && ms > (unsigned long)CPL_RENEW_MS && ent_renew_ready()) {
        typedef int (*Connection)(void*, unsigned short, unsigned short);
        g_renew.st = R_IDLE;
        if (!iba_before("release 0x80 to renew it")) return;
        unsigned h = iba_handle();
        int rc = ((Connection)iba_a(0x08b9d460UL))(iba_cm(0x760), (unsigned short)h, CONN_ENT);
        clog_val("0x80 released to renew it, rc", rc);
        if (rc) { g_renew.st = R_REL; g_renew.at = now; }
    } else if (g_renew.st == R_REL) {
        if (ent_listed() == 0) {
            g_renew.st = R_IDLE;
            g_v.media_displaced = 1; g_v.media_tries = 0; g_v.media_retry_at = now;   /* voice_tick asks for it */
        } else if (ms > (unsigned long)CPL_RENEW_REL_MS) { g_renew.st = R_IDLE; clog("0x80 still listed after its release: left as it is"); }
    }
}
/* HMI thread, keeppic.on, player playing under another source: 0x80 listed again (our request granted, or CarPlay's
 * source picked in the CIC) ends it and resumes the media; else MEDIA's request for 0x80, when the proxy is free. */
/* 2027.1.23: RADIO pressed with CarPlay on the screen and its sound (keeppic.on): BMW picks the radio and opens its
 * screen; CarPlay's page is brought back once BMW's screen has replaced it (radio_back_tick). g_foreign_asked: the 0x80
 * request is ours (MEDIA); 0x80 coming back without it (MODE on the wheel, BMW's media menu) opens CarPlay's music. */
static long g_radio_back_ms = 0;
static long g_radio_src_ms = 0;                    /* 2027.1.24: when BMW's radio was first seen as the source */
static int g_radio_on = 0;                         /* RADIO was pressed: until CarPlay's sound is back, RADIO is BMW's */
static int g_foreign_asked = 0;
static volatile int g_mode_back = 0;               /* MODE on the wheel (special function button), with the radio under CarPlay */
static volatile long g_mode_ms = 0;                 /* car test 26: MODE also sends RADIO ~0.2 s later: that RADIO is eaten */
static volatile int g_media_out = 0;                /* car test 26: BMW's MEDIA key opened CarPlay's application outside CarPlay */
static void nav_outside_open();
static int btn_action_ui(int act);
static void radio_back_tick(long now) {
    if (!g_radio_back_ms) return;
    unsigned long ms = (unsigned long)(now - g_radio_back_ms);
    /* Car test 25: brought back before BMW had made the radio the source, BMW took the screen again. Now: once another
     * source is listed (or keeppic saw it), and 800 ms after that. */
    if (!g_radio_src_ms && (g_foreign || ent_other_listed() == 1)) g_radio_src_ms = now | 1;
    if (!g_live_disp && g_radio_src_ms && (unsigned long)(now - g_radio_src_ms) >= 800UL && ms < 10000UL) {
        g_radio_back_ms = 0; g_radio_src_ms = 0;
        clog("keeppic: RADIO -> the radio is the source, CarPlay's page again");
        nav_outside_open();
    } else if (ms >= 10000UL) { g_radio_back_ms = 0; g_radio_src_ms = 0; clog("keeppic: RADIO: no other source seen in 10 s, CarPlay's page not brought back"); }
}
static void foreign_tick(long now) {
    if (ent_listed() == 1) {
        int paused = g_foreign_paused, asked = g_foreign_asked;
        foreign_reset();
        g_foreign_asked = 0; g_radio_on = 0; g_radio_back_ms = 0; g_radio_src_ms = 0;
        g_ent_seen = 1; g_ent_gone_ms = 0; g_ent_other = 0;
        clog("keeppic: 0x80 listed again -> CarPlay's sound back");
        if (paused) foreign_media_key(AP_BUTTON_PLAY, "keeppic: media play to the phone, rc");
        if (!asked && !g_live_disp && !g_cam && g_cp_input && g_app) {   /* picked in the CIC (MODE, BMW's media menu) */
            int rc = g_cp_input(CICPLAY_IN_REQUEST_UI, btn_action_ui(CPL_ACT_NOW_PLAYING), 0);
            clog_val("keeppic: CarPlay picked as the source -> its music screen, rc", rc);
            nav_outside_open();
        }
        return;
    }
    if (!g_foreign_back || !voice_lib() || g_v.st != V_IDLE || !g_iba.ready || g_iba_suspended || g_iba.pending() ||
        prompt_in_flight() || g_iba.stopping) return;
    g_foreign_back = 0; g_foreign_asked = 1;
    clog("keeppic: MEDIA -> request audio 0x80 again");
    if (!voice_issue(V_MEDIA, CONN_ENT, now)) clog("keeppic: the 0x80 request was not sent");
}
static void bg_tick(void* app, NativeBackend& b, long now) {
    if (g_auto_player.phase == AUTO_STARTING && ent_listed() == 1) g_ent_seen = 1;
    if (g_auto_player.phase != AUTO_PLAYING) { g_show_pending = 0; g_radio_back_ms = 0; g_radio_on = 0; g_mode_back = 0; return; }
    hide_pending_tick();
    radio_back_tick(now);
    if (g_media_out) {                                     /* BMW's MEDIA key outside CarPlay: CarPlay's music screen, its sound */
        g_media_out = 0;
        if (g_keeppic && g_cp_input && g_app && voice_session() && !g_cam && !cam_view()) {
            if (g_foreign && !g_foreign_back) g_foreign_back = 1;
            g_radio_back_ms = 0; g_radio_src_ms = 0;
            int rc = g_cp_input(CICPLAY_IN_REQUEST_UI, btn_action_ui(CPL_ACT_NOW_PLAYING), 0);
            clog_val("keeppic: MEDIA on BMW's screens -> CarPlay's music screen (its sound back if the radio plays), rc", rc);
            if (!g_live_disp) nav_outside_open();
        }
    }
    if (g_mode_back) {                                     /* MODE with the radio under CarPlay: as MEDIA from BMW's screens */
        g_mode_back = 0;
        if (g_keeppic && g_foreign && g_cp_input && g_app && voice_session()) {
            if (!g_foreign_back) g_foreign_back = 1;
            int rc = g_cp_input(CICPLAY_IN_REQUEST_UI, btn_action_ui(CPL_ACT_NOW_PLAYING), 0);
            clog_val("keeppic: MODE -> CarPlay's sound back and its music screen, rc", rc);
            if (!g_live_disp) nav_outside_open();
        }
    }
    if (g_foreign) foreign_tick(now);
    else if (ent_lost(now)) {
        if (!(g_keeppic && media_held())) {
            clog("another audio source picked in the CIC -> close CarPlay's display and audio");
            g_show_pending = 0; g_auto_player.stop(b, now); return;
        }
        g_foreign = 1;
        clog(g_disp_hidden ? "keeppic: another audio source picked in the CIC -> CarPlay's display kept (hidden)"
                           : "keeppic: another audio source picked in the CIC -> CarPlay's display kept (shown)");
        g_foreign_paused = foreign_media_key(AP_BUTTON_PAUSE, "keeppic: media pause to the phone, rc") == 0;
    }
    if (!g_disp_hidden) g_show_pending = 0;
    else if (g_show_pending && disp_show(app, now)) g_show_pending = 0;
}
/* HMI thread, before a display start over 0x80: the CIC brings its last source back at boot, so 0x80 can be up already, built
 * before its input was set. Released first (its answer is nobody's); 1 = the start waits, at most 5 s. */
static long g_ent_clear_ms = 0;
static int ent_clear(void* app, long now) {
    if (g_aux <= 0 || g_auto_player.active() || !iba_check(app)) { g_ent_clear_ms = 0; return 0; }
    hsct_subscribe(1);
    if (ent_listed() != 1) { g_ent_clear_ms = 0; return 0; }
    if (!g_ent_clear_ms) {
        typedef int (*Connection)(void*, unsigned short, unsigned short);
        unsigned h = iba_handle();
        hsct_log("0x80 listed before the start");
        if (!iba_before("release a 0x80 that is not ours")) return 0;
        clog_val("0x80 already up: released first, rc", ((Connection)iba_a(0x08b9d460UL))(iba_cm(0x760), (unsigned short)h, CONN_ENT));
        g_ent_clear_ms = now ? now : 1; return 1;
    }
    if ((unsigned long)(now - g_ent_clear_ms) <= 5000UL) return 1;
    clog("0x80 still listed 5 s after its release"); g_ent_clear_ms = 0;
    return 0;
}
/* HMI thread: a display start. While 0x31 is ours the picture comes first and 0x80 after the release (voice_tick). */
static void display_begin(NativeBackend& b, long now) {
    if (!g_auto_player.active()) {
        foreign_reset();
        g_keeppic = file_exists(CPL_KEEPPIC_ON);
        if (g_keeppic) clog("keeppic.on: another audio source keeps CarPlay's display (test switch)");
    }
    if (!g_auto_player.begin(b, 0, now) || g_v.st != V_ON) return;
    g_iba.audio_later = 1; clog("display start while 0x31 is in use: picture first, audio 0x80 after it");
}
static int do_connect(void* app, int automatic);
static void close_shown(void* app);
static int tui_go_cic_home(const char* why = "option -> CIC Home");
/* HMI thread: phone sent requestUI (user selected the CarPlay OEM exit icon).
 * Hide the picture right away (keeping background audio if 0x80 is ours, else stopping)
 * and jump to CIC Home (or CarPlay page 20 if appmgr is unavailable). */
static void handle_phone_request_ui(void* app, NativeBackend& b, long now) {
    if (!g_cp_take_request_ui || !g_cp_take_request_ui()) return;
    if (g_cam || !g_live_disp || !g_live_user) {
        clog("phone requestUI ignored (CarPlay not on screen)");
        return;
    }
    int phase = g_auto_player.phase;
    g_show_pending = 0;
    if (phase == AUTO_PLAYING && bg_keep_ok() && (g_disp_hidden || disp_hide())) {}
    else if (phase == AUTO_STARTING || phase == AUTO_PLAYING) {
        clog(bg_keep_ok() ? "phone requestUI: picture could not be hidden -> stop display"
                           : "phone requestUI: no audio source of our own -> stop display");
        g_v.begin_wait = 0; g_auto_player.stop(b, now);
    }
    if (!tui_go_cic_home("requestUI -> CIC Home")) {
        tilt_release("requestUI -> main page");
        tui_keys_release("requestUI -> main page");
        g_live_user = 0; g_focus_left = 1;
        clog("phone requestUI -> CarPlay main page (CIC Home unavailable)");
        cam_event(app, EVENT_MAIN);
    }
}
/* libcicplay is told when CarPlay's picture is shown or hidden: hidden for 1 s, the phone stops sending it (less work for
 * the SH4 while only the sound plays) and sends a key frame when it is shown again. From wdijahah's 2026.12.19
 * pre-release 2. g_screen_vis: what libcicplay was told last, -1 nothing yet (it starts as shown). */
static volatile int g_screen_vis = -1;
static void screen_visible_sync() {
    int vis = g_live_user != 0;
    if (vis == g_screen_vis) return;
    g_screen_vis = vis;
    if (g_cp_screen_vis) g_cp_screen_vis(vis);
    clog_val("screen visible", vis);
}
static void auto_tick(void* app) {
    g_tw_in = mono_ms(); TW("auto_tick: start");
    screen_visible_sync();
    pthread_mutex_lock(g_auto_mtx);
    int command = g_auto_command; g_auto_command = 0; int abort = g_auto_abort;
    int jobs = g_hmi_jobs; g_hmi_jobs = 0;
    pthread_mutex_unlock(g_auto_mtx);
    if (jobs & JOB_CONNECT_AUTO) do_connect(app, 1);
    if (jobs & JOB_PAIR) pair_job(app);
    if ((jobs & JOB_CIC_HOME) && g_live_disp && !g_cam) tui_go_cic_home("mfl -> CIC Home");
    NativeBackend b(app); long now = mono_ms();
    /* The worker gave up waiting for this job, but it runs now: perform a normal close (hide, reap, release) with a
       worker again so cicaalive and audio are not left held. */
    if (abort) {
        tilt_release("executor abort");
        tui_keys_release("executor abort");
        if (close_left() && auto_request(4)) {
            clog("executor job ran after the give-up -> close");
            g_v.begin_wait = 0; g_auto_player.fail(b, CPL_MSG_CIC_SLOW, now);
        } else if (close_left()) { g_auto_player.phase = AUTO_BLOCKED; auto_publish(CPL_MSG_CIC_NOT_RESPONDING_RETRY); }
    }
    else {
        /* A display start waits for the answer to a voice request on its way and
           until a close still running has finished; one while starting or playing is
           a duplicate. */
        int phase = g_auto_player.phase;
        /* 5 = user left (hide, else stop), 6 = user back (show): background audio */
        if ((command == 1 || command == 6) && g_disp_hidden) g_show_pending = 1;
        if (command == 6 || (command == 1 && (phase == AUTO_STARTING || phase == AUTO_PLAYING))) {}
        else if (command == 5) {
            g_show_pending = 0;
            if (phase == AUTO_PLAYING && bg_keep_ok() && (g_disp_hidden || disp_hide())) {}
            else if (phase == AUTO_STARTING || phase == AUTO_PLAYING) {
                clog(bg_keep_ok() ? "leave: picture could not be hidden -> stop display" : "leave: no audio source of our own -> stop display");
                g_v.begin_wait = 0; g_auto_player.stop(b, now);
            } else g_disp_closed = 1;   /* nothing running: the poll thread goes idle */
        }
        else if (command == 1 && (voice_blocks_begin() || phase == AUTO_STOPPING)) {
            if (!g_v.begin_wait) clog(voice_blocks_begin() ? "display start waits for the CIC's answer to a voice request" : "display start waits for the close");
            g_v.begin_wait = 1;
        } else if (command == 1) { g_v.begin_wait = ent_clear(app, now); if (!g_v.begin_wait) display_begin(b, now); }
        else if (command == 4) { g_v.begin_wait = 0; g_auto_player.stop(b, now); }
        else if (g_v.begin_wait && !voice_blocks_begin() && phase != AUTO_STOPPING) {
            g_v.begin_wait = g_cp_polling && g_live_user && ent_clear(app, now);
            if (!g_v.begin_wait && g_cp_polling && g_live_user) display_begin(b, now);
        }
        TW("handle_phone_request_ui");
        if (command != 4) handle_phone_request_ui(app, b, now);
        TW("media_unanswered");
        media_unanswered(now);
        TW("g_auto_player.tick");
        g_auto_player.tick(b, now);
        TW("ent_renew_tick");
        ent_renew_tick(now);
        TW("voice_tick");
        voice_tick(app, now);
        TW("prompt_tick");
        prompt_tick(app, now);
        TW("bg_tick");
        bg_tick(app, b, now);
        TW("cluster_watch");
        cluster_watch(now);
        TW("dark_tick");
        dark_tick(now);
        TW("ki_tick");
        ki_tick(now);
        TW("hud_tick");
        hud_tick(now);
    }
    {   /* player ended: tell the poll thread */
        static int s_prev = AUTO_IDLE;
        int ph = g_auto_player.phase;
        if ((s_prev == AUTO_STARTING || s_prev == AUTO_PLAYING || s_prev == AUTO_STOPPING) && !g_auto_player.active()) {
            g_disp_closed = 1; g_disp_hidden = 0; g_show_pending = 0;
            if (g_foreign) clog("keeppic: player ended under another source");
            foreign_reset();
            if (!g_cp_polling) close_shown(app);   /* the session's thread, which shows the status, has ended */
        }
        s_prev = ph;
    }
    route_set((g_auto_player.phase == AUTO_STARTING || g_auto_player.phase == AUTO_PLAYING) &&
              (g_iba.sent[CPL_OP_AUDIO] || g_iba.audio_later || g_iba.sent[CPL_OP_SHOW]) && !g_iba.stopping && !g_iba.failed);
    /* The player ended without the hide step (executor failure, close timed out): the RGB
       route stops too and the HMI gets its screen back. */
    if (g_rgb_active && !g_auto_player.active()) { rgb_end("RGB: player ended -> enable 0"); rgb_hide(); }
    /* During a close the route is not polled: the unregister (a poll) comes last, after
       cicaalive ended and 0x80 is released. */
    TW("cam_tick");
    cam_tick();   /* once per tick, before anything of ours is shown; also while closing */
    if (g_auto_player.phase == AUTO_STOPPING) g_rgb_pending_ms = mono_ms();
    else {
        TW("rgb_tick");
        const char* why = rgb_tick();
        if (why) { clog("RGB: display stopped, no picture:"); clog(why); g_auto_player.fail(b, why, mono_ms()); }
    }
    TW("menu_hold");
    if (!g_cam) menu_hold(mono_ms());
    TW("cluster_draw");
    cluster_draw(mono_ms());   /* goes on after CarPlay's picture ended, to take the arrow away again */
    TW("cluster_rec");
    cluster_rec(mono_ms());
    TW("live_tick");
    live_tick(mono_ms());
    TW("dir_tick");
    dir_tick(mono_ms());
    TW("msg_tick");
    msg_tick(mono_ms());
    TW("bb_tick");
    bb_tick(mono_ms());
    int voice = !abort && (voice_needs_tick() || prompt_needs_tick() || hud_needs_tick());
    pthread_mutex_lock(g_auto_mtx);
    g_auto_need_tick = !g_auto_abort && (g_auto_player.active() || voice || g_v.begin_wait || g_rgb_pending || msg_busy() || cluster_draw_busy() || g_cr_state == 1);
    g_auto_phase_seen = g_auto_player.phase;
    pthread_mutex_unlock(g_auto_mtx);
    g_tw_end = mono_ms(); g_tw_in = 0;
}
/* A job of ours not run for 15 s: give up (status text, the late job closes: auto_tick), except while the player was
 * playing at the last tick. While playing, nothing waits on the tick: the route, cicaalive and the audio run without
 * the HMI thread, and a late tick under heavy SH4 load is harmless (the player has no request in flight while playing;
 * a voice request's own timeouts are the same either way). A Disconnect, MENU or session stop in the meantime waits in
 * g_auto_command for that job like any other. */
static void* auto_worker(void*) {
    struct timespec pause = {0, 250000000}; long waiting = 0; int queue_failed = 0, told_late = 0;
    for (;;) {
        pthread_mutex_lock(g_auto_mtx); int shutdown = g_auto_shutdown, need = g_auto_need_tick || g_auto_command || g_hmi_jobs; pthread_mutex_unlock(g_auto_mtx);
        int finish = shutdown;
        if (!shutdown && !need && !auto_pending()) finish = 1;
        if (!finish && auto_pending()) {
            if (!waiting) waiting = mono_ms();
            if ((unsigned long)(mono_ms() - waiting) > 15000UL) {
                pthread_mutex_lock(g_auto_mtx);
                int playing = g_auto_phase_seen == AUTO_PLAYING && !g_auto_abort;
                if (!playing) { g_auto_abort = 1; g_auto_need_tick = 0; g_auto_command = 0; g_hmi_jobs = 0; }
                pthread_mutex_unlock(g_auto_mtx);
                if (!playing) { auto_publish(CPL_MSG_CIC_NOT_RESPONDING); finish = 1; }
                else if (!told_late) { told_late = 1; clog("HMI executor: our job has waited 15 s; CarPlay is playing, so no give-up: it waits on"); }
            }
        } else if (!finish) {
            waiting = 0; told_late = 0;
            if (!iba_queue()) { if (++queue_failed >= 4) { auto_publish(CPL_MSG_CIC_NO_COMMUNICATION); finish = 1; } }
            else queue_failed = 0;
        }
        if (finish) {
            pthread_mutex_lock(g_auto_mtx);
            if (!g_auto_shutdown && (g_auto_command || g_hmi_jobs)) { g_auto_abort = 0; g_auto_need_tick = 1; waiting = 0; queue_failed = 0; }
            else { g_auto_worker = 0; g_hmi_jobs = 0; pthread_mutex_unlock(g_auto_mtx); return 0; }
            pthread_mutex_unlock(g_auto_mtx);
        } else nanosleep(&pause, 0);
    }
}
/* command 1 = start display, 4 = stop display, 5 = user left (hide the picture and keep
 * the audio, else stop), 6 = user back (show the hidden picture), 0 = only run posted
 * HMI jobs. Returns 1 if the worker runs (already, or started now). */
static int auto_request(int command) {
    if (!g_auto_ready || auto_is_shutdown()) return 0;
    int previous = 0;
    pthread_mutex_lock(g_auto_mtx);
    if (g_auto_worker) {
        if (command == 4) { g_auto_command = 4; g_auto_abort = 0; }
        /* The worker also runs for voice with the picture hidden: a display start must
           not be lost then (a pending stop is not overridden; the latest of 1/5/6 wins). */
        else if ((command == 1 || command == 5 || command == 6) && g_auto_command != 4) g_auto_command = command;
        pthread_mutex_unlock(g_auto_mtx);
        return 1;
    }
    if (g_auto_joinable) { previous = g_auto_tid; g_auto_joinable = 0; }
    g_auto_worker = 1; g_auto_command = command; g_auto_need_tick = 1; g_auto_abort = 0;
    pthread_mutex_unlock(g_auto_mtx);
    if (previous) pthread_join(previous, 0);
    pthread_mutex_lock(g_auto_mtx);
    int rc = pthread_create(&g_auto_tid, 0, &auto_worker, 0);
    if (rc) { g_auto_worker = 0; g_auto_need_tick = 0; g_auto_command = 0; g_hmi_jobs = 0; }
    else g_auto_joinable = 1;
    pthread_mutex_unlock(g_auto_mtx);
    return rc == 0;
}
/* Runs a job on the HMI ProcUnit thread (through the executor). 0 if it cannot.
 * A job can still be lost after a 1 if the executor stops answering (the worker
 * then gives up after 15 s and clears it): the caller has its own timeout. */
static int hmi_post(int job) {
    if (!g_auto_ready || !g_iba_marshal_ok || auto_is_shutdown()) return 0;
    pthread_mutex_lock(g_auto_mtx); g_hmi_jobs |= job; pthread_mutex_unlock(g_auto_mtx);
    return auto_request(0);
}
static void auto_runtime_init() {
    if (!g_auto_ready) g_auto_ready = pthread_mutex_init(g_auto_mtx, 0) == 0;
    if (!g_hold_ready) g_hold_ready = pthread_mutex_init(g_hold_mtx, 0) == 0;
    if (!g_iba_queue_ready) g_iba_queue_ready = pthread_mutex_init(g_iba_queue_mtx, 0) == 0;
    if (!g_auto_ready || !g_iba_queue_ready) return;
    pthread_mutex_lock(g_iba_queue_mtx); ++g_iba_epoch; if (!g_iba_epoch) ++g_iba_epoch; pthread_mutex_unlock(g_iba_queue_mtx);
    pthread_mutex_lock(g_auto_mtx); g_auto_shutdown = 0; g_auto_worker = 0; g_auto_command = 0; g_auto_need_tick = 0; g_auto_abort = 0; g_hmi_jobs = 0; g_auto_phase_seen = AUTO_IDLE; g_auto_text[0] = 0; pthread_mutex_unlock(g_auto_mtx);
    g_auto_player.reset();
}
static void auto_runtime_shutdown() {
    if (!g_auto_ready) return;
    pthread_mutex_lock(g_auto_mtx); g_auto_shutdown = 1; int tid = g_auto_joinable ? g_auto_tid : 0; g_auto_joinable = 0; pthread_mutex_unlock(g_auto_mtx);
    if (tid && tid != pthread_self()) pthread_join(tid, 0);
}

/* ======================= CarPlay session ======================= */
/* Auto-open state (see the auto-open section below). */
enum { AO_WAIT, AO_ON, AO_OFF, AO_CRASH, AO_NOHMI, AO_NOLIB, AO_PAUSED };
static volatile int g_ao_state = AO_WAIT;
static volatile int g_ao_running = 0;     /* an automatic start is in progress (marker on the HDD) */
static volatile int g_ao_fails = 0;       /* automatic starts in a row without a picture */
static volatile long g_ao_last_end = 0;   /* mono_ms() of the last session end */
static volatile long g_ao_trigger_ms = 0; /* mono_ms() of the last automatic start */
static volatile int g_ao_need_unplug = 0; /* a session ran: wait until the phone is seen unplugged */
/* USB hung in a session that had shown its picture: ao_thread connects again once, whatever Auto-open says (libcicplay
 * restarts io-usb in that Connect). Connect or Disconnect ends the wish. */
static volatile int g_usb_again = 0;
static volatile int g_usb_agains = 0;     /* such reconnects since the CIC started */
static volatile long g_usb_again_ms = 0;
static void clamp_user();                  /* Clamp R (below): Connect and Disconnect hand it to the user */
static volatile int g_bye = 0;            /* Disconnect pressed since the last Connect */
/* The wireless adapter was pulled out in a session (not Disconnect): once it is back within CPL_DONGLE_AGAIN_MS, connect
 * again by itself, whatever Auto-open says. 1 armed, 2 seen gone. */
enum { CPL_DONGLE_AGAIN_MS = 600000 };
static volatile int g_dongle_again = 0;
static volatile long g_dongle_again_ms = 0;
/* The automatic start did not happen (refused before a session began): not a failure. */
static void ao_cancel(const char* why) {
    if (!g_ao_running) return;
    unlink(CPL_AUTO_MARK); g_ao_running = 0;
    clog(why);
}
static void ao_done(int shown) {
    if (!g_ao_running) return;
    unlink(CPL_AUTO_MARK); g_ao_running = 0;
    g_ao_fails = shown ? 0 : g_ao_fails + 1;
    clog_val(shown ? "auto start ok" : "auto start without picture, in a row", g_ao_fails);
}

/* Patched DSP image linked once per boot (RAM link; a CIC reboot restores stock).
 * CarPlay's own dspload and image in /mnt/hbdebug/cpl: "linked" only checks, "on" links and reboots
 * the DSP, so "on" is never run while a cicaalive that is not ours drives the DSP. */
/* From wdijahah's 2026.12.19: the link is there but the DSP needs a reboot: cicaalive left it stuck (live_exit_seen), or
 * the reboot failed (it runs BMW's image, whatever "linked" says). The next session takes the link away and links again,
 * which reboots the DSP. */
static int g_dsp_stale = 0;
static void live_exit_seen(int st) {
    if (st != (CPL_LIVE_EXIT_DSP_STUCK << 8)) return;   /* exited with it (a wait status, as dspload's below) */
    g_dsp_stale = 1;
    clog("cpl.dsp.stuck: cicaalive left the DSP stuck (cicaalive.log has why): the next session reboots it");
}
/* dspload <mode>, up to 20 s: its wait status, -1 not started or not ended. */
static int dspload_run(const char* mode) {
    int pid = spawnl(P_NOWAIT, CPL_DSPLOAD, CPL_DSPLOAD, mode, CPL_DSP_IMG, (char*)0);
    if (pid <= 0) { clog("DSP patch: spawn failed"); return -1; }
    int st = -1;
    for (int i = 0; i < 80; ++i) {               /* <= 20 s */
        if (waitpid(pid, &st, WNOHANG) == pid) return st;
        struct timespec t = {0, 250000000}; nanosleep(&t, 0);
    }
    return -1;
}
static int dsp_patch_ensure() {
    if (!file_exists(CPL_DSPLOAD)) { clog("dspload missing (run the installer)"); return 0; }
    int pid = spawnl(P_NOWAIT, CPL_DSPLOAD, CPL_DSPLOAD, "linked", CPL_DSP_IMG, (char*)0);
    int st = -1;
    if (pid > 0) { for (int i = 0; i < 40 && waitpid(pid, &st, WNOHANG) != pid; ++i) { struct timespec t = {0, 50000000}; nanosleep(&t, 0); } }
    if (pid > 0 && st == 0 && !g_dsp_stale) { clog("DSP patch already linked"); return 1; }
    if (!file_exists(CPL_DSP_IMG)) { clog("DSP image missing (run the installer)"); return 0; }
    int other = foreign_live();
    if (other) { clog_val("DSP patch not linked: a cicaalive that is not ours runs, pid", other); return 0; }
    if (g_dsp_stale) {   /* "on" does nothing while the link is there: taken away first, so that it links and reboots again */
        st = dspload_run("off"); clog_val("DSP patch: the DSP was left stuck, link taken away; status", st);
    }
    st = dspload_run("on");
    /* dspload links, then reboots the DSP: 2 and 3 are the reboot's failures */
    g_dsp_stale = st == (2 << 8) || st == (3 << 8);
    clog_val("DSP patch status", st);
    return st == 0;
}
/* Once per session: AuxIn's input is named DEC2 (decoder 3) by the helper auxsrc in its own process, and the DRA300's
 * decoder 3 is probed (libcicplay opens it once and closes it again). Not undone at the end of a session: nothing else is
 * thought to use 0x80, and each change is one more write into a running BMW process. A CIC restart undoes it (or
 * "auxsrc aux1" by hand). There is no other media sound path: a failed probe or a decoder 3 that fails later puts a
 * note on the page and logs a stable code while the picture goes on; a failed auxsrc refuses the display start
 * (preflight), since AuxIn would play the analog socket.
 * auxsrc is started at Connect (aux_start, the poll thread's first step) and not waited for: it runs alongside the
 * phone's handshake while the poll thread checks each second (aux_poll), and only the display start (which requests
 * 0x80) waits for its result. One at a time across sessions: a session that ends before it finishes leaves it to the
 * next. Its priority is its own (9r, auxsrc.c). */
static int g_aux_pid = 0;                        /* auxsrc dec2 running; 0 none */
static long g_aux_ms = 0;                        /* mono_ms() when it was started */
static int g_aux_late = 0;                       /* it ran over 60 s: said once, this session failed */
static void aux_failed(const char* why) {
    g_aux = -1;
    clog(why);
    clog("[cpl.audio.auxsrc_failed] auxsrc dec2 failed (auxsrc.log): no display start in this session");
}
static void aux_poll() {
    if (!g_aux_pid) return;
    int st = -1;
    long ms = mono_ms() - g_aux_ms;
    int r = waitpid(g_aux_pid, &st, WNOHANG);
    if (r == g_aux_pid) {
        g_aux_pid = 0;
        clog_val("auxsrc dec2: status", st);
        clog_val("auxsrc dec2: ms since its start", (int)ms);
        if (st == 0) g_aux = 2; else aux_failed("auxsrc dec2: exit code in auxsrc.log's result line");
    } else if (r < 0) {
        g_aux_pid = 0; aux_failed("auxsrc dec2: waitpid failed");
    } else if (ms > 60000 && !g_aux_late) {
        g_aux_late = 1; aux_failed("auxsrc: did not end in 60 s (still waited for, never started twice)");
    }
}
static void aux_start() {
    clog("0x80: AuxIn's input AUX1 -> DEC2 (the DRA300's decoder 3): auxsrc starts, the display start waits for it");
    if (g_aux_pid) {
        clog_val("auxsrc dec2: the one started before still runs, pid", g_aux_pid);
        if (g_aux_late) aux_failed("auxsrc: the one started before did not end in 60 s");
        return;
    }
    if (!file_exists(CPL_AUXSRC)) { aux_failed("auxsrc: not on the CIC"); return; }
    int pid = spawnl(P_NOWAIT, CPL_AUXSRC, CPL_AUXSRC, "dec2", (char*)0);
    if (pid <= 0) { aux_failed("auxsrc: spawn failed"); return; }
    g_aux_pid = pid; g_aux_ms = mono_ms(); g_aux_late = 0;
}
static int g_dra_probed = 0;                     /* this session's probe was run */
static void dra_probe() {
    g_dra_probed = 1;
    int rc = g_cp_dra_probe ? g_cp_dra_probe() : -1;
    clog_val("DRA300: decoder 3 probe (0 = opened and started)", rc);
    if (rc == 0) return;
    g_dra_fail = 1; g_dra_note = CPL_MSG_NOTE_DECODER_NO_START;
    clog("[cpl.audio.dra300_probe_failed] decoder 3 did not open or start (cicplay.log has why): no CarPlay sound, no "
         "other path; the picture goes on, libcicplay tries decoder 3 again with the media");
}
/* Each second: what libcicplay says of decoder 3. Failed -> the note and one log line; working again -> the note goes. */
static void dra_watch() {
    if (!g_cp_audio_state) return;
    int st = g_cp_audio_state();
    if (st == CPL_AUDIO_DRA300_FAILED && !g_dra_fail) {
        g_dra_fail = 2; g_dra_note = CPL_MSG_NOTE_DECODER_FAILED;
        clog("[cpl.audio.dra300_failed] decoder 3 failed 3 times in a row (cicplay.log has why): no CarPlay sound, no other "
             "path; the picture goes on, libcicplay tries again with the next media (at most every 30 s)");
    } else if (st == CPL_AUDIO_DRA300 && g_dra_fail) {
        g_dra_fail = 0; g_dra_note = "";
        clog("[cpl.audio.dra300_back] decoder 3 works again: CarPlay sound back");
    }
}
static void aux_ensure() {
    if (!g_dra_probed) dra_probe();
    aux_poll();
    dra_watch();
}
/* The notes are appended while there is room for 64 more characters: a longer note would overrun the line. */
typedef char cpl_notes_fit_in_64[(sizeof(CPL_MSG_NOTE_NO_CAMERA_GUARD) <= 64 && sizeof(CPL_MSG_NOTE_MIC_REFUSED) <= 64 &&
                                  sizeof(CPL_MSG_NOTE_SOUND_LOST) <= 64 && sizeof(CPL_MSG_NOTE_DECODER_NO_START) <= 64 &&
                                  sizeof(CPL_MSG_NOTE_DECODER_FAILED) <= 64) ? 1 : -1];
static void status_show(void* app, const char* cp) {
    char line[480], v[160];   /* cp (< 160) + " | " + v (< 160) + " | " + two notes (< 64 each) */
    pthread_mutex_lock(g_auto_mtx); copy_str(v, g_auto_text, sizeof v); pthread_mutex_unlock(g_auto_mtx);
    unsigned n = put_str(line, 0, cp ? cp : "");
    if (v[0] && !str_eq(v, CPL_MSG_PLAYER_STARTED)) { n = put_str(line, n, " | "); n = put_str(line, n, v); }
    const char* note = g_voice_note;
    if (note[0] && n + 3 + 64 < sizeof line) { n = put_str(line, n, " | "); n = put_str(line, n, note); }
    note = g_cam_note;
    if (note[0] && n + 3 + 64 < sizeof line) { n = put_str(line, n, " | "); n = put_str(line, n, note); }
    note = g_dra_note;
    if (note[0] && n + 3 + 64 < sizeof line) { n = put_str(line, n, " | "); n = put_str(line, n, note); }
    line[n] = 0;
    ui(app, MODEL_STATUS, line);
}
/* HMI thread: the close ended (or gave up) after the session did. */
static void close_shown(void* app) {
    char cp[160]; if (app && g_cp_result) status_show(app, snap(g_cp_result(), cp, sizeof cp));
}
static void keys_install();
static void keys_restore();
static void* cp_poll_thread(void*) {
    void* app = g_app;
    char st[96];
    int live_req = 0, dsp_ok = 0, hidden_req = 0, aux_wait_said = 0;
    clog("=== CarPlay session ===");
    g_aux = 0;
    aux_start();                                 /* first: it runs while the DSP link, the probe and the phone do */
    dsp_ok = dsp_patch_ensure();
    if (!dsp_ok) ui(app, MODEL_STATUS, CPL_MSG_DSP_LINK_FAILED);
    g_disp_closed = 0;
    g_dra_probed = 0; g_dra_fail = 0; g_dra_note = "";
    aux_ensure();
    while (app && g_app) {
        sleep(1);
        pair_poll();
        aux_ensure();
        status_show(app, snap(g_cp_status(), st, sizeof st));
        int want = g_live_user;
        /* The player ended by itself while the user was away (another source picked,
           the sink taken, an error): nothing is requested any more. */
        if (g_disp_closed) {
            g_disp_closed = 0;
            if (live_req && (!want || hidden_req)) { live_req = 0; hidden_req = 0; clog("display closed while away -> idle"); }
        }
        /* The display start requests 0x80, whose input auxsrc sets: the one step that waits for its result. */
        if (want && !live_req && g_cp_video() && !g_aux) {
            if (!aux_wait_said) { aux_wait_said = 1; clog("CarPlay video ready: the display start waits for auxsrc"); }
        } else if (want && !live_req && g_cp_video()) {
            if (!dsp_ok) dsp_ok = dsp_patch_ensure();
            live_req = 1; hidden_req = 0; clog("CarPlay video -> start display"); auto_request(1);
        } else if (want && live_req && hidden_req) {
            hidden_req = 0; clog("user back -> show the hidden picture"); auto_request(6);
        } else if (!want && live_req && !hidden_req) {
            /* Background audio: hide the picture and keep the sound if the CIC gave us an
               audio source (auto_tick decides again on the HMI thread and stops if not). */
            if (bg_keep_ok()) { hidden_req = 1; clog("user left CarPlay -> hide picture, keep audio"); auto_request(5); }
            else { live_req = 0; clog("user left CarPlay -> stop display"); auto_request(4); }
        }
        if (g_ao_running && g_live_disp && g_session_shown && (unsigned long)(mono_ms() - g_live_disp_ms) > (unsigned long)CPL_AUTO_OK_MS) ao_done(1);
        /* Voice with the picture hidden: the executor worker is idle then, wake it
           (it keeps ticking while voice_needs_tick()). */
        if (((voice_lib() && g_cp_voice_wanted()) || (prompt_lib() && g_cp_prompt_wanted())) && !auto_busy_control()) hmi_post(JOB_VOICE);
        if (!g_cp_busy()) break;
    }
    /* also with no request of ours open: Connect asks for the display too (do_connect) */
    if (live_req || close_left()) { clog("CarPlay ended -> stop display"); auto_request(4); }
    /* 0x31 still held (voice with the picture hidden): the worker releases it once it
       sees the session gone; wake it in case it is idle. */
    if ((g_v.st != V_IDLE || g_p.st != P_IDLE) && !auto_busy_control()) hmi_post(JOB_VOICE);
    keys_restore();
    ao_done(g_session_shown);
    char rs[160]; snap(g_cp_result(), rs, sizeof rs);
    status_show(app, rs[0] ? rs : snap(g_cp_status(), st, sizeof st));
    g_ao_last_end = mono_ms();
    g_ao_need_unplug = 1;
    if (g_cp_dongle_lost && g_cp_dongle_lost() && !g_bye) {
        g_dongle_again = 1; g_dongle_again_ms = g_ao_last_end;
        clog("wireless adapter unplugged: CarPlay connects again when it is back (10 min)");
    }
    if (g_cp_usb_hung && g_cp_usb_hung()) {
        clog_val("USB hung in this session; reconnects so far", g_usb_agains);
        if (g_session_shown && !g_bye && g_usb_agains < CPL_USB_AGAIN_MAX) { g_usb_again_ms = g_ao_last_end; g_usb_again = 1; }
    }
    g_cp_polling = 0;
    return 0;
}
/* Connect, on the HMI thread: from the button, or from auto-open through the
 * executor. Returns 1 if a session was started. */
static void set_note();                    /* the settings this session starts with */
static int do_connect(void* app, int automatic) {
    if (!app) return 0;
    if (!g_iba_marshal_ok && pthread_self() == g_hmi_tid) iba_capture_pu();
    if (g_iba_no_profile) {
        ui(app, MODEL_STATUS, CPL_MSG_UNSUPPORTED_VERSION);
        clog("Connect refused: no HmiMain profile for this CIC build");
        if (automatic) ao_cancel("auto-open: no HmiMain profile");
        return 0;
    }
    location_activate(app);
    if (g_cp_polling) {             /* running in the background -> bring it back */
        if (automatic) { ao_cancel("auto-open: session already running"); return 0; }
        g_live_user = 1; g_focus_left = 0;
        /* A display whose close had ended without success: only the close can be tried again. */
        if (g_auto_player.phase == AUTO_BLOCKED && close_retry(app)) return 0;
        /* As AAPlugin: also ask for the display here, in case the poll thread's request
           was dropped while the previous close was still running. */
        if (!g_live_disp && g_aux && g_cp_video && g_cp_video()) auto_request(1);   /* not before auxsrc's result */
        return 0;
    }
    if (close_retry(app)) {
        if (automatic) ao_cancel("auto-open: previous video still closing");
        return 0;
    }
    if (auto_busy_control() && !automatic && auto_stopping()) {
        /* (an automatic Connect runs inside the worker's own tick, so the worker is busy then) */
        ui(app, MODEL_STATUS, CPL_MSG_CLOSING_WAIT);
        clog("Connect: the last display is still being stopped");
        return 0;
    }
    if (auto_busy_control() && !automatic) clog("Connect: the worker runs (jobs only), the start goes to it");
    g_usb_again = 0; g_bye = 0; g_dongle_again = 0; set_note();
    clamp_user();
    if (!load_lib(app)) { if (automatic) ao_cancel("auto-open: libcicplay not loaded"); return 0; }
    if (g_logs) mkdir(CPL_LOGDIR, 0755);
    clog_val("connect: native route exports found", rgb_lib());
    g_song_list = 0;   /* release: the song list played the wrong song (test 20) */ clog_val("wheel: song list (0 BMW's three rows)", g_song_list);
    g_look_test = file_exists(CPL_LOOKTEST_ON); if (g_look_test) clog("looktest.on: the recent calls list shows the cluster's list formats 0-12 in turn");
    int rc = g_cp_start();
    if (rc != 0) {
        ui(app, MODEL_STATUS, rc == 1 ? CPL_MSG_ALREADY_RUNNING : CPL_MSG_START_ERROR);
        if (automatic) ao_cancel("auto-open: cicplay_start refused");
        return 0;
    }
    keys_install();
    g_tilt_key = 0;   /* a new receiver: nothing is held there */
    tui_keys_release("new connect");
    g_live_user = 1; g_focus_left = 0; g_session_shown = 0;
    g_cp_polling = 1;
    static int watching = 0;
    if (!watching) watching = spawn(&tick_watch_thread) == 0;
    if (spawn(&cp_poll_thread) != 0) {
        g_cp_polling = 0; ui(app, MODEL_STATUS, CPL_MSG_THREAD_ERROR);
        if (automatic) ao_cancel("auto-open: no poll thread");
        return 0;
    }
    ui(app, MODEL_STATUS, automatic ? CPL_MSG_CONNECT_AUTO : CPL_MSG_CONNECT_USB);
    clog(automatic ? "auto-open: Connect" : "Connect pressed");
    return 1;
}
/* The settings line, short because the page cuts it off: "Auto:on Log:on" = auto-open, logging. Every setting is always shown
 * (drive.txt, set from the stick, is intentionally omitted). Refreshed when the page opens, on Connect and after every button press. */
static void status_line(void* app) {
    /* AO_*: starting, on, off, crash during an auto start, HmiMain not supported, no USB watch, paused (starts failed) */
    static const char* const kAuto[7] = {CPL_MSG_AUTO_WAIT, CPL_MSG_SET_ON, CPL_MSG_SET_OFF, CPL_MSG_AUTO_CRASH,
                                         CPL_MSG_AUTO_NO_HMI, CPL_MSG_AUTO_NO_USB, CPL_MSG_AUTO_PAUSE};
    int s = g_ao_state;
    char b[CPL_SETTINGS_LINE_MAX]; unsigned n = put_str(b, 0, CPL_MSG_SET_AUTO);
    n = put_str(b, n, kAuto[s >= 0 && s < 7 ? s : 0]);
    n = put_str(b, n, CPL_MSG_SET_LOG); n = put_str(b, n, g_logs ? CPL_MSG_SET_ON : CPL_MSG_SET_OFF);
    b[n] = 0;
    ui(app, MODEL_SCREEN, b);
}
static volatile int g_ao_off = 0;          /* autostart.off exists (read at arm, kept by the button) */
static volatile int g_ao_crash = 0;        /* autostart.run was found at arm */
static volatile int g_ao_lib_failed = 0;   /* libcicplay or (io-usb up) its USB watch did not come up */
static volatile int g_ao_usb_tries = 0;    /* failed USB watches in a row while io-usb is up */

/* Passive CPxyNavigation::CGPS_RawData & CPos_Position caches (updated in
 * gps_hook / pos_hook, read in onLocation). CPos_Position carries the CIC's
 * dead-reckoned (gyro + wheel-speed) position, heading (0..255 CCW from North),
 * and speed (0.01 m/s); CGPS_RawData carries raw satellite fix, HDOP, altitude,
 * and GPS UTC. */
static unsigned long g_gps_mtx[16];
static volatile int g_gps_mtx_ready = 0;
struct GpsRaw {
    int valid;
    long at_ms;
    unsigned int fix;
    unsigned char hdop;
    short spd;
    unsigned char hdg;
    short alt10;
    unsigned short yr;
    unsigned char mo, dy, hr, mn, sc;
};
struct PosRaw {
    int valid;
    long at_ms;
    unsigned short rel;
    int lon, lat;
    unsigned char hdg;   /* 0..255 CCW from North (0=N, 64=W, 128=S, 192=E) */
    short spd;           /* 0.01 m/s (cm/s); negative when reversing */
};
static GpsRaw g_gps_raw;
static PosRaw g_pos_raw;
static int cd_standing() {
    enum { NONE = -32768 };
    static int told[4] = {-2, 0, 0, 0}, lines = 0;
    int road = g_cd_road, gps = NONE, pos = NONE, res; long now = mono_ms();
    if (g_gps_mtx_ready) pthread_mutex_lock(g_gps_mtx);
    if (g_gps_raw.valid && (g_gps_raw.fix == 3 || g_gps_raw.fix == 4) && (unsigned long)(now - g_gps_raw.at_ms) <= 5000UL) gps = g_gps_raw.spd;
    if (g_pos_raw.valid) pos = g_pos_raw.spd;
    if (g_gps_mtx_ready) pthread_mutex_unlock(g_gps_mtx);
    /* GPS and position: 0.01 m/s. One source that sees movement is enough for "moving". */
    if (road > 0 || (gps != NONE && (gps > 150 || gps < -150)) || (pos != NONE && (pos > 30 || pos < -30))) res = CD_MOVING;
    else if (road == 0 || (gps != NONE && gps <= 50 && gps >= -50) || pos != NONE) res = CD_STANDING;
    else res = CD_SPEED_UNKNOWN;
    if ((res != told[0] || (road < 0) != (told[1] < 0) || (gps == NONE) != (told[2] == NONE) || (pos == NONE) != (told[3] == NONE)) && ++lines <= 40) {
        char b[160]; unsigned n = put_str(b, 0, "CLUSTER draw: speed: road ");
        if (road < 0) n = put_str(b, n, "-"); else n = put_int(b, n, road);
        n = put_str(b, n, ", GPS "); if (gps == NONE) n = put_str(b, n, "-"); else n = put_int(b, n, gps);
        n = put_str(b, n, ", position "); if (pos == NONE) n = put_str(b, n, "-"); else n = put_int(b, n, pos);
        n = put_str(b, n, res == CD_STANDING ? " -> standing" : res == CD_MOVING ? " -> moving" : " -> not known"); b[n] = 0; clog(b);
    }
    told[0] = res; told[1] = road; told[2] = gps; told[3] = pos;
    static long stood = 0;                       /* a gap of up to 10 s in the data does not count */
    if (res == CD_STANDING) stood = now;
    else if (res == CD_MOVING) stood = 0;
    else if (stood && (unsigned long)(now - stood) < 10000UL) res = CD_STANDING;
    return res;
}
static unsigned int g_gps_last_fix = ~0u;
static int g_pos_logged = 0;
/* Minimum raw satellite speed (1.5 m/s = 5.4 km/h) before raw GPS course is
 * trusted when CPos_Position is unavailable. */
static const short kGpsRawMinCourseSpd = 150;
/* Last location forwarded to libcicplay (under g_gps_mtx): deduplicates
 * back-to-back CLocationProvider bursts (< 250 ms) and lets gps_hook() supply
 * a 1 Hz fix if onLocation() stalls or goes quiet while stopped (>= 1300 ms). */
struct LocSent {
    int valid;
    long at_ms;
    long onloc_ms;
    struct cpl_location loc;
};
static LocSent g_loc_sent;
/* CPos_Position +0x88 is 0..255 CCW from North -> NMEA true course CW 0..35999 cdeg. */
static int pos_hdg_to_cdeg(unsigned char hdg_ccw) {
    unsigned int cw = (256u - (unsigned int)hdg_ccw) & 0xffu;
    int cdeg = (int)((cw * 36000u + 128u) >> 8);
    return cdeg >= 36000 ? 0 : cdeg;
}
/* CGPS_RawData +0x8c is 0..255 CW from North -> NMEA true course CW 0..35999 cdeg. */
static int raw_hdg_to_cdeg(unsigned char hdg_cw) {
    int cdeg = (int)(((unsigned int)hdg_cw * 36000u + 128u) >> 8);
    return cdeg >= 36000 ? 0 : cdeg;
}
static volatile int g_speed_cm_s = -1;            /* the car's speed from its GPS (gps_fill_loc), -1 none yet */
static volatile long g_speed_ms = 0;
static void gps_fill_loc(struct cpl_location* loc, int lat, int lon,
                         int pos_ok, short pos_spd, unsigned char pos_hdg,
                         int raw_ok, unsigned int fix, unsigned char hdop, short raw_spd, unsigned char raw_hdg,
                         short alt10, unsigned short yr, unsigned char mo, unsigned char dy,
                         unsigned char hr, unsigned char mn, unsigned char sc) {
    loc->lat = lat; loc->lon = lon; loc->flags = 0;
    loc->alt_m = 0; loc->speed_cm_s = 0; loc->course_cdeg = 0; loc->hdop_x10 = 0;
    loc->year = 0; loc->month = 0; loc->day = 0; loc->hour = 0; loc->minute = 0; loc->second = 0;
    if (pos_ok) {
        loc->speed_cm_s = pos_spd > 0 ? (int)pos_spd : 0;
        loc->flags |= CPL_LOC_HAS_SPEED;
        g_speed_cm_s = loc->speed_cm_s; g_speed_ms = mono_ms();
        loc->course_cdeg = pos_hdg_to_cdeg(pos_hdg);
        loc->flags |= CPL_LOC_HAS_COURSE;
    }
    if (!raw_ok || (fix != 3 && fix != 4)) return;
    if (!pos_ok) {
        if (raw_spd >= 0) { loc->speed_cm_s = raw_spd; loc->flags |= CPL_LOC_HAS_SPEED; g_speed_cm_s = raw_spd; g_speed_ms = mono_ms(); }
        if (raw_spd >= kGpsRawMinCourseSpd) {
            loc->course_cdeg = raw_hdg_to_cdeg(raw_hdg);
            loc->flags |= CPL_LOC_HAS_COURSE;
        }
    }
    if (hdop >= 1) { loc->hdop_x10 = hdop; loc->flags |= CPL_LOC_HAS_HDOP; }
    if (yr >= 2000 && yr <= 2099 && mo >= 1 && mo <= 12 && dy >= 1 && dy <= 31 &&
        hr <= 23 && mn <= 59 && sc <= 59) {
        loc->year = yr; loc->month = mo; loc->day = dy;
        loc->hour = hr; loc->minute = mn; loc->second = sc;
        loc->flags |= CPL_LOC_HAS_UTC;
    }
    if (fix == 4) { loc->alt_m = (int)alt10 * 10; loc->flags |= CPL_LOC_HAS_ALT; }
}
static int loc_same(const struct cpl_location* a, const struct cpl_location* b) {
    return a->lat == b->lat && a->lon == b->lon && a->flags == b->flags &&
           a->alt_m == b->alt_m && a->speed_cm_s == b->speed_cm_s &&
           a->course_cdeg == b->course_cdeg && a->hdop_x10 == b->hdop_x10 &&
           a->year == b->year && a->month == b->month && a->day == b->day &&
           a->hour == b->hour && a->minute == b->minute && a->second == b->second;
}
static int parse_int(const char** p, int* v) {
    const char* s = *p; int neg = 0, any = 0; unsigned u = 0;
    if (*s == '-') { neg = 1; ++s; }
    while (*s >= '0' && *s <= '9') { u = u * 10 + (unsigned)(*s++ - '0'); any = 1; }
    *v = neg ? -(int)u : (int)u; *p = s; return any;
}

static void hmi_on_location(const char* text) {
    const char* p = text; int lat, lon;
    if (!text || !parse_int(&p, &lat) || *p++ != ',' || !parse_int(&p, &lon)) return;
    if (!lat && !lon) return;           /* no position yet (right after a CIC start) */
    if (g_cp_busy && g_cp_busy()) {
        if (g_cp_location) {
            struct cpl_location loc;
            int valid = 0, pos_ok = 0; long at_ms = 0, now = mono_ms();
            unsigned int fix = 0; unsigned char hdop = 0, hdg = 0, pos_hdg = 0;
            short spd = 0, alt10 = 0, pos_spd = 0;
            unsigned short yr = 0; unsigned char mo = 0, dy = 0, hr = 0, mn = 0, sc = 0;
            if (g_gps_mtx_ready) pthread_mutex_lock(g_gps_mtx);
            valid = g_gps_raw.valid;
            if (valid) {
                at_ms = g_gps_raw.at_ms; fix = g_gps_raw.fix; hdop = g_gps_raw.hdop;
                spd = g_gps_raw.spd; hdg = g_gps_raw.hdg; alt10 = g_gps_raw.alt10;
                yr = g_gps_raw.yr; mo = g_gps_raw.mo; dy = g_gps_raw.dy;
                hr = g_gps_raw.hr; mn = g_gps_raw.mn; sc = g_gps_raw.sc;
            }
            pos_ok = g_pos_raw.valid;
            if (pos_ok) { pos_spd = g_pos_raw.spd; pos_hdg = g_pos_raw.hdg; }
            int raw_ok = valid && (unsigned long)(now - at_ms) <= 5000UL;
            gps_fill_loc(&loc, lat, lon,
                         pos_ok, pos_spd, pos_hdg,
                         raw_ok, fix, hdop, spd, hdg, alt10, yr, mo, dy, hr, mn, sc);
            g_loc_sent.onloc_ms = now;
            int dup = g_loc_sent.valid && (unsigned long)(now - g_loc_sent.at_ms) < 250UL &&
                      loc_same(&g_loc_sent.loc, &loc);
            if (!dup) {
                g_loc_sent.valid = 1;
                g_loc_sent.at_ms = now;
                g_loc_sent.loc = loc;
            }
            if (g_gps_mtx_ready) pthread_mutex_unlock(g_gps_mtx);
            if (!dup) g_cp_location(&loc);
        } else if (g_cp_input) {
            g_cp_input(CICPLAY_IN_LOCATION, lat, lon);
        }
    }
}
/* ======================= steering-wheel / panel skip keys -> phone ======================= */
/* AAPlugin's hook (see its notes): HmiMain exports the key proxy classes by name and
 * the plugin replaces entry 8 (the message handler) of their vtables, in HmiMain's
 * writable data (no code is patched):
 *   CPxyControlElementsMFL::CSearchSwitch1   steering-wheel search keys
 *   CPxyCECenterStack::CPushButtonSkip       |<< >>| under the CD/DVD slot
 * While CarPlay's audio (0x80) is the source the keys are CarPlay's alone: the hook decodes the message itself as
 * HmiMain's handler does, without its listeners (key_quiet below), reads the key state with the class getter
 * (1 / 2 = pressed, 0 = released, every state arrives twice; steering wheel: 1 = next, 2 = previous, panel: 1 =
 * previous, 2 = next) and sends it to the phone as airplay_button NEXT / PREVIOUS, down then up on release;
 * duplicates are dropped. On any other source HmiMain's handler runs and the phone gets nothing.
 * Safety: only with a known HmiMain profile, only if the vtable entry still holds
 * HmiMain's own handler and the first 12 bytes of the getter match; installed at a
 * Connect (never at create) and given back when the session ends and in destroy.
 * AAPlugin hooks the same entries (once per boot, at its first Connect, only if the
 * entry holds HmiMain's handler): whichever plugin hooks first has the keys; AAPlugin
 * does not get them in a boot where its first Connect falls inside a CarPlay session. */
typedef int (*MsgHandler)(void*, void*);
typedef void (*KeyGetter)(void*, int*);
static const unsigned long kKeyGetterSig[3] = {0x2f962f86UL, 0x2fe62fc6UL, 0xc70e4f22UL};
struct KeyHook {
    const char* vtable; unsigned long orig, getter; MsgHandler hook;
    unsigned long* slot; const char* tag;
};
static int key_hook_mfl(void*, void*);
static int key_hook_panel(void*, void*);
static KeyHook g_kh[2] = {
    {"_ZTVN22CPxyControlElementsMFL14CSearchSwitch1E", 0x08ba0bb0UL, 0x08ba0b60UL, &key_hook_mfl, 0, "KEY mfl"},
    {"_ZTVN17CPxyCECenterStack15CPushButtonSkipE", 0x08b935dcUL, 0x08b9358cUL, &key_hook_panel, 0, "KEY panel"},
};
static int g_keys_xlat = 0, g_key_held = 0;
/* ---- a key proxy's message without HmiMain's listeners ----
 * HmiMain's handler for a status message (byte msg+8 == 12) is valid(this, 0); decode(msg, this+124[, n]); valid(this,
 * 1); notify(this+80, this); notify(this+112, this) (ptt_scan.h finds the three functions). The listeners behind the
 * two notify calls are what reacts in the car (the cluster's list and its "AUX active" message, BMW's own players,
 * BMW voice control). While CarPlay takes a key the hook calls valid / decode / valid itself and no notify, as
 * mfl_btn_hook does for the voice and telephone keys. A press stays with whoever took it until its release, for each
 * proxy instance (one message reaches several): a key BMW saw go down is BMW's until it comes up, and ours likewise. */
struct QuietInst { const void* self; unsigned char bmw_down, own_down; };
struct KeyQuiet { unsigned long valid, decode, notify; int dec_n; QuietInst inst[4]; };
static QuietInst* key_quiet_inst(KeyQuiet* q, const void* self) {
    for (int i = 0; i < 4; ++i) if (q->inst[i].self == self) return &q->inst[i];
    for (int i = 0; i < 4; ++i) if (!q->inst[i].self) { q->inst[i].self = self; return &q->inst[i]; }
    return 0;                                              /* more instances than expected: HmiMain's */
}
/* This status message is ours to decode, given whether CarPlay would take the key now. */
static int key_quiet_take(KeyQuiet* q, QuietInst* in, int take_now) {
    if (!q->valid || !q->decode || !in || in->bmw_down) return 0;
    return in->own_down || take_now;
}
/* What HmiMain's handler does but the notify calls: 1, or 0 when decode refuses the message (as the handler). */
static int key_quiet_decode(const KeyQuiet* q, void* self, void* msg) {
    typedef void (*Valid)(void*, int);
    typedef int (*Decode3)(void*, void*, int);
    typedef int (*Decode2)(void*, void*);
    ((Valid)q->valid)(self, 0);
    int ok = q->dec_n == PTT_DEC_2ARG ? ((Decode2)q->decode)(msg, (char*)self + 124)
                                      : ((Decode3)q->decode)(msg, (char*)self + 124, q->dec_n);
    if (!ok) return 0;
    ((Valid)q->valid)(self, 1);
    return 1;
}
static void key_quiet_note(QuietInst* in, int ours, int down) {
    if (!in) return;
    in->own_down = (unsigned char)(ours && down);
    in->bmw_down = (unsigned char)(!ours && down);
}
static void key_quiet_reset(KeyQuiet* q) {
    for (int i = 0; i < 4; ++i) { q->inst[i].self = 0; q->inst[i].bmw_down = 0; q->inst[i].own_down = 0; }
}
/* The functions of the handler at h (dec_n as in ptt_scan_dec); none found: valid = 0 and HmiMain's handler runs. */
static void key_quiet_find(KeyQuiet* q, unsigned long h, int dec_n, const char* tag) {
    PttFns f = {0, 0, 0};
    int why = h ? ptt_scan_dec((const unsigned char*)h, PTT_SCAN_BYTES, h, &f, dec_n) : PTT_SCAN_NO_CALLS;
    q->valid = 0; q->decode = 0; q->notify = 0; q->dec_n = dec_n; key_quiet_reset(q);
    if (why == PTT_SCAN_OK) { q->valid = f.valid; q->decode = f.decode; q->notify = f.notify; }
    char t[160]; unsigned n = put_str(t, 0, tag);
    n = put_str(t, n, why == PTT_SCAN_OK ? ": CarPlay's while it is the source, valid " : ": HmiMain's handler always runs, scan");
    if (why == PTT_SCAN_OK) { n = put_hex(t, n, f.valid); n = put_str(t, n, " decode "); n = put_hex(t, n, f.decode); }
    else { n = put_str(t, n, " "); n = put_int(t, n, why); }
    t[n] = 0; clog(t);
}
static KeyQuiet g_kq[2];
/* CarPlay's audio is the source: 0x80 ours and not gone from the connection table. */
static int cp_is_source() {
    return g_cp_input && g_cp_busy && g_cp_busy() && media_held() && !g_ent_gone_ms;
}
static void key_forward(int v) {
    if (!g_cp_input) return;
    int button = v == 1 ? AP_BUTTON_NEXT : v == 2 ? AP_BUTTON_PREVIOUS : -1;
    if (button < 0) {                                      /* released */
        if (v == 0 && g_key_held) { g_cp_input(CICPLAY_IN_BUTTON, g_key_held - 1, 0); g_key_held = 0; }
        return;
    }
    if (button + 1 == g_key_held) return;                  /* repeated state */
    if (g_key_held) g_cp_input(CICPLAY_IN_BUTTON, g_key_held - 1, 0);
    g_cp_input(CICPLAY_IN_BUTTON, button, 1);
    g_key_held = button + 1;
}
/* ---------------- configurable button mappings (CPLSET/buttons.txt) ---------------- */
static CplButtonConfig g_btn_cfg;
static int g_btn_cfg_init = 0;
static int g_btn_loaded = 0;   /* buttons.txt read since the plugin started (buttons_load) */
static const CplButtonConfig* btn_cfg() {
    if (!g_btn_cfg_init) { cpl_buttons_defaults(&g_btn_cfg); g_btn_cfg_init = 1; }
    return &g_btn_cfg;
}
static void btn_cfg_on_err(void*, unsigned line_no, int err, const char* key, const char* val) {
    char b[160]; unsigned n = put_str(b, 0, "[cpl.buttons.bad_line] line ");
    n = put_int(b, n, (int)line_no); n = put_str(b, n, " err="); n = put_int(b, n, err);
    n = put_str(b, n, " "); n = put_str(b, n, key ? key : "");
    if (val && val[0]) { n = put_str(b, n, "="); n = put_str(b, n, val); }
    b[n] = 0; clog(b);
}
static void buttons_load() {
    cpl_buttons_defaults(&g_btn_cfg);
    g_btn_cfg_init = 1;
    g_btn_loaded = 1;
    int fd = open(CPL_BUTTONS_TXT, 0 /* O_RDONLY */, 0);
    if (fd < 0) {
        if (g_logs) clog("buttons: defaults (no " CPL_BUTTONS_TXT ")");
        return;
    }
    static char buf[4096];
    unsigned total = 0;
    while (total + 1 < sizeof buf) {
        int r = read(fd, buf + total, (unsigned)(sizeof buf - 1 - total));
        if (r <= 0) break;
        total += (unsigned)r;
    }
    close(fd);
    buf[total] = 0;
    CplButtonParseStats st;
    cpl_buttons_parse(buf, total, &g_btn_cfg, &st, &btn_cfg_on_err, 0);
    if (g_logs) {
        char b[384]; unsigned n = put_str(b, 0, "buttons: loaded " CPL_BUTTONS_TXT " (applied=");
        n = put_int(b, n, (int)st.applied); n = put_str(b, n, " err="); n = put_int(b, n, (int)st.errors);
        n = put_str(b, n, ")"); b[n] = 0; clog(b);
        n = put_str(b, 0, "buttons:");
        for (int i = 0; i < CPL_BTN_COUNT && n + 28 < sizeof b; ++i) {
            n = put_str(b, n, " "); n = put_str(b, n, cpl_button_name(i));
            n = put_str(b, n, "="); n = put_str(b, n, cpl_action_name(g_btn_cfg.action[i]));
        }
        if (n + 32 < sizeof b) { n = put_str(b, n, " nav_outside="); n = put_str(b, n, cpl_action_name(g_btn_cfg.nav_outside)); }
        b[n] = 0; clog(b);
    }
    if (g_btn_cfg.action[CPL_BTN_MENU] != CPL_ACT_STOCK && !cpl_button_has_cic_home(&g_btn_cfg)) {
        clog("[cpl.buttons.no_cic_home] menu remapped with no button set to cic_home (use OEM exit icon or BACK to leave)");
    }
}
static int btn_action_hid(int act) {
    switch (act) {
    case CPL_ACT_SELECT: return AP_BUTTON_SELECT;
    case CPL_ACT_HOME: return AP_BUTTON_HOME;
    case CPL_ACT_BACK: return AP_BUTTON_BACK;
    case CPL_ACT_SIRI: return AP_BUTTON_SIRI;
    case CPL_ACT_PLAY_PAUSE: return AP_BUTTON_PLAY_PAUSE;
    case CPL_ACT_PLAY: return AP_BUTTON_PLAY;
    case CPL_ACT_PAUSE: return AP_BUTTON_PAUSE;
    case CPL_ACT_NEXT: return AP_BUTTON_NEXT;
    case CPL_ACT_PREV: return AP_BUTTON_PREVIOUS;
    case CPL_ACT_CALL_ACCEPT: return AP_BUTTON_CALL_ACCEPT;
    case CPL_ACT_CALL_END: return AP_BUTTON_CALL_END;
    case CPL_ACT_MUTE: return AP_BUTTON_MUTE;
    default: return -1;
    }
}
static int btn_action_ui(int act) {
    switch (act) {
    case CPL_ACT_MAPS: return CPL_UI_MAPS;
    case CPL_ACT_NOW_PLAYING: return CPL_UI_NOW_PLAYING;
    case CPL_ACT_PHONE: return CPL_UI_PHONE;
    case CPL_ACT_MUSIC: return CPL_UI_MUSIC;
    default: return -1;
    }
}
static void voice_ptt_kick() {
    /* 0x31 from the press on (voice_ptt_wanted); the executor worker may be idle (picture hidden): wake it.
       On the HMI thread (where the executor's jobs run) issue the 0x31 request immediately from the key handler
       rather than waiting in the executor queue, which can be delayed by seconds under heavy SH4 load and cause
       the CIC to grant 0x31 after Siri has already closed the mic. Skip if inside auto_tick (avoid nested dispatch)
       or off the HMI thread (iba_before). */
    long now = mono_ms(); g_v_ptt_at = now ? now : 1;
    static int told_thread = 0;
    int here = g_iba_tid != -1 && pthread_self() == g_iba_tid && !g_in_auto_tick;
    if (!told_thread) {
        told_thread = 1;
        clog_val(here ? "voice key: on the HMI thread, 0x31 is asked from the key handler; thread"
                      : "voice key: not on the HMI thread (or before its first job), 0x31 goes through the executor; thread",
                 (int)pthread_self());
    }
    if (here) voice_tick(g_app, now);
    if (!hmi_post(JOB_VOICE)) clog("voice: Siri key, executor not woken (0x31 waits for the phone's mic)");
}
static void clog_btn_action(const char* src, const char* act_name, const char* edge, int rc) {
    if (!g_logs) return;
    char b[128]; unsigned n = 0;
    if (rc != 0) n = put_str(b, n, "[cpl.buttons.drop] ");
    n = put_str(b, n, "KEY "); n = put_str(b, n, src); n = put_str(b, n, " -> ");
    n = put_str(b, n, act_name);
    if (edge && edge[0]) { n = put_str(b, n, " "); n = put_str(b, n, edge); }
    if (rc != 0) { n = put_str(b, n, " not taken, rc="); n = put_int(b, n, rc); }
    b[n] = 0; clog(b);
}

static void pop_here(const char* who, int act);
static int key_hook(int which, void* self, void* msg) {
    pop_here(which ? "panel key" : "steering-wheel skip key", 0);
    KeyQuiet* q = &g_kq[which];
    int on = btn_cfg()->action[which == 0 ? CPL_BTN_MFL_SKIP : CPL_BTN_PANEL_SKIP] == CPL_ACT_SKIP;
    QuietInst* in = on && *((const unsigned char*)msg + 8) == 12 ? key_quiet_inst(q, self) : 0;
    int ours = key_quiet_take(q, in, cp_is_source());
    int rc = ours ? key_quiet_decode(q, self, msg) : ((MsgHandler)g_kh[which].orig)(self, msg);
    if (!on || (ours && !rc)) return rc;
    int v = -1;
    ((KeyGetter)g_kh[which].getter)(self, &v);
    key_quiet_note(in, ours, v == 1 || v == 2);
    if (g_logs) {
        char t[64]; unsigned n = put_str(t, 0, g_kh[which].tag); n = put_str(t, n, ours ? " (CarPlay's)" : " (BMW's)");
        t[n] = 0; clog_val(t, v);
    }
    if (which == 1 && (v == 1 || v == 2)) v = 3 - v;      /* panel: 1 = previous, 2 = next */
    if (ours) key_forward(v);
    else if (v == 0 && g_key_held) key_forward(0);         /* a press we sent is let go however it ends */
    return rc;
}
static int key_hook_mfl(void* self, void* msg) { return key_hook(0, self, msg); }
static int key_hook_panel(void* self, void* msg) { return key_hook(1, self, msg); }

/* ---- steering wheel with a scroll wheel: mfl_wheel (turn, default list), mfl_wheel_press (push, default play_pause) ---- */
/* mfl_roller.h: the proxies, their values and the checks. F-series wheels have it in place of the search keys. While 0x80
 * (AUX IN) is the source the cluster says "AUX active. Steer. wheel switch controls inactive!", as with any AUX source,
 * but the head unit still gets its messages. Down is next, as in a track list.
 * Turn (mfl_wheel=list): BMW's track list in the cluster, track_list.h; roller_list below.
 * Turn (mfl_wheel=skip, mfl_wheel_inverted=1 swaps the two): one next / previous a flick, while 0x80 is ours and listed, no Siri or call sound is on, and
 * no skip key is held. Push (mfl_wheel_press): a short push is a tap of its action on the release; a media action
 * (play_pause, play, pause, next, prev) is gated as the turn is, any other as on the other steering-wheel buttons
 * (mfl_btn_take). While that gate is open the wheel is CarPlay's alone: the message is decoded without HmiMain's
 * listeners (key_quiet_*), so the cluster does not react; a long push then does nothing. Otherwise HmiMain's handler
 * runs and the phone gets nothing. stock: that half is not hooked. No addresses per build: the handler is the vtable's
 * entry 8 (dlsym), and it and its getter must be the code mfl_roller.h describes, or there is no hook; if ptt_scan
 * does not find its functions, HmiMain's handler always runs first (and the phone still gets the wheel).
 * Where the cluster's list shows our track (ki_install), a turn goes to HmiMain's handler too: it is what opens that list.
 * mfl_wheel=list: a turn moves the mark in the phone's queue there (ki_list_*), a push plays the marked entry. */
static const char* const kRollerVtable[2] = {"_ZTVN22CPxyControlElementsMFL12CRotaryStepsE",
                                             "_ZTVN22CPxyControlElementsMFL12CRotaryPressE"};
static unsigned long* g_rol_slot[2] = {0, 0};
static unsigned long g_rol_orig[2] = {0, 0};       /* kept after restore: a call may still be on its way */
static Roller g_rol;                               /* .bss */
static KeyQuiet g_rol_q[2];
static int g_rol_logged = 0;
static int roller_source_ok() {
    if (g_ring_list || g_calls_shown) return g_cp_input && g_cp_busy && g_cp_busy() && !g_key_held;   /* 2027.1.23: also over the radio */
    return g_cp_input && g_cp_busy && g_cp_busy() && media_held() && g_ent_seen && !g_ent_gone_ms && g_v.st == V_IDLE &&
           !g_key_held;
}
static int ki_hooked();               /* below: the cluster's list */
static int ki_list_ok();
static int ki_turn(int down, unsigned long now);
static int ki_pick(unsigned long now);
static int roller_push_ok();          /* below, beside the other steering-wheel buttons */
static int ki_list_wanted(int push);  /* below: the entertainment list takes the wheel */
static void roller_push_send();
static int tl_source_ok() { return roller_source_ok(); }
#include "track_list.h"
static int hud_drawing();                         /* the cluster arrows show the turn: no text box over them */
#include "cluster_dirs.h"
/* ---- callpop.on (test, 2027.1.23): the wheel list without a turn ----
 * Car test 24: setting the cluster window's update flags while it rings did nothing; BMW opens its list only for a turn
 * of the wheel, on the cluster's thread (CHmiICProcUnit). So: the first time one of our hooks runs on that thread (tl_app()
 * not 0: a turn, a steering-wheel button), one of BMW's timers is set there (as track_list.h does) to run pop_tick every
 * 300 ms. A request (phone button, a call ringing) is then done on that thread: BMW's window that a turn opened is shown
 * again (TLF_SHOW, its number learned after a turn and kept in popwin.txt), or, not learned yet, the listeners of the
 * wheel's proxy get a turn of one step and one back (the value BMW's decode writes, then its two notify calls, as
 * roller_list does): BMW opens its list for that, and ki_send fills it with ours. One try per request. */
static volatile int g_pop_want = 0;                /* set on the HMI thread, done on the cluster thread */
static volatile unsigned long g_pop_at = 0;
static int g_pop_timer = -1;
static int g_pop_win = -1;                         /* -1 not read yet, 0 none */
static void* g_pop_rol = 0;                        /* the cluster thread's proxy of the wheel's turn */
static int g_pop_on() { static int on = -1; if (on < 0) on = file_exists(CPL_CALLPOP_ON); return on; }
static int pop_win() {
    if (g_pop_win < 0) {
        g_pop_win = 0;
        int fd = open(CPL_POPWIN_TXT, 0 /* O_RDONLY */, 0);
        if (fd >= 0) {
            char b[16] = {0}; int n = (int)read(fd, b, sizeof b - 1); close(fd);
            int v = 0; for (int i = 0; i < n && b[i] >= '0' && b[i] <= '9'; ++i) v = v * 10 + (b[i] - '0');
            if (v > 0 && v < 100000) g_pop_win = v;
            clog_val("pop: window from popwin.txt", g_pop_win);
        }
    }
    return g_pop_win;
}
static void pop_learn(int w) {
    if (w <= 0 || w == TL_WINDOW_ID || w == TL_AUX_INFO || w == TL_SOURCE_INFO || w == pop_win()) return;
    g_pop_win = w;
    int fd = open(CPL_POPWIN_TXT, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { char b[16]; unsigned n = put_int(b, 0, w); b[n++] = '\n'; write(fd, b, n); close(fd); }
    clog_val("pop: a turn opened BMW's window, kept in popwin.txt", w);
}
static void pop_turn(void* self, int raw) {
    KeyQuiet* q = &g_rol_q[0];
    *((unsigned char*)self + 124) = (unsigned char)raw;
    ((void (*)(void*, void*))q->notify)((char*)self + 80, self);
    ((void (*)(void*, void*))q->notify)((char*)self + 112, self);
}
/* Cluster thread only. */
static void pop_do(unsigned long app) {
    if (!g_pop_want) return;
    unsigned long now = (unsigned long)mono_ms();
    g_pop_want = 0;
    if (now - g_pop_at > 4000UL) { clog("pop: request too old, dropped"); return; }
    int was = tl_visible(app), w = pop_win();
    if (w && was == w) { clog_val("pop: BMW's window already up", w); return; }
    if (was && was != TL_AUX_INFO && was != TL_SOURCE_INFO && was != TL_WINDOW_ID) { clog_val("pop: another of BMW's windows is up, left", was); return; }
    if (w) {
        ((void (*)(unsigned long, unsigned, unsigned))kTlCode[TLF_SHOW].at)(app, (unsigned)w, TL_SHOW_MS);
        clog_val("pop: BMW's window shown, now on the screen", tl_visible(app));
    } else if (g_pop_rol && g_rol_q[0].notify) {
        pop_turn(g_pop_rol, 128); pop_turn(g_pop_rol, 126);
        int now_w = tl_visible(app);
        clog_val("pop: a turn and back played to BMW, now on the screen", now_w);
        pop_learn(now_w);
    } else clog("pop: nothing learned yet (turn the wheel once)");
}
static void pop_tick(void*, unsigned, unsigned, unsigned short) {
    if (!g_pop_want) return;
    unsigned long app = tl_app();
    if (app) pop_do(app);
}
/* Any of our hooks: on the cluster thread, the timer is set (once). */
static void pop_here(const char* who, int act) {
    static int told = 0;
    if (!g_pop_on() || !g_tl_vt[TLV_UNIT]) return;
    unsigned long app = tl_app();
    if (told < 6) { ++told; char b[96]; unsigned n = put_str(b, 0, "pop: "); n = put_str(b, n, who); n = put_str(b, n, " on the cluster thread"); b[n] = 0; clog_val(b, app != 0); }
    if (!app) return;
    if (g_pop_timer == -1) {
        unsigned long list = tl_list(app);
        if (!list) return;
        void* timers = ((void* (*)(void*))kTlCode[TLF_TIMERS].at)(0);
        g_pop_timer = ((int (*)(void*, void*, unsigned long, int, unsigned, unsigned, unsigned, unsigned))kTlCode[TLF_TIMER_SET].at)(
            timers, (void*)list, (unsigned long)&pop_tick, 0, 300, 300, 0, 0);
        clog_val("pop: BMW's timer set on the cluster thread, id", g_pop_timer);
    }
    if (act) pop_do(app);
}
/* HMI thread: the phone button or a call ringing wants the list up. */
static void pop_request(const char* why) {
    if (!g_pop_on() || !g_tl_vt[TLV_UNIT]) return;
    g_pop_at = (unsigned long)mono_ms(); g_pop_want = 1;
    char b[96]; unsigned n = put_str(b, 0, "pop: asked ("); n = put_str(b, n, why);
    n = put_str(b, n, g_pop_timer == -1 ? "), no timer yet: the next of our hooks on the cluster thread" : ")"); b[n] = 0; clog(b);
}
/* mfl_wheel=list, while CarPlay may have the wheel. Only the cluster thread's proxy counts: a turn opens the list first
 * and goes to BMW's listeners then, a push is BMW's while the list is open and mfl_wheel_press otherwise. BMW's other
 * listeners get nothing, as with mfl_wheel=skip. */
static int roller_list(int push, void* self, void* msg, int* rc) {
    KeyQuiet* q = &g_rol_q[push];
    QuietInst* in = key_quiet_inst(q, self);
    if (!q->notify || !in) return 0;
    unsigned long app = tl_app();
    int bmw = push && app && tl_visible(app) != 0;         /* a menu is open: the push is for it */
    if (!key_quiet_take(q, in, (push ? roller_push_ok() : roller_source_ok()) && !bmw)) {
        *rc = ((MsgHandler)g_rol_orig[push])(self, msg);
        if (push && *rc == 1) key_quiet_note(in, 0, *(const int*)((const char*)self + 124) == 1);
        return 1;
    }
    *rc = key_quiet_decode(q, self, msg);
    if (*rc != 1) return 1;
    unsigned long now = (unsigned long)mono_ms();
    if (push) {
        int raw = *(const int*)((const char*)self + 124);
        key_quiet_note(in, 1, raw == 1);
        if (app && roller_push(&g_rol, self, raw, now) == ROLLER_SHORT_PUSH && roller_push_ok()) roller_push_send();
        return 1;
    }
    if (!app) return 1;
    unsigned raw = *((const unsigned char*)self + 124);
    if (roller_steps(raw)) {
        g_tl_mode = 0;                                     /* the wheel: the song, also over a direction shown */
        int open = tl_open(app);
        tl_log(open ? "turn" : "turn, BMW's", (int)raw);
    }
    ((void (*)(void*, void*))q->notify)((char*)self + 80, self);
    ((void (*)(void*, void*))q->notify)((char*)self + 112, self);
    return 1;
}
static void hud_long_push();          /* below: the cluster arrows on / off */
static int roller_hook(int push, void* self, void* msg) {
    int op = *((const unsigned char*)msg + 8);             /* before the handler: 12 is a status message */
    /* BMW's Bluetooth window (track_list.h), unless the entertainment list can show a queue (ki_track.h): the phone's,
     * or the songs heard since CarPlay began. A push goes to that list while it is up. */
    if (op == 12 && g_tl_vt[TLV_UNIT] && !ki_list_wanted(push)) { int lrc; if (roller_list(push, self, msg, &lrc)) return lrc; }
    int ok = push ? roller_push_ok() : roller_source_ok();
    QuietInst* in = op == 12 ? key_quiet_inst(&g_rol_q[push], self) : 0;
    int loud = !push && ki_hooked();
    int ours = loud ? 0 : key_quiet_take(&g_rol_q[push], in, ok);
    int rc = ours ? key_quiet_decode(&g_rol_q[push], self, msg) : ((MsgHandler)g_rol_orig[push])(self, msg);
    if (op != 12 || rc != 1) return rc;
    const char* val = (const char*)self + 124;
    int raw = push ? *(const int*)val : (int)*(const unsigned char*)val;
    if (!push && loud && g_pop_on() && g_tl_vt[TLV_UNIT]) {   /* callpop.on: what a turn opens, and the proxy to play one to */
        unsigned long app = tl_app();
        if (app) { g_pop_rol = self; pop_learn(tl_visible(app)); }
        pop_here("wheel turn", 1);
    }
    if (push) key_quiet_note(in, ours, raw == 1);
    if (g_rol_q[push].valid && !loud) ok = ours && ok;              /* sent only what BMW did not get, and only while still open */
    unsigned long now = (unsigned long)mono_ms();
    struct cpl_queue queue;
    int down = 0, list = !push && ok && loud && ki_list_ok() && btn_cfg()->action[CPL_BTN_MFL_WHEEL] == CPL_ACT_LIST && (g_song_list || g_calls_shown) && cicplay_queue(&queue);
    if (list) down = roller_list(&g_rol, self, (unsigned)raw, now);
    int act = list ? ROLLER_NONE : push ? roller_push(&g_rol, self, raw, now) : roller_turn(&g_rol, self, (unsigned)raw, now);
    if (!push && !list && btn_cfg()->mfl_wheel_inverted) {
        if (act == ROLLER_NEXT) act = ROLLER_PREVIOUS;
        else if (act == ROLLER_PREVIOUS) act = ROLLER_NEXT;
    }
    if (g_logs && g_rol_logged < 400) {
        char t[128]; unsigned n = put_str(t, 0, push ? "KEY roller push=" : "KEY roller turn="); n = put_int(t, n, raw);
        n = put_str(t, n, " proxy="); n = put_hex(t, n, (unsigned long)self);
        n = put_str(t, n, act == ROLLER_NEXT ? " next" : act == ROLLER_PREVIOUS ? " previous"
                        : act == ROLLER_SHORT_PUSH ? " short push" : act == ROLLER_LONG_PUSH ? " long push" : " -");
        n = put_str(t, n, ours ? " (CarPlay's)" : ok ? " (BMW's too)" : " (BMW's)"); t[n] = 0; clog(t);
        ++g_rol_logged;
    }
    if (down) ki_turn(down, now);
    if (act == ROLLER_LONG_PUSH) {                         /* whoever had it: the cluster arrows on / off, in a session */
        hud_long_push();
        return rc;
    }
    if (!act || !ok) return rc;
    if (push) { if (!ki_pick(now)) roller_push_send(); return rc; }
    int b = act == ROLLER_NEXT ? AP_BUTTON_NEXT : AP_BUTTON_PREVIOUS;
    if (g_cp_input(CICPLAY_IN_BUTTON, b, 1) == 0) g_cp_input(CICPLAY_IN_BUTTON, b, 0);
    return rc;
}
static int roller_hook_turn(void* self, void* msg) { return roller_hook(0, self, msg); }
static int roller_hook_push(void* self, void* msg) { return roller_hook(1, self, msg); }
static void roller_install(void* self) {
    if (btn_cfg()->action[CPL_BTN_MFL_WHEEL] == CPL_ACT_LIST) tl_install(self); else g_tl_vt[TLV_UNIT] = 0;
    for (int k = 0; k < 2; ++k) {
        if (g_rol_slot[k]) continue;
        if (btn_cfg()->action[k ? CPL_BTN_MFL_WHEEL_PRESS : CPL_BTN_MFL_WHEEL] == CPL_ACT_STOCK) {
            clog(k ? "roller push hook disabled by config (stock)" : "roller turn hook disabled by config (stock)");
            continue;
        }
        unsigned long* vt = self ? (unsigned long*)dlsym(self, kRollerVtable[k]) : 0;
        unsigned long* slot = vt ? vt + 8 : 0;             /* vtable symbol + 32 bytes */
        unsigned long h = slot ? *slot : 0;
        int ok = h >= 0x08040000UL + ROLLER_GETTER_BYTES && h < 0x0a000000UL && !(h & 1) &&
                 roller_code_ok((const unsigned short*)h, k);
        if (ok) {
            key_quiet_find(&g_rol_q[k], h, k ? 3 : PTT_DEC_2ARG, k ? "roller push" : "roller turn");
            g_rol_orig[k] = h; g_rol_slot[k] = slot;
            *slot = (unsigned long)(k ? &roller_hook_push : &roller_hook_turn);   /* one aligned store */
        }
        clog_val(k ? "roller push hook" : "roller turn hook", ok ? 1 : (int)h);
    }
    g_rol_logged = 0;
}
/* 2027.1.24: MODE on the steering wheel. Car test 25: MODE with the radio under CarPlay changed no source and reached
 * nothing of ours. HmiMain has two "special function" buttons on the wheel's proxies; which one is MODE is not known, so
 * both are watched: HmiMain's handler always runs first (nothing is taken from BMW), the value it decoded is logged when
 * it changes, and a press (1) with the radio under CarPlay (keeppic.on) asks bg_tick for CarPlay's sound and its music. */
static const char* const kSfVtable[2] = {"_ZTVN22CPxyControlElementsMFL22CSpecialFunctionButtonE",
                                         "_ZTVN22CPxyControlElementsMFL23CSpecialFunctionButton2E"};
static unsigned long* g_sf_slot[2] = {0, 0};
static unsigned long g_sf_orig[2] = {0, 0};
static int g_sf_last[2] = {0, 0};
static int g_sf_logged = 0;
static int sf_hook(int k, void* self, void* msg) {
    int op = *((const unsigned char*)msg + 8);
    int rc = ((MsgHandler)g_sf_orig[k])(self, msg);
    if (op != 12 || rc != 1) return rc;
    int v = *((const unsigned char*)self + 124);
    if (v == g_sf_last[k]) return rc;
    g_sf_last[k] = v;
    if (g_sf_logged < 60) { ++g_sf_logged; clog_val(k ? "KEY special function 2 (MODE?)" : "KEY special function 1 (MODE?)", v); }
    if (v == 1 && g_keeppic && g_foreign) { g_mode_back = 1; g_mode_ms = mono_ms() | 1; }
    return rc;
}
static int sf_hook_1(void* self, void* msg) { return sf_hook(0, self, msg); }
static int sf_hook_2(void* self, void* msg) { return sf_hook(1, self, msg); }
static void sf_install(void* self) {
    for (int k = 0; k < 2; ++k) {
        if (g_sf_slot[k]) continue;
        unsigned long* vt = self ? (unsigned long*)dlsym(self, kSfVtable[k]) : 0;
        unsigned long* slot = vt ? vt + 8 : 0;
        unsigned long h = slot ? *slot : 0;
        int ok = h >= 0x08040000UL && h < 0x0a000000UL && !(h & 1);
        if (ok) { g_sf_orig[k] = h; g_sf_slot[k] = slot; *slot = (unsigned long)(k ? &sf_hook_2 : &sf_hook_1); }
        clog_val(k ? "special function 2 hook (watch only)" : "special function 1 hook (watch only)", ok ? 1 : (int)h);
    }
}
static void sf_restore() {
    for (int k = 0; k < 2; ++k) {
        if (!g_sf_slot[k]) continue;
        if (*g_sf_slot[k] == (unsigned long)(k ? &sf_hook_2 : &sf_hook_1)) *g_sf_slot[k] = g_sf_orig[k];
        g_sf_slot[k] = 0;
    }
}
static void roller_restore() {
    for (int k = 0; k < 2; ++k) {
        if (!g_rol_slot[k]) continue;
        if (*g_rol_slot[k] == (unsigned long)(k ? &roller_hook_push : &roller_hook_turn)) *g_rol_slot[k] = g_rol_orig[k];
        g_rol_slot[k] = 0;
        key_quiet_reset(&g_rol_q[k]);
    }
    g_rol.down = 0;
}

/* ---- CarPlay dark with the car ("Dark mode" page) ---- */
/* dark_mode.h. The car reports every change of both signals to whoever asked to be told (MOST Notification). HmiMain's
 * vehicle proxy does that for CPxyVehicle::CDippedBeam (at +3564) while one of BMW's apps wants controls.headlights;
 * here both are asked the same way, and the place where a value comes in (vtable entry 8) is wrapped: the phone is told at
 * once. The values are also asked for, every 3 s, until a report has come unasked; then every 30 s, in case the
 * subscription is lost. HmiMain adds the day / night function (C31, at +12812) to its proxy only on some car codings,
 * BMW's map (another process) always listens to it: where HmiMain did not, it is added here by HmiMain's own call.
 * Only with a choice other than never, only in the build whose code was read (fingerprints), only on the HMI thread.
 * "Always" needs none of the car's signals: it works in every build. */
static const DarkCode kDarkCode1123B[] = {
    {0x08cc6460UL, 0x3a, 0x983eb645u},    /* the vehicle proxy, 0 if there is none */
    {0x08cc794cUL, 0x78, 0x163c6e6cu},    /* CDippedBeam: ask for the value */
    {0x08cc79e4UL, 0xc2, 0xa56a334bu},    /*              a value comes in: u16 at +124, the beam at +128 */
    {0x08d19ea4UL, 0x12, 0xbfdf614bu},    /* a value is there: int at +100 */
    {0x08d1a228UL, 0x128, 0xed471da6u},   /* ask to be told of changes (vtable entry 15) */
    {0x08cced9cUL, 0x84, 0x00dfd11du},    /* CDayNight_ChangeOver: a value comes in, at +124 */
    {0x08d19d40UL, 0x16, 0x6c3f4727u},    /* add a function to a proxy, through its vtable entry 5: */
    {0x08d190d8UL, 0x56, 0x7cdc3760u},
    {0x08d1e904UL, 0x2a, 0x8bc69e75u},    /* message: make */
    {0x08d1a3a8UL, 0xc2, 0xa4112d55u},    /*          address, with its operation */
    {0x08d1a490UL, 0xa6, 0xe98ef3e2u},    /*          send */
    {0x0820cac0UL, 0x14, 0xed2848d2u},    /*          end */
};
/* The same functions in B1107-501-1123S, found by the same fingerprints (same length, same code); the offsets of both signals
 * and their vtables (entries 5, 8, 15) were checked in its CPxyVehicle constructor, 0x08cc5a28. */
static const DarkCode kDarkCode1123S[] = {
    {0x08cc76f0UL, 0x3a, 0x983eb645u},
    {0x08cc8bdcUL, 0x78, 0x163c6e6cu},
    {0x08cc8c74UL, 0xc2, 0xa56a334bu},
    {0x08d1b26cUL, 0x12, 0xbfdf614bu},
    {0x08d1b5f0UL, 0x128, 0xed471da6u},
    {0x08cd002cUL, 0x84, 0x00dfd11du},
    {0x08d1b108UL, 0x16, 0x6c3f4727u},
    {0x08d1a4a0UL, 0x56, 0x7cdc3760u},
    {0x08d1fcccUL, 0x2a, 0x8bc69e75u},
    {0x08d1b770UL, 0xc2, 0xa4112d55u},
    {0x08d1b858UL, 0xa6, 0xe98ef3e2u},
    {0x0820cc80UL, 0x14, 0xed2848d2u},
};
static const DarkCode* g_dark_code = 0;
enum { DARK_BEAM = 3564, DARK_DAY = 12812, DARK_DAY_FN = 0xc31, DARK_READ_MS = 1000, DARK_ASK_MS = 3000, DARK_ASK_RARE_MS = 30000,
       DARK_ANSWER_MS = 1500, DARK_DAY_WAIT_MS = 6000 };
typedef int (*DarkIn)(void*, void*);
struct DarkSignal {
    int at, value_at;                                      /* in the proxy; the value in the signal */
    const char* name;
    unsigned long vptr;
    unsigned long* slot; DarkIn orig;                      /* orig is kept after restore */
    int raw, last, pushed, refused;                        /* raw: -1 no value, -2 not read yet; last: the last usable one */
    long ask;
    char* told;                                            /* the object we asked to be told of */
};
static DarkSignal g_dark_s[2] = {{DARK_BEAM, 128, "dark mode: dipped beam (0 off, -1 no value yet)", 0, 0, 0, -2, -1, 0, 0, 0, 0},
                                 {DARK_DAY, 124, "dark mode: day / night (1 day, 2 night, -1 no value yet)", 0, 0, 0, -2, -1, 0, 0, 0, 0}};
static int g_dark_ok = 0, g_dark_why = -1, g_dark = -1, g_dark_mode = DARK_NEVER;
static int g_dark_told = 0;                                /* this session began with a look the phone can change */
static int g_dark_day_gone = 0;                            /* no day / night from this car: the beam has to do */
static unsigned long g_dark_vptr = 0;
static long g_dark_read = 0, g_dark_since = 0;
static void dark_log(int why) {
    static const char* const t[] = {"dark mode: reading the car's signals", "dark mode: no vehicle proxy", "dark mode: vehicle proxy not connected",
                                    "dark mode: dipped beam not recognised"};
    if (why == g_dark_why) return;
    g_dark_why = why; clog(t[why]);
}
/* The line on the page: what the car says now, or that the choice has to wait. */
static void dark_line() {
    if (!g_dark_told) { ui(g_app, MODEL_DARK_LINE, g_dark_mode == DARK_NEVER ? "" : CPL_MSG_DARK_NEXT); return; }
    int b = dark_by_beam(g_dark_s[0].last), d = dark_by_day(g_dark_s[1].last);
    char t[96]; unsigned n = put_str(t, 0, CPL_MSG_DARK_BEAM);
    n = put_str(t, n, b < 0 ? CPL_MSG_DARK_UNKNOWN : b ? CPL_MSG_SET_ON : CPL_MSG_SET_OFF);
    n = put_str(t, n, CPL_MSG_DARK_DAY);
    n = put_str(t, n, d < 0 ? CPL_MSG_DARK_UNKNOWN : d ? CPL_MSG_DARK_IS_NIGHT : CPL_MSG_DARK_IS_DAY);
    t[n] = 0; ui(g_app, MODEL_DARK_LINE, t);
}
static void dark_decide() {
    int v = dark_want(g_dark_mode, g_dark_s[0].last, g_dark_s[1].last, g_dark_day_gone);
    if (v < 0 || v == g_dark) return;
    g_dark = v; cicplay_night(v); clog_val("dark mode: CarPlay dark", v);
}
static void dark_take(int k, char* sig) {
    DarkSignal& s = g_dark_s[k];
    int raw = ((int (*)(void*))g_dark_code[3].at)(sig) ? *(int*)(sig + s.value_at) : -1;
    if (raw == s.raw) return;
    s.raw = raw; clog_val(s.name, raw);
    if ((k ? dark_by_day(raw) : dark_by_beam(raw)) < 0) return;    /* says nothing: the last one stays */
    s.last = raw;
    dark_line(); dark_decide();
}
static int dark_in(int k, void* self, void* msg) {
    DarkSignal& s = g_dark_s[k];
    int op = *((const unsigned char*)msg + 8), rc = s.orig(self, msg);
    if (!g_dark_ok) return rc;
    if (op != 12) { if (!s.refused) { s.refused = 1; clog(s.name); clog_val("  the car answered with operation", op); } return rc; }
    long now = mono_ms();
    if (!s.pushed && s.told && s.ask && now - s.ask > DARK_ANSWER_MS) {
        s.pushed = 1; clog(s.name); clog("  the car reports changes by itself");
    }
    dark_take(k, (char*)self);
    return rc;
}
static int dark_in_beam(void* self, void* msg) { return dark_in(0, self, msg); }
static int dark_in_day(void* self, void* msg) { return dark_in(1, self, msg); }
static void dark_ask(int k, char* sig) {
    if (!k) { ((int (*)(void*, unsigned))g_dark_code[1].at)(sig, 0); return; }
    unsigned long m[16] = {0};                             /* as CDippedBeam's, without its parameter: C31 has none */
    ((void (*)(void*, int))g_dark_code[8].at)(m, -1);
    if (((int (*)(void*, void*, int))g_dark_code[9].at)(sig, m, 1)) ((int (*)(void*, void*))g_dark_code[10].at)(sig, m);
    ((void (*)(void*))g_dark_code[11].at)(m);
}
/* 1 if the signal is there and is looked after. */
static int dark_signal(int k, char* p, long now) {
    DarkSignal& s = g_dark_s[k];
    char* sig = p + s.at;
    if (*(unsigned long*)sig != s.vptr) { s.told = 0; return 0; }
    if (k && !*(char**)(sig + 20)) {
        ((void (*)(void*, void*, unsigned))g_dark_code[6].at)(sig, p, DARK_DAY_FN);
        clog_val("dark mode: day / night added to HmiMain's vehicle proxy", *(char**)(sig + 20) == p);
    }
    if (*(char**)(sig + 20) != p) { s.told = 0; return 0; }
    if (s.told != sig) { s.told = sig; s.pushed = 0; ((int (*)(void*))g_dark_code[4].at)(sig); }
    dark_take(k, sig);
    if (!s.ask || now - s.ask >= (s.pushed || s.refused ? DARK_ASK_RARE_MS : DARK_ASK_MS)) {
        s.ask = now ? now : 1;
        dark_ask(k, sig);
    }
    return 1;
}
static void dark_tick(long now) {
    if (!g_dark_ok || (g_dark_read && now - g_dark_read < DARK_READ_MS)) return;
    g_dark_read = now ? now : 1;
    char* p = (char*)((void* (*)(int))g_dark_code[0].at)(0);
    int why = !p || *(unsigned long*)p != g_dark_vptr ? 1 : *(int*)(p + 88) != 2 || !*(void**)(p + 52) ? 2 : 0;
    if (why) { g_dark_s[0].told = g_dark_s[1].told = 0; g_dark_since = 0; dark_log(why); return; }
    dark_log(dark_signal(0, p, now) ? 0 : 3);
    dark_signal(1, p, now);
    if (!g_dark_since) g_dark_since = g_dark_read;
    if (!g_dark_day_gone && g_dark_s[1].last < 0 && now - g_dark_since >= DARK_DAY_WAIT_MS) {
        g_dark_day_gone = 1; clog("dark mode: the car does not say day or night: at night = with the lights on");
        dark_decide();
    }
}
static void dark_install(void* self) {
    g_dark_why = -1; g_dark_ok = 0; g_dark_read = g_dark_since = 0; g_dark = -1; g_dark_day_gone = 0;
    for (int k = 0; k < 2; ++k) {
        DarkSignal& s = g_dark_s[k];
        s.raw = -2; s.last = -1; s.pushed = s.refused = 0; s.ask = 0; s.told = 0;
    }
    char t[16]; int f = open(CPL_DARK_TXT, 0), n = f < 0 ? 0 : read(f, t, sizeof t);
    if (f >= 0) close(f);
    g_dark_mode = dark_mode_of(t, n);
    g_dark_told = g_dark_mode != DARK_NEVER;
    if (!g_dark_told) { clog("dark mode: never"); return; }
    clog_val("dark mode: chosen (1 with the lights, 2 at night, 3 always)", g_dark_mode);
    dark_decide();                                         /* always: at once, without the car */
    g_dark_code = !g_iba_profile ? 0 : str_eq(g_iba_profile->name, "B1107-501-1123B (F10 1107)") ? kDarkCode1123B :
                  str_eq(g_iba_profile->name, "B1107-501-1123S (F30 Rev 76617)") ? kDarkCode1123S : 0;
    if (!self || !g_dark_code) { clog("dark mode: the car's signals not read in this HmiMain"); return; }
    unsigned long* vt = (unsigned long*)dlsym(self, "_ZTV11CPxyVehicle");
    unsigned long* st[2] = {(unsigned long*)dlsym(self, "_ZTVN11CPxyVehicle11CDippedBeamE"),
                            (unsigned long*)dlsym(self, "_ZTVN11CPxyVehicle20CDayNight_ChangeOverE")};
    static const int in[2] = {2, 5};                       /* g_dark_code: where each one's value comes in */
    static const DarkIn hook[2] = {&dark_in_beam, &dark_in_day};
    int ok = vt && st[0] && st[1];
    for (int k = 0; ok && k < 2; ++k)
        ok = (g_dark_s[k].slot || st[k][8] == g_dark_code[in[k]].at) && st[k][15] == g_dark_code[4].at && st[k][5] == g_dark_code[7].at;
    for (unsigned i = 0; ok && i < IBA_N(kDarkCode1123B); ++i)
        ok = dark_fnv((const unsigned char*)g_dark_code[i].at, g_dark_code[i].bytes) == g_dark_code[i].fnv;
    if (ok) {
        g_dark_vptr = (unsigned long)(vt + 2);
        for (int k = 0; k < 2; ++k) {
            DarkSignal& s = g_dark_s[k];
            s.vptr = (unsigned long)(st[k] + 2);
            if (!s.slot) { s.orig = (DarkIn)st[k][8]; s.slot = st[k] + 8; *s.slot = (unsigned long)hook[k]; }
        }
    }
    g_dark_ok = ok;
    clog_val("dark mode ready", ok);
}
static void dark_restore() {
    static const DarkIn hook[2] = {&dark_in_beam, &dark_in_day};
    g_dark_ok = 0; g_dark_told = 0;
    for (int k = 0; k < 2; ++k) {
        DarkSignal& s = g_dark_s[k];
        if (s.slot && *s.slot == (unsigned long)hook[k]) *s.slot = (unsigned long)s.orig;
        s.slot = 0;
    }
}
/* The page was opened or a choice was made. Without a session, and in one that began with never (the phone was not offered a
 * dark look): dark_install() reads the choice at the next Connect. */
static void hmi_on_dark(void*, int mode) {
    int changed = mode != g_dark_mode;
    g_dark_mode = mode;
    if (changed && g_dark_told) dark_decide();
    dark_line();
}

/* ---- live car data recorder (livedata.on, live_data.h) ---- */
/* While the recorder above runs in live mode: once, every value of HmiMain's vehicle proxy is written down with its function
 * number, and the ones marked in kLiveName are asked to report changes, with the same call dark mode uses (the property's
 * vtable entry 15, which must be that call). Nothing else is sent; what comes back is summed per function, once a minute.
 * Only in a build where dark mode's code is the known one (its fingerprints), only on the HMI thread. */
enum { LIVE_ASK_AGAIN_MS = 60000, LIVE_LINES = 2500 };
static LiveSum g_live[LIVE_FNS]; static unsigned g_live_used = 0, g_live_full = 0;
static int g_live_state = 0;                     /* 0 not yet, 1 listed and asked, -1 off */
static long g_live_asked = 0; static int g_live_lines = 0, g_live_again = 0;
static void live_line(const char* b) { if (!g_cr_quiet && g_live_lines < LIVE_LINES) { ++g_live_lines; clog(b); } }
/* Car test 15 additions: the bytes of every answer that is not a status (op 12), each message of a few rare values in full,
 * and each hard brake, acceleration or corner as one line (peak, how long, the speed then). */
enum { LIVE_EVENT_ON = 2000, LIVE_EVENT_OFF = 1000, LIVE_WATCH_LINES = 600 };
struct LiveAxis { unsigned short fn; const char* name; int on; int peak; long since; };
static LiveAxis g_live_axis[] = {
    {0x622, "brake/accelerate", 0, 0, 0}, {0x623, "corner", 0, 0, 0}, {0x624, "turn rate", 0, 0, 0},
};
static unsigned g_live_speed = 0;                /* last 0x621 word: 1/64 km/h */
static int g_live_watch = 0;
static int live_watched(unsigned fn) {
    return fn == 0xc01 || fn == 0x22e || fn == 0x22b || fn == 0x228 || fn == 0x229 || fn == 0x626 || fn == 0x200
        || fn == 0x201 || fn == 0x206 || fn == 0x207 || fn == 0x20a || fn == 0x20b || fn == 0xc02 || fn == 0xc09
        || fn == 0x250 || fn == 0xcba;
}
static unsigned live_put_bytes(char* b, unsigned n, const CrNote* c) {
    unsigned k, m = c->n < c->len ? c->n : c->len; if (m > 16) m = 16;
    for (k = 0; k < m; ++k) n = cw_put(b, n, k ? " " : "", c->data[k], 2);
    return n;
}
/* The status page (cp_carstatus): this drive's top speed and hardest braking, acceleration and cornering. A peak counts
 * only when two samples in a row reach it (one bump is not a corner). 0x621: 1/64 km/h; 0x622/0x623: 32768 at rest,
 * 0.002 m/s2 a step (car test 15: braking -2570 = 0.52 g). */
static void car_peak(int what, int v, int* best) {
    if (v <= *best) return;
    *best = v;
    if (g_cp_car) g_cp_car(what, v);
}
static void live_peaks(const CrNote* c, unsigned m) {
    static int prev[3] = {-1, 0, 0}, best[4] = {-1, -1, -1, -1};
    if (m < 2) return;
    int w = (int)live_u16(c->data, m, 0);
    if (c->fn == 0x621) {
        int kmh = w / 64, both = prev[0] < 0 ? -1 : kmh < prev[0] ? kmh : prev[0];
        prev[0] = kmh; if (both >= 0 && both < 400) car_peak(CP_CAR_TOP_SPEED, both, &best[0]);
    } else if (c->fn == 0x622 || c->fn == 0x623) {
        int k = c->fn == 0x622 ? 1 : 2, d = w - 32768, p = prev[k];
        prev[k] = d;
        int both = (d > 0) == (p > 0) ? ((d < 0 ? -d : d) < (p < 0 ? -p : p) ? d : p) : 0;   /* the smaller, same sign */
        int cg = (both < 0 ? -both : both) * 200 / 9807;                                    /* 1/100 g */
        if (cg > 300) return;
        if (k == 2) car_peak(CP_CAR_G_CORNER, cg, &best[3]);
        else if (both < 0) car_peak(CP_CAR_G_BRAKE, cg, &best[1]);
        else car_peak(CP_CAR_G_ACCEL, cg, &best[2]);
    }
}
static void live_axis(const CrNote* c) {
    unsigned m = c->n < c->len ? c->n : c->len;
    if (c->op == 12 && (c->fn == 0x621 || c->fn == 0x622 || c->fn == 0x623)) live_peaks(c, m);
    if (c->fn == 0x621 && m >= 2) { g_live_speed = live_u16(c->data, m, 0); return; }
    for (unsigned i = 0; i < sizeof g_live_axis / sizeof g_live_axis[0]; ++i) {
        LiveAxis* a = &g_live_axis[i];
        if (a->fn != c->fn || m < 2) continue;
        int d = (int)live_u16(c->data, m, 0) - 32768, ad = d < 0 ? -d : d;
        if (!a->on) {
            if (ad >= LIVE_EVENT_ON) { a->on = 1; a->peak = d; a->since = mono_ms(); }
        } else {
            if (ad > (a->peak < 0 ? -a->peak : a->peak)) a->peak = d;
            if (ad < LIVE_EVENT_OFF) {
                a->on = 0; char b[160]; unsigned n = put_str(b, 0, "LIVE: event "); n = put_str(b, n, a->name);
                n = cw_put(b, n, " fn 0x", a->fn, 3); n = put_str(b, n, " peak "); n = put_int(b, n, a->peak);
                n = put_str(b, n, " lasted "); n = put_int(b, n, (int)(mono_ms() - a->since));
                n = put_str(b, n, " ms, speed 0x621="); n = put_int(b, n, (int)g_live_speed); b[n] = 0; live_line(b);
            }
        }
    }
}
static void live_in(const CrNote* c) {
    if (c->fn == 0xffff) return;
    if (!live_take(g_live, &g_live_used, c->fn, c->data, c->n < c->len ? c->n : c->len)) ++g_live_full;
    live_axis(c);
    if (c->op != 12) {                           /* an error or another answer: a line each with its bytes, a few */
        static int told = 0;
        if (told < 80) {
            ++told; char b[160]; unsigned n = put_str(b, 0, "LIVE: answer fn 0x"); n = cw_put(b, n, "", c->fn, 3);
            n = cw_put(b, n, " op ", c->op, 1); n = cw_put(b, n, " len ", c->len, 2); n = put_str(b, n, ": ");
            n = live_put_bytes(b, n, c); b[n] = 0; live_line(b);
        }
    } else if (live_watched(c->fn) && g_live_watch < LIVE_WATCH_LINES) {
        static unsigned short last_fn[16]; static unsigned char last[16][16]; static unsigned char last_n[16]; static int used = 0;
        unsigned m = c->n < c->len ? c->n : c->len; if (m > 16) m = 16;
        int i; for (i = 0; i < used && last_fn[i] != c->fn; ++i) ;
        if (i == used) { if (used >= 16) return; last_fn[used++] = c->fn; last_n[i] = 0xff; }
        unsigned k; int same = last_n[i] == m;
        for (k = 0; same && k < m; ++k) same = last[i][k] == c->data[k];
        if (same) return;                        /* only when it changed */
        last_n[i] = (unsigned char)m; for (k = 0; k < m; ++k) last[i][k] = c->data[k];
        ++g_live_watch; char b[160]; unsigned n = put_str(b, 0, "LIVE: value fn 0x"); n = cw_put(b, n, "", c->fn, 3);
        n = put_str(b, n, ": "); n = live_put_bytes(b, n, c); b[n] = 0; live_line(b);
    }
}
static void live_summary() {
    char b[200]; unsigned n;
    for (unsigned i = 0; i < g_live_used; ++i) {
        LiveSum* s = &g_live[i];
        if (s->n == s->told) continue;
        n = put_str(b, 0, "LIVE: fn 0x"); n = cw_put(b, n, "", s->fn, 3);
        n = put_str(b, n, " came "); n = put_int(b, n, (int)(s->n - s->told)); n = put_str(b, n, " (all ");
        n = put_int(b, n, (int)s->n); n = put_str(b, n, ", changed "); n = put_int(b, n, (int)s->changes);
        n = cw_put(b, n, ") len ", s->len, 2); n = put_str(b, n, " first");
        for (unsigned k = 0; k < LIVE_BYTES && k < s->len; ++k) n = cw_put(b, n, k & 1 ? "" : " ", s->first[k], 2);
        n = put_str(b, n, " last");
        for (unsigned k = 0; k < LIVE_BYTES && k < s->len; ++k) n = cw_put(b, n, k & 1 ? "" : " ", s->last[k], 2);
        n = put_str(b, n, " word1 "); n = put_int(b, n, (int)s->w0min); n = put_str(b, n, ".."); n = put_int(b, n, (int)s->w0max);
        if (s->len >= 4) { n = put_str(b, n, " word2 "); n = put_int(b, n, (int)s->w1min); n = put_str(b, n, ".."); n = put_int(b, n, (int)s->w1max); }
        b[n] = 0; live_line(b);
        s->told = s->n;
    }
    if (g_live_full) { clog_val("LIVE: functions not summed (table full)", (int)g_live_full); g_live_full = 0; }
}
/* The values of the proxy p: listed (list) and/or asked for (ask). Returns how many were asked. A row is used only if its
 * vtable is its class's; an asked value HmiMain did not add is added with its number from kLive (dark mode's call), once. */
static int live_walk(char* p, int list, int ask, void* self) {
    enum { N = sizeof kLive / sizeof kLive[0] };
    static unsigned long vptr[N]; static unsigned char added_here[N]; static int have = 0;
    if (!have) {
        for (unsigned i = 0; i < N; ++i) {
            const char* c = kLive[i].cls; char sym[96]; unsigned len = 0, n;
            for (const char* q = c; *q; ++q) ++len;
            n = put_str(sym, 0, "_ZTVN11CPxyVehicle"); n = put_int(sym, n, (int)len); n = put_str(sym, n, c); n = put_str(sym, n, "E"); sym[n] = 0;
            unsigned long v = self ? (unsigned long)dlsym(self, sym) : 0;
            vptr[i] = v ? v + 8 : 0;
        }
        have = 1;
    }
    int asked = 0;
    for (unsigned i = 0; i < N; ++i) {
        const LiveValue& L = kLive[i];
        char* sig = p + L.at; char b[160]; unsigned n;
        if (!vptr[i] || *(unsigned long*)sig != vptr[i]) {
            if (list) { n = put_str(b, 0, "LIVE: +"); n = put_int(b, n, L.at); n = put_str(b, n, " is not "); n = put_str(b, n, L.cls); b[n] = 0; live_line(b); }
            continue;
        }
        int by_hmi = *(char**)(sig + 20) == p, rc = -9;
        if (ask && L.asked && !by_hmi && !added_here[i] && !*(char**)(sig + 20)) {
            ((void (*)(void*, void*, unsigned))g_dark_code[6].at)(sig, p, L.fn);
            added_here[i] = 1;
        }
        int added = *(char**)(sig + 20) == p, fn = added ? *(unsigned short*)(sig + 28) : -1;
        int callable = ((unsigned long*)(vptr[i] - 8))[15] == g_dark_code[4].at;
        if (ask && L.asked && added && fn == L.fn && callable) { rc = ((int (*)(void*))g_dark_code[4].at)(sig); ++asked; }
        if (!list) continue;
        n = put_str(b, 0, "LIVE: "); n = put_str(b, n, L.cls + 1); n = cw_put(b, n, " fn 0x", L.fn, 3);
        n = put_str(b, n, by_hmi ? " (HmiMain's)" : added_here[i] ? (added ? " (added by us)" : " (could not be added)") : " (not added)");
        if (added && fn != L.fn) n = cw_put(b, n, " but has 0x", (unsigned)fn, 3);
        if (L.asked) { if (rc == -9) n = put_str(b, n, callable ? " not asked" : " not asked (other code)"); else { n = put_str(b, n, " asked, rc "); n = put_int(b, n, rc); } }
        b[n] = 0; live_line(b);
    }
    return asked;
}
/* HMI thread, every tick. */
static void live_tick(long now) {
    if (g_live_state < 0 || !g_cr_live || g_cr_state != 1 || pthread_self() != g_iba_tid) return;
    if (!g_live_state) {
        const DarkCode* code = !g_iba_profile ? 0 : str_eq(g_iba_profile->name, "B1107-501-1123B (F10 1107)") ? kDarkCode1123B :
                               str_eq(g_iba_profile->name, "B1107-501-1123S (F30 Rev 76617)") ? kDarkCode1123S : 0;
        int ok = code != 0;
        for (unsigned i = 0; ok && i < IBA_N(kDarkCode1123B); ++i) ok = dark_fnv((const unsigned char*)code[i].at, code[i].bytes) == code[i].fnv;
        if (!ok || (g_dark_code && g_dark_code != code)) { clog("LIVE: off, HmiMain's vehicle code is not the known one"); g_live_state = -1; return; }
        g_dark_code = code;
        char* p = (char*)((void* (*)(int))code[0].at)(0);
        if (!p) return;                                    /* again at the next tick */
        void* self = dlopen(0, 2);
        clog_val("LIVE: values asked for", live_walk(p, 1, 1, self));
        g_live_state = 1; g_live_asked = now;
        return;
    }
    if (g_live_again < 3 && (unsigned long)(now - g_live_asked) >= (unsigned long)LIVE_ASK_AGAIN_MS) {
        char* p = (char*)((void* (*)(int))g_dark_code[0].at)(0);
        g_live_asked = now; ++g_live_again;
        if (p) clog_val("LIVE: asked again", live_walk(p, 0, 1, 0));
    }
}

/* ---- the track in the instrument cluster's entertainment list ---- */
/* ki_track.h. KIListContent's send (vtable entry 18) is wrapped: while CarPlay's 0x80 is the source and the list is
 * HmiMain's "AUX active" one, its first rows are sent with our title and artist. Only the rows' text pointers change,
 * and only during HmiMain's own call; HmiMain's list, its rows, focus and closing stay as they are. A new title while
 * that list is up: HmiMain is told to send the list again (its own "needs update" flags, which also give it a new
 * list number). In every HmiMain that has the code this was read from (ki_code_ok: found from the vtable, compared by
 * fingerprint); the queue as a list where the code that sends the list's position and style is the code that was read
 * too, and those two are found beside the content in the car's memory (ki_list_here). */
typedef int (*KiSend)(void*, unsigned, unsigned, unsigned);
enum { KI_LIST_UP_MS = 10000, KI_CONTENT_AT = 1016 };     /* KI_CONTENT_AT: the content in the device, B1107-501-1123B */
static unsigned long* g_ki_slot = 0;
static KiSend g_ki_orig = 0;                       /* kept after restore */
static int* g_ki_needs = 0; static int* g_ki_vis = 0; static void** g_ki_dev = 0;
static unsigned g_ki_shown = 0;                    /* now playing's number in the list on the cluster, 0 none */
static unsigned long g_ki_ms = 0;
static int g_ki_logged = 0;
static KiList g_ki_list;                           /* mfl_wheel=list */
static int g_ki_listed = 0;                        /* what is on the cluster is the queue */
static int g_ki_list_ok = 0;                       /* the queue can be shown, as far as is known */
static unsigned long g_ki_vptr[3];                 /* what a content, position and info object begins with */
static int g_ki_1123b = 0;                         /* the build all of this was read in: where the three are is known */
static char* g_ki_content = 0;                     /* the content object beside which position and info were found */
static int ki_source_ok() {
    /* 2027.1.23: a ringing call or the recent calls need only the session (also with the radio playing under CarPlay) */
    if (g_ring_list || g_calls_shown) return g_cp_busy && g_cp_busy();
    return g_cp_busy && g_cp_busy() && media_held() && g_ent_seen && !g_ent_gone_ms && g_v.st == V_IDLE;
}
/* The queue in BMW's own look (ki_track.h): our rows for this one call; position and info, which HmiMain sends right after the
 * content in the same update, stay as we set them and are put back when the next update begins, unless HmiMain has set them
 * anew by then. */
static int g_ki_first = -1; static unsigned g_ki_rows_fnv = 0;
static struct { int on; unsigned short was[3], ours[3]; int style; KiChar* hdr_was; KiChar* hdr_ours; int fmt_on, fmt_was, fmt_ours; } g_ki_kept;
static KiText g_ki_hdr;                            /* 2027.1.23: the list's top line while it rings (the caller) or for the recent calls */
static unsigned short* ki_position() { return (unsigned short*)(g_ki_content + KI_TO_POSITION + 58); }
static int* ki_style() { return (int*)(g_ki_content + KI_TO_INFO + 80); }
static int* ki_format() { return (int*)(g_ki_content + KI_TO_INFO + 60); }
enum { KI_PHONE_FORMAT = 8 };                      /* KIListInfo +60: the cluster's list with the handset on top (Look 9, car test 30) */
static int look_on() { return g_look_test && g_calls_shown && !g_ring_list; }
/* The AUX list is being sent from self: are its position and info where they were read? Asked once; a car where they are
 * not has no list from then on (the wheel skips). */
static int ki_list_here(char* self) {
    if (!g_ki_list_ok) return 0;
    if (self == g_ki_content) return 1;
    int how = ki_parts_ok(self, g_ki_vptr) ? 1 : g_ki_1123b && g_ki_dev && *g_ki_dev && self - KI_CONTENT_AT == (char*)*g_ki_dev ? 2 : 0;
    clog_val("cluster list: position and style (0 not found: no list, 1 by vtables, 2 by addresses)", how);
    if (how) g_ki_content = self; else g_ki_list_ok = 0;
    return how != 0;
}
static void ki_put_back() {
    if (g_ki_kept.hdr_ours && g_ki_content) {           /* only if HmiMain has not put a text of its own there meanwhile */
        KiChar** h = (KiChar**)(g_ki_content + KI_TO_INFO + 72);
        if (*h == g_ki_kept.hdr_ours) *h = g_ki_kept.hdr_was;
    }
    g_ki_kept.hdr_ours = 0;
    if (g_ki_kept.fmt_on && g_ki_content && *ki_format() == g_ki_kept.fmt_ours) *ki_format() = g_ki_kept.fmt_was;
    g_ki_kept.fmt_on = 0;
    if (!g_ki_kept.on || !g_ki_content) { g_ki_kept.on = 0; return; }
    unsigned short* p = ki_position();
    if (p[0] == g_ki_kept.ours[0] && p[1] == g_ki_kept.ours[1] && p[2] == g_ki_kept.ours[2]) {
        for (int i = 0; i < 3; ++i) p[i] = g_ki_kept.was[i];
        if (*ki_style() == KI_STYLE) *ki_style() = g_ki_kept.style;
    }
    g_ki_kept.on = 0;
}
/* Fills rows and texts; returns how many. *fnv changes when one of them does. */
/* The list's entries: 0 is a back arrow (a row of BMW's own kind: type 3, symbol 1, no text, as its lists have), then the
 * queue: entry v is the queue's v - 1. Pushed on the arrow, the list closes. */
/* 1: entry 0 is the back row. Not with the recent calls: that list goes by itself after a few seconds (owner). */
static int ki_back() { return !g_calls_shown; }
static int ki_fill(KiRow* row, KiText* text, const struct cpl_queue* q, int first, unsigned* fnv) {
    int back = ki_back();
    int count = q->count + back;
    int n = count - first < KI_ROWS ? count - first : KI_ROWS;
    *fnv = (unsigned)first * 31u + (unsigned)count;
    for (int i = 0; i < n; ++i) {
        if (back && first + i == 0) {                      /* a symbol row (type 3) shows empty in this list: text it is */
            ki_text(&text[i], "<< Back");
            KiRow r = {1, 0, 1, 0, 1, text[i].c, 0};
            row[i] = r;
            *fnv = *fnv * 16777619u ^ 0xbac0u;
            continue;
        }
        char title[128], entry[128];
        cicplay_queue_title(first + i - back, title, sizeof title);
        ki_entry(entry, sizeof entry, first + i - back, title);
        int len = ki_text(&text[i], entry);
        if (!len) { ki_entry(entry, sizeof entry, first + i - back, ""); len = ki_text(&text[i], entry); }   /* only letters the cluster does not have */
        KiRow r = {(unsigned short)(first + i + 1), 0, 1, 0, 1, text[i].c, 0};
        if (g_ring_list && first + i == 0) r.format1 = 1;   /* the caller (in a call with its time): dim, as BMW's own (owner) */
        row[i] = r;
        *fnv = *fnv * 16777619u ^ ki_fnv((const unsigned char*)text[i].c, (unsigned)len * sizeof(KiChar));
    }
    if (n > 0 && look_on()) {                              /* looktest.on: the look's number, not the call, in the first row */
        char b[16] = "Look "; unsigned k = 5; int v = g_look_n + 1;
        if (v >= 10) b[k++] = (char)('0' + v / 10);
        b[k++] = (char)('0' + v % 10); b[k] = 0;
        ki_text(&text[0], b); row[0].text = text[0].c;
        *fnv = *fnv * 16777619u ^ (0x100u + (unsigned)g_look_n);
    }
    return n;
}
static int ki_send_list(void* self, unsigned pos, unsigned dev, unsigned x, const struct cpl_queue* q) {
    static KiText text[KI_ROWS]; static KiRow row[KI_ROWS];
    unsigned char* rows = (unsigned char*)self + 60; KiRow** at = (KiRow**)((char*)self + 64);
    unsigned char rows_was = *rows; KiRow* at_was = *at;
    int back = ki_back();
    g_ki_first = ki_first(g_ki_first, g_ki_list.at, q->count + back);
    int n = ki_fill(row, text, q, g_ki_first, &g_ki_rows_fnv);
    unsigned short* p = ki_position();
    for (int i = 0; i < 3; ++i) g_ki_kept.was[i] = p[i];
    g_ki_kept.ours[0] = (unsigned short)(q->count + back); g_ki_kept.ours[1] = (unsigned short)(q->index >= 0 ? q->index + 1 + back : 0); g_ki_kept.ours[2] = (unsigned short)(g_ki_list.at + 1);
    for (int i = 0; i < 3; ++i) p[i] = g_ki_kept.ours[i];
    g_ki_kept.style = *ki_style(); *ki_style() = KI_STYLE; g_ki_kept.on = 1;
    int fmt = look_on() ? g_look_n : g_calls_shown ? KI_PHONE_FORMAT : -1;
    if (fmt >= 0) {                                        /* car test 30: format 8 is BMW's phone look (the handset on top) */
        g_ki_kept.fmt_was = *ki_format(); g_ki_kept.fmt_ours = fmt; *ki_format() = fmt; g_ki_kept.fmt_on = 1;
    }
    *rows = (unsigned char)n; *at = row;
    int rc = g_ki_orig(self, pos, dev, x);
    if (*at == row) { *rows = rows_was; *at = at_was; }
    if (g_logs && g_ki_logged < 120) {
        ++g_ki_logged;
        char t[160]; unsigned k = put_str(t, 0, "cluster list: ours, entries "); k = put_int(t, k, g_ki_first + 1); k = put_str(t, k, "-"); k = put_int(t, k, g_ki_first + n);
        k = put_str(t, k, " of "); k = put_int(t, k, q->count); k = put_str(t, k, " playing="); k = put_int(t, k, q->index + 1);
        k = put_str(t, k, " marked="); k = put_int(t, k, g_ki_list.at + 1); k = put_str(t, k, " rc="); k = put_int(t, k, rc); t[k] = 0; clog(t);
    }
    return rc;
}
/* 2027.1.19: the look of every list BMW sends to the cluster (to give the call prompt BMW's phone look): the list's format,
 * colour and info words, and each row's type, formats and symbol; never a text. Once per different look, 40 at most. */
static void ki_look(const char* self, unsigned rows, const char* row) {
    static unsigned seen[40]; static int n_seen = 0;
    if (!g_logs || n_seen >= 40 || !ki_parts_ok(self, g_ki_vptr) || !row || rows > KI_MAX_ROWS) return;
    const char* info = self + KI_TO_INFO;
    unsigned h = 2166136261u;
    for (int k = 40; k < 96; k += 4) { h ^= *(const unsigned*)(info + k); h *= 16777619u; }
    for (unsigned i = 0; i < rows; ++i) {
        const unsigned long* r = (const unsigned long*)(row + KI_ROW_BYTES * i);
        h ^= (unsigned)(r[1] << 16 ^ r[2] << 8 ^ r[3] << 4 ^ r[5]); h *= 16777619u;
    }
    for (int i = 0; i < n_seen; ++i) if (seen[i] == h) return;
    seen[n_seen++] = h;
    char b[300]; unsigned n = put_str(b, 0, "cluster look: rows "); n = put_int(b, n, (int)rows);
    n = put_str(b, n, g_ring_list ? " (ringing)" : ""); n = put_str(b, n, " info+40..92:");
    for (int k = 40; k < 96; k += 4) n = cw_put(b, n, " ", *(const unsigned*)(info + k), 8);
    b[n] = 0; clog(b);
    for (unsigned i = 0; i < rows && i < 8; ++i) {
        const unsigned long* r = (const unsigned long*)(row + KI_ROW_BYTES * i);
        n = put_str(b, 0, "cluster look:   row "); n = put_int(b, n, (int)i);
        n = put_str(b, n, " tag="); n = put_int(b, n, *(const unsigned short*)r);
        n = put_str(b, n, " type="); n = put_int(b, n, (int)r[1]); n = put_str(b, n, " fmt="); n = put_int(b, n, (int)r[2]);
        n = put_str(b, n, ","); n = put_int(b, n, (int)r[3]); n = put_str(b, n, " w4="); n = put_int(b, n, (int)r[4]);
        n = put_str(b, n, " sym="); n = put_int(b, n, (int)r[5]); b[n] = 0; clog(b);
    }
}
static int ki_send(void* self, unsigned pos, unsigned dev, unsigned x) {
    pop_here("cluster list", 0);                           /* only the timer: not inside HmiMain's own send */
    unsigned rows = *((unsigned char*)self + 60); char* row = *(char**)((char*)self + 64);
    if (!pos && rows) ki_look((const char*)self, rows, row);
    if (g_ring_list && !pos && rows) { static int told = 0; if (told < 10) { ++told; clog_val("call ringing: HmiMain sends a cluster list, rows", (int)rows); } }
    int ours = ki_source_ok();
    if (!pos) ki_put_back();
    if (!ours || pos || !rows || rows > KI_MAX_ROWS || !row) {
        if (!pos) g_ki_shown = 0;
        return g_ki_orig(self, pos, dev, x);
    }
    int aux = -1;                                          /* the row that says AUX */
    for (unsigned i = 0; i < rows; ++i) {
        const KiChar* c = *(const KiChar**)(row + KI_ROW_BYTES * i + 16);
        int len = c ? ki_length(c) : -1;
        if (len > 0 && aux < 0 && ki_has_aux(c, len)) aux = (int)i;
        if (g_logs && g_ki_logged < 120) {
            ++g_ki_logged;
            const unsigned long* r = (const unsigned long*)(row + KI_ROW_BYTES * i);
            char t[200]; unsigned n = put_str(t, 0, "cluster list row "); n = put_int(t, n, (int)i);
            n = put_str(t, n, "/"); n = put_int(t, n, (int)rows); n = put_str(t, n, " tag="); n = put_int(t, n, *(const unsigned short*)r);
            n = put_str(t, n, " type="); n = put_int(t, n, (int)r[1]); n = put_str(t, n, " fmt="); n = put_int(t, n, (int)r[2]);
            n = put_str(t, n, ","); n = put_int(t, n, (int)r[3]); n = put_str(t, n, " sym="); n = put_int(t, n, (int)r[5]);
            n = put_str(t, n, " len="); n = put_int(t, n, len);   /* never the text: names, numbers, stations */
            t[n] = 0; clog(t);
        }
    }
    int calls = g_ring_list || g_calls_shown;              /* 2027.1.23: over any list of BMW's (the radio's too) */
    int here = (aux >= 0 || calls) && ki_list_here((char*)self);
    if (g_logs && g_ki_logged < 120 && here) {
        const char* info = g_ki_content + KI_TO_INFO;      /* KIListInfo: the list's format and its two texts */
        ++g_ki_logged;
        char t[220]; unsigned n = put_str(t, 0, "cluster list format="); n = put_int(t, n, *(const int*)(info + 60));
        n = put_str(t, n, " colour="); n = put_int(t, n, *(const int*)(info + 64));
        for (int k = 72; k <= 76; k += 4) {
            const KiChar* c = *(const KiChar* const*)(info + k); int len = c ? ki_length(c) : -1;
            n = put_str(t, n, " text length="); n = put_int(t, n, len);
        }
        t[n] = 0; clog(t);
    }
    static char title[128], artist[128], album[128];       /* HMI thread only */
    static KiText text[KI_LINES];
    unsigned number = cicplay_now_playing(title, sizeof title, artist, sizeof artist, album, sizeof album);
    if (aux >= 0 && number) ki_lines(text, title, artist, album, (int)rows - aux);
    struct cpl_queue q;
    g_ki_listed = 0;
    if (here && (number || calls) && ki_list_on(&g_ki_list, (unsigned long)mono_ms()) && cicplay_queue(&q)) {
        g_ki_listed = 1; g_ki_shown = number; g_ki_ms = (unsigned long)mono_ms();
        if (g_ki_list.at > q.count) g_ki_list.at = q.count;
        return ki_send_list(self, pos, dev, x, &q);
    }
    g_ki_first = -1;
    if (g_ring_list || aux < 0 || !number || text[0].length <= 0) { g_ki_shown = 0; return g_ki_orig(self, pos, dev, x); }   /* no song lines while it rings */
    KiChar* kept[KI_LINES] = {0}; KiChar** at[KI_LINES] = {0};
    int* dim[KI_LINES] = {0};                              /* format 1 is 1 in text that is only there to be read: the cluster draws it dim */
    for (int k = 0; k < KI_LINES && (unsigned)(aux + k) < rows; ++k) {
        at[k] = (KiChar**)(row + KI_ROW_BYTES * (aux + k) + 16);
        if (!*at[k] || ki_length(*at[k]) < 0) { at[k] = 0; break; }
        kept[k] = *at[k]; *at[k] = text[k].c;
        int* f = (int*)(row + KI_ROW_BYTES * (aux + k) + 8);
        if (*f == 1) { dim[k] = f; *f = 0; }
    }
    int rc = g_ki_orig(self, pos, dev, x);
    for (int k = 0; k < KI_LINES; ++k) {
        if (at[k] && *at[k] == text[k].c) *at[k] = kept[k];
        if (dim[k]) *dim[k] = 1;
    }
    g_ki_shown = number; g_ki_ms = (unsigned long)mono_ms();
    if (g_logs && g_ki_logged < 120) {
        ++g_ki_logged;
        char t[160]; unsigned n = put_str(t, 0, "cluster list sent with ours, first row "); n = put_int(t, n, aux);
        n = put_str(t, n, " rc="); n = put_int(t, n, rc); n = put_str(t, n, " uses="); n = put_int(t, n, text[0].uses - 0x100000);
        n = put_str(t, n, " thread="); n = put_int(t, n, (int)pthread_self()); t[n] = 0; clog(t);
    }
    return rc;
}
static int ki_hooked() { return g_ki_slot != 0; }
static int ki_list_wanted(int push) {
    struct cpl_queue q;
    if (!g_ki_slot || !g_ki_list_ok || btn_cfg()->action[CPL_BTN_MFL_WHEEL] != CPL_ACT_LIST) return 0;
    if (push) return ki_list_on(&g_ki_list, (unsigned long)mono_ms());
    return roller_source_ok() && (g_song_list || g_calls_shown) && cicplay_queue(&q);
}
static int ki_list_ok() { return g_ki_slot != 0 && g_ki_list_ok; }
/* HmiMain sends the list again, if it is up. */
static void ki_again(unsigned long now) {
    if (g_ki_slot && g_ki_shown && g_ki_needs && g_ki_vis && now - g_ki_ms < (unsigned long)KI_LIST_UP_MS) { *g_ki_vis = 1; *g_ki_needs = 1; }
}
static int ki_turn(int down, unsigned long now) {
    struct cpl_queue q;
    if (!cicplay_queue(&q)) return 0;
    if (g_ring_list && g_ring_mode == 2) {                 /* 2027.1.40: in a call only End call is a button: the mark stays on it (owner) */
        g_ki_list.at = 1; g_ki_list.on = 1; g_ki_list.ms = now;
        return 1;
    }
    if (g_calls_shown && g_cp_calls) g_cp_calls(1);                /* the recent calls stay while the wheel turns */
    int back = ki_back();                                  /* entry 0: the back row, with the songs */
    ki_list_step(&g_ki_list, down, q.index >= 0 ? q.index + back : back, q.count + back, now);
    if (g_ring_list && g_ring_mode == 1 && g_ki_list.at < 1) g_ki_list.at = 1;   /* 2027.1.41: while it rings only Accept and Decline (owner) */
    if (g_logs && g_ki_logged < 120) { ++g_ki_logged; clog_val("cluster list: queue, marked entry", g_ki_list.at); }
    /* The same rows on the cluster already: only the mark moves, as in BMW's own list, without a new list number. */
    static KiText text[KI_ROWS]; static KiRow row[KI_ROWS]; unsigned fnv;
    int first = ki_first(g_ki_first, g_ki_list.at, q.count + back);
    ki_fill(row, text, &q, first, &fnv);
    if (g_ki_listed && first == g_ki_first && fnv == g_ki_rows_fnv && g_ki_slot && g_ki_needs) *g_ki_needs = 1;
    else ki_again(now);
    return 1;
}
static void ring_tick(unsigned long now);
/* A push with the list up: plays the marked entry. 0: nothing to pick, the push has its usual action. */
static int ki_pick(unsigned long now) {
    struct cpl_queue q;
    if (!ki_list_on(&g_ki_list, now) || !cicplay_queue(&q)) return 0;
    g_ki_list.on = 0;
    int back = ki_back();
    if (back && g_ki_list.at == 0) {
        clog("cluster list: back arrow picked, list closed");
        if (g_calls_shown && g_cp_calls) g_cp_calls(0);
        g_calls_shown = 0; ki_again(now); return 1;
    }
    g_calls_shown = 0;                                     /* cicplay_input takes the calls or the songs, as the list showed */
    int entry = g_ki_list.at - back;
    if (g_ring_list && (g_ring_mode != 2 || entry == 1)) g_ring_picked = 1;   /* one answer per call; in a call only End call ends the list */
    if (entry < 0 || entry == q.index || entry >= q.count) return 0;
    clog_val("cluster list: queue, entry picked", entry);
    int ok = g_cp_input(CICPLAY_IN_QUEUE, entry, 0) == 0;
    if (ok) ring_tick(now);                                /* a recent call picked: the call screen now, not the song (owner) */
    return ok;
}
/* HMI thread, every tick: an incoming call puts the caller, Accept and Decline in the wheel list while it rings. */
static void ring_tick(unsigned long now) {
    int ring = g_cp_ringing && g_cp_busy && g_cp_busy() && btn_cfg()->action[CPL_BTN_MFL_WHEEL] == CPL_ACT_LIST ? g_cp_ringing() : 0;
    static unsigned long poked = 0;
    if (ring && (!g_ring_list || ring != g_ring_mode)) {
        g_ring_list = 1; g_calls_shown = 1; g_ring_mode = ring;
        g_ki_list.on = 1; g_ki_list.at = 1; g_ki_list.ms = now;   /* the mark on Accept / End call: the caller's row does nothing */
        clog(ring == 2 ? "call on: caller, dialing / time and End call in the wheel list" : "call ringing: Accept / Decline in the wheel list");
        ki_again(now);
        pop_request("a call rings");
        poked = 0; g_ring_picked = 0;
    } else if (ring && !g_ring_picked) {
        g_calls_shown = 1;
        g_ki_list.on = 1; g_ki_list.ms = now;              /* stays while it rings */
    }
    /* Car test 23: the prompt came only with a wheel turn. While it rings, every 2 s HmiMain's cluster window is told that
     * something changed (the flags a turn sets), to try to bring the list up by itself and keep it there. */
    if (ring && !g_ring_picked && g_ki_needs && g_ki_vis && (!poked || now - poked >= (ring == 2 ? 1000UL : 2000UL))) {   /* in a call: the time, every second */
        poked = now | 1UL; *g_ki_vis = 1; *g_ki_needs = 1;
    }
    if (!ring && g_ring_list) {
        g_ring_list = 0; g_calls_shown = 0; g_ki_list.on = 0; g_ring_mode = 0;
        clog("call over: the wheel list as before");
        ki_again(now);
    }
}
/* looktest.on: the next format every LOOK_MS while the recent calls are up; the list stays up until the last one. */
static void look_tick(unsigned long now) {
    if (!g_look_test) return;
    if (!look_on() || !g_ki_listed) { g_look_ms = 0; return; }
    if (!g_look_ms) { g_look_ms = now | 1UL; g_look_n = 0; clog_val("looktest: Look 1 is format", 0); return; }
    g_ki_list.ms = now;                                    /* keeps the list up */
    if (now - g_look_ms < (unsigned long)LOOK_MS) return;
    g_look_ms = now | 1UL;
    if (g_look_n >= LOOK_LAST) { g_ki_list.on = 0; clog("looktest: all looks shown, list closed"); return; }
    ++g_look_n;
    { char t[64]; unsigned k = put_str(t, 0, "looktest: Look "); k = put_int(t, k, g_look_n + 1); k = put_str(t, k, " is format "); k = put_int(t, k, g_look_n); t[k] = 0; clog(t); }
    if (g_cp_calls) g_cp_calls(1);
    if (g_ki_needs && g_ki_vis) { *g_ki_vis = 1; *g_ki_needs = 1; }
}
static void ki_tick(long now) {
    tel_double_tick((unsigned long)now);
    ring_tick((unsigned long)now);
    look_tick((unsigned long)now);
    if (g_ki_listed && !ki_list_on(&g_ki_list, (unsigned long)now)) {
        g_ki_listed = 0;
        if (g_calls_shown && g_cp_calls) { g_cp_calls(0); g_calls_shown = 0; clog("recent calls: list closed by itself"); }
        ki_again((unsigned long)now);
    }
    static long rows_ms = 0;
    if (g_calls_shown && !g_ring_list && (unsigned long)(now - rows_ms) >= 500UL) {   /* the Cluster page, while the list is up */
        rows_ms = now;
        if (g_cp_calls && g_cp_calls(-1) == 0) {
            g_ki_listed = 0; g_ki_list.on = 0; g_calls_shown = 0;
            clog("recent calls: switched off, list closed"); ki_again((unsigned long)now);
        } else {
            struct cpl_queue q;
            static KiText text[KI_ROWS]; static KiRow row[KI_ROWS]; unsigned fnv = g_ki_rows_fnv;
            if (g_ki_listed && cicplay_queue(&q)) ki_fill(row, text, &q, g_ki_first, &fnv);
            if (fnv != g_ki_rows_fnv) ki_again((unsigned long)now);
        }
    }
    if (!g_ki_slot || !g_ki_shown || !g_ki_needs || !g_ki_vis) return;
    if ((unsigned long)now - g_ki_ms > (unsigned long)KI_LIST_UP_MS || !ki_source_ok()) { g_ki_shown = 0; return; }
    char title[128];
    unsigned number = cicplay_now_playing(title, sizeof title, 0, 0, 0, 0);
    if (!number || number == g_ki_shown) return;
    g_ki_shown = number;                                   /* once per change, whether HmiMain sends it or not */
    *g_ki_vis = 1; *g_ki_needs = 1;
    if (g_logs && g_ki_logged < 120) { ++g_ki_logged; clog("cluster list: new track, HmiMain asked to send the list again"); }
}
static void ki_install(void* self) {
    if (g_ki_slot || !self) return;
    unsigned long* vt = (unsigned long*)dlsym(self, "_ZTVN17CStbKombiMiscFkts14CKIListContentE");
    g_ki_needs = (int*)dlsym(self, "_ZN13CPeerICWindow14m_bNeedsUpdateE");
    g_ki_vis = (int*)dlsym(self, "_ZN13CPeerICWindow23m_bAnyVisibilityChangedE");
    g_ki_dev = (void**)dlsym(self, "_ZN13CPeerICWindow16m_pKombiMiscFktsE");
    /* HmiMain's code is between these (as tui_code_ptr); the vtable's entry is only followed if it points there. */
    int ok = vt && !(vt[18] & 3UL) && ki_code_ok((const unsigned char*)vt[18], (const unsigned char*)0x08000000UL, (const unsigned char*)0x0a000000UL);
    const unsigned char* lo = (const unsigned char*)0x08000000UL; const unsigned char* hi = (const unsigned char*)0x0a000000UL;
    unsigned long* part[2] = {(unsigned long*)dlsym(self, "_ZTVN17CStbKombiMiscFkts15CKIListPositionE"),
                              (unsigned long*)dlsym(self, "_ZTVN17CStbKombiMiscFkts11CKIListInfoE")};
    int code = ok && part[0] && part[1] && !(part[0][KI_PART_SEND] & 3UL) && !(part[1][KI_PART_SEND] & 3UL) &&
               ki_list_code_ok((const unsigned char*)part[0][KI_PART_SEND], (const unsigned char*)part[1][KI_PART_SEND], lo, hi);
    g_ki_vptr[0] = code ? (unsigned long)(vt + 2) : 0;     /* an object points behind the vtable's two leading words */
    g_ki_vptr[1] = code ? (unsigned long)(part[0] + 2) : 0; g_ki_vptr[2] = code ? (unsigned long)(part[1] + 2) : 0;
    g_ki_1123b = ok && g_ki_dev && g_iba_profile && str_eq(g_iba_profile->name, "B1107-501-1123B (F10 1107)") &&
                 ki_fnv((const unsigned char*)kKiUpdate1123B.at, kKiUpdate1123B.bytes) == kKiUpdate1123B.fnv;
    g_ki_list_ok = code || g_ki_1123b; g_ki_content = 0;
    if (ok) {
        g_ki_orig = (KiSend)vt[18]; g_ki_slot = vt + 18; g_ki_shown = 0; g_ki_logged = 0;
        *g_ki_slot = (unsigned long)&ki_send;              /* one aligned store */
    }
    clog_val("cluster track hook (0 other code, 1 yes, 2 yes without the update flags)", ok ? (g_ki_needs && g_ki_vis ? 1 : 2) : 0);
    if (ok) clog_val("cluster track: the queue as a list (0 no, 1 code known, 2 addresses known, 3 both)", (code ? 1 : 0) + (g_ki_1123b ? 2 : 0));
}
static void ki_restore() {
    if (g_ki_slot && *g_ki_slot == (unsigned long)&ki_send) *g_ki_slot = (unsigned long)g_ki_orig;
    ki_put_back();
    g_ki_slot = 0; g_ki_shown = 0; g_ki_list.on = 0; g_ki_listed = 0; g_ki_first = -1; g_ki_list_ok = 0; g_ki_content = 0;
}
/* ---- the phone's turn arrows in the instrument cluster ---- */
/* hud_arrow.h. Sent through HmiMain's own proxy of the cluster's drawing terminal (CPxyHUD_Terminal, FBlock 0x82, which
 * HmiMain uses for the HUD's settings): a message is made and addressed as its setters do, then gets our function number.
 * Operation 6 (start with result), whose sender handle is the area's number: that is how BMW's navigation here sends it
 * (CicHighEceUsaSecond, SetVisibility at 0x089e70c4) and how the cluster finds the area. HmiMain knows no
 * such functions: their answers end in its "unknown function" entry (vtable entry 11), which is wrapped only to count
 * them for the log. BMW's navigation draws from another process into the same areas and goes first: nothing is sent
 * while HmiMain says its guidance is on (CRG_GuidanceActive), or as long as that is not known.
 * Only with CPLSET/arrows.on, only in the build whose code was read (fingerprints), only on the HMI thread. */
static const HudCode kHudCode1123B[] = {
    {0x08ce691cUL, 0x3a, 0xf3ddadc0u},    /* the proxy, 0 if there is none */
    {0x08d1e904UL, 0x2a, 0x8bc69e75u},    /* message: make */
    {0x08d1a3a8UL, 0xc2, 0xa4112d55u},    /*          address */
    {0x08d1df84UL, 0x20, 0x86584b49u},    /*          add 16 bits */
    {0x08d1de34UL, 0x20, 0x16478591u},    /*          add 8 bits */
    {0x08d1a490UL, 0xa6, 0xe98ef3e2u},    /*          send */
    {0x0820cac0UL, 0x14, 0xed2848d2u},    /*          end */
    {0x08d15dccUL, 0xe8, 0xed3900e7u},    /* a message comes in: entry 11 is called with it in r11 */
    {0x08c103ccUL, 0x3a, 0xc10c1b1eu},    /* the navigation's proxy, as BMW's menus get it; 0 if there is none */
    {0x08d08108UL, 0x3ac, 0xf7330806u},   /* CSvcPlatformHB: a MOST message to the gateway (vtable entry 18) */
    {0x08d07060UL, 0x52, 0xd9eec5fau},    /* the gateway's channel: open? */
    {0x08d070bcUL, 0x90, 0x0e9fcb70u},    /*                        write */
};
/* The same functions in B1107-501-1123S, found by the fingerprints above (same length, same bytes), except the gateway's
 * (entry 9): its own bytes, with the same channel (+2320) and the same open / write (entries 10, 11) as in 1123B. Its
 * "unknown function" entry is 0x08d0dd28 (1123B: 0x08d0c960); +1736 is CHUDSelection in both. */
static const HudCode kHudCode1123S[] = {
    {0x08ce7ce4UL, 0x3a, 0xf3ddadc0u},
    {0x08d1fcccUL, 0x2a, 0x8bc69e75u},
    {0x08d1b770UL, 0xc2, 0xa4112d55u},
    {0x08d1f34cUL, 0x20, 0x86584b49u},
    {0x08d1f1fcUL, 0x20, 0x16478591u},
    {0x08d1b858UL, 0xa6, 0xe98ef3e2u},
    {0x0820cc80UL, 0x14, 0xed2848d2u},
    {0x08d17194UL, 0xe8, 0xed3900e7u},
    {0x08c11640UL, 0x3a, 0xc10c1b1eu},
    {0x08d094d0UL, 0x3ac, 0x6d1ef3c3u},
    {0x08d08428UL, 0x52, 0xd9eec5fau},
    {0x08d08484UL, 0x90, 0x0e9fcb70u},
};
static const HudCode* g_hud_code = kHudCode1123B;   /* the build's table, chosen in hud_install */
static unsigned long g_hud_unknown_fn = 0x08d0c960UL;
enum { HUD_PROXY_FN = 1736, HUD_NAV_ACTIVE = 5312, HUD_PER_TICK = 14 };
static volatile int g_hud_ok = 0;                  /* code checked, areas found, switch on */
static unsigned long g_hud_vptr = 0, g_hud_nav_vptr = 0;
static HudQueue g_hud_q;
static int g_hud_shown = 0, g_hud_why = -1, g_hud_logged = 0;
static int hud_drawing() { return g_hud_ok && g_hud_shown; }
static unsigned g_hud_buf = 0; static int g_hud_kind = -1, g_hud_deg = 0;
static char g_hud_dist[8], g_hud_unit[4];
static unsigned long* g_hud_slot = 0; static unsigned long g_hud_orig = 0;
static volatile unsigned g_hud_sent = 0, g_hud_good = 0, g_hud_bad = 0;
static volatile unsigned g_hud_bad_fkt = 0, g_hud_bad_op = 0;
typedef int (*HudUnknown)(void*, unsigned);
extern "C" int cpl_hud_answer(void* self, unsigned fkt, const unsigned char* msg) {
    if (msg && *(const unsigned short*)(msg + 6) == fkt && fkt >= 0x200) {
        unsigned op = msg[8];
        if (op == 0x0d || op == 0x0c) g_hud_good = g_hud_good + 1;
        else { g_hud_bad = g_hud_bad + 1; g_hud_bad_fkt = fkt; g_hud_bad_op = op; }
        return 1;                                  /* known: HmiMain makes no error of it */
    }
    return ((HudUnknown)g_hud_orig)(self, fkt);
}
#if defined(__SH4__) || defined(__sh__)
/* The caller keeps the message in r11 (checked by fingerprint): pass it on as the third argument. */
extern "C" int cpl_hud_unknown(void*, unsigned);
__asm__(".text\n\t.align 2\n\t.globl cpl_hud_unknown\n\t.type cpl_hud_unknown,@function\n"
        "cpl_hud_unknown:\n\tmov.l 1f,r0\n\tbraf r0\n\tmov r11,r6\n\tnop\n"
        "1:\t.long cpl_hud_answer-cpl_hud_unknown-6\n");
#else
extern "C" int cpl_hud_unknown(void* self, unsigned fkt) { return cpl_hud_answer(self, fkt, 0); }
#endif
/* Every MOST message of HmiMain comes by here, on its way to the gateway and under the caller's lock. Only our drawing
 * commands are sent by us, with the area kept (hud_gate_message); all others go on as they were. */
enum { HUD_GATE_CHANNEL = 2320 };                  /* the channel, in CSvcPlatformHB */
typedef int (*HudGate)(void*, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, const unsigned char*);
static unsigned long* g_hud_gate_slot = 0; static unsigned long g_hud_gate_orig = 0;
static volatile unsigned g_hud_kept = 0, g_hud_lost = 0;
extern "C" int cpl_hud_gate(void* self, unsigned own, unsigned device, unsigned block, unsigned instance, unsigned fkt, unsigned op,
                            unsigned len, const unsigned char* data) {
    if (hud_is_drawing(block & 255, fkt & 0xffff, op)) {
        unsigned char m[HUD_GATE_BYTES];
        char* channel = (char*)self + HUD_GATE_CHANNEL;
        unsigned n = hud_gate_message(m, device & 0xffff, block & 255, instance & 255, fkt & 0xffff, op, data, len);
        int ok = n && ((int (*)(void*))g_hud_code[10].at)(channel) &&
                 ((int (*)(void*, const void*, unsigned))g_hud_code[11].at)(channel, m, n);
        if (ok) g_hud_kept = g_hud_kept + 1; else g_hud_lost = g_hud_lost + 1;
        return ok;
    }
    return ((HudGate)g_hud_gate_orig)(self, own, device, block, instance, fkt, op, len, data);
}
static void hud_log(int why) {
    static const char* const t[] = {"drawing", "no guidance from the phone", "BMW's navigation guides: ours steps aside",
                                    "BMW's guidance state not known yet", "no channel to the cluster", "channel not connected"};
    if (why == g_hud_why) return;
    g_hud_why = why;
    clog("cluster arrows:"); clog(t[why]);
}
/* HmiMain's proxy if it can send, else 0. */
static char* hud_proxy() {
    char* p = (char*)((void* (*)(int))g_hud_code[0].at)(0);
    if (!p || *(unsigned long*)p != g_hud_vptr) { hud_log(4); return 0; }
    char* fn = p + HUD_PROXY_FN;
    if (*(char**)(fn + 20) != p || *(int*)(p + 88) != 2 || !*(void**)(p + 52)) { hud_log(5); return 0; }
    return fn;
}
static HudAddress g_hud_bmw_at;                    /* BMW's navigation's address of the cluster */
static int hud_send(char* fn, const HudCmd* c) {
    unsigned long m[16] = {0};
    ((void (*)(void*, int))g_hud_code[1].at)(m, -1);
    int ok = ((int (*)(void*, void*, int))g_hud_code[2].at)(fn, m, 6);
    unsigned char* h = (unsigned char*)m;
    if (g_logs && !g_hud_logged) {
        g_hud_logged = 1;
        char t[120]; unsigned n = put_str(t, 0, "cluster arrows: channel device="); n = put_hex(t, n, *(unsigned short*)(h + 2));
        n = put_str(t, n, " block="); n = put_int(t, n, h[4]); n = put_str(t, n, "."); n = put_int(t, n, h[5]);
        n = put_str(t, n, " addressed="); n = put_int(t, n, ok); t[n] = 0; clog(t);
    }
    if (ok && h[4] == 0x82) {
        if (g_hud_bmw_at.known && h[5] != g_hud_bmw_at.instance) {     /* as BMW's navigation says it */
            static int told = 0;
            if (!told) { told = 1; clog_val("cluster arrows: BMW's instance used instead of", h[5]); }
            h[5] = (unsigned char)g_hud_bmw_at.instance;
        }
        *(unsigned short*)(h + 6) = c->fkt;
        ok = ((int (*)(void*, unsigned))g_hud_code[3].at)(m, (unsigned)c->b[0] << 8 | c->b[1]);      /* the area */
        for (int i = 2; ok && i < c->len; ++i) ok = ((int (*)(void*, unsigned))g_hud_code[4].at)(m, c->b[i]);
        if (ok) ok = ((int (*)(void*, void*))g_hud_code[5].at)(fn, m);
        if (ok) g_hud_sent = g_hud_sent + 1;
    } else ok = 0;
    ((void (*)(void*))g_hud_code[6].at)(m);
    return ok;
}
/* BMW's own guidance: 1 on, 0 off, -1 not known. Asked of the navigation BMW's menus use, and of the one the GPS data
 * comes from if that is another: on in either is on. */
static int hud_bmw() {
    static int told = 0;
    void* nav[2] = {((void* (*)(int))g_hud_code[8].at)(0), g_nav_obj};
    int state = -1, seen = 0;
    for (int i = 0; i < 2; ++i) {
        if (!nav[i] || (i && nav[1] == nav[0])) continue;
        char* a = (char*)nav[i] + HUD_NAV_ACTIVE;
        seen |= 1 << (4 * i);
        if (*(unsigned long*)a != g_hud_nav_vptr) continue;
        seen |= 2 << (4 * i);
        if (!((int (*)(void*))iba_a(0x08d1ae64UL))(a)) continue;
        seen |= 4 << (4 * i);
        if (*(int*)(a + 124)) return 1;
        state = 0;
    }
    if (g_logs && told != seen + 1) {                      /* per navigation: 1 found, 2 recognised, 4 has a value */
        told = seen + 1;
        char b[80]; unsigned n = put_str(b, 0, "cluster arrows: BMW's guidance flag, seen="); n = put_hex(b, n, (unsigned long)seen); b[n] = 0; clog(b);
    }
    return state;
}
/* CPLSET/arrows-test.on: once per CIC start, after a Connect, when nobody guides and the car stands (or its speed is not
 * known): each picture for 5 s with its number as the distance, then the countdown bar running from full to empty. */
struct HudDemo { signed char kind; short deg; signed char exit, lanes; };
static const HudDemo g_hud_demo[] = {
    {HUD_TURN, 0, 0, -1}, {HUD_TURN, 90, 0, -1}, {HUD_TURN, -90, 0, -1}, {HUD_TURN, 45, 0, -1}, {HUD_TURN, -135, 0, -1},
    {HUD_FORK, 30, 0, -1}, {HUD_EXIT, 45, 0, -1}, {HUD_U_LEFT, 0, 0, -1}, {HUD_ARRIVE, 0, 0, -1},
    {HUD_ROUND, 90, 1, -1}, {HUD_ROUND, 0, 2, -1}, {HUD_ROUND, -90, 3, -1},
    {HUD_TURN, 90, 0, 0}, {HUD_TURN, 0, 0, 1}, {HUD_EXIT, 45, 0, 2}, {HUD_TURN, 90, 0, -1},
};
enum { HUD_DEMO_MS = 5000, HUD_DEMO_BAR_MS = 13000, HUD_DEMO_STEPS = sizeof g_hud_demo / sizeof g_hud_demo[0] };
static int g_hud_exit = 0, g_hud_left = 0;         /* the exit's number and the traffic's side in the picture */
static int g_hud_bar_on = 1, g_hud_bar_sent = -1;  /* arrows-bar.off; the value on show, -1: the bar is hidden */
static int g_hud_bar_span = 0, g_hud_bar_m = 0;    /* the distance at which the bar is full, for this turn; the last distance */
static int g_hud_street_on = 0; static char g_hud_street[64];   /* arrows-street.on; the road sent (never logged) */
static int g_hud_lanes_on = 0, g_hud_lane_w = 0, g_hud_lane_h = 0; /* lanes.on; BMW's lane drawer's size */
static unsigned g_hud_lane_sig = 1;                                /* the lanes in the arrow picture */
static HudAreas g_hud_own, g_hud_frames[2];        /* the frame for the guidance; both as read */
static int g_hud_test = 0;                         /* 0 none, 1 to do, 2 on */
static long g_hud_test_at = 0;
/* The demo's lanes (left to right: 1 to take, its way). */
struct HudLtest { int n; signed char take[5]; short way[5]; };
static const HudLtest g_hud_ltests[] = {
    {3, {0, 0, 1, 0, 0}, {0, 0, 90, 0, 0}},            /* right turn: the rightmost of 3 */
    {4, {0, 1, 1, 0, 0}, {-45, 0, 0, 90, 0}},          /* straight on: the middle two of 4 */
    {5, {0, 0, 0, 1, 1}, {0, 0, 0, 45, 45}},           /* exit: the right two of 5 */
};
static long g_hud_first_at = 0;                    /* the first command of this Connect; -1 looked at */
static void hud_forget() { g_hud_bar_sent = -1; g_hud_q.n = 0; g_hud_shown = 0; g_hud_kind = -1; g_hud_dist[0] = g_hud_unit[0] = 1; g_hud_dist[1] = g_hud_unit[1] = 0; }
/* Guidance counts only in a session: after an abrupt end it stays "active", and the worker then never finished, so
 * Connect said "Closing..." for ever (car tests 19 and 20). An arrow still up or queued is cleared by the ticks. */
static int hud_needs_tick() {
    struct cpl_guidance g;
    int busy = g_cp_busy && g_cp_busy();
    return g_hud_ok && (g_hud_shown || g_hud_q.n || (busy && (g_hud_test || (cicplay_guidance(&g) && g.active))));
}
/* The areas' numbers, from the memory of BMW's navigation (another process): only read, once per Connect, on a thread of
 * its own. 0 not looked yet, 1 looking, 2 done. The object's place is kept for the next Connect. */
static volatile int g_hud_look = 0;
/* 2027.1.42 (car test 44: connected while driving, BMW's renderer not found at any of three connects): not found -> looked
 * for again every HUD_RETRY_MS while the phone guides, HUD_RETRIES times a session at most. */
static volatile int g_hud_unfound = 0;
static long g_hud_retry_ms = 0; static int g_hud_retries = 0;
enum { HUD_RETRY_MS = 60000, HUD_RETRIES = 20 };
static int g_hud_nav_pid = 0; static unsigned long g_hud_nav_at = 0;
static int hud_peek(int fd, unsigned long at, void* to, unsigned n) {
    return lseek(fd, (long)at, 0) == (long)at ? read(fd, to, n) : -1;
}
static int hud_open_as(int pid) {
    char p[32]; unsigned n = put_str(p, 0, "/proc/"); n = put_int(p, n, pid); n = put_str(p, n, "/as"); p[n] = 0;
    return open(p, 0 /* O_RDONLY */);
}
/* The state BMW's navigation keeps of the cluster (what is on show, the display's role): from +2812 on. Its error counters
 * (+2978...: create, show, switch, text, polygon, bar, add to frame; +2977 how often it set everything up again after more
 * than four of a kind) tell whether the cluster refused something. */
static void hud_state_log(const char* when, const unsigned char* o) {
    {
        static const char* const k[8] = {" set up again=", " create=", " show=", " switch=", " text=", " polygon=", " bar=", " add="};
        char t[200]; unsigned n = put_str(t, 0, "cluster arrows: errors BMW counted "); n = put_str(t, n, when); n = put_str(t, n, ":");
        for (int i = 0; i < 8; ++i) { n = put_str(t, n, k[i]); n = put_int(t, n, o[2977 + i]); }
        t[n] = 0; clog(t);
    }
    for (int at = 2812; at < HUDR_STATE_END; at += 96) {
        char t[400]; unsigned n = put_str(t, 0, "cluster arrows: BMW's state "); n = put_str(t, n, when); n = put_str(t, n, " +"); n = put_int(t, n, at); t[n++] = ':';
        int any = 0;
        for (int k = at; k < at + 96 && k + 4 <= HUDR_STATE_END; k += 4) { unsigned v = hud_word(o + k); t[n++] = ' '; if (v < 100000) n = put_int(t, n, (int)v); else n = put_hex(t, n, v); any |= v != 0; }
        t[n] = 0; if (any) clog(t);
    }
}
static void* hud_look_thread(void*) {
    static unsigned char block[16384], o[HUDR_BYTES];
    static const unsigned char code[8] = {0x86, 0x2f, 0x53, 0x68, 0x96, 0x2f, 0x63, 0x69};   /* at 0x089cda2c: this program, this build */
    int fd = -1, found = 0; long t0 = mono_ms(); unsigned long read_kb = 0;
    unsigned long hits = 0, hit_at = 0, hit24 = 0, hit76 = 0;   /* words equal to the renderer's vptr (diagnosis) */
    if (g_hud_nav_pid) {
        fd = hud_open_as(g_hud_nav_pid);
        found = fd >= 0 && g_hud_nav_at && hud_peek(fd, g_hud_nav_at, o, sizeof o) == (int)sizeof o && hud_is_renderer(o);
        if (!found) { if (fd >= 0) close(fd); fd = -1; g_hud_nav_pid = 0; g_hud_nav_at = 0; }
    }
    for (int pid = 2; fd < 0 && pid < 128; ++pid) {
        unsigned char c[8];
        int f = hud_open_as(pid);
        if (f < 0) continue;
        int same = hud_peek(f, 0x089cda2cUL, c, 8) == 8;
        for (int i = 0; i < 8; ++i) same &= c[i] == code[i];
        if (same) { fd = f; g_hud_nav_pid = pid; } else close(f);
    }
    for (unsigned long at = 0x0a000000UL; fd >= 0 && !found && at < 0x14000000UL;) {
        int n = hud_peek(fd, at, block, sizeof block);
        if (n < 4) { at += 4096; continue; }                   /* nothing there */
        for (int i = 0; i + 4 <= n && !found; i += 4)
            if (hud_word(block + i) == HUDR_VPTR && hud_peek(fd, at + i, o, sizeof o) == (int)sizeof o) {
                if (!hits++) { hit_at = at + i; hit24 = hud_word(o + 24); hit76 = hud_word(o + 76); }
                if (hud_is_renderer(o)) { found = 1; g_hud_nav_at = at + i; }
            }
        at += n & ~3; read_kb += n >> 10;
        if (!(read_kb & 255)) { struct timespec ts = {0, 5000000}; nanosleep(&ts, 0); }
    }
    int frame = found ? hud_frame_of(o) : 1, own = 0;
    for (int i = 0; found && i < 2; ++i) {
        g_hud_frames[i] = g_hud_at; g_hud_frames[i].area = 0;
        if (hud_areas_from(o, i + 1, &g_hud_frames[i]) && i + 1 == frame) own = 1;
    }
    if (found && !own && frame == 2 && g_hud_frames[0].area) { frame = 1; own = 1; }
    if (own) g_hud_at = g_hud_frames[frame - 1];
    else {
        g_hud_ok = 0; g_hud_unfound = 1;
        clog("cluster arrows: off, the cluster's areas were not found in BMW's navigation (looked for again while it guides)");
        char t[160]; unsigned n = put_str(t, 0, "cluster arrows: vptr words seen="); n = put_int(t, n, (int)hits);
        n = put_str(t, n, " first at "); n = put_hex(t, n, hit_at); n = put_str(t, n, " +24="); n = put_hex(t, n, hit24);
        n = put_str(t, n, " +76="); n = put_hex(t, n, hit76); n = put_str(t, n, " nav pid="); n = put_int(t, n, g_hud_nav_pid); t[n] = 0; clog(t);
    }
    if (own && g_hud_unfound) { g_hud_unfound = 0; g_hud_ok = 1; clog_val("cluster arrows: found on a later look, on again; look", g_hud_retries); }
    unsigned char mid[8] = {0}, size[8] = {0};
    int middle = fd >= 0 && hud_peek(fd, HUDD_MIDDLE, mid, 8) == 8 && hud_middle_from(mid, &g_hud_at);
    if (fd >= 0 && hud_peek(fd, HUDD_SIZE, size, 8) == 8 && middle && own && o[HUDR_KIND] == 2) hud_square_from(size, &g_hud_at);
    for (int i = 0; i < 2; ++i) { g_hud_frames[i].cx = g_hud_at.cx; g_hud_frames[i].cy = g_hud_at.cy; g_hud_frames[i].half = g_hud_at.half; g_hud_frames[i].native = g_hud_at.native; }
    g_hud_own = g_hud_at;
    if (found) {
        int lw = (int)hud_word(o + HUDR_LANE_W), lh = (int)hud_word(o + HUDR_LANE_H);
        int good = lw >= 16 && lw <= 400 && lh >= 12 && lh <= 400 && g_hud_frames[0].la;
        g_hud_lane_w = good ? lw : 0; g_hud_lane_h = good ? lh : 0;
        if (g_logs) {
            char t[160]; unsigned n = put_str(t, 0, "cluster arrows: lanes: frame 1 areas "); n = put_int(t, n, g_hud_frames[0].la);
            n = put_str(t, n, "/"); n = put_int(t, n, g_hud_frames[0].lb); n = put_str(t, n, ", BMW's lane drawer "); n = put_int(t, n, lw);
            n = put_str(t, n, "x"); n = put_int(t, n, lh); n = put_str(t, n, " into area "); n = put_int(t, n, o[HUDR_LANE_INST]);
            n = put_str(t, n, " (only logged)"); t[n] = 0; clog(t);
        }
    }
    HudAddress bmw = {0, 0, 0, 0};
    {
        unsigned char b[HUDT_BYTES]; unsigned long to = found ? hud_word(o + HUDR_DEVICE) : 0;
        if (to && hud_peek(fd, to + HUDT_VISIBLE, b, HUDT_BYTES) == HUDT_BYTES && (to = hud_connection_of(b)) != 0 &&
            hud_peek(fd, to, b, HUDC_BYTES) == HUDC_BYTES) hud_address_from(b, &bmw);
    }
    g_hud_bmw_at = bmw;
    if (g_logs) {
        char t[160]; unsigned n = put_str(t, 0, "cluster arrows: BMW's address known="); n = put_int(t, n, bmw.known);
        n = put_str(t, n, " device="); n = put_hex(t, n, bmw.device); n = put_str(t, n, " block="); n = put_int(t, n, (int)bmw.block);
        n = put_str(t, n, "."); n = put_int(t, n, (int)bmw.instance); t[n] = 0; clog(t);
    }
    if (g_logs && found) hud_state_log("at Connect", o);
    if (g_logs) {
        char t[240]; unsigned n = put_str(t, 0, "cluster arrows: BMW's navigation pid="); n = put_int(t, n, g_hud_nav_pid);
        n = put_str(t, n, " object="); n = put_hex(t, n, g_hud_nav_at); n = put_str(t, n, " ms="); n = put_int(t, n, (int)(mono_ms() - t0));
        n = put_str(t, n, " KB="); n = put_int(t, n, (int)read_kb); t[n] = 0; clog(t);
        if (found) {
            n = put_str(t, 0, "cluster arrows: BMW's areas kind="); n = put_int(t, n, o[HUDR_KIND]);
            n = put_str(t, n, " connected="); n = put_int(t, n, (int)hud_word(o + 2848)); n = put_str(t, n, " areas=");
            for (int k = HUDR_FRAME; k <= 3092 && n < 220; k += 4) { n = put_int(t, n, (int)hud_word(o + k)); t[n++] = ' '; }
            t[n] = 0; clog(t);
        }
        n = put_str(t, 0, own ? "cluster arrows: areas from this cluster:" : "cluster arrows: areas not read:");
        n = put_str(t, n, " frame="); n = put_int(t, n, HUD_AREA); n = put_str(t, n, " arrow="); n = put_int(t, n, HUD_BUF_A);
        n = put_str(t, n, "/"); n = put_int(t, n, HUD_BUF_B); n = put_str(t, n, " distance="); n = put_int(t, n, HUD_DIST);
        n = put_str(t, n, " unit="); n = put_int(t, n, HUD_UNIT); n = put_str(t, n, " instead of frame="); n = put_int(t, n, g_hud_at.other); n = put_str(t, n, " colour="); n = put_int(t, n, g_hud_at.colour);
        n = put_str(t, n, "; frame 1: area="); n = put_int(t, n, g_hud_frames[0].area); n = put_str(t, n, " street="); n = put_int(t, n, g_hud_frames[0].street); n = put_str(t, n, " bar="); n = put_int(t, n, g_hud_frames[0].bar); n = put_str(t, n, " native="); n = put_int(t, n, g_hud_at.native); t[n] = 0; clog(t);
        n = put_str(t, 0, middle ? "cluster arrows: drawn around " : "cluster arrows: drawn, not read, around "); n = put_int(t, n, g_hud_at.cx);
        n = put_str(t, n, ","); n = put_int(t, n, g_hud_at.cy); n = put_str(t, n, " display="); n = put_int(t, n, (int)hud_word(size));
        n = put_str(t, n, "x"); n = put_int(t, n, (int)hud_word(size + 4)); t[n] = 0; clog(t);
    }
    if (fd >= 0) close(fd);
    g_hud_look = 2;
    return 0;
}
/* 5 s after the first commands of a Connect, and after the self-test: did BMW's navigation see answers to our commands
 * (its error counters)? */
static void* hud_after_thread(void*) {
    static unsigned char o[HUDR_BYTES];
    int fd = g_hud_nav_pid && g_hud_nav_at ? hud_open_as(g_hud_nav_pid) : -1;
    if (fd < 0) return 0;
    if (hud_peek(fd, g_hud_nav_at, o, sizeof o) == (int)sizeof o && hud_is_renderer(o)) hud_state_log("after ours", o);
    close(fd);
    return 0;
}
/* ---- when the arrow is up: the owner's on/off (arrows.hidden), and only near the turn (arrows-near.txt) ---- */
static int g_hud_hidden = 0, g_hud_near_city = 805, g_hud_near_hwy = 3219, g_hud_near_cms = 2012;   /* m, m, cm/s */
static long g_hud_hidden_at = -100000;
static int g_hud_near_was = -1;                        /* the last answer, for the log and to keep it steady */
static int g_hud_near_m = 0;                           /* the distance seen last: a jump up is the next turn */
/* "0.5" -> 805 (metres from miles). */
static int miles_m(const char*& s) {
    while (*s == ' ' || *s == '\t') ++s;
    int whole = 0, frac = 0, div = 1, any = 0;
    while (*s >= '0' && *s <= '9') { whole = whole * 10 + (*s++ - '0'); any = 1; }
    if (*s == '.') { ++s; while (*s >= '0' && *s <= '9') { if (div < 1000) { frac = frac * 10 + (*s - '0'); div *= 10; } ++s; any = 1; } }
    return any ? (whole * 1609 + frac * 1609 / div) : -1;
}
static void hud_near_read() {
    char b[64]; int fd = open(CPL_ARROWS_NEAR_TXT, 0 /* O_RDONLY */), n = fd >= 0 ? (int)read(fd, b, sizeof b - 1) : -1;
    if (fd >= 0) close(fd);
    if (n > 0) {
        b[n] = 0; const char* s = b;
        int c = miles_m(s), h = miles_m(s), mph = miles_m(s);
        if (c > 0) g_hud_near_city = c;
        if (h > 0) g_hud_near_hwy = h;
        if (mph > 0) g_hud_near_cms = mph / 1609 * 44704 / 1000;        /* mph -> cm/s (1 mph = 44.704 cm/s) */
    }
    char t[120]; unsigned k = put_str(t, 0, "cluster arrows: up within "); k = put_int(t, k, g_hud_near_city); k = put_str(t, k, " m in town, ");
    k = put_int(t, k, g_hud_near_hwy); k = put_str(t, k, " m above "); k = put_int(t, k, g_hud_near_cms); k = put_str(t, k, " cm/s");
    k = put_str(t, k, n > 0 ? " (arrows-near.txt)" : " (defaults)"); t[k] = 0; clog(t);
}
/* 1: the arrow may be up. Once up for a turn it stays until the turn is passed (a bit more distance does not hide it). */
static int hud_near(long now, int want) {
    if (now - g_hud_hidden_at >= 1000) { g_hud_hidden_at = now; g_hud_hidden = file_exists(CPL_ARROWS_HIDDEN); }
    if (g_hud_hidden) { if (g_hud_near_was != 2) { g_hud_near_was = 2; clog("cluster arrows: switched off by the owner"); } return 0; }
    char road[64], dd[16]; int tt = 0, ex = 0; unsigned m = 0;
    int r = g_cp_direction ? g_cp_direction(road, sizeof road, &tt, &ex, &m, dd, sizeof dd) : -1;
    if (r < 0 || !m) return want;                          /* no distance known: as before */
    if ((int)m > g_hud_near_m + 150 && g_hud_near_was != 2) g_hud_near_was = -1;   /* the next turn: decided anew */
    g_hud_near_m = (int)m;
    int fresh = g_speed_cm_s >= 0 && now - g_speed_ms < 5000;
    int hwy = !fresh || g_speed_cm_s >= g_hud_near_cms;   /* speed unknown: the longer distance */
    int limit = hwy ? g_hud_near_hwy : g_hud_near_city;
    if (g_hud_shown && g_hud_near_was == 1) limit = limit * 5 / 4;   /* up for this turn: a little slack, no flicker */
    int near = (int)m <= limit;
    if (near != g_hud_near_was) {
        g_hud_near_was = near;
        if (g_logs) {
            char t[120]; unsigned k = put_str(t, 0, near ? "cluster arrows: turn near, up: " : "cluster arrows: turn far, hidden: ");
            k = put_int(t, k, (int)m); k = put_str(t, k, " m, speed "); k = put_int(t, k, fresh ? g_speed_cm_s : -1);
            k = put_str(t, k, " cm/s, limit "); k = put_int(t, k, limit); t[k] = 0; clog(t);
        }
    }
    return near;
}
/* The owner's switch: page button or a long push of the wheel. */
static void hud_toggle(const char* how) {
    int off = !file_exists(CPL_ARROWS_HIDDEN);
    if (off) touch(CPL_ARROWS_HIDDEN, 1); else unlink(CPL_ARROWS_HIDDEN);
    g_hud_hidden = off; g_hud_hidden_at = mono_ms(); g_hud_near_was = -1;
    clog(off ? "cluster arrows: switched off" : "cluster arrows: switched on"); clog(how);
}
static void hud_long_push() {
    if (g_hud_ok && g_cp_busy && g_cp_busy()) hud_toggle("  by a long push of the steering-wheel scroll wheel");
}
/* One hold reaches several button instances at once (car test 20: off, on, on within 20 ms): one switch per 1.5 s. */
static void hud_phone_hold() {
    static long last = 0;
    if (!g_hud_ok || !g_cp_busy || !g_cp_busy() || !g_hold_ready) return;
    pthread_mutex_lock(g_hold_mtx);
    long now = mono_ms();
    int go = !last || (unsigned long)(now - last) >= 1500UL;
    if (go) last = now;
    pthread_mutex_unlock(g_hold_mtx);
    if (go) hud_toggle("  by holding the steering-wheel phone button");
}
/* The countdown bar's value for the phone's distance, -1 without one. Full at half a mile in town, a mile above the speed of
 * arrows-near.txt; which of them is settled when a turn comes up, so the bar does not jump on the way. */
static int hud_bar_now(long now) {
    char road[64], dd[16]; int tt = 0, ex = 0; unsigned m = 0;
    if (!g_cp_direction || g_cp_direction(road, sizeof road, &tt, &ex, &m, dd, sizeof dd) < 0 || !m) return -1;
    if (m > 100000) m = 100000;
    if (!g_hud_bar_span || (int)m > g_hud_bar_m + 150) {
        int fast = g_speed_cm_s >= 0 && now - g_speed_ms < 5000 && g_speed_cm_s >= g_hud_near_cms;
        g_hud_bar_span = fast ? 1609 : 805;
        if (g_logs) clog_val("cluster arrows: countdown bar, full at metres", g_hud_bar_span);
    }
    g_hud_bar_m = (int)m;
    return hud_bar_of((int)m, g_hud_bar_span);
}
/* HMI thread, every tick. */
static void hud_tick(long now) {
    if (g_hud_unfound && g_hud_look == 2 && g_hud_retries < HUD_RETRIES && (!g_hud_retry_ms || now - g_hud_retry_ms >= HUD_RETRY_MS)) {
        struct cpl_guidance rg;
        if (g_cp_busy && g_cp_busy() && cicplay_guidance(&rg) && rg.active) {
            g_hud_retry_ms = now | 1; ++g_hud_retries;
            g_hud_look = 1; if (spawn(&hud_look_thread) != 0) g_hud_look = 2;
        }
    }
    if (!g_hud_ok || g_hud_look != 2) return;
    struct cpl_guidance g;
    int want = cicplay_guidance(&g) && g.active && g_cp_busy && g_cp_busy(), deg = 0;
    int kind = want ? hud_kind(g.type, g.has_angle, g.angle, g.left_hand, &deg) : HUD_NOTHING;
    if (kind == HUD_NOTHING) want = 0;
    static long street_ms = 0;
    if ((unsigned long)(now - street_ms) >= 1000UL) {      /* the Cluster page: used at once */
        street_ms = now;
        int on = file_exists(CPL_ARROWS_STREET_ON);
        if (on != g_hud_street_on) { g_hud_street_on = on; clog_val("cluster arrows: street names switched", on); }
        on = !file_exists(CPL_ARROWS_BAR_OFF);
        if (on != g_hud_bar_on) { g_hud_bar_on = on; clog_val("cluster arrows: countdown bar switched", on); }
        on = file_exists(CPL_LANES_ON);
        if (on != g_hud_lanes_on) { g_hud_lanes_on = on; clog_val("cluster arrows: lanes switched", on); }
    }
    const HudAreas* use = &g_hud_own;
    if (g_hud_frames[0].area && ((g_hud_street_on && g_hud_frames[0].street) || ((g_hud_bar_on || g_hud_test == 2) && g_hud_frames[0].bar)))
        use = &g_hud_frames[0];                            /* the frame with the street and the bar */
    if (want) g_hud_test = 0;                              /* the phone's guidance goes first */
    int stands = g_speed_cm_s < 100 || now - g_speed_ms >= 5000;       /* under 1 m/s, or not known */
    if (g_hud_test == 1 && stands && g_cp_busy && g_cp_busy() && !hud_bmw() && hud_proxy()) { g_hud_test = 2; g_hud_test_at = now; clog("cluster arrows: test starts"); }
    if (g_hud_test == 2 && !stands) { g_hud_test = 0; clog("cluster arrows: test ended, the car moves"); }
    int demo = -1, demo_bar = -1;
    if (g_hud_test == 1 && now - g_hud_test_at > 60000) { g_hud_test = 0; clog("cluster arrows: no test, the channel was not free for a minute"); }
    if (g_hud_test == 2) {
        long at = now - g_hud_test_at, bar_at = (long)(HUD_DEMO_STEPS - 1) * HUD_DEMO_MS;
        demo = at < bar_at ? (int)(at / HUD_DEMO_MS) : HUD_DEMO_STEPS - 1;
        if (at >= bar_at + HUD_DEMO_BAR_MS) {
            g_hud_test = 0; demo = -1; clog("cluster arrows: test over");
            if (spawn(&hud_after_thread) != 0) clog("cluster arrows: state not read again");
        } else {
            const HudDemo& t = g_hud_demo[demo];
            want = 1; kind = t.kind; deg = t.deg; g.type = t.exit ? 27 + t.exit : 0; g.left_hand = 0; g.has_angle = 0; g.unit = -1;
            unsigned n = put_int(g.distance, 0, demo + 1); g.distance[n] = 0;
            if (at >= bar_at) { long v = 255 - (at - bar_at - 1000) * 255 / (HUD_DEMO_BAR_MS - 3000); demo_bar = v > 255 ? 255 : v < 0 ? 0 : (int)v; }
        }
    }
    if (want && g_hud_test != 2) want = hud_near(now, want);   /* the owner's switch, and only near the turn */
    if (g_hud_at.area != use->area) {                      /* another frame: the one on show goes first */
        if (g_hud_shown) want = 0;
        else if (!g_hud_q.n) { g_hud_at = *use; if (g_logs) clog_val("cluster arrows: now in frame area", g_hud_at.area); }
    }
    if (!want && !g_hud_shown && !g_hud_q.n) { hud_log(1); return; }
    static int checked = 0;
    if (g_logs && !checked) {                              /* once: the channel's state, whatever BMW's guidance says */
        checked = 1;
        char* p = (char*)((void* (*)(int))g_hud_code[0].at)(0);
        char b[120]; unsigned n = put_str(b, 0, "cluster arrows: channel found="); n = put_int(b, n, p != 0);
        if (p) {
            int known = *(unsigned long*)p == g_hud_vptr;
            n = put_str(b, n, " recognised="); n = put_int(b, n, known);
            if (known) { n = put_str(b, n, " state="); n = put_int(b, n, *(int*)(p + 88)); n = put_str(b, n, " (2 connected) link="); n = put_int(b, n, *(void**)(p + 52) != 0); }
        }
        b[n] = 0; clog(b);
    }
    int bmw = hud_bmw();
    if (bmw) { hud_log(bmw > 0 ? 2 : 3); hud_forget(); return; }   /* what is there is BMW's now */
    char* fn = hud_proxy();
    if (!fn) { hud_forget(); return; }
    if (!g_hud_q.n) {                                      /* the last change is out */
        if (want) {
            hud_log(0);
            if (!g_hud_shown) { hud_begin(&g_hud_q); g_hud_shown = 1; g_hud_buf = HUD_BUF_B; g_hud_lane_sig = 1; }
            HudLane hl[CPL_LANES_MAX]; int nl = 0, take = 0; unsigned sig = 0;
            if ((g_hud_lanes_on && g_cp_lanes) || demo >= 0) {   /* the lanes, along the bottom of the arrow's picture */
                struct cpl_lane L[CPL_LANES_MAX];
                nl = demo >= 0 ? 0 : g_cp_lanes(L, CPL_LANES_MAX);
                if (demo >= 0 && g_hud_demo[demo].lanes >= 0) {
                    const HudLtest& t = g_hud_ltests[(int)g_hud_demo[demo].lanes];
                    nl = t.n;
                    for (int i = 0; i < nl; ++i) { L[i].recommended = t.take[i]; L[i].angle = t.way[i]; L[i].has_highlight = t.take[i]; L[i].highlight = t.way[i]; }
                }
                if (nl < 0) nl = 0;
                sig = (unsigned)nl << 24;
                for (int i = 0; i < nl; ++i) {
                    hl[i].recommended = L[i].recommended; hl[i].angle = L[i].angle;
                    hl[i].has_highlight = L[i].has_highlight; hl[i].highlight = L[i].highlight;
                    take |= (L[i].recommended != 0) << i;
                    sig = sig * 31u + (unsigned)(L[i].recommended * 7 + hud_lane_deg(L[i].recommended && L[i].has_highlight ? L[i].highlight : L[i].angle) + 200);
                }
            }
            int exit = kind == HUD_ROUND ? hud_exit(g.type) : 0, left = kind == HUD_ROUND && g.left_hand;
            if (kind != g_hud_kind || deg != g_hud_deg || sig != g_hud_lane_sig || exit != g_hud_exit || left != g_hud_left) {
                HudPicture d; hud_draw(&d, kind, deg, exit, left); g_hud_exit = exit; g_hud_left = left;
                HudPicture ld; ld.n = 0;
                if (nl) { HudLanesAt a = hud_lanes_at(); hud_lanes_draw(&ld, hl, nl, a.w, a.h); }
                g_hud_buf = hud_picture(&g_hud_q, g_hud_buf, &d, &ld); g_hud_kind = kind; g_hud_deg = deg;
                if (sig != g_hud_lane_sig) {
                    g_hud_lane_sig = sig;
                    static int told = 0;
                    if (g_logs && told < 80) {
                        ++told; char b[96]; unsigned k = put_str(b, 0, "cluster arrows: lanes "); k = put_int(b, k, nl);
                        k = put_str(b, k, ", to take (bit 0 = leftmost) "); k = put_hex(b, k, (unsigned)take);
                        k = put_str(b, k, ", shapes "); k = put_int(b, k, ld.n); b[k] = 0; clog(b);
                    }
                }
                if (g_logs) { clog_val("cluster arrows: maneuver kind of the phone", g.type); clog_val("  its angle (999: none)", g.has_angle ? g.angle : 999); clog_val("  picture", kind); clog_val("  drawn at degrees", deg); }
            }
            char s[8]; hud_distance(s, g.distance);
            if (g.type == 11) s[0] = 0;                    /* "start": the phone gives 0 or a few yards to the road, no turn to count down to */
            const char* u = s[0] ? hud_unit(g.unit) : "";
            if (!str_eq(s, g_hud_dist) || !str_eq(u, g_hud_unit)) {        /* both: a new distance takes the unit off the display */
                hud_text(&g_hud_q, HUD_DIST, s); hud_text(&g_hud_q, HUD_UNIT, u);
                if (HUD_UNIT) hud_show(&g_hud_q, HUD_UNIT, 1);             /* as BMW's setDistance (0x089cbb18) */
                copy_str(g_hud_dist, s, sizeof g_hud_dist); copy_str(g_hud_unit, u, sizeof g_hud_unit);
                static int texts = 0;
                if (g_logs && texts < 100) { ++texts; char t[80]; unsigned n = put_str(t, 0, "cluster arrows: distance \""); n = put_str(t, n, s); n = put_str(t, n, "\" \""); n = put_str(t, n, u); n = put_str(t, n, "\""); t[n] = 0; clog(t); }
            }
            if (g_hud_at.street && g_cp_direction) {   /* the street to turn into, as the phone names it */
                char road[64], dd[16]; int tt = 0, ex = 0; unsigned mm = 0;
                if (g_cp_direction(road, sizeof road, &tt, &ex, &mm, dd, sizeof dd) < 0) road[0] = 0;
                if (g_hud_test == 2 || !g_hud_street_on) road[0] = 0;
                if (!str_eq(road, g_hud_street)) {
                    int chars = hud_text_utf8(&g_hud_q, g_hud_at.street, road);
                    copy_str(g_hud_street, road, sizeof g_hud_street);
                    static int told = 0;
                    if (g_logs && told < 60) { ++told; clog_val("cluster arrows: street name sent, characters", chars); }
                }
            }
            if (g_hud_at.bar) {
                int v = g_hud_test == 2 ? demo_bar : g_hud_bar_on && g.type != 11 ? hud_bar_now(now) : -1;
                int step = v - g_hud_bar_sent; if (step < 0) step = -step;
                if (v < 0 ? g_hud_bar_sent >= 0 : g_hud_bar_sent < 0 || step >= 3 || (!v && g_hud_bar_sent)) {
                    if (v >= 0) hud_bar_value(&g_hud_q, g_hud_at.bar, v);
                    if ((v < 0) != (g_hud_bar_sent < 0)) { hud_show(&g_hud_q, g_hud_at.bar, v >= 0); if (g_logs) clog_val("cluster arrows: countdown bar shown", v >= 0); }
                    static int told = 0;
                    if (g_logs && v >= 0 && told < 100) { ++told; clog_val("cluster arrows: countdown bar 0..255", v); }
                    g_hud_bar_sent = v < 0 ? -1 : v;
                }
            }
        } else {
            if (g_hud_bar_sent >= 0) { hud_bar_value(&g_hud_q, g_hud_at.bar, 0); hud_show(&g_hud_q, g_hud_at.bar, 0); g_hud_bar_sent = -1; }
            g_hud_bar_span = 0;
            hud_end(&g_hud_q);
            if (g_hud_near_was != 2) g_hud_near_was = -1;   /* the next turn is told anew */
            g_hud_lane_sig = 1;
            g_hud_street[0] = 1; g_hud_street[1] = 0;
            g_hud_shown = 0; g_hud_kind = -1; g_hud_dist[0] = g_hud_unit[0] = 1; g_hud_dist[1] = g_hud_unit[1] = 0;
            hud_log(1);
        }
    }
    for (int i = 0; i < HUD_PER_TICK && g_hud_q.n; ++i) {
        if (!hud_send(fn, &g_hud_q.c[g_hud_q.at])) { clog_val("cluster arrows: not sent, function", g_hud_q.c[g_hud_q.at].fkt); hud_forget(); g_hud_ok = 0; return; }
        g_hud_q.at = (g_hud_q.at + 1) % HUD_MAX_CMD; --g_hud_q.n;
        if (!g_hud_first_at) g_hud_first_at = now ? now : 1;
    }
    if (g_logs && g_hud_first_at > 0 && now - g_hud_first_at >= 5000) { g_hud_first_at = -1; if (spawn(&hud_after_thread) != 0) clog("cluster arrows: state not read"); }
    static unsigned told = 0, lines = 0; static long told_at = 0;      /* also when the cluster does not answer */
    if (g_logs && !g_hud_q.n && lines < 60 && now - told_at >= 2000 && g_hud_sent + g_hud_good + g_hud_bad != told) {
        told = g_hud_sent + g_hud_good + g_hud_bad; told_at = now; ++lines;
        char t[160]; unsigned n = put_str(t, 0, "cluster arrows: sent "); n = put_int(t, n, (int)g_hud_sent);
        n = put_str(t, n, " accepted "); n = put_int(t, n, (int)g_hud_good); n = put_str(t, n, " refused "); n = put_int(t, n, (int)g_hud_bad);
        n = put_str(t, n, " area kept "); n = put_int(t, n, (int)g_hud_kept); n = put_str(t, n, " lost "); n = put_int(t, n, (int)g_hud_lost);
        if (g_hud_bad) { n = put_str(t, n, " last function "); n = put_hex(t, n, g_hud_bad_fkt); n = put_str(t, n, " op "); n = put_int(t, n, (int)g_hud_bad_op); }
        t[n] = 0; clog(t);
    }
}
static void hud_install(void* self) {
    g_hud_why = -1;
    if (!self || !file_exists(CPL_ARROWS_ON)) { g_hud_ok = 0; clog("cluster arrows: off (no arrows.on)"); return; }
    /* No version name is asked for: the code itself is compared. HmiMain's code is between _btext and _fini, so nothing
     * outside of this program is read in a build where it is elsewhere. */
    unsigned long* vt = (unsigned long*)dlsym(self, "_ZTV16CPxyHUD_Terminal");
    unsigned long* nt = (unsigned long*)dlsym(self, "_ZTVN14CPxyNavigation18CRG_GuidanceActiveE");
    unsigned long* gt = (unsigned long*)dlsym(self, "_ZTV14CSvcPlatformHB");
    unsigned long lo = (unsigned long)dlsym(self, "_btext"), hi = (unsigned long)dlsym(self, "_fini");
    /* The table of the build that runs: 1123S if its gateway is there, else 1123B's (whose fingerprints then decide). */
    if (!g_hud_slot && !g_hud_gate_slot) {
        int s = gt && lo && hud_code_in(kHudCode1123S[9].at, kHudCode1123S[9].bytes, lo, hi) &&
                hud_fnv((const unsigned char*)kHudCode1123S[9].at, kHudCode1123S[9].bytes) == kHudCode1123S[9].fnv;
        g_hud_code = s ? kHudCode1123S : kHudCode1123B; g_hud_unknown_fn = s ? 0x08d0dd28UL : 0x08d0c960UL;
        clog(s ? "cluster arrows: the code of B1107-501-1123S" : "cluster arrows: the code of B1107-501-1123B, if it matches");
    }
    int ok = vt && nt && gt && lo && hi > lo && (g_hud_slot || vt[11] == g_hud_unknown_fn) && (g_hud_gate_slot || gt[18] == g_hud_code[9].at);
    for (unsigned i = 0; ok && i < IBA_N(kHudCode1123B); ++i)
        ok = hud_code_in(g_hud_code[i].at, g_hud_code[i].bytes, lo, hi) &&
             hud_fnv((const unsigned char*)g_hud_code[i].at, g_hud_code[i].bytes) == g_hud_code[i].fnv;
    ok = ok && hud_code_in(iba_a(0x08d1ae64UL), 4, lo, hi);
    if (ok && !g_hud_slot) { g_hud_orig = vt[11]; g_hud_slot = vt + 11; *g_hud_slot = (unsigned long)&cpl_hud_unknown; }
    if (ok && !g_hud_gate_slot) { g_hud_gate_orig = gt[18]; g_hud_gate_slot = gt + 18; *g_hud_gate_slot = (unsigned long)&cpl_hud_gate; }
    if (ok) { g_hud_vptr = (unsigned long)(vt + 2); g_hud_nav_vptr = (unsigned long)(nt + 2); }
    g_hud_ok = ok; g_hud_logged = 0; g_hud_first_at = 0;
    clog_val("cluster arrows ready", ok);
    static int demo_done = 0;                              /* once per CIC start */
    g_hud_test = ok && !demo_done && file_exists(CPL_ARROWS_TEST_ON);
    if (g_hud_test) demo_done = 1;
    g_hud_bar_on = !file_exists(CPL_ARROWS_BAR_OFF); g_hud_bar_sent = -1; g_hud_bar_span = 0;
    g_hud_street_on = ok && file_exists(CPL_ARROWS_STREET_ON); g_hud_street[0] = 1; g_hud_street[1] = 0;
    g_hud_lanes_on = ok && file_exists(CPL_LANES_ON); g_hud_lane_sig = 1;
    if (ok) { hud_near_read(); g_hud_near_was = -1; g_hud_hidden_at = -100000; }
    if (ok) clog_val("cluster arrows: lanes (lanes.on)", g_hud_lanes_on);
    if (ok) clog_val("cluster arrows: street names (arrows-street.on)", g_hud_street_on);
    g_hud_test_at = mono_ms();
    if (g_hud_own.area) g_hud_at = g_hud_own; else g_hud_own = g_hud_at;
    g_hud_unfound = 0; g_hud_retry_ms = 0; g_hud_retries = 0;
    if (ok && g_hud_look != 1) { g_hud_look = 1; if (spawn(&hud_look_thread) != 0) g_hud_look = 2; }
}
/* Session end: the phone's guidance is over (cicplay), one more tick takes the arrow away. The wrapped entry stays: answers
 * may still come, and it only counts. */
static void hud_restore() { if (g_hud_shown || g_hud_q.n) hmi_post(JOB_VOICE); }

/* ---- steering-wheel single-button hooks (CPTTButton1 + CTelephoneButton) ----
 * Both proxies share the same SH4 handler layout (ptt_scan.h, no build table):
 *   valid(this,0) -> decode(msg, this+124, 3) -> valid(this,1) -> notify(this+80, this) -> notify(this+112, this)
 * Defaults:
 *   - mfl_voice (CPTTButton1): siri (while CarPlay is shown or voice 0x31 is active; BMW voice otherwise)
 *   - mfl_tel (CTelephoneButton): call (answer/end active CarPlay call even when hidden/camera,
 *     open CarPlay Phone when idle while CarPlay is shown; BMW phone otherwise)
 * Any single-button action from CPLSET/buttons.txt can be assigned to either button (or stock to disable). */
struct PttFnsAt { unsigned long handler; PttFns f; };
struct MflBtnState {
    PttFnsAt fns;
    const PttFnsAt* volatile b;
    unsigned long* slot;
    int swallowed;       /* press consumed by CarPlay (also consume release) */
    int held_btn_p1;     /* AP_BUTTON_* + 1 sent down, 0 = none */
    int cic_home_armed;  /* fire CIC Home on release */
    int cic_down;        /* last value the original handler decoded (stock CIC) */
    unsigned long down_ms;   /* when it went down with no call: held 1.5 s, the phone button switches the arrows */
    unsigned long ring_ms;   /* when it went down while a call rang: let go before 1.5 s accepts, later declines */
    unsigned long accept_ms; /* 2027.1.40: let go once while it rang: accepts after TEL_DOUBLE_MS unless pressed again (voicemail) */
};
enum { CPL_TEL_HOLD_MS = 1500, TEL_DOUBLE_MS = 500 };
/* 2027.1.41, Settings "Phone button" (tel-answer.txt): what it does while a call rings. 0 hold or double press declines,
 * 1 answers only, 2 hold declines, 3 double press declines. A press always answers. */
static int tel_answer_mode() {
    char b[4] = {0};
    int fd = open(CPL_TEL_ANSWER_TXT, 0 /* O_RDONLY */, 0);
    if (fd >= 0) { if (read(fd, b, 1) != 1) b[0] = 0; close(fd); }
    return b[0] >= '1' && b[0] <= '3' ? b[0] - '0' : 0;
}
static int tel_hold_declines(int m) { return m == 0 || m == 2; }
static int tel_double_declines(int m) { return m == 0 || m == 3; }
static const char kPttVtable[] = "_ZTVN22CPxyControlElementsMFL11CPTTButton1E";
static const char kTelVtable[] = "_ZTVN22CPxyControlElementsMFL16CTelephoneButtonE";
static MflBtnState g_ptt;
static MflBtnState g_tel;
static int tel_call_state() { return g_cp_call_state ? g_cp_call_state() : CPL_CALL_IDLE; }
static void hud_phone_hold();
/* The steering phone button held 1.5 s or more with no call, whoever had it (car test 19: the wheel's long push never
 * reached us). */
static void tel_hold_check(MflBtnState* st, int v) {
    if (st != &g_tel) return;
    unsigned long now = (unsigned long)mono_ms();
    if (v == 1) { st->down_ms = tel_call_state() == CPL_CALL_IDLE ? (now | 1UL) : 0; return; }
    if (v == 0 && st->down_ms && now - st->down_ms >= (unsigned long)CPL_TEL_HOLD_MS && tel_call_state() == CPL_CALL_IDLE)
        hud_phone_hold();
    st->down_ms = 0;
}
static int tui_code_ptr(unsigned long a) {
#ifdef __SH__
    if (a & 1UL) return 0;
#endif
    return a >= 0x08000000UL && a < 0x0a000000UL;
}
/* ---- Clamp R: the session ends with the car's accessory power, as BMW's own Bluetooth phones do (cpl_clamp.h, from
 * wdijahah's 2026.12.19) ----
 * HmiMain's CPxyVehicle::CClampStatus handler (vtable slot 8) is hooked for the plugin's life, sessions or not. HmiMain's
 * handler runs first; a status it took (message type 0x0c, the property valid at +0x64) gives Clamp R, the int after the
 * property's first data field (+0x7c + 4). Clamp R off starts the delay (offdelay.txt, read at each Connect); Clamp R on
 * within it keeps the session; after it the session ends as Disconnect does. Clamp R on again after such an end connects
 * once more, through Auto-open. Not followed with clamp.off. Unlike wdijahah's, the phone is not paused in the delay
 * (ours has no Now Playing reader for it). */
static const char kClampVtable[] = "_ZTVN11CPxyVehicle12CClampStatusE";
static unsigned long* g_clamp_slot = 0;
static unsigned long g_clamp_orig = 0;
static CplClamp g_clamp;                         /* under g_auto_mtx */
static volatile int g_clamp_again = 0;           /* Clamp R came on after a session it ended: connect once more */
static volatile long g_clamp_again_ms = 0;
static volatile long g_clamp_delay_ms = CPL_OFF_DELAY_DEFAULT_S * 1000L;
static int g_clamp_raw = -1;                     /* the last value seen, for the log */
static int g_clamp_said = 0;                     /* the hook could not go in (or clamp.off): said, not tried again */
static int clamp_busy() { return g_cp_busy && g_cp_busy(); }
/* offdelay.txt: at each Connect and Disconnect, and when the hook goes in. */
static void clamp_delay_load() {
    char b[16]; int n = 0;
    int fd = open(CPL_OFF_DELAY_TXT, 0 /* O_RDONLY */, 0);
    if (fd >= 0) { n = read(fd, b, sizeof b - 1); close(fd); }
    b[n > 0 ? n : 0] = 0;
    int s = cpl_clamp_delay_s(fd >= 0 && n > 0 ? b : 0, CPL_OFF_DELAY_DEFAULT_S, CPL_OFF_DELAY_MAX_S);
    if (g_clamp_delay_ms != s * 1000L) clog_val("Clamp R: disconnect delay (s)", s);
    g_clamp_delay_ms = s * 1000L;
}
static void clamp_end(const char* why) {
    g_bye = 1; g_usb_again = 0; g_clamp_again = 0;
    if (clamp_busy() && g_cp_input) g_cp_input(CICPLAY_IN_BYEBYE, 0, 0);
    clog(why);
}
static void clamp_act(int act) {
    if (act == CPL_CLAMP_END) clamp_end("[cpl.clamp.off] Clamp R off: CarPlay disconnected");
    else if (act == CPL_CLAMP_HOLD) clog("[cpl.clamp.off_call] Clamp R off in a call: the disconnect delay starts when the call ends");
    else if (act == CPL_CLAMP_WAIT) clog_val("[cpl.clamp.wait] Clamp R off: CarPlay disconnects in (s)", (int)(g_clamp_delay_ms / 1000L));
    else if (act == CPL_CLAMP_RESUME) clog("[cpl.clamp.back] Clamp R on within the delay: CarPlay stays");
    else if (act == CPL_CLAMP_AGAIN) {
        g_clamp_again_ms = mono_ms(); g_clamp_again = 1;
        clog("[cpl.clamp.on] Clamp R on after its disconnect: CarPlay connects again (Auto-open)");
    }
}
static int clamp_hook(void* self, void* msg) {
    int rc = ((MsgHandler)g_clamp_orig)(self, msg);
    if (rc != 1 || !self || !msg || *((const unsigned char*)msg + 8) != 0x0c || !g_auto_ready) return rc;
    const unsigned char* p = (const unsigned char*)self;
    if (*(const int*)(p + 0x64) == 0) return rc;             /* m_bValid */
    int value = *(const int*)(p + 0x7c + 4);
    if (value != g_clamp_raw) { g_clamp_raw = value; clog_val("[cpl.clamp] Clamp R (1 on, 0 off, other: not valid)", value); }
    int busy = clamp_busy();
    int call = busy && tel_call_state() != CPL_CALL_IDLE;
    long now = mono_ms();
    pthread_mutex_lock(g_auto_mtx);
    int act = cpl_clamp_seen(&g_clamp, value, busy, call, now, g_clamp_delay_ms);
    pthread_mutex_unlock(g_auto_mtx);
    clamp_act(act);
    return rc;
}
/* Auto-open thread, each pass: the delay's end, and the end of a call that held it over. */
static void clamp_tick() {
    if (!g_auto_ready || !g_clamp_slot) return;
    int busy = clamp_busy();
    int call = busy && tel_call_state() != CPL_CALL_IDLE;
    long now = mono_ms();
    pthread_mutex_lock(g_auto_mtx);
    int act = cpl_clamp_tick(&g_clamp, busy, call, now, g_clamp_delay_ms);
    pthread_mutex_unlock(g_auto_mtx);
    clamp_act(act);
}
/* Connect or Disconnect: what Clamp R did before is the user's now. */
static void clamp_user() {
    g_clamp_again = 0;
    clamp_delay_load();
    if (!g_auto_ready) return;
    pthread_mutex_lock(g_auto_mtx); cpl_clamp_user(&g_clamp); pthread_mutex_unlock(g_auto_mtx);
}
static void clamp_install(void* self) {
    if (g_clamp_slot || g_clamp_said || !self || !iba_profile_select()) return;   /* the proxy does not change: once */
    if (file_exists(CPL_CLAMP_OFF)) { g_clamp_said = 1; clog("clamp.off: CarPlay stays connected when the car is switched off"); return; }
    unsigned long* vt = (unsigned long*)dlsym(self, kClampVtable);
    unsigned long* slot = vt ? vt + 8 : 0;           /* vtable symbol + 32 bytes */
    unsigned long h = slot ? *slot : 0;
    if (!h || !tui_code_ptr(h)) {                    /* no such proxy, or not HmiMain's handler there */
        g_clamp_said = 1;
        char t[128]; unsigned n = put_str(t, 0, "[cpl.clamp.no_hook] Clamp R not followed: vtable ");
        n = put_hex(t, n, (unsigned long)vt); n = put_str(t, n, " entry "); n = put_hex(t, n, h); t[n] = 0; clog(t);
        return;
    }
    clamp_delay_load();
    g_clamp_orig = h; g_clamp_slot = slot; *slot = (unsigned long)&clamp_hook;   /* one aligned store */
    clog("Clamp R followed (CPxyVehicle::CClampStatus)");
}
static void clamp_restore() {
    if (g_clamp_slot && *g_clamp_slot == (unsigned long)&clamp_hook) *g_clamp_slot = g_clamp_orig;
    g_clamp_slot = 0;
}
static int g_tk_appmgr_ready();
/* Whether CarPlay takes a steering-wheel button set to act now. */
static int btn_act_ready(int act) {
    if (act == CPL_ACT_STOCK) return 0;
    if (act == CPL_ACT_CIC_HOME) return g_tk_appmgr_ready() && g_live_disp && !g_cam;
    if (!g_cp_input) return 0;
    if (act == CPL_ACT_SIRI) return voice_lib() && voice_session() && (g_live_disp || g_v.st != V_IDLE);
    if (!g_cp_busy || !g_cp_busy()) return 0;
    if (act == CPL_ACT_CALL) return tel_call_state() != CPL_CALL_IDLE || (g_live_disp && !g_cam)
                                    || (g_cp_calls && g_cp_calls(-1) > 0 && !g_cam);   /* the recent calls in the cluster */
    if (act == CPL_ACT_CALL_ONLY) return tel_call_state() != CPL_CALL_IDLE;
    if (act == CPL_ACT_CALL_ACCEPT || act == CPL_ACT_CALL_END || act == CPL_ACT_MUTE)
        return tel_call_state() != CPL_CALL_IDLE || (g_live_disp && !g_cam);
    if (act == CPL_ACT_PLAY_PAUSE || act == CPL_ACT_PLAY || act == CPL_ACT_PAUSE ||
        act == CPL_ACT_NEXT || act == CPL_ACT_PREV)
        return 1;
    return g_live_disp && !g_cam;
}
static int mfl_btn_take(const MflBtnState* st, int btn_id) {
    int act = (int)btn_cfg()->action[btn_id];
    if (act == CPL_ACT_STOCK || st->cic_down) return 0;
    if (st->swallowed) return 1;
    return btn_act_ready(act);
}
static void mfl_btn_release_held(MflBtnState* st, const char* tag, const char* why) {
    int held = st->held_btn_p1;
    st->swallowed = 0;
    st->held_btn_p1 = 0;
    st->cic_home_armed = 0;
    if (!held) return;
    int btn = held - 1;
    int rc = g_cp_input ? g_cp_input(CICPLAY_IN_BUTTON, btn, 0) : -1;
    if (g_logs) {
        char b[128]; unsigned n = put_str(b, 0, "KEY "); n = put_str(b, n, tag);
        n = put_str(b, n, " -> btn "); n = put_int(b, n, btn); n = put_str(b, n, " up (");
        n = put_str(b, n, why); n = put_str(b, n, "), rc"); b[n] = 0; clog_val(b, rc);
    }
}
/* The phone button, no call: the wheel list shows the phone's recent calls for a while (calls-list.on); the wheel moves the
 * mark, a push calls the marked one, the back arrow or 8 s without a step gives the songs back. */
static void calls_list_open() {
    if (!g_cp_calls) return;
    int n = g_cp_calls(1);
    g_calls_shown = n > 0;
    /* car test 26: the list off until a turn showed BMW's song rows in the pop-up; now open at once, the first call marked */
    if (n > 0) { g_ki_list.on = 1; g_ki_list.at = 0; g_ki_list.ms = (unsigned long)mono_ms(); clog_val("recent calls: in the wheel list, entries", n); pop_request("phone button"); }
}
static void mfl_btn_press(MflBtnState* st, int btn_id, const char* tag) {
    int act = (int)btn_cfg()->action[btn_id];
    st->swallowed = 1;
    if (act == CPL_ACT_CIC_HOME) {
        st->cic_home_armed = 1;
        clog_btn_action(tag, "cic_home", "down (on release)", 0);
        return;
    }
    if (act == CPL_ACT_CALL || act == CPL_ACT_CALL_ONLY) {
        int cs = tel_call_state();
        if (cs == CPL_CALL_ACTIVE) {
            int rc = g_cp_input(CICPLAY_IN_BUTTON, AP_BUTTON_CALL_END, 1);
            if (rc == 0) st->held_btn_p1 = AP_BUTTON_CALL_END + 1;
            clog_btn_action(tag, "call_end", "down", rc);
        } else if (cs == CPL_CALL_RINGING && st->accept_ms && (unsigned long)mono_ms() - st->accept_ms < (unsigned long)TEL_DOUBLE_MS
                   && tel_double_declines(tel_answer_mode())) {
            st->accept_ms = 0; st->ring_ms = 0;            /* a double press: declined, the iPhone sends it to voicemail (owner) */
            int rc = g_cp_input(CICPLAY_IN_BUTTON, AP_BUTTON_CALL_END, 1);
            g_cp_input(CICPLAY_IN_BUTTON, AP_BUTTON_CALL_END, 0);
            clog_btn_action(tag, "call_decline (double press: voicemail)", "down", rc);
        } else if (cs == CPL_CALL_RINGING) {
            st->ring_ms = (unsigned long)mono_ms() | 1UL;  /* car test 22: let go soon accepts, held 1.5 s declines */
            clog_btn_action(tag, "call ringing", "down (let go: accept, hold 1.5 s: decline)", 0);
        } else if (act == CPL_ACT_CALL) {
            if (g_live_disp) {                             /* CarPlay on the screen: its phone app too */
                int rc = g_cp_input(CICPLAY_IN_REQUEST_UI, CPL_UI_PHONE, 0);
                clog_btn_action(tag, "phone", "", rc);
            }
            calls_list_open();
        }
        return;
    }
    int ui_id = btn_action_ui(act);
    if (ui_id >= 0) {
        int rc = g_cp_input(CICPLAY_IN_REQUEST_UI, ui_id, 0);
        clog_btn_action(tag, cpl_action_name(act), "", rc);
        return;
    }
    int hid = btn_action_hid(act);
    if (hid >= 0) {
        int rc = g_cp_input(CICPLAY_IN_BUTTON, hid, 1);
        if (rc == 0) {
            st->held_btn_p1 = hid + 1;
            if (hid == AP_BUTTON_SIRI) voice_ptt_kick();
        }
        clog_btn_action(tag, cpl_action_name(act), "down", rc);
    }
}
static void mfl_btn_up(MflBtnState* st, const char* tag) {
    if (st->ring_ms) {
        int mode = tel_answer_mode();
        int decline = tel_hold_declines(mode) && (unsigned long)mono_ms() - st->ring_ms >= (unsigned long)CPL_TEL_HOLD_MS;
        st->ring_ms = 0;
        if (!decline && !tel_double_declines(mode)) {      /* no double press to wait for: it answers now */
            int rc = g_cp_input ? g_cp_input(CICPLAY_IN_BUTTON, AP_BUTTON_CALL_ACCEPT, 1) : -1;
            if (g_cp_input) g_cp_input(CICPLAY_IN_BUTTON, AP_BUTTON_CALL_ACCEPT, 0);
            clog_btn_action(tag, "call_accept", "up", rc);
        } else if (decline) {
            int rc = g_cp_input ? g_cp_input(CICPLAY_IN_BUTTON, AP_BUTTON_CALL_END, 1) : -1;
            if (g_cp_input) g_cp_input(CICPLAY_IN_BUTTON, AP_BUTTON_CALL_END, 0);
            clog_btn_action(tag, "call_decline (held)", "up", rc);
        } else {
            st->accept_ms = (unsigned long)mono_ms() | 1UL;   /* accepted in tel_double_tick, unless a second press comes */
            clog_btn_action(tag, "call ringing", "up (accepts in 0.5 s, press again: voicemail)", 0);
        }
    }
    int do_cic_home = st->cic_home_armed;
    mfl_btn_release_held(st, tag, "key up");
    if (do_cic_home) {
        int here = g_iba_tid != -1 && pthread_self() == g_iba_tid && !g_in_auto_tick;
        if (here) tui_go_cic_home("mfl -> CIC Home");
        else if (!hmi_post(JOB_CIC_HOME)) clog("[cpl.buttons.drop] mfl cic_home: executor not woken");
    }
}
static int mfl_btn_hook(MflBtnState* st, int btn_id, const char* tag, const char* cic_tag, void* self, void* msg) {
    const PttFnsAt* b = st->b;
    int status = *((const unsigned char*)msg + 8) == 12;
    if (!status || !mfl_btn_take(st, btn_id)) {
        int rc = ((MsgHandler)b->handler)(self, msg);
        if (status) {
            int v = *((const unsigned char*)self + 124);
            if (v != st->cic_down) { st->cic_down = v; clog_val(cic_tag, v); tel_hold_check(st, v); }
        }
        return rc;
    }
    typedef void (*Valid)(void*, int);
    typedef int (*Decode)(void*, void*, int);
    ((Valid)b->f.valid)(self, 0);
    if (!((Decode)b->f.decode)(msg, (char*)self + 124, 3)) return 0;   /* as the original */
    ((Valid)b->f.valid)(self, 1);
    int v = *((const unsigned char*)self + 124);
    if (v == 0 || (v == 1 && !st->swallowed)) tel_hold_check(st, v);
    if (v == 1 && !st->swallowed) {
        mfl_btn_press(st, btn_id, tag);
    } else if (v == 0 && st->swallowed) {
        mfl_btn_up(st, tag);
    } else if (v != 0 && v != 1) {
        clog_val(tag, v);
    }
    return 1;
}
/* HMI thread, every tick: a single press while it rang accepts once no second press came. */
static void tel_double_tick(unsigned long now) {
    if (!g_tel.accept_ms || now - g_tel.accept_ms < (unsigned long)TEL_DOUBLE_MS) return;
    g_tel.accept_ms = 0;
    if (tel_call_state() != CPL_CALL_RINGING || !g_cp_input) return;
    int rc = g_cp_input(CICPLAY_IN_BUTTON, AP_BUTTON_CALL_ACCEPT, 1);
    g_cp_input(CICPLAY_IN_BUTTON, AP_BUTTON_CALL_ACCEPT, 0);
    clog_btn_action("tel_mfl", "call_accept", "", rc);
}
static int ptt_hook(void* self, void* msg) {
    int rc = mfl_btn_hook(&g_ptt, CPL_BTN_MFL_VOICE, "ptt", "KEY ptt (BMW voice control)", self, msg);
    pop_here("voice button", 1);
    return rc;
}
static int tel_hook(void* self, void* msg) {
    int rc = mfl_btn_hook(&g_tel, CPL_BTN_MFL_TEL, "tel_mfl", "KEY tel_mfl (BMW phone)", self, msg);
    pop_here("phone button", 1);
    return rc;
}
static void mfl_btn_install(MflBtnState* st, int btn_id, const char* vtable_sym, MsgHandler hook_fn,
                            void* self, const char* name, const char* no_vt_code, const char* bad_h_code) {
    if (st->slot) return;
    int act = (int)btn_cfg()->action[btn_id];
    char t[192]; unsigned n;
    if (act == CPL_ACT_STOCK) {
        n = put_str(t, 0, name); n = put_str(t, n, " hook disabled by config (stock)"); t[n] = 0; clog(t);
        return;
    }
    if (act == CPL_ACT_SIRI && !voice_lib()) {
        n = put_str(t, 0, name); n = put_str(t, n, ": libcicplay without voice -> no hook"); t[n] = 0; clog(t);
        return;
    }
    unsigned long* vt = self ? (unsigned long*)dlsym(self, vtable_sym) : 0;
    unsigned long* slot = vt ? vt + 8 : 0;                 /* vtable symbol + 32 bytes */
    unsigned long h = slot ? *slot : 0;
    if (!tui_code_ptr(h)) {
        n = put_str(t, 0, no_vt_code); n = put_str(t, n, " "); n = put_str(t, n, name);
        n = put_str(t, n, " hook disabled: vtable "); n = put_hex(t, n, (unsigned long)vt);
        n = put_str(t, n, " entry "); n = put_hex(t, n, h); t[n] = 0; clog(t);
        return;
    }
    PttFns f = {0, 0, 0};
    int why = ptt_scan((const unsigned char*)h, PTT_SCAN_BYTES, h, &f);
    if (why != PTT_SCAN_OK) {
        n = put_str(t, 0, bad_h_code); n = put_str(t, n, " "); n = put_str(t, n, name);
        n = put_str(t, n, " hook disabled: handler "); n = put_hex(t, n, h);
        n = put_str(t, n, " why "); n = put_int(t, n, why); t[n] = 0; clog(t);
        if (g_logs) {
            const unsigned long* c = (const unsigned long*)h;
            n = put_str(t, 0, name); n = put_str(t, n, " handler:");
            for (unsigned i = 0; i < 16; ++i) { t[n++] = ' '; n = put_hex(t, n, c[i]); }
            t[n] = 0; clog(t);
        }
        return;
    }
    /* field by field: avoid 12-byte struct copy sfunc (__movstrSI12_i4) on SH4 */
    st->fns.handler = h; st->fns.f.valid = f.valid; st->fns.f.decode = f.decode; st->fns.f.notify = f.notify;
    st->b = &st->fns; st->slot = slot; *slot = (unsigned long)hook_fn;   /* one aligned store */
    n = put_str(t, 0, name); n = put_str(t, n, " hook installed (-> "); n = put_str(t, n, cpl_action_name(act));
    n = put_str(t, n, "): handler "); n = put_hex(t, n, h);
    n = put_str(t, n, " valid "); n = put_hex(t, n, f.valid); n = put_str(t, n, " decode "); n = put_hex(t, n, f.decode);
    n = put_str(t, n, " notify "); n = put_hex(t, n, f.notify); t[n] = 0; clog(t);
}
static void mfl_btn_restore(MflBtnState* st, MsgHandler hook_fn, const char* tag) {
    if (st->slot) {
        if (*st->slot == (unsigned long)hook_fn) *st->slot = st->b->handler;
        st->slot = 0;
    }
    if (st->swallowed || st->held_btn_p1) mfl_btn_release_held(st, tag, "session end");
    st->cic_down = 0;
}
static void ptt_install(void* self) {
    mfl_btn_install(&g_ptt, CPL_BTN_MFL_VOICE, kPttVtable, &ptt_hook, self, "ptt",
                    "[cpl.ptt.no_vtable]", "[cpl.ptt.bad_handler]");
}
static void ptt_restore() { mfl_btn_restore(&g_ptt, &ptt_hook, "ptt"); }
static void tel_install(void* self) {
    mfl_btn_install(&g_tel, CPL_BTN_MFL_TEL, kTelVtable, &tel_hook, self, "tel",
                    "[cpl.tel.no_vtable]", "[cpl.tel.bad_handler]");
}
static void tel_restore() { mfl_btn_restore(&g_tel, &tel_hook, "tel_mfl"); }
/* The scroll wheel's short push (roller_hook): its mfl_wheel_press action as a tap, down and up at once. */
static MflBtnState g_rol_btn;
static int roller_push_ok() {
    int act = (int)btn_cfg()->action[CPL_BTN_MFL_WHEEL_PRESS];
    if (act == CPL_ACT_PLAY_PAUSE || act == CPL_ACT_PLAY || act == CPL_ACT_PAUSE ||
        act == CPL_ACT_NEXT || act == CPL_ACT_PREV)
        return roller_source_ok();
    return btn_act_ready(act);
}
static void roller_push_send() {
    mfl_btn_press(&g_rol_btn, CPL_BTN_MFL_WHEEL_PRESS, "roller push");
    mfl_btn_up(&g_rol_btn, "roller push");
}

/* ---- TerminalUI hardkeys (MENU, OPTION, MEDIA, RADIO, TEL, NAV) ----
 * Runtime-resolved with no per-build address tables (tui_key_scan.h):
 *   - _ZTV23CTerminalUIInputHandler word 5 (+0x14): CTerminalUIInputHandler::handleKeyCode(
 *       this, keyCode, bPressed, bLong, int* steps), verified by tui_key_check_handler().
 *   - _ZN14CHmiMainMenuL615controllerEventEPK9CHmiEvent: scanned by tui_key_scan_appmgr() for
 *       CHmiApplicationManager::getInstance(); runtime-verified against
 *       _ZTV22CHmiApplicationManager + 8 and valid vtable +0x14 (setActiveApp(15)).
 *
 * Safety:
 *   - CHmiApplicationManager is always resolved (also used by the OEM exit icon).
 *   - If all 6 TUI hardkeys are configured to stock, _ZTV23CTerminalUIInputHandler is not hooked.
 *   - If CHmiApplicationManager resolution fails: MENU and any cic_home binding stay stock CIC so
 *     the user is never stranded without a CIC Home button; all other hardkeys still run.
 *   - Only active while CarPlay is shown on screen (g_live_disp && !g_cam). Outside CarPlay
 *     every key passes straight to HmiMain's original handler.
 *   - Installed at Connect (keys_install), restored at session end and destroy (keys_restore). */
static const char kTuiKeyVtable[] = "_ZTV23CTerminalUIInputHandler";
static const char kMainMenuCtrlEv[] = "_ZN14CHmiMainMenuL615controllerEventEPK9CHmiEvent";
static const char kAppMgrVtable[] = "_ZTV22CHmiApplicationManager";
enum {
    CIC_KEY_MENU   = 1,
    CIC_KEY_OPTION = 3,
    CIC_KEY_MEDIA  = 4,   /* CD / MEDIA hardkey */
    CIC_KEY_RADIO  = 5,   /* RADIO hardkey */
    CIC_KEY_TEL    = 6,   /* TEL hardkey */
    CIC_KEY_NAV    = 7,   /* NAV hardkey */
    CIC_APP_MAINMENU = 15
};
typedef int (*TuiKeyFn)(void*, unsigned, int, int, int*);
struct TuiKeyState {
    unsigned long orig;
    unsigned long* slot;
    unsigned long get_appmgr;
    unsigned long appmgr_vptr;
    unsigned long set_fn;    /* HmiMain's setActiveApp (vtable +0x14) as checked, also while nav_mm's hook is in it */
    unsigned long ctrl_ev;   /* CHmiMainMenuL6::controllerEvent, for nav_key_scan */
    int appmgr_ok;
};
struct TuiKeySlot {
    int swallowed;       /* press consumed by CarPlay (also consume release) */
    int held_btn_p1;     /* AP_BUTTON_* + 1 sent down, 0 = none */
    int cic_home_armed;  /* fire tui_go_cic_home() on release */
    int outside_armed;   /* nav_outside: open CarPlay's page on release */
};
static TuiKeyState g_tk;
static TuiKeySlot g_tui_slots[CPL_BTN_TUI_COUNT];
/* nav_outside from the main menu (nav_mm_*, after tui_key_restore). */
static int nav_mm_set_hook(void* self, int app);
struct NavMmState {
    unsigned long orig;               /* what the entry held (HmiMain's setActiveApp); kept after restore */
    unsigned long* slot;              /* _ZTV22CHmiApplicationManager + 0x1c while hooked */
    unsigned long ra[NAV_MAX_SITES];  /* return addresses of the NAV function's setActiveApp calls */
    int app[NAV_MAX_SITES];           /* the application each one opens */
    int nsites, scanned;
    unsigned long sw_lo, sw_hi;       /* the main-menu key switch (NAV's scan): its setActiveApp 6 is the MEDIA key */
};
static NavMmState g_nm;
static volatile long g_nm_last_ms = 0;  /* mono_ms of the last NAV taken from the main menu, 0 none */
static volatile long g_nm_eat_ms = 0;   /* same, until NAV's release: its repeats and release are not CarPlay's */
static int g_tk_appmgr_ready() { return g_tk.appmgr_ok; }
static void tui_keys_release(const char* why) {
    for (int i = 0; i < CPL_BTN_TUI_COUNT; ++i) {
        int held = g_tui_slots[i].held_btn_p1;
        g_tui_slots[i].swallowed = 0;
        g_tui_slots[i].held_btn_p1 = 0;
        g_tui_slots[i].cic_home_armed = 0;
        g_tui_slots[i].outside_armed = 0;
        if (!held) continue;
        int btn = held - 1;
        int rc = g_cp_input ? g_cp_input(CICPLAY_IN_BUTTON, btn, 0) : -1;
        if (g_logs) {
            char b[112]; unsigned n = put_str(b, 0, "KEY "); n = put_str(b, n, cpl_button_name(i));
            n = put_str(b, n, " released ("); n = put_str(b, n, why); n = put_str(b, n, "), rc");
            b[n] = 0; clog_val(b, rc);
        }
    }
}
static int tui_go_cic_home(const char* why) {
    if (!g_tk.appmgr_ok || !g_tk.get_appmgr || !g_tk.appmgr_vptr) return 0;
    typedef void* (*GetAppMgr)();
    typedef void (*SetActiveApp)(void*, int);
    void* mgr = ((GetAppMgr)g_tk.get_appmgr)();
    if (!mgr || *(unsigned long*)mgr != g_tk.appmgr_vptr) {
        clog("[cpl.tui_key.appmgr_vptr] CIC Home aborted: appmgr vptr mismatch");
        return 0;
    }
    unsigned long fn = g_tk.set_fn;
    if (!tui_code_ptr(fn)) {
        clog("[cpl.tui_key.appmgr_fn] CIC Home aborted: bad setActiveApp slot");
        return 0;
    }
    tilt_release(why);
    tui_keys_release(why);
    g_live_user = 0; g_focus_left = 1;
    if (g_logs) {
        char b[96]; unsigned n = put_str(b, 0, why); n = put_str(b, n, " (setActiveApp 15)"); b[n] = 0;
        clog(b);
    }
    ((SetActiveApp)fn)(mgr, CIC_APP_MAINMENU);
    return 1;
}
/* popups.on: while page 410 is shown it asks HmiMain for TERMINALUI_FULLSCREEN, the stock TUI's whole-screen mode, so
 * the desktop puts no level column and title beside it. CPeerL6ToolTUIBackground is CPeerL6ToolBackground plus four
 * CGfxBitmap members, the stock TUI's side panels: one method lays them out, one frees and one loads them, one passes
 * the peer's alpha on to them, one paints them in full screen. HmiMain calls these through the class's second base,
 * at +0x24, whose part of the vtable group (from word 61) holds thunks that move `this` back and jump to the method,
 * so both parts are hooked; the hooks log their first calls and call the methods themselves, never a thunk: a thunk
 * finds its method through r12, which must hold HmiMain's GOT, and here holds ours. With popups.on the base class's load runs (pictures not
 * loaded); in full screen its paint does too, and the four pictures are set to alpha 0 (again after each alpha call).
 * In full screen HmiMain hands MENU to the page too, so it does what buttons.txt says. */
enum { FS_PAGE = 410, TUI_PROP_FULLSCREEN = 13, FS_SIZE_SLOT = 25, FS_BMP_ALPHA = 9, FS_TOP2 = 61 };
enum { FS_LAYOUT, FS_FREE, FS_LOAD, FS_ALPHA, FS_PAINT, FS_SLOTS };
/* [0] the primary part, [1] the second base's; from the vtable symbol (offset-to-top and typeinfo first) */
static const int kFsSlot[2][FS_SLOTS] = {{26, 27, 28, 31, 42}, {117, 118, 119, 101, 72}};
static const int kFsSame[2][FS_SLOTS][2] = {{{23, 29}, {23, 29}, {23, 29}, {30, 32}, {41, 44}},
                                            {{116, 120}, {116, 120}, {116, 120}, {100, 102}, {71, 73}}};   /* the base's too */
static const char* const kFsName[FS_SLOTS] = {"layout", "free", "load", "alpha", "paint"};
struct FsState { int on; int looked; unsigned long* vt; long top2; unsigned long orig[2][FS_SLOTS];
                 unsigned long base[FS_SLOTS]; int calls[FS_SLOTS]; unsigned long bmp_vptr; void* hidden; int pic_logs; };
static FsState g_fs;
typedef void (*ParcelFromBool)(void*, bool);
typedef void (*ParcelDtor)(void*);
typedef void (*SetPropertyFn)(void*, unsigned, unsigned, const void*);
typedef void (*PeerFn)(void*, void*, void*, void*);
typedef int (*PeerSizeFn)(void*);
typedef void (*BmpAlphaFn)(void*, unsigned);
static ParcelFromBool g_fs_parcel;
static ParcelDtor g_fs_parcel_dtor;
static SetPropertyFn g_fs_set;
static int fs_hooked() { return g_fs.vt != 0; }
static void fs_pic_log(const char* what, void* self, int v) {
    if (g_fs.pic_logs >= 12) return;
    g_fs.pic_logs++;
    char t[120]; unsigned n = put_str(t, 0, "TUI background pictures: "); n = put_str(t, n, what);
    n = put_str(t, n, " self="); n = put_hex(t, n, (unsigned long)self); n = put_str(t, n, " ");
    n = put_int(t, n, v); t[n] = 0; clog(t);
}
/* The four pictures are the last four CGfxBitmap members, evenly spaced, inside the object's size (slot 25). */
static int fs_pictures(void* self, unsigned char** out) {
    if (!g_fs.bmp_vptr || !fs_hooked() || !self) return 0;
    int size = ((PeerSizeFn)g_fs.vt[FS_SIZE_SLOT])(self);
    if (size < 0x400 || size > 0x4000) { fs_pic_log("object size refused", self, size); return 0; }
    const unsigned long* w = (const unsigned long*)self;
    int at[4], n = 0;
    for (int i = 0; i < size / 4; ++i) {
        if (w[i] != g_fs.bmp_vptr) continue;
        if (n == 4) { at[0] = at[1]; at[1] = at[2]; at[2] = at[3]; n = 3; }
        at[n++] = i * 4;
    }
    int stride = n == 4 ? at[1] - at[0] : 0;
    if (n != 4 || stride <= 0 || at[2] - at[1] != stride || at[3] - at[2] != stride || at[3] + stride > size) {
        fs_pic_log("four pictures not found, members", self, n);
        return 0;
    }
    for (int i = 0; i < 4; ++i) out[i] = (unsigned char*)self + at[i];
    return 1;
}
static void fs_pictures_alpha(void* self, unsigned alpha) {
    unsigned char* pic[4];
    if (!fs_pictures(self, pic)) return;
    for (int i = 0; i < 4; ++i) ((BmpAlphaFn)((*(unsigned long**)pic[i])[FS_BMP_ALPHA]))(pic[i], alpha);
    fs_pic_log("alpha set to", self, (int)alpha);
}
static void fs_hide(void* self) {
    if (!g_fs.on || self == g_fs.hidden) return;
    fs_pictures_alpha(self, 0);
    g_fs.hidden = self;
}
static void* fs_self(int part, void* obj) { return part ? (unsigned char*)obj + g_fs.top2 : obj; }
static void fs_call(int i, int part, void* obj, void* a, void* b, void* c, int use_base) {
    if (g_fs.calls[i] < 8) {
        g_fs.calls[i]++;
        char t[128]; unsigned n = put_str(t, 0, "TUI background "); n = put_str(t, n, kFsName[i]);
        n = put_str(t, n, part ? " via +0x24: self=" : ": self="); n = put_hex(t, n, (unsigned long)fs_self(part, obj));
        if (i == FS_PAINT && b) { n = put_str(t, n, " pass="); n = put_int(t, n, ((const unsigned char*)b)[9]); }
        if (i == FS_ALPHA) { n = put_str(t, n, " alpha="); n = put_int(t, n, (int)(unsigned long)a); }
        n = put_str(t, n, use_base ? " -> base class" : " -> own"); n = put_str(t, n, g_fs.on ? " (full screen)" : "");
        t[n] = 0; clog(t);
    }
    ((PeerFn)(use_base ? g_fs.base[i] : g_fs.orig[0][i]))(fs_self(part, obj), a, b, c);
}
/* Free always runs the class's own: CGfxBitmap's release only resets the handle, so pictures never loaded are fine. */
static void fs_hook(int i, int part, void* obj, void* a, void* b, void* c) {
    void* self = fs_self(part, obj);
    switch (i) {
    case FS_LAYOUT: fs_call(i, part, obj, a, b, c, 0); fs_hide(self); break;
    case FS_LOAD: fs_call(i, part, obj, a, b, c, file_exists(CPL_POPUPS_ON)); break;
    case FS_ALPHA:
        fs_call(i, part, obj, a, b, c, 0);
        if (g_fs.on && self == g_fs.hidden) fs_pictures_alpha(self, 0);   /* the call has just given them the peer's */
        break;
    case FS_PAINT: fs_hide(self); fs_call(i, part, obj, a, b, c, g_fs.on); break;
    default: fs_call(i, part, obj, a, b, c, 0);
    }
}
#define FS_HOOK(name, i, part) static void name(void* o, void* a, void* b, void* c) { fs_hook(i, part, o, a, b, c); }
FS_HOOK(fs_layout0, FS_LAYOUT, 0) FS_HOOK(fs_free0, FS_FREE, 0) FS_HOOK(fs_load0, FS_LOAD, 0)
FS_HOOK(fs_alpha0, FS_ALPHA, 0) FS_HOOK(fs_paint0, FS_PAINT, 0)
FS_HOOK(fs_layout1, FS_LAYOUT, 1) FS_HOOK(fs_free1, FS_FREE, 1) FS_HOOK(fs_load1, FS_LOAD, 1)
FS_HOOK(fs_alpha1, FS_ALPHA, 1) FS_HOOK(fs_paint1, FS_PAINT, 1)
#undef FS_HOOK
static const unsigned long kFsHook[2][FS_SLOTS] = {
    {(unsigned long)&fs_layout0, (unsigned long)&fs_free0, (unsigned long)&fs_load0, (unsigned long)&fs_alpha0,
     (unsigned long)&fs_paint0},
    {(unsigned long)&fs_layout1, (unsigned long)&fs_free1, (unsigned long)&fs_load1, (unsigned long)&fs_alpha1,
     (unsigned long)&fs_paint1}
};
/* The GOT a method sets up in its prologue: mova @(d,pc),r0; mov.l @(d,pc),r12; add r0,r12. */
static unsigned long fs_got(unsigned long fn) {
    const unsigned short* h = (const unsigned short*)fn;
    for (int k = 0; k + 2 < 16; ++k) {
        if ((h[k] >> 8) != 0xc7 || (h[k + 1] >> 8) != 0xdc || h[k + 2] != 0x3c0c) continue;
        unsigned long a0 = fn + 2 * k, a1 = a0 + 2;
        unsigned long r0 = (a0 & ~3UL) + 4 + (h[k] & 0xff) * 4;
        return r0 + *(const unsigned long*)((a1 & ~3UL) + 4 + (h[k + 1] & 0xff) * 4);
    }
    return 0;
}
/* Where a thunk of the second base goes: add #top,r4; mov.l @(d,pc),r3; add r12,r3; jmp @r3. */
static unsigned long fs_thunk_target(unsigned long t, long top, unsigned long got) {
    const unsigned short* h = (const unsigned short*)t;
    if (h[0] != (0x7400 | (top & 0xff)) || (h[1] >> 8) != 0xd3 || h[2] != 0x33cc || h[3] != 0x432b) return 0;
    unsigned long a = t + 2;
    return got + *(const unsigned long*)((a & ~3UL) + 4 + (h[1] & 0xff) * 4);
}
/* Called at bind, before page 410 is first shown in this session. */
static void fs_lookup() {
    g_fs.looked = 1;
    void* self = dlopen(0, 2);
    if (!self) return;
    g_fs_parcel = (ParcelFromBool)dlsym(self, "_ZN3bmw6ParcelC1Eb");
    g_fs_parcel_dtor = (ParcelDtor)dlsym(self, "_ZN3bmw6ParcelD1Ev");
    g_fs_set = (SetPropertyFn)dlsym(self, "_ZN3bmw9PluginApp11setPropertyEjjRKNS_6ParcelE");
    if (!g_fs_parcel || !g_fs_parcel_dtor || !g_fs_set) clog("popups.on: Parcel(bool), ~Parcel or setProperty not found");
    unsigned long* tui = (unsigned long*)dlsym(self, "_ZTV24CPeerL6ToolTUIBackground");
    unsigned long* base = (unsigned long*)dlsym(self, "_ZTV21CPeerL6ToolBackground");
    unsigned long* bmp = (unsigned long*)dlsym(self, "_ZTV10CGfxBitmap");
    if (bmp && tui_code_ptr(bmp[2 + FS_BMP_ALPHA])) g_fs.bmp_vptr = (unsigned long)(bmp + 2);   /* objects point 8 in */
    else clog("popups.on: CGfxBitmap's vtable not found: pictures not made transparent");
    int ok = tui && base;
    long top2 = ok ? (long)tui[FS_TOP2] : 0;
    ok = ok && top2 == (long)base[FS_TOP2] && top2 >= -128 && top2 < 0;
    for (int part = 0; ok && part < 2; ++part)
        for (int i = 0; ok && i < FS_SLOTS; ++i) {
            int k = kFsSlot[part][i], s0 = kFsSame[part][i][0], s1 = kFsSame[part][i][1];
            ok = tui[s0] == base[s0] && tui[s1] == base[s1] && tui[k] != base[k] && tui_code_ptr(tui[k]) &&
                 tui_code_ptr(base[k]);
        }
    unsigned long got = ok ? fs_got(tui[kFsSlot[0][FS_PAINT]]) : 0;
    ok = ok && got && got == fs_got(base[kFsSlot[0][FS_PAINT]]);
    for (int i = 0; ok && i < FS_SLOTS; ++i)   /* the hooks call the primary part's methods in place of these thunks */
        ok = fs_thunk_target(tui[kFsSlot[1][i]], top2, got) == tui[kFsSlot[0][i]];
    if (!ok) { clog("popups.on: the TUI background's vtable is not as expected: side panels stay"); return; }
    g_fs.top2 = top2;
    for (int part = 0; part < 2; ++part)
        for (int i = 0; i < FS_SLOTS; ++i) {
            g_fs.orig[part][i] = tui[kFsSlot[part][i]];
            if (!part) g_fs.base[i] = base[kFsSlot[0][i]];
        }
    for (int part = 0; part < 2; ++part)
        for (int i = 0; i < FS_SLOTS; ++i) tui[kFsSlot[part][i]] = kFsHook[part][i];   /* one aligned store each */
    g_fs.vt = tui;
    char t[112]; unsigned n = put_str(t, 0, "popups.on: TUI background hooked, vtable="); n = put_hex(t, n, (unsigned long)tui);
    n = put_str(t, n, " paint="); n = put_hex(t, n, g_fs.orig[0][FS_PAINT]); n = put_str(t, n, " paint via +0x24=");
    n = put_hex(t, n, g_fs.orig[1][FS_PAINT]); t[n] = 0; clog(t);
}
static void fs_unhook() {
    if (!fs_hooked()) return;
    for (int part = 0; part < 2; ++part)
        for (int i = 0; i < FS_SLOTS; ++i)
            if (g_fs.vt[kFsSlot[part][i]] == kFsHook[part][i]) g_fs.vt[kFsSlot[part][i]] = g_fs.orig[part][i];
    g_fs.vt = 0;
}
static void fs_request(int on) {
    if (!g_fs.looked) fs_lookup();
    if (!g_app || !g_fs_parcel || !g_fs_parcel_dtor || !g_fs_set) return;
    if (on) g_fs.on = 1;
    unsigned long parcel[16];   /* bmw::Parcel is 20 bytes */
    g_fs_parcel(parcel, on != 0);
    g_fs_set(g_app, FS_PAGE, TUI_PROP_FULLSCREEN, parcel);
    g_fs_parcel_dtor(parcel);
    g_fs.on = on;
    if (!on && g_fs.hidden) { fs_pictures_alpha(g_fs.hidden, 255); g_fs.hidden = 0; }
    clog_val("popups.on: TERMINALUI_FULLSCREEN asked for, value", on);
}
static void fs_off() { if (g_fs.on) fs_request(0); }
/* Only with a session: without one page 410 is the plugin's own page and needs its frame (and MENU alone would leave). */
static void fs_visible(int vis) {
    if (vis == 1 && !g_fs.on && g_cp_polling && file_exists(CPL_POPUPS_ON)) fs_request(1);
    else if (vis == 0 && g_fs.on) fs_request(0);
}
/* nav_outside. CarPlay's CIC application (CHmiApplicationManager word 15, the active one, as cam_app reads it): noted
 * each time page 410 becomes visible, -1 until then. */
static int g_cp_app_id = -1;
/* The application manager if it checks out (and its setActiveApp in *set_fn), else 0. */
static void* tui_appmgr(unsigned long* set_fn) {
    if (!g_tk.appmgr_ok || !g_tk.get_appmgr || !g_tk.appmgr_vptr) return 0;
    typedef void* (*GetAppMgr)();
    void* mgr = ((GetAppMgr)g_tk.get_appmgr)();
    if (!mgr || *(unsigned long*)mgr != g_tk.appmgr_vptr) return 0;
    if (set_fn) {
        *set_fn = g_tk.set_fn;              /* HmiMain's, not nav_mm's hook */
        if (!tui_code_ptr(*set_fn)) return 0;
    }
    return mgr;
}
static void nav_note_cp_app() {
    void* mgr = tui_appmgr(0);
    if (!mgr) return;
    int app = (int)((unsigned long*)mgr)[15];
    if (app < 0 || app == CIC_APP_MAINMENU || (app >= 11 && app <= 13) || app == g_cp_app_id) return;
    g_cp_app_id = app;
    clog_val("nav_outside: CarPlay's CIC application", app);
}
/* HMI thread, NAV released (nav_outside, CarPlay running but not on screen; the phone was asked for the screen on the
 * press): CarPlay's application in front if it is known and not already, then page 410 (EVENT_OPEN_CP, held back
 * over a camera view). The page's visibility then resumes the display (visible_event). */
static void nav_outside_open() {
    unsigned long fn = 0;
    void* mgr = tui_appmgr(&fn);
    int app = mgr ? (int)((unsigned long*)mgr)[15] : -1;
    clog_val("nav_outside: active CIC application", app);
    if (!g_live_user) g_focus_left = 1;
    if (mgr && g_cp_app_id >= 0 && app != g_cp_app_id) {
        typedef void (*SetActiveApp)(void*, int);
        clog_val("nav_outside: setActiveApp", g_cp_app_id);
        ((SetActiveApp)fn)(mgr, g_cp_app_id);
    }
    cam_event(g_app, EVENT_OPEN_CP);
    clog("nav_outside: CarPlay page asked for (EVENT_OPEN_CP)");
}
/* ---- CarPlay again after a BMW message (2027.1.31, car test 33) ----
 * A message of BMW's (Check Control, "select a gear"...) takes the screen from page 410; closed, HmiMain shows its AUX page,
 * not ours. HmiMain's windows are entries of one list in CHmiDesktop (disassembled from 1123S): desktop + 32 the first
 * node, node { next, prev, entry (inside the node) }, entry { container, type at 4, application at 16, closing at 60 }. Type 1 is an
 * application's own page, 9 the option menu. While CarPlay is shown the entries are noted; when it loses the screen with
 * its application still the active one, a new entry is the message, and once it is gone or closing CarPlay's page is opened
 * as the NAV key does it. Not when the user goes elsewhere (setActiveApp). Read only; HMI thread only; only in the build
 * whose addresses are known, and only if the object has CHmiDesktop's table. */
enum { MSG_MAX = 24, MSG_FIND_MS = 3000, MSG_GONE_MS = 300, MSG_LONG_MS = 600000, MSG_AGAIN_MS = 2500 };
static const unsigned long kMsgDesktop1123S = 0x092e1e8cUL;
struct MsgEntry { unsigned long entry, container; int type, app, closing; };
struct MsgList { MsgEntry e[MSG_MAX]; int n; };
static MsgList g_msg_seen;                       /* the list as last logged */
static MsgList g_msg_known[2];                   /* while CarPlay is shown: [0] the older one, it is compared with */
static long g_msg_closing_ms = 0, g_msg_known_ms = 0, g_msg_ms = 0, g_msg_gone_ms = 0, g_msg_app_ms = 0;
static int g_msg_st = 0;                         /* 0 no, 1 looking for the window, 2 it is up, 3 our page asked for, 4 again */
static int g_msg_ok = -1;                        /* -1 not looked yet */
static int msg_busy() { return g_msg_st != 0; }
static void msg_end(const char* why) { if (g_msg_st) { g_msg_st = 0; clog(why); } }
static int msg_desktop_ok() {
    if (g_msg_ok < 0) {
        g_msg_ok = 0;
        void* self = dlopen(0, 2);
        unsigned long vt = self ? (unsigned long)dlsym(self, "_ZTV11CHmiDesktop") : 0;
        g_msg_ok = vt && g_iba_profile && str_eq(g_iba_profile->name, "B1107-501-1123S (F30 Rev 76617)") &&
                   *(unsigned long*)kMsgDesktop1123S == vt + 8;
        clog_val("BMW messages: window list recognised", g_msg_ok);
    }
    return g_msg_ok;
}
static int msg_read(MsgList* l) {
    unsigned long node = *(unsigned long*)(kMsgDesktop1123S + 32);
    l->n = 0;
    while (node && l->n < MSG_MAX) {
        if (!cw_ptr_ok(node)) return 0;
        unsigned long d = node + 8;                        /* in the node itself, no pointer (car test 34) */
        MsgEntry& e = l->e[l->n++];
        e.entry = d; e.container = *(unsigned long*)d; e.type = *(int*)(d + 4); e.app = *(int*)(d + 16); e.closing = *(int*)(d + 60);
        if (!cw_ptr_ok(e.container) || e.type < 0 || e.type > 255) return 0;
        node = *(unsigned long*)node;
    }
    return 1;
}
/* A message: a window that was not there while CarPlay was shown and is not of CarPlay's application (whose AUX page takes
 * our page's place under the message and stays: car test 36, message 11/0, page 3/6 -> 2/6). 0 none, else its type (+1);
 * -1 it is closing, HmiMain takes it off the list about 0.6 s later. */
static int msg_window(const MsgList* l) {
    int closing = 0;
    for (int i = 0; i < l->n; ++i) {
        const MsgEntry& e = l->e[i];
        if (e.type == 1 || e.type == 9 || e.app == g_cp_app_id) continue;
        int k = 0;
        const MsgList& w = g_msg_known[0];
        while (k < w.n && !(w.e[k].entry == e.entry && w.e[k].container == e.container && w.e[k].type == e.type)) ++k;
        if (k < w.n) continue;
        if (!e.closing) return e.type + 1;
        closing = 1;
    }
    return closing ? -1 : 0;
}
static void msg_log(const char* what, const MsgList* l) {   /* numbers only */
    static int told = 0;
    if (!g_logs || told >= 60) return;
    ++told;
    char b[240]; unsigned n = put_str(b, 0, what);
    for (int i = 0; i < l->n && n < 200; ++i) {
        n = put_str(b, n, " "); n = put_int(b, n, l->e[i].type); n = put_str(b, n, "/"); n = put_int(b, n, l->e[i].app);
        if (l->e[i].closing) n = put_str(b, n, "c");
    }
    b[n] = 0; clog(b);
}
static int msg_same(const MsgList* a, const MsgList* b) {
    if (a->n != b->n) return 0;
    for (int i = 0; i < a->n; ++i)
        if (a->e[i].container != b->e[i].container || a->e[i].type != b->e[i].type || a->e[i].closing != b->e[i].closing) return 0;
    return 1;
}
/* CarPlay lost the screen, before the display is told to go. HMI thread. */
static void msg_left() {
    long now = mono_ms();
    if (!g_live_user || !g_cp_polling || g_cp_app_id < 0 || !g_msg_known_ms || !msg_desktop_ok()) return;
    if (g_msg_app_ms && (unsigned long)(now - g_msg_app_ms) < 1000UL) return;   /* a key of BMW's: the user went elsewhere */
    g_msg_st = 1; g_msg_ms = now; g_msg_gone_ms = 0;
    g_msg_seen = g_msg_known[0]; msg_log("BMW messages: windows before (type/application)", &g_msg_known[0]);
    if (!auto_busy_control()) auto_request(0);
}
/* HmiMain opens an application (nav_mm_set_hook): the user went there. */
static void msg_elsewhere(int app, unsigned long ra) {
    if (app == g_cp_app_id && !(g_nm.sw_lo && ra >= g_nm.sw_lo && ra < g_nm.sw_hi)) return;   /* our own page being opened */
    g_msg_app_ms = mono_ms() | 1;
    msg_end("BMW messages: another page was picked, CarPlay stays away");
}
static void msg_tick(long now) {
    static long looked = 0;
    MsgList l;
    if (g_live_user && (g_live_disp || g_msg_st)) {
        if (g_msg_st) msg_end("BMW messages: CarPlay has the screen again");
        if (!g_live_disp || g_hide_pend_ms || !g_msg_page || g_cam || cam_view() || (unsigned long)(now - g_msg_known_ms) < 1000UL) return;
        if (!msg_desktop_ok()) return;
        if (!msg_read(&l)) {
            static int told = 0;
            if (!told) { told = 1; clog_val("BMW messages: window list not as expected, entry", l.n); if (l.n) clog_val("  its type", l.e[l.n - 1].type); }
            return;
        }
        g_msg_known[0] = g_msg_known_ms ? g_msg_known[1] : l;
        g_msg_known[1] = l; g_msg_known_ms = now | 1;
        return;
    }
    if (!g_msg_st) return;
    if (!g_cp_polling || !g_cp_busy || !g_cp_busy()) { msg_end("BMW messages: the session is over"); return; }
    if (g_cam || cam_view()) return;                       /* a camera view: its own guard, afterwards on from here */
    void* mgr = tui_appmgr(0);
    int app = mgr ? (int)((unsigned long*)mgr)[15] : -1;
    if (app >= 11 && app <= 13) return;
    if (app != g_cp_app_id) { msg_end("BMW messages: another application is in front, CarPlay stays away"); return; }
    if (g_msg_st >= 3) {
        if ((unsigned long)(now - g_msg_ms) < (unsigned long)MSG_AGAIN_MS) return;
        if (g_msg_st == 4) { msg_end("BMW messages: CarPlay's page did not come, given up"); return; }
        g_msg_st = 4; g_msg_ms = now; clog("BMW messages: CarPlay's page asked for again"); nav_outside_open();
        return;
    }
    if (looked && (unsigned long)(now - looked) < 100UL) return;
    looked = now | 1;
    if (!msg_read(&l)) { msg_end("BMW messages: window list not readable"); return; }
    int up = msg_window(&l);
    if (!msg_same(&l, &g_msg_seen)) { g_msg_seen = l; msg_log("BMW messages: windows now (type/application, c closing)", &l); }
    if (g_msg_st == 1) {
        if (up) { g_msg_st = 2; g_msg_closing_ms = 0; clog_val("BMW messages: a window took the screen, type", up - 1); }
        else if ((unsigned long)(now - g_msg_ms) > (unsigned long)MSG_FIND_MS) { msg_end("BMW messages: not a message, CarPlay stays away"); }
        return;
    }
    if (up >= 0) g_msg_closing_ms = 0;
    else if (!g_msg_closing_ms) g_msg_closing_ms = now | 1;
    if (up > 0 || (up < 0 && (unsigned long)(now - g_msg_closing_ms) < 2000UL)) {
        g_msg_gone_ms = 0;
        if ((unsigned long)(now - g_msg_ms) > (unsigned long)MSG_LONG_MS) msg_end("BMW messages: up for 10 min, no longer watched");
        return;
    }
    if (!g_msg_gone_ms) { g_msg_gone_ms = now | 1; clog("BMW messages: the window is gone"); }
    /* The picture's own hide (the poll thread, up to a few seconds) comes first: until then our page's return is not seen. */
    if ((unsigned long)(now - g_msg_gone_ms) < (unsigned long)MSG_GONE_MS || g_live_disp) return;
    g_msg_st = 3; g_msg_ms = now;
    if (g_msg_page) { g_focus_left = 0; g_live_user = 1; clog("BMW messages: CarPlay's page is up -> resume CarPlay display"); }
    else { clog("BMW messages: closed -> CarPlay's page"); nav_outside_open(); }
}
#include "bmw_bt.h"
static int tui_key_hook(void* self, unsigned key, int pressed, int is_long, int* steps) {
    unsigned k = key & 0xffffu;
    int btn = cpl_button_from_tui_key(k);
    if (btn < 0) return ((TuiKeyFn)g_tk.orig)(self, key, pressed, is_long, steps);
    TuiKeySlot& sl = g_tui_slots[btn];
    const char* bname = cpl_button_name(btn);
    if (btn == CPL_BTN_NAV && g_nm_eat_ms) {               /* NAV opened CarPlay from the main menu (nav_mm_take) */
        if ((unsigned long)(mono_ms() - g_nm_eat_ms) < 3000UL) { if (!pressed) g_nm_eat_ms = 0; return 1; }
        g_nm_eat_ms = 0;
    }
    if (!pressed) {
        if (!sl.swallowed) return ((TuiKeyFn)g_tk.orig)(self, key, pressed, is_long, steps);
        int held = sl.held_btn_p1;
        int do_cic_home = sl.cic_home_armed, do_outside = sl.outside_armed;
        sl.swallowed = 0; sl.held_btn_p1 = 0; sl.cic_home_armed = 0; sl.outside_armed = 0;
        if (held) {
            int ap_btn = held - 1;
            int rc = g_cp_input ? g_cp_input(CICPLAY_IN_BUTTON, ap_btn, 0) : -1;
            clog_btn_action(bname, cpl_action_name(btn_cfg()->action[btn]), "up", rc);
        }
        if (do_cic_home) {
            char why[48]; unsigned n = put_str(why, 0, bname); n = put_str(why, n, " -> CIC Home"); why[n] = 0;
            tui_go_cic_home(why);
        }
        if (do_outside) nav_outside_open();
        return 1;
    }
    if (sl.swallowed) return 1;                            /* ignore long-press repeats while held */
    /* nav_outside: NAV with a CarPlay session running but CarPlay not on screen (and no camera view) -> that CarPlay
       screen: the phone is asked for it now, CarPlay's page is opened on the release. */
    int out = btn == CPL_BTN_NAV ? (int)btn_cfg()->nav_outside : CPL_ACT_STOCK;
    if (out != CPL_ACT_STOCK && !g_live_disp && !g_cam && !cam_view() && g_cp_input && g_app && voice_session()) {
        int ui = btn_action_ui(out);
        int rc = ui >= 0 ? g_cp_input(CICPLAY_IN_REQUEST_UI, ui, 0) : -1;
        sl.swallowed = 1; sl.outside_armed = 1;
        clog_btn_action(bname, cpl_action_name(out), "outside CarPlay (its page on the release)", rc);
        return 1;
    }
    /* 2027.1.23 (keeppic.on): RADIO with CarPlay on the screen and its sound: BMW picks the radio, then CarPlay's page
       comes back (radio_back_tick); with the radio already under CarPlay, RADIO opens BMW's radio screen as before. */
    if (btn == CPL_BTN_RADIO && g_mode_ms) {               /* the RADIO MODE sends after itself: not the owner's RADIO */
        if ((unsigned long)(mono_ms() - g_mode_ms) < 1500UL) { if (pressed) clog("keeppic: RADIO right after MODE -> eaten"); return 1; }
        g_mode_ms = 0;
    }
    if (btn == CPL_BTN_RADIO && g_radio_on) {               /* the radio already asked for: RADIO is BMW's (its radio screen) */
        g_radio_back_ms = 0; g_radio_src_ms = 0;
        if (pressed) clog("keeppic: RADIO again -> BMW's radio screen");
        return ((TuiKeyFn)g_tk.orig)(self, key, pressed, is_long, steps);
    }
    if (btn == CPL_BTN_RADIO && g_keeppic && g_live_disp && !g_cam && !g_foreign && g_app && voice_session()) {
        g_radio_back_ms = mono_ms() | 1; g_radio_src_ms = 0; g_radio_on = 1;
        clog("keeppic: RADIO with CarPlay on the screen -> the radio plays, CarPlay's page comes back");
        return ((TuiKeyFn)g_tk.orig)(self, key, pressed, is_long, steps);
    }
    /* 2027.1.23 (keeppic.on): MEDIA with the radio under CarPlay and CarPlay not on the screen: CarPlay's sound back and
       its music screen (BMW's media menu does not open). */
    if (btn == CPL_BTN_MEDIA && g_keeppic && g_foreign && !g_live_disp && !g_cam && !cam_view() && g_cp_input && g_app &&
        voice_session()) {
        if (!g_foreign_back) { g_foreign_back = 1; auto_request(0); }
        g_radio_back_ms = 0; g_radio_src_ms = 0;
        int rc = g_cp_input(CICPLAY_IN_REQUEST_UI, btn_action_ui(CPL_ACT_NOW_PLAYING), 0);
        sl.swallowed = 1; sl.outside_armed = 1;
        clog_btn_action(bname, "now_playing", "outside CarPlay, with the radio: CarPlay's sound back, its page on the release", rc);
        return 1;
    }
    int act = cpl_button_effective_tui(btn_cfg(), btn, g_tk.appmgr_ok);
    if (act == CPL_ACT_STOCK) return ((TuiKeyFn)g_tk.orig)(self, key, pressed, is_long, steps);
    if (!(g_live_disp && !g_cam)) return ((TuiKeyFn)g_tk.orig)(self, key, pressed, is_long, steps);
    if (g_foreign && k == CIC_KEY_MEDIA && !g_foreign_back) {   /* keeppic.on: CarPlay's sound back, then MEDIA's action */
        g_foreign_back = 1;
        clog("keeppic: MEDIA while another source plays -> ask for CarPlay's sound back");
        auto_request(0);
    }
    if (act == CPL_ACT_CIC_HOME) {
        sl.swallowed = 1;
        sl.cic_home_armed = 1;
        clog_btn_action(bname, "cic_home", "down (on release)", 0);
        return 1;
    }
    if (!g_cp_input) return ((TuiKeyFn)g_tk.orig)(self, key, pressed, is_long, steps);
    if (act == CPL_ACT_SIRI && !voice_lib()) return ((TuiKeyFn)g_tk.orig)(self, key, pressed, is_long, steps);
    if (act == CPL_ACT_CALL || act == CPL_ACT_CALL_ONLY) {
        int cs = tel_call_state();
        if (cs == CPL_CALL_ACTIVE) {
            sl.swallowed = 1;
            int rc = g_cp_input(CICPLAY_IN_BUTTON, AP_BUTTON_CALL_END, 1);
            if (rc == 0) sl.held_btn_p1 = AP_BUTTON_CALL_END + 1;
            clog_btn_action(bname, "call_end", "down", rc);
            return 1;
        }
        if (cs == CPL_CALL_RINGING) {
            sl.swallowed = 1;
            int rc = g_cp_input(CICPLAY_IN_BUTTON, AP_BUTTON_CALL_ACCEPT, 1);
            if (rc == 0) sl.held_btn_p1 = AP_BUTTON_CALL_ACCEPT + 1;
            clog_btn_action(bname, "call_accept", "down", rc);
            return 1;
        }
        if (act == CPL_ACT_CALL_ONLY) return ((TuiKeyFn)g_tk.orig)(self, key, pressed, is_long, steps);
        sl.swallowed = 1;
        int rc = g_cp_input(CICPLAY_IN_REQUEST_UI, CPL_UI_PHONE, 0);
        clog_btn_action(bname, "phone", "", rc);
        calls_list_open();
        return 1;
    }
    int ui_id = btn_action_ui(act);
    if (ui_id >= 0) {
        sl.swallowed = 1;
        int rc = g_cp_input(CICPLAY_IN_REQUEST_UI, ui_id, 0);
        clog_btn_action(bname, cpl_action_name(act), "", rc);
        return 1;
    }
    int hid = btn_action_hid(act);
    if (hid >= 0) {
        sl.swallowed = 1;
        int rc = g_cp_input(CICPLAY_IN_BUTTON, hid, 1);
        if (rc == 0) {
            sl.held_btn_p1 = hid + 1;
            if (hid == AP_BUTTON_SIRI) voice_ptt_kick();
        }
        clog_btn_action(bname, cpl_action_name(act), "down", rc);
        return 1;
    }
    return ((TuiKeyFn)g_tk.orig)(self, key, pressed, is_long, steps);
}
static void tui_key_install(void* self) {
    char t[192]; unsigned n;
    /* Always resolve CHmiApplicationManager::getInstance() (used by cic_home buttons and OEM exit icon). */
    unsigned long get_inst = 0, appmgr_vptr = 0, set_fn = 0;
    int appmgr_ok = 0;
    void* ctrl_ev = self ? dlsym(self, kMainMenuCtrlEv) : 0;
    unsigned long* appvt = self ? (unsigned long*)dlsym(self, kAppMgrVtable) : 0;
    unsigned long ce = (unsigned long)ctrl_ev;
    if (tui_code_ptr(ce) && appvt && !((unsigned long)appvt & 3UL)) {
        int arc = tui_key_scan_appmgr((const unsigned char*)ce, TUI_APPMGR_SCAN_BYTES, ce, &get_inst);
        if (arc == TUI_SCAN_OK && tui_code_ptr(get_inst)) {
            typedef void* (*GetAppMgr)();
            void* mgr = ((GetAppMgr)get_inst)();
            appmgr_vptr = (unsigned long)(appvt + 2);
            unsigned long cur = appvt[7];
            if (cur == (unsigned long)&nav_mm_set_hook) cur = g_nm.orig;   /* nav_mm's hook still in the entry */
            set_fn = mgr && *(unsigned long*)mgr == appmgr_vptr ? cur : 0;
            if (tui_code_ptr(set_fn)) appmgr_ok = 1;
            else {
                n = put_str(t, 0, "[cpl.tui_key.no_appmgr] CIC Home disabled: mgr=");
                n = put_hex(t, n, (unsigned long)mgr); n = put_str(t, n, " vptr=");
                n = put_hex(t, n, mgr ? *(unsigned long*)mgr : 0); n = put_str(t, n, " want=");
                n = put_hex(t, n, appmgr_vptr); n = put_str(t, n, " set="); n = put_hex(t, n, set_fn);
                t[n] = 0; clog(t);
            }
        } else {
            n = put_str(t, 0, "[cpl.tui_key.no_appmgr] CIC Home disabled: scan rc=");
            n = put_int(t, n, arc); n = put_str(t, n, " ce="); n = put_hex(t, n, ce); t[n] = 0; clog(t);
        }
    } else {
        n = put_str(t, 0, "[cpl.tui_key.no_appmgr] CIC Home disabled: ce=");
        n = put_hex(t, n, ce); n = put_str(t, n, " appvt="); n = put_hex(t, n, (unsigned long)appvt);
        t[n] = 0; clog(t);
    }
    g_tk.get_appmgr = get_inst; g_tk.appmgr_vptr = appmgr_vptr;
    g_tk.set_fn = appmgr_ok ? set_fn : 0; g_tk.ctrl_ev = appmgr_ok ? ce : 0; g_tk.appmgr_ok = appmgr_ok;

    if (g_tk.slot) return;
    if (!cpl_button_any_tui(btn_cfg())) {
        clog("tui key hook disabled by config (all TUI hardkeys stock)");
        return;
    }
    unsigned long* vt = self ? (unsigned long*)dlsym(self, kTuiKeyVtable) : 0;
    unsigned long* slot = vt ? vt + 5 : 0;                 /* _ZTV23CTerminalUIInputHandler + 0x14 */
    unsigned long h = slot ? *slot : 0;
    if (!tui_code_ptr(h)) {
        n = put_str(t, 0, "[cpl.tui_key.no_vtable] tui key hook disabled: vt="); n = put_hex(t, n, (unsigned long)vt);
        n = put_str(t, n, " slot="); n = put_hex(t, n, h); t[n] = 0; clog(t);
        return;
    }
    int hrc = tui_key_check_handler((const unsigned char*)h, TUI_HANDLER_SCAN_BYTES);
    if (hrc != TUI_SCAN_OK) {
        n = put_str(t, 0, "[cpl.tui_key.bad_handler] tui key hook disabled: handler="); n = put_hex(t, n, h);
        n = put_str(t, n, " rc="); n = put_int(t, n, hrc); t[n] = 0; clog(t);
        return;
    }
    /* field by field: avoid 20-byte struct copy sfunc (__movstr) on SH4 */
    g_tk.orig = h;
    g_tk.slot = slot; *slot = (unsigned long)&tui_key_hook;   /* one aligned store */
    n = put_str(t, 0, "tui key hook installed: orig="); n = put_hex(t, n, h);
    n = put_str(t, n, " appmgr_ok="); n = put_int(t, n, appmgr_ok);
    n = put_str(t, n, " appmgr_get="); n = put_hex(t, n, get_inst); t[n] = 0; clog(t);
}
static void tui_key_restore() {
    if (g_tk.slot) {
        if (*g_tk.slot == (unsigned long)&tui_key_hook) *g_tk.slot = g_tk.orig;
        g_tk.slot = 0;
    }
    tui_keys_release("session end");
}
/* nav_outside from the main menu. NAV on any iDrive screen but CarPlay's own page never reaches the TerminalUI hook:
 * CHmiMainMenuL6's NAV hardkey function opens the navigation with setActiveApp(4 or 2) (nav_key_scan.h). While a
 * session runs, CHmiApplicationManager's setActiveApp entry (vtable +0x14) holds nav_mm_set_hook. A call that returns
 * into that function, with nav_outside set, a CarPlay session running but not on screen, no camera view and the
 * native navigation not already in front, asks the phone for the nav_outside screen and brings CarPlay's page up
 * instead (nav_outside_open: setActiveApp(CarPlay's application), page 410). Every other call goes to HmiMain's
 * setActiveApp unchanged. Sites not found exactly, or the entry not HmiMain's: no hook, NAV stays stock. */
#define NAV_MM_WINDOW 0x4000UL  /* nav_key_scan reads controllerEvent +- 16 KiB (switch -0x544, NAV function +0x1dde
                                   on B1107) */
static int nav_mm_take(void* self, int app) {
    int out = (int)btn_cfg()->nav_outside;
    if (out == CPL_ACT_STOCK) return 0;
    if (!g_tk.appmgr_vptr || *(unsigned long*)self != g_tk.appmgr_vptr) return 0;
    int cur = (int)((unsigned long*)self)[15];
    if (g_logs) {
        char b[96]; unsigned n = put_str(b, 0, "nav_outside (main menu): NAV opens application ");
        n = put_int(b, n, app); n = put_str(b, n, ", active"); b[n] = 0; clog_val(b, cur);
    }
    for (int k = 0; k < g_nm.nsites; ++k)
        if (cur == g_nm.app[k]) { clog("nav_outside (main menu): the navigation is in front -> stock"); return 0; }
    if (g_live_disp && g_live_user) { clog("nav_outside (main menu): CarPlay on screen -> stock"); return 0; }
    if (g_cam || cam_view()) { clog("nav_outside (main menu): camera view -> stock"); return 0; }
    if (!g_cp_input || !g_app || !voice_session()) { clog("nav_outside (main menu): no CarPlay session -> stock"); return 0; }
    long now = mono_ms();
    if (g_nm_last_ms && (unsigned long)(now - g_nm_last_ms) < 1500UL) {
        clog("nav_outside (main menu): NAV again within 1.5 s, the navigation stays shut"); return 1;
    }
    g_nm_last_ms = now ? now : 1; g_nm_eat_ms = g_nm_last_ms;
    int ui = btn_action_ui(out);
    int rc = ui >= 0 ? g_cp_input(CICPLAY_IN_REQUEST_UI, ui, 0) : -1;
    clog_btn_action("NAV", cpl_action_name(out), "outside CarPlay (main menu)", rc);
    nav_outside_open();
    return 1;
}
static int nav_mm_set_hook(void* self, int app) {
    unsigned long ra = (unsigned long)__builtin_return_address(0);
    int i = 0;
    while (i < g_nm.nsites && g_nm.ra[i] != ra) ++i;
    if (g_logs) {
        char b[96]; unsigned n = put_str(b, 0, "setActiveApp "); n = put_int(b, n, app);
        n = put_str(b, n, i < g_nm.nsites ? " from the NAV key, return " : " from "); n = put_hex(b, n, ra);
        b[n] = 0; clog(b);
    }
    msg_elsewhere(app, ra);
    if (i < g_nm.nsites && nav_mm_take(self, app)) return 1;
    /* car test 26: BMW's MEDIA key from its radio screen (keys there never reach the TUI key hook) opens CarPlay's
     * application, whose page is our menu: CarPlay's music screen is asked for after it (bg_tick) */
    if (app == 6 && i >= g_nm.nsites && g_nm.sw_lo && ra >= g_nm.sw_lo && ra < g_nm.sw_hi && g_keeppic && !g_live_disp) {
        g_media_out = 1;
        clog("keeppic: BMW's MEDIA key opened CarPlay's application");
    }
    return ((int (*)(void*, int))g_nm.orig)(self, app);
}
static void nav_mm_install() {
    char t[192]; unsigned n;
    if (g_nm.slot) return;
    if (!g_tk.appmgr_ok || !tui_code_ptr(g_tk.set_fn) || !tui_code_ptr(g_tk.ctrl_ev) || !g_tk.get_appmgr) {
        clog("[cpl.nav_mm.no_appmgr] NAV from the main menu stays stock: no application manager");
        return;
    }
    if (!g_nm.scanned) {                                   /* once per load: HmiMain's code does not change */
        g_nm.scanned = 1;
        unsigned long ce = g_tk.ctrl_ev;
        nav_mem m; m.va = ce - NAV_MM_WINDOW; m.len = 2 * NAV_MM_WINDOW; m.p = (const unsigned char*)m.va;
        nav_scan_result r;
        r.hk_switch = r.nav_fn = r.nav_end = 0; r.nsites = 0;
        int rc = tui_code_ptr(m.va) && tui_code_ptr(m.va + m.len) ? nav_key_scan(&m, ce, g_tk.get_appmgr, &r)
                                                                  : (int)NAV_SCAN_BAD_ARGS;
        if (rc != NAV_SCAN_OK) r.nsites = 0;
        n = put_str(t, 0, rc == NAV_SCAN_OK ? "nav_outside (main menu): NAV key switch=" :
                                             "[cpl.nav_mm.scan] NAV from the main menu stays stock: switch=");
        n = put_hex(t, n, r.hk_switch); n = put_str(t, n, " nav="); n = put_hex(t, n, r.nav_fn);
        n = put_str(t, n, " end="); n = put_hex(t, n, r.nav_end); n = put_str(t, n, " rc="); n = put_int(t, n, rc);
        for (int k = 0; k < r.nsites; ++k) {
            g_nm.ra[k] = r.site[k].ra; g_nm.app[k] = r.site[k].app;
            n = put_str(t, n, " app "); n = put_int(t, n, r.site[k].app);
            n = put_str(t, n, "@"); n = put_hex(t, n, r.site[k].ra);
        }
        t[n] = 0; clog(t);
        g_nm.nsites = r.nsites;
        if (rc == NAV_SCAN_OK && r.hk_switch && r.nav_end > r.hk_switch) { g_nm.sw_lo = r.hk_switch; g_nm.sw_hi = r.nav_end; }
    }
    if (!g_nm.nsites) return;
    unsigned long* slot = (unsigned long*)g_tk.appmgr_vptr + 5;   /* _ZTV22CHmiApplicationManager + 0x1c */
    unsigned long cur = *slot;
    if (cur == (unsigned long)&nav_mm_set_hook) { g_nm.slot = slot; clog("nav_outside (main menu): hook still in"); return; }
    if (cur != g_tk.set_fn) {
        n = put_str(t, 0, "[cpl.nav_mm.slot] NAV from the main menu stays stock: setActiveApp entry holds ");
        n = put_hex(t, n, cur); t[n] = 0; clog(t);
        return;
    }
    g_nm.orig = cur;
    g_nm.slot = slot; *slot = (unsigned long)&nav_mm_set_hook;   /* one aligned store */
    n = put_str(t, 0, "nav_outside (main menu): setActiveApp hook installed, orig="); n = put_hex(t, n, cur);
    t[n] = 0; clog(t);
}
/* Gives the entry back only if it still holds our hook. g_nm.orig stays (a call already in the hook still uses it). */
static void nav_mm_restore() {
    if (g_nm.slot) {
        if (*g_nm.slot == (unsigned long)&nav_mm_set_hook) *g_nm.slot = g_nm.orig;
        g_nm.slot = 0;
    }
    g_nm_last_ms = 0; g_nm_eat_ms = 0;
}
/* TUI video guard (B1009): showing page 410 makes CTerminalUIState::onTUIContainerVisible
 * (0x08ced57c) call CTerminalUIService::requestVideoChannel (0x08917ac8), which asks
 * CHmiVideoService::requestVideoConnection (0x08900b38) for source 9; that tears down the
 * active 8->1 route (removeActiveVideoConnection 0x08900e08: StopVideo + RemoveVideoConnection)
 * and causes the root's 2 s capture-disable timer to log "VP1: vcap disabled" and freeze video.
 * While our route is held the request is dropped; otherwise it goes to the real function (not
 * the thunk, which adds the caller's r12 = our GOT). Vtable word _ZTV18CTerminalUIService + 0x68. */
struct TuiVideoBuild { const char* profile; unsigned long vtable, word, thunk, thunk_lit, fn, fn_sig; };
static const TuiVideoBuild kTuiVideoBuilds[] = {
    {"B1009-500-1019C (US E9x, Build 91)", 0x08f1caacUL, 26, 0x08917ab8UL, 0xff9968e0UL, 0x08917ac8UL, 0x2f962f86UL},
    {"B1107-501-1121A (E60 LCI)", 0x091e2908UL, 34, 0x089dc118UL, 0xff77ccdcUL, 0x089dc128UL, 0x2f962f86UL},
    {"9283417A (E9x)", 0x091e3a74UL, 34, 0x089dceb8UL, 0xff77c910UL, 0x089dcec8UL, 0x2f962f86UL},
    {"B1107-501-1123S (F30 Rev 76617)", 0x091e4250UL, 34, 0x089dd2c0UL, 0xff77c53cUL, 0x089dd2d0UL, 0x2f962f86UL},
    {"B1203-490-1135A (9278067A, China)", 0x091f4560UL, 34, 0x089e73c0UL, 0xff775bb0UL, 0x089e73d0UL, 0x2f962f86UL},
    {"B1203-490-1143A (E89 China)", 0x091f5ea4UL, 34, 0x089e7d94UL, 0xff774c40UL, 0x089e7da4UL, 0x2f962f86UL},
    {"B1107-501-1123C (F-series Japan)", 0x091e2fe8UL, 34, 0x089dc7fcUL, 0xff77cce0UL, 0x089dc80cUL, 0x2f962f86UL},
    {"B1203-490-1215A (F-series China)", 0x091f7750UL, 34, 0x089e82a8UL, 0xff7735d8UL, 0x089e82b8UL, 0x2f962f86UL},
    {"L5 B1107-501-1121A (Rolls-Royce)", 0x091e0634UL, 34, 0x089db9d8UL, 0xff77e8e0UL, 0x089db9e8UL, 0x2f962f86UL},
    {"L5 B1203-490-1207A (Rolls-Royce China)", 0x091f48b8UL, 34, 0x089e7af0UL, 0xff775ff8UL, 0x089e7b00UL, 0x2f962f86UL},
    {"B1103-500-1048A (E9x LCI, C16A)", 0x091a3ea4UL, 34, 0x089c78d0UL, 0xff7ab860UL, 0x089c78e0UL, 0x2f962f86UL},
    {"B1009-500-1023BJ (Build 106)", 0x08f1c694UL, 26, 0x08917b14UL, 0xff996d5cUL, 0x08917b24UL, 0x2f962f86UL},
    {"B1009-500-1023C (Build 107)", 0x08f1b9c4UL, 26, 0x08917904UL, 0xff99789cUL, 0x08917914UL, 0x2f962f86UL},
    {"B1103-500-1049A (Build 44)", 0x091a3f64UL, 34, 0x089c799cUL, 0xff7ab86cUL, 0x089c79acUL, 0x2f962f86UL},
    {"B1009-500-1023AJ (Build 100)", 0x08f1c6b4UL, 26, 0x08917b14UL, 0xff996d3cUL, 0x08917b24UL, 0x2f962f86UL},
    {"B1009-500-1023B (Build 103)", 0x08f1b9c4UL, 26, 0x08917904UL, 0xff99789cUL, 0x08917914UL, 0x2f962f86UL},
    {"B1107-501-1123B (F10 1107)", 0x091e1928UL, 34, 0x089dc13cUL, 0xff77dce0UL, 0x089dc14cUL, 0x2f962f86UL},
    {"B1107-501-1123I (Build 23)", 0x091e31ccUL, 34, 0x089dc9e8UL, 0xff77cce8UL, 0x089dc9f8UL, 0x2f962f86UL},
    {"B1107-501-1123Q (Build 41)", 0x091e4230UL, 34, 0x089dd2c0UL, 0xff77c55cUL, 0x089dd2d0UL, 0x2f962f86UL},
};
static const TuiVideoBuild* g_tuiv_b = 0;
static unsigned long* g_tuiv_slot = 0;
/* Without the 8 -> 1 connection: from 0x80 granted (or the picture shown before it) until the close has hidden the picture. */
static int tuiv_hold() {
    return (g_iba.result[CPL_OP_AUDIO] == 1 || g_iba.sent[CPL_OP_SHOW]) && !(g_iba.stopping && (!g_iba.sent[CPL_OP_SHOW] || g_iba.sent[CPL_OP_HIDE]));
}
typedef void (*TuiRequestFn)(void*, void*);
static void tuiv_hook(void* view, void* user) {
    if (tuiv_hold()) {
        if (g_logs) {
            char t[128]; unsigned n = put_str(t, 0, "TUI video: request from user ");
            n = put_hex(t, n, (unsigned long)user); n = put_str(t, n, " (state+32 = ");
            n = put_int(t, n, (int)*(const unsigned long*)((const char*)user - 0xa0 + 32));
            n = put_str(t, n, ") dropped: CarPlay holds sink 1"); t[n] = 0; clog(t);
        }
        return;
    }
    clog("TUI video: request passed on (no CarPlay route)");
    ((TuiRequestFn)g_tuiv_b->fn)((char*)view - 20, user);
}
static void tuiv_install(void* self) {
    if (g_tuiv_slot) return;
    const TuiVideoBuild* b = 0;
    for (unsigned i = 0; i < sizeof kTuiVideoBuilds / sizeof kTuiVideoBuilds[0]; ++i)
        if (g_iba_profile && str_eq(kTuiVideoBuilds[i].profile, g_iba_profile->name)) b = &kTuiVideoBuilds[i];
    if (!b) { clog("TUI video guard: no addresses for this HmiMain"); return; }
    unsigned long* vt = self ? (unsigned long*)dlsym(self, "_ZTV18CTerminalUIService") : 0;
    unsigned long* slot = vt ? vt + b->word : 0;
    int ok = (unsigned long)vt == b->vtable && *slot == b->thunk &&
             *(const unsigned long*)(b->thunk + 12) == b->thunk_lit && *(const unsigned long*)b->fn == b->fn_sig;
    if (ok) { g_tuiv_b = b; g_tuiv_slot = slot; *slot = (unsigned long)&tuiv_hook; }   /* one aligned store */
    clog_val("TUI video guard installed", ok ? 1 : slot ? (int)*slot : 0);
}
static int tuiv_installed() { return g_tuiv_slot != 0; }
static void tuiv_restore() {
    if (g_tuiv_slot && *g_tuiv_slot == (unsigned long)&tuiv_hook) *g_tuiv_slot = g_tuiv_b->thunk;
    g_tuiv_slot = 0;
}
/* Passive GPS hooks:
 *  - CPxyNavigation::CGPS_RawData vtable slot 8 (+0x20): raw satellite fix, HDOP,
 *    speed, course, altitude (10 m units), and GPS UTC time.
 *  - CPxyNavigation::CPos_Position vtable slot 8 (+0x20): CIC dead-reckoned
 *    (gyro + wheel-speed) position, heading (0..255 CCW from North), and speed
 *    (0.01 m/s). Embedded in CPxyNavigation at +0xe8c (0xc9c before CGPS_RawData
 *    at +0x1b28 on both B1009 and B1107).
 * Both always call HmiMain's original handler first (CIC navigation unchanged). */
struct GpsRawBuild {
    const char* profile;
    unsigned long vtable, handler, sig0, sig1;
    unsigned long pos_vtable, pos_handler, pos_sig0, pos_sig1;
};
static GpsRawBuild kGpsRawBuilds[] = {
    /* HmiMain B1009-500-1019C Build 91 (US E9x): CGPS_RawData 0x08b2604c, CPos_Position 0x08b23720 */
    {"B1009-500-1019C (US E9x, Build 91)",
     0x08f50584UL, 0x08b2604cUL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x08f50b5cUL, 0x08b23720UL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain B1107-501-1121A Build 11 (C1A): CGPS_RawData 0x08c13bec, CPos_Position 0x08c112c0 */
    {"B1107-501-1121A (E60 LCI)",
     0x09218414UL, 0x08c13becUL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x092189ecUL, 0x08c112c0UL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain 9283417A (B1107-501-1123L Build 32, E9x): CGPS_RawData 0x08c14a7c, CPos_Position 0x08c12150 */
    {"9283417A (E9x)",
     0x09219580UL, 0x08c14a7cUL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x09219b58UL, 0x08c12150UL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain B1107-501-1123S Build 46 (F30/F10 Rev 76617): CGPS_RawData 0x08c14e84, CPos_Position 0x08c12558 */
    {"B1107-501-1123S (F30 Rev 76617)",
     0x09219d5cUL, 0x08c14e84UL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x0921a334UL, 0x08c12558UL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain 9278067A (B1203-490-1135A Build 68, China): handlers equal 9283417A's but for literals */
    {"B1203-490-1135A (9278067A, China)",
     0x0922a2c8UL, 0x08c1f7e0UL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x0922a8a0UL, 0x08c1ceb4UL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain 9283426A (B1203-490-1143A Build 72, E89 China): handlers equal 9283417A's but for literals */
    {"B1203-490-1143A (E89 China)",
     0x0922bc0cUL, 0x08c202a4UL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x0922c1e4UL, 0x08c1d978UL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain SWFL 00000451 008_023_002 (B1107-501-1123C Build 15, F-series Japan): handlers equal 9283417A's but for literals */
    {"B1107-501-1123C (F-series Japan)",
     0x09218af4UL, 0x08c142d0UL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x092190ccUL, 0x08c119a4UL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain SWFL 00000496 (B1203-490-1215A Build 105, F-series China): handlers equal 9283417A's but for literals */
    {"B1203-490-1215A (F-series China)",
     0x0922d4b8UL, 0x08c2091cUL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x0922da90UL, 0x08c1dff0UL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain SWFL 0000072c (CIC_L5 B1107-501-1121A Build 12, Rolls-Royce): handlers equal 9283417A's but for literals */
    {"L5 B1107-501-1121A (Rolls-Royce)",
     0x09215a4cUL, 0x08c0d7f4UL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x09216024UL, 0x08c0aec8UL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain SWFL 00000813 (CIC_L5 B1203-490-1207A Build 77, Rolls-Royce China): handlers equal 9283417A's but for literals */
    {"L5 B1203-490-1207A (Rolls-Royce China)",
     0x09229f2cUL, 0x08c1a348UL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x0922a504UL, 0x08c17a1cUL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain B1103-500-1048A Build 43 (C16A, SP-Daten v41 9257170A): handlers equal 9283417A's but for literals */
    {"B1103-500-1048A (E9x LCI, C16A)",
     0x091d8c34UL, 0x08bee518UL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x091d920cUL, 0x08bebbecUL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain B1009-500-1023BJ Build 106 (v41 9248097A): handlers equal B1009-1019C's but for literals */
    {"B1009-500-1023BJ (Build 106)",
     0x08f50164UL, 0x08b25c84UL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x08f5073cUL, 0x08b23358UL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain B1009-500-1023C Build 107 (v41 9248099A): handlers equal B1009-1019C's but for literals */
    {"B1009-500-1023C (Build 107)",
     0x08f4f414UL, 0x08b24f9cUL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x08f4f9ecUL, 0x08b22670UL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain B1103-500-1049A Build 44 (v41 9257175A): handlers equal B1103-1048A's but for literals */
    {"B1103-500-1049A (Build 44)",
     0x091d8cf4UL, 0x08bee5e4UL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x091d92ccUL, 0x08bebcb8UL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain B1009-500-1023AJ Build 100 (v39 9244662A / 9246336A): handlers equal 1023BJ's but for literals */
    {"B1009-500-1023AJ (Build 100)",
     0x08f50184UL, 0x08b25c88UL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x08f5075cUL, 0x08b2335cUL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain B1009-500-1023B Build 103 (v39 9244660A): handlers equal 1023C's but for literals */
    {"B1009-500-1023B (Build 103)",
     0x08f4f414UL, 0x08b24fa0UL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x08f4f9ecUL, 0x08b22674UL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain SWFL 008_017_002 (B1107-501-1123B Build 14, F10/F11) */
    {"B1107-501-1123B (F10 1107)",
     0x09217434UL, 0x08c13c10UL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x09217a0cUL, 0x08c112e4UL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain B1107-501-1123I Build 23 (M11381A): handlers equal 9283417A's byte for byte */
    {"B1107-501-1123I (Build 23)",
     0x09218cd8UL, 0x08c144bcUL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x092192b0UL, 0x08c11b90UL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain B1107-501-1123Q Build 41 (M12051A): handlers equal 1123S's byte for byte */
    {"B1107-501-1123Q (Build 41)",
     0x09219d3cUL, 0x08c14e84UL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x0921a314UL, 0x08c12558UL, 0x2f962f86UL, 0x2fe62fc6UL},
    /* HmiMain B1003-500-0947B Build 51: other code, the same fields at the same offsets (+0x7c..+0x96 / +0x7c..+0x8a) */
    {"B1003-500-0947B (Build 51)",
     0x08d2d2c4UL, 0x0898ddf8UL, 0x2f962f86UL, 0x2fe62fc6UL,
     0x08d2d89cUL, 0x0898b670UL, 0x2f962f86UL, 0x2fe62fc6UL},
};
static const char kGpsRawVtable[] = "_ZTVN14CPxyNavigation12CGPS_RawDataE";
static const char kPosVtable[] = "_ZTVN14CPxyNavigation13CPos_PositionE";
static const unsigned long kPosBeforeRawBytes = 0x1b28UL - 0x0e8cUL;   /* 0xc9c on B1009 & B1107 */
static const GpsRawBuild* volatile g_gps_b = 0;   /* set once checked; kept after restore */
static unsigned long* g_gps_slot = 0;
static unsigned long* g_pos_slot = 0;
static void log_pos_first(const char* src, unsigned short rel, unsigned char hdg, short spd) {
    if (!g_logs) return;
    char t[128]; unsigned n = put_str(t, 0, "GPS pos (");
    n = put_str(t, n, src);
    n = put_str(t, n, "): rel="); n = put_hex(t, n, (unsigned long)rel);
    n = put_str(t, n, " hdg_ccw="); n = put_int(t, n, (int)hdg);
    n = put_str(t, n, " cdeg="); n = put_int(t, n, pos_hdg_to_cdeg(hdg));
    n = put_str(t, n, " spd="); n = put_int(t, n, (int)spd);
    t[n] = 0; clog(t);
}
static int pos_hook(void* self, void* msg) {
    const GpsRawBuild* b = g_gps_b;
    int rc = ((MsgHandler)b->pos_handler)(self, msg);
    if (self && msg) {
        const unsigned char* p = (const unsigned char*)self;
        unsigned char mtype = *((const unsigned char*)msg + 8);
        if (rc == 1 && mtype == 0x0c) {
            unsigned short rel = *(const unsigned short*)(p + 0x7c);
            int lon = *(const int*)(p + 0x80);
            int lat = *(const int*)(p + 0x84);
            unsigned char hdg = p[0x88];
            short spd = *(const short*)(p + 0x8a);
            long now = mono_ms();
            int log_first = 0;
            if (g_gps_mtx_ready) pthread_mutex_lock(g_gps_mtx);
            if (lat || lon) {
                g_pos_raw.rel = rel;
                g_pos_raw.lon = lon;
                g_pos_raw.lat = lat;
                g_pos_raw.hdg = hdg;
                g_pos_raw.spd = spd;
                g_pos_raw.at_ms = now;
                g_pos_raw.valid = 1;
                if (!g_pos_logged) { g_pos_logged = 1; log_first = 1; }
            } else {
                g_pos_raw.valid = 0;
            }
            if (g_gps_mtx_ready) pthread_mutex_unlock(g_gps_mtx);
            if (log_first) log_pos_first("hook", rel, hdg, spd);
        } else if (mtype == 0x0f || (mtype == 0x0c && rc == 0)) {
            if (*(const int*)(p + 0x64) == 0) {
                if (g_gps_mtx_ready) pthread_mutex_lock(g_gps_mtx);
                g_pos_raw.valid = 0;
                if (g_gps_mtx_ready) pthread_mutex_unlock(g_gps_mtx);
            }
        }
    }
    return rc;
}
static int gps_hook(void* self, void* msg) {
    if (self) g_nav_obj = (char*)self - 0x1b28;
    const GpsRawBuild* b = g_gps_b;
    int rc = ((MsgHandler)b->handler)(self, msg);
    if (rc == 1 && self && msg && *((const unsigned char*)msg + 8) == 0x0c) {
        const unsigned char* p = (const unsigned char*)self;
        int raw_lon = *(const int*)(p + 0x7c);
        int raw_lat = *(const int*)(p + 0x80);
        unsigned int fix = *(const unsigned int*)(p + 0x84);
        unsigned char hdop = p[0x88];
        short spd = *(const short*)(p + 0x8a);
        unsigned char hdg = p[0x8c];
        short alt10 = *(const short*)(p + 0x8e);
        unsigned short yr = *(const unsigned short*)(p + 0x90);
        unsigned char mo = p[0x92], dy = p[0x93], hr = p[0x94], mn = p[0x95], sc = p[0x96];
        /* If CPos_Position hasn't fired since Connect (e.g. car parked since boot),
         * snapshot the sibling CPos_Position subobject inside CPxyNavigation once its
         * vtable pointer and CSvcFunctionProxy::m_bValid (+0x64) check out. */
        int sib_ok = 0, sib_invalid = 0;
        unsigned short sib_rel = 0; int sib_lon = 0, sib_lat = 0;
        unsigned char sib_hdg = 0; short sib_spd = 0;
        if (b->pos_vtable && *(const unsigned long*)p == b->vtable + 2 * sizeof(unsigned long)) {
            const unsigned char* pos = p - kPosBeforeRawBytes;
            if (*(const unsigned long*)pos == b->pos_vtable + 2 * sizeof(unsigned long)) {
                if (*(const int*)(pos + 0x64) != 0) {
                    sib_rel = *(const unsigned short*)(pos + 0x7c);
                    sib_lon = *(const int*)(pos + 0x80);
                    sib_lat = *(const int*)(pos + 0x84);
                    sib_hdg = pos[0x88];
                    sib_spd = *(const short*)(pos + 0x8a);
                    if (sib_lat || sib_lon) sib_ok = 1;
                    else sib_invalid = 1;
                } else {
                    sib_invalid = 1;
                }
            }
        }
        long now = mono_ms();
        int send_backstop = 0, log_sib = 0;
        struct cpl_location bsloc;
        if (g_gps_mtx_ready) pthread_mutex_lock(g_gps_mtx);
        if (sib_ok) {
            g_pos_raw.rel = sib_rel;
            g_pos_raw.lon = sib_lon;
            g_pos_raw.lat = sib_lat;
            g_pos_raw.hdg = sib_hdg;
            g_pos_raw.spd = sib_spd;
            g_pos_raw.at_ms = now;
            g_pos_raw.valid = 1;
            if (!g_pos_logged) { g_pos_logged = 1; log_sib = 1; }
        } else if (sib_invalid) {
            g_pos_raw.valid = 0;
        }
        g_gps_raw.fix = fix;
        g_gps_raw.hdop = hdop;
        g_gps_raw.spd = spd;
        g_gps_raw.hdg = hdg;
        g_gps_raw.alt10 = alt10;
        g_gps_raw.yr = yr;
        g_gps_raw.mo = mo;
        g_gps_raw.dy = dy;
        g_gps_raw.hr = hr;
        g_gps_raw.mn = mn;
        g_gps_raw.sc = sc;
        g_gps_raw.at_ms = now;
        g_gps_raw.valid = 1;
        int log_fix = (fix != g_gps_last_fix);
        if (log_fix) g_gps_last_fix = fix;
        if ((fix == 3 || fix == 4) && g_loc_sent.valid &&
            (unsigned long)(now - g_loc_sent.onloc_ms) >= 1300UL &&
            (unsigned long)(now - g_loc_sent.at_ms) >= 900UL) {
            int b_lat = 0, b_lon = 0;
            if (g_pos_raw.valid && (g_pos_raw.lat || g_pos_raw.lon)) {
                b_lat = g_pos_raw.lat; b_lon = g_pos_raw.lon;
            } else if (spd >= kGpsRawMinCourseSpd && (raw_lat || raw_lon)) {
                b_lat = raw_lat; b_lon = raw_lon;
            } else if (g_loc_sent.loc.lat || g_loc_sent.loc.lon) {
                b_lat = g_loc_sent.loc.lat; b_lon = g_loc_sent.loc.lon;
            }
            if (b_lat || b_lon) {
                gps_fill_loc(&bsloc, b_lat, b_lon,
                             g_pos_raw.valid, g_pos_raw.spd, g_pos_raw.hdg,
                             1, fix, hdop, spd, hdg, alt10, yr, mo, dy, hr, mn, sc);
                g_loc_sent.at_ms = now;
                g_loc_sent.loc = bsloc;
                send_backstop = 1;
            }
        }
        if (g_gps_mtx_ready) pthread_mutex_unlock(g_gps_mtx);
        if (log_sib) log_pos_first("sib", sib_rel, sib_hdg, sib_spd);
        if (send_backstop) {
            fn_int busy = g_cp_busy; fn_location send = g_cp_location;
            if (busy && busy() && send) send(&bsloc);
        }
        if (log_fix && g_logs) {
            char t[96]; unsigned n = put_str(t, 0, "GPS raw fix="); n = put_int(t, n, (int)fix);
            n = put_str(t, n, " hdop="); n = put_int(t, n, (int)hdop);
            n = put_str(t, n, " alt10="); n = put_int(t, n, (int)alt10);
            t[n] = 0; clog(t);
        }
    }
    return rc;
}
static void gps_install(void* self) {
    if (g_gps_slot && g_pos_slot) return;
    const GpsRawBuild* b = 0;
    for (unsigned i = 0; i < sizeof kGpsRawBuilds / sizeof kGpsRawBuilds[0]; ++i)
        if (g_iba_profile && str_eq(kGpsRawBuilds[i].profile, g_iba_profile->name)) b = &kGpsRawBuilds[i];
    if (!b) { clog("gps raw hook: no addresses for this HmiMain"); return; }
    if (!g_gps_mtx_ready) g_gps_mtx_ready = (pthread_mutex_init(g_gps_mtx, 0) == 0);
    if (!g_gps_slot) {
        unsigned long* vt = self ? (unsigned long*)dlsym(self, kGpsRawVtable) : 0;
        unsigned long* slot = vt ? vt + 8 : 0;
        int vt_ok = vt && (unsigned long)vt == b->vtable;
        int slot_ok = vt_ok && slot && *slot == b->handler;
        const unsigned long* code = slot_ok ? (const unsigned long*)b->handler : 0;
        int sig_ok = code && code[0] == b->sig0 && code[1] == b->sig1;
        if (sig_ok) {
            g_gps_b = b; g_gps_slot = slot; *slot = (unsigned long)&gps_hook;   /* one aligned store */
            clog("gps raw hook installed (CPxyNavigation::CGPS_RawData)");
        } else if (g_logs) {
            char t[160]; unsigned n = put_str(t, 0, "gps raw hook: check failed: vt=");
            n = put_hex(t, n, (unsigned long)vt);
            n = put_str(t, n, " slot="); n = put_hex(t, n, slot ? *slot : 0);
            n = put_str(t, n, " w0="); n = put_hex(t, n, code ? code[0] : 0);
            n = put_str(t, n, " w1="); n = put_hex(t, n, code ? code[1] : 0);
            t[n] = 0; clog(t);
        }
    }
    if (!g_pos_slot && b->pos_vtable && b->pos_handler) {
        unsigned long* pvt = self ? (unsigned long*)dlsym(self, kPosVtable) : 0;
        unsigned long* pslot = pvt ? pvt + 8 : 0;
        int pvt_ok = pvt && (unsigned long)pvt == b->pos_vtable;
        int pslot_ok = pvt_ok && pslot && *pslot == b->pos_handler;
        const unsigned long* pcode = pslot_ok ? (const unsigned long*)b->pos_handler : 0;
        int psig_ok = pcode && pcode[0] == b->pos_sig0 && pcode[1] == b->pos_sig1;
        if (psig_ok) {
            g_gps_b = b; g_pos_slot = pslot; *pslot = (unsigned long)&pos_hook; /* one aligned store */
            clog("gps pos hook installed (CPxyNavigation::CPos_Position)");
        } else if (g_logs) {
            char t[160]; unsigned n = put_str(t, 0, "gps pos hook: check failed: vt=");
            n = put_hex(t, n, (unsigned long)pvt);
            n = put_str(t, n, " slot="); n = put_hex(t, n, pslot ? *pslot : 0);
            n = put_str(t, n, " w0="); n = put_hex(t, n, pcode ? pcode[0] : 0);
            n = put_str(t, n, " w1="); n = put_hex(t, n, pcode ? pcode[1] : 0);
            t[n] = 0; clog(t);
        }
    }
}
static void gps_restore() {
    if (g_pos_slot) {
        if (*g_pos_slot == (unsigned long)&pos_hook) *g_pos_slot = g_gps_b->pos_handler;
        g_pos_slot = 0;
    }
    if (g_gps_slot) {
        if (*g_gps_slot == (unsigned long)&gps_hook) *g_gps_slot = g_gps_b->handler;
        g_gps_slot = 0;
    }
    if (g_gps_mtx_ready) pthread_mutex_lock(g_gps_mtx);
    g_gps_raw.valid = 0;
    g_pos_raw.valid = 0;
    g_pos_logged = 0;
    g_gps_last_fix = ~0u;
    g_loc_sent.valid = 0;
    g_loc_sent.at_ms = 0;
    g_loc_sent.onloc_ms = 0;
    if (g_gps_mtx_ready) pthread_mutex_unlock(g_gps_mtx);
}
/* The volume, to learn it for a volume display later. Only watched, never taken (BMW gets every message as before), with logs
 * on, 300 lines a session at most. Car test 21: the knob and wheel button proxies (0, 1) never got a message. 2027.1.17 adds
 * the audio master's volume properties (2, 3): the level itself, if HmiMain is told of it (slot 8 as dark mode's properties).
 * Each line: the message's block, function, operation, length and first bytes, and the property's bytes from +120, only
 * when something changed. */
static const char* const kVolVt[4] = {"_ZTVN17CPxyCECenterStack20CAudioVolumeButtonCSE", "_ZTVN22CPxyControlElementsMFL18CAudioVolumeButtonE",
                                      "_ZTVN15CPxyAudioMaster13CVolumeActualE", "_ZTVN15CPxyAudioMaster12CAMGenVolumeE"};
static const char* const kVolName[4] = {"VOLUME knob: ", "VOLUME wheel +/-: ", "VOLUME actual: ", "VOLUME gen: "};
static unsigned long* g_vol_slot[4]; static unsigned long g_vol_orig[4];
static int g_vol_logged = 0;
static int vol_watch(int k, void* self, void* msg) {
    int rc = ((MsgHandler)g_vol_orig[k])(self, msg);
    if (!g_logs || g_vol_logged >= 300 || !msg) return rc;
    unsigned long m = (unsigned long)msg;
    unsigned fb = cw_u8(m + 4), fn = cw_u16(m + 6), op = cw_u8(m + 8), len = cw_u32(m + 24);
    unsigned long data = cw_u32(m + 16);
    unsigned char d[8], v[16]; unsigned dn = 0, i;
    if (len && len < 4096 && cw_ptr_ok(data & ~3UL)) for (dn = 0; dn < 8 && dn < len; ++dn) d[dn] = cw_u8(data + dn);
    for (i = 0; i < 16; ++i) v[i] = cw_u8((unsigned long)self + 120 + i);
    static unsigned char last[4][26]; static int have[4];
    unsigned char now[26]; now[0] = (unsigned char)op; now[1] = (unsigned char)dn;
    for (i = 0; i < 8; ++i) now[2 + i] = i < dn ? d[i] : 0;
    for (i = 0; i < 16; ++i) now[10 + i] = v[i];
    int same = have[k];
    for (i = 0; same && i < 26; ++i) same = last[k][i] == now[i];
    if (same) return rc;
    have[k] = 1; for (i = 0; i < 26; ++i) last[k][i] = now[i];
    char t[200]; unsigned n = put_str(t, 0, kVolName[k]);
    n = cw_put(t, n, "block 0x", fb, 2); n = cw_put(t, n, " fn 0x", fn, 3); n = cw_put(t, n, " op ", op, 1);
    n = put_str(t, n, " len "); n = put_int(t, n, (int)len); n = put_str(t, n, ":");
    for (i = 0; i < dn; ++i) n = cw_put(t, n, " ", d[i], 2);
    n = put_str(t, n, " | +120:");
    for (i = 0; i < 16; ++i) n = cw_put(t, n, " ", v[i], 2);
    t[n] = 0; clog(t);
    ++g_vol_logged;
    return rc;
}
static int vol_watch_0(void* self, void* msg) { return vol_watch(0, self, msg); }
static int vol_watch_1(void* self, void* msg) { return vol_watch(1, self, msg); }
static int vol_watch_2(void* self, void* msg) { return vol_watch(2, self, msg); }
static int vol_watch_3(void* self, void* msg) { return vol_watch(3, self, msg); }
static const MsgHandler kVolHook[4] = {&vol_watch_0, &vol_watch_1, &vol_watch_2, &vol_watch_3};
static void vol_install(void* self) {
    g_vol_logged = 0;
    for (int k = 0; k < 4; ++k) {
        if (g_vol_slot[k] || !self) continue;
        unsigned long* vt = (unsigned long*)dlsym(self, kVolVt[k]);
        unsigned long* slot = vt ? vt + 8 : 0;             /* vtable symbol + 32 bytes, as the other buttons */
        unsigned long h = slot ? *slot : 0;
        char t[80]; unsigned n = put_str(t, 0, kVolName[k]);
        if (!tui_code_ptr(h)) { n = put_str(t, n, "no handler, not watched"); t[n] = 0; clog(t); continue; }
        g_vol_orig[k] = h; g_vol_slot[k] = slot; *slot = (unsigned long)kVolHook[k];
        n = put_str(t, n, "watched (log only)"); t[n] = 0; clog(t);
    }
}
static void vol_restore() {
    for (int k = 0; k < 4; ++k) {
        if (g_vol_slot[k] && *g_vol_slot[k] == (unsigned long)kVolHook[k]) *g_vol_slot[k] = g_vol_orig[k];
        g_vol_slot[k] = 0;
    }
}
static void keys_install() {
    buttons_load();
    void* self = dlopen(0, 2);
    tui_key_install(self);                                 /* needs no HmiMain profile; resolves appmgr first */
    if (btn_cfg()->nav_outside != CPL_ACT_STOCK) nav_mm_install();   /* needs tui_key_install's appmgr */
    ptt_install(self);                                     /* needs no HmiMain profile */
    tel_install(self);                                     /* needs no HmiMain profile */
    (void)vol_install;   /* release: the volume level watch (log only, never called) stays out */
    if (!iba_profile_select()) { clog("keys: HmiMain not supported, no skip-key hook"); return; }
    if (!g_keys_xlat) {                                    /* this HmiMain build, once */
        for (int k = 0; k < 2; ++k) { g_kh[k].orig = iba_a(g_kh[k].orig); g_kh[k].getter = iba_a(g_kh[k].getter); }
        g_keys_xlat = 1;
    }
    for (int k = 0; k < 2; ++k) {
        KeyHook& h = g_kh[k];
        if (h.slot) continue;
        if (btn_cfg()->action[k == 0 ? CPL_BTN_MFL_SKIP : CPL_BTN_PANEL_SKIP] != CPL_ACT_SKIP) {
            clog(k ? "keys panel hook disabled by config (stock)" : "keys mfl hook disabled by config (stock)");
            continue;
        }
        unsigned long* vt = self ? (unsigned long*)dlsym(self, h.vtable) : 0;
        unsigned long* slot = vt ? vt + 8 : 0;             /* vtable symbol + 32 bytes */
        const unsigned long* g = (const unsigned long*)h.getter;
        int ok = slot && *slot == h.orig && g[0] == kKeyGetterSig[0] && g[1] == kKeyGetterSig[1] && g[2] == kKeyGetterSig[2];
        if (ok) {
            key_quiet_find(&g_kq[k], h.orig, 3, k ? "keys panel" : "keys mfl");   /* before the hook can run */
            h.slot = slot; *slot = (unsigned long)h.hook;   /* one aligned store */
        }
        clog_val(k ? "keys panel hook" : "keys mfl hook", ok ? 1 : slot ? (int)*slot : 0);
    }
    roller_install(self);
    sf_install(self);
    dark_install(self);
    ki_install(self);
    hud_install(self);
    tuiv_install(self);
    gps_install(self);
}
/* Only gives an entry back if it still holds our hook. */
static void keys_restore() {
    for (int k = 0; k < 2; ++k) {
        KeyHook& h = g_kh[k];
        if (!h.slot) continue;
        if (*h.slot == (unsigned long)h.hook) *h.slot = h.orig;
        h.slot = 0;
        key_quiet_reset(&g_kq[k]);
    }
    if (g_key_held && g_cp_input) { g_cp_input(CICPLAY_IN_BUTTON, g_key_held - 1, 0); }
    g_key_held = 0;
    roller_restore();
    sf_restore();
    dark_restore();
    ki_restore();
    hud_restore();
    ptt_restore();
    tel_restore();
    vol_restore();
    tui_key_restore();
    nav_mm_restore();
    tuiv_restore();
    gps_restore();
}

/* ======================= auto-open ======================= */
/* A thread started at create waits CPL_AUTO_DELAY_S, then:
 *  - stays off unless the HmiMain profile and the HMI executor checks passed
 *    (iba_profile_select(), iba_capture_pu()): Connect must run on the HMI thread;
 *  - stays off if autostart.off exists (Auto-open button), or if autostart.run is
 *    left from a start that never finished (a crash during an automatic start);
 *  - waits for io-usb (CPL_IO_USB): at CIC boot io-usb comes up after this thread starts
 *    (around ~40 s). If it goes away,
 *    the watch on it is dropped, and armed anew when it is back;
 *  - loads libcicplay and starts its USB watch (cicplay_watch_start, libusbdi
 *    insertion callback in usb_qnx.c: 05ac:12a8 / 12ac). Not while a session runs: the first
 *    look at the phone is CPL_AUTO_SETTLE_MS later. An Apple phone attached (or already there
 *    when it arms) and no session running, no other cicaalive running, at
 *    least CPL_AUTO_COOLDOWN_MS after the last session: write autostart.run
 *    (fsync), post Connect to the HMI thread. The page opens when the picture runs
 *    (message("Player started.")); autostart.run goes once the picture has been on
 *    CPL_AUTO_OK_MS or the session has ended (ao_done()).
 *  - CPL_AUTO_MAX_FAILS automatic starts in a row without a picture pause it until
 *    the Auto-open button is pressed (a phone that fails every time would otherwise
 *    be retried at each re-enumeration). */
static void ao_trigger() {
    if (g_cp_polling || (auto_busy_control() && auto_stopping())) return;
    int other = foreign_live();
    if (other) { clog_val("auto-open: a cicaalive that is not ours runs, not starting; pid", other); return; }
    if (!touch(CPL_AUTO_MARK, 1)) { clog("auto-open: cannot write the marker, not starting"); return; }
    g_ao_running = 1; g_ao_trigger_ms = mono_ms();
    if (!hmi_post(JOB_CONNECT_AUTO)) ao_cancel("auto-open: HMI executor refused");
}
/* What the phone is only told at the connect: frames per second, the wheel's side, the mirroring receiver, and whether
 * there is a dark look. Changed on the Settings page: once the choice has stood 4 s and no call is on, the session ends
 * and connects again by itself. */
struct SetAtConnect { int fps, right, mirror; };
static SetAtConnect g_set_was;
static volatile int g_set_again = 0;
static volatile long g_set_again_ms = 0;
static int set_int(const char* path, int def) {
    char t[16]; int f = open(path, 0), n = f < 0 ? 0 : read(f, t, sizeof t), v = 0, k = 0;
    if (f >= 0) close(f);
    while (k < n && t[k] >= '0' && t[k] <= '9' && v < 100000) v = v * 10 + (t[k++] - '0');
    return k ? v : def;
}
static SetAtConnect set_read() {
    SetAtConnect s;
    s.fps = set_int(CPL_FPS_TXT, CPL_FPS); s.right = set_int(CPL_DRIVE_TXT, 0) == 1; s.mirror = file_exists(CPL_MIRROR_ON);
    return s;
}
static void set_tick() {
    static SetAtConnect seen; static int seen_dark = 0; static long since = 0;
    if (!g_cp_polling) {
        since = 0;
        if (!g_set_again || g_ao_running) return;
        unsigned long gone = (unsigned long)(mono_ms() - g_ao_last_end);
        if ((unsigned long)(mono_ms() - g_set_again_ms) > 60000UL) { g_set_again = 0; clog("settings: not reconnected, press Connect"); }
        else if (gone >= (unsigned long)CPL_AUTO_COOLDOWN_MS) {
            ao_trigger();
            if (g_ao_running) { g_set_again = 0; clog("settings: connecting again"); }
        }
        return;
    }
    if (g_set_again || g_bye || !g_session_shown || !g_cp_busy || !g_cp_busy() || !g_cp_input) return;
    SetAtConnect s = set_read();
    static int dark_tried = 0;                             /* once per choice, whatever that session makes of it */
    if (g_dark_mode == DARK_NEVER || g_dark_told) dark_tried = 0;
    int dark = !g_dark_told && g_dark_mode != DARK_NEVER && !dark_tried;
    int need = s.fps != g_set_was.fps || s.right != g_set_was.right || dark ||
               (s.mirror != g_set_was.mirror && cicplay_is_wireless());
    if (!need) { since = 0; return; }
    if (!since || s.fps != seen.fps || s.right != seen.right || s.mirror != seen.mirror || dark != seen_dark) {
        seen = s; seen_dark = dark; since = mono_ms() | 1; return;
    }
    if ((unsigned long)(mono_ms() - since) < 4000UL || tel_call_state() != CPL_CALL_IDLE) return;
    if (dark) dark_tried = 1;
    since = 0; g_set_again_ms = mono_ms(); g_set_again = 1;
    clog("settings: changed what the phone is told at the connect -> CarPlay reconnects");
    g_cp_input(CICPLAY_IN_BYEBYE, 0, 0);
}
static int ao_eval() {
    if (!iba_profile_select() || !g_iba_marshal_ok) return AO_NOHMI;
    if (g_ao_crash) return AO_CRASH;
    if (g_ao_off) return AO_OFF;
    if (g_ao_fails >= CPL_AUTO_MAX_FAILS) return AO_PAUSED;
    return AO_ON;
}

static void set_note() { g_set_was = set_read(); g_set_again = 0; }

static void hmi_ao_loop(volatile int* quit_flag) {
    if (!quit_flag || *quit_flag || !g_app) return;
    g_ao_off = file_exists(CPL_AUTO_OFF);
    g_ao_crash = file_exists(CPL_AUTO_MARK);
    if (g_ao_crash) clog("auto-open: autostart.run left by an unfinished automatic start -> off");
    int watching = 0, pending = 0, last = 0, waiting = 0;
    long armed = 0, tried = 0;
    /* The wireless adapter's return: the USB watch kept up for it when auto-open has none (car test 20: auto-open off,
     * so nothing saw the adapter come back). dw_arr: arrivals when it began; dw_ms: the last change seen. */
    int dwatch = 0, dw_arr = 0, dw_seen = 0; long dw_ms = 0;
    while (!(*quit_flag) && g_app) {
        int st = ao_eval();
        int usb = file_exists(CPL_IO_USB);
        if (!usb) g_ao_usb_tries = 0;                      /* io-usb's next start counts anew */
        if (dwatch && st == AO_ON) { dwatch = 0; watching = 1; armed = mono_ms(); last = g_cp_arrivals(); pending = 0; }   /* auto-open takes it over */
        if (st == AO_ON && !watching && !g_ao_lib_failed && !g_cp_polling && usb &&
            (!g_ao_usb_tries || (unsigned long)(mono_ms() - tried) >= (unsigned long)CPL_AUTO_USB_RETRY_MS)) {
            if (!load_lib(0) || !g_cp_watch_start) { g_ao_lib_failed = 1; clog("auto-open: libcicplay not usable"); }
            else if (g_cp_watch_start() != 0) {
                tried = mono_ms();
                clog_val("auto-open: io-usb is up but no USB watch, attempt", ++g_ao_usb_tries);
                if (g_ao_usb_tries >= CPL_AUTO_USB_TRIES) g_ao_lib_failed = 1;
            } else {
                watching = 1; g_ao_usb_tries = 0; armed = mono_ms();
                last = g_cp_arrivals(); pending = g_cp_present(); clog_val("auto-open armed, iPhone present", pending);
            }
        } else if (watching && st != AO_ON) { g_cp_watch_stop(); watching = 0; pending = 0; clog("auto-open disarmed"); }
        /* io-usb gone: the connection to it is dead (a Connect would reuse it). Not under a session. */
        else if (watching && !usb && !g_cp_polling) { g_cp_watch_stop(); watching = 0; pending = 0; clog("auto-open: io-usb gone, disarmed"); }
        if (st == AO_ON && !watching && !usb) { if (!waiting) { waiting = 1; clog("auto-open: waiting for io-usb"); } }
        else waiting = 0;
        if (st == AO_ON && g_ao_lib_failed) st = AO_NOLIB;
        else if (st == AO_ON && !watching) st = AO_WAIT;
        if (st != g_ao_state) { g_ao_state = st; status_line(g_app); }
        /* Connect posted but never run (executor stopped answering): give up on it. */
        if (g_ao_running && !g_cp_polling && (unsigned long)(mono_ms() - g_ao_trigger_ms) > 20000UL)
        {
            static int again = 0;
            ao_cancel("auto-open: Connect did not run on the HMI thread");
            if (again < 3 && g_cp_present && g_cp_present()) { ++again; pending = 1; clog_val("auto-open: tried again (HmiMain was busy)", again); }   /* car test 36: 21 s at the start */
        }
        if (watching && (unsigned long)(mono_ms() - armed) >= (unsigned long)CPL_AUTO_SETTLE_MS) {
            int n = g_cp_arrivals();
            if (n != last) { last = n; pending = 1; clog("auto-open: iPhone attached"); }
            /* After a session (also after Disconnect) only a new plug-in counts: the phone
               re-enumerates when a session switches it to CarPlay mode or lets it go. */
            if (g_ao_need_unplug && !g_cp_polling && !g_cp_present()) { g_ao_need_unplug = 0; clog("auto-open: iPhone unplugged"); }
            if (pending) {
                if (g_cp_polling || g_ao_running || g_ao_need_unplug) pending = 0;   /* our own session's re-enumeration */
                else if ((unsigned long)(mono_ms() - g_ao_last_end) >= (unsigned long)CPL_AUTO_COOLDOWN_MS || !g_ao_last_end) {
                    pending = 0;
                    if (g_cp_present()) ao_trigger();
                }
            }
        }
        /* The wireless adapter back after it was pulled out: connect again once it has been there, unchanged, 6 s (it
         * re-enumerates while it starts). */
        if (g_dongle_again && !watching && !dwatch && !g_cp_polling && g_cp_watch_start && g_cp_arrivals) {
            if (g_cp_watch_start() == 0) { dwatch = 1; dw_arr = g_cp_arrivals(); dw_seen = 0; dw_ms = mono_ms(); clog("wireless adapter: watching for its return"); }
            else { g_dongle_again = 0; clog("wireless adapter: no USB watch, press Connect"); }
        }
        if (g_dongle_again && !g_cp_polling && !g_ao_running) {
            long now = mono_ms();
            int arr = g_cp_arrivals ? g_cp_arrivals() : 0, here = g_cp_present();
            if (arr != dw_arr) { dw_arr = arr; dw_seen = 1; dw_ms = now; clog_val("wireless adapter: plugged in, arrivals", arr); }
            if ((unsigned long)(now - g_dongle_again_ms) > (unsigned long)CPL_DONGLE_AGAIN_MS) { g_dongle_again = 0; clog("wireless adapter: not back in 10 min, press Connect"); }
            else if (!here) { if (g_dongle_again == 1) { g_dongle_again = 2; clog("wireless adapter: gone"); } dw_ms = now; }
            else if ((dw_seen || g_dongle_again == 2) && (unsigned long)(now - dw_ms) >= 6000UL) {
                ao_trigger();
                if (g_ao_running) { g_dongle_again = 0; clog("wireless adapter back: connecting again"); }
            }
        }
        if (dwatch && !g_dongle_again && !g_cp_polling && !g_ao_running) { g_cp_watch_stop(); dwatch = 0; }
        /* Clamp R: a session held for a call ends with the call; Clamp R on after its disconnect connects once more. The
           phone is still there, so there is no unplug to wait for. */
        { static void* hm = 0; if (!hm) hm = dlopen(0, 2); clamp_install(hm); }
        clamp_tick();
        if (g_clamp_again && !g_cp_polling && !g_ao_running) {
            unsigned long since = (unsigned long)(mono_ms() - g_clamp_again_ms);
            if (st != AO_ON) { g_clamp_again = 0; clog("[cpl.clamp.no_auto] Clamp R on: Auto-open is off, CarPlay waits for Connect"); }
            else if (since > (unsigned long)CPL_CLAMP_AGAIN_GIVE_UP_MS) { g_clamp_again = 0; clog("Clamp R on: not reconnected, press Connect"); }
            else if ((unsigned long)(mono_ms() - g_ao_last_end) >= (unsigned long)CPL_AUTO_COOLDOWN_MS &&
                     g_cp_present && g_cp_present()) {
                g_clamp_again = 0;
                ao_trigger();
                clog(g_ao_running ? "Clamp R on: connecting again" : "Clamp R on: the automatic Connect did not start");
            }
        }
        set_tick();
        /* After a USB hang. Tried each second while the old picture is still closing, then given up. */
        if (g_usb_again && !g_cp_polling && !g_ao_running) {
            unsigned long since = (unsigned long)(mono_ms() - g_usb_again_ms);
            if (since > (unsigned long)CPL_USB_AGAIN_GIVE_UP_MS) { g_usb_again = 0; clog("USB hang: not reconnected, press Connect"); }
            else if (since >= (unsigned long)CPL_AUTO_COOLDOWN_MS) {
                ao_trigger();
                if (g_ao_running) { g_usb_again = 0; ++g_usb_agains; clog("USB hang: connecting again"); }
            }
        }
        sleep(1);
    }
    if (watching && g_cp_watch_stop) g_cp_watch_stop();
}

static void hmi_on_connect(void* app) {
    status_line(app);
    do_connect(app, 0);
}
static void hmi_on_disconnect(void* app) {
    g_screen_vis = -1;
    g_bye = 1; g_usb_again = 0; g_dongle_again = 0; g_set_again = 0;
    clamp_user();
    if (g_cp_busy && g_cp_busy() && g_cp_input) { g_cp_input(CICPLAY_IN_BYEBYE, 0, 0); clog("Disconnect pressed"); }
    else if (!g_cp_polling) close_retry(app);
}
static void hmi_on_auto(void* app) {
    int s = g_ao_state;
    int is_off = s == AO_WAIT ? file_exists(CPL_AUTO_OFF) || file_exists(CPL_AUTO_MARK)
                              : s == AO_OFF || s == AO_CRASH || s == AO_PAUSED;
    if (is_off) {
        if (!g_ao_running) unlink(CPL_AUTO_MARK);
        unlink(CPL_AUTO_OFF);
        g_ao_off = 0; g_ao_crash = 0; g_ao_fails = 0; g_ao_usb_tries = 0; g_ao_lib_failed = 0;
        clog("Auto-open on");
    } else {
        touch(CPL_AUTO_OFF, 1); g_ao_off = 1;
        clog("Auto-open off");
    }
    status_line(app);
}
static void hmi_on_logs(void* app, int on) {
    g_logs = on;
    status_line(app);
}
static void hmi_on_page_open(void* app) {
    status_line(app);
}
/* ---- "Phones" pages: the list in the order the phones are called (bt_stack.c), and one phone. HMI thread only. ---- */
static bt_phone g_ph[CPL_PHONE_ROWS];
static int g_ph_n;              /* how many of g_ph are phones */
static char g_ph_mac[18];       /* the phone whose page is open */
static int g_ph_sure;           /* "Remove" pressed once */
static const char* g_ph_note;   /* stays on the list's line until the list is opened anew */

#define PHONE_TEXT_MAX (BT_PHONE_NAME + 64)   /* a name and the texts around it */
static int phone_same(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }
static unsigned put_phone(char* t, unsigned n, const bt_phone& p) {
    if (p.name[0]) return put_str(t, n, p.name);
    n = put_str(t, n, CPL_MSG_PHONE_NONAME);
    t[n++] = p.mac[12]; t[n++] = p.mac[13]; t[n++] = p.mac[15]; t[n++] = p.mac[16];
    return n;
}
static void phones_show(void* app, const char* line) {
    int all = bt_phones_list(CPL_STATE_DIR, g_ph, CPL_PHONE_ROWS), last = 1;
    g_ph_n = all < CPL_PHONE_ROWS ? all : CPL_PHONE_ROWS;
    for (int i = 0; i < CPL_PHONE_ROWS; ++i) {
        char t[PHONE_TEXT_MAX]; unsigned n;
        if (i >= g_ph_n) { ui(app, MODEL_PHONE_ROW + i, CPL_MSG_PHONE_FREE); continue; }
        const bt_phone& p = g_ph[i];
        n = put_phone(t, 0, p);
        n = put_str(t, n, p.main ? CPL_MSG_PHONE_IS_MAIN : p.used && last ? CPL_MSG_PHONE_IS_LAST : "");
        n = put_str(t, n, p.here ? CPL_MSG_PHONE_HERE : "");
        t[n] = 0;
        if (!p.main) last = 0;
        ui(app, MODEL_PHONE_ROW + i, t);
    }
    if (line) g_ph_note = line;
    ui(app, MODEL_PHONES_LINE, g_ph_note ? g_ph_note : !all ? CPL_MSG_PHONES_NONE : all > CPL_PHONE_ROWS ? CPL_MSG_PHONES_MORE
                                                                                           : CPL_MSG_PHONES_ORDER);
}
static const bt_phone* phone_chosen() {
    int all = bt_phones_list(CPL_STATE_DIR, g_ph, CPL_PHONE_ROWS);
    g_ph_n = all < CPL_PHONE_ROWS ? all : CPL_PHONE_ROWS;
    for (int i = 0; i < g_ph_n; ++i) if (phone_same(g_ph[i].mac, g_ph_mac)) return &g_ph[i];
    return 0;
}
static void phone_show(void* app, const char* line) {
    char t[PHONE_TEXT_MAX];
    const bt_phone* p = phone_chosen();
    if (!p) return;
    t[put_phone(t, put_str(t, 0, CPL_MSG_PHONE_CONNECT), *p)] = 0;
    ui(app, MODEL_PHONE_CONNECT, t);
    ui(app, MODEL_PHONE_MAIN, p->main ? CPL_MSG_PHONE_MAIN_YES : CPL_MSG_PHONE_MAIN_NO);
    ui(app, MODEL_PHONE_REMOVE, g_ph_sure ? CPL_MSG_PHONE_REMOVE_SURE : CPL_MSG_PHONE_REMOVE);
    ui(app, MODEL_PHONE_LINE, line);
}
/* ---- Bluetooth pairing page (from wdijahah's 2026.12.19): the code the stack waits on (bt_phones_pairing), to compare
 * with the iPhone's. The session's loop notices a new code within a second and posts JOB_PAIR; the page opens on the HMI
 * thread. ---- */
static volatile int g_pair_polled;        /* session loop: the request last posted, and whether it had a name */
static volatile int g_pair_polled_named;
static int g_pair_shown;                  /* the request on the page, 0: none (HMI thread) */

static void pair_poll() {
    char code[7], name[BT_PHONE_NAME];
    int r = bt_phones_pairing(code, name), named = r && name[0];
    if (r == g_pair_polled && named == g_pair_polled_named) return;
    g_pair_polled = r; g_pair_polled_named = named;
    if (!hmi_post(JOB_PAIR)) clog("pairing: the code page not opened (HMI executor not usable)");
}
/* The page for the code waiting now; open: bring it on screen if it is a new one. */
static void pair_show(void* app, int open) {
    char code[7], name[BT_PHONE_NAME], t[BT_PHONE_NAME + 128];   /* the name and the texts around it */
    int r = bt_phones_pairing(code, name);
    if (!r) {
        if (g_pair_shown) {   /* gone unanswered: no answer in time, or the iPhone ended it */
            g_pair_shown = 0;
            clog("pairing: the code left the page unanswered");
            ui(app, MODEL_PAIR_TEXT, CPL_MSG_PAIR_ENDED);
            ui(app, MODEL_PAIR_CODE, "");
        }
        return;
    }
    int fresh = r != g_pair_shown;
    g_pair_shown = r;
    unsigned n = put_str(t, put_str(t, 0, CPL_MSG_PAIR_WITH), name[0] ? name : CPL_MSG_PAIR_NONAME);
    n = put_str(t, put_str(t, n, ". "), CPL_MSG_PAIR_ASK);
    t[n] = 0;
    ui(app, MODEL_PAIR_TEXT, t);
    n = put_str(t, 0, CPL_MSG_PAIR_CODE);
    for (int i = 0; i < 6 && code[i]; ++i) { if (i == 3) t[n++] = ' '; t[n++] = code[i]; }
    t[n] = 0;
    ui(app, MODEL_PAIR_CODE, t);
    ui(app, MODEL_PAIR_YES, CPL_MSG_PAIR_YES);
    ui(app, MODEL_PAIR_NO, CPL_MSG_PAIR_NO);
    if (fresh && open) { clog("pairing: the code page opened"); host_trigger(app, EVENT_PAIR); }
}
static void pair_job(void* app) { if (app) pair_show(app, 1); }
/* Yes, taken: the CarPlay page, its status line follows the session. No, or the code gone: the Phones page with a note. */
static void pair_answer(void* app, int yes) {
    int r = g_pair_shown;
    g_pair_shown = 0;
    int ok = r && bt_phones_confirm(r, yes) == 0;
    clog_val(yes ? "pairing: Yes on the page, taken" : "pairing: No on the page, taken", ok);
    if (ok && yes) { host_trigger(app, EVENT_MAIN); return; }
    phones_show(app, CPL_MSG_PAIR_ENDED);
    host_trigger(app, EVENT_PHONES);
}
static void hmi_on_phones(void* app, int what) {
    if (!app) return;
    if (what == CPL_PAIR_SHOW) { pair_show(app, 0); return; }
    if (what == CPL_PAIR_YES || what == CPL_PAIR_NO) { pair_answer(app, what == CPL_PAIR_YES); return; }
    if (what >= CPL_PHONE_ROW) {
        int i = what - CPL_PHONE_ROW;
        if (i >= g_ph_n) return;      /* a free row */
        g_ph_mac[put_str(g_ph_mac, 0, g_ph[i].mac)] = 0;
        g_ph_sure = 0;
        phone_show(app, "");
        host_trigger(app, EVENT_PHONE);
        return;
    }
    if (what == CPL_PHONES_SHOW || what == CPL_PHONES_OPEN) {
        if (what == CPL_PHONES_OPEN) g_ph_note = 0;
        phones_show(app, 0);
        if (what == CPL_PHONES_OPEN) host_trigger(app, EVENT_PHONES);
        return;
    }
    if (what == CPL_PHONES_ADD) {
        if (bt_phones_ask(0) != 0) { phones_show(app, CPL_MSG_PHONE_DISCONNECT_FIRST); return; }
        clog("phones: add");
        phones_show(app, CPL_MSG_PHONES_ADDING);
        do_connect(app, 0);
        return;
    }
    if (what == CPL_PHONE_SHOW) { phone_show(app, ""); return; }
    const bt_phone* p = phone_chosen();
    if (!p) return;
    if (what != CPL_PHONE_REMOVE) g_ph_sure = 0;
    if (what == CPL_PHONE_MAIN) {
        int ok = bt_phones_set_main(CPL_STATE_DIR, g_ph_mac, !p->main) == 0;
        clog_val("phones: main phone changed, saved", ok);
        phone_show(app, ok ? "" : CPL_MSG_PHONE_NOT_SAVED);
    } else if (what == CPL_PHONE_CONNECT) {
        if (p->here) { phone_show(app, CPL_MSG_PHONE_HERE_ALREADY); return; }
        if (bt_phones_ask(g_ph_mac) != 0) { phone_show(app, CPL_MSG_PHONE_DISCONNECT_FIRST); return; }
        clog("phones: connect now");
        do_connect(app, 0);
        host_trigger(app, EVENT_MAIN);
    } else if (what == CPL_PHONE_REMOVE) {
        if (p->here) { phone_show(app, CPL_MSG_PHONE_DISCONNECT_FIRST); return; }
        if (!g_ph_sure) { g_ph_sure = 1; phone_show(app, ""); return; }
        g_ph_sure = 0;
        int ok = bt_phones_remove(CPL_STATE_DIR, g_ph_mac) == 0;
        clog_val("phones: one removed, saved", ok);
        phones_show(app, ok ? CPL_MSG_PHONE_REMOVED : CPL_MSG_PHONE_NOT_SAVED);
        host_trigger(app, EVENT_PHONES);
    }
}
static void hmi_on_keys(const unsigned* values, unsigned valid) {
    key_event(0, values, valid);
}
static void hmi_on_focus(int gained, int has_val) {
    focus_event(gained, has_val);
}
static void hmi_on_visible(int vis) {
    visible_event(vis);
    fs_visible(vis);
}
static void hmi_destroy() {
    clamp_restore();
    keys_restore();
    fs_unhook();
    tilt_release("plugin destroyed");
    tui_keys_release("plugin destroyed");
    cluster_draw_leave();
    cluster_rec_stop("CLUSTER rec: the plugin goes");
    auto_runtime_shutdown();
    /* As with 0x80, no connection request is sent from destroy (its answer would come
       to a listener target that is destroyed below). */
    if (g_v.st != V_IDLE) {
        clog_val("destroy: audio 0x31 not released, state", g_v.st);
        if (g_cp_voice_conn) g_cp_voice_conn(0);
        g_v.st = V_IDLE;
    }
    if (g_p.st != P_IDLE) {
        clog_val("destroy: audio 0x58 not released, state", g_p.st);
        if (g_cp_prompt_conn) g_cp_prompt_conn(0);
        g_p.st = P_IDLE;
    }
    route_set(0);
    /* L1 first: the capture bound back before anything else (libcicplay's atexit and signal handlers cover HmiMain's own
       end); idempotent. */
    if (g_cp_l1_release) { clog("destroy: L1 released, capture bound back"); g_cp_l1_release("plugin destroyed"); }
    /* DSP told to stop writing; the surfaces are not freed (it may still be mid-picture), they go with HmiMain. */
    if (g_cp_rgb_stop && (g_rgb_active || g_rgb_pending)) { clog("destroy: native route enable 0"); g_cp_rgb_stop(); }
    if (g_iba_target_live && pthread_self() == g_iba_tid) {
        typedef void (*Dtor)(void*); ((Dtor)iba_a(0x08d6ed6cUL))(g_iba_target); g_iba_target_live = 0;
    }
    g_app = 0;
}

static const cpl_hmi_ops kHmiOps = {
    CPL_HMI_API_VERSION,
    &hmi_on_connect,
    &hmi_on_disconnect,
    &hmi_on_auto,
    &hmi_on_logs,
    &hmi_on_page_open,
    &hmi_on_dark,
    &hmi_on_phones,
    &hmi_on_keys,
    &hmi_on_focus,
    &hmi_on_visible,
    &hmi_on_location,
    &hmi_ao_loop,
    &hmi_destroy
};
#ifndef CPL_HMI_HOST_TEST
} /* anonymous namespace */
#endif

extern "C" const cpl_hmi_ops* cicplay_hmi_bind(const cpl_hmi_host* host) {
    if (!host || host->version != CPL_HMI_API_VERSION) return 0;
    g_host = *host;
    g_app = host->app;
    g_hmi_tid = host->hmi_tid;
    g_logs = host->logs_on;
    if (!g_gps_mtx_ready) g_gps_mtx_ready = (pthread_mutex_init(g_gps_mtx, 0) == 0);
    auto_runtime_init();
#ifndef CPL_HMI_HOST_TEST
    hmi_bind_cicplay();
    iba_capture_pu();
    /* without popups.on nothing of HmiMain's is patched */
    if (!g_fs.looked && file_exists(CPL_POPUPS_ON)) fs_lookup();
#else
    if (!g_iba_marshal_ok) iba_capture_pu();
#endif
    /* A Bluetooth pairing waits for the code to be confirmed on the pairing page, which opens through the HMI executor.
     * Without the executor the page cannot open: phones pair without a code, as before. */
    bt_phones_pairing_ui(g_iba_marshal_ok);
    if (!g_iba_marshal_ok) clog("pairing: no HMI executor, so no code page: Bluetooth pairs without a code");
    return &kHmiOps;
}

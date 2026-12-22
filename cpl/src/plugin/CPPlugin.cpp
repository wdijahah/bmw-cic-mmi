/* CPPlugin: thin NOR-flash shim for wired/wireless CarPlay on BMW CIC HIGH (QNX 6.3.2, SH4).
 *
 * Lives on /mnt/EFS_RO/Hmi/data/ro/Plugins/CPL/CPPlugin.so so HmiMain always finds and
 * loads the plugin at boot regardless of HDD spin-up timing. Keeps only HmiMain's C++
 * PluginApp / Parcel / KeyMap glue, early-boot hooks (HMI ProcUnit capture, nosvs.on),
 * and a single dlopen/dlsym of cicplay_hmi_bind() from /mnt/hbdebug/cpl/libcicplay.so.
 *
 * All heavy HMI logic (IBA build profiles, display/audio/voice/L1 state machine,
 * key/PTT/Tel/TUI/GPS hooks and SH4 scanners, HSCT resolver, camera guard, auto-open
 * loop) lives in src/plugin/cpl_hmi.cpp inside libcicplay.so on HDD. */
namespace bmw {
class IDispatcher;
class Bundle;
class Parcel;
class Variant { public: unsigned int type() const; };
template <class K, class V> class Map {
public:
    void* getAssocAt(const K&, unsigned int&) const;
};
template <class T> class BasicString {
public:
    explicit BasicString(const T*);
    BasicString(const BasicString&);
    ~BasicString();
    const T* c_str() const;
    unsigned int length() const;
private:
    T* data;
};
/* Verified layout (AAPlugin): operator() == stub(object, parcel). object != 0. */
template <class R, class A1, class A2, class A3, class A4> class Delegate {
public:
    void* object;
    R (*stub)(void*, A1);
};
class PluginApp {
public:
    void updateModel(unsigned, int);
    PluginApp(IDispatcher&, BasicString<char>, const Bundle& dependencies, const Bundle& parameters);
    void addHandler(unsigned, const Delegate<bool, const Parcel&, void, void, void>&);
    void addHandler(unsigned, unsigned, const Delegate<bool, const Parcel&, void, void, void>&);
    /* addHandlerWithMap is not linked: older libAppFramework builds lack it (key_handlers()). */
    void updateModel(unsigned, const char*);
    void triggerEvent(unsigned);
private:
    unsigned int reserved[128];   /* deliberately oversized (native layout >= 268 B) */
};
}

#include "cpl_messages.h"
#include "cpl_paths.h"
#include "cpl_hmi_api.h"
#include "dark_mode.h"

/* QNX 6.3 libc (no C++ runtime headers available for this target). */
extern "C" {
int open(const char*, int, ...);
int write(int, const void*, unsigned int);
int close(int);
int read(int, void*, unsigned int);
int fsync(int);
void sync(void);
long lseek(int, long, int);
int unlink(const char*);
int rename(const char*, const char*);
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

typedef char pointer_must_be_32_bits[sizeof(void*) == 4 ? 1 : -1];
typedef bmw::Delegate<bool, const bmw::Parcel&, void, void, void> Handler;
typedef char delegate_must_be_two_words[sizeof(Handler) == 8 ? 1 : -1];

namespace {

/* IDs must match CPPlugin.xml. */
enum {
    ACTION_BACK_MAIN = 303,
    ACTION_CONNECT = 381, ACTION_DISCONNECT = 387, ACTION_LOGS = 304,
    ACTION_AUTO = 389,
    ACTION_DARK_PAGE = 390, ACTION_DARK_FIRST = 391,   /* 391..394: the modes of dark_mode.h in order */
    MODEL_DARK_FIRST = 395, MODEL_DARK_LINE = 399, MODEL_DARK_BUTTON = 400,     /* 395..398: those buttons' texts */
    ACTION_ARROWS = 464, MODEL_ARROWS_BUTTON = 401,     /* the cluster arrows on / off (arrows.hidden) */
    PAGE_DARK = 30, PAGE_DARK_FIRST = 31, EVENT_DARK = 407,
    ACTION_PHONES = 440, ACTION_PHONE_ROW = 441, /* 441..446 */
    ACTION_PHONE_ADD = 447, ACTION_PHONE_CONNECT = 448, ACTION_PHONE_MAIN = 449, ACTION_PHONE_REMOVE = 450,
    PAGE_PHONES = 40, PAGE_PHONES_FIRST = 41, PAGE_PHONE = 50, PAGE_PHONE_FIRST = 51,
    /* Bluetooth pairing: the code to compare with the iPhone's, Yes / No (page 120; wdijahah's 70 is our Cluster page) */
    ACTION_PAIR_YES = 650, ACTION_PAIR_NO = 651, PAGE_PAIR = 120, PAGE_PAIR_FIRST = 121, PAGE_PAIR_CODE = 122,
    PAGE_PAIR_YES = 124,
    /* Settings (60) and Cluster (70) pages: each button shows its value and changes it when pressed */
    ACTION_CLUSTER_PAGE = 470, ACTION_SET_FPS = 471, ACTION_SET_AUDIO = 472, ACTION_SET_MIRROR = 473, ACTION_SET_DRIVE = 474,
    ACTION_SET_STREET = 475, ACTION_SET_LANES = 476, ACTION_SET_CALLS = 477, ACTION_SETTINGS_PAGE = 478,
    MODEL_S_AUTO = 490, MODEL_S_FPS = 491, MODEL_S_AUDIO = 492, MODEL_S_MIRROR = 493, MODEL_S_DRIVE = 494,
    MODEL_S_LOGS = 495, MODEL_S_NOTE = 496, MODEL_S_STREET = 497, MODEL_S_LANES = 498, MODEL_S_CALLS = 499,
    /* choice pages (a list, the current one marked, as BMW's): 80 Max FPS, 90 audio buffer, 100 missed calls, 110 volume
     * boost; choices 541..560 (models 511..530) in that order, the boost's row 505 (model 531), events 414..417 */
    ACTION_CHOICE_FIRST = 541,   /* not 481: 494..500 are model ids too, and one id cannot be both (car test 21) */ MODEL_CHOICE_FIRST = 511, ACTION_BOOST_PAGE = 505, MODEL_S_BOOST = 531, EVENT_CHOICE_FIRST = 414,
    PAGE_CHOICE_FIRST = 80, ACTION_SET_BMWNAV = 510, MODEL_S_BMWNAV = 532, MODEL_S_BMWBT = 533, ACTION_SET_BMWBT = 534, MODEL_S_BAR = 535, ACTION_SET_BAR = 536,
    ACTION_SET_TEL = 537, MODEL_S_TEL = 538,
    MODEL_C_NOTE = 500, ACTION_SET_SONGS = 479, ACTION_SET_MARK = 480, MODEL_S_SONGS = 501, MODEL_S_MARK = 502,
    PAGE_SET = 60, PAGE_SET_FIRST = 61, PAGE_CLU = 70, PAGE_CLU_FIRST = 71, EVENT_SET = 412, EVENT_CLU = 413,
    MODEL_STATUS = 382,
    MODEL_SCREEN = 386,
    PAGE_MAIN = 20, PAGE_MAIN_FIRST = 21,
    CP_SCREEN = 410, CP_KEYS = 411,
    CP_EVENT_VISIBLE = 11, CP_PARAM_VISIBLE = 23,
    TUI_EVENT_VIDEOCHANNEL = 6,
    EVENT_OPEN_CP = 402, EVENT_MAIN = 406,
    DATA_LOCATION = 430, DATA_MILEAGE = 432, DATA_RANGE = 433, DATA_UNITS = 434   /* 432-434: BMW Status page */
};

#ifdef CPL_HMI_HOST_TEST
/* Host unit test of the display state machine: include the real HMI runtime
 * in the same translation unit so all scenarios can inspect internal state while
 * still exercising the cpl_hmi_host / cpl_hmi_ops C ABI boundary. */
#include "cpl_hmi.cpp"
#endif

/* ---------------- minimal shim helpers (NOR flash) ---------------- */
static unsigned int sh_put_int(char* buf, unsigned int pos, int v) {
    char tmp[12]; unsigned int n = 0;
    unsigned int u = v < 0 ? (unsigned int)(-v) : (unsigned int)v;
    if (v < 0) buf[pos++] = '-';
    do { tmp[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    while (n) buf[pos++] = tmp[--n];
    return pos;
}
static unsigned int sh_put_str(char* buf, unsigned int pos, const char* s) {
    while (*s) buf[pos++] = *s++;
    return pos;
}
static long sh_mono_ms() {
    struct timespec t; clock_gettime(2 /* CLOCK_MONOTONIC */, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}
static int sh_file_exists(const char* p) { return access(p, 0) == 0; }
static int sh_touch(const char* p, int sync) {
    int f = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (f < 0) return 0;
    if (sync) { write(f, "1\n", 2); fsync(f); }
    close(f); return 1;
}

#ifdef CPL_HMI_HOST_TEST
#define sh_logs g_logs
#else
static volatile int sh_logs = 0;
#endif
#include "log_turn.h"
static int sh_clog(const char* s) {
    if (!sh_logs) return 1;
    int f = open(CPL_LOGDIR "/plugin.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (f >= 0 && lseek(f, 0, 2 /* SEEK_END */) > CPL_LOG_MAX && cpl_log_aside(CPL_LOGDIR "/plugin.log")) {
        close(f); f = open(CPL_LOGDIR "/plugin.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    }
    if (f < 0) return 1;
    char t[24]; unsigned k = sh_put_int(t, 0, (int)sh_mono_ms()); t[k++] = ' '; write(f, t, k);
    unsigned n = 0; while (s[n]) ++n;
    write(f, s, n); write(f, "\n", 1); close(f);
    return 1;
}
static void sh_clog_val(const char* tag, int value) {
    if (!sh_logs) return;
    char b[112]; unsigned n = sh_put_str(b, 0, tag); n = sh_put_str(b, n, "="); n = sh_put_int(b, n, value); b[n] = 0; sh_clog(b);
}

/* ---------------- UI & PluginApp bridge ---------------- */
static bmw::PluginApp* sh_app = 0;
static unsigned long sh_ui_mtx[16];
static volatile int sh_ui_ready = 0;
static int sh_hmi_tid = -1;
static void* sh_hmi_pu = 0;
static unsigned long sh_hmi_pu_fn = 0;

struct ShUiGuard {
    int locked;
    ShUiGuard() : locked(0) { if (sh_ui_ready && pthread_self() != sh_hmi_tid) { pthread_mutex_lock(sh_ui_mtx); locked = 1; } }
    ~ShUiGuard() { if (locked) pthread_mutex_unlock(sh_ui_mtx); }
};
static void sh_ui(void* a, unsigned m, const char* v) {
    if (!a) return;
    ShUiGuard g;
    static_cast<bmw::PluginApp*>(a)->updateModel(m, v ? v : "");
}
static void sh_trigger_event(void* a, unsigned e) {
    if (a) static_cast<bmw::PluginApp*>(a)->triggerEvent(e);
}
static int sh_spawn(void* (*fn)(void*)) {
    int tid = 0; int rc = pthread_create(&tid, 0, fn, 0);
    if (rc == 0) pthread_detach(tid);
    return rc;
}
static void sh_add(bmw::PluginApp* app, unsigned id, bool (*stub)(void*, const bmw::Parcel&)) {
    Handler h; h.object = app; h.stub = stub; app->addHandler(id, h);
}

/* ---------------- GPS RHMI data-model glue ---------------- */
typedef void (*AddDataUpdateHandler)(bmw::PluginApp*, unsigned, const Handler&);
typedef void (*ActivateDataUpdate)(bmw::PluginApp*, unsigned, bool);
typedef bool (*ReadWString)(const bmw::Parcel*, void*);
typedef void (*WStringFn)(void*);
typedef const unsigned short* (*WStringCStr)(const void*);
static struct { ActivateDataUpdate activate; ReadWString read; WStringFn ctor, dtor; WStringCStr c_str; int ok; } g_vd;

typedef void (*CarFn)(int, int);
static CarFn sh_car = 0;                /* libcicplay's cicplay_car (optional export): values for the BMW Status page */
static int sh_car_models = 0;           /* 1 handlers added */
static void sh_location_activate(void* app) {
    if (g_vd.ok && app) g_vd.activate(static_cast<bmw::PluginApp*>(app), DATA_LOCATION, true);
    if (sh_car && sh_car_models && app) {
        g_vd.activate(static_cast<bmw::PluginApp*>(app), DATA_MILEAGE, true);
        g_vd.activate(static_cast<bmw::PluginApp*>(app), DATA_RANGE, true);
        g_vd.activate(static_cast<bmw::PluginApp*>(app), DATA_UNITS, true);
    }
}

/* ---------------- libcicplay HMI runtime binding ---------------- */
static const cpl_hmi_ops* sh_hmi = 0;
static unsigned long sh_lib_mtx[16];
static int sh_lib_ready = 0;
static volatile int g_ao_quit = 0;
static volatile int sh_ao_lib_failed = 0;
static volatile int sh_ao_state_pre = 0; /* 0 wait, 2 off, 3 crash, 5 noUSB */

static void sh_status_line_pre(void* app) {
    static const char* const kPre[6] = {CPL_MSG_AUTO_WAIT, CPL_MSG_SET_ON, CPL_MSG_SET_OFF, CPL_MSG_AUTO_CRASH,
                                        CPL_MSG_AUTO_NO_HMI, CPL_MSG_AUTO_NO_USB};
    int s = sh_ao_state_pre;
    char b[CPL_SETTINGS_LINE_MAX]; unsigned n = sh_put_str(b, 0, CPL_MSG_SET_AUTO);
    n = sh_put_str(b, n, kPre[s >= 0 && s < 6 ? s : 0]);
    n = sh_put_str(b, n, CPL_MSG_SET_LOG); n = sh_put_str(b, n, sh_logs ? CPL_MSG_SET_ON : CPL_MSG_SET_OFF);
    b[n] = 0;
    sh_ui(app, MODEL_SCREEN, b);
}

typedef const cpl_hmi_ops* (*HmiBindFn)(const cpl_hmi_host*);

static int load_hmi(void* app) {
    if (sh_lib_ready) pthread_mutex_lock(sh_lib_mtx);
    int ok = sh_hmi != 0;
    if (!ok) {
        cpl_hmi_host host;
        host.version = CPL_HMI_API_VERSION;
        host.app = sh_app ? (void*)sh_app : app;
        host.hmi_tid = sh_hmi_tid;
        host.hmi_pu = sh_hmi_pu;
        host.hmi_pu_fn = sh_hmi_pu_fn;
        host.logs_on = sh_logs;
        host.ui = &sh_ui;
        host.trigger_event = &sh_trigger_event;
        host.location_activate = &sh_location_activate;
#ifdef CPL_HMI_HOST_TEST
        const cpl_hmi_ops* ops = cicplay_hmi_bind(&host);
        if (ops && ops->version == CPL_HMI_API_VERSION) { sh_hmi = ops; ok = 1; }
#else
        if (!sh_file_exists(CPL_LIB)) { sh_clog("install: " CPL_LIB " missing"); sh_ui(app, MODEL_STATUS, CPL_MSG_LIB_MISSING); }
        else {
            void* h = dlopen(CPL_LIB, 2 /* RTLD_NOW */);
            if (!h) { sh_clog("install: dlopen " CPL_LIB " failed"); sh_ui(app, MODEL_STATUS, CPL_MSG_LIB_LOAD_FAILED); }
            else {
                HmiBindFn bind = (HmiBindFn)dlsym(h, "cicplay_hmi_bind");
                const cpl_hmi_ops* ops = bind ? bind(&host) : 0;
                if (ops && ops->version == CPL_HMI_API_VERSION) { sh_car = (CarFn)dlsym(h, "cicplay_car"); sh_hmi = ops; ok = 1; }
                else { sh_clog("install: libcicplay's cicplay_hmi_bind missing or another API version"); sh_ui(app, MODEL_STATUS, CPL_MSG_LIB_INCOMPATIBLE); }
            }
        }
#endif
    }
    if (sh_lib_ready) pthread_mutex_unlock(sh_lib_mtx);
    return ok;
}

#ifdef CPL_HMI_HOST_TEST
/* Host test helper: bind CPPlugin's shim callbacks to cpl_hmi without clobbering
 * the test fixture's fake HmiMain profile or fake libcicplay pointers. */
static void hmi_test_bind(bmw::PluginApp* a) {
    sh_app = a;
    sh_hmi_tid = g_hmi_tid;
    sh_logs = g_logs;
    g_host.version = CPL_HMI_API_VERSION;
    g_host.app = a;
    g_host.hmi_tid = g_hmi_tid;
    g_host.hmi_pu = 0;
    g_host.hmi_pu_fn = 0;
    g_host.logs_on = g_logs;
    g_host.ui = &sh_ui;
    g_host.trigger_event = &sh_trigger_event;
    g_host.location_activate = &sh_location_activate;
    sh_hmi = &kHmiOps;
}
#endif

/* ---------------- early HMI ProcUnit capture (on HMI thread at cpl_create) ---------------- */
/* Known IbaCurrentPU addresses across all supported HmiMain profiles (iba_profiles.h);
 * all share the exact 32-byte prologue of kIbaMarshalSigs[0]. Capturing the HMI thread's
 * ProcUnit here lets auto-open marshal Connect later without touching NOR flash for full
 * profile tables; cpl_hmi.cpp still verifies all 24 fingerprints before using it. */
static void capture_hmi_pu() {
    static const unsigned char kPuSig[32] = {
        0x86,0x2f,0xc6,0x2f,0xe6,0x2f,0x22,0x4f,0x12,0xc7,0x12,0xdc,0x0c,0x3c,0x12,0xd1,
        0x03,0x01,0xf3,0x6e,0x08,0x20,0x09,0x8d,0x00,0xe8,0x03,0x64,0x0f,0xd0,0xce,0x05
    };
    static const unsigned long kPuAddrs[] = {
        0x08d5c528UL, /* 9283417A (E9x) */
        0x08d5b544UL, /* B1107-501-1121A */
        0x08d5c930UL, /* B1107-501-1123S (F30), B1107-501-1123Q (Build 41) */
        0x08d330f8UL, /* B1103-500-1048A (C16A) */
        0x08d5b568UL, /* B1107-501-1123B (F10) */
        0x08c5c818UL, /* B1009-500-1019C */
        0x08d67328UL, /* B1203-490-1135A (9278067A, China) */
        0x08d67decUL, /* B1203-490-1143A (E89 China) */
        0x08d5bc28UL, /* B1107-501-1123C (F-series Japan) */
        0x08d68464UL, /* B1203-490-1215A (F-series China) */
        0x08d5514cUL, /* L5 B1107-501-1121A (Rolls-Royce) */
        0x08d61e90UL, /* L5 B1203-490-1207A (Rolls-Royce China) */
        0x08c5c450UL, /* B1009-500-1023BJ */
        0x08c5b7c0UL, /* B1009-500-1023C */
        0x08d331c4UL, /* B1103-500-1049A */
        0x08c5c454UL, /* B1009-500-1023AJ */
        0x08c5b7c4UL, /* B1009-500-1023B */
        0x08d5be30UL, /* B1107-501-1123I */
        0x08aa2d50UL, /* B1003-500-0947B */
    };
    typedef void* (*CurPuFn)();
    for (unsigned i = 0; i < sizeof kPuAddrs / sizeof kPuAddrs[0]; ++i) {
        const unsigned char* p = (const unsigned char*)kPuAddrs[i];
        unsigned j = 0;
        for (; j < 32 && p[j] == kPuSig[j]; ++j) {}
        if (j == 32) {
            sh_hmi_pu = ((CurPuFn)kPuAddrs[i])();
            sh_hmi_pu_fn = kPuAddrs[i];
            return;
        }
    }
}

/* ---------------- iDrive Map / Parcel unpacking -> cpl_hmi ---------------- */
typedef bmw::Map<unsigned, bmw::Variant> KeyMap;
typedef bmw::Delegate<bool, const KeyMap&, void, void, void> KeyHandler;
typedef bool (*ParcelReadU8)(const bmw::Parcel*, unsigned char&);
typedef unsigned (*ParcelAvail)(const bmw::Parcel*);
static ParcelReadU8 g_parcel_u8 = 0;
static ParcelAvail g_parcel_avail = 0;

static int map_bool(const KeyMap* map, unsigned key, int* out) {
    if (!map || reinterpret_cast<const unsigned*>(map)[1] == 0) return 0;
    unsigned hash = 0;
    const unsigned char* node = static_cast<const unsigned char*>(map->getAssocAt(key, hash));
    if (!node) return 0;
    const bmw::Variant* value = reinterpret_cast<const bmw::Variant*>(node + 12);
    const unsigned* container = *reinterpret_cast<const unsigned* const*>(value);
    if (!container || value->type() != 19) return 0;
    *out = reinterpret_cast<const unsigned char*>(container)[4] != 0;
    return 1;
}
static void key_sample(int focus, const KeyMap* map) {
    if (!sh_hmi) return;
    unsigned values[16], valid = 0;
    for (unsigned i = 0; i < 16; ++i) values[i] = 0;
    if (map && reinterpret_cast<const unsigned*>(map)[1] != 0) {
        for (unsigned i = 0; i < 16; ++i) {
            unsigned hash = 0;
            const unsigned char* node = static_cast<const unsigned char*>(map->getAssocAt(i, hash));
            if (!node) continue;
            const bmw::Variant* value = reinterpret_cast<const bmw::Variant*>(node + 12);
            const unsigned* container = *reinterpret_cast<const unsigned* const*>(value);
            if (!container) continue;
            unsigned type = value->type();
            if (type == 16 || type == 19) {
                values[i] = type == 19 ? reinterpret_cast<const unsigned char*>(container)[4] : container[1];
                if ((i == 11 && type == 16) || ((i == 4 || i == 12 || i == 13) && type == 19)) valid |= 1u << i;
            }
        }
    }
    if (!focus) sh_hmi->on_keys(values, valid);
    else {
        int has_val = (valid & (1u << 4)) != 0;
        sh_hmi->on_focus(has_val ? (values[4] != 0) : -1, has_val);
    }
}
static bool onKeys(void*, const KeyMap& map) { key_sample(0, &map); return false; }
static bool onFocus(void*, const KeyMap& map) { key_sample(1, &map); return false; }
static bool onVisible(void*, const KeyMap& map) {
    int vis = -1; map_bool(&map, CP_PARAM_VISIBLE, &vis);
    if (sh_hmi) sh_hmi->on_visible(vis);
    return false;
}
static bool onKeysParcel(void*, const bmw::Parcel& p) {
    unsigned values[16], valid = 0;
    for (unsigned i = 0; i < 16; ++i) values[i] = 0;
    unsigned avail = g_parcel_avail ? g_parcel_avail(&p) : 0;
    unsigned char b[6];
    int ok = g_parcel_u8 && avail == 6;
    for (unsigned i = 0; ok && i < 6; ++i) ok = g_parcel_u8(&p, b[i]);
    if (ok) {
        values[13] = b[0] != 0; values[12] = b[1] != 0;
        values[11] = ((unsigned)b[2] << 24) | ((unsigned)b[3] << 16) | ((unsigned)b[4] << 8) | b[5];
        valid = 7u << 11;
    } else if (avail == 4) {
        unsigned char s4[4]; unsigned k = 0;
        while (g_parcel_u8 && k < 4 && g_parcel_u8(&p, s4[k])) ++k;
        if (k == 4) sh_clog_val("TUI skip event on 411, type", (int)(((unsigned)s4[0] << 24) | ((unsigned)s4[1] << 16) | ((unsigned)s4[2] << 8) | s4[3]));
        return false;
    } else sh_clog_val("key parcel not decoded, bytes", (int)avail);
    if (sh_hmi) sh_hmi->on_keys(values, valid);
    return false;
}
static bool onFocusParcel(void*, const bmw::Parcel& p) {
    int gained = -1; unsigned char b = 0;
    if (g_parcel_u8 && g_parcel_avail && g_parcel_avail(&p) == 1 && g_parcel_u8(&p, b)) gained = b != 0;
    if (sh_logs) sh_clog_val("focus event, gained (-1 not known)", gained);
    if (sh_hmi) sh_hmi->on_focus(gained, 0);
    return false;
}
static bool onVisibleParcel(void*, const bmw::Parcel& p) {
    int vis = -1; unsigned char b = 0;
    if (g_parcel_u8 && g_parcel_avail && g_parcel_avail(&p) == 1 && g_parcel_u8(&p, b)) vis = b != 0;
    if (sh_hmi) sh_hmi->on_visible(vis);
    return false;
}
static unsigned parcel_bytes(const bmw::Parcel& p, unsigned char* b, unsigned cap, char* hex, unsigned hexcap) {
    unsigned avail = g_parcel_avail ? g_parcel_avail(&p) : 0, n = 0;
    while (g_parcel_u8 && n < avail && n < cap && g_parcel_u8(&p, b[n])) ++n;
    static const char hx[] = "0123456789abcdef";
    unsigned k = 0;
    for (unsigned i = 0; i < n && k + 4 < hexcap; ++i) { hex[k++] = hx[b[i] >> 4]; hex[k++] = hx[b[i] & 15]; hex[k++] = ' '; }
    hex[k] = 0;
    return n;
}
static bool onTuiVideoParcel(void*, const bmw::Parcel& p) {
    if (!sh_logs) return false;
    unsigned char b[16]; char hex[64];
    parcel_bytes(p, b, sizeof b, hex, sizeof hex);
    char t[112]; unsigned k = sh_put_str(t, 0, "TUI video channel event (HmiMain's own TUI video, not ours): ");
    k = sh_put_str(t, k, hex); t[k] = 0; sh_clog(t);
    return false;
}

/* ---------------- "Dark mode" page ---------------- */
static int sh_dark_mode() {
    char t[16]; int f = open(CPL_DARK_TXT, 0 /* O_RDONLY */), n = f < 0 ? 0 : read(f, t, sizeof t);
    if (f >= 0) close(f);
    return dark_mode_of(t, n);
}
/* Written beside the old one first: a power cut leaves one or the other. */
static int sh_dark_save(int mode) {
    const char* w = dark_word(mode); int n = 0, ok;
    while (w[n]) ++n;
    int f = open(CPL_DARK_TXT ".new", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (f < 0) return 0;
    ok = write(f, w, n) == n; fsync(f); close(f);
    return ok && rename(CPL_DARK_TXT ".new", CPL_DARK_TXT) == 0;
}
/* The button on the CarPlay page says what is chosen. */
static void sh_dark_button(void* app, int mode) {
    char b[64]; unsigned n = sh_put_str(b, 0, CPL_MSG_DARK_BUTTON);
    n = sh_put_str(b, n, mode == DARK_NEVER ? CPL_MSG_DARK_SHORT_NEVER : mode == DARK_ALWAYS ? CPL_MSG_DARK_SHORT_ALWAYS : CPL_MSG_DARK_SHORT_AUTO);
    b[n] = 0; sh_ui(app, MODEL_DARK_BUTTON, b);
}
static void sh_dark_show(void* app, int mode) {
    sh_dark_button(app, mode);
    static const char* const kText[DARK_MODES] = {CPL_MSG_DARK_NEVER, CPL_MSG_DARK_LIGHTS, CPL_MSG_DARK_NIGHT, CPL_MSG_DARK_ALWAYS};
    for (int m = 0; m < DARK_MODES; ++m) {
        char b[64]; unsigned n = sh_put_str(b, 0, kText[m]);
        if (m == mode) n = sh_put_str(b, n, CPL_MSG_DARK_CHOSEN);
        b[n] = 0; sh_ui(app, MODEL_DARK_FIRST + m, b);
    }
    if (sh_hmi) sh_hmi->on_dark(app, mode);
}
static bool onDarkFocus(void* obj, const KeyMap&) { sh_dark_show(obj, sh_dark_mode()); return false; }
static bool onDarkParcel(void* obj, const bmw::Parcel&) { sh_dark_show(obj, sh_dark_mode()); return false; }
static bool onDarkPage(void* obj, const bmw::Parcel&) {
    sh_dark_show(obj, sh_dark_mode());
    sh_trigger_event(obj, EVENT_DARK);
    return true;
}
static bool dark_choose(void* obj, int mode) {
    int ok = sh_dark_save(mode);
    sh_clog_val("dark mode chosen (0 never, 1 with the lights, 2 at night, 3 always)", mode);
    if (!ok) sh_clog("dark mode: could not be saved");
    sh_dark_show(obj, ok ? mode : sh_dark_mode());
    return true;
}
static bool onDarkNever(void* obj, const bmw::Parcel&) { return dark_choose(obj, DARK_NEVER); }
static bool onDarkLights(void* obj, const bmw::Parcel&) { return dark_choose(obj, DARK_WITH_LIGHTS); }
static bool onDarkNight(void* obj, const bmw::Parcel&) { return dark_choose(obj, DARK_AT_NIGHT); }
static bool onDarkAlways(void* obj, const bmw::Parcel&) { return dark_choose(obj, DARK_ALWAYS); }

/* ---------------- "Phones" pages: all in libcicplay (cpl_hmi.cpp) ---------------- */
static bool phones(void* obj, int what) {
    if (load_hmi(obj)) sh_hmi->on_phones(obj, what);
    return true;
}
template <int What> static bool onPhones(void* obj, const bmw::Parcel&) { return phones(obj, What); }
template <int What> static bool onPhonesFocus(void* obj, const KeyMap&) { if (sh_hmi) sh_hmi->on_phones(obj, What); return false; }
template <int What> static bool onPhonesParcel(void* obj, const bmw::Parcel&) { if (sh_hmi) sh_hmi->on_phones(obj, What); return false; }

/* The cluster arrows' button says whether they are on; pressed, it turns them off or on (the arrows read the file every
 * second, as after a long push of the wheel). */
static void sh_arrows_button(void* app) {
    sh_ui(app, MODEL_ARROWS_BUTTON, sh_file_exists(CPL_ARROWS_HIDDEN) ? CPL_MSG_ARROWS_OFF : CPL_MSG_ARROWS_ON);
}
static bool onArrows(void* obj, const bmw::Parcel&) {
    if (sh_file_exists(CPL_ARROWS_HIDDEN)) { unlink(CPL_ARROWS_HIDDEN); sync(); sh_clog("cluster arrows: switched on (CarPlay page)"); }
    else { sh_touch(CPL_ARROWS_HIDDEN, 1); sh_clog("cluster arrows: switched off (CarPlay page)"); }
    sh_arrows_button(obj);
    sh_ui(obj, MODEL_C_NOTE, CPL_MSG_C_NOTE);
    return true;
}
/* ---------------- Settings and Cluster pages ---------------- */
static int sh_read_int(const char* path, int def) {
    char b[16]; int f = open(path, 0 /* O_RDONLY */), n = f < 0 ? 0 : read(f, b, sizeof b - 1);
    if (f >= 0) close(f);
    int v = 0, k = 0;
    while (k < n && (b[k] == ' ' || b[k] == '\t')) ++k;
    int start = k;
    for (; k < n && b[k] >= '0' && b[k] <= '9' && v < 100000; ++k) v = v * 10 + (b[k] - '0');
    return k > start ? v : def;
}
/* Beside the old one first, then renamed: a power cut leaves one or the other. 1 ok. */
static int sh_write_int(const char* path, int v) {
    char tmp[160]; unsigned n = sh_put_str(tmp, 0, path); n = sh_put_str(tmp, n, ".new"); tmp[n] = 0;
    char t[16]; unsigned k = sh_put_int(t, 0, v); t[k++] = '\n';
    int f = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (f < 0) return 0;
    int ok = write(f, t, k) == (int)k; fsync(f); close(f);
    return ok && rename(tmp, path) == 0;
}
static int sh_flag_set(const char* path, int on) {
    if (on) return sh_touch(path, 1) != 0;
    int ok = unlink(path) == 0 || !sh_file_exists(path);
    sync();                                                /* off stays off, whatever happens to the power */
    return ok;
}
static const int kSetFps[] = {10, 15, 20, 25, 30, 45, 60};
static const int kSetAudio[] = {200, 300, 400, 500, 700, 1000};
static void sh_line(void* app, unsigned model, const char* name, const char* word, int num, const char* unit) {
    char b[96]; unsigned n = sh_put_str(b, 0, name);
    if (word) n = sh_put_str(b, n, word); else { n = sh_put_int(b, n, num); if (unit) n = sh_put_str(b, n, unit); }
    b[n] = 0; sh_ui(app, model, b);
}
static int sh_set_failed = 0;   /* the last change could not be written */
static void sh_settings_show(void* app) {
    sh_dark_button(app, sh_dark_mode());
    int ao_off = sh_file_exists(CPL_AUTO_OFF);
    sh_line(app, MODEL_S_AUTO, CPL_MSG_S_AUTO, ao_off ? CPL_MSG_S_OFF : CPL_MSG_S_ON, 0, 0);
    sh_line(app, MODEL_S_FPS, CPL_MSG_S_FPS, 0, sh_read_int(CPL_FPS_TXT, CPL_FPS), 0);
    sh_line(app, MODEL_S_AUDIO, CPL_MSG_S_AUDIO, 0, sh_read_int(CPL_DRA300_MS_TXT, CPL_DRA300_MS), " ms");
    sh_line(app, MODEL_S_MIRROR, CPL_MSG_S_MIRROR, sh_file_exists(CPL_MIRROR_ON) ? CPL_MSG_S_ON : CPL_MSG_S_OFF, 0, 0);
    sh_line(app, MODEL_S_DRIVE, CPL_MSG_S_DRIVE, sh_read_int(CPL_DRIVE_TXT, 0) == 1 ? CPL_MSG_S_RIGHT : CPL_MSG_S_LEFT, 0, 0);
    sh_line(app, MODEL_S_LOGS, CPL_MSG_S_LOGS, sh_logs ? CPL_MSG_S_ON : CPL_MSG_S_OFF, 0, 0);
    int boost = sh_read_int(CPL_MEDIA_GAIN_TXT, 0);
    if (boost == 3 || boost == 6 || boost == 9) sh_line(app, MODEL_S_BOOST, CPL_MSG_S_BOOST "+", 0, boost, " dB");
    else sh_line(app, MODEL_S_BOOST, CPL_MSG_S_BOOST, CPL_MSG_S_BOOST_OFF, 0, 0);
    sh_line(app, MODEL_S_BMWBT, CPL_MSG_S_BMWBT, sh_file_exists(CPL_BMW_BT_KEEP) ? CPL_MSG_S_BMWBT_KEEP : CPL_MSG_S_BMWBT_OFF, 0, 0);
    int tel = sh_read_int(CPL_TEL_ANSWER_TXT, 0);
    sh_line(app, MODEL_S_TEL, CPL_MSG_S_TEL, tel == 1 ? CPL_MSG_S_TEL_1 : tel == 2 ? CPL_MSG_S_TEL_2 : tel == 3 ? CPL_MSG_S_TEL_3 : CPL_MSG_S_TEL_0, 0, 0);
    sh_ui(app, MODEL_S_NOTE, sh_set_failed ? CPL_MSG_S_NOT_SAVED : CPL_MSG_S_NOTE);
}
static void sh_cluster_show(void* app) {
    sh_arrows_button(app);
    sh_line(app, MODEL_S_STREET, CPL_MSG_S_STREET, sh_file_exists(CPL_ARROWS_STREET_ON) ? CPL_MSG_S_ON : CPL_MSG_S_OFF, 0, 0);
    sh_line(app, MODEL_S_LANES, CPL_MSG_S_LANES, sh_file_exists(CPL_LANES_ON) ? CPL_MSG_S_ON : CPL_MSG_S_OFF, 0, 0);
    sh_line(app, MODEL_S_BAR, CPL_MSG_S_BAR, sh_file_exists(CPL_ARROWS_BAR_OFF) ? CPL_MSG_S_OFF : CPL_MSG_S_ON, 0, 0);
    sh_line(app, MODEL_S_CALLS, CPL_MSG_S_CALLS, sh_file_exists(CPL_CALLS_LIST_ON) ? CPL_MSG_S_ON : CPL_MSG_S_OFF, 0, 0);
    int mark = sh_read_int(CPL_CALLS_MARK_TXT, 0);
    sh_line(app, MODEL_S_MARK, CPL_MSG_S_MARK, mark == 1 ? CPL_MSG_S_MARK_SHORT : mark == 2 ? CPL_MSG_S_MARK_NONE : CPL_MSG_S_MARK_LONG, 0, 0);
    sh_line(app, MODEL_S_BMWNAV, CPL_MSG_S_BMWNAV, sh_file_exists(CPL_BMW_NAV_ON) ? CPL_MSG_S_ON : CPL_MSG_S_OFF, 0, 0);
    sh_line(app, MODEL_S_SONGS, CPL_MSG_S_SONGS, sh_file_exists(CPL_SONG_LIST_ON) ? CPL_MSG_S_SONGS_LIST : CPL_MSG_S_SONGS_BMW, 0, 0);
    sh_ui(app, MODEL_C_NOTE, sh_set_failed ? CPL_MSG_S_NOT_SAVED : CPL_MSG_C_NOTE);
}
static void sh_set_log(const char* what, int v, int ok) {
    char b[96]; unsigned n = sh_put_str(b, 0, ok ? "settings: " : "settings: NOT saved: ");
    n = sh_put_str(b, n, what); b[n] = 0; sh_clog_val(b, v);
    sh_set_failed = !ok;
}
static bool onSettingsPage(void* obj, const bmw::Parcel&) {
    sh_set_failed = 0; sh_settings_show(obj); sh_trigger_event(obj, EVENT_SET); return true;
}
static bool onClusterPage(void* obj, const bmw::Parcel&) {
    sh_set_failed = 0; sh_cluster_show(obj); sh_trigger_event(obj, EVENT_CLU); return true;
}
/* ---- choice pages ---- */
enum { CH_FPS, CH_AUDIO, CH_MARK, CH_BOOST, CH_PAGES };
static const int kChBoost[] = {0, 3, 6, 9};
static const int kChMark[] = {0, 1, 2};
static const unsigned char kChFirst[CH_PAGES] = {0, 7, 13, 16}, kChCount[CH_PAGES] = {7, 6, 3, 4};
static int ch_value(int page, int i) {
    return page == CH_FPS ? kSetFps[i] : page == CH_AUDIO ? kSetAudio[i] : page == CH_MARK ? kChMark[i] : kChBoost[i];
}
static int ch_now(int page) {
    if (page == CH_FPS) return sh_read_int(CPL_FPS_TXT, CPL_FPS);
    if (page == CH_AUDIO) return sh_read_int(CPL_DRA300_MS_TXT, CPL_DRA300_MS);
    if (page == CH_MARK) return sh_read_int(CPL_CALLS_MARK_TXT, 0);
    int b = sh_read_int(CPL_MEDIA_GAIN_TXT, 0); return b == 3 || b == 6 || b == 9 ? b : 0;
}
static void ch_text(char* b, int page, int v) {
    unsigned n = 0;
    if (page == CH_FPS) n = sh_put_int(b, 0, v);
    else if (page == CH_AUDIO) { n = sh_put_int(b, 0, v); n = sh_put_str(b, n, " ms"); }
    else if (page == CH_MARK) n = sh_put_str(b, 0, v == 1 ? CPL_MSG_S_MARK_SHORT : v == 2 ? CPL_MSG_S_MARK_NONE : CPL_MSG_S_MARK_LONG);
    else if (v) { n = sh_put_str(b, 0, "+"); n = sh_put_int(b, n, v); n = sh_put_str(b, n, " dB"); }
    else n = sh_put_str(b, 0, CPL_MSG_S_BOOST_OFF);
    b[n] = 0;
}
static void ch_show(void* app, int page) {
    int now = ch_now(page);
    for (int i = 0; i < kChCount[page]; ++i) {
        int v = ch_value(page, i);
        char t[64], b[72]; ch_text(t, page, v);
        unsigned n = sh_put_str(b, 0, v == now ? "\xb7 " : "   ");   /* Latin-1 middle dot, as BMW marks the choice */
        n = sh_put_str(b, n, t); b[n] = 0;
        sh_ui(app, MODEL_CHOICE_FIRST + kChFirst[page] + i, b);
    }
}
static bool ch_open(void* obj, int page) {
    ch_show(obj, page); sh_trigger_event(obj, EVENT_CHOICE_FIRST + page); return true;
}
static bool ch_pick(void* obj, int k) {
    int page = 0;
    while (page + 1 < CH_PAGES && k >= kChFirst[page + 1]) ++page;
    int v = ch_value(page, k - kChFirst[page]), ok;
    if (page == CH_FPS) { ok = sh_write_int(CPL_FPS_TXT, v); sh_set_log("max fps", v, ok); }
    else if (page == CH_AUDIO) { ok = sh_write_int(CPL_DRA300_MS_TXT, v); sh_set_log("audio buffer ms", v, ok); }
    else if (page == CH_MARK) { ok = sh_write_int(CPL_CALLS_MARK_TXT, v); sh_set_log("missed calls mark (0 Missed:, 1 M:, 2 none)", v, ok); }
    else { ok = v ? sh_write_int(CPL_MEDIA_GAIN_TXT, v) : sh_flag_set(CPL_MEDIA_GAIN_TXT, 0); sh_set_log("volume boost dB", v, ok); }
    ch_show(obj, page);
    if (page == CH_MARK) { sh_cluster_show(obj); sh_trigger_event(obj, EVENT_CLU); }   /* back to the page it came from */
    else { sh_settings_show(obj); sh_trigger_event(obj, EVENT_SET); }
    return true;
}
template <int K> static bool onChoice(void* obj, const bmw::Parcel&) { return ch_pick(obj, K); }
template <int P> static bool onChoiceFocus(void* obj, const KeyMap&) { ch_show(obj, P); return false; }
template <int P> static bool onChoiceParcel(void* obj, const bmw::Parcel&) { ch_show(obj, P); return false; }
static bool onSetFps(void* obj, const bmw::Parcel&) { return ch_open(obj, CH_FPS); }
static bool onSetAudio(void* obj, const bmw::Parcel&) { return ch_open(obj, CH_AUDIO); }
static bool onBoostPage(void* obj, const bmw::Parcel&) { return ch_open(obj, CH_BOOST); }
static bool onSetMirror(void* obj, const bmw::Parcel&) {
    int v = !sh_file_exists(CPL_MIRROR_ON);
    sh_set_log("mirroring", v, sh_flag_set(CPL_MIRROR_ON, v)); sh_settings_show(obj); return true;
}
static bool onSetBmwBt(void* obj, const bmw::Parcel&) {
    int v = !sh_file_exists(CPL_BMW_BT_KEEP);
    sh_set_log("phone stays on BMW's Bluetooth", v, sh_flag_set(CPL_BMW_BT_KEEP, v)); sh_settings_show(obj); return true;
}
/* 2027.1.41: each press, the next of the four (owner: a toggle) */
static bool onSetTel(void* obj, const bmw::Parcel&) {
    int v = sh_read_int(CPL_TEL_ANSWER_TXT, 0);
    v = v >= 0 && v < 3 ? v + 1 : 0;
    sh_set_log("phone button while it rings (0 hold or 2x declines, 1 answer only, 2 hold, 3 2x)", v, sh_write_int(CPL_TEL_ANSWER_TXT, v));
    sh_settings_show(obj); return true;
}
static bool onSetDrive(void* obj, const bmw::Parcel&) {
    int v = sh_read_int(CPL_DRIVE_TXT, 0) == 1 ? 0 : 1;
    sh_set_log("right-hand drive", v, sh_write_int(CPL_DRIVE_TXT, v)); sh_settings_show(obj); return true;
}
static bool sh_cluster_flag(void* obj, const char* path, const char* what) {
    int v = !sh_file_exists(path);
    sh_set_log(what, v, sh_flag_set(path, v)); sh_cluster_show(obj); return true;
}
static bool onSetStreet(void* obj, const bmw::Parcel&) { return sh_cluster_flag(obj, CPL_ARROWS_STREET_ON, "street name"); }
static bool onSetLanes(void* obj, const bmw::Parcel&) { return sh_cluster_flag(obj, CPL_LANES_ON, "lanes"); }
static bool onSetBar(void* obj, const bmw::Parcel&) { return sh_cluster_flag(obj, CPL_ARROWS_BAR_OFF, "countdown bar off"); }
static bool onSetCalls(void* obj, const bmw::Parcel&) { return sh_cluster_flag(obj, CPL_CALLS_LIST_ON, "recent calls"); }
static bool onSetBmwNav(void* obj, const bmw::Parcel&) { return sh_cluster_flag(obj, CPL_BMW_NAV_ON, "bmw navigation (EXPERIMENTAL)"); }
static bool onSetSongs(void* obj, const bmw::Parcel&) { return sh_cluster_flag(obj, CPL_SONG_LIST_ON, "song list"); }
static bool onSetMark(void* obj, const bmw::Parcel&) { return ch_open(obj, CH_MARK); }
static bool onSetFocus(void* obj, const KeyMap&) { sh_settings_show(obj); return false; }
static bool onSetParcel(void* obj, const bmw::Parcel&) { sh_settings_show(obj); return false; }
static bool onCluFocus(void* obj, const KeyMap&) { sh_cluster_show(obj); return false; }
static bool onCluParcel(void* obj, const bmw::Parcel&) { sh_cluster_show(obj); return false; }

static bool onPageFocus(void* obj, const KeyMap&) {
    sh_arrows_button(obj);
    sh_dark_button(obj, sh_dark_mode());
    if (sh_hmi) sh_hmi->on_page_open(obj); else sh_status_line_pre(obj);
    return false;
}
static bool onPageParcel(void* obj, const bmw::Parcel&) {
    sh_arrows_button(obj);
    sh_dark_button(obj, sh_dark_mode());
    if (sh_hmi) sh_hmi->on_page_open(obj); else sh_status_line_pre(obj);
    return false;
}

/* ---------------- RHMI buttons & location ---------------- */
static bool onConnect(void* obj, const bmw::Parcel&) {
    if (load_hmi(obj)) sh_hmi->on_connect(obj);
    else sh_status_line_pre(obj);
    return true;
}
static bool onDisconnect(void* obj, const bmw::Parcel&) {
    if (sh_hmi) sh_hmi->on_disconnect(obj);
    return true;
}
static void sh_settings_show(void* app);
static bool onAuto(void* obj, const bmw::Parcel&) {
    if (sh_hmi) { sh_hmi->on_auto(obj); sh_settings_show(obj); return true; }
    int is_off = sh_file_exists(CPL_AUTO_OFF) || sh_file_exists(CPL_AUTO_MARK);
    if (is_off) {
        unlink(CPL_AUTO_MARK); unlink(CPL_AUTO_OFF); sync();
        sh_ao_lib_failed = 0; sh_ao_state_pre = 0;
        sh_clog("Auto-open on");
    } else {
        sh_touch(CPL_AUTO_OFF, 1);
        sh_ao_state_pre = 2;
        sh_clog("Auto-open off");
    }
    sh_status_line_pre(obj);
    sh_settings_show(obj);
    return true;
}
static bool onLogs(void* obj, const bmw::Parcel&) {
    if (sh_logs) {
        unlink(CPL_LOGS_ON); sync(); sh_logs = 0;
        sh_ui(obj, MODEL_STATUS, CPL_MSG_LOGS_OFF);
    } else {
        mkdir(CPL_LOGDIR, 0755);
        if (sh_touch(CPL_LOGS_ON, 0)) {
            sh_logs = 1;
            sh_clog("=== logs ON, CPPlugin " CPL_VERSION " ===");
            sh_ui(obj, MODEL_STATUS, CPL_MSG_LOGS_ON);
        }
    }
    if (sh_hmi) sh_hmi->on_logs(obj, sh_logs);
    else sh_status_line_pre(obj);
    sh_settings_show(obj);
    return true;
}
static bool onLocation(void*, const bmw::Parcel& parcel) {
    unsigned ws[4] = {0, 0, 0, 0};
    char text[64]; unsigned n = 0;
    g_vd.ctor(ws);
    const unsigned short* w = g_vd.read(&parcel, ws) ? g_vd.c_str(ws) : 0;
    for (; w && w[n] && n + 1 < sizeof text; ++n) text[n] = (char)w[n];
    text[n] = 0;
    g_vd.dtor(ws);
    if (w && sh_hmi) sh_hmi->on_location(text);
    return true;
}

/* ---- BMW Status page (after SwissTemp/bmw-cic-mmi d8fb89d, 7746c4c): mileage, range and the car's units ---- */
typedef bool (*ReadU32)(const bmw::Parcel*, unsigned*);
static ReadU32 sh_read_u32 = 0;
/* An update as text (readWString), narrowed to char: 1, or 0 if it could not be read. */
static int sh_parcel_text(const bmw::Parcel& parcel, char* text, unsigned cap) {
    unsigned ws[4] = {0, 0, 0, 0};
    unsigned n = 0;
    g_vd.ctor(ws);
    const unsigned short* w = g_vd.read(&parcel, ws) ? g_vd.c_str(ws) : 0;
    for (; w && w[n] && n + 1 < cap; ++n) text[n] = (char)w[n];
    text[n] = 0;
    g_vd.dtor(ws);
    return w != 0;
}
/* Both are one unsigned number; HmiMain hands on what the car sends, always in km. */
static bool car_number(const bmw::Parcel& parcel, int what, const char* name, int* last) {
    unsigned v = 0;
    if (!sh_read_u32 || !sh_read_u32(&parcel, &v) || (int)v == *last) return true;
    *last = (int)v;
    if (name) sh_clog_val(name, (int)v);
    if (sh_car) sh_car(what, (int)v);
    return true;
}
static bool onMileage(void*, const bmw::Parcel& parcel) { static int last = -1; return car_number(parcel, CP_CAR_MILEAGE, 0, &last); }
static bool onRange(void*, const bmw::Parcel& parcel) { static int last = -1; return car_number(parcel, CP_CAR_RANGE, "vehicle.tankrange", &last); }
/* Text, seven numbers: date, time, fuel, air pressure, temperature, consumption, distance. */
static bool onUnits(void*, const bmw::Parcel& parcel) {
    char t[64]; int v[7], n = 0, any = 0;
    if (!g_vd.ok || !sh_parcel_text(parcel, t, sizeof t)) return true;
    v[0] = 0;
    for (const char* p = t; ; ++p) {
        if (*p >= '0' && *p <= '9' && n < 7 && v[n] < 1000) { v[n] = v[n] * 10 + (*p - '0'); any = 1; }
        else if (any && (!*p || (*p == ',' && n < 6))) { ++n; any = 0; if (!*p) break; v[n] = 0; }
        else return true;
    }
    if (n != 7) return true;
    sh_clog_val("mmi.units: fuel (2 UK, 3 US gallons, else litres)", v[2]);
    sh_clog_val("mmi.units: distance (2 miles, else km)", v[6]);
    if (sh_car) { sh_car(CP_CAR_UNIT_FUEL, v[2]); sh_car(CP_CAR_UNIT_DISTANCE, v[6]); }
    return true;
}

static void key_handlers(bmw::PluginApp* app) {
    typedef void (*AddMap)(bmw::PluginApp*, unsigned, const KeyHandler&);
    typedef void (*AddMapSub)(bmw::PluginApp*, unsigned, unsigned, const KeyHandler&);
    void* self = dlopen(0, 2);
    if (self) {
        g_parcel_u8 = (ParcelReadU8)dlsym(self, "_ZNK3bmw6Parcel9readUInt8ERh");
        g_parcel_avail = (ParcelAvail)dlsym(self, "_ZNK3bmw6Parcel9dataAvailEv");
    }
    { Handler t; t.object = app;
      t.stub = &onTuiVideoParcel; app->addHandler(CP_SCREEN, TUI_EVENT_VIDEOCHANNEL, t); }
    AddMap add_map = self ? (AddMap)dlsym(self, "_ZN3bmw9PluginApp17addHandlerWithMapEjRKNS_8DelegateIbRKNS_3MapIjNS_7VariantEEEvvvEE") : 0;
    AddMapSub add_map_sub = self ? (AddMapSub)dlsym(self, "_ZN3bmw9PluginApp17addHandlerWithMapEjjRKNS_8DelegateIbRKNS_3MapIjNS_7VariantEEEvvvEE") : 0;
    if (add_map && add_map_sub) {
        KeyHandler keys = {app, &onKeys}, focus = {app, &onFocus}, vis = {app, &onVisible}, page = {app, &onPageFocus}, dark = {app, &onDarkFocus};
        KeyHandler list = {app, &onPhonesFocus<CPL_PHONES_SHOW>}, one = {app, &onPhonesFocus<CPL_PHONE_SHOW>};
        KeyHandler pair = {app, &onPhonesFocus<CPL_PAIR_SHOW>};
        add_map(app, CP_KEYS, keys);
        add_map_sub(app, CP_SCREEN, 1, focus);
        add_map_sub(app, CP_SCREEN, CP_EVENT_VISIBLE, vis);
        add_map_sub(app, PAGE_MAIN, 1, page);
        add_map_sub(app, PAGE_MAIN_FIRST, 1, page);
        add_map_sub(app, PAGE_DARK, 1, dark);
        add_map_sub(app, PAGE_DARK_FIRST, 1, dark);
        add_map_sub(app, PAGE_PHONES, 1, list);
        add_map_sub(app, PAGE_PHONES_FIRST, 1, list);
        add_map_sub(app, PAGE_PHONE, 1, one);
        add_map_sub(app, PAGE_PHONE_FIRST, 1, one);
        add_map_sub(app, PAGE_PAIR, 1, pair);
        add_map_sub(app, PAGE_PAIR_FIRST, 1, pair);
        add_map_sub(app, PAGE_PAIR_CODE, 1, pair);
        add_map_sub(app, PAGE_PAIR_YES, 1, pair);  /* the cursor may skip the labels and land on Yes */
        KeyHandler set = {app, &onSetFocus}, clu = {app, &onCluFocus};
        add_map_sub(app, PAGE_SET, 1, set);
        add_map_sub(app, PAGE_SET_FIRST, 1, set);
        add_map_sub(app, PAGE_CLU, 1, clu);
        add_map_sub(app, PAGE_CLU_FIRST, 1, clu);
        KeyHandler chf[CH_PAGES] = {{app, &onChoiceFocus<0>}, {app, &onChoiceFocus<1>}, {app, &onChoiceFocus<2>}, {app, &onChoiceFocus<3>}};
        for (int p = 0; p < CH_PAGES; ++p) { add_map_sub(app, PAGE_CHOICE_FIRST + 10 * p, 1, chf[p]); add_map_sub(app, PAGE_CHOICE_FIRST + 10 * p + 1, 1, chf[p]); }
        sh_clog("key handlers: addHandlerWithMap");
        return;
    }
    Handler h; h.object = app;
    h.stub = &onKeysParcel; app->addHandler(CP_KEYS, h);
    h.stub = &onFocusParcel; app->addHandler(CP_SCREEN, 1, h);
    h.stub = &onVisibleParcel; app->addHandler(CP_SCREEN, CP_EVENT_VISIBLE, h);
    h.stub = &onPageParcel; app->addHandler(PAGE_MAIN, 1, h); app->addHandler(PAGE_MAIN_FIRST, 1, h);
    h.stub = &onDarkParcel; app->addHandler(PAGE_DARK, 1, h); app->addHandler(PAGE_DARK_FIRST, 1, h);
    h.stub = &onPhonesParcel<CPL_PHONES_SHOW>; app->addHandler(PAGE_PHONES, 1, h); app->addHandler(PAGE_PHONES_FIRST, 1, h);
    h.stub = &onPhonesParcel<CPL_PHONE_SHOW>; app->addHandler(PAGE_PHONE, 1, h); app->addHandler(PAGE_PHONE_FIRST, 1, h);
    h.stub = &onPhonesParcel<CPL_PAIR_SHOW>; app->addHandler(PAGE_PAIR, 1, h); app->addHandler(PAGE_PAIR_FIRST, 1, h);
    app->addHandler(PAGE_PAIR_CODE, 1, h); app->addHandler(PAGE_PAIR_YES, 1, h);
    h.stub = &onSetParcel; app->addHandler(PAGE_SET, 1, h); app->addHandler(PAGE_SET_FIRST, 1, h);
    h.stub = &onCluParcel; app->addHandler(PAGE_CLU, 1, h); app->addHandler(PAGE_CLU_FIRST, 1, h);
    { typedef bool (*Stub)(void*, const bmw::Parcel&);
      static const Stub kCh[CH_PAGES] = {&onChoiceParcel<0>, &onChoiceParcel<1>, &onChoiceParcel<2>, &onChoiceParcel<3>};
      for (int p = 0; p < CH_PAGES; ++p) { h.stub = kCh[p]; app->addHandler(PAGE_CHOICE_FIRST + 10 * p, 1, h); app->addHandler(PAGE_CHOICE_FIRST + 10 * p + 1, 1, h); } }
    sh_clog_val("key handlers: Parcel (no addHandlerWithMap), readers found", g_parcel_u8 && g_parcel_avail);
}

static void location_init(bmw::PluginApp* app) {
    void* self = dlopen(0, 2);
    AddDataUpdateHandler addh = 0;
    if (self) {
        addh = (AddDataUpdateHandler)dlsym(self, "_ZN3bmw9PluginApp20addDataUpdateHandlerEjRKNS_8DelegateIbRKNS_6ParcelEvvvEE");
        g_vd.activate = (ActivateDataUpdate)dlsym(self, "_ZN3bmw9PluginApp18activateDataUpdateEjb");
        g_vd.read = (ReadWString)dlsym(self, "_ZNK3bmw6Parcel11readWStringERNS_11BasicStringItEE");
        g_vd.ctor = (WStringFn)dlsym(self, "_ZN3bmw11BasicStringItEC1Ev");
        g_vd.dtor = (WStringFn)dlsym(self, "_ZN3bmw11BasicStringItED1Ev");
        g_vd.c_str = (WStringCStr)dlsym(self, "_ZNK3bmw11BasicStringItE5c_strEv");
    }
    if (addh && g_vd.activate && g_vd.read && g_vd.ctor && g_vd.dtor && g_vd.c_str) {
        Handler h; h.object = app; h.stub = &onLocation;
        addh(app, DATA_LOCATION, h);
        g_vd.ok = 1;
    }
    if (self) sh_read_u32 = (ReadU32)dlsym(self, "_ZNK3bmw6Parcel10readUInt32ERj");
    if (addh && g_vd.ok && sh_read_u32) {
        Handler h; h.object = app; h.stub = &onMileage;
        addh(app, DATA_MILEAGE, h);
        h.stub = &onRange;
        addh(app, DATA_RANGE, h);
        h.stub = &onUnits;
        addh(app, DATA_UNITS, h);
        sh_car_models = 1;
    }
    sh_clog_val("GPS data update", g_vd.ok);
    sh_clog_val("BMW Status: mileage, range, units", sh_car_models);
}

/* ---------------- early-boot nosvs.on + auto-open thread ---------------- */
/* Runs at ~9-10 s after boot (before CPL_AUTO_DELAY_S and well before iSpeech starts). */
static void nosvs_apply() {
    if (!sh_file_exists(CPL_NOSVS_ON)) return;
    if (!sh_file_exists(CPL_AUXSRC)) { sh_clog("nosvs.on: auxsrc not on the CIC"); return; }
    int pid = spawnl(P_NOWAIT, CPL_AUXSRC, CPL_AUXSRC, "nosvs", (char*)0);
    if (pid <= 0) { sh_clog_val("nosvs.on: auxsrc nosvs spawn failed, pid", pid); return; }
    sh_clog_val("nosvs.on: auxsrc nosvs spawned, pid", pid);
    long t0 = sh_mono_ms();
    int st = -1;
    while (!g_ao_quit) {
        int r = waitpid(pid, &st, WNOHANG);
        if (r == pid) {
            sh_clog_val("nosvs.on: auxsrc nosvs status", st);
            sh_clog_val("nosvs.on: auxsrc nosvs ms", (int)(sh_mono_ms() - t0));
            return;
        }
        if (r < 0) { sh_clog("nosvs.on: waitpid failed"); return; }
        if (sh_mono_ms() - t0 > 10000L) { sh_clog("nosvs.on: auxsrc nosvs did not end in 10 s"); return; }
        struct timespec ts = { 0, 100000000L };
        nanosleep(&ts, 0);
    }
}

static void* ao_thread(void*) {
    nosvs_apply();
    for (int i = 0; i < CPL_AUTO_DELAY_S && !g_ao_quit; ++i) sleep(1);
    if (g_ao_quit || !sh_app) return 0;
    int waiting = 0, crash_logged = 0;
    while (!g_ao_quit && sh_app && !sh_hmi) {
        int crash = sh_file_exists(CPL_AUTO_MARK);
        int off = sh_file_exists(CPL_AUTO_OFF);
        if (crash && !crash_logged) {
            crash_logged = 1;
            sh_clog("auto-open: autostart.run left by an unfinished automatic start -> off");
        }
        int st = crash ? 3 : off ? 2 : sh_ao_lib_failed ? 5 : 0;
        if (!crash && !off && !sh_ao_lib_failed) {
            if (!sh_file_exists(CPL_IO_USB)) {
                if (!waiting) { waiting = 1; sh_clog("auto-open: waiting for io-usb"); }
            } else {
                waiting = 0;
                if (load_hmi(0)) break;
                sh_ao_lib_failed = 1;
                sh_clog("auto-open: libcicplay not usable");
                st = 5;
            }
        } else waiting = 0;
        if (st != sh_ao_state_pre) { sh_ao_state_pre = st; sh_status_line_pre(sh_app); }
        sleep(1);
    }
    if (!g_ao_quit && sh_app && sh_hmi) sh_hmi->ao_loop(&g_ao_quit);
    return 0;
}

} /* anonymous namespace */

extern "C" void* cpl_create(bmw::IDispatcher& dispatcher, const char* name,
                            const bmw::Bundle& dependencies, const bmw::Bundle& parameters) {
    if (!name || !*name) return 0;
    bmw::PluginApp* app = new bmw::PluginApp(dispatcher, bmw::BasicString<char>(name), dependencies, parameters);
    if (!app) return 0;
    sh_logs = sh_file_exists(CPL_LOGS_ON);
    sh_add(app, ACTION_CONNECT, &onConnect);
    sh_add(app, ACTION_DISCONNECT, &onDisconnect);
    sh_add(app, ACTION_AUTO, &onAuto);
    sh_add(app, ACTION_LOGS, &onLogs);
    sh_add(app, ACTION_DARK_PAGE, &onDarkPage);
    sh_add(app, ACTION_ARROWS, &onArrows);
    sh_add(app, ACTION_SETTINGS_PAGE, &onSettingsPage);
    sh_add(app, ACTION_CLUSTER_PAGE, &onClusterPage);
    sh_add(app, ACTION_SET_FPS, &onSetFps);
    sh_add(app, ACTION_SET_AUDIO, &onSetAudio);
    sh_add(app, ACTION_SET_MIRROR, &onSetMirror);
    sh_add(app, ACTION_SET_DRIVE, &onSetDrive);
    sh_add(app, ACTION_SET_STREET, &onSetStreet);
    sh_add(app, ACTION_SET_LANES, &onSetLanes);
    sh_add(app, ACTION_SET_BAR, &onSetBar);
    sh_add(app, ACTION_SET_TEL, &onSetTel);
    sh_add(app, ACTION_SET_CALLS, &onSetCalls);
    sh_add(app, ACTION_SET_SONGS, &onSetSongs);
    sh_add(app, ACTION_SET_MARK, &onSetMark);
    sh_add(app, ACTION_BOOST_PAGE, &onBoostPage);
    sh_add(app, ACTION_SET_BMWNAV, &onSetBmwNav);
    sh_add(app, ACTION_SET_BMWBT, &onSetBmwBt);
    sh_add(app, ACTION_CHOICE_FIRST + 0, &onChoice<0>);   sh_add(app, ACTION_CHOICE_FIRST + 1, &onChoice<1>);
    sh_add(app, ACTION_CHOICE_FIRST + 2, &onChoice<2>);   sh_add(app, ACTION_CHOICE_FIRST + 3, &onChoice<3>);
    sh_add(app, ACTION_CHOICE_FIRST + 4, &onChoice<4>);   sh_add(app, ACTION_CHOICE_FIRST + 5, &onChoice<5>);
    sh_add(app, ACTION_CHOICE_FIRST + 6, &onChoice<6>);   sh_add(app, ACTION_CHOICE_FIRST + 7, &onChoice<7>);
    sh_add(app, ACTION_CHOICE_FIRST + 8, &onChoice<8>);   sh_add(app, ACTION_CHOICE_FIRST + 9, &onChoice<9>);
    sh_add(app, ACTION_CHOICE_FIRST + 10, &onChoice<10>); sh_add(app, ACTION_CHOICE_FIRST + 11, &onChoice<11>);
    sh_add(app, ACTION_CHOICE_FIRST + 12, &onChoice<12>); sh_add(app, ACTION_CHOICE_FIRST + 13, &onChoice<13>);
    sh_add(app, ACTION_CHOICE_FIRST + 14, &onChoice<14>); sh_add(app, ACTION_CHOICE_FIRST + 15, &onChoice<15>);
    sh_add(app, ACTION_CHOICE_FIRST + 16, &onChoice<16>); sh_add(app, ACTION_CHOICE_FIRST + 17, &onChoice<17>);
    sh_add(app, ACTION_CHOICE_FIRST + 18, &onChoice<18>); sh_add(app, ACTION_CHOICE_FIRST + 19, &onChoice<19>);
    sh_add(app, ACTION_DARK_FIRST + DARK_NEVER, &onDarkNever);
    sh_add(app, ACTION_DARK_FIRST + DARK_WITH_LIGHTS, &onDarkLights);
    sh_add(app, ACTION_DARK_FIRST + DARK_AT_NIGHT, &onDarkNight);
    sh_add(app, ACTION_DARK_FIRST + DARK_ALWAYS, &onDarkAlways);
    sh_add(app, ACTION_PHONES, &onPhones<CPL_PHONES_OPEN>);
    sh_add(app, ACTION_PHONE_ROW + 0, &onPhones<CPL_PHONE_ROW + 0>);
    sh_add(app, ACTION_PHONE_ROW + 1, &onPhones<CPL_PHONE_ROW + 1>);
    sh_add(app, ACTION_PHONE_ROW + 2, &onPhones<CPL_PHONE_ROW + 2>);
    sh_add(app, ACTION_PHONE_ROW + 3, &onPhones<CPL_PHONE_ROW + 3>);
    sh_add(app, ACTION_PHONE_ROW + 4, &onPhones<CPL_PHONE_ROW + 4>);
    sh_add(app, ACTION_PHONE_ROW + 5, &onPhones<CPL_PHONE_ROW + 5>);
    sh_add(app, ACTION_PHONE_ADD, &onPhones<CPL_PHONES_ADD>);
    sh_add(app, ACTION_PHONE_CONNECT, &onPhones<CPL_PHONE_CONNECT>);
    sh_add(app, ACTION_PHONE_MAIN, &onPhones<CPL_PHONE_MAIN>);
    sh_add(app, ACTION_PHONE_REMOVE, &onPhones<CPL_PHONE_REMOVE>);
    sh_add(app, ACTION_PAIR_YES, &onPhones<CPL_PAIR_YES>);
    sh_add(app, ACTION_PAIR_NO, &onPhones<CPL_PAIR_NO>);
    key_handlers(app);
    location_init(app);
    sh_hmi_tid = pthread_self();
    sh_ui_ready = (pthread_mutex_init(sh_ui_mtx, 0) == 0);
    sh_lib_ready = (pthread_mutex_init(sh_lib_mtx, 0) == 0);
    unlink(CPL_ROUTE_LOCK);   /* left by an HmiMain that died while CarPlay held the route */
    sh_app = app;
    capture_hmi_pu();
    g_ao_quit = 0;
    sh_spawn(&ao_thread);     /* runs nosvs_apply(), then sleeps CPL_AUTO_DELAY_S */
    return app;
}

extern "C" void cpl_destroy(void* app) {
    if (!app) return;
    g_ao_quit = 1;
    if (sh_hmi) sh_hmi->destroy();
    sh_app = 0;
    typedef void (*DeletingDestructor)(void*);
    DeletingDestructor* nativeVtable = *reinterpret_cast<DeletingDestructor**>(app);
    nativeVtable[1](app);     /* native deleting destructor: framework allocator + cleanup */
}

extern "C" {
struct CicPluginAppInfo {
    unsigned int opaque[3];
    void* (*create)(bmw::IDispatcher&, const char*, const bmw::Bundle&, const bmw::Bundle&);
    void (*destroy)(void*);
};
typedef char descriptor_must_be_20_bytes[sizeof(CicPluginAppInfo) == 20 ? 1 : -1];
CicPluginAppInfo pluginAppInfo = {{0, 0, 0}, &cpl_create, &cpl_destroy};
}

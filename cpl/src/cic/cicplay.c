/* libcicplay.so - wired CarPlay for the BMW CIC HIGH (QNX 6.3.2 / SH4).
 *
 * Loaded on demand (dlopen) by CPPlugin from CPL_DIR, like libcicaa is by
 * AAPlugin. Wired only: the iPhone on the CIC's USB port carries both iAP2
 * (com.apple.carkit.service through usbmux/lockdown) and AirPlay (TCP over the
 * phone's CDC-NCM interface, IPv6 link-local). No Bluetooth, no Wi-Fi.
 *
 * cicplay_start() spawns one worker:
 *   MFi identity -> AirPlay receiver -> iPhone on USB (CarPlay mode, lockdown,
 *   carkit, NCM) -> iAP2 wired link -> phone opens AirPlay -> screen + audio.
 *
 * The platform backends are the CIC's (this directory): usb_iphone_qnx.c,
 * video_dsp.c, audio_dsp.c, cic_entropy.c.
 *
 * The media backends (video_dsp.c: the /cpl_live ring that cicaalive reads
 * and feeds to the DM642; audio_dsp.c + audio_dra300.c: the DRA300's decoder 3,
 * CarPlay's only sound path) are opened only while CPPlugin holds the CIC's
 * video route (cicplay_video_route(1), after its busy checks passed) and
 * closed when it gives the route back. Until then the phone's picture and
 * sound are dropped here, so nothing of CarPlay touches the ring while
 * Android Auto may be using it. The codec configuration and the open
 * audio streams are remembered and handed over when the route comes.
 *
 * Voice (voice_qnx.c): Siri, calls and alerts (stream 100 except
 * "media"/"compatibility") and prompts (every stream 101) are LPCM, or Opus over Wi-Fi,
 * and go to io-audio instead of the DSP: FABSDS, and FABNavi for the prompts. The phone's microphone gets FACBMIC.
 * Neither touches the rings, so voice streams are taken whether or not the route is
 * ours. CPPlugin polls cicplay_voice_wanted() and requests audio connection
 * 0x31 while it is 1 (FABSDS is audible and FACBMIC live only under 0x31),
 * telling us with cicplay_voice_connection(); the same for the prompts with
 * cicplay_prompt_wanted() / cicplay_prompt_connection() and connection 0x58 (BMW's
 * navigation voice, which the car mixes over the music). FACBMIC, FABSDS and FABNavi
 * are held open while the route is ours, so BMW's speech service does not take them.
 *
 * Inputs from the plugin (cicplay_input) are queued and sent by a thread of
 * this library: the plugin calls it on the HMI thread, which must never wait
 * on the phone's network. The Siri button is CICPLAY_IN_BUTTON with
 * AIRPLAY_BUTTON_SIRI (airplay_button sends requestSiri down/up).
 *
 * Logging: only when CPL_LOGS_ON exists; then libcarplay's lines go to
 * CPL_LOGDIR/cicplay.log through cp_log_sink (never HmiMain's stderr). */
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#ifdef __QNXNTO__
#include <sys/neutrino.h>              /* ClockId: the idle thread's CPU time */
#endif

#include "airplay/airplay.h"
#include "airplay/ap_mirror.h"
#include "cp_log.h"
#include "../iap2/iap2_wire.h"
#include "../iap2/iap2_filetransfer.h"
#include "np_queue.h"
#include "np_history.h"
#include "cp_mfi.h"
#include "cpl_messages.h"
#include "cpl_paths.h"
#include "../plugin/dark_mode.h"
#include "dsp_hooks.h"
#include "file_writer.h"
#include "input_latency.h"
#include "cpl_name.h"
#include "cpl_oem_icon.h"
#include "iap2/iap2.h"
#include "iap2/iap2_guidance.h"
#include "net/cp_carstatus.h"
#include "iap2/iap2_messages.h"
#include "net/cp_net.h"
#include "audio.h"
#include "audio_dra300.h"
#include "usb_iphone.h"
#include "video.h"
#include "rgb_mailbox.h"
#include "usb_qnx.h"
#include "usb_rtl8821cu_qnx.h"
#include "voice_qnx.h"
#include "net/cp_mdns.h"
#include "wireless/cp_wireless.h"
#include "wireless/ap_mlme.h"

#define TAG "cicplay"

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_status[128] = "not started";
static char g_result[192] = "";
static volatile int g_busy = 0;
static volatile int g_stop = 0;
static volatile int g_closed = 0;          /* the wired iAP2 link ended */
static volatile int g_video_ready = 0;     /* codec configuration seen this session */
static volatile int g_location_wanted = 0;
static volatile int g_request_ui = 0;      /* phone -> car requestUI (OEM exit icon tapped) */
static volatile int g_call_mode = 0;       /* modesChanged appStateID==2 (phoneCall) */
static volatile int g_media_open = 0;      /* stream 102 or 103 open: the phone sends its music to CarPlay */
static volatile int g_np_status = -1;      /* 0x5001 PlaybackStatus: 0 stopped, 1 playing, 2 paused, ... */
static volatile long g_np_ms = 0;          /* last 0x5001 */
static volatile int g_telephony_open = 0;  /* stream 100 audio_type=="telephony" open */
static volatile int g_alert_open = 0;      /* stream 100 audio_type=="alert" open */
static unsigned g_loc_logged_flags = ~0u;  /* last logged extended-GPS flags (under g_lock) */
static volatile enum airplay_state g_state = AIRPLAY_STATE_LISTENING;
/* When 0x4301 went out (CLOCK_MONOTONIC ms, 0 = not yet or the phone came):
 * the phone must connect to AirPlay within AIRPLAY_CONNECT_MS so the page does
 * not stay on "connecting" indefinitely. */
#define AIRPLAY_CONNECT_MS 30000
/* EXPERIMENTAL (bmw-nav.on): what the iPhone tells of the route, to learn whether BMW's navigation could be given the
 * destination. Logged when it changes: the parameter ids present in RouteGuidanceUpdate, and the length of id 4 (the
 * destination's name in iAP2's list), never its text. A map position is not expected (iAP2 has none listed). */
static volatile int g_nav_probe;
static void nav_probe(const uint8_t *body, size_t len)
{
    static uint32_t seen_was = 0xffffffffu;
    static int name_was = -1;
    struct iap2_param p;
    size_t off = 0;
    uint32_t seen = 0;
    int name = -1;
    while (iap2_param_next(body, len, &off, &p) == 1) {
        if (p.id < 32)
            seen |= 1u << p.id;
        if (p.id == 4)
            name = (int)p.len;
    }
    if (seen == seen_was && (name < 0) == (name_was < 0))
        return;
    seen_was = seen;
    name_was = name;
    LOGI(TAG, "bmw-nav probe: route parameters %08lx, destination name %d bytes (-1: none)", (unsigned long)seen, name);
}
static volatile long long g_start_sent_ms;
static volatile int g_dongle_lost;     /* the last session ended because the wireless adapter stopped answering */
/* Set once the phone has connected to AirPlay in this session. If it drops
 * back to LISTENING (e.g. an aborted pair-setup), the AIRPLAY_CONNECT_MS
 * timeout restarts so the page does not hang on "Waiting for the iPhone". */
static volatile int g_phone_came;

/* The priority of the worker and, by inheritance, of libcicplay's receive threads: the HMI thread's, round robin. */
#define CPL_SESSION_PRIO 11

static long long mono_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
/* Set while the session runs; the input thread takes g_lock so it never races
 * airplay_stop / iap2_client_stop. */
static struct airplay_server *g_airplay = NULL;
static struct iap2_client *g_iap2 = NULL;
static int g_wireless_mode = 0;
static struct cp_wireless *g_wireless = NULL;
static struct cp_stream *g_pending_bt_stream = NULL;
static char g_bt_peer[24] = "";
static volatile int g_bt_drop_req = 0;
/* Which of several phones is here (under g_lock). The Wi-Fi shows a phone under an address of its own, so the first one
 * to join after the Bluetooth link came is taken for the phone on that link, and remembered (bt_stack.h). */
static uint8_t g_sta[6];
static int g_sta_here, g_sta_fresh; /* fresh: joined as the first after the Bluetooth link */
static int g_bt_waits_sta;
/* What the phone itself said in AirPlay's SETUP (under g_lock): certain, unlike the guess above. */
static char g_said_bt[18];
static uint8_t g_said_wifi[6];
static int g_said_has_wifi;

/* ---------------- media: only while the plugin holds the route ---------------- */
#define AUDIO_SLOTS 4                  /* stream types 100..103 */
struct audio_slot {
    int open;                      /* the phone has this stream open */
    int voice;                     /* goes to voice_qnx (FABSDS), never the DSP */
    struct voice_stream *vs;       /* NULL if the voice output did not take it */
    enum audio_codec codec;
    int rate, channels;
    char label[32];
};

struct session {
    struct video *video;           /* non-NULL only while the route is ours */
    struct audio *audio;
    struct audio_stream *audio_streams[AUDIO_SLOTS];
    struct audio_slot slots[AUDIO_SLOTS];
    uint8_t video_cfg[1024];       /* last avcC of the main screen */
    size_t video_cfg_len;
    uint8_t mirror_cfg[1024];      /* last avcC of the screen mirroring stream */
    size_t mirror_cfg_len;
    /* The screen mirroring sound (AAC-ELD): open while the phone has it set up; its output only while the route is
     * ours, as the CarPlay media slots (under g_audio_lock). */
    int mirror_audio_open, mirror_audio_rate, mirror_audio_channels;
    struct audio_stream *mirror_audio;
};

/* Screen mirroring (every wireless session, beside CarPlay): the receiver, and whether a mirroring stream is up (it then owns the
 * picture: CarPlay's frames are dropped) and has given its avcC. */
static struct ap_mirror *g_mirror = NULL;
static volatile int g_mirror_live = 0;
static volatile int g_mirror_ready = 0;
/* A mirroring sender cannot be asked for an IDR. So the frames since its last IDR are kept (under g_video_lock), and
 * when the DSP side needs a key frame (the route just opened, frames dropped) they are given again instead; not when
 * it is only behind (key_frame_serve). Capped below the 2 MB ring: past the cap nothing is kept until the next IDR. */
#define MIRROR_GOP_MAX_BYTES (1536u * 1024u)
#define MIRROR_GOP_MAX_FRAMES 150
static uint8_t *g_gop;
static size_t g_gop_len, g_gop_cap;
static uint32_t g_gop_lens[MIRROR_GOP_MAX_FRAMES];
static int g_gop_n;
static int g_gop_over;      /* past the cap since the last IDR */

/* Separate mutexes for video (s->video, s->video_cfg*) and audio (s->audio,
 * s->slots, s->audio_streams) against the AirPlay threads (callbacks) and the
 * worker (route changes). Keeping them disjoint ensures the screen thread
 * (which can drop to sporadic prio 8 on large frames) never blocks audio
 * packets, and media_apply/media_close never nest locks. */
static pthread_mutex_t g_video_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_audio_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_route_req = 0;       /* plugin: 1 = the CIC's video route is ours */
static int g_route_on = 0;                 /* worker: what was last applied */
/* Plugin (HMI thread): 1 while CarPlay's picture is (or is wanted) on screen, 0 while hidden
 * (background audio, another source, CIC pages over CarPlay). Default 1 so an older plugin or
 * standalone build keeps streaming as before. */
static volatile int g_screen_visible = 1;
static volatile int g_video_need_idr = 0;  /* drop non-IDR CarPlay frames after hiding until an IDR */
#define HIDDEN_TAKE_DELAY_MS 1000
#define MIRROR_SETTLE_MS 2500
static int g_hidden_take_delay_ms = HIDDEN_TAKE_DELAY_MS;
static int g_hidden_vis_was = 1;
static long long g_hidden_since_ms = 0;
static int g_hidden_took = 0;
static volatile int g_mirror_session = 0;  /* 1 between on_mirror_session(1) and on_mirror_session(0) */
static long long g_mirror_end_ms = 0;      /* mono_ms() when mirroring ended while hidden (under g_lock) */
void cicplay_l1_release(const char *why);  /* rgb_route.c: L1 handed back, the camera bound back (idempotent) */
static volatile int g_want_key_frame = 0;  /* an IDR is needed: the decoder has no references (KEY_FRAME_NEED) */
static volatile int g_want_catch_up = 0;   /* an IDR would let the DSP drop what it is behind on (KEY_FRAME_CATCH_UP) */
static unsigned long g_mirror_cu_skipped;  /* worker: catch-up asks not served in this mirroring stream */
/* Wakes the worker immediately for a key frame request instead of waiting for
 * its 200 ms poll tick. */
static pthread_mutex_t g_wake_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_wake_cond;
static int g_wake = 0;
static pthread_once_t g_wake_once = PTHREAD_ONCE_INIT;
static volatile int g_voice_conn = 0;      /* plugin: connection 0x31 granted (for the log) */
static volatile int g_prompt_conn = 0;     /* plugin: connection 0x58 granted (for the log) */
/* This Connect offered the native 1280x480 route (rgb_route.c, L1): set by the worker before
 * the phone is reached, read by CPPlugin at display start (cicplay_rgb_offered). */
static volatile int g_rgb_offered = 0;

/* The name the phone shows, read again at each Connect (the stick may have changed it). */
static const char *car_name(void)
{
    static char name[CPL_NAME_MAX];
    cpl_name_read(CPL_NAME_TXT, CPL_NAME, name, sizeof(name));
    return name;
}

/* ---------------- logging ---------------- */
/* Called with cp_log's lock held: the line only goes into the buffer of the log's writer thread
 * (file_writer.h), never to the disk from here, so periodic slow flash/HDD writes (tens to
 * hundreds of ms) cannot stall lwIP, audio, or other threads waiting on the log lock.
 * Lines that do not fit are counted, and the count is logged once there is room. */
#define LOG_BUF (256u << 10)
#define LOG_PRIO 10                    /* below the receive threads (11) */
static struct cp_fw *g_log;
static unsigned long g_log_lost;
static volatile int g_log_check;       /* at each Connect: is cicplay.log still the file we write to? */
static void sink_file(const char *line)
{
    struct iovec iov[2];
    if (g_log_check) {
        g_log_check = 0;
        if (g_log && !cp_fw_is_file(g_log, CPL_LOGDIR "/cicplay.log")) {
            cp_fw_close(g_log);          /* reopen if the log file was moved or removed between sessions */
            g_log = NULL;
        }
    }
    if (!g_log) {
        int fd = open(CPL_LOGDIR "/cicplay.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd < 0)
            return;
        g_log = cp_fw_open(fd, LOG_BUF, LOG_PRIO);   /* stays open until the file is replaced */
        if (!g_log) {
            close(fd);
            return;
        }
        cp_fw_limit(g_log, CPL_LOGDIR "/cicplay.log");
    }
    if (g_log_lost) {
        char t[80];
        iov[0].iov_base = t;
        iov[0].iov_len = (size_t)snprintf(t, sizeof(t), "(%lu log lines lost: the disk was too slow)\n", g_log_lost);
        if (cp_fw_put(g_log, iov, 1) == 0)
            g_log_lost = 0;
    }
    iov[0].iov_base = (void *)line;
    iov[0].iov_len = strlen(line);
    iov[1].iov_base = "\n";
    iov[1].iov_len = 1;
    if (cp_fw_put(g_log, iov, 2))
        g_log_lost++;
}
static void sink_drop(const char *line) { (void)line; }

/* Never stderr: libcarplay runs inside HmiMain. */
static void log_setup(void)
{
    if (access(CPL_LOGS_ON, F_OK) == 0) {
        mkdir(CPL_LOGDIR, 0755);
        g_log_check = 1;
        cp_log_sink = sink_file;
        cp_log_threshold = CP_LOG_DEBUG;
    } else {
        /* Logs off: no line is formatted (cp_log returns at once) and the hot paths skip the
         * statistics that only feed log lines (CP_LOG_ON). The plugin's status and page do
         * not go through cp_log. The sink stays as a guard: never stderr. */
        cp_log_sink = sink_drop;
        cp_log_threshold = CP_LOG_OFF;
    }
}

static void status(const char *s)
{
    pthread_mutex_lock(&g_lock);
    snprintf(g_status, sizeof(g_status), "%s", s);
    pthread_mutex_unlock(&g_lock);
    LOGI(TAG, "STATUS %s", s);
}

/* Which codecs /info offers besides LPCM. Over USB none, so wired audio stays uncompressed LPCM and avoids
 * software decoding on the SH4 (offering buffered stream 103 causes iOS apps such as Safari to select AAC).
 * Over Wi-Fi the phone sends no LPCM (with only LPCM offered it sets up no audio at all), so media is offered
 * as AAC-LC on stream 102, decoded by the DRA300 (audio_dsp.c). Buffered
 * stream 103 is left disabled (untested on hardware; stream 102 is sufficient). Siri, calls, prompts and the
 * microphone are offered as Opus over Wi-Fi (voice_qnx.c). */
static void offer_codecs(struct airplay_config *ac, int wireless)
{
    ac->main_high_aac = wireless != 0;
    ac->voice_opus = wireless != 0;
    ac->main_buffered = false;
    ac->buffered_lead_ms = CPL_HOLD_OUT_MS;   /* not the target: the hold keeps its lead (cpl_paths.h) */
    LOGI(TAG, "audio offered as %s", wireless ? "LPCM, AAC-LC (media, stream 102) and Opus (voice)"
                                              : "LPCM only (cable)");
}

/* ---------------- media backends (caller holds g_audio_lock / g_video_lock) ---------------- */
static void media_open_stream(struct session *s, int i)
{
    struct audio_slot *a = &s->slots[i];
    audio_stream_close(s->audio_streams[i]);
    s->audio_streams[i] = a->open && !a->voice && s->audio
                              ? audio_stream_open(s->audio, a->label, a->codec, a->rate, a->channels)
                              : NULL;
}

#define MIRROR_AUDIO_LABEL "mirroring sound"

static void media_open_mirror_audio(struct session *s)
{
    audio_stream_close(s->mirror_audio);
    s->mirror_audio = s->mirror_audio_open && s->audio
                          ? audio_stream_open(s->audio, MIRROR_AUDIO_LABEL, AUDIO_AAC_ELD, s->mirror_audio_rate,
                                              s->mirror_audio_channels)
                          : NULL;
}

static void media_close(struct session *s)
{
    pthread_mutex_lock(&g_audio_lock);
    for (int i = 0; i < AUDIO_SLOTS; i++) {
        audio_stream_close(s->audio_streams[i]);
        s->audio_streams[i] = NULL;
    }
    audio_stream_close(s->mirror_audio);
    s->mirror_audio = NULL;
    audio_stop(s->audio);
    s->audio = NULL;
    pthread_mutex_unlock(&g_audio_lock);

    pthread_mutex_lock(&g_video_lock);
    video_close(s->video);
    s->video = NULL;
    pthread_mutex_unlock(&g_video_lock);
}

/* Worker thread: applies the plugin's route request. */
/* media_gain_db.txt: 3, 6 or 9 (dB) and nothing else but white space; 0 otherwise (off). A damaged file is off, not the
 * nearest value. (Volume boost: szymon020's wdijahah/bmw-cic-mmi PR 53, GPL-3.) */
int cicplay_media_boost_file(void)
{
    char b[8] = "";
    int v, n;
    int f = open(CPL_MEDIA_GAIN_TXT, O_RDONLY);
    if (f < 0)
        return 0;
    n = (int)read(f, b, sizeof(b));
    close(f);
    v = n > 0 && (b[0] == '3' || b[0] == '6' || b[0] == '9') ? b[0] - '0' : 0;
    if (n == (int)sizeof(b))
        v = 0;
    while (--n > 0)
        if (b[n] != ' ' && b[n] != '\t' && b[n] != '\r' && b[n] != '\n')
            v = 0;
    return v;
}
/* Worker: what the Settings and Cluster pages write is used at once: the boost, the audio buffer, the recent calls and
 * their missed mark are read every 0.5 s; logged when they change. */
static void calls_settings_tick(void);
static void media_boost_tick(void)
{
    static long long at;
    static int was = -1;
    long long now = mono_ms();
    if (at && now - at < 500)
        return;
    at = now;
    {
        static int ms_was;
        int ms = CPL_DRA300_MS, v;
        FILE *f = fopen(CPL_DRA300_MS_TXT, "r");
        if (f) {
            if (fscanf(f, "%d", &v) == 1 && v >= 40 && v <= 1000)
                ms = v;
            fclose(f);
        }
        if (ms != ms_was)
            dra_out_target(ms);
        ms_was = ms;
    }
    calls_settings_tick();
    int v = cicplay_media_boost_file();
    dra_out_boost(v);
    if (v != was)
        LOGI(TAG, "volume boost +%d dB", v);
    was = v;
}
/* Decoder 3's settings: wdijahah's defaults (pull mode, 16 packs), the jitter buffer from the Settings page
 * (dra300_ms.txt). Push mode is gone since his 2026.12.16. */
static void dra_cfg(struct dra_out_cfg *c)
{
    FILE *f;
    dra_out_cfg_default(c);
    f = fopen(CPL_DRA300_MS_TXT, "r");
    if (f) {
        int v = 0;
        if (fscanf(f, "%d", &v) == 1 && v >= 40 && v <= 1000)
            c->target_ms = v;
        else
            LOGW(TAG, CPL_DRA300_MS_TXT " refused (want 40..1000 ms): %d ms", c->target_ms);
        fclose(f);
    }
}

static void media_apply(struct session *s)
{
    int want = g_route_req;
    if (want == g_route_on)
        return;
    g_route_on = want;
    /* FACBMIC is opened at the first picture and kept open until the session
     * ends (voice_stop), route or not: a call or Siri with the picture hidden
     * still needs it, and BMW's speech service must not get it first. */
    if (want)
        voice_capture_want(1);
    if (want) {
        LOGI(TAG, "video route ours: DSP output on");
        pthread_mutex_lock(&g_video_lock);
        s->video = video_open(NULL, NULL);
        if (!s->video)
            LOGE(TAG, "video backend did not open");
        else if (g_mirror_live && s->mirror_cfg_len)
            video_configure(s->video, VIDEO_H264, s->mirror_cfg, s->mirror_cfg_len);
        else if (!g_mirror_live && s->video_cfg_len)
            video_configure(s->video, VIDEO_H264, s->video_cfg, s->video_cfg_len);
        pthread_mutex_unlock(&g_video_lock);

        pthread_mutex_lock(&g_audio_lock);
        {
            struct dra_out_cfg c;
            dra_cfg(&c);
            dra_out_boost(cicplay_media_boost_file());
            LOGI(TAG, "audio: DRA300 decoder 3 (pull mode, %d packs a buffer, target %d ms; prompts on FABNavi under 0x58)",
                 c.pull_packs, c.target_ms);
            s->audio = audio_start(&c);
        }
        if (!s->audio)
            LOGE(TAG, "[cicplay.audio.no_output] the DRA300 writer did not start: no CarPlay sound in this display "
                      "(no other path)");
        for (int i = 0; i < AUDIO_SLOTS; i++)
            media_open_stream(s, i);
        media_open_mirror_audio(s);
        pthread_mutex_unlock(&g_audio_lock);
        g_want_key_frame = 1;      /* frames were dropped until now */
    } else {
        LOGI(TAG, "video route given back: DSP output off");
        media_close(s);
    }
    /* Release L1 and rebind capture immediately once the video route ends rather than waiting for the
     * plugin's next HMI executor tick (which can be delayed under heavy CPU load). Idempotent. */
    if (!want)
        cicplay_l1_release("video route given back");
}

/* video_dsp.c's thread: the DSP writer wants an IDR. Returns at once; the
 * worker sends it. */
static void wake_init(void)
{
    pthread_condattr_t ca;
    pthread_condattr_init(&ca);
    pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
    pthread_cond_init(&g_wake_cond, &ca);
    pthread_condattr_destroy(&ca);
}

static void wake_worker(void)
{
    pthread_once(&g_wake_once, wake_init);
    pthread_mutex_lock(&g_wake_lock);
    g_wake = 1;
    pthread_cond_signal(&g_wake_cond);
    pthread_mutex_unlock(&g_wake_lock);
}

/* The worker's tick: up to ms, less if wake_worker() is called. */
static void worker_wait(long ms)
{
    struct timespec ts;
    pthread_once(&g_wake_once, wake_init);
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000L;
    }
    pthread_mutex_lock(&g_wake_lock);
    while (!g_wake && pthread_cond_timedwait(&g_wake_cond, &g_wake_lock, &ts) == 0)
        ;
    g_wake = 0;
    pthread_mutex_unlock(&g_wake_lock);
}

static void on_key_frame_request(void *user, enum key_frame_reason reason)
{
    (void)user;
    if (reason == KEY_FRAME_CATCH_UP)
        g_want_catch_up = 1;
    else
        g_want_key_frame = 1;
    wake_worker();
}

/* ---------------- AirPlay callbacks ---------------- */
static void on_video_config(void *user, int stream_type, enum airplay_video_codec codec,
                            const uint8_t *record, size_t len)
{
    struct session *s = user;
    if (stream_type != AIRPLAY_STREAM_MAIN_SCREEN)
        return;                     /* no instrument cluster stream is offered */
    if (codec != AIRPLAY_VIDEO_H264) {
        LOGE(TAG, "phone chose HEVC (%lu-byte record), which the DM642 cannot decode (HEVC is not offered)",
             (unsigned long)len);
        return;
    }
    if (!record || len == 0 || len > sizeof(s->video_cfg)) {
        LOGE(TAG, "H.264 configuration of %lu bytes not taken", (unsigned long)len);
        return;
    }
    pthread_mutex_lock(&g_video_lock);
    memcpy(s->video_cfg, record, len);
    s->video_cfg_len = len;
    int rc = s->video && !g_mirror_live ? video_configure(s->video, VIDEO_H264, record, len) : 0;
    pthread_mutex_unlock(&g_video_lock);
    if (rc == 0)
        g_video_ready = 1;
}

/* Main screen receive thread scheduling, applied before each frame. At flat priority 11, decrypting heavy
 * navigation video (~300 KB/s) can starve HmiMain's priority-9 executor and navigation workers (triggering
 * watchdog resets on B1107-501-1121A), while flat priority 8 stalls decryption behind busy startup tasks.
 * SCHED_SPORADIC gives priority 11 for a 20 ms budget per 100 ms period (20 % CPU cap, max_repl 32 so many
 * short TCP reads per frame do not exhaust replenishments and large keyframes finish within one budget),
 * dropping to priority 8 beyond that; falls back to round-robin at priority 8 if the kernel refuses it.
 * Frames with no active video route are not decrypted at all. */
#define CPL_SCREEN_PRIO_HI 11
#define CPL_SCREEN_PRIO 8
#define CPL_SCREEN_BUDGET_MS 20
#define CPL_SCREEN_PERIOD_MS 100
#define CPL_SCREEN_MAX_REPL 32
#define CPL_SCREEN_MAX_REPL_FALLBACK 8
struct screen_prio {
    pthread_t thread;
    int set;
};
static struct screen_prio g_screen_low;   /* CarPlay's main screen thread */
static struct screen_prio g_mirror_low;   /* the mirroring stream's thread */

/* Applies the screen threads' scheduling to the calling thread, once per thread. */
static void screen_prio(struct screen_prio *p)
{
    if (!p->set || !pthread_equal(p->thread, pthread_self())) {
        struct sched_param sp;
        int policy = SCHED_RR, was = -1, rc = -1;
        pthread_getschedparam(pthread_self(), &policy, &sp);
        was = sp.sched_priority;
#if defined(__QNXNTO__) && defined(SCHED_SPORADIC) && defined(sched_ss_low_priority)
        {
            static const int repls[2] = {CPL_SCREEN_MAX_REPL, CPL_SCREEN_MAX_REPL_FALLBACK};
            for (int i = 0; i < 2; i++) {
                memset(&sp, 0, sizeof sp);
                sp.sched_priority = CPL_SCREEN_PRIO_HI;
                sp.sched_ss_low_priority = CPL_SCREEN_PRIO;
                sp.sched_ss_max_repl = repls[i];
                sp.sched_ss_repl_period.tv_sec = 0;
                sp.sched_ss_repl_period.tv_nsec = CPL_SCREEN_PERIOD_MS * 1000000L;
                sp.sched_ss_init_budget.tv_sec = 0;
                sp.sched_ss_init_budget.tv_nsec = CPL_SCREEN_BUDGET_MS * 1000000L;
                rc = pthread_setschedparam(pthread_self(), SCHED_SPORADIC, &sp);
                if (rc == 0) {
                    LOGI(TAG, "screen thread priority %d -> sporadic: %d for %d ms in each %d ms (max_repl %d), else %d: rc 0",
                         was, CPL_SCREEN_PRIO_HI, CPL_SCREEN_BUDGET_MS, CPL_SCREEN_PERIOD_MS, repls[i], CPL_SCREEN_PRIO);
                    break;
                }
                LOGW(TAG, "screen.prio.sporadic: max_repl %d refused (rc %d)", repls[i], rc);
            }
            if (rc != 0)
                LOGW(TAG, "screen.prio.sporadic: refused (rc %d): round robin at %d instead", rc, CPL_SCREEN_PRIO);
        }
#endif
        if (rc != 0) {
            memset(&sp, 0, sizeof sp);
            sp.sched_priority = CPL_SCREEN_PRIO;
            rc = pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
            LOGI(TAG, "screen thread priority %d -> %d (round robin): rc %d", was, CPL_SCREEN_PRIO, rc);
        }
        p->thread = pthread_self();
        p->set = 1;
    }
}

/* 1 if the access unit (4-byte NAL lengths) has an IDR slice. */
static int au_has_idr(const uint8_t *data, size_t len)
{
    size_t pos = 0;
    while (pos + 5 <= len) {
        uint32_t n = ((uint32_t)data[pos] << 24) | ((uint32_t)data[pos + 1] << 16) | ((uint32_t)data[pos + 2] << 8) |
                     data[pos + 3];
        if ((data[pos + 4] & 0x1f) == 5)
            return 1;
        if (n > len - pos - 4)
            break;
        pos += 4 + n;
    }
    return 0;
}

static int on_video_wanted(void *user, int stream_type)
{
    (void)user;
    if (stream_type != AIRPLAY_STREAM_MAIN_SCREEN)
        return 0;
    screen_prio(&g_screen_low);
    if (!g_route_on || !g_screen_visible || g_mirror_live) {
        g_video_need_idr = 1;
        return 0; /* undecrypted: picture hidden, route off, or mirroring owns the screen */
    }
    return 1;
}

static void on_video_frame(void *user, int stream_type, const uint8_t *data, size_t len,
                           uint64_t timestamp_ns)
{
    struct session *s = user;
    (void)timestamp_ns;
    if (stream_type != AIRPLAY_STREAM_MAIN_SCREEN)
        return;
    pthread_mutex_lock(&g_video_lock);
    if (s->video && !g_mirror_live && g_screen_visible) {
        if (g_video_need_idr) {
            if (!au_has_idr(data, len)) {
                pthread_mutex_unlock(&g_video_lock);
                return;
            }
            g_video_need_idr = 0;
        }
        video_frame_length4(s->video, data, len);
    }
    pthread_mutex_unlock(&g_video_lock);
}

/* ---------------- screen mirroring callbacks (ap_mirror.h) ---------------- */

static void gop_clear(void)
{
    g_gop_len = 0;
    g_gop_n = 0;
    g_gop_over = 0;
}

/* Caller holds g_video_lock. */
static void gop_add(const uint8_t *data, size_t len)
{
    if (au_has_idr(data, len))
        gop_clear();
    else if (g_gop_n == 0 || g_gop_over)
        return;                   /* no IDR kept: nothing to add to */
    if (g_gop_n >= MIRROR_GOP_MAX_FRAMES || g_gop_len + len > MIRROR_GOP_MAX_BYTES) {
        LOGI(TAG, "mirroring: %d frames (%lu KB) since the last IDR: no more kept until the next one", g_gop_n,
             (unsigned long)(g_gop_len / 1024));
        g_gop_n = 0;
        g_gop_len = 0;
        g_gop_over = 1;
        return;
    }
    if (g_gop_len + len > g_gop_cap) {
        size_t cap = g_gop_cap ? g_gop_cap : 256u * 1024u;
        while (cap < g_gop_len + len)
            cap *= 2;
        if (cap > MIRROR_GOP_MAX_BYTES)
            cap = MIRROR_GOP_MAX_BYTES;
        uint8_t *grown = realloc(g_gop, cap);
        if (!grown) {
            LOGW(TAG, "[cicplay.mirror.gop_nomem] no memory for %lu KB of kept frames: none kept until the next IDR",
                 (unsigned long)(cap / 1024));
            gop_clear();
            g_gop_over = 1;
            return;
        }
        g_gop = grown;
        g_gop_cap = cap;
    }
    memcpy(g_gop + g_gop_len, data, len);
    g_gop_len += len;
    g_gop_lens[g_gop_n++] = (uint32_t)len;
}

/* Worker: the DSP side wants a key frame while mirroring. */
static void mirror_replay(struct session *s)
{
    int n = 0;
    size_t off = 0;
    pthread_mutex_lock(&g_video_lock);
    if (s->video && g_mirror_live) {
        for (n = 0; n < g_gop_n; n++) {
            video_frame_length4(s->video, g_gop + off, g_gop_lens[n]);
            off += g_gop_lens[n];
        }
    }
    pthread_mutex_unlock(&g_video_lock);
    LOGI(TAG, "mirroring: key frame wanted: %s", n ? "the frames since the last IDR given again"
                                                   : "none kept (waiting for the phone's next IDR)");
    if (n)
        LOGD(TAG, "mirroring: %d frames, %lu KB given again", n, (unsigned long)(off / 1024));
}

/* Worker: serves a key frame ask once the route is ours, at most every 500 ms (since: ms since the last one served).
 * CarPlay: either reason sends the phone forceKeyFrame. Screen mirroring: no IDR can be asked of the sender. An ask
 * for lost references gives the kept frames since its last IDR again (mirror_replay); a catch-up ask (the DSP is
 * only behind) is not served, as those frames would only add to the backlog it is behind on (each replay brought
 * more catch-up asks: arrival-to-flip grew to 5 s). 1 if something was served. */
static int key_frame_serve(struct session *s, struct airplay_server *airplay, long since)
{
    if (!g_mirror_live)
        g_mirror_cu_skipped = 0;
    if (!g_route_on)
        return 0;
    if (g_mirror_live) {
        if (g_want_catch_up) {
            g_want_catch_up = 0;
            if (++g_mirror_cu_skipped == 1)
                LOGI(TAG, "mirroring: the DSP is behind: nothing given again (it catches up by itself)");
            else
                LOGD(TAG, "mirroring: the DSP is behind: nothing given again (%lu catch-up asks)",
                     g_mirror_cu_skipped);
        }
        if (!g_want_key_frame || since < 500)
            return 0;
        g_want_key_frame = 0;
        mirror_replay(s);
        return 1;
    }
    if (!g_screen_visible) {
        g_want_catch_up = 0;
        return 0;
    }
    if (airplay_screen_back_running(airplay))
        return 0;
    if (!(g_want_key_frame || g_want_catch_up) || since < 500)
        return 0;
    g_want_key_frame = 0;
    g_want_catch_up = 0;
    {
        int rc = airplay_force_key_frame(airplay);
        LOGD(TAG, "key frame requested: %d", rc);
    }
    return 1;
}

/* Worker: pauses the phone's screen stream (changeModes Main Screen Take -> phone sends TEARDOWN 110) once the
 * CarPlay picture has been hidden for g_hidden_take_delay_ms, and gives Main Screen back at once on return
 * (airplay_screen_return + forceKeyFrame). Debouncing avoids tearing down stream 110 on brief switches. */
static void hidden_screen_reset(void)
{
    g_hidden_vis_was = g_screen_visible;
    g_hidden_since_ms = 0;
    g_hidden_took = 0;
    pthread_mutex_lock(&g_lock);
    g_mirror_end_ms = 0;
    pthread_mutex_unlock(&g_lock);
}

static void hidden_screen_tick(struct airplay_server *airplay, long long now_ms)
{
    if (!airplay || g_state != AIRPLAY_STATE_ACTIVE || !g_video_ready) {
        if (g_state != AIRPLAY_STATE_ACTIVE)
            hidden_screen_reset();
        return;
    }
    int vis = g_screen_visible;
    if (vis) {
        long long mirror_end = 0;
        pthread_mutex_lock(&g_lock);
        mirror_end = g_mirror_end_ms;
        g_mirror_end_ms = 0;
        pthread_mutex_unlock(&g_lock);
        if (!g_hidden_vis_was || g_hidden_took || mirror_end > 0) {
            int took = g_hidden_took;
            g_hidden_vis_was = 1;
            g_hidden_since_ms = 0;
            g_hidden_took = 0;
            if (!g_mirror_session && !g_mirror_live) {
                if (took || mirror_end > 0 || !airplay_screen_active(airplay)) {
                    int delay_ms = 0;
                    if (mirror_end > 0) {
                        long long rem = MIRROR_SETTLE_MS - (now_ms - mirror_end);
                        if (rem > 0)
                            delay_ms = (int)rem;
                    }
                    int rc = airplay_screen_return(airplay, delay_ms);
                    g_want_key_frame = 1;
                    LOGI(TAG, "picture visible again: returning Main Screen (delay %d ms, rc %d)", delay_ms, rc);
                } else {
                    g_want_key_frame = 1;
                    LOGI(TAG, "picture visible again: stream 110 still open, requesting key frame");
                }
            }
        }
        return;
    }
    if (g_hidden_vis_was) {
        g_hidden_vis_was = 0;
        g_hidden_since_ms = now_ms ? now_ms : 1;
        if (airplay_screen_back_running(airplay))
            airplay_screen_back_cancel(airplay);
    } else if (!g_hidden_since_ms) {
        g_hidden_since_ms = now_ms ? now_ms : 1;
    }
    if (!g_hidden_took && !g_mirror_session && !g_mirror_live &&
        now_ms - g_hidden_since_ms >= g_hidden_take_delay_ms) {
        if (airplay_screen_active(airplay)) {
            if (airplay_take_screen(airplay, true, "Display hidden") == 0) {
                g_hidden_took = 1;
                LOGI(TAG, "picture hidden for %lld ms: took Main Screen to pause phone video",
                     now_ms - g_hidden_since_ms);
            } else {
                g_hidden_since_ms = now_ms ? now_ms : 1; /* rate-limit retry */
            }
        }
    }
}

/* Worker: while CarPlay's screen is being asked back (after mirroring or hidden display) or while the display is
 * intentionally hidden, the picture route waits for it (cicplay_rgb_screen_wait) so it does not trip no-picture
 * timeouts; when the wait ends, whether the screen stream is open says if it came back. */
static int g_screen_back_was;
static void screen_back_watch(struct airplay_server *airplay)
{
    int waiting = airplay_screen_back_running(airplay) ||
                  (!g_screen_visible && !g_mirror_live && g_video_ready);
    if (waiting == g_screen_back_was)
        return;
    g_screen_back_was = waiting;
    cicplay_rgb_screen_wait(waiting, !waiting && airplay && airplay_screen_active(airplay));
}

/* A mirroring stream started or ended: the DSP stream is opened anew (video_open: L1's window back to full until the
 * new stream's SPS), with the avcC of whoever owns the picture now. */
static void on_mirror_stream(void *user, int on)
{
    struct session *s = user;
    pthread_mutex_lock(&g_video_lock);
    g_mirror_ready = 0;
    s->mirror_cfg_len = 0;
    g_mirror_live = on;
    gop_clear();
    if (s->video) {
        video_close(s->video);
        s->video = video_open(NULL, NULL);
        if (!s->video)
            LOGE(TAG, "[cicplay.mirror.video] the video backend did not open again: no picture until the route "
                      "is opened again");
        else if (!on && s->video_cfg_len)
            video_configure(s->video, VIDEO_H264, s->video_cfg, s->video_cfg_len);
    }
    pthread_mutex_unlock(&g_video_lock);
    LOGI(TAG, "screen mirroring stream %s: %s", on ? "up" : "ended",
         on ? "its picture replaces CarPlay's" : "CarPlay's picture again (IDR asked)");
    if (!on) {
        g_want_key_frame = 1;
        wake_worker();
    }
}

static void on_mirror_config(void *user, const uint8_t *avcc, size_t len)
{
    struct session *s = user;
    int rc = 0;
    if (len > sizeof(s->mirror_cfg)) {
        LOGE(TAG, "[cicplay.mirror.config] avcC of %lu bytes not taken", (unsigned long)len);
        return;
    }
    pthread_mutex_lock(&g_video_lock);
    memcpy(s->mirror_cfg, avcc, len);
    s->mirror_cfg_len = len;
    gop_clear();              /* frames of the old size: the IDR that follows starts again */
    if (s->video)
        rc = video_configure(s->video, VIDEO_H264, avcc, len);
    pthread_mutex_unlock(&g_video_lock);
    if (rc == 0)
        g_mirror_ready = 1;
}

static void on_mirror_frame(void *user, const uint8_t *data, size_t len)
{
    struct session *s = user;
    pthread_mutex_lock(&g_video_lock);
    gop_add(data, len);
    if (s->video)
        video_frame_length4(s->video, data, len);
    pthread_mutex_unlock(&g_video_lock);
}

/* Always decrypted, also while the route is not ours: the frames since the last IDR are kept for the route's opening
 * (no IDR can be asked of the phone). */
static int on_mirror_wanted(void *user)
{
    (void)user;
    screen_prio(&g_mirror_low);
    return 1;
}

/* The mirroring sound (ap_mirror.c, AAC-ELD): to the media output as one more stream, labelled MIRROR_AUDIO_LABEL
 * (the lowest rank: it takes the output when nobody else has it, e.g. after iOS tore down CarPlay's media 102). */
static void on_mirror_audio_open(void *user, int ct, int sample_rate, int channels, int spf)
{
    struct session *s = user;
    pthread_mutex_lock(&g_audio_lock);
    s->mirror_audio_open = 1;
    s->mirror_audio_rate = sample_rate;
    s->mirror_audio_channels = channels;
    media_open_mirror_audio(s);
    pthread_mutex_unlock(&g_audio_lock);
    LOGI(TAG, "mirroring sound: ct %d, %d Hz, %d ch, %d samples a unit, %s", ct, sample_rate, channels, spf,
         s->mirror_audio ? "to the media output" : "not played until the route is ours");
}

static void on_mirror_audio_packet(void *user, const uint8_t *au, size_t len, unsigned lost)
{
    struct session *s = user;
    pthread_mutex_lock(&g_audio_lock);
    if (s->mirror_audio) {
        if (lost)
            audio_dsp_lost(s->mirror_audio, lost);
        audio_stream_packet(s->mirror_audio, au, len);
    }
    pthread_mutex_unlock(&g_audio_lock);
}

static void on_mirror_audio_close(void *user)
{
    struct session *s = user;
    pthread_mutex_lock(&g_audio_lock);
    s->mirror_audio_open = 0;
    audio_stream_close(s->mirror_audio);   /* what is queued still plays */
    s->mirror_audio = NULL;
    pthread_mutex_unlock(&g_audio_lock);
}

/* A mirroring session completed SETUP #1 (before GET /info and RECORD) or ended: take CarPlay's Main Screen via
 * changeModes while keeping the CarPlay session and Wi-Fi up (the phone then moves its screen to the mirroring
 * receiver), and give it back when mirroring ends (airplay_screen_back: until the phone sets CarPlay's screen stream
 * up again). */
static void on_mirror_session(void *user, int on)
{
    (void)user;
    struct airplay_server *ap;
    pthread_mutex_lock(&g_lock);
    ap = g_airplay;
    g_mirror_session = on ? 1 : 0;
    if (on)
        g_mirror_end_ms = 0;
    pthread_mutex_unlock(&g_lock);
    if (on) {
        if (ap)
            airplay_screen_back_cancel(ap);   /* one still trying from the last mirroring session */
        if (!ap || !airplay_screen_active(ap)) {
            LOGI(TAG, "mirroring session up (CarPlay main screen not active)");
            return;
        }
        if (airplay_take_screen(ap, true, "Screen mirroring") != 0)
            return;
        int waited = 0;
        while (waited < 350 && !g_stop && !g_closed && airplay_screen_active(ap)) {
            struct timespec ts = {0, 10 * 1000 * 1000L};
            nanosleep(&ts, NULL);
            waited += 10;
        }
        LOGI(TAG, "mirroring session up: CarPlay main screen %s after %d ms",
             airplay_screen_active(ap) ? "still open" : "released", waited);
    } else if (ap && !g_stop && !g_closed) {
        if (!g_screen_visible) {
            pthread_mutex_lock(&g_lock);
            g_mirror_end_ms = mono_ms();
            pthread_mutex_unlock(&g_lock);
            LOGI(TAG, "mirroring session ended while display hidden: Main Screen kept taken");
            wake_worker();
            return;
        }
        (void)airplay_screen_back(ap);
        g_want_key_frame = 1;
        wake_worker();
    }
}

/* Starts the mirroring receiver and fills its two Bonjour services. Returns the number of services (0: none). */
static int mirror_start(struct session *s, const struct airplay_config *ac, struct cp_mdns_extra extra[2])
{
    static const struct ap_mirror_callbacks mcb = {
        .session = on_mirror_session,
        .stream = on_mirror_stream,
        .video_config = on_mirror_config,
        .video_frame = on_mirror_frame,
        .video_wanted = on_mirror_wanted,
        .audio_open = on_mirror_audio_open,
        .audio_packet = on_mirror_audio_packet,
        .audio_close = on_mirror_audio_close,
    };
    struct ap_mirror_config mc;
    char name[64];
    snprintf(name, sizeof(name), "%s Mirror", car_name());
    memset(&mc, 0, sizeof(mc));
    mc.name = name;
    mc.storage_dir = CPL_STATE_DIR;
    mc.listen_address = ac->listen_address;
    /* Offer a square 1040x1040 box (above iOS's 720p floor) so 19.5:9 phones fit to 1040x480 in landscape
     * and 480x1040 in portrait (which the DSP rotates 90 deg CCW to 1040x480), filling full 480px height. */
    mc.width_px = ac->width_px >= 1040 ? 1040 : ac->width_px;
    mc.height_px = 1040;
    mc.max_fps = ac->max_fps;
    g_mirror_live = 0;
    g_mirror_ready = 0;
    g_mirror = ap_mirror_start(&mc, &mcb, s);
    if (!g_mirror) {
        LOGE(TAG, "[cicplay.mirror.start] the screen mirroring receiver did not start");
        return 0;
    }
    memset(extra, 0, 2 * sizeof(extra[0]));
    snprintf(extra[0].service, sizeof(extra[0].service), "_airplay");
    snprintf(extra[0].instance, sizeof(extra[0].instance), "%s", ap_mirror_name(g_mirror));
    extra[0].port = (uint16_t)ap_mirror_port(g_mirror);
    extra[0].txt_len = (uint16_t)ap_mirror_txt_airplay(g_mirror, extra[0].txt, sizeof(extra[0].txt));
    snprintf(extra[1].service, sizeof(extra[1].service), "_raop");
    snprintf(extra[1].instance, sizeof(extra[1].instance), "%s", ap_mirror_raop_name(g_mirror));
    extra[1].port = extra[0].port;
    extra[1].txt_len = (uint16_t)ap_mirror_txt_raop(g_mirror, extra[1].txt, sizeof(extra[1].txt));
    LOGI(TAG, "screen mirroring receiver \"%s\" beside CarPlay (port %d)", name,
         ap_mirror_port(g_mirror));
    return 2;
}

static void mirror_stop(void)
{
    struct ap_mirror *m = g_mirror;
    g_mirror = NULL;
    ap_mirror_stop(m);
    g_mirror_live = 0;
    g_mirror_ready = 0;
    pthread_mutex_lock(&g_video_lock);
    gop_clear();
    free(g_gop);
    g_gop = NULL;
    g_gop_cap = 0;
    pthread_mutex_unlock(&g_video_lock);
}

static int audio_index(int type)
{
    int i = type - AIRPLAY_STREAM_MAIN_AUDIO;
    return i >= 0 && i < AUDIO_SLOTS ? i : -1;
}

/* Voice output (FABSDS, FABNavi) or the media output (the DRA300's decoder 3): every alt
 * audio stream (101: prompts, alerts; FABNavi under 0x58, see voice_qnx.c) and main
 * audio (100, FABSDS under 0x31) unless it carries media ("media",
 * "compatibility"), which goes to the media output (LPCM 48 kHz). Main high
 * audio 102 and buffered main audio 103 always go to the media output (LPCM or
 * AAC-LC; offer_codecs says when AAC-LC is offered). */
static int is_voice(int type, const char *audio_type)
{
    if (type == AIRPLAY_STREAM_ALT_AUDIO)
        return 1;
    if (type != AIRPLAY_STREAM_MAIN_AUDIO)
        return 0;
    return !audio_type || (strcmp(audio_type, "media") != 0 && strcmp(audio_type, "compatibility") != 0);
}

/* voice_qnx.h's codec; 0: none of its. */
static int voice_codec(const struct airplay_audio_format *fmt)
{
    return fmt->codec == AIRPLAY_AUDIO_LPCM ? VOICE_LPCM : fmt->codec == AIRPLAY_AUDIO_OPUS ? VOICE_OPUS : 0;
}

static void on_audio_open(void *user, int type, const struct airplay_audio_format *fmt)
{
    struct session *s = user;
    int i = audio_index(type);
    if (i < 0)
        return;
    pthread_mutex_lock(&g_audio_lock);
    struct audio_slot *a = &s->slots[i];
    a->open = 1;
    a->codec = fmt->codec == AIRPLAY_AUDIO_AAC_LC ? AUDIO_AAC_LC :
               fmt->codec == AIRPLAY_AUDIO_OPUS ? AUDIO_OPUS : AUDIO_LPCM;
    a->rate = fmt->sample_rate;
    a->channels = fmt->channels;
    snprintf(a->label, sizeof(a->label), "stream %d %s", type, fmt->audio_type ? fmt->audio_type : "?");
    voice_stream_close(a->vs);     /* a SETUP without TEARDOWN: the old one plays out */
    a->vs = NULL;
    a->voice = is_voice(type, fmt->audio_type);
    if (type == AIRPLAY_STREAM_MAIN_HIGH_AUDIO || type == AIRPLAY_STREAM_MAIN_BUFFERED_AUDIO)
        g_media_open = 1;
    if (type == AIRPLAY_STREAM_MAIN_AUDIO) {
        g_telephony_open = fmt->audio_type && strcmp(fmt->audio_type, "telephony") == 0;
        g_alert_open = fmt->audio_type && strcmp(fmt->audio_type, "alert") == 0;
    }
    if (a->voice)
        a->vs = voice_stream_open(type, fmt->audio_type, voice_codec(fmt), fmt->sample_rate, fmt->channels);
    media_open_stream(s, i);       /* closes the DSP stream of a voice slot */
    pthread_mutex_unlock(&g_audio_lock);
}

static void on_audio_packet(void *user, int type, const uint8_t *data, size_t len,
                            uint32_t rtp_timestamp, uint16_t sequence)
{
    struct session *s = user;
    int i = audio_index(type);
    struct voice_stream *vs;
    (void)rtp_timestamp; (void)sequence;
    if (i < 0)
        return;
    pthread_mutex_lock(&g_audio_lock);
    vs = s->slots[i].voice ? s->slots[i].vs : NULL;
    if (s->audio_streams[i])
        audio_stream_packet(s->audio_streams[i], data, len);
    pthread_mutex_unlock(&g_audio_lock);
    /* Outside g_audio_lock (resampling and Opus take a while). Safe: audio_close, the only
     * place vs is closed, runs after this stream's receive thread has ended. */
    if (vs)
        voice_stream_packet(vs, data, len);
}

/* Packets of an AAC-LC (102) or Opus (100, 101) stream that will not come: same thread as on_audio_packet. */
static void on_audio_lost(void *user, int type, unsigned count)
{
    struct session *s = user;
    int i = audio_index(type);
    struct voice_stream *vs;
    if (i < 0)
        return;
    pthread_mutex_lock(&g_audio_lock);
    vs = s->slots[i].voice ? s->slots[i].vs : NULL;
    audio_dsp_lost(s->audio_streams[i], count);
    pthread_mutex_unlock(&g_audio_lock);
    voice_stream_lost(vs, count);  /* outside the lock, as in on_audio_packet */
}

/* A UDP stream's receive thread (ap_audio.c), before each packet is decrypted. A media slot
 * (100 "media"/"compatibility", 102) only feeds audio_streams[i], which exist only while the
 * route is ours (media_close): without the route its packets are dropped undecrypted (LPCM media
 * was ~7 % of the SH4 for the decrypt alone). A voice slot goes to
 * FABSDS route or not, so it is wanted whenever its voice output took it. No lock on this hot
 * path: .voice and .vs are set in on_audio_open before this stream's thread starts and cleared in
 * on_audio_close after it ended (a repeated SETUP closes the old stream first, ap_session.c),
 * and g_route_on is read as on_video_wanted reads it. */
static int on_audio_wanted(void *user, int stream_type)
{
    struct session *s = user;
    int i = audio_index(stream_type);
    if (i < 0)
        return 0;                  /* on_audio_packet drops it too */
    if (s->slots[i].voice)
        return s->slots[i].vs != NULL;
    return g_route_on;
}

/* Buffered audio (103): the phone paused, flushed or seeked. What the DSP
 * ring still holds of it is dropped (audio_dsp_flush). Control or closing
 * thread of the stream. */
static void on_audio_flush(void *user, int type)
{
    struct session *s = user;
    int i = audio_index(type);
    if (i < 0)
        return;
    pthread_mutex_lock(&g_audio_lock);
    audio_dsp_flush(s->audio_streams[i]);
    pthread_mutex_unlock(&g_audio_lock);
}

static void on_audio_close(void *user, int type)
{
    struct session *s = user;
    int i = audio_index(type);
    if (i < 0)
        return;
    pthread_mutex_lock(&g_audio_lock);
    s->slots[i].open = 0;
    if (type == AIRPLAY_STREAM_MAIN_HIGH_AUDIO || type == AIRPLAY_STREAM_MAIN_BUFFERED_AUDIO)
        g_media_open = 0;
    if (type == AIRPLAY_STREAM_MAIN_AUDIO) {
        g_telephony_open = 0;
        g_alert_open = 0;
    }
    voice_stream_close(s->slots[i].vs);   /* what is queued still plays */
    s->slots[i].vs = NULL;
    s->slots[i].voice = 0;
    audio_stream_close(s->audio_streams[i]);
    s->audio_streams[i] = NULL;
    pthread_mutex_unlock(&g_audio_lock);
}

/* Capture thread (voice_qnx.c): one microphone packet to the phone. */
static int mic_sink(const uint8_t *payload, size_t len, int samples)
{
    int rc = -1;
    pthread_mutex_lock(&g_lock);
    if (g_airplay)
        rc = airplay_mic_send(g_airplay, payload, len, samples);
    pthread_mutex_unlock(&g_lock);
    return rc;
}

/* Control thread: the phone opened the uplink of a telephony or Siri stream
 * (ap_audio.c setup_mic), in that stream's format. Returns at once. */
static void on_mic_open(void *user, const struct airplay_audio_format *fmt)
{
    (void)user;
    if (!voice_codec(fmt)) {
        LOGW(TAG, "microphone in AAC not sent: no encoder (ap_info does not offer it)");
        return;
    }
    voice_mic_open(voice_codec(fmt), fmt->sample_rate, fmt->channels,
                   fmt->audio_type && strcmp(fmt->audio_type, "telephony") == 0, mic_sink);
}

static void on_mic_close(void *user)
{
    (void)user;
    voice_mic_close();
}

static void on_iap_tunnel(void *user, struct cp_stream *stream)
{
    struct iap2_client *iap;
    int wl;
    (void)user;
    pthread_mutex_lock(&g_lock);
    wl = g_wireless_mode;
    iap = g_iap2;
    pthread_mutex_unlock(&g_lock);
    if (wl && iap) {
        if (iap2_attach_tunnel(iap, stream) != 0) {
            LOGW(TAG, "iap2_attach_tunnel failed: closing tunnel stream");
            stream->close(stream);
        }
        return;
    }
    /* Wired iAP2 stays on USB; the tunnel is a wireless-only path. */
    stream->close(stream);
}

static void drop_bt_clear(void);
static void on_session_state(void *user, enum airplay_state state)
{
    static const char *const names[] = {CPL_MSG_STATE_WAITING, CPL_MSG_STATE_CONNECTED,
                                        CPL_MSG_STATE_VERIFIED, CPL_MSG_STATE_SETTING_UP,
                                        CPL_MSG_STATE_RUNNING, CPL_MSG_STATE_DISCONNECTED};
    (void)user;
    g_state = state;
    if (state == AIRPLAY_STATE_LISTENING || state == AIRPLAY_STATE_DISCONNECTED)
        drop_bt_clear();
    if (state != AIRPLAY_STATE_LISTENING) {
        g_start_sent_ms = 0;   /* the phone came: no connect timeout while it stays */
        g_phone_came = 1;
    } else if (g_phone_came) {
        g_start_sent_ms = mono_ms();   /* it left: it has AIRPLAY_CONNECT_MS to come back */
        LOGI(TAG, "the iPhone left AirPlay: the session ends unless it connects again within %d s",
             AIRPLAY_CONNECT_MS / 1000);
    }
    if (state != AIRPLAY_STATE_ACTIVE)
        g_video_ready = 0;
    if (state == AIRPLAY_STATE_DISCONNECTED) {
        g_call_mode = 0;
        g_telephony_open = 0;
        g_alert_open = 0;
    }
    status(names[state]);
}

static void on_phone_call(void *user, bool active)
{
    int v = active ? 1 : 0;
    (void)user;
    if (v != g_call_mode) {
        g_call_mode = v;
        LOGI(TAG, "phone call mode -> %d", v);
    }
}

static int mac_bytes(const char *s, uint8_t out[6]);
/* The phone asked to be taken off the car's Bluetooth: g_drop_n counts the sessions in which it did, g_drop_on: in this one.
 * BMW's own Bluetooth is CPPlugin's (plugin/bmw_bt.h). Under g_lock. */
static uint8_t g_drop_bt[6];
static int g_drop_n, g_drop_on;
static void drop_bt_clear(void)
{
    pthread_mutex_lock(&g_lock);
    g_drop_on = 0;
    pthread_mutex_unlock(&g_lock);
}
int cicplay_drop_bt(unsigned char *mac)
{
    int n;
    pthread_mutex_lock(&g_lock);
    n = g_drop_on ? g_drop_n : 0;
    if (n)
        memcpy(mac, g_drop_bt, 6);
    pthread_mutex_unlock(&g_lock);
    return n;
}
static void drop_bt_note(const char *params)
{
    const char *id = params ? strstr(params, "deviceID=\"") : NULL;
    uint8_t mac[6];
    if (!id || mac_bytes(id + 10, mac) != 0)
        return;
    pthread_mutex_lock(&g_lock);
    memcpy(g_drop_bt, mac, 6);
    if (!g_drop_on)
        g_drop_n++;
    g_drop_on = 1;
    pthread_mutex_unlock(&g_lock);
}

static void on_command(void *user, const char *type, const char *params)
{
    (void)user;
    if (type && strcmp(type, "disableBluetooth") == 0)
        LOGI(TAG, "phone command \"%s\" (its Bluetooth address not logged)", type);   /* params hold the address */
    else
        LOGI(TAG, "phone command \"%s\" %s", type, params ? params : "");
    if (type && strcmp(type, "requestUI") == 0) {
        pthread_mutex_lock(&g_lock);
        g_request_ui = 1;
        pthread_mutex_unlock(&g_lock);
        LOGI(TAG, "phone requested car UI (OEM exit icon)");
    } else if (type && strcmp(type, "disableBluetooth") == 0) {
        LOGI(TAG, "phone sent disableBluetooth: dropping BT bootstrap link");
        drop_bt_note(params);
        g_bt_drop_req = 1;
        wake_worker();
    }
}

static void on_teardown_all(void *user)
{
    (void)user;
    pthread_mutex_lock(&g_lock);
    if (g_wireless_mode && g_wireless && g_bt_peer[0])
        cp_wireless_mark_manual_disconnect(g_wireless, g_bt_peer);
    pthread_mutex_unlock(&g_lock);
    LOGI(TAG, "phone sent TEARDOWN (all streams)");
}

/* ---------------- iAP2 callbacks ---------------- */

static void on_iap2_stage(void *user, enum iap2_link link, enum iap2_stage stage)
{
    (void)user;
    LOGI(TAG, "iap2[%d]: %s", (int)link, iap2_stage_name(stage));
    if (stage == IAP2_STAGE_CARPLAY_START_SENT && !g_start_sent_ms)
        g_start_sent_ms = mono_ms();
    if (link == IAP2_LINK_TUNNEL && stage == IAP2_STAGE_SUBSCRIBED) {
        LOGI(TAG, "wireless iAP2 tunnel subscribed: dropping BT bootstrap link");
        g_bt_drop_req = 1;
        wake_worker();
    }
}

/* CarPlay's next turn (under g_lock). Only logged so far: nothing on the car side takes it yet. */
static struct guidance g_guidance;
static int g_lanes_logged = -1;    /* lane count << 16 | recommended lanes, -1 = none yet */
static int g_guidance_logged = -1; /* what the last line was about: index << 8 | type, -1 = no guidance */
static long long g_distance_logged_ms;  /* the distance trace: one line every 10 s while guiding */

/* The song's title for the cluster's track list. Updates carry only what changed. Never logged: logs get shared. */
static char g_title[128];
static int g_title_serial;

static void np_message(const uint8_t *body, size_t len);
static void rg_clear(void);
static void rg_update(uint16_t id, const uint8_t *body, size_t len);

static void now_playing_message(const uint8_t *body, size_t len)
{
    struct iap2_param group, p;
    size_t n;
    if (iap2_param_find(body, len, 0, &group) != 1 || iap2_param_find(group.data, group.len, 1, &p) != 1)
        return;
    /* A long title is cut at a whole UTF-8 character. */
    for (n = 0; n < p.len && p.data[n]; n++)
        ;
    if (n >= sizeof(g_title))
        for (n = sizeof(g_title) - 1; n > 0 && (p.data[n] & 0xc0) == 0x80; n--)
            ;
    pthread_mutex_lock(&g_lock);
    if (strlen(g_title) != n || memcmp(g_title, p.data, n) != 0) {
        memcpy(g_title, p.data, n);
        g_title[n] = 0;
        g_title_serial++;
    }
    pthread_mutex_unlock(&g_lock);
}

static pthread_mutex_t g_np_lock;   /* defined below, with the now-playing data */

/* ---- the phone's recent calls (calls-list.on): the steering-wheel list shows them after the phone button, a push calls ---- */
enum { RC_MAX = 20, RC_CALLS_MS = 30000 };
struct rc_entry {
    char name[64], number[40];
    int type;                       /* 1 incoming, 2 outgoing, 3 missed, 0 not told */
};
static struct rc_entry g_rc[RC_MAX];  /* g_np_lock */
static int g_rc_n, g_rc_logged;
static long long g_calls_ms;          /* the list shows the calls until this; g_np_lock */

/* One entry: a group with the number (1) or the name (2). 1 if it was one. */
static int rc_entry_of(const uint8_t *data, size_t len, struct rc_entry *e)
{
    size_t off = 0;
    struct iap2_param p;
    uint8_t u8;
    memset(e, 0, sizeof(*e));
    if (iap2_params_validate(data, len) != 0)
        return 0;
    while (iap2_param_next(data, len, &off, &p) == 1) {
        if (p.id == 1)
            iap2_param_string(&p, e->number, sizeof(e->number));
        else if (p.id == 2)
            iap2_param_string(&p, e->name, sizeof(e->name));
        else if (p.id == 6 && iap2_param_u8(&p, &u8) == 0)
            e->type = u8;
    }
    return e->number[0] || e->name[0];
}
/* Its layout for the log: the ids and lengths, never the text. */
static unsigned rc_layout(char *t, unsigned cap, unsigned n, const uint8_t *data, size_t len, int depth)
{
    size_t off = 0;
    struct iap2_param p;
    int shown = 0;
    while (n + 24 < cap && iap2_param_next(data, len, &off, &p) == 1) {
        if (shown++ >= 12) { n += (unsigned)snprintf(t + n, cap - n, " ..."); break; }
        n += (unsigned)snprintf(t + n, cap - n, " %u:%u", (unsigned)p.id, (unsigned)p.len);
        if (depth < 2 && p.len >= 4 && iap2_params_validate(p.data, p.len) == 0 && shown <= 2) {
            n += (unsigned)snprintf(t + n, cap - n, "{");
            n = rc_layout(t, cap, n, p.data, p.len, depth + 1);
            n += (unsigned)snprintf(t + n, cap - n, " }");
        }
    }
    return n;
}
/* 0x4171 ListUpdate. Not known which parameter holds the recents, so every group that reads as an entry, or that holds such
 * groups, counts. */
static void rc_message(const uint8_t *body, size_t len)
{
    struct rc_entry got[RC_MAX], e;
    struct iap2_param p, q;
    size_t off = 0, off2;
    int n = 0;
    char t[400];
    while (n < RC_MAX && iap2_param_next(body, len, &off, &p) == 1) {
        if (rc_entry_of(p.data, p.len, &e)) {
            got[n++] = e;
            continue;
        }
        if (iap2_params_validate(p.data, p.len) != 0)
            continue;
        off2 = 0;
        while (n < RC_MAX && iap2_param_next(p.data, p.len, &off2, &q) == 1)
            if (rc_entry_of(q.data, q.len, &e))
                got[n++] = e;
    }
    if (g_rc_logged < 6) {
        unsigned k = (unsigned)snprintf(t, sizeof t, "recent calls: list update %u bytes, layout", (unsigned)len);
        rc_layout(t, sizeof t, k, body, len, 0);
        LOGI(TAG, "%s", t);
        g_rc_logged++;
    }
    if (!n && g_rc_n)       /* a message without entries (counts, favourites): the list stays */
        return;
    pthread_mutex_lock(&g_np_lock);
    memcpy(g_rc, got, sizeof(got[0]) * (size_t)n);
    g_rc_n = n;
    pthread_mutex_unlock(&g_np_lock);
    {
        int missed = 0, i, named = 0;
        for (i = 0; i < n; i++) {
            missed += got[i].type == 3;
            named += got[i].name[0] != 0;
        }
        LOGI(TAG, "recent calls: %d entries (%d with a name, %d missed)", n, named, missed);
    }
}
/* An incoming call (CallStateUpdate 0x4155: 1 DisplayName, 0 RemoteID, 2 Status 2 = ringing, 3 Direction 1 = incoming):
 * the wheel list shows the caller, "Accept" and "Decline" while it rings (car test 22: BMW shows no prompt with CarPlay).
 * The name is never logged. g_np_lock. */
static char g_ring_name[64];
static long long g_ring_ms;           /* rings until this (a missed update ends it after 60 s) */
/* 2027.1.39: a call that is on (Status 1 sending, 3 connecting, 4 active, 5 held; car test 41: a call from the recent
 * calls showed the song): the wheel list shows the caller, "Dialing number..." then the call's time, and "End call", as BMW's
 * own phone does (owner, 2027.1.40). g_np_lock. */
static char g_call_name[64];
static int g_call_status;             /* 0: none */
static long long g_call_start_ms;     /* when it became active (4), else 0 */
static long long g_call_quiet_ms;     /* since when no telephony audio is open (a missed end), else 0 */
static volatile int g_ring_iap2;      /* 2027.1.40: iAP2 says an incoming call rings (the steering-wheel phone button answers) */
static void ring_message(const uint8_t *body, size_t len)
{
    struct iap2_param p;
    size_t off = 0;
    int status = -1, dir = 0;
    char name[64] = "", id[64] = "";
    while (iap2_param_next(body, len, &off, &p) == 1) {
        if ((p.id == 0 || p.id == 1) && p.len) {
            char *to = p.id ? name : id;
            size_t n = p.len < 63 ? p.len : 63;
            memcpy(to, p.data, n);
            to[n] = 0;
        } else if (p.id == 2 && p.len >= 1)
            status = p.data[0];
        else if (p.id == 3 && p.len >= 1)
            dir = p.data[0];
    }
    if (status < 0)
        return;
    pthread_mutex_lock(&g_np_lock);
    if (status == 2 && dir != 2) {
        snprintf(g_ring_name, sizeof g_ring_name, "%s", name[0] ? name : id[0] ? id : "Incoming call");
        g_ring_ms = mono_ms() + 60000;
    } else
        g_ring_ms = 0;
    g_ring_iap2 = status == 2 && dir != 2;
    if (status == 1 || status == 3 || status == 4 || status == 5) {
        if (!g_call_status || name[0] || id[0])
            snprintf(g_call_name, sizeof g_call_name, "%s", name[0] ? name : id[0] ? id : g_ring_name[0] ? g_ring_name : "Call");
        if (status == 4 && !g_call_start_ms)
            g_call_start_ms = mono_ms();
        g_call_status = status;
        g_call_quiet_ms = 0;
    } else if (status != 2) {
        g_call_status = 0;
        g_call_start_ms = 0;
    }
    pthread_mutex_unlock(&g_np_lock);
    LOGI(TAG, "call: status %d direction %d%s", status, dir, status == 2 && dir != 2 ? " -> the wheel list offers Accept / Decline" : "");
}
static int ring_shown(void)         /* g_np_lock */
{
    return g_ring_ms && mono_ms() < g_ring_ms;
}
/* Plugin thread: the caller's name (or number) while it rings, for the list's top line; 1 if it rings. Never logged. */
int cicplay_ring_name(char *out, int cap)
{
    int r;
    pthread_mutex_lock(&g_np_lock);
    r = ring_shown();
    snprintf(out, cap > 0 ? (size_t)cap : 0, "%s", r ? g_ring_name : "");
    pthread_mutex_unlock(&g_np_lock);
    return r;
}
/* A call is on (not ringing): its caller, time and "Hang up" in the wheel list. A call whose end was missed goes after 10 s
 * without telephony audio. g_np_lock. */
static int call_shown(void)
{
    if (!g_call_status || ring_shown())
        return 0;
    if (g_telephony_open)
        g_call_quiet_ms = 0;
    else if (!g_call_quiet_ms)
        g_call_quiet_ms = mono_ms();
    else if (mono_ms() - g_call_quiet_ms > 10000) {
        g_call_status = 0;
        g_call_start_ms = 0;
        return 0;
    }
    return 1;
}
/* Plugin thread: 1 while an incoming call is offered in the wheel list, 2 while a call is on (caller, time, Hang up). */
int cicplay_ringing(void)
{
    int r;
    pthread_mutex_lock(&g_np_lock);
    r = ring_shown() ? 1 : call_shown() ? 2 : 0;
    pthread_mutex_unlock(&g_np_lock);
    return r;
}
static volatile int g_calls_wanted; /* calls-list.on is there, as last read */
static int calls_shown(void)        /* g_np_lock */
{
    return g_rc_n > 0 && g_calls_ms && mono_ms() < g_calls_ms;
}
/* Plugin thread: 1 the wheel list shows the recent calls for a while (again: longer), 0 the songs again, -1 only asks.
 * Returns how many. */
/* 1: the session that runs is over Wi-Fi. */
int cicplay_is_wireless(void)
{
    int w;
    pthread_mutex_lock(&g_lock);
    w = g_wireless_mode;
    pthread_mutex_unlock(&g_lock);
    return w;
}
int cicplay_calls(int on)
{
    int n;
    pthread_mutex_lock(&g_np_lock);
    n = iap2_recents == 2 && g_calls_wanted ? g_rc_n : 0;
    if (on >= 0)
        g_calls_ms = on && n ? mono_ms() + RC_CALLS_MS : 0;
    pthread_mutex_unlock(&g_np_lock);
    return n;
}

static void on_iap2_message(void *user, enum iap2_link link, uint16_t id, const uint8_t *body, size_t len)
{
    struct guidance_view v;
    struct guidance_lane lanes[GUIDANCE_LANES];
    int shown, what, log, trace, n, i, lane_what, lane_log;
    (void)user;
    /* The Bluetooth link only starts a wireless session; the tunnel subscribes again and takes over. */
    if (link == IAP2_LINK_BLUETOOTH)
        return;
    if (id == IAP2_MSG_LIST_UPDATE) {
        rc_message(body, len);
        return;
    }
    if (id == IAP2_MSG_CALL_STATE_UPDATE) {
        ring_message(body, len);
        return;
    }
    if (id == 0x5201 || id == 0x5202)
        rg_update(id, body, len);           /* also for the cluster arrows (PR 36, cicplay_guidance) */
    if (id == 0x5201 && g_nav_probe)
        nav_probe(body, len);
    if (id == IAP2_MSG_NOW_PLAYING_UPDATE) {
        now_playing_message(body, len);
        np_message(body, len);
        return;
    }
    pthread_mutex_lock(&g_lock);
    if (!guidance_message(&g_guidance, id, body, len, mono_ms())) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    shown = guidance_current(&g_guidance, mono_ms(), &v);
    what = shown ? (v.index << 8) | v.apple_type : -1;
    log = what != g_guidance_logged;
    g_guidance_logged = what;
    trace = shown && !log && mono_ms() - g_distance_logged_ms >= 10000;
    if (log || trace)
        g_distance_logged_ms = mono_ms();
    n = guidance_lanes(&g_guidance, mono_ms(), lanes);
    lane_what = n << 16;
    for (i = 0; i < n; i++)
        lane_what |= lanes[i].recommended << i;
    lane_log = id == IAP2_MSG_LANE_GUIDANCE_UPDATE && lane_what != g_lanes_logged;
    if (lane_log)
        g_lanes_logged = lane_what;
    pthread_mutex_unlock(&g_lock);
    /* One line per maneuver, and no road names: people attach these logs to issues. */
    if (log && shown)
        LOGI(TAG, "guidance: maneuver %d: %s (type %d, exit %d) in %u m%s, phone shows '%s' units %d, road name %s",
             v.index, guidance_turn_name(v.turn), v.apple_type, v.roundabout_exit, (unsigned)v.distance_m,
             v.distance_fresh ? "" : " (old)", v.distance_text, v.distance_units, v.road[0] ? "yes" : "no");
    else if (trace)
        LOGI(TAG, "guidance: %u m%s, phone shows '%s' units %d", (unsigned)v.distance_m,
             v.distance_fresh ? "" : " (old)", v.distance_text, v.distance_units);
    else if (log)
        LOGI(TAG, "guidance: none");
    if (lane_log)
        LOGI(TAG, "guidance: %d lanes, recommended mask 0x%x", n, (unsigned)lane_what & 0xffff);
}

static void guidance_reset(void)
{
    pthread_mutex_lock(&g_lock);
    guidance_init(&g_guidance);
    g_lanes_logged = -1;
    g_guidance_logged = -1;
    g_title[0] = 0;
    g_title_serial++;
    pthread_mutex_unlock(&g_lock);
}

static void on_iap2_closed(void *user, enum iap2_link link, enum iap2_close_reason reason,
                           const char *detail)
{
    (void)user;
    LOGI(TAG, "iap2[%d] closed: %s (%s)", (int)link, iap2_close_reason_name(reason), detail);
    if (link != IAP2_LINK_BLUETOOTH)
        guidance_reset();
    rg_clear();
    if (link == IAP2_LINK_USB) {
        pthread_mutex_lock(&g_lock);
        snprintf(g_result, sizeof(g_result), "%s", CPL_MSG_RESULT_IAP2_ENDED); /* the reason: logged above */
        pthread_mutex_unlock(&g_lock);
        g_closed = 1;
    }
}

/* The track the phone plays, for the instrument cluster (cicplay_now_playing). The phone sends only what changed. */
static pthread_mutex_t g_np_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_np_title[128], g_np_artist[128], g_np_album[128];
static struct np_queue g_npq;                    /* g_np_lock */
static struct np_history g_nph;                  /* g_np_lock: the songs heard, where the app tells no queue */
static unsigned g_np_number;                     /* goes up with every change, 0 only before the first */
static struct { int tries, total; int32_t count; long at; } g_npask;

static void np_jump_forget(void);
static void np_clear(void)
{
    pthread_mutex_lock(&g_np_lock);
    if (g_np_title[0] || g_np_artist[0])
        g_np_number++;
    g_np_title[0] = g_np_artist[0] = g_np_album[0] = '\0';
    npq_clear(&g_npq);
    nph_clear(&g_nph);
    memset(&g_npask, 0, sizeof(g_npask));
    np_jump_forget();
    pthread_mutex_unlock(&g_np_lock);
}

/* A station that an autoplay track began: for as long as it plays, the phone says entry 0 of 0, however often it is asked. It
 * does play on in the order of the list that track was picked from (all 10 of 10 in the car, 17 Dec 2026), so that list stays:
 * NP_LIST, *from what plays. Past its end, or if the phone does not go to its entries: NP_STEPS, the track before, this one,
 * the next one. 0: no such station. g_np_lock. */
enum { NP_LIST = 1, NP_STEPS = 2 };
static struct {
    int on, refused;                             /* refused: the phone did not go where it was asked to, this session */
    long until;
    char from[NPQ_TITLE], to[NPQ_TITLE];
} g_npj;
static void np_jump_forget(void) { memset(&g_npj, 0, sizeof(g_npj)); }
static int np_station(int *from)
{
    *from = -1;
    if (!g_npq.radio || g_npq.count >= 2 || !g_np_title[0])
        return 0;
    *from = npq_old(&g_npq, g_np_title);
    return *from >= 0 && *from + 1 < g_npq.old_n && !g_npj.refused ? NP_LIST : NP_STEPS;
}
/* Input thread: entry i of that list was picked. What to do: 1 next, -1 previous, 2 ask for the entry, 0 nothing. */
static int np_pick(int i, long now)
{
    int from, way = np_station(&from);
    if (way == NP_STEPS)
        return i > 1 ? 1 : i < 1 ? -1 : 0;
    if (i == from || i < 0 || i >= g_npq.old_n)
        return 0;
    if (i == from + 1)
        return 1;
    g_npj.on = 1;
    g_npj.until = now + 3000;
    npq_copy(g_npj.from, (const uint8_t *)g_np_title, strlen(g_np_title), NPQ_TITLE);
    memcpy(g_npj.to, g_npq.old[i], NPQ_TITLE);
    return 2;
}
/* Worker: did it go there? 0 not known yet or nothing asked, 1 yes, -1 no (then NP_STEPS from now on). */
static int np_jumped(long now)
{
    char t[NPQ_TITLE];
    int rc = 0;
    pthread_mutex_lock(&g_np_lock);
    if (g_npj.on) {
        npq_copy(t, (const uint8_t *)g_np_title, strlen(g_np_title), sizeof(t));
        if (strcmp(t, g_npj.to) == 0)
            rc = 1;
        else if ((t[0] && strcmp(t, g_npj.from) != 0) || now >= g_npj.until)
            rc = -1;
        if (rc)
            g_npj.on = 0;
        if (rc < 0)
            g_npj.refused = 1;
    }
    pthread_mutex_unlock(&g_np_lock);
    return rc;
}
/* Worker: what to ask the phone for now. 1 the queue once more, 2 that after a stop; 0 nothing. The phone says
 * for a while after a new album begins that there is no list; a new request gets an answer at once (17 Dec 2026). */
static int np_ask_due(long now)
{
    struct np_queue *q = &g_npq;
    int due = 0;
    pthread_mutex_lock(&g_np_lock);
    if (g_npask.total < 40 && q->count > 1 && !q->radio && !q->listed) {
        if (q->count != g_npask.count) {
            g_npask.count = q->count;
            g_npask.tries = 0;
            g_npask.at = now + 2500;
        } else if (g_npask.tries < 3 && now >= g_npask.at) {
            g_npask.tries++;
            g_npask.total++;
            g_npask.at = now + (3000L << g_npask.tries);
            due = g_npask.tries == 3 ? 2 : 1;
        }
    }
    pthread_mutex_unlock(&g_np_lock);
    return due;
}

/* 1: the text is in the list and differs from to (which then has it). Longer texts are cut. */
static int np_take(const struct iap2_param *item, uint16_t id, char *to, size_t cap)
{
    struct iap2_param p;
    size_t n;
    if (iap2_param_find(item->data, item->len, id, &p) != 1)
        return 0;
    for (n = 0; n < p.len && n + 1 < cap && p.data[n]; n++)
        ;
    if (strlen(to) == n && memcmp(to, p.data, n) == 0)
        return 0;
    memcpy(to, p.data, n);
    to[n] = '\0';
    return 1;
}

static void np_update(const uint8_t *body, size_t len)
{
    struct iap2_param item, play;
    int changed, has_item;
    if (!body)
        return;
    has_item = iap2_param_find(body, len, 0, &item) == 1;     /* MediaItemAttributes */
    pthread_mutex_lock(&g_np_lock);
    npq_learn(&g_npq, g_np_title, mono_ms());
    g_np_ms = mono_ms();
    if (iap2_param_find(body, len, 1, &play) == 1) {          /* PlaybackAttributes */
        struct iap2_param st;
        if (iap2_param_find(play.data, play.len, 0, &st) == 1 && st.len == 1)
            g_np_status = st.data[0];                          /* PlaybackStatus */
        npq_playback(&g_npq, play.data, play.len, mono_ms());
    }
    if (!has_item) {
        pthread_mutex_unlock(&g_np_lock);
        return;
    }
    nph_app(&g_nph, g_npq.app);
    changed = np_take(&item, 1, g_np_title, sizeof(g_np_title));
    if (changed) {
        g_npq.changed_ms = mono_ms();
        nph_track(&g_nph, g_np_title);
    }
    changed |= np_take(&item, 12, g_np_artist, sizeof(g_np_artist));
    changed |= np_take(&item, 6, g_np_album, sizeof(g_np_album));
    if (changed)
        g_np_number++;
    if (changed && g_log && iap2_queue_probe)
        LOGI(TAG, "queue: another track, entry %d of %d%s", (int)g_npq.index, (int)g_npq.count, g_npq.radio ? ", a station" : "");
    pthread_mutex_unlock(&g_np_lock);
}

unsigned cicplay_now_playing(char *title, unsigned title_cap, char *artist, unsigned artist_cap,
                             char *album, unsigned album_cap)
{
    unsigned n;
    pthread_mutex_lock(&g_np_lock);
    snprintf(title, title_cap, "%s", g_np_title);
    if (artist)
        snprintf(artist, artist_cap, "%s", g_np_artist);
    if (album)
        snprintf(album, album_cap, "%s", g_np_album);
    n = g_np_number;
    pthread_mutex_unlock(&g_np_lock);
    return n;
}
/* What the cluster's list shows, g_np_lock: NPV_QUEUE the phone's queue, NPV_STATION a station (np_station), NPV_HEARD the
 * songs heard (np_history.h: the app tells no queue, or the phone may not be asked for an entry), 0 nothing. */
enum { NPV_QUEUE = 1, NPV_STATION = 2, NPV_HEARD = 3 };
static int np_view(int *index, int *count)
{
    int from, way;
    *index = g_npq.index;
    *count = g_npq.count;
    if (g_npq.count > 1 && g_npq.index >= 0 && g_npq.index < g_npq.count && g_npq.can_set && iap2_queue_jump == 2)
        return NPV_QUEUE;
    if (iap2_queue_jump == 2 && (way = np_station(&from)) != 0) {
        *index = way == NP_LIST ? from : 1;
        *count = way == NP_LIST ? g_npq.old_n : 3;
        return NPV_STATION;
    }
    return nph_view(&g_nph, g_np_title, index, count) ? NPV_HEARD : 0;
}
/* The queue that track is in. 1: there is one, with a known place in it, and an entry can be gone to. */
int cicplay_queue(struct cpl_queue *q)
{
    int ok;
    pthread_mutex_lock(&g_np_lock);
    if (ring_shown() || call_shown()) {
        /* the caller (picked: nothing), Accept, Decline; in a call (2027.1.41: the cluster shows two rows, car test 43):
         * "Dialing number..." or the time with the caller, End call */
        q->index = -1;
        q->count = ring_shown() ? 3 : 2;
        pthread_mutex_unlock(&g_np_lock);
        return 1;
    }
    if (calls_shown()) {
        q->index = -1;              /* none plays */
        q->count = g_rc_n;
        pthread_mutex_unlock(&g_np_lock);
        return 1;
    }
    npq_learn(&g_npq, g_np_title, mono_ms());
    ok = np_view(&q->index, &q->count) != 0;
    pthread_mutex_unlock(&g_np_lock);
    return ok;
}
/* 1 if entry i's title is known. */
/* The missed calls' mark (calls-mark.txt): 0 "Missed: ", 1 "M: ", 2 none. */
static volatile int g_calls_mark;
static int calls_mark_read(void)
{
    char b[4] = {0};
    int f = open(CPL_CALLS_MARK_TXT, O_RDONLY);
    if (f < 0)
        return 0;
    if (read(f, b, 1) != 1)
        b[0] = '0';
    close(f);
    return b[0] == '1' ? 1 : b[0] == '2' ? 2 : 0;
}
static void calls_settings_tick(void)
{
    int on = access(CPL_CALLS_LIST_ON, F_OK) == 0, mark = calls_mark_read();
    if (on != g_calls_wanted) {
        g_calls_wanted = on;
        LOGI(TAG, "recent calls: switched %s", on ? "on" : "off");
        if (!on) {
            pthread_mutex_lock(&g_np_lock);
            g_calls_ms = 0;            /* the wheel shows the songs again */
            pthread_mutex_unlock(&g_np_lock);
        }
    }
    if (mark != g_calls_mark) {
        g_calls_mark = mark;
        LOGI(TAG, "recent calls: missed mark %d", mark);
    }
}
int cicplay_queue_title(int i, char *title, unsigned cap)
{
    int from, way, index, count;
    title[0] = '\0';
    pthread_mutex_lock(&g_np_lock);
    way = np_station(&from);
    if (ring_shown()) {
        if (i >= 0 && i < 3)
            snprintf(title, cap, "%s", i == 0 ? g_ring_name : i == 1 ? "Accept" : "Decline");
    } else if (call_shown()) {
        if (i == 1)
            snprintf(title, cap, "End call");
        else if (i == 0 && g_call_start_ms) {   /* the time first: a long name is cut at the end, the time never */
            long long s = (mono_ms() - g_call_start_ms) / 1000;
            if (s >= 3600)
                snprintf(title, cap, "%s%d:%02d:%02d  %s", g_call_status == 5 ? "On hold " : "", (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60), g_call_name);
            else
                snprintf(title, cap, "%s%d:%02d  %s", g_call_status == 5 ? "On hold " : "", (int)(s / 60), (int)(s % 60), g_call_name);
        } else if (i == 0)
            snprintf(title, cap, "%s  %s", g_call_status == 5 ? "On hold" : "Dialing...", g_call_name);
    } else if (calls_shown()) {
        if (i >= 0 && i < g_rc_n)
            snprintf(title, cap, "%s%s", g_rc[i].type != 3 || g_calls_mark == 2 ? "" : g_calls_mark == 1 ? "M: " : "Missed: ",
                     g_rc[i].name[0] ? g_rc[i].name : g_rc[i].number);
    } else if (np_view(&index, &count) == NPV_HEARD)
        snprintf(title, cap, "%s", nph_title(&g_nph, i, g_np_title));
    else if (way == NP_STEPS)
        snprintf(title, cap, "%s", i == 0 ? "Previous track" : i == 1 ? g_np_title : i == 2 ? "Next track" : "");
    else if (way == NP_LIST && i >= 0 && i < g_npq.old_n)
        snprintf(title, cap, "%s", g_npq.old[i]);
    else if (i >= 0 && i < NPQ_MAX && i < g_npq.count)
        snprintf(title, cap, "%s", g_npq.title[i]);
    pthread_mutex_unlock(&g_np_lock);
    return title[0] != '\0';
}
int cicplay_call_state(void);

/* Worker: a song heard before was picked; "previous" until it plays (np_history.h). Not while a call or Siri has the phone. */
static void np_walk_back(void)
{
    int press, done;
    pthread_mutex_lock(&g_np_lock);
    press = nph_walk(&g_nph, g_np_title, mono_ms(), &done);
    pthread_mutex_unlock(&g_np_lock);
    if (done)
        LOGI(TAG, "recent list: %s", done > 0 ? "the picked song plays" : "gave up going back");
    if (!press)
        return;
    if (cicplay_call_state() != CPL_CALL_IDLE || voice_busy()) {
        pthread_mutex_lock(&g_np_lock);
        g_nph.walk.on = 0;
        pthread_mutex_unlock(&g_np_lock);
        LOGI(TAG, "recent list: going back stopped, the phone is busy");
        return;
    }
    pthread_mutex_lock(&g_lock);
    if (g_airplay) {
        airplay_button(g_airplay, AIRPLAY_BUTTON_PREVIOUS, 1);
        airplay_button(g_airplay, AIRPLAY_BUTTON_PREVIOUS, 0);
    }
    pthread_mutex_unlock(&g_lock);
    LOGI(TAG, "recent list: previous, press %d", g_nph.walk.presses);
}

/* The phone's playback queue (queue.on), for the track list in the instrument cluster: np_queue.h has the titles; the log
 * says how much of it came, without the titles. */
static void on_queue(int type, const uint8_t *data, size_t len)
{
    int entries = 0, open = 0;
    int32_t i;
    pthread_mutex_lock(&g_np_lock);
    if (type == IAP2_FT_QUEUE_ITEMS && data)
        entries = npq_file(&g_npq, data, len);
    else if (type == IAP2_FT_QUEUE_IDS && data)
        entries = npq_ids(&g_npq, data, len);
    for (i = 0; i < NPQ_MAX && i < g_npq.listed; i++)
        open += !g_npq.title[i][0];
    pthread_mutex_unlock(&g_np_lock);
    LOGI(TAG, "queue: file type %d (%s), %u bytes, %d entries, %d without a title", type,
         type == IAP2_FT_QUEUE_IDS ? "ids only" : "with titles", (unsigned)len, entries, open);
    wake_worker();
}

/* What the phone says about the queue, however late: 2 index, 3 count, 13 an entry may be asked for, 14 list there, 15 its
 * file, 17 its content comes. Not its name or the library's, which holds an id of the phone. */
static void np_log_queue(const uint8_t *body, size_t len)
{
    static unsigned lines;
    struct iap2_param play, p;
    size_t at = 0, n = 0;
    char t[160] = "";
    if (lines >= 400 || iap2_param_find(body, len, 1, &play) != 1)
        return;
    while (iap2_param_next(play.data, play.len, &at, &p) == 1 && n + 40 < sizeof(t)) {
        if ((p.id == 2 || p.id == 3) && p.len == 4)
            n += (size_t)snprintf(t + n, sizeof(t) - n, " %u=%u", p.id, (unsigned)npq_u32(p.data));
        else if (p.id == 13 || p.id == 14 || p.id == 15 || p.id == 17)
            n += (size_t)snprintf(t + n, sizeof(t) - n, " %u=%d", p.id, p.len ? p.data[0] : -1);
    }
    if (n) {
        lines++;
        LOGI(TAG, "queue: phone says%s", t);
    }
}

/* The track and the queue (0x5001), for the cluster's list: from on_iap2_message. */
static void np_message(const uint8_t *body, size_t len)
{
    np_update(body, len);
    if (g_log && body && iap2_queue_probe)
        np_log_queue(body, len);
}

/* ---- music back after a call ----
 * Car test 16: after a call BMW's own Bluetooth phone took, the phone went on playing (0x5001 kept coming) but never
 * opened stream 102 again: its music went to BMW's Bluetooth. A while after a call, if the phone plays and sends no
 * music here, borrow Main Audio for a moment and give it back: the phone then goes on with it on CarPlay. At most
 * twice per call. Worker thread. */
static void music_back_tick(struct airplay_server *airplay)
{
    static int in_call, step, tries;
    static long ended, at;
    long now = mono_ms();
    if (cicplay_call_state() != CPL_CALL_IDLE) {
        in_call = 1; step = 0; tries = 0;
        return;
    }
    if (in_call) {
        in_call = 0; ended = now; step = 1;
        LOGI(TAG, "music after the call: watching for the phone's music (stream 102)");
        return;
    }
    if (!step || g_state != AIRPLAY_STATE_ACTIVE)
        return;
    if (g_media_open) {
        if (step == 1 || step == 3)
            LOGI(TAG, "music after the call: stream 102 is back%s", tries ? " after a borrow" : " by itself");
        step = 0;
        return;
    }
    int playing = g_np_status == 1 && now - g_np_ms < 3000;
    if (step == 1 && now - ended > 4000) {
        if (!playing) {
            if (now - ended > 30000) { LOGI(TAG, "music after the call: the phone does not play, nothing done"); step = 0; }
            return;
        }
        ++tries; at = now; step = 2;
        LOGI(TAG, "music after the call: the phone plays (status %d) but sends no music here: borrow %d", g_np_status, tries);
        airplay_borrow_main_audio(airplay, true, "music back after a call");
    } else if (step == 2 && now - at > 1500) {
        at = now; step = 3;
        airplay_borrow_main_audio(airplay, false, "music back after a call");
    } else if (step == 3 && now - at > 6000) {
        if (tries < 2) { ended = now - 4001; step = 1; }
        else { LOGI(TAG, "music after the call: still no stream 102 after %d borrows, given up", tries); step = 0; }
    }
}

/* ---- route guidance ----
 * 0x5202: one maneuver of the route: 1 its number, 3 its kind, 8 the side of the road (1 left), 11 the way out's angle.
 * 0x5201: 1 the state (0 none, 2 arrived), 10 / 11 / 12 the distance to the next maneuver (m, as text, its unit), 13 the
 * numbers of the next maneuvers. The phone sends a whole route's maneuvers again when it changes. */
#define RG_MANEUVERS 64
struct rg_maneuver { uint8_t known, type, has_angle, left; int16_t angle; };
static pthread_mutex_t g_rg_lock = PTHREAD_MUTEX_INITIALIZER;
static struct rg_maneuver g_rg[RG_MANEUVERS];
static int g_rg_state, g_rg_next = -1, g_rg_unit;
static char g_rg_distance[12];

static void rg_clear(void)
{
    pthread_mutex_lock(&g_rg_lock);
    memset(g_rg, 0, sizeof(g_rg));
    g_rg_state = g_rg_unit = 0;
    g_rg_next = -1;
    g_rg_distance[0] = '\0';
    pthread_mutex_unlock(&g_rg_lock);
}

static void rg_update(uint16_t id, const uint8_t *body, size_t len)
{
    struct iap2_param p;
    uint16_t v;
    uint8_t b;
    if (!body || iap2_params_validate(body, len) != 0)
        return;
    pthread_mutex_lock(&g_rg_lock);
    if (id == 0x5202) {
        if (iap2_param_find(body, len, 1, &p) == 1 && iap2_param_u16(&p, &v) == 0 && v < RG_MANEUVERS) {
            struct rg_maneuver *m = &g_rg[v];
            memset(m, 0, sizeof(*m));
            if (iap2_param_find(body, len, 3, &p) == 1 && iap2_param_u8(&p, &b) == 0) {
                m->type = b;
                m->known = 1;
            }
            if (iap2_param_find(body, len, 8, &p) == 1 && iap2_param_u8(&p, &b) == 0)
                m->left = b == 1;
            if (iap2_param_find(body, len, 11, &p) == 1 && iap2_param_u16(&p, &v) == 0) {
                m->angle = (int16_t)v;
                m->has_angle = 1;
            }
        }
    } else {
        if (iap2_param_find(body, len, 1, &p) == 1 && iap2_param_u8(&p, &b) == 0)
            g_rg_state = b;
        if (iap2_param_find(body, len, 11, &p) == 1 &&
            iap2_param_string(&p, g_rg_distance, sizeof(g_rg_distance)) != 0)
            g_rg_distance[0] = '\0';
        if (iap2_param_find(body, len, 12, &p) == 1 && iap2_param_u8(&p, &b) == 0)
            g_rg_unit = b;
        if (iap2_param_find(body, len, 13, &p) == 1)
            g_rg_next = p.len >= 2 ? (p.data[0] << 8 | p.data[1]) : -1;
        if (g_rg_state == 0) {
            g_rg_next = -1;
            g_rg_distance[0] = '\0';
        }
    }
    pthread_mutex_unlock(&g_rg_lock);
}

int cicplay_guidance(struct cpl_guidance *g)
{
    memset(g, 0, sizeof(*g));
    pthread_mutex_lock(&g_rg_lock);
    if (g_rg_state != 0 && g_rg_state != 2 && g_rg_next >= 0 && g_rg_next < RG_MANEUVERS && g_rg[g_rg_next].known) {
        const struct rg_maneuver *m = &g_rg[g_rg_next];
        g->active = 1;
        g->type = m->type;
        g->has_angle = m->has_angle;
        g->angle = m->angle;
        g->left_hand = m->left;
        g->unit = g_rg_unit;
        snprintf(g->distance, sizeof(g->distance), "%s", g_rg_distance);
    }
    pthread_mutex_unlock(&g_rg_lock);
    return 1;
}

/* CPPlugin (any thread): the lanes of the next maneuver, left to right, as the phone sent them last (0x5204, only with
 * lanes.on). Returns how many (at most max), 0 without guidance or lanes. */
int cicplay_lanes(struct cpl_lane *out, int max)
{
    struct guidance_lane l[GUIDANCE_LANES];
    int n, i;
    pthread_mutex_lock(&g_lock);
    n = guidance_lanes(&g_guidance, mono_ms(), l);
    pthread_mutex_unlock(&g_lock);
    if (n > max)
        n = max;
    for (i = 0; i < n; i++) {
        out[i].recommended = l[i].recommended;
        out[i].angle = l[i].angle;
        out[i].has_highlight = l[i].has_highlight;
        out[i].highlight = l[i].highlight;
    }
    return n < 0 ? 0 : n;
}

/* ---------------- Wireless transport callbacks ---------------- */

static void on_wl_rfcomm_ready(void *user, struct cp_stream *stream, const char *peer_mac)
{
    struct cp_stream *old = NULL;
    (void)user;
    pthread_mutex_lock(&g_lock);
    old = g_pending_bt_stream;
    g_pending_bt_stream = stream;
    snprintf(g_bt_peer, sizeof(g_bt_peer), "%s", peer_mac ? peer_mac : "");
    g_bt_waits_sta = 1;
    pthread_mutex_unlock(&g_lock);
    if (old)
        old->close(old);
    LOGI(TAG, "wireless BT RFCOMM ready");
    status(CPL_MSG_WL_BT_CONNECTED);
    wake_worker();
}

static void on_wl_rfcomm_closed(void *user, const char *peer_mac)
{
    (void)user;
    LOGI(TAG, "wireless BT RFCOMM closed");
    (void)peer_mac;
}

static void on_wl_sta_authorized(void *user, const uint8_t sta_mac[6])
{
    (void)user;
    LOGI(TAG, "wireless STA authorized on 5 GHz AP");
    pthread_mutex_lock(&g_lock);
    if (!g_sta_here || !g_sta_fresh || memcmp(g_sta, sta_mac, 6) != 0)
        g_sta_fresh = g_bt_waits_sta;
    memcpy(g_sta, sta_mac, 6);
    g_sta_here = 1;
    g_bt_waits_sta = 0;
    pthread_mutex_unlock(&g_lock);
    status(CPL_MSG_WL_JOINED);
}

static void on_wl_sta_disconnected(void *user, const uint8_t sta_mac[6], int why)
{
    (void)user;
    LOGI(TAG, "wireless STA disconnected (%s)", ap_sta_gone_text(why));
    pthread_mutex_lock(&g_lock);
    if (memcmp(g_sta, sta_mac, 6) == 0)
        g_sta_here = 0;
    pthread_mutex_unlock(&g_lock);
}

/* Connected to AirPlay, whatever the stage. */
static int on_wl_airplay_came(void *user)
{
    (void)user;
    return g_state != AIRPLAY_STATE_LISTENING && g_state != AIRPLAY_STATE_DISCONNECTED;
}

/* The phone AirPlay runs with, by its Bluetooth address ("": not known). owner is kept while it runs; used: whether it
 * has been noted as the last one used. */
/* "aa:bb:..." to 6 bytes, 0; -1 if it is not an address. */
static int mac_bytes(const char *s, uint8_t out[6])
{
    unsigned b[6];
    if (!s || sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6)
        return -1;
    for (int i = 0; i < 6; i++)
        out[i] = (uint8_t)b[i];
    return 0;
}

static void on_phone_ids(void *user, const char *bluetooth, const char *wifi)
{
    uint8_t bt[6], st[6];
    (void)user;
    int has_bt = mac_bytes(bluetooth, bt) == 0, has_wifi = mac_bytes(wifi, st) == 0;
    pthread_mutex_lock(&g_lock);
    g_said_bt[0] = '\0';
    if (has_bt) /* written as bt_stack writes it, so that the two compare */
        snprintf(g_said_bt, sizeof(g_said_bt), "%02X:%02X:%02X:%02X:%02X:%02X", bt[0], bt[1], bt[2], bt[3], bt[4], bt[5]);
    memcpy(g_said_wifi, st, 6);
    g_said_has_wifi = has_bt && has_wifi;
    pthread_mutex_unlock(&g_lock);
}

static void phones_tick(struct cp_wireless *w, char owner[18], int *used)
{
    char peer[24], said[18], by_wifi[18] = "";
    uint8_t sta[6], said_wifi[6];
    int here, fresh, said_has_wifi;
    if (!on_wl_airplay_came(NULL)) {
        owner[0] = '\0';
        *used = 0;
        pthread_mutex_lock(&g_lock);
        g_said_bt[0] = '\0';
        g_said_has_wifi = 0;
        pthread_mutex_unlock(&g_lock);
        cp_wireless_phones(w, NULL);
        return;
    }
    pthread_mutex_lock(&g_lock);
    snprintf(peer, sizeof(peer), "%s", g_bt_peer);
    snprintf(said, sizeof(said), "%s", g_said_bt);
    memcpy(said_wifi, g_said_wifi, 6);
    said_has_wifi = g_said_has_wifi;
    memcpy(sta, g_sta, 6);
    here = g_sta_here;
    fresh = here && g_sta_fresh && peer[0];
    pthread_mutex_unlock(&g_lock);
    if (said[0] && strcmp(owner, said) != 0) {
        LOGI(TAG, "the phone gave its addresses in AirPlay's SETUP");
        snprintf(owner, 18, "%s", said);
    } else if (!owner[0]) { /* until its SETUP: a guess */
        if (here && !fresh)
            (void)cp_wireless_phone_by_wifi(w, sta, by_wifi);
        snprintf(owner, 18, "%s", by_wifi[0] ? by_wifi : peer);
    }
    cp_wireless_phones(w, owner[0] ? owner : NULL);
    if (!*used && owner[0] && g_state == AIRPLAY_STATE_ACTIVE) {
        *used = 1;
        cp_wireless_phone_used(w, owner, said_has_wifi ? said_wifi : fresh && strcmp(owner, peer) == 0 ? sta : NULL);
    }
}

static void on_wl_progress(void *user, const char *text)
{
    (void)user;
    status(text);
}

static void on_location_wanted(void *user, int wanted)
{
    (void)user;
    pthread_mutex_lock(&g_lock);
    g_location_wanted = wanted;
    g_loc_logged_flags = ~0u;
    pthread_mutex_unlock(&g_lock);
    LOGI(TAG, "phone %s the car's position", wanted ? "wants" : "no longer wants");
}

/* ---------------- CIC position -> NMEA ---------------- */
static unsigned nmea_sum(const char *s)
{
    unsigned c = 0;
    for (; *s; s++)
        c ^= (unsigned char)*s;
    return c;
}

/* CIC units: signed 32-bit, 2^32 = 360 degrees. Sends GPGGA + GPRMC, which
 * is what iap2_send_location takes. Optional fields (altitude, speed, course,
 * HDOP, GPS UTC) are formatted when their CPL_LOC_HAS_* flag is set and in
 * range; otherwise defaults (or system gmtime_r) are used. */
static void send_location(const struct cpl_location *loc)
{
    double la = (double)loc->lat * (360.0 / 4294967296.0);
    double lo = (double)loc->lon * (360.0 / 4294967296.0);
    char ns = la < 0 ? 'S' : 'N', ew = lo < 0 ? 'W' : 'E';
    if (la < 0) la = -la;
    if (lo < 0) lo = -lo;
    int lad = (int)la, lod = (int)lo;
    double lam = (la - lad) * 60.0, lom = (lo - lod) * 60.0;
    if (lam >= 59.99995) { lad++; lam = 0.0; }
    if (lom >= 59.99995) { lod++; lom = 0.0; }

    int hh, mm, ss, day, mon, yr2;
    int use_utc = (loc->flags & CPL_LOC_HAS_UTC) &&
                  loc->year >= 2000 && loc->year <= 2099 &&
                  loc->month >= 1 && loc->month <= 12 &&
                  loc->day >= 1 && loc->day <= 31 &&
                  loc->hour <= 23 && loc->minute <= 59 && loc->second <= 59;
    if (use_utc) {
        hh = loc->hour;
        mm = loc->minute;
        ss = loc->second;
        day = loc->day;
        mon = loc->month;
        yr2 = loc->year % 100;
    } else {
        time_t now = time(NULL);
        struct tm tm;
        memset(&tm, 0, sizeof(tm));
        gmtime_r(&now, &tm);
        hh = tm.tm_hour;
        mm = tm.tm_min;
        ss = tm.tm_sec;
        day = tm.tm_mday;
        mon = tm.tm_mon + 1;
        yr2 = (tm.tm_year % 100 + 100) % 100;
    }

    double hdop = 1.0;
    if ((loc->flags & CPL_LOC_HAS_HDOP) && loc->hdop_x10 > 0 && loc->hdop_x10 <= 999)
        hdop = (double)loc->hdop_x10 / 10.0;

    double alt_m = 0.0;
    if (loc->flags & CPL_LOC_HAS_ALT)
        alt_m = (double)loc->alt_m;

    double speed_kt = 0.0;
    if ((loc->flags & CPL_LOC_HAS_SPEED) && loc->speed_cm_s >= 0)
        speed_kt = (double)loc->speed_cm_s * (0.01 * 3600.0 / 1852.0);

    char course_str[16];
    course_str[0] = '\0';
    int has_course = (loc->flags & CPL_LOC_HAS_COURSE) &&
                     loc->course_cdeg >= 0 && loc->course_cdeg < 36000;
    if (has_course) {
        double course_deg = (double)loc->course_cdeg * 0.01;
        if (course_deg >= 359.95)
            course_deg = 0.0;
        snprintf(course_str, sizeof(course_str), "%.1f", course_deg);
    }

    char gga[128], rmc[128], nmea[300];
    int ng = snprintf(gga, sizeof(gga),
                      "GPGGA,%02d%02d%02d.00,%02d%07.4f,%c,%03d%07.4f,%c,1,08,%.1f,%.1f,M,0.0,M,,",
                      hh, mm, ss, lad, lam, ns, lod, lom, ew, hdop, alt_m);
    int nr = snprintf(rmc, sizeof(rmc),
                      "GPRMC,%02d%02d%02d.00,A,%02d%07.4f,%c,%03d%07.4f,%c,%.1f,%s,%02d%02d%02d,,",
                      hh, mm, ss, lad, lam, ns, lod, lom, ew, speed_kt, course_str, day, mon, yr2);
    if (ng < 0 || (size_t)ng >= sizeof(gga) || nr < 0 || (size_t)nr >= sizeof(rmc)) {
        LOGW(TAG, "location NMEA format failed (gga=%d rmc=%d)", ng, nr);
        return;
    }
    int nn = snprintf(nmea, sizeof(nmea), "$%s*%02X\r\n$%s*%02X\r\n",
                      gga, nmea_sum(gga), rmc, nmea_sum(rmc));
    if (nn < 0 || (size_t)nn >= sizeof(nmea)) {
        LOGW(TAG, "location NMEA packet format failed (%d)", nn);
        return;
    }

    unsigned ext = loc->flags & (CPL_LOC_HAS_ALT | CPL_LOC_HAS_SPEED | CPL_LOC_HAS_COURSE);
    if (ext != g_loc_logged_flags) {
        g_loc_logged_flags = ext;
        LOGI(TAG, "location fix: flags=0x%x alt=%.1f m speed=%.1f kt course=%s%s hdop=%.1f utc=%s",
             loc->flags, alt_m, speed_kt, has_course ? course_str : "none",
             has_course ? " deg" : "", hdop, use_utc ? "gps" : "sys");
    }

    iap2_send_location(g_iap2, nmea);
}

/* Plugin: 1 dark, 0 light. The session loop tells the phone; a later session is told at its start. */
static volatile int g_night = -1;
void cicplay_night(int night)
{
    g_night = night;
    wake_worker();
}

/* ---------------- input queue (plugin -> phone) ---------------- */
struct input_event {
    int kind, a, b;
    struct cpl_location loc;
    uint64_t at_us;            /* CLOCK_MONOTONIC when cicplay_input took it: the knob latency's start */
};
#define INPUT_QUEUE 32
static pthread_mutex_t g_inq_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_inq_cond = PTHREAD_COND_INITIALIZER;
static struct input_event g_inq[INPUT_QUEUE];
static unsigned g_inq_head = 0, g_inq_tail = 0;
static int g_inq_run = 0;                  /* the input thread takes events */
/* A tilt release that found the queue full: sent when the queue has come to g_inq_rest_at, its
 * place among the events. One is enough: before a second one a new tilt was taken after it. */
static int g_inq_rest = 0;
static unsigned g_inq_rest_at = 0;

static const char *request_ui_url(int target)
{
    if (target == CPL_UI_MAPS)
        return "maps:";
    if (target == CPL_UI_NOW_PLAYING)
        return "nowplaying:";
    if (target == CPL_UI_PHONE)
        return "mobilephone:";
    if (target == CPL_UI_MUSIC)
        return "music:";
    return NULL;
}

static void input_send(const struct input_event *e)
{
    pthread_mutex_lock(&g_lock);
    if (e->kind == CICPLAY_IN_LOCATION) {
        if (g_iap2 && g_location_wanted)
            send_location(&e->loc);
    } else if (e->kind == CICPLAY_IN_QUEUE && e->b == 2 && e->a != 1 && e->a != 2) {   /* 2027.1.24: the caller's row (car test 24: it accepted) */
        LOGI(TAG, "call: wheel list row %d picked while it rings: nothing done", e->a);
    } else if (e->kind == CICPLAY_IN_QUEUE && e->b == 2) {     /* the incoming call's row: 1 Accept, 2 Decline */
        enum airplay_button b = e->a == 2 ? AIRPLAY_BUTTON_CALL_END : AIRPLAY_BUTTON_CALL_ACCEPT;
        int rc = g_airplay ? airplay_button(g_airplay, b, true) : -1;
        if (g_airplay)
            airplay_button(g_airplay, b, false);
        LOGI(TAG, "call: %s from the wheel list, rc %d", e->a == 2 ? "declined" : "accepted", rc);
    } else if (e->kind == CICPLAY_IN_QUEUE && e->b == 3) {     /* a call that is on: 1 End call; the caller and the time: nothing */
        int rc = 0;
        if (e->a == 1 && g_airplay) {
            rc = airplay_button(g_airplay, AIRPLAY_BUTTON_CALL_END, true);
            airplay_button(g_airplay, AIRPLAY_BUTTON_CALL_END, false);
        }
        LOGI(TAG, "call: wheel list row %d picked in the call%s, rc %d", e->a, e->a == 1 ? ": ended" : ": nothing done", rc);
    } else if (e->kind == CICPLAY_IN_QUEUE && e->b == 1) {     /* a recent call picked (cicplay_input) */
        char number[40] = "";
        int rc;
        pthread_mutex_lock(&g_np_lock);
        if (e->a >= 0 && e->a < g_rc_n)
            snprintf(number, sizeof number, "%s", g_rc[e->a].number);
        pthread_mutex_unlock(&g_np_lock);
        rc = number[0] ? iap2_initiate_call(g_iap2, number) : -2;
        LOGI(TAG, "recent calls: entry %d called, rc %d%s", e->a + 1, rc, rc == -2 ? " (no number)" : "");
    } else if (e->kind == CICPLAY_IN_QUEUE) {
        int from, way, act = 2, index, count, heard;
        pthread_mutex_lock(&g_np_lock);
        heard = np_view(&index, &count) == NPV_HEARD;
        way = heard ? 0 : np_station(&from);
        if (heard) {
            act = nph_pick(&g_nph, e->a, g_np_title, mono_ms());
            act = act == 1 ? 1 : 0;              /* 2: the worker walks back (np_walk_back) */
        } else if (way)
            act = np_pick(e->a, mono_ms());
        pthread_mutex_unlock(&g_np_lock);
        if (heard) {
            LOGI(TAG, "recent list: entry %d of %d picked (%d heard)%s", e->a + 1, count, index,
                 act ? ", next" : e->a < index ? ", going back" : "");
            if (act && g_airplay) {
                airplay_button(g_airplay, AIRPLAY_BUTTON_NEXT, 1);
                airplay_button(g_airplay, AIRPLAY_BUTTON_NEXT, 0);
            }
        } else if (act == 2) {
            int rc = iap2_send_queue_index(g_iap2, e->a);
            LOGI(TAG, "queue: entry %d asked for%s, rc %d", e->a, way ? " in a station" : "", rc);
        } else if (act && g_airplay) {
            int rc = airplay_button(g_airplay, act > 0 ? AIRPLAY_BUTTON_NEXT : AIRPLAY_BUTTON_PREVIOUS, 1);
            airplay_button(g_airplay, act > 0 ? AIRPLAY_BUTTON_NEXT : AIRPLAY_BUTTON_PREVIOUS, 0);
            LOGI(TAG, "queue: entry %d of a station, by one %s, rc %d", e->a, act > 0 ? "next" : "previous", rc);
        }
    } else if (g_airplay) {
        static unsigned logged;   /* log the first several inputs and any error for diagnosis */
        int rc = 0;
        if (e->kind == CICPLAY_IN_KNOB)
            rc = airplay_knob(g_airplay, e->a < -127 ? -127 : e->a > 127 ? 127 : e->a);
        else if (e->kind == CICPLAY_IN_TILT)
            rc = airplay_tilt(g_airplay, e->a * 127, e->b * 127);   /* logs every one */
        else if (e->kind == CICPLAY_IN_BUTTON)
            rc = airplay_button(g_airplay, (enum airplay_button)e->a, e->b != 0);
        else if (e->kind == CICPLAY_IN_REQUEST_UI) {
            const char *url = request_ui_url(e->a);
            rc = url ? airplay_request_ui(g_airplay, url) : -1;
            LOGI(TAG, "requestUI a=%d url=%s -> rc %d (state %d)", e->a, url ? url : "?", rc,
                 (int)g_state);
        }
        if (logged++ < 20 || rc != 0)
            LOGI(TAG, "input kind %d a=%d b=%d -> rc %d (state %d)", e->kind, e->a, e->b, rc,
                 (int)g_state);
        /* Inputs that change the phone's screen start a knob-latency sample (input_latency.h):
         * knob steps, tilts (not their release), button presses (not releases), requestUI. */
        if (rc == 0 && e->at_us &&
            ((e->kind == CICPLAY_IN_KNOB && e->a) || (e->kind == CICPLAY_IN_TILT && (e->a || e->b)) ||
             (e->kind == CICPLAY_IN_BUTTON && e->b) || e->kind == CICPLAY_IN_REQUEST_UI))
            il_input(e->at_us);
    } else {
        LOGW(TAG, "input kind %d dropped: no AirPlay session", e->kind);
    }
    pthread_mutex_unlock(&g_lock);
}

static void *input_thread(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&g_inq_lock);
    for (;;) {
        while (g_inq_run && g_inq_head == g_inq_tail && !g_inq_rest)
            pthread_cond_wait(&g_inq_cond, &g_inq_lock);
        if (!g_inq_run)
            break;
        struct input_event e;
        memset(&e, 0, sizeof(e));
        e.kind = CICPLAY_IN_TILT;
        int late = g_inq_rest && g_inq_tail == g_inq_rest_at;
        if (late)
            g_inq_rest = 0;
        else
            e = g_inq[g_inq_tail++ % INPUT_QUEUE];
        pthread_mutex_unlock(&g_inq_lock);
        if (late)
            LOGW(TAG, "tilt release found the queue full: sent after it");
        input_send(&e);
        pthread_mutex_lock(&g_inq_lock);
    }
    pthread_mutex_unlock(&g_inq_lock);
    return NULL;
}

static int input_start(pthread_t *t)
{
    pthread_mutex_lock(&g_lock);
    g_loc_logged_flags = ~0u;
    pthread_mutex_unlock(&g_lock);
    pthread_mutex_lock(&g_inq_lock);
    g_inq_head = g_inq_tail = 0;
    g_inq_rest = 0;
    g_inq_run = 1;
    pthread_mutex_unlock(&g_inq_lock);
    if (pthread_create(t, NULL, input_thread, NULL) != 0) {
        g_inq_run = 0;
        LOGE(TAG, "input thread did not start: iDrive input is off");
        return -1;
    }
    return 0;
}

static void input_stop(pthread_t t)
{
    pthread_mutex_lock(&g_inq_lock);
    g_inq_run = 0;
    pthread_cond_signal(&g_inq_cond);
    pthread_mutex_unlock(&g_inq_lock);
    pthread_join(t, NULL);
}

/* ---------------- SH4 load (timing line) ---------------- */
/* CPU of the whole system (procnto's idle thread, pid 1 tid 1: one CPU on the
 * SH7785) and of this process (HmiMain), every CPU_WINDOW_MS while the
 * session runs. Our receive threads log their own share in their timing
 * lines. How finely QNX 6.3 accounts thread time (per tick or exactly) was
 * not checked: take short windows with care. */
#define CPU_WINDOW_MS 5000
struct cpu_mark {
    long long at_ns, idle_ns, proc_ns;
};

static long long clock_ns(clockid_t id)
{
    struct timespec t;
    if (clock_gettime(id, &t) != 0)
        return -1;
    return (long long)t.tv_sec * 1000000000LL + t.tv_nsec;
}

static void cpu_read(struct cpu_mark *m)
{
    m->at_ns = clock_ns(CLOCK_MONOTONIC);
    m->idle_ns = -1;
#ifdef __QNXNTO__
    {
        static int idle_id = -2;
        if (idle_id == -2)
            idle_id = ClockId(1, 1);
        if (idle_id != -1)
            m->idle_ns = clock_ns((clockid_t)idle_id);
    }
#endif
#ifdef CLOCK_PROCESS_CPUTIME_ID
    m->proc_ns = clock_ns(CLOCK_PROCESS_CPUTIME_ID);
#else
    m->proc_ns = -1;
#endif
}

static void cpu_log(const struct cpu_mark *a, const struct cpu_mark *b)
{
    double span = (double)(b->at_ns - a->at_ns);
    char idle[48] = "idle n/a", proc[48] = "n/a";
    if (span <= 0)
        return;
    if (a->idle_ns >= 0 && b->idle_ns >= 0)
        snprintf(idle, sizeof(idle), "busy %.1f%% (idle %.1f%%)",
                 100.0 - 100.0 * (double)(b->idle_ns - a->idle_ns) / span,
                 100.0 * (double)(b->idle_ns - a->idle_ns) / span);
    if (a->proc_ns >= 0 && b->proc_ns >= 0)
        snprintf(proc, sizeof(proc), "%.1f%%", 100.0 * (double)(b->proc_ns - a->proc_ns) / span);
    LOGI(TAG, "timing cpu %.1f s: SH4 %s, HmiMain process %s", span / 1e9, idle, proc);
}

/* ---------------- worker ---------------- */
int cicplay_stopping(void);
static void on_usb_restart(int up);
/* Car test 17: the worker went quiet after the dongle came out. Its loop marks each step; a watcher thread logs a step
 * that takes over 8 s (again every 30 s). */
static const char *volatile g_ww = "none";
static volatile long g_ww_at = 0;
static volatile int g_ww_run = 0;
#define WW(s) (g_ww = (s), g_ww_at = mono_ms())
static void *worker_watch(void *arg)
{
    long told_at = 0, told_for = 0;
    (void)arg;
    while (g_ww_run) {
        struct timespec ts = {2, 0};
        nanosleep(&ts, NULL);
        long now = mono_ms(), at = g_ww_at;
        if (at && now - at > 8000 && (told_for != at || now - told_at > 30000)) {
            told_for = at; told_at = now;
            LOGW(TAG, "WATCH: the worker is stuck in %s for %ld ms", g_ww, now - at);
        }
    }
    return NULL;
}

static void *worker(void *arg)
{
    struct session s;
    struct usb_iphone usb;
    pthread_t ww_t;
    g_ww_run = 1; WW("start");
    if (pthread_create(&ww_t, NULL, worker_watch, NULL) == 0)
        pthread_detach(ww_t);
    struct cp_mfi *mfi = NULL;
    struct cp_rtl_qnx *rtl_qnx = NULL;
    struct cp_wireless *wireless_ctx = NULL;
    struct iap2_client *iap2 = NULL;
    int usb_open = 0, input_running = 0, wireless = 0;
    pthread_t input_tid;
    sigset_t set;
    (void)arg;
    memset(&s, 0, sizeof(s));
    memset(&usb, 0, sizeof(usb));

    /* HmiMain's signal dispositions are not ours to change, so block SIGPIPE
     * here instead: every thread started below inherits the mask, and a write
     * to a closed pipe or socket fails with EPIPE instead of killing HmiMain.
     * (lwIP's sockets raise none.) */
    sigemptyset(&set);
    sigaddset(&set, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &set, NULL);

    log_setup();
    LOGI(TAG, "=== libcicplay " CPL_VERSION " ===");
    g_start_sent_ms = 0;
    g_dongle_lost = 0;
    g_phone_came = 0;
    guidance_reset();
    g_video_need_idr = 0;
    g_mirror_session = 0;
    hidden_screen_reset();
    pthread_mutex_lock(&g_lock);
    g_location_wanted = 0;
    g_loc_logged_flags = ~0u;
    pthread_mutex_unlock(&g_lock);
    pthread_once(&g_wake_once, wake_init);
    {
        struct sched_param sp;
        int policy = -1;
        pthread_getschedparam(pthread_self(), &policy, &sp);
        /* Every libcicplay thread is created with the default attributes, so it runs at this thread's priority:
         * CPL_SESSION_PRIO whichever of the plugin's threads called cicplay_start (the HMI thread has it). */
#ifdef __QNXNTO__
        if (sp.sched_priority != CPL_SESSION_PRIO) {
            int was = sp.sched_priority;
            sp.sched_priority = CPL_SESSION_PRIO;
            int rc = pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
            pthread_getschedparam(pthread_self(), &policy, &sp);
            LOGI(TAG, "worker priority %d -> %d, rc %d", was, sp.sched_priority, rc);
        }
#endif
        LOGI(TAG, "worker priority %d (policy %d), inherited by the receive threads", sp.sched_priority,
             policy);
    }
    LOGI(TAG, "TCP ACK: once at the end of each USB transfer");

    if (!(mfi = cp_mfi_local_load(CPL_MFI_DIR))) {
        snprintf(g_result, sizeof(g_result), "%s", CPL_MSG_RESULT_MFI_MISSING);
        status(CPL_MSG_MFI_MISSING);
        goto out;
    }
    mkdir(CPL_STATE_DIR, 0700);
    g_route_on = 0;
    video_dsp_set_key_frame_request(on_key_frame_request, NULL);

    struct airplay_config ac;
    memset(&ac, 0, sizeof(ac));
    ac.name = car_name();
    ac.model = CPL_MODEL;
    ac.manufacturer = CPL_MANUFACTURER;
    ac.storage_dir = CPL_STATE_DIR;
    ac.width_px = CPL_WIDTH;
    ac.height_px = CPL_HEIGHT;
    ac.max_fps = CPL_FPS;
    {
        char word[16];
        FILE *f = fopen(CPL_DARK_TXT, "r");
        int n = f ? (int)fread(word, 1, sizeof(word), f) : 0;
        if (f)
            fclose(f);
        ac.automatic_look = dark_mode_of(word, n) != DARK_NEVER;
        if (!ac.automatic_look)
            g_night = -1;          /* what an earlier session was told is not for this one */
        LOGI(TAG, "dark mode: %s", ac.automatic_look ? "on" : "never");
    }
    {
        FILE *f = fopen(CPL_FPS_TXT, "r");
        int v = 0;
        if (f) {
            if (fscanf(f, "%d", &v) == 1 && v >= 5 && v <= 60)
                ac.max_fps = v;
            fclose(f);
        }
        LOGI(TAG, "maxFPS offered: %d%s", ac.max_fps, f ? " (" CPL_FPS_TXT ")" : "");
    }
    ac.media_output_latency_us = CPL_MEDIA_LATENCY_US;
    LOGI(TAG, "media outputLatencyMicros offered: %d", ac.media_output_latency_us);
    ac.view_areas[0].x = 0;
    ac.view_areas[0].y = 0;
    ac.view_areas[0].width = CPL_UI_WIDTH;
    ac.view_areas[0].height = CPL_HEIGHT;
    ac.view_area_count = 1;
    /* Native 1280x480 route, the only video route: the DSP writes YCbCr 4:2:2 into two surfaces of
     * our own on hardware layer L1 (rgb_route.c, l1_layer.c). It needs the mailbox page and Carmine's
     * BAR2; without them there is nothing to show the picture with, so this Connect ends here with a
     * status. */
    g_rgb_offered = 0;
    if (cpr_prepare() != 0) {
        LOGE(TAG, "rgb.prepare.failed: no mailbox or BAR2 (above): no picture is possible, Connect refused");
        snprintf(g_result, sizeof(g_result), "%s", CPL_MSG_RESULT_NO_DSP_ROUTE);
        status(CPL_MSG_NO_DSP_ROUTE);
        goto out;
    }
    g_rgb_offered = 1;
    cpr_set_stream_on(g_rgb_offered);
    /* The phone lays out for the 1280x480 panel. */
    ac.width_px = CPL_WIDE_WIDTH;
    ac.view_areas[0].width = CPL_WIDE_WIDTH;
    ac.width_mm = CPL_WIDE_MM_W;
    ac.height_mm = CPL_WIDE_MM_H;
    LOGI(TAG, "display offered %dx%d (native, L1), view area %dx%d, %dx%d mm", ac.width_px, ac.height_px,
         ac.view_areas[0].width, ac.view_areas[0].height, ac.width_mm, ac.height_mm);
    /* iDrive, no touchscreen: declare the display knob-only (no touch) so iOS uses knob-navigation UI
     * (declaring touch alongside knob causes directional pushes to pan maps instead of moving focus). */
    ac.knob_primary = true;
    LOGI(TAG, "display offered knob-only (features knobs, no touchscreen)");
    {
        FILE *f = fopen(CPL_DRIVE_TXT, "r");
        int v = 0;
        if (f) {
            if (fscanf(f, "%d", &v) != 1 || v < 0 || v > 1) {
                LOGW(TAG, CPL_DRIVE_TXT " ignored: want 0 (LHD) or 1 (RHD)");
                v = 0;
            }
            fclose(f);
        }
        ac.right_hand_drive = v == 1;
        LOGI(TAG, "drive side offered as %s%s", v ? "RHD" : "LHD", f ? " (" CPL_DRIVE_TXT ")" : "");
    }
    /* A hung USB (the cable's session ended that way) is put right by the wired open, never by the wireless one. */
    wireless = !cp_usb_qnx_dead() && !cp_usb_qnx_apple_present() && cp_rtl_qnx_probe(400);
    pthread_mutex_lock(&g_lock);
    g_wireless_mode = wireless;
    g_bt_peer[0] = '\0';
    g_sta_here = g_sta_fresh = g_bt_waits_sta = 0;
    g_said_bt[0] = '\0';
    g_said_has_wifi = 0;
    pthread_mutex_unlock(&g_lock);
    g_bt_drop_req = 0;

    ac.microphone = true;     /* FACBMIC voice 2 (voice_qnx.c) */
    offer_codecs(&ac, wireless);
    ac.screen_idle_timeout_ms = wireless ? 10000 : 0;
    ac.video_length4 = true;  /* keep wire 4-byte NAL lengths straight into /cpl_live */
    ac.mfi = mfi;
    struct cpl_oem_icon_set oem_icons;
    if (cpl_oem_icon_load_dir(CPL_ICONS_DIR, CPL_OEM_LABEL, &oem_icons) > 0) {
        ac.oem_icon_label = oem_icons.label;
        ac.oem_icon_count = oem_icons.count;
        for (int i = 0; i < oem_icons.count && i < AIRPLAY_MAX_OEM_ICONS; i++) {
            ac.oem_icons[i].width_px = oem_icons.icons[i].width_px;
            ac.oem_icons[i].height_px = oem_icons.icons[i].height_px;
            ac.oem_icons[i].prerendered = oem_icons.icons[i].prerendered;
            ac.oem_icons[i].data = oem_icons.icons[i].data;
            ac.oem_icons[i].len = oem_icons.icons[i].len;
        }
    }
    static const struct airplay_callbacks acb = {
        .video_config = on_video_config,
        .video_frame = on_video_frame,
        .video_wanted = on_video_wanted,
        .audio_open = on_audio_open,
        .audio_packet = on_audio_packet,
        .audio_lost = on_audio_lost,
        .audio_wanted = on_audio_wanted,
        .audio_close = on_audio_close,
        .audio_flush = on_audio_flush,
        .mic_open = on_mic_open,
        .mic_close = on_mic_close,
        .iap_tunnel = on_iap_tunnel,
        .session_state = on_session_state,
        .command = on_command,
        .phone_call = on_phone_call,
        .teardown_all = on_teardown_all,
        .phone_ids = on_phone_ids,
    };
    np_clear();
    rg_clear();
    /* Before the receiver: its callbacks may open voice streams at once. */
    voice_start();
    pthread_mutex_lock(&g_lock);
    g_request_ui = 0;
    g_drop_on = 0;
    pthread_mutex_unlock(&g_lock);
    g_call_mode = 0;
    g_telephony_open = 0;
    g_alert_open = 0;
    struct airplay_server *airplay = airplay_start(&ac, &acb, &s);
    cpl_oem_icon_free(&oem_icons);
    if (!airplay) {
        LOGE(TAG, "the AirPlay receiver did not start");
        snprintf(g_result, sizeof(g_result), "%s", CPL_MSG_RESULT_AIRPLAY);
        status(CPL_MSG_AIRPLAY_ERROR);
        goto out;
    }
    pthread_mutex_lock(&g_lock);
    g_airplay = airplay;
    pthread_mutex_unlock(&g_lock);
    input_running = input_start(&input_tid) == 0;

    char serial[32] = "CIC-";
    for (const char *p = airplay_device_id(airplay); *p && strlen(serial) + 1 < sizeof(serial); p++)
        if (*p != ':')
            strncat(serial, p, 1);

    if (iap2_recents >= 0)         /* -1: a phone refused it since the CIC started */
        iap2_recents = 1;          /* always asked for, so the Cluster page can switch the list at any time */
    g_calls_wanted = access(CPL_CALLS_LIST_ON, F_OK) == 0;
    g_calls_mark = calls_mark_read();
        g_nav_probe = 0;               /* release: the bmw-nav probe (EXPERIMENTAL, untested) stays off */
    pthread_mutex_lock(&g_np_lock);
    g_rc_n = 0;
    g_calls_ms = 0;
    g_ring_ms = 0;
    g_call_status = 0;
    g_call_start_ms = 0;
    g_ring_iap2 = 0;
    pthread_mutex_unlock(&g_np_lock);
    LOGI(TAG, "recent calls: %s", iap2_recents > 0 ? g_calls_wanted ? "offered, shown" : "offered, not shown" : "refused before");
    iap2_queue_probe = access(CPL_QUEUE_ON, F_OK) == 0 ? on_queue : NULL;
    if (iap2_queue_jump >= 0)      /* -1: a phone refused it since the CIC started */
        iap2_queue_jump = iap2_queue_probe ? 1 : 0;
    LOGI(TAG, "queue: %s, going to an entry %s", iap2_queue_probe ? "asked for" : "not asked for (no queue.on)",
         iap2_queue_jump > 0 ? "offered" : iap2_queue_jump ? "refused before" : "not offered");

    static const struct iap2_callbacks icb = {
        .on_stage = on_iap2_stage,
        .on_closed = on_iap2_closed,
        .on_message = on_iap2_message,
        .on_location_wanted = on_location_wanted,
    };

    if (wireless) {
        struct rtl_usb *wlan_usb = NULL;
        struct bt_hci_usb *bt_usb = NULL;
        status(CPL_MSG_WL_STARTING);
        rtl_qnx = cp_rtl_qnx_open(mono_ms() + 15000, cicplay_stopping, &wlan_usb, &bt_usb);
        if (!rtl_qnx || !wlan_usb) {
            if (!cicplay_stopping()) {   /* as below: the open ends early on a stop */
                snprintf(g_result, sizeof(g_result), "%s", CPL_MSG_RESULT_WL_DONGLE);
                status(CPL_MSG_WL_USB_ERROR);
            }
            goto stop;
        }
        if (!bt_usb) { /* the phone gets the Wi-Fi's name and password over Bluetooth: without it nothing connects */
            snprintf(g_result, sizeof(g_result), "%s", CPL_MSG_RESULT_WL_BT);
            status(CPL_MSG_WL_USB_ERROR);
            goto stop;
        }
        struct cp_wireless_cfg wlcfg;
        memset(&wlcfg, 0, sizeof(wlcfg));
        wlcfg.name = car_name();
        wlcfg.fw_dir = CPL_FW_DIR;
        wlcfg.state_dir = CPL_STATE_DIR;
        wlcfg.channel = 36;
        wlcfg.bw_mhz = 40;
        wlcfg.airplay_port = airplay_port(airplay);
        wlcfg.device_id = airplay_device_id(airplay);
        wlcfg.public_key_hex = airplay_public_key_hex(airplay);
        wlcfg.source_version = airplay_source_version(airplay);
        wlcfg.pairing_id = airplay_pairing_id(airplay);
        wlcfg.features = airplay_features(airplay);
        wlcfg.on_rfcomm_ready = on_wl_rfcomm_ready;
        wlcfg.on_rfcomm_closed = on_wl_rfcomm_closed;
        wlcfg.on_sta_authorized = on_wl_sta_authorized;
        wlcfg.on_sta_disconnected = on_wl_sta_disconnected;
        wlcfg.airplay_came = on_wl_airplay_came;
        wlcfg.on_progress = on_wl_progress;
        wlcfg.user = &s;
        wlcfg.cancelled = cicplay_stopping;
        /* The AirPlay screen mirroring receiver runs beside CarPlay in every wireless session. */
        struct cp_mdns_extra mirror_mdns[2];
        wlcfg.mdns_extra_count = mirror_start(&s, &ac, mirror_mdns);
        wlcfg.mdns_extra = mirror_mdns;
        wireless_ctx = cp_wireless_start(wlan_usb, bt_usb, &wlcfg);
        if (!wireless_ctx) {
            if (!cicplay_stopping()) {   /* a stop is no failure: no error text, the end says "stopped" */
                snprintf(g_result, sizeof(g_result), CPL_MSG_RESULT_WL_FAILED,
                         cp_wireless_failed_step());
                status(CPL_MSG_WL_START_ERROR);
            }
            goto stop;
        }
        pthread_mutex_lock(&g_lock);
        g_wireless = wireless_ctx;
        pthread_mutex_unlock(&g_lock);
        cp_wireless_clear_manual_disconnect(wireless_ctx);
        cp_wireless_page_phone(wireless_ctx, 1);
        status(CPL_MSG_WL_WAITING);
    } else {
        status(cp_usb_qnx_dead() ? CPL_MSG_USB_RESTARTING : CPL_MSG_CONNECT_USB);
        cp_usb_qnx_on_restart(on_usb_restart);
        int urc = usb_iphone_open(NULL, CPL_STATE_DIR, 30000, &usb);
        if (urc < 0) {
            int denied = urc == USB_IPHONE_ERR_DENIED;
            snprintf(g_result, sizeof(g_result), "%s",
                     denied ? CPL_MSG_RESULT_PAIRING_DENIED : CPL_MSG_RESULT_NO_IPHONE);
            status(denied ? CPL_MSG_PAIRING_DENIED : CPL_MSG_NO_IPHONE);
            goto stop;
        }
        usb_open = 1;
        status(CPL_MSG_STATE_WAITING);

        struct iap2_wired_config wc;
        memset(&wc, 0, sizeof(wc));
        wc.name = car_name();
        wc.model = CPL_MODEL;
        wc.manufacturer = CPL_MANUFACTURER;
        wc.serial = serial;
        wc.firmware_version = CPL_VERSION;
        wc.hardware_version = "1.0";
        wc.usb_interface = 3;
        wc.available_current_ma = CPL_CHARGE_MA;
        {
            FILE *f = fopen(CPL_CHARGE_TXT, "r");
            int ma;
            if (f) {
                if (fscanf(f, "%d", &ma) == 1 && ma >= 0 && ma <= 2100)
                    wc.available_current_ma = ma;
                else
                    LOGW(TAG, CPL_CHARGE_TXT " refused (want 0..2100 mA)");
                fclose(f);
            }
            LOGI(TAG, "wired: the iPhone may draw %d mA from the CIC (" CPL_CHARGE_TXT ")", wc.available_current_ma);
        }
        wc.ip_addresses[0] = usb.address;
        wc.ip_address_count = 1;
        wc.airplay_port = airplay_port(airplay);
        wc.device_id = airplay_device_id(airplay);
        wc.public_key_hex = airplay_public_key_hex(airplay);
        wc.source_version = airplay_source_version(airplay);
        wc.location = 1;
        wc.lanes = access(CPL_LANES_ON, F_OK) == 0;
        iap2 = iap2_wired_start(usb.carkit, &wc, mfi, &icb, &s);
        if (!iap2) {
            LOGE(TAG, "iAP2 (wired) did not start");
            snprintf(g_result, sizeof(g_result), "%s", CPL_MSG_RESULT_IAP2);
            status(CPL_MSG_IAP2_ERROR);
            goto stop;
        }
        pthread_mutex_lock(&g_lock);
        g_iap2 = iap2;
        pthread_mutex_unlock(&g_lock);
    }

    struct timespec last_idr = {0, 0};
    int night_was = -1;
    char phone[18] = "";
    int phone_used = 0;
    int voice_was = 0, conn_was = 0, prompt_was = 0, pconn_was = 0, il_was_active = 0;
    struct cpu_mark cpu_a;
    cpu_read(&cpu_a);
    while (!g_stop && !g_closed) {
        struct timespec now;
        np_walk_back();
        if (iap2_queue_probe) {
            int due = np_ask_due(mono_ms());
            int jumped = np_jumped(mono_ms());
            if (jumped)
                LOGI(TAG, "queue: the station %s", jumped > 0 ? "went to the entry" : "did not go to the entry, previous / next only from now on");
            if (due) {
                int rc = iap2_ask_queue(g_iap2, due == 2);
                LOGI(TAG, "queue: no list yet, asked again%s, rc %d", due == 2 ? " after a stop" : "", rc);
            }
        }
        WW("worker_wait");
        {
            /* wdijahah's 2026.12.19 pre-release 2: a steady session wakes every 500 ms, not 200 */
            int steady = g_state == AIRPLAY_STATE_ACTIVE && !g_start_sent_ms && !g_screen_back_was &&
                         !g_hidden_since_ms && !g_want_key_frame && !g_want_catch_up;
            worker_wait(steady ? 500 : 200);
        }
        WW("wireless: Bluetooth stream");
        if (wireless && wireless_ctx) {
            struct cp_stream *bt_stream = NULL;
            pthread_mutex_lock(&g_lock);
            bt_stream = g_pending_bt_stream;
            g_pending_bt_stream = NULL;
            pthread_mutex_unlock(&g_lock);
            if (bt_stream) {
                pthread_mutex_lock(&g_lock);
                struct iap2_client *old_iap2 = g_iap2;
                g_iap2 = NULL;
                pthread_mutex_unlock(&g_lock);
                if (old_iap2)
                    iap2_client_stop(old_iap2);

                /* A phone that just paired gets a Wi-Fi password no phone had before. */
                (void)cp_wireless_rotate_if_paired(wireless_ctx);
                struct iap2_wireless_config wic;
                memset(&wic, 0, sizeof(wic));
                wic.name = car_name();
                wic.model = CPL_MODEL;
                wic.manufacturer = CPL_MANUFACTURER;
                wic.serial = serial;
                wic.firmware_version = CPL_VERSION;
                wic.hardware_version = "1.0";
                wic.bluetooth_mac = cp_wireless_bt_mac(wireless_ctx);
                wic.ssid = cp_wireless_ssid(wireless_ctx);
                wic.passphrase = cp_wireless_passphrase(wireless_ctx);
                wic.channel = cp_wireless_channel(wireless_ctx);
                wic.security = IAP2_WIFI_WPA_WPA2;
                wic.bssid = cp_wireless_bssid(wireless_ctx);
                wic.ip_addresses[0] = cp_wireless_ipv4(wireless_ctx);
                wic.ip_address_count = 1;
                if (cp_wireless_ipv6(wireless_ctx)[0])
                    wic.ip_addresses[wic.ip_address_count++] = cp_wireless_ipv6(wireless_ctx);
                wic.airplay_port = airplay_port(airplay);
                wic.device_id = airplay_device_id(airplay);
                wic.public_key_hex = airplay_public_key_hex(airplay);
                wic.source_version = airplay_source_version(airplay);
                wic.location = 1;
                wic.lanes = access(CPL_LANES_ON, F_OK) == 0;
                iap2 = iap2_wireless_start(bt_stream, &wic, mfi, &icb, &s);
                if (!iap2) {
                    LOGE(TAG, "iap2_wireless_start failed");
                    bt_stream->close(bt_stream);
                } else {
                    pthread_mutex_lock(&g_lock);
                    g_iap2 = iap2;
                    pthread_mutex_unlock(&g_lock);
                }
            }
            WW("wireless: Bluetooth drop");
            if (g_bt_drop_req) {
                g_bt_drop_req = 0;
                pthread_mutex_lock(&g_lock);
                struct iap2_client *cur = g_iap2;
                pthread_mutex_unlock(&g_lock);
                if (cur)
                    iap2_close_bluetooth(cur);
                cp_wireless_drop_bt(wireless_ctx);
            }
            WW("phones_tick");
            phones_tick(wireless_ctx, phone, &phone_used);
        }
        WW("media_apply");
        media_apply(&s);
        media_boost_tick();
        hidden_screen_tick(airplay, mono_ms());
        if (g_mirror && g_start_sent_ms && g_state == AIRPLAY_STATE_LISTENING &&
            mono_ms() - g_start_sent_ms > AIRPLAY_CONNECT_MS) {
            LOGI(TAG, "no CarPlay for %d s: the session stays for screen mirroring",
                 AIRPLAY_CONNECT_MS / 1000);
            g_start_sent_ms = 0;
        }
        if (wireless_ctx && cp_wireless_dongle_gone(wireless_ctx)) {   /* no 30 s wait: it will not come back by itself */
            LOGE(TAG, "the wireless adapter stopped answering (unplugged?): the session ends now");
            pthread_mutex_lock(&g_lock);
            snprintf(g_result, sizeof(g_result), "%s", CPL_MSG_RESULT_DONGLE_GONE);
            pthread_mutex_unlock(&g_lock);
            status(CPL_MSG_RESULT_DONGLE_GONE);
            g_dongle_lost = 1;
            break;
        }
        if (g_start_sent_ms && g_state == AIRPLAY_STATE_LISTENING &&
            mono_ms() - g_start_sent_ms > AIRPLAY_CONNECT_MS) {
            int came = g_phone_came;
            LOGE(TAG, "the iPhone did not connect to AirPlay within %d s of %s",
                 AIRPLAY_CONNECT_MS / 1000,
                 came ? "leaving it (no CarPlay start sent again)" : "the CarPlay start");
            pthread_mutex_lock(&g_lock);
            snprintf(g_result, sizeof(g_result), "%s",
                     came ? CPL_MSG_RESULT_LEFT_AIRPLAY
                     : wireless ? CPL_MSG_RESULT_NO_AIRPLAY_WL
                                : CPL_MSG_RESULT_NO_AIRPLAY_USB);
            pthread_mutex_unlock(&g_lock);
            status(CPL_MSG_IPHONE_NO_CONNECT);
            break;
        }
        int night_now = g_night;
        if (night_now >= 0 && night_now != night_was) {
            night_was = night_now;
            LOGI(TAG, "night mode %d: %s", night_now,
                 airplay_set_night_mode(airplay, night_now != 0) == 0 ? "sent" : "kept for the session's start");
        }
        (void)music_back_tick;         /* release: "music back after a call" untested */
        int voice_now = voice_busy(), conn_now = g_voice_conn;
        if (voice_now != voice_was) {
            voice_was = voice_now;
            LOGI(TAG, "voice wanted=%d (CPPlugin %s connection 0x31)", voice_now,
                 voice_now ? "requests" : "releases, after its hold,");
        }
        if (conn_now != conn_was) {
            conn_was = conn_now;
            LOGI(TAG, "connection 0x31 %s (cicplay_voice_connection)",
                 conn_now ? "granted" : "released");
        }
        int prompt_now = voice_nav_busy(), pconn_now = g_prompt_conn;
        if (prompt_now != prompt_was) {
            prompt_was = prompt_now;
            LOGI(TAG, "prompt wanted=%d (CPPlugin %s connection 0x58)", prompt_now,
                 prompt_now ? "requests" : "releases, after its hold,");
        }
        if (pconn_now != pconn_was) {
            pconn_was = pconn_now;
            LOGI(TAG, "connection 0x58 %s (cicplay_prompt_connection)", pconn_now ? "granted" : "released");
        }
        clock_gettime(CLOCK_MONOTONIC, &now);
        long since = (now.tv_sec - last_idr.tv_sec) * 1000L + (now.tv_nsec - last_idr.tv_nsec) / 1000000L;
        if (key_frame_serve(&s, airplay, since))
            last_idr = now;
        WW("screen_back_watch");
        screen_back_watch(airplay);
        if (g_state == AIRPLAY_STATE_ACTIVE) {
            struct cpu_mark cpu_b;
            cpu_read(&cpu_b);
            if (cpu_b.at_ns - cpu_a.at_ns >= CPU_WINDOW_MS * 1000000LL) {
                cpu_log(&cpu_a, &cpu_b);
                cpu_a = cpu_b;
            }
            il_tick(il_now_us());          /* the knob-latency line (input_latency.h) */
            il_was_active = 1;
        } else {
            cpu_read(&cpu_a);
            if (il_was_active)
                il_end(il_now_us());
            il_was_active = 0;
        }
    }

stop:
    WW("stop");
    if (input_running)
        input_stop(input_tid);
    il_end(il_now_us());
    if (wireless) {
        struct cp_stream *pending_bt = NULL;
        mirror_stop();
        pthread_mutex_lock(&g_lock);
        g_airplay = NULL;
        pthread_mutex_unlock(&g_lock);
        airplay_stop(airplay);

        pthread_mutex_lock(&g_lock);
        iap2 = g_iap2;
        g_iap2 = NULL;
        pending_bt = g_pending_bt_stream;
        g_pending_bt_stream = NULL;
        g_location_wanted = 0;
        g_loc_logged_flags = ~0u;
        pthread_mutex_unlock(&g_lock);
        if (iap2)
            iap2_client_stop(iap2);
        if (pending_bt)
            pending_bt->close(pending_bt);

        pthread_mutex_lock(&g_lock);
        g_wireless = NULL;
        g_wireless_mode = 0;
        g_bt_peer[0] = '\0';
        pthread_mutex_unlock(&g_lock);
        WW("stop: cp_wireless_stop");
        if (wireless_ctx)
            cp_wireless_stop(wireless_ctx);
        WW("stop: cp_rtl_qnx_close");
        if (rtl_qnx)
            cp_rtl_qnx_close(rtl_qnx);
    } else {
        pthread_mutex_lock(&g_lock);
        iap2 = g_iap2;
        g_iap2 = NULL;
        g_airplay = NULL;
        g_location_wanted = 0;
        g_loc_logged_flags = ~0u;
        pthread_mutex_unlock(&g_lock);
        if (iap2)
            iap2_client_stop(iap2);
        if (usb_open)
            usb_iphone_close(&usb);
        airplay_stop(airplay);
    }
out:
    /* After airplay_stop: no callback can reach the voice streams any more. */
    voice_stop();
    g_voice_conn = 0;
    g_prompt_conn = 0;
    dra_out_prompt(0);
    g_call_mode = 0;
    g_telephony_open = 0;
    g_alert_open = 0;
    video_dsp_set_key_frame_request(NULL, NULL);
    if (g_screen_back_was) {       /* airplay_stop ended the asking: the route waits for no screen of this session */
        g_screen_back_was = 0;
        cicplay_rgb_screen_wait(0, 0);
    }
    /* The mailbox stays (never freed); no SEI for anything after this session. The plugin
     * writes enable 0 at its display stop (cicplay_rgb_stop). */
    cpr_set_stream_on(0);
    g_rgb_offered = 0;
    media_close(&s);
    g_route_on = 0;
    if (mfi)
        cp_mfi_local_free(mfi);
    g_video_ready = 0;
    g_video_need_idr = 0;
    g_mirror_session = 0;
    hidden_screen_reset();
    g_state = AIRPLAY_STATE_LISTENING;
    if (!g_result[0])
        snprintf(g_result, sizeof(g_result), "%s", g_stop ? CPL_MSG_RESULT_STOPPED : CPL_MSG_RESULT_ENDED);
    LOGI(TAG, "RESULT %s", g_result);
    status(CPL_MSG_SESSION_ENDED);
    WW("ended"); g_ww_at = 0; g_ww_run = 0;
    g_busy = 0;
    return NULL;
}

/* ---------------- exported API (CPPlugin, dlsym) ---------------- */
int cicplay_start(void)
{
    pthread_attr_t a;
    pthread_t t;
    int busy;
    pthread_mutex_lock(&g_lock);         /* called from the HMI thread and from the plugin's auto-open thread */
    busy = g_busy;
    g_busy = 1;
    pthread_mutex_unlock(&g_lock);
    if (busy)
        return 1;
    g_stop = 0;
    g_closed = 0;
    g_screen_visible = 1;
    g_result[0] = 0;
    snprintf(g_status, sizeof(g_status), "starting...");
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&a, 512 * 1024);
    if (pthread_create(&t, &a, worker, NULL) != 0) {
        g_busy = 0;
        snprintf(g_status, sizeof(g_status), "error creating thread");
        return -1;
    }
    return 0;
}

int cicplay_busy(void) { return g_busy; }

/* Non-zero once Disconnect (CICPLAY_IN_BYEBYE) asked the session to stop: the
 * cancel hook for the USB and pairing waits (usb_iphone_qnx.c). */
int cicplay_stopping(void) { return g_stop; }
void cicplay_set_status(const char *s) { status(s); }

/* The returned text may change under the caller; CPPlugin copies it at once. */
const char *cicplay_status(void) { return g_status; }
const char *cicplay_result(void) { return g_result; }

/* 1 once the phone's screen stream is running and its codec configuration has
 * arrived: the point where CPPlugin starts the CIC's video route. */
int cicplay_video_ready(void)
{
    return (g_state == AIRPLAY_STATE_ACTIVE && g_video_ready) || (g_mirror_live && g_mirror_ready);
}

/* CPPlugin (HMI thread): on = 1 once its route checks passed and audio C4 was
 * requested, 0 when it gives the route back. Returns at once; the worker opens
 * or closes the media backends within 200 ms. */
int cicplay_video_route(int on)
{
    g_route_req = on != 0;
    wake_worker();
    return 0;
}

/* CPPlugin (HMI thread): 1 while CarPlay's picture is (or is wanted) on screen,
 * 0 while hidden (background audio, another source, CIC pages over CarPlay).
 * Returns at once; the worker pauses and resumes the phone's screen stream. */
void cicplay_screen_visible(int visible)
{
    int v = visible != 0;
    if (v == g_screen_visible)
        return;
    g_screen_visible = v;
    if (!v)
        g_video_need_idr = 1;
    wake_worker();
}

/* CPPlugin (HMI thread, display start): 1 if this session offered the phone 1280x480 for the
 * native route (mailbox and BAR2 ready). The display start then calls cicplay_rgb_start (rgb_route.c);
 * when that fails the display stops with a status. */
int cicplay_rgb_offered(void) { return g_rgb_offered; }

/* CPPlugin (HMI thread, polled): 1 while the phone has the microphone open or
 * voice audio (Siri, a call, an alert; not a prompt) is queued or playing. The
 * plugin requests audio connection 0x31 while it is 1 and releases it (then
 * requests C4 again) some seconds after it went to 0. Lock-free. */
int cicplay_voice_wanted(void) { return voice_busy(); }

/* CPPlugin (HMI thread, steering-wheel telephone button): CPL_CALL_ACTIVE while
 * stream 100 "telephony" is open, CPL_CALL_RINGING while modesChanged reports
 * phoneCall=true or stream 100 "alert" is open, else CPL_CALL_IDLE. Lock-free. */
int cicplay_call_state(void)
{
    /* 2027.1.40 (car test 42: the phone button opened the recent calls while it rang, the phone's modesChanged has no
     * phoneCall state any more): iAP2's call state too. */
    if (g_ring_iap2)
        return CPL_CALL_RINGING;
    if (g_telephony_open || g_call_status)
        return CPL_CALL_ACTIVE;
    if (g_call_mode || g_alert_open)
        return CPL_CALL_RINGING;
    return CPL_CALL_IDLE;
}

/* CPPlugin (HMI thread): 1 once 0x31 is granted, 0 right before it is
 * released. FABSDS is written and FACBMIC's audio sent only while 1; on 0
 * the playback stops at once (what is still queued stays queued). Returns at
 * once. */
void cicplay_voice_connection(int on)
{
    voice_connection(on);          /* the worker logs the change (no file I/O here) */
    g_voice_conn = on != 0;
}

/* CPPlugin (HMI thread, polled): 1 while a prompt (stream 101) is queued or playing on FABNavi. The plugin requests
 * audio connection 0x58 (BMW's navigation voice: the car mixes it over the music) while it is 1 and releases it
 * a while after it went to 0. Lock-free. */
int cicplay_prompt_wanted(void) { return voice_nav_busy(); }

/* CPPlugin (HMI thread): 1 once 0x58 is granted, 0 right before it is released. FABNavi is written only while 1.
 * Returns at once. */
void cicplay_prompt_connection(int on)
{
    voice_nav_connection(on);
    dra_out_prompt(on);      /* the worker logs the change (no file I/O here) */
    g_prompt_conn = on != 0;
}

/* CPPlugin (poll thread, at Connect, before auxsrc and cicaalive): opens the DRA300's decoder 3 and closes it again,
 * nothing played. 0: it works; < 0: it does not (logged; cicplay_audio_state says FAILED until an open works). There
 * is no other sound path: the session goes on, the picture without sound. Blocks for up to a few seconds when the
 * DSP does not answer. */
int cicplay_dra300_probe(void)
{
    struct dra_out_cfg c;
    dra_out_cfg_default(&c);
    return dra_out_probe(&c) == 0 ? 0 : -1;
}

/* CPPlugin (any thread, polled): CPL_AUDIO_* (cpl_paths.h). CPL_AUDIO_DRA300_FAILED: the probe failed or decoder 3
 * failed 3 times in a row: CPPlugin shows it on the page (no other sound path). */
int cicplay_audio_state(void) { return dra_out_state(); }

/* CPPlugin (any thread): the song's title as UTF-8, "" when the phone gave none. Returns a number that changes with it. */
int cicplay_title(char *out, int size)
{
    int serial;
    size_t n;
    pthread_mutex_lock(&g_lock);
    serial = g_title_serial;
    n = strlen(g_title);
    if (n >= (size_t)size)
        n = 0;
    memcpy(out, g_title, n);
    out[n] = 0;
    pthread_mutex_unlock(&g_lock);
    return serial;
}

/* CPPlugin (any thread): CarPlay's next turn for the cluster. Returns the phone's number for the maneuver, -1 when
 * there is no guidance now, -2 when the turn's own distance has not come yet. turn: enum guidance_turn; road: UTF-8,
 * cut at a character; dist: the distance as the phone shows it with its unit ("0.3 mi"), "" if the phone sent none.
 * Road names are never logged. */
int cicplay_direction2(char *road, int size, int *turn, int *exit_no, unsigned *distance_m, char *dist, int dist_size)
{
    static const char *const units[5] = {"km", "mi", "m", "yd", "ft"};
    struct guidance_view v;
    int shown;
    size_t n;
    pthread_mutex_lock(&g_lock);
    shown = guidance_current(&g_guidance, mono_ms(), &v);
    pthread_mutex_unlock(&g_lock);
    if (!shown || size <= 0 || dist_size <= 0)
        return -1;
    if (!v.distance_fresh)
        return -2;
    dist[0] = 0;
    if (v.distance_text[0] && (int)(strlen(v.distance_text) + 4) < dist_size) {
        int lettered = 0;
        const char *c;
        for (c = v.distance_text; *c; c++)
            lettered |= (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z');
        if (lettered)                      /* the unit is in the text already */
            snprintf(dist, (size_t)dist_size, "%s", v.distance_text);
        else if (v.distance_units >= 0)
            snprintf(dist, (size_t)dist_size, "%s %s", v.distance_text, units[v.distance_units]);
    }
    n = strlen(v.road);
    if (n >= (size_t)size)
        for (n = (size_t)size - 1; n > 0 && (v.road[n] & 0xc0) == 0x80; n--)
            ;
    memcpy(road, v.road, n);
    road[n] = 0;
    *turn = (int)v.turn;
    *exit_no = v.roundabout_exit;
    *distance_m = v.distance_m;
    return v.index < 0 ? 0 : v.index;
}

/* CPPlugin (HMI thread, polled): 1 if the phone sent requestUI (OEM exit icon selected)
 * since the last call, clearing the pending flag; 0 otherwise. */
int cicplay_take_request_ui(void)
{
    int pending;
    pthread_mutex_lock(&g_lock);
    pending = g_request_ui;
    g_request_ui = 0;
    pthread_mutex_unlock(&g_lock);
    return pending;
}

/* Plugin thread (HMI). Queues the input and returns at once: 0 queued, -1
 * dropped (no session, or the queue is full; a tilt release is never dropped
 * for a full queue). */
int cicplay_input(int kind, int a, int b)
{
    int rc = -1;
    if (kind == CICPLAY_IN_BYEBYE) {
        g_stop = 1;
        wake_worker();
        return 0;
    }
    if (kind != CICPLAY_IN_KNOB && kind != CICPLAY_IN_TILT && kind != CICPLAY_IN_BUTTON &&
        kind != CICPLAY_IN_LOCATION && kind != CICPLAY_IN_REQUEST_UI && kind != CICPLAY_IN_QUEUE)
        return -1;
    if (kind == CICPLAY_IN_REQUEST_UI && !request_ui_url(a))
        return -1;
    pthread_mutex_lock(&g_inq_lock);
    if (g_inq_run && g_inq_head - g_inq_tail < INPUT_QUEUE) {
        struct input_event *e = &g_inq[g_inq_head % INPUT_QUEUE];
        memset(e, 0, sizeof(*e));
        e->kind = kind;
        e->a = a;
        e->b = b;
        if (kind == CICPLAY_IN_QUEUE) {     /* the recent calls or the songs: as the list showed it when pushed */
            pthread_mutex_lock(&g_np_lock);
            e->b = ring_shown() ? 2 : call_shown() ? 3 : calls_shown() ? 1 : 0;
            if (e->b == 1 && a >= 0 && a < g_rc_n) {   /* 2027.1.40: the call screen at once, not the song until the phone says "sending" */
                snprintf(g_call_name, sizeof g_call_name, "%s", g_rc[a].name[0] ? g_rc[a].name : g_rc[a].number);
                g_call_status = 1;
                g_call_start_ms = 0;
                g_call_quiet_ms = mono_ms();       /* no call audio within 10 s (the call did not start): it goes */
            }
            g_calls_ms = 0;
            pthread_mutex_unlock(&g_np_lock);
        }
        e->at_us = il_now_us();
        if (kind == CICPLAY_IN_LOCATION) {
            e->loc.lat = a;
            e->loc.lon = b;
        }
        g_inq_head++;
        pthread_cond_signal(&g_inq_cond);
        rc = 0;
    } else if (g_inq_run && kind == CICPLAY_IN_TILT && !a && !b) {
        g_inq_rest = 1;
        g_inq_rest_at = g_inq_head;
        rc = 0;
    }
    pthread_mutex_unlock(&g_inq_lock);
    if (rc != 0 && kind == CICPLAY_IN_TILT)
        LOGW(TAG, "tilt a=%d b=%d dropped: no session or queue full", a, b);
    return rc;
}

/* Plugin thread (HMI). Queues an extended GPS fix (lat/lon + optional
 * altitude, speed, course, HDOP, UTC) and returns at once: 0 queued, -1
 * dropped (NULL, no session, or queue full). */
/* Plugin thread (HMI): a value for the BMW Status page (enum cp_car_value). */
void cicplay_car(int what, int v) { cp_carstatus_set((enum cp_car_value)what, v); }

int cicplay_location(const struct cpl_location *loc)
{
    int rc = -1;
    if (!loc)
        return -1;
    cp_carstatus_location(loc->lat, loc->lon);
    pthread_mutex_lock(&g_inq_lock);
    if (g_inq_run && g_inq_head - g_inq_tail < INPUT_QUEUE) {
        struct input_event *e = &g_inq[g_inq_head % INPUT_QUEUE];
        memset(e, 0, sizeof(*e));
        e->kind = CICPLAY_IN_LOCATION;
        e->loc = *loc;
        g_inq_head++;
        pthread_cond_signal(&g_inq_cond);
        rc = 0;
    }
    pthread_mutex_unlock(&g_inq_lock);
    return rc;
}

/* ---------------- USB watch, for auto-open (CPPlugin) ---------------- */
static volatile unsigned g_arrivals = 0;
static void on_apple_arrived(void *user)
{
    (void)user;
    g_arrivals++;
}

static volatile int g_rtl_watch;         /* the dongle's watch is wanted */

/* io-usb is restarted (usb_qnx.c, a wired Connect after USB hung): the dongle's watch has its own connection to it. */
static void on_usb_restart(int up)
{
    if (!g_rtl_watch)
        return;
    if (!up)
        cp_rtl_qnx_watch_stop();
    else if (cp_rtl_qnx_watch_start(on_apple_arrived, NULL) != 0)
        LOGW(TAG, "no watch for the wireless dongle after the io-usb restart");
}

/* Starts watching io-usb for an Apple phone or RTL8821CU wireless dongle.
 * 0, or -1 if io-usb cannot be reached. */
int cicplay_watch_start(void)
{
    log_setup();
    int rc_apple = cp_usb_qnx_watch_start(on_apple_arrived, NULL);
    int rc_rtl = cp_rtl_qnx_watch_start(on_apple_arrived, NULL);
    g_rtl_watch = rc_rtl == 0;
    int rc = (rc_apple == 0 || rc_rtl == 0) ? 0 : -1;
    LOGI(TAG, "USB watch %s (apple=%d rtl=%d)", rc == 0 ? "started" : "failed", rc_apple, rc_rtl);
    return rc;
}
void cicplay_watch_stop(void)
{
    cp_usb_qnx_watch_stop();
    g_rtl_watch = 0;
    cp_rtl_qnx_watch_stop();
}
/* Counts attaches of an Apple phone or RTL8821CU dongle since the watch started: CPPlugin polls it. */
int cicplay_arrivals(void) { return (int)g_arrivals; }
/* 1 if an Apple phone or RTL8821CU wireless dongle is attached now. */
int cicplay_apple_present(void) { return cp_usb_qnx_apple_present() || cp_rtl_qnx_present(); }
/* 1 if an Apple phone is attached by cable now (the dongle not counted): a Connect now goes wired. */
int cicplay_wired_present(void) { return cp_usb_qnx_apple_present(); }
/* 1 if USB hung in the last session: the next Connect restarts io-usb first. CPPlugin then connects again by itself. */
int cicplay_usb_hung(void) { return cp_usb_qnx_dead(); }
/* 1 if the last session ended because its Wi-Fi dongle was unplugged: CPPlugin connects again when it is back. */
int cicplay_dongle_lost(void) { return g_dongle_lost; }

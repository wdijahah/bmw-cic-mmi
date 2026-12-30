/*
 * The store behind cpl_meta.h: the iAP2 control threads merge 0x5001 into a
 * private copy (g_write), then publish it with one memcpy under g_publish.
 * Readers only try g_publish, so they never wait.
 *
 * The phone's signal (0x4158) and calls (0x4155) go the same way, to
 * cicplay_phone_get (cicplay_phone.h); cicplay_phone_request is held here.
 *
 * The log (tag "meta") shows the decoded fields: Now Playing when its text or
 * state changes, and the first time each unknown parameter id is seen. Texts
 * (titles, artists, albums) are logged as their length only.
 */
#include "cpl_meta.h"
#include "cpl_meta_iap2.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "cp_log.h"
#include "iap2/iap2_messages.h"
#include "iap2/iap2_meta.h"
#include "iap2/iap2_wire.h"

#define TAG "meta"
#define NOW_PLAYING_LOG_MS 1000 /* at most one Now Playing line a second */
#define NO_LINK (-1)
#define REQUEST_MS 2000u /* the session loop takes one within a round: an older one is not acted on later */

int cicplay_busy(void); /* cicplay.c */

static pthread_mutex_t g_write = PTHREAD_MUTEX_INITIALIZER;   /* the fields below */
static pthread_mutex_t g_publish = PTHREAD_MUTEX_INITIALIZER; /* g_*_pub */

static struct cpl_now_playing g_np, g_np_pub;
static int g_inited;
static int g_data_link = NO_LINK; /* the link the data came from */

/* The phone. g_phone is written under g_write and g_publish, read under g_publish. */
static struct cicplay_phone g_phone = {.version = CICPLAY_PHONE_VERSION, .bars = -1};
static int g_phone_link = NO_LINK;           /* g_write: the link the signal came from */
/* The phone's calls by CallUUID (g_write): two, as call waiting has; g_phone holds the one of them to show. */
static struct call_slot {
    char uuid[40];
    uint8_t state, direction;
    char name[CICPLAY_PHONE_TEXT], number[CICPLAY_PHONE_TEXT];
    unsigned stamp;                          /* of its last update */
} g_calls[2];
static unsigned g_call_stamp;
static int g_call_link = NO_LINK;            /* g_write */
static unsigned g_linked;                    /* g_publish: bit per subscribed link that takes requests */
static int g_request;                        /* g_publish, with its time and number */
static uint32_t g_request_ms;
static char g_request_number[CICPLAY_PHONE_TEXT];
static char g_shown_uuid[40];                /* g_publish: the CallUUID of the call in g_phone */
static char g_request_uuid[40];              /* g_publish: the call an accept or end was asked for, */
static uint8_t g_request_state;              /* and its state then */

/* Logging state. */
static uint32_t g_np_logged_ms;
static int g_np_log_pending;
static unsigned g_np_count, g_refused, g_truncated;
/* Unknown parameter ids already logged: 0x5001 media, playback, top level.
 * Ids >= 64 share the last bit. */
static uint64_t g_unknown_seen[3];

uint32_t cpl_meta_now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}

uint32_t cpl_meta_position_ms(const struct cpl_now_playing *np)
{
    return iap2_now_playing_position(np, cpl_meta_now_ms());
}

static uint32_t next_seq(uint32_t seq)
{
    return seq + 1 ? seq + 1 : 1;
}

/* g_write held. */
static void empty_state(void)
{
    uint32_t np_seq = g_np.seq;
    memset(&g_np, 0, sizeof(g_np));
    g_np.seq = np_seq;
    g_np.artwork_id = 0xFF;
    g_data_link = NO_LINK;
    g_np_log_pending = 0;
    g_np_count = g_refused = g_truncated = 0;
    memset(g_unknown_seen, 0, sizeof(g_unknown_seen));
    g_inited = 1;
}

/* g_write held. */
static void publish_now_playing(void)
{
    g_np.seq = next_seq(g_np.seq);
    pthread_mutex_lock(&g_publish);
    g_np_pub = g_np;
    pthread_mutex_unlock(&g_publish);
}

int cpl_meta_get_now_playing(struct cpl_now_playing *out)
{
    int rc = 0;
    if (pthread_mutex_trylock(&g_publish) != 0)
        return -1;
    if (out->seq != g_np_pub.seq) {
        *out = g_np_pub;
        rc = 1;
    }
    pthread_mutex_unlock(&g_publish);
    return rc;
}

/* ---------------- The phone ---------------- */

/* A string parameter, cut at a UTF-8 boundary to fit dst; dst stays as it is without one, or with one that has no NUL. */
static void take_string(const uint8_t *body, size_t len, uint16_t id, char *dst, size_t size)
{
    struct iap2_param p;
    if (iap2_param_find(body, len, id, &p) <= 0 || !p.len || p.data[p.len - 1])
        return;
    size_t n = strlen((const char *)p.data);
    if (n >= size) {
        n = size - 1;
        while (n && (p.data[n] & 0xC0) == 0x80)
            n--;
    }
    memcpy(dst, p.data, n);
    dst[n] = '\0';
}

/* CommunicationsUpdate: 0 SignalStrength (u8, 0..5 bars), 4 CarrierName. Ids as in catplay's iap2.rs. */
static void on_communications(enum iap2_link link, const uint8_t *body, size_t len)
{
    struct iap2_param p;
    uint8_t v;
    char carrier[CICPLAY_PHONE_TEXT];
    pthread_mutex_lock(&g_write);
    memcpy(carrier, g_phone.carrier, sizeof(carrier)); /* what an update leaves out stays */
    int bars = g_phone.bars;
    take_string(body, len, 4, carrier, sizeof(carrier));
    if (iap2_param_find(body, len, 0, &p) > 0 && iap2_param_u8(&p, &v) == 0) {
        bars = v <= 5 ? v : -1;
        LOGI(TAG, "communications: signal strength %u", (unsigned)v);
    }
    g_phone_link = (int)link;
    pthread_mutex_lock(&g_publish);
    g_phone.bars = (int8_t)bars;
    memcpy(g_phone.carrier, carrier, sizeof(carrier));
    pthread_mutex_unlock(&g_publish);
    pthread_mutex_unlock(&g_write);
}

/* g_write held. A ringing call over one being set up, over the talking one, over a held one; of two alike the newer. */
static void publish_call(void)
{
    static const uint8_t rank[] = {0, 4, 5, 4, 3, 2, 1}; /* by call_state */
    static const struct call_slot none;
    const struct call_slot *best = &none;
    for (int i = 0; i < 2; i++) {
        const struct call_slot *s = &g_calls[i];
        if (rank[s->state] > rank[best->state] || (s->state && rank[s->state] == rank[best->state] && s->stamp > best->stamp))
            best = s;
    }
    pthread_mutex_lock(&g_publish);
    g_phone.call_state = best->state;
    g_phone.direction = best->direction;
    memcpy(g_phone.name, best->name, sizeof(g_phone.name));
    memcpy(g_phone.number, best->number, sizeof(g_phone.number));
    memcpy(g_shown_uuid, best->uuid, sizeof(g_shown_uuid));
    pthread_mutex_unlock(&g_publish);
}

/* CallStateUpdate: 0 RemoteID, 1 DisplayName, 2 Status, 3 Direction, 4 CallUUID (ids and values as in catplay's
 * iap2.rs). */
static void on_call_state(enum iap2_link link, const uint8_t *body, size_t len)
{
    struct iap2_param p;
    uint8_t state, direction;
    char uuid[sizeof(g_calls[0].uuid)] = "";
    if (iap2_param_find(body, len, 2, &p) <= 0 || iap2_param_u8(&p, &state) != 0 ||
        state > CICPLAY_PHONE_DISCONNECTING) {
        LOGW(TAG, "call state: no usable status, ignored");
        return;
    }
    take_string(body, len, 4, uuid, sizeof(uuid));
    pthread_mutex_lock(&g_write);
    struct call_slot *s = NULL, *spare = NULL;
    for (int i = 0; i < 2; i++) {
        if (g_calls[i].state && strcmp(uuid, g_calls[i].uuid) == 0)
            s = &g_calls[i];
        else if (!spare || !g_calls[i].state || (spare->state && g_calls[i].stamp < spare->stamp))
            spare = &g_calls[i];
    }
    if (state == CICPLAY_PHONE_IDLE) {
        if (s)
            memset(s, 0, sizeof(*s)); /* another call's end leaves these */
    } else {
        if (!s) { /* a third call takes the slot not heard of longest */
            s = spare;
            memset(s, 0, sizeof(*s));
            memcpy(s->uuid, uuid, sizeof(uuid));
        }
        s->state = state; /* what an update leaves out stays */
        s->stamp = ++g_call_stamp;
        if (iap2_param_find(body, len, 3, &p) > 0 && iap2_param_u8(&p, &direction) == 0 && direction <= 2)
            s->direction = direction;
        take_string(body, len, 1, s->name, sizeof(s->name));
        take_string(body, len, 0, s->number, sizeof(s->number));
        g_call_link = (int)link;
    }
    publish_call();
    LOGI(TAG, "call state: status %u direction %u name=%u B number=%u B", (unsigned)g_phone.call_state,
         (unsigned)g_phone.direction, cp_log_len(g_phone.name), cp_log_len(g_phone.number));
    pthread_mutex_unlock(&g_write);
}

/* g_write held. */
static void clear_signal(void)
{
    g_phone_link = NO_LINK;
    pthread_mutex_lock(&g_publish);
    g_phone.bars = -1;
    memset(g_phone.carrier, 0, sizeof(g_phone.carrier));
    pthread_mutex_unlock(&g_publish);
}

/* g_write held. */
static void clear_call(void)
{
    memset(g_calls, 0, sizeof(g_calls));
    g_call_link = NO_LINK;
    publish_call();
}

void cpl_meta_link_ready(enum iap2_link link)
{
    if (link == IAP2_LINK_BLUETOOTH)
        return; /* requests go over the USB or the tunnel link */
    pthread_mutex_lock(&g_publish);
    g_linked |= 1u << link;
    pthread_mutex_unlock(&g_publish);
}

/* The link's requests end with it, and one still pending. */
static void link_gone(unsigned links)
{
    pthread_mutex_lock(&g_publish);
    g_linked &= ~links;
    if (!g_linked)
        g_request = 0;
    pthread_mutex_unlock(&g_publish);
}

int cicplay_phone_get(struct cicplay_phone *out, uint32_t size)
{
    if (!out || !cicplay_busy() || pthread_mutex_trylock(&g_publish) != 0)
        return -1;
    struct cicplay_phone p = g_phone;
    p.linked = g_linked != 0;
    memcpy(out, &p, size < sizeof(p) ? size : sizeof(p));
    pthread_mutex_unlock(&g_publish);
    return 0;
}

int cicplay_phone_request(int what, const char *number)
{
    if (what < CICPLAY_PHONE_DIAL || what > CICPLAY_PHONE_END)
        return -1;
    if (what != CICPLAY_PHONE_DIAL)
        number = "";
    else if (!number || !number[0] || strlen(number) >= CICPLAY_PHONE_TEXT ||
             number[strspn(number, "0123456789+*#")])
        return -1;
    int rc = -1;
    pthread_mutex_lock(&g_publish);
    int no_call = what == CICPLAY_PHONE_ACCEPT ? g_phone.call_state != CICPLAY_PHONE_RINGING
                  : what == CICPLAY_PHONE_END && g_phone.call_state == CICPLAY_PHONE_IDLE;
    if (g_linked && !no_call) {
        g_request = what;
        g_request_state = g_phone.call_state;
        memcpy(g_request_uuid, g_shown_uuid, sizeof(g_request_uuid));
        g_request_ms = cpl_meta_now_ms();
        snprintf(g_request_number, sizeof(g_request_number), "%s", number);
        rc = 0;
    }
    pthread_mutex_unlock(&g_publish);
    return rc;
}

int cpl_meta_take_request(char number[CICPLAY_PHONE_TEXT])
{
    pthread_mutex_lock(&g_publish);
    int what = cpl_meta_now_ms() - g_request_ms <= REQUEST_MS ? g_request : 0;
    memcpy(number, g_request_number, CICPLAY_PHONE_TEXT);
    /* A Drop for a ringing call that has gone would hang up the one talking. An END for a call of ours holds
       while it goes from dialling to talking. */
    if ((what == CICPLAY_PHONE_ACCEPT || what == CICPLAY_PHONE_END) &&
        (strcmp(g_request_uuid, g_shown_uuid) ||
         (g_request_state != g_phone.call_state &&
          (what == CICPLAY_PHONE_ACCEPT || g_request_state == CICPLAY_PHONE_RINGING))))
        what = 0;
    g_request = 0;
    pthread_mutex_unlock(&g_publish);
    return what;
}

/* ---------------- Log ---------------- */

static void log_report(const char *what, const struct iap2_meta_report *r)
{
    g_truncated += r->truncated; /* counted for the "cleared" line, not logged each time */
    if (r->refused) {
        g_refused += r->refused;
        LOGW(TAG, "%s: %u parameter(s) refused (wrong size, or a string without its NUL), last id %u", what,
             r->refused, (unsigned)r->refused_id);
    }
    if (r->unknown) {
        unsigned id = r->unknown_id & 0xFF;
        unsigned t = (r->unknown_id >> 8) & 3; /* the group, in the high byte */
        if (t > 2)
            t = 2;
        uint64_t bit = (uint64_t)1 << (id < 63 ? id : 63);
        if (!(g_unknown_seen[t] & bit)) {
            g_unknown_seen[t] |= bit;
            LOGI(TAG, "%s: unknown parameter %u (group %u, %u bytes) skipped", what, id,
                 (unsigned)(r->unknown_id >> 8), (unsigned)r->unknown_len);
        }
    }
}

static void log_now_playing(uint32_t now)
{
    if (!CP_LOG_ON(CP_LOG_INFO))
        return;
    LOGI(TAG,
         "now playing: state=%u title=%u B artist=%u B album=%u B app=\"%s\" duration=%lums "
         "elapsed=%lums artwork=%u (%u updates)",
         (unsigned)g_np.state, cp_log_len(g_np.title), cp_log_len(g_np.artist),
         cp_log_len(g_np.album), g_np.app,
         (unsigned long)g_np.duration_ms, (unsigned long)iap2_now_playing_position(&g_np, now),
         (unsigned)g_np.artwork_id, g_np_count);
    g_np_logged_ms = now;
    g_np_log_pending = 0;
}

/* ---------------- Writer ---------------- */

void cpl_meta_on_iap2_message(void *user, enum iap2_link link, uint16_t message_id,
                              const uint8_t *body, size_t len)
{
    struct iap2_meta_report r;
    uint32_t now;
    int rc;
    (void)user;
    if (message_id == IAP2_MSG_COMMUNICATIONS_UPDATE)
        on_communications(link, body, len);
    if (message_id == IAP2_MSG_CALL_STATE_UPDATE)
        on_call_state(link, body, len);
    if (message_id != IAP2_MSG_NOW_PLAYING_UPDATE)
        return;
    memset(&r, 0, sizeof(r));
    now = cpl_meta_now_ms();

    pthread_mutex_lock(&g_write);
    if (!g_inited)
        empty_state();
    g_data_link = (int)link;
    /* Text and state changes are logged; the position alone is not. */
    uint32_t text = (1u << 1) | (1u << 4) | (1u << 6) | (1u << 12) | (1u << 26);
    g_np_count++;
    rc = iap2_now_playing_merge(&g_np, body, len, now, &r);
    if (rc < 0) {
        LOGW(TAG, "now playing: malformed update (%lu bytes) ignored", (unsigned long)len);
    } else {
        log_report("now playing", &r);
        if (rc > 0) {
            publish_now_playing();
            if ((r.changed & text) || (r.changed_playback & ~(1u << 1)))
                g_np_log_pending = 1;
            if (g_np_log_pending && now - g_np_logged_ms >= NOW_PLAYING_LOG_MS)
                log_now_playing(now);
        }
    }
    pthread_mutex_unlock(&g_write);
}

/* g_write held. */
static void reset_locked(void)
{
    int had = g_np.valid;
    if (had)
        LOGI(TAG, "cleared (%u now playing updates, %u refused, %u strings cut to fit)",
             g_np_count, g_refused, g_truncated);
    empty_state();
    if (had)
        publish_now_playing();
}

void cpl_meta_reset(void)
{
    pthread_mutex_lock(&g_write);
    reset_locked();
    clear_signal();
    clear_call();
    link_gone(~0u);
    pthread_mutex_unlock(&g_write);
}

void cpl_meta_link_closed(enum iap2_link link)
{
    pthread_mutex_lock(&g_write);
    if (g_data_link == NO_LINK || g_data_link == (int)link)
        reset_locked();
    if (g_phone_link == (int)link)
        clear_signal();
    if (g_call_link == (int)link)
        clear_call();
    link_gone(1u << link);
    pthread_mutex_unlock(&g_write);
}

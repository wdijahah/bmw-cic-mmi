/* The songs heard since CarPlay began, for the cluster's list where the app tells iOS no queue (Spotify, YouTube Music,
 * VLC ... : "0 of 0"). The list is then: the songs heard, oldest first, the one that plays, and "Next track".
 *
 * A song goes into the list when another one begins. Going back to the song before (the phone's "previous", or a pick in
 * the list) takes it out again, so the list follows the app's own way back. Another app starts a new list.
 * A pick of a song heard before: "previous" is pressed until that title plays, one press at a time, each after the title
 * has had time to change; the first press of an app may only start the song that plays again, so one press more is
 * allowed. It gives up after a few presses too many or some seconds, and never presses while a call or Siri has the phone
 * (the caller checks that). Titles are never logged.
 * No locks, no calls: the caller holds its own lock. */
#ifndef NP_HISTORY_H
#define NP_HISTORY_H
#include <string.h>

enum { NPH_MAX = 25, NPH_TITLE = 64, NPH_PRESS_MS = 1300, NPH_TURN_MS = 700 };
struct np_history {
    int n;                                 /* songs heard, t[0] the oldest */
    char t[NPH_MAX][NPH_TITLE];
    char cur[NPH_TITLE];                   /* the last song with a title */
    char app[32];
    struct {
        int on, presses, max;              /* presses so far, at most max */
        long until, pressed_ms, changed_ms;
        char target[NPH_TITLE], seen[NPH_TITLE];
    } walk;
};

static void nph_copy(char *to, const char *from, size_t cap)
{
    size_t n = 0;
    for (; from[n] && n + 1 < cap; n++)
        to[n] = from[n];
    while (n && ((unsigned char)from[n] & 0xc0) == 0x80)  /* cut in a character: before its first byte */
        n--;
    to[n] = '\0';
}
/* Compares as stored: titles longer than NPH_TITLE - 1 bytes are cut the same way on both sides. */
static int nph_same(const char *stored, const char *title)
{
    char t[NPH_TITLE];
    nph_copy(t, title, sizeof(t));
    return strcmp(stored, t) == 0;
}
static void nph_clear(struct np_history *h)
{
    memset(h, 0, sizeof(*h));
}
/* The app that plays (iAP2 0x5001 1/7). Another one: a new list. */
static void nph_app(struct np_history *h, const char *app)
{
    if (!app[0] || nph_same(h->app, app))
        return;
    nph_clear(h);
    nph_copy(h->app, app, sizeof(h->app));
}
/* The title now (the phone sends a track without a title at times: that changes nothing). */
static void nph_track(struct np_history *h, const char *now)
{
    if (!now[0] || nph_same(h->cur, now))
        return;
    if (h->n && nph_same(h->t[h->n - 1], now))          /* back to the song before */
        h->n--;
    else if (h->cur[0]) {
        if (h->n == NPH_MAX) {
            memmove(h->t[0], h->t[1], sizeof(h->t[0]) * (NPH_MAX - 1));
            h->n--;
        }
        memcpy(h->t[h->n++], h->cur, NPH_TITLE);
    }
    nph_copy(h->cur, now, NPH_TITLE);
}
/* The list: entries 0 .. n-1 heard, n the one that plays, n+1 "Next track". 0 if nothing plays with a title. */
static int nph_view(const struct np_history *h, const char *playing, int *index, int *count)
{
    if (!playing[0])
        return 0;
    *index = h->n;
    *count = h->n + 2;
    return 1;
}
static const char *nph_title(const struct np_history *h, int i, const char *playing)
{
    if (i >= 0 && i < h->n)
        return h->t[i];
    if (i == h->n)
        return playing;
    if (i == h->n + 1)
        return "Next track";
    return "";
}
/* Entry i was picked. 1: press next once; 2: walking back has begun (nph_walk presses); 0: nothing to do. */
static int nph_pick(struct np_history *h, int i, const char *playing, long now)
{
    if (i == h->n + 1)
        return 1;
    if (i < 0 || i >= h->n)
        return 0;
    h->walk.on = 1;
    h->walk.presses = 0;
    h->walk.max = h->n - i + 2;
    h->walk.until = now + (long)h->walk.max * NPH_PRESS_MS + 4000;
    h->walk.pressed_ms = now - NPH_PRESS_MS;            /* the first press at once */
    h->walk.changed_ms = now;
    nph_copy(h->walk.target, h->t[i], NPH_TITLE);
    nph_copy(h->walk.seen, playing, NPH_TITLE);
    return 2;
}
/* Every few hundred ms. 1: press previous now. 0: nothing. Sets *done to 1 (there), -1 (given up) when a walk ends. */
static int nph_walk(struct np_history *h, const char *playing, long now, int *done)
{
    *done = 0;
    if (!h->walk.on)
        return 0;
    if (nph_same(h->walk.target, playing)) {
        h->walk.on = 0;
        *done = 1;
        return 0;
    }
    if (!nph_same(h->walk.seen, playing)) {             /* another song: give it a moment before the next press */
        nph_copy(h->walk.seen, playing, NPH_TITLE);
        h->walk.changed_ms = now;
    }
    if (now >= h->walk.until || (h->walk.presses >= h->walk.max && now - h->walk.pressed_ms >= NPH_PRESS_MS)) {
        h->walk.on = 0;
        *done = -1;
        return 0;
    }
    if (h->walk.presses >= h->walk.max || now - h->walk.pressed_ms < NPH_PRESS_MS ||
        now - h->walk.changed_ms < NPH_TURN_MS)
        return 0;
    h->walk.presses++;
    h->walk.pressed_ms = now;
    return 1;
}
#endif

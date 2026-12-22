/* np_history.h on the PC: the songs heard and the walk back. cc -I../src/cic test_np_history.c */
#include <stdio.h>
#include <string.h>
#include "cic/np_history.h"

static int g_fail, g_checks;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static struct np_history h;
static char playing[128];
static void play(const char* t) { strcpy(playing, t); nph_track(&h, playing); }

/* Runs the walk with a phone that goes one song back per press after 300 ms; the first press of the app only restarts. */
static int walk(int restart_first, long* t_end) {
    long now = 1000; int presses = 0, done = 0, pending = 0, restarted = !restart_first; long due = 0;
    while (now < 60000) {
        if (pending && now >= due) {
            pending = 0;
            if (!restarted) restarted = 1;
            else if (h.n) play(h.t[h.n - 1]);            /* the app's own way back */
        }
        if (nph_walk(&h, playing, now, &done)) { ++presses; pending = 1; due = now + 300; }
        if (done) break;
        now += 200;
    }
    *t_end = now;
    return done * 100 + presses;
}

int main(void) {
    int i, c;
    nph_clear(&h); playing[0] = 0;
    nph_app(&h, "Spotify");
    CHECK(!nph_view(&h, playing, &i, &c));                /* nothing plays yet */
    play("Song A");
    CHECK(nph_view(&h, playing, &i, &c) && i == 0 && c == 2);
    CHECK(!strcmp(nph_title(&h, 0, playing), "Song A") && !strcmp(nph_title(&h, 1, playing), "Next track"));
    play("Song B"); play("Song C");
    CHECK(nph_view(&h, playing, &i, &c) && i == 2 && c == 4);
    CHECK(!strcmp(nph_title(&h, 0, playing), "Song A") && !strcmp(nph_title(&h, 1, playing), "Song B"));
    CHECK(!strcmp(nph_title(&h, 2, playing), "Song C") && !strcmp(nph_title(&h, 3, playing), "Next track"));
    play("Song B");                                       /* previous: C is no longer heard, B is no longer "before" */
    CHECK(h.n == 1 && !strcmp(h.t[0], "Song A"));
    play("");                                             /* a track without a title for a moment */
    play("Song D");
    CHECK(h.n == 2 && !strcmp(h.t[1], "Song B"));          /* B is kept although "" came in between */
    play("Song D");                                       /* the same again: nothing */
    CHECK(h.n == 2);
    nph_app(&h, "Spotify");                               /* the same app: kept */
    CHECK(h.n == 2);
    nph_app(&h, "YouTube Music");                         /* another: a new list */
    CHECK(h.n == 0);
    /* at most NPH_MAX, the oldest goes */
    nph_clear(&h); playing[0] = 0;
    for (int k = 0; k < NPH_MAX + 5; ++k) { char t[16]; sprintf(t, "S%d", k); play(t); }
    CHECK(h.n == NPH_MAX && !strcmp(h.t[0], "S4") && !strcmp(h.t[NPH_MAX - 1], "S28"));
    /* a long UTF-8 title is cut at a whole character and still matches itself */
    {
        char longt[200] = ""; for (int k = 0; k < 40; ++k) strcat(longt, "\xc3\xa9");   /* 80 bytes of é */
        nph_clear(&h); playing[0] = 0; play(longt); play("x");
        CHECK(h.n == 1 && strlen(h.t[0]) == 62 && nph_same(h.t[0], longt));
        play(longt);                                      /* back to it: matched although cut */
        CHECK(h.n == 0);
    }
    /* picks */
    nph_clear(&h); playing[0] = 0;
    play("A"); play("B"); play("C"); play("D");          /* heard A B C, D plays */
    CHECK(nph_pick(&h, 4, playing, 0) == 1);              /* "Next track" */
    CHECK(nph_pick(&h, 3, playing, 0) == 0);              /* the one that plays */
    CHECK(nph_pick(&h, 9, playing, 0) == 0);
    long end; int r;
    CHECK(nph_pick(&h, 1, playing, 1000) == 2);           /* B: two back */
    r = walk(0, &end);
    CHECK(r == 102 && !strcmp(playing, "B") && h.n == 1);
    printf("  walk to B, phone without restart: result %d, %ld ms\n", r, end - 1000);
    play("C"); play("D");                                 /* heard A B C again */
    CHECK(nph_pick(&h, 0, playing, 1000) == 2);           /* A: three back, the first press only restarts */
    r = walk(1, &end);
    CHECK(r == 104 && !strcmp(playing, "A") && h.n == 0);
    printf("  walk to A, first press restarts: result %d, %ld ms\n", r, end - 1000);
    /* a phone that does not go back: gives up */
    play("B"); play("C");
    CHECK(nph_pick(&h, 0, playing, 1000) == 2);
    {
        long now = 1000; int done = 0, presses = 0;
        while (now < 60000 && !done) { presses += nph_walk(&h, playing, now, &done); now += 200; }
        CHECK(done == -1 && presses == 4);
        printf("  phone that does not go back: gave up after %d presses, %ld ms\n", presses, now - 1000);
    }
    printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail != 0;
}

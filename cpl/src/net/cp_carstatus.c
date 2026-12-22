#include "cp_carstatus.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef TANK_TXT
#define TANK_TXT CPL_TANK_TXT
#define TANK_SEEN_TXT CPL_TANK_SEEN_TXT
#endif
#define REFUEL 10                    /* litres: this much more than last time is a visit to the pump */

/* Rows as CPL_LANG_* (cpl_i18n.h). */
static const struct texts {
    const char *code, *as_of, *range, *fuel, *trunk_top, *trunk, *open, *closed, *mileage, *location, *map;
    const char *thousands, *date;
} kTexts[] = {
    {"en", "As of", "Range", "Fuel", "Trunk/roof", "Trunk", "Open", "Closed", "Odometer", "Location", "Open location in Maps", ",", "%Y-%m-%d %H:%M"},
    {"de", "Stand", "Reichweite", "Tank", "Kofferraum/Verdeck", "Kofferraum", "Offen", "Geschlossen", "Kilometerstand", "Standort", "Standort in Karten öffnen", "’", "%d.%m.%Y, %H:%M"},
    {"fr", "État au", "Autonomie", "Réservoir", "Coffre/capote", "Coffre", "Ouvert", "Fermé", "Kilométrage", "Position", "Ouvrir la position dans Plans", " ", "%d/%m/%Y, %H:%M"},
    {"it", "Aggiornato al", "Autonomia", "Serbatoio", "Bagagliaio/capote", "Bagagliaio", "Aperto", "Chiuso", "Chilometraggio", "Posizione", "Apri la posizione in Mappe", ".", "%d/%m/%Y, %H:%M"},
    {"es", "Actualizado", "Autonomía", "Depósito", "Maletero/capota", "Maletero", "Abierto", "Cerrado", "Kilometraje", "Ubicación", "Abrir ubicación en Mapas", ".", "%d/%m/%Y, %H:%M"},
    {"nl", "Stand", "Actieradius", "Tank", "Kofferbak/kap", "Kofferbak", "Open", "Gesloten", "Kilometerstand", "Locatie", "Locatie openen in Kaarten", ".", "%d-%m-%Y, %H:%M"},
    {"pt", "Atualizado", "Autonomia", "Depósito", "Bagageira/capota", "Bagageira", "Aberto", "Fechado", "Quilometragem", "Localização", "Abrir localização no Mapas", ".", "%d/%m/%Y, %H:%M"},
    {"pl", "Stan z", "Zasięg", "Paliwo", "Bagażnik/dach", "Bagażnik", "Otwarte", "Zamknięte", "Przebieg", "Lokalizacja", "Otwórz lokalizację w Mapach", " ", "%d.%m.%Y, %H:%M"},
};
#define LANGS ((int)(sizeof(kTexts) / sizeof(kTexts[0])))

static const char kStyle[] =
    ":root{--bg:#f2f2f7;--card:#fff;--text:#000;--sub:#6a6a70;--line:#e1e1e6;--bar:#e5e5ea;--fill:#248a3d;--link:#0066cc;--warn:#b25000}\n"
    "@media(prefers-color-scheme:dark){:root{--bg:#000;--card:#1c1c1e;--text:#fff;--sub:#a0a0a7;--line:#38383a;--bar:#3a3a3c;--fill:#30d158;--link:#409cff;--warn:#ff9f0a}}\n"
    "*{box-sizing:border-box;margin:0}\n"
    "body{font:17px/1.35 -apple-system,system-ui,sans-serif;background:var(--bg);color:var(--text);padding:24px 16px 32px;-webkit-text-size-adjust:100%}\n"
    "main{max-width:480px;margin:0 auto}\n"
    "h1{font-size:34px;line-height:1.15;font-weight:700}\n"
    ".sub{color:var(--sub);font-size:15px}\n"
    ".card{background:var(--card);border-radius:20px;padding:16px;margin-top:16px}\n"
    ".big{font-size:44px;line-height:1.1;font-weight:600;font-variant-numeric:tabular-nums}\n"
    ".big small{font-size:20px;font-weight:500;color:var(--sub)}\n"
    ".bar{height:10px;border-radius:5px;background:var(--bar);margin:14px 0 8px;overflow:hidden}\n"
    ".bar i{display:block;height:100%;border-radius:5px;background:var(--fill)}\n"
    ".row{display:flex;justify-content:space-between;gap:16px;padding:12px 0;border-top:1px solid var(--line)}\n"
    ".row:first-child{border-top:0;padding-top:0}\n"
    ".row:last-child{padding-bottom:0}\n"
    ".row span{color:var(--sub)}\n"
    ".row b{font-weight:500;text-align:right;font-variant-numeric:tabular-nums}\n"
    ".open{color:var(--warn)}\n"
    "a.map{display:block;margin-top:16px;padding:15px;border-radius:20px;background:var(--card);color:var(--link);font-weight:600;text-align:center;text-decoration:none}\n";

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_value[CP_CAR_VALUES] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 0, 0, 0};
static int g_fuel_most;              /* since the start, litres */
static int g_lat, g_lon, g_located;

void cp_carstatus_set(enum cp_car_value what, int v)
{
    static const int kMost[CP_CAR_VALUES] = {3000, 3000000, 200, CP_CAR_OPEN, CP_CAR_OPEN, 1, 400, 300, 300, 300, 7, 255, 255};
    if (what < 0 || what >= CP_CAR_VALUES)
        return;
    if (v < 0 || v > kMost[what])
        v = what >= CP_CAR_LANG ? 0 : -1;
    pthread_mutex_lock(&g_lock);
    g_value[what] = v;
    if (what == CP_CAR_FUEL && v > g_fuel_most)
        g_fuel_most = v;
    pthread_mutex_unlock(&g_lock);
}

void cp_carstatus_location(int lat, int lon)
{
    if (!lat && !lon)                /* no position yet */
        return;
    pthread_mutex_lock(&g_lock);
    g_lat = lat;
    g_lon = lon;
    g_located = 1;
    pthread_mutex_unlock(&g_lock);
}

struct out {
    char *b;
    size_t n, cap;
};

static void add(struct out *o, const char *f, ...)
{
    va_list a;
    int k;
    if (o->n + 1 >= o->cap)
        return;
    va_start(a, f);
    k = vsnprintf(o->b + o->n, o->cap - o->n, f, a);
    va_end(a);
    if (k > 0)
        o->n = o->n + (size_t)k < o->cap ? o->n + (size_t)k : o->cap - 1;
}

/* 84250 -> 84'250, a dash for what is not known. */
static void number(char *t, size_t cap, int v, const char *thousands)
{
    if (v < 0)
        snprintf(t, cap, "\xe2\x80\x93");
    else if (v < 1000)
        snprintf(t, cap, "%d", v);
    else if (v < 1000000)
        snprintf(t, cap, "%d%s%03d", v / 1000, thousands, v % 1000);
    else
        snprintf(t, cap, "%d%s%03d%s%03d", v / 1000000, thousands, v / 1000 % 1000, thousands, v % 1000);
}

/* The tank's size in litres as set on the stick (TANK_TXT), or 0. */
static int tank_size(void)
{
    int n = 0;
    FILE *f = fopen(TANK_TXT, "r");
    if (!f)
        return 0;
    if (fscanf(f, "%d", &n) != 1 || n < 1 || n > 200)
        n = 0;
    fclose(f);
    return n;
}

/* The fuel level in percent, or -1. The size set on the stick always wins. Without one full is the most that has been in
 * the tank, as the car does not tell its size. That says nothing before the first visit to the pump, so there is no
 * percentage until then. Kept in TANK_SEEN_TXT: the most, the level last time, and whether it has been refuelled. Only
 * on the page's own thread (files), and written only when something changed. */
static int fuel_percent(int fuel, int most)
{
    static int full, last, refuelled, loaded;
    FILE *f;
    int size, ok, was_full = full, was_last = last, was_refuelled = refuelled;
    if (fuel <= 0)
        return -1;
    if (!loaded) {
        loaded = 1;
        f = fopen(TANK_SEEN_TXT, "r");
        if (f) {
            if (fscanf(f, "%d %d %d", &full, &last, &refuelled) != 3 || full < 1 || full > 200 || last < 1 || last > full)
                full = last = refuelled = 0;
            fclose(f);
        }
        was_full = full;
        was_last = last;
        was_refuelled = refuelled;
    }
    if (last && most >= last + REFUEL)
        refuelled = 1;
    if (most > full)
        full = most;
    last = fuel;
    if (full != was_full || last != was_last || refuelled != was_refuelled) {
        f = fopen(TANK_SEEN_TXT ".new", "w");
        if (f) {
            ok = fprintf(f, "%d %d %d\n", full, last, refuelled) > 0;
            ok = fflush(f) == 0 && ok;
            ok = fsync(fileno(f)) == 0 && ok;
            ok = fclose(f) == 0 && ok;
            if (ok)
                rename(TANK_SEEN_TXT ".new", TANK_SEEN_TXT);
        }
    }
    size = tank_size();
    if (size)
        return fuel < size ? fuel * 100 / size : 100;
    return refuelled ? fuel * 100 / full : -1;
}

/* Litres, or gallons with one decimal. */
static void volume(char *t, size_t cap, int litres, int unit, const char *thousands)
{
    int tenths;
    if (litres < 0 || (unit != 2 && unit != 3)) {
        number(t, cap, litres, thousands);
        return;
    }
    tenths = (int)(litres * (unit == 2 ? 2.19969 : 2.64172) + 0.5);
    snprintf(t, cap, "%d%s%d", tenths / 10, strcmp(thousands, ",") && strcmp(thousands, "\xe2\x80\x99") ? "," : ".", tenths % 10);
}

/* km in the car's unit. */
static int distance(int km, int miles)
{
    return km < 0 || !miles ? km : (int)(km * 0.621371 + 0.5);
}

/* 1/100 g as 0.52 g, a dash for what is not known. */
static void gees(char *t, size_t cap, int cg)
{
    if (cg < 0)
        snprintf(t, cap, "\xe2\x80\x93");
    else
        snprintf(t, cap, "%d.%02d g", cg / 100, cg % 100);
}

/* Four decimals (about 10 m), with a point in every language: it goes into the map link too. */
static void degrees(char *t, size_t cap, int cic)
{
    double d = (double)cic * (360.0 / 4294967296.0);
    long u = (long)((d < 0 ? -d : d) * 10000.0 + 0.5);
    snprintf(t, cap, "%s%ld.%04ld", d < 0 && u ? "-" : "", u / 10000, u % 10000);
}

size_t cp_carstatus_page(char *buf, size_t cap, const struct tm *now)
{
    struct out o;
    const struct texts *t;
    int v[CP_CAR_VALUES], lat, lon, located, top, lid, most, percent, miles;
    const char *far;
    char s[32], la[16], lo[16];

    pthread_mutex_lock(&g_lock);
    memcpy(v, g_value, sizeof(v));
    lat = g_lat;
    lon = g_lon;
    located = g_located;
    most = g_fuel_most;
    g_fuel_most = v[CP_CAR_FUEL] > 0 ? v[CP_CAR_FUEL] : 0;
    pthread_mutex_unlock(&g_lock);
    percent = fuel_percent(v[CP_CAR_FUEL], most);
    miles = v[CP_CAR_UNIT_DISTANCE] == 2;
    far = miles ? "mi" : "km";

    t = &kTexts[v[CP_CAR_LANG] < LANGS ? v[CP_CAR_LANG] : 0];
    /* A top: coded, or the car tells one's position. One of the two open: open. Closed only if all there is is known. */
    top = v[CP_CAR_HAS_TOP] == 1 || (v[CP_CAR_HAS_TOP] < 0 && v[CP_CAR_TOP] >= 0);
    if (v[CP_CAR_TRUNK] == CP_CAR_OPEN || (top && v[CP_CAR_TOP] == CP_CAR_OPEN))
        lid = CP_CAR_OPEN;
    else
        lid = v[CP_CAR_TRUNK] < 0 || (top && v[CP_CAR_TOP] < 0) ? -1 : CP_CAR_CLOSED;

    if (!cap)
        return 0;
    o.b = buf;
    o.n = 0;
    o.cap = cap;
    buf[0] = 0;
    add(&o, "<!DOCTYPE html>\n<html lang=\"%s\"><head><meta charset=\"utf-8\">"
            "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1, viewport-fit=cover\">"
            "<meta name=\"color-scheme\" content=\"light dark\"><title>BMW Status</title><style>\n", t->code);
    add(&o, "%s", kStyle);
    s[0] = 0;
    if (now)
        strftime(s, sizeof(s), t->date, now);
    add(&o, "</style></head><body><main><h1>BMW Status</h1><p class=\"sub\">%s %s</p>\n", t->as_of, s);
    number(s, sizeof(s), distance(v[CP_CAR_RANGE], miles), t->thousands);
    add(&o, "<section class=\"card\"><p class=\"sub\">%s</p><p class=\"big\">%s <small>%s</small></p>", t->range, s, far);
    if (percent >= 0)
        add(&o, "<div class=\"bar\"><i style=\"width:%d%%\"></i></div>", percent);
    volume(s, sizeof(s), v[CP_CAR_FUEL], v[CP_CAR_UNIT_FUEL], t->thousands);
    add(&o, "<p class=\"sub\">%s: %s %s</p></section>\n", t->fuel, s,
        v[CP_CAR_UNIT_FUEL] == 2 || v[CP_CAR_UNIT_FUEL] == 3 ? "gal" : "l");
    add(&o, "<section class=\"card\"><p class=\"row\"><span>%s</span><b%s>%s</b></p>",
        top ? t->trunk_top : t->trunk, lid == CP_CAR_OPEN ? " class=\"open\"" : "",
        lid == CP_CAR_OPEN ? t->open : lid == CP_CAR_CLOSED ? t->closed : "\xe2\x80\x93");
    number(s, sizeof(s), distance(v[CP_CAR_MILEAGE], miles), t->thousands);
    add(&o, "<p class=\"row\"><span>%s</span><b>%s %s</b></p>", t->mileage, s, far);
    if (located) {
        degrees(la, sizeof(la), lat);
        degrees(lo, sizeof(lo), lon);
        add(&o, "<p class=\"row\"><span>%s</span><b>%s, %s</b></p></section>\n", t->location, la, lo);
        add(&o, "<a class=\"map\" href=\"https://maps.apple.com/?ll=%s,%s&amp;q=%s,%s\">%s</a>", la, lo, la, lo, t->map);
    } else {
        add(&o, "<p class=\"row\"><span>%s</span><b>\xe2\x80\x93</b></p></section>", t->location);
    }
    if (v[CP_CAR_TOP_SPEED] >= 0 || v[CP_CAR_G_BRAKE] >= 0 || v[CP_CAR_G_ACCEL] >= 0 || v[CP_CAR_G_CORNER] >= 0) {
        /* cardata.on: this drive, from the car's own sensors (since the CIC started) */
        number(s, sizeof(s), distance(v[CP_CAR_TOP_SPEED], miles), t->thousands);
        add(&o, "<section class=\"card\"><p class=\"sub\">This drive</p><p class=\"row\"><span>Top speed</span><b>%s %s</b></p>",
            s, miles ? "mph" : "km/h");
        gees(s, sizeof(s), v[CP_CAR_G_BRAKE]);
        add(&o, "<p class=\"row\"><span>Hardest braking</span><b>%s</b></p>", s);
        gees(s, sizeof(s), v[CP_CAR_G_ACCEL]);
        add(&o, "<p class=\"row\"><span>Hardest acceleration</span><b>%s</b></p>", s);
        gees(s, sizeof(s), v[CP_CAR_G_CORNER]);
        add(&o, "<p class=\"row\"><span>Hardest cornering</span><b>%s</b></p></section>\n", s);
    }
    add(&o, "</main></body></html>\n");
    return o.n;
}

/* CarPlay's next turn as one line of text for BMW's track-list window in the cluster (cluster_dirs.h). Plain C, no
 * library calls, no division instruction (the plugin must not pull in libgcc's division): tested on the PC.
 *
 * The line: turn, distance, road, e.g. "Right 0.3 mi Main St". The turn is a word until the arrow test has shown
 * which arrow characters BMW's cluster font has. */
#ifndef CPL_DIR_TEXT_H
#define CPL_DIR_TEXT_H

/* The same numbers as enum guidance_turn (iap2_guidance.h). */
enum { DIR_NONE = 0, DIR_STRAIGHT, DIR_SLIGHT_LEFT, DIR_SLIGHT_RIGHT, DIR_LEFT, DIR_RIGHT, DIR_SHARP_LEFT, DIR_SHARP_RIGHT,
       DIR_U_LEFT, DIR_U_RIGHT, DIR_ROUNDABOUT, DIR_ROUNDABOUT_EXIT, DIR_DESTINATION, DIR_TURNS };

static const char* const kDirWord[DIR_TURNS] = {
    "", "Straight", "Slight left", "Slight right", "Left", "Right", "Sharp left", "Sharp right",
    "U-turn", "U-turn", "Roundabout", "Exit now", "Arrive"};

static unsigned dt_put(char* b, unsigned n, unsigned max, const char* s) {
    while (*s && n + 1 < max) b[n++] = *s++;
    b[n] = 0; return n;
}
/* v / d rounded to nearest, d > 0, without a division instruction. */
static unsigned dt_div(unsigned v, unsigned d) {
    unsigned q = 0, r = 0;
    v += d >> 1;
    for (int s = 31; s >= 0; --s) { r = (r << 1) | ((v >> s) & 1U); if (r >= d) { r -= d; q |= 1U << s; } }
    return q;
}
static unsigned dt_num(char* b, unsigned n, unsigned max, unsigned v) {
    char t[12]; unsigned k = 0;
    do { unsigned q = 0, r = v; while (r >= 1000) { r -= 1000; q += 100; } while (r >= 10) { r -= 10; ++q; }
         t[k++] = (char)('0' + r); v = q; } while (v && k < sizeof t);
    while (k && n + 1 < max) b[n++] = t[--k];
    b[n] = 0; return n;
}
/* tenths as "W.T" below 10, else whole units rounded */
static unsigned dt_tenths(char* b, unsigned n, unsigned max, unsigned tenths) {
    if (tenths >= 100U) return dt_num(b, n, max, dt_div(tenths, 10U));
    unsigned whole = 0, t = tenths;
    while (t >= 10U) { t -= 10U; ++whole; }
    n = dt_num(b, n, max, whole); n = dt_put(b, n, max, "."); return dt_num(b, n, max, t);
}
/* Distance as BMW shows it: feet then miles, or metres then km. */
static unsigned dt_distance(char* b, unsigned n, unsigned max, unsigned m, int miles) {
    if (m > 2000000U) m = 2000000U;
    if (miles) {
        unsigned feet = m < 400U ? dt_div(m * 3281U, 1000U) : 1000U;
        if (feet < 1000U) {                                      /* under about 0.2 mi */
            unsigned step = feet < 100U ? 10U : 50U;
            n = dt_num(b, n, max, dt_div(feet, step) * step); return dt_put(b, n, max, " ft");
        }
        n = dt_tenths(b, n, max, dt_div(m * 10U, 1609U)); return dt_put(b, n, max, " mi");
    }
    if (m < 1000U) {
        unsigned step = m < 100U ? 10U : 50U;
        n = dt_num(b, n, max, dt_div(m, step) * step); return dt_put(b, n, max, " m");
    }
    n = dt_tenths(b, n, max, dt_div(m, 100U)); return dt_put(b, n, max, " km");
}
/* The phone's own distance text ("0.3 mi", "500 ft", "1.2 km", "80 m", "200 yd") in metres; 0xffffffff if it is
 * not one of these. One decimal is read, more are ignored. */
static unsigned dir_phone_m(const char* s) {
    unsigned whole = 0, tenth = 0, digits = 0; const char* p = s;
    if (!p) return 0xffffffffU;
    while (*p >= '0' && *p <= '9' && digits < 7) { whole = whole * 10U + (unsigned)(*p - '0'); ++p; ++digits; }
    if (!digits) return 0xffffffffU;
    if (*p == '.' || *p == ',') {
        const char* d = p + 1; unsigned k = 0, v = 0;
        while (d[k] >= '0' && d[k] <= '9' && k < 4) { v = v * 10U + (unsigned)(d[k] - '0'); ++k; }
        if (*p == ',' && k == 3 && !(d[3] >= '0' && d[3] <= '9')) whole = whole * 1000U + v;   /* "1,200 ft" */
        else if (k) tenth = (unsigned)(d[0] - '0');
        p = d; while (*p >= '0' && *p <= '9') ++p;
    }
    if (whole > 99999U) return 2000000U;
    while (*p == ' ') ++p;
    unsigned tenths = whole * 10U + tenth;
    if (p[0] == 'k' && p[1] == 'm' && !p[2]) return tenths * 100U;
    if (p[0] == 'm' && p[1] == 'i' && !p[2]) return dt_div(tenths * 1609U, 10U);
    if (p[0] == 'm' && !p[1]) return whole;
    if (p[0] == 'y' && p[1] == 'd' && !p[2]) return dt_div(whole * 9144U, 10000U);
    if (p[0] == 'f' && p[1] == 't' && !p[2]) return dt_div(whole * 3048U, 10000U);
    return 0xffffffffU;
}
/* The whole line. road: UTF-8, may be empty. phone: the phone's own distance text, used as it is when given. */
static unsigned dir_line(char* b, unsigned max, int turn, int exit_no, unsigned m, const char* road, int miles,
                         const char* phone) {
    unsigned n = 0; b[0] = 0;
    if (turn <= DIR_NONE || turn >= DIR_TURNS) turn = DIR_NONE;
    if (turn == DIR_ROUNDABOUT && exit_no > 0) { n = dt_put(b, n, max, "Exit "); n = dt_num(b, n, max, (unsigned)exit_no); }
    else n = dt_put(b, n, max, kDirWord[turn]);
    if (n) n = dt_put(b, n, max, " ");
    if (phone && phone[0]) n = dt_put(b, n, max, phone);
    else n = dt_distance(b, n, max, m, miles);
    if (road && road[0]) { n = dt_put(b, n, max, " "); n = dt_put(b, n, max, road); }
    return n;
}
/* How near the turn is: a new step up means "show it again". 0 far, 1 under 2 mi / 3 km, 2 under 1 mi / 1 km,
 * 3 at or under 1/2 mi / 500 m, 4 at or under 500 ft / 150 m, 5 at or under 150 ft / 50 m. */
static int dir_step(unsigned m, int miles) {
    static const unsigned km[5] = {3000, 1000, 500, 150, 50}, mi[5] = {3219, 1609, 805, 152, 46};
    const unsigned* t = miles ? mi : km; int s = 0;
    while (s < 5 && m <= t[s]) ++s;                          /* at or under: "500 ft" is step 4 */
    return s;
}
#endif

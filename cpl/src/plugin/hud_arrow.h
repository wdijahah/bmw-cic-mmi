/* Turn arrows in the instrument cluster: the pictures and the command bytes. No HmiMain in here.
 *
 * The cluster has a drawing terminal on MOST ("HUDTerminal", FBlock 0x82). Commands as documented by
 * JayJay3071/nbt-android-auto (docs/CLUSTER-GUIDANCE.md, CLUSTER-HUDTERMINAL.md). Which areas there are depends on the
 * cluster: BMW's navigation creates them by name at its start and gets their numbers (hud_areas_from). Without those:
 * the F10 / F11 numbers of Sq00ky/Supra-iDrive6-Android-Auto, issue 242 (arrow 4 / 5, texts 13 / 14; an F20 has 5 / 6, 3 / 4);
 * the pictures and this code are our own. A command starts with the area (2 bytes), nothing before it. Numbers are big-endian, coordinates grow to the right and down.
 *   204 [area][0|1]                      hide / show
 *   20E [old area][new area]             show the one instead of the other (picture buffers, frames)
 *   210 [area][00][UTF-16BE text][00 00] text (the F11 takes no other encoding)
 *   21B [area][colour]
 *   21D [area][item][03][n][n * x, y]    filled convex polygon
 *   220 [area]                           remove everything in it
 *   227 [area][value, 4 bytes][02]       the countdown bar, 0 .. 255 (BMW's 0x89e7270); the cluster draws it itself */
#ifndef CPL_HUD_ARROW_H
#define CPL_HUD_ARROW_H

/* Two frames. BMW's navigation for this kind of cluster ("L6 Kombi HUD", kind 2) shows the second one from the start of the
 * guidance (setRouteGuideState, 0x089ca224: the arrow areas' visibility, then 20E from frame 1 to frame 2) and the first one,
 * which has the next street too, only close to a turn, or always if so coded; it draws each arrow into both. other: the
 * frame that is not used, 0 if there is only one. cx, cy: the picture's middle. */
struct HudAreas { unsigned char area, dist, unit, a, b, colour; short cx, cy; unsigned char other, half, street, la, lb;
                  unsigned char bar /* BMW's Bargraph, frame 1 only */, native /* 126 x 126: drawn in BMW's own coordinates */; };
static HudAreas g_hud_at = {1, 13, 14, 4, 5, 2, 59, 42, 0, 38, 0, 0, 0, 0, 0};
#define HUD_AREA g_hud_at.area
#define HUD_DIST g_hud_at.dist
#define HUD_UNIT g_hud_at.unit
#define HUD_BUF_A g_hud_at.a
#define HUD_BUF_B g_hud_at.b
/* BMW's renderer object (CPRgsHUDRenderer in CicHighEceUsaSecond B1107-501-1123B), found by its three vtable pointers. */
enum { HUDR_BYTES = 4568, HUDR_STATE_END = 3684, HUDR_VPTR = 0x09ad6238, HUDR_VPTR24 = 0x09ad63ec, HUDR_VPTR76 = 0x09ad6418,
       HUDR_KIND = 2948, HUDR_FRAME = 2988, HUDR_STREET = 2992 /* ComingStreet, frame 1 only (0x089cdaec) */,
       HUDR_LANE1 = 3016, HUDR_LANE2 = 3020 /* 1./2.LaneGuidance, frame 1 only (0x089cdbe2) */,
       HUDR_LANE_W = 4444, HUDR_LANE_H = 4448 /* the lane drawer (+3828) its display size, setDisplayResolution 0x089d5538 */,
       HUDR_LANE_INST = 4456 /* the lane area BMW draws into (0x089c521a) */, HUDR_DIST = 2996, HUDR_UNIT = 3000, HUDR_ICON1 = 3004, HUDR_ICON2 = 3008,
       HUDR_BAR = 3012 /* Bargraph, frame 1 */, HUDR_FRAME2 = 3032, HUDR_DIST2 = 3036, HUDR_UNIT2 = 3040, HUDR_ICON2_1 = 3044, HUDR_ICON2_2 = 3048,
       HUDR_TIMING = 3680 /* 2: coded to stay in frame 1 */ };
static unsigned hud_word(const unsigned char* p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }
static int hud_is_renderer(const unsigned char* o) {
    return hud_word(o) == HUDR_VPTR && hud_word(o + 24) == HUDR_VPTR24 && hud_word(o + 76) == HUDR_VPTR76;
}
/* How that navigation reaches the terminal: renderer +2824 its device, there +1932 the SetVisibility function (number at +24),
 * there +172 the connection: +16 the block, +84 its instance, +18 the device's address (0x7fff: none yet). */
enum { HUDR_DEVICE = 2824, HUDT_VISIBLE = 1932, HUDT_BYTES = 176, HUDC_BYTES = 88 };
struct HudAddress { int known; unsigned block, instance, device; };
static unsigned long hud_connection_of(const unsigned char* fn) {
    return (fn[24] | fn[25] << 8) == 0x204 ? hud_word(fn + 172) : 0;
}
static int hud_address_from(const unsigned char* c, HudAddress* to) {
    to->block = c[16]; to->instance = c[84]; to->device = c[18] | (unsigned)c[19] << 8;
    return to->known = to->block == 0x82 && to->device && to->device != 0x7fff;
}
/* BMW's drawer (CPHUDRGSDrawer, a static object): the middle its arrows are drawn around, from the display's size (226 x 160
 * at the start: 59, 42). A point of BMW's arrow is the middle plus half its shape's coordinates. */
enum { HUDD_MIDDLE = 0x09feb9a8 + 556, HUDD_SIZE = 0x09feb9a8 + 616 };
static int hud_middle_from(const unsigned char* m, HudAreas* to) {
    unsigned x = hud_word(m), y = hud_word(m + 4);
    if (x < 16 || x > 400 || y < 16 || y > 400) return 0;
    to->cx = (short)x; to->cy = (short)y;
    unsigned half = (x < y ? x : y) - 2;
    to->half = (unsigned char)(half < 38 ? half : 38);
    return 1;
}
/* That "middle" is where BMW's shapes begin: they go from 0 to the display's size, so on a head-up display (kind 2, 126 x 126,
 * 31, 31) they fill the square from 31 to 94 (as its circles, around 60, 65). The distance and its unit are outside of it:
 * ours around 31, 31 was drawn over them (17 Dec 2026). */
static int hud_square_from(const unsigned char* size, HudAreas* to) {
    unsigned w = hud_word(size), h = hud_word(size + 4);
    if (w < 64 || w > 400 || h < 64 || h > 400) return 0;
    to->cx = (short)(w / 2); to->cy = (short)(h / 2);
    to->half = (unsigned char)((w < h ? w : h) / 4);
    to->native = (unsigned char)(w == 126 && h == 126);
    return 1;
}
/* Which frame BMW starts a guidance in: 2 or 1. */
static int hud_frame_of(const unsigned char* o) { return o[HUDR_KIND] == 2 && o[HUDR_TIMING] != 2 ? 2 : 1; }
/* 1: *to has the cluster's own numbers for that frame; 0: BMW's navigation has none (then *to is untouched). */
static int hud_areas_from(const unsigned char* o, int frame, HudAreas* to) {
    static const short at[2][5] = {{HUDR_FRAME, HUDR_DIST, HUDR_UNIT, HUDR_ICON1, HUDR_ICON2},
                                   {HUDR_FRAME2, HUDR_DIST2, HUDR_UNIT2, HUDR_ICON2_1, HUDR_ICON2_2}};
    unsigned v[5], other = hud_word(o + at[frame != 2][0]);
    for (int i = 0; i < 5; ++i) v[i] = hud_word(o + at[frame == 2][i]);
    if (!v[0] || v[0] > 255 || !v[3] || v[3] > 255 || !v[4] || v[4] > 255 || v[3] == v[4] || v[3] == v[0] || v[4] == v[0]) return 0;
    to->area = (unsigned char)v[0]; to->a = (unsigned char)v[3]; to->b = (unsigned char)v[4];
    to->dist = (unsigned char)(v[1] < 256 ? v[1] : 0); to->unit = (unsigned char)(v[2] < 256 ? v[2] : 0);
    to->other = (unsigned char)(o[HUDR_KIND] == 2 && other < 256 && other != v[0] ? other : 0);
    to->colour = o[HUDR_KIND] == 2 ? 4 : 2;        /* with a head-up display BMW draws in 4, else in 2 */
    unsigned st = frame == 2 ? 0 : hud_word(o + HUDR_STREET);
    to->street = (unsigned char)(st && st < 256 && st != v[0] && st != v[1] && st != v[2] && st != v[3] && st != v[4] ? st : 0);
    unsigned l1 = frame == 2 ? 0 : hud_word(o + HUDR_LANE1), l2 = frame == 2 ? 0 : hud_word(o + HUDR_LANE2);
    int lok = l1 && l2 && l1 < 256 && l2 < 256 && l1 != l2;
    for (int i = 0; lok && i < 5; ++i) lok = l1 != v[i] && l2 != v[i];
    lok = lok && l1 != st && l2 != st;
    unsigned bar = frame == 2 ? 0 : hud_word(o + HUDR_BAR);
    int bok = bar && bar < 256 && bar != st && bar != l1 && bar != l2;
    for (int i = 0; bok && i < 5; ++i) bok = bar != v[i];
    to->bar = (unsigned char)(bok ? bar : 0);
    to->la = (unsigned char)(lok ? l1 : 0); to->lb = (unsigned char)(lok ? l2 : 0);
    return 1;
}
/* Our pictures are made for BMW's 126 x 126: its own arrows there reach from 1 to 114 across and, beside the middle, from
 * 29 to 112 down (its U-turns, run in the simulator 21 Dec 2026); its straight arrow is 16 / 38 wide with a head 22 long. */
enum { HUD_MAX_POLY = 56, HUD_MAX_CMD = 128, HUD_CMD_BYTES = 40 };

struct HudPoly { int n; short xy[16]; };
struct HudPicture { int n; HudPoly p[HUD_MAX_POLY]; };
struct HudCmd { unsigned short fkt; unsigned char len; unsigned char b[HUD_CMD_BYTES]; };
struct HudQueue { int at, n; HudCmd c[HUD_MAX_CMD]; };

/* HmiMain reaches the MOST network through the navigation's gateway (MTP). In messages with operation 6, 7 or 8 that gateway
 * puts a number of its own in place of the sender handle, here the area (CicHighEceUsaSecond, 0x08260918), so a drawing
 * command loses its area. It leaves them alone if the header's subtype is 1, which HmiMain sets for a few functions of its
 * own only (0x08d083ce), so ours are put together here. The header as at 0x08d08294: length of it all, 2 (a MOST message),
 * subtype, device, block, instance, function, operation, flags. */
enum { HUD_GATE_HEAD = 12, HUD_GATE_BYTES = HUD_GATE_HEAD + HUD_CMD_BYTES };
static int hud_is_drawing(unsigned block, unsigned fkt, unsigned op) {
    return block == 0x82 && op == 6 && (fkt == 0x204 || fkt == 0x20e || fkt == 0x210 || fkt == 0x21b || fkt == 0x21d || fkt == 0x220 || fkt == 0x227);
}
/* The bytes to send, 0 if it does not fit. */
static unsigned hud_gate_message(unsigned char* to, unsigned device, unsigned block, unsigned instance, unsigned fkt, unsigned op,
                                 const unsigned char* data, unsigned len) {
    if (!data || len < 2 || len > HUD_CMD_BYTES) return 0;
    unsigned all = HUD_GATE_HEAD + len;
    to[0] = (unsigned char)(all >> 8); to[1] = (unsigned char)all; to[2] = 2; to[3] = 1;
    to[4] = (unsigned char)(device >> 8); to[5] = (unsigned char)device; to[6] = (unsigned char)block; to[7] = (unsigned char)instance;
    to[8] = (unsigned char)(fkt >> 8); to[9] = (unsigned char)fkt; to[10] = (unsigned char)op; to[11] = 1;
    for (unsigned i = 0; i < len; ++i) to[HUD_GATE_HEAD + i] = data[i];
    return all;
}

/* HmiMain's code that is called or wrapped: where it is in the build it was read from, its length and what its bytes add
 * up to (FNV-1a). It is used only if the same bytes are there. */
struct HudCode { unsigned long at; unsigned bytes, fnv; };
static unsigned hud_fnv(const unsigned char* p, unsigned n) {
    unsigned h = 2166136261u;
    for (unsigned i = 0; i < n; ++i) h = ((h ^ p[i]) * 16777619u) & 0xffffffffu;
    return h;
}
/* Is code of that many bytes at that address inside the program's code (lo .. hi)? Asked before any of it is read. */
static int hud_code_in(unsigned long at, unsigned bytes, unsigned long lo, unsigned long hi) {
    return lo && hi > lo && !(at & 1UL) && at >= lo && at < hi && bytes <= hi - at;
}
/* 1024 * sin, every 15 degrees */
static int hud_sin(int deg) {
    static const short q[7] = {0, 265, 512, 724, 887, 989, 1024};
    while (deg < 0) deg += 360;
    deg %= 360;
    int i = deg / 15 % 12, s = i <= 6 ? q[i] : q[12 - i];
    return deg < 180 ? s : -s;
}
static int hud_cos(int deg) { return hud_sin(deg + 90); }
static int hud_div(int v) { return v >= 0 ? (v + 512) / 1024 : -((-v + 512) / 1024); }
/* A point: from (cx, cy), along up to the direction (degrees clockwise, 0 up), side to its right. */
static void hud_pt(HudPoly* p, int cx, int cy, int deg, int along, int side) {
    int x = cx + hud_div(along * hud_sin(deg) + side * hud_cos(deg));
    int y = cy + hud_div(-along * hud_cos(deg) + side * hud_sin(deg));
    p->xy[2 * p->n] = (short)x; p->xy[2 * p->n + 1] = (short)y; ++p->n;
}
static HudPoly* hud_add(HudPicture* d) { HudPoly* p = &d->p[d->n < HUD_MAX_POLY ? d->n++ : HUD_MAX_POLY - 1]; p->n = 0; return p; }
static void hud_bar(HudPicture* d, int cx, int cy, int deg, int from, int to, int half) {
    HudPoly* p = hud_add(d);
    hud_pt(p, cx, cy, deg, from, -half); hud_pt(p, cx, cy, deg, to, -half);
    hud_pt(p, cx, cy, deg, to, half); hud_pt(p, cx, cy, deg, from, half);
}
static void hud_head(HudPicture* d, int cx, int cy, int deg, int from, int to, int half) {
    HudPoly* p = hud_add(d);
    hud_pt(p, cx, cy, deg, from, -half); hud_pt(p, cx, cy, deg, to, 0); hud_pt(p, cx, cy, deg, from, half);
}
static void hud_dot(HudPicture* d, int cx, int cy, int r) {
    HudPoly* p = hud_add(d);
    for (int i = 0; i < 8; ++i) hud_pt(p, cx, cy, 45 * i, r, 0);
}
/* A piece of a ring, from .. to in degrees (multiples of 15, from < to). */
static void hud_arc(HudPicture* d, int cx, int cy, int in, int out, int from, int to) {
    for (int a = from; a < to; a += 30) {
        int b = a + 30 < to ? a + 30 : to;
        HudPoly* p = hud_add(d);
        hud_pt(p, cx, cy, a, in, 0); hud_pt(p, cx, cy, a, out, 0);
        hud_pt(p, cx, cy, b, out, 0); hud_pt(p, cx, cy, b, in, 0);
    }
}
static void hud_ring(HudPicture* d, int cx, int cy, int in, int out) { hud_arc(d, cx, cy, in, out, 0, 360); }
static void hud_rect(HudPicture* d, int x0, int y0, int x1, int y1) {
    HudPoly* p = hud_add(d);
    p->xy[0] = p->xy[6] = (short)x0; p->xy[1] = p->xy[3] = (short)y0; p->xy[2] = p->xy[4] = (short)x1; p->xy[5] = p->xy[7] = (short)y1;
    p->n = 4;
}
/* A number of one or two digits, 14 high, lines 3 thick, its middle at cx, cy. */
static void hud_number(HudPicture* d, int cx, int cy, int v) {
    static const unsigned char seg[10] = {0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f};   /* bits a .. g */
    int two = v > 9, w = two ? 7 : 9;
    for (int i = 0; i <= two; ++i) {
        int c = two && !i ? v / 10 % 10 : v % 10, m = seg[c], y = cy - 7;
        int x = c == 1 ? (two ? (i ? cx - 2 : cx - 9) : cx - 7) : two ? (i ? cx + 1 : cx - 8) : cx - 4;
        if (c == 1 && two && !i) x = cx - 11;
        if (m & 1) hud_rect(d, x, y, x + w, y + 3);
        if (m & 64) hud_rect(d, x, y + 6, x + w, y + 9);
        if (m & 8) hud_rect(d, x, y + 11, x + w, y + 14);
        if ((m & 6) == 6) hud_rect(d, x + w - 3, y, x + w, y + 14);
        else if (m & 2) hud_rect(d, x + w - 3, y, x + w, y + 8);
        else if (m & 4) hud_rect(d, x + w - 3, y + 7, x + w, y + 14);
        if ((m & 48) == 48) hud_rect(d, x, y, x + 3, y + 14);
        else if (m & 32) hud_rect(d, x, y, x + 3, y + 8);
        else if (m & 16) hud_rect(d, x, y + 7, x + 3, y + 14);
    }
}
static void hud_poly(HudPicture* d, int n, const short* xy) {
    HudPoly* p = hud_add(d);
    for (int i = 0; i < 2 * n && i < 16; ++i) p->xy[i] = xy[i];
    p->n = n < 8 ? n : 8;
}
enum { HUD_NOTHING, HUD_TURN, HUD_U_LEFT, HUD_U_RIGHT, HUD_ROUND, HUD_ARRIVE,
       HUD_FORK, HUD_EXIT, HUD_MERGE, HUD_ARRIVE_SIDE, HUD_FERRY, HUD_KINDS };
/* What to draw for the phone's maneuver kind (iAP2 0x5202 parameter 3); *deg: the turn, clockwise from straight on.
 *
 * The kind decides the picture and its side, as on the phone's own display. The angle of the way out (parameter 11) is the
 * shape of the junction: at a fork where the road bends it can point to the other side ("keep left" with +80 was drawn as a
 * turn to the right, 18 Dec 2026). It is used only where the kind has no direction: at a roundabout, and for a kind that
 * is not in this list.
 *    0 no turn            1 left               2 right              3 straight on        4 U-turn
 *    5 follow the road    6 into roundabout    7 out of roundabout  8 off ramp           9 on ramp
 *   10 end of navigation 11 start             12 destination       13 keep left         14 keep right
 *   15 onto a ferry      16 off a ferry       17 change ferry      18 start with U-turn 19 U-turn at roundabout
 *   20 left at the end   21 right at the end  22 off ramp left     23 off ramp right    24 destination left
 *   25 destination right 26 U-turn when possible                   27 end of directions
 *   28..46 roundabout, exit 1..19             47 sharp left        48 sharp right       49 slight left
 *   50 slight right      51 change highway    52 change highway left                    53 change highway right */
static int hud_kind(int type, int has_angle, int angle, int left_hand, int* deg) {
    int k = HUD_TURN, a = 0, by_angle = 0;
    const int slip = left_hand ? -1 : 1;                 /* the side of slip roads, and of the way out of a roundabout */
    if (!has_angle || angle < -180 || angle > 180) has_angle = 0;
    switch (type) {
    case 0: case 3: case 5: case 11: case 51: break;
    case 1: case 20: a = -90; break;
    case 2: case 21: a = 90; break;
    case 49: a = -45; break;
    case 50: a = 45; break;
    case 47: a = -135; break;
    case 48: a = 135; break;
    case 13: case 52: k = HUD_FORK; a = -30; break;
    case 14: case 53: k = HUD_FORK; a = 30; break;
    case 8: k = HUD_EXIT; a = 45 * slip; break;
    case 22: k = HUD_EXIT; a = -45; break;
    case 23: k = HUD_EXIT; a = 45; break;
    case 9: k = HUD_MERGE; a = -30 * slip; break;        /* from the slip road's side towards the road */
    case 4: case 18: case 26: k = left_hand ? HUD_U_RIGHT : HUD_U_LEFT; break;
    case 10: case 12: case 27: k = HUD_ARRIVE; break;
    case 24: k = HUD_ARRIVE_SIDE; a = -90; break;
    case 25: k = HUD_ARRIVE_SIDE; a = 90; break;
    case 15: case 16: case 17: k = HUD_FERRY; break;
    case 6: k = HUD_ROUND; by_angle = 1; break;
    case 7: k = HUD_ROUND; a = 45 * slip; by_angle = 1; break;
    case 19: k = HUD_ROUND; a = -135 * slip; break;      /* back out beside the way in */
    default:
        if (type >= 28 && type <= 46) {                  /* without an angle: exit 1 to the near side, 2 ahead, 3 across */
            int n = type - 27;
            k = HUD_ROUND; by_angle = 1;
            a = n == 1 ? 90 * slip : n == 2 ? 0 : n == 3 ? -90 * slip : -135 * slip;
        } else if (has_angle) by_angle = 1;
        else k = HUD_NOTHING;
    }
    if (by_angle && has_angle) {
        a = (angle + (angle >= 0 ? 7 : -7)) / 15 * 15;
        if (k == HUD_TURN && (a == 15 || a == -15)) a *= 2;                  /* too close to straight on to see */
        if (k == HUD_TURN && (a > 150 || a < -150)) k = a > 0 ? HUD_U_RIGHT : HUD_U_LEFT;
    }
    *deg = k == HUD_U_LEFT || k == HUD_U_RIGHT || k == HUD_ARRIVE || k == HUD_FERRY || k == HUD_NOTHING ? 0 : a;
    return k;
}
/* The exit's number of a roundabout, 0 if the phone's kind has none. */
static int hud_exit(int type) { return type >= 28 && type <= 46 ? type - 27 : 0; }
static void hud_draw(HudPicture* d, int kind, int deg, int exit = 0, int left_hand = 0) {
    const int cx = 63, s = deg < 0 ? -1 : 1;
    d->n = 0;
    if (kind == HUD_TURN && !deg) { hud_bar(d, cx, 107, 0, 0, 46, 8); hud_head(d, cx, 107, 0, 45, 67, 19); }
    else if (kind == HUD_TURN) {
        int sharp = deg > 90 || deg < -90, cy = sharp ? 46 : 66, k = sharp ? 30 : 18;   /* sharp: clear of the stem */
        hud_bar(d, cx, 110, 0, 0, 110 - cy, 8); hud_dot(d, cx, cy, 8);
        hud_bar(d, cx, cy, deg, 0, k, 8); hud_head(d, cx, cy, deg, k - 1, k + 21, sharp ? 16 : 19);
    } else if (kind == HUD_U_LEFT || kind == HUD_U_RIGHT) {
        int u = kind == HUD_U_LEFT ? -1 : 1, x0 = cx - 19 * u, x1 = cx + 19 * u;
        hud_bar(d, x0, 110, 0, 0, 53, 8); hud_arc(d, cx, 57, 11, 27, -90, 90);
        hud_bar(d, x1, 57, 180, 0, 18, 8); hud_head(d, x1, 57, 180, 17, 39, 18);
    } else if (kind == HUD_ROUND) {                        /* thick: the way driven round it; thin: the rest */
        const int cy = 74;
        if (deg > 150 || deg < -150) deg = deg > 0 ? 150 : -150;       /* beside the way in */
        int from = left_hand ? -180 : deg, to = left_hand ? deg : 180;
        hud_arc(d, cx, cy, 17, 21, left_hand ? deg : -180, left_hand ? 180 : deg);
        hud_arc(d, cx, cy, 13, 25, from, to);
        hud_bar(d, cx, 112, 0, 0, 112 - cy - 19, 6);
        hud_bar(d, cx, cy, deg, 19, 30, 6); hud_head(d, cx, cy, deg, 29, deg > 120 || deg < -120 ? 42 : 45, deg > 120 || deg < -120 ? 11 : 14);
        if (exit > 0 && exit < 20) hud_number(d, cx, cy, exit);
    } else if (kind == HUD_ARRIVE) { hud_ring(d, cx, 72, 25, 34); hud_dot(d, cx, 72, 13); }
    else if (kind == HUD_FORK) {                           /* two ways on: ours with the arrow, the other one thin */
        hud_bar(d, cx, 110, 0, 0, 40, 8); hud_dot(d, cx, 70, 8);
        hud_bar(d, cx, 70, -30 * s, 0, 42, 3);
        hud_bar(d, cx, 70, 30 * s, 0, 22, 8); hud_head(d, cx, 70, 30 * s, 21, 43, 19);
    } else if (kind == HUD_EXIT) {                         /* the road goes on thin, we leave it */
        int x0 = cx - 7 * s;
        hud_bar(d, x0, 110, 0, 0, 40, 8); hud_dot(d, x0, 70, 8);
        hud_bar(d, x0, 70, 0, 0, 40, 3);
        hud_bar(d, x0, 70, 45 * s, 0, 22, 8); hud_head(d, x0, 70, 45 * s, 21, 43, 19);
    } else if (kind == HUD_MERGE) {                        /* from beside the road (thin) onto it; s: the way we move */
        int x0 = cx - 18 * s;
        hud_bar(d, cx, 110, 0, 0, 55, 3);
        hud_bar(d, x0, 110, 0, 0, 22, 8); hud_dot(d, x0, 88, 8);
        hud_bar(d, x0, 88, 30 * s, 0, 36, 8); hud_dot(d, cx, 57, 8);
        hud_bar(d, cx, 57, 0, 0, 7, 8); hud_head(d, cx, 57, 0, 6, 28, 19);
    } else if (kind == HUD_ARRIVE_SIDE) {                  /* the place beside the road */
        int x0 = cx - 14 * s, x1 = cx + 22 * s;
        hud_bar(d, x0, 107, 0, 0, 46, 8); hud_head(d, x0, 107, 0, 45, 67, 19);
        hud_ring(d, x1, 84, 10, 17); hud_dot(d, x1, 84, 5);
    } else if (kind == HUD_FERRY) {
        static const short hull[8] = {23, 81, 103, 81, 89, 100, 37, 100}, cabin[8] = {40, 65, 84, 65, 84, 78, 40, 78},
                           funnel[8] = {56, 49, 70, 49, 70, 62, 56, 62};
        hud_poly(d, 4, hull); hud_poly(d, 4, cabin); hud_poly(d, 4, funnel);
        hud_bar(d, cx, 107, 90, -40, 40, 2);
    }
}

/* ---- commands ---- */
static HudCmd* hud_cmd(HudQueue* q, unsigned fkt, unsigned area) {
    if (q->n >= HUD_MAX_CMD) return 0;
    HudCmd* c = &q->c[(q->at + q->n++) % HUD_MAX_CMD];
    c->fkt = (unsigned short)fkt; c->len = 2; c->b[0] = 0; c->b[1] = (unsigned char)area;
    return c;
}
static void hud_u8(HudCmd* c, int v) { if (c && c->len < HUD_CMD_BYTES) c->b[c->len++] = (unsigned char)v; }
static void hud_u16(HudCmd* c, int v) { hud_u8(c, v >> 8 & 0xff); hud_u8(c, v & 0xff); }
static void hud_show(HudQueue* q, unsigned area, int on) { if (area) hud_u8(hud_cmd(q, 0x204, area), on ? 1 : 0); }
static void hud_bar_value(HudQueue* q, unsigned area, int v) {      /* 0 .. 255 */
    HudCmd* c = hud_cmd(q, 0x227, area);
    hud_u16(c, 0); hud_u16(c, v < 0 ? 0 : v > 255 ? 255 : v); hud_u8(c, 2);
}
static void hud_clear(HudQueue* q, unsigned area) { hud_cmd(q, 0x220, area); }
static void hud_text(HudQueue* q, unsigned area, const char* s) {
    if (!area) return;
    HudCmd* c = hud_cmd(q, 0x210, area);
    hud_u8(c, 0);
    for (int i = 0; s[i] && i < 8; ++i) hud_u16(c, (unsigned char)s[i]);
    hud_u16(c, 0);
}
/* A text given in UTF-8 (the phone's road names), as UTF-16BE, at most HUD_TEXT16 characters: what fits one command. */
enum { HUD_TEXT16 = (HUD_CMD_BYTES - 5) / 2 };
static int hud_text_utf8(HudQueue* q, unsigned area, const char* s) {
    if (!area) return 0;
    HudCmd* c = hud_cmd(q, 0x210, area);
    hud_u8(c, 0);
    const unsigned char* u = (const unsigned char*)s; int n = 0;
    while (*u && n < HUD_TEXT16) {
        unsigned v = *u++;
        if (v >= 0xc0 && v < 0xe0 && (*u & 0xc0) == 0x80) v = (v & 0x1f) << 6 | (*u++ & 0x3f);
        else if (v >= 0xe0 && v < 0xf0 && (u[0] & 0xc0) == 0x80 && (u[1] & 0xc0) == 0x80) { v = (v & 0x0f) << 12 | (u[0] & 0x3f) << 6 | (u[1] & 0x3f); u += 2; }
        else if (v >= 0x80) { while ((*u & 0xc0) == 0x80) ++u; v = '?'; }   /* 4-byte or broken: one '?' */
        hud_u16(c, (int)v); ++n;
    }
    hud_u16(c, 0);
    return n;
}
static void hud_switch(HudQueue* q, unsigned from, unsigned to) { hud_u16(hud_cmd(q, 0x20e, from), (int)to); }
/* The frame comes up, as BMW's does when a guidance starts: the first arrow area off, the second on, both empty, then the
 * frame instead of the other one. The second arrow area is the one on show then. */
static void hud_begin(HudQueue* q) {
    hud_clear(q, HUD_BUF_A); hud_clear(q, HUD_BUF_B);
    hud_show(q, HUD_BUF_A, 0); hud_show(q, HUD_BUF_B, 1);
    hud_show(q, HUD_DIST, 1); hud_show(q, HUD_UNIT, 1);
    if (g_hud_at.street) { hud_text(q, g_hud_at.street, ""); hud_show(q, g_hud_at.street, 1); }
    if (g_hud_at.other) hud_switch(q, g_hud_at.other, HUD_AREA);
    hud_show(q, HUD_AREA, 1);
}
static void hud_end(HudQueue* q) {
    hud_clear(q, HUD_BUF_A); hud_clear(q, HUD_BUF_B);
    hud_text(q, HUD_DIST, ""); hud_text(q, HUD_UNIT, "");
    if (g_hud_at.street) hud_text(q, g_hud_at.street, "");
    hud_show(q, HUD_AREA, 0);
}
/* Draws into the buffer that is not shown, then shows it. Returns the buffer shown. */
/* The picture moved to the middle of its square, and made smaller if it is larger than that. */
struct HudFit { int x, y, size; };                 /* x, y: twice the middle; size: the larger side */
static HudFit hud_fit_of(const HudPicture* d, int half) {
    int lo[2] = {9999, 9999}, hi[2] = {-9999, -9999};
    for (int i = 0; i < d->n; ++i)
        for (int k = 0; k < 2 * d->p[i].n; ++k) {
            int v = d->p[i].xy[k];
            if (v < lo[k & 1]) lo[k & 1] = v;
            if (v > hi[k & 1]) hi[k & 1] = v;
        }
    if (g_hud_at.native) {                                /* as drawn; with lanes made lower, the stem's middle kept */
        int high = hi[1] - lo[1];
        HudFit n = {126, half < 63 ? lo[1] + hi[1] : 126, half < 63 ? (high > 2 * half ? high : 2 * half) : 126};
        return n;
    }
    HudFit f = {lo[0] + hi[0], lo[1] + hi[1], hi[0] - lo[0] > hi[1] - lo[1] ? hi[0] - lo[0] : hi[1] - lo[1]};
    if (f.size < 2 * half) f.size = 2 * half;
    return f;
}
static int hud_fit(int v, int mid2, int size, int to, int half) {
    int r = (2 * v - mid2) * half;
    return to + (r >= 0 ? r + size / 2 : r - size / 2) / size;
}
/* lanes (may be 0 or empty): drawn as they are along the bottom of the arrow's square, as BMW's own cluster does; the
 * arrow then goes into the square's top, smaller. */
struct HudLanesAt { int x0, y0, w, h, half, cy; };
static HudLanesAt hud_lanes_at() {
    if (g_hud_at.native) { HudLanesAt n = {12, 89, 102, 24, 28, 57}; return n; }      /* arrow 29 .. 85, lanes 89 .. 113 */
    int half = g_hud_at.half, h = half * 7 / 10;
    HudLanesAt a = {g_hud_at.cx - half, g_hud_at.cy + half - h, 2 * half, h, half * 13 / 20, 0};
    a.cy = g_hud_at.cy - half + a.half;
    return a;
}
static unsigned hud_picture(HudQueue* q, unsigned shown, const HudPicture* d, const HudPicture* lanes = 0) {
    unsigned next = shown == HUD_BUF_A ? HUD_BUF_B : HUD_BUF_A;
    int with = lanes && lanes->n;
    HudLanesAt la = hud_lanes_at();
    int half = with ? la.half : g_hud_at.native ? 63 : g_hud_at.half, cy = with ? la.cy : g_hud_at.cy;
    HudFit f = hud_fit_of(d, half);
    hud_clear(q, next);
    hud_u8(hud_cmd(q, 0x21b, next), g_hud_at.colour);
    for (int i = 0; i < d->n; ++i) {
        HudCmd* c = hud_cmd(q, 0x21d, next);
        hud_u16(c, i + 1); hud_u8(c, 3); hud_u8(c, d->p[i].n);
        for (int k = 0; k < d->p[i].n; ++k) {
            hud_u16(c, hud_fit(d->p[i].xy[2 * k], f.x, f.size, g_hud_at.cx, half));
            hud_u16(c, hud_fit(d->p[i].xy[2 * k + 1], f.y, f.size, cy, half));
        }
    }
    for (int i = 0; with && i < lanes->n && d->n + i < HUD_MAX_POLY; ++i) {
        HudCmd* c = hud_cmd(q, 0x21d, next);
        hud_u16(c, d->n + i + 1); hud_u8(c, 3); hud_u8(c, lanes->p[i].n);
        for (int k = 0; k < lanes->p[i].n; ++k) {
            hud_u16(c, la.x0 + lanes->p[i].xy[2 * k]); hud_u16(c, la.y0 + lanes->p[i].xy[2 * k + 1]);
        }
    }
    hud_switch(q, shown, next);
    hud_clear(q, shown);
    return next;
}
/* The lanes, left to right, in a strip w x h, in the middle of it. The area has one colour, so a lane to take is a thick
 * arrow (its way, bent towards the turn) and any other a thin line with a small tip. */
struct HudLane { int recommended, angle, has_highlight, highlight; };
static int hud_lane_deg(int a) {                     /* to 0, +-45, +-90 */
    if (a > 180 || a < -180) return 0;
    int s = a < 0 ? -1 : 1, m = a < 0 ? -a : a;
    return s * (m < 23 ? 0 : m < 68 ? 45 : 90);
}
static void hud_lanes_draw(HudPicture* d, const HudLane* l, int n, int w, int h) {
    d->n = 0;
    if (n <= 0 || w < 16 || h < 12) return;
    int cw = w / n; if (cw > 22) cw = 22;
    const int bot = h - 1, high = h - 2, bend = high * 6 / 10, x0 = (w - cw * n) / 2;
    int half = cw / 7; if (half < 1) half = 1;
    int hw = cw * 2 / 5; if (hw < 2) hw = 2;
    int head = hw + 1, tip = cw < 14 ? 3 : 5;
    for (int i = 0; i < n; ++i) {
        int cx = x0 + cw * i + cw / 2, take = l[i].recommended;
        int deg = hud_lane_deg(take && l[i].has_highlight ? l[i].highlight : l[i].angle);
        if (take && !deg) { hud_bar(d, cx, bot, 0, 0, high - head + 1, half); hud_head(d, cx, bot, 0, high - head, high, hw); continue; }
        int k = half, arm = hw + 2;                      /* thick: the bend, then the head; it stays in its column */
        if (deg) cx -= (deg < 0 ? -1 : 1) * (cw / 6);
        if (take) {
            hud_bar(d, cx, bot, 0, 0, bend, k); hud_dot(d, cx, bot - bend, k);
            hud_bar(d, cx, bot - bend, deg, 0, k, k); hud_head(d, cx, bot - bend, deg, k - 1, k - 1 + arm, hw);
            continue;
        }
        int up = deg ? bend : high, len = deg ? cw / 2 : 0;
        hud_bar(d, cx, bot, 0, 0, up, 1);
        if (deg) hud_bar(d, cx, bot - up, deg, 0, len, 1);
        int x = cx + hud_div(len * hud_sin(deg)), y = bot - up - hud_div(len * hud_cos(deg));
        hud_bar(d, x, y, deg + 135, 0, tip, 1); hud_bar(d, x, y, deg - 135, 0, tip, 1);
    }
}
/* The countdown bar: full at the span or farther away, empty at the turn. */
static int hud_bar_of(int metres, int span) { return metres >= span ? 255 : metres <= 0 ? 0 : metres * 255 / span; }
/* The phone's distance text for the 4 places there are: "1,2" and "1.2" as 1.2. */
static void hud_distance(char* to, const char* from) {
    int n = 0;
    for (int i = 0; from[i] && n < 4; ++i) {
        char ch = from[i] == ',' ? '.' : from[i];
        if ((ch >= '0' && ch <= '9') || ch == '.') to[n++] = ch;
    }
    while (n && to[n - 1] == '.') --n;
    to[n] = 0;
}
static const char* hud_unit(int u) { static const char* const t[5] = {"km", "mi", "m", "yd", "ft"}; return u >= 0 && u < 5 ? t[u] : ""; }
#endif

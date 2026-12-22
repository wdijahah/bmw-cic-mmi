#include "iap2_guidance.h"

#include <string.h>

#include "iap2_messages.h"
#include "iap2_wire.h"

/* 0x5201 RouteGuidanceUpdate */
#define RG_STATE 1
#define RG_CURRENT_ROAD 3
#define RG_DISTANCE_REMAINING 7
#define RG_DISTANCE_TO_MANEUVER 10
#define RG_DISTANCE_TO_MANEUVER_TEXT 11
#define RG_DISTANCE_TO_MANEUVER_UNITS 12
#define RG_MANEUVER_LIST 13
#define RG_STATE_NO_ROUTE 0
#define RG_STATE_ARRIVED 2
/* 0x5202 RouteGuidanceManeuverUpdate */
#define RM_INDEX 1
#define RM_TYPE 3
#define RM_AFTER_ROAD 4
#define RM_DRIVING_SIDE 8
/* 0x5204 LaneGuidanceInfoUpdate: one group per lane */
#define LG_LANE 2
#define LG_LANE_INDEX 0
#define LG_LANE_STATUS 1
#define LG_LANE_ANGLE 2
#define LG_LANE_HIGHLIGHT 3
#define LG_STATUS_RECOMMENDED 2

static uint32_t rd32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* Copies text up to its NUL or the parameter's end; cut at a character, not inside one. */
static void copy_text(char out[GUIDANCE_ROAD_BYTES], const struct iap2_param *p)
{
    size_t n = 0;
    while (n < p->len && p->data[n])
        n++;
    if (n > GUIDANCE_ROAD_BYTES - 1) {
        n = GUIDANCE_ROAD_BYTES - 1;
        while (n > 0 && (p->data[n] & 0xc0) == 0x80)
            n--;
    }
    memcpy(out, p->data, n);
    out[n] = '\0';
}

void guidance_init(struct guidance *g)
{
    memset(g, 0, sizeof(*g));
    g->index = -1;
    g->distance_units = -1;
}

static const struct guidance_maneuver *find(const struct guidance *g, int index)
{
    int i;
    for (i = 0; i < GUIDANCE_STORED; i++)
        if (g->stored[i].used && g->stored[i].index == index)
            return &g->stored[i];
    return NULL;
}

/* The slot of this index, else a free one, else the oldest but the one shown. */
static struct guidance_maneuver *slot_for(struct guidance *g, uint16_t index)
{
    struct guidance_maneuver *best = NULL;
    int i;
    for (i = 0; i < GUIDANCE_STORED; i++) {
        struct guidance_maneuver *m = &g->stored[i];
        if (m->used && m->index == index)
            return m;
        if (m->used && m->index == g->index)
            continue;
        if (!best || (best->used && (!m->used || m->age < best->age)))
            best = m;
    }
    return best;
}

static int route_update(struct guidance *g, const uint8_t *body, size_t len, long long now_ms)
{
    struct iap2_param p;
    uint8_t state = 0;
    uint16_t index;
    int has_state;

    has_state = iap2_param_find(body, len, RG_STATE, &p) == 1 && iap2_param_u8(&p, &state) == 0;
    if (has_state && (state == RG_STATE_NO_ROUTE || state == RG_STATE_ARRIVED)) {
        guidance_init(g);
        return 1;
    }
    g->updated_ms = now_ms;
    if (has_state)
        g->active = 1;
    if (iap2_param_find(body, len, RG_CURRENT_ROAD, &p) == 1)
        copy_text(g->road, &p);
    if (iap2_param_find(body, len, RG_DISTANCE_REMAINING, &p) == 1 && p.len == 4) {
        g->remaining_m = rd32(p.data);
        g->has_remaining = 1;
    }
    if (iap2_param_find(body, len, RG_MANEUVER_LIST, &p) == 1) {
        if (p.len < 2) {
            /* The old maneuver stays, and so does its distance: one in this message is not its own. */
            if (!g->empty) {
                g->empty = 1;
                g->empty_ms = now_ms;
            }
            return 1;
        }
        index = (uint16_t)((p.data[0] << 8) | p.data[1]);
        g->empty = 0;
        g->active = 1;
        if (g->index != (int)index)
            g->distance_fresh = 0; /* until a distance comes with it or after it */
        g->index = index;
    }
    if (iap2_param_find(body, len, RG_DISTANCE_TO_MANEUVER, &p) == 1 && p.len == 4) {
        g->distance_m = rd32(p.data);
        g->distance_fresh = 1;
    }
    if (iap2_param_find(body, len, RG_DISTANCE_TO_MANEUVER_TEXT, &p) == 1) {
        size_t n = 0;
        while (n < p.len && n < GUIDANCE_DIST_TEXT - 1 && p.data[n])
            n++;
        memcpy(g->distance_text, p.data, n);
        g->distance_text[n] = 0;
        g->distance_fresh = 1;
    }
    if (iap2_param_find(body, len, RG_DISTANCE_TO_MANEUVER_UNITS, &p) == 1) {
        uint8_t u;
        g->distance_units = iap2_param_u8(&p, &u) == 0 && u <= 4 ? u : -1;
    }
    return 1;
}

static int maneuver_update(struct guidance *g, const uint8_t *body, size_t len)
{
    struct iap2_param p;
    struct guidance_maneuver *m;
    uint16_t index;
    uint8_t type, side = 0;

    if (iap2_param_find(body, len, RM_INDEX, &p) != 1 || iap2_param_u16(&p, &index) != 0)
        return 0;
    if (iap2_param_find(body, len, RM_TYPE, &p) != 1 || iap2_param_u8(&p, &type) != 0)
        return 0;
    if (iap2_param_find(body, len, RM_DRIVING_SIDE, &p) == 1 && iap2_param_u8(&p, &side) != 0)
        side = 0;
    m = slot_for(g, index);
    memset(m, 0, sizeof(*m));
    m->used = 1;
    m->age = ++g->stamp;
    m->index = index;
    m->type = type;
    m->left_hand = side == 1;
    if (iap2_param_find(body, len, RM_AFTER_ROAD, &p) == 1)
        copy_text(m->road, &p);
    return 1;
}

static int angle_param(const struct iap2_param *lane, uint16_t id, int *angle)
{
    struct iap2_param p;
    uint16_t u;
    if (iap2_param_find(lane->data, lane->len, id, &p) != 1 || iap2_param_u16(&p, &u) != 0)
        return 0;
    *angle = u >= 0x8000 ? (int)u - 0x10000 : (int)u;
    return 1;
}

/* Replaces the lanes; the phone clears them with a message without any. */
static int lane_update(struct guidance *g, const uint8_t *body, size_t len)
{
    struct iap2_param group, p;
    size_t offset = 0;
    g->lane_count = 0;
    while (iap2_param_next(body, len, &offset, &group) == 1) {
        struct guidance_lane l;
        uint16_t index;
        uint8_t status = 0;
        int at;
        if (group.id != LG_LANE || g->lane_count == GUIDANCE_LANES)
            continue;
        /* a lane without its number has no place in the row */
        if (iap2_param_find(group.data, group.len, LG_LANE_INDEX, &p) != 1 || iap2_param_u16(&p, &index) != 0)
            continue;
        memset(&l, 0, sizeof(l));
        l.index = index;
        if (iap2_param_find(group.data, group.len, LG_LANE_STATUS, &p) == 1 && iap2_param_u8(&p, &status) == 0)
            l.recommended = status == LG_STATUS_RECOMMENDED;
        angle_param(&group, LG_LANE_ANGLE, &l.angle);
        l.has_highlight = angle_param(&group, LG_LANE_HIGHLIGHT, &l.highlight);
        for (at = g->lane_count++; at > 0 && g->lanes[at - 1].index > l.index; at--)
            g->lanes[at] = g->lanes[at - 1];
        g->lanes[at] = l;
    }
    return 1;
}

int guidance_message(struct guidance *g, uint16_t id, const uint8_t *body, size_t len,
                     long long now_ms)
{
    if (id != IAP2_MSG_ROUTE_GUIDANCE_UPDATE && id != IAP2_MSG_ROUTE_GUIDANCE_MANEUVER_UPDATE &&
        id != IAP2_MSG_LANE_GUIDANCE_UPDATE)
        return 0;
    if (iap2_params_validate(body, len) != 0)
        return 0;
    if (id == IAP2_MSG_LANE_GUIDANCE_UPDATE)
        return lane_update(g, body, len);
    return id == IAP2_MSG_ROUTE_GUIDANCE_UPDATE ? route_update(g, body, len, now_ms)
                                                : maneuver_update(g, body, len);
}

static enum guidance_turn turn_of(int type, int left_hand, int *exit)
{
    *exit = 0;
    if (type >= 28 && type <= 46) {
        *exit = type - 27;
        return GUIDANCE_TURN_ROUNDABOUT;
    }
    switch (type) {
    case 1: case 20:
        return GUIDANCE_TURN_LEFT;
    case 2: case 21:
        return GUIDANCE_TURN_RIGHT;
    case 47:
        return GUIDANCE_TURN_SHARP_LEFT;
    case 48:
        return GUIDANCE_TURN_SHARP_RIGHT;
    case 13: case 22: case 49: case 52:
        return GUIDANCE_TURN_SLIGHT_LEFT;
    case 14: case 23: case 50: case 53:
        return GUIDANCE_TURN_SLIGHT_RIGHT;
    case 4: case 18: case 19: case 26:
        return left_hand ? GUIDANCE_TURN_U_RIGHT : GUIDANCE_TURN_U_LEFT;
    case 6:
        return GUIDANCE_TURN_ROUNDABOUT;
    case 7:
        return GUIDANCE_TURN_ROUNDABOUT_EXIT;
    case 10: case 12: case 24: case 25: case 27:
        return GUIDANCE_TURN_DESTINATION;
    case 3: case 5: case 8: case 9: case 11: case 51:
        return GUIDANCE_TURN_STRAIGHT;
    default:
        return GUIDANCE_TURN_NONE;
    }
}

int guidance_current(const struct guidance *g, long long now_ms, struct guidance_view *out)
{
    const struct guidance_maneuver *m;
    if (!g->active || g->index < 0 || now_ms - g->updated_ms >= GUIDANCE_STALE_MS ||
        (g->empty && now_ms - g->empty_ms >= GUIDANCE_EMPTY_MS))
        return 0;
    m = find(g, g->index);
    if (!m)
        return 0; /* its 0x5202 has not come yet */
    memset(out, 0, sizeof(*out));
    out->index = m->index;
    out->apple_type = m->type;
    out->left_hand = m->left_hand;
    out->turn = turn_of(m->type, m->left_hand, &out->roundabout_exit);
    out->distance_m = g->distance_m;
    out->distance_fresh = g->distance_fresh;
    memcpy(out->distance_text, g->distance_text, sizeof(out->distance_text));
    out->distance_units = g->distance_text[0] ? g->distance_units : -1;
    out->has_remaining = g->has_remaining;
    out->remaining_m = g->remaining_m;
    strcpy(out->road, m->road[0] ? m->road : g->road);
    return 1;
}

int guidance_lanes(const struct guidance *g, long long now_ms, struct guidance_lane out[GUIDANCE_LANES])
{
    struct guidance_view v;
    if (!guidance_current(g, now_ms, &v))
        return 0;
    memcpy(out, g->lanes, (size_t)g->lane_count * sizeof(out[0]));
    return g->lane_count;
}

const char *guidance_turn_name(enum guidance_turn turn)
{
    switch (turn) {
    case GUIDANCE_TURN_STRAIGHT: return "straight";
    case GUIDANCE_TURN_SLIGHT_LEFT: return "slight left";
    case GUIDANCE_TURN_SLIGHT_RIGHT: return "slight right";
    case GUIDANCE_TURN_LEFT: return "left";
    case GUIDANCE_TURN_RIGHT: return "right";
    case GUIDANCE_TURN_SHARP_LEFT: return "sharp left";
    case GUIDANCE_TURN_SHARP_RIGHT: return "sharp right";
    case GUIDANCE_TURN_U_LEFT: return "u-turn left";
    case GUIDANCE_TURN_U_RIGHT: return "u-turn right";
    case GUIDANCE_TURN_ROUNDABOUT: return "roundabout";
    case GUIDANCE_TURN_ROUNDABOUT_EXIT: return "leave roundabout";
    case GUIDANCE_TURN_DESTINATION: return "destination";
    default: return "unknown";
    }
}

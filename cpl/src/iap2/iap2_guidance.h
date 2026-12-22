/*
 * CarPlay turn-by-turn state, from the iAP2 messages 0x5201 RouteGuidanceUpdate,
 * 0x5202 RouteGuidanceManeuverUpdate and 0x5204 LaneGuidanceInfoUpdate. The parameter numbers, the timeouts
 * and the maneuver types follow DiPlay (hud/BydHudRouteState.kt,
 * hud/BydManeuverCodes.kt, iap2/message/Iap2LaneGuidance.kt).
 *
 * No locking and no I/O: the caller serialises the calls and passes the time.
 */
#ifndef IAP2_GUIDANCE_H
#define IAP2_GUIDANCE_H

#include <stddef.h>
#include <stdint.h>

#define GUIDANCE_ROAD_BYTES 65   /* 64 is what put_components (iap2_messages.c) asks for, plus the NUL */
#define GUIDANCE_STORED 16       /* maneuver details kept; the phone is told 8 */
#define GUIDANCE_STALE_MS 30000  /* nothing from the phone for this long: no guidance */
#define GUIDANCE_EMPTY_MS 3000   /* the phone sends short empty maneuver lists, e.g. while rerouting */

#define GUIDANCE_LANES 16        /* lanes kept, left to right */
#define GUIDANCE_DIST_TEXT 12    /* the phone's own distance text, e.g. "0.3" */

enum guidance_turn {
    GUIDANCE_TURN_NONE = 0, /* a type we do not know: show no arrow rather than a wrong one */
    GUIDANCE_TURN_STRAIGHT,
    GUIDANCE_TURN_SLIGHT_LEFT,
    GUIDANCE_TURN_SLIGHT_RIGHT,
    GUIDANCE_TURN_LEFT,
    GUIDANCE_TURN_RIGHT,
    GUIDANCE_TURN_SHARP_LEFT,
    GUIDANCE_TURN_SHARP_RIGHT,
    GUIDANCE_TURN_U_LEFT,
    GUIDANCE_TURN_U_RIGHT,
    GUIDANCE_TURN_ROUNDABOUT,      /* roundabout_exit: 1..19, 0 = not given */
    GUIDANCE_TURN_ROUNDABOUT_EXIT, /* leave it now */
    GUIDANCE_TURN_DESTINATION
};

/* The next maneuver, ready to be shown. */
struct guidance_view {
    int index;               /* the phone's number for this maneuver */
    int apple_type;          /* as received */
    enum guidance_turn turn;
    int roundabout_exit;
    int left_hand;           /* left-hand traffic */
    uint32_t distance_m;     /* to the maneuver */
    int distance_fresh;      /* 0: this maneuver came without its own distance yet (distance_m is the last one's) */
    char distance_text[GUIDANCE_DIST_TEXT]; /* as the phone shows it, "" if not sent */
    int distance_units;      /* with distance_text: 0 km, 1 mi, 2 m, 3 yd, 4 ft; -1 not sent */
    int has_remaining;
    uint32_t remaining_m;    /* to the destination */
    char road[GUIDANCE_ROAD_BYTES]; /* UTF-8: the road turned onto, else the current one */
};

/* One lane of the road ahead. Angles in degrees: 0 straight on, negative left, positive right. */
struct guidance_lane {
    int index;
    int recommended;
    int angle;
    int has_highlight; /* the direction to take in this lane, when the phone names it */
    int highlight;
};

struct guidance_maneuver {
    int used;
    unsigned age;
    uint16_t index;
    uint8_t type;
    uint8_t left_hand;
    char road[GUIDANCE_ROAD_BYTES];
};

struct guidance {
    struct guidance_maneuver stored[GUIDANCE_STORED];
    unsigned stamp;
    int active;       /* a route is set */
    int index;        /* current maneuver, -1 = none yet */
    uint32_t distance_m;
    int distance_fresh;
    char distance_text[GUIDANCE_DIST_TEXT];
    int distance_units;
    int has_remaining;
    uint32_t remaining_m;
    char road[GUIDANCE_ROAD_BYTES];
    long long updated_ms;
    int empty;        /* the last maneuver list was empty, since empty_ms */
    long long empty_ms;
    struct guidance_lane lanes[GUIDANCE_LANES]; /* the last 0x5204; an empty one clears them */
    int lane_count;
};

void guidance_init(struct guidance *g);
/* Takes any message; others than 0x5201, 0x5202, 0x5204 and malformed ones change
 * nothing. Returns 1 if the state was updated, else 0. */
int guidance_message(struct guidance *g, uint16_t id, const uint8_t *body, size_t len,
                     long long now_ms);
/* Fills `out` and returns 1 if there is a maneuver to show now, else 0. Ask
 * again at least once a second: guidance also ends by timeout. */
int guidance_current(const struct guidance *g, long long now_ms, struct guidance_view *out);

/* The lanes to show now, by index; returns how many, 0 without current guidance. */
int guidance_lanes(const struct guidance *g, long long now_ms, struct guidance_lane out[GUIDANCE_LANES]);

const char *guidance_turn_name(enum guidance_turn turn);

#endif

/* Host test of src/iap2/iap2_guidance.c; run with cpl/tests/run.sh. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iap2/iap2_guidance.h"
#include "iap2/iap2_wire.h"

static int failed, checks;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static struct guidance g;
static struct guidance_view v;

static int send(uint16_t id, struct iap2_buf *b, long long now)
{
    int r = guidance_message(&g, id, b->data, b->len, now);
    iap2_buf_free(b);
    return r;
}

/* state / index < 0: left out; index -2: an empty list */
static int route(int state, int index, long distance, const char *road, long long now)
{
    struct iap2_buf b;
    iap2_buf_init(&b);
    if (state >= 0) iap2_put_u8(&b, 1, (uint8_t)state);
    if (road) iap2_put_string(&b, 3, road);
    if (distance >= 0) iap2_put_u32(&b, 10, (uint32_t)distance);
    if (index == -2) iap2_put_void(&b, 13);
    if (index >= 0) { uint16_t l[2]; l[0] = (uint16_t)index; l[1] = (uint16_t)(index + 1); iap2_put_u16_list(&b, 13, l, 2); }
    return send(0x5201, &b, now);
}

static int maneuver(int index, int type, const char *road, int side)
{
    struct iap2_buf b;
    iap2_buf_init(&b);
    iap2_put_u16(&b, 0, 42);
    iap2_put_u16(&b, 1, (uint16_t)index);
    iap2_put_u8(&b, 3, (uint8_t)type);
    if (road) iap2_put_string(&b, 4, road);
    iap2_put_u8(&b, 8, (uint8_t)side);
    return send(0x5202, &b, 0);
}

static void turn(int type, int side, enum guidance_turn want, int exit)
{
    guidance_init(&g);
    maneuver(0, type, "", side);
    route(1, 0, 100, NULL, 0);
    CHECK(guidance_current(&g, 0, &v) && v.turn == want && v.roundabout_exit == exit);
}

/* a route update with the phone's distance text (11) and units (12); index < 0, distance < 0: left out */
static int route_text(int index, long distance, const char *text, int units)
{
    struct iap2_buf b;
    iap2_buf_init(&b);
    if (distance >= 0) iap2_put_u32(&b, 10, (uint32_t)distance);
    if (text) iap2_put_string(&b, 11, text);
    if (units >= 0) iap2_put_u8(&b, 12, (uint8_t)units);
    if (index >= 0) { uint16_t l[2]; l[0] = (uint16_t)index; l[1] = (uint16_t)(index + 1); iap2_put_u16_list(&b, 13, l, 2); }
    return send(0x5201, &b, 0);
}

static void distances(void)
{
    guidance_init(&g);
    maneuver(0, 1, "", 0);
    maneuver(1, 2, "", 0);
    route(1, 0, 480, NULL, 0);
    CHECK(guidance_current(&g, 0, &v) && v.distance_fresh && v.distance_m == 480 && !v.distance_text[0] && v.distance_units == -1);
    /* the next turn arrives without its distance: the old one is not its own */
    route_text(1, -1, NULL, -1);
    CHECK(guidance_current(&g, 0, &v) && v.index == 1 && !v.distance_fresh && v.distance_m == 480);
    /* its distance comes: with the phone's own text */
    route_text(-1, 300, "0.2", 1);
    CHECK(guidance_current(&g, 0, &v) && v.distance_fresh && v.distance_m == 300 && !strcmp(v.distance_text, "0.2") && v.distance_units == 1);
    /* a new turn with its distance in the same message */
    maneuver(2, 1, "", 0);
    route_text(2, 90, "300", 4);
    CHECK(guidance_current(&g, 0, &v) && v.index == 2 && v.distance_fresh && !strcmp(v.distance_text, "300") && v.distance_units == 4);
    /* the same index again without a distance stays fresh */
    route_text(2, -1, NULL, -1);
    CHECK(guidance_current(&g, 0, &v) && v.distance_fresh);
    /* the text alone counts as its distance; units out of range: none; a long text is cut */
    maneuver(3, 2, "", 0);
    route_text(3, -1, "12345678901234567890", 9);
    CHECK(guidance_current(&g, 0, &v) && v.distance_fresh && strlen(v.distance_text) == GUIDANCE_DIST_TEXT - 1 && v.distance_units == -1);
}

int main(void)
{
    int i;
    distances();
    /* a drive */
    guidance_init(&g);
    CHECK(!guidance_current(&g, 0, &v));
    CHECK(route(1, 0, 800, "Main St", 1000));
    CHECK(!guidance_current(&g, 1000, &v));                 /* details not here yet */
    CHECK(maneuver(0, 2, "Oak Ave", 0) && maneuver(1, 1, "", 0));
    CHECK(guidance_current(&g, 1000, &v) && v.turn == GUIDANCE_TURN_RIGHT && v.distance_m == 800);
    CHECK(!strcmp(v.road, "Oak Ave"));
    CHECK(route(-1, -1, 250, NULL, 2000));                  /* distance alone */
    CHECK(guidance_current(&g, 2000, &v) && v.index == 0 && v.distance_m == 250);
    CHECK(route(1, 1, 1200, NULL, 3000));
    CHECK(guidance_current(&g, 3000, &v) && v.turn == GUIDANCE_TURN_LEFT && v.distance_m == 1200);
    CHECK(!strcmp(v.road, "Main St"));                      /* falls back to the current road */
    /* empty list: kept for 3 s, its distance ignored, repeats do not extend it */
    route(1, -2, 7, NULL, 4000);
    CHECK(guidance_current(&g, 4000, &v) && v.distance_m == 1200);
    route(1, -2, -1, NULL, 6000);
    CHECK(guidance_current(&g, 6999, &v) && !guidance_current(&g, 7000, &v));
    route(1, 1, 900, NULL, 7500);
    CHECK(guidance_current(&g, 7500, &v) && v.distance_m == 900);
    /* silence */
    CHECK(guidance_current(&g, 37499, &v) && !guidance_current(&g, 37500, &v));
    /* arrived, cancelled */
    for (i = 0; i <= 2; i += 2) {
        maneuver(5, 1, "X", 0); route(1, 5, 10, NULL, 0);
        CHECK(guidance_current(&g, 0, &v));
        route(i, -1, -1, NULL, 1);
        CHECK(!guidance_current(&g, 1, &v));
    }
    /* a long route never evicts the maneuver shown */
    guidance_init(&g);
    maneuver(0, 1, "A", 0); route(1, 0, 10, NULL, 0);
    for (i = 1; i < 200; i++) maneuver(i, 2, "B", 0);
    CHECK(guidance_current(&g, 0, &v) && v.index == 0 && !strcmp(v.road, "A"));
    route(1, 199, 10, NULL, 0);
    CHECK(guidance_current(&g, 0, &v) && v.index == 199);
    /* turns */
    turn(1, 0, GUIDANCE_TURN_LEFT, 0); turn(2, 0, GUIDANCE_TURN_RIGHT, 0);
    turn(47, 0, GUIDANCE_TURN_SHARP_LEFT, 0); turn(48, 0, GUIDANCE_TURN_SHARP_RIGHT, 0);
    turn(49, 0, GUIDANCE_TURN_SLIGHT_LEFT, 0); turn(50, 0, GUIDANCE_TURN_SLIGHT_RIGHT, 0);
    turn(4, 0, GUIDANCE_TURN_U_LEFT, 0); turn(4, 1, GUIDANCE_TURN_U_RIGHT, 0);
    turn(28, 0, GUIDANCE_TURN_ROUNDABOUT, 1); turn(46, 0, GUIDANCE_TURN_ROUNDABOUT, 19);
    turn(12, 0, GUIDANCE_TURN_DESTINATION, 0); turn(3, 0, GUIDANCE_TURN_STRAIGHT, 0);
    turn(200, 0, GUIDANCE_TURN_NONE, 0);
    /* a name too long is cut between characters: 63 a + a two-byte e-acute */
    {
        char name[80];
        memset(name, 'a', 63); strcpy(name + 63, "\xc3\xa9zz");
        guidance_init(&g); maneuver(0, 1, name, 0); route(1, 0, 1, NULL, 0);
        CHECK(guidance_current(&g, 0, &v) && strlen(v.road) == 63);
    }
    /* lanes: the message DiPlay recorded in a car (three lanes, take the third, to the right) */
    {
        static const uint8_t rec[] = {
            0,6,0,0,0,42, 0,6,0,1,0,0,
            0,21,0,2, 0,6,0,0,0,0, 0,5,0,1,0, 0,6,0,2,0xff,0xa6,
            0,21,0,2, 0,6,0,0,0,1, 0,5,0,1,0, 0,6,0,2,0,0,
            0,27,0,2, 0,6,0,0,0,2, 0,5,0,1,2, 0,6,0,2,0,0, 0,6,0,3,0,90};
        struct guidance_lane l[GUIDANCE_LANES];
        struct iap2_buf b;
        guidance_init(&g);
        CHECK(guidance_message(&g, 0x5204, rec, sizeof(rec), 0));
        CHECK(guidance_lanes(&g, 0, l) == 0);               /* no route yet */
        maneuver(0, 2, "Oak", 0); route(1, 0, 300, NULL, 0);
        CHECK(guidance_lanes(&g, 0, l) == 3);
        CHECK(l[0].index == 0 && l[0].angle == -90 && !l[0].recommended && !l[0].has_highlight);
        CHECK(l[1].index == 1 && l[1].angle == 0 && !l[1].recommended);
        CHECK(l[2].index == 2 && l[2].recommended && l[2].has_highlight && l[2].highlight == 90);
        CHECK(guidance_lanes(&g, GUIDANCE_STALE_MS, l) == 0);
        /* out of order, more than fit, one without a number */
        iap2_buf_init(&b);
        for (i = 20; i >= 0; i--) {
            size_t at = iap2_group_begin(&b, 2);
            if (i != 20) iap2_put_u16(&b, 0, (uint16_t)i);
            iap2_group_end(&b, at);
        }
        CHECK(send(0x5204, &b, 0) && guidance_lanes(&g, 0, l) == GUIDANCE_LANES);
        for (i = 1; i < GUIDANCE_LANES; i++) CHECK(l[i].index == l[i - 1].index + 1);
        CHECK(guidance_message(&g, 0x5204, rec, 0, 0) && guidance_lanes(&g, 0, l) == 0);
    }
    /* malformed and foreign messages change nothing */
    {
        static const uint8_t bad[] = {0, 9, 0, 1, 0};
        struct guidance before = g;
        CHECK(!guidance_message(&g, 0x5201, bad, sizeof(bad), 5));
        CHECK(!guidance_message(&g, 0x5204, bad, sizeof(bad), 5));
        CHECK(!guidance_message(&g, 0x5001, bad, 0, 5));
        CHECK(!memcmp(&before, &g, sizeof(g)));
    }
    /* well-formed lists with random contents (run under the sanitizers) */
    srand(1);
    for (i = 0; i < 200000; i++) {
        uint8_t junk[90];
        struct iap2_buf b;
        int n = rand() % 6, k;
        iap2_buf_init(&b);
        while (n-- > 0) {
            int len = rand() % (int)sizeof(junk);
            if (rand() % 2) len %= 5;
            for (k = 0; k < len; k++) junk[k] = (uint8_t)rand();
            iap2_put_bytes(&b, (uint16_t)(rand() % 15), junk, (size_t)len);
        }
        {
            static const uint16_t ids[] = {0x5201, 0x5202, 0x5204};
            struct guidance_lane l[GUIDANCE_LANES];
            guidance_message(&g, ids[rand() % 3], b.data, b.len, i);
            guidance_lanes(&g, i, l);
        }
        if (guidance_current(&g, i, &v)) k = (int)strlen(v.road);
        iap2_buf_free(&b);
    }
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}

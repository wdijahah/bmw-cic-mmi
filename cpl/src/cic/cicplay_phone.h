/*
 * CarPlay's phone for another plugin in the same process: signal, the current call, dial, accept, end.
 * Self-contained: copy this file, then dlopen("libcicplay.so", RTLD_NOW | RTLD_NOLOAD) and dlsym the two names.
 * Both may be called from any thread and never wait for the phone. Names and numbers are the user's: never log them.
 */
#ifndef CICPLAY_PHONE_H
#define CICPLAY_PHONE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CICPLAY_PHONE_VERSION 1
#define CICPLAY_PHONE_TEXT 64   /* UTF-8 with its NUL, "" not sent */

/* call_state, iAP2's values */
enum {
    CICPLAY_PHONE_IDLE = 0, /* no call */
    CICPLAY_PHONE_SENDING = 1,
    CICPLAY_PHONE_RINGING = 2,
    CICPLAY_PHONE_CONNECTING = 3,
    CICPLAY_PHONE_ACTIVE = 4,
    CICPLAY_PHONE_HELD = 5,
    CICPLAY_PHONE_DISCONNECTING = 6,
};

struct cicplay_phone {
    uint32_t version;   /* CICPLAY_PHONE_VERSION */
    uint8_t linked;     /* 1: the phone's iAP2 link is up, requests are taken */
    int8_t bars;        /* cellular signal 0..5, -1 unknown */
    uint8_t call_state; /* CICPLAY_PHONE_*; of two calls the one ringing, else the one talking */
    uint8_t direction;  /* 0 unknown, 1 incoming, 2 outgoing */
    char carrier[CICPLAY_PHONE_TEXT];
    char name[CICPLAY_PHONE_TEXT];   /* the caller as the phone shows it */
    char number[CICPLAY_PHONE_TEXT]; /* the phone's RemoteID: not necessarily digits only */
};

/* 0, or -1 (CarPlay is not running, or the data is being written: try again); *out is then unchanged.
 * size: sizeof(*out). Never more than that is written, so fields may be added at the end. */
int cicplay_phone_get(struct cicplay_phone *out, uint32_t size);

/* what: */
enum { CICPLAY_PHONE_DIAL = 1, CICPLAY_PHONE_ACCEPT = 2, CICPLAY_PHONE_END = 3 };

/* 0 queued, -1 refused: no phone linked, unknown `what`, ACCEPT with nothing ringing, END with no call, or for DIAL a number that is NULL, empty, over 63 characters
 * or has others than digits + * #. `number` is ignored otherwise. One request is held, the latest; it is dropped if
 * not taken within 2 s. ACCEPT and END are for the call cicplay_phone_get shows: if its state or the call itself has
 * changed when the request is sent, it is dropped. 0 does not say the phone did it: watch call_state. */
int cicplay_phone_request(int what, const char *number);

#ifdef __cplusplus
}
#endif

#endif

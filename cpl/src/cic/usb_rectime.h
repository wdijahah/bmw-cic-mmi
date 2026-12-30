/* How long a recovery from a USB hang took, from the last data to the first picture, in one log line ("USB recovery:"). Only
 * arithmetic; usb_qnx.c keeps the one there is (cp_usb_qnx_mark). */
#ifndef CIC_USB_RECTIME_H
#define CIC_USB_RECTIME_H

#include <stdint.h>
#include <stdio.h>

enum usb_rec_step {
    USB_REC_DATA,                        /* the last bulk IN */
    USB_REC_NOTICED,                     /* the link was taken as dead */
    USB_REC_PORT_OFF,                    /* the port's power went off */
    USB_REC_LISTED,                      /* the next open found the phone */
    USB_REC_OPENED,                      /* and has it in CarPlay mode */
    USB_REC_CARKIT,                      /* com.apple.carkit.service is open */
    USB_REC_PICTURE,                     /* the first picture is on the screen */
    USB_REC_STEPS
};

/* ms (CLOCK_MONOTONIC) of each step, 0: not come. */
struct usb_rec {
    int64_t at[USB_REC_STEPS];
};

/* The step has come: only its first time counts, and only in a recovery. A picture before the phone was opened again is the
 * hung session's. 1 if it was taken. */
static inline int usb_rec_mark(struct usb_rec *r, enum usb_rec_step step, int64_t now)
{
    if (!r->at[USB_REC_DATA] || r->at[step] || (step == USB_REC_PICTURE && !r->at[USB_REC_OPENED]))
        return 0;
    r->at[step] = now;
    return 1;
}

/* "12.60 s from the last data to the picture: noticed +0.51, port off +0.70, ...": each step's time since the one before
 * it that came. One that did not come is "-". */
static inline void usb_rec_text(const struct usb_rec *r, char *out, size_t size)
{
    static const char *const kName[USB_REC_STEPS] = {"", "noticed", "port off", "phone listed", "opened", "carkit open",
                                                     "first picture"};
    int64_t last = r->at[USB_REC_DATA];
    size_t n = 0;
    int i, k;
    char part[USB_REC_STEPS][40];
    for (i = 1; i < USB_REC_STEPS; i++) {
        if (r->at[i]) {
            snprintf(part[i], sizeof(part[i]), "%s +%.2f", kName[i], (double)(r->at[i] - last) / 1000.0);
            last = r->at[i];
        } else {
            snprintf(part[i], sizeof(part[i]), "%s -", kName[i]);
        }
    }
    k = snprintf(out, size, "%.2f s from the last data to the %s:", (double)(last - r->at[USB_REC_DATA]) / 1000.0,
                 r->at[USB_REC_PICTURE] ? "picture" : "last step, NO PICTURE");
    for (i = 1; i < USB_REC_STEPS && k >= 0 && (n += (size_t)k) < size; i++)
        k = snprintf(out + n, size - n, "%s %s", i > 1 ? "," : "", part[i]);
}

#endif

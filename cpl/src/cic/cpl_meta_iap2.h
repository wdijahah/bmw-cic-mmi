/*
 * The writer side of cpl_meta.h: what feeds it from the iAP2 client. Only
 * libcicplay's session code includes this; readers use cpl_meta.h.
 */
#ifndef CPL_META_IAP2_H
#define CPL_META_IAP2_H

#include <stddef.h>
#include <stdint.h>

#include "cicplay_phone.h"
#include "iap2/iap2.h"

/* iap2_callbacks.on_message: takes 0x5001, 0x4155 and 0x4158 and ignores the rest. Runs on the
 * link's control thread. */
void cpl_meta_on_iap2_message(void *user, enum iap2_link link, uint16_t message_id,
                              const uint8_t *body, size_t len);

/* An iAP2 link ended (call from iap2_callbacks.on_closed): clears everything
 * if the data came from that link (valid = 0, seq changes). */
void cpl_meta_link_closed(enum iap2_link link);

/* Clears everything (valid = 0, seq changes). */
void cpl_meta_reset(void);

/* An iAP2 link subscribed: cicplay_phone_request is taken while the USB or the tunnel link is. */
void cpl_meta_link_ready(enum iap2_link link);

/* Takes the pending cicplay_phone_request: CICPLAY_PHONE_DIAL (with `number`), _ACCEPT, _END, or 0 none. */
int cpl_meta_take_request(char number[CICPLAY_PHONE_TEXT]);

#endif

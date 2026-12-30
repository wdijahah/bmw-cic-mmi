/* Host test of cicplay_phone.h: the 0x4155/0x4158 parsers and the request checks of cpl_meta.c, the call message
 * builders, nothing of the user's in the log. In a Linux with gcc, from cpl/:
 *   gcc -Wall -Isrc -Isrc/common -Isrc/cic -D_GNU_SOURCE tools/phone_test.c src/iap2/iap2_messages.c \
 *     src/iap2/iap2_wire.c src/iap2/iap2_nowplaying.c -lpthread -o t && ./t */
#include <assert.h>
#include <stdarg.h>

#include "../src/cic/cpl_meta.c"

static int g_busy_stub;
int cicplay_busy(void) { return g_busy_stub; }

static char g_log[4096];
enum cp_log_level cp_log_threshold;
void cp_log(enum cp_log_level level, const char *tag, const char *fmt, ...)
{
    size_t used = strlen(g_log);
    va_list a;
    (void)level;
    (void)tag;
    va_start(a, fmt);
    vsnprintf(g_log + used, sizeof(g_log) - used, fmt, a);
    va_end(a);
}

static int get(struct cicplay_phone *p) { return cicplay_phone_get(p, sizeof(*p)); }

static void call(const char *uuid, uint8_t state, const char *name, const char *number)
{
    struct iap2_buf b;
    iap2_buf_init(&b);
    if (number)
        iap2_put_string(&b, 0, number);
    if (name)
        iap2_put_string(&b, 1, name);
    iap2_put_u8(&b, 2, state);
    iap2_put_u8(&b, 3, 1);
    iap2_put_string(&b, 4, uuid);
    cpl_meta_on_iap2_message(NULL, IAP2_LINK_USB, IAP2_MSG_CALL_STATE_UPDATE, b.data, b.len);
    iap2_buf_free(&b);
}

int main(void)
{
    struct cicplay_phone p;
    char number[CICPLAY_PHONE_TEXT];

    assert(get(&p) == -1); /* no session */
    g_busy_stub = 1;
    assert(get(&p) == 0 && p.version == 1 && !p.linked && p.bars == -1 && !p.call_state);

    assert(cicplay_phone_request(CICPLAY_PHONE_END, NULL) == -1); /* no link */
    cpl_meta_link_ready(IAP2_LINK_BLUETOOTH);
    assert(cicplay_phone_request(CICPLAY_PHONE_END, NULL) == -1);
    cpl_meta_link_ready(IAP2_LINK_USB);
    assert(cicplay_phone_request(0, NULL) == -1 && cicplay_phone_request(4, NULL) == -1);
    assert(cicplay_phone_request(CICPLAY_PHONE_DIAL, NULL) == -1);
    assert(cicplay_phone_request(CICPLAY_PHONE_DIAL, "") == -1);
    assert(cicplay_phone_request(CICPLAY_PHONE_DIAL, "12 3") == -1);
    assert(cicplay_phone_request(CICPLAY_PHONE_DIAL, "0123456789012345678901234567890123456789012345678901234567890123") == -1);
    assert(!cpl_meta_take_request(number));
    assert(cicplay_phone_request(CICPLAY_PHONE_DIAL, "+49*1#") == 0);
    assert(cpl_meta_take_request(number) == CICPLAY_PHONE_DIAL && !strcmp(number, "+49*1#"));
    assert(!cpl_meta_take_request(number));
    assert(cicplay_phone_request(CICPLAY_PHONE_ACCEPT, NULL) == -1); /* nothing rings */
    assert(cicplay_phone_request(CICPLAY_PHONE_END, NULL) == -1);    /* no call */
    assert(cicplay_phone_request(CICPLAY_PHONE_DIAL, "1") == 0);
    g_request_ms -= REQUEST_MS + 1;
    assert(!cpl_meta_take_request(number)); /* stale */

    struct iap2_buf b;
    iap2_buf_init(&b);
    iap2_put_u8(&b, 0, 4);
    iap2_put_string(&b, 4, "SecretCarrier");
    cpl_meta_on_iap2_message(NULL, IAP2_LINK_USB, IAP2_MSG_COMMUNICATIONS_UPDATE, b.data, b.len);
    iap2_buf_free(&b);
    assert(get(&p) == 0 && p.linked && p.bars == 4 && !strcmp(p.carrier, "SecretCarrier"));

    call("a", CICPLAY_PHONE_ACTIVE, "SecretName", "5551234");
    call("b", CICPLAY_PHONE_RINGING, "Other", NULL);
    assert(get(&p) == 0 && p.call_state == CICPLAY_PHONE_RINGING && !strcmp(p.name, "Other"));
    /* A rings off while its decline waits: the request must not reach the call with the other person. */
    assert(cicplay_phone_request(CICPLAY_PHONE_END, NULL) == 0);
    call("b", CICPLAY_PHONE_IDLE, NULL, NULL);
    assert(!cpl_meta_take_request(number));
    call("c", CICPLAY_PHONE_RINGING, "Third", NULL);
    assert(cicplay_phone_request(CICPLAY_PHONE_ACCEPT, NULL) == 0);
    assert(cpl_meta_take_request(number) == CICPLAY_PHONE_ACCEPT); /* still ringing: sent */
    /* Declined while ringing, answered on the phone meanwhile: not hung up. */
    assert(cicplay_phone_request(CICPLAY_PHONE_END, NULL) == 0);
    call("c", CICPLAY_PHONE_ACTIVE, "Third", NULL);
    assert(!cpl_meta_take_request(number));
    call("c", CICPLAY_PHONE_IDLE, NULL, NULL);
    /* Ended while dialling, the other side picks up meanwhile: still ended. */
    call("d", CICPLAY_PHONE_SENDING, "Fourth", NULL);
    assert(cicplay_phone_request(CICPLAY_PHONE_END, NULL) == 0);
    call("d", CICPLAY_PHONE_ACTIVE, "Fourth", NULL);
    assert(cpl_meta_take_request(number) == CICPLAY_PHONE_END);
    call("d", CICPLAY_PHONE_IDLE, NULL, NULL);
    assert(get(&p) == 0 && p.call_state == CICPLAY_PHONE_ACTIVE && p.direction == 1 &&
           !strcmp(p.name, "SecretName") && !strcmp(p.number, "5551234"));
    assert(!strstr(g_log, "Secret") && !strstr(g_log, "5551234"));

    unsigned char small[12];
    memset(small, 0xAA, sizeof(small)); /* a plugin built with a shorter struct */
    assert(cicplay_phone_get((struct cicplay_phone *)small, 8) == 0 && small[8] == 0xAA && small[11] == 0xAA);

    iap2_buf_init(&b);
    assert(iap2_build_call_request(&b, CICPLAY_PHONE_DIAL, "123") == IAP2_MSG_INITIATE_CALL);
    struct iap2_param q;
    assert(iap2_param_find(b.data, b.len, 1, &q) > 0 && q.len == 4 && !memcmp(q.data, "123", 4));
    iap2_buf_free(&b);
    iap2_buf_init(&b);
    assert(iap2_build_call_request(&b, CICPLAY_PHONE_END, "") == IAP2_MSG_END_CALL);
    iap2_buf_free(&b);

    assert(cicplay_phone_request(CICPLAY_PHONE_END, NULL) == 0);
    cpl_meta_link_closed(IAP2_LINK_USB);
    assert(!cpl_meta_take_request(number)); /* gone with the link */
    assert(get(&p) == 0 && !p.linked && p.bars == -1 && !p.carrier[0] && !p.call_state && !p.name[0]);
    puts("phone_test: ok");
    return 0;
}

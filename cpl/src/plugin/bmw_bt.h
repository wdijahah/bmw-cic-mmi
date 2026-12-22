/* The phone off BMW's own Bluetooth while it is in CarPlay (2027.1.34).
 *
 * At the start of each CarPlay session the iPhone asks the car to drop its Bluetooth (AirPlay's "disableBluetooth", with the
 * phone's address). libcicplay does that for the USB adapter; BMW's own Bluetooth is a second one, and as long as the phone
 * is on it too, calls and Siri go to BMW's telephone. Here HmiMain is asked for it, the way its own phone menu does it.
 *
 * From the disassembly of B1107-501-1123S: CPhoneManager::m_pInstance, + 20 CPxyTelephone, + 28 CPxyBluetooth. In that one
 * + 4968 the property BTDFunctionalityViewer (+ 116 the number of phones, + 132 the phones, 64 bytes each: + 4 the address,
 * a CSvcStream { vptr, data, ., length }, + 56 a bit field), + 5256 the method BTDDisconnectAs (handle, address, role). Of the
 * bit field, bit 2 / 6 / 10 / 18 set = connected as role 1 / 3 / 4 / 2 (CPhoneManager's own search). The handle comes back
 * with the answer; HmiMain's phone menu leaves an answer alone whose handle is not its own.
 *
 * Nothing is unpaired or patched, other phones stay. HMI thread only (HmiMain's services belong to it). Only in the build
 * whose addresses are known, and only if every object has its class's table. Logged without addresses and names. */
#ifndef CPL_BMW_BT_H
#define CPL_BMW_BT_H

enum { BB_TICK_MS = 1000, BB_AGAIN_MS = 6000, BB_MAX = 5, BB_PHONES = 32,
       BB_MGR_TEL = 20, BB_MGR_BT = 28, BB_VIEWER = 4968, BB_DISCONNECT = 5256, BB_COUNT = 116, BB_ITEMS = 132, BB_ITEM = 64,
       BB_ADDRESS = 4, BB_BITS = 56, BB_CALLS = 4188 };
enum { BBF_DISCONNECT, BBF_CALL, BBF_N };
static const CdCode kBbCode[BBF_N] = {
    {0x08b77370UL, {0x2f86,0x2f96,0x2fa6,0x2fb6,0x2fc6,0x2fe6,0xffcb,0x4f22,0xc728,0xdc28,0x3c0c,0x7fd8,0x6ef3,0x6a43,0x6853,0x6963}},
    {0x08c960e4UL, {0x2f86,0x2f96,0x2fa6,0x2fc6,0x2fe6,0x4f22,0xc70f,0xdc0f,0x3c0c,0x6ef3,0x6843,0x6a63,0x6143,0x717c,0x5612,0xd10c}},
};
static const char* const kBbVtable[] = {"_ZTV13CPhoneManager", "_ZTV13CPxyBluetooth", "_ZTVN13CPxyBluetooth23CBTDFunctionalityViewerE",
                                        "_ZTVN13CPxyBluetooth16CBTDDisconnectAsE", "_ZTV13CPxyTelephone", "_ZTV10CSvcStream"};
enum { BBV_MGR, BBV_BT, BBV_VIEWER, BBV_DISCONNECT, BBV_TEL, BBV_STREAM, BBV_N };
static const unsigned char kBbBit[4] = {2, 6, 10, 18}, kBbRole[4] = {1, 3, 4, 2};
static unsigned long g_bb_vt[BBV_N], g_bb_instance = 0;
static int g_bb_ok = -1;                         /* -1 not looked yet */

static unsigned long bb_word(unsigned long p, int at) { return *(const unsigned long*)(p + at); }
/* The object at p, if it has that class's table. */
static int bb_is(unsigned long p, int v) { return cw_ptr_ok(p) && bb_word(p, 0) == g_bb_vt[v]; }
static int bb_ready() {
    if (g_bb_ok >= 0) return g_bb_ok;
    g_bb_ok = 0;
    void* self = dlopen(0, 2);
    if (!self || !g_iba_profile || !str_eq(g_iba_profile->name, "B1107-501-1123S (F30 Rev 76617)")) { clog("BMW Bluetooth: not this HmiMain, left alone"); return 0; }
    for (int f = 0; f < BBF_N; ++f) for (int i = 0; i < 16; ++i)
        if (((const unsigned short*)kBbCode[f].at)[i] != kBbCode[f].sig[i]) { clog_val("BMW Bluetooth: left alone, not the known function", f); return 0; }
    for (int i = 0; i < BBV_N; ++i) {
        unsigned long v = (unsigned long)dlsym(self, kBbVtable[i]);
        if (!v) { clog_val("BMW Bluetooth: left alone, no table", i); return 0; }
        g_bb_vt[i] = v + 8;
    }
    g_bb_instance = (unsigned long)dlsym(self, "_ZN13CPhoneManager11m_pInstanceE");
    if (!g_bb_instance) { clog("BMW Bluetooth: left alone, no phone manager"); return 0; }
    clog("BMW Bluetooth: HmiMain's phone functions recognised");
    return g_bb_ok = 1;
}
/* The bit field of the phone with this address in BMW's list; -1 it is not there, -2 the list is not as expected. */
static int bb_find(unsigned long bt, const unsigned char* mac, unsigned long* address, unsigned char bits[4]) {
    unsigned long view = bt + BB_VIEWER;
    if (!bb_is(view, BBV_VIEWER)) return -2;
    int n = *(const unsigned char*)(view + BB_COUNT);
    unsigned long item = bb_word(view, BB_ITEMS);
    if (!n) return -1;
    if (n > BB_PHONES || !cw_ptr_ok(item)) return -2;
    for (int i = 0; i < n; ++i, item += BB_ITEM) {
        unsigned long a = item + BB_ADDRESS;
        if (!bb_is(a, BBV_STREAM)) return -2;
        if (bb_word(a, 12) != 6) continue;
        const unsigned char* d = (const unsigned char*)bb_word(a, 4);
        if ((unsigned long)d < 0x10000UL || (unsigned long)d >= 0x7c000000UL) return -2;
        int k = 0;
        while (k < 6 && d[k] == mac[k]) ++k;
        if (k < 6) continue;
        for (k = 0; k < 4; ++k) bits[k] = ((const unsigned char*)(item + BB_BITS))[k];
        *address = a;
        return i;
    }
    return -1;
}
/* A call in BMW's telephone, whoever's phone it is. */
static int bb_call(unsigned long tel) {
    unsigned long p = tel + BB_CALLS;
    int n = *(const unsigned char*)(p + BB_COUNT);
    if (n > BB_PHONES || (n && !cw_ptr_ok(bb_word(p, BB_ITEMS)))) return 1;
    for (int i = 0; i < n; ++i) {
        unsigned long state = 0;
        if (((int (*)(unsigned long, int, unsigned long*))kBbCode[BBF_CALL].at)(p, i, &state) && state) return 1;
    }
    return 0;
}
static void bb_tick(long now) {
    static long looked = 0, sent_ms[4];
    static int session = 0, tries[4], told = 0, was_on = 0, handle = 0;
    if (looked && (unsigned long)(now - looked) < (unsigned long)BB_TICK_MS) return;
    looked = now | 1;
    unsigned char mac[6], bits[4];
    int s = g_cp_drop_bt && g_cp_polling ? g_cp_drop_bt(mac) : 0;   /* the session's number once the phone has asked */
    if (!s) return;
    if (s != session) { session = s; told = 0; was_on = 0; for (int k = 0; k < 4; ++k) { tries[k] = 0; sent_ms[k] = 0; } }
    if (file_exists(CPL_BMW_BT_KEEP)) { if (told != 1) { told = 1; clog("BMW Bluetooth: the phone stays on it (Settings)"); } return; }
    if (!bb_ready() || tel_call_state() != CPL_CALL_IDLE) return;
    unsigned long mgr = bb_word(g_bb_instance, 0), bt, tel, address = 0;
    if (!bb_is(mgr, BBV_MGR) || !bb_is(bt = bb_word(mgr, BB_MGR_BT), BBV_BT) || !bb_is(tel = bb_word(mgr, BB_MGR_TEL), BBV_TEL) ||
        !bb_is(bt + BB_DISCONNECT, BBV_DISCONNECT)) {
        if (told != 2) { told = 2; clog("BMW Bluetooth: BMW's phone manager is not there (yet)"); }
        return;
    }
    int i = bb_find(bt, mac, &address, bits);
    if (i < 0) {
        if (told != 3 - i) { told = 3 - i; clog_val("BMW Bluetooth: this phone is not in BMW's list (-1), list not as expected (-2)", i); }
        return;
    }
    int on = 0;
    for (int k = 0; k < 4; ++k) if (bits[kBbBit[k] >> 3] >> (kBbBit[k] & 7) & 1) on |= 1 << k;
    if (on != was_on || told != 6) {
        told = 6; was_on = on;
        clog_val("BMW Bluetooth: this phone is connected as (bits: 1 phone, 2 audio, 4 other, 8 second phone; 0 not)", on);
    }
    if (!on) return;
    if (bb_call(tel)) {
        static int said = 0;
        if (said != s) { said = s; clog("BMW Bluetooth: a call is on in BMW's phone, waiting for its end"); }
        return;
    }
    for (int k = 0; k < 4; ++k) {                          /* one role a second, as BMW's menu asks for one at a time */
        if (!(on & 1 << k) || tries[k] >= BB_MAX || (sent_ms[k] && (unsigned long)(now - sent_ms[k]) < (unsigned long)BB_AGAIN_MS)) continue;
        sent_ms[k] = now | 1; ++tries[k];
        handle = (handle + 1) & 15;
        int ok = ((int (*)(unsigned long, unsigned, unsigned long, int))kBbCode[BBF_DISCONNECT].at)(bt + BB_DISCONNECT, 0x5a00u | (unsigned)handle, address, kBbRole[k]);
        clog_val("BMW Bluetooth: disconnect asked for, role", kBbRole[k]);
        clog_val("  try", tries[k]); clog_val("  sent", ok);
        if (tries[k] == BB_MAX) clog("BMW Bluetooth: last try in this session");
        return;
    }
}
#endif

/* Read-only look at HmiMain's link to the instrument cluster (cpl/CLUSTER_NOTES.md, question 1).
 *
 * Only loads from memory: no function of HmiMain is called, nothing is written to its objects, nothing goes to the MOST
 * ring. CPxyHUD_Terminal::getInstance is NOT used: it creates and registers the object when there is none.
 *
 * Way in: every service object (CSvcBase) holds its node (CSvcMultiNode) at +52. The plugin already has one, the
 * connection master. The node has a CSvcProxyManager at +64, and that has
 *   +36  THmiMap<unsigned short, CSvcBase*>: the objects that exist; key = block << 8 | instance
 *   +92  THmiArray: the ring's registry as last reported, 4 bytes per function block {u16 address, u8 block, u8 instance}
 * CSvcBase: +56 u16 address, +58 u8 block, +59 u8 instance, +88 state (0 off, 1 waiting, 2 connected).
 *
 * From the disassembly of B1107-501-1123S (HmiMain sha256 1fcecdc9c62c...): 0x08d22880, 0x08d28d10, 0x08d29d98,
 * 0x08d29830, 0x08d198a4, 0x08d16d4c. Run it on the HMI thread only: BMW changes both lists there. */
#ifndef CPL_CLUSTER_WATCH_H
#define CPL_CLUSTER_WATCH_H

#define CW_SYM_MASTER  "_ZTV20CPxyConnectionMaster"
#define CW_SYM_MANAGER "_ZTV16CSvcProxyManager"
#define CW_SYM_MAP     "_ZTV7THmiMapItP8CSvcBaseE"
#define CW_SYM_HUD     "_ZTV16CPxyHUD_Terminal"
#define CW_SYM_HUDIF   "_ZTV16CPxyHUDInterface"
#define CW_SYM_VEHICLE "_ZTV11CPxyVehicle"
#define CW_SYM_SPEED   "_ZTVN11CPxyVehicle9CCarSpeedE"
#define CW_SYM_KOMBI   "_ZTV18CPxyKombiInterface"
#define CW_SYM_SELECTION "_ZTVN18CPxyKombiInterface15CKombiSelectionE"

enum { CW_BLOCK_HUD = 0x82, CW_BLOCK_HUDIF = 0xe1, CW_BLOCK_VEHICLE = 0x05 };
enum { CW_MAX_REG = 255, CW_MAX_BUCKETS = 4096, CW_MAX_OBJECTS = 2048 };
/* Why nothing could be read. */
enum { CW_OK = 0, CW_NO_SYMBOL, CW_BAD_MASTER, CW_BAD_NODE, CW_BAD_MANAGER, CW_BAD_MAP, CW_BAD_LIST };
/* An object of ours in the map. */
enum { CW_OBJ_NONE = 0, CW_OBJ_FOUND, CW_OBJ_OTHER_TYPE };

struct CwVptrs { unsigned long master, manager, map, hud, hudif, vehicle, speed, kombi, selection; };   /* _ZTV... + 8, 0 = symbol missing */
struct CwObject { int found; unsigned inst, addr; int state; unsigned long ptr; };
struct CwResult {
    int err;
    unsigned objects;                     /* objects in the map */
    unsigned reg_n; const unsigned char* reg;
    int hud_listed; unsigned hud_addr, hud_inst;      /* block 0x82 in the ring's registry: first entry, and how many */
    struct CwObject hud, hudif, vehicle;
    unsigned long kombi;                  /* CPxyKombiInterface, known by its type only (its block number is not known); 0 = none */
};

static unsigned long cw_u32(unsigned long a) { return *(const volatile unsigned long*)a; }
static unsigned cw_u16(unsigned long a) { return *(const volatile unsigned short*)a; }
static unsigned cw_u8(unsigned long a) { return *(const volatile unsigned char*)a; }
static int cw_ptr_ok(unsigned long a) { return (a & 3UL) == 0 && a >= 0x10000UL && a < 0x7c000000UL; }

static void cw_object(struct CwObject* o, unsigned long p, unsigned key, unsigned long vptr) {
    if (o->found == CW_OBJ_FOUND) return;      /* the first one is enough */
    o->inst = key & 0xff;
    if (!vptr || cw_u32(p) != vptr || cw_u8(p + 58) != (key >> 8)) { o->found = CW_OBJ_OTHER_TYPE; return; }
    o->found = CW_OBJ_FOUND; o->addr = cw_u16(p + 56); o->state = (int)cw_u32(p + 88); o->ptr = p;
}

static int cw_read(unsigned long master, const struct CwVptrs* v, struct CwResult* r) {
    static const struct CwResult none = {0, 0, 0, 0, 0, 0, 0, {0, 0, 0, 0, 0}, {0, 0, 0, 0, 0}, {0, 0, 0, 0, 0}, 0};
    *r = none;
    if (!v->master || !v->manager || !v->map || !v->hud) return r->err = CW_NO_SYMBOL;
    if (!cw_ptr_ok(master) || cw_u32(master) != v->master) return r->err = CW_BAD_MASTER;
    unsigned long node = cw_u32(master + 52);
    if (!cw_ptr_ok(node)) return r->err = CW_BAD_NODE;
    unsigned long mgr = node + 64;
    if (cw_u32(mgr) != v->manager) return r->err = CW_BAD_MANAGER;

    unsigned long map = mgr + 36;
    if (cw_u32(map) != v->map) return r->err = CW_BAD_MAP;
    unsigned long buckets = cw_u32(map + 4), nb = cw_u32(map + 8);
    r->objects = (unsigned)cw_u32(map + 12);
    if (buckets) {
        unsigned seen = 0;
        if (!cw_ptr_ok(buckets) || nb > CW_MAX_BUCKETS) return r->err = CW_BAD_MAP;
        for (unsigned long b = 0; b < nb; ++b)
            for (unsigned long e = cw_u32(buckets + 4 * b); e; e = cw_u32(e)) {
                if (!cw_ptr_ok(e) || ++seen > CW_MAX_OBJECTS) return r->err = CW_BAD_MAP;
                unsigned key = cw_u16(e + 8), block = key >> 8;
                unsigned long p = cw_u32(e + 12);
                if (v->kombi && !r->kombi && cw_ptr_ok(p) && cw_u32(p) == v->kombi) r->kombi = p;
                if (block != CW_BLOCK_HUD && block != CW_BLOCK_HUDIF && block != CW_BLOCK_VEHICLE) continue;
                if (!cw_ptr_ok(p)) return r->err = CW_BAD_MAP;
                if (block == CW_BLOCK_HUD) cw_object(&r->hud, p, key, v->hud);
                else if (block == CW_BLOCK_HUDIF) cw_object(&r->hudif, p, key, v->hudif);
                else cw_object(&r->vehicle, p, key, v->vehicle);
            }
    }

    unsigned long list = cw_u32(mgr + 92), n = cw_u32(mgr + 96);
    if (n > CW_MAX_REG || (n && !cw_ptr_ok(list))) return r->err = CW_BAD_LIST;
    r->reg_n = (unsigned)n; r->reg = (const unsigned char*)list;
    for (unsigned long i = 0; i < n; ++i) {
        if (cw_u8(list + 4 * i + 2) != CW_BLOCK_HUD) continue;
        if (!r->hud_listed++) { r->hud_addr = cw_u16(list + 4 * i); r->hud_inst = cw_u8(list + 4 * i + 3); }
    }
    return CW_OK;
}
/* The car's road speed as HmiMain has it (CPxyVehicle +3036 = CCarSpeed, function 0x221: +100 valid, +124 u16 value, in a
 * unit not known here; 0 = standing). -1 = not known. */
static int cw_road_speed(const struct CwVptrs* v, const struct CwResult* r) {
    if (r->vehicle.found != CW_OBJ_FOUND || !v->speed) return -1;
    unsigned long s = r->vehicle.ptr + 3036;
    if (cw_u32(s) != v->speed || !cw_u32(s + 100)) return -1;
    unsigned n = cw_u16(s + 124);
    return n == 0xffff ? -1 : (int)n;
}
/* What the owner ticked for the info display (CPxyKombiInterface +5828 = CKombiSelection: +100 valid, +124 u16; bit 0x400 is
 * most likely "Navigation"). -1 = not known. */
static int cw_selection(const struct CwVptrs* v, const struct CwResult* r) {
    if (!r->kombi || !v->selection) return -1;
    unsigned long s = r->kombi + 5828;
    return cw_u32(s) == v->selection && cw_u32(s + 100) ? (int)cw_u16(s + 124) : -1;
}
#endif

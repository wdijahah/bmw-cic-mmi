/*
 * layout: finds an order of the functions in L2 with few L1P conflict misses (16 KB, direct-mapped, 32-byte lines).
 * usage: layout LD.MAP SECONDS TRACE...       LD.MAP: build.sh's; TRACE: from "decode ... -T TRACE" of that build
 *
 * Simulated annealing over the orders of .c64avc_hot, .c64avc_hot2 and the functions of .text (SDRAM) that ran, one run per core with its own seed. The cost is the
 * cache model of c64sim.h replayed over the traces. Prints one input section per line: ../layout.txt, which build.sh puts
 * into the linker script. The result fits the code it was made for: make it again when sizes change much (any order works).
 */
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <vector>
typedef uint32_t u32; typedef uint64_t u64;
struct Fn { std::string sec, obj; u32 at, lines; int region; };
static std::vector<Fn> F(1);      /* F[0]: code outside */
static std::vector<u32> ev;          /* events: function << 20 | line in it; 0: outside */
static u32 base[3];
typedef std::vector<int> Order;

static u64 cost(const Order &o, u64 limit)
{
    static thread_local u32 pos[4096]; u32 at[3] = {base[0], base[1], base[2]}; for (int f : o) { pos[f] = at[F[(size_t)f].region]; at[F[(size_t)f].region] += F[(size_t)f].lines; }
    pos[0] = 0x400000u;
    u32 tag[512]; memset(tag, 255, sizeof tag); u32 last = 0; u64 c = 0; size_t n = 0;
    for (u32 e : ev) { u32 l = pos[e >> 20] + (e & 0xfffffu); u32 &t = tag[l & 511]; if (t != l) { t = l; c += last + 1 == l ? 3 : 8; last = l; } if (!(++n & 0xffff) && c > limit) return ~0ull; }
    return c;
}
int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "usage: layout LD.MAP SECONDS TRACE...\n"); return 1; }
    std::ifstream f(argv[1]); std::string l, sec; int region = -1;
    while (std::getline(f, l)) {
        if (!l.empty() && l[0] != ' ') { region = !l.compare(0, 12, ".c64avc_hot ") ? 0 : !l.compare(0, 13, ".c64avc_hot2 ") ? 1 : !l.compare(0, 6, ".text ") ? 2 : -1; if (region >= 0) base[region] = (u32)strtoul(l.c_str() + l.find("0x"), 0, 16) >> 5; continue; }
        if (region < 0) continue;
        char a[256], b[512]; unsigned at, size; int k = sscanf(l.c_str(), " %255s 0x%x 0x%x %511s", a, &at, &size, b);
        if (!l.compare(0, 2, " .") && k >= 1) sec = a;
        if (k != 4) { if (sscanf(l.c_str(), " 0x%x 0x%x %511s", &at, &size, b) != 3 || sec.empty()) continue; }
        if (size) { std::string o = b; if (region == 2 && (sec == ".blobhdr" || o.find(".o") == std::string::npos)) { sec.clear(); continue; } F.push_back({sec, o.substr(o.rfind('/') + 1), at >> 5, (size + 31) >> 5, region}); if (at & 31) { if (region == 2) F.pop_back(); else { fprintf(stderr, "%s is not aligned\n", sec.c_str()); return 1; } } }
        sec.clear();
    }
    std::vector<u32> seen(4096u << 9); u32 stay = 0;
    for (int i = 3; i < argc; i++) {
        std::ifstream t(argv[i], std::ios::binary); u32 v; size_t last = 1; if (!t) { perror(argv[i]); return 1; }
        while (t.read((char *)&v, 4)) { v >>= 5; auto in = [&](size_t k) { return v >= F[k].at && v < F[k].at + F[k].lines; }; if (!in(last)) { for (last = 1; last < F.size() && !in(last); last++) {} } if (last == F.size()) { ev.push_back((v - 0x400000u) & 0xfffffu); last = 1; } else {
            /* a line seen before in the same stay in a function (all smaller than the cache) is still there */
            if (ev.empty() || ev.back() >> 20 != last) stay++;
            u32 &z = seen[last << 9 | (v - F[last].at)]; if (z == stay) continue; z = stay; ev.push_back((u32)last << 20 | (v - F[last].at)); } }
    }
    std::vector<bool> ran(4096); for (u32 e : ev) ran[e >> 20] = true;
    base[2] = (base[2] * 32 + 0x2c + 31 + 0) >> 5;     /* behind the header */ Order first; for (size_t i = 1; i < F.size(); i++) if (F[i].region < 2 || ran[i]) first.push_back((int)i);
    u64 c0 = cost(first, ~0ull); unsigned nt = std::max(2u, std::thread::hardware_concurrency()) * 2 / 3; double secs = atof(argv[2]);
    std::vector<Order> best(nt, first); std::vector<u64> bc(nt, c0), tries(nt); std::vector<std::thread> th;
    for (unsigned t = 0; t < nt; t++) th.emplace_back([&, t] {
        std::mt19937 g(t + 1); Order o = first; u64 c = c0; auto t0 = std::chrono::steady_clock::now(); double x;
        while ((x = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() / secs) < 1) {
            Order n = o; size_t a = g() % n.size(), b = g() % n.size(); if (a == b) continue;
            if (g() % 2) std::swap(n[a], n[b]); else { int v = n[a]; n.erase(n.begin() + (long)a); n.insert(n.begin() + (long)b, v); }
            double T = (double)c0 * 0.01 * pow(0.01, x), lim = (double)c - T * log((g() + 1.0) / 4294967297.0); u64 k = cost(n, (u64)lim); tries[t]++;
            if ((double)k <= lim) { o = n; c = k; if (c < bc[t]) { bc[t] = c; best[t] = o; } }
        } });
    for (auto &t : th) t.join();
    size_t w = (size_t)(std::min_element(bc.begin(), bc.end()) - bc.begin());
    fprintf(stderr, "%zu functions, %zu line changes, stall estimate %llu -> %llu (all runs %llu..%llu, %llu tries each)\n", first.size(), ev.size(), (unsigned long long)c0, (unsigned long long)bc[w], (unsigned long long)bc[w], (unsigned long long)*std::max_element(bc.begin(), bc.end()), (unsigned long long)tries[0]);
    printf("# The order of the functions, for few instruction cache conflicts; build.sh puts it into the linker script. Any order works.\n# Made by sim/layout.cpp, see README.md. Do not edit.\n");
    for (int r = 0; r < 3; r++) for (int k : best[w]) if (F[(size_t)k].region == r) printf("%s %s %s\n", r == 2 ? "text" : r ? "hot2" : "hot", F[(size_t)k].obj.c_str(), F[(size_t)k].sec.c_str());
}

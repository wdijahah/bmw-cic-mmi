/* loading a prepared blob (prepare.py) into the simulator */
#pragma once
#include "c64sim.h"
#include <algorithm>
using namespace c64;
static std::map<std::string, u32> S;
static std::vector<u8> slurp(const std::string &f) { FILE *h = fopen(f.c_str(), "rb"); if (!h) { perror(f.c_str()); exit(1); } std::vector<u8> v; u8 b[65536]; size_t n; while ((n = fread(b, 1, sizeof b, h)) > 0) v.insert(v.end(), b, b + n); fclose(h); return v; }
static u32 sym(const char *n) { auto i = S.find(n); if (i == S.end()) { fprintf(stderr, "no symbol %s\n", n); exit(1); } return i->second; }

static void load(Sim &m, const std::string &dir)
{
    std::ifstream f(dir + "/syms"); std::string a, n; while (f >> a >> n) { u32 v = (u32)strtoul(a.c_str(), 0, 16); S[n] = v; if (n.compare(0, 4, "blob") && n.compare(0, 6, "c64hot") && n.compare(0, 6, "c64l2c")) m.syms[v] = n; }
    std::vector<u8> b = slurp(dir + "/blob.bin"); memcpy(m.p(sym("blob_header"), (u32)b.size()), b.data(), b.size());
    for (const char *s : {"main", "hot", "hot2", "ipc"}) m.load_dis((dir + "/" + s + ".dis").c_str());
    m.index();
    for (const char *s : {"c64hot", "c64hot2", "c64l2c"}) { std::string t = s; u32 n_ = sym((t + "_size").c_str()); memcpy(m.p(sym((t + "_run").c_str()), n_), m.p(sym((t + "_load").c_str()), n_), n_); }
}

// reed_regime in.bin out.bin list.txt: every reed rank built in one regime. Along a rank the voicer's tongue moves
// smoothly: its tuning against the note (fr / f), its width and its rest opening follow the compass. The generator
// voiced each pipe on its own and kept the first setting that spoke, so neighbours can stand in different regimes
// (a tongue tuned 1.33 x the note beside one at 2.04 x; a 35 mm tongue among 5 mm ones), which the ear hears as a
// pipe of another stop. Each rank's three are fitted (from its pipes whose tongue is within 1.5 x the note) with a robust quadratic over the compass (in semitones, on
// their logarithms, bisquare weights: the regime most of the rank stands in); a pipe off the curves (tuning more
// than 10 %, width 25 %, rest opening 40 %) is rebuilt on them (its closure kept in proportion, its trim from 1),
// and listed (rank label, key) for the voicer, which cuts it to pitch and voices it there.
#include "engine/Engine.hpp"
#include "organ_bin.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
using namespace pipe;

static std::string rankLabel(int r) {
    int same = 0; for (int q = 0; q < kNumRanks; ++q) same += std::strcmp(kRanks[q].name, kRanks[r].name) == 0;
    return same > 1 ? std::string(kRanks[r].name) + " (" + divisionName(kRanks[r].division) + ")" : std::string(kRanks[r].name);
}
// robust quadratic (IRLS, bisquare at 4.685 MAD-sigma)
static std::vector<double> robustQuad(const std::vector<double>& x, const std::vector<double>& y, const std::vector<double>& w0) {
    const size_t n = x.size(); std::vector<double> w = w0, fit(n);
    double xm = 0; for (double v : x) xm += v; xm /= n;
    for (int it = 0; it < 20; ++it) {
        double S[3][4] = {};
        for (size_t i = 0; i < n; ++i) { const double t = x[i] - xm, b[3] = { 1, t, t * t };
            for (int a = 0; a < 3; ++a) { for (int c = 0; c < 3; ++c) S[a][c] += w[i] * b[a] * b[c]; S[a][3] += w[i] * b[a] * y[i]; } }
        for (int a = 0; a < 3; ++a) { int pv = a; for (int r = a + 1; r < 3; ++r) if (std::fabs(S[r][a]) > std::fabs(S[pv][a])) pv = r;
            for (int c = 0; c < 4; ++c) std::swap(S[a][c], S[pv][c]);
            for (int r = 0; r < 3; ++r) if (r != a) { const double f = S[r][a] / S[a][a]; for (int c = 0; c < 4; ++c) S[r][c] -= f * S[a][c]; } }
        const double c0 = S[0][3] / S[0][0], c1 = S[1][3] / S[1][1], c2 = S[2][3] / S[2][2];
        std::vector<double> res(n);
        // beyond the pipes it is fitted from, the curve goes on straight (its slope at the end): a quadratic's bend
        // carried past its data says nothing about pipes it never saw
        double lo = 1e9, hi = -1e9; for (size_t i = 0; i < n; ++i) if (w0[i] > 0) { lo = std::min(lo, x[i]); hi = std::max(hi, x[i]); }
        auto at = [&](double xx) {
            const double e = xx < lo ? lo : xx > hi ? hi : xx, t = e - xm;
            return c0 + c1 * t + c2 * t * t + (c1 + 2 * c2 * t) * (xx - e);
        };
        for (size_t i = 0; i < n; ++i) { fit[i] = at(x[i]); res[i] = std::fabs(y[i] - fit[i]); }
        std::vector<double> rs; for (size_t i = 0; i < n; ++i) if (w0[i] > 0) rs.push_back(res[i]);
        std::nth_element(rs.begin(), rs.begin() + rs.size() / 2, rs.end());
        const double s = std::max(1e-4, rs[rs.size() / 2] / 0.6745);
        for (size_t i = 0; i < n; ++i) { const double u = res[i] / (4.685 * s); w[i] = w0[i] * (u >= 1 ? 0 : (1 - u * u) * (1 - u * u)); }
    }
    return fit;
}

int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: reed_regime in.bin out.bin list.txt\n"); return 1; }
    OrganBin b; std::string why; if (!b.read(argv[1], why)) { std::fprintf(stderr, "%s\n", why.c_str()); return 1; }
    FILE* L = std::fopen(argv[3], "w");
    int total = 0;
    for (int r = 0; r < kNumRanks; ++r) {
        if (kRanks[r].kind != kKindReed) continue;
        std::vector<int> keys; std::vector<double> x, lr, lw, lx, cl;
        for (int k = 0; k < 128; ++k) { const int i = organ::kOrganReedPipe[r][k]; if (i < 0) continue; const ReedPipeSpec& p = b.reeds[(size_t)i];
            keys.push_back(k); x.push_back(12 * std::log2(p.target / 440.0)); lr.push_back(std::log(p.fr / p.target)); lw.push_back(std::log(p.w)); lx.push_back(std::log(p.x0)); cl.push_back(p.xs / p.x0); }
        if (keys.size() < 6) continue;
        // the curves are those of the pipes in the rank's regime: a tongue tuned within 1.5 x its note (the reed sounds just
        // under its resonator, the tongue above the note: Nagy/Rucz 2016). A tongue at 1.6 - 2 x stands at the edge of the
        // generator's search (2 x the resonance), where it went when nothing nearer spoke on the earlier physics.
        std::vector<double> w0(keys.size()); for (size_t j = 0; j < keys.size(); ++j) w0[j] = std::exp(lr[j]) < 1.5 ? 1.0 : 0.0;
        const auto fr = robustQuad(x, lr, w0), fw = robustQuad(x, lw, w0), fx = robustQuad(x, lx, w0);
        std::vector<double> cs = cl; std::nth_element(cs.begin(), cs.begin() + cs.size() / 2, cs.end()); const double close = cs[cs.size() / 2];
        int n = 0; std::string line;
        for (size_t j = 0; j < keys.size(); ++j) {
            const bool off = std::fabs(lr[j] - fr[j]) > std::log(1.10) || std::fabs(lw[j] - fw[j]) > std::log(1.25) || std::fabs(lx[j] - fx[j]) > std::log(1.40);
            if (!off) continue;
            ReedPipeSpec& p = b.reeds[(size_t)organ::kOrganReedPipe[r][keys[j]]];
            char t[96]; std::snprintf(t, sizeof t, " %d(%.2f/%.1f/%.2f->%.2f/%.1f/%.2f)", keys[j], p.fr / p.target, p.w * 1e3, p.x0 * 1e3, std::exp(fr[j]), std::exp(fw[j]) * 1e3, std::exp(fx[j]) * 1e3); line += t;
            p.fr = (float)(p.target * std::exp(fr[j])); p.w = (float)std::exp(fw[j]); p.x0 = (float)std::exp(fx[j]); p.xs = (float)(close * p.x0); p.trim = 1.f;
            std::fprintf(L, "%s\t%d\n", rankLabel(r).c_str(), keys[j]); ++n;
        }
        total += n;
        std::printf("%-30s %2d of %2zu rebuilt:%s\n", rankLabel(r).c_str(), n, keys.size(), line.c_str());
    }
    std::fclose(L);
    std::printf("%d reed pipes rebuilt on their rank's curves\n", total);
    return b.write(argv[2]) ? 0 : 1;
}

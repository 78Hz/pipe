// flue_seed in.bin out.bin seeds.txt list.txt: a section of a flue rank rebuilt on the voicing of a pipe beside it.
// The generator voiced each pipe on its own and kept the first setting that spoke, so a section of a rank can stand
// in another voicing (Salicional 8' C-G#: a 0.09 mm flue on 720 Pa where the rank above has 0.3 mm on 412 Pa,
// 10 dB under it), further from its neighbours than the voicer's single changes reach. A voicer regulating such a
// section starts again from the voicing of the pipe beside it, in proportion to the pipe's own mouth: its flue,
// cut-up, languid and toe hole each carried on as the power of the mouth width they follow over the reference pipes
// (a voicer keeps a string's flue all but constant down the compass while its cut-up follows the mouth: Celeste 8'
// c'-a': flue ~ mouth^0.2, cut-up ~ mouth^1), its foot pressure the references' median and its jet (languid height,
// gain, noise, beard) the nearest reference's; its own body, mouth width and pitch kept, its trim from 1 and no
// speaking threshold (the voicer cuts it to pitch and sets them). Each line of seeds.txt: "rank label<TAB>from
// key<TAB>to key<TAB>first reference key[<TAB>last reference key]" (one reference: in proportion to the mouth); the
// pipes rebuilt are listed (rank label, key) in list.txt for the voicer. Or "rank label<TAB>from<TAB>to<TAB>edit<TAB>
// flue=3 foot=0.6": the section's own voicing taken further than the voicer's single changes go (Celeste 8' c-b: its
// 0.055 mm flue on 750 Pa, 13 dB under the rank, overblows at twice the flue on that wind and speaks on three times it
// at 0.6 of it), by the Workshop's ratios (PipeEdit field names).
#include "engine/Engine.hpp"
#include "engine/PipeEdit.hpp"
#include "organ_bin.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <algorithm>
using namespace pipe;

static std::string rankLabel(int r) {
    int same = 0; for (int q = 0; q < kNumRanks; ++q) same += std::strcmp(kRanks[q].name, kRanks[r].name) == 0;
    return same > 1 ? std::string(kRanks[r].name) + " (" + divisionName(kRanks[r].division) + ")" : std::string(kRanks[r].name);
}

int main(int argc, char** argv) {
    if (argc < 5) { std::fprintf(stderr, "usage: flue_seed in.bin out.bin seeds.txt list.txt\n"); return 1; }
    OrganBin b; std::string why; if (!b.read(argv[1], why)) { std::fprintf(stderr, "%s\n", why.c_str()); return 1; }
    std::ifstream in(argv[3]); FILE* L = std::fopen(argv[4], "w");
    std::string line; int total = 0, bad = 0;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ss(line); std::string label, a, z, rk, rk2;
        if (!std::getline(ss, label, '\t') || !std::getline(ss, a, '\t') || !std::getline(ss, z, '\t') || !std::getline(ss, rk, '\t')) continue;
        if (!std::getline(ss, rk2, '\t')) rk2 = rk;
        int r = -1; for (int q = 0; q < kNumRanks; ++q) if (rankLabel(q) == label) r = q;
        if (r < 0 || kRanks[r].kind == kKindReed) { std::fprintf(stderr, "no flue rank %s\n", label.c_str()); ++bad; continue; }
        if (rk == "edit") {   // the section's own voicing changed by the Workshop's ratios ("flue=3 foot=0.6"), each pipe rebuilt
            PipeEdit e; std::istringstream es(rk2); std::string f;
            while (es >> f) { const size_t q = f.find('='); if (q == std::string::npos) continue;
                for (int k = 0; k < kNumEditFields; ++k) if (f.substr(0, q) == kEditFieldIds[k]) e.v[k] = std::stof(f.substr(q + 1)); }
            for (int k = std::stoi(a); k <= std::stoi(z); ++k) {
                const int i = organ::kOrganPipe[r][k]; if (i < 0) continue;
                FluePipeSpec out; if (!edit::editFlue(r, k, b.flues[(size_t)i], e, out, why)) { std::fprintf(stderr, "%s %d: %s\n", label.c_str(), k, why.c_str()); ++bad; continue; }
                out.speak = 0; b.flues[(size_t)i] = out;
                std::printf("%s %d: %s\n", label.c_str(), k, rk2.c_str());
                std::fprintf(L, "%s\t%d\n", label.c_str(), k); ++total;
            }
            continue;
        }
        const int from = std::stoi(a), to = std::stoi(z), ra = std::stoi(rk), rb = std::stoi(rk2);
        // the reference pipes: each quantity q (flue, cut-up, languid, toe) as a power of the mouth width over them,
        // log q = c + e log Wm (least squares; one reference pipe: e = 1, in proportion to the mouth)
        struct Ref { int key; FluePipeSpec spec; flue::Design d; };
        std::vector<Ref> refs;
        for (int k = std::min(ra, rb); k <= std::max(ra, rb); ++k) {
            const int i = organ::kOrganPipe[r][k]; if (i < 0) continue;
            Ref x; x.key = k; x.spec = b.flues[(size_t)i];
            if (!edit::flueDesign(r, k, x.spec, x.d, why)) { std::fprintf(stderr, "%s %d: %s\n", label.c_str(), k, why.c_str()); ++bad; continue; }
            refs.push_back(x);
        }
        if (refs.empty()) { std::fprintf(stderr, "%s: no reference pipes\n", label.c_str()); ++bad; continue; }
        auto fit = [&](auto get, double& c, double& e) {
            double sx = 0, sy = 0, sxx = 0, sxy = 0; int n = 0;
            for (auto& x : refs) { const double v = get(x.d); if (v <= 0) continue; const double lx = std::log(x.d.mouthWidth), ly = std::log(v); sx += lx; sy += ly; sxx += lx * lx; sxy += lx * ly; ++n; }
            if (n == 0) { c = NAN; e = 1; return; }
            const double den = n * sxx - sx * sx;
            e = n >= 3 && std::fabs(den) > 1e-12 ? (n * sxy - sx * sy) / den : 1.0;
            c = (sy - e * sx) / n;
        };
        double cF, eF, cC, eC, cL, eL, cT, eT;
        fit([](const flue::Design& d) { return d.flue; }, cF, eF);
        fit([](const flue::Design& d) { return d.cutup; }, cC, eC);
        fit([](const flue::Design& d) { return d.languid; }, cL, eL);
        fit([](const flue::Design& d) { return d.toe; }, cT, eT);
        std::vector<double> feet; for (auto& x : refs) feet.push_back(x.d.footPa);
        std::sort(feet.begin(), feet.end()); const double foot = feet[feet.size() / 2];
        std::printf("%s from %d-%d: flue ~ mouth^%.2f, cut-up ^%.2f, languid ^%.2f, toe ^%.2f, foot %.0f Pa\n", label.c_str(), std::min(ra, rb), std::max(ra, rb), eF, eC, eL, eT, foot);
        for (int k = from; k <= to; ++k) {
            const int i = organ::kOrganPipe[r][k]; if (i < 0 || (k >= std::min(ra, rb) && k <= std::max(ra, rb))) continue;
            FluePipeSpec& p = b.flues[(size_t)i];
            flue::Design d; if (!edit::flueDesign(r, k, p, d, why)) { std::fprintf(stderr, "%s %d: %s\n", label.c_str(), k, why.c_str()); ++bad; continue; }
            const Ref* near = &refs[0]; for (auto& x : refs) if (std::abs(x.key - k) < std::abs(near->key - k)) near = &x;
            const double lw = std::log(d.mouthWidth);
            const double h0 = d.flue, f0 = d.footPa;
            d.flue = std::exp(cF + eF * lw); d.cutup = std::exp(cC + eC * lw); d.g.cutup = d.cutup; d.languid = std::exp(cL + eL * lw);
            d.toe = std::isnan(cT) ? 0.0 : std::exp(cT + eT * lw); d.footPa = foot;
            flue::JetParams jp = edit::jetOf(near->spec); jp.speak = 0;
            const FluePipeSpec out = flue::specOf(d, jp);
            const float target = p.target, valve = p.valve;
            p = out; p.target = target; p.trim = 1.f; p.valve = valve;
            std::printf("  %d: flue %.3f -> %.3f mm, cut-up %.2f mm, toe %.1f mm, foot %.0f -> %.0f Pa (jet of %d)\n", k, h0 * 1e3, d.flue * 1e3, d.cutup * 1e3, d.toe * 1e3, f0, d.footPa, near->key);
            std::fprintf(L, "%s\t%d\n", label.c_str(), k); ++total;
        }
    }
    std::fclose(L);
    if (!b.write(argv[2])) { std::fprintf(stderr, "cannot write %s\n", argv[2]); return 1; }
    std::printf("%d pipes rebuilt%s\n", total, bad ? " (with errors)" : "");
    return bad ? 1 : 0;
}

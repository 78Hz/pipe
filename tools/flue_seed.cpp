// flue_seed in.bin out.bin seeds.txt list.txt: a section of a flue rank rebuilt on the voicing of a pipe beside it.
// The generator voiced each pipe on its own and kept the first setting that spoke, so a section of a rank can stand
// in another voicing (Salicional 8' C-G#: a 0.09 mm flue on 720 Pa where the rank above has 0.3 mm on 412 Pa,
// 10 dB under it), further from its neighbours than the voicer's single changes reach. A voicer regulating such a
// section starts again from the voicing of the pipe beside it, in proportion to the pipe's own mouth: its flue,
// cut-up, languid and toe hole scaled by the mouth widths (the toe's area kept in proportion to the flue's, so the
// foot takes the same wind), its foot pressure and its jet (languid height, gain, noise, beard) the neighbour's; its
// own body, mouth width and pitch kept, its trim from 1 and no speaking threshold (the voicer cuts it to pitch and
// sets them). Each line of seeds.txt: "rank label<TAB>from key<TAB>to key<TAB>reference key"; the pipes rebuilt are
// listed (rank label, key) in list.txt for the voicer.
#include "engine/Engine.hpp"
#include "engine/PipeEdit.hpp"
#include "organ_bin.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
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
        std::istringstream ss(line); std::string label, a, z, rk;
        if (!std::getline(ss, label, '\t') || !std::getline(ss, a, '\t') || !std::getline(ss, z, '\t') || !std::getline(ss, rk, '\t')) continue;
        int r = -1; for (int q = 0; q < kNumRanks; ++q) if (rankLabel(q) == label) r = q;
        if (r < 0 || kRanks[r].kind == kKindReed) { std::fprintf(stderr, "no flue rank %s\n", label.c_str()); ++bad; continue; }
        const int from = std::stoi(a), to = std::stoi(z), ref = std::stoi(rk);
        const int ri = organ::kOrganPipe[r][ref];
        if (ri < 0) { std::fprintf(stderr, "%s: no pipe at %d\n", label.c_str(), ref); ++bad; continue; }
        const FluePipeSpec R = b.flues[(size_t)ri];
        flue::Design dr; if (!edit::flueDesign(r, ref, R, dr, why)) { std::fprintf(stderr, "%s %d: %s\n", label.c_str(), ref, why.c_str()); ++bad; continue; }
        for (int k = from; k <= to; ++k) {
            const int i = organ::kOrganPipe[r][k]; if (i < 0 || k == ref) continue;
            FluePipeSpec& p = b.flues[(size_t)i];
            flue::Design d; if (!edit::flueDesign(r, k, p, d, why)) { std::fprintf(stderr, "%s %d: %s\n", label.c_str(), k, why.c_str()); ++bad; continue; }
            const double s = d.mouthWidth / dr.mouthWidth;
            const double h0 = d.flue, f0 = d.footPa;
            d.flue = dr.flue * s; d.cutup = dr.cutup * s; d.g.cutup = d.cutup; d.languid = dr.languid * s;
            d.toe = dr.toe > 0 ? dr.toe * s : 0.0; d.footPa = dr.footPa;
            flue::JetParams jp = edit::jetOf(R); jp.speak = 0;
            const FluePipeSpec out = flue::specOf(d, jp);
            const float target = p.target, valve = p.valve;
            p = out; p.target = target; p.trim = 1.f; p.valve = valve;
            std::printf("%s %d: flue %.3f -> %.3f mm, foot %.0f -> %.0f Pa (from %d, mouth x%.2f)\n", label.c_str(), k, h0 * 1e3, d.flue * 1e3, f0, d.footPa, ref, s);
            std::fprintf(L, "%s\t%d\n", label.c_str(), k); ++total;
        }
    }
    std::fclose(L);
    if (!b.write(argv[2])) { std::fprintf(stderr, "cannot write %s\n", argv[2]); return 1; }
    std::printf("%d pipes rebuilt%s\n", total, bad ? " (with errors)" : "");
    return bad ? 1 : 0;
}

// regulate survey.txt targets.txt uneven.txt [timbreTol]: from a survey (engine_voicer survey), each rank's regulation
// curves of level and brightness (judge::rankLine, as the pipe test judges them), written as the voicer's TARGETS
// (rank label, key, level dB, brightness) and the pipes off them by more than the tolerances (rank label, key).
// Each rank's spread about its curves is printed (dB; brightness as log2).
#include "engine/Engine.hpp"
#include "../tests/PipeJudge.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>
using namespace pipe;

static std::string rankLabel(int r) {
    int same = 0; for (int q = 0; q < kNumRanks; ++q) same += std::strcmp(kRanks[q].name, kRanks[r].name) == 0;
    return same > 1 ? std::string(kRanks[r].name) + " (" + divisionName(kRanks[r].division) + ")" : std::string(kRanks[r].name);
}
int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: regulate survey.txt targets.txt uneven.txt [timbreTol]\n"); return 1; }
    const double ttol = argc > 4 ? std::atof(argv[4]) : judge::kTimbreTol;
    std::map<std::string, int> rankOf; for (int r = 0; r < kNumRanks; ++r) rankOf[rankLabel(r)] = r;
    struct P { int key; double level, bright; };
    std::map<int, std::vector<P>> rows;
    FILE* f = std::fopen(argv[1], "r"); if (!f) return 1;
    static char line[1 << 16];
    while (std::fgets(line, sizeof line, f)) {
        char* t1 = std::strchr(line, '\t'); if (!t1) continue; *t1 = 0;
        const auto it = rankOf.find(line); if (it == rankOf.end()) continue;
        const int key = std::atoi(t1 + 1);
        const char* lv = std::strstr(t1 + 1, "[level "); if (!lv) continue;   // the first rate's reading
        double level = 0, bright = 0; if (std::sscanf(lv, "[level %lf dB bright %lf", &level, &bright) < 2) continue;
        if (level < -75) continue;
        rows[it->second].push_back({ key, level, bright });
    }
    std::fclose(f);
    FILE* T = std::fopen(argv[2], "w"); FILE* U = std::fopen(argv[3], "w");
    int nU = 0;
    std::printf("%-30s %5s %8s %8s %6s %8s %8s %6s\n", "rank", "pipes", "lev rms", "lev max", ">tol", "brt rms", "brt max", ">tol");
    for (auto& [r, ps] : rows) {
        if (ps.size() < 5) continue;
        std::vector<double> x, lv, xb, lb; std::vector<size_t> bi;
        for (size_t i = 0; i < ps.size(); ++i) { const double s = 12 * std::log2(judge::pipeHz(r, ps[i].key) / 440.0); x.push_back(s); lv.push_back(ps[i].level);
            if (ps[i].bright > 0) { xb.push_back(s); lb.push_back(std::log2(ps[i].bright)); bi.push_back(i); } }
        const auto lw = judge::levelWeights(x, lv, judge::levelWindow(kRanks[r].kind == kKindReed));
        const auto lf = judge::rankCurve(x, lv, lw);
        std::vector<double> bfit(ps.size(), NAN);
        if (xb.size() >= 5) { std::vector<double> wb; for (size_t j : bi) wb.push_back(lw[j]); const auto bf = judge::rankCurve(xb, lb, wb); for (size_t j = 0; j < bi.size(); ++j) bfit[bi[j]] = bf[j]; }
        double ls = 0, lm = 0, bs = 0, bm = 0; int nl = 0, nb = 0, cb = 0;
        for (size_t i = 0; i < ps.size(); ++i) {
            const double dl = ps[i].level - lf[i]; ls += dl * dl; lm = std::max(lm, std::fabs(dl));
            const bool offL = std::fabs(dl) > judge::kLevelTol; nl += offL;
            double db = 0; bool offB = false;
            if (!std::isnan(bfit[i]) && ps[i].bright > 0) { db = std::log2(ps[i].bright) - bfit[i]; bs += db * db; ++cb; bm = std::max(bm, std::fabs(db)); offB = std::fabs(db) > ttol; nb += offB; }
            std::fprintf(T, "%s\t%d\t%.3f\t%.4f\n", rankLabel(r).c_str(), ps[i].key, lf[i], std::isnan(bfit[i]) ? NAN : std::exp2(bfit[i]));
            if (offL || offB) { std::fprintf(U, "%s\t%d\n", rankLabel(r).c_str(), ps[i].key); ++nU; }
        }
        std::printf("%-30s %5zu %8.2f %8.1f %6d %8.3f %8.2f %6d\n", rankLabel(r).c_str(), ps.size(), std::sqrt(ls / ps.size()), lm, nl, cb ? std::sqrt(bs / cb) : 0.0, bm, nb);
    }
    std::fclose(T); std::fclose(U);
    std::printf("%d pipes off their rank's curves\n", nU);
}

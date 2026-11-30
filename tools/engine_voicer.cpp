// Voices the organ's pipes through the engine itself: every candidate pipe is played as the plugin plays
// it (on its groove, in its chest's wind, in the organ's air, with the tuner, the key action and the
// tremulant) and judged by the pipe test's own judge (tests/PipeJudge.hpp), at 48 and 44.1 kHz. A pipe is
// accepted only when it passes at both rates.
//
//   engine_voicer survey <in.bin> <report.txt>                  judge every pipe as it is
//   engine_voicer voice  <in.bin> <out.bin> <report.txt>        cut every pipe to pitch on the engine and
//                                                               re-voice the ones that fail
//   engine_voicer speak  <in.bin> <out.bin> <report.txt>        set every flue pipe's speaking threshold (the
//                                                               least that keeps its pitch within a semitone as it dies)
//
// Environment: ONLY=<rank name part> KEYS=a-b  THREADS=n  RATES=48000,44100  CHECKPOINT=<file> (voice:
// each finished pipe is appended, so a stopped run resumes)  MARGIN=m (voice within m of every limit,
// judge::gMargin)  KEEP_SPEAK (voice: keep each flue pipe's speaking threshold; by default the voicing starts
// with none and sets one, inside the search, for a pipe whose only faults are its release or its return after a
// deep sag).
//
// What the voicer may change is what a voicer changes at the voicing machine. A flue pipe: the toe hole
// (its wind), a harmonic pipe's hole at half its length, the cut-up, the flue (windway) width, the languid (the jet's height against the lip: y0/b),
// the nicking and the jet's strength (the family's gain), a beard; and it is cut to pitch (the whole pipe
// scaled, the trim). A reed: the toe hole (an open boot to a bored hole), the tongue's curve (its rest
// opening), its width, the boot pressure, and the tuning (tongue and resonator, the trim). The search
// tries one change at a time, smallest first, then pairs, and keeps the first that passes: the least
// the voicer had to do.
#include "../tests/PipeJudge.hpp"
#include "engine/PipeEdit.hpp"
#include "organ_bin.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>
#include <algorithm>

using namespace pipe;

struct PipeRef { int rank, key; bool reed; int idx; };

static std::vector<int> rates() {
    std::vector<int> r;
    const char* e = std::getenv("RATES"); std::string s = e ? e : "48000,44100";
    size_t p = 0; while (p < s.size()) { size_t q = s.find(',', p); if (q == std::string::npos) q = s.size(); r.push_back(std::atoi(s.substr(p, q - p).c_str())); p = q + 1; }
    return r;
}

// One thread's engines, one per rate.
static std::string rankLabel(int r);
// TARGETS=file: regulation, a line "rank name<TAB>key<TAB>level dB<TAB>brightness" a pipe (the rank's smooth curves at
// that pipe, tools/regulate.py); a pipe is then judged against them too (judge::Verdict::evenOk)
static void targetFor(int rank, int key, double& level, double& bright) {
    static const std::map<std::pair<std::string, int>, std::pair<double, double>> t = [] {
        std::map<std::pair<std::string, int>, std::pair<double, double>> m;
        if (const char* path = std::getenv("TARGETS")) if (FILE* f = std::fopen(path, "r")) {
            char line[512];
            while (std::fgets(line, sizeof line, f)) {
                char* a = std::strchr(line, '\t'); if (!a) continue; int k; double l, b;
                if (std::sscanf(a + 1, "%d\t%lf\t%lf", &k, &l, &b) == 3) m[{ std::string(line, a), k }] = { l, b };
            }
            std::fclose(f);
        }
        return m;
    }();
    const auto it = t.find({ rankLabel(rank), key });
    if (it != t.end()) { level = it->second.first; bright = it->second.second; }
}
struct Bench {
    std::vector<std::unique_ptr<judge::Rig>> rigs;
    // the pipe as installed, for ROBUST
    bool hasF = false, hasR = false; FluePipeSpec lastF{}; ReedPipeSpec lastR{};
    Bench() { for (int fs : rates()) rigs.push_back(std::make_unique<judge::Rig>(fs)); }
    void install(const PipeRef& p, const FluePipeSpec* f, const ReedPipeSpec* r) {
        hasF = f != nullptr; hasR = r != nullptr; if (f) lastF = *f; if (r) lastR = *r;
        put(p, f, r);
    }
    void put(const PipeRef& p, const FluePipeSpec* f, const ReedPipeSpec* r) {
        for (auto& g : rigs) {
            auto set = std::make_unique<PipeEditSet>();
            if (f) set->flue[p.rank * 128 + p.key] = *f;
            if (r) set->reed[p.rank * 128 + p.key] = *r;
            g->en->setVoicingOverride(std::move(set));
        }
    }
    // every rate; with o.stopEarly the next rate is heard only when this one passes
    std::vector<judge::Verdict> judgeAll(const PipeRef& p, const judge::Options& o0) {
        std::vector<judge::Verdict> v;
        judge::Options o = o0; targetFor(p.rank, p.key, o.levelTarget, o.brightTarget);
        for (auto& g : rigs) { v.push_back(judge::judgePipe(*g, p.rank, p.key, o)); if (o.stopEarly && !v.back().pass()) break; }
        // ROBUST=1: a pipe that passes must pass again with its length changed by one part in 100,000 either way (a
        // fiftieth of a cent, which the tuner takes up), and by a tenth of that. A pipe whose speech turns on so small a change is at a
        // bifurcation: it passes or fails with the last bits of the arithmetic, which differ between compilers and
        // their maths libraries (the Unterwerk Clairon 4' at c#7 held within 0.5 c here and drifted 8 c on
        // GitHub's Linux build; changing its tongue's curve by 1e-5 drifts it 6 c here too).
        // (ROBUST=<e>: those changes are e and e / 10 either way)
        static const bool robust = std::getenv("ROBUST") != nullptr;
        static const double re = [] { const char* r = std::getenv("ROBUST"); const double x = r ? std::atof(r) : 0.0; return x > 0 && x < 0.01 ? x : 1e-5; }();
        if (robust && v.size() == rigs.size() && std::all_of(v.begin(), v.end(), [](const judge::Verdict& x) { return x.pass(); }) && (hasF || hasR)) {
            for (const double e : { re, -re, re / 10, -re / 10 }) {
                FluePipeSpec f = lastF; ReedPipeSpec r = lastR;
                if (hasF) f.trim = (float)(f.trim * (1.0 + e));
                if (hasR) r.trim = (float)(r.trim * (1.0 + e));
                put(p, hasF ? &f : nullptr, hasR ? &r : nullptr);
                std::vector<judge::Verdict> w;
                for (auto& g : rigs) { w.push_back(judge::judgePipe(*g, p.rank, p.key, o)); if (!w.back().pass()) break; }
                const bool ok = w.size() == rigs.size() && std::all_of(w.begin(), w.end(), [](const judge::Verdict& x) { return x.pass(); });
                if (!ok) { put(p, hasF ? &lastF : nullptr, hasR ? &lastR : nullptr); for (size_t i = 0; i < w.size(); ++i) if (!w[i].pass()) v[i] = w[i]; return v; }
            }
            put(p, hasF ? &lastF : nullptr, hasR ? &lastR : nullptr);
        }
        return v;
    }
    // first-strike cents at the first rate (the tuning measurement), 9999 if wrong or silent
    double firstCents(const PipeRef& p) {
        judge::Options o; o.full = false;
        const judge::Verdict v = judge::judgePipe(*rigs[0], p.rank, p.key, o);
        if (v.silent) return 9999;
        return v.wrongFirst ? v.rawFirst : v.first;   // a pipe in the wrong register is still cut to its note; the judge then hears it
    }
};

static bool allPass(const std::vector<judge::Verdict>& v) { if (v.size() < rates().size()) return false; for (auto& x : v) if (!x.pass()) return false; return true; }
static double badness(const std::vector<judge::Verdict>& v) { double b = 0; for (auto& x : v) b = std::max(b, x.badness()); return b; }
static std::string describe(const std::vector<judge::Verdict>& v) {
    std::string s; const auto rs = rates();
    for (size_t i = 0; i < v.size(); ++i) {
        char b[480];
        std::snprintf(b, sizeof b, "%s%d: %s [level %.1f dB bright %.2f first %+.2f again %+.2f hold %.2f c %.1f dB vel %.2f trem %+.1f c %+.1f dB speech %.0f per let go %.0f c sag %+.1f c]",
            i ? " | " : "", rs[i] / 1000, v[i].fault().c_str(), v[i].level, v[i].bright, v[i].first, v[i].again, v[i].holdWorst, v[i].holdLevel, v[i].velWorst, v[i].tremCents, v[i].tremLevel, v[i].speechPeriods, v[i].release, v[i].sag);
        s += b;
    }
    return s;
}

// A rank's name in the reports, LIST and TARGETS: its own, with its division where another rank has the same name
// (the Great's and the Pedal's Trumpet 8')
static std::string rankLabel(int r) {
    int same = 0; for (int q = 0; q < kNumRanks; ++q) same += std::strcmp(kRanks[q].name, kRanks[r].name) == 0;
    return same > 1 ? std::string(kRanks[r].name) + " (" + divisionName(kRanks[r].division) + ")" : std::string(kRanks[r].name);
}
// LIST=file: only the pipes named in it, a line "rank name<TAB>key" each (a survey's report, say, filtered to its fails)
static bool inList(const std::string& rank, int key) {
    static const std::set<std::pair<std::string, int>> list = [] {
        std::set<std::pair<std::string, int>> l;
        if (const char* path = std::getenv("LIST")) if (FILE* f = std::fopen(path, "r")) {
            char line[4096];
            while (std::fgets(line, sizeof line, f)) { char* t = std::strchr(line, '\t'); if (t) l.insert({ std::string(line, t), std::atoi(t + 1) }); }
            std::fclose(f);
        }
        return l;
    }();
    return !std::getenv("LIST") || list.count({ rank, key });
}
static std::vector<PipeRef> allPipes() {
    std::vector<PipeRef> out;
    const char* only = std::getenv("ONLY");
    int ka = 0, kb = 127; if (const char* ks = std::getenv("KEYS")) std::sscanf(ks, "%d-%d", &ka, &kb);
    for (int r = 0; r < kNumRanks; ++r) {
        if (only && !std::strstr(kRanks[r].name, only)) continue;
        const int hi = kRanks[r].division == kPedal ? kPedalHigh : kManualHigh;
        for (int k = kManualLow; k <= hi; ++k) {
            if (k < ka || k > kb) continue;
            if (!inList(rankLabel(r), k)) continue;
            if (kRanks[r].lowestKey > 0 && k < kRanks[r].lowestKey) continue;
            const int fi = organ::kOrganPipe[r][k], ri = organ::kOrganReedPipe[r][k];
            if (fi >= 0) out.push_back({ r, k, false, fi });
            else if (ri >= 0) out.push_back({ r, k, true, ri });
        }
    }
    return out;
}

static int threads() { const char* e = std::getenv("THREADS"); return e ? std::max(1, std::atoi(e)) : std::max(1u, std::thread::hardware_concurrency()); }

// ---------------------------------------------------------------- tuning on the engine
// The whole pipe scaled (its trim) until its first strike, heard through the engine, is within 0.4 cents.
// The pitch does not move exactly with the trim (the jet's speed, the boot are not scaled), so the step
// learns the slope (secant). false: it does not speak on its note at some trim tried.
template <class Spec>
static bool tune(Bench& b, const PipeRef& p, Spec& sp, std::function<void(const Spec&)> put) {
    put(sp);
    double c0 = b.firstCents(p);
    if (c0 > 9000) return false;
    double t0 = sp.trim, slope = 1.0;
    for (int it = 0; it < 6 && std::fabs(c0) > 0.4; ++it) {
        const double t1 = t0 * std::pow(2.0, -c0 / 1200.0 / slope);
        Spec s1 = sp; s1.trim = (float)t1; put(s1);
        const double c1 = b.firstCents(p);
        if (c1 > 9000) return false;
        const double dc = c1 - c0, dt = 1200.0 * std::log2(t1 / t0);
        if (std::fabs(dt) > 1e-3 && std::fabs(dc) > 1e-3) slope = std::max(0.3, std::min(2.0, dc / dt));
        sp = s1; t0 = t1; c0 = c1;
    }
    return std::fabs(c0) <= 1.0 && std::fabs(sp.trim - 1.f) < 0.08f;   // a pipe whose reading wanders by more is left to the judge
}

// ---------------------------------------------------------------- the speaking threshold
// The least threshold (FluePipeSpec::speak) that keeps the pipe's pitch within `aim` cents as it dies, at every
// rate (judge::releaseGlide, Pykett's semitone), found by halving between 0 and 0.9 of the voiced wind. Returns the
// worst glide at the threshold chosen; sp.speak is set.
static double findSpeak(Bench& b, const PipeRef& p, FluePipeSpec& sp, double aim, double from = 0.0) {
    const double f = judge::pipeHz(p.rank, p.key);
    auto glide = [&](double speak) {
        sp.speak = (float)speak; b.install(p, &sp, nullptr);
        double worst = 0;
        for (auto& g : b.rigs) {
            if (f > 0.42 * g->fs) continue;
            g->reset(); g->draw(p.rank); g->run(0.05);
            g->send(0x90, p.key, 100); g->run(judge::holdFor(f));
            const size_t up = g->L.size();
            g->send(0x80, p.key, 64); g->run(0.4);
            worst = std::max(worst, judge::releaseGlide(g->L, g->R, up, f, g->fs));
        }
        return worst;
    };
    const double g0 = glide(from);
    if (g0 <= aim) return g0;
    double lo = from, hi = 0, gh = g0; bool ok = false;
    for (double t : { 0.5, 0.7, 0.9 }) { if (t <= from) continue; const double gt = glide(t); if (gt <= aim) { hi = t; gh = gt; ok = true; break; } lo = t; }
    if (ok) for (int it = 0; it < 6; ++it) { const double m = 0.5 * (lo + hi), gm = glide(m); if (gm <= aim) { hi = m; gh = gm; } else lo = m; }
    else { hi = 0.9; gh = glide(hi); }
    sp.speak = (float)hi; b.install(p, &sp, nullptr);
    return gh;
}

// ---------------------------------------------------------------- candidates
struct Change { const char* what; std::vector<std::pair<int, float>> edits; float y0b = 0, gainX = 1, beard = -1, noiseX = 1; };

static std::vector<Change> flueChanges(int rank, int key) {
    const bool string = kRanks[rank].kind == kKindString;
    std::vector<Change> one;
    // a harmonic pipe: its hole at half the length pierced wider (it damps the octave below and the 1.5x
    // resonance the doubled pipe also has), first of all
    if (const opus14::Stop* st = edit::stopFor(rank); st && key >= flue::overblowFrom(*st))
        for (float hk : { 1.2f, 1.4f, 0.85f, 1.6f, 1.8f, 0.6f }) one.push_back({ "harmonic hole", { { kEdHole, hk } } });   // an all but closed hole is first bored at a quarter of the diameter
    for (float t : { 0.9f, 1.12f, 0.8f, 1.25f, 0.7f, 1.4f }) one.push_back({ "toe", { { kEdToe, t } } });
    for (float c : { 0.95f, 1.05f, 0.9f, 1.1f, 0.85f, 1.15f }) one.push_back({ "cut-up", { { kEdCutup, c } } });
    for (float h : { 0.9f, 1.1f, 0.8f, 1.2f }) one.push_back({ "flue", { { kEdFlue, h } } });
    for (float y : { -0.1f, 0.1f, -0.2f, 0.2f }) { Change c{ "languid", {} }; c.y0b = y; one.push_back(c); }
    for (float g : { 0.8f, 1.25f, 0.63f, 1.6f }) { Change c{ "jet", {} }; c.gainX = g; one.push_back(c); }
    for (float bd : string ? std::vector<float>{ 1.0f, 0.7f, 0.5f } : std::vector<float>{ 1.0f, 0.7f }) { Change c{ "beard", {} }; c.beard = bd; one.push_back(c); }
    // nicking the languid: the jet's turbulence (its noise) quietened, a steadier jet and a cleaner start
    for (float nk : { 0.7f, 0.5f, 0.35f }) { Change c{ "nicking", {} }; c.noiseX = nk; one.push_back(c); }
    if (std::getenv("PASS2")) {   // the second pass, for the pipes the first could not voice: wider, and the mouth
        for (float m : { 0.92f, 1.08f, 0.85f, 1.15f }) one.push_back({ "mouth", { { kEdMouthWidth, m } } });
        for (float t : { 0.6f, 1.6f }) one.push_back({ "toe", { { kEdToe, t } } });
        for (float c : { 0.8f, 1.2f }) one.push_back({ "cut-up", { { kEdCutup, c } } });
        for (float g : { 0.5f, 2.0f }) { Change c{ "jet", {} }; c.gainX = g; one.push_back(c); }
        for (float y : { -0.3f, 0.3f }) { Change c{ "languid", {} }; c.y0b = y; one.push_back(c); }
    }
    if (std::getenv("PASS3")) {
        for (float g : { 0.4f, 2.5f, 3.2f }) { Change c{ "jet", {} }; c.gainX = g; one.push_back(c); }
        for (float h : { 0.7f, 1.3f }) one.push_back({ "flue", { { kEdFlue, h } } });
        for (float t : { 0.5f, 2.0f }) one.push_back({ "toe", { { kEdToe, t } } });
    }
    if (std::getenv("PASS4")) {   // the fourth: finer steps between the ones tried
        for (float g : { 0.9f, 0.7f, 1.12f }) { Change c{ "jet", {} }; c.gainX = g; one.push_back(c); }
        for (float y : { 0.4f, -0.4f, 0.05f, -0.05f }) { Change c{ "languid", {} }; c.y0b = y; one.push_back(c); }
        for (float c : { 0.97f, 1.03f }) one.push_back({ "cut-up", { { kEdCutup, c } } });
    }
    if (std::getenv("PASS5")) {   // the fifth, for a slow-speaking bass: more wind, a lower mouth, the jet between steps
        for (float t : { 1.8f, 2.5f }) one.push_back({ "toe", { { kEdToe, t } } });
        for (float c : { 0.75f, 0.7f }) one.push_back({ "cut-up", { { kEdCutup, c } } });
        for (float m : { 1.25f, 1.35f }) one.push_back({ "mouth", { { kEdMouthWidth, m } } });
        for (float g : { 0.56f, 0.6f, 0.66f }) { Change c{ "jet", {} }; c.gainX = g; one.push_back(c); }
    }
    if (std::getenv("PASS6")) {   // the sixth, for a pipe between slow speech and an unsteady start: fine steps of the mouth
        for (float c : { 0.96f, 0.98f, 0.99f, 0.93f }) one.push_back({ "cut-up", { { kEdCutup, c } } });
        for (float m : { 0.88f, 0.95f, 1.04f }) one.push_back({ "mouth", { { kEdMouthWidth, m } } });
        for (float y : { 0.15f, 0.25f, -0.15f }) { Change c{ "languid", {} }; c.y0b = y; one.push_back(c); }
        for (float h : { 1.05f, 1.15f, 0.95f }) one.push_back({ "flue", { { kEdFlue, h } } });
    }
    return one;
}
static std::vector<Change> reedChanges() {
    std::vector<Change> one;
    for (float t : { 1.0f, 0.8f, 0.65f, 0.5f }) one.push_back({ "toe", { { kEdToe, t } } });   // from the open boot: a bored hole, then narrower
    for (float c : { 1.08f, 0.93f, 1.16f, 0.86f, 1.25f }) one.push_back({ "curve", { { kEdTongueCurve, c } } });
    for (float w : { 0.9f, 1.1f, 0.8f }) one.push_back({ "width", { { kEdTongueWidth, w } } });
    for (float pr : { 0.92f, 1.08f }) one.push_back({ "boot", { { kEdBootPressure, pr } } });
    if (std::getenv("PASS2")) {   // the tongue against its resonator (the trim then cuts the pipe back to pitch), the scroll
        for (float l : { 0.97f, 1.03f, 0.94f, 1.06f }) one.push_back({ "tongue length", { { kEdTongueLength, l } } });
        for (float t : { 0.95f, 1.05f }) one.push_back({ "tongue thickness", { { kEdTongueThick, t } } });
        for (float r : { 0.98f, 1.02f, 0.96f, 1.04f }) one.push_back({ "resonator", { { kEdResLength, r } } });
        for (float c : { 1.35f, 0.8f }) one.push_back({ "curve", { { kEdTongueCurve, c } } });
        one.push_back({ "toe", { { kEdToe, 0.4f } } });
        for (float pr : { 0.85f, 1.15f }) one.push_back({ "boot", { { kEdBootPressure, pr } } });
    }
    if (std::getenv("PASS3")) {   // the third: the tongue brought well up towards its note (a bass reed sounding far below its tongue)
        for (float l : { 0.9f, 0.85f, 0.8f, 1.1f }) one.push_back({ "tongue length", { { kEdTongueLength, l } } });
        for (float t : { 1.1f, 1.2f, 0.9f }) one.push_back({ "tongue thickness", { { kEdTongueThick, t } } });
        one.push_back({ "toe", { { kEdToe, 0.3f } } });
    }
    if (std::getenv("PASS4")) {   // the fourth, for the top reeds: the tongue opened much further (a tongue curved so little it
                                  // barely lets wind by), more wind in the boot, the resonator shorter or longer against the tongue
        for (float c : { 1.5f, 1.7f, 2.0f }) one.push_back({ "curve", { { kEdTongueCurve, c } } });
        for (float pr : { 1.3f, 1.5f }) one.push_back({ "boot", { { kEdBootPressure, pr } } });
        for (float r : { 0.94f, 1.06f, 0.9f, 1.1f }) one.push_back({ "resonator", { { kEdResLength, r } } });
        for (float w : { 1.2f, 1.35f }) one.push_back({ "width", { { kEdTongueWidth, w } } });
    }
    return one;
}
static std::string label(const std::vector<const Change*>& cs) {
    std::string s;
    for (auto* c : cs) {
        char b[80];
        if (!c->edits.empty()) std::snprintf(b, sizeof b, "%s x%.2f", c->what, (double)c->edits[0].second);
        else if (c->beard >= 0) std::snprintf(b, sizeof b, "beard %.2f", (double)c->beard);
        else if (c->y0b != 0) std::snprintf(b, sizeof b, "languid %+.2f", (double)c->y0b);
        else if (c->noiseX != 1) std::snprintf(b, sizeof b, "nicking x%.2f", (double)c->noiseX);
        else std::snprintf(b, sizeof b, "jet x%.2f", (double)c->gainX);
        if (!s.empty()) s += ", ";
        s += b;
    }
    return s.empty() ? "cut to pitch" : s;
}

struct Outcome { bool ok = false; std::string how, verdict; };

// What the last pipe voiced in each rank needed, tried first on the next: a voicer works along a rank, and
// neighbouring pipes mostly want the same change (each single change by its label).
static std::mutex gHintM;
static std::map<int, std::vector<std::string>> gHint;
static std::vector<std::string> hintFor(int rank) { std::lock_guard<std::mutex> lk(gHintM); auto it = gHint.find(rank); return it == gHint.end() ? std::vector<std::string>{} : it->second; }
static void setHint(int rank, const std::vector<std::string>& h) { std::lock_guard<std::mutex> lk(gHintM); gHint[rank] = h; }

// Try the pipe as it is (cut to pitch), then each single change, then pairs of the six single changes
// that came nearest to passing (of different kinds). The first that passes is kept.
// fix: given a candidate that fails, may change it (a flue's speaking threshold) and judge it again; returns the
// new verdicts in v (and true if it changed anything)
template <class Spec>
static Outcome search(Bench& b, const PipeRef& p, Spec& spec, const std::vector<Change>& ch,
                      std::function<bool(const std::vector<const Change*>&, Spec&)> build,
                      std::function<bool(Spec&, std::vector<judge::Verdict>&)> fix = nullptr) {
    auto put = [&](const Spec& s) { if constexpr (std::is_same<Spec, FluePipeSpec>::value) b.install(p, &s, nullptr); else b.install(p, nullptr, &s); };
    judge::Options quick; quick.stopEarly = true;
    Outcome res;
    double best = 1e18; std::vector<const Change*> bestCs;
    std::vector<std::pair<double, std::vector<const Change*>>> tried;   // every candidate that was built and cut to pitch, by badness
    auto note = [&](const std::vector<const Change*>& cs, double bad, const std::string& what) {
        if (bad < 1500) tried.push_back({ bad, cs });
        if (bad < best) { best = bad; bestCs = cs; res.how = "nearest: " + label(cs); res.verdict = what; }
    };
    // None passes inside the margin: the nearest few heard in full, and the nearest of them that passes the limits
    // themselves (margin 1, as the pipe test holds every pipe) kept, marked as such in the report.
    auto withinLimits = [&]() {
        std::sort(tried.begin(), tried.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
        judge::Options full;
        int heard = 0;
        for (size_t i = 0; i < tried.size() && heard < 4; ++i) {
            const auto& cs = tried[i].second;
            bool dup = false; for (size_t j = 0; j < i; ++j) dup |= tried[j].second == cs;
            if (dup) continue;
            ++heard;
            Spec s = spec;
            if (!build(cs, s) || !tune<Spec>(b, p, s, put)) continue;
            put(s);
            auto v = b.judgeAll(p, full);
            if (!allPass(v) && fix) { fix(s, v); put(s); v = b.judgeAll(p, full); }
            bool ok = v.size() == rates().size(); for (auto& x : v) ok = ok && x.passAt(1.0);
            if (ok) { spec = s; res.ok = true; res.how = "within the limits, not the margin: " + label(cs); res.verdict = describe(v); return; }
        }
    };
    // regulation's quick look: one strike at the first rate, before the candidate is cut to pitch and judged; one whose
    // level or brightness is further than 1.5 x its margin from its rank's curves goes no further (the cut moves
    // its pitch a few per cent, its level a fraction of a dB)
    double tLevel = NAN, tBright = NAN; targetFor(p.rank, p.key, tLevel, tBright);
    auto glance = [&](const Spec& s, double& bad) {
        if (std::isnan(tLevel) && std::isnan(tBright)) return true;
        put(s);
        judge::Rig& g = *b.rigs[0];
        const double f = judge::pipeHz(p.rank, p.key);
        g.reset(); g.draw(p.rank); g.run(0.05); g.send(0x90, p.key, 100);
        const double hold = judge::holdFor(f); g.run(hold);
        const auto x = g.tail(std::max(std::min(0.4, hold / 3), std::min(20.0 / f, hold / 2)));
        g.send(0x80, p.key, 64); g.run(0.2);
        const double lv = judge::rmsDb(x.data(), (int)x.size());
        if (lv < -75) { bad = 1000; return false; }
        const double m = 1.5 * judge::gMargin;
        const double dl = std::isnan(tLevel) ? 0 : std::fabs(lv - tLevel) / (judge::kLevelTol * m);
        double db = 0;
        if (!std::isnan(tBright) && f < 0.145 * g.fs) { const double br = judge::centroidHarm(x.data(), (int)x.size(), f, g.fs); if (br > 0) db = std::fabs(std::log2(br / tBright)) / (judge::kTimbreTol * m); }
        if (std::getenv("TRACE")) std::fprintf(stderr, "  glance %s %d: level %.1f dB (target %.1f), off x%.2f, x%.2f of 1.5 margins\n", rankLabel(p.rank).c_str(), p.key, lv, tLevel, dl, db);
        if (dl <= 1 && db <= 1) return true;
        bad = 50 + std::max(dl, db); return false;
    };
    auto attempt = [&](const std::vector<const Change*>& cs, double& bad) {
        Spec s = spec;
        if (!build(cs, s)) { bad = 2000; note(cs, bad, "could not be rebuilt"); return false; }
        if (!glance(s, bad)) { note(cs, bad, "off its rank's level or brightness at a glance"); return false; }
        if (!tune<Spec>(b, p, s, put)) { bad = 1500; note(cs, bad, "could not be cut to pitch"); return false; }
        put(s);
        auto v = b.judgeAll(p, quick);
        if (!allPass(v) && fix) fix(s, v);
        bad = badness(v);
        if (std::getenv("TRACE")) std::fprintf(stderr, "  %s %d [%s] bad %.1f: %s\n", rankLabel(p.rank).c_str(), p.key, label(cs).c_str(), bad, describe(v).c_str());   // every attempt, to see why a pipe will not voice
        if (!allPass(v)) { note(cs, bad, describe(v)); return false; }
        // (a pipe that passes is heard in full: the quick judge stops only at a fault)
        spec = s; res.ok = true; res.how = label(cs); res.verdict = describe(v);
        std::vector<std::string> h; for (auto* c : cs) h.push_back(label({ c })); setHint(p.rank, h);
        return true;
    };
    double bad;
    if (attempt({}, bad)) { setHint(p.rank, {}); return res; }
    // the change its neighbour in the rank needed, first (or FIRST="label, label": a voicer's own idea, by the report's labels)
    {
        auto h = hintFor(p.rank);
        if (const char* fe = std::getenv("FIRST")) { h.clear(); std::string f = fe; size_t a = 0; while (a < f.size()) { size_t z = f.find(',', a); if (z == std::string::npos) z = f.size(); std::string l = f.substr(a, z - a); while (!l.empty() && l[0] == ' ') l.erase(0, 1); h.push_back(l); a = z + 1; } }
        std::vector<const Change*> cs;
        for (const auto& l : h) for (const Change& c : ch) if (label({ &c }) == l) { cs.push_back(&c); break; }
        if (!cs.empty() && cs.size() == h.size() && attempt(cs, bad)) return res;
    }
    std::vector<std::pair<double, size_t>> near;
    for (size_t i = 0; i < ch.size(); ++i) { if (attempt({ &ch[i] }, bad)) return res; near.push_back({ bad, i }); }
    std::sort(near.begin(), near.end());
    const size_t K = std::min<size_t>(6, near.size());
    for (size_t a = 0; a < K; ++a) for (size_t c = 0; c < ch.size(); ++c) {
        const size_t i = near[a].second;
        if (c == i || std::strcmp(ch[i].what, ch[c].what) == 0) continue;
        if (attempt({ &ch[i], &ch[c] }, bad)) return res;
    }
    // then the nearest of all with a third change of another kind (from the nearest singles)
    if (bestCs.size() == 2) {
        const auto base = bestCs;
        for (size_t a = 0; a < K; ++a) {
            const Change* x = &ch[near[a].second];
            bool same = false; for (auto* y : base) same |= std::strcmp(x->what, y->what) == 0;
            if (same) continue;
            if (attempt({ base[0], base[1], x }, bad)) return res;
        }
    }
    if (!std::getenv("MARGIN_ONLY")) withinLimits();
    return res;
}

// A flue pipe whose only faults are how it dies (its release) or how it comes back after a deep sag gets a speaking
// threshold: the least that brings its release within the limit, raised further (by 0.05 of its wind at a time) until
// it comes back to its note after the sag too.
static bool needsSpeak(const std::vector<judge::Verdict>& v) {
    bool any = false;
    for (auto& x : v) {
        if (x.silent || x.wrongFirst || x.wrongAgain || x.wrongHold || x.wrongVel || x.wrongTrem) return false;
        if (!x.firstOk() || !x.againOk() || !x.speechOk() || !x.holdOk() || !x.velOk() || !x.tremOk()) return false;
        any |= !x.releaseOk() || !x.sagOk() || x.wrongSag;
    }
    return any;
}
static Outcome voiceFlue(Bench& b, const PipeRef& p, FluePipeSpec& spec) {
    if (!std::getenv("KEEP_SPEAK")) spec.speak = 0;   // voiced from scratch: a threshold only where this voicing needs one
    const FluePipeSpec orig = spec;
    judge::Options quick; quick.stopEarly = true;
    auto fix = [&](FluePipeSpec& s, std::vector<judge::Verdict>& v) {
        // the judge stops at the first rate that fails; the threshold is sought only for a pipe that otherwise passes
        if (v.size() < rates().size()) { judge::Options full; v = b.judgeAll(p, full); }
        if (!needsSpeak(v)) return false;
        findSpeak(b, p, s, 0.95 * judge::kReleaseLimit * judge::gMargin);
        v = b.judgeAll(p, quick);
        while (!allPass(v) && needsSpeak(v) && s.speak < 0.9f) {
            s.speak = std::min(0.9f, s.speak + 0.05f); b.install(p, &s, nullptr);
            v = b.judgeAll(p, quick);
        }
        return true;
    };
    return search<FluePipeSpec>(b, p, spec, flueChanges(p.rank, p.key), [&](const std::vector<const Change*>& cs, FluePipeSpec& out) {
        FluePipeSpec base = orig;
        PipeEdit e; for (auto* c : cs) for (auto& ed : c->edits) e.v[ed.first] *= ed.second;
        float beard = -1; for (auto* c : cs) { base.y0b += c->y0b; base.gscale *= c->gainX; base.noise *= c->noiseX; if (c->beard >= 0) beard = c->beard; }
        if (beard >= 0) e.v[kEdBeard] = beard;
        out = base; std::string why;
        return !e.any() || edit::editFlue(p.rank, p.key, base, e, out, why);
    }, fix);
}
static Outcome voiceReed(Bench& b, const PipeRef& p, ReedPipeSpec& spec) {
    const ReedPipeSpec orig = spec;
    return search<ReedPipeSpec>(b, p, spec, reedChanges(), [&](const std::vector<const Change*>& cs, ReedPipeSpec& out) {
        PipeEdit e; for (auto* c : cs) for (auto& ed : c->edits) e.v[ed.first] *= ed.second;
        out = orig; std::string why;
        return !e.any() || edit::editReed(p.rank, p.key, orig, e, out, why);
    });
}

int main(int argc, char** argv) {
    setenv("OPUSXIV_THREADS", "1", 1);   // one engine per thread, each on its own core
    if (const char* m = std::getenv("MARGIN")) judge::gMargin = std::atof(m);   // voice inside the limits (judge::gMargin)
    if (argc < 4) { std::fprintf(stderr, "usage: engine_voicer survey in.bin report | voice in.bin out.bin report\n"); return 1; }
    const std::string mode = argv[1];
    OrganBin bin; std::string why;
    if (!bin.read(argv[2], why)) { std::fprintf(stderr, "%s\n", why.c_str()); return 1; }
    const auto pipes = allPipes();
    std::fprintf(stderr, "%zu pipes, %d threads, rates", pipes.size(), threads()); for (int r : rates()) std::fprintf(stderr, " %d", r); std::fprintf(stderr, "\n");
    std::atomic<size_t> next{0}, done{0}, bad{0};
    std::mutex io;

    if (mode == "survey") {
        // RESUME: the pipes already in the report are not judged again (a survey run in chunks)
        std::set<std::pair<std::string, int>> seen;
        if (std::getenv("RESUME")) if (FILE* f = std::fopen(argv[3], "r")) {
            char line[4096];
            while (std::fgets(line, sizeof line, f)) { char* t = std::strchr(line, '\t'); if (!t) continue; seen.insert({ std::string(line, t), std::atoi(t + 1) }); }
            std::fclose(f);
        }
        FILE* rep = std::fopen(argv[3], std::getenv("RESUME") ? "a" : "w");
        auto work = [&] {
            Bench b;
            for (size_t i; (i = next++) < pipes.size();) {
                const PipeRef& p = pipes[i];
                if (seen.count({ rankLabel(p.rank), p.key })) continue;
                if (p.reed) b.install(p, nullptr, &bin.reeds[(size_t)p.idx]); else b.install(p, &bin.flues[(size_t)p.idx], nullptr);
                judge::Options o; const auto v = b.judgeAll(p, o);
                const bool ok = allPass(v); if (!ok) ++bad;
                std::lock_guard<std::mutex> lk(io);
                std::fprintf(rep, "%s\t%d\t%s\t%s\n", rankLabel(p.rank).c_str(), p.key, ok ? "ok" : "FAIL", describe(v).c_str()); std::fflush(rep);
                const size_t d = ++done; if (d % 50 == 0) std::fprintf(stderr, "  %zu / %zu judged, %zu fail\n", d, pipes.size(), bad.load());
            }
        };
        std::vector<std::thread> t; for (int i = 0; i < threads(); ++i) t.emplace_back(work); for (auto& x : t) x.join();
        std::fclose(rep);
        std::fprintf(stderr, "survey: %zu of %zu pipes fail\n", bad.load(), pipes.size());
        return 0;
    }
    if (mode == "voice" && argc >= 5) {
        // checkpoint: "rank key ok how" lines and the spec bytes in a side file
        std::map<std::pair<int, int>, bool> doneSet;
        const char* ck = std::getenv("CHECKPOINT");
        if (ck) {
            if (FILE* f = std::fopen(ck, "rb")) {
                for (;;) {
                    int r, k, ok, reed; if (std::fread(&r, 4, 1, f) != 1 || std::fread(&k, 4, 1, f) != 1 || std::fread(&ok, 4, 1, f) != 1 || std::fread(&reed, 4, 1, f) != 1) break;
                    if (reed) { ReedPipeSpec s; if (std::fread(&s, sizeof s, 1, f) != 1) break; const int i = organ::kOrganReedPipe[r][k]; if (i >= 0 && ok) bin.reeds[(size_t)i] = s; }
                    else { FluePipeSpec s; if (std::fread(&s, sizeof s, 1, f) != 1) break; const int i = organ::kOrganPipe[r][k]; if (i >= 0 && ok) bin.flues[(size_t)i] = s; }
                    if (ok || !std::getenv("REDO_FAILED")) doneSet[{ r, k }] = ok != 0; else doneSet.erase({ r, k });
                }
                std::fclose(f);
                // REDO=r:k,r:k,... (rank index, key): voiced again from where they are (the judge has changed, or the pipe test found them wanting)
                if (const char* rd = std::getenv("REDO")) { std::string s = rd; size_t p0 = 0; while (p0 < s.size()) { size_t q = s.find(',', p0); if (q == std::string::npos) q = s.size(); int r, k; if (std::sscanf(s.substr(p0, q - p0).c_str(), "%d:%d", &r, &k) == 2) doneSet.erase({ r, k }); p0 = q + 1; } }
                std::fprintf(stderr, "checkpoint: %zu pipes already voiced\n", doneSet.size());
            }
        }
        FILE* ckF = ck ? std::fopen(ck, "ab") : nullptr;
        FILE* rep = std::fopen(argv[4], "a");
        auto work = [&] {
            Bench b;
            for (size_t i; (i = next++) < pipes.size();) {
                const PipeRef& p = pipes[i];
                if (doneSet.count({ p.rank, p.key })) continue;
                Outcome o;
                FluePipeSpec fs; ReedPipeSpec rs;
                if (p.reed) { rs = bin.reeds[(size_t)p.idx]; o = voiceReed(b, p, rs); }
                else { fs = bin.flues[(size_t)p.idx]; o = voiceFlue(b, p, fs); }
                std::lock_guard<std::mutex> lk(io);
                if (o.ok) { if (p.reed) bin.reeds[(size_t)p.idx] = rs; else bin.flues[(size_t)p.idx] = fs; } else ++bad;
                if (ckF) { const int r = p.rank, k = p.key, ok = o.ok, reed = p.reed; std::fwrite(&r, 4, 1, ckF); std::fwrite(&k, 4, 1, ckF); std::fwrite(&ok, 4, 1, ckF); std::fwrite(&reed, 4, 1, ckF);
                    if (p.reed) std::fwrite(&rs, sizeof rs, 1, ckF); else std::fwrite(&fs, sizeof fs, 1, ckF); std::fflush(ckF); }
                std::fprintf(rep, "%s\t%d\t%s\t%s\t%s\n", rankLabel(p.rank).c_str(), p.key, o.ok ? "voiced" : "FAILED", o.how.c_str(), o.verdict.c_str()); std::fflush(rep);
                const size_t d = ++done; if (d % 20 == 0) std::fprintf(stderr, "  %zu / %zu voiced, %zu could not be\n", d, pipes.size(), bad.load());
            }
        };
        std::vector<std::thread> t; for (int i = 0; i < threads(); ++i) t.emplace_back(work); for (auto& x : t) x.join();
        if (ckF) std::fclose(ckF);
        std::fclose(rep);
        if (!bin.write(argv[3])) { std::fprintf(stderr, "cannot write %s\n", argv[3]); return 1; }
        std::fprintf(stderr, "voiced: %zu of %zu pipes could not be voiced\n", bad.load(), pipes.size());
        return 0;
    }
    // speak: each flue pipe's speaking threshold (FluePipeSpec::speak), the least that keeps its pitch within the
    // judge's limit as it dies (judge::releaseGlide, Pykett's semitone) at every rate, found by halving; the
    // rest of the pipe is not touched. A pipe that keeps within it with no threshold has none.
    if (mode == "speak" && argc >= 5) {
        FILE* rep = std::fopen(argv[4], "w");
        constexpr double kAim = 0.95 * judge::kReleaseLimit;   // a margin for the other rate's reading
        auto work = [&] {
            Bench b;
            for (size_t i; (i = next++) < pipes.size();) {
                const PipeRef& p = pipes[i];
                if (p.reed) continue;
                const double f = judge::pipeHz(p.rank, p.key);
                FluePipeSpec sp = bin.flues[(size_t)p.idx];
                auto glide = [&](double speak) {
                    sp.speak = (float)speak; b.install(p, &sp, nullptr);
                    double worst = 0;
                    for (auto& g : b.rigs) {
                        if (f > 0.42 * g->fs) continue;
                        g->reset(); g->draw(p.rank); g->run(0.05);
                        g->send(0x90, p.key, 100); g->run(judge::holdFor(f));
                        const size_t up = g->L.size();
                        g->send(0x80, p.key, 64); g->run(0.4);
                        worst = std::max(worst, judge::releaseGlide(g->L, g->R, up, f, g->fs));
                    }
                    return worst;
                };
                const double g0 = glide(0);
                double lo = 0, hi = 0, gh = g0; bool ok = g0 <= kAim;
                if (!ok) {
                    for (double t : { 0.5, 0.7, 0.9 }) { const double gt = glide(t); if (gt <= kAim) { hi = t; gh = gt; ok = true; break; } lo = t; }
                    if (ok) for (int it = 0; it < 6; ++it) { const double m = 0.5 * (lo + hi), gm = glide(m); if (gm <= kAim) { hi = m; gh = gm; } else lo = m; }
                    else { hi = 0.9; gh = glide(hi); }
                }
                sp.speak = (float)hi;
                std::lock_guard<std::mutex> lk(io);
                bin.flues[(size_t)p.idx] = sp; if (!ok) ++bad;
                std::fprintf(rep, "%s\t%d\t%s\tspeak %.3f\tlet go %.0f c -> %.0f c\n", kRanks[p.rank].name, p.key, ok ? "ok" : "FAIL", hi, g0, gh); std::fflush(rep);
                const size_t d = ++done; if (d % 50 == 0) std::fprintf(stderr, "  %zu flue pipes, %zu not within the limit\n", d, bad.load());
            }
        };
        std::vector<std::thread> t; for (int i = 0; i < threads(); ++i) t.emplace_back(work); for (auto& x : t) x.join();
        std::fclose(rep);
        if (!bin.write(argv[3])) { std::fprintf(stderr, "cannot write %s\n", argv[3]); return 1; }
        std::fprintf(stderr, "speak: %zu flue pipes not within the limit\n", bad.load());
        return 0;
    }
    std::fprintf(stderr, "unknown mode\n");
    return 1;
}

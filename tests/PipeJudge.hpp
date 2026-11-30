// Pipe - the one judge of a pipe: played through the engine, as the plugin plays it, and judged on its sound.
//
// Used by the pipe test (tests/pipes_test.cpp) and by the voicer (tools/engine_voicer.cpp), so a pipe the
// voicer accepts is a pipe the test passes. A pipe is played alone (its rank drawn, nothing else), on its
// groove in its chest, in the organ's air, at the sample rate given, and must:
//   - speak (not silent) and in the right register, the first time and every time after
//   - be in tune the first time it speaks (3 cents; the tuner has not heard it yet), and after the tuner has
//     heard it 1.5 cents (flue) / 3 cents (reed, settled)
//   - hold that pitch and level while the key is held (an organist holds a chord for many seconds): every
//     window of the hold within 3 cents, the level within 2 dB of its range
//   - speak promptly: within its speech limit it is at its level and sounding its own note (not another
//     resonance of its body that it only later leaves)
//   - speak the same when struck softly and hard (the key action's pallet opening)
//   - keep speaking its note under the tremulant
#pragma once

#include "engine/Engine.hpp"

#include <algorithm>
#include <complex>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace pipe {
namespace judge {

inline double rmsDb(const float* x, int n) {
    double e = 0; for (int i = 0; i < n; ++i) e += (double)x[i] * x[i];
    return 10 * std::log10(e / std::max(1, n) + 1e-20);
}
// Level (dB) of the partial at `f` in x.
inline double partialDb(const float* x, int n, double f, double fs) {
    std::complex<double> z = 0;
    for (int i = 0; i < n; ++i) z += (double)x[i] * std::polar(1.0, -2 * M_PI * f * i / fs);
    return 20 * std::log10(2 * std::abs(z) / n + 1e-20);
}
// The same through a Hann window: what leaks from a strong partial a few bins away (a bass reed's second
// partial, 15 dB over its fundamental) falls 30 dB lower, so a partial that is not there reads as not there.
inline double partialDbHann(const float* x, int n, double f, double fs) {
    std::complex<double> z = 0;
    for (int i = 0; i < n; ++i) z += (double)x[i] * (0.5 - 0.5 * std::cos(2 * M_PI * i / n)) * std::polar(1.0, -2 * M_PI * f * i / fs);
    return 20 * std::log10(4 * std::abs(z) / n + 1e-20);
}
// Brightness: the spectral centroid in harmonics of the note (sum h w A_h / sum w A_h, partials through a Hann window,
// at most 256). The partials are weighed in smoothly towards the top: w = 1 to 10 kHz, falling as a raised cosine to 0
// at 18 kHz (under 0.45 of either rate's Nyquist, so both rates hear the same). A hard cut there would make the
// centroid of a treble pipe jump each time a partial crossed it (a 4 kHz pipe has four), and neighbouring pipes would
// differ by 20 % in a measure, not in sound. A flute about 1.2, a principal 2 - 3, a reed 4 - 10. Evenness along a
// rank is judged on its logarithm (judge::kTimbreTol).
inline double centroidHarm(const float* x, int n, double f, double fs) {
    const int H = std::min(256, (int)(std::min(18000.0, 0.45 * fs) / f));
    std::vector<double> w((size_t)n); for (int i = 0; i < n; ++i) w[(size_t)i] = (0.5 - 0.5 * std::cos(2 * M_PI * i / n)) * x[i];
    double sa = 0, sha = 0;
    for (int h = 1; h <= H; ++h) {
        const std::complex<double> step = std::polar(1.0, -2 * M_PI * h * f / fs); std::complex<double> ph = 1, z = 0;
        for (int i = 0; i < n; ++i) { z += w[(size_t)i] * ph; ph *= step; if ((i & 1023) == 1023) ph /= std::abs(ph); }
        const double fh = h * f, wt = fh <= 10000.0 ? 1.0 : 0.5 + 0.5 * std::cos(M_PI * (fh - 10000.0) / 8000.0);
        const double a = wt * std::abs(z); sa += a; sha += h * a;
    }
    return sa > 0 ? sha / sa : 0;
}
// Refine a frequency estimate from the phase advance between the two halves of longer and longer
// stretches (each stretch short enough for the error left by the one before).
inline double finePitch(const float* x, int n, double f, double fs, int firstLen = 0) {
    for (int len = std::max({ 64, (int)(4 * fs / f), firstLen }); ; len *= 3) {
        len = std::min(len, n);
        std::complex<double> z1 = 0, z2 = 0; const int mid = len / 2;
        for (int i = 0; i < mid; ++i) z1 += (double)x[i] * std::polar(1.0, -2 * M_PI * f * i / fs);
        for (int i = mid; i < 2 * mid; ++i) z2 += (double)x[i] * std::polar(1.0, -2 * M_PI * f * i / fs);
        f += std::arg(z2 * std::conj(z1)) / (2 * M_PI * mid / fs);
        if (len == n) break;
    }
    return f;
}
// The pitch of a harmonic sound whose fundamental is near f, read from its strongest partial of the first
// four (divided by its number), as a tuner listens to a 32' reed whose fundamental is 15 dB under its
// second partial: the weak fundamental's phase is the noisiest thing in the sound.
inline double pitchOf(const float* x, int n, double f, double fs) {
    const int n1 = std::min(n, std::max(1024, (int)(40 * fs / f)));
    int best = 1; double bd = partialDbHann(x, n1, f, fs);
    for (int h = 2; h <= 4 && h * f < 0.4 * fs; ++h) { const double d = partialDbHann(x, n1, h * f, fs); if (d > bd + 3) { bd = d; best = h; } }
    return finePitch(x, n, best * f, fs, (int)(8 * fs / f)) / best;   // stretches of whole fundamental periods, so its neighbours do not leak in
}
// Cents between the sound and `expectHz`; 9999 when it is in the wrong register: when the strongest
// partial near the expected pitch is not the fundamental of what sounds (energy an octave or a twelfth
// below it, or the note itself all but missing under its own overtones).
inline double centsOff(const float* x, int n, double expectHz, double fs, bool verbose = false) {
    const int n1 = std::min(n, std::max(1024, (int)(40 * fs / expectHz)));
    double f = expectHz, top = -300;
    for (double c = -70; c <= 70; c += 2) {
        const double ft = expectHz * std::pow(2.0, c / 1200.0), d = partialDbHann(x, n1, ft, fs);
        if (d > top) { top = d; f = ft; }
    }
    if (verbose && top < -80) {
        double bf = 0, bd = -300;
        for (double c = -2400; c <= 2400; c += 4) { const double ft = expectHz * std::pow(2.0, c / 1200.0); if (ft > 0.48 * fs) break; const double d = partialDbHann(x, n1, ft, fs); if (d > bd) { bd = d; bf = c; } }
        std::printf("      %.1f Hz: nothing near the note; strongest partial %+.0f cents away at %.1f dB\n", expectHz, bf, bd);
    }
    if (std::fabs(1200 * std::log2(f / expectHz)) > 60) return 9999;
    for (double sub : { 0.5, 1.0 / 3.0, 2.0 / 3.0, 1.5 })
        for (double c = -70; c <= 70; c += 5)
            if (partialDbHann(x, n1, f * sub * std::pow(2.0, c / 1200.0), fs) > top - 15) {
                if (verbose) std::printf("      %.1f Hz: partial at x%.3f %+.0f ct is %.1f dB against %.1f dB\n", expectHz, sub, c, partialDbHann(x, n1, f * sub * std::pow(2.0, c / 1200.0), fs), top);
                return 9999;
            }
    if (2 * f < 0.45 * fs && partialDbHann(x, n1, 2 * f, fs) > top + 25) return 9999;
    if (3 * f < 0.45 * fs && partialDbHann(x, n1, 3 * f, fs) > top + 25) return 9999;
    return 1200 * std::log2(pitchOf(x, n, f, fs) / expectHz);
}

// The pitch of the strongest partial near the note, whatever else sounds (the voicer cuts a pipe to pitch with it
// before judging its register).
inline double centsRaw(const float* x, int n, double expectHz, double fs) {
    const int n1 = std::min(n, std::max(1024, (int)(40 * fs / expectHz)));
    double f = expectHz, top = -300;
    for (double c = -70; c <= 70; c += 2) { const double ft = expectHz * std::pow(2.0, c / 1200.0), d = partialDbHann(x, n1, ft, fs); if (d > top) { top = d; f = ft; } }
    if (top < -100) return 9999;
    return 1200 * std::log2(finePitch(x, n, f, fs) / expectHz);
}

inline double et(int key) { return 440.0 * std::pow(2.0, (key - 69) / 12.0); }

// The engine as the plugin runs it, dry, equal temperament, no drift, no blower noise or limiter.
struct Rig {
    std::unique_ptr<Engine> en;
    std::vector<float> L, R;
    int fs = 48000;
    explicit Rig(int sampleRate = 48000) : fs(sampleRate) {
        en = std::make_unique<Engine>();
        if (const char* sd = std::getenv("PIPE_SEED")) en->seedOffset = (uint32_t)std::strtoul(sd, nullptr, 10);
        reset();
    }
    void reset() {
        en->prepare(fs);
        for (int i = 0; i < kOutFirst; ++i) en->setParameter(i, paramInfo(i).def);
        for (int s = 0; s < kNumStops; ++s) en->setParameter(s, 0.f);
        en->setMatrixText("");
        en->setParameter(kParamRoom, kRoomDry); en->setParameter(kParamRoomMix, 0.f);
        en->setParameter(kParamAgeDrift, 0.f); en->setParameter(kParamTuning, kTun12);
        en->setParameter(kParamBlowerNoise, -90.f); en->setParameter(kParamLimiter, 0.f);
        en->setParameter(kParamPedalSplit, 0.f);
        en->setSoloRank(-1);
        en->allNotesOff();
        L.clear(); R.clear();
    }
    void draw(int rank) {
        en->setSoloRank(kStops[stopForRank(rank)].rankCount > 1 ? rank : -1);   // a mixture's rank on its own
        en->setParameter(stopForRank(rank), 1.f);
        en->setParameter(kParamZoneLoDiv, (float)kRanks[rank].division);
    }
    void run(double seconds) {
        const int n = (int)(seconds * fs);
        const size_t o = L.size(); L.resize(o + (size_t)n); R.resize(o + (size_t)n);
        for (int i = 0; i < n; i += 64) en->render(&L[o + (size_t)i], &R[o + (size_t)i], std::min(64, n - i));
    }
    void send(int a, int b, int c = -1) {
        const uint8_t m[3] = { (uint8_t)a, (uint8_t)b, (uint8_t)(c < 0 ? 0 : c) };
        en->midi(m, c < 0 ? 2 : 3);
    }
    // mono, from `from` seconds before the end, `seconds` long
    std::vector<float> span(double fromEnd, double seconds) const {
        const size_t n = (size_t)(seconds * fs), back = (size_t)(fromEnd * fs);
        std::vector<float> m(n);
        const size_t o = L.size() - back;
        for (size_t i = 0; i < n; ++i) m[i] = 0.5f * (L[o + i] + R[o + i]);
        return m;
    }
    std::vector<float> tail(double seconds) const { return span(seconds, seconds); }
};

// The pitch the rank plays on a key (12-TET, its foot, its detune).
inline double pipeHz(int rank, int key) { return et(key) * rankRatio(rank, key) * std::pow(2.0, kRanks[rank].detuneCents / 1200.0); }

// Let go: how far a flue pipe's pitch moves while it dies (cents, the furthest from where it stood, while the
// sound is within 20 dB of its level). The pallet shuts, the groove empties through the pipes and the jet slows:
// its longer transit pulls the pitch flat, and a real pipe falls "towards a semitone (around 6% in frequency)
// before the sound ceases altogether", over "tens of milliseconds" (Pykett, "The Physical Modelling of Organ
// Flue Pipes - a Complete Picture"); then the body rings down at its own resonance. Read in windows of 8 ms (6
// periods for a low pipe) every quarter window, the pitch the strongest component within 13 semitones of the
// note (a Hann-windowed scan in 5 cent steps, refined on the peak), and held for a window's span: a pipe that
// leaves its note for the octave or a fifth as it dies counts by how far it went. x from `up` (the key let go) on; the note's period f.
inline double releaseGlide(const std::vector<float>& L, const std::vector<float>& R, size_t up, double f, double fs) {
    const int n = std::max((int)(0.008 * fs), (int)(6 * fs / f)), hop = std::max(48, n / 4);
    if (up < (size_t)n) return 0;
    std::vector<float> x((size_t)n);
    auto at = [&](size_t a) { for (int i = 0; i < n; ++i) x[(size_t)i] = 0.5f * (L[a + (size_t)i] + R[a + (size_t)i]); };
    auto goertzel = [&](double fr) {
        const double w = 2 * M_PI * fr / fs, c = 2 * std::cos(w); double s1 = 0, s2 = 0;
        for (int i = 0; i < n; ++i) { const double h = 0.5 - 0.5 * std::cos(2 * M_PI * i / (n - 1)), s0 = x[(size_t)i] * h + c * s1 - s2; s2 = s1; s1 = s0; }
        return 10 * std::log10(s1 * s1 + s2 * s2 - c * s1 * s2 + 1e-30);
    };
    auto pitch = [&] {
        double best = -1e9, bc = 0;
        for (double c = -1300; c <= 1300; c += 5) { const double d = goertzel(f * std::pow(2.0, c / 1200)); if (d > best) { best = d; bc = c; } }
        const double a = goertzel(f * std::pow(2.0, (bc - 5) / 1200)), b = goertzel(f * std::pow(2.0, (bc + 5) / 1200)), den = a - 2 * best + b;
        return bc + (den < 0 ? 2.5 * (a - b) / den : 0.0);
    };
    auto level = [&] { double e = 0; for (int i = 0; i < n; ++i) e += (double)x[(size_t)i] * x[(size_t)i]; return 10 * std::log10(e / n + 1e-30); };
    at(up - (size_t)n); const double d0 = level(), c0 = pitch();
    std::vector<double> dev;
    for (size_t a = up - (size_t)n / 2; a + (size_t)n <= L.size(); a += (size_t)hop) {
        at(a); if (level() < d0 - 20) break;
        dev.push_back(std::fabs(pitch() - c0));
    }
    // a pitch it holds: the deviation kept over a whole window's span (4 readings). One window across the instant
    // a large pipe's wind collapses (a few ms) reads its shape, not a pitch.
    const size_t span = (size_t)std::max(1, n / hop);
    double worst = 0;
    for (size_t i = 0; i + span <= dev.size(); ++i) { double m = 1e9; for (size_t j = i; j < i + span; ++j) m = std::min(m, dev[j]); worst = std::max(worst, m); }
    return worst;
}
constexpr double kReleaseLimit = 100.0;   // cents: Pykett's semitone
// The voicer's margin: it voices each pipe to pass within this fraction of every pitch and level limit (and of
// the release limit), and its speech within (1 + m) / 2 of its allowance, so that a pipe passes the pipe test
// (which holds every pipe to the limits themselves, m = 1) at either rate and from run to run with room to spare.
inline double gMargin = 1.0;
// Regulation (a voiced rank is even): each pipe within 1.5 dB of a smooth level curve through its rank, and its
// brightness within kTimbreTol (log2) of a smooth curve of brightness.
constexpr double kLevelTol = 1.5;
// 0.25 (19 %): the ranks that are regulated in level (the principals, the mixtures, within 1 dB) reach 0.19 at most
// about their own brightness curve; the pipes of another regime stand 0.4 - 1.7 off theirs.
inline double kTimbreTol = 0.25;
// one thread's margin for the moment (passAt), in place of gMargin; < 0: gMargin
inline thread_local double gMarginHere = -1.0;
inline double margin() { return gMarginHere >= 0 ? gMarginHere : gMargin; }

struct Verdict {
    bool played = false;          // the rank has a pipe here (in the compass, within the model's range)
    bool silent = false, wrongFirst = false, wrongAgain = false, wrongHold = false, wrongVel = false, wrongTrem = false, wrongSag = false;
    double first = 0, again = 0;  // cents
    double holdWorst = 0;         // worst |cents| over the long hold's windows (first strike)
    double holdLevel = 0;         // the level's range over the hold (dB)
    double velWorst = 0;          // worst |cents| of the soft and hard strikes
    double tremCents = 0;         // mean pitch under the tremulant (cents)
    double tremLevel = 0;         // its level against the pipe's own (dB)
    double release = 0;           // let go: the furthest its pitch moves while it dies (cents; flues, releaseGlide)
    double sag = 0;               // after a deep sag (its pallet all but shut, then open again): its pitch (cents)
    double level = -300;          // the pipe's level (dB RMS)
    double bright = 0;            // its brightness (centroidHarm of the first strike, harmonics)
    // regulation: where the rank's smooth curves put this pipe (Options::target); NaN = not judged
    double levelTarget = NAN, brightTarget = NAN;
    double rawFirst = 9999;       // first strike: the strongest partial near the note (cents), register aside
    double speechPeriods = 0;      // to its level and its note, whichever is later
    double notePeriods = 0;        // to its note (the sound repeating at the note's period)
    bool reed = false, tiny = false;
    std::string why;
    bool registerOk() const { return !silent && !wrongFirst && !wrongAgain && !wrongHold && !wrongVel && !wrongTrem && !wrongSag; }
    bool firstOk() const { return std::fabs(first) <= 3.0 * margin(); }
    bool againOk() const { return std::fabs(again) <= (reed ? 3.0 : 1.5) * margin(); }
    bool holdOk() const { return holdWorst <= 3.0 * margin() && holdLevel <= 2.0 * margin(); }
    bool velOk() const { return velWorst <= (reed ? 3.0 : 1.5) * margin(); }
    double speechLimit = 1e9;     // periods
    bool speechOk() const { return speechPeriods <= speechLimit * 0.5 * (1.0 + margin()); }
    bool tremOk() const { return std::fabs(tremCents) <= 10.0 * margin() && tremLevel > -6.0; }
    bool releaseOk() const { return release <= kReleaseLimit * margin(); }
    // regulated: within kLevelTol of its rank's level curve and kTimbreTol (log2 of brightness) of its brightness curve
    double levelOff() const { return std::isnan(levelTarget) ? 0.0 : level - levelTarget; }
    double brightOff() const { return std::isnan(brightTarget) || bright <= 0 ? 0.0 : std::log2(bright / brightTarget); }
    bool evenOk() const { return std::fabs(levelOff()) <= kLevelTol * margin() && std::fabs(brightOff()) <= kTimbreTol * margin(); }
    bool sagOk() const { return std::fabs(sag) <= (reed ? 3.0 : 1.5) * margin(); }
    // passes at margin m (1: the limits themselves, as the pipe test holds them)
    bool passAt(double m) const { const double was = gMarginHere; gMarginHere = m; const bool ok = pass(); gMarginHere = was; return ok; }
    bool pass() const { return played && registerOk() && firstOk() && againOk() && speechOk() && holdOk() && velOk() && tremOk() && releaseOk() && sagOk() && evenOk(); }
    // how far from passing (0 = passes): register faults count most, then each margin exceeded
    double badness() const {
        if (!played) return 0;
        if (silent) return 1000;
        if (wrongFirst || wrongAgain) return 500;
        if (wrongHold || wrongVel || wrongTrem || wrongSag) return 300;
        auto over = [](double x, double lim) { return std::max(0.0, x / lim - 1.0); };
        const double m = margin(), tol = reed ? 3.0 : 1.5;
        return over(std::fabs(first), 3.0 * m) + over(std::fabs(again), tol * m) + over(holdWorst, 3.0 * m) + over(holdLevel, 2.0 * m)
             + over(speechPeriods, speechLimit * 0.5 * (1 + m)) + over(velWorst, tol * m) + over(std::fabs(tremCents), 10.0 * m) + over(-tremLevel, 6.0) + over(release, kReleaseLimit * m) + over(std::fabs(sag), tol * m)
             + over(std::fabs(levelOff()), kLevelTol * m) + over(std::fabs(brightOff()), kTimbreTol * m);
    }
    // the first thing wrong, for a report
    std::string fault() const {
        char b[160];
        if (!played) return "not played";
        if (silent) return "silent";
        if (wrongFirst) return "wrong register (first strike)";
        if (wrongAgain) return "wrong register (re-strike)";
        if (wrongVel) return "wrong register (soft or hard strike)";
        if (wrongHold) return "leaves its register while held";
        if (wrongTrem) return "wrong register under the tremulant";
        if (wrongSag) return "wrong register after a deep sag";
        if (!firstOk()) { std::snprintf(b, sizeof b, "first strike %+.1f c", first); return b; }
        if (!againOk()) { std::snprintf(b, sizeof b, "re-strike %+.1f c", again); return b; }
        if (!speechOk()) { std::snprintf(b, sizeof b, "slow to speak%s: %.0f periods (%.0f allowed)", notePeriods >= speechPeriods ? " its note" : "", speechPeriods, speechLimit * 0.5 * (1 + margin())); return b; }
        if (!holdOk()) { std::snprintf(b, sizeof b, "while held: pitch %.1f c, level %.1f dB", holdWorst, holdLevel); return b; }
        if (!velOk()) { std::snprintf(b, sizeof b, "soft/hard strike %.1f c", velWorst); return b; }
        if (!tremOk()) { std::snprintf(b, sizeof b, "under the tremulant %+.1f c, %+.1f dB", tremCents, tremLevel); return b; }
        if (!releaseOk()) { std::snprintf(b, sizeof b, "let go: its pitch moves %.0f c as it dies", release); return b; }
        if (!sagOk()) { std::snprintf(b, sizeof b, "after a deep sag %+.1f c", sag); return b; }
        if (!evenOk()) { std::snprintf(b, sizeof b, "uneven: level %+.1f dB, brightness %+.0f %% off its rank", levelOff(), 100 * (std::exp2(brightOff()) - 1)); return b; }
        return "ok";
    }
};

// A rank's smooth curve through its pipes (for regulation): a robust local line (LOESS) over the pipes' pitch in
// semitones (a mixture's breaks fall on pipes of the same size), each fitted from the pipes within 6 semitones,
// tricube-weighted, three passes of bisquare weights so a pipe that stands out does not pull the curve to itself.
// x: semitones; y: values; w0: each pipe's say in the fit (0: a pipe in a weak regime, judged against the curve but not
// part of it, judge::levelWeights); returns the curve at each x.
inline std::vector<double> rankCurve(const std::vector<double>& x, const std::vector<double>& y, std::vector<double> w0 = {}, double half = 6.0) {
    const size_t n = x.size(); if (w0.empty()) w0.assign(n, 1.0);
    std::vector<double> fit(n, 0.0), rob = w0;
    for (int pass = 0; pass < 4; ++pass) {
        for (size_t i = 0; i < n; ++i) {
            double h = half; int got = 0;
            for (;;) { got = 0; for (size_t j = 0; j < n; ++j) got += w0[j] > 0 && std::fabs(x[j] - x[i]) < h; if (got >= 5 || h > 48) break; h *= 1.5; }
            double sw = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
            for (size_t j = 0; j < n; ++j) {
                const double d = std::fabs(x[j] - x[i]) / h; if (d >= 1) continue;
                const double t = 1 - d * d * d, w = t * t * t * rob[j];
                sw += w; sx += w * x[j]; sy += w * y[j]; sxx += w * x[j] * x[j]; sxy += w * x[j] * y[j];
            }
            const double den = sw * sxx - sx * sx;
            fit[i] = sw <= 0 ? y[i] : std::fabs(den) < 1e-9 * sw * sw ? sy / sw : (sy * sxx - sx * sxy + (sw * sxy - sx * sy) * x[i]) / den;
        }
        if (pass == 3) break;
        std::vector<double> r(n), rs; for (size_t i = 0; i < n; ++i) { r[i] = std::fabs(y[i] - fit[i]); if (w0[i] > 0) rs.push_back(r[i]); }
        if (rs.empty()) break;
        std::nth_element(rs.begin(), rs.begin() + rs.size() / 2, rs.end()); const double med = std::max(1e-9, rs[rs.size() / 2]);
        for (size_t i = 0; i < n; ++i) { const double u = r[i] / (6 * med); rob[i] = w0[i] * (u >= 1 ? 0 : (1 - u * u) * (1 - u * u)); }
    }
    return fit;
}

// A rank's regulation curve (what its pipes are judged against): one smooth curve over the whole compass, a robust
// quadratic in semitones (bisquare at 4.685 MAD-sigma), going on straight beyond the pipes it is fitted from. A voiced
// rank has no steps: where a stretch of pipes stands off (a weak regime the generator settled on, a break voiced on
// one side only), the curve is the rest of the rank's, not a bend through them. w0: each pipe's say in the fit
// (0: judged against the curve, not part of it).
inline std::vector<double> rankLine(const std::vector<double>& x, const std::vector<double>& y, std::vector<double> w0 = {}) {
    const size_t n = x.size(); if (w0.empty()) w0.assign(n, 1.0);
    std::vector<double> w = w0, fit(n, 0.0);
    double xm = 0, sw0 = 0; for (size_t i = 0; i < n; ++i) { xm += w0[i] * x[i]; sw0 += w0[i]; } xm /= std::max(1e-9, sw0);
    double lo = 1e9, hi = -1e9; for (size_t i = 0; i < n; ++i) if (w0[i] > 0) { lo = std::min(lo, x[i]); hi = std::max(hi, x[i]); }
    for (int it = 0; it < 25; ++it) {
        double S[3][4] = {};
        for (size_t i = 0; i < n; ++i) { const double t = x[i] - xm, b3[3] = { 1, t, t * t };
            for (int a = 0; a < 3; ++a) { for (int c = 0; c < 3; ++c) S[a][c] += w[i] * b3[a] * b3[c]; S[a][3] += w[i] * b3[a] * y[i]; } }
        bool ok = true;
        for (int a = 0; a < 3 && ok; ++a) { int pv = a; for (int r = a + 1; r < 3; ++r) if (std::fabs(S[r][a]) > std::fabs(S[pv][a])) pv = r;
            for (int c = 0; c < 4; ++c) std::swap(S[a][c], S[pv][c]);
            if (std::fabs(S[a][a]) < 1e-12) { ok = false; break; }
            for (int r = 0; r < 3; ++r) if (r != a) { const double f = S[r][a] / S[a][a]; for (int c = 0; c < 4; ++c) S[r][c] -= f * S[a][c]; } }
        const double c0 = ok ? S[0][3] / S[0][0] : 0, c1 = ok ? S[1][3] / S[1][1] : 0, c2 = ok ? S[2][3] / S[2][2] : 0;
        auto at = [&](double xx) { const double e = xx < lo ? lo : xx > hi ? hi : xx, t = e - xm; return c0 + c1 * t + c2 * t * t + (c1 + 2 * c2 * t) * (xx - e); };
        std::vector<double> rs;
        for (size_t i = 0; i < n; ++i) { fit[i] = at(x[i]); if (w0[i] > 0) rs.push_back(std::fabs(y[i] - fit[i])); }
        if (rs.empty()) break;
        std::nth_element(rs.begin(), rs.begin() + rs.size() / 2, rs.end());
        const double sg = std::max(1e-3, rs[rs.size() / 2] / 0.6745);
        for (size_t i = 0; i < n; ++i) { const double u = std::fabs(y[i] - fit[i]) / (4.685 * sg); w[i] = w0[i] * (u >= 1 ? 0 : (1 - u * u) * (1 - u * u)); }
    }
    return fit;
}
// The pipes a rank's level curve is fitted from: not those more than 8 dB under the 75th percentile of the rank (a
// weak regime: a stop is never meant to fall 8 dB under itself from one stretch of the compass to the next; the
// louder stretch is taken as the stop, since a pipe voiced in a poor regime speaks weakly, not loudly). A flue rank
// keeps within that of itself over its compass, so its pipes are compared with the whole rank; a reed's treble falls
// away from its bass by far more (Trompette 8' III: -24 dB at C, -41 dB at the top), so a reed pipe is compared with
// the pipes within half = 12 semitones of it (x in semitones; half <= 0: the whole rank).
inline std::vector<double> levelWeights(const std::vector<double>& x, const std::vector<double>& lev, double half = 0.0) {
    std::vector<double> w(lev.size());
    for (size_t i = 0; i < lev.size(); ++i) {
        std::vector<double> s; for (size_t j = 0; j < lev.size(); ++j) if (half <= 0 || std::fabs(x[j] - x[i]) <= half + 1e-9) s.push_back(lev[j]);
        std::sort(s.begin(), s.end());
        const double p75 = s[std::min(s.size() - 1, (size_t)(0.75 * (s.size() - 1) + 0.5))];
        w[i] = lev[i] >= p75 - 8.0 ? 1.0 : 0.0;
    }
    return w;
}
// the half-width levelWeights uses for a rank
inline double levelWindow(bool reed) { return reed ? 12.0 : 0.0; }

struct Options {
    bool full = true;      // false: only what the pipe test's first part has always judged (first strike, re-strike)
    bool verbose = false;
    bool stopEarly = false;   // stop at the first fault found (the voicer's quick reject)
    double levelTarget = NAN, brightTarget = NAN;   // regulation: the rank's curves at this pipe (dB, harmonics); NaN = not judged
};

// How soon a pipe must speak, in its own periods (within 6 dB of its settled level): 30 periods, a keen
// string 50 (Pykett, "The tonal structure of organ strings"), the large stopped basses (Bourdon 16',
// Subbass) 50 and below 50 Hz 80 (the owner: "it is normal for sub basses to take longer to sound"); never
// less than 0.3 s (the ear does not hear a pipe's speech as late before that).
inline double speechLimitFor(int r, double f) {
    const bool bass = std::strstr(kRanks[r].name, "Subbass") || std::strcmp(kRanks[r].name, "Bourdon 16'") == 0;
    const double n = bass ? (f < 50.0 ? 80.0 : 50.0) : kRanks[r].kind == kKindString ? 50.0 : 30.0;
    return std::max(n, 0.3 * f);
}
// How long a pipe is held for its first strike (the lowest pipes must settle) and for the long hold.
inline double holdFor(double f) { return std::max(1.0, 90.0 / f); }
inline double longHoldFor(double f) { return std::max(6.0, 3.0 * holdFor(f)); }

inline Verdict judgePipe(Rig& g, int r, int key, const Options& o = Options()) {
    Verdict v;
    v.reed = kRanks[r].kind == kKindReed;
    const double fs = g.fs;
    const double f = pipeHz(r, key);
    if (f > 0.42 * fs) return v;
    if (kRanks[r].lowestKey > 0 && key < kRanks[r].lowestKey) return v;
    v.played = true;
    v.speechLimit = speechLimitFor(r, f);
    // The model stops being a pipe when a period is only a handful of samples; those few top pipes are
    // only required to speak.
    v.tiny = f > 0.145 * fs;
    auto cents = [&](const std::vector<float>& x) { return v.tiny ? 0.0 : centsOff(x.data(), (int)x.size(), f, fs, o.verbose); };

    g.reset(); g.draw(r);
    g.run(0.05);
    g.send(0x90, key, 100);
    const double hold = holdFor(f);
    g.run(hold);
    const size_t t0 = g.L.size() - (size_t)(hold * fs);
    // the first reading: 0.4 s, or 20 periods for the lowest pipes (6 periods of a 32' tell nothing)
    const double firstWin = std::max(std::min(0.4, hold / 3), std::min(20.0 / f, hold / 2));
    const auto first = g.tail(firstWin);
    v.level = rmsDb(first.data(), (int)first.size());
    if (v.level < -75) { v.silent = true; return v; }
    v.levelTarget = o.levelTarget; v.brightTarget = o.brightTarget;
    v.rawFirst = v.tiny ? 0.0 : centsRaw(first.data(), (int)first.size(), f, fs);
    v.first = cents(first);
    if (v.first > 9000) { v.wrongFirst = true; return v; }
    if (!v.tiny) v.bright = centroidHarm(first.data(), (int)first.size(), f * std::exp2(v.first / 1200.0), fs);
    if (o.stopEarly && (!v.firstOk() || !v.evenOk())) return v;
    // time to speech: the first 10 ms stretch within 6 dB of the settled level
    for (int i = 0; i + 480 < (int)(hold * fs); i += 96) {
        double e = 0; for (int j = 0; j < 480; ++j) { const double s = 0.5 * (g.L[t0 + (size_t)(i + j)] + g.R[t0 + (size_t)(i + j)]); e += s * s; }
        if (10 * std::log10(e / 480 + 1e-20) > v.level - 6) { v.speechPeriods = (double)i / fs * f; break; }
    }
    // ... and speaking its own note: loud is not enough, a pipe can come up to its level on another resonance
    // of its body (an inharmonic mode of a Haskell bass, the stopped pipe's flue on a cross mode) and only
    // later fall into its note. The sound has its note when it repeats at the note's period: the correlation
    // of 4 periods (at least 10 ms) with the same one period later, within 0.15 of the settled pipe's (and at
    // least 0.85 of a perfect repeat). A reed, which starts flat, is allowed its period within 3 %.
    if (!v.tiny) {
        const double T = fs / f; const int n = std::max((int)(4 * T), 480), hop = std::max(96, n / 4);
        auto rAt = [&](size_t a, double lag) {
            const int Ti = (int)lag; const double fr = lag - Ti; double sxy = 0, sxx = 0, syy = 0;
            for (int i = 0; i < n; ++i) {
                const double x = 0.5 * (g.L[a + i] + g.R[a + i]);
                const size_t j = a + (size_t)(i + Ti);
                const double y = 0.5 * ((1 - fr) * (g.L[j] + g.R[j]) + fr * (g.L[j + 1] + g.R[j + 1]));
                sxy += x * y; sxx += x * x; syy += y * y;
            }
            return sxy / std::sqrt(sxx * syy + 1e-30);
        };
        auto r = [&](size_t a) {
            if (!v.reed) return rAt(a, T);
            double best = -1; for (double m = 0.97; m <= 1.0301; m += 0.005) best = std::max(best, rAt(a, T * m));
            return best;
        };
        const size_t last = t0 + (size_t)(hold * fs) - (size_t)n - (size_t)(1.04 * T) - 2;
        const double thr = std::min(r(last) - 0.15, 0.85);
        double late = 0;
        for (size_t a = t0; a <= last; a += (size_t)hop) if (r(a) < thr) late = (double)(a - t0 + (size_t)n) / fs;
        v.notePeriods = late * f;
        v.speechPeriods = std::max(v.speechPeriods, v.notePeriods);
    }
    if (o.stopEarly && !v.speechOk()) return v;
    if (o.full) {
        // held on: every window of the hold from the first reading on, in tune and at one level
        const double lh = longHoldFor(f), win = std::max(0.4, 20.0 / f);
        g.run(lh - hold);
        double lo = 1e9, hi = -1e9;
        const int nw = (int)((lh - hold + firstWin) / win);
        for (int w = 0; w < nw; ++w) {
            const auto x = g.span((nw - w) * win, win);
            const double c = cents(x), d = rmsDb(x.data(), (int)x.size());
            if (c > 9000) { v.wrongHold = true; return v; }
            v.holdWorst = std::max(v.holdWorst, std::fabs(c));
            lo = std::min(lo, d); hi = std::max(hi, d);
        }
        v.holdLevel = nw > 0 ? hi - lo : 0;
        if (o.stopEarly && !v.holdOk()) return v;
    }
    // let go, strike again: the pipe has to be in tune from the start now
    bool measured = false;
    auto restrike = [&](int vel, double& c) {
        const size_t up = g.L.size();
        g.send(0x80, key, 64); g.run(0.4);
        if (!measured && !v.reed) { v.release = releaseGlide(g.L, g.R, up, f, fs); measured = true; }
        g.send(0x90, key, vel);
        // A reed struck from silence starts flat and takes about 40 periods to settle; its settled pitch
        // is what is compared.
        const double again = v.reed ? holdFor(f) : std::max(0.6, 50.0 / f);
        g.run(again);
        const auto x = g.tail(v.reed ? std::max(std::min(0.4, again / 3), std::min(20.0 / f, again / 2)) : again * 0.4);
        c = cents(x);
        return c < 9000;
    };
    if (!restrike(100, v.again)) { v.wrongAgain = true; return v; }
    if (!o.full || (o.stopEarly && !v.againOk())) return v;
    for (int vel : { 20, 127 }) {
        double c; if (!restrike(vel, c)) { v.wrongVel = true; return v; }
        v.velWorst = std::max(v.velWorst, std::fabs(c));
    }
    if (o.stopEarly && !v.velOk()) return v;
    // the tremulant on its division (the default kind, speed and depth): the note heard over whole beats
    {
        g.send(0x80, key, 64); g.run(0.4);
        g.en->setParameter(kNumStops - 1, 1.f);
        g.en->setParameter(kParamTremTarget, (float)kRanks[r].division);
        g.send(0x90, key, 100);
        const double rate = std::max(1.0, (double)g.en->getParameter(kParamTremSpeed));
        const double beats = std::ceil(std::max(4.0, 20.0 / f * rate)) / rate;   // whole beats, at least 20 of the pipe's periods
        g.run(holdFor(f) + beats);
        const auto x = g.tail(beats);
        const double c = cents(x);
        g.en->setParameter(kNumStops - 1, 0.f);
        if (c > 9000) { v.wrongTrem = true; return v; }
        v.tremCents = c; v.tremLevel = rmsDb(x.data(), (int)x.size()) - v.level;
    }
    if (o.stopEarly && !v.tremOk()) return v;
    // after a deep sag: a pressure key let back to a tenth of its travel, so the pallet all but shuts and the groove
    // sinks under the pipe, then pressed home again. The pipe must come back to its own note, as it does on a real
    // chest: a jet model can be caught in another regime when the wind returns (Fletcher 1976); the speaking threshold
    // lets the jet go below it, so the pipe restarts on its note.
    {
        g.send(0x80, key, 64); g.run(0.3);
        g.send(0xB0, 101, 0); g.send(0xB0, 100, 6); g.send(0xB0, 6, 15);   // MPE, lower zone: pressure opens the pallet
        g.send(0xD1, 127); g.send(0x91, key, 100);
        g.run(hold);
        g.send(0xD1, 13); g.run(std::max(0.3, 20.0 / f));
        g.send(0xD1, 127);
        const double back = v.reed ? holdFor(f) : std::max(0.6, 50.0 / f);
        g.run(back);
        const auto x = g.tail(v.reed ? std::max(std::min(0.4, back / 3), std::min(20.0 / f, back / 2)) : back * 0.4);
        const double c = cents(x);
        g.send(0x81, key, 64); g.send(0xB0, 101, 0); g.send(0xB0, 100, 6); g.send(0xB0, 6, 0);   // MPE off again
        if (c > 9000) v.wrongSag = true; else v.sag = c;
    }
    return v;
}

} // namespace judge
} // namespace pipe

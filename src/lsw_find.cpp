#include "lsw_find.h"

#include <cmath>
#include <cstdio>

namespace lsw::find {
namespace {

// The window the drivetrain constant has to live in: final drive over tyre radius
// times 2 pi, so about 1.5 to 6 for a real car.
constexpr float kKMin = 0.5f, kKMax = 9.0f;
constexpr float kFresh = 1.0f;      // a sighting this old still counts
constexpr float kMinSpeed = 2.0f;   // below this the speed noise is the whole signal

}  // namespace

void slowGate(const Evidence& best, float second, char* out, int cap) {
    if (cap <= 0) return;
    out[0] = '\0';
    if (best.sights <= 0) {
        std::snprintf(out, cap, "nothing on the road to measure yet");
    } else if (best.stale) {
        std::snprintf(out, cap, "a gearbox that has stopped answering, and the search has to see it again");
    } else if (best.throttleSamples < kMinSamples) {
        std::snprintf(out, cap, "%d more pedal samples before the pedal can count",
                      kMinSamples - best.throttleSamples);
    } else if (!best.pedalProven) {
        std::snprintf(out, cap, "a lift-off wider than %.2f, and the foot has only moved %.2f",
                      static_cast<double>(kDemandMove), static_cast<double>(best.demandSeen));
    } else if (best.throttleError >= 0.25f) {
        std::snprintf(out, cap, "the pedal to agree with the driver, and it is off by %.2f",
                      static_cast<double>(best.throttleError));
    } else if (best.score < kNeedScore) {
        std::snprintf(out, cap, best.kSamples < kMinSamples
                                    ? "%.0f more score, and the revs have not been measured"
                                    : "%.0f more score, and the revs are too spread to add any",
                      static_cast<double>(kNeedScore - best.score));
    } else {
        // Everything above is earned, so what is left is the one gate that needs a second car to fail: the
        // lead over the runner-up. With no runner-up there is nothing to be clear of and the search decides.
        std::snprintf(out, cap, "the %.0f lead over the runner-up, and it is only %.0f clear",
                      static_cast<double>(kNeedMargin), static_cast<double>(best.score - second));
    }
}

Finder::Cand* Finder::slot(uintptr_t gbx) {
    if (gbx == 0) return nullptr;
    for (int i = 0; i < count_; ++i)
        if (cands_[i].gbx == gbx) return &cands_[i];
    if (count_ >= kMaxCandidates) return nullptr;
    Cand& c = cands_[count_++];
    c = Cand{};
    c.gbx = gbx;
    return &c;
}

void Finder::add(const Sight& s) {
    if (s.clock > clock_) clock_ = s.clock;
    Cand* c = slot(s.gbx);
    if (c == nullptr) return;
    ++c->sights;
    c->lastSeen = s.clock;

    if (s.demand >= 0.0f && s.clock > c->lastSample) {
        c->pedal[c->pedalNext] = {s.clock, s.demand, std::fabs(s.throttle - s.demand)};
        c->pedalNext = (c->pedalNext + 1) % 64;
        if (c->pedalCount < 64) ++c->pedalCount;
        c->lastSample = s.clock;
    }

    if (s.g == nullptr || s.g->ratioCount <= 0) return;
    const int eng = s.g->engaged;
    if (c->lastEngaged >= 0 && c->lastEngaged != eng) ++c->gearChanges;
    c->lastEngaged = eng;

    // Only a box that is actually driving tells us anything: not mid-shift, not reverse,
    // and with the wheels turning the engine over.
    const bool driving = eng >= 0 && eng < s.g->ratioCount && eng != s.g->reverse &&
                         s.g->engaged == s.g->wanted && s.g->driveState != game::kDriveNone;
    const float ratio = driving ? std::fabs(s.g->ratio[eng]) : 0.0f;
    if (!driving || ratio <= 0.05f || s.speed <= kMinSpeed || s.engineRad <= 1.0f) return;

    const double k = s.engineRad / (static_cast<double>(s.speed) * ratio);
    if (k > kKMin && k < kKMax) {
        ++c->kN;
        c->kSum += k;
        c->kSq += k * k;
    }
}

void Finder::prune(float clock, float forSeconds) {
    if (clock > clock_) clock_ = clock;
    for (int i = 0; i < count_;) {
        if (clock - cands_[i].lastSeen > forSeconds && cands_[i].gbx != chosen_ &&
            cands_[i].gbx != keep_) {
            cands_[i] = cands_[--count_];  // the order does not matter here
        } else {
            ++i;
        }
    }
}

void Finder::scoreOf(const Cand& c, Evidence* out) const {
    Evidence e;
    e.gbx = c.gbx;
    e.sights = c.sights;
    e.gearChanges = c.gearChanges;
    e.lastSeen = c.lastSeen;
    e.stale = clock_ - c.lastSeen > kFresh;

    float score = 0;
    double error = 0;
    float low = 1, high = 0;
    for (int i = 0; i < c.pedalCount; ++i) {
        const Cand::Pedal& p = c.pedal[i];
        if (clock_ - p.clock > 3.0f) continue;
        ++e.throttleSamples;
        error += p.error;
        if (p.demand < low) low = p.demand;
        if (p.demand > high) high = p.demand;
    }
    if (e.throttleSamples > 0) {
        e.throttleError = static_cast<float>(error / e.throttleSamples);
        e.demandSeen = high - low;
    }
    e.pedalProven = e.throttleSamples >= kMinSamples && e.demandSeen >= kDemandMove;
    if (e.pedalProven) {
        if (e.throttleError < 0.05f && e.throttleSamples >= 10 && e.demandSeen >= 0.6f) score += 70.0f;
        else if (e.throttleError < 0.10f) score += 50.0f;
        else if (e.throttleError < 0.25f) score += 25.0f;
        else if (e.throttleError > 0.50f) score -= 20.0f;
    }
    if (c.kN >= kMinSamples) {
        const double mean = c.kSum / c.kN;
        const double var = c.kSq / c.kN - mean * mean;
        e.kSamples = c.kN;
        e.kMean = static_cast<float>(mean);
        e.kSpread = mean > 1e-6 ? static_cast<float>(std::sqrt(var > 0 ? var : 0) / mean) : 1.0f;
        if (e.kSpread < 0.10f) score += 25.0f;
        else if (e.kSpread < 0.25f) score += 12.0f;
        else if (e.kSpread < 0.40f) score += 4.0f;
        if (e.kMean > 1.2f && e.kMean < 7.5f) score += 10.0f;
    }
    e.score = score;
    if (out) *out = e;
}

int Finder::rank(Evidence* out, int cap) const {
    Evidence list[kMaxCandidates];
    int n = 0;
    for (int i = 0; i < count_; ++i) {
        scoreOf(cands_[i], &list[n]);
        if (cands_[i].gbx == chosen_) list[n].score = 1e6f;  // the driver already said so
        ++n;
    }
    for (int a = 1; a < n; ++a)
        for (int b = a; b > 0 && list[b - 1].score < list[b].score; --b) {
            Evidence t = list[b - 1];
            list[b - 1] = list[b];
            list[b] = t;
        }
    const int written = n < cap ? n : cap;
    for (int i = 0; i < written; ++i) out[i] = list[i];
    return written;
}

uintptr_t Finder::decide() const {
    if (chosen_ != 0) return chosen_;
    uintptr_t best = 0;
    float bestScore = 0, second = 0;
    bool bestPedal = false;
    for (int i = 0; i < count_; ++i) {
        Evidence e;
        scoreOf(cands_[i], &e);
        if (e.stale || e.score <= 0) continue;
        if (e.score > bestScore) {
            second = bestScore;
            bestScore = e.score;
            best = e.gbx;
            bestPedal = e.pedalProven;
        } else if (e.score > second) {
            second = e.score;
        }
    }
    if (!bestPedal) return 0;  // revs alone cannot tell two cars driving together apart
    if (bestScore < kNeedScore) return 0;
    if (second > 0 && bestScore - second < kNeedMargin) return 0;
    return best;
}

void Finder::lock(uintptr_t gbx) { chosen_ = gbx; }

bool Finder::evidence(uintptr_t gbx, Evidence& out) const {
    for (int i = 0; i < count_; ++i)
        if (cands_[i].gbx == gbx) {
            scoreOf(cands_[i], &out);
            return true;
        }
    return false;
}

}  // namespace lsw::find

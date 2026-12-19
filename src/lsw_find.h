// Deciding which gearbox belongs to the player's car.
//
// The game runs a gearbox update for every simulated vehicle and the hook sees them
// all, so LSW has to pick its own out of the list, and no native tells it. What the
// update does give is the gearbox pointer, the game's own throttle value, the engine
// speed and the fields of the object, so two measurements are possible:
//
//   - The pedal. The update's throttle argument is what whoever drives that car asked
//     for. LSW reads the driver's own accelerator - the pad trigger, or the game's
//     control once the control probe knows its id - so a gearbox whose argument rises
//     and falls with it is the car being driven. This has to be earned: a demand that
//     never moves proves nothing, so the driver has to lift off during the window.
//   - The revs. engineRad / (player speed x the ratio of the gear that box is in) is
//     final drive over tyre radius: a constant for the player's car and no other. It
//     is only a second opinion, because a car driving beside you gives the same number
//     for the same reason, and because the box's own ratio cancels out of it.
//
// The pedal is required; the revs confirm. A candidate that cannot clear both is not
// written to, and the verification screen lists what is on the list so the driver can
// name their car - which the mod then proves by pinning a gear and watching the player
// slow down (see lsw_bridge). Pure arithmetic over numbers the caller collects, so it
// runs as a host unit test.
#pragma once
#include <cstdint>

#include "lsw_gbx.h"

namespace lsw::find {

constexpr int kMaxCandidates = 48;
constexpr float kNeedScore = 60.0f;  // enough to write to a gearbox
constexpr float kNeedMargin = 25.0f; // and clear of the runner-up
constexpr float kDemandMove = 0.4f;  // the pedal has to have been lifted this much to be proved
constexpr int kMinSamples = 6;       // fewer than this and neither measurement is worth a point

// One sighting of one gearbox, all in the game's units.
struct Sight {
    uintptr_t gbx = 0;
    float throttle = 0;   // xmm1: how far the game thinks that car's pedal is in
    float engineRad = 0;  // the update's fifth argument
    float speed = 0;      // the player's speed, m/s
    float demand = -1;    // LSW's reading of the driver, -1 when it knows nothing
    float clock = 0;      // seconds, monotonic
    const gbx::Readings* g = nullptr;
};

struct Evidence {
    uintptr_t gbx = 0;
    int sights = 0;
    int kSamples = 0;
    float kMean = 0, kSpread = 0;  // relative: the spread over its own mean
    float throttleError = 0;
    int throttleSamples = 0;
    float demandSeen = 0;  // how much the driver's pedal moved while watching
    bool pedalProven = false;
    int gearChanges = 0;
    float lastSeen = 0;
    float score = 0;
    bool stale = true;
};

// Which of the two measurements is holding the search back, in words. The score says how far it is from
// deciding; this says what it is waiting for, which is the difference between "drive a little more" and
// "this car is never going to prove its pedal". `second` is the runner-up's score, 0 when there is none.
// Pure, so the waiting line's claim can be unit tested.
void slowGate(const Evidence& best, float second, char* out, int cap);

class Finder {
public:
    void reset() { *this = Finder{}; }

    void add(const Sight& s);

    // Drop candidates nobody has seen for this long, so a car that despawned cannot
    // hold the top spot. Advances the finder's clock.
    void prune(float clock, float forSeconds = 1.5f);

    // The gearbox this ride has been driving, which the caller re-asserts every frame and clears when the
    // driver leaves the car. Without it the prune below throws away the minutes it took to prove a pedal the
    // first time a box pauses longer than the window, and every lapse starts the search over from nothing.
    // This is not a claim that the box is back: it stays stale to decide() while nobody is answering it, so a
    // gearbox the game has stopped simulating is still not aimed at - only its evidence survives.
    void keep(uintptr_t gbx) { keep_ = gbx; }

    // The evidence, best first, stale as of the newest sighting fed in.
    int rank(Evidence* out, int cap) const;

    // The gearbox to take over, or 0 to keep watching.
    uintptr_t decide() const;

    // The driver named this one on the verification screen: it is taken over without
    // waiting for the scores, and the mod then proves it moved the car.
    void lock(uintptr_t gbx);

    bool evidence(uintptr_t gbx, Evidence& out) const;
    int counted() const { return count_; }
    uintptr_t chosen() const { return chosen_; }

private:
    struct Cand {
        uintptr_t gbx = 0;
        int sights = 0;
        int kN = 0;
        double kSum = 0, kSq = 0;
        struct Pedal {
            float clock = 0, demand = 0, error = 0;
        };
        Pedal pedal[64];
        int pedalNext = 0, pedalCount = 0;
        float lastSample = -1;
        int gearChanges = 0;
        int lastEngaged = -1;
        float lastSeen = 0;
    };

    Cand* slot(uintptr_t gbx);
    void scoreOf(const Cand& c, Evidence* out) const;

    Cand cands_[kMaxCandidates];
    int count_ = 0;
    float clock_ = 0;       // the newest sighting, for the staleness cut
    uintptr_t chosen_ = 0;  // locked by hand, never questioned
    uintptr_t keep_ = 0;    // this ride's box, kept on the list while the driver is in the car
};

}  // namespace lsw::find

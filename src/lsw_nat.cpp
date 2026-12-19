#include "lsw_nat.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// The real natives, when this is the plugin rather than a host test. Everything below is
// written to work with the table empty, so a build without the SDK still compiles and every
// question simply comes back unanswered.
#ifdef LSW_WITH_VH
#include <main.h>
#include <natives.h>
#endif

namespace lsw::nat {
namespace {

Ops g_ops;

constexpr int kNeedIdle = 3;     // frames of nothing happening before a press counts
constexpr int kNeedHits = 3;     // frames a name has to answer for, to be more than a fluke
constexpr int kMinHoldMs = 120;  // a press shorter than this proved nothing
constexpr int kAutoMs = 4000;    // one automatic round, so a search cannot linger
constexpr int kAgreeNeed = 2;    // and a pointer has to name the player twice to be believed
constexpr int kNormalStrikes = 2;  // analog answers that are not shares before the read is dropped
// How long a killed engine is allowed to take falling through the revs inference. The only evidence
// of a stall is the crankshaft slowing, and an engine that was idling does not stop turning in a
// quarter second; before this the game is still believed, after it the kill is.
constexpr float kKillSettle = 1.2f;

// How one round's candidates are counted. Every name is tried in both input groups, and a game that
// answers a control without regard to the group it was asked in answers to both - so one correct name
// is two candidates with the same id. Counting candidates rather than controls called that a tie and
// refused it, which is what the 2026-12-17 field run showed: "2 controls moved together" for the
// accelerator and the brake, with the driver pressing each once. Only a second *id* is a dispute.
struct Tally {
    int best = 0;   // the most frames any one candidate answered for
    int ids = 0;    // how many different control ids reached that
    int pick = -1;  // the first candidate carrying it, so the lower of its two groups
};

template <class C>
Tally tallyOf(const C* c, int n) {
    Tally t;
    uint32_t ids[32];  // both rounds hold at most kNameCount * kGroupCount = 28
    int nids = 0;
    for (int i = 0; i < n && i < 32; ++i) {
        const int h = c[i].live ? c[i].hits : 0;
        if (h > t.best) {
            t.best = h;
            t.pick = i;
            nids = 0;
        }
        if (h == t.best && h > 0 && nids < 32) {
            bool seen = false;
            for (int j = 0; j < nids; ++j)
                if (ids[j] == c[i].id) seen = true;
            if (!seen) ids[nids++] = c[i].id;
        }
    }
    t.ids = nids;
    return t;
}

// Which input group an action lives in is not documented either, so both are tried: the game
// keeps the vehicle actions in one and the frontend in another.
struct Names {
    const char* label;
    const char* hint;
    const char* key;
    const char* cand[9];  // eight names and the null that ends them
};

// The names worth hashing. Every one is a guess at what this build calls the action, which is
// the whole point of the probe: a name only becomes an id once the game answers for it.
//
// The first form of each is the documented RAGE convention - a control is named INPUT_<action> and
// its id is the hash of that whole string. The shorter bare names the first build tried could not
// have matched any of them: hashKey folds case and adds nothing, so hashing "veh_accelerate" never
// lands on the id of "INPUT_VEH_ACCELERATE", and that is why every session opened with none of the
// five named. Both forms are kept because which convention this build uses is not known until the
// game answers, and a name that is wrong costs one call that returns false.
const Names kNames[static_cast<int>(Which::kCount)] = {
    {"accelerator", "press whatever makes this car speed up", "accel",
     {"INPUT_VEH_ACCELERATE", "INPUT_ACCELERATE", "veh_accelerate", "INPUT_VEH_THROTTLE",
      "vehicle_accelerate", "veh_throttle", "INPUT_VEH_MOVE_FORWARD", "car_accelerate", nullptr}},
    {"brake", "press whatever slows this car down", "brake",
     {"INPUT_VEH_BRAKE", "INPUT_BRAKE", "veh_brake", "INPUT_VEH_DECELERATE", "vehicle_brake",
      "veh_decelerate", "INPUT_VEH_MOVE_BACKWARD", "car_brake", nullptr}},
    {"handbrake", "press whatever locks this car's rear wheels", "handbrake",
     {"INPUT_VEH_HANDBRAKE", "INPUT_HANDBRAKE", "veh_handbrake", "INPUT_VEH_PARKING_BRAKE",
      "vehicle_handbrake", "car_handbrake", "veh_parking_brake", "INPUT_VEH_HAND_BRAKE", nullptr}},
    {"upshift", "press whatever shifts this car up a gear", "shift_up",
     {"INPUT_VEH_NEXT_GEAR", "INPUT_VEH_SHIFT_UP", "veh_next_gear", "INPUT_VEH_GEAR_UP",
      "vehicle_next_gear", "veh_shift_up", "veh_gear_up", "veh_transmission_up", nullptr}},
    {"downshift", "press whatever shifts this car down a gear", "shift_down",
     {"INPUT_VEH_PREV_GEAR", "INPUT_VEH_SHIFT_DOWN", "veh_prev_gear", "INPUT_VEH_GEAR_DOWN",
      "veh_previous_gear", "veh_shift_down", "veh_gear_down", "veh_transmission_down", nullptr}},
};

void log(const char* text) {
    if (g_ops.log) g_ops.log(g_ops.ctx, text);
}

bool canAsk() { return g_ops.pressed != nullptr; }

#ifdef LSW_WITH_VH
// The plugin's side of the table. Where a native has unnamed arguments, they are not called
// with invented values: the entry is left null and something else answers the question.
// The SDK's entity reference and this file's are the same two cells, so they cross by field and
// nothing is reinterpreted. All zero in is the SDK's own "none" and comes back as the same.
Entity toEntity(Ent e) {
    Entity r;
    r.a = e.a;
    r.b = e.b;
    return r;
}
Ent fromEntity(Entity e) { return Ent{e.a, e.b}; }

Ent r_ped(void*) {
    return fromEntity(PLAYER::GET_PLAYER_PED(PLAYER::GET_PLAYER_INDEX()));
}
Ent r_lastVehicle(void*) { return fromEntity(PLAYER::GET_PLAYERS_LAST_VEHICLE()); }
Ent r_driver(void*, Ent veh) {
    return fromEntity(VEHICLE::GET_DRIVER_OF_VEHICLE(toEntity(veh)));
}
// One documented argument, which is why this is the seat question LSW asks. The alternative,
// IS_PED_IN_ANY_VEHICLE, takes three more BOOLs whose meaning no header states - one of them is
// believed to cover "getting in", but a guess there would decide whether a driver's HUD and their
// held controls stay on, so the narrower call is used and the entry animation is left to hysteresis.
bool r_sitting(void*, Ent ped) {
    return PED::IS_PED_SITTING_IN_ANY_VEHICLE(toEntity(ped)) != 0;
}
uint32_t r_model(void*, Ent ent) {
    return static_cast<uint32_t>(ENTITY::GET_ENTITY_MODEL(toEntity(ent)));
}
float r_speed(void*, Ent ent) { return ENTITY::GET_ENTITY_SPEED(toEntity(ent)); }
float r_health(void*, Ent veh) { return VEHICLE::GET_VEHICLE_ENGINE_HEALTH(toEntity(veh)); }
void r_engine(void*, Ent veh, bool on, int instant, int last) {
    // SET_VEHICLE_ENGINE_ON's second and third BOOLs have no names in the SDK, so they are
    // the knobs the advanced screen exposes rather than a silent guess.
    VEHICLE::SET_VEHICLE_ENGINE_ON(toEntity(veh), on ? 1 : 0, instant, last);
}
bool r_pressed(void*, int group, uint32_t id) {
    return PAD::IS_CONTROL_PRESSED(group, id) != 0;
}
float r_normal(void*, int group, uint32_t id) { return PAD::GET_CONTROL_NORMAL(group, id); }
void r_allow(void*, int group, uint32_t id, bool on) {
    // The third argument of both calls is unnamed too; 0 is what the game's own scripts pass.
    if (on)
        PAD::ENABLE_CONTROL_ACTION(group, id, 0);
    else
        PAD::DISABLE_CONTROL_ACTION(group, id, 0);
}
uint32_t r_hash(void*, const char* text) {
    return static_cast<uint32_t>(MISC::GET_HASH_KEY(reinterpret_cast<Any>(text)));
}
void r_log(void*, const char* text) { logLine(text); }
#endif

}  // namespace

uint32_t hashKey(const char* text) {
    // RAGE's joaat, folding upper case to lower the way the game's own hash does: a name written
    // either way has to give the id the game reads, and hashFromGame() is what proves it held on
    // the build that ran.
    uint32_t h = 0;
    for (; text && *text; ++text) {
        unsigned char c = static_cast<unsigned char>(*text);
        if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c + 32);
        h += c;
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

const char* labelOf(Which w) { return w < kCount ? kNames[w].label : "control"; }
const char* hintOf(Which w) { return w < kCount ? kNames[w].hint : ""; }
const char* keyOf(Which w) { return w < kCount ? kNames[w].key : "unknown"; }

int candidateCount(Which w) {
    if (w >= kCount) return 0;
    int n = 0;
    // Eight names in two input groups is exactly kMaxCandidates, so the list is as long as the
    // probe can hold without dropping a candidate on the floor.
    while (n < 8 && kNames[w].cand[n]) ++n;
    return n;
}

const char* candidateName(Which w, int i) {
    if (w >= kCount || i < 0 || i >= candidateCount(w)) return nullptr;
    return kNames[w].cand[i];
}

void setOps(const Ops& ops) { g_ops = ops; }
const Ops& ops() { return g_ops; }
bool installed() { return g_ops.ped != nullptr || g_ops.pressed != nullptr; }

uint32_t hashFromGame(const char* text, bool& agrees) {
    agrees = false;
    if (!g_ops.hashKey || !text) return 0;
    const uint32_t mine = hashKey(text);
    const uint32_t his = g_ops.hashKey(g_ops.ctx, text);
    agrees = his != 0 && his == mine;
    return his;
}

// --- the game's own controls -------------------------------------------------------------

void Controls::set(Which w, uint32_t id, int group, const char* name, bool fromGame) {
    if (w >= kCount) return;
    Found& f = found_[w];
    f.id = id;
    f.group = group < 0 ? 0 : (group >= kGroupCount ? kGroupCount - 1 : group);
    f.fromGame = fromGame;
    f.cached = !fromGame;  // it came from the file, so this build has not proven it itself
    std::snprintf(f.name, sizeof(f.name), "%s", name ? name : "");
    if (id == 0) f.name[0] = 0;
}

void Controls::forget(Which w) {
    if (w < kCount) found_[w] = Found{};
}

bool Controls::down(Which w) const {
    return known(w) && g_ops.pressed != nullptr &&
           g_ops.pressed(g_ops.ctx, found_[w].group, found_[w].id);
}

float Controls::pedal(Which w) const {
    if (!known(w) || !g_ops.pressed) return -1;
    const Found& f = found_[w];
    // GET_CONTROL_NORMAL is only corroborated in the SDK, so an answer that is not a share of
    // 0..1 is not believed. Two of them - whichever pedal asked, since it is the one call being
    // questioned - and the read is dropped for the session; a single odd frame is not, because a
    // pad that went to sleep is worth waking up for.
    if (normalStrikes_ < kNormalStrikes && g_ops.normal) {
        const float v = g_ops.normal(g_ops.ctx, f.group, f.id);
        if (std::isfinite(v) && v >= -0.01f && v <= 1.01f) {
            normalStrikes_ = 0;
            return v < 0 ? 0 : (v > 1 ? 1 : v);
        }
        if (++normalStrikes_ == kNormalStrikes) {
            log("LSW: the analog control read is not a share of 0..1; using pressed instead");
        }
    }
    return g_ops.pressed(g_ops.ctx, f.group, f.id) ? 1.0f : 0.0f;
}

void Controls::begin(Which w, int ms, int timeoutMs, bool fromAuto) {
    want_ = w;
    ncand_ = 0;
    autoRound_ = fromAuto;
    std::snprintf(why_, sizeof(why_), "hold the %s down, then let go", labelOf(w));
    if (!canAsk()) {
        phase_ = Phase::kOff;
        std::snprintf(why_, sizeof(why_),
                      "the natives are not installed, so there is nothing to ask");
        return;
    }
    for (int i = 0; i < candidateCount(w) && ncand_ < kMaxCandidates; ++i) {
        const char* nm = candidateName(w, i);
        for (int g = 0; g < kGroupCount && ncand_ < kMaxCandidates; ++g) {
            Cand& c = cands_[ncand_++];
            c.id = hashKey(nm);
            c.group = g;
            c.hits = 0;
            c.live = true;
            std::snprintf(c.name, sizeof(c.name), "%s", nm);
        }
    }
    phase_ = Phase::kArmed;
    deadline_ = ms + (timeoutMs > 0 ? timeoutMs : 8000);
    idleFrames_ = 0;
    heldMs_ = 0;
    lastMs_ = ms;
}

void Controls::arm(Which w, int ms, int timeoutMs) {
    if (w >= kCount) return;
    if (phase_ != Phase::kOff && want_ == w) return;  // this round is already running
    gaveUp_[w] = false;  // a hand probe is a fresh attempt at the same name list
    begin(w, ms, timeoutMs, false);
}

void Controls::cancel() {
    phase_ = Phase::kOff;
    want_ = kCount;
    ncand_ = 0;
    autoRound_ = false;
    std::snprintf(why_, sizeof(why_), "the search was stopped");
}

Controls::Verdict Controls::decide(int, const char* how) {
    const Which w = want_;
    phase_ = Phase::kOff;
    autoRound_ = false;
    const Tally t = tallyOf(cands_, ncand_);
    // A dispute between two different controls is worth naming, because the driver can then say which
    // one the game means. A name that answered in both groups is not a dispute and never gets here.
    char dispute[176] = {0};
    int at = 0;
    if (t.ids > 1) {
        for (int i = 0; i < ncand_ && at < static_cast<int>(sizeof dispute) - 56; ++i) {
            const int h = cands_[i].live ? cands_[i].hits : 0;
            if (h != t.best || h <= 0) continue;
            at += std::snprintf(dispute + at, sizeof(dispute) - at, "%s%s in group %d",
                                at ? ", " : "", cands_[i].name, cands_[i].group);
        }
    }
    Cand win;
    if (t.pick >= 0 && t.best >= kNeedHits && t.ids == 1) win = cands_[t.pick];
    ncand_ = 0;
    if (w >= kCount) return Verdict::kTimeout;

    if (t.best < kNeedHits) {
        gaveUp_[w] = true;
        std::snprintf(why_, sizeof(why_), "%s: %s - none of the names LSW tried answered",
                      labelOf(w), how);
        // Written to the log as well as kept for the screen: a probe that answered nothing is the
        // answer the driver asked for, and the log is where they will look for it.
        char text[224];
        std::snprintf(text, sizeof(text), "LSW: %s", why_);
        log(text);
        return Verdict::kTimeout;
    }
    if (t.ids > 1) {
        gaveUp_[w] = true;
        std::snprintf(why_, sizeof(why_),
                      "%s: %d controls moved together, so LSW will not pick one", labelOf(w), t.ids);
        char text[384];
        std::snprintf(text, sizeof(text), "LSW: %s - %s", why_, dispute);
        log(text);
        return Verdict::kAmbiguous;
    }
    set(w, win.id, win.group, win.name, true);
    std::snprintf(why_, sizeof(why_), "%s is control 0x%08X in group %d", labelOf(w), win.id,
                  win.group);
    char text[224];
    std::snprintf(text, sizeof(text), "LSW: %s = \"%s\" (0x%08X, group %d)", labelOf(w), win.name,
                  win.id, win.group);
    log(text);
    return Verdict::kFound;
}

Controls::Verdict Controls::step(int ms, bool active) {
    if (phase_ == Phase::kOff) return Verdict::kWaiting;
    if (!canAsk()) {
        cancel();
        return Verdict::kTimeout;
    }
    int dt = ms - lastMs_;
    if (dt < 0) dt = 0;
    if (dt > 250) dt = 250;
    lastMs_ = ms;

    if (phase_ == Phase::kArmed) {
        if (!active) {
            // Anything that answers while nobody is doing the action is not the action.
            for (int i = 0; i < ncand_; ++i) {
                if (cands_[i].live && g_ops.pressed(g_ops.ctx, cands_[i].group, cands_[i].id)) {
                    cands_[i].live = false;
                }
            }
            if (idleFrames_ < 1000000) ++idleFrames_;
        } else if (idleFrames_ >= kNeedIdle) {
            phase_ = Phase::kHeld;
            heldMs_ = 0;
        }
    }

    if (phase_ == Phase::kHeld) {
        if (!active) {
            if (heldMs_ >= kMinHoldMs) return decide(ms, "released");
            phase_ = Phase::kArmed;  // a blip is not a press; wait for the next one
        } else {
            heldMs_ += dt;
            for (int i = 0; i < ncand_; ++i) {
                if (cands_[i].live && g_ops.pressed(g_ops.ctx, cands_[i].group, cands_[i].id)) {
                    ++cands_[i].hits;
                }
            }
        }
    }

    if (ms >= deadline_) {
        if (phase_ == Phase::kArmed && idleFrames_ < kNeedIdle) {
            phase_ = Phase::kOff;
            ncand_ = 0;
            autoRound_ = false;
            std::snprintf(why_, sizeof(why_), "%s: let go of it, then press it again",
                          labelOf(want_));
            return Verdict::kTimeout;
        }
        return decide(ms, "the round ended");
    }
    return Verdict::kWaiting;
}

Which Controls::nextAuto() const {
    // Two rounds each, then it stops: a build that does not answer for its pedals is not
    // going to start answering because LSW kept asking while the driver drove.
    for (int i = 0; i < 2; ++i) {
        const Which w = i == 0 ? kAccel : kBrake;
        if (!known(w) && !gaveUp_[w] && autoTries_[w] < 2) return w;
    }
    return kCount;
}

void Controls::autoStep(int ms, bool throttleIn, bool brakeIn) {
    if (probing()) {
        // A round the driver started on the bindings screen is theirs; the automatic pass
        // waits rather than feeding it the wrong pedal.
        if (!autoRound_) return;
        const Which w = want_;
        const Verdict v = step(ms, w == kBrake ? brakeIn : throttleIn);
        if (v == Verdict::kWaiting) return;
        if (w < kCount) ++autoTries_[w];
        autoWant_ = nextAuto();
        return;
    }
    autoWant_ = nextAuto();
    if (autoWant_ == kCount) return;
    // The round opens with the pedal as it is: the idle frames before a press are what tell a
    // control that belongs to the action from one that is simply always down.
    begin(autoWant_, ms, kAutoMs, true);
}

bool Controls::owns(Which w) const {
    if (!known(w)) return false;
    // The pin replaces the game's shifting outright, so those two are always LSW's. A pedal
    // belongs to LSW only once the self-test has proved a value can be put back into it:
    // keeping a driver out of their own accelerator is not a fallback, it is a broken car.
    return w == kShiftUp || w == kShiftDown ? true : ownsPedals_;
}

void Controls::manual(bool on) {
    if (!on) {
        release();
        return;
    }
    if (!g_ops.allow) {
        holding_ = false;
        held_ = 0;
        std::snprintf(why_, sizeof(why_), "this build cannot be told to ignore a control");
        return;
    }
    // The game lets a disable lapse each frame, so the hold is re-issued rather than set once,
    // and what is held is listed so releasing it cannot leave one behind.
    held_ = 0;
    for (int i = 0; i < static_cast<int>(kCount); ++i) {
        const Which w = static_cast<Which>(i);
        if (!owns(w)) continue;
        const Found& f = found_[w];
        g_ops.allow(g_ops.ctx, f.group, f.id, false);
        if (held_ < kCount * kGroupCount) {
            heldList_[held_].id = f.id;
            heldList_[held_].group = f.group;
            ++held_;
        }
    }
    holding_ = true;
}

void Controls::release() {
    if (!holding_) return;
    if (g_ops.allow) {
        for (int i = 0; i < held_; ++i) {
            g_ops.allow(g_ops.ctx, heldList_[i].group, heldList_[i].id, true);
        }
    }
    held_ = 0;
    holding_ = false;
}

void Controls::load(const cfg::Store& st, uint32_t stamp) {
    // An id from another build is a different game's number, and holding back the wrong action
    // is worse than holding back none, so the whole section is refused until this build has
    // been probed.
    const uint32_t built =
        static_cast<uint32_t>(std::strtoul(st.str(kSection, "build", "0"), nullptr, 0));
    if (built != stamp) {
        std::snprintf(why_, sizeof(why_),
                      "the cached controls were probed on build %u, not %u", built, stamp);
        return;
    }
    for (int i = 0; i < static_cast<int>(kCount); ++i) {
        const Which w = static_cast<Which>(i);
        const std::string key = keyOf(w);
        const uint32_t id =
            static_cast<uint32_t>(std::strtoul(st.str(kSection, key, ""), nullptr, 0));
        if (id == 0) continue;
        set(w, id, st.integer(kSection, key + "_group", 0),
            st.str(kSection, key + "_name", ""), false);
    }
    autoWant_ = nextAuto();  // whatever the file could not answer is still worth asking
}

void Controls::save(cfg::Store& st, uint32_t stamp) const {
    st.setInt(kSection, "build", static_cast<int>(stamp));
    for (int i = 0; i < static_cast<int>(kCount); ++i) {
        const Which w = static_cast<Which>(i);
        const std::string key = keyOf(w);
        if (!known(w)) {
            st.set(kSection, key, "");
            continue;
        }
        char hex[16];
        std::snprintf(hex, sizeof(hex), "0x%08X", found_[w].id);
        st.set(kSection, key, hex);
        st.setInt(kSection, key + "_group", found_[w].group);
        st.set(kSection, key + "_name", found_[w].name);
    }
}

// --- the game's action behind a bound pad button ---------------------------------------------------

namespace {

// The actions a bound pad button could carry in a vehicle, under the names RAGE gives them. Every entry
// is a guess at what this build calls it, and the guess is settled by observation rather than believed:
// a name only becomes an id once the game answers for it while the driver presses that button and
// nothing else, no other name moves with it, and two presses agree. A wrong name costs one call that
// returns false, and nothing is held back on a guess.
const char* const kPadPool[] = {
    "INPUT_HORN",
    "INPUT_VEH_NEXT_RADIO",
    "INPUT_VEH_PREV_RADIO",
    "INPUT_CINEMATIC_CAM",
    "INPUT_CINEMATIC_SHOT",
    "INPUT_LOOK_BEHIND",
    "INPUT_CHARACTER_WHEEL",
    "INPUT_COVER",
    "INPUT_SPRINT",
    "INPUT_JUMP",
    "INPUT_ATTACK",
    "INPUT_AIM",
    "INPUT_VEH_MOUSE_CONTROL_OVERRIDE",
    "INPUT_FRONTEND_PAUSE",
};
static_assert(sizeof(kPadPool) / sizeof(kPadPool[0]) == PadActions::kNameCount,
              "the pool in this file and the count in the header are one list");

}  // namespace

const char* PadActions::candidateName(int i) const {
    if (i < 0 || i >= kNameCount) return nullptr;
    return kPadPool[i];
}

int PadActions::slotOf(int bit) {
    for (int i = 0; i < input::kPadCount; ++i)
        if (input::kPadBits[i] == bit) return i;
    return -1;
}

bool PadActions::proved(int bit) const {
    const int s = slotOf(bit);
    return s >= 0 && slots_[s].agrees >= kNeedAgree;
}

int PadActions::provedCount() const {
    int n = 0;
    for (int i = 0; i < input::kPadCount; ++i)
        if (slots_[i].agrees >= kNeedAgree) ++n;
    return n;
}

int PadActions::barrenCount() const {
    int n = 0;
    for (int i = 0; i < input::kPadCount; ++i)
        if (slots_[i].barren) ++n;
    return n;
}

void PadActions::begin(int bit, int ms) {
    winBit_ = bit;
    winDown_ = false;
    ncand_ = 0;
    for (int i = 0; i < kNameCount; ++i) {
        const uint32_t id = hashKey(kPadPool[i]);
        for (int g = 0; g < kGroupCount && ncand_ < kNameCount * kGroupCount; ++g) {
            Cand& c = cands_[ncand_++];
            c.id = id;
            c.group = g;
            c.hits = 0;
            c.live = true;
            std::snprintf(c.name, sizeof(c.name), "%s", kPadPool[i]);
        }
    }
    winHeldMs_ = 0;
    winLastMs_ = ms;
    winDeadline_ = ms + kWindowMs;
    std::snprintf(why_, sizeof(why_), "watching what %s does in the game", input::padName(bit));
}

void PadActions::decide(const char* how, bool up) {
    const int bit = winBit_;
    const int s = slotOf(bit);
    // The button is up now, so anything still answering is not the button's. This is the whole of the
    // idle half of a pedal round: a window opened by a press has no frames before it to sample, so the
    // check is made on the frames after it instead, and a control that never lets go is dropped here.
    // A window closed while the button is still in hand has nothing to look at, and makes no check.
    if (up) {
        for (int i = 0; i < ncand_; ++i) {
            if (cands_[i].live && g_ops.pressed(g_ops.ctx, cands_[i].group, cands_[i].id))
                cands_[i].live = false;
        }
    }
    const Tally t = tallyOf(cands_, ncand_);
    Cand win;
    if (t.pick >= 0 && t.best >= kNeedHits && t.ids == 1) win = cands_[t.pick];
    ncand_ = 0;
    winBit_ = 0;
    winDown_ = false;
    if (s < 0) return;
    Slot& sl = slots_[s];

    if (win.id == 0) {
        // Nothing answered for the button. Whatever LSW took this button to be, the game has just
        // refused to confirm it, so the proof goes with it: a control is only held back while it is
        // still answering for the button, and a guess is not worth disabling an action over.
        sl.id = 0;
        sl.group = 0;
        sl.agrees = 0;
        sl.saidProved = false;
        sl.name[0] = 0;
        // That is the same verdict the key blocker reaches by another road - the game is acting on this
        // button by a path LSW has no lever on - and it is worth one line, once, rather than every press.
        if (++sl.empties >= kNeedAgree && !sl.barren) {
            sl.barren = true;
            // Two different controls answering for one button is not the same verdict as none of them
            // answering, and writing the second over the first would be a sentence LSW cannot stand behind.
            const bool dispute = t.ids > 1;
            std::snprintf(why_, sizeof(why_), "%s: %s - %s", input::padName(bit), how,
                          dispute ? "two different controls answered together, so LSW will not pick one"
                                  : "none of the names LSW tried answered");
            if (!sl.saidBarren) {
                sl.saidBarren = true;
                if (dispute) {
                    std::snprintf(note_, sizeof(note_),
                                  "LSW: %d different controls answered for %s together, so LSW will not "
                                  "pick one and the button keeps reaching the game",
                                  t.ids, input::padName(bit));
                } else {
                    std::snprintf(note_, sizeof(note_),
                                  "LSW: no game control answers for %s - %s, so the button keeps reaching "
                                  "the game by a path LSW has no lever on",
                                  input::padName(bit), how);
                }
                log(note_);
            }
        }
        return;
    }

    sl.empties = 0;
    sl.barren = false;
    if (sl.id == win.id) {
        ++sl.agrees;
    } else {
        sl.id = win.id;
        sl.group = win.group;
        sl.agrees = 1;
        sl.saidProved = false;
        std::snprintf(sl.name, sizeof(sl.name), "%s", win.name);
    }
    if (sl.agrees >= kNeedAgree && !sl.saidProved) {
        sl.saidProved = true;
        std::snprintf(note_, sizeof(note_),
                      "LSW: %s is the game's \"%s\" (0x%08X, group %d) - two presses agreed, so while "
                      "manual mode is on and the button is in LSW's hand the game is told to ignore it",
                      input::padName(bit), sl.name, sl.id, sl.group);
        log(note_);
    }
    std::snprintf(why_, sizeof(why_), "%s is control 0x%08X in group %d", input::padName(bit), sl.id,
                  sl.group);
}

uint16_t PadActions::step(const In& in) {
    if (!canAsk()) {
        winBit_ = 0;
        ncand_ = 0;
        return 0;
    }
    // The window opens on one bound button down and nothing else in hand. Two buttons at once is not
    // evidence about either, and a stick or a trigger in the same frame is the driver steering. The
    // caller says it is alone; the bits it hands over have to agree, because a watch that is wrong is
    // not worth disabling a game action over.
    if (winBit_ == 0 && in.learn && in.alone) {
        const uint16_t single = static_cast<uint16_t>(in.down & in.bound);
        if (single != 0 && (single & static_cast<uint16_t>(single - 1)) == 0 && single == in.down)
            begin(single, in.ms);
    }

    if (winBit_ != 0) {
        int dt = in.ms - winLastMs_;
        if (dt < 0) dt = 0;
        if (dt > 250) dt = 250;
        winLastMs_ = in.ms;
        const bool down = (in.down & static_cast<uint16_t>(winBit_)) != 0;
        if (down) {
            winDown_ = true;
            winHeldMs_ += dt;
            for (int i = 0; i < ncand_; ++i) {
                if (cands_[i].live && g_ops.pressed(g_ops.ctx, cands_[i].group, cands_[i].id))
                    ++cands_[i].hits;
            }
        } else if (winDown_) {
            if (winHeldMs_ >= kMinHoldMs) {
                decide("released", true);
            } else {
                // A blip is not a press, and the window goes with it rather than staying open on a button
                // the driver has already let go of. Left open it would own the watch until its deadline,
                // and nothing else could be learned while it did - which is exactly what happens the moment
                // the driver taps the manual-mode switch, because that switch is a bound button too and its
                // tap is a blip. The frames it answered for are thrown away with the clock.
                winBit_ = 0;
                winDown_ = false;
                winHeldMs_ = 0;
                ncand_ = 0;
            }
        }
        // A window that outlives the press is closed with what it has. The button may still be in hand,
        // and then the leak check has nothing to look at, so it is not made.
        if (winBit_ != 0 && in.ms >= winDeadline_) decide("the window ended", !down);
    }

    // The hold: only a control two presses have agreed on, only while manual mode is on, and only the
    // frames the driver has the button in hand and LSW has claimed it. The game lets a disable lapse on
    // its own, so this is re-issued every frame rather than set once - which is what makes "no button
    // left logically held" structural rather than promised. What is held is listed, so that when the
    // hold ends it can be given back exactly and once instead of guessed at.
    int held = 0;
    uint16_t out = 0;
    if (in.manual && g_ops.allow) {
        for (int i = 0; i < input::kPadCount; ++i) {
            const Slot& sl = slots_[i];
            if (sl.agrees < kNeedAgree) continue;
            const uint16_t bit = static_cast<uint16_t>(input::kPadBits[i]);
            if ((in.claim & bit) == 0) continue;
            if ((in.down & bit) == 0) continue;
            g_ops.allow(g_ops.ctx, sl.group, sl.id, false);
            if (held < input::kPadCount * kGroupCount) {
                heldList_[held].id = sl.id;
                heldList_[held].group = sl.group;
                ++held;
            }
            out = static_cast<uint16_t>(out | bit);
        }
    }
    // Nothing held this frame and something held last frame means the hold has ended: the button is up,
    // manual mode is off, or the caller stopped asking. Last frame's list is still intact, because the
    // loop above writes nothing at all when it holds nothing.
    if (held == 0 && held_ > 0 && g_ops.allow) {
        for (int i = 0; i < held_; ++i)
            g_ops.allow(g_ops.ctx, heldList_[i].group, heldList_[i].id, true);
    }
    held_ = held;
    holding_ = held > 0;
    return out;
}

void PadActions::release() {
    if (!holding_) return;
    if (g_ops.allow) {
        for (int i = 0; i < held_; ++i)
            g_ops.allow(g_ops.ctx, heldList_[i].group, heldList_[i].id, true);
    }
    held_ = 0;
    holding_ = false;
}

void PadActions::reset() {
    winBit_ = 0;
    winDown_ = false;
    ncand_ = 0;
    winHeldMs_ = 0;
    release();
    std::snprintf(why_, sizeof(why_), "the watch was stopped");
}

void PadActions::forget() {
    for (int i = 0; i < input::kPadCount; ++i) slots_[i] = Slot{};
    reset();
}

// --- the car the player is in --------------------------------------------------------------

uint32_t signatureOf(const gbx::Readings& g) {
    // FNV-1a over the numbers that describe a transmission: two cars of the same model give
    // the same signature, and a car with a different box gives another one.
    uint32_t h = 2166136261u;
    const auto mix = [&h](uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            h ^= (v >> (i * 8)) & 0xFFu;
            h *= 16777619u;
        }
    };
    mix(static_cast<uint32_t>(g.gearCount));
    mix(static_cast<uint32_t>(g.first + 1));
    mix(static_cast<uint32_t>(g.reverse + 1));
    const int n = g.ratioCount > sim::kMaxGears ? sim::kMaxGears : g.ratioCount;
    mix(static_cast<uint32_t>(n));
    for (int i = 0; i < n; ++i) {
        uint32_t bits = 0;
        std::memcpy(&bits, &g.ratio[i], sizeof(bits));
        mix(bits);
    }
    return h;
}

void Scene::reset() {
    const float keepGone = goneLimit, keepSettle = settleAfter;
    *this = Scene{};
    goneLimit = keepGone;
    settleAfter = keepSettle;
    std::snprintf(why_, sizeof(why_), "nothing has been read yet");
}

void Scene::adopt(Ent ent, const char* how) {
    car_ = ent;
    model_ = 0;
    speed_ = -1;
    if (g_ops.model) model_ = g_ops.model(g_ops.ctx, ent);
    if (g_ops.speed) speed_ = g_ops.speed(g_ops.ctx, ent);
    std::snprintf(why_, sizeof(why_), "the car is entity 0x%llX_%llX: %s",
                  static_cast<unsigned long long>(ent.a), static_cast<unsigned long long>(ent.b),
                  how);
    char text[192];
    std::snprintf(text, sizeof(text),
                  "LSW: the player's car is entity 0x%llX_%llX, model 0x%08X (%s)",
                  static_cast<unsigned long long>(ent.a), static_cast<unsigned long long>(ent.b),
                  model_, how);
    log(text);
}

Scene::Change Scene::step(float seconds, const Frame& f) {
    Change c;
    float dt = lastClock_ < 0 ? 0.0f : seconds - lastClock_;
    if (dt < 0) dt = 0;
    if (dt > 1.0f) dt = 1.0f;
    lastClock_ = seconds;

    // The ped is what a handle is proved against, so without one there is nothing to compare
    // against and the entity stays unknown. It is asked for until it appears: a script that
    // starts during a load runs before the player's object does.
    if (!ped_.any() && g_ops.ped) ped_ = g_ops.ped(g_ops.ctx);
    const bool canProve = g_ops.driver != nullptr && ped_.any();

    const bool seated = g_ops.sitting && ped_.any() ? g_ops.sitting(g_ops.ctx, ped_) : true;
    if (canProve && g_ops.lastVehicle) {
        const Ent v = g_ops.lastVehicle(g_ops.ctx);
        if (seated && v.any() && v != car_ && g_ops.driver(g_ops.ctx, v) == ped_) {
            c.switched = car_.any();
            if (c.switched) {
                sig_ = 0;
                gbx_ = 0;
                heldFor_ = 0;
                settled_ = false;
                gone_ = 0;
                ntries_ = 0;
                rot_ = 0;
            }
            adopt(v, c.switched ? "driver changed vehicles" : "named by the game");
        } else if (!car_.any() && v.any()) {
            std::snprintf(why_, sizeof(why_),
                          "the game's last vehicle is not one the player is driving");
        }
    }

    // Pointers offered from inside the gearbox are a deliberate question, asked one at a time
    // from search() while the verification screen is open - never a background poll.

    // Once the car is known the game answers for the driver's seat directly; until then the
    // caller's signal - that LSW is holding a gearbox that keeps updating - is what there is.
    //
    // The seat is a veto on both of them, never a claim of its own: it says someone is in a
    // vehicle, not which. A car left parked with its engine running keeps simulating its
    // gearbox, so the box going through the hook is exactly the signal that cannot tell getting
    // out from standing beside it, and a build that cannot answer for the seat (a null op, or no
    // ped yet) is believed as unknown rather than as a no.
    const bool in = seated && ((car_.any() && canProve)
                                   ? g_ops.driver(g_ops.ctx, car_) == ped_
                                   : f.riding);
    drivingNow_ = in;
    if (in && !inCar_) {
        inCar_ = true;
        gone_ = 0;
        c.entered = true;
    } else if (!in && inCar_) {
        gone_ += dt;
        if (gone_ >= goneLimit) {
            inCar_ = false;
            gone_ = 0;
            c.left = true;
            if (f.wrecked || (car_.any() && g_ops.dead && g_ops.dead(g_ops.ctx, car_))) {
                c.destroyed = true;
            }
            sig_ = 0;
            heldFor_ = 0;
            settled_ = false;
            car_ = {};
            model_ = 0;
            speed_ = -1;
            ntries_ = 0;
            rot_ = 0;
        }
    } else if (in) {
        gone_ = 0;
    }

    // The transmission: another gearbox, or the same pointer reading differently, is another
    // car as far as the profiles are concerned. Only while the player is in one - a box that is
    // still readable on the frame they get out must not leave a profile key behind for a car
    // that is no longer theirs, and nothing here is worth doing on a frame they are not in.
    if (!inCar_) {
        gbx_ = 0;
        sig_ = 0;
        heldFor_ = 0;
        settled_ = false;
    } else {
        const uint32_t sig = (!c.switched && f.g != nullptr && gbx::plausible(*f.g))
            ? signatureOf(*f.g) : 0;
        const bool boxMoved = !c.switched && f.gbx != 0 && gbx_ != 0 && f.gbx != gbx_;
        if (!c.switched && f.gbx != 0) gbx_ = f.gbx;
        if (sig != 0) {
            if (sig != sig_ || boxMoved) {
                if (sig_ != 0) c.switched = true;
                sig_ = sig;
                heldFor_ = 0;
                settled_ = false;
            }
            heldFor_ += dt;
            if (!settled_ && heldFor_ >= settleAfter) {
                settled_ = true;
                c.settled = true;
            }
        } else if (boxMoved) {
            sig_ = 0;
            heldFor_ = 0;
            settled_ = false;
        }
    }

    if (car_.any() && g_ops.speed) speed_ = g_ops.speed(g_ops.ctx, car_);
    return c;
}

bool Scene::search(float seconds, const Offered* offered, int n) {
    if (car_.any()) return true;
    if (!ped_.any() && g_ops.ped) ped_ = g_ops.ped(g_ops.ctx);
    if (!g_ops.driver || !ped_.any()) {
        std::snprintf(why_, sizeof(why_),
                      "this build cannot say who drives a car, so no handle can be proven");
        return false;
    }
    for (int i = 0; i < n && ntries_ < kMaxCandidates; ++i) {
        const Ent w{offered[i].a, offered[i].b};
        // Only pairs whose first cell is pointer-shaped are worth asking about, and only ones that
        // were read out of an object the hook has already seen run - never an address made up from
        // a pattern. The second cell goes along as read: a reference is two cells and the pair is
        // the thing being asked about, not either one of them.
        if (w.a < 0x10000 || (w.a & 7) != 0) continue;
        bool dup = false;
        for (int j = 0; j < ntries_; ++j) {
            if (tries_[j].ent == w) dup = true;
        }
        if (dup) continue;
        tries_[ntries_].ent = w;
        tries_[ntries_].seen = 0;
        tries_[ntries_].agreed = 0;
        ++ntries_;
    }
    if (ntries_ == 0) {
        std::snprintf(why_, sizeof(why_), "nothing pointer-shaped has been offered yet");
        return false;
    }
    // One question per frame: passing an address to a native is the only thing in this file
    // that could hurt, so the search crawls and stops the moment it has an answer.
    if (rot_ >= ntries_) rot_ = 0;
    Try& t = tries_[rot_];
    ++t.seen;
    if (g_ops.driver(g_ops.ctx, t.ent) == ped_) {
        if (++t.agreed >= kAgreeNeed) {
            adopt(t.ent, "offered on the verification screen");
            return true;
        }
    } else {
        t.agreed = 0;
    }
    ++rot_;
    std::snprintf(why_, sizeof(why_), "asked %d of %d pairs who drives them", rot_, ntries_);
    (void)seconds;
    return false;
}

// --- the engine ----------------------------------------------------------------------------

void Engine::reset() { *this = Engine{}; }

float Engine::engineHealth(Ent veh) const {
    if (!veh.any() || !g_ops.engineHealth) return -1;
    return g_ops.engineHealth(g_ops.ctx, veh);
}

Engine::Out Engine::step(float seconds, Ent veh, bool on, bool wantKill, bool wantCrank,
                        float crankAfter, const Knobs& k) {
    Out o;
    float dt = lastClock_ < 0 ? 0.0f : seconds - lastClock_;
    if (dt < 0) dt = 0;
    if (dt > 1.0f) dt = 1.0f;
    lastClock_ = seconds;

    if (!veh.any() || !g_ops.engineOn) {
        // No handle, or no call. The model still cuts the torque for the shift, which is the
        // closest thing to a stall this build can be given, and the note says which of the two
        // the driver is feeling.
        o.note = !veh.any() ? "no handle for the engine: torque cut only" : "no engine control";
        state_ = State::kRunning;
        since_ = 0;
        return o;
    }

    const auto ask = [&](bool run) { g_ops.engineOn(g_ops.ctx, veh, run, k.instant, k.last); };

    switch (state_) {
    case State::kRunning:
        since_ = 0;
        crankQueued_ = false;
        if (wantKill) {
            ask(false);
            state_ = State::kKilling;
            o.killed = true;
        }
        break;
    case State::kKilling:
        since_ += dt;
        if (wantCrank) crankQueued_ = true;  // asked for before the fall-through was visible
        if (on) {
            // The only evidence of a kill is the crankshaft slowing down, and a stopped engine at
            // idle takes a second to fall through whatever the reading happens to call running.
            // Claiming the game restarted it before that is over: this is the wait, not a hang.
            if (since_ > kKillSettle) {
                // The game turned it back on by itself, so a "stall" here is a torque cut
                // wearing a costume, and the HUD should stop claiming otherwise.
                state_ = State::kRunning;
                crankQueued_ = false;
                o.gameTookOver = true;
                o.note = "the game restarted the engine";
                break;
            }
            if (wantKill && since_ < 0.5f) ask(false);  // a call made too early can be dropped
        } else if (since_ >= 0.15f) {
            state_ = State::kStalled;
            ++killsHeld_;
            since_ = 0;
            o.stalled = true;
        }
        if (state_ == State::kKilling && since_ > 2.0f) {
            state_ = on ? State::kRunning : State::kStalled;
            since_ = 0;
            if (!on) ++killsHeld_;
        }
        break;
    case State::kStalled:
        since_ += dt;
        if (on) {
            state_ = State::kRunning;
            crankQueued_ = false;
            o.restarted = true;
            if (since_ < 0.5f) o.gameTookOver = true;
            break;
        }
        if ((wantCrank || crankQueued_) && since_ >= crankAfter) {
            ask(true);
            state_ = State::kCranking;
            crankQueued_ = false;
            since_ = 0;
            o.cranked = true;
        }
        break;
    case State::kCranking:
        since_ += dt;
        if (on) {
            state_ = State::kRunning;
            ++cranksHeld_;
            o.restarted = true;
            break;
        }
        if (since_ > crankAfter + 2.0f) {
            ++cranksFailed_;
            state_ = State::kStalled;
            since_ = 0;
            o.refused = true;
            o.note = "the engine will not catch";
        }
        break;
    }
    return o;
}

// --- the real calls --------------------------------------------------------------------------

void useRealNatives() {
#ifdef LSW_WITH_VH
    Ops o;
    o.ped = r_ped;
    o.lastVehicle = r_lastVehicle;
    o.driver = r_driver;
    // The seat, from the one native of its kind whose arguments are all named. IS_PED_IN_ANY_VEHICLE
    // takes three BOOLs nobody has documented, so it stays uncalled: LSW would rather miss a second
    // of the entry animation, which the exit hysteresis absorbs, than guess at a flag.
    o.sitting = r_sitting;
    o.model = r_model;
    o.speed = r_speed;
    o.dead = nullptr;  // IS_ENTITY_DEAD answers for peds; a wrecked car is read from its speed
    o.engineHealth = r_health;
    o.engineOn = r_engine;
    o.pressed = r_pressed;
    o.normal = r_normal;
    o.allow = r_allow;
    o.hashKey = r_hash;
    o.log = r_log;
    setOps(o);
#else
    setOps(Ops{});  // a host build asks nothing of a game that is not there
#endif
}

}  // namespace lsw::nat

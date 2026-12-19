// What the game actually exposes, as opposed to what a transmission mod would like it to.
//
// There is no transmission native here: natives.h has no gear, clutch or RPM call at all,
// which is why the gearbox is driven from inside its own update (lsw_bridge) instead. What
// the natives are good for is everything around it - which control id stands for the game's
// own pedal, whether the player is in a car at all, and killing and cranking the engine for
// a stall.
//
// None of it is assumed. The control ids are not in the SDK, so a name is hashed and only
// kept when the game answers for it under pressure; the entity a gearbox belongs to is not
// handed over either, so a pointer is only used once the game reads a model and a speed off
// it. Both searches refuse to guess, and every result is cached per build so the driver is
// only asked once.
//
// All of it runs on the script thread, which is the only place a native may be called. The
// calls come through the Ops table, so a host test can hand in a stand-in game and watch the
// whole thing decide, including the cases where it should decline.
#pragma once
#include <cstdint>

#include "lsw_cfg.h"
#include "lsw_gbx.h"

namespace lsw::nat {

// A script entity reference. The SDK's Entity is sixteen bytes - two cells, opaque, compared and
// handed back but never taken apart - so every handle in this file is a pair and no native sees
// half of one. Zero in both cells means the game said nothing.
struct Ent {
    uint64_t a = 0, b = 0;
    bool any() const { return a != 0 || b != 0; }
    bool operator==(const Ent& o) const { return a == o.a && b == o.b; }
    bool operator!=(const Ent& o) const { return !(*this == o); }
};

// RAGE's own string hash - the one GET_HASH_KEY answers with - computed here so the search
// works before a single native has been called. Upper-cased, then the usual accumulate and
// avalanche. `hashFromGame` compares it against the game's answer when there is a game.
uint32_t hashKey(const char* text);

// The game's own driving actions LSW needs a name for.
enum Which : uint8_t { kAccel, kBrake, kHandbrake, kShiftUp, kShiftDown, kCount };

const char* labelOf(Which w);      // "accelerator", for the screens
const char* hintOf(Which w);       // what to tell the driver to do
const char* keyOf(Which w);        // the settings-file key
// The names worth trying, in order. A build that calls the pedal something else simply
// times out, and the hand probe on the bindings screen takes over.
int candidateCount(Which w);
const char* candidateName(Which w, int i);
// The game keeps its actions in more than one input group and the SDK does not say which,
// so a candidate is a name and a group together.
constexpr int kGroupCount = 2;
// The settings-file section the found ids are cached in.
inline constexpr const char* kSection = "controls";
constexpr int kMaxCandidates = 16;

// The natives as data. A null function means the call is not available, which every use
// below treats as "unknown" rather than as an answer.
struct Ops {
    void* ctx = nullptr;
    // controls
    bool (*pressed)(void* ctx, int group, uint32_t id) = nullptr;
    float (*normal)(void* ctx, int group, uint32_t id) = nullptr;  // may be a raw 0..1, or nonsense
    void (*allow)(void* ctx, int group, uint32_t id, bool on) = nullptr;
    uint32_t (*hashKey)(void* ctx, const char* text) = nullptr;
    // the player and their car
    Ent (*ped)(void* ctx) = nullptr;       // GET_PLAYER_PED of the local player index
    Ent (*lastVehicle)(void* ctx) = nullptr;  // the car the game last had them in
    Ent (*driver)(void* ctx, Ent veh) = nullptr;  // GET_DRIVER_OF_VEHICLE
    // IS_PED_SITTING_IN_ANY_VEHICLE: one argument, so the only seat question this build asks.
    bool (*sitting)(void* ctx, Ent ped) = nullptr;
    uint32_t (*model)(void* ctx, Ent ent) = nullptr;
    float (*speed)(void* ctx, Ent ent) = nullptr;  // m/s, or below zero when it cannot say
    bool (*dead)(void* ctx, Ent ent) = nullptr;
    // the engine
    float (*engineHealth)(void* ctx, Ent veh) = nullptr;  // 0..1000, or below zero
    void (*engineOn)(void* ctx, Ent veh, bool on, int instant, int last) = nullptr;
    void (*log)(void* ctx, const char* text) = nullptr;
};

// Installed by the plugin at load; cleared again on unload so nothing reaches for a native
// after the script thread is gone.
void setOps(const Ops& ops);
const Ops& ops();
bool installed();

// The game's answer to the hash, when there is a game to ask. `agrees` reports whether the
// local and the game hash matched, which is the check on the algorithm above.
uint32_t hashFromGame(const char* text, bool& agrees);

// --- the game's own controls -------------------------------------------------------------

// Which control id stands for each action on this build, found by watching the game answer
// when the driver does the thing. Also the place that holds the game's actions back while
// manual mode is on, and gives them back afterwards.
class Controls {
public:
    struct Found {
        uint32_t id = 0;
        int group = 0;
        char name[48] = {0};
        bool fromGame = false;  // the id came from a probe, not from the settings file
        bool cached = false;    // restored for a build that was probed before
    };

    bool known(Which w) const { return found_[w].id != 0; }
    const Found& found(Which w) const { return found_[w]; }
    // From the file, or named by the driver on the bindings screen.
    void set(Which w, uint32_t id, int group, const char* name, bool fromGame);
    void forget(Which w);

    // 0..1 of what the game thinks the pedal is doing, or -1 when it cannot be read. The
    // analog native is only corroborated in the SDK, so an answer outside 0..1 retires it
    // and the boolean one stands.
    float pedal(Which w) const;
    bool down(Which w) const;

    enum class Verdict { kWaiting, kFound, kAmbiguous, kTimeout };
    // A round is one press of the action: released long enough to see that nothing else
    // answers, then held, then let go. `timeoutMs` bounds the whole thing.
    void arm(Which w, int ms, int timeoutMs = 8000);
    void cancel();
    bool probing() const { return phase_ != Phase::kOff; }
    Which probe() const { return want_; }
    // Feed one frame. `active` is the driver doing the action: from the raw device for the
    // hand probe, from the pedal the driver is pressing for the automatic one.
    Verdict step(int ms, bool active);
    const char* why() const { return why_; }

    // The pass that runs while driving, with no screen open: the accelerator first, then
    // the brake, one round each, then it stops rather than polling forever.
    void autoStep(int ms, bool throttleIn, bool brakeIn);
    bool autoDone() const { return autoWant_ == kCount; }

    // --- holding the game's actions back ---
    // LSW only suppresses what it replaces. Its own shifting is always ours while manual
    // mode is on; a pedal goes only when the self-test has proved the value can be put back
    // in, because a car that cannot accelerate is a worse failure than an automatic one.
    bool ownsPedals() const { return ownsPedals_; }
    void setOwnsPedals(bool owns) { ownsPedals_ = owns; }
    // The actions LSW stands in for, given what the self-test has proven.
    bool owns(Which w) const;
    void manual(bool on);  // applied every frame it holds, undone as a block
    void release();                // leaving a vehicle, opening a menu, unloading
    bool holding() const { return holding_; }
    // How many controls are held back right now, for the dashboard.
    int heldCount() const { return held_; }
    // The names probed but never answered for, so the bindings screen can say so.
    bool gaveUp(Which w) const { return gaveUp_[w]; }

    // The cache is only good for the build it was made on.
    void load(const cfg::Store&, uint32_t stamp);
    void save(cfg::Store&, uint32_t stamp) const;

private:
    enum class Phase : uint8_t { kOff, kArmed, kHeld };

    struct Cand {
        uint32_t id = 0;
        int group = 0;
        char name[40] = {0};
        int hits = 0;
        bool live = false;  // dropped when it answers while nothing is being pressed
    };

    void begin(Which w, int ms, int timeoutMs, bool fromAuto);
    Verdict decide(int ms, const char* how);
    Which nextAuto() const;

    Found found_[kCount];
    Cand cands_[kMaxCandidates];
    int ncand_ = 0;
    Phase phase_ = Phase::kOff;
    Which want_ = kCount;
    int deadline_ = 0;
    int idleFrames_ = 0;
    int heldMs_ = 0;
    int lastMs_ = 0;
    char why_[120] = {0};
    bool gaveUp_[kCount] = {false};
    // The automatic pass starts with the accelerator and stops when both pedals are settled,
    // so a driver who never opens the probe screen still gets the pedals found.
    Which autoWant_ = kAccel;
    int autoTries_[kCount] = {0};  // two rounds per action, then it is left alone
    bool autoRound_ = false;  // the running round belongs to the automatic pass
    bool ownsPedals_ = false;
    bool holding_ = false;
    int held_ = 0;
    struct Held { uint32_t id; int group; } heldList_[kCount * kGroupCount];
    // Whether the analog control read has ever answered sensibly.
    mutable int normalStrikes_ = 0;
};

// --- the game's action behind a bound pad button --------------------------------------------------
//
// A pad button reaches the game by a path no key blocker can take. The layer this mod runs under reads
// the pad itself and hands the game the button, and the ViceHook it ships on can only keep the d-pad,
// A and B, so a button the driver bound has nothing left to take - the log says so once per button and
// then stops, because repeating it every frame would be noise. What is left is the game's own action
// behind the button, and that action is named by a control id.
//
// An id is a hash of a name, and no published list of this build's names exists, so it is learned the
// way the pedals are learned: by watching which candidate the game answers for when the driver presses
// that button and nothing else. Nothing is held back on a guess. A name has to answer for enough frames
// to be more than a fluke, no other candidate may move with it, and two separate presses have to agree
// on the same id before LSW believes it.
//
// The hold lasts exactly the frames the driver has the button in hand and LSW has claimed it. The game
// lets a disable lapse on its own, so it is re-issued rather than set once: letting go, opening a
// screen, leaving the car and unloading each give the action back by simply stopping, and no button can
// be left logically held (§2, §4).
class PadActions {
public:
    static constexpr int kNameCount = 14;    // the pool LSW tries for a button
    static constexpr int kNeedHits = 3;      // frames a name has to answer for, to be more than a fluke
    static constexpr int kNeedAgree = 2;     // presses that have to name the same control
    static constexpr int kMinHoldMs = 120;   // a press shorter than this proved nothing
    static constexpr int kWindowMs = 900;    // a window that outlives the press is closed

    struct In {
        int ms = 0;
        uint16_t down = 0;    // the pad bits physically down this frame
        uint16_t claim = 0;   // the bits LSW is claiming, as the key blocker has them
        uint16_t bound = 0;   // the bits the driver has bound to anything at all
        bool alone = false;   // nothing else in hand: no other button, sticks centred, triggers settled
        bool learn = false;   // interception is on, so a press is worth watching
        bool manual = false;  // and manual mode is what makes a proved control LSW's to hold
    };

    // One frame on the script thread. Returns the bits whose control LSW is holding back.
    uint16_t step(const In& in);

    bool proved(int bit) const;
    int provedCount() const;
    int barrenCount() const;
    int heldCount() const { return held_; }
    const char* why() const { return why_; }
    // One line to say out loud, for the log: a control named, or a button given up on. Null once the
    // caller has read it, so a line is said once and not every frame.
    const char* note() const { return note_[0] ? note_ : nullptr; }
    void clearNote() { note_[0] = 0; }

    // Leaving a vehicle, opening a menu, unloading. The lapse makes this belt-and-braces rather than
    // the only way back, and it is still asked for so a held control cannot outlive its reason.
    void release();
    void reset();   // forgetting what is in flight, not what was proved: leaving a vehicle
    void forget();  // a different build: every id belongs to the game that was running there

    // The names the pool is drawn from, for the screens and the tests.
    int candidateCount() const { return kNameCount; }
    const char* candidateName(int i) const;

private:
    struct Cand {
        uint32_t id = 0;
        int group = 0;
        char name[40] = {0};
        int hits = 0;
        bool live = true;  // dropped when it answers while nothing is down
    };
    struct Slot {
        uint32_t id = 0;
        int group = 0;
        char name[40] = {0};
        int agrees = 0;    // presses that named this control
        int empties = 0;   // presses that named nothing
        bool barren = false;
        bool saidBarren = false;
        bool saidProved = false;
    };

    void begin(int bit, int ms);
    void decide(const char* how, bool up);
    static int slotOf(int bit);

    Slot slots_[input::kPadCount];  // one per pad bit, indexed by its position in kPadBits
    Cand cands_[kNameCount * kGroupCount];
    int ncand_ = 0;
    int winBit_ = 0;
    bool winDown_ = false;
    int winHeldMs_ = 0;
    int winLastMs_ = 0;
    int winDeadline_ = 0;
    char why_[140] = {0};
    char note_[192] = {0};
    bool holding_ = false;
    int held_ = 0;
    struct Held { uint32_t id; int group; } heldList_[input::kPadCount * kGroupCount];
};

// --- the car the player is in ------------------------------------------------------------

// Which car LSW is driving, and what just happened to it. The identity comes from the
// gearbox the hook already owns - how many indices it has, which one is first and which is
// reverse, and its ratios - because that is data the mod proves it can read, and the same
// model gives the same numbers every time it is spawned. No native turns a ped into the vehicle it
// is sitting in - the game will say whether someone is seated somewhere, not which car - so the
// entity handle, which a stall needs, is a separate and deliberate question: the driver offers the
// pairs of words that were seen inside the gearbox, and each one is only ever handed to a native
// that answers who it says is driving. A handle is accepted when the game names the player as that
// vehicle's driver.

// The profile key, from a gearbox read: stable per model, and no assumption about the game's
// object layout beyond the fields lsw_gbx has already proven.
uint32_t signatureOf(const gbx::Readings& g);

class Scene {
public:
    struct Frame {
        uintptr_t gbx = 0;                // the gearbox LSW holds, 0 while it holds none
        const gbx::Readings* g = nullptr;  // what the last update of it read
        // The player is in it: from the gearbox still updating, or, once a handle is
        // proven, from the game naming the player as that vehicle's driver. Either way the
        // game's own seat answer can overrule it, which is what makes getting out of a
        // parked car that still simulates count as getting out.
        bool riding = false;
        bool wrecked = false;  // and the caller thinks it will not move again
    };
    struct Change {
        bool entered = false;    // the player is driving something LSW holds
        bool left = false;       // they are not any more
        bool switched = false;   // a different car, or the same kind spawned afresh
        bool destroyed = false;  // the car they were in is gone
        bool settled = false;    // the new transmission has held long enough to save
    };

    void reset();

    // One frame on the script thread.
    Change step(float seconds, const Frame& f);

    uint32_t signature() const { return sig_; }
    bool driving() const { return inCar_; }
    bool drivingNow() const { return drivingNow_; }
    bool settled() const { return settled_; }
    // How long the present transmission has been held unchanged.
    float heldFor() const { return heldFor_; }

    // --- the entity handle, when the driver asks for it ---
    struct Offered {
        // A reference is two cells, so an offer is a pair read out of the gearbox, not one word.
        uint64_t a = 0, b = 0;
        uint32_t from = 0;    // the offset the pair came from, so the log can say where
    };
    // Each offer is tried against the game's own answer, never dereferenced here. Returns
    // true the frame a handle is accepted; the caller stops offering once it has.
    bool search(float seconds, const Offered* offered, int n);
    Ent handle() const { return car_; }
    uint32_t model() const { return model_; }  // 0 until the game answers for the handle
    float speed() const { return speed_; }      // m/s, below zero until it does
    bool proven() const { return car_.any(); }
    bool searching() const { return !proven() && ntries_ > 0; }
    const char* why() const { return why_; }
    int tried() const { return ntries_; }

    // A profile is worth saving once a gearbox has read the same for this long.
    float settleAfter = 1.0f;
    // How long the player has to be out of the car before it counts as an exit, so a reload
    // or a jump between seats is not mistaken for getting out.
    float goneLimit = 0.60f;

private:
    struct Try {
        Ent ent;
        int seen = 0;
        int agreed = 0;
    };
    void adopt(Ent ent, const char* how);
    int rot_ = 0;

    uint32_t sig_ = 0;
    uintptr_t gbx_ = 0;
    bool inCar_ = false;
    bool drivingNow_ = false;
    bool settled_ = false;
    float heldFor_ = 0;
    float gone_ = 0;
    float lastClock_ = -1;
    Ent ped_;
    Ent car_;
    uint32_t model_ = 0;
    float speed_ = -1;
    Try tries_[kMaxCandidates];
    int ntries_ = 0;
    char why_[120] = {0};
};

// --- the engine -------------------------------------------------------------------------

// §5's stall and its restart, through the only two calls the build has. The unnamed BOOLs
// after the toggle have no documented meaning, so they are settings rather than guesses, and
// whether any of it holds is decided by watching: LSW only promises a stall once one has
// actually stayed out.
class Engine {
public:
    struct Out {
        bool killed = false;      // LSW asked for the engine off this frame
        bool cranked = false;     // LSW asked for it back
        bool stalled = false;     // the engine is out and staying out
        bool restarted = false;   // it caught
        bool gameTookOver = false;  // the game turned it back on by itself
        bool refused = false;     // it will not catch at all
        const char* note = "";
    };

    void reset();

    // `on` is what the game says the engine is doing, read every frame; `wantKill` and
    // `wantCrank` come from the model's Command. `seconds` advances the crank delay.
    // The knobs are the two unnamed BOOLs of SET_VEHICLE_ENGINE_ON, left adjustable because
    // nobody has documented them.
    struct Knobs { int instant = 1; int last = 0; };
    Out step(float seconds, Ent veh, bool on, bool wantKill, bool wantCrank,
             float crankAfter, const Knobs& knobs = Knobs());

    bool stalled() const { return state_ == State::kStalled; }
    // Only true after a kill the game honoured, so the HUD and the spec's §13 checklist can
    // tell a real stall from a torque cut that looked like one.
    bool stallHolds() const { return killsHeld_ > 0; }
    bool restartHolds() const { return cranksHeld_ > 0; }
    float engineHealth(Ent veh) const;
    // The timings the watching learned, for the advanced screen.
    int killsHeld() const { return killsHeld_; }
    int cranksHeld() const { return cranksHeld_; }
    int cranksFailed() const { return cranksFailed_; }

private:
    enum class State : uint8_t { kRunning, kKilling, kStalled, kCranking };

    State state_ = State::kRunning;
    float since_ = 0;
    float lastClock_ = -1;
    // A restart the model asked for while the game had not yet admitted the engine was out. It is
    // held rather than dropped: the driver's pedal is already where the starter needs it.
    bool crankQueued_ = false;
    int killsHeld_ = 0;
    int cranksHeld_ = 0;
    int cranksFailed_ = 0;
};

// The plugin build binds the real natives through ViceHook. Host builds bind nothing, which
// leaves every question unanswered rather than answered wrongly.
void useRealNatives();

}  // namespace lsw::nat

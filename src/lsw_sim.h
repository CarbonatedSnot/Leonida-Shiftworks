// The driving model: clutch travel, gear choice, over-rev and stall decisions.
// Deliberately free of the game, the SDK and any memory reads - it takes numbers
// in and gives commands out, so it runs as a host unit test. The game bridge owns
// turning a Command into writes on the gearbox.
#pragma once
#include <cstdint>

namespace lsw::sim {

// What the driver asked for on this frame.
enum class Action : uint8_t {
    kNone,
    kUp,
    kDown,
    kGear,
    kNeutral,
    kReverse,
    kCancelNeutral,
    kRestart  // crank it after a stall
};

// What the HUD shows in the gear slot.
enum class Display : uint8_t { kDigit, kNeutral, kReverse, kOff };

constexpr int kMaxGears = 16;  // gear indices the model can hold (spec asks for 8)

// The transmission this vehicle actually has, read from the gearbox or supplied by
// a fallback profile. ratio[] is per gear index, reverse negative.
struct Gears {
    int count = 0;             // number of gear indices
    int first = 1;             // first forward index
    int reverse = -1;          // reverse index, -1 if the vehicle has none
    int top = 0;               // highest forward index
    float ratio[kMaxGears] = {0};
    bool fromGame = false;     // false -> a fallback profile, ratios may be guesses
};

// The index the box itself calls first gear.
//
// A car keeps index 0 for reverse and starts its gears at 1. A motorcycle has no reverse at all - the box
// reports -1 - and starts at index 0. Both readings are real data, and a zero is only ambiguous against a
// box that has already put reverse there. Getting it wrong is not cosmetic either: reading a bike's zero as
// "missing, assume 1" made LSW command the box's second gear as first and then believe a shift was still in
// progress for the rest of the ride - range held open, torque cut, revs falling away under full throttle,
// and nothing but a dumped clutch moving the bike.
inline int firstGear(const Gears& g) {
    if (g.first > 0) return g.first;
    if (g.first == 0) return g.reverse == 0 ? 1 : 0;   // reverse at 0 is the car layout, nothing else
    return g.reverse >= 0 ? g.reverse + 1 : 1;         // unreadable: fall back to a car
}

// The last thing the gearbox update told us, in the game's own units.
struct Snapshot {
    float throttle = 0;    // 0..1, the driver's right trigger as the game smooths it
    float idleRad = 0;     // engine idle speed, rad/s
    float topRad = 0;      // engine top speed, rad/s
    float engineRad = 0;   // engine speed now, rad/s
    int engaged = 0;       // gear index the gearbox is in
    int wanted = 0;        // gear index the gearbox is heading for
    bool shifting = false; // engaged != wanted
    bool valid = false;
};

struct Input {
    float clutch = 0;    // 0..1 pedal: 1 = fully disengaged
    float throttle = 0;  // 0..1
    float brake = 0;     // 0..1
    float speed = 0;     // m/s over ground
    bool inVehicle = false;
    // Sitting in the car while the gearbox is not answering. Section 8's whole design rests on these two
    // being different facts: a box that missed a sample is not a driver who got out, and treating it as one
    // threw away the gear, the answer and the plate in the middle of a ride.
    bool holding = false;
    bool manual = false;
    // The box has been shown to honour LSW's own clutch float, so the analog path is being used for its
    // torque. Decides whether the driver's pedal may also be pushed into the game's commanded clutch: on that
    // tier the float is already the pedal, and a forced press would turn a slipping clutch into an open one.
    bool analogTier = false;
    Action action = Action::kNone;
    int gear = 0;        // for Action::kGear
};

// Every knob §3-§5 asks for. One profile per vehicle, saved between sessions.
struct Config {
    // transmission
    int shiftDelayMs = 120;      // shortest gap between two accepted shifts
    bool sequentialOnly = false; // ignore direct gear selection
    int gearLimit = 8;           // never offer more gears than this
    bool allowReverse = true;
    bool allowNeutral = true;
    bool clutchlessShifts = false;
    float clutchNeeded = 0.55f; // how far in before the model will shift
    bool revMatch = true;       // wait for the revs to come into range
    float revMatchWindow = 0.14f;
    float overRevFactor = 1.15f; // refuse a downshift past this share of top
    // How long the gearbox is believed when it says it is mid-shift. A box left claiming it is shifting
    // forever is a box that has stopped, and every tap spent waiting for it is a tap the driver thinks
    // they threw away.
    float shiftPatience = 1.5f;
    // clutch
    float bitePoint = 0.30f;   // pedal travel before it starts to hold
    float biteRange = 0.34f;   // travel over which it goes from slipping to locked
    float sensitivity = 1.0f;  // shapes pedal travel into clutch position
    float engageRate = 1.7f;   // travel per second toward disengaged while held
    float releaseRate = 2.3f;  // travel per second back to engaged when let go
    bool clutchAssist = true;  // LSW works the clutch itself during a shift
    float assistDepth = 1.0f;  // how far the assist takes it
    bool grindClutchless = true;  // a shift made without the pedal grinds before it goes in
    float grindSeconds = 3.0f;    // how long the synchros argue for
    bool clutchAtStandstill = true;  // stopped means the pedal, before any gear will go in
    float standstillSpeed = 0.6f;    // m/s at or under which the car counts as stopped
    bool clutchDump = true;      // a pedal let go fast with the throttle down dumps the drivetrain
    float dumpPedal = 0.70f;     // how far in the pedal has to be for a release to count as a dump
    float dumpWindow = 0.30f;    // how fast it has to come back off
    float dumpThrottle = 0.60f;  // how much throttle a dump needs to be worth doing
    float dumpHold = 0.50f;      // how long the drivetrain stays open while the revs come up
    bool launchAssist = false;
    float launchAssistSpeed = 6.0f;  // m/s under which assist is active
    float launchSlipLimit = 0.30f;   // torque fraction rise while launching
    // engine
    bool stalling = true;
    float stallRpmFactor = 0.55f; // below this share of idle the engine cannot hold
    float stallGrip = 0.60f;      // torque fraction at which a starved engine dies
    float stallThrottle = 0.20f;
    bool restartAfterStall = true;
    float restartDelay = 0.9f;    // seconds before the starter will catch
    bool engineBraking = true;    // false: coast with the drivetrain unlocked
};

struct Command {
    bool pin = false;      // the bridge should hold these limits on the gearbox
    int low = 0;             // gearbox+0xdc while inside the update
    int high = 0;            // gearbox+0xd8
    int target = 0;          // gear index the driver wants
    float torque = 1.0f;     // 0..1: the clutch's grip, for the analog path
    bool cutTorque = false;  // zero the drivetrain this step
    bool analogClutch = false;
    Display display = Display::kOff;
    int displayGear = 0;
    bool stalled = false;  // the bridge should kill the engine
    bool restart = false;  // the bridge should bring it back
    const char* note = ""; // why a shift was refused, for the HUD
    float slip = 0;        // 0..1 how much the clutch is slipping, for the HUD
    float rpmShare = 0;    // engine speed as a share of top, for the HUD
    // A gear was asked for with the pedal on the floor: the synchros are being used as a clutch,
    // which takes seconds, costs torque, and is what wears an engine out.
    bool grinding = false;
    float grindShare = 0;  // 0..1 of the grind already paid
    // The pedal was let go fast with the throttle down: the drivetrain is being held open on purpose
    // while the revs come up against it. The gauge says so, because from outside it looks like a slip.
    bool dumping = false;
    // A gear was asked for, written into the box, and the box never arrived at it - not slowly, but
    // not at all. Before the transmission goes back to the game it is asked a question, because a box
    // can record an order it is not allowed to mesh: one that never started its own shift countdown, or
    // one meshing on the clutch it was told to press rather than the one it has. The bridge writes these
    // with the same order as the pin. -1 leaves F_SHIFT_TIMER alone.
    float shiftTimer = -1.0f;
    bool pressClutch = false;  // ask for F_CLUTCH_TARGET open as well
    // The box is being driven with the answer it already gave rather than with a question being tried.
    bool standing = false;
    // The pin is a per-update ask, not a standing hold: both limits sit on the gear the driver picked so the
    // update's own clamp forces it there, and the box's range comes back at the return. A live ride settled
    // it - an open window that merely allows a gear is not a shift the game makes; every change it ever
    // made under one was its own controller reaching its own choice.
    bool askPin = false;
    // Which question is being asked right now, for the log to say which one the box answered: 0 starts a
    // countdown, 1 ends a stalled one, 2 and 3 ask again with the clutch pressed, 4 means the box was
    // left alone. -1 when nothing is being asked.
    int ask = -1;
    // Whether the box answered the question that was being asked, for one frame.
    bool answered = false;
    // The failed request is cancelled; manual mode holds the actual gear until another gear press.
    bool unconfirmed = false;
};

// The gearbox we drive: which gear the driver has picked, how far the clutch is
// out, whether the engine is dying. One instance per player, stepped at frame rate.
class Sim {
public:
    // Feed one frame. dt is seconds; the snapshot and input are already in game units.
    Command step(float dt, const Gears& gears, const Snapshot& snap, const Input& in, const Config& cfg);

    void reset() { *this = Sim{}; }

    float clutchPosition() const { return clutch_; }
    float torqueFraction() const { return torque_; }
    int selected() const { return selected_; }
    bool neutral() const { return neutral_; }
    bool stalled() const { return stalled_; }
    bool active() const { return engagedManual_; }
    // A dump is being paid for: the drivetrain is being held open on purpose. The gauge says so, and a
    // test needs to be able to see it rather than infer it from the grip it happens to leave behind.
    bool dumping() const { return dumpHold_ > 0; }
    // A gear is being ground into: the shift is happening through the synchros, which is the only part of
    // a clutchless box this build can show, and it costs time rather than engine health.
    bool grinding() const { return grindGear_ >= 0; }
    bool unconfirmed() const { return unconfirmed_; }
    // Which question a box that will not mesh has been asked most recently, and which one it answered
    // last time: the second decides the order they are asked in from then on. For the log and the tests.
    int askRung() const { return askSlot_; }
    int askFirst() const { return prefer_; }
    // Whether the box has been found to answer one of those questions, in which case its writes go out
    // with every order from then on instead of waiting for a shift to look stuck. For the log and tests.
    bool standing() const { return standing_; }
    // The answer this box has given, or -1 while it has given none - the form a vehicle profile keeps.
    int answeredRung() const { return standing_ ? prefer_ : -1; }
    // In the seat with nothing in hand: the model is being kept rather than built. For the log and tests.
    bool holding() const { return held_; }
    // Start a ride on an answer found on an earlier one, so the first shift of a remembered box is asked
    // the way that transmission takes it instead of after two patiences. Refuses anything out of range, and
    // anything that would cover an answer this ride measured itself.
    void seedAnswer(int rung);

    // Test seams / bridge hints.
    void select(int gear) { selected_ = gear; }
    void setNeutral(bool n) { neutral_ = n; }

private:
    int clampGear(int g, const Gears& gears, const Config& cfg) const;
    float requiredRad(const Gears& gears, const Snapshot& snap, int g) const;
    void pinRange(const Gears& gears, const Snapshot& snap, int& low, int& high) const;
    void accept(int gear, const char* why);

    float clutch_ = 0;    // 0..1 how far the pedal is down, rate limited
    float torque_ = 1;    // how much the clutch is holding
    float speed_ = 0;     // m/s, kept for requiredRad
    float calib_ = 0;     // engine rad/s per (m/s x ratio), learned while locked up
    float dumpTimer_ = 0; // set when the grip jumped: a dumped clutch
    float assistTimer_ = 0;  // the clutch assist is working the pedal
    float launchGrip_ = 1;   // last grip, for the launch assist's rise cap
    int selected_ = 0;    // gear index the driver has
    int pendingGear_ = -1;  // a tap waiting for the box to be free
    float pendingAge_ = 0;
    bool neutral_ = false;
    bool stalled_ = false;
    bool engagedManual_ = false;
    float sinceShift_ = 0;
    float stallTimer_ = 0;
    int noteAge_ = 0;
    const char* note_ = "";
    int grindGear_ = -1;    // the gear being ground into, or -1
    float grindAge_ = 0;    // seconds of synchro already spent on it
    float lugTimer_ = 0;    // seconds the engine has been held stopped in gear
    float busyAge_ = 0;     // seconds the box has claimed it is mid-shift
    float rawInAge_ = 99;   // seconds since the pedal was last held well and truly in
    float dumpHold_ = 0;    // a dump is holding the drivetrain open
    float orderAge_ = 0;    // seconds the box has disagreed with the gear it was sent to
    float wantAge_ = 0;     // the same, ignoring the box's own claim that it is already shifting
    bool unconfirmed_ = false;
    int askSlot_ = -1;      // which of the four questions is being waited on, -1 when none is
    float askAge_ = 0;      // seconds it has been waiting for that one to work
    int prefer_ = 0;        // the question a box answered, asked first from then on
    bool standing_ = false;  // that answer is a standing arrangement, not a one-off experiment
    bool held_ = false;      // the last frame was spent in the seat with no box in hand
    // Reverse is meshed, the clutch is up, the gas is down and the car has not moved: how long that has been
    // true, and whether the driver has already been told about this attempt. See §9 - the game's backwards
    // motion comes from the brake, which is a control this layer can take away but cannot hand over.
    float revQuiet_ = 0;
    bool revTold_ = false;
};

// Helpers the bridge and the tests both use.
inline float rpmOf(float radPerSec) { return radPerSec * (60.0f / 6.28318530717958646430f); }
float torqueCapacity(const Config& cfg, float clutchPosition);

}  // namespace lsw::sim

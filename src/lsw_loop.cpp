// See lsw_loop.h. This is the order the mod does things in, and the only place that decides
// whether it is driving at all.
#include "lsw_loop.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "lsw_game.h"

namespace lsw::loop {
namespace {

constexpr float kMaxStep = 0.25f;   // the model's own ceiling: a hitched frame must not teleport
// Gearboxes on the ring worth looking at in one frame. A busy street puts thirty or more through the
// physics step, and the walk that reads them is in order, so a budget smaller than the traffic leaves the
// frame permanently behind and the driver's own box is sampled once a second instead of once a frame.
// Forty-eight is one sweep of the ring's worth of distinct candidates, and the work is arithmetic.
constexpr int kSights = 48;
constexpr int kDeep = 6;            // of those, how many get their ratio table read
constexpr int kOfferCap = 16;       // words offered to the handle search
constexpr float kPedalOn = 0.35f;   // far enough in to count as the driver asking for it
// How long the aimed gearbox may go without an update before LSW stops ordering it. It used to be four
// polls, and a poll is the script fiber's beat - 28 to 31 a second as this build measures it - so four of
// them was a fifth of a second, which is less than the gap between two physics steps whenever the two
// clocks drift. A gearbox that missed a frame or two was declared dead and the ride lost its aim.
constexpr float kGoneSeconds = 0.6f;
// And how long before a box that is not answering is treated as a car that has been unloaded rather than a
// hitch in the watching - short, because this only decides whether the wreck counts, not whether the ride ends.
constexpr float kWreckSeconds = 0.4f;
// How long a driver stays in a car whose gearbox has stopped being seen. Under this the ride keeps its gear,
// its answer and its seat; over it, the car is treated as one that went away and everything learned from it
// goes with it. Three seconds is a loaded street's worth of hitching, and short enough that a car really
// unloaded is not held onto.
constexpr float kLapseWait = 3.0f;
// The pad buttons the layer is able to keep from the game by themselves: the d-pad, A and B, which it
// reads as one group. X, Y, the shoulders, the sticks and the triggers are not in that group, and this
// build's ViceHook has no per-button export for them - but the layer this one runs under forwards most of
// those buttons to the game as keyboard, which a plugin can reach one key at a time. Which buttons it does
// forward, and as what, is what lsw::input::Synth watches for. One list here, so the frame's ask, the log
// line and the self-check all mean the same thing by it.
constexpr uint16_t kKeepablePad = input::kPadUp | input::kPadDown | input::kPadLeft |
                                  input::kPadRight | input::kPadA | input::kPadB;

// The keys a car is driven with. They are listed so the layer never blanks the keyboard while one of
// them is in hand: taking a frame of W away from a driver who is accelerating is a worse failure than
// letting one extra game action fire. A key the button in hand turns into this very frame is not a foot on a
// pedal, though - it is the press this frame is claiming - so it does not veto the blank. That is what makes
// a bound button's tap belong to LSW alone on a build with no per-key export, and the relief is taken from
// this frame's answer rather than from the learned pair, because the same key with its button up is the
// driver's own again and needs the veto back.
bool drivingKeys(const uint8_t* keys, const uint16_t* proved, int nProved) {
    static const uint8_t kDriven[] = {0x57, 0x41, 0x53, 0x44, 0x20, 0x10, 0x11, 0x0D,
                                      0x25, 0x26, 0x27, 0x28, 0x1B};
    for (uint8_t k : kDriven) {
        if (!keys[k]) continue;
        bool own = false;
        for (int i = 0; i < nProved; ++i)
            if (proved[i] == k) own = true;
        if (!own) return true;
    }
    return false;
}

// Whether a stick is where it is when nobody is touching it. A deflected one makes the layer's look keys
// eligible, so a press in that frame says nothing about what the button turns into.
bool centered(float v) { return v > -0.20f && v < 0.20f; }

// Likewise a trigger that is on its way somewhere. One that is being squeezed as a button is pressed brings
// a key of its own into the same frame - a keyboard-driven car's W, on a layer that sends the pedal that
// way - and a pair learned from that press would take the throttle. Steady is not the problem: a key
// already down makes the window refuse to open in the first place.
bool settled(float now, float was) { return now - was < 0.06f && was - now < 0.06f; }

// The keys the menu answers to, spelled out so a host build needs no Windows headers.
constexpr int kKeyUp = 0x26, kKeyDown = 0x28, kKeyLeft = 0x25, kKeyRight = 0x27;
constexpr int kKeyEnter = 0x0D, kKeyEsc = 0x1B, kKeyBack = 0x08;
constexpr int kKeyPrior = 0x21, kKeyNext = 0x22;

float pick(float a, float b) { return a > b ? a : b; }

// Whether the hook saw this gearbox during the poll being walked. The aim rule below needs it in words:
// "answering now" is a different fact from "was answering a moment ago", and only the first one is a box
// LSW may write to.
bool sighted(const bridge::Sighting* sg, int n, uintptr_t g) {
    for (int i = 0; i < n; ++i)
        if (sg[i].gbx == g) return true;
    return false;
}

}  // namespace

// --- the order a test can ask about on its own --------------------------------------------------

gbx::Order orderFor(const sim::Command& c, bool analogLive) {
    gbx::Order o;
    if (!c.pin) return o;  // nothing was asked of this update: leave the box to the game
    o.low = c.low;
    o.high = c.high;
    o.askPin = c.askPin;
    if (c.askPin) {
        // The closed window is the only gear-number this frame hands the box: the reference mod's shift
        // discipline. The game's own end-of-update clamp writes `wanted`, and its state-3/4 sequence is what
        // cuts torque and ramps the clutch to finish the change - so a wanted, a drive state or a clutch
        // float written over them mid-countdown is a restart of the shift, which is the four-second stall
        // the live log showed. The countdown kick and the pedal's press ride along unchanged: neither one
        // touches the fields the sequence runs on, and the boxes that need them are the boxes that never
        // start a countdown of their own.
        o.limitGear = c.high;
        o.shiftTimer = c.shiftTimer;
        o.clutchTarget = c.pressClutch ? 0.0f : -1.0f;
        return o;
    }
    o.wanted = c.target;
    // A box whose limiter sits under the range it is pinned to can be told the gear and still not be
    // allowed into it, so the limiter is opened to the top of the pin wherever the pin goes. It is part of
    // the same policy, not an extra: LSW has already decided which gears this box may be in.
    o.limitGear = c.high;
    o.shiftTimer = c.shiftTimer;
    o.clutchTarget = c.pressClutch ? 0.0f : -1.0f;
    if (c.stalled || c.cutTorque) {
        // State 3 for one update: the engine revs and nothing reaches the wheels. This is the
        // game's own in-shift state, not something LSW invented.
        o.mode = gbx::Mode::kCut;
        o.torque = 0;
    } else if (c.torque >= 0.999f) {
        // The clutch is holding, so only the gears are ours and the game keeps its torque path.
        o.mode = gbx::Mode::kNone;
    } else if (c.analogClutch && analogLive) {
        o.mode = gbx::Mode::kAnalog;
        o.torque = c.torque;
    } else {
        // Slip is wanted but the analog field is not ours to use, so the drivetrain is joined or
        // open for this update, decided by the same number through the flag.
        o.mode = gbx::Mode::kBinary;
        o.torque = c.torque;
    }
    return o;
}

// --- starting and stopping -----------------------------------------------------------------------

bool Loop::start(char* why, int cap) {
    char reason[160] = "";
    // Already hooked is not a refusal: the caller may have put the detour in itself, which is how
    // a host test runs the frame against the fake update in tests/fake_game.h.
    if (!bridge::info().installed && !bridge::install(reason, static_cast<int>(sizeof reason))) {
        if (why && cap > 0) std::snprintf(why, cap, "%s", reason);
        return false;
    }
    started_ = true;
    controls_.load(store_, bridge::info().peTimestamp);
    // A bound pad button's game key belongs to the layer that was running when it was seen: another one's
    // bindings file sends the button somewhere else, and taking the wrong key is worse than taking none.
    cfg::readPadKeys(store_, synth_, bridge::info().peTimestamp);
    synthTally_ = -1;
    padTally_ = -1;
    menu_.setTheme(ui::themeFor(set_.hud));
    hookMenu();
    if (sinks_.log) {
        int known = 0;
        for (int i = 0; i < static_cast<int>(nat::kCount); ++i) {
            if (controls_.known(static_cast<nat::Which>(i))) ++known;
        }
        char line[192];
        std::snprintf(line, sizeof line,
                      "LSW: the gearbox update is hooked; %d of %d game controls were named before.",
                      known, static_cast<int>(nat::kCount));
        sinks_.log(sinks_.ctx, line);
    }
    if (why && cap > 0) why[0] = 0;
    return true;
}

void Loop::stop() {
    controls_.release();
    controls_.cancel();
    map_.reset();
    synth_.reset();
    pads_.reset();  // and the game's action behind a bound button, so nothing is left disabled on unload
    bridge::silence();
    bridge::uninstall();
    saveNow();
    started_ = false;
}

// --- one frame -----------------------------------------------------------------------------------

void Loop::frame(const In& in) {
    if (!started_) return;
    float dt = in.seconds;
    if (dt <= 0) dt = 0.001f;
    if (dt > kMaxStep) dt = kMaxStep;
    clock_ += dt;
    nowMs_ = in.ms;

    // 1. What the driver is doing.
    const int forced = set_.device ? set_.device - 1 : -1;
    lastIo_ = map_.poll(in.ms, in.pad, in.keys, forced);
    const input::Map::Out& io = lastIo_;

    // 2. The overlay goes first, so a press on a screen is not also a shift.
    const ui::Keys nav = navOf(in);
    if (io.menu) menu_.toggle();
    if (io.hud) toggleHud();
    // §2's activation switch. The map latches a toggle binding, so the frame watches it change
    // rather than the button, and the same switch is reachable from the dashboard without the
    // driver's switch press being counted twice.
    if (io.manual != lastManual_) toggleManual();
    lastManual_ = io.manual;
    fillLive(snap_, lastCmd_);
    const bool wantsInput = menu_.step(dt, nav, in.pad, in.keys, live_);
    const bool menuOpen = menu_.open();

    // 3. Which gearbox, and what the last update of it was handed.
    bridge::tick();
    watchBox();
    bridge::sampleDemand(accelDemand(io, in.pad.present), clock_);
    const uintptr_t aimed = bridge::aimed();

    gbx::Readings fresh;
    const bool read = aimed != 0 && bridge::latest(fresh, snap_);
    if (read) {
        // The detour's snapshot has no ratio table in it - following a pointer on the physics thread
        // is how a mod crashes - so the table comes over from the script thread, through the same
        // guarded read the finder uses. Once per gearbox rather than once per frame.
        if (aimed != deepBox_ || fresh.gearCount != deepGearCount_) {
            deepBox_ = aimed;
            deepGearCount_ = fresh.gearCount;
            deepN_ = 0;
            gbx::Readings deep;
            if (bridge::readOf(aimed, deep) && deep.ratioCount > 0) {
                for (int i = 0; i < deep.ratioCount && i < static_cast<int>(sim::kMaxGears); ++i)
                    deepRatio_[i] = deep.ratio[i];
                deepN_ = deep.ratioCount;
            }
        }
        for (int i = 0; i < deepN_ && i < static_cast<int>(sim::kMaxGears); ++i)
            fresh.ratio[i] = deepRatio_[i];
        fresh.ratioCount = deepN_;
        last_ = fresh;
        if (gbx::plausible(fresh)) boxSeen_ = true;
    } else {
        snap_.valid = false;
    }

    // The bridge counts silence in polls; the ride needs it in seconds, because a poll is this fiber's beat -
    // 28 to 31 a second as this build measures it, so four of them is a fifth of one and less than the gap
    // between two physics steps. A frame in which the count grew is a frame the aimed box did not answer; one
    // in which it held still is a frame it did. That a new aim starts from nothing is the bridge's rule rather
    // than one repeated here: aim() puts the polls it counts against back to the frame it was called on.
    if (aimed == 0) {
        silentSec_ = 0;
        silentGap_ = 0;
    } else {
        const int gap = bridge::sinceSeen();
        if (gap > silentGap_) silentSec_ += dt;
        else silentSec_ = 0;
        silentGap_ = gap;
    }

    nat::Scene::Frame f;
    f.gbx = aimed;
    f.g = read ? &last_ : nullptr;
    // On a build with no handle to check the seat against, the box answering is what the scene is told, and a
    // box LSW stepped back from would be reported as the driver getting out. That is the layer's own lapse
    // coming back to it as a different fact, and the ride would be wiped by the code below for leaving.
    f.riding = read || (dropped_ != 0 && clock_ - droppedAt_ < kLapseWait);
    // A box that has stopped answering while the seat is still answered for is a car being unloaded, not a
    // driver who stepped out, which is the difference between forgetting a profile and saving it.
    f.wrecked = aimed != 0 && silentSec_ >= kWreckSeconds;
    const nat::Scene::Change ch = scene_.step(clock_, f);

    if (ch.left) {
        // Out of the car: nothing may stay held back, and no latch may carry across.
        setManual(false);
        controls_.release();
        controls_.cancel();
        map_.reset();
        synth_.reset();  // a press carried across getting out is not evidence about a key
        pads_.reset();   // nor about a game action: the watch stops with the ride, the proof does not
        bridge::silence();
        sim_.reset();
        engine_.reset();
        seedTried_ = false;  // the next time this box is sat in, its profile is worth reading again
        rideBox_ = 0;        // and the box this ride drove is not the next one's evidence
        carAt_ = 0;
    }
    if (ch.entered || ch.switched) {
        carAt_ = clock_;
        // A new ride is a new count: lapses belong to a box, and the number on the quiet line is only worth
        // reading if it cannot carry over from a car the driver is no longer in.
        dropped_ = 0;
        droppedAt_ = 0;
        lapses_ = 0;
        rideBox_ = 0;
    }
    if (ch.left || ch.switched || ch.destroyed) {
        sim_.reset();
        finder_.reset();
        bridge::sampleDemand(-1.0f, clock_);
        bridge::silence();
        bridge::aim(0);
        dropped_ = 0;
        droppedAt_ = 0;
        rideBox_ = 0;
        silentSec_ = 0;
        silentGap_ = 0;
        snap_.valid = false;
        controls_.release();
        gears_ = sim::Gears();
        sig_ = 0;
        boxSeen_ = false;
        analogLive_ = false;
        analogDead_ = false;
        keptAt0_ = overAt0_ = 0;
        probeAt_ = -1.0f;
        probeNotes_ = 0;
        backAt_ = -1.0f;
        noffers_ = 0;
        deepBox_ = 0;
        last_ = gbx::Readings();
        engine_.reset();
        source_[0] = 0;
        seedTried_ = false;
    }
    if (ch.settled) saveBox();

    // 4. The transmission this car has.
    chooseGears();
    // The way this model's box was made to shift last time it was ridden, put back before the first order of
    // this ride goes out. After chooseGears, which is where a box found to be a different transmission resets
    // the model - and an answer seeded before that reset would be wiped with it.
    seedFromProfile();
    collectOffers();

    // 5. The model. The pedals keep working with a screen open - the game is still being handed
    // the trigger - but a shift is not what a menu press means, so the actions stop there.
    const bool driving = scene_.drivingNow() && aimed != 0 && bridge::aimed() == aimed &&
                         read && snap_.valid;
    drivingNow_ = driving;
    sim::Input si;
    si.clutch = io.clutch;
    // The game's own reading of a pedal is the honest number for the model; LSW's binding is what a
    // driver has when the game cannot answer, or when they are driving from the keyboard side.
    si.throttle = pick(gamePedal(nat::kAccel, 0.0f), io.throttle);
    si.brake = pick(gamePedal(nat::kBrake, 0.0f), io.brake);
    si.speed = scene_.proven() ? scene_.speed() : -1.0f;
    si.inVehicle = driving;
    // Seated with nothing in hand: the box went quiet, the driver did not get out. The model keeps the car
    // through it - gear, answer, verdict - and the bridge is asked for nothing until the aim comes back.
    si.holding = manual_ && scene_.driving() && !driving;
    si.manual = manual_ && driving;
    si.analogTier = analogAsking();
    si.action = menuOpen ? sim::Action::kNone : io.action;
    if (io.action == sim::Action::kGear) {
        // A binding counts forward gears; the gearbox indexes them, and the two differ on a car that
        // keeps index 0 for reverse and on a motorcycle that starts its gears there.
        const int first = sim::firstGear(gears_);
        si.gear = first + io.gear - 1;
    }
    const sim::Command cmd = sim_.step(dt, gears_, snap_, si, set_.sim);
    lastCmd_ = cmd;

    // 6. The order for the next update, or nothing at all.
    if (si.manual && cmd.pin) {
        // Held, not borrowed for one update: the game's own gearbox logic runs between steps, and a limit
        // handed back at the end of an update is an invitation it takes. The standing pin is held for that
        // reason. The ask is the deliberate exception, marked on the order itself: its closed window lives
        // inside the update and the box's own range comes back at the return, because a gearbox shifts for
        // a window it is about to lose and not for one it is left holding. Off again, the box's own numbers
        // go back before anything else can be decided.
        bridge::holdLimits(true);
        bridge::issue(orderFor(cmd, analogAsking()), true);
    } else {
        bridge::holdLimits(false);
        bridge::silence();
    }
    // 6b. A line every few seconds while manual mode is meant to be driving the box, so "it still
    // shifts by itself" is answered from the log rather than from what the driver thought they saw. It
    // carries the revs, the throttle and the grip as well, because "the car bogs down" is only
    // distinguishable from "the gearbox is jammed" or "the clutch is open" by seeing all three at once,
    // and the driver is not able to read them off a paused physics step.
    if (si.manual && cmd.pin) {
        beat_ += dt;
        if (beat_ >= 4.0f) {
            beat_ = 0;
            const bridge::Info& hb = bridge::info();
            const char* state = "settled";
            if (cmd.dumping) state = "dumping";
            else if (cmd.grinding) state = "grinding";
            else if (hb.endEngaged != hb.endWanted) state = "mid-shift";
            char text[720];
            std::snprintf(text, sizeof text,
                          "LSW: holding the box 0x%llX - asked for %d, at the end of the last update it was in "
                          "%d wanting %d, allowed %d..%d, limiter %d, the game left drive state %d cut %d clutch "
                          "%.2f, rpm %.0f (redline %.0f), throttle %.2f, "
                          "grip %.0f%%, pedal %.0f%%, %s, limits kept %d / moved by the game %d, "
                          "gate kept %d / rewritten %d, clutch pressed %d / lifted %d, %llu updates",
                          static_cast<unsigned long long>(aimed), cmd.target, hb.endEngaged, hb.endWanted,
                          hb.endLow, hb.endHigh, hb.endLimit, hb.endState,
                          static_cast<int>(hb.endNoTorque), hb.endClutch,
                          sim::rpmOf(hb.endEngine), sim::rpmOf(snap_.topRad), si.throttle,
                          sim_.torqueFraction() * 100.0f, sim_.clutchPosition() * 100.0f, state, hb.pinKept,
                          hb.pinFought, hb.gateKept, hb.gateFought, hb.presses, hb.lifts, hb.updates);
            if (sinks_.log) sinks_.log(sinks_.ctx, text);
        }
    } else {
        beat_ = 0;
    }
    // 6c. Whether the pedal opens the drivetrain, measured off the car. The counters above answer "was the
    // field left alone" and nothing more: a gate the game drives from and a gate it never reads are both gates
    // it does not rewrite, which is exactly the gap between "the log says it worked" and the driver's "I pull
    // the clutch in and the car still goes". So hold the foot on the floor with the throttle open for a third
    // of a second and read what the car did - against what the same car was doing on the same throttle a
    // moment earlier, because a car coasting to a light loses speed with the clutch up too and that is not a
    // clutch working. Three witnesses, and any one of them is enough: the pull stopped, the revs came up off
    // the road, or the engine ran ahead of the wheels by more than the model can account for. Three verdicts a
    // ride, because the driver is the one who has to say whether the line matches what they felt.
    {
        const float rpmNow = sim::rpmOf(bridge::info().endEngine);
        // A rolling sample of the speed from one stretch ago, kept whether or not a probe is running: the
        // comparison has to be already there when the foot goes down, not measured after it.
        if (si.speed > 0.0f && (backAt_ < 0.0f || clock_ - backAt_ >= 0.35f)) {
            backSpeed_ = si.speed;
            backAt_ = clock_;
        }
        // The driver's own foot, not the assist's: a shift the mod is making on the driver's behalf presses the
        // same pedal and would otherwise be reported as a clutch test nobody asked for.
        const bool footDown = si.manual && cmd.pin && sim_.clutchPosition() >= 0.9f &&
                              sim_.torqueFraction() <= 0.12f && si.throttle >= 0.5f && si.speed > 2.0f;
        if (footDown && probeAt_ < 0.0f && probeNotes_ < 3) {
            probeAt_ = clock_;
            probeRpm_ = rpmNow;
            probeSpeed_ = si.speed;
            probePull_ = si.speed - backSpeed_;  // what the same throttle was doing to the car before the press
            probeSlip_ = 0.0f;
        } else if (footDown && probeAt_ >= 0.0f) {
            if (cmd.slip > probeSlip_) probeSlip_ = cmd.slip;
            if (clock_ - probeAt_ >= 0.35f) {
                const float span = clock_ - probeAt_;
                const float after = si.speed - probeSpeed_;
                const bool stoppedPulling = after < probePull_ - 0.3f;
                const bool rose = rpmNow - probeRpm_ > std::fmax(probeRpm_ * 0.05f, 150.0f);
                // The slip number is printed and not judged: it is LSW's own model of the gap between the revs
                // and the gear the box is in, which is one of the two things under test. A build that drives
                // through the gate reports it as the sim's revs outrunning a road speed the game is ignoring,
                // and said yes to a pedal that did nothing in the rig.
                const bridge::Info& pb = bridge::info();
                char text[340];
                std::snprintf(text, sizeof text,
                              "LSW: pedal down with %.0f%% throttle for %.2fs - revs %.0f to %.0f rpm, speed "
                              "%+.1f m/s against the %+.1f m/s the same throttle was worth before the press, "
                              "engine %.0f%% of the dial ahead of the wheels: the drivetrain %s (gate left "
                              "alone %d / rewritten %d).",
                              si.throttle * 100.0f, span, probeRpm_, rpmNow, after, probePull_,
                              probeSlip_ * 100.0f,
                              stoppedPulling || rose ? "opened" : "is still being driven by the wheels",
                              pb.gateKept, pb.gateFought);
                if (sinks_.log) sinks_.log(sinks_.ctx, text);
                probeAt_ = -1.0f;
                ++probeNotes_;
            }
        } else {
            probeAt_ = -1.0f;  // the foot came up, or the throttle closed: nothing to conclude from the gap
        }
    }
    // 6d. The other half of the same question, and the one this build was missing. The heartbeat above only
    // runs while a box is pinned, so a ride where manual mode came on and nothing was ever aimed at wrote no
    // line at all for three minutes, and "it froze" cannot be told from "it is still looking" afterwards. It
    // covers both ways of having nothing in hand, because the driver is in the same seat either way: a search
    // that has not decided yet, and a box this ride had that stopped answering. Say what the search is short
    // of, and which measurement it is short of: a score that climbs between two of these lines is a wait and
    // one that does not is a dead end, but neither of those says whether the pedal is still being sampled,
    // the driver has not lifted off yet, or the revs can never add anything to this car.
    if (manual_ && scene_.driving() && !driving) {
        waitBeat_ += dt;
        if (waitBeat_ >= 8.0f) {
            waitBeat_ = 0;
            find::Evidence best[2];
            const int nBest = finder_.rank(best, 2);
            const bridge::Info& wb = bridge::info();
            char gate[160], text[512];
            find::slowGate(best[0], nBest > 1 ? best[1].score : 0.0f, gate, sizeof gate);
            std::snprintf(text, sizeof text,
                          "LSW: manual mode is on with no gearbox in hand - %d candidates, best score %.0f "
                          "(needs %.0f and a %.0f lead), waiting on %s; pedal %s over %d samples off by %.2f, "
                          "the foot moved %.2f, revs spread %.2f over %d samples, %llu updates, %d lapses%s",
                          finder_.counted(), nBest > 0 ? best[0].score : 0.0f,
                          static_cast<double>(find::kNeedScore), static_cast<double>(find::kNeedMargin), gate,
                          best[0].pedalProven ? "proved" : "not proved", best[0].throttleSamples,
                          static_cast<double>(best[0].throttleError), static_cast<double>(best[0].demandSeen),
                          static_cast<double>(best[0].kSpread), best[0].kSamples, wb.updates, lapses_,
                          dropped_ != 0 ? ", standing by on the box this ride had" : "");
            if (sinks_.log) sinks_.log(sinks_.ctx, text);
        }
    } else {
        waitBeat_ = 0;
    }
    // 6e. A shift the driver asked for and did not get. The gauge shows the reason for a moment, which is
    // the right amount of noise while driving and no help at all afterwards: this is the line that turns
    // "sometimes it doesn't let me downshift" into a refused reason with a time on it.
    if (cmd.note && cmd.note[0] && std::strcmp(cmd.note, lastShiftNote_) != 0) {
        std::snprintf(lastShiftNote_, sizeof lastShiftNote_, "%s", cmd.note);
        char text[200];
        std::snprintf(text, sizeof text,
                      "LSW: %s - %s %d, in %d wanting %d, allowed %d..%d, %.0f rpm, throttle %.2f, "
                      "grip %.0f%%, %.1f m/s",
                      cmd.note, cmd.unconfirmed ? "holding" : "asked", cmd.target,
                      bridge::info().endEngaged, bridge::info().endWanted,
                      bridge::info().endLow, bridge::info().endHigh, sim::rpmOf(snap_.engineRad),
                      si.throttle, sim_.torqueFraction() * 100.0f, si.speed);
        if (sinks_.log) sinks_.log(sinks_.ctx, text);
    } else if (!cmd.note || !cmd.note[0]) {
        lastShiftNote_[0] = 0;
    }
    // The full gear map distinguishes a misread index from a box that ignores requests.
    if (cmd.unconfirmed && !unconfLogged_) {
        unconfLogged_ = true;
        char text[400];
        std::snprintf(text, sizeof text,
                      "LSW: this gearbox will not take the gear it is sent; manual mode is holding its actual gear - "
                      "asked about its shift countdown and its clutch - "
                      "map %d..%d of %d, reverse %d, box says first %d, holding %d, it is in %d wanting %d, "
                      "held %d..%d, limiter %d, the game's own %d, ratios",
                      sim::firstGear(gears_), gears_.top, gears_.count, gears_.reverse, gears_.first,
                      cmd.target, bridge::info().endEngaged, bridge::info().endWanted,
                      bridge::info().endLow, bridge::info().endHigh, bridge::info().endLimit,
                      bridge::info().entryLimit);
        int used = (int)std::strlen(text);
        for (int i = 0; i < sim::kMaxGears && i < gears_.count; ++i) {
            if (used < 0 || used >= (int)sizeof text - 10) break;
            used += std::snprintf(text + used, sizeof text - used, " %d:%.2f", i, gears_.ratio[i]);
        }
        if (sinks_.log) sinks_.log(sinks_.ctx, text);
    } else if (!cmd.unconfirmed) {
        unconfLogged_ = false;
    }

    // 6f. The other answer to the same question: a box that does take the gear once one of the four is
    // written. Worth a line of its own per vehicle, because it is the only proof this build has that the
    // countdown and the clutch target are fields the game's own shift machinery reads - and it is written to
    // the profile the frame it lands, so the next time this model is driven that rung is the one it is asked
    // first and the answer never has to be found out twice in one gearbox's life.
    if (cmd.answered && unblockLogged_ != cmd.ask) {
        unblockLogged_ = cmd.ask;
        keepBox();
        static const char* const kRung[] = {
            "it was started a shift countdown it had never begun",
            "a stalled shift countdown was ended",
            "it was started a countdown with its clutch pressed in the game's own field",
            "a countdown was ended with its clutch pressed in the game's own field"};
        char text[224];
        std::snprintf(text, sizeof text, "LSW: this gearbox takes the gear it is sent once %s - asked %d, "
                                        "now in %d, held %d..%d, limiter %d, the game's own %d",
                      cmd.ask >= 0 && cmd.ask < 4 ? kRung[cmd.ask] : "the order changed",
                      cmd.target, bridge::info().endEngaged, bridge::info().endLow,
                      bridge::info().endHigh, bridge::info().endLimit, bridge::info().entryLimit);
        if (sinks_.log) sinks_.log(sinks_.ctx, text);
    }

    // 7. The engine. Nothing in the SDK says whether it is running, so what the gearbox update is
    // handed for the crankshaft is the only evidence: a stalled engine falls away and a catching
    // one comes back up.
    if (snap_.valid && snap_.idleRad > 0) {
        engineOn_ = snap_.engineRad > pick(snap_.idleRad * 0.35f, 3.0f);
    }
    nat::Engine::Out eo;
    if (scene_.proven()) {
        nat::Engine::Knobs knobs;
        knobs.instant = set_.killInstant;
        knobs.last = set_.killLast;
        eo = engine_.step(clock_, scene_.handle(), engineOn_, cmd.stalled,
                          io.restart || cmd.restart, set_.sim.restartDelay, knobs);
    } else {
        engine_.reset();
    }

    // 8. What manual mode is allowed to hold back, and the hold itself.
    updateOwns();
    if (manual_ && driving && set_.intercept) {
        controls_.manual(true);  // the game lets a disable lapse, so the hold is re-issued
    } else {
        controls_.release();
    }

    // 9. The game's own controls, found a press at a time while driving.
    if (controls_.probing()) {
        controls_.step(in.ms, probeActive(in, io));
    } else if (!menuOpen) {
        controls_.autoStep(in.ms, io.throttle >= kPedalOn, io.brake >= kPedalOn);
    }

    // 10. What the game must not see this frame: the screens' keys while they are up, and the bound
    // pad buttons while a driver has one of them in hand.
    blocked_ = Blocked();
    if (wantsInput) {
        blocked_.keyboard = true;
        blocked_.padNav = true;
    }
    for (int i = 0; i < io.suppressKeys && blocked_.nKeys < 8; ++i) {
        blocked_.keys[blocked_.nKeys++] = io.suppressKey[i];
    }
    blocked_.padBits = io.suppressPad;
    const uint16_t maskable = sinks_.padMask ? sinks_.padMask(sinks_.ctx) : 0;
    blocked_.maskPad = manual_ && set_.intercept && scene_.drivingNow() &&
                       in.pad.present && !wantsInput ? io.capturePad & maskable : 0;
    // The layer keeps a group, not a button: the d-pad, A and B. Asking for it while one of those is
    // the button the driver is pressing is what makes the press LSW's own rather than the game's too
    // (§2). Asking every frame would take the handbrake and the menu away from a driver who bound
    // neither, so it is asked only for the frames the button is actually in hand.
    if (manual_ && set_.intercept && (in.pad.buttons & kKeepablePad & blocked_.padBits & ~blocked_.maskPad))
        blocked_.padNav = true;

    // 10b. The keys the layer turns a claimed pad button into. The pairs are watched for, never read out of
    // the layer's bindings file, and asked for on the frames their button is in the driver's hand and
    // nothing else is. This is §1's individual suppression on a build whose pad blocking is one group of
    // three buttons: the button cannot be taken, the key the game is handed in its place can. Nothing
    // sticks - the ask lapses with the frame it was made in, so letting go, opening a screen, leaving the
    // car and unloading each give the key back by simply stopping (§4).
    input::Synth::In sk;
    sk.ms = in.ms;
    sk.down = in.pad.buttons;
    sk.claim = blocked_.padBits;
    sk.keys = in.keys;
    sk.learn = set_.intercept && !wantsInput;
    sk.pad = in.pad.present;
    // Nothing else in hand: no stick off centre, no trigger on its way somewhere. Both watchers below need
    // this, and it is computed once because it reads the triggers against the frame before, which is a
    // one-time read rather than a question that can be asked twice.
    const bool alone = centered(in.pad.lx) && centered(in.pad.ly) && centered(in.pad.rx) &&
                       centered(in.pad.ry) && settled(in.pad.lt, lastLt_) && settled(in.pad.rt, lastRt_);
    lastLt_ = in.pad.lt;
    lastRt_ = in.pad.rt;
    sk.alone = alone;
    const input::Synth::Out so = synth_.step(sk);
    // Watching goes on whatever the mode is, so a driver who has never opened a menu still has their
    // buttons proved by the time they switch it on; taking a key is manual mode's business, and with the
    // mode off the frames are left as they were found (§4). `proved` mirrors what was folded in, for the
    // keyboard veto underneath: the relief belongs to the button in hand, not to the pair in the file.
    uint16_t proved[8] = {0};
    int nProved = 0;
    if (manual_ && set_.intercept) {
        for (int i = 0; i < so.nkeys && blocked_.nKeys < 8; ++i) {
            bool dup = false;
            for (int j = 0; j < blocked_.nKeys && !dup; ++j) dup = blocked_.keys[j] == so.key[i];
            if (!dup) blocked_.keys[blocked_.nKeys++] = so.key[i];
        }
        nProved = so.nkeys < 8 ? so.nkeys : 8;
        for (int i = 0; i < nProved; ++i) proved[i] = so.key[i];
    }
    if (so.note != nullptr && so.note[0] && std::strcmp(so.note, synthNote_) != 0) {
        std::snprintf(synthNote_, sizeof synthNote_, "%s", so.note);
        if (sinks_.log) {
            char line[256];
            std::snprintf(line, sizeof line, "LSW: %s", so.note);
            sinks_.log(sinks_.ctx, line);
        }
    }

    // 10c. The game's own action behind each claimed pad button. The keys above are one route to a single
    // button and this build's pad blocking is one group of three, so this is the other: the action is told
    // to the game as disabled, by the id the game itself answered for. It is learned rather than guessed -
    // two presses of the button, alone, that name the same control - and a disable lapses with the frame it
    // was made in, so letting go, opening a screen, leaving the car and unloading each give the action back
    // by simply stopping (§2, §6). Nothing is held back on a name that was assumed, and a button LSW has not
    // claimed is never touched.
    nat::PadActions::In pi;
    pi.ms = in.ms;
    pi.down = in.pad.buttons;
    pi.claim = blocked_.padBits;
    pi.bound = blocked_.padBits;
    pi.alone = alone;
    pi.learn = set_.intercept && !wantsInput;
    pi.manual = manual_ && set_.intercept && !wantsInput;
    pads_.step(pi);
    // The watcher says its own lines - it has the log it was given, and the test for it holds it to that.
    // What is left here is the words for the screens, which are the same words and must not be written
    // twice: §12 wants a driver told once, not a log with the same sentence in it two rows apart.
    if (pads_.note() != nullptr) {
        std::snprintf(padNote_, sizeof padNote_, "%s", pads_.note());
        pads_.clearNote();
    }
    const int padTally = pads_.provedCount() * 64 + pads_.barrenCount();
    if (manual_ && padTally != padTally_) {
        padTally_ = padTally;
        takeoverNote(false);
    }
    // Whether this layer answers for one key at a time. Where it does, that is the whole of the ask and the
    // keyboard is left alone: blanking every key to take one is the wrong trade on a build that has the
    // finer lever, and §1 is per button.
    const bool perKey = sinks_.keyBlock != nullptr && sinks_.keyBlock(sinks_.ctx);
    // The pairs are learned as the driver plays, so the sentence about which buttons are whose is refreshed
    // when the watcher's tally moves rather than left at whatever it said when the mode was switched on. A
    // move needs a press to cause it, so nothing here runs on the frames in between.
    const int tally = synth_.learnedCount() * 64 + synth_.barrenCount();
    if (manual_ && tally != synthTally_) {
        synthTally_ = tally;
        takeoverNote(false);
    }
    // A keyboard bound to LSW reaches the game too, because the one export that takes a single key
    // (blockGameKey) is newer than the ViceHook this ships on and is null here. The whole keyboard is
    // the only lever there, so it is used as narrowly as the layer allows: a frame in which a key the
    // driver bound to LSW is being held down and no key the car is driven with is. A tap then belongs to
    // LSW alone, and nothing a foot is busy with - or a map, a menu or a chat window - is taken with it.
    bool boundKeyInHand = so.nkeys > 0;  // a button whose key LSW proved is the same kind of frame
    for (int bf = 0; bf < static_cast<int>(input::Fn::kCount) && !boundKeyInHand; ++bf) {
        const input::Fn fn = static_cast<input::Fn>(bf);
        const uint16_t k = map_.bind(fn).kb.key;
        if (k && map_.held(fn) && in.keys && in.keys[k]) boundKeyInHand = true;
    }
    if (manual_ && set_.intercept && !perKey && blocked_.nKeys > 0 && boundKeyInHand &&
        !drivingKeys(in.keys, proved, nProved))
        blocked_.keyboard = true;

    fillLive(snap_, cmd);
    if (eo.note && eo.note[0] && std::strcmp(eo.note, lastNote_) != 0) {
        std::snprintf(lastNote_, sizeof lastNote_, "%s", eo.note);
        if (sinks_.log) sinks_.log(sinks_.ctx, lastNote_);
    }
    if (dirty_) {
        // §11: settings survive the session, without a write every time a row moves.
        dirtyAge_ += dt;
        if (dirtyAge_ > 2.0f) saveNow();
    }
}

// --- which gearbox is ours ------------------------------------------------------------------------

void Loop::watchBox() {
    bridge::Sighting sg[kSights];
    int n = 0;
    since_ = bridge::drainSights(since_, sg, kSights, &n);
    if (bridge::aimed() != 0) rideBox_ = bridge::aimed();

    if (n > 0) {
        gbx::Readings deep[kDeep];
        int ndeep = 0;
        for (int i = 0; i < n; ++i) {
            const gbx::Readings* g = nullptr;
            if (ndeep < kDeep && bridge::readOf(sg[i].gbx, deep[ndeep])) {
                g = &deep[ndeep];
                ++ndeep;
            }
            find::Sight s;
            s.gbx = sg[i].gbx;
            s.throttle = sg[i].throttle;
            s.engineRad = sg[i].engineRad;
            s.speed = scene_.proven() && scene_.speed() > 0 ? scene_.speed() : 0.0f;
            s.demand = sg[i].demand;
            s.clock = sg[i].clock;
            s.g = g;
            finder_.add(s);
        }
    }
    // Every frame, sightings or not: the finder's clock is what decides whether a gearbox it knows about is
    // still the car's, and a clock that only moves when something is seen stops on a quiet road. A ride then
    // re-aims at a box that has not answered for a minute, drops it half a second later, and re-aims again -
    // which is the plate that froze and the `5 lapses` this build was caught producing on a motorcycle.
    finder_.prune(clock_, 1.5f);
    // A lapse is not a new car. The box this ride has been driving stays on the list with everything the pedal
    // proved about it, for as long as the ride is in the car: the prune below runs on a 1.5 s window, the field
    // log has a box chosen 161.7 s after the driver got in, and starting that over after a hitch is what the
    // driver feels as the bike going dead on them. It is still stale to decide() while it is silent, so nothing
    // is aimed at a gearbox the game has stopped running - this keeps the evidence, not the aim.
    finder_.keep(rideBox_);

    if (bridge::aimed() == 0) {
        if (dropped_ != 0) {
            // A box LSW dropped for going quiet is the ride's own car, and the search is not asked to find it
            // again. Going back through the finder is what let a traffic gearbox win while the player's sat
            // quiet, and a different box is a different car: the ride lost its gear, its answer and its
            // profile key on the frame the layer had meant to hand the same one back.
            //
            // It has to be on the ring this poll to be aimed at again, which is also the guard against a
            // pointer the game has since handed to another vehicle. Past kLapseWait of not being seen, the
            // car is treated as gone and the search starts over on what is on the road now.
            if (!(n > 0 && sighted(sg, n, dropped_))) {
                if (clock_ - droppedAt_ < kLapseWait) return;
                dropped_ = 0;
            } else {
                const uintptr_t back = dropped_;
                dropped_ = 0;
                bridge::aim(back);
                if (sinks_.log) {
                    char line[160];
                    std::snprintf(line, sizeof line,
                                  "LSW: back on the box this ride was driving - 0x%llX, quiet for %.1f s.",
                                  static_cast<unsigned long long>(back), clock_ - droppedAt_);
                    sinks_.log(sinks_.ctx, line);
                }
                return;
            }
        }
        const uintptr_t chosen = rideBox_ != 0 && scene_.driving() && sighted(sg, n, rideBox_)
            ? rideBox_ : finder_.decide();
        if (chosen != 0) {
            bridge::aim(chosen);
            if (sinks_.log) {
                // "it takes half a minute before manual mode does anything" is a measurement, and this is
                // the line that makes it one: the seconds since the driver got in, how many gearboxes the
                // search was holding, and how many updates the frame was too busy to read. The score and the
                // two measurements behind it say whether the choice was sure or barely won, which is the other
                // half of the same complaint - and the count comes from the finder, because the bridge's own
                // is only refreshed by the verification screen and has been printing a stale nought.
                find::Evidence ev;
                const bool hasEv = finder_.evidence(chosen, ev);
                char line[320];
                std::snprintf(line, sizeof line,
                              "LSW: this is my gearbox: 0x%llX - %.1f s after getting in, %d gearboxes on the "
                              "list, score %.0f, pedal off by %.2f over %.2f of travel, revs spread %.2f, "
                              "%llu sightings (%llu too late to read)",
                              static_cast<unsigned long long>(chosen),
                              carAt_ > 0 ? clock_ - carAt_ : 0.0f, finder_.counted(),
                              hasEv ? ev.score : 0.0f, hasEv ? ev.throttleError : 0.0f,
                              hasEv ? ev.demandSeen : 0.0f, hasEv ? ev.kSpread : 1.0f,
                              bridge::info().sightings, bridge::info().sightsLate);
                sinks_.log(sinks_.ctx, line);
            }
        }
    } else if (silentSec_ >= kGoneSeconds) {
        // Two different things make a box stop answering, and they used to be treated as one. A car being
        // unloaded deserves everything learned from it dropped; a gearbox that missed a few polls while the
        // driver is still sitting in it does not, and wiping on that frame is what cost the ride its gear,
        // its answer and its plate, then started the search again from nothing. A live session aimed at eight
        // different boxes inside forty-one seconds on one motorcycle, which is this branch firing on a frame
        // the driver was still riding through. The seat is what tells the two apart, and where the game cannot
        // answer for the seat, Scene::driving() follows the box and this stays the old full reset.
        const bool seated = scene_.driving();
        const uintptr_t lost = bridge::aimed();
        const float quiet = silentSec_;
        bridge::silence();
        bridge::aim(0);
        if (!seated) {
            // The car went away, so everything that was learned from it goes too.
            finder_.reset();
            rideBox_ = 0;
            sim_.reset();
            engine_.reset();
            scene_.reset();
            gears_ = sim::Gears();
            sig_ = 0;
            boxSeen_ = false;
            noffers_ = 0;
            analogLive_ = false;
            analogDead_ = false;
            keptAt0_ = overAt0_ = 0;
            probeAt_ = -1.0f;
            probeNotes_ = 0;
            backAt_ = -1.0f;
            deepBox_ = 0;
            source_[0] = 0;
            dropped_ = 0;
            lapses_ = 0;
        } else {
            // The ride keeps its car and waits for the box to say something, once per second of reporting.
            dropped_ = lost;
            droppedAt_ = clock_;
            ++lapses_;
            if (sinks_.log && clock_ - lapseNote_ >= 1.0f) {
                lapseNote_ = clock_;
                // The line that separates "the aim was wrong" from "the aim went quiet", which is the question
                // the next ride has to be able to answer.
                char line[224];
                std::snprintf(line, sizeof line,
                              "LSW: the box went quiet - 0x%llX, no answer for %.1f s, still in the seat. "
                              "Keeping the car, dropping the aim. %d times this ride.",
                              static_cast<unsigned long long>(lost), quiet, lapses_);
                sinks_.log(sinks_.ctx, line);
            }
        }
    }

    // The analog field is only LSW's to use if the game leaves it alone. There is no way to know
    // except to ask once, so the first orders do: the kept/overruled tally is the answer, and one
    // rewrite ends the attempt for this car rather than starting it over on the next shift. Until
    // it has been honoured twice the gauge still says the slip is binary, because that is all the
    // driver has been given proof of.
    //
    // The tally is a gearbox's, the bridge's counters belong to the process, so the count a car
    // starts from is taken the moment it is aimed at. Without that, a second car - or the next
    // session, on the same process - inherits the first one's evidence and claims a tier it was
    // never given.
    const bridge::Info& bi = bridge::info();
    const uintptr_t aimedNow = bridge::aimed();
    if (aimedNow != proofBox_) {
        proofBox_ = aimedNow;
        keptAt0_ = static_cast<int>(bi.clutchKept);
        overAt0_ = static_cast<int>(bi.clutchOverruled);
        analogLive_ = false;
        probeAt_ = -1.0f;
        probeNotes_ = 0;  // and a different gearbox is a different answer to the same question
        backAt_ = -1.0f;
    }
    const int kept = static_cast<int>(bi.clutchKept) - keptAt0_;
    const int over = static_cast<int>(bi.clutchOverruled) - overAt0_;
    // Said once, on the frame it is decided, because this is the moment a half-raised foot stops meaning
    // anything. Silent, it reads to the driver as the mod ignoring the pedal, and it is the one tier change
    // nothing else on the plate or in the log would ever mention.
    if (over > 0 && !analogDead_) {
        char text[300];
        std::snprintf(text, sizeof text,
                      "LSW: the game put its own clutch back over ours (0x%llX, honoured %d / rewritten %d) - "
                      "this box runs on the all-or-nothing gate from here, so the pedal joins or opens the "
                      "drive for an update at a time instead of slipping, and a half-raised foot is not a "
                      "half-open clutch.",
                      static_cast<unsigned long long>(aimedNow), kept, over);
        if (sinks_.log) sinks_.log(sinks_.ctx, text);
        analogDead_ = true;
    }
    if (!analogLive_ && kept >= 2 && over == 0) analogLive_ = true;
}

void Loop::chooseGears() {
    if (last_.valid) {
        const uint32_t sig = nat::signatureOf(last_);
        if (sig != 0 && sig != sig_) {
            sig_ = sig;
            gears_ = sim::Gears();  // a different transmission: nothing carried over is trusted
            sim_.reset();
        }
    }
    if (gears_.count > 0) return;

    if (last_.valid && gbx::plausible(last_)) {
        gears_ = gbx::toGears(last_, set_.sim.gearLimit);
        std::snprintf(source_, sizeof source_, "%s",
                      gears_.fromGame ? "read from the gearbox" : "gearbox, ratios unreadable");
        return;
    }
    const uint32_t key = rememberedModel();
    cfg::SavedBox sb;
    if (set_.perVehicle && key != 0 && cfg::readBox(store_, key, sb)) {
        cfg::boxToGears(sb, set_.sim.gearLimit, gears_);
        std::snprintf(source_, sizeof source_, "saved profile");
        return;
    }
    cfg::fallbackGears(set_.fallback, gears_);
    const char* name = cfg::fallbackName(set_.fallback);
    std::snprintf(source_, sizeof source_, "fallback: %s", name && *name ? name : "automatic");
}

void Loop::collectOffers() {
    noffers_ = 0;
    const uintptr_t aimed = bridge::aimed();
    if (aimed == 0 || scene_.proven()) return;
    gbx::Offer offs[kOfferCap];
    const int n = gbx::offers(reinterpret_cast<const uint8_t*>(aimed), gbx::kObjectBytes, offs,
                              kOfferCap);
    for (int i = 0; i < n && noffers_ < kOfferCap; ++i) {
        offered_[noffers_].a = offs[i].a;
        offered_[noffers_].b = offs[i].b;
        offered_[noffers_].from = offs[i].from;
        ++noffers_;
    }
    scene_.search(clock_, offered_, noffers_);
}

// --- pedals: whose they are -----------------------------------------------------------------------

float Loop::accelDemand(const input::Map::Out& io, bool padPresent) const {
    const float v = gamePedal(nat::kAccel, -1.0f);
    if (v >= 0.0f) return v;
    if (map_.device() == input::Device::kPad && padPresent) return io.throttle;
    return io.throttle > 0.001f ? io.throttle : -1.0f;
}

float Loop::gamePedal(nat::Which w, float fallback) const {
    if (!live_.natives || controls_.owns(w)) return fallback;
    const float v = controls_.pedal(w);
    return v >= 0.0f ? v : fallback;
}

bool Loop::probeActive(const In& in, const input::Map::Out& io) const {
    switch (controls_.probe()) {
        case nat::kAccel: return io.throttle >= kPedalOn;
        case nat::kBrake: return io.brake >= kPedalOn;
        case nat::kShiftUp: return io.action == sim::Action::kUp || map_.held(input::Fn::kUp);
        case nat::kShiftDown: return io.action == sim::Action::kDown || map_.held(input::Fn::kDown);
        case nat::kHandbrake:
            // LSW has no handbrake of its own, so the driver works the game's. On the default pad
            // layout the neutral binding sits on that same button, which is the point of the test.
            return (in.pad.buttons & input::kPadA) != 0 || map_.held(input::Fn::kNeutral);
        default: return false;
    }
}

void Loop::updateOwns() {
    // The pedals are never LSW's. It can hold back a control the game reads, but nothing in this
    // build can put engine torque back, so taking the accelerator away would leave the driver with a
    // gearbox and no engine: a dead car is a worse failure than an automatic one. What manual mode
    // holds is the game's own shifting, once a probe has named it, plus whatever button the driver
    // bound on top of a game action (lsw_input's suppress list) - which is §2's takeover, and
    // §12's closest reliable alternative where no native can be found for the rest of it.
    if (controls_.ownsPedals()) controls_.setOwnsPedals(false);
}

// --- the overlay ----------------------------------------------------------------------------------

ui::Keys Loop::navOf(const In& in) {
    ui::Keys k;
    const uint16_t pad = in.pad.buttons;
    const uint16_t edges = static_cast<uint16_t>(pad & ~prevPad_);
    auto keyEdge = [&](int vk) {
        return in.keys && in.keys[vk] != 0 && prevKeys_[vk] == 0;
    };
    if (menu_.open()) {
        k.up = (edges & input::kPadUp) != 0 || keyEdge(kKeyUp);
        k.down = (edges & input::kPadDown) != 0 || keyEdge(kKeyDown);
        k.left = (edges & input::kPadLeft) != 0 || keyEdge(kKeyLeft);
        k.right = (edges & input::kPadRight) != 0 || keyEdge(kKeyRight);
        k.enter = (edges & input::kPadA) != 0 || keyEdge(kKeyEnter);
        k.back = (edges & input::kPadB) != 0 || keyEdge(kKeyEsc) || keyEdge(kKeyBack);
        // The menu moves on the four d-pad directions, A and B - the only pad buttons ViceHook can
        // keep from the game - and changes screen with a shoulder button held into left or right. It is
        // the right shoulder now that the pedal lives on the left one: a page that pulled the clutch in
        // with it would be a menu that shifted the car.
        const bool rb = (pad & input::kPadRB) != 0;
        k.pageDown = (rb && (edges & input::kPadRight)) != 0 || keyEdge(kKeyNext);
        k.pageUp = (rb && (edges & input::kPadLeft)) != 0 || keyEdge(kKeyPrior);
    }
    prevPad_ = pad;
    if (in.keys) std::memcpy(prevKeys_, in.keys, sizeof prevKeys_);
    return k;
}

void Loop::fillLive(const sim::Snapshot& snap, const sim::Command& cmd) {
    const bridge::Info& bi = bridge::info();
    ui::Live& L = live_;
    // The clock the plate is painted at, handed straight through. The gauge's own motion is the only thing
    // that reads it, and it reads it to measure a gap rather than to place a mark: a caller that never sets
    // it is drawn settled, which is what every rig here has been doing all along.
    L.nowMs = nowMs_;
    L.manual = manual_;
    L.padKept = keptNote_;
    L.padKeys = keyNote_;
    L.padHeld = holdNote_;
    L.padAlso = alsoNote_;
    L.keyRoute = sinks_.keyBlock != nullptr && sinks_.keyBlock(sinks_.ctx);
    // What the overlay may claim: not that the driver is sitting in something, but that the last
    // frame had a gearbox in it worth reading. A box another mod has moved under LSW goes quiet
    // rather than holding up numbers it is no longer standing behind.
    L.driving = drivingNow_;
    L.inVehicle = scene_.driving();
    L.hooked = bi.installed;
    L.boxSeen = boxSeen_;
    // What the plate may print as a reading. While the ride is standing by on a box it lost, the numbers are
    // still its own claim about the car the driver is sitting in, and dropping them for a half-second of
    // silence is the dash that read as "manual mode turned itself off". Once the ride has given that box up,
    // they are not a claim about anything: a driver watching revs that never move cannot tell a lost gearbox
    // from a mod that stopped listening, which is how three minutes of an empty aim read in the field log.
    const bool reading = drivingNow_ || dropped_ != 0;
    L.stalled = reading && (engine_.stalled() || sim_.stalled());
    L.engineRunning = engineOn_;
    const int first = sim::firstGear(gears_);
    L.display = reading ? cmd.display : sim::Display::kOff;
    // The gearbox indexes gears, the driver counts them: what the gauge shows is the second thing.
    L.gear = reading && cmd.display == sim::Display::kDigit ? cmd.displayGear - first + 1 : 0;
    if (L.gear < 0) L.gear = 0;
    L.rpm = reading ? sim::rpmOf(snap.engineRad) : 0.0f;
    L.rpmShare = reading ? cmd.rpmShare : 0.0f;
    L.clutch = reading ? sim_.clutchPosition() : 0.0f;
    L.grip = reading ? sim_.torqueFraction() : 0.0f;
    L.slip = reading ? cmd.slip : 0.0f;
    L.dumping = reading && cmd.dumping;
    L.standing = reading && cmd.standing;
    L.speed = scene_.proven() ? scene_.speed() : -1.0f;
    // The gauge says what the gearbox is doing and what stopped it doing something else. Which car was
    // found, and how, is a diagnosis rather than a reading: it belongs on the self-check screen and in
    // the log, and never on the plate, where a driver only ever wants the number.
    L.note = cmd.note && cmd.note[0] ? cmd.note : "";
    if (!reading && manual_ && scene_.driving() && !(cmd.note && cmd.note[0]))
        L.note = "finding the gearbox";
    L.model = rememberedModel();
    const uint32_t gm = scene_.model();
    if (gm != 0) std::snprintf(carName_, sizeof carName_, "model 0x%08X", gm);
    else if (sig_ != 0) std::snprintf(carName_, sizeof carName_, "gearbox 0x%08X", sig_);
    else std::snprintf(carName_, sizeof carName_, "no car");
    L.carName = carName_;
    L.fromGame = gears_.fromGame && boxSeen_;
    L.gears = gears_.count;
    L.gearTop = gears_.top;
    // What the driver counts rather than what the box indexes: on a car the box's zeroth index is reverse, so
    // the shifter's gate would show a six-speed on a five-speed car if it drew `count` holes.
    L.gateGears = gears_.top >= first ? gears_.top - first + 1 : 0;
    L.hasReverse = gears_.reverse >= 0;  // a bike's box reports none, and its gate has no R to show
    L.source = source_;
    L.device = map_.device() == input::Device::kPad ? "pad" : "keyboard";
    L.analogClutch = analogLive_;
    L.gateKept = bi.gateKept;
    L.gateFought = bi.gateFought;
    L.natives = nat::installed();
    L.controls = &controls_;
    L.scene = &scene_;
    L.engine = &engine_;
    L.offered = offered_;
    L.offeredCount = noffers_;
    L.hookNote = bi.why;
    const size_t plen = std::strlen(cfg::kVehicle);
    int profiles = 0;
    for (const auto& sec : store_.sections()) {
        if (sec.name.size() > plen && sec.name.compare(0, plen, cfg::kVehicle) == 0) ++profiles;
    }
    L.profileCount = profiles;
}

void Loop::draw(const ui::Painter& p) const {
    if (menu_.open()) menu_.draw(p);
    // Reset rather than let it run when the plate is not being painted. A trip that was interrupted by the
    // driver getting out of the car, or by the switch to automatic, has no frame left to be finished in, and
    // the next plate that appears is a new one arriving settled on the readings it was given.
    if (ui::showGauge(set_.hud, live_)) ui::drawGauge(p, set_.hud, live_, ui::themeFor(set_.hud));
    else ui::resetGaugeAnim();
}

// --- what the screens ask for ----------------------------------------------------------------------

void Loop::hookMenu() {
    ui::Hooks h;
    h.ctx = this;
    h.manual = &Loop::onManual;
    h.hud = &Loop::onHud;
    h.save = &Loop::onSave;
    h.defaults = &Loop::onDefaults;
    h.probe = &Loop::onProbe;
    h.unprobe = &Loop::onUnprobe;
    h.findCar = &Loop::onFindCar;
    h.saveBox = &Loop::onSaveBox;
    h.forget = &Loop::onForget;
    h.changed = &Loop::onChanged;
    menu_.setHooks(h);
}

void Loop::toggleManual() { setManual(!manual_); }

void Loop::setManual(bool on) {
    if (manual_ == on) return;
    manual_ = on;
    // The switch and the mode are one thing, whoever moved it. Left out of step, a driver's press
    // on an already-latched binding reads as a release and takes the mode back off again.
    map_.setLatched(input::Fn::kManual, on);
    lastManual_ = on;
    if (!manual_) {
        // §2's promise, kept in one place: leaving manual mode gives the car back completely.
        controls_.release();
        controls_.setOwnsPedals(false);
        bridge::silence();
    } else {
        takeoverNote();
    }
    markSaved("manual mode");
}

// Said once, when the mode comes on, because a driver who finds one of their buttons doing two things
// deserves to be told which ones this layer can take off the game rather than left to guess that the
// mod is broken. There are two levers and they are not the same size: the layer's own pad group, and the
// key a button turns into on the way to the game, which is the only way a button outside that group has
// ever been kept from it. Which buttons take the second route is not assumed - it is what the watcher
// proved, and a button it has proved nothing about is named as still the game's.
void Loop::takeoverNote(bool announce) {
    char kept[96] = "none", keys[112] = "none", also[160] = "none", held[112] = "none";
    char ids[112] = "none";
    int nk = 0, nkeys = 0, na = 0, nh = 0, ni = 0;
    int barren = 0, waiting = 0;
    for (int i = 0; i < input::kPadCount; ++i) {
        const int bit = input::kPadBits[i];
        if (!map_.usesPad(bit)) continue;
        const char* nm = input::padName(bit);
        uint16_t vk[input::Synth::kMaxKeys];
        const int n = synth_.keysOf(bit, vk, input::Synth::kMaxKeys);
        char word[40];
        if (n > 0 && !(bit & kKeepablePad)) {
            char kn40[32];
            int at = 0;
            for (int k = 0; k < n; ++k) {
                char kn[16];
                input::keyName(vk[k], kn, static_cast<int>(sizeof kn));
                if (at + static_cast<int>(std::strlen(kn)) + 2 < static_cast<int>(sizeof kn40))
                    at += std::snprintf(kn40 + at, sizeof kn40 - at, "%s%s", at ? "/" : "", kn);
            }
            std::snprintf(word, sizeof word, "%s=%s", nm, kn40);
        } else {
            std::snprintf(word, sizeof word, "%s", nm);
        }
        char* to;
        int* nto;
        int room;
        const bool keptById = pads_.proved(bit);
        const bool keptByMask = sinks_.padMask && (bit & sinks_.padMask(sinks_.ctx));
        if ((bit & kKeepablePad) && !keptByMask) {
            to = kept; nto = &nk; room = static_cast<int>(sizeof kept);
        } else if (keptByMask) {
            to = nullptr; nto = nullptr; room = 0;
        } else if (n > 0) {
            to = keys; nto = &nkeys; room = static_cast<int>(sizeof keys);
        } else if (keptById) {
            // Its own game action is what holds this button back, and it is named in that list instead.
            // Calling it one that "stays the game's" here would be the sentence batch 17 exists to stop
            // LSW writing about a button it does keep.
            to = nullptr; nto = nullptr; room = 0;
        } else {
            to = also; nto = &na; room = static_cast<int>(sizeof also);
            if (synth_.stateOf(bit) == input::Synth::State::kBarren) ++barren;
            else ++waiting;
        }
        if (to != nullptr && *nto + static_cast<int>(std::strlen(word)) + 3 < room)
            *nto += std::snprintf(to + *nto, room - *nto, "%s%s", *nto ? ", " : "", word);
        // A button whose own game action LSW has proved holds that action back by id while it is in hand,
        // which is a different route from the key above and is worth naming separately: it is the one that
        // works on a button whose press the layer sends as nothing at all.
        if ((keptById || keptByMask) && nh + static_cast<int>(std::strlen(nm)) + 3 <
                              static_cast<int>(sizeof held)) {
            nh += std::snprintf(held + nh, sizeof held - nh, "%s%s", nh ? ", " : "", nm);
        }
        if (keptById && ni + static_cast<int>(std::strlen(nm)) + 3 < static_cast<int>(sizeof ids))
            ni += std::snprintf(ids + ni, sizeof ids - ni, "%s%s", ni ? ", " : "", nm);
    }
    std::snprintf(keptNote_, sizeof keptNote_, "%s", kept);
    std::snprintf(holdNote_, sizeof holdNote_, "%s", held);
    std::snprintf(keyNote_, sizeof keyNote_, "%s", keys);
    std::snprintf(alsoNote_, sizeof alsoNote_, "%s", also);
    if (announce && sinks_.log) {
        char line[448];
        std::snprintf(line, sizeof line,
                      "LSW: of the pad buttons you bound, this layer keeps %s from the game as its own "
                      "group, and %s by taking the key the layer sends in their place while you hold them. "
                      "%s stay the game's as well%s.",
                      kept, keys, also,
                      barren || waiting
                          ? (barren ? ", and the ones with no key at all reach the game by a path this "
                                      "build has no lever on"
                                    : " until they have been pressed enough for their key to be proved")
                          : "");
        sinks_.log(sinks_.ctx, line);
        if (sinks_.padMask && sinks_.padMask(sinks_.ctx))
            sinks_.log(sinks_.ctx, "LSW: eligible LB/X/B bindings are held back on the game's SDL/XInput reads while manual driving; raw buttons still reach LSW");
        if (pads_.provedCount() > 0) {
            char line2[256];
            std::snprintf(line2, sizeof line2,
                          "LSW: and %s now have their own game action held back by control id while you "
                          "hold them - two presses of each, alone, agreeing on what the game answered for.",
                          ids);
            sinks_.log(sinks_.ctx, line2);
        }
    }
}

void Loop::toggleHud() {
    set_.hud.show = !set_.hud.show;
    menu_.setTheme(ui::themeFor(set_.hud));
    markSaved("gauge");
}

void Loop::saveNow() {
    dirty_ = false;
    dirtyAge_ = 0;
    cfg::writeStore(store_, set_, map_);
    controls_.save(store_, bridge::info().peTimestamp);
    cfg::writePadKeys(store_, synth_, bridge::info().peTimestamp);
    if (sinks_.save) sinks_.save(sinks_.ctx);
}

void Loop::restoreDefaults() {
    set_ = cfg::Settings();
    map_.loadDefaults();
    menu_.setTheme(ui::themeFor(set_.hud));
    sim_.reset();
    engine_.reset();
    markSaved("shipped defaults");
    saveNow();
}

void Loop::probeControl(int which) {
    if (which < 0 || which >= static_cast<int>(nat::kCount)) return;
    controls_.arm(static_cast<nat::Which>(which), nowMs_);
}

void Loop::stopProbe() {
    controls_.cancel();
}

void Loop::findCar() {
    find::Evidence ev[4];
    const int n = finder_.rank(ev, 4);
    if (n <= 0) return;
    finder_.lock(ev[0].gbx);
    bridge::aim(ev[0].gbx);
    gears_ = sim::Gears();
    sig_ = 0;
    deepBox_ = 0;  // a box the driver named gets its own reading, whatever the last one said
    if (sinks_.log) {
        char line[160];
        std::snprintf(line, sizeof line, "LSW: holding the gearbox at 0x%llX because the driver said so",
                      static_cast<unsigned long long>(ev[0].gbx));
        sinks_.log(sinks_.ctx, line);
    }
}

void Loop::saveBox() {
    if (!keepBox()) return;
    std::snprintf(source_, sizeof source_, "saved profile");
}

// The answer this model's gearbox gave on an earlier ride, put back before the first order of this one goes
// out, so a box that answers a countdown is started a countdown on its very first change instead of a
// patience into it. Looked for once per car, and never over an answer this ride measured for itself - that is
// refused inside Sim::seedAnswer. A driver who switches manual off and on is asking for the questions to be
// tried from the start, and a profile that re-asserted itself every frame would quietly refuse that. Only a
// box that had to be asked ever records an answer, so a transmission that shifts on its own is never handed
// writes it does not need.
void Loop::seedFromProfile() {
    if (seedTried_) return;
    const uint32_t key = rememberedModel();
    // Only while someone is sitting in it: seeding an empty car spends the answer, because the sim drops it
    // the frame the driver is back in. And a lookup that came up short closes the door for good only once the
    // game has named the car - until then the key is LSW's own reading of the gearbox, and the profile is
    // filed under a model hash that has not arrived yet.
    if (key == 0 || !scene_.driving()) return;
    seedTried_ = scene_.model() != 0;
    cfg::SavedBox sb;
    if (!set_.perVehicle || !cfg::readBox(store_, key, sb)) return;
    sim_.seedAnswer(sb.ask);
}

bool Loop::keepBox() {
    const uint32_t key = rememberedModel();
    if (key == 0 || !last_.valid || !gbx::plausible(last_)) return false;
    // Along with the ratios goes the question this box answered, so the next ride starts from it instead of
    // spending two patiences finding the same answer out again.
    cfg::saveBox(store_, key, last_, sim_.answeredRung());
    markSaved("remembered gearbox");
    return true;
}

void Loop::forgetBox(uint32_t model) {
    char sec[48];
    cfg::vehicleSection(model, sec, static_cast<int>(sizeof sec));
    if (!cfg::dropSection(store_, sec)) return;
    if (model == rememberedModel()) {
        gears_ = sim::Gears();
        sig_ = 0;
        source_[0] = 0;
    }
    markSaved("forgotten car");
}

uint32_t Loop::rememberedModel() const {
    // The game's model hash once it has been proven, and LSW's own reading of the transmission
    // until then: both are stable per car, and neither needs a native this build does not have.
    const uint32_t m = scene_.model();
    return m != 0 ? m : sig_;
}

void Loop::markSaved(const char* what) {
    dirty_ = true;
    dirtyAge_ = 0;
    if (sinks_.log && what && *what) {
        char line[128];
        std::snprintf(line, sizeof line, "LSW: %s", what);
        sinks_.log(sinks_.ctx, line);
    }
}

// --- menu callbacks ---------------------------------------------------------------------------------

void Loop::onManual(void* ctx) { static_cast<Loop*>(ctx)->toggleManual(); }
void Loop::onHud(void* ctx) { static_cast<Loop*>(ctx)->toggleHud(); }
void Loop::onSave(void* ctx) { static_cast<Loop*>(ctx)->saveNow(); }
void Loop::onDefaults(void* ctx) { static_cast<Loop*>(ctx)->restoreDefaults(); }
void Loop::onProbe(void* ctx, int which) { static_cast<Loop*>(ctx)->probeControl(which); }
void Loop::onUnprobe(void* ctx) { static_cast<Loop*>(ctx)->stopProbe(); }
void Loop::onFindCar(void* ctx) { static_cast<Loop*>(ctx)->findCar(); }
void Loop::onSaveBox(void* ctx) { static_cast<Loop*>(ctx)->saveBox(); }
void Loop::onForget(void* ctx, uint32_t model) { static_cast<Loop*>(ctx)->forgetBox(model); }

void Loop::onChanged(void* ctx, const char*) {
    static_cast<Loop*>(ctx)->markSaved("settings");
    static_cast<Loop*>(ctx)->menu().setTheme(ui::themeFor(static_cast<Loop*>(ctx)->set_.hud));
}

}  // namespace lsw::loop

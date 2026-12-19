#include "lsw_sim.h"

#include <cmath>

namespace lsw::sim {
namespace {

float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
float atLeast(float v, float floor) { return v < floor ? floor : v; }

int safeIndex(int g) { return (g >= 0 && g < kMaxGears) ? g : 0; }

bool hasRatio(const Gears& gears, int g) {
    return g >= 0 && g < kMaxGears && std::fabs(gears.ratio[g]) > 1e-4f;
}

}  // namespace

float torqueCapacity(const Config& cfg, float position) {
    const float bite = clamp01(cfg.bitePoint);
    const float range = atLeast(cfg.biteRange, 0.02f);
    const float p = clamp01(position);
    if (p <= bite) return 1.0f;
    if (p >= bite + range) return 0.0f;
    float t = (p - bite) / range;
    t = t * t * (3.0f - 2.0f * t);
    return 1.0f - t;
}

// The four things to try on a box that writes down a gear and never meshes it. A gearbox does not shift
// because a plugin asked it to: it shifts because something started the change, and the two fields that
// say so are the countdown at F_SHIFT_TIMER and the clutch the game drives its own box from. A box that
// has never been met is asked in this order; the one a box answered is asked first from then on.
struct Ask {
    float timer;   // F_SHIFT_TIMER to write, -1 to leave it alone
    bool clutch;   // whether to press F_CLUTCH_TARGET for the length of the dwell
};
constexpr float kKickSeconds = 0.12f;  // a countdown, not a held state: rewriting it every frame is how a
                                       // box that ticks it is stopped from ever reaching nought
inline constexpr Ask kAsks[4] = {{kKickSeconds, false}, {0.0f, false},
                                 {kKickSeconds, true}, {0.0f, true}};
constexpr int kAskCount = 4;

// The question in slot n of the ladder, with the one that worked last at the front.
int askAt(int prefer, int slot) {
    if (slot <= 0) return prefer;
    int seen = 0;
    for (int i = 0; i < kAskCount; ++i) {
        if (i == prefer) continue;
        if (++seen == slot) return i;
    }
    return kAskCount - 1;
}

// An answer found on an earlier ride, applied before this one has measured anything. Out of range counts as
// no answer at all: the ini is the player's file, and a number edited into it must not turn into a write the
// box never took. And a ride that has already watched its own gearbox answer something is not told what it
// found out by a file.
void Sim::seedAnswer(int rung) {
    if (rung < 0 || rung >= kAskCount) return;
    if (standing_) return;
    prefer_ = rung;
    standing_ = true;
}

int Sim::clampGear(int g, const Gears& gears, const Config& cfg) const {
    const int first = firstGear(gears);
    int top = gears.top >= first ? gears.top : first;
    if (cfg.gearLimit > 0 && top > cfg.gearLimit) top = cfg.gearLimit;
    if (top >= kMaxGears) top = kMaxGears - 1;
    if (g < first) g = first;
    if (g > top) g = top;
    return g;
}

// The engine speed the drivetrain would force on a locked clutch in gear g. Learned
// from the game's own numbers, so nothing is assumed about final drive or tyre size.
float Sim::requiredRad(const Gears& gears, const Snapshot& snap, int g) const {
    if (!hasRatio(gears, g)) return snap.engineRad;
    if (calib_ > 1e-5f) return calib_ * speed_ * gears.ratio[safeIndex(g)];
    if (hasRatio(gears, snap.engaged))
        return snap.engineRad * gears.ratio[safeIndex(g)] / gears.ratio[safeIndex(snap.engaged)];
    return snap.engineRad;
}

// The window the box is allowed to sit in, and the reason it is not simply the gear the driver picked.
// Pinned to one gear the instant a shift is accepted, that window excludes the gear the box is physically
// standing in for the length of the change - and a gearbox whose own gear falls outside its allowed range
// is a state the game cannot drive from. A real session caught one held there for 77 seconds: asked for
// 2, still in 1, allowed 2..2, the car going nowhere, and every tap after it refused because the box had
// never arrived. So the window spans the journey and closes behind it.
void Sim::pinRange(const Gears& gears, const Snapshot& snap, int& low, int& high) const {
    // The floor drops to the box's own reverse only while the car is standing in first, the way an H-pattern
    // has a rung below it and the reference build leaves it reachable. In neutral it does not: the driver has
    // asked for no gear, and a window that still reaches reverse is a stopped car in N the game's own
    // brake detent can walk backwards.
    low = (!neutral_ && selected_ == firstGear(gears) && gears.reverse >= 0) ? gears.reverse : selected_;
    high = selected_;
    if (snap.valid && snap.engaged >= 0 && snap.engaged < kMaxGears && snap.engaged != selected_) {
        if (snap.engaged < low) low = snap.engaged;
        if (snap.engaged > high) high = snap.engaged;
    }
    if (low < 0) low = 0;
    if (high < 0) high = 0;
}

void Sim::accept(int gear, const char* why) {
    selected_ = gear;
    askSlot_ = -1;  // the ladder was about an order that has now been filled
    askAge_ = 0;
    neutral_ = false;
    sinceShift_ = 0;
    pendingGear_ = -1;
    pendingAge_ = 0;
    grindGear_ = -1;
    grindAge_ = 0;
    note_ = why;
    noteAge_ = why && *why ? 1200 : 0;
}

Command Sim::step(float dt, const Gears& gears, const Snapshot& snap, const Input& in, const Config& cfg) {
    if (dt <= 0) dt = 0.001f;
    if (dt > 0.25f) dt = 0.25f;  // a stalled frame must not teleport the clutch
    speed_ = in.speed < 0 ? 0 : in.speed;

    Command cmd;
    cmd.rpmShare = snap.topRad > 0 ? clamp01(snap.engineRad / snap.topRad) : 0;

    // --- the pedal -----------------------------------------------------------------
    // Rate limited, so a button and an analog trigger both behave like a foot. The demand itself is kept
    // too: the limiter is what makes a button feel like a pedal, and it is also what would hide the one
    // thing a button press says outright - that the foot came off fast.
    const float target = clamp01(in.clutch);
    if (target > clutch_)
        clutch_ += cfg.engageRate * dt;
    else if (target < clutch_)
        clutch_ -= cfg.releaseRate * dt;
    clutch_ = clamp01(clutch_);

    if (assistTimer_ > 0) assistTimer_ -= dt;
    else assistTimer_ = 0;
    if (noteAge_ > 0) noteAge_ -= static_cast<int>(dt * 1000);
    else note_ = "";

    const float prevTorque = torque_;
    // The assist presses the pedal itself for the length of a shift it was asked for.
    float pedal = clutch_;
    if (cfg.clutchAssist && assistTimer_ > 0) pedal = atLeast(pedal, cfg.assistDepth);
    const float shaped = cfg.sensitivity > 1e-3f ? std::pow(clamp01(pedal), cfg.sensitivity) : clamp01(pedal);
    torque_ = torqueCapacity(cfg, shaped);

    // Grip that came back faster than a foot could lift it: a dumped clutch. Also what the stall test
    // falls back on before the drivetrain constant has been learned.
    if ((torque_ - prevTorque) / dt > 1.4f) dumpTimer_ = 0.20f;
    else if (dumpTimer_ > 0) dumpTimer_ -= dt;

    // --- the clutch dump ---------------------------------------------------------------
    // The pedal taken all the way to the floor and let come all the way off inside dumpWindow, with the
    // throttle down. A foot doing that is not asking for a gear, it is asking for the wheels to break
    // away - so the drivetrain is let right go, held open while the engine comes up against it, then
    // closed at the rate the pedal says. The plates arriving together with the revs above the road speed
    // is what makes a dump; how far the tyres actually go is the game's traction model, and this build
    // gives a plugin no way to hand torque of its own to the wheels. One press does it, with no
    // companion setting the driver has to remember to switch on first.
    rawInAge_ = target >= cfg.dumpPedal ? 0.0f : rawInAge_ + dt;
    const bool geared = in.inVehicle && engagedManual_ && !neutral_ &&
                        selected_ >= firstGear(gears);
    if (cfg.clutchDump && geared && in.throttle >= cfg.dumpThrottle && rawInAge_ <= cfg.dumpWindow &&
        target <= 0.05f && torque_ < 0.999f) {
        rawInAge_ = 99.0f;  // one dump per press - easing the pedal twice must not stack two holds
        // Zero is a real answer here: a driver who wants the plates back together the instant the foot
        // comes off asks for no hold at all, and a floor LSW picks for them is a delay they have to live with.
        dumpHold_ = cfg.dumpHold > 0.0f ? cfg.dumpHold : 0.0f;
    }
    if (dumpHold_ > 0) {
        dumpHold_ -= dt;
        torque_ = 0;
    }

    if (cfg.launchAssist && in.speed < cfg.launchAssistSpeed && in.throttle > 0.5f &&
        cfg.launchSlipLimit > 0) {
        // Cap how fast grip can come up from a standstill, so the wheels bite first.
        const float ceiling = launchGrip_ + cfg.launchSlipLimit * dt * 3.0f;
        if (torque_ > ceiling) torque_ = ceiling;
    }
    launchGrip_ = torque_;

    // --- manual mode on and off ------------------------------------------------------
    if (in.manual && !engagedManual_) {
        engagedManual_ = true;
        if (snap.valid) selected_ = clampGear(snap.engaged, gears, cfg);
        note_ = "manual on";
        noteAge_ = 1200;
    } else if (!in.manual && engagedManual_ && !in.holding) {
        engagedManual_ = false;
        // Losing sight of the gearbox is not a switch-off and must preserve its learned answer.
        unconfirmed_ = false;
        orderAge_ = 0;
        askSlot_ = -1;
        askAge_ = 0;
        wantAge_ = 0;
        standing_ = false;  // switching back on is a fresh experiment, not a settled arrangement
        prefer_ = 0;        // ...and it starts with the questions in the order they were written, not the
                            // ones this box happened to answer
        note_ = "manual off";
        noteAge_ = 1200;
    }

    // --- in the seat, box not in hand --------------------------------------------------
    // The bridge can go quiet without the driver going anywhere: a sighting that came late, an aim that
    // lapsed, a box that stopped being hooked for a poll or two. Until this batch every one of those was read
    // as getting out - the plate dropped to a dash, the gear the driver was in and the answer this box had
    // given went with it, and the ride started hunting for a gearbox again from nothing. A live session showed
    // eight different boxes aimed at inside forty-one seconds on one motorcycle, which is that loop, not eight
    // gearboxes.
    //
    // Held keeps everything that belongs to the car - the gear, the verdict, the answer, what the pedal is
    // doing - and asks the bridge for nothing at all, so the game drives the transmission meanwhile and no
    // field is left stuck (§2). An order that was still going out is dropped, because a box that has been with
    // the game is no longer being told where to go, and the gear on returning is read off the box rather than
    // fought with.
    if (!in.inVehicle && in.holding) {
        held_ = true;
        engagedManual_ = true;  // the driver's switch is still on; only the box is missing
        pendingGear_ = -1;
        pendingAge_ = 0;
        askSlot_ = -1;
        askAge_ = 0;
        orderAge_ = 0;
        wantAge_ = 0;
        // busyAge_ stays as it was. It is the time this box has spent claiming a change it is not finishing, and
        // a gap in the watching gives LSW no reason to believe that claim afresh - on returning, the countdown is
        // read off the box again and judged by what the box says then. Reset here, it hands back the patience the
        // claim had already used up, which is a wait on a change nobody is running.
        cmd.pin = false;
        cmd.target = selected_;
        cmd.torque = torque_;
        cmd.analogClutch = false;
        cmd.display = neutral_ ? Display::kNeutral
                              : (selected_ == gears.reverse && gears.reverse >= 0 ? Display::kReverse
                                                                                  : Display::kDigit);
        cmd.displayGear = selected_;
        cmd.note = noteAge_ > 0 ? note_ : "";
        return cmd;
    }
    // Back with a box after a gap: the gear the plate shows becomes the gear the box is standing in. Resumed
    // at a remembered gear instead, the first thing LSW does on returning is order the car into a gear it is
    // not in, which is what a shift that never happens looks like from the saddle.
    if (held_) {
        held_ = false;
        revQuiet_ = 0;
        revTold_ = false;
        if (in.inVehicle && snap.valid && snap.engaged >= 0)
            selected_ = clampGear(snap.engaged, gears, cfg);
    }

    if (!in.inVehicle) {
        // Out of the car: hold nothing, intercept nothing, so no control can stick.
        engagedManual_ = false;
        neutral_ = false;
        stalled_ = false;
        stallTimer_ = 0;
        clutch_ = 0;
        torque_ = 1;
        launchGrip_ = 1;
        assistTimer_ = 0;
        calib_ = 0;
        pendingGear_ = -1;
        grindGear_ = -1;
        grindAge_ = 0;
        lugTimer_ = 0;
        busyAge_ = 0;
        rawInAge_ = 99.0f;
        dumpHold_ = 0;
        orderAge_ = 0;
        unconfirmed_ = false;
        askSlot_ = -1;
        askAge_ = 0;
        wantAge_ = 0;
        standing_ = false;  // the next vehicle has its own gearbox and gets asked from the start
        prefer_ = 0;        // ...including the order it is asked in, which belongs to the box being left
        revQuiet_ = 0;      // and the reverse report belongs to the ride being left, not the next one
        revTold_ = false;
        cmd.display = Display::kOff;
        cmd.torque = 1;
        cmd.note = noteAge_ > 0 ? note_ : "";
        return cmd;
    }

    if (!engagedManual_) {
        cmd.display = Display::kOff;
        cmd.target = selected_;
        cmd.torque = torque_;
        revQuiet_ = 0;
        revTold_ = false;
        cmd.note = noteAge_ > 0 ? note_ : "";
        return cmd;  // the game's automatic gearbox drives; we touch nothing
    }

    sinceShift_ += dt;

    // How long the box has been claiming it is mid-shift. A change takes a fraction of a second, so a box
    // still claiming it a second and a half later has stopped rather than shifted - and going on believing
    // it is how one jammed change turns into a transmission that never answers the driver again. The
    // patience is what lets the queue, the calibration and the stall tests resume on a box that is stuck.
    busyAge_ = snap.valid && snap.shifting ? busyAge_ + dt : 0;
    const bool busy = snap.valid && snap.shifting && busyAge_ <= cfg.shiftPatience;

    // --- stalled -----------------------------------------------------------------------
    if (stalled_) {
        stallTimer_ += dt;
        pendingGear_ = -1;
        askSlot_ = -1;  // a stalled engine is not a box ignoring an order, and the two are not mixed
        askAge_ = 0;
        cmd.stalled = true;
        cmd.cutTorque = true;
        cmd.torque = 0;
        cmd.pin = true;
        cmd.target = selected_;
        int slo = 0, shi = 0;
        pinRange(gears, snap, slo, shi);
        cmd.low = slo;
        cmd.high = shi;
        cmd.display = neutral_ ? Display::kNeutral
                               : (selected_ == gears.reverse ? Display::kReverse : Display::kDigit);
        cmd.displayGear = selected_;
        cmd.note = noteAge_ > 0 ? note_ : "stalled";
        const bool asked = in.action == Action::kRestart && stallTimer_ > 0.2f;
        const bool ready = cfg.restartAfterStall && stallTimer_ >= cfg.restartDelay;
        if ((asked || ready) && (clutch_ > 0.5f || neutral_)) {
            stalled_ = false;
            stallTimer_ = 0;
            cmd.restart = true;
            note_ = "restarted";
            noteAge_ = 1500;
        }
        return cmd;
    }

    // Learn the drivetrain while the clutch is locked up and the wheels are turning.
    if (snap.valid && torque_ > 0.95f && !busy && in.speed > 1.5f &&
        hasRatio(gears, snap.engaged) && snap.engineRad > 1e-3f) {
        const float k = snap.engineRad / (in.speed * gears.ratio[safeIndex(snap.engaged)]);
        calib_ = calib_ > 1e-5f ? calib_ * 0.9f + k * 0.1f : k;
    }

    const bool known = snap.valid && snap.topRad > 0 && snap.idleRad > 0;

    // --- what the driver asked for ------------------------------------------------------
    int request = -1;
    bool toNeutral = false;  // a gear ask that lands on the detent rather than on a gear
    switch (in.action) {
        case Action::kUp:
            // Neutral is a detent beside the gear the box is already pinned in, not a rung below it,
            // so the first shift out of it returns that gear. A driver who coasted to a light in N
            // then taps up wants to pull away in first, not to be launched in second.
            request = neutral_ ? clampGear(selected_, gears, cfg) : clampGear(selected_ + 1, gears, cfg);
            break;
        case Action::kDown: {
            // Below first the ladder carries on the way an H-pattern does: first, neutral, reverse.
            // Stopping dead at first left a driver tapping down at a lights asking for the gear they
            // were already in, with the only way to N a binding they had to remember they had.
            const int first = firstGear(gears);
            if (neutral_) {
                if (cfg.allowReverse && gears.reverse >= 0) {
                    request = gears.reverse;
                } else {
                    note_ = "no reverse";
                    noteAge_ = 1200;
                }
            } else if (selected_ <= first) {
                if (cfg.allowNeutral)
                    toNeutral = true;
                else
                    request = clampGear(selected_ - 1, gears, cfg);
            } else {
                request = clampGear(selected_ - 1, gears, cfg);
            }
            break;
        }
        case Action::kGear:
            if (cfg.sequentialOnly) {
                note_ = "sequential only";
                noteAge_ = 1200;
            } else {
                request = clampGear(in.gear, gears, cfg);
                if (in.gear != request) {
                    note_ = "not available";
                    noteAge_ = 900;
                }
            }
            break;
        case Action::kReverse:
            if (!cfg.allowReverse || gears.reverse < 0) {
                note_ = "no reverse";
                noteAge_ = 1200;
            } else {
                request = gears.reverse;
            }
            break;
        case Action::kNeutral:
            toNeutral = cfg.allowNeutral;
            break;
        case Action::kCancelNeutral:
            neutral_ = false;
            break;
        case Action::kNone:
            break;
    }
    if (toNeutral) {
        unconfirmed_ = false;
        neutral_ = true;
        grindGear_ = -1;  // going to neutral abandons a gear being ground into
        pendingGear_ = -1;  // a shift still queued is cancelled by going to neutral
    }
    if (request >= 0) {
        // The verdict belongs to one failed request; the next gear press retries.
        if (unconfirmed_) unconfirmed_ = false;
        pendingGear_ = request;  // a new tap supersedes one still waiting
        pendingAge_ = 0;
    }

    // --- can it happen yet? ---------------------------------------------------------------
    // Refusals drop the request; a shift that merely needs to wait keeps it queued, so a
    // tap is never lost to a shift timer or a slipping clutch.
    if (pendingGear_ >= 0) {
        const int g = pendingGear_;
        const bool isReverse = g == gears.reverse && gears.reverse >= 0;
        if (!known) {
            note_ = "no gearbox data";
            noteAge_ = 1200;
            pendingGear_ = -1;
        } else if (!neutral_ && g == selected_) {
            pendingGear_ = -1;
        } else {
            const float needed = requiredRad(gears, snap, g);
            const float window = cfg.revMatchWindow * snap.topRad;
            const bool pedalOut = torque_ > 1.0f - cfg.clutchNeeded;
            // A speed of under zero means the game would not say, which is not the same as being
            // stopped: refusing every shift because a handle could not be proven is how a mod dies.
            const bool atRest = in.speed >= 0 && in.speed <= cfg.standstillSpeed;

            if (busy) {
                pendingAge_ = 0;  // Waiting on the game's countdown must not expire a queued tap.
            } else if (sinceShift_ * 1000.0f < static_cast<float>(cfg.shiftDelayMs)) {
                pendingAge_ += dt;
            } else if (isReverse && in.speed > cfg.standstillSpeed) {
                // Reverse is a dog gear - nothing in the box will let it take the wheels turning the
                // other way. A car still rolling forward is refused and told to stop, rather than given
                // a gear that would fight it; a speed the game will not say is not a speed moving.
                note_ = "stop first";
                noteAge_ = 1400;
                pendingGear_ = -1;
            } else if (!isReverse && cfg.overRevFactor > 1.0f && needed > snap.topRad * cfg.overRevFactor) {
                note_ = "revs too high";
                noteAge_ = 1400;
                pendingGear_ = -1;
            } else if (atRest && pedalOut && cfg.clutchAtStandstill) {
                // Nothing is spinning up to meet anything: stopped, the only way a gear goes in is the
                // clutch coming apart, so the pedal is asked for here whatever the clutchless and
                // assist settings say. A gearbox forced into gear at rest is a gearbox being broken.
                note_ = "clutch in at a standstill";
                noteAge_ = 1400;
                pendingGear_ = -1;
            } else if (pedalOut && !cfg.clutchlessShifts && !cfg.clutchAssist) {
                note_ = "clutch in";
                noteAge_ = 1000;
                pendingGear_ = -1;
            } else if (grindGear_ == g && !pedalOut) {
                // The pedal arrived after the ask. The clutch does the work the synchros were about to
                // be made to do, so there is nothing left to grind and the gear goes in now.
                grindGear_ = -1;
                grindAge_ = 0;
                accept(g, "clutch in time");
            } else if ((pedalOut && cfg.grindClutchless) || grindGear_ == g) {
                // The pedal was never touched. The gear will still go in - the synchros can do the
                // job, given the time - but it takes the seconds it really takes, it is not quiet,
                // and it is not free. The assist is deliberately left out of this: a pedal worked by
                // LSW is the one thing that would make the shift cost nothing after all.
                if (grindGear_ != g) {
                    grindGear_ = g;
                    grindAge_ = 0;
                }
                grindAge_ += dt;
                pendingAge_ += dt;
                cmd.grinding = true;
                cmd.grindShare = clamp01(grindAge_ / (cfg.grindSeconds > 0.05f ? cfg.grindSeconds : 0.05f));
                note_ = "grinding";
                noteAge_ = 600;
                if (grindAge_ >= cfg.grindSeconds) {
                    grindGear_ = -1;
                    grindAge_ = 0;
                    accept(g, isReverse ? "reverse" : "forced through");
                }
            } else if (pedalOut && cfg.clutchAssist) {
                // LSW works the pedal itself: the assist opens the drivetrain, so the next frame the
                // gear goes in through the clutch rather than through the synchros. Only reached with
                // grinding switched off, which is the point of the row on the clutch screen.
                assistTimer_ = atLeast(assistTimer_, 0.25f);
                pendingAge_ += dt;
            } else if (!isReverse && cfg.revMatch && pedalOut && g > selected_ &&
                       snap.engineRad - needed > window) {
                // Without the clutch there is nothing to slip, so the matching is done by
                // waiting for the revs to fall into range before the box is asked for it.
                pendingAge_ += dt;
                if (pendingAge_ > 1.0f) accept(g, "forced");
            } else {
                const bool usedAssist = assistTimer_ > 0;
                const bool wasNeutral = neutral_;
                accept(g, usedAssist ? "clutch assisted"
                           : isReverse ? "reverse"
                           : wasNeutral ? "back in gear" : "");
            }
            // A grind is the shift happening slowly, not a request that has gone stale.
            if (pendingGear_ == g && grindGear_ != g && pendingAge_ > 1.5f) {
                pendingGear_ = -1;
                grindGear_ = -1;
                grindAge_ = 0;
                note_ = "missed";
                noteAge_ = 1200;
            }
        }
    }

    // --- what the gearbox should do this step ---------------------------------------------
    // The window covers the gear the box is standing in until it has actually moved, so the game always
    // finds itself allowed to be where it is - and closes to the gear the driver picked once it is there.
    int low = 0, high = 0;
    pinRange(gears, snap, low, high);
    cmd.pin = true;
    cmd.target = selected_;
    cmd.low = low;
    cmd.high = high;
    cmd.torque = torque_;
    cmd.analogClutch = true;
    cmd.display = neutral_ ? Display::kNeutral
                          : (selected_ == gears.reverse && gears.reverse >= 0 ? Display::kReverse
                                                                              : Display::kDigit);
    cmd.displayGear = selected_;
    cmd.cutTorque = neutral_ || torque_ <= 0.001f ||
                    (!cfg.engineBraking && in.throttle < 0.02f && in.speed > 1.0f);
    if (cmd.cutTorque) cmd.torque = 0;
    // Part way through a grind the box is only holding some of what it is being asked to pass, which
    // is what makes the car squat and the revs hang instead of pulling.
    if (cmd.grinding) cmd.torque *= 0.45f;
    cmd.dumping = dumpHold_ > 0;


    if (known && !neutral_ && hasRatio(gears, snap.engaged)) {
        const float locked = requiredRad(gears, snap, snap.engaged);
        cmd.slip = torque_ >= 0.999f ? 0.0f : clamp01(std::fabs(snap.engineRad - locked) / snap.topRad);
    }

    // A failed shift must not leave the box pinned to a gear it never meshed.
    // Whether the box is short of the gear the driver has. The ladder adds the box's own claim that a
    // change is already running and waits that out - writing into a shift the game is making is not LSW's
    // business. A box that has already told LSW what it needs is not asking permission to be shifted.
    // Reverse is the one order the standing pin cannot deliver, and it used to be shut out of the one that
    // can. The gear sits below first and the driver is stopped with their foot on the pedal to get it in at
    // all, so both of `shortBox`'s conditions excluded it: `selected_ >= firstGear` and the clutch-out term.
    // A reverse tap therefore went out on the plain order, which is the shape a live box was watched
    // ignoring, and the plate kept the gear it was already in - the report was "reverse just hangs". The log
    // of the ride agreed: `reverse - asked 0, in 6 wanting 1, allowed 0..6`, a gear LSW had asked for and
    // never told the box to want. The window a reverse ask closes is [reverse, reverse], which is what makes
    // the game's own end-of-update clamp put the car there, so the exception earns its risk - and it stays
    // confined to the one gear that has no other route. Whether a shift made with the pedal down should be
    // run by the ask in general is a separate question and is not decided here.
    const bool toReverse = gears.reverse >= 0 && selected_ == gears.reverse;
    const bool shortBox = snap.valid && !neutral_ && !cmd.grinding && !stalled_ &&
                          (selected_ >= firstGear(gears) || toReverse) && snap.engaged >= 0 &&
                          snap.engaged != selected_ &&
                          (toReverse || torque_ >= 1.0f - cfg.clutchNeeded);
    const bool ordered = shortBox && !busy;
    orderAge_ = ordered ? orderAge_ + dt : 0.0f;
    wantAge_ = shortBox ? wantAge_ + dt : 0.0f;
    const float patience = atLeast(cfg.shiftPatience, 0.5f);

    // --- asking the box in the one language it answers ---------------------------------------
    // The window above lets the box reach the gear; it has never made the box take it. A live ride said so
    // outright: not one order meshed while the driver's gear sat inside what the box already allowed, and the
    // changes that did arrive were the game's own controller reaching its own choices through an open window.
    // The gearbox that works answers a different question: both limits closed on the gear the driver picked,
    // for the length of one update only, handed back at its return. The update clamps its wanted into the
    // window it was given, so a closed one ends that argument before it starts - the box shifts to the pin
    // with its own clutch, countdown and torque cut. Closed *and* transient, because a box left between
    // updates with its physical gear outside its own range is the state that once sat a car out for 77
    // seconds; the window lives inside the update or it does not exist.
    if (shortBox) {
        const int askFirst = firstGear(gears);
        // The gear is closed on the pin; only at first does the box's own reverse stay reachable below it,
        // the way the reference build leaves it - and only when reverse actually sits below first, because a
        // window whose floor is above its ceiling asks the update to clamp into nothing.
        cmd.low = (selected_ == askFirst && gears.reverse >= 0 && gears.reverse < askFirst)
                      ? gears.reverse
                      : selected_;
        cmd.high = selected_;
        if (cmd.low < 0) cmd.low = 0;
        cmd.askPin = true;
    }

    // --- asking the box the questions first ------------------------------------------------
    // Each rung gets one patience to answer; a successful rung is remembered for subsequent shifts.
    if (askSlot_ >= 0 && !neutral_ && snap.engaged == selected_) {
        prefer_ = askAt(prefer_, askSlot_);
        askSlot_ = -1;
        askAge_ = 0;
        orderAge_ = 0;
        cmd.answered = true;
        cmd.ask = prefer_;  // which question the box answered, for the log
        standing_ = true;   // from the next shift on, this is how the box is driven rather than tried
        note_ = "gearbox unblocked";
        noteAge_ = 1500;
    }
    // --- the answer a box already gave, applied as the order goes out ---------------------------
    // A gearbox that needed asking needs asking every time, so once one has answered the same writes go
    // out with the gear instead of one patience later: the countdown is started the frame the order lands
    // and, on a rung that presses the game's clutch, the press is held only while the box is still short
    // of the gear it was sent to. Nothing here raises a stuck note - on this path the plate is telling the
    // truth, the shift is being asked for the way the box takes it.
    if (standing_ && !unconfirmed_ && shortBox && wantAge_ <= patience) {
        const Ask& a = kAsks[prefer_];
        // Started, not held: the write goes in at the front of the change only, and then the box is left to
        // run its own countdown down. Both numbers are written there, including the nought that ends one -
        // which is the answer a Vice City motorcycle gave in play, and a rung that is only applied after the
        // box has been believed mid-shift for a patience is a shift that still costs two of them.
        if (wantAge_ < 0.05f) cmd.shiftTimer = a.timer;
        cmd.pressClutch = a.clutch;
        cmd.standing = true;
    }
    if (!unconfirmed_ && snap.valid) {
        if (askSlot_ < 0 && orderAge_ >= patience) {
            askSlot_ = 0;
            askAge_ = 0;
        } else if (askSlot_ >= 0) {
            askAge_ += dt;
            if (askAge_ >= patience) {
                ++askSlot_;
                askAge_ = 0;
                if (askSlot_ >= kAskCount) {
                    askSlot_ = -1;
                    unconfirmed_ = true;
                    selected_ = snap.engaged;
                    neutral_ = false;
                    orderAge_ = 0.0f;
                    pendingGear_ = -1;
                    grindGear_ = -1;
                    grindAge_ = 0;
                    lugTimer_ = 0;
                }
            }
        }
    }
    if (askSlot_ >= 0) {
        const int rung = askAt(prefer_, askSlot_);
        const Ask& a = kAsks[rung];
        // A countdown is started, not held: the timer is written at the front of the dwell only, so a box
        // that ticks it inside the update can still reach nought. The zero is for one that stopped short.
        if (askAge_ < 0.05f) cmd.shiftTimer = a.timer;
        cmd.pressClutch = a.clutch;
        cmd.ask = rung;
        if (!cmd.grinding) {
            // Not "stuck". A box that has not meshed yet while LSW is working through what makes it mesh is a
            // box being asked, and the live log of a real ride showed the difference mattering: the gear
            // arrived, seconds later than `shift_patience` and without any rung being credited with it, and the
            // plate had already called the shift broken. `gearbox not answering`, below, is the claim that
            // something is wrong, and it is only made once there is nothing left to ask.
            note_ = "asking the gearbox";
            noteAge_ = 400;
        }
    }
    // --- the driver's pedal reaches the box --------------------------------------------------
    // Everything above is LSW's own model of a clutch, and the gearbox does not read it. A box asked to change
    // with its own clutch engaged does not change, which is what two rides in a row looked like: `clutch
    // pressed 0 / lifted 0` across thousands of updates and a transmission that never meshed past the gear it
    // first took, while the driver was holding the pedal down the whole time. The press used to belong to the
    // questions above alone, so the first shift of a car cost two patiences and the ones after it were luck.
    // A frame that stops asking hands the field back by itself, so letting go, a give-up and getting out each
    // release it (§2).
    //
    // Two things make the press a change and not a standing state, and both came from the same ride.
    // `reaching` is the box standing somewhere other than the gear the driver holds - or the box saying a
    // change is running, since by then the driver's foot is halfway through a shift. Without it, a held pedal
    // writes the game's commanded clutch open for every update of the ride: the drivetrain never joins, the
    // revs climb with nothing behind them, and the engine goes out at the lights. `shortBox` cannot be reused
    // here, because it asks for the clutch to be out - and gating the pedal on the clutch being out is a press
    // that refuses itself. That same term is why a driver holding the pedal while tapping a gear hears nothing
    // back: with the clutch in, the questions below stop going out and the plain order takes over, and the
    // plain order is the shape batch 25 watched a live box refuse. Untying that knot means deciding which of
    // the two paths owns a shift made with the pedal down, and it is not decided here. Reverse, which had no
    // other route at all, is excepted above.
    // The second is the analog tier. There the box has been shown to read LSW's own clutch float, and that
    // float is already the driver's pedal, graduated - which is what makes a half-taken pedal slip. Forcing
    // the game's commanded clutch to nought on top of it replaces a slipping clutch with an open one, so the
    // pedal reaches the box directly only where nothing else is carrying it. The ladder's own press is not
    // gated this way: that one is a question with a time on it, asked precisely to find out whether a box
    // needs it, and it hands the field back one patience later.
    const bool reaching = snap.valid && !neutral_ && !stalled_ && selected_ >= firstGear(gears) &&
                          snap.engaged >= 0 && (snap.engaged != selected_ || busy);
    if (!unconfirmed_ && reaching && !in.analogTier && shaped > clamp01(cfg.bitePoint))
        cmd.pressClutch = true;
    // Neutral is a drivetrain that is taken apart, and cutting the torque only says LSW is not asking for
    // any: the box is still sat in a gear with its own clutch closed, which is where a stopped car in N
    // creeps from. Opening the game's commanded clutch is the difference between a gate nobody is pushing on
    // and a car that is actually free - and it is the one thing this layer can do about the driver's ask of
    // "hold it when I'm stopped and revving", since LSW has no way to press the game's brake for them.
    if (neutral_ && !stalled_ && snap.valid) cmd.pressClutch = true;
    if (unconfirmed_) {
        note_ = "gearbox not answering - holding gear";
        noteAge_ = 3000;
        cmd.unconfirmed = true;
        cmd.pin = true;
        cmd.target = selected_;
        cmd.low = selected_;
        cmd.high = selected_;
        cmd.shiftTimer = -1.0f;
        cmd.pressClutch = false;
        cmd.ask = -1;
        cmd.standing = false;
        cmd.analogClutch = false;
        cmd.torque = 1;
        cmd.cutTorque = false;
        cmd.slip = 0;
        cmd.display = selected_ == gears.reverse && gears.reverse >= 0 ? Display::kReverse : Display::kDigit;
        cmd.displayGear = selected_;
    }

    // --- does the engine die? ----------------------------------------------------------------
    // Held against the wheels: stopped, in gear, the pedal let all the way out, no throttle. Every
    // set of lights produces this case, so it is timed rather than left to the starved-rev test below,
    // which needs the drivetrain constant first and therefore says nothing about a car that has only
    // just been started.
    const bool settledGear = known && snap.engaged == selected_;
    const bool lugging = cfg.stalling && !stalled_ && settledGear && !neutral_ && !busy && !unconfirmed_ &&
                         in.speed >= 0 && in.speed <= cfg.standstillSpeed &&
                         selected_ >= firstGear(gears) && torque_ >= 0.85f &&
                         in.throttle < cfg.stallThrottle;
    lugTimer_ = lugging ? lugTimer_ + dt : 0;

    if (cfg.stalling && settledGear && !busy && !neutral_ && !unconfirmed_ && torque_ >= cfg.stallGrip &&
        in.throttle < cfg.stallThrottle) {
        const float needed = requiredRad(gears, snap, selected_);
        // Reverse is exempt, and not by accident: it is a dog gear, so the engine speed a locked clutch would
        // force on it at a standstill sits below idle by construction and the test would fire the moment the
        // gear meshed. `lugging` and `dumpedAtRest` below and above already carry that guard; this one leaked,
        // and a live ride showed what that reads as - `reverse - asked 0`, then `stalled - asked 0, in 0
        // wanting 0`, the box arrived and the engine died, which is the report "reverse isn't working".
        const bool starved = known && calib_ > 1e-5f && selected_ >= firstGear(gears) &&
                             needed < snap.idleRad * cfg.stallRpmFactor;
        const bool dumpedAtRest = calib_ <= 1e-5f && known && in.speed < 0.4f && dumpTimer_ > 0 &&
                                  selected_ >= firstGear(gears);
        if (starved || dumpedAtRest || lugTimer_ > 0.7f) {
            stalled_ = true;
            stallTimer_ = 0;
            lugTimer_ = 0;
            pendingGear_ = -1;
            grindGear_ = -1;
            grindAge_ = 0;
            cmd.stalled = true;
            cmd.cutTorque = true;
            cmd.torque = 0;
            note_ = "stalled";
            noteAge_ = 2000;
        }
    }

    // --- does the game pull away in reverse? ---------------------------------------------------
    // Measured, never assumed: reverse is meshed, the clutch is up, the driver's foot is on the gas, and the
    // car has not moved. Two live rides showed that exact state sitting still - the box in 0, `allowed 0..0`,
    // grip 100%, throttle 1.00, revs at idle - and the only thing that ever moved either car was the brake,
    // which is the control GTA VI reverses with. Nothing in ViceHook 0.3.3 writes a control *into* the game
    // (§9), so LSW cannot press it for them and will not forge an axis they are not on; what it can do is
    // stop leaving a driver holding a gas that does nothing. The wait is long enough that a car creeping off
    // in reverse never sees it, and it is reported once per attempt rather than every frame of one.
    constexpr float kReverseWait = 1.5f;  // seconds of full torque, gas down and no motion
    const bool reverseSet = known && gears.reverse >= 0 && selected_ == gears.reverse &&
                            snap.engaged == gears.reverse && !neutral_ && !stalled_ && !busy &&
                            !unconfirmed_ && grindGear_ < 0 && torque_ >= 0.999f && in.throttle >= 0.5f &&
                            in.speed >= 0 && in.speed <= cfg.standstillSpeed;
    if (reverseSet) {
        revQuiet_ += dt;
        if (!revTold_ && revQuiet_ >= kReverseWait && noteAge_ <= 0) {
            note_ = "reverse - hold the brake to pull away";
            noteAge_ = 2500;
            revTold_ = true;
        }
    } else {
        revQuiet_ = 0;
        revTold_ = false;
    }

    cmd.note = noteAge_ > 0 ? note_ : "";
    return cmd;
}

}  // namespace lsw::sim

// Unit tests for the driving model: the clutch, the gear choices, the refusals and
// the stall. No game, no SDK - pure numbers in, commands out.
//
//   cl /std:c++17 /EHsc /W4 /Fe:build/test_sim.exe tests/test_sim.cpp src/lsw_sim.cpp
#include <cmath>
#include <cstdio>
#include <cstring>

#include "../src/lsw_sim.h"

namespace {

using namespace lsw::sim;

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "[ok]  " : "[FAIL]", what);
    if (!ok) ++g_failures;
}

bool near(float a, float b, float tol = 0.02f) { return std::fabs(a - b) <= tol; }

// A typical road car from SPEC.md: seven indices, reverse 0, first 1, top 6.
Gears roadCar() {
    Gears g;
    g.count = 7;
    g.first = 1;
    g.reverse = 0;
    g.top = 6;
    g.ratio[0] = -3.2f;
    g.ratio[1] = 3.6f;
    g.ratio[2] = 2.4f;
    g.ratio[3] = 1.8f;
    g.ratio[4] = 1.4f;
    g.ratio[5] = 1.1f;
    g.ratio[6] = 0.9f;
    g.fromGame = true;
    return g;
}

// The motorcycle from a real session's profile: six indices, no reverse anywhere, and its first gear at
// index 0. On a car, index 0 is reverse; this box has nothing below its first gear at all.
Gears motorBike() {
    Gears g;
    g.count = 6;
    g.first = 0;
    g.reverse = -1;
    g.top = 5;
    const float r[6] = {2.59f, 2.06f, 1.74f, 1.46f, 1.19f, 1.0f};
    for (int i = 0; i < 6; ++i) g.ratio[i] = r[i];
    g.fromGame = true;
    return g;
}

struct World {
    Gears gears = roadCar();
    Config cfg;
    Sim sim;
    Snapshot snap;
    Input in;

    World() {
        snap.valid = true;
        snap.idleRad = 78.54f;   // 750 rpm
        snap.topRad = 628.3f;    // 6000 rpm
        snap.engaged = 2;
        snap.wanted = 2;
        snap.engineRad = 300.0f;
        in.inVehicle = true;
        in.manual = true;
        // Rolling, because nearly every test here is about a gear change: at a standstill the model
        // asks for the clutch before it will move the box at all, which is its own test below.
        in.speed = 24.0f;
    }

    // Step for `seconds`, firing the pending action once, like a tap would.
    Command drive(float seconds, float dt = 1.0f / 60.0f) {
        Command c;
        const int n = static_cast<int>(seconds / dt + 0.5f);
        for (int i = 0; i < n; ++i) {
            c = sim.step(dt, gears, snap, in, cfg);
            in.action = Action::kNone;
        }
        return c;
    }

    Command clutchIn(float seconds = 0.8f) { return press(1.0f, seconds); }
    Command clutchOut(float seconds = 0.8f) { return press(0.0f, seconds); }

  private:
    Command press(float pedal, float seconds) {
        in.clutch = pedal;
        return drive(seconds);
    }
};

struct ShiftWent {
    int asked = -1;     // the first ladder question LSW put on the table, -1 if it asked none
    int answered = -1;  // and the one the box actually moved for, -1 if it moved without one
    int frames = -1;    // how far into the change the box was believed to have arrived
    bool noted = false; // whether the plate was told LSW was working on the change
    bool blamed = false; // whether anything on the plate called the change a failure instead
};

// One gear change on a box that only runs it with the game's own commanded-clutch field pressed in. The
// mod's behaviour differs before and after it learns that, so the same routine is asked twice and the two
// answers compared: pressing in the test stands for the box following the order it already had.
ShiftWent pressShift(World& w) {
    w.clutchIn();
    w.in.action = Action::kUp;
    w.drive(0.3f);
    w.snap.wanted = w.sim.selected();
    w.snap.shifting = true;
    w.clutchOut(1.0f);
    ShiftWent out;
    for (int i = 0; i < 60 * 30; ++i) {
        Command c = w.drive(1.0f / 60.0f);
        if (out.asked < 0 && c.ask >= 0) out.asked = c.ask;
        if (c.note && std::strstr(c.note, "asking the gearbox")) out.noted = true;
        if (c.note && (std::strstr(c.note, "stuck") || std::strstr(c.note, "not answering"))) out.blamed = true;
        if (c.pressClutch) {
            // the box follows the order it already had once its clutch is in
            w.snap.engaged = w.snap.wanted;
            w.snap.shifting = false;
            out.answered = c.ask;
            out.frames = i;
            break;
        }
        if (c.unconfirmed) break;
    }
    return out;
}

}  // namespace

int main() {
    std::printf("lsw_sim\n");

    // --- the automatic gearbox is left alone -----------------------------------------
    {
        World w;
        w.in.manual = false;
        Command c = w.drive(0.2f);
        check(!c.pin && !c.cutTorque && c.display == Display::kOff,
              "with manual mode off the model touches nothing");
    }

    // --- the bite point ---------------------------------------------------------------
    {
        Config cfg;
        check(near(torqueCapacity(cfg, 0.0f), 1.0f, 0.001f), "clutch out holds full torque");
        check(near(torqueCapacity(cfg, 0.30f), 1.0f, 0.001f), "at the bite point it still holds");
        check(near(torqueCapacity(cfg, 0.47f), 0.5f, 0.06f), "half way through the bite it slips");
        check(near(torqueCapacity(cfg, 0.64f), 0.0f, 0.001f), "past the bite it holds nothing");
        check(near(torqueCapacity(cfg, 1.0f), 0.0f, 0.001f), "fully in holds nothing");
        bool monotonic = true;
        float previous = 1.1f;
        for (int i = 0; i <= 20; ++i) {
            float t = torqueCapacity(cfg, i / 20.0f);
            if (t > previous + 1e-6f) monotonic = false;
            previous = t;
        }
        check(monotonic, "grip only ever falls as the pedal goes down");
        Config late;
        late.bitePoint = 0.6f;
        check(near(torqueCapacity(late, 0.4f), 1.0f, 0.001f), "a high bite point engages to 0.6");
    }

    // --- the pedal is rate limited, so a button feels like a foot ----------------------
    {
        World w;
        w.drive(0.1f);
        w.in.clutch = 1.0f;
        w.drive(0.2f);
        check(near(w.sim.clutchPosition(), 0.34f), "held for 0.2s the pedal is 0.34 down");
        w.drive(0.6f);
        check(near(w.sim.clutchPosition(), 1.0f, 0.001f), "held long enough it reaches the floor");
        w.in.clutch = 0.0f;
        w.drive(0.2f);
        check(near(w.sim.clutchPosition(), 0.54f), "released, it comes back at its own rate");
        check(w.sim.torqueFraction() < 0.35f && w.sim.torqueFraction() > 0.0f,
              "and torque starts to come back through the bite");
    }

    // --- adopting the gear the car is already in ---------------------------------------
    {
        World w;
        Command c = w.drive(0.1f);
        check(w.sim.selected() == 2, "manual on adopts the gear the box is in");
        check(c.pin && c.low == 2 && c.high == 2, "above first gear both limits sit on the chosen gear");
    }
    {
        World w;
        w.snap.engaged = 1;
        Command c = w.drive(0.1f);
        check(c.pin && c.low == 0 && c.high == 1,
              "in first the floor stays at reverse, so backing up still works");
    }
    {
        World w;
        w.snap.engaged = 4;
        Command c = w.drive(0.1f);
        check(w.sim.selected() == 4, "adopts fourth");
        check(c.low == 4 && c.high == 4, "fourth pins both limits to itself");
    }

    // --- upshifts and downshifts -------------------------------------------------------
    {
        World w;
        w.snap.engaged = 3;
        w.drive(0.3f);
        w.clutchIn();
        Command c;
        w.in.action = Action::kUp;
        c = w.drive(0.05f);
        check(w.sim.selected() == 4, "clutch in, a tap up shifts");
        check(c.pin && c.low == 3 && c.high == 4 && c.display == Display::kDigit && c.displayGear == 4,
              "and while the box is still standing in third the window covers the journey");
        w.snap.engaged = 4;  // the game's own gearbox arrives
        c = w.drive(0.2f);
        check(c.low == 4 && c.high == 4, "and closes behind it once it has");
        w.in.action = Action::kDown;
        w.drive(0.3f);
        check(w.sim.selected() == 3, "a tap down shifts back");
        check(w.sim.torqueFraction() == 0.0f, "while the pedal is held nothing is transmitted");
    }

    // --- a box that is asked for a gear it is not in keeps both doors open ------------------
    {
        // The failure a driver ran into and described as "second gear bogs down and it won't downshift
        // after that": LSW pinned the box to the gear it had been asked for, the game never completed the
        // change, and a gearbox standing in first while only allowed second is a state it cannot drive
        // from. The window has to cover where the box actually is until it moves.
        World w;
        w.snap.engaged = 1;
        w.snap.wanted = 1;
        w.drive(0.3f);
        w.clutchIn();
        w.in.action = Action::kUp;
        Command c = w.drive(0.05f);
        check(w.sim.selected() == 2, "the tap up is taken");
        w.snap.wanted = 2;  // the box has been told, and is going nowhere
        w.snap.shifting = true;  // what the bridge derives from those two, and hands the model
        c = w.drive(0.4f);
        check(c.low <= w.snap.engaged && w.snap.engaged <= c.high,
              "the allowed range still contains the gear the box is standing in");
        check(c.low == 1 && c.high == 2, "which here is first through second");
        check(std::strcmp(c.note, "") == 0, "and nothing about it is reported as a refusal");
        // The driver taps down again. The model will not answer while the change is still plausible -
        // that tap is queued, not thrown - but a box claiming the same shift for longer than the shift
        // can possibly take has stopped, and the next tap is honoured.
        w.in.action = Action::kDown;
        w.drive(0.4f);
        check(w.sim.selected() == 2, "inside the patience, the box is believed and the tap waits");
        c = w.drive(2.0f);
        check(w.sim.selected() == 1, "past it, the same tap moves the box back to where it is");
        check(c.low == 0 && c.high == 1,
              "and the window that closes is the one first always had: reverse beneath it");
    }
    {
        // Believing the gearbox for a second and a half is the default; a driver can ask for more or less
        // of it, and patience of a quarter second gives the jammed box straight back.
        World w;
        w.cfg.shiftPatience = 0.25f;
        w.snap.engaged = 1;
        w.snap.wanted = 1;
        w.drive(0.3f);
        w.clutchIn();
        w.in.action = Action::kUp;
        w.drive(0.05f);
        w.snap.wanted = 2;
        w.snap.shifting = true;
        w.in.action = Action::kDown;
        w.drive(0.4f);
        check(w.sim.selected() == 1, "and a short patience answers sooner");
    }

    // --- the shift delay holds the next one off ----------------------------------------
    {
        World w;
        w.snap.engaged = 3;
        w.drive(0.3f);
        w.clutchIn();
        w.in.action = Action::kUp;
        w.drive(0.02f);
        check(w.sim.selected() == 4, "first shift accepted");
        w.in.action = Action::kUp;
        w.drive(0.03f);
        check(w.sim.selected() == 4, "immediately after, the second is held off");
        w.in.action = Action::kUp;
        w.drive(0.2f);
        check(w.sim.selected() == 5, "once the delay passes it goes");
    }

    // --- direct gear selection, and the switches that limit it --------------------------
    {
        World w;
        w.snap.engaged = 2;
        w.drive(0.3f);
        w.clutchIn();
        w.in.action = Action::kGear;
        w.in.gear = 6;
        w.drive(0.05f);
        check(w.sim.selected() == 6, "selecting sixth directly works");
        w.cfg.sequentialOnly = true;
        w.in.action = Action::kGear;
        w.in.gear = 2;
        Command c = w.drive(0.3f);
        check(w.sim.selected() == 6, "sequential only ignores direct selection");
        check(std::strcmp(c.note, "sequential only") == 0, "and says why");
        w.in.action = Action::kDown;
        w.drive(0.4f);
        check(w.sim.selected() == 5, "sequential up and down still work");
    }
    {
        World w;
        w.snap.engaged = 2;
        w.drive(0.3f);
        w.cfg.gearLimit = 3;
        w.clutchIn();
        w.in.action = Action::kUp;
        w.drive(0.4f);
        check(w.sim.selected() == 3, "the vehicle gear limit caps the top");
        w.in.action = Action::kUp;
        w.drive(0.4f);
        check(w.sim.selected() == 3, "and stays there");
    }
    {
        World w;
        w.snap.engaged = 6;
        w.drive(0.3f);
        w.clutchIn();
        w.in.action = Action::kUp;
        w.drive(0.5f);
        check(w.sim.selected() == 6, "no shifting past the top gear");
    }

    // --- reverse ------------------------------------------------------------------------
    {
        World w;
        w.snap.engaged = 2;
        w.drive(0.3f);
        w.clutchIn();
        w.in.action = Action::kReverse;
        Command c = w.drive(0.3f);
        check(w.sim.selected() == 2 && std::strcmp(c.note, "stop first") == 0,
              "reverse is refused while the car is still rolling forward");
        w.in.speed = 0.2f;  // a dog gear takes the wheels stopped, and only then
        w.in.action = Action::kReverse;
        c = w.drive(0.3f);
        check(w.sim.selected() == 0, "once stopped with the pedal in it goes");
        check(c.display == Display::kReverse, "and shown as R");
        // Reverse used to be the one order that never reached the box. It sits below first and, stopped, it
        // is taken with the pedal down - and both of those facts failed the two conditions of the closed ask,
        // so a reverse tap went out on the plain standing pin, which is the shape a live box was watched
        // ignoring while its own controller wanted somewhere else. Being asked is the only way this model has
        // of being obeyed, so reverse is excepted from both conditions and closes on the gear the driver picked.
        check(c.askPin && c.low == 0 && c.high == 0,
              "and the order is a closed window on reverse, not a pin the box is free to ignore");
        w.snap.engaged = 0;
        w.in.action = Action::kNone;
        c = w.drive(0.3f);
        check(c.low == 0 && c.high == 0, "and closes onto reverse alone once the box has arrived");
        w.in.action = Action::kUp;
        w.drive(0.4f);
        check(w.sim.selected() == 1, "a tap up from reverse goes to first");
    }
    {
        // Reverse is a dog gear, and stopped it forces an engine speed below idle on a locked clutch by
        // construction. The starvation test used to read that as a stall, which is the live log's `reverse -
        // asked 0` followed immediately by `stalled - asked 0, in 0 wanting 0` - the box arrived, the pedal came
        // back up and the engine died, and the driver's report was "reverse isn't working". First gear is not
        // exempt, so the control below runs the identical rig and differs only in which gear the box is standing
        // in once the pedal comes up. Take the guard out of `starved` and the reverse check fails fifteen frames
        // in, with the first-gear control passing.
        auto dumpAtStandstill = [](bool toReverse, int& steps, int& landed) {
            World w;
            w.snap.engaged = 3;
            w.snap.wanted = 3;
            w.in.speed = 26.0f;
            w.in.throttle = 1.0f;
            w.drive(1.0f);   // the calibration only learns while locked up, moving and under power
            w.clutchIn();    // pedal down before the wheels stop, or the gear in hand stalls it on its own
            w.in.speed = 0.0f;
            w.in.throttle = 0.0f;
            w.drive(0.6f);   // let the model's own speed settle onto the standstill it is being judged at
            const int want = toReverse ? w.gears.reverse : 1;
            for (int i = 0; i < 6 && w.sim.selected() != want; ++i) {
                w.in.action = toReverse ? Action::kReverse : Action::kDown;
                w.drive(0.25f);
                w.snap.engaged = w.snap.wanted = w.sim.selected();  // the box follows the order it was given
            }
            landed = w.sim.selected();
            w.in.action = Action::kNone;
            w.in.clutch = 0.0f;  // the pedal let all the way out, standing still, no throttle
            steps = 0;
            while (steps < 240 && !w.sim.stalled()) {
                w.drive(1.0f / 60.0f);
                ++steps;
            }
            return w.sim.stalled();
        };
        int revSteps = 0, revLanded = -9;
        const bool revDied = dumpAtStandstill(true, revSteps, revLanded);
        check(revLanded == 0, "and the box is stood up in the gear the driver asked for");
        check(!revDied && revSteps == 240, "dumping the clutch standing in reverse does not kill the engine");
        int firstSteps = 0, firstLanded = -9;
        const bool firstDied = dumpAtStandstill(false, firstSteps, firstLanded);
        check(firstLanded == 1, "and the same rig reaches first gear the same way");
        check(firstDied && firstSteps < 240,
              "and stopped in first the same dump does kill it, so the gear is the only thing that differs");
    }
    {
        // Reverse that meshes and never pulls away. Two live rides left the box in 0 with `allowed 0..0`, the
        // clutch up and the gas down for the better part of a minute without either car moving, and the only
        // thing that moved them was the brake - the control GTA VI reverses with, and one ViceHook 0.3.3 cannot
        // press for the driver (§9). So the report is measured rather than assumed: it needs the box in reverse,
        // the clutch up, the gas down and no motion for a second and a half. Take the timer out and the first
        // check fails while the pedal is still coming up; drop the speed term and the control below fails.
        auto meshedInReverse = [](World& w, float speed) {
            w.in.speed = 0.2f;                    // a dog gear takes the wheels stopped, and only then
            w.snap.engaged = w.snap.wanted = 2;
            w.clutchIn();                         // the pedal is down before any gear will go in
            w.in.action = Action::kReverse;
            w.drive(0.3f);
            w.snap.engaged = w.snap.wanted = 0;   // and the box has arrived at the gear it was sent to
            w.in.action = Action::kNone;
            w.in.clutch = 0.0f;                   // the pedal comes back up
            w.in.throttle = 1.0f;                 // and the foot goes down on the gas
            w.in.speed = speed;
        };
        World w;
        meshedInReverse(w, 0.0f);
        int told = -1;
        for (int i = 0; i < 60 * 5; ++i) {
            const Command c = w.drive(1.0f / 60.0f);
            if (told < 0 && c.note && std::strstr(c.note, "hold the brake")) told = i;
        }
        check(told >= 0, "reverse meshed, clutch up and gas down with no motion reports what pulls the car away");
        check(told >= 95, "and only once the wait has elapsed, not while the pedal is still coming up");
        bool cameBack = false;
        for (int i = 0; i < 60 * 3; ++i) {
            const Command c = w.drive(1.0f / 60.0f);
            if (c.note && std::strstr(c.note, "hold the brake")) cameBack = true;
        }
        check(!cameBack, "and it is said once per attempt, not for as long as the car stays stopped");
        // The same rig with wheels turning: a car that pulls away in reverse is never told to hold the brake.
        World v;
        meshedInReverse(v, 0.0f);
        v.drive(1.0f);  // a second of the same stopped state - inside the wait, not past it
        v.in.speed = 3.0f;
        bool toldMoving = false;
        for (int i = 0; i < 60 * 3; ++i) {
            const Command c = v.drive(1.0f / 60.0f);
            if (c.note && std::strstr(c.note, "hold the brake")) toldMoving = true;
        }
        check(!toldMoving, "and a car that does pull away in reverse is never told to hold the brake");
    }
    {
        // The ladder the driver expects from the shift paddles: 3, 2, 1, N, R - and a speed the game
        // will not answer for is still allowed, because refusing everything unverifiable is how a mod
        // loses the car rather than saving it.
        World w;
        w.snap.engaged = 1;
        w.in.speed = 0.2f;
        w.drive(0.2f);
        check(w.sim.selected() == 1, "at the bottom of the ladder the car is in first");
        w.clutchIn();
        w.in.action = Action::kDown;
        Command c = w.drive(0.2f);
        check(w.sim.neutral() && c.display == Display::kNeutral && c.cutTorque,
              "one tap down from first is neutral, not a gear that is not there");
        // Neutral used to be a torque gate over a drivetrain that was still bolted together: the box stayed
        // in first with its own clutch closed, and the window under it still reached reverse - which is how a
        // stopped car in N crept, and how the game's brake detent could walk it backwards.
        check(c.pressClutch, "and neutral takes the box's own clutch apart rather than just declining to drive");
        check(c.low == 1 && c.high == 1, "while the window stops offering the gear below first");
        w.in.action = Action::kUp;
        w.drive(0.2f);
        check(!w.sim.neutral() && w.sim.selected() == 1, "and a tap back up finds first again");
        w.in.action = Action::kDown;
        w.drive(0.2f);
        w.in.action = Action::kDown;
        c = w.drive(0.2f);
        check(!w.sim.neutral() && w.sim.selected() == 0,
              "a second tap down reaches reverse, which is where an H-pattern puts it");
        check(c.display == Display::kReverse, "and the plate says R");
    }
    {
        World w;
        w.snap.engaged = 1;
        w.in.speed = 0.2f;
        w.drive(0.2f);
        w.cfg.allowNeutral = false;
        w.clutchIn();
        w.in.action = Action::kDown;
        w.drive(0.4f);
        check(!w.sim.neutral() && w.sim.selected() == 1,
              "with neutral switched off the ladder stops at first, as the row promises");  // §7
    }
    {
        World w;
        w.gears.reverse = -1;
        w.snap.engaged = 2;
        w.drive(0.3f);
        w.clutchIn();
        w.in.action = Action::kReverse;
        Command c = w.drive(0.3f);
        check(w.sim.selected() == 2 && std::strcmp(c.note, "no reverse") == 0,
              "a vehicle without reverse refuses it");
    }

    // --- over-rev refusal -----------------------------------------------------------------
    {
        World w;
        w.snap.engaged = 2;
        w.snap.engineRad = 600.0f;  // just under the limiter
        w.drive(0.3f);
        w.clutchIn();
        w.in.action = Action::kDown;
        Command c = w.drive(0.3f);
        check(w.sim.selected() == 2, "a downshift that would over-rev is refused");
        check(std::strcmp(c.note, "revs too high") == 0, "and the HUD is told why");
        w.cfg.overRevFactor = 1.6f;
        w.in.action = Action::kDown;
        w.drive(0.5f);
        check(w.sim.selected() == 1, "with a looser limit the same shift goes through");
    }

    // --- rev matching: without the clutch in, the shift waits for the revs to fall -----------
    {
        World w;
        w.snap.engaged = 2;
        w.snap.engineRad = 600.0f;  // third wants 450: still 150 rad/s high
        w.cfg.clutchlessShifts = true;
        w.drive(0.3f);
        w.in.action = Action::kUp;
        w.drive(0.4f);
        check(w.sim.selected() == 2, "a clutchless upshift waits while the revs are above the window");
        w.snap.engineRad = 340.0f;  // now inside it
        w.drive(0.3f);
        check(w.sim.selected() == 2, "and it is the grind, not the revs, that decides when it goes in");
        w.drive(2.9f);
        check(w.sim.selected() == 3, "once the synchros have had their seconds it shifts");
    }
    {
        World w;
        w.snap.engaged = 2;
        w.snap.engineRad = 600.0f;
        w.cfg.clutchlessShifts = true;
        w.drive(0.3f);
        w.in.action = Action::kUp;
        w.drive(1.1f);
        Command c = w.drive(0.05f);
        check(w.sim.selected() == 2, "a grind is still going a second in");
        check(std::strcmp(c.note, "grinding") == 0, "and the gauge says what it is doing");
        check(!c.cutTorque && c.torque < 0.6f, "and the box is only holding part of the torque");
        w.drive(2.0f);
        check(w.sim.selected() == 3, "and it goes in when the seconds are up");
    }
    {
        World w;
        w.snap.engaged = 2;
        w.snap.engineRad = 600.0f;
        w.cfg.clutchlessShifts = true;
        w.cfg.revMatch = false;
        w.drive(0.3f);
        w.in.action = Action::kUp;
        w.drive(3.2f);
        check(w.sim.selected() == 3, "rev matching can be switched off");
    }
    {
        World w;
        w.snap.engaged = 2;
        w.snap.engineRad = 600.0f;
        w.cfg.clutchlessShifts = true;
        w.drive(0.3f);
        w.clutchIn();
        w.in.action = Action::kUp;
        w.drive(0.3f);
        check(w.sim.selected() == 3, "with the clutch in, matching is not needed and nothing waits");
    }

    // --- shifting without the clutch ---------------------------------------------------------
    {
        World w;
        w.snap.engaged = 3;
        w.snap.engineRad = 300.0f;
        w.cfg.clutchAssist = false;
        w.drive(0.3f);
        w.in.action = Action::kUp;
        Command c = w.drive(0.3f);
        check(w.sim.selected() == 3, "foot off the clutch, the shift is refused by default");
        check(std::strcmp(c.note, "clutch in") == 0, "and the HUD says so");
        w.cfg.clutchlessShifts = true;
        w.in.action = Action::kUp;
        w.drive(3.2f);
        check(w.sim.selected() == 4, "with clutchless shifting on it goes anyway");
    }
    {
        World w;
        w.snap.engaged = 3;
        w.snap.engineRad = 300.0f;
        w.cfg.clutchlessShifts = false;
        w.cfg.clutchAssist = true;
        // The assist is what this block is about, and a grind would go through it: with grinding on,
        // an untouched pedal means the synchros, not the clutch, so it is switched off here.
        w.cfg.grindClutchless = false;
        w.drive(0.3f);
        w.in.action = Action::kUp;
        Command c = w.drive(0.12f);
        check(w.sim.selected() == 4, "the clutch assist shifts on the driver's behalf");
        check(std::strcmp(c.note, "clutch assisted") == 0, "and reports it");
        check(c.cutTorque, "the assist opens the drivetrain for the shift");
    }

    // --- a shift made without the pedal is paid for, and a standstill needs the pedal ---------
    {
        World w;
        w.snap.engaged = 3;
        w.snap.engineRad = 300.0f;
        w.cfg.clutchlessShifts = true;
        w.drive(0.3f);
        w.in.action = Action::kUp;
        Command c = w.drive(0.4f);
        check(c.grinding, "the model says it is grinding");
        check(w.sim.selected() == 3, "and the gear is not in yet");
        w.drive(2.7f);
        check(w.sim.selected() == 4, "the gear goes in when the seconds are up");
    }
    {
        // The assist exists to work the clutch, so a shift it makes is a shift with the clutch apart.
        // It must not become a way to change gear with the pedal never touched and pay nothing.
        World w;
        w.snap.engaged = 3;
        w.snap.engineRad = 300.0f;
        w.drive(0.3f);
        w.in.action = Action::kUp;
        w.drive(0.4f);
        check(w.sim.selected() == 3, "the clutch assist does not shift past a grind");
        w.drive(2.7f);
        check(w.sim.selected() == 4, "and the gear arrives on the grind's own clock");
    }
    {
        World w;
        w.snap.engaged = 3;
        w.snap.engineRad = 300.0f;
        w.drive(0.3f);
        w.in.action = Action::kUp;
        w.drive(0.4f);
        w.clutchIn(0.4f);
        check(w.sim.selected() == 4, "the pedal arriving during a grind ends it");
    }
    {
        World w;
        w.snap.engaged = 3;
        w.snap.engineRad = 300.0f;
        w.in.speed = 0.0f;
        w.cfg.clutchlessShifts = true;
        w.cfg.clutchAssist = true;
        w.cfg.grindClutchless = false;  // so this block tests the refusal and nothing else
        w.drive(0.3f);
        w.in.action = Action::kUp;
        Command c = w.drive(0.3f);
        check(w.sim.selected() == 3, "stopped, a gear is refused without the clutch");
        check(std::strcmp(c.note, "clutch in at a standstill") == 0, "and the gauge says why");
        w.in.speed = 24.0f;
        w.in.action = Action::kUp;
        w.drive(0.3f);
        check(w.sim.selected() == 4, "rolling again, the same tap goes through");
    }
    {
        World w;
        w.snap.engaged = 1;
        w.snap.engineRad = 60.0f;  // being held below idle by the wheels
        w.in.speed = 0.0f;
        w.cfg.clutchAssist = false;
        w.drive(0.9f);
        check(w.sim.stalled(), "stopped in gear with the pedal out, the engine stops");
    }

    // --- the clutch dump ------------------------------------------------------------------------
    {
        // Gas down, pedal to the floor, foot off as fast as it can go. The model cannot spin the tyres by
        // itself - a plugin has no way to hand torque to the wheels on this build - but it can do the part
        // that makes a dump a dump: throw the drivetrain right out, hold it there while the engine comes
        // up against nothing, then let the plates back together at full throttle so the shock lands on the
        // tyres rather than the gearbox.
        World w;
        w.snap.engaged = 2;
        w.in.throttle = 0.9f;
        w.in.speed = 12.0f;
        w.drive(0.4f);
        w.in.clutch = 1.0f;
        w.drive(0.45f);
        check(w.sim.torqueFraction() == 0.0f, "the pedal is on the floor and nothing is held");
        w.in.clutch = 0.0f;  // gone, in one frame - which is exactly what a foot does on a button
        Command c = w.drive(1.0f / 60.0f);
        check(w.sim.dumping(), "the release reads as a dump and the drivetrain is being held open");
        check(c.dumping && c.cutTorque && c.torque == 0.0f, "and the bridge is told to cut it");
        c = w.drive(0.3f);
        check(w.sim.dumping(), "held for the length of the hold, not one frame");
        check(c.target == 2, "and the gear the driver has is untouched by it");
        w.snap.engaged = 2;
        c = w.drive(0.6f);
        check(!w.sim.dumping() && !c.dumping, "then it is let back in");
        check(w.sim.torqueFraction() > 0.9f, "with the pedal out the grip comes all the way back");
        check(!c.stalled && !w.sim.stalled(), "and a dump at full throttle cannot kill the engine");
    }
    {
        // Coming off the pedal the way a foot does - over half a second - is an ordinary engagement.
        World w;
        w.snap.engaged = 2;
        w.in.throttle = 0.9f;
        w.in.speed = 12.0f;
        w.drive(0.4f);
        w.in.clutch = 1.0f;
        w.drive(0.45f);
        w.in.clutch = 0.6f;
        w.drive(0.2f);
        w.in.clutch = 0.3f;
        w.drive(0.2f);
        w.in.clutch = 0.0f;
        Command c = w.drive(0.2f);
        check(!w.sim.dumping(), "a pedal eased off is never a dump");
        check(!c.dumping, "and the gauge is not asked to say otherwise");
    }
    {
        // Off, and the same press is only a clutch.
        World w;
        w.cfg.clutchDump = false;
        w.snap.engaged = 2;
        w.in.throttle = 0.9f;
        w.in.speed = 12.0f;
        w.drive(0.4f);
        w.in.clutch = 1.0f;
        w.drive(0.45f);
        w.in.clutch = 0.0f;
        w.drive(1.0f / 60.0f);
        check(!w.sim.dumping(), "with the switch off the pedal does what it always did");
    }
    {
        // Neutral has no drivetrain to dump, and a rolling stop has no grip to lose.
        World w;
        w.snap.engaged = 2;
        w.in.throttle = 0.9f;
        w.drive(0.3f);
        w.in.action = Action::kNeutral;
        w.drive(0.1f);
        w.in.action = Action::kNone;
        w.in.clutch = 1.0f;
        w.drive(0.45f);
        w.in.clutch = 0.0f;
        w.drive(1.0f / 60.0f);
        check(!w.sim.dumping(), "and in neutral a dumped pedal is just a pedal");
    }

    // --- neutral -----------------------------------------------------------------------------
    {
        World w;
        w.snap.engaged = 3;
        w.drive(0.3f);
        w.in.action = Action::kNeutral;
        Command c = w.drive(0.05f);
        check(w.sim.neutral() && c.cutTorque && c.display == Display::kNeutral,
              "neutral cuts the drivetrain and shows N");
        check(c.pin && c.high == 3, "neutral still holds the gear the box is in");
        w.clutchIn();
        w.in.action = Action::kUp;
        Command d = w.drive(0.2f);
        check(!w.sim.neutral() && w.sim.selected() == 3, "leaving neutral returns the gear it cut");
        check(d.display == Display::kDigit, "and the display goes back to a number");
        check(std::strstr(d.note, "back in gear") != nullptr, "and says so on the gauge");
        w.in.action = Action::kUp;
        d = w.drive(0.2f);
        check(w.sim.selected() == 4, "the next tap steps up from there");
    }
    {
        World w;
        w.cfg.allowNeutral = false;
        w.drive(0.3f);
        w.in.action = Action::kNeutral;
        w.drive(0.1f);
        check(!w.sim.neutral(), "neutral can be switched off");
    }

    {
        World w;
        w.cfg.clutchAssist = false;
        w.cfg.clutchlessShifts = true;
        w.cfg.revMatch = false;
        w.cfg.grindClutchless = false;
        w.cfg.clutchAtStandstill = false;
        w.in.throttle = 0.8f;
        w.drive(0.3f);
        w.in.action = Action::kUp;
        w.drive(0.02f);
        check(w.sim.selected() == 3 && w.snap.engaged == 2,
              "the stall regression starts with a requested but unengaged gear");
        w.snap.wanted = 3;
        w.in.speed = 0.0f;
        w.in.throttle = 0.0f;
        const Command c = w.drive(12.0f);
        check(!w.sim.stalled() && !c.stalled,
              "an unengaged request cannot stall the engine and reset the gearbox questions");
        check(c.unconfirmed && c.target == 2 && c.low == 2 && c.high == 2,
              "a dead request reaches its bounded failure hold instead of an endless stalled mid-shift");
    }

    {
        World w;
        w.cfg.shiftPatience = 2.0f;
        w.cfg.clutchlessShifts = true;
        w.cfg.clutchAssist = false;
        w.cfg.grindClutchless = false;
        w.cfg.revMatch = false;
        w.in.throttle = 0.8f;
        w.drive(0.3f);
        w.snap.shifting = true;
        w.in.action = Action::kUp;
        w.drive(1.8f);
        check(w.sim.selected() == 2, "a queued tap waits while the game owns its existing shift");
        w.snap.shifting = false;
        w.drive(0.02f);
        check(w.sim.selected() == 3,
              "the queued tap survives a game countdown longer than the normal request timeout");
    }

    // --- stalling and restarting ----------------------------------------------------------------
    {
        World w;
        w.snap.engaged = 2;
        w.drive(0.3f);
        // Lock the drivetrain up at speed once, so the model learns the car's gearing.
        w.in.speed = 20.0f;
        w.snap.engineRad = 480.0f;  // 10 rad/s per (m/s x ratio)
        w.drive(0.02f);
        // Then crawl in second with the clutch out and no throttle: dumping it starves the engine.
        w.in.speed = 1.0f;
        w.in.throttle = 0.0f;
        w.clutchIn(0.9f);
        w.in.throttle = 0.0f;
        Command c = w.clutchOut(0.6f);
        check(w.sim.stalled(), "dumping the clutch at walking speed stalls the engine");
        check(c.stalled && c.cutTorque, "the command asks the bridge to kill the engine");
        // Clutch in, wait for the starter: it catches.
        w.in.clutch = 1.0f;
        bool restarted = false;
        for (int i = 0; i < 90 && !restarted; ++i) restarted = w.sim.step(1.0f / 60.0f, w.gears, w.snap, w.in, w.cfg).restart;
        check(restarted, "with the clutch down it restarts");
        check(!w.sim.stalled(), "and is running again");
    }
    {
        World w;
        w.in.speed = 20.0f;
        w.snap.engineRad = 480.0f;
        w.drive(0.02f);
        w.in.speed = 1.0f;
        w.in.throttle = 0.9f;
        w.clutchIn(0.9f);
        w.clutchOut(0.6f);
        check(!w.sim.stalled(), "with the throttle up it does not stall");
    }
    {
        World w;
        w.cfg.stalling = false;
        w.in.speed = 20.0f;
        w.snap.engineRad = 480.0f;
        w.drive(0.02f);
        w.in.speed = 0.5f;
        w.snap.engineRad = 800.0f;
        w.clutchIn(0.9f);
        w.clutchOut(0.8f);
        check(!w.sim.stalled(), "stalling can be switched off");
    }
    {
        World w;
        // Never driven at speed, so the gearing is still unknown: a standing dump stalls anyway.
        w.snap.engaged = 1;
        w.in.speed = 0.0f;
        w.snap.engineRad = 78.0f;
        w.drive(0.3f);
        w.clutchIn(0.6f);
        w.in.clutch = 0.0f;
        w.in.throttle = 0.0f;
        bool stalled = false;
        for (int i = 0; i < 40 && !stalled; ++i) {
            w.sim.step(1.0f / 60.0f, w.gears, w.snap, w.in, w.cfg);
            stalled = w.sim.stalled();
        }
        check(stalled, "at a standstill, slamming the clutch out stalls it even in first");
    }

    // --- engine braking -------------------------------------------------------------------------
    {
        World w;
        w.snap.engaged = 4;
        w.in.speed = 18.0f;
        w.in.throttle = 0.0f;
        w.drive(0.4f);
        check(!w.drive(0.02f).cutTorque, "coasting keeps the engine attached by default");
        w.cfg.engineBraking = false;
        check(w.drive(0.02f).cutTorque, "switching engine braking off freewheels instead");
    }

    // --- nothing may stay held on foot --------------------------------------------------------------
    {
        World w;
        w.drive(0.3f);
        w.clutchIn(0.5f);
        check(w.sim.clutchPosition() > 0.5f, "the pedal is down");
        w.in.inVehicle = false;
        Command c = w.drive(0.1f);
        check(near(w.sim.clutchPosition(), 0.0f, 0.001f) && near(w.sim.torqueFraction(), 1.0f, 0.001f),
              "getting out releases every intercept");
        check(!c.pin && !c.cutTorque && c.display == Display::kOff, "and the model asks for nothing");
        check(!w.sim.active(), "manual mode ends with the vehicle");
    }

    // --- which index the box calls first gear ----------------------------------------
    // A zero read out of F_FIRST is a motorcycle, not a missing field: the only layout it is ambiguous
    // against is one where reverse already sits there. Getting it wrong moved every bike's ladder up by one
    // gear, so the mod commanded the box's second as first and then waited forever for a change that had
    // already happened - which is what a rider feels as revs falling away under a full throttle.
    {
        check(firstGear(roadCar()) == 1, "a car that keeps index 0 for reverse starts its gears at 1");
        check(firstGear(motorBike()) == 0, "a motorcycle with no reverse starts them at 0");
        Gears clash = motorBike();
        clash.reverse = 0;
        check(firstGear(clash) == 1, "and a zero is only a gear while index 0 is not already reverse");
        Gears unread = motorBike();
        unread.first = -1;
        check(firstGear(unread) == 1, "an unreadable first falls back past the reverse it does have");
        Gears plain = roadCar();
        plain.first = -1;
        plain.reverse = -1;
        check(firstGear(plain) == 1, "and to first itself when there is no reverse to count from");
    }

    // --- a motorcycle's ladder ---------------------------------------------------------
    {
        World w;
        w.gears = motorBike();
        w.snap.engaged = 0;
        w.snap.wanted = 0;
        w.in.speed = 9.0f;
        Command c = w.drive(0.3f);
        check(c.target == 0, "switching on adopts the gear the box is standing in, not the one above it");
        check(c.display == Display::kDigit && c.displayGear == 0,
              "and the plate has that gear to show rather than a gap below its first");
        check(!c.unconfirmed, "a box that agrees with the map is not a box that has stopped answering");
        w.clutchIn();
        w.in.action = Action::kUp;
        c = w.drive(0.4f);
        check(c.target == 1, "the next gear up is the box's own second index");
        w.snap.engaged = 1;
        w.snap.wanted = 1;
        w.in.action = Action::kDown;
        c = w.drive(0.4f);
        check(c.target == 0, "and down comes back to index 0, which is a real gear on this box");
        w.snap.engaged = 0;
        w.snap.wanted = 0;
        w.in.action = Action::kDown;
        c = w.drive(0.4f);
        check(c.display == Display::kNeutral, "one below that is the detent, since there is no reverse");
    }

    // --- a box that never takes the gear ------------------------------------------------
    {
        World w;
        w.gears = motorBike();
        w.snap.engaged = 0;
        w.snap.wanted = 0;
        w.in.speed = 12.0f;
        w.drive(0.3f);
        w.clutchIn();
        w.in.action = Action::kUp;
        w.drive(0.3f);
        check(w.sim.selected() == 1, "the order goes into the box");
        w.snap.wanted = 1;  // read back as asked for, and nothing else about the box ever changes
        w.snap.shifting = true;  // which is how it keeps reporting the change is in progress
        w.clutchOut(1.0f);
        Command c = w.drive(1.2f);
        check(!c.unconfirmed && c.pin, "inside its own patience the box is still believed");
        // One patience of an unanswered order is not the end of the box: the fields that make the game's own
        // shift machinery run get written, one question per patience, and the transmission is only given up
        // on when the questions are used up. A host test cannot tell which of the four a real box needs, so
        // it asks in order and remembers the answer.
        int seq[8] = {0};
        int nseq = 0;
        int kicked = 0, pressed = 0;
        bool handed = false;
        for (int i = 0; i < 60 * 30 && !handed; ++i) {
            c = w.drive(1.0f / 60.0f);
            if (c.ask >= 0 && (nseq == 0 || seq[nseq - 1] != c.ask)) {
                if (nseq < 8) seq[nseq] = c.ask;
                ++nseq;
            }
            if (c.shiftTimer >= 0.0f) ++kicked;
            if (c.pressClutch) ++pressed;
            if (c.unconfirmed) handed = true;
        }
        check(nseq == 4 && seq[0] == 0 && seq[1] == 1 && seq[2] == 2 && seq[3] == 3,
              "a box that will not mesh is asked four questions, in order, before anything is given up");
        check(kicked > 0 && kicked < 20 && pressed > 60,
              "a shift countdown is started at the front of a dwell, not held across it");
        check(c.unconfirmed && c.pin && c.target == 0 && c.low == 0 && c.high == 0,
              "an unanswered shift is cancelled and the actual gear stays pinned in manual mode");
        check(c.shiftTimer < 0 && !c.pressClutch && !c.standing,
              "the failed question leaves no timer or clutch press held down");
        check(c.torque >= 0.999f && !c.cutTorque && !c.analogClutch,
              "and nothing is taken off the drivetrain along with it");
        check(c.display == Display::kDigit && c.displayGear == 0,
              "the plate switches to the gear the box is actually standing in");
        check(w.sim.unconfirmed(), "the verdict stands for this vehicle");
        c = w.drive(1.0f);
        check(c.unconfirmed && c.pin && c.target == 0 && c.low == c.high && c.ask < 0,
              "the actual gear stays held without retrying or handing the transmission to automatic");
        check(w.sim.selected() == 0, "the next gear press starts from the last actual gear, not the failed request");
        w.snap.engaged = 2;
        c = w.drive(0.1f);
        check(c.unconfirmed && c.target == 0 && c.low == 0 && c.high == 0,
              "an unsolicited gear change does not become the new manual selection");
        w.snap.engaged = 0;
        w.in.action = Action::kUp;
        c = w.drive(0.2f);
        check(!c.unconfirmed && c.pin,
              "a new gear press retries without needing to toggle manual mode");
        check(w.sim.selected() <= 1, "the retry does not skip the unanswered gear");
        // The rig still holds the pedal out, so this order grinds for about three seconds before the ladder's
        // own patience runs; the bound has to cover the grind as well as the wait.
        bool reasked = false;
        int firstAsk = -1;
        for (int i = 0; i < 60 * 8 && !reasked; ++i) {
            c = w.drive(1.0f / 60.0f);
            if (c.ask >= 0) {
                reasked = true;
                firstAsk = c.ask;
            }
        }
        check(reasked && firstAsk == 0, "with the questions starting over on it, from the first");
        w.in.manual = false;
        w.drive(0.1f);
        w.in.manual = true;
        c = w.drive(0.2f);
        check(!c.unconfirmed && c.pin, "and the driver's own switch is what asks for another try");
        check(c.target == 0, "which starts from where the box is, not from where it was left");
    }
    {
        World w;
        w.gears = motorBike();
        w.snap.engaged = 0;
        w.snap.wanted = 0;
        w.in.speed = 12.0f;
        w.drive(0.3f);
        w.clutchIn();
        w.in.action = Action::kUp;
        w.drive(0.3f);
        w.snap.wanted = 1;
        w.clutchOut(1.0f);
        Command c = w.drive(14.0f);
        check(c.unconfirmed, "neutral is tested after an unanswered shift");
        w.in.action = Action::kNeutral;
        c = w.drive(0.1f);
        check(!c.unconfirmed && c.pin && c.display == Display::kNeutral && c.cutTorque,
              "neutral cancels the failure verdict and opens the drivetrain without leaving manual mode");
    }
    const int actualGears[] = {0, 4};
    for (int actual : actualGears) {
        World w;
        w.in.throttle = 0.5f;
        w.cfg.gearLimit = 2;
        w.snap.engaged = 1;
        w.snap.wanted = 1;
        w.drive(0.3f);
        w.clutchIn();
        w.in.action = Action::kUp;
        w.drive(0.3f);
        w.snap.wanted = 2;
        w.snap.engaged = actual;
        w.clutchOut(1.0f);
        const Command c = w.drive(14.0f);
        check(c.unconfirmed && c.pin && c.target == actual && c.low == actual && c.high == actual,
              "failure holds the real index even in reverse or above the configured gear limit");
        check(c.display == (actual == 0 ? Display::kReverse : Display::kDigit),
              "the failure display preserves the actual reverse index");
    }
    {
        // An open clutch is not an unanswered order. A rider holding the pedal while the box works through a
        // change is the case patience exists for, and it must not read as a dead transmission.
        World w;
        w.snap.engaged = 2;
        w.snap.wanted = 2;
        w.drive(0.3f);
        w.clutchIn();
        w.in.action = Action::kUp;
        w.drive(0.3f);
        w.snap.wanted = 3;
        Command c = w.drive(4.0f);
        check(!w.sim.unconfirmed(), "with the pedal on the floor the box is waited for, not given up on");
        check(c.pin && c.torque < 0.5f, "and what it does with that time is hold the clutch in");
        check(c.pressClutch, "and a foot on the floor is a clutch the box is told about, not just a number on the gauge");  // §4
    }
    {
        // Getting out ends the verdict as well as the ride, so the next vehicle starts clean.
        World w;
        w.gears = motorBike();
        w.snap.engaged = 0;
        w.snap.wanted = 0;
        w.in.speed = 12.0f;
        w.drive(0.3f);
        w.clutchIn();
        w.in.action = Action::kUp;
        w.drive(0.3f);
        w.snap.wanted = 1;
        w.clutchOut(1.0f);
        w.drive(14.0f);  // one patience for the order, then one for each of the four questions
        check(w.sim.unconfirmed(), "the unanswered shift was cancelled");
        w.in.inVehicle = false;
        Command c = w.drive(0.1f);
        check(!w.sim.unconfirmed() && !c.pin, "and leaving the vehicle drops the verdict with the mode");
    }

    {
        // The first question pays off on a box whose change was simply never started: the countdown LSW
        // writes is what the game's own update ticks down into a meshed gear. The command says which one the
        // box answered, because that is the only record this build keeps of how a vehicle shifts.
        World w;
        w.gears = motorBike();
        w.snap.engaged = 0;
        w.snap.wanted = 0;
        w.in.speed = 12.0f;
        w.drive(0.3f);
        w.clutchIn();
        w.in.action = Action::kUp;
        w.drive(0.3f);
        w.snap.wanted = 1;
        w.snap.shifting = true;
        w.clutchOut(1.0f);
        int rung = -1;
        bool answered = false;
        bool stillPinned = false;
        for (int i = 0; i < 60 * 20; ++i) {
            Command c = w.drive(1.0f / 60.0f);
            if (answered) {
                stillPinned = c.pin && !c.unconfirmed;
                break;
            }
            if (c.unconfirmed) break;
            if (c.shiftTimer >= 0.0f) {
                // the box took the order along with the countdown it was finally given
                w.snap.engaged = w.snap.wanted;
                w.snap.shifting = false;
                answered = true;
                rung = c.ask;
            }
        }
        check(answered, "a box that meshes once its countdown is started is noticed");
        check(rung == 0, "and the question it answered was the first one");
        check(stillPinned && !w.sim.unconfirmed(), "so the pin stays on and the ride stays LSW's");
        check(w.sim.askFirst() == 0, "which is what this box gets asked first from now on");
    }
    {
        // A box that only moves with its own clutch pressed is the third kind, and remembering it is the
        // difference between a bike that shifts on the first tap and one that waits three patiences every
        // change for a question that already did not work.
        World w;
        w.gears = motorBike();
        w.snap.engaged = 0;
        w.snap.wanted = 0;
        w.in.speed = 12.0f;
        w.drive(0.3f);
        ShiftWent asked = pressShift(w);
        check(asked.answered == 2 && asked.asked == 0,
              "a box that shifts with its clutch pressed answers the third question");
        check(asked.noted && !asked.blamed,
              "and the plate is told LSW is working on it, never that the shift has failed, while two patience "
              "go by");
        w.drive(0.2f);  // the frame the box is found to have arrived on is the one that is remembered
        check(w.sim.askFirst() == 2 && w.sim.standing(), "and that one is asked first from now on");
        ShiftWent known = pressShift(w);
        check(known.answered < 0 && known.asked < 0 && w.sim.standing(),
              "so the next change is never asked: the answer goes out with the order");
        check(!known.noted && !known.blamed,
              "and the next change says nothing on the plate at all: the gear was simply taken");
        check(known.frames >= 0 && known.frames < w.cfg.shiftPatience * 60.0f - 30.0f,
              "and the gear lands well inside one patience rather than after it");
        check(known.frames * 3 < asked.frames,
              "which is a fraction of the frames the first change of the same box took");
        check(!w.sim.unconfirmed(), "with the pin still on and no verdict anywhere");
        // The answer belongs to the gearbox rather than to the mod: carrying it into another vehicle, or
        // keeping it across a switch the driver uses to ask for another try, would be a guess pretending to
        // be a measurement.
        w.in.inVehicle = false;
        w.drive(0.1f);
        check(!w.sim.standing() && w.sim.askFirst() == 0 && w.sim.askRung() < 0,
              "getting out hands the answer back, so the next gearbox is asked from the first question");
    }
    {
        // The other half of remembering an answer: a box that needed asking on this ride needs asking on the
        // next one too, and the vehicle profile is what carries it across. A fresh sim handed that answer
        // before its first order goes out is what the second session of the same car looks like - and the
        // first shift of that session must not spend the two patiences it takes to find out what is already
        // known. Nothing here is assumed about the box: it is the same transmission, asked the one thing
        // that moved it last time it was ridden.
        World w;
        w.gears = motorBike();
        w.snap.engaged = 0;
        w.snap.wanted = 0;
        w.in.speed = 12.0f;
        w.drive(0.3f);
        check(w.sim.answeredRung() < 0,
              "a sim that has been told nothing has no answer for a profile to keep");  // §11
        w.sim.seedAnswer(2);
        check(w.sim.standing() && w.sim.askFirst() == 2,
              "an answer from the profile is a standing arrangement the moment it arrives");
        w.sim.seedAnswer(2);
        check(w.sim.standing() && w.sim.askFirst() == 2,
              "an answer from the profile is a standing arrangement the moment it arrives");
        ShiftWent seeded = pressShift(w);
        check(seeded.asked < 0 && seeded.answered < 0,
              "so the first shift of the next ride is driven on it rather than asked for again");  // §11
        check(seeded.frames == 0,
              "and the gear is being worked on the frame the order lands, not a patience after it");
        check(!seeded.noted && !seeded.blamed,
              "with nothing on the plate about it, because a box shifting as known is not a fault");  // §9
        check(w.sim.standing() && !w.sim.unconfirmed(),
              "and using the answer leaves it in place for the shifts after it");
    }
    {
        // A profile is a text file a driver can open, so an answer that is not one of the four is refused
        // rather than turned into a write no gearbox was ever caught wanting. Out of range means unknown.
        World w;
        w.gears = motorBike();
        w.snap.engaged = 0;
        w.snap.wanted = 0;
        w.in.speed = 12.0f;
        w.drive(0.3f);
        w.sim.seedAnswer(9);
        check(!w.sim.standing() && w.sim.askFirst() == 0 && w.sim.answeredRung() < 0,
              "a rung that does not exist seeds nothing, and the box is asked from the first question");
        w.sim.seedAnswer(3);
        check(w.sim.standing() && w.sim.askFirst() == 3, "the last rung does, and it is the one asked");
        w.sim.seedAnswer(-1);
        check(w.sim.standing() && w.sim.askFirst() == 3,
              "and an empty answer clears nothing, so what the box was told stands");
        w.sim.seedAnswer(1);
        check(w.sim.standing() && w.sim.askFirst() == 3,
              "and an answer already standing is never covered by one arriving after it");  // §11
    }
    {
        // The same handback on the switch, which is the driver's way of saying "try that box again".
        World w;
        w.gears = motorBike();
        w.snap.engaged = 0;
        w.snap.wanted = 0;
        w.in.speed = 12.0f;
        w.drive(0.3f);
        pressShift(w);
        w.drive(0.2f);
        check(w.sim.standing(), "a box that answered is being driven on that answer");
        w.in.manual = false;
        w.drive(0.1f);
        check(!w.sim.standing() && w.sim.askFirst() == 0,
              "and switching manual off drops the arrangement instead of quietly keeping it for the next try");
    }
    {
        // A box that answers is never asked: the ladder is a remedy for a transmission that will not move,
        // not extra traffic on the fields every other gearbox is using.
        World w;
        w.gears = motorBike();
        w.snap.engaged = 0;
        w.snap.wanted = 0;
        w.in.speed = 12.0f;
        Command c = w.drive(0.3f);
        check(c.ask < 0 && c.shiftTimer < 0.0f && !c.pressClutch,
              "a box that agrees with the order it was given is asked nothing");
        w.clutchIn();
        w.in.action = Action::kUp;
        w.drive(0.3f);
        w.snap.engaged = 1;
        w.snap.wanted = 1;
        w.snap.shifting = false;
        c = w.drive(0.5f);
        check(c.ask < 0 && c.shiftTimer < 0.0f && !c.answered && w.sim.askRung() < 0,
              "and one that arrives on its own never starts a ladder");
    }

    {
        // The driver's foot reaches the transmission. Everything above is LSW's own number for a clutch, and
        // a box that meshes its changes with that clutch engaged has to be told the pedal is down: two session
        // logs read `clutch pressed 0 / lifted 0` for a whole ride while the driver held the button, which is
        // the report "when i hold clutch in the car doesnt do anything its supposed to free rev" and a gearbox
        // that will not take third in the same sentence.
        //
        // Two limits came out of the ride after that one - "the patch you did made stuff worse". The first is
        // time: the press is a change, so it is asked for while the box stands somewhere other than the gear
        // the driver holds. Held down with the box already in gear, a press on every update leaves the game's
        // commanded clutch open for the rest of the ride, which is a drivetrain that never joins, revs with
        // nothing behind them and an engine that goes out. The second is the analog tier, where the box has
        // been shown to read LSW's own clutch float: there the float already is the pedal, graduated, and a
        // forced nought on top of it turns a slipping clutch into an open one.
        World w;
        w.gears = motorBike();
        w.snap.engaged = 1;
        w.snap.wanted = 1;
        w.in.speed = 18.0f;
        Command c = w.drive(0.3f);
        check(!c.pressClutch, "with nobody on the pedal the game keeps its own clutch");
        w.in.clutch = 0.2f;  // travel, but still short of the bite point
        c = w.drive(0.4f);
        check(!c.pressClutch, "and a pedal not yet at the bite is not a press");  // §4
        w.in.clutch = 0.5f;  // past bite_point, with the box sitting in the gear the driver has
        c = w.drive(0.4f);
        check(!c.pressClutch, "but a foot held on the floor with nothing outstanding asks the box for nothing");
        w.sim.select(2);  // the driver has a gear this box is not in: the change is what the pedal is for
        c = w.drive(1.0f / 60.0f);
        check(c.pressClutch, "and the same foot while the box is short of that gear is a press");  // §4
        w.in.analogTier = true;
        c = w.drive(1.0f / 60.0f);
        check(!c.pressClutch,
              "on a box that reads LSW's clutch float, that float is what carries the pedal");  // §4
        w.in.analogTier = false;
        // The update the gear lands is not the update the change ends. A box that has meshed it and still says
        // its own countdown is running is a drivetrain on its way back together, and lifting the foot then is
        // a shift cut short - so what keeps the press alive is what the box claims, not only where it stands.
        w.snap.engaged = 2;
        w.snap.wanted = 2;
        w.snap.shifting = true;
        c = w.drive(1.0f / 60.0f);
        check(c.pressClutch,
              "and the foot stays down after the gear arrives, while the box says the change is running");  // §4
        w.snap.shifting = false;
        c = w.drive(1.0f / 60.0f);
        check(!c.pressClutch,
              "and goes back to the game the update the box stops claiming one");  // §2
        w.in.clutch = 0.0f;
        c = w.drive(0.9f);
        check(!c.pressClutch, "and the frame the foot lifts, the field goes back to the game");  // §2
        w.in.clutch = 1.0f;
        w.sim.select(3);  // outstanding again, so only getting out can be why nothing is asked
        w.in.inVehicle = false;
        c = w.drive(0.3f);
        check(!c.pressClutch, "and getting out with it still on the floor asks for nothing");  // §2
    }

    // --- in the seat, box not in hand -------------------------------------------------------------
    // "it says manual for a second then doesnt say anything" and "it just sits there until i drive for like
    // 30 secs" are one mechanism: a frame with no gearbox read was the same fact as a driver who got out, so
    // the model lost the gear, the verdict, the answer the box had given and the plate, all of which had to be
    // earned again from nothing. A session log of the build before this one shows eight boxes aimed at inside
    // forty-one seconds on one motorcycle. The seat is the difference, and holding says so.
    {
        World w;
        w.gears = motorBike();
        w.snap.engaged = 2;
        w.snap.wanted = 2;
        w.in.speed = 18.0f;
        w.drive(0.3f);
        const ShiftWent went = pressShift(w);
        check(went.answered >= 0, "a box that needed asking has been asked");  // §3
        w.drive(0.2f);  // the frame the box is found in the gear is where the answer becomes standing
        check(w.sim.standing(), "and it is being driven on the answer it gave");
        const int gear = w.sim.selected();
        // The gearbox stops being sighted. Nothing about the driver has changed.
        w.snap.valid = false;
        w.in.inVehicle = false;
        w.in.holding = true;
        Command c = w.drive(0.5f);
        check(!c.pin && !c.cutTorque,
              "a quiet box with a seated driver asks the bridge for nothing at all");  // §2
        check(c.display == Display::kDigit && c.displayGear == gear,
              "and the plate keeps the gear it was showing instead of dropping to a dash");  // §9
        check(w.sim.active() && w.sim.standing() && w.sim.answeredRung() == went.answered,
              "manual mode, the arrangement and the rung it answered all survive the gap");  // §11
        check(!w.sim.unconfirmed(), "and a box that answers is never made into one that does not");
        // It comes back, and the game has had time to shift meanwhile.
        w.snap.valid = true;
        w.snap.engaged = 1;
        w.snap.wanted = 1;
        w.in.inVehicle = true;
        c = w.drive(1.0f / 60.0f);
        check(w.sim.selected() == 1,
              "the gear shown on its return is the gear the box is standing in, not one it remembers");
        check(c.pin, "and with a box in hand, orders go out again on the frame it answers");
    }
    {
        // The other half: an empty seat must still wipe, or a parked car keeps a pin, a latch and a held
        // control range for as long as the plugin runs.
        World w;
        w.gears = motorBike();
        w.snap.engaged = 2;
        w.snap.wanted = 2;
        w.in.speed = 18.0f;
        w.drive(0.3f);
        pressShift(w);
        w.drive(0.2f);
        check(w.sim.standing(), "the box has an answer to lose");
        w.snap.valid = false;
        w.in.inVehicle = false;  // holding left false: nobody is in it
        Command c = w.drive(1.0f / 60.0f);
        check(!c.pin && c.display == Display::kOff, "getting out still hands the whole car back");  // §2
        check(!w.sim.active() && !w.sim.standing() && w.sim.answeredRung() < 0,
              "and the answer goes with the ride, because the next vehicle has its own gearbox");
    }
    {
        // The switch is the driver's own question and must not be swallowed by the same flag: a frame that is
        // both manual-off and box-less is a driver asking for a fresh try, not a gearbox that went quiet.
        World w;
        w.gears = motorBike();
        w.snap.engaged = 2;
        w.snap.wanted = 2;
        w.in.speed = 18.0f;
        w.drive(0.3f);
        pressShift(w);
        w.drive(0.2f);
        check(w.sim.standing(), "the box has an answer");
        w.in.manual = false;  // the driver's switch, box still in hand
        Command c = w.drive(1.0f / 60.0f);
        check(!w.sim.standing() && w.sim.answeredRung() < 0 && !w.sim.active(),
              "and turning manual off drops the arrangement even though a box is being read");  // §6
    }

    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}

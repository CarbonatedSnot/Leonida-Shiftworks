// The natives layer, against a game that is not there. Everything lsw_nat decides - which
// control id stands for the accelerator, which pointer is the player's car, whether a stall
// held - is driven here through a stand-in that answers, refuses, lies and restarts its own
// engine on request, so the cases where the layer has to decline are as tested as the ones
// where it succeeds.
//
//   cl /std:c++17 /EHsc /W4 /Fe:build/test_nat.exe tests/test_nat.cpp src/lsw_nat.cpp src/lsw_cfg.cpp src/lsw_input.cpp src/lsw_gbx.cpp
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "../src/lsw_game.h"
#include "../src/lsw_nat.h"

namespace {

using namespace lsw;

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "[ok]  " : "[FAIL]", what);
    if (!ok) ++g_failures;
}

// The stand-in. Control ids answer per group, one vehicle names a driver, and the engine
// either does as it is told or puts itself back on - the two builds lsw_nat has to tell apart.
struct Fake {
    struct Ctrl {
        uint32_t id = 0;
        int group = 0;
        bool down = false;
    };
    struct Rel {
        nat::Ent veh;
        nat::Ent who;
    };

    Ctrl ctrls[24];
    int nctrl = 0;
    Rel rels[6];
    int nrel = 0;

    nat::Ent ped{0x1111, 0};
    nat::Ent veh{0x2000, 0};
    uint32_t model = 0xABCD1234;
    float speed = 12.5f;
    float health = 1000.0f;
    bool engineOn = true;
    bool engineWorks = true;   // the game honours a kill
    bool engineStarts = true;  // and a crank
    float analog = -1.0f;      // below zero: no analog read is available
    bool analogBad = false;    // or it answers with something that is not a share
    bool seated = true;
    bool badHash = false;

    int pressedCalls = 0;
    int driverCalls = 0;
    int seatCalls = 0;
    int engineCalls = 0;
    uint32_t disabled[8];
    int groups[8];
    int nDisabled = 0;
    int enables = 0;
    char logs[4096];
    int logLen = 0;

    void set(uint32_t id, int group, bool down) {
        for (int i = 0; i < nctrl; ++i) {
            if (ctrls[i].id == id && ctrls[i].group == group) {
                ctrls[i].down = down;
                return;
            }
        }
        ctrls[nctrl].id = id;
        ctrls[nctrl].group = group;
        ctrls[nctrl].down = down;
        ++nctrl;
    }
    bool isDown(uint32_t id, int group) const {
        for (int i = 0; i < nctrl; ++i) {
            if (ctrls[i].id == id && ctrls[i].group == group) return ctrls[i].down;
        }
        return false;
    }
    // Whoever the game says drives a car. Naming the same car again replaces the answer. The car is
    // the whole pair, so an offer that lost its second cell would not be recognised here.
    void drives(nat::Ent v, nat::Ent who) {
        for (int i = 0; i < nrel; ++i) {
            if (rels[i].veh == v) {
                rels[i].who = who;
                return;
            }
        }
        rels[nrel].veh = v;
        rels[nrel].who = who;
        ++nrel;
    }
    nat::Ent driverOf(nat::Ent v) const {
        for (int i = 0; i < nrel; ++i) {
            if (rels[i].veh == v) return rels[i].who;
        }
        return nat::Ent{};
    }
    bool sawDisable(uint32_t id) const {
        for (int i = 0; i < nDisabled; ++i) {
            if (disabled[i] == id) return true;
        }
        return false;
    }
    bool logged(const char* text) const { return std::strstr(logs, text) != nullptr; }
};

Fake g_game;

bool f_pressed(void*, int group, uint32_t id) {
    ++g_game.pressedCalls;
    return g_game.isDown(id, group);
}
float f_normal(void*, int group, uint32_t id) {
    if (g_game.analogBad) return 4.0f;
    if (g_game.analog >= 0.0f) return g_game.analog;
    return g_game.isDown(id, group) ? 1.0f : 0.0f;  // what a button answers with
}
void f_allow(void*, int group, uint32_t id, bool on) {
    if (on) {
        ++g_game.enables;
        return;
    }
    if (g_game.nDisabled < 8) {
        g_game.disabled[g_game.nDisabled] = id;
        g_game.groups[g_game.nDisabled] = group;
        ++g_game.nDisabled;
    }
}
uint32_t f_hash(void*, const char* text) {
    return g_game.badHash ? 0x1234u : nat::hashKey(text);
}
nat::Ent f_ped(void*) { return g_game.ped; }
nat::Ent f_lastVehicle(void*) { return g_game.veh; }
nat::Ent f_driver(void*, nat::Ent veh) {
    ++g_game.driverCalls;
    return g_game.driverOf(veh);
}
uint32_t f_model(void*, nat::Ent) { return g_game.model; }
// IS_PED_SITTING_IN_ANY_VEHICLE: whether the ped is in a seat anywhere, not which car.
bool f_sitting(void*, nat::Ent who) {
    ++g_game.seatCalls;
    return g_game.seated && who == g_game.ped;
}
float f_speed(void*, nat::Ent) { return g_game.speed; }
float f_health(void*, nat::Ent) { return g_game.health; }
void f_engine(void*, nat::Ent, bool on, int, int) {
    ++g_game.engineCalls;
    if (on)
        g_game.engineOn = g_game.engineStarts;
    else
        g_game.engineOn = !g_game.engineWorks;
}
void f_log(void*, const char* text) {
    const int n = static_cast<int>(std::strlen(text));
    if (g_game.logLen + n + 2 < static_cast<int>(sizeof(g_game.logs))) {
        std::memcpy(g_game.logs + g_game.logLen, text, n);
        g_game.logLen += n;
        g_game.logs[g_game.logLen++] = '\n';
        g_game.logs[g_game.logLen] = 0;
    }
}

nat::Ops fakeOps() {
    nat::Ops o;
    o.ctx = &g_game;
    o.pressed = f_pressed;
    o.normal = f_normal;
    o.allow = f_allow;
    o.hashKey = f_hash;
    o.ped = f_ped;
    o.lastVehicle = f_lastVehicle;
    o.driver = f_driver;
    o.sitting = f_sitting;
    o.model = f_model;
    o.speed = f_speed;
    o.engineHealth = f_health;
    o.engineOn = f_engine;
    o.log = f_log;
    return o;
}

void resetFake() { g_game = Fake{}; }

using Verdict = nat::Controls::Verdict;

// Run a probe forward with the pedal in one state, and stop as soon as it decides.
Verdict run(nat::Controls& c, int& ms, bool active, int untilMs) {
    for (; ms <= untilMs; ms += 16) {
        const Verdict v = c.step(ms, active);
        if (v != Verdict::kWaiting) return v;
    }
    return Verdict::kWaiting;
}

void frames(nat::Controls& c, int& ms, bool throttleIn, bool brakeIn, int n) {
    for (int i = 0; i < n; ++i) {
        ms += 16;
        c.autoStep(ms, throttleIn, brakeIn);
    }
}

// One frame of the pad layer, with a bit in a given state. Everything defaults to the shape a press
// has to have to be evidence: interception on, nothing else in hand.
uint16_t pframe(nat::PadActions& p, int& ms, uint16_t down, uint16_t claim, uint16_t bound,
                bool manual = false, bool learn = true, bool alone = true) {
    nat::PadActions::In in;
    ms += 16;
    in.ms = ms;
    in.down = down;
    in.claim = claim;
    in.bound = bound;
    in.manual = manual;
    in.learn = learn;
    in.alone = alone;
    return p.step(in);
}

// A press held long enough to be one, then the frame it is released on. `id` is the control the game
// says answers for the button while it is down; it is put back up before the release frame, which is
// the frame the leak check reads, so a control that lets go is not confused with one that never does.
uint16_t ppress(nat::PadActions& p, int& ms, uint16_t bit, uint16_t claim, uint16_t bound,
                int held = 9, uint32_t id = 0, int group = 0, bool manual = false) {
    uint16_t out = 0;
    if (id != 0) g_game.set(id, group, true);
    for (int i = 0; i < held; ++i)
        out = static_cast<uint16_t>(out | pframe(p, ms, bit, claim, bound, manual));
    if (id != 0) g_game.set(id, group, false);
    return static_cast<uint16_t>(out | pframe(p, ms, 0, claim, bound, manual));
}

// Frames with nothing in hand, enough to run any open window past its own deadline.
void pidle(nat::PadActions& p, int& ms, int n, bool manual = false) {
    for (int i = 0; i < n; ++i) pframe(p, ms, 0, 0, 0, manual);
}

gbx::Readings box(int count, float top) {
    gbx::Readings r;
    r.valid = true;
    r.gearCount = count;
    r.first = 1;
    r.reverse = 0;
    r.engaged = 1;
    r.wanted = 1;
    r.lowest = 0;
    r.highest = count - 1;
    r.limitGear = count - 1;
    r.driveState = 0;
    r.handling = 0x7FF00000ull;
    r.ratioCount = count;
    for (int i = 0; i < count; ++i) r.ratio[i] = top - i * 0.4f;
    return r;
}

const uint32_t kAccelId = nat::hashKey("vehicle_accelerate");
const uint32_t kBrakeId = nat::hashKey("veh_brake");
const uint32_t kUpId = nat::hashKey("veh_next_gear");
const uint32_t kDownId = nat::hashKey("veh_gear_down");

}  // namespace

int main() {
    std::printf("lsw_nat\n");

    // --- before anything is bound, nothing is claimed ---------------------------------------
    {
        check(!nat::installed(), "no natives are installed yet");
        nat::useRealNatives();
        check(!nat::installed(), "and a host build has no real natives to bind");

        nat::Controls cold;
        bool agrees = true;
        check(nat::hashFromGame("veh_accelerate", agrees) == 0 && !agrees,
              "the game's own hash cannot be asked");
        cold.arm(nat::kAccel, 0);
        check(!cold.probing() && std::strstr(cold.why(), "not installed") != nullptr,
              "a control probe refuses, and says why");
        check(cold.step(16, true) == Verdict::kWaiting, "and a round that never started waits");
        check(!cold.known(nat::kAccel) && cold.pedal(nat::kAccel) < 0 && !cold.down(nat::kAccel),
              "so there is no pedal to read either");
        cold.manual(true);
        check(!cold.holding() && cold.heldCount() == 0,
              "and manual mode holds back nothing that LSW does not know");

        const gbx::Readings r = box(6, 3.4f);
        nat::Scene::Frame fr;
        fr.gbx = 0x1234;
        fr.g = &r;
        fr.riding = true;
        nat::Scene bare;
        const nat::Scene::Change in = bare.step(0.1f, fr);
        check(in.entered && bare.driving() && !bare.proven(),
              "a car is still recognised from its gearbox with no natives at all");
        check(bare.signature() != 0, "and given a key to remember it by");
        nat::Engine noHandle;
        const nat::Engine::Out skip = noHandle.step(0.1f, nat::Ent{}, true, true, false, 0.9f);
        check(std::strlen(skip.note) > 0 && g_game.engineCalls == 0,
              "and an engine with no handle is left alone, with a note about it");
    }

    nat::setOps(fakeOps());

    // --- the hash the control names go through ----------------------------------------------
    {
        check(nat::hashKey("qqb") == 0x8D1C516Bu, "it is the game's own hash, on a known vector");
        check(nat::hashKey("veh_accelerate") == 0x16EE8F81u,
              "and a name off the candidate list hashes to the same id the game would give it");
        check(nat::hashKey("VEH_ACCELERATE") == nat::hashKey("veh_accelerate"),
              "written either way means the same control");
        check(nat::hashKey("") == 0, "and nothing hashes to nothing");
        check(nat::hashKey("INPUT_VEH_ACCELERATE") != nat::hashKey("veh_accelerate"),
              "the documented name and the short guess are different ids, which is why both are tried");
        bool agrees = false;
        check(nat::hashFromGame("veh_handbrake", agrees) == nat::hashKey("veh_handbrake") &&
                  agrees,
              "and the game agrees, which is the check on the algorithm");
        g_game.badHash = true;
        check(nat::hashFromGame("veh_handbrake", agrees) == 0x1234u && !agrees,
              "and it notices when the game does not");
        g_game.badHash = false;
        check(nat::candidateCount(nat::kAccel) == 8 &&
                  std::strcmp(nat::candidateName(nat::kAccel, 0), "INPUT_VEH_ACCELERATE") == 0 &&
                  nat::candidateName(nat::kAccel, 8) == nullptr,
              "each action has a short list of names and no more");
        bool allPrefixed = true;
        for (int i = 0; i < static_cast<int>(nat::kCount); ++i) {
            const nat::Which w = static_cast<nat::Which>(i);
            bool any = false;
            for (int n = 0; n < nat::candidateCount(w); ++n)
                if (std::strncmp(nat::candidateName(w, n), "INPUT_", 6) == 0) any = true;
            if (!any) allPrefixed = false;
        }
        check(allPrefixed, "and every action carries the documented name its id is hashed from");
        check(std::strcmp(nat::labelOf(nat::kHandbrake), "handbrake") == 0 &&
                  std::strcmp(nat::keyOf(nat::kShiftDown), "shift_down") == 0 &&
                  std::strlen(nat::hintOf(nat::kBrake)) > 0,
              "each has a label, a file key and something to tell the driver");
    }

    // --- finding a control id ---------------------------------------------------------------
    {
        nat::Controls c;
        c.arm(nat::kAccel, 0);
        check(c.probing() && c.probe() == nat::kAccel, "a round is running");
        int ms = 16;
        check(run(c, ms, false, 32) == Verdict::kWaiting &&
                  run(c, ms, false, 48) == Verdict::kWaiting,
              "idle frames are sampled for anything that always answers");
        g_game.set(kAccelId, 0, true);
        check(run(c, ms, true, 300) == Verdict::kWaiting, "the press is being counted");
        const Verdict done = run(c, ms, false, 360);
        check(done == Verdict::kFound, "one name answered and no other did");
        check(c.known(nat::kAccel) && c.found(nat::kAccel).id == kAccelId,
              "and the id it found is the one the stand-in moved");
        check(c.found(nat::kAccel).group == 0 && c.found(nat::kAccel).fromGame &&
                  !c.found(nat::kAccel).cached,
              "with its group, proven by this build rather than remembered");
        check(std::strcmp(c.found(nat::kAccel).name, "vehicle_accelerate") == 0,
              "and the name that hashed to it");
        check(g_game.logged("accelerator = \"vehicle_accelerate\""),
              "the finding is logged, for whoever ends up reading the log file");
        resetFake();
    }

    {
        // The field run of 2026-12-17 reported "2 controls moved together" for the accelerator and the
        // brake. A name is tried in both input groups, and this build answers a control in either, so
        // one correct name is two candidates with the same id: one control proved twice, not a dispute.
        nat::Controls c;
        c.arm(nat::kAccel, 0);
        int ms = 16;
        run(c, ms, false, 64);
        run(c, ms, false, 96);
        run(c, ms, false, 128);
        g_game.set(kAccelId, 0, true);
        g_game.set(kAccelId, 1, true);
        run(c, ms, true, ms + 320);
        g_game.nctrl = 0;
        const Verdict v = run(c, ms, false, ms + 48);
        check(v == Verdict::kFound,
              "a name that answers in both input groups is one control, not two in dispute");
        check(c.known(nat::kAccel) && c.found(nat::kAccel).id == kAccelId,
              "so the pedal is named rather than refused on a read that works");
        check(c.found(nat::kAccel).group == 0,
              "with the lower of the two groups, where it was first answered");
        check(!g_game.logged("moved together"), "and no dispute is reported about it");
        resetFake();
    }

    {
        // A round in which nothing answered is the answer the driver asked for, and the screen alone is
        // not enough to go on: the log is where a failed probe has to leave a trace.
        nat::Controls c;
        c.arm(nat::kBrake, 0);
        int ms = 16;
        run(c, ms, false, 200);
        run(c, ms, true, 600);
        g_game.nctrl = 0;
        check(run(c, ms, false, 700) == Verdict::kTimeout, "a round nothing answered for ends");
        check(g_game.logged("brake: released - none of the names LSW tried answered"),
              "and it is written down rather than left on the screen");  // §12
        resetFake();
    }

    {
        nat::Controls c;
        c.arm(nat::kAccel, 0);
        int ms = 16;
        run(c, ms, false, 64);
        run(c, ms, false, 96);
        run(c, ms, false, 128);
        // Two of them move when the driver gets at the throttle. LSW cannot tell which one the
        // game reads, and guessing would take a pedal away for nothing.
        g_game.set(kAccelId, 0, true);
        g_game.set(nat::hashKey("veh_throttle"), 0, true);
        run(c, ms, true, ms + 320);
        g_game.nctrl = 0;
        const Verdict v = run(c, ms, false, ms + 48);
        check(v == Verdict::kAmbiguous, "two names answering together is refused");
        check(!c.known(nat::kAccel) && c.gaveUp(nat::kAccel),
              "nothing is claimed, and it is not tried again behind the driver's back");
        check(std::strstr(c.why(), "will not pick") != nullptr, "and the screen says why");
        check(g_game.logged("vehicle_accelerate in group 0") &&
                  g_game.logged("veh_throttle in group 0"),
              "and the two that disagreed are named, so the driver can say which one the game means");
        resetFake();
    }

    {
        nat::Controls c;
        c.arm(nat::kAccel, 0);
        // A control that reads down whether or not the driver is doing anything cannot stand
        // for the action, so the idle half of the round spends it.
        for (int i = 0; i < nat::candidateCount(nat::kAccel); ++i) {
            const uint32_t id = nat::hashKey(nat::candidateName(nat::kAccel, i));
            g_game.set(id, 0, true);
            g_game.set(id, 1, true);
        }
        int ms = 16;
        run(c, ms, false, 200);
        run(c, ms, true, 400);
        g_game.nctrl = 0;
        const Verdict v = run(c, ms, false, 520);
        check(v == Verdict::kTimeout && !c.known(nat::kAccel),
              "an always-answered control is dropped and the round ends with nothing");
        check(std::strstr(c.why(), "none of the names") != nullptr,
              "which is what the driver needs to be told");
        resetFake();
    }

    {
        nat::Controls c;
        // The driver was already holding the pedal when the round opened, so there is no idle
        // half to compare against: LSW asks for another press instead of believing this one.
        c.arm(nat::kAccel, 0);
        g_game.set(kAccelId, 0, true);
        int ms = 0;
        const Verdict v = run(c, ms, true, 8100);
        check(v == Verdict::kTimeout && !c.known(nat::kAccel) && !c.gaveUp(nat::kAccel),
              "a press that never released proves nothing, but does not give the action up");
        check(std::strstr(c.why(), "let go") != nullptr, "and it comes back as a step to take");
        resetFake();
    }

    {
        nat::Controls c;
        c.arm(nat::kAccel, 0);
        c.cancel();
        check(!c.probing(), "a round can be stopped");
        c.arm(nat::kShiftUp, 0, 120);
        int ms = 0;
        const Verdict v = run(c, ms, false, 400);
        check(v == Verdict::kTimeout && c.gaveUp(nat::kShiftUp),
              "and one nobody answers for ends by itself");
        c.arm(nat::kShiftUp, 0, 120);
        check(!c.gaveUp(nat::kShiftUp), "while a fresh probe is a fresh attempt");
    }

    // --- what the game thinks the pedal is doing ---------------------------------------------
    {
        nat::Controls c;
        g_game.analog = -1.0f;
        check(c.pedal(nat::kAccel) < 0, "an unknown control has no pedal to read");
        c.set(nat::kAccel, kAccelId, 0, "vehicle_accelerate", true);
        check(c.pedal(nat::kAccel) == 0.0f,
              "a known one falls back to held-or-not when there is no share");
        g_game.set(kAccelId, 0, true);
        check(c.pedal(nat::kAccel) == 1.0f && c.down(nat::kAccel), "and held is one");
        g_game.analog = 0.62f;
        check(std::fabs(c.pedal(nat::kAccel) - 0.62f) < 0.001f,
              "a share is used as it comes off the trigger");
        g_game.analogBad = true;
        g_game.analog = 1.0f;
        check(c.pedal(nat::kAccel) == 1.0f, "one answer that is not a share is not believed");
        check(c.pedal(nat::kAccel) == 1.0f, "and neither is a second");
        g_game.analogBad = false;
        g_game.analog = 0.62f;
        check(c.pedal(nat::kAccel) == 1.0f,
              "and after two it is not asked again, because a corroborated native is not a promise");
        resetFake();
    }

    // --- holding the game's actions back ------------------------------------------------------
    {
        resetFake();
        nat::Controls c;
        c.set(nat::kAccel, kAccelId, 0, "vehicle_accelerate", true);
        c.set(nat::kBrake, kBrakeId, 0, "veh_brake", true);
        c.set(nat::kShiftUp, kUpId, 0, "veh_next_gear", true);
        c.set(nat::kShiftDown, kDownId, 1, "veh_gear_down", true);
        check(c.owns(nat::kShiftUp) && c.owns(nat::kShiftDown),
              "the pin replaces the game's shifting outright");
        check(!c.owns(nat::kAccel) && !c.owns(nat::kBrake),
              "and never the pedals, until a value going back in has been proved");
        c.manual(true);
        check(c.holding() && c.heldCount() == 2, "manual mode holds the two shifts");
        check(g_game.nDisabled == 2 && g_game.sawDisable(kUpId) && g_game.sawDisable(kDownId) &&
                  !g_game.sawDisable(kAccelId) && !g_game.sawDisable(kBrakeId),
              "exactly those two, with the accelerator left to the driver");
        check(g_game.groups[1] == 1, "each in the group it was found in");
        c.manual(true);  // the game lets a disable lapse, so the hold is re-issued
        check(g_game.nDisabled == 4, "re-issued every frame rather than remembered");
        g_game.nDisabled = 0;
        c.setOwnsPedals(true);
        c.manual(true);
        check(c.heldCount() == 4 && g_game.sawDisable(kAccelId),
              "only after that proof does a pedal become LSW's to take away");
        const int held = c.heldCount();
        c.release();
        check(g_game.enables == held && c.heldCount() == 0 && !c.holding(),
              "and every one of them is given back");
        g_game.enables = 0;
        c.release();
        c.manual(false);
        check(g_game.enables == 0, "and twice over is not given back twice");
        c.forget(nat::kShiftUp);
        g_game.nDisabled = 0;
        c.manual(true);
        check(c.heldCount() == 3 && !g_game.sawDisable(kUpId),
              "a control LSW has forgotten is never held back");
        c.release();
        resetFake();
    }

    // --- finding the pedals with no screen open -----------------------------------------------
    {
        resetFake();
        nat::Controls c;
        int ms = 0;
        frames(c, ms, false, false, 4);
        check(c.probing() && c.probe() == nat::kAccel, "the automatic pass starts on the pedal");
        frames(c, ms, false, false, 4);
        g_game.set(kAccelId, 0, true);  // the driver is on the throttle now
        frames(c, ms, true, false, 16);
        g_game.nctrl = 0;
        frames(c, ms, false, false, 4);
        check(c.known(nat::kAccel) && c.found(nat::kAccel).id == kAccelId,
              "a pedal pressed while driving is found without a menu");
        check(c.probing() && c.probe() == nat::kBrake, "and it goes on to the brake");
        frames(c, ms, false, false, 3);
        g_game.set(kBrakeId, 1, true);  // and it lives in the other input group
        frames(c, ms, false, true, 20);
        g_game.nctrl = 0;
        frames(c, ms, false, false, 4);
        check(c.known(nat::kBrake) && c.found(nat::kBrake).group == 1,
              "which is found the same way, in whichever group it answers");
        frames(c, ms, false, false, 4);
        check(c.autoDone() && !c.probing(), "and then it stops looking on its own");
        const int asked = g_game.pressedCalls;
        frames(c, ms, false, false, 200);
        check(g_game.pressedCalls == asked, "no frames are spent asking once it is done");
        resetFake();
    }

    {
        // Both pedals pinned down the whole time: no round can ever get its idle half, and the
        // pass is allowed two rounds each before it leaves the driver alone.
        nat::Controls c;
        int ms = 0;
        frames(c, ms, true, true, 1200);
        check(!c.known(nat::kAccel) && !c.known(nat::kBrake),
              "nothing is claimed from a pedal that never came up");
        check(c.autoDone(), "and the pass gives up rather than polling forever");
        resetFake();
    }

    // --- the settings file ------------------------------------------------------------------
    {
        nat::Controls c;
        c.set(nat::kAccel, kAccelId, 0, "vehicle_accelerate", true);
        c.set(nat::kShiftUp, kUpId, 1, "veh_next_gear", true);
        cfg::Store st;
        const uint32_t stamp = game::EXPECTED_PE_TIMESTAMP;
        c.save(st, stamp);
        const std::string text = st.text();
        check(text.find("[controls]") != std::string::npos &&
                  text.find("shift_up = 0x") != std::string::npos &&
                  text.find("shift_up_name = veh_next_gear") != std::string::npos,
              "the ids are written with the names that earned them");
        check(text.find("brake =") != std::string::npos &&
                  text.find("brake = 0x") == std::string::npos,
              "and an action that was never found is left blank rather than guessed");

        nat::Controls back;
        back.load(st, stamp);
        check(back.known(nat::kAccel) && back.found(nat::kAccel).id == kAccelId &&
                  back.found(nat::kShiftUp).group == 1,
              "reading it back restores what was probed, group and all");
        check(back.found(nat::kAccel).cached && !back.found(nat::kAccel).fromGame,
              "remembered ids are marked as remembered");
        check(!back.known(nat::kBrake), "an action nobody answered for is not invented");

        nat::Controls other;
        other.load(st, stamp + 1);
        check(!other.known(nat::kAccel) && std::strstr(other.why(), "build") != nullptr,
              "and the whole cache is refused on a build that was never probed");
        resetFake();
    }

    // --- which car, and what happened to it ----------------------------------------------------
    {
        resetFake();
        gbx::Readings a = box(6, 3.4f);
        gbx::Readings b = box(6, 3.4f);
        const gbx::Readings c7 = box(7, 3.4f);
        check(nat::signatureOf(a) == nat::signatureOf(b),
              "the same transmission gives the same key twice");
        check(nat::signatureOf(a) != nat::signatureOf(c7),
              "and a car with another number of gears gives another");
        b.ratio[3] += 0.05f;
        check(nat::signatureOf(a) != nat::signatureOf(b),
              "a tuned box is a different car to LSW, which is the point");
        b.ratio[3] -= 0.05f;
        gbx::Readings junk;
        check(nat::signatureOf(junk) != nat::signatureOf(a),
              "and a box that never read at all is its own key");

        nat::Scene s;
        nat::Scene::Frame f;
        f.gbx = 0x9000;
        f.g = &a;
        f.riding = true;
        const nat::Scene::Change enter = s.step(0.0f, f);
        check(enter.entered && s.driving() && s.signature() != 0,
              "a gearbox that updates is the player driving");
        nat::Scene::Change last;
        float t = 0.0f;
        int settled = 0;
        for (int i = 0; i < 12; ++i) {
            t += 0.1f;
            last = s.step(t, f);
            if (last.settled) ++settled;
        }
        check(settled == 1 && s.settled() && s.heldFor() > 1.0f,
              "a box that holds still for a second is worth saving a profile for, once");
        a.ratio[0] += 1.0f;
        last = s.step(t += 0.1f, f);
        check(last.switched && !last.entered, "a box that reads differently is another car");
        a.ratio[0] -= 1.0f;
        s.step(t += 0.1f, f);
        f.gbx = 0xA000;
        last = s.step(t += 0.1f, f);
        check(last.switched, "and so is the same kind of car spawned again");
        f.riding = false;
        int brief = 0;
        do {
            t += 0.1f;
            last = s.step(t, f);
            ++brief;
        } while (!last.left && brief < 4);
        check(!last.left && brief == 4 && s.driving(),
              "a few frames of nothing is not getting out");
        f.riding = true;
        t += 0.1f;
        last = s.step(t, f);
        check(!last.left && !last.entered, "and coming back inside the limit is not a new car");
        f.riding = false;
        int steps = 0;
        do {
            t += 0.1f;
            last = s.step(t, f);
            ++steps;
        } while (!last.left && steps < 20);
        check(last.left && !s.driving() && s.signature() == 0,
              "past the gone limit it is an exit, and the profile key goes with it");
        check(steps >= 6, "which took the whole limit, not the first empty frame");
        resetFake();
    }

    {
        // The handle, proved the only way the SDK allows: the game naming the player as the
        // driver of the car it says they were last in.
        resetFake();
        g_game.drives(g_game.veh, g_game.ped);
        const gbx::Readings a = box(6, 3.4f);
        nat::Scene s;
        nat::Scene::Frame f;
        f.gbx = 0x9000;
        f.g = &a;
        f.riding = false;  // the caller believes they are on foot until the game says otherwise
        const nat::Scene::Change c = s.step(0.0f, f);
        check(s.proven() && s.handle() == g_game.veh && s.model() == g_game.model &&
                  std::fabs(s.speed() - 12.5f) < 0.01f,
              "a handle the game answers for arrives with a model and a speed");
        check(c.entered && s.driving(),
              "and the driver's seat comes from the game rather than from a guess");
        g_game.drives(g_game.veh, nat::Ent{0x777, 0});  // somebody else has taken the wheel
        nat::Scene::Change last;
        int steps = 0;
        float t = 0.1f;
        do {
            t += 0.1f;
            last = s.step(t, f);
            ++steps;
        } while (!last.left && steps < 20);
        check(last.left && !s.proven() && !s.handle().any() && s.model() == 0 && s.speed() < 0,
              "leaving clears the old vehicle identity, model and speed");
        g_game.veh = nat::Ent{0x3000, 0x7};
        g_game.drives(g_game.veh, g_game.ped);
        last = s.step(t += 0.1f, f);
        check(last.entered && s.proven() && s.handle() == g_game.veh && s.drivingNow(),
              "entering another car adopts its confirmed driver identity without a restart");
        resetFake();
    }

    {
        resetFake();
        g_game.drives(g_game.veh, g_game.ped);
        const nat::Ent first = g_game.veh;
        const auto a = box(6, 3.4f);
        nat::Scene s;
        nat::Scene::Frame f;
        f.gbx = 0x9000;
        f.g = &a;
        f.riding = true;
        s.step(0, f);
        s.step(1.2f, f);
        g_game.veh = nat::Ent{first.a, first.b + 1};
        g_game.drives(first, {});
        g_game.drives(g_game.veh, g_game.ped);
        const auto changed = s.step(1.3f, f);
        check(changed.switched && !changed.left && !changed.entered && s.drivingNow(),
              "a different confirmed entity switches immediately without an exit grace period");
        check(s.handle() == g_game.veh && s.model() == g_game.model,
              "a same-model vehicle with only its second handle cell changed is still a new car");
        check(s.signature() == 0 && !s.settled() && s.heldFor() == 0,
              "the switch frame refuses the old gearbox reading and profile settling state");
        f.gbx = 0xA000;
        const auto next = s.step(1.4f, f);
        check(!next.switched && s.signature() == nat::signatureOf(a),
              "the new gearbox starts fresh instead of switching a second time");
        const nat::Ent current = g_game.veh;
        g_game.veh = first;
        const auto stale = s.step(1.5f, f);
        check(!stale.switched && s.handle() == current && s.drivingNow(),
              "an unowned stale last-vehicle answer cannot replace a confirmed current car");
        g_game.veh = nat::Ent{0x4000, 0};
        g_game.drives(g_game.veh, g_game.ped);
        g_game.seated = false;
        s.step(1.6f, f);
        check(s.handle() == current && !s.drivingNow(),
              "a driver answer without a filled seat cannot claim another vehicle");
        resetFake();
    }

    {
        // Getting out of a car that is still running. The complaint was the overlay staying on screen
        // "no matter what": a parked car with the engine on keeps its gearbox updating, and the box going
        // through the hook is the one signal that cannot tell driving from standing next to it. The game's
        // own seat answer is what ends it, and it is only ever allowed to end things, never to claim a car.
        resetFake();
        g_game.drives(g_game.veh, g_game.ped);
        const gbx::Readings a = box(6, 3.4f);
        nat::Scene s;
        nat::Scene::Frame f;
        f.gbx = 0x9000;
        f.g = &a;
        f.riding = true;
        float t = 0.0f;
        check(s.step(t, f).entered && s.proven() && s.driving(),
              "the driver is in a car LSW holds a handle for");
        g_game.seated = false;
        nat::Scene::Change last;
        int steps = 0;
        do {
            t += 0.1f;
            last = s.step(t, f);
            ++steps;
        } while (!last.left && steps < 20);
        check(steps == 6 && last.left && !s.driving(),
              "getting out of a running car is an exit, gearbox still updating, after the gone limit");
        check(g_game.seatCalls >= 6 && s.signature() == 0,
              "the seat is what answered for it, and the profile key goes with the seat");

        // Out of the seat for two tenths of a second - a door opened, a hop across the cab - is not a
        // new car, and the hysteresis that covers a reload has to cover this too.
        g_game.seated = true;
        nat::Scene blip;
        blip.step(0.0f, f);
        g_game.seated = false;
        blip.step(0.1f, f);
        blip.step(0.2f, f);
        g_game.seated = true;
        bool leftDuringBlip = false;
        for (int i = 0; i < 6; ++i) leftDuringBlip = blip.step(0.3f + 0.1f * i, f).left || leftDuringBlip;
        check(!leftDuringBlip && blip.driving() && blip.signature() != 0,
              "a brief blip off the seat is not getting out, and the car stays the same one");

        // A build that cannot answer for the seat is unknown, not a no.
        const nat::Ops saved = nat::ops();
        nat::Ops noSeat = fakeOps();
        noSeat.sitting = nullptr;
        nat::setOps(noSeat);
        g_game.seated = false;
        f.riding = true;
        nat::Scene blind;
        check(blind.step(0.0f, f).entered && blind.driving(),
              "where the native is not there, the box updating still says the player is in the car");
        // And with no handle to prove against - which is how a driver usually steps out, since the
        // entity is a question LSW only ever answers from inside the gearbox - an empty seat still
        // ends the ride, where the box updating alone used to keep it going.
        nat::Ops unprovenOps = fakeOps();
        unprovenOps.lastVehicle = nullptr;
        unprovenOps.driver = nullptr;
        nat::setOps(unprovenOps);
        g_game.seated = false;
        f.riding = true;
        nat::Scene unproven;
        check(!unproven.step(0.0f, f).entered && !unproven.driving(),
              "with nothing to prove, an empty seat still ends it");
        g_game.seated = true;
        nat::Scene back;
        check(back.step(0.0f, f).entered && back.driving() && !back.proven(),
              "and sitting down again brings it back the frame the seat is filled");

        // The seat alone names no car. Someone in the passenger seat of one, or in a vehicle LSW has
        // no gearbox for, is not the mod's business, so the caller's signal is still what decides.
        f.riding = false;
        nat::Scene noBox;
        check(!noBox.step(0.0f, f).entered && !noBox.driving(),
              "and being seated somewhere is never taken as driving this gearbox");
        nat::setOps(saved);
        resetFake();
    }

    {
        resetFake();
        g_game.drives(nat::Ent{0x33330, 0}, g_game.ped);  // a car the player is in, not the last one
        g_game.veh = nat::Ent{0x2000, 0};
        nat::Scene s;
        nat::Scene::Frame f;
        f.gbx = 0x9000;
        f.riding = true;
        s.step(0.0f, f);
        check(!s.proven() && std::strstr(s.why(), "last vehicle") != nullptr,
              "a last vehicle the player is not driving in is refused");
        resetFake();
    }

    {
        // The verification screen's search: pairs of words read out of the gearbox, one question a
        // frame, believed only when the game names the player as the driver twice.
        resetFake();
        const nat::Ent offeredEnt{0x1C4D5000, 0x0007};
        g_game.drives(offeredEnt, g_game.ped);
        nat::Scene s;
        check(!s.search(0.0f, nullptr, 0) && std::strstr(s.why(), "pointer-shaped") != nullptr,
              "with nothing offered there is nothing to ask");
        // Both cells go, because that is the width of a reference: the pair whose high lane is 7 is
        // the car the game answers for, and the one that is not pointer-shaped is never asked about.
        const nat::Scene::Offered words[3] = {
            {0x1A2B3000, 0x0007, 0x08}, {5, 0x0007, 0x10}, {0x1C4D5000, 0x0007, 0x28}};
        check(!s.search(0.1f, words, 3) && s.tried() == 2 &&
                  g_game.driverCalls == 1,
              "an address that is not pointer-shaped is never handed to a native");
        check(!s.search(0.2f, words, 3) && g_game.driverCalls == 2,
              "and one question is asked per frame, not one per candidate");
        check(!s.search(0.3f, words, 3) && !s.proven(), "one agreement is not enough");
        check(s.search(0.4f, words, 3) && s.proven() && s.handle() == offeredEnt,
              "two are: the game said the player drives this one");
        check(s.search(0.5f, words, 3) && g_game.driverCalls == 4,
              "and it stops asking the moment it has an answer");

        resetFake();
        nat::Scene nogame;
        const nat::Ops saved = nat::ops();
        nat::setOps(nat::Ops{});
        const nat::Scene::Offered one = {0x1C4D5000, 0, 0};
        check(!nogame.search(0.1f, &one, 1) &&
                  std::strstr(nogame.why(), "cannot say who drives") != nullptr,
              "and on a build that cannot say who drives a car, nothing is proven");
        g_game = Fake{};
        nat::setOps(saved);
        resetFake();
    }

    // --- stalling it and starting it again ------------------------------------------------------
    {
        resetFake();
        nat::Engine e;
        float t = 0.0f;
        nat::Engine::Out o = e.step(t, g_game.veh, g_game.engineOn, true, false, 0.9f);
        check(o.killed && !o.stalled && !e.stalled() && g_game.engineCalls == 1 &&
                  !g_game.engineOn,
              "the kill is asked for once, and the engine is not out yet");
        t += 0.1f;
        o = e.step(t, g_game.veh, g_game.engineOn, false, false, 0.9f);
        check(!o.stalled, "a tenth of a second is not yet a stall");
        t += 0.1f;
        o = e.step(t, g_game.veh, g_game.engineOn, false, false, 0.9f);
        check(o.stalled && e.stalled() && e.stallHolds() && !o.restarted,
              "an engine that stays out is a stall the mod can report");
        check(e.engineHealth(g_game.veh) == 1000.0f && e.engineHealth(nat::Ent{}) < 0,
              "and its health can be read for the reason why");
        const int calls = g_game.engineCalls;
        t += 0.1f;
        o = e.step(t, g_game.veh, g_game.engineOn, false, true, 0.9f);
        check(!o.cranked && g_game.engineCalls == calls,
              "the starter waits out the delay the driver set");
        for (int i = 0; i < 9; ++i) {
            t += 0.1f;
            o = e.step(t, g_game.veh, g_game.engineOn, false, true, 0.9f);
            if (o.cranked) break;
        }
        check(o.cranked && g_game.engineCalls == calls + 1 && !e.stalled(),
              "then it cranks, once, and not once a frame");
        t += 0.1f;
        o = e.step(t, g_game.veh, g_game.engineOn, false, false, 0.9f);
        check(o.restarted && e.restartHolds() && g_game.engineOn,
              "and it caught, which is the last part of the checklist");
        resetFake();
    }

    {
        // A build that puts its own engine back: LSW has to find out and stop promising a stall.
        resetFake();
        g_game.engineWorks = false;
        nat::Engine e;
        float t = 0.0f;
        e.step(t, g_game.veh, g_game.engineOn, true, false, 0.9f);
        nat::Engine::Out o;
        // A kill is only believed once the crankshaft has had time to fall through the revs, so the
        // verdict arrives a second and change after the pedal, not on the next frame.
        for (int i = 0; i < 20 && !o.gameTookOver; ++i) {
            t += 0.1f;
            o = e.step(t, g_game.veh, g_game.engineOn, false, false, 0.9f);
        }
        check(o.gameTookOver && !o.stalled && !e.stallHolds(),
              "the game restarting its own engine is reported, not hidden");
        check(std::strlen(o.note) > 0 && !e.stalled(), "with the note the HUD shows instead");
        resetFake();
    }

    {
        resetFake();
        g_game.engineStarts = false;
        nat::Engine e;
        float t = 0.0f;
        e.step(t, g_game.veh, g_game.engineOn, true, false, 0.9f);
        for (int i = 0; i < 4; ++i) {
            t += 0.1f;
            e.step(t, g_game.veh, g_game.engineOn, false, false, 0.9f);
        }
        nat::Engine::Out o;
        for (int i = 0; i < 12; ++i) {
            t += 0.1f;
            o = e.step(t, g_game.veh, g_game.engineOn, false, true, 0.9f);
            if (o.cranked) break;
        }
        check(o.cranked && !g_game.engineOn, "a crank the game will not honour leaves it out");
        const int calls = g_game.engineCalls;
        for (int i = 0; i < 60 && !o.refused; ++i) {
            t += 0.1f;
            o = e.step(t, g_game.veh, g_game.engineOn, false, true, 0.9f);
        }
        check(o.refused && e.restartHolds() == 0 && g_game.engineCalls == calls,
              "it is given up on after its own timeout, with no more calls made");
        for (int i = 0; i < 30; ++i) {
            t += 0.1f;
            e.step(t, g_game.veh, g_game.engineOn, false, false, 0.9f);
        }
        check(g_game.engineCalls == calls, "and a driver who stops asking gets no cranking");
        e.reset();
        check(!e.stalled() && e.killsHeld() == 0, "and a reset starts the watching again");
        resetFake();
    }

    // --- the game's action behind a bound pad button ------------------------------------------------
    {
        resetFake();
        nat::PadActions p;
        check(p.candidateCount() == 14 &&
                  std::strcmp(p.candidateName(0), "INPUT_HORN") == 0 &&
                  std::strcmp(p.candidateName(13), "INPUT_FRONTEND_PAUSE") == 0 &&
                  p.candidateName(-1) == nullptr && p.candidateName(14) == nullptr,
              "the pool is fourteen names, and no more than that");
        bool allPrefixed = true;
        for (int i = 0; i < p.candidateCount(); ++i)
            if (std::strncmp(p.candidateName(i), "INPUT_", 6) != 0) allPrefixed = false;
        check(allPrefixed,
              "every one carries the documented prefix, which is what the pedal probe was missing");
        check(p.provedCount() == 0 && p.barrenCount() == 0 && !p.proved(input::kPadLB) &&
                  p.heldCount() == 0 && p.note() == nullptr,
              "so nothing is proved, given up on or held back before anything has been pressed");
    }

    {
        // A press is only evidence about one button when that button is the only thing in hand.
        resetFake();
        nat::PadActions p;
        int ms = 0;
        const uint16_t lb = static_cast<uint16_t>(input::kPadLB);
        const uint16_t a = static_cast<uint16_t>(input::kPadA);
        check(pframe(p, ms, lb, lb, lb, false, false) == 0 && g_game.pressedCalls == 0,
              "with interception off a press names nothing and the game is not asked at all");
        check(pframe(p, ms, lb, lb, lb, false, true, false) == 0 && g_game.pressedCalls == 0,
              "nor while something else is in hand with it");
        check(pframe(p, ms, static_cast<uint16_t>(lb | a), lb, lb) == 0 && g_game.pressedCalls == 0,
              "and two buttons in one frame are not evidence about either");
        check(pframe(p, ms, a, lb, lb) == 0 && g_game.pressedCalls == 0,
              "nor a button LSW has not claimed");
        check(pframe(p, ms, lb, lb, 0) == 0 && g_game.pressedCalls == 0,
              "and nothing is watched on a button bound to nothing at all");
    }

    {
        resetFake();
        nat::PadActions p;
        int ms = 0;
        const uint16_t lb = static_cast<uint16_t>(input::kPadLB);
        const uint16_t x = static_cast<uint16_t>(input::kPadX);
        const uint16_t y = static_cast<uint16_t>(input::kPadY);
        const uint32_t horn = nat::hashKey("INPUT_HORN");
        const uint32_t radio = nat::hashKey("INPUT_VEH_NEXT_RADIO");
        g_game.set(horn, 0, true);  // the game says this button is the horn

        ppress(p, ms, lb, lb, lb, 9, horn, 0);
        check(!p.proved(input::kPadLB) && p.provedCount() == 0 && p.note() == nullptr,
              "one press names a control but does not prove it, and says nothing about it yet");
        check(std::strstr(p.why(), "control 0x") != nullptr,
              "the watch reports what it saw, by id and by group");

        ppress(p, ms, lb, lb, lb, 9, horn, 0);
        check(p.proved(input::kPadLB) && p.provedCount() == 1,
              "two presses that name the same control prove it");
        check(p.note() != nullptr && std::strstr(p.note(), "INPUT_HORN") != nullptr,
              "and the line it says out loud names the control the game answered for");
        check(g_game.logged("INPUT_HORN"), "which reaches the log");
        p.clearNote();
        check(p.note() == nullptr, "and a line is read once, not every frame");

        // A second button is learned on its own terms: what one button answered for is not evidence
        // about another.
        ppress(p, ms, x, x, x, 9, radio, 0);
        check(!p.proved(input::kPadX) && p.provedCount() == 1 && p.note() == nullptr,
              "a second button's first press proves nothing on its own");
        ppress(p, ms, x, x, x, 9, radio, 0);
        check(p.proved(input::kPadX) && p.provedCount() == 2,
              "and its own two agreeing presses prove it");
        p.clearNote();

        // A third button the game does not answer for at all.
        ppress(p, ms, y, y, y, 9);
        check(!p.proved(input::kPadY) && p.note() == nullptr && p.barrenCount() == 0,
              "a press nothing answers for names nothing, and is not yet a verdict");
        ppress(p, ms, y, y, y, 9);
        check(p.barrenCount() == 1 && p.provedCount() == 2,
              "two such presses give that button up, and leave the proved ones alone");
        check(p.note() != nullptr && std::strstr(p.note(), "no game control answers") != nullptr,
              "which is reported as such");
        check(g_game.logged("no game control answers"), "and the line reaches the log");
        p.clearNote();
        ppress(p, ms, y, y, y, 9);
        check(p.note() == nullptr, "and it is said once, not on every press after");

        // A proved button that stops answering: the game has just refused to confirm what LSW thought
        // it was, so the proof goes with it rather than disabling an action on a stale id.
        ppress(p, ms, lb, lb, lb, 9, horn, 0);
        check(p.proved(input::kPadLB) && p.provedCount() == 2,
              "and a third press that agrees again leaves the proof standing");
        ppress(p, ms, lb, lb, lb, 9);
        check(!p.proved(input::kPadLB) && p.provedCount() == 1,
              "but a proof does not outlive a press the game did not answer for, while the others stand");
    }

    {
        // The same defect on the pad side. A pooled name is tried in both input groups, so a button the
        // game does answer for showed two candidates moving together - which the watcher read as nothing
        // answering at all, and gave the button up on.
        resetFake();
        nat::PadActions p;
        int ms = 0;
        const uint16_t lb = static_cast<uint16_t>(input::kPadLB);
        const uint32_t horn = nat::hashKey("INPUT_HORN");
        auto press = [&]() {
            g_game.set(horn, 0, true);
            g_game.set(horn, 1, true);
            for (int i = 0; i < 9; ++i) pframe(p, ms, lb, lb, lb);
            g_game.set(horn, 0, false);
            g_game.set(horn, 1, false);
            pframe(p, ms, 0, lb, lb);
        };
        press();
        check(!p.proved(input::kPadLB),
              "one press names a control, however many groups it answered in");
        press();
        check(p.proved(input::kPadLB) && p.provedCount() == 1,
              "and two agreeing presses prove it, when the game answered for that control in both");
        check(p.note() != nullptr && std::strstr(p.note(), "INPUT_HORN") != nullptr,
              "the line it says out loud names the control");
        check(!g_game.logged("no game control answers"),
              "and the button is not given up on for a control that answered twice");
        check(p.heldCount() == 0, "with nothing held back before manual mode is on");
    }

    {
        // A control that answers even once the button is up is not the button's.
        resetFake();
        nat::PadActions p;
        int ms = 0;
        const uint16_t lb = static_cast<uint16_t>(input::kPadLB);
        const uint32_t horn = nat::hashKey("INPUT_HORN");
        g_game.set(horn, 0, true);
        for (int i = 0; i < 9; ++i) pframe(p, ms, lb, lb, lb);
        pframe(p, ms, 0, lb, lb);  // the release frame, with the control still answering
        for (int i = 0; i < 9; ++i) pframe(p, ms, lb, lb, lb);
        pframe(p, ms, 0, lb, lb);
        g_game.set(horn, 0, false);
        check(!p.proved(input::kPadLB) && p.provedCount() == 0,
              "a control that never lets go is not the button's, however clearly it answered while "
              "held");
        check(p.barrenCount() == 1, "and two such presses give the button up rather than retry for ever");

        // Two names answering for one button, equally: LSW cannot tell which the driver meant. Both
        // let go before the release frame, so the leak check has nothing to drop and the tie is the
        // only thing standing between the press and a control being believed.
        resetFake();
        nat::PadActions q;
        int ms2 = 0;
        const uint32_t radio = nat::hashKey("INPUT_VEH_NEXT_RADIO");
        g_game.set(horn, 0, true);
        g_game.set(radio, 0, true);
        for (int i = 0; i < 9; ++i) pframe(q, ms2, lb, lb, lb);
        g_game.set(horn, 0, false);
        g_game.set(radio, 0, false);
        pframe(q, ms2, 0, lb, lb);
        g_game.set(horn, 0, true);
        g_game.set(radio, 0, true);
        for (int i = 0; i < 9; ++i) pframe(q, ms2, lb, lb, lb);
        g_game.set(horn, 0, false);
        g_game.set(radio, 0, false);
        pframe(q, ms2, 0, lb, lb);
        check(!q.proved(input::kPadLB) && q.provedCount() == 0,
              "two names that answer equally leave the button unproved rather than picking one");
        check(q.barrenCount() == 1,
              "and two such presses are reported as nothing answering, because neither name won");
    }

    {
        // A press too short to be one: eight frames the game answers for, and a hundred and twelve
        // milliseconds in hand. The attempt is thrown away whole, clock and names together, so a flick
        // neither proves the button nor gives it up - the game did answer for it, and LSW has no right
        // to say it did not.
        resetFake();
        nat::PadActions p;
        int ms = 0;
        const uint16_t lb = static_cast<uint16_t>(input::kPadLB);
        const uint32_t horn = nat::hashKey("INPUT_HORN");
        ppress(p, ms, lb, lb, lb, 8, horn, 0);
        pidle(p, ms, 60);
        ppress(p, ms, lb, lb, lb, 8, horn, 0);
        pidle(p, ms, 60);
        check(!p.proved(input::kPadLB) && p.provedCount() == 0,
              "a flick is not a press, however many frames it answered for");
        check(p.barrenCount() == 0,
              "and a flick says nothing at all rather than giving the button up, because the game answered");
    }

    {
        // The window goes with the flick. A tap of the manual-mode switch is one, and a watch left
        // parked on that button keeps every other bound button unlearned until the deadline runs -
        // which is the whole of the switch's own tap, so the driver would never get past it.
        resetFake();
        nat::PadActions q;
        int ms2 = 0;
        const uint16_t lb = static_cast<uint16_t>(input::kPadLB);
        const uint16_t y = static_cast<uint16_t>(input::kPadY);
        const uint32_t horn = nat::hashKey("INPUT_HORN");
        ppress(q, ms2, lb, lb, lb, 8, horn, 0);
        ppress(q, ms2, y, y, y, 9, horn, 0);
        ppress(q, ms2, y, y, y, 9, horn, 0);
        check(q.proved(input::kPadY) && q.provedCount() == 1,
              "and a real press of another button is learned after a flick on the first");
    }

    {
        resetFake();
        nat::PadActions p;
        int ms = 0;
        const uint16_t lb = static_cast<uint16_t>(input::kPadLB);
        const uint32_t horn = nat::hashKey("INPUT_HORN");
        ppress(p, ms, lb, lb, lb, 9, horn, 0);
        ppress(p, ms, lb, lb, lb, 9, horn, 0);
        check(p.proved(input::kPadLB), "two agreeing presses prove the button's control");

        const int before = g_game.nDisabled;
        uint16_t out = 0;
        for (int i = 0; i < 5; ++i)
            out = static_cast<uint16_t>(out | pframe(p, ms, lb, lb, lb, true));
        check(out == lb && p.heldCount() == 1,
              "while it is held, with manual mode on and the button claimed, LSW holds it back");
        check(g_game.sawDisable(horn) && g_game.nDisabled > before,
              "re-issued every frame rather than set once, so it cannot outlive the press");
        check(g_game.enables == 0, "and not given back while the button is still in hand");

        check(pframe(p, ms, lb, 0, lb, true) == 0, "a button LSW has not claimed is never held back");
        check(g_game.enables > 0, "and what was held is given back the moment the hold ends");
        check(pframe(p, ms, lb, lb, lb, false) == 0 && p.heldCount() == 0,
              "and with manual mode off nothing is held back");
        check(pframe(p, ms, 0, lb, lb, true) == 0 && p.heldCount() == 0,
              "and the frame the button is up holds nothing");
        p.release();
        const int asked = g_game.enables;
        p.release();
        check(g_game.enables == asked, "and a release with nothing held asks for nothing");

        check(pframe(p, ms, lb, lb, lb, true) == lb && p.heldCount() == 1,
              "and it can be held again");
        const int ext = g_game.enables;
        p.release();
        check(g_game.enables == ext + 1 && p.heldCount() == 0,
              "and a release asked for from outside gives back exactly what was held");
    }

    {
        resetFake();
        nat::PadActions p;
        int ms = 0;
        const uint16_t lb = static_cast<uint16_t>(input::kPadLB);
        const uint32_t horn = nat::hashKey("INPUT_HORN");
        ppress(p, ms, lb, lb, lb, 9, horn, 0);
        ppress(p, ms, lb, lb, lb, 9, horn, 0);
        pframe(p, ms, lb, lb, lb, true);
        check(p.heldCount() == 1, "held while the button is in hand");

        p.reset();
        check(p.heldCount() == 0 && p.proved(input::kPadLB),
              "a reset stops the watch and gives back what was held, but keeps what two presses proved");
        check(std::strstr(p.why(), "stopped") != nullptr, "and says the watch was stopped");

        p.forget();
        check(!p.proved(input::kPadLB) && p.provedCount() == 0 && p.barrenCount() == 0,
              "a different build forgets every id, because they belong to the game that ran there");
    }

    {
        // No natives at all: nothing is asked and nothing is held.
        resetFake();
        nat::PadActions p;
        int ms = 0;
        const uint16_t lb = static_cast<uint16_t>(input::kPadLB);
        const nat::Ops saved = nat::ops();
        nat::setOps(nat::Ops{});
        check(pframe(p, ms, lb, lb, lb, true) == 0 && g_game.pressedCalls == 0,
              "on a build with no natives a press is not watched and nothing is held back");
        nat::setOps(saved);
        resetFake();
    }

    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}

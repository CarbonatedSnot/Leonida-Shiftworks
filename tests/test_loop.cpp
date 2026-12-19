// Does §13 actually happen? Get in a car, switch manual mode on with one button, work the clutch on
// a pad, launch, shift while driving, stall the engine by dumping the pedal, recover, and hand the
// car back at the end. Nothing here is a unit test: every layer was already proved on its own, so
// this one runs the real detour against a fake gearbox update (tests/fake_game.h), the real natives
// against a stand-in table (lsw_nat's ops), and the real frame in between, with a stand-in world on
// the other side that reports back what the mod actually did to it.
//
//   cl /std:c++17 /EHsc /W4 /Fe:build/test_loop.exe tests/test_loop.cpp src/lsw_loop.cpp src/lsw_bridge.cpp src/lsw_gbx.cpp src/lsw_hook.cpp src/lsw_find.cpp src/lsw_sim.cpp src/lsw_input.cpp src/lsw_nat.cpp src/lsw_cfg.cpp src/lsw_ui.cpp
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include <windows.h>

#include "../src/lsw_bridge.h"
#include "../src/lsw_cfg.h"
#include "../src/lsw_game.h"
#include "../src/lsw_input.h"
#include "../src/lsw_loop.h"
#include "../src/lsw_nat.h"
#include "../src/lsw_ui.h"
#include "fake_game.h"

namespace {

using namespace lsw;
using namespace fake;

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "[ok]  " : "[FAIL]", what);
    if (!ok) ++g_failures;
}

float cl01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }

// --- the car, the road, and the game's side of the input -----------------------------------------

constexpr float kDt = 1.0f / 60.0f;
constexpr int kGearsN = 7;                // index 0 is reverse, 1 is first, so six forward
constexpr float kIdleRad = 90.0f;         // about 860 rpm
constexpr float kTopRad = 640.0f;         // about 6100 rpm
constexpr float kTyreR = 0.34f;           // so revs = speed x ratio / tyre radius
constexpr uint32_t kModel = 0x5A5A1234u;  // what the game calls the car this gearbox belongs to
constexpr uint64_t kPed = 0x1122ull;
constexpr uint64_t kVeh = 0x1A2B3C40ull;  // planted at +0x10, where the offer scan looks
constexpr int kHandGroup = 1;             // the vehicle actions are not all in one group

struct World {
    fake::Box car;
    fake::Box other;  // a car driving past, with its own foot on its own pedal
    // The rest of the street. A rig that wants traffic turns it on, because the shape that starves the
    // search is thirty gearboxes updating after the player's own in the same physics step.
    fake::Box crowd[32];
    int traffic = 0;
    fake::Update update = nullptr;
    int physicsTicks = 1;

    uint64_t ped = kPed;
    uint64_t veh = kVeh;
    bool inCar = true;
    bool passenger = false;
    float speed = 0;
    float rad = kIdleRad;
    bool engineOn = true;
    bool autoShiftBetween = false;
    bool namedVehicle = false;
    bool swappedCars = false;
    int automaticShifts = 0;
    bool muteCar = false;
    // A build that drives the wheels from something other than the gate fields: LSW writes them, the game
    // leaves them alone, and the car goes anyway - which is exactly what "I pull the clutch in and it still
    // goes" looks like from the driver's seat, and what the heartbeat counters cannot tell apart from a gate
    // the game honours. Only the pedal verdict is supposed to notice, so this is what it is tested against.
    bool gateIgnored = false;    // the player's gearbox stops being updated while the street keeps going
    // And the street's with it: a ride with nothing to aim at, which is what the search phase of a first ride
    // looks like from the inside, and the one state where the plate has no gearbox to print.
    bool muteStreet = false;
    int nAim = 0;            // how many times the frame went looking for a gearbox
    int nBack = 0;           // and how many times it had to go back to the one it had let go of
    int nUnblock = 0;        // and how many times it had to find out how the box takes a gear
    int nQuiet = 0;          // and how many times it had to give that up
    char lastAim[200] = "";
    bool lastWasOurs = false;  // the last update finished with one of LSW's orders in its fields
    float health = 940.0f;  // read by the dashboard, and left alone by a grind

    // The ids this build answers for, all of them learned by watching rather than assumed.
    uint32_t accelId = 0, brakeId = 0, handId = 0, upId = 0, downId = 0;
    int accelGroup = 0, brakeGroup = 0, handGroup = kHandGroup, upGroup = 0, downGroup = 0;
    // A control the stand-in answers for on a pad button, which is how the game's own action behind a bound
    // button is modelled: zero means this build names nothing for it, which is the honest default.
    uint32_t padId = 0;
    int padGroup = 0;
    uint16_t padBit = 0;
    float gameAccel = 0, gameBrake = 0;  // the game smooths a trigger; it is not the raw axis

    input::PadRaw pad;
    struct Hold {
        uint32_t id;
        int group;
    } off[16];
    int noff = 0;
    int disables = 0, enables = 0, reissues = 0;
    int kills = 0, cranks = 0, crankTakes = 0, honours = 0, logs = 0;
    // Long enough for the whole give-up line: it carries the gear map, the pin, both limiter readings and the
    // ratio table, and a rig that clipped it at 256 could not assert the ratios at the end of it.
    char lastLog[512] = "";
    // The unblock line, kept apart: a rig that shifts twice has three more log lines on top of it
    // by the time the second change is over, and which one the box answered is the thing being asserted.
    char lastUnblock[240] = "";
    // Likewise the line written when an aimed box stops answering with the driver still in the seat: the
    // rig keeps the ride going afterwards, so a test cannot find it on lastLog by the time it looks.
    char lastQuiet[240] = "";
    // Likewise the line a ride writes while it is in manual mode with nothing in hand: it is the one a driver
    // can be asked for when the plate says MANUAL and nothing else happens, and the ride keeps running after it.
    char lastWait[640] = "";
    int nWait = 0;
    // Likewise what the pad button -> key watcher had to say: a button whose press the layer forwards as a
    // key LSW can take, or one it sends along a path this build has no lever on. §6's evidence, in words.
    char lastKey[256] = "";
    // And what the control watcher had to say about the game's own action behind a bound button: the line
    // that names the control two presses agreed on, or the one that gives a button up. Kept apart from
    // lastLog, which only holds the last line of any kind.
    char lastPad[256] = "";
    int nPad = 0;
    // And the line that says out loud which buttons are kept by their own game action, written when manual
    // mode comes on. Kept apart from lastPad, which only holds the two verdict lines a press can earn.
    char lastHeld[256] = "";
    int nHeld = 0;
    // And the two lines about the clutch itself: what the car did while the foot was on the floor, and the
    // frame the analog field was found not to be ours. Both are said once and the ride carries on, so neither
    // can be found on lastLog by the time the test looks.
    char lastPedal[400] = "";
    int nPedal = 0;
    char lastTier[400] = "";
    int nTier = 0;

    bool holds(uint32_t id, int group) const {
        for (int i = 0; i < noff; ++i)
            if (off[i].id == id && off[i].group == group) return true;
        return false;
    }

    // What the driver asked for, and whether the game is still allowed to hear it.
    void allow(uint32_t id, int group, bool on) {
        int at = -1;
        for (int i = 0; i < noff; ++i)
            if (off[i].id == id && off[i].group == group) {
                at = i;
                break;
            }
        if (on) {
            if (at < 0) return;
            off[at] = off[--noff];
            ++enables;
            return;
        }
        if (at >= 0) {
            ++reissues;  // held back is re-asked every frame, so it can never lapse
            return;
        }
        if (noff < 16) {
            off[noff].id = id;
            off[noff].group = group;
            ++noff;
        }
        ++disables;  // only a control that was not already held counts as taken
    }

    float normal(int group, uint32_t id) const {
        if (holds(id, group)) return 0.0f;  // suppressed: the game reads nothing
        if (id == accelId && group == accelGroup) return gameAccel;
        if (id == brakeId && group == brakeGroup) return gameBrake;
        return -1.0f;  // a control this build has no name for
    }

    bool pressed(int group, uint32_t id) const {
        if (holds(id, group)) return false;  // and no press either
        if (id == accelId && group == accelGroup) return gameAccel > 0.05f;
        if (id == brakeId && group == brakeGroup) return gameBrake > 0.05f;
        if (id == handId && group == handGroup) return (pad.buttons & input::kPadA) != 0;
        if (id == upId && group == upGroup) return (pad.buttons & input::kPadB) != 0;
        if (id == downId && group == downGroup) return (pad.buttons & input::kPadX) != 0;
        if (padId != 0 && id == padId && group == padGroup) return (pad.buttons & padBit) != 0;
        return false;
    }

    void engine(uint64_t v, bool on, int instant, int starter) {
        (void)instant;
        (void)starter;
        if (v != this->veh) return;
        if (on) {
            ++cranks;
            engineOn = true;
            ++crankTakes;  // the stand-in is honest enough to refuse a crank in gear
        } else {
            ++kills;
            engineOn = false;
            ++honours;
        }
    }

    // How much of the engine the box is passing. Read from the live fields rather than from the bridge's
    // snapshot of the update, because that is where the wheels are driven from: whatever the update did
    // with them on the way through, the torque path runs after it returns, on whatever the box holds then.
    // A build that reasserts its own gate at the end of an update therefore shows up here as a car that
    // keeps pulling away with the pedal on the floor - which is the complaint this whole layer has to answer.
    float grip() const {
        if (gateIgnored) return 1.0f;
        switch (car.state()) {
            case game::kDriveNone: return 0.0f;
            case game::kDriveScaled: return cl01(car.clutch());
            case game::kDriveAllOrNone:
            case game::kDriveAllOrNone2: return car.noTorque() ? 0.0f : 1.0f;
            default: return 1.0f;
        }
    }

    void step(float dt) {
        gameAccel += (pad.rt - gameAccel) * (14.0f * dt);  // a trigger is smoothed, not copied
        gameBrake += (pad.lt - gameBrake) * (14.0f * dt);
        if (gameAccel < 0.001f) gameAccel = 0.0f;
        if (autoShiftBetween && gameAccel > 0.8f && car.engaged() < car.high()) {
            const int gear = car.engaged() + 1;
            gbx::putI32(car.obj, game::F_ENGAGED, gear);
            gbx::putI32(car.obj, game::F_WANTED, gear);
            ++automaticShifts;
        }
        const float g = grip();
        const int eng = car.engaged();
        const float ratio = eng >= 0 && eng < car.count() ? std::fabs(car.ratios[eng]) : 0.0f;

        if (!engineOn) {
            rad -= (0.35f * rad + 45.0f) * dt;
            if (rad < 0.0f) rad = 0.0f;
        } else {
            const float wheels = speed * ratio / kTyreR;
            const float foot = kIdleRad * (1.0f + 1.25f * gameAccel);
            // Geared to the road while the clutch is up, on the throttle while it is not.
            float want = gameAccel > 0.05f ? (foot > wheels ? foot : wheels)
                                           : (g > 0.5f ? (wheels > 0.9f * foot ? wheels : 0.9f * foot)
                                                       : foot);
            // A running stand-in never quits by itself: only the kill LSW asks for stops it, so the
            // stall this test sees is LSW's stall, found the way the mod has to find one.
            if (want < kIdleRad * 0.62f) want = kIdleRad * 0.62f;
            if (want > kTopRad * 1.03f) want = kTopRad * 1.03f;
            rad += (want - rad) * (dt * (g > 0.5f ? 16.0f : 5.0f));
        }

        float pull = 0.0f;
        // A meshed gear drives the wheels, whatever the box numbers it with: index 0 is reverse on a car and
        // first on a motorcycle, and the difference is in the box, not in the world standing in for it.
        const int fst = car.first() >= 0 ? car.first() : 1;
        if (engineOn && g > 0.05f && eng >= fst && ratio > 0.05f && rad > kIdleRad * 0.7f)
            pull = 32.0f * gameAccel * g / (1.0f + ratio);
        const float drag = 0.42f * speed + 0.05f + 6.5f * gameBrake;
        speed += (pull - drag) * dt;
        if (speed < 0.0f) speed = 0.0f;
    }

    void drive() {
        const unsigned long long before = bridge::info().applied;
        if (update != nullptr) {
            // The rig's way of making one gearbox stop answering while the street keeps running: the seat
            // stays filled, the finder keeps seeing every other box, and only the player's own goes quiet.
            if (!muteCar) {
                for (int tick = 0; tick < physicsTicks; ++tick)
                    update(swappedCars ? &other : &car, gameAccel, kIdleRad, kTopRad, rad);
            }
            if (muteStreet) return;
            update(swappedCars ? &car : &other, 0.85f, 74.0f, 560.0f, 210.0f);  // never the driver's pedal
            for (int i = 0; i < traffic && i < 32; ++i)
                update(&crowd[i], 0.55f + 0.01f * static_cast<float>(i), 72.0f, 570.0f, 190.0f);
        }
        lastWasOurs = bridge::info().applied != before;
    }

    void fresh(uintptr_t entry) {
        physicsTicks = 1;
        fake::resetLiveBoxes();
        autoShiftBetween = false;
        namedVehicle = false;
        swappedCars = false;
        automaticShifts = 0;
        car.build(kGearsN, 0, 1, kRoad);
        other.build(6, 0, 1, kRoad);
        for (int i = 0; i < 32; ++i) crowd[i].build(6, 0, 1, kRoad);
        traffic = 0;
        std::memcpy(car.obj + 0x10, &veh, sizeof(veh));  // the box knows its vehicle
        speed = 0.0f;
        rad = kIdleRad;
        engineOn = true;
        inCar = true;
        muteCar = false;
        gateIgnored = false;
        lastWasOurs = false;
        lastUnblock[0] = 0;
        lastQuiet[0] = 0;
        lastWait[0] = 0;
        nWait = 0;
        nAim = 0;
        nBack = 0;
        nQuiet = 0;
        nUnblock = 0;
        lastAim[0] = 0;
        lastKey[0] = 0;
        gameAccel = gameBrake = 0.0f;
        noff = 0;
        disables = enables = reissues = 0;
        kills = cranks = crankTakes = honours = 0;
        pad = input::PadRaw();
        pad.present = true;
        update = reinterpret_cast<fake::Update>(entry);
    }
};

World g_w;

// --- the natives, which the stand-in world answers for -------------------------------------------

bool o_pressed(void*, int group, uint32_t id) { return g_w.pressed(group, id); }
float o_normal(void*, int group, uint32_t id) { return g_w.normal(group, id); }
void o_allow(void*, int group, uint32_t id, bool on) { g_w.allow(id, group, on); }
uint32_t o_hash(void*, const char* text) { return nat::hashKey(text); }
// The stand-in's references carry their identity in the first cell and nothing in the second, which
// is all the frame is concerned with: it never takes a handle apart, only hands one back.
nat::Ent o_ped(void*) { return nat::Ent{g_w.ped, 0}; }
nat::Ent o_lastVehicle(void*) { return g_w.namedVehicle ? nat::Ent{g_w.veh, 0} : nat::Ent{}; }
nat::Ent o_driver(void*, nat::Ent v) {
    return (v.a == g_w.veh && g_w.inCar && !g_w.passenger) ? nat::Ent{g_w.ped, 0} : nat::Ent{};
}
// IS_PED_SITTING_IN_ANY_VEHICLE: whether the player is in a seat anywhere. The stand-in agrees with
// its own driver answer, so the seat only ever bites where the handle has not been proven - which is
// the frame the driver steps out of a car that is still running its gearbox.
bool o_sitting(void*, nat::Ent who) { return g_w.inCar && who.a == g_w.ped; }
uint32_t o_model(void*, nat::Ent e) { return e.a == g_w.veh ? kModel : 0; }
float o_speed(void*, nat::Ent e) { return e.a == g_w.veh ? g_w.speed : -1.0f; }
float o_health(void*, nat::Ent v) { return v.a == g_w.veh ? g_w.health : -1.0f; }
void o_engine(void*, nat::Ent v, bool on, int instant, int starter) {
    g_w.engine(v.a, on, instant, starter);
}
void o_log(void*, const char* text) {
    ++g_w.logs;
    std::snprintf(g_w.lastLog, sizeof g_w.lastLog, "%s", text);
    if (std::strstr(text, "two presses agreed") || std::strstr(text, "no game control answers")) {
        std::snprintf(g_w.lastPad, sizeof g_w.lastPad, "%s", text);
        ++g_w.nPad;
    }
    if (std::strstr(text, "held back by control id")) {
        std::snprintf(g_w.lastHeld, sizeof g_w.lastHeld, "%s", text);
        ++g_w.nHeld;
    }
    if (std::strstr(text, "pedal down with ")) {
        std::snprintf(g_w.lastPedal, sizeof g_w.lastPedal, "%s", text);
        ++g_w.nPedal;
    }
    if (std::strstr(text, "put its own clutch back")) {
        std::snprintf(g_w.lastTier, sizeof g_w.lastTier, "%s", text);
        ++g_w.nTier;
    }
    if (std::strstr(text, "takes the gear it is sent once")) {
        std::snprintf(g_w.lastUnblock, sizeof g_w.lastUnblock, "%s", text);
        ++g_w.nUnblock;
    }
    if (std::strstr(text, "the box went quiet")) {
        std::snprintf(g_w.lastQuiet, sizeof g_w.lastQuiet, "%s", text);
        ++g_w.nQuiet;
    }
    if (std::strstr(text, "manual mode is on with no gearbox in hand")) {
        std::snprintf(g_w.lastWait, sizeof g_w.lastWait, "%s", text);
        ++g_w.nWait;
    }
    if (std::strstr(text, "this is my gearbox")) {
        ++g_w.nAim;
        std::snprintf(g_w.lastAim, sizeof g_w.lastAim, "%s", text);
    }
    if (std::strstr(text, "back on the box")) {
        ++g_w.nBack;
        std::snprintf(g_w.lastAim, sizeof g_w.lastAim, "%s", text);
    }
    if (std::strstr(text, "reaches the game as the key") || std::strstr(text, "no key follows") ||
        std::strstr(text, "turns up with"))
        std::snprintf(g_w.lastKey, sizeof g_w.lastKey, "%s", text);
}

nat::Ops makeOps() {
    nat::Ops o;
    o.ctx = nullptr;
    o.pressed = &o_pressed;
    o.normal = &o_normal;
    o.allow = &o_allow;
    o.hashKey = &o_hash;
    o.ped = &o_ped;
    o.lastVehicle = &o_lastVehicle;
    o.driver = &o_driver;
    o.sitting = &o_sitting;
    o.model = &o_model;
    o.speed = &o_speed;
    o.dead = nullptr;  // exactly as the plugin leaves it: no documented way to ask
    o.engineHealth = &o_health;
    o.engineOn = &o_engine;
    o.log = &o_log;
    return o;
}

// --- the rig: the settings, the bindings and the frame --------------------------------------------

const char* kIni = "build/test_loop_settings.ini";
int g_saves = 0;
bool rigSave(void* ctx);
void rigLog(void*, const char* text) { o_log(nullptr, text); }
// Whether this rig's ViceHook answers for one key at a time. Off by default, which is the build the
// plugin ships on: the keys LSW proves are then what makes the frame's blank safe rather than the lever
// itself. A block below flips it to see the finer route taken and the blank left alone.
bool g_keyBlock = false;
bool rigKeyBlock(void*) { return g_keyBlock; }
uint16_t rigPadMask(void*) { return input::kGameReadButtons; }

struct Rig {
    cfg::Store store;
    cfg::Settings set;
    input::Map map;
    loop::Loop loop;
    Rig() : loop(set, map, store) {
        // The rig's shift tests are about whether the box is pinned and the gauge follows, and a grind
        // would move every one of them three seconds later. The grind has its own block, switched on
        // there, so nothing else in this file depends on it.
        set.sim.grindClutchless = false;
        // Same reason for the dump: a rig releases the clutch by lifting a button in one frame, which is
        // precisely what a dump is, and most blocks here want a foot coming off through the bite instead.
        set.sim.clutchDump = false;
        loop::Sinks s;
        s.ctx = this;
        s.log = &rigLog;
        s.save = &rigSave;
        s.keyBlock = &rigKeyBlock;
        loop.setSinks(s);
    }
};

bool rigSave(void* ctx) {
    ++g_saves;
    return static_cast<Rig*>(ctx)->store.saveFile(kIni);
}

// The control ids a previous session's probing earned, written the way lsw_nat writes them.
void seedControls(cfg::Store& st) {
    // The cache is only good for the build it was made on, so it is stamped with what the bridge
    // reports for this one - which is what start() will hand to Controls::load().
    st.setInt(nat::kSection, "build", static_cast<int>(bridge::info().peTimestamp));
    const nat::Which ws[] = {nat::kAccel, nat::kBrake, nat::kShiftUp, nat::kShiftDown};
    const uint32_t ids[] = {g_w.accelId, g_w.brakeId, g_w.upId, g_w.downId};
    const int groups[] = {g_w.accelGroup, g_w.brakeGroup, g_w.upGroup, g_w.downGroup};
    for (int i = 0; i < 4; ++i) {
        const std::string key = nat::keyOf(ws[i]);
        char hex[16];
        std::snprintf(hex, sizeof hex, "0x%08X", ids[i]);
        st.set(nat::kSection, key, hex);
        st.setInt(nat::kSection, key + "_group", groups[i]);
        st.set(nat::kSection, key + "_name", nat::candidateName(ws[i], 0));
    }
}

void worldSetup() {
    g_w.accelId = nat::hashKey(nat::candidateName(nat::kAccel, 0));
    g_w.brakeId = nat::hashKey(nat::candidateName(nat::kBrake, 0));
    g_w.handId = nat::hashKey(nat::candidateName(nat::kHandbrake, 0));
    g_w.upId = nat::hashKey(nat::candidateName(nat::kShiftUp, 0));
    g_w.downId = nat::hashKey(nat::candidateName(nat::kShiftDown, 0));
}

// --- the devices ----------------------------------------------------------------------------------

uint8_t g_keys[256] = {0};
int g_ms = 0;
int g_scaledSeen = 0, g_flagCut = 0;
Rig* g_rig = nullptr;

void padBit(bool on, uint16_t bit) {
    if (on)
        g_w.pad.buttons |= bit;
    else
        g_w.pad.buttons = static_cast<uint16_t>(g_w.pad.buttons & ~bit);
}
void holdRT(float v) { g_w.pad.rt = v; }
void holdLT(float v) { g_w.pad.lt = v; }
void keyDown(bool on, int vk) { g_keys[vk & 0xFF] = on ? 1 : 0; }

void tick() {
    g_w.step(kDt);
    g_w.drive();
    loop::In in;
    in.seconds = kDt;
    in.ms = g_ms;
    in.pad = g_w.pad;
    in.keys = g_keys;
    g_rig->loop.frame(in);
    g_ms += 17;

    // What the physics step actually ran on, for a frame the update finished with our order in it: the
    // fields as the box holds them now, not as they read inside the detour.
    if (g_w.lastWasOurs) {
        const int state = g_w.car.state();
        if (state == game::kDriveScaled && g_w.car.clutch() > 0.02f && g_w.car.clutch() < 0.98f)
            ++g_scaledSeen;
        if (state == game::kDriveAllOrNone && g_w.car.noTorque()) ++g_flagCut;
    }
}

void run(int n) {
    for (int i = 0; i < n; ++i) tick();
}

template <class F>
bool runUntil(int cap, F done) {
    for (int i = 0; i < cap; ++i) {
        tick();
        if (done()) return true;
    }
    return false;
}

void rampRT(int frames, float to) {
    const float from = g_w.pad.rt;
    for (int i = 1; i <= frames; ++i) {
        holdRT(from + (to - from) * (float(i) / float(frames)));
        tick();
    }
    holdRT(to);
}

void tapPad(uint16_t bit) {
    padBit(true, bit);
    run(2);
    padBit(false, bit);
    run(3);
}

void tapKey(int vk) {
    keyDown(true, vk);
    run(2);
    keyDown(false, vk);
    run(3);
}

// Work the accelerator the way a driver looking for their own car would.
void pedalSweeps(Rig& r, int passes) {
    (void)r;
    for (int i = 0; i < passes; ++i) {
        rampRT(14, 0.0f);
        rampRT(14, 1.0f);
    }
}

bool attach(uintptr_t entry) {
    bridge::detachAt();
    char why[160] = "";
    return bridge::attachAt(entry, kPrologue, sizeof(kPrologue), why, sizeof why);
}

// --- the overlay, recorded -------------------------------------------------------------------------

float g_maxX = 0, g_maxY = 0;
int g_rects = 0, g_lines = 0, g_texts = 0;
std::string g_drawn;

void p_rect(void*, const ui::Rect& r, uint32_t) {
    ++g_rects;
    if (r.x + r.w > g_maxX) g_maxX = r.x + r.w;
    if (r.y + r.h > g_maxY) g_maxY = r.y + r.h;
}
void p_line(void*, float x1, float, float x2, float, float, uint32_t) {
    ++g_lines;
    if (x1 > g_maxX) g_maxX = x1;
    if (x2 > g_maxX) g_maxX = x2;
}
float p_width(void*, const char* s, float size) {
    return static_cast<float>(std::strlen(s)) * 0.5f * (size > 0 ? size : 1.0f);
}
void p_text(void*, float x, float y, float size, ui::Align, const char* s, uint32_t) {
    ++g_texts;
    if (x + p_width(nullptr, s, size) > g_maxX) g_maxX = x + p_width(nullptr, s, size);
    if (y + size > g_maxY) g_maxY = y + size;
    g_drawn += s;
    g_drawn += '|';
}

ui::Painter recorder() {
    ui::Painter p;
    p.ctx = nullptr;
    p.rect = &p_rect;
    p.line = &p_line;
    p.text = &p_text;
    p.width = &p_width;
    return p;
}

}  // namespace

int main() {
    std::printf("lsw_loop\n");
    CreateDirectoryA("build", nullptr);
    DeleteFileA(kIni);
    nat::setOps(makeOps());
    worldSetup();
    for (int i = 0; i < static_cast<int>(nat::kCount); ++i)
        std::printf("    key %d = %s / %s\n", i, nat::keyOf(static_cast<nat::Which>(i)),
                nat::candidateName(static_cast<nat::Which>(i), 0));

    const uintptr_t honestFn = makeUpdateFn(true);      // leaves the fields LSW wrote alone
    const uintptr_t dishonestFn = makeUpdateFn(false);  // runs its own clutch over ours
    // A build that decides its own torque path at the end of every update: LSW's gate is gone from the
    // box before the wheels are driven from it. This is the one where a clutch can silently do nothing.
    const uintptr_t reassertFn = makeUpdateFn(true, true);
    // A build that refuses to change gear at all while the box is standing outside the range it was given.
    // This is the shape that turned one shift into a dead transmission, and the rig had never modelled it.
    const uintptr_t jamFn = makeUpdateFn(true, false, true);
    check(honestFn != 0 && dishonestFn != 0 && reassertFn != 0 && jamFn != 0,
          "four gearbox builds were assembled");
    if (!honestFn || !dishonestFn || !reassertFn || !jamFn) return 1;

    // --- the one piece of policy the frame owns, asked about on its own --------------------------
    {
        sim::Command idle;
        idle.pin = false;
        idle.target = 3;
        gbx::Order o = loop::orderFor(idle, true);
        check(o.mode == gbx::Mode::kNone && o.low < 0 && o.high < 0 && o.wanted < 0,
              "a command that pins nothing writes into nothing");

        sim::Command locked;
        locked.pin = true;
        locked.torque = 1.0f;
        locked.low = locked.high = locked.target = 2;
        o = loop::orderFor(locked, true);
        check(o.mode == gbx::Mode::kNone && o.low == 2 && o.high == 2 && o.wanted == 2,
              "with the pedal up it is the gear alone that moves, not the torque");

        sim::Command slip = locked;
        slip.torque = 0.4f;
        slip.analogClutch = true;
        o = loop::orderFor(slip, true);
        check(o.mode == gbx::Mode::kAnalog && std::fabs(o.torque - 0.4f) < 0.002f,
              "a build that honours the analog field gets real slip");
        o = loop::orderFor(slip, false);
        check(o.mode == gbx::Mode::kBinary,
              "and one that overwrites it gets the proven flag instead");

        sim::Command disengaged = slip;
        disengaged.cutTorque = true;
        o = loop::orderFor(disengaged, true);
        check(o.mode == gbx::Mode::kCut && o.torque == 0.0f,
              "and an open drivetrain cuts the drive outright, switch or no switch");

        sim::Command beyond = locked;
        beyond.low = beyond.high = beyond.target = 40;
        o = loop::orderFor(beyond, true);
        check(o.wanted == 40 && o.mode == gbx::Mode::kNone,
              "an order is the command verbatim: the number that caps a gear is the box's own limit");
    }

    // --- before the hook is in, the frame is inert ------------------------------------------------
    {
        Rig r;
        g_rig = &r;
        std::memset(g_keys, 0, sizeof g_keys);
        g_w.fresh(honestFn);
        seedControls(r.store);  // stamped with whatever the bridge knows, which is nothing yet

        char why[160] = "";
        check(!r.loop.start(why, sizeof why), "with no gearbox update hooked, LSW declines to run");
        check(why[0] != 0, "and says why rather than failing quietly");

        padBit(true, input::kPadLS);  // the driver is already holding the switch down
        holdRT(1.0f);
        run(6);
        check(bridge::info().updates == 0, "an unstarted frame visits no gearbox at all");
        check(!r.loop.manual() && !r.loop.driving(), "and it switches nothing on");
        check(!r.loop.live().driving && r.loop.live().model == 0,
              "the dashboard has no car in it either");
        check(g_w.disables == 0 && g_w.enables == 0, "no control was touched");
        check(bridge::aimed() == 0, "no gearbox was written to");
        padBit(false, input::kPadLS);
        run(2);
    }

    // ============================================== the honest build: the whole of §13
    Rig rigA;
    g_rig = &rigA;
    std::memset(g_keys, 0, sizeof g_keys);
    g_scaledSeen = g_flagCut = 0;
    g_w.fresh(honestFn);
    const unsigned long long appliedAt0 = bridge::info().applied;
    seedControls(rigA.store);
    check(attach(honestFn), "the detour goes in over the update");

    char why[160] = "";
    check(rigA.loop.start(why, sizeof why), "and LSW takes the wheel");
    run(12);
    check(rigA.loop.live().hooked, "the frame knows it is hooked");
    check(bridge::aimed() == 0, "with nothing found yet it aims at nothing");
    check(std::strstr(rigA.loop.gearSource(), "fallback") != nullptr,
          "and drives on a fallback shape it tells the driver about");  // §8
    check(bridge::info().applied == appliedAt0,
          "while it looks, not one byte is written to any gearbox");  // §11

    // --- finding the player's own box out of every box on the road ---------------------------------
    pedalSweeps(rigA, 2);
    holdRT(0.55f);
    run(12);
    check(runUntil(140, [&] { return bridge::aimed() != 0; }),
          "the pedal, worked, names the gearbox the driver is driving");
    check(bridge::aimed() == reinterpret_cast<uintptr_t>(&g_w.car), "and it is the right one");
    check(bridge::info().applied == appliedAt0,
          "finding it wrote nothing: the car is still the game's to drive");
    run(2);
    check(std::strcmp(rigA.loop.gearSource(), "read from the gearbox") == 0,
          "the gears now come from the box itself");  // §8
    check(rigA.loop.gears().count == kGearsN && rigA.loop.gears().top == kGearsN - 1 &&
              rigA.loop.gears().first == 1 && rigA.loop.gears().reverse == 0,
          "seven indices, reverse under the first: not a number LSW assumed");
    check(std::fabs(rigA.loop.gears().ratio[1] - kRoad[1]) < 0.001f && rigA.loop.gears().fromGame,
          "and the ratio table came over too, which is what rev matching needs");
    check(rigA.loop.live().fromGame && rigA.loop.signature() != 0,
          "the dashboard says so, and the frame has this transmission's signature");
    check(g_w.disables == 0, "and finding the car still touched no control at all");

    // --- earning the vehicle handle out of the box --------------------------------------------------
    check(runUntil(40, [&] { return rigA.loop.live().speed >= 0.0f; }),
          "a pointer inside the gearbox leads to a vehicle, and the game answers for it");
    check(rigA.loop.live().model == kModel, "and the car it names is the one being driven");
    check(std::strstr(rigA.loop.live().carName, "model 0x") != nullptr,
          "which is what the screens then call the car");
    holdLT(1.0f);
    runUntil(120, [&] { return g_w.speed < 0.02f; });
    check(g_w.speed < 0.02f, "the driver brings the car to a halt");
    holdRT(0.0f);
    holdLT(0.0f);
    run(20);
    check(g_w.rad > kIdleRad * 0.9f && g_w.engineOn, "and it is still idling");

    // --- §2's switch, on the pad, with no keyboard in sight -----------------------------------------
    const int holdsAt0 = g_w.disables;
    tapPad(input::kPadLS);
    check(rigA.loop.manual() && rigA.loop.driving(), "one button on the pad is manual mode");
    check(g_w.disables > holdsAt0,
          "the game's own shifting is held back while it does, so the two cannot fight");  // §2
    check(g_w.holds(g_w.upId, g_w.upGroup) && g_w.holds(g_w.downId, g_w.downGroup),
          "both shift controls, taken by id from the file a previous session left");
    check(rigA.loop.live().display != sim::Display::kOff, "and the gauge lights up");

    // --- the handbrake, found by asking the driver to press it ---------------------------------------
    const nat::Controls* kn = rigA.loop.live().controls;
    check(kn != nullptr, "the screens can read what the natives know");
    padBit(false, input::kPadA);
    rigA.loop.probeControl(nat::kHandbrake);
    run(4);
    check(kn->probing() && kn->probe() == nat::kHandbrake, "the probe is armed for one action");
    padBit(true, input::kPadA);
    run(12);
    padBit(false, input::kPadA);
    runUntil(30, [&] { return !kn->probing(); });
    check(!kn->probing(), "one round of the driver's own press settles it");
    check(kn->found(nat::kHandbrake).fromGame && kn->found(nat::kHandbrake).id == g_w.handId,
          "the game's own record answers for the button the driver just used");  // §6
    check(kn->found(nat::kHandbrake).group == kHandGroup,
          "and the group it lives in, which is half of naming a control");
    check(!g_w.holds(g_w.handId, g_w.handGroup),
          "the round needs the game to see the press, so LSW never holds that one back");
    check(g_w.noff == 2, "and the detour took nothing beyond the two shift controls");  // §11
    // The handbrake lives on the same button as neutral in the default layout, so the driver's own
    // round leaves the car in N. Foot on the clutch first, then the gear back: a stopped car held in
    // gear with the pedal up is the engine's own way of saying no, and this test needs the launch,
    // not a stall, out of it.
    // A button released *is* a pedal dumped - the dump has its own block below - and what this one wants
    // is a foot lifting through the bite, which is the rig's default setting.
    padBit(true, input::kPadLB);
    check(runUntil(60, [&] { return rigA.loop.live().clutch > 0.97f; }),
          "the pedal comes to the floor while the button is held, and not in one frame");  // §4
    tapPad(input::kPadB);
    check(rigA.loop.live().display == sim::Display::kDigit && g_w.car.engaged() == 1,
          "and a shift out of neutral picks the gear back up");  // §3
    check(!rigA.loop.live().stalled && g_w.engineOn,
          "a stopped car in gear keeps its engine while the pedal is down");  // §4
    check(g_w.speed < 0.02f, "and the drive is open: the car stays where it was");
    rampRT(14, 0.9f);
    check(g_w.speed < 0.05f, "so none of that throttle reaches the wheels");  // §4
    check(g_w.rad > kIdleRad * 1.2f, "and the engine takes it as free revs instead");  // §4
    const int slipAt = g_scaledSeen;
    padBit(false, input::kPadLB);  // up at the rate the driver set, through the bite
    check(runUntil(160, [&] { return g_w.speed > 1.3f; }),
          "the wheels find grip through a half-raised pedal and the car moves");  // §13
    check(g_scaledSeen > slipAt,
          "and the state it moved on was real slip, not a drive that was on or off");  // §4
    check(rigA.loop.analogProven(), "the build is caught leaving the clutch float alone, twice");
    check(rigA.loop.live().rpmShare > 0.15f && rigA.loop.live().rpmShare <= 1.0f,
          "and the gauge has a number for the revs it slips against");
    run(40);
    check(rigA.loop.live().grip > 0.99f && g_w.speed > 1.0f,
          "foot off the pedal, the drive locks up and the car is under way");

    // --- what the pedal line says, which is the only answer to "I pull the clutch in and it still goes" ---
    // The counters on the heartbeat prove the fields were written and left alone. They cannot prove the game
    // drives from them, because a field it never reads is also a field it never rewrites - so the verdict has
    // to come from the car, and a rig that models the car is the only place it can be tested.
    runUntil(150, [&] { return g_w.speed > 6.0f; });
    const int pedalLines = g_w.nPedal;
    padBit(true, input::kPadLB);
    rampRT(10, 1.0f);
    check(runUntil(200, [&] { return g_w.nPedal > pedalLines; }),
          "a foot held on the floor with the throttle open earns one line about what the car did");
    check(std::strstr(g_w.lastPedal, "pedal down with ") != nullptr &&
              std::strstr(g_w.lastPedal, "drivetrain opened") != nullptr,
          "and on a box that drives from the gate, it says the drivetrain opened");
    check(g_w.nPedal - pedalLines == 1, "once for the press, and not once a frame while it is held");
    padBit(false, input::kPadLB);
    run(30);

    // The other way round, which is the half a reassuring instrument would leave out. Same writes, same
    // "gate left alone" counters, a car that never stops pulling: unless the line can say so, it proves the
    // mod wrote a number and nothing about the clutch.
    g_w.gateIgnored = true;
    const int pedalAtLie = g_w.nPedal;
    runUntil(90, [&] { return g_w.speed > 9.0f; });
    padBit(true, input::kPadLB);
    rampRT(10, 1.0f);
    check(runUntil(240, [&] { return g_w.nPedal > pedalAtLie; }),
          "a build that drives through the gate still gets a verdict, taken off the car");
    check(std::strstr(g_w.lastPedal, "still being driven by the wheels") != nullptr,
          "and it says the car kept pulling, which is the whole of the complaint");
    check(g_w.speed > 9.0f, "and the stand-in really did drive straight through a pedal on the floor");
    padBit(false, input::kPadLB);
    g_w.gateIgnored = false;
    run(30);

    // --- shifting, up and down, while moving ------------------------------------------------------------
    const int holdsNow = g_w.disables;
    tapPad(input::kPadB);  // B is the upshift
    check(runUntil(40, [&] { return g_w.car.engaged() == 2; }),
          "one tap takes second through the game's own clamp");
    check(rigA.loop.live().gear == 2, "the gauge moved with it");
    check(rigA.loop.live().rpmShare > 0.15f && rigA.loop.live().rpmShare <= 1.0f,
          "and the revs bar moves with the engine it is slipping");
    check(g_w.disables == holdsNow, "a shift takes no control the mode had not already taken");
    padBit(true, input::kPadLB);
    run(10);
    tapPad(input::kPadX);  // X is the downshift
    check(runUntil(40, [&] { return g_w.car.engaged() == 1; }),
          "and a downshift with the pedal in goes back where it came from");  // §3
    padBit(false, input::kPadLB);
    run(14);

    // --- a gear taken without the pedal is paid for, and one at a standstill is refused -------------
    // The grind is what the synchros do instead of the clutch: the gear arrives, later, and the engine
    // is the thing that keeps the score, because a plugin on this build cannot play a sound.
    const int gearAt = g_w.car.engaged();
    rigA.set.sim.grindClutchless = true;
    rigA.set.sim.grindSeconds = 1.0f;
    rampRT(24, 0.85f);
    runUntil(120, [] { return g_w.speed > 3.0f; });
    const float healthAt = g_w.health;
    tapPad(input::kPadB);  // up, with nothing touching the clutch
    run(8);
    check(std::strstr(rigA.loop.live().note, "grinding") != nullptr,
          "the gauge says the gear is being ground in");
    check(g_w.car.engaged() == gearAt, "and the gear is not in yet");
    check(runUntil(90, [&] { return g_w.car.engaged() == gearAt + 1; }),
          "it arrives when the seconds are up, and not before");
    check(g_w.health == healthAt, "and nothing about it touches the engine's health");
    rigA.set.sim.grindClutchless = false;
    rigA.set.sim.grindSeconds = 3.0f;

    // Stopped, the same tap is refused outright: at zero there is nothing to synchronise against.
    // A foot stays on the throttle through it, so what follows is about the clutch and not about the
    // engine stopping, which has its own block further down.
    holdRT(0.3f);
    holdLT(1.0f);
    check(runUntil(150, [] { return g_w.speed <= 0.6f; }), "the car is brought up short");
    run(10);
    check(g_w.engineOn && !rigA.loop.live().stalled, "and it is still running while it is asked for");
    tapPad(input::kPadB);
    run(8);
    check(g_w.car.engaged() == gearAt + 1, "stopped, a gear is refused with the pedal on the floor");
    check(std::strstr(rigA.loop.live().note, "standstill") != nullptr, "and the gauge says why");
    // A refusal is a refusal: the tap is spent, and the driver asks again once the pedal is down.
    padBit(true, input::kPadLB);  // the clutch, held in
    check(runUntil(60, [&] { return rigA.loop.live().clutch > 0.9f; }), "the pedal reaches the floor");
    tapPad(input::kPadB);
    check(runUntil(40, [&] { return g_w.car.engaged() == gearAt + 2; }),
          "asked again with the clutch in, the gear goes");
    // The rest of the run drives from where it left the box, so put it back and get moving again.
    padBit(true, input::kPadLB);
    tapPad(input::kPadX);
    runUntil(60, [&] { return g_w.car.engaged() == gearAt + 1; });
    tapPad(input::kPadX);
    runUntil(60, [&] { return g_w.car.engaged() == gearAt; });
    padBit(false, input::kPadLB);
    holdLT(0.0f);
    rampRT(20, 0.85f);
    runUntil(120, [] { return g_w.speed > 3.0f; });

    // --- the clutch dump, on the pad, as the driver asked for it ------------------------------------
    // Hold the gas and the pedal, let the pedal go fast, and the wheels are meant to break away. What a
    // plugin on this build can actually do is the part that makes it a dump at all: throw the drivetrain
    // out, hold it there while the engine comes up against nothing, then let the plates back together
    // with the throttle still on the floor. The rig's wheels answer to the gate the box is left holding,
    // so an open drivetrain shows up as a car that stops being pulled and an engine that takes revs.
    rigA.set.sim.clutchDump = true;
    rigA.set.sim.dumpHold = 0.5f;
    padBit(true, input::kPadLB);
    check(runUntil(60, [&] { return rigA.loop.live().clutch > 0.97f; }),
          "with the throttle down, the pedal is taken to the floor");
    const float speedAtDump = g_w.speed;
    const float radAtDump = g_w.rad;
    padBit(false, input::kPadLB);  // and gone, in the frame a button takes
    run(3);
    check(rigA.loop.live().dumping, "the model took that as a dump, not as an engagement");  // §5
    check(g_w.grip() < 0.01f, "and the drivetrain is open while it is being paid for");  // §4
    check(g_w.car.engaged() == gearAt, "the gear the driver has is untouched by it");  // §3
    run(30);
    check(g_w.speed < speedAtDump, "so the car stops being pulled and comes down on its own drag");
    check(g_w.rad > radAtDump, "and the engine climbs into nothing instead of into the road");  // §4
    check(runUntil(90, [&] { return !rigA.loop.live().dumping; }),
          "the hold is a length of time, not a state the car is left in");  // §2
    check(runUntil(90, [&] { return rigA.loop.live().grip > 0.99f; }),
          "then the plates are back together and the wheels have it");  // §13
    check(g_w.speed > 0.5f && !rigA.loop.live().stalled,
          "the car is under way again, with its engine, from one press and no menu");  // §2
    // Off, the very same release is only a clutch: a feature the driver did not ask for must be absent,
    // not merely quiet.
    rigA.set.sim.clutchDump = false;
    padBit(true, input::kPadLB);
    runUntil(60, [&] { return rigA.loop.live().clutch > 0.97f; });
    padBit(false, input::kPadLB);
    run(3);
    check(!rigA.loop.live().dumping, "switched off, the same release dumps nothing");
    runUntil(60, [&] { return rigA.loop.live().grip > 0.99f; });

    // --- §2's takeover, as far as this layer is able to take it ------------------------------------------
    // The layer keeps a group - the d-pad, A and B - and only for the frame it is asked for. LSW asks
    // while one of those is in the driver's hand, so the press is its own, and stops asking the moment
    // it is not, so a button nobody bound stays with the game.
    check(!rigA.loop.blocked().padNav, "nothing the driver is holding: the pad's nav stays the game's");
    padBit(true, input::kPadUp);  // the starter, and inside the group the layer can reach
    run(2);
    check(rigA.loop.blocked().padNav,
          "while a button of that group is in hand, the game is not told about it");  // §2
    padBit(false, input::kPadUp);
    run(2);
    check(!rigA.loop.blocked().padNav, "and it is handed back the moment the button is");
    padBit(true, input::kPadLB);  // a shoulder: LSW reads it, no plugin can hide it
    run(2);
    check(!rigA.loop.blocked().padNav,
          "a button outside the group is read without taking the group with it");
    padBit(false, input::kPadLB);
    run(2);
    check(std::strstr(rigA.loop.padKept(), "b") != nullptr &&
              std::strstr(rigA.loop.padKept(), "dpad_up") != nullptr,
          "the mode says which of the driver's buttons the game is kept from");  // §12
    check(std::strstr(rigA.loop.padAlso(), "lb") != nullptr &&
              std::strstr(rigA.loop.padAlso(), "l3") != nullptr,
          "and which of them stay the game's as well, rather than letting the driver guess");

    // --- the key the layer sends in a button's place ----------------------------------------------------
    // This build's pad blocking is the group above, so a shoulder cannot be taken from the game as a
    // button. It can be taken as the key the layer hands the game in its place - which is how a pad button
    // reaches a console-forwarded game at all - and which key that is gets watched for rather than read out
    // of the layer's bindings file. One press is a hint; two that agree are a pair; and a pair is asked for
    // only on the frames its button is in hand, so nothing is left held.
    const int kQ = 0x51;  // what this rig's layer happens to send for the left shoulder
    auto gameSeesKey = [&](int vk) {
        const loop::Blocked& b = rigA.loop.blocked();
        for (int i = 0; i < b.nKeys; ++i)
            if (b.keys[i] == static_cast<uint16_t>(vk)) return true;
        return false;
    };
    auto pressPair = [&](int bit, int vk) {
        padBit(true, static_cast<uint16_t>(bit));
        if (vk) keyDown(true, vk);
        run(2);
        padBit(false, static_cast<uint16_t>(bit));
        if (vk) keyDown(false, vk);
        run(4);
    };
    g_w.lastKey[0] = 0;
    pressPair(input::kPadLB, kQ);
    check(g_w.lastKey[0] == 0 && !gameSeesKey(kQ),
          "one press names no pair: the key stays the game's and nothing is said about it");
    pressPair(input::kPadLB, kQ);
    check(std::strstr(g_w.lastKey, "reaches the game as the key q") != nullptr,
          "two that agree say the pair out loud");  // §12: the driver is told, not left to guess
    check(std::strstr(rigA.loop.padKeys(), "lb=q") != nullptr,
          "and the self-check lists the button under the key it takes");
    padBit(true, input::kPadLB);
    keyDown(true, kQ);
    run(2);
    check(gameSeesKey(kQ), "while the button is held, that key is the game's no longer");  // §1
    padBit(false, input::kPadLB);
    keyDown(false, kQ);
    run(2);
    check(!gameSeesKey(kQ), "and it is handed straight back the frame the button is");  // §4
    // The blank is this build's only lever on a whole key, and a key the car is driven with in hand is what
    // refuses it. A key LSW has proved its own button sends is not a foot on a pedal, so the proved pair is
    // what makes the frame's blank available on exactly the presses a takeover used to lose.
    padBit(true, input::kPadLB);
    keyDown(true, kQ);
    run(2);
    check(rigA.loop.blocked().keyboard, "the press of a proved button keeps the keyboard from the game");
    keyDown(true, 0x57);  // W
    run(2);
    check(!rigA.loop.blocked().keyboard && gameSeesKey(kQ),
          "but a foot on the throttle refuses the blank, and only the button's own key is asked for");  // §3
    keyDown(false, 0x57);
    padBit(false, input::kPadLB);
    keyDown(false, kQ);
    run(4);
    // The relief has to reach a key the car is driven with, or the veto would be the whole answer. A button
    // proved to send W is the driver's own switch for it, not their foot, so a press of it is blanked even
    // with W in hand - and an unproven W at the same place never gets that. The gauge's own row is borrowed
    // for the press and put back, and the four edges leave it toggled an even number of times.
    {
        const int kW = 0x57;
        input::Chord y;
        y.pad = input::kPadY;
        rigA.map.bind(input::Fn::kHud).pad = y;
        g_w.lastKey[0] = 0;
        pressPair(input::kPadY, kW);
        pressPair(input::kPadY, kW);
        check(std::strstr(g_w.lastKey, "reaches the game as the key w") != nullptr,
              "a button proved to send a driving key is named out loud like any other");  // §12
        padBit(true, input::kPadY);
        keyDown(true, kW);
        run(2);
        check(rigA.loop.blocked().keyboard && gameSeesKey(kW),
              "the frame's blank covers the key its own button sends, which an unproven W refuses");  // §1
        padBit(false, input::kPadY);
        keyDown(false, kW);
        run(4);
        check(!rigA.loop.blocked().keyboard, "and letting go hands the keyboard straight back");  // §4
        pressPair(input::kPadY, kW);  // four edges: the row is where it was found
        rigA.map.bind(input::Fn::kHud).pad = input::Chord{};
        check(rigA.set.hud.show, "and the row this borrowed is left alone");
    }
    // A button proved to bring no key with it is said to be unreachable rather than left looking broken:
    // the layer forwards it along a path - a mouse button, a pad action - no plugin of this build can take.
    g_w.lastKey[0] = 0;
    pressPair(input::kPadX, 0);
    pressPair(input::kPadX, 0);
    check(std::strstr(g_w.lastKey, "no key follows x") != nullptr,
          "and a button the layer never forwards as a key says so");
    check(std::strstr(g_w.lastKey, "keeps reaching the game") != nullptr,
          "and says what that costs the driver, since a line that only names the gap leaves a blocker that "
          "cannot work looking like a bug");  // §13
    check(std::strstr(rigA.loop.padAlso(), "x") != nullptr &&
              std::strstr(rigA.loop.padKeys(), "x=") == nullptr,
          "it stays named with the buttons the game goes on seeing");
    // Where the layer does answer for one key at a time, that is the whole of the ask. §1 is per button, and
    // blanking every key to take one is the wrong trade when the finer lever exists.
    g_keyBlock = true;
    padBit(true, input::kPadLB);
    keyDown(true, kQ);
    run(2);
    check(gameSeesKey(kQ) && !rigA.loop.blocked().keyboard,
          "with the per-key export, only the button's own key is taken and the keyboard stays alone");
    padBit(false, input::kPadLB);
    keyDown(false, kQ);
    // §4 from the other side: manual mode off, and the proved pair changes nothing. The asks stop because
    // LSW stops making them, so the game has its keys back with nothing to unwind.
    g_keyBlock = false;
    run(2);
    tapPad(input::kPadLS);
    pressPair(input::kPadLB, kQ);
    padBit(true, input::kPadLB);
    keyDown(true, kQ);
    run(2);
    check(!gameSeesKey(kQ) && !rigA.loop.blocked().keyboard && !rigA.loop.blocked().padNav,
          "switched off, no key and no button is held back, proved or not");  // §4
    padBit(false, input::kPadLB);
    keyDown(false, kQ);
    run(2);
    tapPad(input::kPadLS);  // and the mode is left on for the drives below
    run(4);

    // --- neutral, and the drive that is not there ---------------------------------------------------------
    tapPad(input::kPadA);
    check(rigA.loop.live().display == sim::Display::kNeutral,
          "A finds neutral, and says N rather than a number");  // §3
    check(bridge::info().endState == game::kDriveNone,
          "and the drive through it is cut, not merely slipping");  // §3
    tapPad(input::kPadB);
    check(rigA.loop.live().display == sim::Display::kDigit && g_w.car.engaged() == 1,
          "and any gear the driver asks for leaves it");

    // --- the ladder goes on below first: 1, N, R, all from the one button --------------------------------
    // §3's gear list ends in two detents under first, and a driver who runs out of gears at a light
    // should land on them instead of on a tap that did nothing. Stopped, pedal held - the only way a
    // dog gear will take the box.
    padBit(true, input::kPadLB);
    holdRT(0.0f);
    holdLT(0.6f);
    check(runUntil(240, [&] { return g_w.speed < 0.2f; }), "the car is brought to a stop, clutch in");
    holdLT(0.0f);
    run(4);
    tapKey('1');
    check(runUntil(40, [&] { return g_w.car.engaged() == 1; }), "and first gear is picked directly");
    tapPad(input::kPadX);
    check(runUntil(30, [&] { return rigA.loop.live().display == sim::Display::kNeutral; }),
          "one tap down past first is neutral, not a request thrown away");  // §3
    tapPad(input::kPadX);
    check(runUntil(30, [&] { return rigA.loop.live().display == sim::Display::kReverse; }),
          "and the next tap is reverse, the rung an H-pattern puts under neutral");  // §3
    check(g_w.car.engaged() == 0 && g_w.car.low() == 0 && g_w.car.high() == 0,
          "both limits sit on it, so backing up goes through the game's own clamp");
    tapPad(input::kPadB);
    check(runUntil(40, [&] {
        return rigA.loop.live().display == sim::Display::kDigit && g_w.car.engaged() == 1;
    }),
          "and one tap up from reverse is first again");
    // The pedal stays held: what comes next is §13's stall, which needs the car stopped in gear with a
    // foot on the clutch, and a box released here would stall the engine before the test asks it to.
    run(6);

    // --- §13's hard part: stalling it by dropping the pedal ------------------------------------------------
    holdRT(0.0f);
    padBit(true, input::kPadLB);  // the foot goes in before the brake, the way it has to
    check(runUntil(40, [&] { return rigA.loop.live().clutch > 0.97f; }),
          "the pedal is back on the floor");
    holdLT(0.4f);
    check(runUntil(200, [&] { return g_w.speed < 0.6f; }), "and the car is braked to a crawl in gear");
    holdLT(0.0f);
    run(4);
    check(!rigA.loop.live().stalled && g_w.engineOn,
          "a car held on its clutch while it slows keeps running");  // §4
    padBit(false, input::kPadLB);  // dumped: the pedal is let go as fast as a foot lets it go
    check(runUntil(40, [&] { return !g_w.engineOn; }),
          "the engine is stopped by the way the clutch was released");  // §5, §13
    run(4);
    check(rigA.loop.live().stalled, "the gauge says STALLED");
    check(bridge::info().endState == game::kDriveNone,
          "and the drive is taken off the wheels with it");  // §5
    check(std::strstr(rigA.loop.live().note, "stall") != nullptr, "and the note says so");

    // --- starting it again, still with no keyboard ----------------------------------------------------------
    const int cranksAt = g_w.cranks;
    rigA.set.sim.restartDelay = 0.3f;
    padBit(true, input::kPadLB);  // pedal down, which is how a stalled car is recovered
    check(runUntil(120, [&] { return g_w.engineOn; }), "the starter is asked for");  // §5
    check(g_w.cranks > cranksAt && g_w.crankTakes > cranksAt,
          "and the engine takes, with the clutch in rather than by pushing the car");
    check(!rigA.loop.live().stalled && rigA.loop.manual(),
          "manual mode survived it, and the switch is still the driver's");
    padBit(false, input::kPadLB);
    rampRT(20, 0.7f);
    check(runUntil(140, [&] { return g_w.speed > 1.0f; }),
          "and it pulls away again, as if nothing had happened");
    rigA.set.sim.restartDelay = 0.9f;

    // --- §9's HUD, drawn to nothing -------------------------------------------------------------------------
    g_drawn.clear();
    g_maxX = g_maxY = 0;
    g_rects = g_lines = g_texts = 0;
    rigA.loop.draw(recorder());
    // The plate is the panel plus a track and a lit length for each bar - four shapes with a foot on
    // the floor, since a bar at zero has no length to draw - and three marks: the gear, the rev count
    // and the mode sign. It has no border, and no diagnosis written across it.
    check(g_texts >= 3 && g_rects >= 4, "the gauge draws itself over the game");  // §9
    check(g_maxX <= 1.001f && g_maxY <= 1.001f, "and stays inside the frame it is drawn into");
    check(g_drawn.find("MANUAL") != std::string::npos, "it says which mode the driver is in");
    check(std::strlen(rigA.loop.live().source) > 3, "and where the gears came from");
    // Which car was found, and how, is a diagnosis. It belongs on the self-check screen and in the log;
    // a handle written across the plate is a mod menu pretending to be a tachometer.
    check(g_drawn.find("entity") == std::string::npos && g_drawn.find("0x") == std::string::npos,
          "and nothing about the car's identity is drawn on it");

    // --- §7's menu, on the same pad -------------------------------------------------------------------------
    padBit(true, input::kPadView);
    run(2);
    padBit(false, input::kPadView);
    run(2);
    check(rigA.loop.menuOpen(), "View opens LSW's own screens, not the game's");
    check(rigA.loop.blocked().keyboard && rigA.loop.blocked().padNav,
          "and while they are open the game takes neither the keyboard nor the pad's nav");
    check(rigA.loop.menu().itemCount() > 8, "the dashboard lists what the driver can change");
    tapPad(input::kPadLB);
    check(rigA.loop.menuOpen(), "the pedal shoulder on its own closes nothing");
    padBit(true, input::kPadDown);
    run(2);
    padBit(false, input::kPadDown);
    run(2);
    check(rigA.loop.menu().selected() == 5,
          "the d-pad reaches the first switch, past the text every screen opens with");  // §6
    tapPad(input::kPadX);
    check(rigA.loop.menuOpen() && g_w.car.engaged() == 1,
          "and a shift pressed while the screens are up is the menu's, not the gearbox's");  // §7
    padBit(true, input::kPadA);
    run(2);
    padBit(false, input::kPadA);
    run(4);
    check(!rigA.loop.manual(), "A on switch manual mode switches it off, from the controller");
    check(rigA.loop.live().display == sim::Display::kOff,
          "and the game drives the car again the same frame");
    padBit(true, input::kPadLS);
    run(2);
    padBit(false, input::kPadLS);
    run(4);
    check(rigA.loop.manual(), "the switch on the pad brings it straight back");
    padBit(true, input::kPadB);
    run(2);
    padBit(false, input::kPadB);
    run(2);
    check(!rigA.loop.menuOpen(), "and the screens close without a keyboard");

    // Which shoulder turns a page is the whole of §7's "no keyboard needed", and it is the one row of the
    // layout the pedal moved over. Paging on the shoulder the pedal lives on would be a menu that pulled
    // the clutch in with it, so the page rides on the other one - and a bare shoulder does nothing at all.
    tapPad(input::kPadView);
    check(rigA.loop.menuOpen(), "the screens come back on the same button");
    const ui::Section here = rigA.loop.menu().section();
    tapPad(input::kPadRB);
    check(rigA.loop.menuOpen() && rigA.loop.menu().section() == here,
          "a shoulder on its own turns no page");
    padBit(true, input::kPadRB);
    tapPad(input::kPadRight);
    padBit(false, input::kPadRB);
    run(2);
    check(rigA.loop.menuOpen() && rigA.loop.menu().section() != here,
          "the shoulder the pedal left behind pages, held into right");  // §7
    padBit(true, input::kPadRB);
    tapPad(input::kPadLeft);
    padBit(false, input::kPadRB);
    run(2);
    check(rigA.loop.menu().section() == here, "and back again held into left");
    tapPad(input::kPadLB);
    check(rigA.loop.menu().section() == here, "and the pedal shoulder held into left pages nothing");
    padBit(true, input::kPadLB);
    tapPad(input::kPadLeft);
    padBit(false, input::kPadLB);
    run(2);
    check(rigA.loop.menuOpen() && rigA.loop.menu().section() == here,
          "not even with the pedal to the floor, which is what keeps a menu from shifting the car");
    tapPad(input::kPadView);
    check(!rigA.loop.menuOpen(), "and they close again the way they opened");

    // --- getting out of the car ------------------------------------------------------------------------------
    g_w.inCar = false;
    check(runUntil(40, [&] { return !rigA.loop.live().driving; }),
          "the frame notices the driver has gone");  // §2
    check(runUntil(60, [&] { return g_w.noff == 0 && !rigA.loop.manual(); }),
          "the hold is let go within a second of the driver leaving, not left on");  // §2, §11
    check(g_w.enables == g_w.disables,
          "every control it took is back with the game, and none of them stuck");  // §2, §11
    const unsigned long long written = bridge::info().applied;
    run(8);
    check(bridge::info().applied == written,
          "and the gearbox is not being written to any more");
    check(bridge::info().target == 0 && bridge::aimed() == 0,
          "the old gearbox aim is cleared so the next vehicle cannot inherit it");  // §8
    check(rigA.loop.live().profileCount >= 1, "the car it drove is remembered, not wiped");  // §8

    // --- back in, on the keyboard, without a restart -----------------------------------------------------------
    check(rigA.loop.live().device[0] == 'p', "the driver has been on a pad");
    g_w.inCar = true;
    pedalSweeps(rigA, 2);
    check(runUntil(160, [&] { return rigA.loop.live().driving; }),
          "and getting back in identifies the car from fresh driving evidence");  // §2
    rampRT(14, 0.0f);
    tapKey(0x75);  // F6
    check(rigA.loop.menuOpen() && rigA.loop.live().device[0] == 'k',
          "one key opens the screens, and the keyboard is answering now");  // §6
    check(!rigA.loop.manual(),
          "leaving the car switched manual mode off, so the button is the driver's again");
    tapKey('M');
    check(rigA.loop.manual(), "the same switch answers on the keyboard as on the pad");  // §6
    check(runUntil(20, [&] { return g_w.noff == 2; }),
          "and the game's own shifting is held back again, from the other device");
    tapKey(0x77);  // F8
    check(!rigA.set.hud.show, "F8 hides the gauge");  // §9
    tapKey(0x77);
    check(rigA.set.hud.show, "and brings it back");
    tapKey(0x75);  // F6
    check(!rigA.loop.menuOpen(), "F6 puts the screens away again");
    // The gear these taps start from is whatever the drives above left the box in, and with the ask the
    // shift arrives instead of merely being noticed - so the rule proven here is relative motion on the
    // cached keys, which is what §7's binding carry-over is actually for.
    const int gKey = g_w.car.engaged();
    tapKey(VK_PRIOR);
    check(runUntil(40, [&] { return g_w.car.engaged() == gKey + 1; }),
          "Page Up shifts from the keyboard, on the bindings a previous session cached");  // §7
    tapKey(VK_NEXT);
    check(runUntil(40, [&] { return g_w.car.engaged() == gKey; }), "and Page Down takes it back");

    // --- a bound key that the game would also act on (§2) ---------------------------------------------
    // The layer cannot take one key, so it takes the whole keyboard - but only on the frames a key the
    // driver bound to LSW is in hand and no key the car is driven with is. Anything wider than that is
    // a mod that eats the game's map, menu and chat, which is the worse of the two ways to be wrong.
    keyDown(true, VK_PRIOR);
    run(2);
    check(rigA.loop.blocked().keyboard,
          "a bound key in hand takes the keyboard away from the game for that frame");
    keyDown(true, 'W');
    run(2);
    check(!rigA.loop.blocked().keyboard,
          "and not while the car is being driven with the other hand");
    keyDown(false, 'W');
    keyDown(false, VK_PRIOR);
    run(2);
    check(!rigA.loop.blocked().keyboard, "and it is handed back the moment the key is");
    keyDown(true, 0x09);  // tab: the game's own, bound to nothing here
    run(2);
    keyDown(false, 0x09);
    check(!rigA.loop.blocked().keyboard, "a key nobody bound stays entirely the game's");

    // --- what a session leaves behind ---------------------------------------------------------------------------
    rigA.set.sim.shiftDelayMs = 250;
    rigA.loop.saveNow();
    check(g_saves > 0, "the frame writes the file when the driver changes something");  // §11
    check(std::strcmp(rigA.store.str(cfg::kTransmission, "shift_delay_ms", ""), "250") == 0,
          "the shift delay is in it under the transmission section");
    cfg::Store onDisk;
    check(onDisk.loadFile(kIni), "and the file is really on disk");
    cfg::Settings s2;
    input::Map m2;
    cfg::readStore(onDisk, s2, m2);
    check(s2.sim.shiftDelayMs == 250, "a new session reads the driver's settings back");
    nat::Controls c2;
    c2.load(onDisk, bridge::info().peTimestamp);
    check(c2.found(nat::kAccel).id == g_w.accelId && !c2.found(nat::kAccel).fromGame,
          "with the controls the probe earned, cached for this build");
    cfg::SavedBox sb;
    check(cfg::readBox(onDisk, kModel, sb) && sb.count == kGearsN &&
              std::fabs(sb.ratio[1] - kRoad[1]) < 0.001f,
          "and this car's gearbox, so the next one starts knowing it");  // §8
    check(g_w.logs > 0, "and the run is in the log the caller asked for");

    // ============================================== a build that runs its own clutch
    rigA.loop.stop();
    check(g_w.enables >= g_w.disables && g_w.noff == 0, "stopping hands every control back");
    check(!bridge::info().installed, "and takes the detour out of the game's bytes");
    std::memset(g_keys, 0, sizeof g_keys);
    g_scaledSeen = g_flagCut = 0;
    g_w.fresh(dishonestFn);
    Rig rigB;
    g_rig = &rigB;
    seedControls(rigB.store);
    check(attach(dishonestFn), "the hook goes onto the other build");
    check(rigB.loop.start(why, sizeof why), "and LSW runs on it too");
    const int keptAtB = static_cast<int>(bridge::info().clutchKept);
    const int overAtB = static_cast<int>(bridge::info().clutchOverruled);

    // With the driver's switch off, a field this build has never honoured is never even written.
    rigB.set.analogWanted = false;
    pedalSweeps(rigB, 2);
    holdRT(0.6f);
    check(runUntil(160, [&] { return bridge::aimed() != 0; }),
          "the same pedal work finds the same car on a different build");  // §8
    tapPad(input::kPadLS);
    padBit(true, input::kPadLB);
    run(10);
    rampRT(24, 0.85f);
    run(6);
    padBit(false, input::kPadLB);
    run(12);
    check(bridge::info().clutchKept == keptAtB && bridge::info().clutchOverruled == overAtB,
          "with the analog clutch switched off, that argument is never put to the game");  // §12
    check(!rigB.loop.analogProven() && g_scaledSeen == 0,
          "so the unproven field is not written to, and not claimed either");
    check(g_flagCut > 0, "everything the clutch does goes through the flag that is proven");

    // Let it ask once: the build answers by overwriting the number, and LSW learns from that.
    rigB.set.analogWanted = true;
    const int scaledAtAsk = g_scaledSeen;
    const int tierAtAsk = g_w.nTier;
    padBit(true, input::kPadLB);
    run(8);
    rampRT(24, 0.9f);
    run(4);
    padBit(false, input::kPadLB);
    run(12);
    check(bridge::info().clutchOverruled > overAtB,
          "allowed to ask, it is caught putting its own number back over ours");
    check(!rigB.loop.analogProven(), "so the analog tier is closed on this car for good");
    check(g_w.nTier == tierAtAsk + 1 && std::strstr(g_w.lastTier, "put its own clutch back") != nullptr,
          "and the frame it is closed is said out loud, once, rather than left for the driver to feel");
    check(g_scaledSeen - scaledAtAsk <= 2,
          "the trial gets the couple of frames it is judged on, and no more");
    const int scaledAtDead = g_scaledSeen;
    padBit(true, input::kPadLB);
    run(12);
    padBit(false, input::kPadLB);
    run(12);
    check(g_scaledSeen == scaledAtDead,
          "and a pedal worked afterwards never puts state 4 back in the box");  // §12
    check(runUntil(140, [&] { return g_w.speed > 1.2f; }),
          "which still launches the car: the fallback is a working clutch, not a consolation");
    tapPad(input::kPadB);  // B is the upshift
    check(runUntil(40, [&] { return g_w.car.engaged() == 2; }),
          "and the gear is still pinned, which was never the disputed part");  // §3

    // §13's stall, on the tier that needs no unproven field at all. Off the throttle first: a
    // stalled engine is one that was asking for less than the wheels would let it turn.
    holdRT(0.0f);
    holdLT(1.0f);
    runUntil(140, [&] { return g_w.speed < 0.05f; });
    holdLT(0.0f);
    padBit(true, input::kPadLB);
    run(12);
    padBit(false, input::kPadLB);
    check(runUntil(60, [&] { return !g_w.engineOn; }),
          "and a dumped clutch stalls it there too, through the flag alone");  // §5, §13
    run(4);
    check(rigB.loop.live().stalled, "with the same warning on the gauge");  // §9

    // ============================================== a gearbox that stops being one
    rigB.loop.stop();
    std::memset(g_keys, 0, sizeof g_keys);
    g_scaledSeen = g_flagCut = 0;
    g_w.fresh(honestFn);
    Rig rigC;
    g_rig = &rigC;
    seedControls(rigC.store);
    check(attach(honestFn), "back on the honest build, with a car LSW has never seen");
    check(rigC.loop.start(why, sizeof why), "and LSW running");
    const unsigned long long appliedAtC = bridge::info().applied;
    pedalSweeps(rigC, 2);
    holdRT(0.5f);
    check(runUntil(160, [&] { return bridge::aimed() != 0; }), "the car is found, and driven");
    runUntil(40, [&] { return rigC.loop.live().speed >= 0.0f; });
    tapPad(input::kPadLS);
    padBit(true, input::kPadLB);
    run(12);
    rampRT(24, 0.9f);
    check(bridge::info().applied > appliedAtC, "orders are going in");

    // Another mod moves the gearbox's own numbers, so the update stops making sense.
    gbx::putF32(g_w.car.obj, game::F_CLUTCH_NOW, 7.0f);
    gbx::putI32(g_w.car.obj, game::F_FIRST, 4000);
    run(6);
    const unsigned long long appliedAtBreak = bridge::info().applied;
    run(20);
    check(!rigC.loop.live().driving, "the frame stops driving the moment the box stops making sense");
    check(bridge::info().applied == appliedAtBreak,
          "and writes nothing more to it, rather than guessing");  // §11
    check(g_w.noff == 0, "every control it held is back with the game");  // §2
    check(g_w.speed > 0.5f, "the car keeps rolling, on the game's own transmission");
    gbx::putF32(g_w.car.obj, game::F_CLUTCH_NOW, 1.0f);
    gbx::putI32(g_w.car.obj, game::F_FIRST, 1);
    run(6);
    check(rigC.loop.live().driving, "and it picks itself back up when the numbers come home");
    check(bridge::info().applied > appliedAtBreak, "with the same pin as before");

    // What the driver can do about a car they no longer trust.
    rigC.loop.forgetBox(rigC.loop.live().model);
    run(4);
    check(rigC.loop.live().profileCount == 0, "forgetting this model drops its profile");
    rigC.loop.stop();
    check(!bridge::info().installed, "and taking LSW out leaves the game's bytes behind");
    check(g_w.enables >= g_w.disables && g_w.noff == 0, "with no control left held back");

    // ================================== a build that takes the clutch back during the update
    // The complaint this block exists for: "I hold the pedal and the car just keeps accelerating, it
    // never frees the revs." The update below decides its own torque path at the end of itself, so a
    // gate LSW wrote on the way in is gone before anything drives the wheels from it. LSW answers by
    // putting the gate back on the way out, which the physics in this file can only see because it now
    // reads the box the way the game does - after the call, not inside it.
    std::memset(g_keys, 0, sizeof g_keys);
    g_scaledSeen = g_flagCut = 0;
    g_w.fresh(reassertFn);
    Rig rigD;
    g_rig = &rigD;
    seedControls(rigD.store);
    check(attach(reassertFn), "the hook moves onto a build that reasserts its own drive state");
    check(rigD.loop.start(why, sizeof why), "and LSW runs on it");
    rigD.set.analogWanted = false;  // the disputed float stays out of it: the proven flag answers here
    const int keptAtD = static_cast<int>(bridge::info().gateKept);
    const int foughtAtD = static_cast<int>(bridge::info().gateFought);

    pedalSweeps(rigD, 2);
    holdRT(0.5f);
    check(runUntil(160, [&] { return bridge::aimed() != 0; }), "the car is found again");
    tapPad(input::kPadLS);
    // The pedal goes in before the brakes: a stopped car left in gear with the pedal up is the engine's
    // own way of saying no, and this rig needs the launch, not a stall.
    padBit(true, input::kPadLB);
    run(6);
    holdRT(0.0f);
    holdLT(1.0f);
    check(runUntil(160, [&] { return g_w.speed < 0.05f; }),
          "with the clutch in, the car can be stopped without the engine coming off with it");  // §4
    holdLT(0.0f);
    run(4);
    rampRT(24, 0.9f);
    run(12);

    check(bridge::info().gateFought - foughtAtD > 4 && bridge::info().gateKept == keptAtD,
          "the bridge catches it rewriting the gate on every single update");  // §12
    check(rigD.loop.live().gateFought == static_cast<int>(bridge::info().gateFought) &&
              rigD.loop.live().gateKept == keptAtD,
          "and the screens publish both: this is the pair that answers 'the pedal does nothing'");
    check(g_w.rad > kIdleRad * 1.2f, "held down, the engine takes the throttle as free revs");  // §4
    check(g_w.speed < 0.08f, "and none of it reaches the wheels, which is all a clutch is for");  // §4
    check(g_flagCut > 0, "and every one of those frames was driven from LSW's gate, not the game's");

    // Foot off the pedal: the drive comes back on its own, with nothing else to press.  §2
    padBit(false, input::kPadLB);
    check(runUntil(140, [&] { return g_w.speed > 1.2f; }),
          "letting the pedal up hands the torque back, and the car launches");  // §13

    // In again while it is rolling, and the car stops pulling without the driver touching the throttle.
    // The pedal takes a moment to travel, so the number is taken once the drive is actually open.
    padBit(true, input::kPadLB);
    check(runUntil(60, [&] { return g_w.car.noTorque() == 1; }),
          "and the same button opens the drive again mid-gear");  // §4
    const float atCut = g_w.speed;
    run(90);
    check(g_w.speed < atCut, "so the car comes down instead of away, throttle still on it");

    // Letting go of the box hands the game its torque path back whole. The car is being held open at
    // this exact moment, so anything less is a drivetrain left stuck by a mod that has been told to stop.
    tapPad(input::kPadLS);
    check(runUntil(40, [&] { return g_w.car.state() == game::kDriveAll && g_w.car.noTorque() == 0; }),
          "out of manual mode, a clutch LSW was holding open closes by itself");  // §2
    const int foughtOff = static_cast<int>(bridge::info().gateFought);
    const float offAt = g_w.speed;
    run(20);
    check(bridge::info().gateFought == foughtOff,
          "and with nothing owed, the game is no longer being judged on a gate it owns");
    check(runUntil(140, [&] { return g_w.speed > offAt + 0.6f; }),
          "the game drives its own car again, on the game's own clutch");

    rigD.loop.stop();
    check(g_w.noff == 0 && g_w.car.state() == game::kDriveAll && g_w.car.noTorque() == 0,
          "uninstalling leaves the box, and its clutch, entirely the game's");

    // --- a box that will not act on an order which excludes the gear it is in -------------------------
    // The build shape that turned one shift into a dead transmission, found in a session log rather than
    // here: LSW pinned the gearbox to the gear it had been asked for, the game left it standing in the old
    // one, and a box whose own gear sits outside its own allowed range will not respond to anything - not
    // to the change it was asked for, and not to any change after it. The three builds above complete
    // every shift, which is exactly why none of them ever caught it.
    Rig rigE;
    g_rig = &rigE;
    std::memset(g_keys, 0, sizeof g_keys);
    g_scaledSeen = g_flagCut = 0;
    g_w.fresh(jamFn);
    seedControls(rigE.store);
    check(attach(jamFn), "the hook moves onto a build that needs room to be in the gear it is in");
    check(rigE.loop.start(why, sizeof why), "and LSW runs on it");
    pedalSweeps(rigE, 2);  // the finder needs to see the revs answer the driver's own throttle
    check(runUntil(160, [&] { return bridge::aimed() != 0; }), "the car is found");
    tapPad(input::kPadLS);
    rampRT(24, 0.9f);
    check(runUntil(160, [&] { return g_w.speed > 1.5f; }), "and it is driven away in first");
    const int firstGear = g_w.car.engaged();
    check(firstGear >= 1, "which is the gear the box was standing in when manual mode was switched on");
    const int updatesAt = static_cast<int>(bridge::info().updates);
    tapPad(input::kPadB);  // up, on the tap alone
    check(runUntil(60, [&] { return g_w.car.engaged() == firstGear + 1; }),
          "the change goes through, because the window still holds the gear it is standing in");  // §3
    check(g_w.car.low() <= g_w.car.engaged() && g_w.car.engaged() <= g_w.car.high(),
          "and the box is never left somewhere it is not allowed to be");  // §11
    check(bridge::info().updates - updatesAt < 60,
          "it arrives in the time a shift takes, not after the driver has stopped waiting");
    check(rigE.loop.live().note[0] == 0 || std::strstr(rigE.loop.live().note, "missed") == nullptr,
          "and no tap in the middle of it was thrown away");

    // Something else - an older build of this mod, another mod, a script - has the box standing outside
    // its own range. LSW has to notice and reopen it, because a driver cannot: every tap after it looks
    // like a shift that did not happen rather than a transmission that was never asked to move.
    gbx::putI32(g_w.car.obj, game::F_LOWEST, firstGear + 3);
    gbx::putI32(g_w.car.obj, game::F_HIGHEST, firstGear + 3);
    check(g_w.car.engaged() < g_w.car.low(), "the box is put outside the range it is allowed in");
    run(6);
    check(g_w.car.low() <= g_w.car.engaged() && g_w.car.engaged() <= g_w.car.high(),
          "and within a few updates LSW has given it room to be where it is");  // §11
    const int stuckAt = g_w.car.engaged();
    tapPad(input::kPadX);  // back down, which is the tap a driver reaches for when the car stops pulling
    check(runUntil(60, [&] { return g_w.car.engaged() == stuckAt - 1; }),
          "so the next tap moves it, instead of the box going dead for the rest of the session");  // §2
    check(g_w.speed > 1.0f, "and the car is still being driven while all of this happens");

    rigE.loop.stop();
    check(g_w.noff == 0 && g_w.car.low() < g_w.car.high(),
          "and handing the box back leaves it with its own range, not one LSW needed");



    // --- getting in at the busy end of town -------------------------------------------------------------------------
    // "it doesn't load up as soon as i enter a vehicle, it takes about 30 seconds." The search reads the
    // ring of gearboxes the physics step went through and used to take the newest dozen and forget the
    // rest, so a car whose box the game happens to update early was never once looked at, and a gearbox
    // the finder never sees is a gearbox it can never name. It came alive when the traffic thinned out,
    // which is exactly how the wait felt. Thirty boxes behind the player's own in every step is the shape
    // of a real street.
    Rig rigF;
    g_rig = &rigF;
    std::memset(g_keys, 0, sizeof g_keys);
    g_w.fresh(honestFn);
    g_w.traffic = 30;
    seedControls(rigF.store);
    check(attach(honestFn), "the hook goes back over the update");
    char whyF[160] = "";
    check(rigF.loop.start(whyF, sizeof whyF), "and LSW runs on a street full of other people's gearboxes");
    run(4);
    check(bridge::aimed() == 0, "and it is not yet claiming one of them");

    pedalSweeps(rigF, 3);  // the driver's own foot, down and up, three times
    check(runUntil(60, [&] { return bridge::aimed() != 0; }),
          "one second of driving the pedal is enough to name the car, with thirty on the ring");  // §8
    check(bridge::aimed() == reinterpret_cast<uintptr_t>(&g_w.car),
          "and it is the driver's own box, not the car alongside");
    check(bridge::info().sightsLate == 0,
          "not one update was dropped for want of room in the frame");  // §12
    check(bridge::ringCount() >= 20,
          "the whole street was looked at, which is how it could rule the rest out");

    // And it is drivable from that moment, not from whenever the road empties.
    tapPad(input::kPadLS);
    run(4);
    check(rigF.loop.manual() && rigF.loop.driving(), "manual mode answers on the frame it is switched on");
    holdRT(0.9f);
    check(runUntil(120, [&] { return g_w.speed > 1.5f; }), "and the car goes");
    const unsigned long long appliedAt = bridge::info().applied;
    tapPad(input::kPadB);
    check(runUntil(90, [&] { return g_w.car.engaged() == 2; }), "and the first shift is taken");
    check(bridge::info().applied > appliedAt, "which was written to the gearbox it found");

    rigF.loop.stop();
    g_w.traffic = 0;
    check(bridge::aimed() == 0, "and stopping leaves no claim on anybody's transmission");


    // --- the plate is car information -------------------------------------------------------------------
    // "the hud we made stays on screen no matter what id like it to only show if in a vehicle." The shape
    // that does it is getting out of a car that was left running: its gearbox keeps going through the hook
    // every frame, so the signal that used to answer for the seat never goes away - and manual mode, the
    // held controls and the overlay go away with it, which is §2's problem as much as a cosmetic one.
    // The entity is deliberately kept unproven here: the box answering for itself and nothing else is
    // exactly the case where the seat is the only witness left.
    Rig rigG;
    g_rig = &rigG;
    std::memset(g_keys, 0, sizeof g_keys);
    g_w.fresh(honestFn);
    seedControls(rigG.store);
    check(attach(honestFn), "the hook is back on the update");
    char whyG[160] = "";
    check(rigG.loop.start(whyG, sizeof whyG), "and LSW is running again");
    g_w.veh = 0;  // nothing inside the box names the player, so no handle can be proven
    pedalSweeps(rigG, 2);
    check(runUntil(60, [&] { return bridge::aimed() != 0; }), "the gearbox is still the one it holds");
    tapPad(input::kPadLS);
    check(runUntil(20, [&] { return rigG.loop.manual(); }), "manual mode goes on");
    check(!rigG.loop.live().scene->proven() && rigG.loop.live().inVehicle && rigG.loop.live().driving,
          "with no handle to prove, the seat alone is what says the driver is in the car");
    check(ui::showGauge(rigG.set.hud, rigG.loop.live()), "and the plate is up over it");
    g_drawn.clear();
    g_rects = g_lines = g_texts = 0;
    rigG.loop.draw(recorder());
    check(g_rects > 0 && g_texts > 0, "drawn, not merely allowed");

    // Out of the seat, engine still running, box still updating every frame.
    g_w.inCar = false;
    check(runUntil(40, [&] { return !rigG.loop.live().inVehicle; }),
          "getting out of a running car is noticed with nothing to prove it but the seat");  // §2
    check(!rigG.loop.manual() && !ui::showGauge(rigG.set.hud, rigG.loop.live()),
          "manual mode is let go and the plate goes with it");  // §2, §9
    g_drawn.clear();
    g_rects = g_lines = g_texts = 0;
    rigG.loop.draw(recorder());
    check(g_rects == 0 && g_texts == 0, "and nothing at all is drawn on the pavement");
    check(g_w.enables == g_w.disables,
          "with no control left held back on the frame the plate went");  // §2

    // Back in: the same switch, the same car, the frame the seat is filled again.
    g_w.veh = kVeh;
    g_w.inCar = true;
    pedalSweeps(rigG, 2);
    check(runUntil(160, [&] { return rigG.loop.live().inVehicle; }),
          "and getting back in finds the car again from fresh pedal evidence");
    tapPad(input::kPadLS);
    check(runUntil(60, [&] { return rigG.loop.manual() && rigG.loop.live().driving; }),
          "one press of the switch and the plate is over the car");  // §6
    check(ui::showGauge(rigG.set.hud, rigG.loop.live()), "which the frame agrees is worth drawing");
    rigG.loop.stop();

    // --- a motorcycle ---------------------------------------------------------------------------
    // "the rpms decrease when letting off clutch and bike is moving in gear full throttle and only goes
    // when i engage the clutch and do clutch dump but then rpms go right down again and the car bogs down
    // until stall." A bike's box has no reverse and puts its first gear at index 0. Reading that zero as a
    // missing field started LSW's ladder one gear late, so on switching the mode on it commanded the box's
    // second as first, then spent the ride believing that change was still in progress: range held open,
    // torque cut, the vehicle not answering the driver for anything but a dumped clutch.
    Rig rigH;
    g_rig = &rigH;
    std::memset(g_keys, 0, sizeof g_keys);
    const uintptr_t deadFn = makeUpdateFn(true, false, false, true);
    check(deadFn != 0, "a build that never meshes the gear it is sent can be stood in for");
    if (!deadFn) return 1;
    g_w.fresh(honestFn);
    g_w.car.build(6, -1, 0, fake::kBike);
    std::memcpy(g_w.car.obj + 0x10, &g_w.veh, sizeof(g_w.veh));
    gbx::putI32(g_w.car.obj, game::F_ENGAGED, 0);
    gbx::putI32(g_w.car.obj, game::F_WANTED, 0);
    seedControls(rigH.store);
    check(attach(honestFn), "the hook is over a motorcycle gearbox");
    char whyH[160] = "";
    check(rigH.loop.start(whyH, sizeof whyH), "and LSW runs on it");
    pedalSweeps(rigH, 2);
    check(runUntil(160, [&] { return bridge::aimed() != 0; }), "and finds it on the ring");
    check(rigH.loop.gears().count == 6 && rigH.loop.gears().reverse == -1 &&
              rigH.loop.gears().first == 0,
          "the map keeps a box with no reverse starting its gears at index 0");  // §3
    rampRT(20, 0.9f);
    check(runUntil(120, [&] { return g_w.speed > 2.0f; }), "the bike is ridden away in its own first");
    tapPad(input::kPadLS);
    check(runUntil(60, [&] { return rigH.loop.manual(); }), "manual mode comes on over it");  // §6
    check(rigH.loop.live().gear == 1 && rigH.loop.live().display == sim::Display::kDigit,
          "and the plate calls the gear it is standing in first, not second");  // §9
    check(!rigH.loop.live().stalled, "nothing is missing, so nothing is waited for");
    const int heldBefore = static_cast<int>(bridge::info().applied);
    check(runUntil(90, [&] { return bridge::info().applied - heldBefore > 30; }),
          "and the box keeps being pinned, because it keeps answering");  // §5
    tapPad(input::kPadB);  // up a gear, on the tap
    check(runUntil(120, [&] { return g_w.car.engaged() == 1; }),
          "the next index is the box's own second gear, not its third");  // §3
    check(runUntil(60, [&] { return rigH.loop.live().gear == 2; }), "and the plate counts it as 2");
    check(!std::strstr(rigH.loop.live().note, "not answering"),
          "a motorcycle whose box answers is never handed back to the game");
    check(g_w.speed > 2.0f && !rigH.loop.live().stalled, "and it is still being ridden");
    rigH.loop.stop();

    // --- a gearbox that never meshes the gear it is sent ----------------------------------------
    // An unanswered shift must cancel to the actual gear without restoring automatic shifting.
    Rig rigI;
    g_rig = &rigI;
    std::memset(g_keys, 0, sizeof g_keys);
    g_w.fresh(deadFn);
    g_w.car.build(6, -1, 0, fake::kBike);
    std::memcpy(g_w.car.obj + 0x10, &g_w.veh, sizeof(g_w.veh));
    gbx::putI32(g_w.car.obj, game::F_ENGAGED, 0);
    gbx::putI32(g_w.car.obj, game::F_WANTED, 0);
    seedControls(rigI.store);
    check(attach(deadFn), "the hook moves onto a box that will not mesh what it is handed");
    char whyI[160] = "";
    check(rigI.loop.start(whyI, sizeof whyI), "and LSW runs on that too");
    pedalSweeps(rigI, 2);
    check(runUntil(160, [&] { return bridge::aimed() != 0; }), "and finds it");
    rampRT(20, 0.9f);
    check(runUntil(120, [&] { return g_w.speed > 2.0f; }), "ridden away, in the gear the box chose");
    tapPad(input::kPadLS);
    check(runUntil(60, [&] { return rigI.loop.manual(); }), "manual mode on");
    const int meshedAt = g_w.car.engaged();
    // A countdown the box stopped on, so the two timer questions can be told apart from a field nobody
    // wrote, and a limiter that sits *under* the gear being asked for, which is the only case LSW's limiter
    // write is for. A box already allowed higher is left alone - `test_bridge` covers both directions.
    gbx::putF32(g_w.car.obj, game::F_SHIFT_TIMER, 0.9f);
    gbx::putI32(g_w.car.obj, game::F_LIMIT_GEAR, 0);
    int kicked = 0, cleared = 0, pressed = 0, opened = 0;
    tapPad(input::kPadB);
    check(runUntil(900, [&] {
              if (g_w.car.timer() > 0.1f && g_w.car.timer() < 0.2f) ++kicked;
              else if (g_w.car.timer() == 0.0f) ++cleared;
              if (g_w.car.target() == 0.0f) ++pressed;
              if (g_w.car.limit() == 1) ++opened;
              return std::strstr(rigI.loop.live().note, "not answering") != nullptr;
          }),
          "one unanswered order later, the model has stopped believing it is mid-shift");  // §11
    // The four things the game's own shift machinery reads, written through the real hook and the real
    // order handoff before a single field of the box is handed back: a countdown started, a countdown ended,
    // its clutch pressed, and its limiter out of the way of the range it is pinned to.
    check(kicked && cleared && pressed && opened,
          "the box is asked what is holding it before it is given up on");
    run(3);
    check(bridge::holding(), "manual mode keeps the hold after an unanswered shift");
    check(g_w.car.low() == meshedAt && g_w.car.high() == meshedAt && g_w.car.wanted() == meshedAt,
          "the limits close around the actual gear and cancel the unanswered request");
    check(g_w.car.target() > 0.9f && !g_w.car.noTorque(),
          "the failed question releases its clutch and torque gate");
    check(g_w.holds(g_w.upId, g_w.upGroup) && g_w.holds(g_w.downId, g_w.downGroup) &&
              !g_w.holds(g_w.accelId, g_w.accelGroup),
          "the game shifter stays disabled while throttle stays the game's");
    g_w.autoShiftBetween = true;
    check(g_w.car.engaged() == meshedAt && rigI.loop.live().gear == meshedAt + 1,
          "and the plate switches to the gear the box is actually in, counted from its own first");  // §9
    check(std::strstr(g_w.lastLog, "asked about its shift countdown and its clutch") != nullptr,
          "and the log says what was tried, not only that it failed");
    check(std::strstr(g_w.lastLog, "will not take the gear") != nullptr,
          "the verdict is written down rather than kept to itself");
    check(std::strstr(g_w.lastLog, "box says first 0") != nullptr &&
              std::strstr(g_w.lastLog, "0:2.59") != nullptr,
          "with the numbers that settle afterwards whether the map was read one index round");
    const int logsHere = g_w.logs;
    run(120);
    check(g_w.logs - logsHere <= 1, "once, not once a frame, while the ride goes on");
    check(runUntil(120, [&] { return g_w.speed > 3.0f; }),
          "and the vehicle still drives in its held actual gear");
    check(g_w.automaticShifts == 0 && g_w.car.engaged() == meshedAt,
          "automatic shifts between physics updates cannot take the held gear");
    const int cranksBack = g_w.cranks;
    check(runUntil(120, [&] { return !rigI.loop.live().stalled; }),
          "no engine is killed on the strength of a gear the box never took");
    check(g_w.cranks == cranksBack, "and nothing is cranked to put it right");
    g_w.autoShiftBetween = false;
    tapPad(input::kPadB);
    check(!std::strstr(rigI.loop.live().note, "not answering") && rigI.loop.manual() && bridge::holding(),
          "one gear press retries while manual mode stays on");
    check(runUntil(900, [&] {
              return std::strstr(rigI.loop.live().note, "not answering") != nullptr;
          }), "a retry that fails closes back around the same actual gear");
    run(3);
    g_w.autoShiftBetween = true;
    run(3);
    check(g_w.car.low() == meshedAt && g_w.car.high() == meshedAt && g_w.automaticShifts == 0,
          "the applied retry-failure hold rejects automatic shifting between updates");
    tapPad(input::kPadLS);  // off
    run(10);
    check(!rigI.loop.manual() && !bridge::holding(), "the switch takes the mode off");
    check(g_w.automaticShifts > 0 && g_w.car.engaged() > meshedAt,
          "automatic shifting returns only after manual mode is switched off");
    g_w.autoShiftBetween = false;
    tapPad(input::kPadLS);  // and on again: the same switch is the retry
    check(runUntil(60, [&] { return rigI.loop.manual() && bridge::holding(); }),
          "asking again starts from the gear the box is standing in");  // §2
    rigI.loop.stop();
    check(g_w.noff == 0 && g_w.enables == g_w.disables,
          "and stopping leaves the motorcycle's box entirely the game's");  // §11

    // --- a box that shifts once something starts its change -----------------------
    // The same report as rig I, with the reason removed. This is the shape a motorcycle's gearbox takes
    // when the game has never decided to shift it: the order is recorded, no countdown is running, and the
    // vehicle sits in one gear until something starts the change. LSW starts it, the gear goes in, and the
    // transmission is never handed back - which is the difference between a bike that can be ridden through
    // its gears and one that can only be ridden in first.
    Rig rigJ;
    g_rig = &rigJ;
    std::memset(g_keys, 0, sizeof g_keys);
    const uintptr_t kickFn = makeUpdateFn(true, false, false, false, true);
    check(kickFn != 0, "a build that only meshes a change it has started can be stood in for");
    if (!kickFn) return 1;
    g_w.fresh(kickFn);
    g_w.car.build(6, -1, 0, fake::kBike);
    std::memcpy(g_w.car.obj + 0x10, &g_w.veh, sizeof(g_w.veh));
    gbx::putI32(g_w.car.obj, game::F_ENGAGED, 0);
    gbx::putI32(g_w.car.obj, game::F_WANTED, 0);
    gbx::putI32(g_w.car.obj, game::F_LIMIT_GEAR, 0);  // the limiter clamped to the gear the bike is in
    seedControls(rigJ.store);
    check(attach(kickFn), "the hook moves onto it");
    char whyJ[160] = "";
    check(rigJ.loop.start(whyJ, sizeof whyJ), "and LSW runs on this one too");
    pedalSweeps(rigJ, 2);
    check(runUntil(160, [&] { return bridge::aimed() != 0; }), "and finds it");
    rampRT(20, 0.9f);
    check(runUntil(120, [&] { return g_w.speed > 2.0f; }), "ridden away in its own first");
    tapPad(input::kPadLS);
    check(runUntil(60, [&] { return rigJ.loop.manual(); }), "manual mode on");
    const int pinnedBefore = static_cast<int>(bridge::info().applied);
    tapPad(input::kPadB);
    check(runUntil(900, [&] { return g_w.car.engaged() == 1; }),
          "the unanswered order is answered once LSW starts the box's own countdown");  // §3
    check(runUntil(60, [&] { return rigJ.loop.live().gear == 2; }), "and the plate has it as 2");  // §9
    check(bridge::holding(), "the transmission stays pinned rather than being handed back");
    check(g_w.car.limit() == 1, "with its limiter opened to the top of the range it is held in");
    check(rigJ.loop.manual() && rigJ.loop.driving() && !rigJ.loop.live().stalled,
          "and LSW is the one riding it, gear after gear");  // §5
    check(std::strstr(g_w.lastLog, "takes the gear it is sent once") != nullptr &&
              std::strstr(g_w.lastLog, "shift countdown") != nullptr,
          "the log says which question the box answered");
    check(!std::strstr(rigJ.loop.live().note, "not answering"), "and nothing was given up on");
    check(g_w.car.timer() == 0.0f, "the countdown is left running its own course, not held open");
    check(runUntil(120, [&] { return bridge::info().applied - pinnedBefore > 60; }),
          "and the box goes on being pinned shift after shift");  // §5
    tapPad(input::kPadB);
    check(runUntil(900, [&] { return g_w.car.engaged() == 2; }),
          "the next one arrives without a verdict, asked first about the thing that worked");  // §3
    check(runUntil(60, [&] { return rigJ.loop.live().gear == 3; }), "and the plate counts it as 3");
    check(g_w.speed > 4.0f,
          "and it is pulling away through its gears, which is the whole of what the report was missing");
    rigJ.loop.stop();
    check(g_w.noff == 0 && g_w.enables == g_w.disables,
          "and stopping leaves its box with its own limiter, countdown and clutch back in it");  // §11
    check(g_w.car.limit() == 0 && g_w.car.target() == 1.0f && g_w.car.timer() == 0.0f,
          "with the limiter, the clutch and the countdown it was found holding put back in");  // §2

    // --- a box that only needs its change started, asked the same way every time --------------------
    // rig J proved LSW can start a countdown for a gearbox that never got one; this is what the driver
    // feels afterwards. The first change costs a patience, because nothing knows yet that the box is the
    // kind that needs asking. The second must not: the answer is a standing arrangement, so the countdown
    // goes into the box with the gear, and the shift is over in the time the box takes to run it.
    Rig rigL;
    g_rig = &rigL;
    std::memset(g_keys, 0, sizeof g_keys);
    const uintptr_t kick2Fn = makeUpdateFn(true, false, false, false, true);
    g_w.fresh(kick2Fn);
    g_w.car.build(6, -1, 0, fake::kBike);
    std::memcpy(g_w.car.obj + 0x10, &g_w.veh, sizeof(g_w.veh));
    gbx::putI32(g_w.car.obj, game::F_ENGAGED, 0);
    gbx::putI32(g_w.car.obj, game::F_WANTED, 0);
    seedControls(rigL.store);
    check(attach(kick2Fn), "the hook moves onto a box that waits for a countdown");
    char whyL[160] = "";
    check(rigL.loop.start(whyL, sizeof whyL), "and LSW runs on it");
    pedalSweeps(rigL, 2);
    check(runUntil(160, [&] { return bridge::aimed() != 0; }), "and finds it");
    rampRT(20, 0.9f);
    check(runUntil(120, [&] { return g_w.speed > 2.0f; }), "ridden away in its own first");
    tapPad(input::kPadLS);
    check(runUntil(60, [&] { return rigL.loop.manual(); }), "manual mode on");
    int firstL = 0;
    bool toldL = false;
    tapPad(input::kPadB);
    check(runUntil(900, [&] {
              ++firstL;
              if (std::strstr(rigL.loop.live().note, "asking the gearbox")) toldL = true;
              return g_w.car.engaged() == 1;
          }),
          "the first change is waited out and then started");
    check(firstL > 30, "which costs the driver a patience before anything is written");
    check(toldL, "and the plate spends that time saying the gearbox is being asked, not that the shift failed");
    run(6);  // the frame the box is found to have arrived on is the one the answer is recorded
    char whyL3[320];
    std::snprintf(whyL3, sizeof whyL3, "and the box is found to be the kind that only needed starting [%s]",
                  g_w.lastUnblock);
    check(std::strstr(g_w.lastUnblock, "takes the gear it is sent once") != nullptr &&
              std::strstr(g_w.lastUnblock, "countdown it had never begun") != nullptr, whyL3);
    int againL = 0;
    bool blamedL = false;
    bool stoodL = false;
    tapPad(input::kPadB);
    check(runUntil(300, [&] {
              ++againL;
              if (rigL.loop.live().standing) stoodL = true;
              if (std::strstr(rigL.loop.live().note, "stuck") ||
                  std::strstr(rigL.loop.live().note, "asking the gearbox")) blamedL = true;
              return g_w.car.engaged() == 2;
          }),
          "the next one is started as the order goes out, not after another wait");  // §3
    char whyL2[120];
    std::snprintf(whyL2, sizeof whyL2,
                  "and it lands while the box is still claiming its own change (%d frames against %d)",
                  againL, firstL);
    check(againL * 3 < firstL, whyL2);  // §5
    check(stoodL, "with the loop saying the change ran on the standing answer, not on a fresh question");
    check(!blamedL, "and the plate stays out of it, because on this path nothing went wrong");  // §9
    check(bridge::holding() && rigL.loop.live().gear == 3,
          "the box stays pinned and the plate keeps count through both of them");  // §9
    rigL.loop.stop();
    check(g_w.car.timer() == 0.0f && g_w.noff == 0 && g_w.enables == g_w.disables,
          "and stopping leaves a countdown of nought and every control the game's");  // §11

    // --- a box that shifts only with its own clutch pressed ---------------------------------------
    // The last shape in this report's family, and the one that costs the ride most: the order is recorded,
    // the countdown runs, and the gear still does not go in because the game believes nobody has pressed the
    // clutch. Two session logs in a row read `clutch pressed 0 / lifted 0` over thousands of updates on a box
    // like this - the driver holding the pedal, LSW modelling it, and the transmission never being told. So
    // the press is the order, not a question: a change on a box that needs it goes in on the first patience
    // rather than after the interrogation, and LSW can only press it while the change is outstanding - a
    // target left down is a drivetrain the game goes on being told is open, which is a control stuck in the
    // transmission with the pin still holding. `test_sim`'s pressShift keeps the other shape: a box whose
    // clutch is pressed by nobody, where the ladder is still the only way in.
    Rig rigK;
    g_rig = &rigK;
    std::memset(g_keys, 0, sizeof g_keys);
    const uintptr_t pressFn = makeUpdateFn(true, false, false, false, false, true);
    check(pressFn != 0, "a build that meshes a change only with its clutch pressed can be stood in for");
    if (!pressFn) return 1;
    g_w.fresh(pressFn);
    g_w.car.build(6, -1, 0, fake::kBike);
    std::memcpy(g_w.car.obj + 0x10, &g_w.veh, sizeof(g_w.veh));
    gbx::putI32(g_w.car.obj, game::F_ENGAGED, 0);
    gbx::putI32(g_w.car.obj, game::F_WANTED, 0);
    seedControls(rigK.store);
    check(attach(pressFn), "the hook moves onto it");
    char whyK[160] = "";
    check(rigK.loop.start(whyK, sizeof whyK), "and LSW runs on this box too");
    pedalSweeps(rigK, 2);
    check(runUntil(160, [&] { return bridge::aimed() != 0; }), "and finds it");
    rampRT(20, 0.9f);
    check(runUntil(120, [&] { return g_w.speed > 2.0f; }), "ridden away in its own first");
    tapPad(input::kPadLS);
    check(runUntil(60, [&] { return rigK.loop.manual(); }), "manual mode on");
    const int presses0 = static_cast<int>(bridge::info().presses);
    const int lifts0 = static_cast<int>(bridge::info().lifts);
    int firstShift = 0;
    int landedAt = 0;
    int pressAt = 0;
    bool told = false;
    tapPad(input::kPadB);
    check(runUntil(90, [&] {
              ++firstShift;
              // The press is counted where the order goes into the box, before the update runs, so the frame the
              // counter rises on is the frame the field went down for. The field itself cannot be sampled from
              // here: it is put back on the way out, so between two updates it holds the game's own number, and
              // a reading of nought would be luck rather than evidence.
              if (pressAt == 0 && bridge::info().presses > presses0) pressAt = firstShift;
              if (std::strstr(rigK.loop.live().note, "asking the gearbox")) told = true;
              if (g_w.car.engaged() == 1 && landedAt == 0) landedAt = firstShift;
              return landedAt != 0 && firstShift >= landedAt + 6;
          }),
          "the gear goes in on the shift itself, with the game's own clutch field pressed for it");  // §3
    check(pressAt != 0 && landedAt != 0 && pressAt <= landedAt,
          "and the box was pressed by the order, not by a question asked a patience later");
    check(!told, "so the plate never has to say the gearbox is being asked");  // §9
    check(runUntil(120, [&] { return g_w.car.target() == 1.0f; }),
          "and the press is let back out the frame the change is over");  // §2
    check(bridge::holding(), "with the pin still holding and nothing handed back to the game");  // §5
    check(bridge::info().presses - presses0 > 0 && bridge::info().lifts - lifts0 > 0,
          "and both halves are counted, because a press with no release after it is the bug");
    check(!std::strstr(rigK.loop.live().note, "not answering"), "and this box was never given up on");
    int again = 0;
    bool blamed = false;
    tapPad(input::kPadB);
    check(runUntil(90, [&] {
              ++again;
              if (std::strstr(rigK.loop.live().note, "stuck") ||
                  std::strstr(rigK.loop.live().note, "asking the gearbox")) blamed = true;
              return g_w.car.engaged() == 2;
          }),
          "and the next change goes in just as fast, because a pedal still works the same box");  // §3
    check(!blamed, "with nothing on the plate about it, stuck or asking, because the gear was simply taken");  // §9
    check(bridge::holding() && rigK.loop.live().gear == 3,
          "the box stays pinned and the plate counts both changes from the box's own first");  // §9
    rigK.loop.stop();
    check(g_w.car.target() == 1.0f && g_w.noff == 0 && g_w.enables == g_w.disables,
          "and stopping leaves its clutch, its controls and its box entirely the game's");  // §11

    // --- an answer that outlives the ride it was found on ---------------------------------------------------
    // What the last session looked like from the saddle: the moment the log said `gearbox unblocked` every
    // gear after it worked, and the whole complaint was the wait before that line. Finding an answer is half
    // of it - a gearbox is the same gearbox the next time this model is driven, so the rung it took belongs in
    // its profile beside the ratios, and the first shift of the next session is asked that way instead of
    // being found out from the beginning again. §11's settings-survive-the-session, applied to a measurement.
    DeleteFileA(kIni);
    Rig rigM;
    g_rig = &rigM;
    std::memset(g_keys, 0, sizeof g_keys);
    g_w.fresh(kick2Fn);
    g_w.car.build(6, -1, 0, fake::kBike);
    std::memcpy(g_w.car.obj + 0x10, &g_w.veh, sizeof(g_w.veh));
    gbx::putI32(g_w.car.obj, game::F_ENGAGED, 0);
    gbx::putI32(g_w.car.obj, game::F_WANTED, 0);
    seedControls(rigM.store);
    check(attach(kick2Fn), "the same kind of box that waits to be started is stood in for");
    char whyM[160] = "";
    check(rigM.loop.start(whyM, sizeof whyM), "and LSW runs on it");
    pedalSweeps(rigM, 2);
    check(runUntil(160, [&] { return bridge::aimed() != 0; }), "and finds it");
    rampRT(20, 0.9f);
    check(runUntil(120, [&] { return g_w.speed > 2.0f; }), "ridden away in its own first");
    tapPad(input::kPadLS);
    check(runUntil(60, [&] { return rigM.loop.manual(); }), "manual mode on");
    int askedFirst = 0;
    tapPad(input::kPadB);
    check(runUntil(900, [&] { ++askedFirst; return g_w.car.engaged() == 1; }),
          "the first change of a ride is what the ladder is for, because nothing is known yet");  // §3
    // One patience, and the few frames the rung takes after it. Two means LSW spent a patience believing the
    // box was mid-change because the box had not yet done what it was told, which is a wait the driver feels
    // on every first gear of every car and is the whole of "it takes ages before manual mode does anything".
    char whyWait[176];
    const int kPatienceFrames = static_cast<int>(rigM.set.sim.shiftPatience / kDt);
    std::snprintf(whyWait, sizeof whyWait,
                  "which took %d frames against the %d a patience is, so no patience went into disbelieving "
                  "a change that was never running",
                  askedFirst, kPatienceFrames);
    check(askedFirst * 2 < kPatienceFrames * 3, whyWait);  // §11
    run(6);  // the frame the box is found to have arrived on is the one the answer is recorded
    check(std::strstr(g_w.lastUnblock, "countdown it had never begun") != nullptr,
          "and the ride says in the log which question this box took its gear on");
    rigM.loop.saveNow();
    cfg::Store disk;
    check(disk.loadFile(kIni), "the session writes its file out");  // §11
    cfg::SavedBox kept;
    check(cfg::readBox(disk, kModel, kept) && kept.count == 6, "and this model's gearbox is in it");
    char whyM2[160];
    std::snprintf(whyM2, sizeof whyM2,
                  "kept with the rung it answered, which the file has as ask = %d", kept.ask);
    check(kept.ask == 0, whyM2);  // §11
    rigM.loop.stop();

    // --- the next time that car is driven --------------------------------------------------------------------
    Rig rigN;
    g_rig = &rigN;
    check(rigN.store.loadFile(kIni), "the next session opens the file the last one left");  // §11
    cfg::readStore(rigN.store, rigN.set, rigN.map);
    g_w.fresh(kick2Fn);
    g_w.car.build(6, -1, 0, fake::kBike);
    std::memcpy(g_w.car.obj + 0x10, &g_w.veh, sizeof(g_w.veh));
    gbx::putI32(g_w.car.obj, game::F_ENGAGED, 0);
    gbx::putI32(g_w.car.obj, game::F_WANTED, 0);
    check(attach(kick2Fn), "and the box it finds is the one that needs starting");
    char whyN[160] = "";
    check(rigN.loop.start(whyN, sizeof whyN), "LSW starts on it with nothing but that file to go on");
    pedalSweeps(rigN, 2);
    check(runUntil(160, [&] { return bridge::aimed() != 0; }),
          "the car is found again on the controls the last session cached");
    rampRT(20, 0.9f);
    check(runUntil(120, [&] { return g_w.speed > 2.0f; }), "ridden away in its own first, as before");
    tapPad(input::kPadLS);
    check(runUntil(60, [&] { return rigN.loop.manual(); }), "manual mode on");
    int firstN = 0;
    bool toldN = false;
    bool stoodN = false;
    tapPad(input::kPadB);
    check(runUntil(90, [&] {
              ++firstN;
              if (std::strstr(rigN.loop.live().note, "asking the gearbox")) toldN = true;
              if (rigN.loop.live().standing) stoodN = true;
              return g_w.car.engaged() == 1;
          }),
          "and the first change of the new session is taken at all");  // §3
    char whyN2[176];
    std::snprintf(whyN2, sizeof whyN2,
                  "on the answer its profile kept, in %d frames against the %d the first ride waited",
                  firstN, askedFirst);
    check(firstN * 3 < askedFirst, whyN2);  // §11
    check(stoodN, "the loop says the change ran on the standing answer, not on a question being tried");
    check(!toldN, "and the plate never once has to say the gearbox is being asked");  // §9
    check(g_w.lastUnblock[0] == 0, "because there was nothing left to find out about this box");
    tapPad(input::kPadB);
    check(runUntil(90, [&] { return g_w.car.engaged() == 2; }),
          "and the shift after it goes as fast, because the answer is kept for the box, not the shift");  // §3
    check(runUntil(60, [&] { return rigN.loop.live().gear == 3; }), "and the plate counts both of them");  // §9
    check(bridge::holding() && !std::strstr(rigN.loop.live().note, "not answering"),
          "with the pin still holding and no verdict anywhere on a box that answers");
    // --- a stop and a remount ------------------------------------------------------------------
    // Getting off resets everything the ride knows, and the profile is what puts it back. Without that, a
    // pause at a set of lights costs the next change the patience the file had already paid for - which is
    // the same complaint, one stop later.
    g_w.inCar = false;
    check(runUntil(60, [&] { return !rigN.loop.live().inVehicle; }), "the driver stops and gets off");  // §2
    g_w.inCar = true;
    pedalSweeps(rigN, 2);
    check(runUntil(160, [&] { return rigN.loop.live().inVehicle; }), "and identifies the remounted bike from fresh evidence");
    check(!rigN.loop.manual(), "and getting off took manual mode with it, as it does everywhere else");
    tapPad(input::kPadLS);
    check(runUntil(60, [&] { return rigN.loop.manual() && rigN.loop.live().driving; }),
          "one press of the switch has LSW riding it again");  // §6
    run(150);  // whatever the remount ordered has arrived by now, on the answer or after a wait
    const int atStop = g_w.car.engaged();
    int afterStop = 0;
    tapPad(input::kPadB);
    check(runUntil(90, [&] { ++afterStop; return g_w.car.engaged() != atStop; }),
          "and the first change after the stop goes in on the answer, not after a wait");  // §11
    char whyN3[176];
    std::snprintf(whyN3, sizeof whyN3, "which is %d frames against the %d the very first ride waited",
                  afterStop, askedFirst);
    check(afterStop * 3 < askedFirst, whyN3);  // §11
    check(g_w.lastUnblock[0] == 0, "with still nothing in the log about finding anything out");

    // --- the box goes quiet with the driver still in it ----------------------------------------------
    // The other half of "it just sits there until i drive for like 30 secs", and the reason a screenshot came
    // in with a dash where the gear should be: a gearbox that stopped being sighted was the same fact as a
    // driver who got out. The ride lost its gear, its answer and its verdict, the search started again from
    // nothing, and every few seconds it began again - one session logged eight boxes aimed at inside
    // forty-one seconds on a single motorcycle. What a lapse costs now is the aim, and nothing else.
    //
    // It runs before the switch below, because the switch is meant to throw the answer away and a lapse is not.
    const int gearHeld = rigN.loop.live().gear;
    const uintptr_t boxHeld = bridge::aimed();
    const int aimsBefore = g_w.nAim;
    const int unblockBefore = g_w.nUnblock;
    check(rigN.loop.live().display == sim::Display::kDigit,
          "the plate has a gear on it before the gap");  // §9
    g_w.muteCar = true;
    bool plateLost = false;
    // Past the seat's own gone limit, so what the scene is being asked to decide is a box that stopped being
    // seen for long enough that getting out would have shown the same thing on the handle.
    for (int i = 0; i < 70; ++i) {
        run(1);
        if (rigN.loop.live().display != sim::Display::kDigit || rigN.loop.live().gear != gearHeld)
            plateLost = true;
    }
    check(std::strstr(g_w.lastQuiet, "still in the seat") != nullptr,
          "the log says the box went quiet while the driver stayed in it");  // §13
    check(!plateLost, "and the plate never once dropped the gear it was showing");  // §9
    check(rigN.loop.manual(), "manual mode survives a gearbox that stops answering");  // §6
    check(!bridge::holding(), "and while it is quiet nothing is pinned or pressed in the box at all");  // §2
    check(bridge::aimed() == 0, "with the aim let go rather than held at a pointer nobody is answering");  // §8
    check(g_w.nAim == aimsBefore, "and the ride is not sent looking for a gearbox again while it waits");
    g_w.muteCar = false;
    check(runUntil(4, [&] { return bridge::aimed() == boxHeld && rigN.loop.live().driving; }),
          "the aim goes back to the box this ride was driving, on the frame it answers again");  // §8
    check(g_w.nAim == aimsBefore, "straight back to it, not through the search that found it the first time");
    // The count of polls without an update belongs to the aim, so it starts again when one is pointed at, and
    // not at the last time any box answered. A ride handed back a silence it had already been charged for is
    // dropped again the frame it was taken up, which is a plate that flaps and a car that never gets driven.
    // The count of polls without an update belongs to the aim, so it starts again when one is pointed at and
    // not at the last time any box answered. A gearbox that is taken up again out of a long silence and then
    // misses a poll would otherwise be declared gone on the frame it was picked up, which is a plate flapping
    // between aims on a car that was only slow to answer.
    g_w.muteCar = true;
    run(20);
    g_w.muteCar = false;
    run(1);  // the box is on the ring again, and LSW points at it
    const bool pickedUp = bridge::aimed() == boxHeld;
    g_w.muteCar = true;
    run(2);
    check(pickedUp && bridge::aimed() == boxHeld,
          "and a box taken up again is given its own polls, not the silence it came back from");  // §8
    g_w.muteCar = false;
    check(runUntil(8, [&] { return rigN.loop.live().driving; }), "and it is ridden on from there");  // §11
    const int atLapse = g_w.car.engaged();
    int afterLapse = 0;
    bool askedAgain = false;
    tapPad(input::kPadX);  // down, which is what a driver reaches for when the box got away from them
    check(runUntil(200, [&] {
              ++afterLapse;
              if (std::strstr(rigN.loop.live().note, "asking the gearbox")) askedAgain = true;
              return g_w.car.engaged() != atLapse;
          }),
          "and the first change after the gap is taken");  // §3
    char whyN4[192];
    std::snprintf(whyN4, sizeof whyN4,
                  "in %d frames against the %d the first ride waited, because the answer outlived the lapse",
                  afterLapse, askedFirst);
    check(afterLapse > 0 && afterLapse * 3 < askedFirst, whyN4);  // §11
    check(!askedAgain, "and it went in on the standing answer, with no question put to the box afresh");  // §9
    check(g_w.nUnblock == unblockBefore,
          "and it went in on the answer the ride already had, without asking the box anything new");  // §11
    check(!std::strstr(rigN.loop.live().note, "not answering"),
          "and nothing on the plate calls a box that went quiet for half a second a transmission that is broken");  // §9

    // --- the same gap with no handle to prove the seat ---------------------------------------------------
    // The entity checks are what usually say the driver is still in the saddle. Where the game answers nothing
    // at all - no documented way to ask who drives a car - the box answering is the only witness the scene has
    // left, and a step-back LSW took itself would come back to it as the player getting out: the ride wiped by
    // the lapse that caused it, which is the plate going blank rather than the gear being kept. This is the
    // shape the motorcycle answered with in play, where manual mode went out under the driver and came back on.
    nat::Ops blind = makeOps();
    blind.driver = nullptr;  // what an undocumented build looks like to LSW: no answer, not a negative one
    nat::setOps(blind);
    const int gearBlind = rigN.loop.live().gear;
    g_w.muteCar = true;
    run(70);
    check(rigN.loop.live().inVehicle,
          "with no handle to ask and no box answering, the seat is still the driver's");  // §8
    check(bridge::aimed() == 0, "the aim is let go for the length of the gap, and the ride outlives it");  // §8
    check(rigN.loop.manual() && rigN.loop.live().display == sim::Display::kDigit &&
              rigN.loop.live().gear == gearBlind,
          "and manual mode and its gear come through the gap anyway");  // §6, §9
    g_w.muteCar = false;
    check(runUntil(4, [&] { return bridge::aimed() == boxHeld && rigN.loop.live().driving; }),
          "and the ride is back on that box the frame it answers");  // §8
    nat::setOps(makeOps());

    // --- and the waiting says so in the log ---------------------------------------------------------------
    // The state the driver's second screenshot came in with: manual mode on, the plate showing a gear, and
    // nothing behind it - a ride that had spent nearly three minutes looking and had no way to be asked what it
    // was looking at. The lapse line covers a box that was held and went away; this covers every other way of
    // having nothing in hand, which is the one a driver is stuck in. It is a beat, not a per-frame note, because
    // the file it goes in is read by a person.
    const int waitsBefore = g_w.nWait;
    g_w.muteCar = true;
    g_w.muteStreet = true;
    run(600);  // 10 s: one beat, less the half second it takes to notice the box is gone
    check(bridge::aimed() == 0, "and a ride with nothing on the road to aim at has nothing in hand");  // §8
    check(g_w.nWait == waitsBefore + 1,
          "a ride in manual mode with nothing in hand says so in the log, once every eight seconds");  // §13
    check(std::strstr(g_w.lastWait, "candidates") != nullptr &&
              std::strstr(g_w.lastWait, "best score") != nullptr,
          "and it says what the search has, not only that there is nothing");  // §13
    check(std::strstr(g_w.lastWait, "waiting on a gearbox that has stopped answering") != nullptr,
          "and it names the measurement it is waiting for, so a ride looking at a box the game has stopped "
          "simulating is not told its score is short");  // §13
    check(std::strstr(rigN.loop.live().note, "finding the gearbox") != nullptr,
          "while the plate says the gearbox is being found, not a gear it is in");  // §9
    run(480);  // 18 s in all: two beats
    check(g_w.nWait == waitsBefore + 2, "and it keeps saying it while the wait goes on, at the same beat");
    g_w.muteCar = false;
    g_w.muteStreet = false;
    const int waitsBack = g_w.nWait;
    check(runUntil(20, [&] { return bridge::aimed() == boxHeld && rigN.loop.live().driving; }),
          "and a box that starts answering again is taken back on the proof the ride already has");  // §11
    run(300);
    check(g_w.nWait == waitsBack, "and a ride that has its gearbox again stops saying it");

    // --- and the switch still means what it says -------------------------------------------------------------
    // A kept answer is a convenience, not an order. The driver's own switch asks for the box to be tried from
    // the beginning, and a profile that re-asserted itself on the frame manual mode came back on would refuse
    // them that experiment - which is the one way out of a car that has started answering differently.
    tapPad(input::kPadLS);
    check(runUntil(60, [&] { return !rigN.loop.manual(); }), "switching manual off hands the box back");
    tapPad(input::kPadLS);
    check(runUntil(60, [&] { return rigN.loop.manual() && rigN.loop.live().driving; }),
          "and switching it on takes it back");  // §6
    const int atToggle = g_w.car.engaged();
    int afterToggle = 0;
    bool reasked = false;
    tapPad(input::kPadB);
    check(runUntil(900, [&] {
              ++afterToggle;
              if (std::strstr(rigN.loop.live().note, "asking the gearbox")) reasked = true;
              return g_w.car.engaged() != atToggle;
          }),
          "and the change after the switch is taken, on a box that has answered three times already");  // §3
    check(reasked, "but the questions start from the first again, because that is what the switch asked for");

    // The timings this rig actually took, printed rather than only bounded: batch 14 is a claim about how long a
    // driver waits for a gear, and the number belongs in the run log next to the claims it is measuring.
    std::printf("    frames to a change: first of a ride %d, after a stop and remount %d, after the box went "
                "quiet %d, after the switch %d (a patience is %d)\n",
                askedFirst, afterStop, afterLapse, afterToggle, kPatienceFrames);

    rigN.loop.stop();
    check(g_w.car.timer() == 0.0f && g_w.noff == 0 && g_w.enables == g_w.disables,
          "and stopping leaves its countdown, its controls and its box entirely the game's");  // §11

    // --- the game's own action behind a bound pad button ---------------------------------------------------------
    // The key route above is one way to take a single button, and this build's pad blocking is one group of
    // three buttons, so the action itself is the other: told to the game as disabled, by the id the game
    // answered for when the driver pressed that button and nothing else. Learned rather than assumed - two
    // agreeing presses - and lapsed with the frame it was made in, so nothing is left held back and no stick,
    // trigger or unclaimed button is touched (§2, §6).
    {
        Rig rigP;
        loop::Sinks maskSinks;
        maskSinks.ctx = &rigP;
        maskSinks.log = &rigLog;
        maskSinks.save = &rigSave;
        maskSinks.keyBlock = &rigKeyBlock;
        maskSinks.padMask = &rigPadMask;
        rigP.loop.setSinks(maskSinks);
        g_rig = &rigP;
        std::memset(g_keys, 0, sizeof g_keys);
        const uintptr_t plainFn = makeUpdateFn(true);
        check(plainFn != 0, "a build that leaves the fields LSW wrote alone can be stood in for again");
        if (!plainFn) return 1;
        g_w.fresh(plainFn);
        g_w.car.build(6, -1, 0, fake::kBike);
        std::memcpy(g_w.car.obj + 0x10, &g_w.veh, sizeof(g_w.veh));
        gbx::putI32(g_w.car.obj, game::F_ENGAGED, 0);
        gbx::putI32(g_w.car.obj, game::F_WANTED, 0);
        seedControls(rigP.store);
        check(attach(plainFn), "the hook moves onto it");
        char whyP[160] = "";
        check(rigP.loop.start(whyP, sizeof whyP), "and LSW runs on it");
        pedalSweeps(rigP, 2);
        check(runUntil(160, [&] { return bridge::aimed() != 0; }), "and finds its gearbox");
        tapPad(input::kPadLS);
        check(runUntil(60, [&] { return rigP.loop.manual(); }), "manual mode on");

        check(rigP.loop.blocked().maskPad == input::kGameReadButtons,
              "manual driving prearms LB, X and B without touching other buttons");
        padBit(true, input::kPadLB);
        padBit(true, input::kPadB);
        run(2);
        check((rigP.loop.blocked().maskPad & input::kPadB) &&
                  rigP.map.held(input::Fn::kUp) && !rigP.loop.blocked().padNav,
              "raw B reaches the shift binding without blanking A and the d-pad as a group");
        run(18);
        check(!(rigP.loop.blocked().maskPad & input::kPadB) && rigP.loop.blocked().padNav == false,
              "a long B hold releases its own game action");
        padBit(false, input::kPadB);
        padBit(true, input::kPadX);
        run(2);
        check((rigP.loop.blocked().maskPad & input::kPadX) && rigP.map.held(input::Fn::kDown),
              "raw X still reaches the downshift binding while its game read is masked");
        padBit(false, input::kPadX);
        padBit(false, input::kPadLB);
        run(2);
        check(std::strstr(rigP.loop.padHeld(), "lb") && !std::strstr(rigP.loop.padAlso(), "lb"),
              "the installed mask reports LB as held, not also reaching the game");
        rigP.set.intercept = false;
        run(1);
        check((rigP.loop.blocked().maskPad == 0), "interception off does not mask LB");
        rigP.set.intercept = true;
        run(1);
        check((rigP.loop.blocked().maskPad & input::kPadLB), "interception back on rearms LB");
        tapPad(input::kPadView);
        check((rigP.loop.blocked().maskPad == 0), "an open menu returns LB to the game");
        tapPad(input::kPadView);
        check((rigP.loop.blocked().maskPad & input::kPadLB), "closing the menu rearms LB");
        g_w.inCar = false;
        run(1);
        check((rigP.loop.blocked().maskPad == 0), "getting out disarms LB immediately, before the scene's grace period");
        g_w.inCar = true;
        run(1);
        check((rigP.loop.blocked().maskPad & input::kPadLB), "returning to the seat rearms LB");
        check(rigP.loop.live().speed >= 0.0f, "the driver's identity is proven before checking another seat");
        g_w.passenger = true;
        run(1);
        check((rigP.loop.blocked().maskPad == 0), "a passenger keeps the weapon wheel");
        g_w.passenger = false;
        run(1);
        check((rigP.loop.blocked().maskPad & input::kPadLB), "the driver regains the LB mask");

        // The stand-in says this shoulder is the game's horn, and nothing else in the pool answers for it.
        const uint32_t horn = nat::hashKey("INPUT_HORN");
        g_w.padId = horn;
        g_w.padGroup = 0;
        g_w.padBit = input::kPadLB;
        g_w.lastPad[0] = 0;
        g_w.nPad = 0;
        g_w.lastHeld[0] = 0;
        g_w.nHeld = 0;
        holdRT(0.0f);
        holdLT(0.0f);
        run(2);  // the triggers settle, which is half of what "nothing else in hand" means
        check(!g_w.holds(horn, 0) && g_w.nPad == 0 && g_w.nHeld == 0,
              "and before a press nothing is held back and nothing is said");

        // A button is only claimed for the frames it is in the driver's hand, so the shoulder has to be
        // down to appear in that set at all - which is the precondition for anything being proved on it.
        padBit(true, input::kPadLB);
        run(2);
        check(rigP.loop.blocked().padBits & input::kPadLB,
              "and the shoulder LSW has claimed is in the set the frame asks about");
        check(!g_w.holds(horn, 0) && g_w.nPad == 0,
              "a hold too short to be a press proves nothing, and nothing is held back on it");
        padBit(false, input::kPadLB);
        run(2);

        auto pressAlone = [&]() {
            padBit(true, input::kPadLB);
            run(9);  // nine frames is a press; two would be a flick
            padBit(false, input::kPadLB);
            run(2);
        };
        pressAlone();
        check(!g_w.holds(horn, 0) && g_w.nPad == 0,
              "one press names the control but proves nothing, and nothing is held back on it");
        pressAlone();
        check(g_w.nPad == 1 && std::strstr(g_w.lastPad, "INPUT_HORN") != nullptr,
              "two that agree prove it, and say so out loud once");  // §12
        check(std::strstr(rigP.loop.padHeld(), "lb") != nullptr,
              "and the self-check names the button whose action is held back");
        // The two lists must not contradict each other. A button with no key behind it used to be named
        // among the ones that stay the game's, which after a proof is the opposite of the truth - and it is
        // the same button the held list below names.
        check(std::strstr(rigP.loop.padAlso(), "lb") == nullptr,
              "and a proved button is not also listed among the ones the game keeps");

        padBit(true, input::kPadLB);
        run(2);
        check(g_w.holds(horn, 0), "while the shoulder is in hand the game is told to ignore the horn");
        check(g_w.reissues > 0,
              "and the ask is repeated every frame, so it cannot lapse into a stuck one");  // §2
        padBit(false, input::kPadLB);
        run(2);
        check(!g_w.holds(horn, 0), "and the frame the button is up, the horn is the game's again");  // §4

        // The proof outlives the mode, so coming back on says what is already held rather than making the
        // driver press the button twice again.
        g_w.padId = 0;
        tapPad(input::kPadLS);
        check(runUntil(60, [&] { return !rigP.loop.manual(); }), "manual mode off");
        check((rigP.loop.blocked().maskPad == 0), "manual off hands LB back without another toggle");
        tapPad(input::kPadLS);
        check(runUntil(60, [&] { return rigP.loop.manual(); }), "and manual mode comes back on");
        check(g_w.nHeld == 1 && std::strstr(g_w.lastHeld, "lb") != nullptr,
              "and the line that comes back on names the button held by control id");  // §12

        rigP.loop.stop();
        check(g_w.noff == 0 && g_w.enables == g_w.disables,
              "and stopping leaves nothing of the game's held back");  // §11
    }

    {
        Rig rigQ;
        g_rig = &rigQ;
        std::memset(g_keys, 0, sizeof g_keys);
        const uintptr_t fn = makeUpdateFn(true);
        check(fn != 0, "a vehicle-switch rig can run two live gearboxes");
        if (!fn) return 1;
        g_w.fresh(fn);
        g_w.namedVehicle = true;
        g_w.car.build(6, -1, 0, fake::kBike);
        g_w.other.build(7, -1, 0, fake::kBike);
        seedControls(rigQ.store);
        check(attach(fn), "the vehicle-switch hook is installed");
        char whyQ[160] = "";
        check(rigQ.loop.start(whyQ, sizeof whyQ), "the vehicle-switch loop starts");
        pedalSweeps(rigQ, 3);
        check(runUntil(160, [&] { return bridge::aimed() == reinterpret_cast<uintptr_t>(&g_w.car); }),
              "the first vehicle's gearbox is identified");
        tapPad(input::kPadLS);
        run(3);
        check(rigQ.loop.manual() && bridge::holding(), "one L3 press activates the first car");
        const int oldLow = g_w.car.low();
        const int oldHigh = g_w.car.high();
        const uintptr_t firstBox = bridge::aimed();
        ++g_w.veh;
        g_w.swappedCars = true;
        run(1);
        check(rigQ.loop.manual() && bridge::aimed() == 0 && !bridge::holding(),
              "a direct vehicle switch retains manual mode but releases the old aimed gearbox immediately");
        check(g_w.car.low() <= oldLow && g_w.car.high() >= oldHigh && g_w.car.low() != g_w.car.high(),
              "the former car's original gear range is restored even while it keeps updating");
        check(!rigQ.loop.live().driving && rigQ.loop.live().speed >= 0,
              "the new identity is kept but the switch frame cannot present an old reading as live");
        pedalSweeps(rigQ, 3);
        check(runUntil(160, [&] { return bridge::aimed() == reinterpret_cast<uintptr_t>(&g_w.other); }),
              "fresh pedal evidence identifies the new gearbox instead of reclaiming the old running car");
        run(4);
        check(bridge::aimed() != firstBox && bridge::holding() && rigQ.loop.live().gears == 7,
              "manual mode drives the new gearbox with its own ratio map without a companion toggle");
        g_w.inCar = false;
        check(runUntil(60, [&] { return !rigQ.loop.manual(); }), "a confirmed exit turns manual mode off");
        check(bridge::aimed() == 0 && !bridge::holding(), "confirmed exit clears the finder aim and held limits");
        ++g_w.veh;
        g_w.swappedCars = false;
        g_w.inCar = true;
        tapPad(input::kPadLS);
        check(rigQ.loop.manual(), "one fresh L3 press activates manual mode after entering another car");
        pedalSweeps(rigQ, 3);
        check(runUntil(160, [&] { return bridge::aimed() == reinterpret_cast<uintptr_t>(&g_w.car); }),
              "exit and reentry acquire fresh gearbox evidence with no stale vehicle handle");
        run(4);
        check(bridge::holding() && rigQ.loop.live().driving, "the newly entered car is manually controlled");
        rigQ.loop.stop();
        check(g_w.noff == 0, "stopping the vehicle-switch rig restores game controls");
    }

    {
        Rig rigR;
        g_rig = &rigR;
        std::memset(g_keys, 0, sizeof g_keys);
        g_w.fresh(honestFn);
        g_w.namedVehicle = true;
        g_w.swappedCars = false;
        g_w.muteStreet = false;
        g_w.traffic = 32;
        nat::Ops rawOps = makeOps();
        rawOps.normal = nullptr;
        rawOps.speed = nullptr;
        nat::setOps(rawOps);
        check(attach(honestFn), "the raw-pedal busy-street hook is installed");
        char whyR[160] = "";
        check(rigR.loop.start(whyR, sizeof whyR), "detection starts without a known accelerator or speed native");
        holdRT(0.8f);
        run(180);
        check(bridge::aimed() == 0, "a held trigger cannot claim one of 34 simulated gearboxes");
        holdRT(0.0f);
        int recovered = 0;
        const bool found = runUntil(120, [&] {
            ++recovered;
            return bridge::aimed() == reinterpret_cast<uintptr_t>(&g_w.car);
        });
        check(found, "a trigger lift identifies the player without rev samples or learned controls");
        check(found && recovered <= 64, "recovery from old smoothed mismatches is bounded by the recent 64-poll window");
        holdRT(0.8f);
        run(2);
        check(bridge::aimed() == reinterpret_cast<uintptr_t>(&g_w.car), "reapplying the trigger retains the player's gearbox, not adjacent traffic");
        std::printf("    raw-pedal recovery: %d frames after lift (%.2f s)\n", recovered, recovered * kDt);
        rigR.loop.stop();
        check(g_w.noff == 0 && !bridge::holding(), "raw-pedal detection leaves unrelated controls and gearbox limits free");
        nat::setOps(makeOps());
    }

    for (int variant = 0; variant < 4; ++variant) {
        Rig rigS;
        g_rig = &rigS;
        std::memset(g_keys, 0, sizeof g_keys);
        const bool needsPress = (variant & 1) != 0;
        const uintptr_t countdownFn = makeCountdownFn(needsPress);
        check(countdownFn != 0, "the integration countdown gearbox was built");
        if (!countdownFn) return 1;
        g_w.fresh(countdownFn);
        g_w.physicsTicks = variant < 2 ? 1 : 4;
        g_w.car.build(6, -1, 0, kBike);
        std::memcpy(g_w.car.obj + 0x10, &g_w.veh, sizeof(g_w.veh));
        gbx::putI32(g_w.car.obj, game::F_ENGAGED, 0);
        gbx::putI32(g_w.car.obj, game::F_WANTED, 0);
        rigS.set.sim.clutchlessShifts = true;
        rigS.set.sim.clutchAssist = false;
        rigS.set.sim.revMatch = false;
        rigS.set.sim.overRevFactor = 0.0f;
        seedControls(rigS.store);
        check(attach(countdownFn), "the integration hook runs a genuinely ticking countdown");
        char whyS[160] = "";
        check(rigS.loop.start(whyS, sizeof whyS), "the countdown integration loop starts");
        pedalSweeps(rigS, 2);
        check(runUntil(160, [&] { return bridge::aimed() != 0; }),
              "the ticking gearbox is identified without forced ownership");
        rampRT(20, 0.8f);
        check(runUntil(120, [&] { return g_w.speed > 2.0f; }), "the bike drives in its actual first gear");
        tapPad(input::kPadLS);
        check(rigS.loop.manual() && bridge::holding(), "manual mode holds the ticking gearbox");
        int firstFrames = 0;
        tapPad(input::kPadB);
        check(runUntil(600, [&] {
            ++firstFrames;
            return g_w.car.engaged() == 1;
        }), "the first requested change completes across physics updates");
        run(6);
        check(g_w.nUnblock > 0 && !std::strstr(rigS.loop.live().note, "not answering"),
              "the actual completed change teaches the arrangement rather than giving up");
        std::printf("    ticking gearbox: press=%d, physics/poll=%d, first=%d polls\n",
                    needsPress ? 1 : 0, g_w.physicsTicks, firstFrames);
        for (int wanted = 2; wanted <= 5; ++wanted) {
            tapPad(input::kPadB);
            check(runUntil(60, [&] { return g_w.car.engaged() == wanted; }),
                  "each later upshift completes on the learned arrangement");
            run(6);
            check(g_w.car.low() == wanted && g_w.car.high() == wanted && g_w.car.timer() == 0.0f &&
                      g_w.car.target() == 1.0f && g_w.grip() > 0.99f,
                  "the higher gear stays pinned with its timer finished and drive restored");
        }
        for (int wanted = 4; wanted >= 0; --wanted) {
            tapPad(input::kPadX);
            check(runUntil(60, [&] { return g_w.car.engaged() == wanted; }),
                  "each downshift completes through the same ticking gearbox");
            run(6);
            check(g_w.car.low() == wanted && g_w.car.high() == wanted && g_w.car.timer() == 0.0f &&
                      g_w.car.target() == 1.0f && g_w.grip() > 0.99f,
                  "the lower gear holds without a latched clutch or lost drive");
        }
        check(!rigS.loop.live().stalled && g_w.engineOn && rigS.loop.manual(),
              "the full gear range remains manually driven without stalled mid-shift");
        tapPad(input::kPadLS);
        check(!rigS.loop.manual() && !bridge::holding() && g_w.car.low() == 0 &&
                  g_w.car.high() == 5 && g_w.car.timer() == 0.0f && g_w.car.target() == 1.0f,
              "manual off gives the full range, timer and clutch back to the game");
        rigS.loop.stop();
        check(g_w.noff == 0 && g_w.enables == g_w.disables,
              "countdown integration leaves unrelated game controls released");
    }

    // --- a box that meshes only under a closed window -----------------------------------------------------
    // The live log's shape, modelled: a gearbox that records an order through an open window and meshes
    // nothing until both limits stand on the gear. Span orders never moved this box; the transient ask is
    // the first thing LSW writes that it answers. The proof worth having is that the driver's taps arrive
    // on their own - not after patience, not through the ladder, and not as the game's own choice.
    {
        Rig rigT;
        g_rig = &rigT;
        std::memset(g_keys, 0, sizeof g_keys);
        const uintptr_t closedFn = makeUpdateFn(true, false, false, false, false, false, true);
        check(closedFn != 0, "the closed-window gearbox was built");
        if (!closedFn) return 1;
        g_w.fresh(closedFn);
        g_w.physicsTicks = 1;
        g_w.car.build(6, -1, 0, kBike);
        std::memcpy(g_w.car.obj + 0x10, &g_w.veh, sizeof(g_w.veh));
        gbx::putI32(g_w.car.obj, game::F_ENGAGED, 0);
        gbx::putI32(g_w.car.obj, game::F_WANTED, 0);
        rigT.set.sim.clutchlessShifts = true;  // accepted on the tap, as rig S's box is: the subject here
        rigT.set.sim.clutchAssist = false;   // is that the ask meshes, quickly, with no ladder in sight
        rigT.set.sim.grindClutchless = false;
        rigT.set.sim.revMatch = false;
        rigT.set.sim.overRevFactor = 0.0f;
        seedControls(rigT.store);
        check(attach(closedFn), "the hook runs a box that meshes nothing through an open window");
        char whyT[160] = "";
        check(rigT.loop.start(whyT, sizeof whyT), "the closed-window integration loop starts");
        pedalSweeps(rigT, 2);
        check(runUntil(160, [&] { return bridge::aimed() != 0; }), "the closed-window gearbox is identified");
        rampRT(20, 0.8f);
        check(runUntil(120, [&] { return g_w.speed > 2.0f; }), "the car drives in its first gear");
        tapPad(input::kPadLS);
        check(rigT.loop.manual() && bridge::holding(), "manual mode holds the closed-window box");
        run(20);
        int firstUp = 0;
        tapPad(input::kPadB);
        check(runUntil(30, [&] { ++firstUp; return g_w.car.engaged() == 1; }),
              "the ask meshes this box where an order inside its own window never did");
        check(!std::strstr(rigT.loop.live().note, "asking the gearbox") &&
                  !std::strstr(rigT.loop.live().note, "not answering"),
              "and it arrives as a shift, not as a rung of the ladder");
        std::printf("    closed-window box: first change in %d polls\n", firstUp);
        for (int wanted = 2; wanted <= 4; ++wanted) {
            run(20);
            tapPad(input::kPadB);
            check(runUntil(30, [&] { return g_w.car.engaged() == wanted; }),
                  "every later upshift arrives on the ask alone");
        }
        for (int wanted = 3; wanted >= 1; --wanted) {
            run(20);
            tapPad(input::kPadX);
            check(runUntil(30, [&] { return g_w.car.engaged() == wanted; }),
                  "and every downshift does");
            check(!std::strstr(rigT.loop.live().note, "asking the gearbox"),
                  "the note stays a gear number, not a request");
        }
        tapPad(input::kPadLS);
        check(!rigT.loop.manual() && !bridge::holding(), "manual mode lets go on the switch");
        run(6);
        check(g_w.car.low() == 0 && g_w.car.high() == 5, "the box gets its own range back at the end");
        check(g_w.car.wanted() == g_w.car.engaged(),
              "and the gear handed back is the one the box is standing in, not an unfinished ask");
        rigT.loop.stop();
        check(g_w.noff == 0 && g_w.enables == g_w.disables,
              "the closed-window integration leaves nothing held back");
    }

    // --- a box that shifts on its own torque path, and restarts when that path is overwritten -------------
    // The live log's second half, modelled: this box takes the closed window, clamps its wanted into it and
    // starts its own shift countdown - but the countdown runs on the numbers the box itself left the torque
    // path between updates. Anything written over those is the same shift beginning again, so a mod that
    // restores its own gate while it holds the box owns a gearbox that is forever mid-shift and never in
    // the gear. That is `asking the gearbox` for four seconds and more, and this rig is the only place it
    // can be failed: every box before it meshed no matter what was written over its sequence.
    {
        Rig rigU;
        g_rig = &rigU;
        std::memset(g_keys, 0, sizeof g_keys);
        const uintptr_t ownFn = makeLiveShiftFn();
        check(ownFn != 0, "the self-sequence gearbox was built");
        if (!ownFn) return 1;
        g_w.fresh(ownFn);
        g_w.physicsTicks = 1;
        g_w.car.build(6, -1, 0, kBike);
        std::memcpy(g_w.car.obj + 0x10, &g_w.veh, sizeof(g_w.veh));
        gbx::putI32(g_w.car.obj, game::F_ENGAGED, 0);
        gbx::putI32(g_w.car.obj, game::F_WANTED, 0);
        rigU.set.sim.clutchlessShifts = true;  // the same accept discipline as rig T: the meshing is the subject
        rigU.set.sim.clutchAssist = false;
        rigU.set.sim.grindClutchless = false;
        rigU.set.sim.revMatch = false;
        rigU.set.sim.overRevFactor = 0.0f;
        seedControls(rigU.store);
        check(attach(ownFn), "the hook runs a box that shifts only on its own sequence");
        char whyU[160] = "";
        check(rigU.loop.start(whyU, sizeof whyU), "the self-sequence integration loop starts");
        pedalSweeps(rigU, 2);
        check(runUntil(160, [&] { return bridge::aimed() != 0; }), "the self-sequence gearbox is identified");
        rampRT(20, 0.8f);
        check(runUntil(120, [&] { return g_w.speed > 2.0f; }), "the car drives in its first gear");
        tapPad(input::kPadLS);
        check(rigU.loop.manual() && bridge::holding(), "manual mode holds the self-sequence box");
        run(20);
        tapPad(input::kPadB);
        check(runUntil(60, [&] { return g_w.car.engaged() == 1; }),
              "the quiet ask lets the box finish the shift it started");
        check(fake::liveRestarts(reinterpret_cast<uintptr_t>(g_w.car.obj)) == 0,
              "and nothing LSW wrote restarted that countdown");
        check(g_w.car.state() == game::kDriveScaled && g_w.car.clutch() == 1.0f,
              "the gear arrives through the game's own completion write");
        for (int wanted = 2; wanted <= 4; ++wanted) {
            run(20);
            tapPad(input::kPadB);
            check(runUntil(60, [&] { return g_w.car.engaged() == wanted; }),
                  "every later upshift arrives through its own countdown");
        }
        for (int wanted = 3; wanted >= 1; --wanted) {
            run(20);
            tapPad(input::kPadX);
            check(runUntil(60, [&] { return g_w.car.engaged() == wanted; }),
                  "and every downshift does");
        }
        check(fake::liveRestarts(reinterpret_cast<uintptr_t>(g_w.car.obj)) == 0,
              "no ask in the ride was answered with a restart");
        tapPad(input::kPadLS);
        check(!rigU.loop.manual() && !bridge::holding(), "manual mode lets go on the switch");
        run(6);
        check(g_w.car.low() == 0 && g_w.car.high() == 5, "the box keeps the range the game handed it");
        check(g_w.car.wanted() == g_w.car.engaged(),
              "and the gear handed back is the one its sequence ended in");
        rigU.loop.stop();
        check(g_w.noff == 0 && g_w.enables == g_w.disables,
              "the self-sequence integration leaves nothing held back");
    }

    DeleteFileA(kIni);
    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}

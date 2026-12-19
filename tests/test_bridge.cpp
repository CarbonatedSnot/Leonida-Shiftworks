// End-to-end proof of the bridge without the game: a function with the same shape as
// the gearbox update, assembled here, is hooked and then driven while the bridge aims
// at a stand-in gearbox object. This is the whole mechanism - sighting, order, pin,
// the game's own clamp, restore - against memory we control.
//
//   cl /std:c++17 /EHsc /W4 /Fe:build/test_bridge.exe tests/test_bridge.cpp src/lsw_bridge.cpp src/lsw_gbx.cpp src/lsw_hook.cpp
#include <cmath>
#include <cstdio>
#include <cstring>

#include <windows.h>

#include "fake_game.h"
#include "../src/lsw_bridge.h"
#include "../src/lsw_game.h"
#include "../src/lsw_gbx.h"

namespace {

using namespace lsw;
using namespace lsw::gbx;
using namespace lsw::bridge;

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "[ok]  " : "[FAIL]", what);
    if (!ok) ++g_failures;
}

// The stand-in gearbox update, its object layout and the fields both tests read are in fake_game.h,
// so the same fake game proves the bridge and the frame loop.
using namespace fake;
using FakeGbx = fake::Box;
using UpdateFn = fake::Update;


FakeGbx g_car;
FakeGbx g_other;

}  // namespace

int main() {
    std::printf("lsw_bridge\n");

    // --- the order crosses one atomic store ------------------------------------------
    {
        Order o;
        o.mode = Mode::kBinary;
        o.low = 0;
        o.high = 6;
        o.wanted = -1;
        o.torque = 0.42f;
        // The unblock questions cross the same single store as the pin, or a physics thread can act on half
        // of an order and leave a countdown started that nobody asked for.
        o.shiftTimer = 0.12f;
        o.limitGear = 5;
        o.clutchTarget = 0.0f;
        Order back;
        bool live = false;
        check(unpackOrder(packOrder(o, true), back, live), "an order survives the packing");
        check(live, "with the flag that says it is owed");
        check(back.low == 0 && back.high == 6 && back.wanted == -1 && back.mode == Mode::kBinary,
              "every field comes back, including the gear that is not set");
        check(std::fabs(back.shiftTimer - 0.12f) < 0.011f && back.limitGear == 5 &&
                  back.clutchTarget == 0.0f,
              "including a countdown that is started, a limiter opened and a clutch pressed");

        Order quiet;
        quiet.low = quiet.high = quiet.wanted = 2;
        Order quietBack;
        unpackOrder(packOrder(quiet, true), quietBack, live);
        check(quietBack.shiftTimer < 0.0f && quietBack.limitGear == -1 &&
                  quietBack.clutchTarget < 0.0f,
              "and asking for none of the three says so across the packing rather than writing zeroes");
        Order ends;
        ends.shiftTimer = 0.0f;  // a countdown ended is a different order from one left alone
        Order endsBack;
        unpackOrder(packOrder(ends, true), endsBack, live);
        check(endsBack.shiftTimer == 0.0f, "and a timer of exactly nought is still distinguishable");
        check(std::fabs(back.torque - 0.42f) < 0.001f, "and the grip keeps its precision");

        // The ask pin rides the same word as everything else: the return needs to know the window was
        // meant to be temporary, and a physics thread half-way through an update cannot be left to guess.
        Order asks;
        asks.low = asks.high = asks.wanted = 2;
        asks.askPin = true;
        Order asksBack;
        unpackOrder(packOrder(asks, true), asksBack, live);
        check(asksBack.askPin && asksBack.low == 2 && asksBack.high == 2,
              "and a pin asked of one update keeps that mark through the packing");
        Order still;
        still.low = still.high = still.wanted = 2;
        unpackOrder(packOrder(still, true), asksBack, live);
        check(!asksBack.askPin, "and one meant to stand says so too");

        Order cut;
        cut.mode = Mode::kCut;
        cut.torque = 0;
        Order cb;
        bool cl = false;
        check(unpackOrder(packOrder(cut, true), cb, cl) && cb.mode == Mode::kCut &&
                  cb.torque == 0.0f,
              "and so does the mode that cuts the drive outright");
        live = true;
        check(!unpackOrder(0, back, live) && !live, "the silence word asks for nothing");
        live = true;
        unpackOrder(packOrder(o, false), back, live);
        check(!live, "and an order issued while the box is released stays marked dead");

        Order every;
        every.mode = Mode::kAnalog;
        bool allBack = true;
        for (int g = 0; g < sim::kMaxGears; ++g) {
            every.low = every.high = every.wanted = g;
            Order b;
            bool l;
            unpackOrder(packOrder(every, true), b, l);
            if (b.low != g || b.high != g || b.wanted != g) allBack = false;
        }
        check(allBack, "every gear index the model can hold round-trips");
    }

    // --- reading memory safely ---------------------------------------------------------
    {
        g_car.build(7, 0, 1, kRoad);
        check(readable(reinterpret_cast<uintptr_t>(&g_car), sizeof(g_car)),
              "memory we own is readable");
        check(!readable(0, 8), "null is not");
        check(!readable(0x1000, 8), "and neither is the unmapped bottom of the address space");
        check(!readable(reinterpret_cast<uintptr_t>(&g_car), 1ull << 40),
              "nor a range that runs off the end of it");

        Readings r;
        check(readOf(reinterpret_cast<uintptr_t>(&g_car), r) && r.gearCount == 7 &&
                  r.ratioCount == 7 && r.ratio[1] == 3.6f,
              "a gearbox reads, ratios and all");
        check(!readOf(0, r), "and a gearbox that is not there says so");

        uint8_t junk[256];
        std::memset(junk, 0xAB, sizeof(junk));
        check(!readOf(reinterpret_cast<uintptr_t>(junk), r),
              "and memory that is not a gearbox is refused");
    }

    // --- the whole path, hooked ---------------------------------------------------------
    const uintptr_t fn = makeUpdateFn(false);
    const uintptr_t honestFn = makeUpdateFn(true);
    check(fn != 0 && honestFn != 0, "two gearbox updates were built");
    if (!fn || !honestFn) return 1;
    auto update = reinterpret_cast<UpdateFn>(fn);

    char why[160] = "";
    check(!attachAt(fn + 8, kPrologue, 8, why, sizeof why),
          "the bridge refuses to hook bytes that are not the update");
    check(why[0] != 0, "and says why");
    check(attachAt(fn, kPrologue, 8, why, sizeof why), "and installs where they are");
    check(info().installed, "the hook is in");

    // Nothing aimed: every box is watched, none touched.
    g_other.build(6, 0, 1, kRoad);
    putI32(g_car.obj, game::F_WANTED, 4);
    putI32(g_other.obj, game::F_WANTED, 2);
    update(&g_car, 0.7f, 80.0f, 600.0f, 240.0f);
    update(&g_other, 0.3f, 70.0f, 550.0f, 100.0f);
    check(i32(g_car.obj, game::F_ENGAGED) == 4 && i32(g_other.obj, game::F_ENGAGED) == 2,
          "unaimed, the game drives its own gearboxes");
    uintptr_t list[8];
    int found = 0;
    unsigned long long since = drain(0, list, 8, &found);
    check(found == 2 && list[0] == reinterpret_cast<uintptr_t>(&g_other) &&
              list[1] == reinterpret_cast<uintptr_t>(&g_car),
          "and every box that updated is on the list to be found, newest first");
    since = drain(since, list, 8, &found);
    check(found == 0, "and reporting a sighting is not reporting it twice");
    check(ringCount() == 2, "the ring counts the boxes it holds");
    check(info().candidates == 2, "and says so for the verification screen");
    check(info().applied == 0, "with nothing written to any of them");

    // The same ring, with the numbers the update was handed: the only way the finder can
    // see a throttle that is not its own.
    Sighting sights[8];
    int seen = 0;
    unsigned long long s2 = drainSights(0, sights, 8, &seen);
    check(seen == 2, "both boxes come back with their arguments");
    check(sights[0].gbx == reinterpret_cast<uintptr_t>(&g_car) &&
              sights[0].throttle == 0.7f && sights[0].engineRad == 240.0f,
          "in the order they updated, and the pedal and the revs are the ones that were passed in");
    check(sights[0].gbx == reinterpret_cast<uintptr_t>(&g_car) &&
              sights[0].idleRad == 80.0f && sights[0].topRad == 600.0f,
          "and the idle and the redline with them");
    check(sights[1].gbx == reinterpret_cast<uintptr_t>(&g_other) && sights[1].throttle == 0.3f &&
              sights[1].engineRad == 100.0f,
          "and the second box is the one that updated after it, with its own pedal and revs");
    s2 = drainSights(s2, sights, 8, &seen);
    check(seen == 0, "a sighting reported is not reported again");
    check(info().sightsLate == 0, "and nothing was dropped, because the ring had room for all of it");

    sampleDemand(0.25f, 1.0f);
    update(&g_car, 0.25f, 80.0f, 600.0f, 240.0f);
    sampleDemand(0.9f, 1.035f);
    s2 = drainSights(s2, sights, 8, &seen);
    check(seen == 1 && sights[0].demand == 0.25f && sights[0].clock == 1.0f,
          "a drained physics sight keeps the input sample from its own poll, not the next input");
    update(&g_car, 0.9f, 80.0f, 600.0f, 240.0f);
    update(&g_other, 0.3f, 80.0f, 600.0f, 100.0f);
    s2 = drainSights(s2, sights, 8, &seen);
    check(seen == 2 && sights[0].demand == 0.9f && sights[1].demand == 0.9f &&
              sights[0].clock == sights[1].clock,
          "all gearboxes in one physics interval compare against the same published driver input");
    sampleDemand(0.0f, 1.07f);
    update(&g_car, 0.0f, 80.0f, 600.0f, 240.0f);
    s2 = drainSights(s2, sights, 8, &seen);
    check(seen == 1 && sights[0].demand == 0.0f && sights[0].clock == 1.07f,
          "a fully released trigger stays measurable rather than becoming unknown");
    sampleDemand(-1.0f, 1.1f);
    update(&g_car, 0.2f, 80.0f, 600.0f, 240.0f);
    s2 = drainSights(s2, sights, 8, &seen);
    check(seen == 1 && sights[0].demand < 0.0f,
          "an unavailable driver pedal remains unknown in the physics sight");

    since = drain(since, list, 8, &found);
    check(found == 2, "the legacy pointer drain also consumes the added input-sampling updates");

    // Aimed at ours, with nothing owed.
    aim(reinterpret_cast<uintptr_t>(&g_car));
    update(&g_car, 0.7f, 80.0f, 600.0f, 240.0f);
    check(info().updates == 1 && info().applied == 0, "aimed but silent, the bridge only looks");
    check(i32(g_car.obj, game::F_WANTED) == 4 && i32(g_car.obj, game::F_ENGAGED) == 4,
          "and leaves the gear the game had already chosen");

    putI32(g_other.obj, game::F_WANTED, 3);
    update(&g_other, 0.0f, 70.0f, 550.0f, 100.0f);
    check(info().updates == 1 && i32(g_other.obj, game::F_ENGAGED) == 3,
          "a stranger's gearbox goes past the hook untouched");
    since = drain(since, list, 8, &found);
    check(found == 0, "and is not even recorded once we know which box is ours");

    // The pin.
    g_car.build(7, 0, 1, kRoad);
    Order o;
    o.mode = Mode::kAnalog;
    o.low = o.high = 3;
    o.wanted = 5;
    o.torque = 0.6f;
    issue(o, true);
    tick();
    update(&g_car, 0.7f, 80.0f, 600.0f, 240.0f);

    check(i32(g_car.obj, game::F_ENGAGED) == 3, "the pinned limits held it in third gear");
    check(i32(g_car.obj, game::F_HIGHEST) == 6 && i32(g_car.obj, game::F_LOWEST) == 0,
          "the limits are the game's again the moment the update returns");
    check(i32(g_car.obj, game::F_WANTED) == 1, "and so is the gear it was heading for");
    check(i32(g_car.obj, game::F_GEAR_COUNT) == 7, "nothing else moved");
    check(i32(g_car.obj, game::F_DRIVE_STATE) == game::kDriveAll,
          "and the drive state we set is gone with them");
    check(info().endEngaged == 3 && info().endLow == 3 && info().endHigh == 3,
          "the bridge kept what the box held as the update finished, which is what the physics "
          "step ran on");
    check(info().endState == game::kDriveScaled && info().endClutch == 1.0f,
          "and it shows the truth of this build: the gear was ours, the clutch was not");

    Readings r;
    sim::Snapshot snap;
    check(latest(r, snap), "the bridge kept a snapshot of the update");
    check(std::fabs(snap.throttle - 0.7f) < 0.001f && snap.idleRad == 80.0f &&
              snap.topRad == 600.0f && snap.engineRad == 240.0f,
          "in the game's own units, read out of the argument registers");
    check(r.engaged == 1 && r.valid, "taken as the update found the box, before it shifted");
    check(!snap.shifting, "and it knows a gearbox that is not moving");

    const Info& i = info();
    check(i.updates == 2 && i.applied == 1 && i.restores == 1, "and counted each step");
    check(i.clutchOverruled == 1 && i.clutchKept == 0,
          "it also knows this build wrote its own clutch back over ours");
    check(sinceSeen() == 0, "the target answered on this poll");
    tick();
    tick();
    check(sinceSeen() == 2, "and two polls without it is a car that has gone away");

    silence();
    update(&g_car, 0.7f, 80.0f, 600.0f, 240.0f);
    check(i32(g_car.obj, game::F_ENGAGED) == 1, "released, the game takes its gearbox back");
    check(info().applied == 1, "with nothing more written");

    // The gear limiter, which is the field a car most needs left alone: LSW opens it up to a pin that the box
    // is being held under, and never closes it below the number the box came in with. The order carries no
    // drive mode, because this block is about one field and must not move the tier evidence below it.
    putI32(g_car.obj, game::F_LIMIT_GEAR, 6);
    Order wide;
    wide.low = wide.high = 3;
    wide.wanted = 3;
    wide.limitGear = 3;  // what a pin spanning third asks for
    issue(wide, true);
    tick();
    update(&g_car, 0.7f, 80.0f, 600.0f, 240.0f);
    check(info().endLimit == 6,
          "a box that already believes it may reach sixth is not clamped to the gear being pinned");  // §8
    check(g_car.limit() == 6, "and the field the update ran on is what the box is left with");

    putI32(g_car.obj, game::F_LIMIT_GEAR, 0);
    issue(wide, true);
    tick();
    update(&g_car, 0.7f, 80.0f, 600.0f, 240.0f);
    check(info().endLimit == 3,
          "a box held under a limiter of nought is opened to the pin, which is the case the write exists for");
    check(info().endLow == 3 && info().endHigh == 3,
          "and opening the limiter leaves the pin it was opened for exactly where it was");

    silence();
    update(&g_car, 0.7f, 80.0f, 600.0f, 240.0f);
    check(g_car.limit() == 0, "and letting go hands the limiter back to the game with everything else");  // §2

    char text[256];
    check(describeInfo(text, sizeof text) > 0 && std::strstr(text, "hook at 0x") != nullptr,
          "and the dashboard can describe all of it");

    detachAt();
    check(std::memcmp(reinterpret_cast<const void*>(fn), kPrologue, 8) == 0,
          "the game's own bytes are back at the entry");
    check(!info().installed, "and the bridge says it is not running");
    const unsigned long long updates = info().updates;
    putI32(g_car.obj, game::F_WANTED, 5);
    update(&g_car, 0.7f, 80.0f, 600.0f, 240.0f);
    check(i32(g_car.obj, game::F_ENGAGED) == 5 && info().updates == updates,
          "the update runs alone again, with nothing hooked");

    // --- a build that honours the clutch float scores the other way ----------------------
    auto honest = reinterpret_cast<UpdateFn>(honestFn);
    check(attachAt(honestFn, kPrologue, 8, why, sizeof why),
          "the hook moves to a build that leaves our fields alone");
    aim(reinterpret_cast<uintptr_t>(&g_car));
    o.torque = 0.75f;
    issue(o, true);
    tick();
    honest(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
    check(i32(g_car.obj, game::F_ENGAGED) == 3, "the pin works there too");
    check(std::fabs(info().endClutch - 0.75f) < 0.001f,
          "and the grip we asked for is what the update was run on");
    // An order that was not held is lifted off the box on the way out, every field of it included. The
    // clutch target used to be the one that stayed behind - a grip the game kept being told about after
    // the plugin had stopped asking, which is a control left stuck on the box rather than in the menu.
    check(std::fabs(g_car.target() - 0.75f) > 0.001f && g_car.target() == 1.0f &&
              g_car.state() == game::kDriveAll,
          "and a released order takes its clutch target back out of the box with it");
    check(info().clutchKept == 1 && info().clutchOverruled == 1,
          "so the analog path reports as ours to use, not the game's");
    check(latest(r, snap) && std::fabs(snap.throttle - 0.5f) < 0.001f && snap.engineRad == 180.0f,
          "and the snapshot follows the new build");

    // A binary order never claims the analog field, so it moves neither counter.
    Order b;
    b.mode = Mode::kBinary;
    b.low = 0;
    b.high = 1;
    b.wanted = -1;
    b.torque = 0.2f;
    issue(b, true);
    tick();
    honest(&g_car, 0.0f, 80.0f, 600.0f, 90.0f);
    check(info().clutchKept == 1 && info().clutchOverruled == 1,
          "a clutchless order is not judged on the analog field");
    check(i32(g_car.obj, game::F_DRIVE_STATE) == game::kDriveAll, "and is taken back out");

    detachAt();
    check(std::memcmp(reinterpret_cast<const void*>(honestFn), kPrologue, 8) == 0,
          "and the second build is clean when the plugin comes out");

    // --- a build that works its own clutch out during the update -----------------------
    // The failure a driver feels as "I held the pedal and the car just kept pulling": the update ends
    // by deciding its own torque path, so the flag LSW wrote on the way in never reaches the wheels.
    // A gate taken back out on the way out would leave nothing at all, which is why the held box is
    // left with it, and why the pair of counters below is the answer rather than an argument.
    const uintptr_t reassertFn = makeUpdateFn(true, true);
    check(reassertFn != 0, "a third gearbox build was assembled");
    check(attachAt(reassertFn, kPrologue, 8, why, sizeof why),
          "the hook moves onto a build that reasserts its own drive state");
    auto reassert = reinterpret_cast<UpdateFn>(reassertFn);
    g_car.build(7, 0, 1, kRoad);
    aim(reinterpret_cast<uintptr_t>(&g_car));
    // --- a held pin lets a press go, and lets it go back ---------------------
    // While the box is held, nothing at the end of an update hands the game its own fields back - that is
    // the whole point of the hold. So a press LSW stops asking for has to be lifted on purpose, and only
    // the field that was pressed: a release that took the gear limits with it would unpin the shift the
    // hold exists to make, and a press left down is the game being told the drivetrain is open forever.
    holdLimits(true);
    const int presses0 = info().presses, lifts0 = info().lifts;
    aim(reinterpret_cast<uintptr_t>(&g_car));
    Order pin;
    pin.mode = Mode::kBinary;  // a gate that never claims the clutch float, so only a lift can move it
    pin.low = pin.high = 2;
    pin.wanted = 2;
    pin.torque = 1.0f;
    pin.clutchTarget = -1.0f;
    issue(pin, true);
    tick();
    reassert(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
    check(g_car.target() == 1.0f, "a held order that presses nothing leaves the box's own clutch alone");
    check(info().presses == presses0 && info().lifts == lifts0, "and neither counter moves");
    pin.clutchTarget = 0.0f;
    issue(pin, true);
    tick();
    reassert(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
    check(g_car.target() == 0.0f, "an order that presses the game's clutch reaches the box through the hook");
    check(info().presses - presses0 == 1 && info().lifts == lifts0, "and is counted as a press");
    tick();
    reassert(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
    check(info().presses - presses0 == 1,
          "and a press the standing rung holds over the next update is still one press");
    pin.clutchTarget = -1.0f;
    issue(pin, true);
    tick();
    reassert(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
    check(g_car.target() == 1.0f, "the frame it stops asking, the press comes back out on its own");
    check(info().lifts - lifts0 == 1, "and the lift is counted against the press");
    check(g_car.low() == 2 && g_car.high() == 2 && g_car.wanted() == 2,
          "with the pin itself still holding the gear it was given");  // 5

    // The limiter, which is the field a hold must not own. The game works it out from speed, and a pin that
    // clamped it to itself every frame is a car held at second gear for the rest of the ride - what a driver
    // reports as the mod working on a motorcycle and not on cars. So the box keeps its own ceiling while the
    // pin lasts, and only a limiter that sits *under* the pin is moved.
    Order held;  // the default mode: this is about one integer field, not about the torque gate
    held.low = held.high = 2;
    held.wanted = 2;
    held.limitGear = 2;
    putI32(g_car.obj, game::F_LIMIT_GEAR, 6);
    issue(held, true);
    tick();
    reassert(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
    check(g_car.limit() == 6, "a held pin does not clamp the limiter to the gear it is holding");
    check(info().entryLimit == 6 && info().endLimit == 6,
          "and the bridge saw the box's own ceiling and left the number it found there");
    tick();
    reassert(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
    tick();
    reassert(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
    check(g_car.limit() == 6, "and the box is still allowed up there updates later");
    check(g_car.low() == 2 && g_car.high() == 2, "with the gear pin still in place under it");
    held.low = held.high = held.wanted = held.limitGear = 4;
    issue(held, true);
    tick();
    reassert(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
    check(g_car.limit() == 6, "and moving the pin up towards the ceiling does not push the ceiling down");
    putI32(g_car.obj, game::F_LIMIT_GEAR, 1);
    issue(held, true);
    tick();
    reassert(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
    check(g_car.limit() == 4, "a box clamped under the pin is opened to it, which is what the write is for");
    check(info().entryLimit == 1 && info().endLimit == 4,
          "and the log can tell that apart from a ceiling the game had already raised");
    tick();
    reassert(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
    check(g_car.limit() == 4, "and it stays open while the pin needs it, rather than being closed again");
    putI32(g_car.obj, game::F_LIMIT_GEAR, 2);
    issue(held, true);
    tick();
    reassert(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
    check(g_car.limit() == 4, "the game putting a lower ceiling back is answered by opening it again");

    // And the same press, ended by letting go of the box rather than by stopping asking for it: the pin
    // being dropped is the last chance the field gets, because nothing after it is aimed at this gearbox.
    pin.clutchTarget = 0.0f;
    issue(pin, true);
    tick();
    reassert(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
    check(g_car.target() == 0.0f, "the box is standing pressed as the hold is dropped");
    holdLimits(false);
    check(g_car.target() == 1.0f && g_car.low() == 0 && g_car.high() == 6,
          "and letting go takes the press back with the gears and the gate");  // 2
    holdLimits(true);  // what follows is the hold's own test, so it goes back on

    // A press belongs to the box it was made in. Re-aiming has to forget it: writing a release into a
    // gearbox that was never pressed is a field moved for nothing, and a lift counted against a press that
    // was never made in it - which is the number the log shows a driver afterwards.
    gbx::putF32(g_other.obj, game::F_CLUTCH_TARGET, 0.5f);
    aim(reinterpret_cast<uintptr_t>(&g_other));
    pin.clutchTarget = -1.0f;
    issue(pin, true);
    tick();
    reassert(&g_other, 0.5f, 80.0f, 600.0f, 180.0f);
    check(std::fabs(g_other.target() - 0.5f) < 0.001f,
          "a second box keeps the clutch number the game left in it");
    check(info().lifts - lifts0 == 1, "and is not credited with lifting the first one's press");
    aim(reinterpret_cast<uintptr_t>(&g_car));

    // Aiming is not reading. What the box was left holding belongs to the aim that ended, and acting on it is
    // what a ride does a frame before the game answers: the gear it orders is the one the car was in when LSW
    // stopped watching it, which on a bike that changed behind the plugin's back is a gear that is gone.
    {
        gbx::Readings goneR;
        sim::Snapshot goneSnap;
        check(!latest(goneR, goneSnap),
              "and a box pointed at again is not read until one of its updates has gone through");  // §12
    }

    const int keptBefore = info().gateKept, foughtBefore = info().gateFought;

    Order cut;
    cut.mode = Mode::kBinary;
    cut.low = cut.high = 2;
    cut.wanted = 2;
    cut.torque = 0.1f;  // the pedal on the floor
    issue(cut, true);
    tick();
    reassert(&g_car, 0.9f, 80.0f, 600.0f, 300.0f);
    check(i32(g_car.obj, game::F_DRIVE_STATE) == game::kDriveAllOrNone,
          "the box leaves the update holding LSW's gate, not the one the game worked out");
    check(g_car.obj[game::F_NO_TORQUE] == 1, "and the wheels are owed nothing by it");
    check(info().gateFought - foughtBefore == 1 && info().gateKept - keptBefore == 0,
          "and the bridge recorded the game overwriting it during the update");

    // The next update begins from the game's own numbers, so what it does with its clutch stays its
    // business, and the snapshot the script thread reads is not LSW's own leftover.
    tick();
    reassert(&g_car, 0.9f, 80.0f, 600.0f, 300.0f);
    Readings r2;
    sim::Snapshot snap2;
    check(latest(r2, snap2) && r2.driveState == game::kDriveAll,
          "an update starts with the game's own drive state back in the box");
    check(i32(g_car.obj, game::F_DRIVE_STATE) == game::kDriveAllOrNone,
          "and ends with LSW's, which is the window the wheels are driven from");
    check(info().gateFought - foughtBefore == 2, "counted again, because a build does it every time");
    check(g_car.wanted() == 2 && g_car.high() == 2, "the gears are still pinned through it");


    // Letting go of the box hands the game its torque path back, not only its limits.
    holdLimits(false);
    check(i32(g_car.obj, game::F_DRIVE_STATE) == game::kDriveAll &&
              g_car.obj[game::F_NO_TORQUE] == 0 && g_car.high() == 6,
          "releasing the hold gives the gate and the gears back together");
    check(info().restores > 0, "and counts the box as given back");
    check(g_car.limit() == 6, "and the ceiling the hold opened goes back with the rest");  // 2

    // The box's own countdown field, read two ways. A number the game left standing is a change LSW has to
    // stand back from, and a number LSW wrote that the box has not taken is not one it is running. This build
    // never writes the field, so whatever is in it came from outside: poking it is the only way to show the
    // difference, and getting it the wrong way round is what cost a ride a whole patience after its box went
    // quiet, because the order LSW was still waiting on looked like the shift it was waiting for. It is read
    // here without a hold to check the transient-order path separately from preserved held countdowns.
    {
        gbx::putF32(g_car.obj, game::F_SHIFT_TIMER, 0.33f);
        Order mid;
        mid.mode = Mode::kBinary;
        mid.low = mid.high = 2;
        mid.wanted = 2;
        mid.torque = 0.1f;
        issue(mid, true);
        tick();
        reassert(&g_car, 0.9f, 80.0f, 600.0f, 300.0f);
        Readings r3;
        sim::Snapshot snap3;
        check(latest(r3, snap3) && snap3.shifting,
              "a countdown the game is running reads as a change in progress");
        gbx::putF32(g_car.obj, game::F_SHIFT_TIMER, 0.0f);  // it ran out

        Order kick;
        kick.mode = Mode::kBinary;
        kick.low = kick.high = 2;
        kick.wanted = 2;
        kick.torque = 0.1f;
        kick.shiftTimer = 0.5f;  // a start LSW asked for that this build leaves in the field
        issue(kick, true);
        tick();
        reassert(&g_car, 0.9f, 80.0f, 600.0f, 300.0f);
        Readings r4;
        sim::Snapshot snap4;
        check(latest(r4, snap4) && !snap4.shifting,
              "and an unconsumed countdown LSW wrote is not a change the box is running");
        gbx::putF32(g_car.obj, game::F_SHIFT_TIMER, 0.0f);
        holdLimits(true);
        issue(kick, true);
        for (int step = 0; step < 8; ++step)
            reassert(&g_car, 0.9f, 80.0f, 600.0f, 300.0f);
        check(latest(r4, snap4) && !snap4.shifting && g_car.timer() == 0.5f,
              "a held but unconsumed kick is not misreported as game progress on later ticks");
        kick.shiftTimer = -1.0f;
        issue(kick, true);
        reassert(&g_car, 0.9f, 80.0f, 600.0f, 300.0f);
        check(latest(r4, snap4) && !snap4.shifting,
              "the unconsumed kick remains distinguishable after its pulse ends");
        kick.shiftTimer = 0.0f;
        issue(kick, true);
        reassert(&g_car, 0.9f, 80.0f, 600.0f, 300.0f);
        check(g_car.timer() == 0.0f, "an end-countdown question can cancel an unconsumed kick");
        kick.shiftTimer = 0.12f;
        issue(kick, true);
        reassert(&g_car, 0.9f, 80.0f, 600.0f, 300.0f);
        check(std::fabs(g_car.timer() - 0.12f) < 0.001f,
              "a new question rearms the timer even with the same wanted gear");
        holdLimits(false);
        check(g_car.timer() == 0.0f, "releasing an unconsumed kick restores the original timer");
    }
    detachAt();
    check(std::memcmp(reinterpret_cast<const void*>(reassertFn), kPrologue, 8) == 0,
          "and the third build is clean when the plugin comes out");

    {
        const uintptr_t countdownFn = makeCountdownFn();
        check(countdownFn != 0, "a multi-update countdown gearbox was built");
        if (!countdownFn) return 1;
        auto countdown = reinterpret_cast<UpdateFn>(countdownFn);
        g_car.build(6, -1, 0, kBike);
        putI32(g_car.obj, game::F_ENGAGED, 0);
        putI32(g_car.obj, game::F_WANTED, 0);
        check(attachAt(countdownFn, kPrologue, 8, why, sizeof why),
              "the real detour hooks the multi-update countdown");
        aim(reinterpret_cast<uintptr_t>(&g_car));
        holdLimits(true);
        Order moving;
        moving.mode = Mode::kBinary;
        moving.low = 0;
        moving.high = moving.wanted = 1;
        moving.shiftTimer = 0.12f;
        issue(moving, true);
        countdown(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
        const float firstTick = g_car.timer();
        check(g_car.engaged() == 0 && firstTick > 0.0f && firstTick < 0.12f,
              "the first physics tick starts but does not complete the change");
        moving.shiftTimer = -1.0f;
        issue(moving, true);
        countdown(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
        check(g_car.timer() > 0.0f && g_car.timer() < firstTick,
              "a held pin preserves countdown progress instead of restoring the ride-start timer");
        for (int step = 0; step < 18; ++step)
            countdown(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
        Readings counted;
        sim::Snapshot countedSnap;
        check(g_car.engaged() == 1 && g_car.timer() == 0.0f,
              "the game meshes the requested motorcycle gear after multiple physics updates");
        check(latest(counted, countedSnap) && countedSnap.engaged == 1 && !countedSnap.shifting,
              "the completed change reaches the script snapshot as settled");
        moving.high = moving.wanted = 2;
        moving.shiftTimer = 0.12f;
        moving.clutchTarget = 0.0f;
        issue(moving, true);
        countdown(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
        const float pulseTick = g_car.timer();
        issue(moving, true);
        countdown(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
        check(g_car.timer() < pulseTick,
              "republishing the same kick cannot restart it on each physics tick");
        for (int step = 0; step < 20; ++step)
            countdown(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
        check(g_car.engaged() == 2 && g_car.timer() == 0.0f,
              "a continuous kick order finishes without starting another countdown");
        moving.shiftTimer = -1.0f;
        moving.clutchTarget = -1.0f;
        moving.low = moving.high = moving.wanted = 2;
        issue(moving, true);
        countdown(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
        check(g_car.target() == 1.0f && g_car.noTorque() == 0 && g_car.low() == 2 && g_car.high() == 2,
              "completion releases the commanded clutch and keeps the settled gear pinned");
        holdLimits(false);
        check(g_car.timer() == 0.0f && g_car.target() == 1.0f && g_car.low() == 0 && g_car.high() == 5,
              "manual release restores the original timer, target and limits");
        holdLimits(true);
        moving.low = 2;
        moving.high = moving.wanted = 3;
        moving.shiftTimer = 0.12f;
        moving.clutchTarget = 0.0f;
        issue(moving, true);
        countdown(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
        check(g_car.timer() > 0.0f && g_car.engaged() == 2 && g_car.target() == 0.0f,
              "an interrupted shift still has a live timer and commanded press");
        holdLimits(false);
        check(g_car.timer() == 0.0f && g_car.target() == 1.0f && g_car.high() == 5,
              "manual off during a countdown cancels both timer and commanded press");

        aim(0);
        g_car.build(6, -1, 0, kBike);
        putI32(g_car.obj, game::F_ENGAGED, 0);
        putI32(g_car.obj, game::F_WANTED, 0);
        putF32(g_car.obj, game::F_SHIFT_TIMER, 0.1f);
        aim(reinterpret_cast<uintptr_t>(&g_car));
        holdLimits(true);
        moving.low = 0;
        moving.high = moving.wanted = 1;
        issue(moving, true);
        for (int step = 0; step < 20; ++step)
            countdown(&g_car, 0.5f, 80.0f, 600.0f, 180.0f);
        check(g_car.engaged() == 1 && g_car.timer() == 0.0f,
              "a game-started countdown also progresses under a held pin");
        aim(0);
        check(std::fabs(g_car.timer() - 0.1f) < 0.001f && g_car.high() == 5,
              "changing aim gives back the original nonzero timer as well as the limits");
        detachAt();
        check(std::memcmp(reinterpret_cast<const void*>(countdownFn), kPrologue, 8) == 0,
              "the countdown fixture is clean after detachment");
    }

    // --- asking the box the one question it answers ---------------------------------------------
    // A whole live ride settled this much: not one order meshed while it merely fit inside the range the
    // box was given, and every change that did arrive on screen was the game's own controller reaching its
    // own choice through a window LSW had left open. The gearbox that works answers a different question -
    // both limits closed on the gear for the length of one update, its own range handed back at the
    // return - and the rig models that habit, so the old span fails and the new ask passes on the same
    // memory. Everything the bridge does with the transient bit is proved here, field by field.
    const uintptr_t closedFn = makeUpdateFn(true, false, false, false, false, false, true);
    check(closedFn != 0, "a gearbox that meshes only a closed window was assembled");
    if (!closedFn) return 1;
    auto closed = reinterpret_cast<UpdateFn>(closedFn);
    g_car.build(7, 0, 1, kRoad);
    aim(0);
    char whyClosed[160] = "";
    check(attachAt(closedFn, kPrologue, 8, whyClosed, sizeof whyClosed), "and the hook moves onto it");
    aim(reinterpret_cast<uintptr_t>(&g_car));
    holdLimits(true);

    Order span;
    span.mode = Mode::kNone;
    span.low = 1;
    span.high = span.wanted = 2;
    issue(span, true);
    closed(&g_car, 0.7f, 80.0f, 600.0f, 240.0f);
    closed(&g_car, 0.7f, 80.0f, 600.0f, 240.0f);
    check(g_car.engaged() == 1 && g_car.wanted() == 2,
          "an order that merely fits inside an open window is recorded and nothing more");

    Order ask;
    ask.mode = Mode::kNone;
    ask.low = ask.high = ask.wanted = 2;
    ask.askPin = true;
    putF32(g_car.obj, game::F_SHIFT_TIMER, 0.25f);  // a countdown that must outlive the handback
    issue(ask, true);
    closed(&g_car, 0.7f, 80.0f, 600.0f, 240.0f);
    check(g_car.engaged() == 2, "the same gear with both limits closed on it moves the box");
    check(g_car.low() == 0 && g_car.high() == 6,
          "and the window is gone the moment the update returns - the box is never left closed on a gear it is not in");
    check(g_car.wanted() == 2,
          "but the gear it was told to head for stays written: a change the clamp starts is finished between updates");
    check(std::fabs(g_car.timer() - 0.25f) < 0.0001f,
          "and the box's own countdown is left where the game had it, not handed back with the limits");
    const unsigned long long pinned = info().pinKept + info().pinFought;
    closed(&g_car, 0.7f, 80.0f, 600.0f, 240.0f);
    closed(&g_car, 0.7f, 80.0f, 600.0f, 240.0f);
    check(info().pinKept + info().pinFought == pinned,
          "and from there on an ask is never judged as a pin the game kept or fought");

    // The range handed back is the one the box actually holds. A mission cap or the game's own limiter can
    // move it between updates even while LSW is pinning, and restoring a number from the start of the ride
    // would overwrite that move every frame.
    putI32(g_car.obj, game::F_LOWEST, 1);
    putI32(g_car.obj, game::F_HIGHEST, 4);
    closed(&g_car, 0.7f, 80.0f, 600.0f, 240.0f);
    check(g_car.low() == 1 && g_car.high() == 4,
          "and the range back at the return is where the game got to, not where the hold began");

    holdLimits(false);
    check(g_car.low() == 1 && g_car.high() == 4 && g_car.wanted() == 2 && g_car.engaged() == 2,
          "and releasing the hold hands over where the asking got to, not where the ride started");
    aim(0);
    detachAt();
    check(std::memcmp(reinterpret_cast<const void*>(closedFn), kPrologue, 8) == 0,
          "the transient fixture is clean after detachment");

    // --- a busy street, and the boxes one frame has room for -----------------------------------------
    // Getting into a car used to leave the driver with a dead switch for half a minute, and this is the
    // mechanism: the ring was read newest-first, a dozen distinct gearboxes at a time, and the cursor
    // jumped to the end. On a street where the player's box updates early in the physics step, it was
    // never once among the twelve - so the finder never heard of it, and could not name it.
    FakeGbx crowd[24];
    for (int i = 0; i < 24; ++i) crowd[i].build(6, 0, 1, kRoad);
    aim(0);
    char whyBusy[160] = "";
    check(attachAt(fn, kPrologue, 8, whyBusy, sizeof whyBusy), "the update is hooked again, aimed at nothing");

    // Whatever the earlier blocks left on the ring is read out first, so what follows is one street's
    // worth of updates and nothing else.
    Sighting batch[8];
    int got = 0;
    unsigned long long cur = 0;
    for (int pass = 0; pass < 200; ++pass) {
        cur = drainSights(cur, batch, 8, &got);
        if (got == 0) break;
    }
    check(got == 0, "and the ring is dry before the street fills it");

    update(&g_car, 0.9f, 80.0f, 600.0f, 300.0f);  // the player's own, first through the step, as it is in the game
    for (int i = 0; i < 24; ++i) update(&crowd[i], 0.4f, 70.0f, 560.0f, 200.0f);

    cur = drainSights(cur, batch, 8, &got);
    check(got == 8, "a frame with room for eight reads eight of the twenty-five");
    check(batch[0].gbx == reinterpret_cast<uintptr_t>(&g_car) && batch[0].throttle == 0.9f,
          "and it starts where the updates started, not at the end of them");

    // Drained to the end, every box on the street has to turn up. Reading the newest ones and forgetting
    // the rest is what left a driver waiting for the traffic to thin out.
    bool seenCar = false;
    int distinct = 8;  // the first pass's eight
    unsigned long long prev = cur;
    for (int pass = 0; pass < 8; ++pass) {
        cur = drainSights(cur, batch, 8, &got);
        if (cur < prev) break;  // a cursor that went backwards would read the same boxes forever
        prev = cur;
        for (int i = 0; i < got; ++i) {
            if (batch[i].gbx == reinterpret_cast<uintptr_t>(&g_car)) seenCar = true;
            ++distinct;
        }
        if (got == 0) break;
    }
    check(distinct == 25, "keeping the ring empty reaches all twenty-five, not the dozen nearest the end");
    check(!seenCar, "and a box already reported is not reported twice");
    cur = drainSights(cur, batch, 8, &got);
    check(got == 0, "with the ring drained there is nothing left to hand over");

    // A hook that came out and went back in numbers its updates from one again. A cursor from the previous
    // session is ahead of everything there is, and a drain that believed it would find nothing, forever.
    uninstall();
    char whyAgain[160] = "";
    check(attachAt(fn, kPrologue, 8, whyAgain, sizeof whyAgain), "the hook goes back in, counting from one");
    update(&g_other, 0.35f, 70.0f, 550.0f, 110.0f);
    const unsigned long long stuck = drainSights(cur + 900000, batch, 8, &got);
    check(got == 1 && batch[0].gbx == reinterpret_cast<uintptr_t>(&g_other),
          "an old cursor does not strand the search");
    check(stuck < cur + 900000, "and the cursor comes back down to where the updates actually are");
    detachAt();

    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}

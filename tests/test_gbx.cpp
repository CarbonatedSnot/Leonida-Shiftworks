// Unit tests for the gearbox access layer (reads, orders, save/restore) and for the
// finder that decides which gearbox is the player's car.
//
//   cl /std:c++17 /EHsc /W4 /Fe:build/test_gbx.exe tests/test_gbx.cpp src/lsw_gbx.cpp src/lsw_find.cpp
#include <cstdio>
#include <cstring>

#include "../src/lsw_find.h"
#include "../src/lsw_game.h"
#include "../src/lsw_gbx.h"

namespace {

using namespace lsw;
using namespace lsw::gbx;
using namespace lsw::find;

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "[ok]  " : "[FAIL]", what);
    if (!ok) ++g_failures;
}

// A stand-in for the game's gearbox object: the same offsets, plain memory.
struct Mock {
    uint8_t obj[kObjectBytes] = {0};
    float ratios[sim::kMaxGears] = {0};
    uintptr_t handling = 0;
    int gearCount = 0;

    void build(int indices, int rev, int fst, const float* table) {
        std::memset(obj, 0, sizeof(obj));
        gearCount = indices;
        for (int i = 0; i < indices; ++i) ratios[i] = table[i];
        handling = reinterpret_cast<uintptr_t>(this);
        std::memcpy(obj + game::F_HANDLING, &handling, sizeof(handling));
        const uintptr_t rt = reinterpret_cast<uintptr_t>(ratios);
        std::memcpy(obj + game::F_RATIOS, &rt, sizeof(rt));
        putI32(obj, game::F_GEAR_COUNT, indices);
        putI32(obj, game::F_REVERSE, rev);
        putI32(obj, game::F_FIRST, fst);
        putI32(obj, game::F_HIGHEST, indices - 1);
        putI32(obj, game::F_LOWEST, rev >= 0 ? rev : fst);
        putI32(obj, game::F_LIMIT_GEAR, indices - 1);
        putF32(obj, game::F_CLUTCH_NOW, 1.0f);
        putI32(obj, game::F_DRIVE_STATE, game::kDriveAll);
    }
    void inGear(int g) {
        putI32(obj, game::F_ENGAGED, g);
        putI32(obj, game::F_WANTED, g);
    }
};

const float kRoad[7] = {-3.2f, 3.6f, 2.4f, 1.8f, 1.4f, 1.1f, 0.9f};
const float kSport[6] = {-3.1f, 4.0f, 2.6f, 1.9f, 1.4f, 1.0f};

}  // namespace

int main() {
    std::printf("lsw_gbx\n");

    // --- reading -----------------------------------------------------------------
    {
        Mock m;
        m.build(7, 0, 1, kRoad);
        const Readings r = read(m.obj, true);
        check(r.valid && plausible(r), "a road car's gearbox reads as a gearbox");
        check(r.gearCount == 7 && r.first == 1 && r.reverse == 0, "with its gear indices");
        check(r.ratioCount == 7 && r.ratio[1] > 3.5f && r.ratio[1] < 3.7f, "and the ratio table");
        check(r.ratio[0] < 0, "reverse keeps its sign");
        check(r.self == reinterpret_cast<uintptr_t>(m.obj), "and says which object it came from");

        uint8_t junk[kObjectBytes] = {0};
        check(!plausible(read(junk, false)), "a block of nothing is not a gearbox");

        m.inGear(9);  // past the last index: impossible for a real box
        check(!plausible(read(m.obj, false)), "and a gearbox reporting nonsense is refused");
    }

    // --- the order, and putting it back ---------------------------------------------
    {
        Mock m;
        m.build(7, 0, 1, kRoad);
        m.inGear(4);
        putF32(m.obj, game::F_SHIFT_TIMER, 0.35f);

        Saved was;
        save(m.obj, was);
        Order o;
        o.mode = Mode::kAnalog;
        o.low = o.high = o.wanted = 3;
        o.torque = 0.42f;
        // The three fields a box needs besides its range before it will mesh a gear it was handed: its own
        // limiter out of the way, a shift countdown started, and its clutch pressed in the field the game
        // drives it from. All of them are put back by restore(), which is what save() is for.
        o.limitGear = 5;
        o.shiftTimer = 0.12f;
        o.clutchTarget = 0.0f;
        const int ownLimit = i32(m.obj, game::F_LIMIT_GEAR);
        const float ownTarget = f32(m.obj, game::F_CLUTCH_TARGET);
        apply(m.obj, o);

        check(i32(m.obj, game::F_LOWEST) == 3 && i32(m.obj, game::F_HIGHEST) == 3,
              "pinning holds one gear open");
        check(i32(m.obj, game::F_WANTED) == 3, "and asks the game to shift there");
        check(i32(m.obj, game::F_DRIVE_STATE) == game::kDriveScaled, "on the analog clutch state");
        check(f32(m.obj, game::F_CLUTCH_NOW) > 0.419f && f32(m.obj, game::F_CLUTCH_NOW) < 0.421f,
              "the clutch float carries the grip");
        check(f32(m.obj, game::F_SHIFT_TIMER) > 0.119f, "and a shift countdown can be started");
        check(i32(m.obj, game::F_LIMIT_GEAR) == 5, "and the box's own gear limiter opened to match the pin");
        check(f32(m.obj, game::F_CLUTCH_TARGET) == 0.0f,
              "an order that presses the clutch wins over the analog path's own number");
        check(f32(m.obj, game::F_CLUTCH_NOW) > 0.419f && f32(m.obj, game::F_CLUTCH_NOW) < 0.421f,
              "which is the game's idea of the clutch, not the torque the wheels are being given");
        check(i32(m.obj, game::F_ENGAGED) == 4 && i32(m.obj, game::F_GEAR_COUNT) == 7 &&
                  i32(m.obj, game::F_FIRST) == 1 && i32(m.obj, game::F_REVERSE) == 0,
              "nothing the driver did not ask for moved");

        Order untouched;
        untouched.low = untouched.high = 0;
        putGears(m.obj, untouched);
        putGate(m.obj, untouched);
        check(f32(m.obj, game::F_SHIFT_TIMER) > 0.119f && i32(m.obj, game::F_LIMIT_GEAR) == 5 &&
                  f32(m.obj, game::F_CLUTCH_TARGET) == 0.0f,
              "an order that asks for none of the three leaves them where they were");

        restore(m.obj, was);
        check(i32(m.obj, game::F_LIMIT_GEAR) == ownLimit &&
                  f32(m.obj, game::F_SHIFT_TIMER) == 0.35f &&
                  f32(m.obj, game::F_CLUTCH_TARGET) == ownTarget,
              "and giving the box back returns the limiter, the countdown and the clutch it came with");
        check(i32(m.obj, game::F_LOWEST) == 0 && i32(m.obj, game::F_HIGHEST) == 6 &&
                  i32(m.obj, game::F_WANTED) == 4 &&
                  i32(m.obj, game::F_DRIVE_STATE) == game::kDriveAll &&
                  f32(m.obj, game::F_CLUTCH_NOW) == 1.0f,
              "and every one of it is put back when the update returns");
    }
    {
        Mock m;
        m.build(7, 0, 1, kRoad);
        m.inGear(2);
        Order o;
        o.mode = Mode::kNone;
        o.low = o.high = 2;
        apply(m.obj, o);
        check(i32(m.obj, game::F_DRIVE_STATE) == game::kDriveAll &&
                  f32(m.obj, game::F_CLUTCH_NOW) == 1.0f && m.obj[game::F_NO_TORQUE] == 0,
              "limits-only mode leaves the game's clutch alone");
        check(i32(m.obj, game::F_WANTED) == 2, "and invents no wanted gear of its own");
        o.wanted = -1;
        o.low = o.high = -1;
        const int32_t wasHigh = i32(m.obj, game::F_HIGHEST);
        const int32_t wasLow = i32(m.obj, game::F_LOWEST);
        apply(m.obj, o);
        check(i32(m.obj, game::F_HIGHEST) == wasHigh && i32(m.obj, game::F_LOWEST) == wasLow &&
                  i32(m.obj, game::F_WANTED) == 2,
              "an order with nothing in it changes nothing");
    }
    {
        Mock m;
        m.build(7, 0, 1, kRoad);
        Order o;
        o.mode = Mode::kBinary;
        o.torque = 0.7f;
        apply(m.obj, o);
        check(i32(m.obj, game::F_DRIVE_STATE) == game::kDriveAllOrNone &&
                  m.obj[game::F_NO_TORQUE] == 0,
              "binary mode passes the drive while the pedal is out");
        o.torque = 0.2f;
        apply(m.obj, o);
        check(m.obj[game::F_NO_TORQUE] != 0, "and cuts it once the pedal is in");
    }
    {
        Mock m;
        m.build(7, 0, 1, kRoad);
        Order o;
        o.mode = Mode::kCut;
        o.torque = 1.0f;
        apply(m.obj, o);
        check(i32(m.obj, game::F_DRIVE_STATE) == game::kDriveNone,
              "cut mode is the game's own no-torque state");
        check(i32(m.obj, game::F_LOWEST) == 0 && i32(m.obj, game::F_HIGHEST) == 6,
              "and pins nothing");
    }
    {
        Mock m;
        m.build(7, 0, 1, kRoad);
        Order o;
        o.mode = Mode::kAnalog;
        o.torque = 2.0f;
        apply(m.obj, o);
        check(f32(m.obj, game::F_CLUTCH_NOW) == 1.0f, "grip past full is clamped");
        o.torque = -1.0f;
        apply(m.obj, o);
        check(f32(m.obj, game::F_CLUTCH_NOW) == 0.0f, "and grip below nothing");
    }

    // --- into the model's shape -----------------------------------------------------
    {
        Mock m;
        m.build(7, 0, 1, kRoad);
        const Readings r = read(m.obj, true);
        const sim::Gears g = toGears(r, 8);
        check(g.count == 7 && g.first == 1 && g.reverse == 0 && g.top == 6 && g.fromGame,
              "the model gets the seven gears the car has");
        check(toGears(r, 4).top == 4, "a profile can cap them");
        Readings bare = r;
        bare.ratioCount = 0;
        const sim::Gears guess = toGears(bare, 8);
        check(!guess.fromGame && guess.ratio[3] == 0.0f,
              "without a table the model is told the ratios are not the game's");

        char text[256];
        const int n = describe(r, text, sizeof(text));
        check(n > 0 && std::strstr(text, "7 gears") != nullptr &&
                  std::strstr(text, "-3.20..0.90") != nullptr,
              "and the box can be described to the driver");
    }
    {
        Mock tank;
        const float single[1] = {1.0f};
        tank.build(1, -1, 0, single);
        const Readings r = read(tank.obj, true);
        check(plausible(r), "a single-speed box is still a gearbox");
        check(toGears(r, 8).top == 0, "with nothing above first to shift to");
    }

    // --- finding the player's car -----------------------------------------------------
    {
        // The driver's own car: its pedal is the one being pressed, its revs follow us.
        Mock mine, other;
        mine.build(7, 0, 1, kRoad);
        other.build(6, 0, 1, kSport);
        Finder f;
        const float k = 3.2f;
        int gear = 1, ogear = 1;
        float speed = 6.0f, clock = 0.0f;
        for (int step = 0; step < 40; ++step) {
            clock += 0.05f;
            speed += 0.6f;
            if (speed > gear * 11.0f && gear < 5) ++gear;
            mine.inGear(gear);
            // The driver is on the throttle and lifts off every fifth frame.
            const float demand = step % 5 == 4 ? 0.0f : 0.9f;
            const Readings rm = read(mine.obj, true);
            Sight a;
            a.gbx = 0x1000;
            a.g = &rm;
            a.throttle = demand;
            a.speed = speed;
            a.demand = demand;
            a.engineRad = k * speed * rm.ratio[gear];
            a.clock = clock;
            f.add(a);

            // The stranger beside us: its own speed, its own shifts, no pedal from us.
            if (step % 9 == 8 && ogear < 4) ++ogear;
            other.inGear(ogear);
            const float itsSpeed = 0.4f * speed + 2.0f;
            const Readings ro = read(other.obj, true);
            Sight b;
            b.gbx = 0x2000;
            b.g = &ro;
            b.throttle = 0.15f;
            b.speed = speed;  // the finder only ever knows the player's speed
            b.demand = demand;
            b.engineRad = 2.4f * itsSpeed * ro.ratio[ogear];
            b.clock = clock;
            f.add(b);
        }
        f.prune(clock);
        check(f.counted() == 2, "both gearboxes are on the list");
        check(f.decide() == 0x1000, "the one whose pedal is ours is chosen");

        Evidence list[8];
        const int n = f.rank(list, 8);
        check(n == 2 && list[0].gbx == 0x1000 && list[1].gbx == 0x2000,
              "and it is first in the evidence");
        check(list[0].pedalProven && list[0].kSpread < 0.02f, "its numbers are tight");
        check(list[1].throttleError > 0.3f, "the stranger never answers to the pedal");
        check(list[0].score - list[1].score > kNeedMargin, "by a clear margin");
    }
    {
        // Two boxes that behave the same cannot be told apart, so nothing is written.
        Finder f;
        Mock a, b;
        a.build(7, 0, 1, kRoad);
        b.build(7, 0, 1, kRoad);
        const Readings ra = read(a.obj, true), rb = read(b.obj, true);
        for (int i = 0; i < 40; ++i) {
            const float speed = 8.0f + i * 0.5f;
            const float demand = i % 4 == 3 ? 0.0f : 0.8f;
            Sight s;
            s.g = &ra;
            s.gbx = 0xA000;
            s.speed = speed;
            s.throttle = demand;
            s.demand = demand;
            s.engineRad = 3.1f * speed * ra.ratio[2];
            s.clock = i * 0.05f;
            f.add(s);
            s.g = &rb;
            s.gbx = 0xB000;
            f.add(s);
        }
        check(f.decide() == 0, "a tie is refused");
        f.lock(0xB000);
        check(f.decide() == 0xB000, "until the driver names one");
        Evidence e;
        check(f.evidence(0xB000, e) && f.evidence(0xA000, e), "and both stay listed");
        check(!f.evidence(0x1234, e), "and an unknown one says so");
    }
    {
        // A pedal held flat is no evidence at all, even when the box agrees with it.
        Finder f;
        Mock m;
        m.build(7, 0, 1, kRoad);
        for (int i = 0; i < 40; ++i) {
            m.inGear(2);
            const Readings r = read(m.obj, true);
            Sight s;
            s.gbx = 0x4000;
            s.g = &r;
            s.speed = 10.0f + i * 0.3f;
            s.throttle = 0.8f;
            s.demand = 0.8f;  // never lifted
            s.engineRad = 3.2f * s.speed * r.ratio[2];
            s.clock = i * 0.05f;
            f.add(s);
        }
        Evidence e;
        check(f.evidence(0x4000, e) && !e.pedalProven && f.decide() == 0,
              "so the search goes on");
        char gate[160];
        slowGate(e, 0.0f, gate, sizeof gate);
        check(std::strstr(gate, "lift-off wider than") != nullptr,
              "and the waiting line can say the pedal is the measurement that has not been earned");
    }
    {
        // The waiting line used to print only a score, which says how far the search is from deciding and not
        // what it is waiting for. A driver watching one that never moves cannot tell "drive a little more"
        // from "this car will never prove its pedal", and the two need different answers.
        char gate[160];
        Evidence none;
        slowGate(none, 0.0f, gate, sizeof gate);
        check(std::strstr(gate, "nothing on the road") != nullptr,
              "with no candidate on the list there is nothing to measure");

        Evidence few;
        few.sights = 12;
        few.throttleSamples = 3;
        few.stale = false;
        slowGate(few, 0.0f, gate, sizeof gate);
        check(std::strstr(gate, "3 more pedal samples") != nullptr,
              "a pedal still being sampled says how many more samples it needs");

        Evidence lifted;
        lifted.sights = 40;
        lifted.throttleSamples = 12;
        lifted.demandSeen = 0.2f;
        lifted.stale = false;
        slowGate(lifted, 0.0f, gate, sizeof gate);
        check(std::strstr(gate, "lift-off wider than") != nullptr && std::strstr(gate, "0.20") != nullptr,
              "a pedal that has never been lifted off says how wide it has to go");

        Evidence wrong;
        wrong.sights = 40;
        wrong.throttleSamples = 12;
        wrong.pedalProven = true;
        wrong.demandSeen = 0.7f;
        wrong.throttleError = 0.4f;
        wrong.stale = false;
        slowGate(wrong, 0.0f, gate, sizeof gate);
        check(std::strstr(gate, "off by 0.40") != nullptr,
              "a pedal that disagrees with the driver says by how much");

        Evidence revs;
        revs = wrong;
        revs.throttleError = 0.08f;
        revs.score = 50.0f;
        slowGate(revs, 0.0f, gate, sizeof gate);
        check(std::strstr(gate, "10 more score") != nullptr &&
                  std::strstr(gate, "revs have not been measured") != nullptr,
              "a pedal that matches says what the score is short of and that the revs are unmeasured");

        Evidence tight;
        tight = revs;
        tight.kSamples = 9;
        tight.score = 55.0f;
        slowGate(tight, 0.0f, gate, sizeof gate);
        check(std::strstr(gate, "too spread") != nullptr,
              "and once the revs are in, it says what they are worth rather than that they are missing");

        Evidence quiet;
        quiet = tight;
        quiet.stale = true;
        slowGate(quiet, 0.0f, gate, sizeof gate);
        check(std::strstr(gate, "stopped answering") != nullptr,
              "and a box the game has stopped simulating is named as that, not as a score that is short");

        Evidence close;
        close = tight;
        close.score = 70.0f;
        slowGate(close, 55.0f, gate, sizeof gate);
        check(std::strstr(gate, "lead over the runner-up") != nullptr && std::strstr(gate, "only 15 clear") != nullptr,
              "and a score that is enough waits only on the margin, saying by how much it falls short");
    }
    {
        // Parked: a stopped car teaches nothing about a drivetrain.
        Finder f;
        Mock m;
        m.build(7, 0, 1, kRoad);
        const Readings r = read(m.obj, true);
        Sight s;
        s.gbx = 0x3000;
        s.g = &r;
        s.speed = 0.0f;
        s.throttle = 0.0f;
        s.demand = 0.0f;
        s.engineRad = 82.0f;
        s.clock = 1.0f;
        for (int i = 0; i < 20; ++i) {
            s.clock += 0.05f;
            f.add(s);
        }
        check(f.decide() == 0, "and a stationary search decides nothing");
    }
    {
        // Keyboard, before the control probe has an id for the accelerator: LSW cannot
        // read the demand, so it will not guess from revs alone.
        Finder f;
        Mock m;
        m.build(7, 0, 1, kRoad);
        Evidence list[4];
        for (int i = 0; i < 40; ++i) {
            const float speed = 6.0f + i * 0.7f;
            const int gear = 1 + (i / 8);
            m.inGear(gear);
            const Readings r = read(m.obj, true);
            Sight s;
            s.gbx = 0xC000;
            s.g = &r;
            s.speed = speed;
            s.demand = -1.0f;
            s.throttle = 0.7f;
            s.engineRad = 3.05f * speed * r.ratio[gear];
            s.clock = i * 0.05f;
            f.add(s);
        }
        check(f.rank(list, 4) == 1 && list[0].kSpread < 0.02f, "its revs do line up");
        check(f.decide() == 0, "but the mod asks the driver rather than guess");
        f.lock(0xC000);
        check(f.decide() == 0xC000, "and takes the answer");
    }
    {
        // A candidate that leaves the world stops being a candidate.
        Finder f;
        Mock m;
        m.build(7, 0, 1, kRoad);
        for (int i = 0; i < 30; ++i) {
            m.inGear(1);
            const Readings r = read(m.obj, true);
            Sight s;
            s.gbx = 0xD000;
            s.g = &r;
            s.speed = 10.0f + i;
            s.demand = i % 3 == 0 ? 0.0f : 0.6f;
            s.throttle = s.demand;
            s.engineRad = 3.2f * s.speed * r.ratio[1];
            s.clock = i * 0.1f;
            f.add(s);
        }
        check(f.decide() == 0xD000, "found");
        f.prune(100.0f);
        check(f.counted() == 0 && f.decide() == 0, "and forgotten when it stops being seen");
    }
    {
        Finder f;
        check(f.counted() == 0 && f.decide() == 0 && f.chosen() == 0,
              "an empty finder decides nothing");
        f.lock(0x9000);
        f.reset();
        check(f.chosen() == 0 && f.counted() == 0, "and a reset forgets the choice too");
    }

    {
        Finder f;
        Sight s;
        s.gbx = 0xE000;
        for (int i = 0; i < 600; ++i) {
            s.clock = i * 0.035f;
            s.demand = i % 20 < 10 ? 0.0f : 0.8f;
            s.throttle = 0.4f;
            f.add(s);
        }
        check(f.decide() == 0, "long mismatched history cannot claim a gearbox");
        for (int i = 600; i < 664; ++i) {
            s.clock = i * 0.035f;
            s.demand = i % 20 < 10 ? 0.0f : 0.8f;
            s.throttle = s.demand;
            f.add(s);
            Sight traffic = s;
            traffic.gbx = 0xE100;
            traffic.throttle = 0.4f;
            f.add(traffic);
        }
        Evidence e;
        check(f.evidence(s.gbx, e) && e.throttleSamples == 64 && e.throttleError < 0.001f,
              "old errors leave the bounded pedal window instead of delaying recovery for minutes");
        check(f.decide() == s.gbx, "fresh matching lift and reapply identifies the driver within 64 polls without revs");
        for (int i = 664; i < 728; ++i) {
            s.clock = i * 0.035f;
            s.demand = s.throttle = 0.8f;
            f.add(s);
        }
        check(f.evidence(s.gbx, e) && !e.pedalProven && f.decide() == 0,
              "old pedal travel cannot make a later constant throttle claim ownership");
        f.prune(s.clock + 3.1f, 10.0f);
        check(f.evidence(s.gbx, e) && e.throttleSamples == 0,
              "recent pedal samples also expire by time when the physics cadence slows");
    }
    {
        Finder f;
        Sight s;
        s.gbx = 0xE200;
        s.clock = 1.0f;
        s.demand = s.throttle = 0.0f;
        for (int i = 0; i < 10; ++i) f.add(s);
        s.clock = 1.035f;
        s.demand = s.throttle = 0.8f;
        for (int i = 0; i < 10; ++i) f.add(s);
        Evidence e;
        check(f.evidence(s.gbx, e) && e.throttleSamples == 2 && !e.pedalProven && f.decide() == 0,
              "multiple physics updates under two input polls cannot fake ten independent pedal samples");
        for (int i = 0; i < 16; ++i) {
            s.clock += 0.035f;
            s.demand = s.throttle = i % 4 < 2 ? 0.0f : 0.8f;
            f.add(s);
            s.gbx = 0xE300;
            f.add(s);
            s.gbx = 0xE200;
        }
        check(f.decide() == 0, "two equally matching recent pedal responses still refuse a traffic takeover");
        f.reset();
        check(f.counted() == 0 && f.decide() == 0, "vehicle reset discards every recent pedal window");
    }

    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}

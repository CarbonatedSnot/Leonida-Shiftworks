#include "lsw_gbx.h"

#include <cstdio>
#include <cstring>

namespace lsw::gbx {
using namespace lsw::game;

int32_t i32(const uint8_t* g, uint64_t off) {
    int32_t v;
    std::memcpy(&v, g + off, 4);
    return v;
}

float f32(const uint8_t* g, uint64_t off) {
    float v;
    std::memcpy(&v, g + off, 4);
    return v;
}

void putI32(uint8_t* g, uint64_t off, int32_t v) {
    std::memcpy(g + off, &v, 4);
}

void putF32(uint8_t* g, uint64_t off, float v) {
    std::memcpy(g + off, &v, 4);
}

void save(const uint8_t* g, Saved& out) {
    out.low = i32(g, F_LOWEST);
    out.high = i32(g, F_HIGHEST);
    out.wanted = i32(g, F_WANTED);
    out.state = i32(g, F_DRIVE_STATE);
    std::memcpy(&out.noTorque, g + F_NO_TORQUE, 1);
    out.clutch = f32(g, F_CLUTCH_NOW);
    out.limit = i32(g, F_LIMIT_GEAR);
    out.timer = f32(g, F_SHIFT_TIMER);
    out.clutchTarget = f32(g, F_CLUTCH_TARGET);
}

void putGears(uint8_t* g, const Order& o) {
    if (o.low >= 0) putI32(g, F_LOWEST, o.low);
    if (o.high >= 0) putI32(g, F_HIGHEST, o.high);
    if (o.wanted >= 0) putI32(g, F_WANTED, o.wanted);
    if (o.limitGear >= 0) putI32(g, F_LIMIT_GEAR, o.limitGear);
    if (o.shiftTimer >= 0.0f) putF32(g, F_SHIFT_TIMER, o.shiftTimer);
}

void putGate(uint8_t* g, const Order& o) {
    switch (o.mode) {
        case Mode::kAnalog: {
            // The path Manual-6 left unused: state 4 scales wheel torque by the clutch
            // float, so a half-raised pedal slips instead of cutting the drive.
            float t = o.torque < 0 ? 0 : (o.torque > 1 ? 1 : o.torque);
            putI32(g, F_DRIVE_STATE, kDriveScaled);
            putF32(g, F_CLUTCH_NOW, t);
            putF32(g, F_CLUTCH_TARGET, t);
            break;
        }
        case Mode::kBinary: {
            // The all-or-nothing gate: the drive is on or it is off. Whether the game honours it for
            // a whole update, rather than recomputing it inside the one, is what the bridge's
            // gateKept/gateFought pair is measured for.
            putI32(g, F_DRIVE_STATE, kDriveAllOrNone);
            const uint8_t cut = o.torque < 0.5f ? 1 : 0;
            std::memcpy(g + F_NO_TORQUE, &cut, 1);
            break;
        }
        case Mode::kCut:
            putI32(g, F_DRIVE_STATE, kDriveNone);
            break;
        case Mode::kNone:
        default:
            break;  // the gears are ours, the torque stays the game's
    }
    // After the switch, and deliberately ahead of the analog path's own number: an order that asks for the
    // clutch to be pressed means the game's commanded clutch, whatever is carrying the torque. State 4
    // scales the wheels off F_CLUTCH_NOW, so the drivetrain stays exactly as open as LSW thinks it is and
    // only the box's own idea of whether it is being disengaged changes.
    if (o.clutchTarget >= 0.0f) putF32(g, F_CLUTCH_TARGET, o.clutchTarget);
}

void apply(uint8_t* g, const Order& o) {
    putGears(g, o);
    putGate(g, o);
}

void restore(uint8_t* g, const Saved& was) {
    putI32(g, F_LOWEST, was.low);
    putI32(g, F_HIGHEST, was.high);
    putI32(g, F_WANTED, was.wanted);
    putI32(g, F_DRIVE_STATE, was.state);
    std::memcpy(g + F_NO_TORQUE, &was.noTorque, 1);
    putF32(g, F_CLUTCH_NOW, was.clutch);
    putI32(g, F_LIMIT_GEAR, was.limit);
    putF32(g, F_SHIFT_TIMER, was.timer);
    putF32(g, F_CLUTCH_TARGET, was.clutchTarget);
}

void putClutch(uint8_t* g, const Saved& was) {
    // The gears stay where the standing order left them: a hold is a hold, and the game's own gearbox
    // logic is meant to find the box inside the gear LSW is holding it in. A transient ask is the
    // exception and does not come through here - the bridge hands the box's own range back at the
    // update's return, which is the whole of how the ask works. The torque gate is not handed back at
    // the return either: the code that decides how much engine reaches the wheels runs after the update,
    // so a flag put back there is a clutch that never disengages. Whatever this leaves out,
    // releaseHold() gives the box its own numbers when the pin ends.
    putI32(g, F_DRIVE_STATE, was.state);
    std::memcpy(g + F_NO_TORQUE, &was.noTorque, 1);
    putF32(g, F_CLUTCH_NOW, was.clutch);
    // The countdown must survive between physics updates or the game can never complete a shift.
    putF32(g, F_CLUTCH_TARGET, was.clutchTarget);
    // The limiter is deliberately *not* handed back here. The game works it out from speed on every update,
    // so a number restored each frame is a ceiling frozen at whatever the car was doing when the pin began -
    // which is how a held box ended up riding at second gear. Leaving it alone lets the game raise it as it
    // likes and lets LSW's one widening survive for as long as it is needed; `releaseHold` gives the box its
    // own number back when the pin ends.
}

void putTarget(uint8_t* g, float value) {
    putF32(g, F_CLUTCH_TARGET, value);
}

Readings read(const uint8_t* g, bool withRatios) {
    Readings r;
    r.self = reinterpret_cast<uintptr_t>(g);
    std::memcpy(&r.handling, g + F_HANDLING, sizeof(r.handling));
    std::memcpy(&r.ratioTable, g + F_RATIOS, sizeof(r.ratioTable));
    r.gearCount = i32(g, F_GEAR_COUNT);
    r.engaged = i32(g, F_ENGAGED);
    r.wanted = i32(g, F_WANTED);
    r.highest = i32(g, F_HIGHEST);
    r.lowest = i32(g, F_LOWEST);
    r.limitGear = i32(g, F_LIMIT_GEAR);
    r.reverse = i32(g, F_REVERSE);
    r.first = i32(g, F_FIRST);
    r.driveState = i32(g, F_DRIVE_STATE);
    std::memcpy(&r.noTorque, g + F_NO_TORQUE, 1);
    r.clutchNow = f32(g, F_CLUTCH_NOW);
    r.clutchTarget = f32(g, F_CLUTCH_TARGET);
    r.shiftTimer = f32(g, F_SHIFT_TIMER);
    r.valid = true;

    if (withRatios && r.ratioTable != 0) {
        const float* table = reinterpret_cast<const float*>(r.ratioTable);
        for (int i = 0; i < sim::kMaxGears && i < r.gearCount; ++i) {
            r.ratio[i] = table[i];
            r.ratioCount = i + 1;
        }
    }
    return r;
}

bool plausible(const Readings& r) {
    if (!r.valid) return false;
    if (r.gearCount < 1 || r.gearCount > sim::kMaxGears) return false;
    if (r.first < 0 || r.first >= r.gearCount) return false;
    if (r.reverse >= r.gearCount) return false;
    if (r.engaged < 0 || r.engaged >= r.gearCount) return false;
    if (r.wanted < 0 || r.wanted >= r.gearCount) return false;
    if (r.lowest < 0 || r.highest >= r.gearCount || r.lowest > r.highest) return false;
    if (r.driveState < 0 || r.driveState > 4) return false;
    if (r.shiftTimer < -0.001f || r.shiftTimer > 5.0f) return false;
    if (r.clutchNow < -0.001f || r.clutchNow > 1.001f) return false;
    if (r.handling == 0) return false;
    return true;
}

sim::Gears toGears(const Readings& r, int gearLimit) {
    sim::Gears g;
    g.count = r.gearCount;
    g.first = r.first;
    g.reverse = r.reverse;
    g.top = r.gearCount - 1;
    if (g.reverse >= 0 && g.reverse == g.top) g.top = g.first;  // reverse only
    if (gearLimit > 0) {
        // A fallback profile may cap the gearbox the game reports; never below first.
        const int last = r.first + gearLimit - 1;
        if (g.top > last) g.top = last;
    }
    for (int i = 0; i < sim::kMaxGears && i < r.ratioCount; ++i) g.ratio[i] = r.ratio[i];
    g.fromGame = r.ratioCount > 0;
    if (!g.fromGame) {
        // No readable table: keep the gear count, let the model work from revs alone.
        for (int i = 0; i < sim::kMaxGears; ++i) g.ratio[i] = 0;
    }
    return g;
}

int describe(const Readings& r, char* out, int cap) {
    if (cap <= 0) return 0;
    int n = std::snprintf(out, cap, "%d gears, engaged %d, wanted %d, limits %d..%d, reverse %d, first %d, state %d",
                          r.gearCount, r.engaged, r.wanted, r.lowest, r.highest, r.reverse, r.first,
                          r.driveState);
    if (n < 0 || n >= cap) return cap - 1;
    if (r.ratioCount > 0) {
        int m = std::snprintf(out + n, cap - n, ", ratios %.2f..%.2f", r.ratio[0],
                              r.ratio[r.ratioCount - 1]);
        if (m > 0 && m < cap - n) n += m;
    }
    return n;
}

int offers(const uint8_t* g, int bytes, Offer* out, int cap) {
    if (!g || !out || cap <= 0) return 0;
    int end = bytes < kObjectBytes ? bytes : kObjectBytes;
    if (end <= 0) return 0;
    int n = 0;
    // A reference is two cells, so the window has to hold both before the pair is offered.
    for (int off = 0; off + 16 <= end && n < cap; off += 8) {
        uint64_t a = 0, b = 0;
        std::memcpy(&a, g + off, sizeof a);
        std::memcpy(&b, g + off + 8, sizeof b);
        // Pointer-shaped only: a small integer is a count, a qword at the top of the address space
        // is a mask or the bit pattern of a float, and an object is never misaligned. The second cell
        // is taken as it stands - whether any pair is a vehicle is a question for the game to answer,
        // not for this loop to guess, and filtering it here would silently retire a reference whose
        // high lane is not the shape this file expected.
        if (a < 0x1000ull || (a & 7ull) != 0) continue;
        if (a >= 0x0000FFFFFFFFFFFFull) continue;
        out[n].a = a;
        out[n].b = b;
        out[n].from = static_cast<uint32_t>(off);
        ++n;
    }
    return n;
}

}  // namespace lsw::gbx

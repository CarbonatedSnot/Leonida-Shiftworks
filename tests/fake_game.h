// A stand-in gearbox and a stand-in gearbox update, both built here rather than assumed.
//
// `makeUpdateFn` assembles a function with the exact argument shape lsw_game.h records for the
// real update and the behaviour the mod depends on: it clamps F_WANTED into [F_LOWEST, F_HIGHEST]
// and copies the result to F_ENGAGED. `keepsAnalog` decides whether the update leaves LSW's clutch
// float alone or runs its own clutch simulation over it, which is the one difference the bridge can
// measure from inside the detour (lsw_bridge.cpp counts it as kept/overruled) and the one that
// decides whether the analog tier or the binary tier drives the car.
//
// The two tests that use it (test_bridge, test_loop) are then exercising the real hook, the real
// order handoff and the real writes against memory this file controls.
#pragma once
#include <cstring>

#include <windows.h>

#include "../src/lsw_game.h"
#include "../src/lsw_gbx.h"

namespace fake {

using namespace lsw;

constexpr uint8_t kPrologue[8] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54};  // push r15,r14,r13,r12
constexpr uint8_t kEpilogue[9] = {0x41, 0x5C, 0x41, 0x5D, 0x41, 0x5E, 0x41, 0x5F, 0xC3};

uintptr_t codePage(const void* bytes, size_t len) {
    void* p = VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!p) return 0;
    std::memcpy(p, bytes, len);
    DWORD old = 0;
    if (!VirtualProtect(p, 0x1000, PAGE_EXECUTE_READ, &old)) return 0;
    return reinterpret_cast<uintptr_t>(p);
}

// void update(void* gearbox, float throttle, float idle, float top, float engineRad)
//
// The floats start at xmm1 because each argument slot owns one integer and one SSE register: the
// gearbox pointer takes slot one, so the fourth float falls off the register file onto the stack.
//
// `keepsAnalog` is the clutch float. `reassertsGate` is the more dangerous habit of the two: a build
// that works its own torque path out *during* the update, so the drive state LSW wrote on the way in is
// gone before the wheels are driven from it. That is the build where a gate taken back out at the end
// of an update is a clutch that does nothing, and it is what bridge's put-gate-on-the-return is for.
//
// `needsRoom` is the third way a box can fail, and the one a session log turned up: a gearbox that will
// not act on an order whose allowed range excludes the gear it is standing in. Asked for second and
// pinned to 2..2 while still physically in first, it does nothing at all - and a mod that leaves it
// there has a car that will not shift, ever again. A rig without this habit cannot fail in that
// particular way, which is how the bug survived every test written for it. What a whole live ride later
// settled is that the game's own box does not have it: it will mesh a window closed on a gear it is not
// standing in, as long as the window is taken back at the return. `onlyClosed` models that one, and this
// one stays as the build where even that ask fails and the give-up path is the only way out.
//
// The fourth habit, `ignoresGear`, is the same kind of find from a different session: a box that writes the
// order into its wanted field and never meshes it. Nothing LSW does to the gear fields changes what that
// vehicle is in, so the only useful thing left is to stop doing it.
//
// `needsKick` is what that same box looks like when the reason is one LSW can remove. A gearbox meshes a
// change at the end of a countdown it starts for itself, and a box the game never decided to shift has no
// countdown running - so it records the gear and does nothing, forever, and the only way in is to start the
// one the game would have started. A rig without this habit cannot tell those two boxes apart, which is how
// a mod ends up giving up on a transmission it could have shifted.
//
// `needsPress` is the fifth way, and the one a held pin can leave behind: a gearbox that only runs a change
// while the game's own commanded clutch reads disengaged. Nothing in the game is going to press it in manual
// mode, and a mod that presses it has to be the mod that lets go again - a target left down is a drivetrain
// the game keeps being told is open.
//
// `onlyClosed` is the sixth, and the one a whole live ride pointed at: a box that records an order under any
// window that allows it, and meshes nothing until both limits close on the gear. The end-of-update clamp is
// what drags its wanted onto the pin, and the change that follows is the game's own - so a rig where every
// shift completes under an open window cannot tell the mod's two shapes of pin apart, and that is why every
// test written before it passed a mod that shifted nothing on the road.
inline uintptr_t makeUpdateFn(bool keepsAnalog, bool reassertsGate = false, bool needsRoom = false,
                              bool ignoresGear = false, bool needsKick = false,
                              bool needsPress = false, bool onlyClosed = false) {
    uint8_t c[256];
    size_t n = 0;
    std::memcpy(c + n, kPrologue, 8);
    n += 8;
    const auto loadEax = [&](uint32_t off) {  // mov eax, [rcx+off]
        c[n++] = 0x8B; c[n++] = 0x81; std::memcpy(c + n, &off, 4); n += 4;
    };
    const auto loadEdx = [&](uint32_t off) {  // mov edx, [rcx+off]
        c[n++] = 0x8B; c[n++] = 0x91; std::memcpy(c + n, &off, 4); n += 4;
    };
    const auto storeEax = [&](uint32_t off) {  // mov [rcx+off], eax
        c[n++] = 0x89; c[n++] = 0x81; std::memcpy(c + n, &off, 4); n += 4;
    };
    const auto clamp = [&](uint8_t taken) {  // jump over "mov eax,edx" when already inside
        c[n++] = 0x39; c[n++] = 0xD0;  // cmp eax, edx
        c[n++] = taken; c[n++] = 0x02;  // jle / jge
        c[n++] = 0x89; c[n++] = 0xD0;  // mov eax, edx
    };
    const auto storeImm = [&](uint32_t off, uint32_t imm) {  // mov dword [rcx+off], imm
        c[n++] = 0xC7; c[n++] = 0x81; std::memcpy(c + n, &off, 4); n += 4;
        std::memcpy(c + n, &imm, 4); n += 4;
    };
    const auto storeByte = [&](uint32_t off, uint32_t imm) {  // mov byte [rcx+off], imm
        c[n++] = 0xC6; c[n++] = 0x81; std::memcpy(c + n, &off, 4); n += 4;
        c[n++] = static_cast<uint8_t>(imm);
    };

    size_t bailP = 0;
    if (needsPress) {
        // A box that only runs a change with its own clutch field pressed in: F_CLUTCH_TARGET is what the
        // game's clutch pedal leaves behind, and a gearbox holding nought there is a disengaged drivetrain.
        // The bit pattern of 0.0f is 0, so an integer test finds the press. Nothing here clears it - the
        // mod that pressed it is the mod that has to let go of it, which is the point of the rig.
        loadEax(game::F_CLUTCH_TARGET);
        c[n++] = 0x85; c[n++] = 0xC0;  // test eax, eax
        c[n++] = 0x75; bailP = n; c[n++] = 0;  // jnz: the clutch is out, so no change is running
    }
    size_t bailK = 0;
    if (needsKick) {
        // while F_SHIFT_TIMER holds nought no change is running, and an order arrives at a box that is not
        // shifting. The field is a float, but the bit pattern of 0.0f is 0, so an integer test finds it.
        loadEax(game::F_SHIFT_TIMER);
        c[n++] = 0x85; c[n++] = 0xC0;  // test eax, eax
        c[n++] = 0x74; bailK = n; c[n++] = 0;  // jz
    }
    size_t bailJl = 0, bailJg = 0;
    if (needsRoom) {
        loadEax(game::F_ENGAGED);
        loadEdx(game::F_LOWEST);
        c[n++] = 0x39; c[n++] = 0xD0;  // cmp eax, edx
        c[n++] = 0x7C; bailJl = n; c[n++] = 0;  // jl: below its own floor, so do nothing
        loadEdx(game::F_HIGHEST);
        c[n++] = 0x39; c[n++] = 0xD0;
        c[n++] = 0x7F; bailJg = n; c[n++] = 0;  // jg: above its own ceiling
    }

    loadEax(game::F_WANTED);
    loadEdx(game::F_HIGHEST);
    clamp(0x7E);  // jle: already at or below the highest, leave it alone
    loadEdx(game::F_LOWEST);
    clamp(0x7D);  // jge: already at or above the lowest, leave it alone
    // `ignoresGear` is the fourth way a box can fail, and the one a motorcycle session log showed: the
    // order is taken into the field that records it, and the gear that is meshed never follows it. A box
    // left like that reports "in 0 wanting 1" for a thousand updates, and a mod that keeps pinning the
    // range around an order that will never be filled has a vehicle that stops answering the driver.
    storeEax(game::F_WANTED);
    if (onlyClosed) {
        // The mesh is gated on the window closing on the gear: an order that merely fits inside an open
        // range is recorded and left there, and only a pin whose two limits meet forces the box to move.
        loadEax(game::F_LOWEST);
        loadEdx(game::F_HIGHEST);
        c[n++] = 0x39; c[n++] = 0xD0;  // cmp eax, edx
        c[n++] = 0x75; const size_t skip = n; c[n++] = 0;  // jne: the window is open, so the gear waits
        if (!ignoresGear) {
            loadEax(game::F_WANTED);
            storeEax(game::F_ENGAGED);
        }
        c[skip] = static_cast<uint8_t>(n - (skip + 1));
    } else if (!ignoresGear) {
        storeEax(game::F_ENGAGED);  // eax still holds the clamped order
    }

    if (!keepsAnalog) {
        // The update runs its own clutch and writes its answer over whatever was in the field,
        // which is the whole reason LSW cannot take state 4 on such a build on faith. The drive
        // state itself is left alone: the flag at F_NO_TORQUE is the tier that is proven.
        storeImm(game::F_CLUTCH_NOW, 0x3F800000);   // fully engaged, whatever we asked for
    }
    if (reassertsGate) {
        // The other way a build eats a clutch: the update decides its own torque path at the end of
        // itself, joined to the engine because nothing on the game's side is being held down. What
        // LSW wrote on the way in never reaches the wheels, and only a write after the return can.
        storeImm(game::F_DRIVE_STATE, game::kDriveAll);
        storeByte(game::F_NO_TORQUE, 0);
    }

    if (needsKick) storeImm(game::F_SHIFT_TIMER, 0);  // the countdown ran out and took the gear with it
    std::memcpy(c + n, kEpilogue, 9);
    n += 9;
    if (needsPress || needsKick || needsRoom) {
        // Every bail lands on an epilogue this function grew for itself, and not one byte past it.
        const size_t bail = n;  // its way out: the box keeps the gear it has and the order is dropped
        std::memcpy(c + n, kEpilogue, 9);
        n += 9;
        if (needsPress) c[bailP] = static_cast<uint8_t>(bail - (bailP + 1));
        if (needsKick) c[bailK] = static_cast<uint8_t>(bail - (bailK + 1));
        if (needsRoom) {
            c[bailJl] = static_cast<uint8_t>(bail - (bailJl + 1));
            c[bailJg] = static_cast<uint8_t>(bail - (bailJg + 1));
        }
    }
    return codePage(c, n);
}

template <bool NeedsPress>
void countdownUpdate(void* gearbox, float, float, float, float) {
    auto* g = static_cast<uint8_t*>(gearbox);
    if constexpr (NeedsPress) {
        if (gbx::f32(g, game::F_CLUTCH_TARGET) != 0.0f) return;
    }
    const float timer = gbx::f32(g, game::F_SHIFT_TIMER);
    if (timer <= 0.0f) return;
    const float left = timer > 1.0f / 120.0f ? timer - 1.0f / 120.0f : 0.0f;
    gbx::putF32(g, game::F_SHIFT_TIMER, left);
    if (left > 0.0f) return;
    int wanted = gbx::i32(g, game::F_WANTED);
    const int low = gbx::i32(g, game::F_LOWEST), high = gbx::i32(g, game::F_HIGHEST);
    if (wanted < low) wanted = low;
    if (wanted > high) wanted = high;
    gbx::putI32(g, game::F_ENGAGED, wanted);
    gbx::putI32(g, game::F_WANTED, wanted);
    gbx::putF32(g, game::F_CLUTCH_NOW, 1.0f);
    gbx::putF32(g, game::F_CLUTCH_TARGET, 1.0f);
}

inline uintptr_t makeCountdownFn(bool needsPress = false) {
    uint8_t c[28];
    std::memcpy(c, kPrologue, 8);
    std::memcpy(c + 8, kEpilogue, 8);
    c[16] = 0x48; c[17] = 0xB8;
    const auto body = needsPress ? countdownUpdate<true> : countdownUpdate<false>;
    const uintptr_t target = reinterpret_cast<uintptr_t>(body);
    std::memcpy(c + 18, &target, 8);
    c[26] = 0xFF; c[27] = 0xE0;
    return codePage(c, sizeof c);
}

// The seventh personality, and the one a live ride showed its shape of. This box shifts through its own
// torque path: it starts its countdown in the update it decides on, and it runs that countdown from the
// numbers it left the box itself - a state the drivetrain reads, not a gear field. A mod that puts its
// drive state or its clutch float back over the box between updates is, to this gearbox, the same shift
// beginning again every frame: the gear records the order, the timer never runs out, and the car stays
// where it was - `asked 1, in 0 wanting 1, mid-shift` for four seconds and counting. It is why the ask
// hands the box a window and nothing else.
struct LiveShift {
    uintptr_t gbx = 0;
    bool running = false;
    int32_t state = 0;    // the drive state this box's last update left behind
    float clutch = 0.0f;  // and the clutch float it left behind
    int restarts = 0;     // how many times a change was overwritten before it could land
};
inline LiveShift kLive[8];

inline LiveShift& liveOf(uintptr_t g) {
    LiveShift* spare = nullptr;
    for (auto& e : kLive) {
        if (e.gbx == g) return e;
        if (!spare && e.gbx == 0) spare = &e;
    }
    if (spare) {
        spare->gbx = g;
        return *spare;
    }
    return kLive[0];  // more boxes than the rig table; a rig never reaches this
}

inline void resetLiveBoxes() {
    for (auto& e : kLive) e = LiveShift{};
}

inline int liveRestarts(uintptr_t g) {
    for (const auto& e : kLive)
        if (e.gbx == g) return e.restarts;
    return 0;
}

void liveShiftUpdate(void* gearbox, float, float, float, float) {
    auto* g = static_cast<uint8_t*>(gearbox);
    const int low = gbx::i32(g, game::F_LOWEST), high = gbx::i32(g, game::F_HIGHEST);
    int wanted = gbx::i32(g, game::F_WANTED);
    if (wanted < low) wanted = low;
    if (wanted > high) wanted = high;
    gbx::putI32(g, game::F_WANTED, wanted);
    LiveShift& ls = liveOf(reinterpret_cast<uintptr_t>(g));
    const int engaged = gbx::i32(g, game::F_ENGAGED);
    if (wanted == engaged) {
        gbx::putF32(g, game::F_SHIFT_TIMER, 0.0f);
        ls.running = false;
        ls.state = gbx::i32(g, game::F_DRIVE_STATE);
        ls.clutch = gbx::f32(g, game::F_CLUTCH_NOW);
        return;
    }
    // The change runs from the numbers this box left. If something else rewrote the torque path across
    // the update, there is no sequence to resume: the shift starts over, and a shift that always starts
    // is a shift that never finishes.
    const bool stomped = ls.running && (gbx::i32(g, game::F_DRIVE_STATE) != ls.state ||
                                        gbx::f32(g, game::F_CLUTCH_NOW) != ls.clutch);
    if (!ls.running || stomped) {
        if (stomped) ++ls.restarts;
        ls.running = true;
        gbx::putI32(g, game::F_DRIVE_STATE, game::kDriveNone);
        gbx::putF32(g, game::F_SHIFT_TIMER, 0.4f);
        ls.state = game::kDriveNone;
        ls.clutch = gbx::f32(g, game::F_CLUTCH_NOW);
        return;
    }
    const float left = gbx::f32(g, game::F_SHIFT_TIMER) - 1.0f / 60.0f;
    if (left > 0.0f) {
        gbx::putF32(g, game::F_SHIFT_TIMER, left);
        return;  // the cut holds, and so does everything this box left for the next update to find
    }
    // The countdown ran out: the game's own completion writes, in the shape the reference records.
    gbx::putI32(g, game::F_ENGAGED, wanted);
    gbx::putI32(g, game::F_WANTED, wanted);
    gbx::putF32(g, game::F_SHIFT_TIMER, 0.0f);
    gbx::putI32(g, game::F_DRIVE_STATE, game::kDriveScaled);
    gbx::putF32(g, game::F_CLUTCH_NOW, 1.0f);
    gbx::putF32(g, game::F_CLUTCH_TARGET, 1.0f);
    ls.running = false;
    ls.state = game::kDriveScaled;
    ls.clutch = 1.0f;
}

inline uintptr_t makeLiveShiftFn() {
    uint8_t c[28];
    std::memcpy(c, kPrologue, 8);
    std::memcpy(c + 8, kEpilogue, 8);
    c[16] = 0x48; c[17] = 0xB8;
    const uintptr_t target = reinterpret_cast<uintptr_t>(liveShiftUpdate);
    std::memcpy(c + 18, &target, 8);
    c[26] = 0xFF; c[27] = 0xE0;
    return codePage(c, sizeof c);
}

// A gearbox the stand-in update can work on, laid out with the real field offsets. The fields are
// open because a test has to set the scene as well as read the result.
struct alignas(8) Box {
    uint8_t obj[gbx::kObjectBytes];
    float ratios[8];

    void build(int indices, int rev, int fst, const float* table) {
        std::memset(obj, 0, sizeof(obj));
        for (int i = 0; i < indices; ++i) ratios[i] = table[i];
        const uintptr_t rt = reinterpret_cast<uintptr_t>(ratios);
        std::memcpy(obj + game::F_RATIOS, &rt, sizeof(rt));
        const uintptr_t handling = reinterpret_cast<uintptr_t>(this);
        std::memcpy(obj + game::F_HANDLING, &handling, sizeof(handling));
        gbx::putI32(obj, game::F_GEAR_COUNT, indices);
        gbx::putI32(obj, game::F_REVERSE, rev);
        gbx::putI32(obj, game::F_FIRST, fst);
        gbx::putI32(obj, game::F_HIGHEST, indices - 1);
        gbx::putI32(obj, game::F_LOWEST, rev >= 0 ? rev : fst);
        gbx::putI32(obj, game::F_LIMIT_GEAR, indices - 1);
        gbx::putI32(obj, game::F_ENGAGED, 1);
        gbx::putI32(obj, game::F_WANTED, 1);
        gbx::putF32(obj, game::F_CLUTCH_NOW, 1.0f);
        gbx::putF32(obj, game::F_CLUTCH_TARGET, 1.0f);
        gbx::putI32(obj, game::F_DRIVE_STATE, game::kDriveAll);
    }

    int engaged() const { return gbx::i32(obj, game::F_ENGAGED); }
    int count() const { return gbx::i32(obj, game::F_GEAR_COUNT); }
    int first() const { return gbx::i32(obj, game::F_FIRST); }
    int reverse() const { return gbx::i32(obj, game::F_REVERSE); }
    int wanted() const { return gbx::i32(obj, game::F_WANTED); }
    int low() const { return gbx::i32(obj, game::F_LOWEST); }
    int high() const { return gbx::i32(obj, game::F_HIGHEST); }
    int state() const { return gbx::i32(obj, game::F_DRIVE_STATE); }
    uint8_t noTorque() const { return obj[game::F_NO_TORQUE]; }
    int limit() const { return gbx::i32(obj, game::F_LIMIT_GEAR); }
    float target() const { return gbx::f32(obj, game::F_CLUTCH_TARGET); }
    float timer() const { return gbx::f32(obj, game::F_SHIFT_TIMER); }
    float clutch() const { return gbx::f32(obj, game::F_CLUTCH_NOW); }
};

using Update = void (*)(void*, float, float, float, float);

inline const float kRoad[7] = {-3.2f, 3.6f, 2.4f, 1.8f, 1.4f, 1.1f, 0.9f};
// A motorcycle's table, from a real session: six indices, none of them reverse, and the gears starting at
// the one a car keeps for its reverse.
inline const float kBike[6] = {2.59f, 2.06f, 1.74f, 1.46f, 1.19f, 1.0f};

}  // namespace fake

// Leonida ShiftWorks - what the mod knows about the game.
//
// Xbox Series build 1.0.2.1 only. RVAs are against the preferred image base
// 0x140000000. Source: the Manual-6 project's reverse engineering (SPEC.md),
// cross-checked against ViceHook's natives.h. Verify every entry through
// lsw::verify::game before trusting a newer build; install() refuses when the
// bytes at UPDATE_PROLOGUE differ.
#pragma once
#include <cstdint>

namespace lsw::game {

inline constexpr uintptr_t PREFERRED_BASE = 0x140000000ull;
inline constexpr uint32_t EXPECTED_PE_TIMESTAMP = 1794606036u;  // 1.0.2.1

// The gearbox update: runs per simulated vehicle with gears, per physics step.
// rcx = gearbox, xmm1 = throttle 0..1, xmm2 = idle rad/s, xmm3 = top rad/s,
// 5th arg (stack) = engine speed rad/s.
//
// The floats start at xmm1 because each of the four argument slots owns one integer and
// one SSE register: the gearbox pointer takes slot one, so the throttle is in xmm1 and
// the fourth float falls off the register file onto the stack. tests/test_bridge.cpp
// builds a function of that shape and reads it back through the hook, which is what
// proves the offsets above rather than merely assuming them.
inline constexpr uintptr_t UPDATE_RVA = 0x5199c60ull;
// push r15; push r14; push r13; push r12
inline constexpr uint8_t UPDATE_PROLOGUE[8] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54};

// Gearbox fields.
inline constexpr uint64_t F_HANDLING = 0x08;  // ptr
inline constexpr uint64_t F_RATIOS = 0x28;    // ptr to f32 per gear index
inline constexpr uint64_t F_DRIVE_STATE = 0x50;  // i32, see DriveState
inline constexpr uint64_t F_CLUTCH_NOW = 0x58;   // f32
inline constexpr uint64_t F_CLUTCH_TARGET = 0x60;  // f32
inline constexpr uint64_t F_NO_TORQUE = 0x6c;   // u8, honoured by drive states 1 and 2
inline constexpr uint64_t F_SHIFT_TIMER = 0x70;  // f32
inline constexpr uint64_t F_ENGAGED = 0xc4;   // i32
inline constexpr uint64_t F_WANTED = 0xcc;    // i32
inline constexpr uint64_t F_GEAR_COUNT = 0xd4;  // i32, reverse + forward indices
inline constexpr uint64_t F_HIGHEST = 0xd8;   // i32, highest allowed gear
inline constexpr uint64_t F_LOWEST = 0xdc;    // i32, lowest allowed gear
inline constexpr uint64_t F_LIMIT_GEAR = 0xe0;  // i32, highest the limiter allows at this speed
inline constexpr uint64_t F_REVERSE = 0xe4;   // i32, -1 when none
inline constexpr uint64_t F_FIRST = 0xe8;     // i32, first forward index

// Handling data.
inline constexpr uint64_t H_RATIO_TABLE = 0xb8;  // ptr
inline constexpr uint64_t H_RATIO_COUNT = 0xc0;  // u16
inline constexpr uint64_t H_FLAGS = 0xf0;        // flags
// Gearbox flag marking a gearless/electric drivetrain (routed away from UPDATE).
inline constexpr uint64_t E_GEARLESS_FLAG = 0xf5;

// The gearbox update clamps wanted into [lowest, highest] before shifting, so
// holding both limits on one gear makes the car drive only when told.
enum DriveState : int32_t {
    // Through 0x145199b70 after the update: how engine torque reaches the wheels.
    kDriveAll = 0,       // all of it
    kDriveAllOrNone = 1,  // all unless F_NO_TORQUE is set
    kDriveAllOrNone2 = 2,
    kDriveNone = 3,     // none - the game's own in-shift state, engine revs free
    kDriveScaled = 4,   // torque multiplied by the clutch value at F_CLUTCH_NOW
};

}  // namespace lsw::game

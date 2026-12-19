// x64 code hooks: an entry detour and a return stub, both with a thunk that
// preserves every volatile register, the flags and xmm0-5 so the title sees the
// machine state it expects. Clean-room implementation of the standard inline-hook
// pattern; no source from any other project is copied here.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace lsw::hook {

// The general registers as the thunk saved them, lowest address first. `ret` is
// the return address on the stack; a before-routine may overwrite it to divert
// the return to an afterStub().
struct Regs {
    uint64_t r11, r10, r9, r8, dx, cx, ax, flags, ret;
};

using BeforeFn = void (*)(Regs* regs);
using AfterFn = void (*)(uint64_t rax, uint64_t* slot);
using AfterValueFn = uint64_t (*)(uint64_t rax, uint64_t* slot);

// xmm `n` (0..5) as the thunk saved it: the Windows x64 convention puts the
// first four float arguments in xmm0-3.
inline float savedXmm(const Regs* regs, int n) {
    float v;
    std::memcpy(&v, reinterpret_cast<const uint8_t*>(regs) - 0x68 + 0x10 * n, 4);
    return v;
}

// The stack arguments of the hooked call: index 0 is the fifth argument overall.
inline uint64_t stackArg(const Regs* regs, size_t index) {
    const uint8_t* base = reinterpret_cast<const uint8_t*>(&regs->ret);
    uint64_t v;
    std::memcpy(&v, base + 0x28 + 8 * index, 8);
    return v;
}

inline float stackArgF32(const Regs* regs, size_t index) {
    const uint8_t* base = reinterpret_cast<const uint8_t*>(&regs->ret);
    float v;
    std::memcpy(&v, base + 0x28 + 8 * index, 4);
    return v;
}

// Turns the function entry at `entry`, whose first `len` bytes are `prologue`
// (whole instructions, position independent, at least 5 bytes), into a jump to a
// thunk that runs `before`, replays the prologue and continues at entry + len.
// Refuses unless the bytes match; aligned entries with len >= 8 patch only their first word atomically.
bool hookEntry(uintptr_t entry, const uint8_t* prologue, size_t len, BeforeFn before);

// Put the original bytes back over a detour, the same atomic way. The thunk we jumped to
// stays allocated: a thread already inside it finishes and returns to the game's own
// code, because the bytes it replayed and the address it jumps to are both still valid.
bool unhookEntry(uintptr_t entry, const uint8_t* prologue, size_t len);

// A stub that calls `after` when a diverted function returns; one per routine.
uintptr_t afterStub(AfterFn after);
uintptr_t afterValueStub(AfterValueFn after);

// Whether the 5 bytes at `site` are `call target`.
bool isCallTo(const uint8_t* code, size_t len, uintptr_t site, uintptr_t target);

}  // namespace lsw::hook

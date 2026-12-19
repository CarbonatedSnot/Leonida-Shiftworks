#include "lsw_hook.h"

#include <windows.h>

#include <vector>

namespace lsw::hook {
namespace {

constexpr size_t kSaveArea = 0x88;  // sub rsp, 0x88
constexpr size_t kXmmBase = 0x20;   // the callee's shadow space lives below this
constexpr size_t kPageSize = 0x1000;

void push(std::vector<uint8_t>& c, const void* p, size_t n) {
    const uint8_t* b = static_cast<const uint8_t*>(p);
    c.insert(c.end(), b, b + n);
}

void pushI32(std::vector<uint8_t>& c, int32_t v) {
    c.insert(c.end(), 4, 0);
    std::memcpy(c.data() + c.size() - 4, &v, 4);
}

void pushU64(std::vector<uint8_t>& c, uint64_t v) {
    c.insert(c.end(), 8, 0);
    std::memcpy(c.data() + c.size() - 8, &v, 8);
}

void pushMovRax(std::vector<uint8_t>& c, uint64_t v) {
    static const uint8_t op[2] = {0x48, 0xB8};
    push(c, op, sizeof(op));
    pushU64(c, v);
}

// 48 81 /0 opcode imm32: sub rsp, imm (EC) or add rsp, imm (C4).
void pushRsp(std::vector<uint8_t>& c, uint8_t opcode, int32_t imm) {
    static const uint8_t pre[3] = {0x48, 0x81, 0xEC};
    uint8_t head[3] = {pre[0], pre[1], opcode};
    push(c, head, sizeof(head));
    pushI32(c, imm);
}

// A writable page within rel32 reach of `base`, searched 1 GiB either side in
// 64 KiB steps. Leaked for the life of the process: title code jumps into it.
void* nearPage(uintptr_t base) {
    constexpr size_t kGranule = 0x10000;
    const uintptr_t above = (base + kGranule - 1) & ~static_cast<uintptr_t>(kGranule - 1);
    for (size_t k = 0; k < (1u << 14); ++k) {
        const uintptr_t below = base > (k + 1) * kGranule ? base - (k + 1) * kGranule : 0;
        const uintptr_t hints[2] = {below, above + k * kGranule};
        for (uintptr_t hint : hints) {
            if (hint == 0) continue;
            void* p = VirtualAlloc(reinterpret_cast<void*>(hint), kPageSize, MEM_COMMIT | MEM_RESERVE,
                                   PAGE_READWRITE);
            if (p) return p;
        }
    }
    return nullptr;
}

// Our code on a fresh page near `nearTo`, executable and read-only afterwards.
uintptr_t place(uintptr_t nearTo, const std::vector<uint8_t>& code) {
    if (code.empty() || code.size() > kPageSize) return 0;
    void* page = nearPage(nearTo);
    if (!page) return 0;
    std::memcpy(page, code.data(), code.size());
    DWORD old = 0;
    if (!VirtualProtect(page, kPageSize, PAGE_EXECUTE_READ, &old)) return 0;
    FlushInstructionCache(GetCurrentProcess(), page, code.size());
    return reinterpret_cast<uintptr_t>(page);
}

// pushfq; push rax/rcx/rdx; push r8/r9/r10/r11; save xmm0-5; hand the routine a
// pointer to the saved registers; restore everything; run the replaced bytes;
// jump on. The title sees the registers, flags and stack it would have seen.
std::vector<uint8_t> beforeThunk(uintptr_t before, const uint8_t* replaced, size_t replacedLen,
                                 uintptr_t resume) {
    static const uint8_t kPush[] = {0x9C, 0x50, 0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53};
    static const uint8_t kPop[] = {0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58, 0x5A, 0x59, 0x58, 0x9D};
    static const uint8_t kLea[] = {0x48, 0x8D, 0x8C, 0x24};
    static const uint8_t kCall[] = {0xFF, 0xD0};
    static const uint8_t kJmpRip[] = {0xFF, 0x25, 0x00, 0x00, 0x00, 0x00};

    std::vector<uint8_t> c;
    push(c, kPush, sizeof(kPush));
    pushRsp(c, 0xEC, static_cast<int32_t>(kSaveArea));  // sub rsp, 0x88
    for (uint8_t x = 0; x < 6; ++x) {
        // movdqu [rsp+0x20+0x10n], xmmN
        const uint8_t ins[6] = {0xF3, 0x0F, 0x7F, static_cast<uint8_t>(0x44 | (x << 3)), 0x24,
                                static_cast<uint8_t>(kXmmBase + 0x10 * x)};
        push(c, ins, sizeof(ins));
    }
    push(c, kLea, sizeof(kLea));
    pushI32(c, static_cast<int32_t>(kSaveArea));  // lea rcx, [rsp+0x88]
    pushMovRax(c, before);
    push(c, kCall, sizeof(kCall));
    for (uint8_t x = 0; x < 6; ++x) {
        // movdqu xmmN, [rsp+0x20+0x10n]
        const uint8_t ins[6] = {0xF3, 0x0F, 0x6F, static_cast<uint8_t>(0x44 | (x << 3)), 0x24,
                                static_cast<uint8_t>(kXmmBase + 0x10 * x)};
        push(c, ins, sizeof(ins));
    }
    pushRsp(c, 0xC4, static_cast<int32_t>(kSaveArea));  // add rsp, 0x88
    push(c, kPop, sizeof(kPop));
    push(c, replaced, replacedLen);
    push(c, kJmpRip, sizeof(kJmpRip));
    pushU64(c, resume);
    return c;
}

// The stub a hooked function returns to when its routine took the return address:
// pass the function's rax and a slot for the real address, keep xmm0 intact.
std::vector<uint8_t> afterCode(uintptr_t after, bool replaceValue = false) {
    static const uint8_t kPro[] = {0x48, 0x83, 0xEC, 0x08, 0x50, 0x48, 0x83, 0xEC, 0x30};
    static const uint8_t kSaveXmm0[] = {0xF3, 0x0F, 0x7F, 0x44, 0x24, 0x20};
    static const uint8_t kArgs[] = {0x48, 0x89, 0xC1, 0x48, 0x8D, 0x54, 0x24, 0x38};
    static const uint8_t kCall[] = {0xFF, 0xD0};
    static const uint8_t kLoadXmm0[] = {0xF3, 0x0F, 0x6F, 0x44, 0x24, 0x20};
    static const uint8_t kEpi[] = {0x48, 0x83, 0xC4, 0x30, 0x58, 0xC3};

    std::vector<uint8_t> c;
    push(c, kPro, sizeof(kPro));
    push(c, kSaveXmm0, sizeof(kSaveXmm0));
    push(c, kArgs, sizeof(kArgs));  // mov rcx, rax; lea rdx, [rsp+0x38]
    pushMovRax(c, after);
    push(c, kCall, sizeof(kCall));
    if (replaceValue) {
        const uint8_t saveResult[] = {0x48, 0x89, 0x44, 0x24, 0x30};
        push(c, saveResult, sizeof(saveResult));
    }
    push(c, kLoadXmm0, sizeof(kLoadXmm0));
    push(c, kEpi, sizeof(kEpi));
    return c;
}

bool setProtect(uintptr_t at, size_t len, DWORD want) {
    DWORD old = 0;
    return VirtualProtect(reinterpret_cast<void*>(at), len, want, &old) != 0;
}

// One write the title can never see half-done: an aligned 8-byte block goes over in a
// single atomic store, which is what lets a plugin patch code while the game's own
// threads are running it. Anything else is a plain copy, and only ever safe to do while
// the patched code is quiescent.
bool patch(uintptr_t entry, const uint8_t* bytes, size_t len) {
    if (!setProtect(entry, len, PAGE_EXECUTE_READWRITE)) return false;
    if (len == 8 && (entry & 7) == 0) {
        uint64_t word;
        std::memcpy(&word, bytes, 8);
        InterlockedExchange64(reinterpret_cast<volatile LONG64*>(entry), static_cast<LONG64>(word));
    } else {
        std::memcpy(reinterpret_cast<void*>(entry), bytes, len);
    }
    setProtect(entry, len, PAGE_EXECUTE_READ);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(entry), len);
    return true;
}

}  // namespace

bool isCallTo(const uint8_t* code, size_t len, uintptr_t site, uintptr_t target) {
    if (len < 5 || code[0] != 0xE8) return false;
    int32_t rel;
    std::memcpy(&rel, code + 1, 4);
    return static_cast<uintptr_t>(static_cast<int64_t>(site) + 5 + rel) == target;
}

uintptr_t afterStub(AfterFn after) {
    static std::vector<std::pair<uintptr_t, uintptr_t>> made;
    static uintptr_t hint = 0;
    const uintptr_t fn = reinterpret_cast<uintptr_t>(after);
    for (const auto& m : made)
        if (m.first == fn) return m.second;
    const uintptr_t stub = place(hint ? hint : fn, afterCode(fn));
    if (stub) {
        if (!hint) hint = stub;
        made.emplace_back(fn, stub);
    }
    return stub;
}

uintptr_t afterValueStub(AfterValueFn after) {
    static std::vector<std::pair<uintptr_t, uintptr_t>> made;
    const uintptr_t fn = reinterpret_cast<uintptr_t>(after);
    for (const auto& m : made)
        if (m.first == fn) return m.second;
    const uintptr_t stub = place(fn, afterCode(fn, true));
    if (stub) made.emplace_back(fn, stub);
    return stub;
}

bool hookEntry(uintptr_t entry, const uint8_t* prologue, size_t len, BeforeFn before) {
    if (entry == 0 || prologue == nullptr || before == nullptr || len < 5) return false;

    // Refuse unless the bytes are exactly what we expect. Another game build
    // changes them, and a wrong detour is a crash, not a no-op.
    if (std::memcmp(reinterpret_cast<const void*>(entry), prologue, len) != 0) return false;

    const uintptr_t thunk =
        place(entry, beforeThunk(reinterpret_cast<uintptr_t>(before), prologue, len, entry + len));
    if (thunk == 0) return false;

    const int64_t rel = static_cast<int64_t>(thunk) - static_cast<int64_t>(entry + 5);
    if (rel < INT32_MIN || rel > INT32_MAX) return false;
    const int32_t rel32 = static_cast<int32_t>(rel);

    std::vector<uint8_t> jump(len, 0x90);  // the slack after the jmp is padding
    jump[0] = 0xE9;
    std::memcpy(jump.data() + 1, &rel32, 4);

    // Only the first aligned word changes; the thunk still replays all complete instructions.
    const size_t written = len >= 8 && (entry & 7) == 0 ? 8 : len;
    return patch(entry, jump.data(), written);
}

bool unhookEntry(uintptr_t entry, const uint8_t* prologue, size_t len) {
    if (entry == 0 || prologue == nullptr || len < 5) return false;
    const size_t written = len >= 8 && (entry & 7) == 0 ? 8 : len;
    return patch(entry, prologue, written);
}

}  // namespace lsw::hook

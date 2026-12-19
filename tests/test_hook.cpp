// Standalone proof for lsw_hook: a hooked function must still produce the right
// answer, the before-routine must see the register, float and stack arguments the
// caller passed, and a diverted return must still hand the value back.
//
// Build and run on the host, no game needed:
//   cl /std:c++17 /EHsc /W4 /Fe:build/test_hook.exe tests/test_hook.cpp src/lsw_hook.cpp
#include <cstdio>
#include <cstring>

#include <windows.h>

#include "../src/lsw_hook.h"

namespace {

using namespace lsw::hook;

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "[ok]  " : "[FAIL]", what);
    if (!ok) ++g_failures;
}

// Code we own, on a fresh executable page. VirtualAlloc hands back 4 KiB-aligned
// memory, so a body at the start of a page has an 8-byte aligned prologue: the
// same shape as the game's gearbox update, and the path hookEntry installs atomically.
uintptr_t codePage(const void* bytes, size_t len) {
    void* p = VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!p) return 0;
    std::memcpy(p, bytes, len);
    DWORD old = 0;
    if (!VirtualProtect(p, 0x1000, PAGE_EXECUTE_READ, &old)) return 0;
    return reinterpret_cast<uintptr_t>(p);
}

constexpr uint8_t kPrologue[8] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54};  // push r15,r14,r13,r12
constexpr uint8_t kEpilogue[9] = {0x41, 0x5C, 0x41, 0x5D, 0x41, 0x5E, 0x41, 0x5F, 0xC3};

// uint64_t f(u64 a, u64 b, u64 c, u64 d, u64 e) { return (a + e) * 100 + b; }
uintptr_t makeFiveArgFn() {
    uint8_t code[64];
    size_t n = 0;
    std::memcpy(code + n, kPrologue, 8);
    n += 8;
    code[n++] = 0x48; code[n++] = 0x8B; code[n++] = 0x44; code[n++] = 0x24; code[n++] = 0x48;  // mov rax,[rsp+0x48]
    code[n++] = 0x48; code[n++] = 0x01; code[n++] = 0xC8;                                        // add rax,rcx
    code[n++] = 0x48; code[n++] = 0x6B; code[n++] = 0xC0; code[n++] = 100;                       // imul rax,rax,100
    code[n++] = 0x48; code[n++] = 0x01; code[n++] = 0xD0;                                        // add rax,rdx
    std::memcpy(code + n, kEpilogue, 9);
    n += 9;
    return codePage(code, n);
}

// float f2(u64 a, float b, float c, float d) { return b + c; }
uintptr_t makeFloatFn() {
    uint8_t code[64];
    size_t n = 0;
    std::memcpy(code + n, kPrologue, 8);
    n += 8;
    code[n++] = 0xF3; code[n++] = 0x0F; code[n++] = 0x10; code[n++] = 0xC1;  // movss xmm0,xmm1
    code[n++] = 0xF3; code[n++] = 0x0F; code[n++] = 0x58; code[n++] = 0xC2;  // addss xmm0,xmm2
    std::memcpy(code + n, kEpilogue, 9);
    n += 9;
    return codePage(code, n);
}

struct Record {
    int hits = 0;
    int returns = 0;
    uint64_t cx = 0, dx = 0, r8 = 0, r9 = 0;
    uint64_t arg5 = 0;
    uint64_t arg6 = 0;
    uint64_t retSeen = 0;
    uint64_t raxBack = 0;
    float xmm1 = 0, xmm2 = 0, xmm3 = 0;
};

Record g_rec;
uintptr_t g_stub = 0;

// Watches the arguments without touching the return.
void peek(Regs* r) {
    ++g_rec.hits;
    g_rec.cx = r->cx;
    g_rec.dx = r->dx;
    g_rec.r8 = r->r8;
    g_rec.r9 = r->r9;
    g_rec.arg5 = stackArg(r, 0);
    g_rec.arg6 = stackArg(r, 1);
    g_rec.retSeen = r->ret;
}

// Reads the float arguments and takes the return over.
void divertFloat(Regs* r) {
    ++g_rec.hits;
    g_rec.xmm1 = savedXmm(r, 1);
    g_rec.xmm2 = savedXmm(r, 2);
    g_rec.xmm3 = savedXmm(r, 3);
    g_rec.retSeen = r->ret;
    r->ret = g_stub;
}

// Takes the return over for an integer function, so the after-routine sees rax.
void divertInt(Regs* r) {
    ++g_rec.hits;
    g_rec.retSeen = r->ret;
    r->ret = g_stub;
}

void onReturned(uint64_t rax, uint64_t* slot) {
    ++g_rec.returns;
    g_rec.raxBack = rax;
    *slot = g_rec.retSeen;
}

// The stub is reached from whatever thread ran the function, and retSeen is
// thread-local in the real mod; single-threaded here, so a plain global is fine.

using FiveFn = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
using FloatFn = float (*)(uint64_t, float, float, float);

}  // namespace

int main() {
    std::printf("lsw_hook\n");

    {
        const uintptr_t site = 0x140001000, target = 0x140001040;
        uint8_t call[5] = {0xE8, 0x3B, 0x00, 0x00, 0x00};
        check(isCallTo(call, 5, site, target), "isCallTo decodes a rel32 call");
        call[0] = 0xE9;
        check(!isCallTo(call, 5, site, target), "isCallTo rejects a jmp");
        call[0] = 0xE8;
        check(!isCallTo(call, 5, site, target + 1), "isCallTo rejects the wrong target");
        check(!isCallTo(call, 4, site, target), "isCallTo rejects a short buffer");
    }

    const uintptr_t peekFn = makeFiveArgFn();
    const uintptr_t intFn = makeFiveArgFn();
    const uintptr_t fltFn = makeFloatFn();
    check(peekFn && intFn && fltFn, "three test code pages created");
    if (!peekFn || !intFn || !fltFn) return 1;

    auto five = reinterpret_cast<FiveFn>(peekFn);

    check(five(1, 2, 3, 4, 5) == 602, "the unhooked function uses its fifth argument");
    check(std::memcmp(reinterpret_cast<const void*>(peekFn), kPrologue, 8) == 0, "prologue is eight aligned pushes");

    g_stub = afterStub(onReturned);
    check(g_stub != 0, "afterStub made a stub");
    check(afterStub(onReturned) == g_stub, "afterStub is made once per routine");

    // --- refusing before writing anything -----------------------------------------
    {
        static const uint8_t wrong[8] = {0x55, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x90};
        check(!hookEntry(peekFn, wrong, 8, peek), "hookEntry refuses bytes that differ");
        check(!hookEntry(peekFn, kPrologue, 4, peek), "hookEntry refuses a prologue with no room for a jump");
        check(five(1, 2, 3, 4, 5) == 602, "refusing changed nothing");
        check(g_rec.hits == 0, "and ran no routine");
    }

    // --- the detour sees the arguments and the function still runs -----------------
    g_rec = {};
    check(hookEntry(peekFn, kPrologue, 8, peek), "hookEntry installed on an aligned prologue");
    check(five(3, 4, 5, 6, 7) == 1004, "a hooked function still returns the right value");
    check(five(10, 20, 30, 40, 50) == 6020, "and does so on every call");
    check(*reinterpret_cast<const uint8_t*>(peekFn) == 0xE9, "the entry now jumps to the thunk");
    check(g_rec.hits == 2, "the routine ran once per call");
    check(g_rec.cx == 10 && g_rec.dx == 20 && g_rec.r8 == 30 && g_rec.r9 == 40,
          "the routine saw the four register arguments");
    check(g_rec.arg5 == 50, "the routine read the fifth argument off the stack");

    // --- a diverted return ---------------------------------------------------------
    g_rec = {};
    check(hookEntry(intFn, kPrologue, 8, divertInt), "hooked an integer function that gives up its return");
    auto five2 = reinterpret_cast<FiveFn>(intFn);
    const uint64_t back = five2(2, 3, 4, 5, 6);
    check(back == 803, "the caller still gets the real result through the stub");
    check(g_rec.hits == 1 && g_rec.returns == 1, "the routine ran, then the after-routine");
    check(g_rec.raxBack == 803, "the after-routine saw the function's rax");

    g_rec = {};
    check(hookEntry(fltFn, kPrologue, 8, divertFloat), "hooked a float function");
    auto flo2 = reinterpret_cast<FloatFn>(fltFn);
    check(flo2(9, 1.5f, 2.25f, -4.0f) == 3.75f, "xmm0 survives the whole detour and the stub");
    check(g_rec.xmm1 == 1.5f && g_rec.xmm2 == 2.25f, "the routine read the float arguments");
    check(g_rec.xmm3 == -4.0f, "including one the function never uses");
    check(g_rec.returns == 1, "the diverted return reached the stub");

    // --- taking it back out, which the plugin must be able to do ---------------------
    g_rec = {};
    check(unhookEntry(intFn, kPrologue, 8), "unhookEntry put the bytes back");
    check(std::memcmp(reinterpret_cast<const void*>(intFn), kPrologue, 8) == 0,
          "and the prologue is the game's own again");
    auto five3 = reinterpret_cast<FiveFn>(intFn);
    check(five3(1, 1, 1, 1, 1) == 201, "the function runs on its own with no thunk in the way");
    check(g_rec.hits == 0, "and the routine never ran");
    check(unhookEntry(intFn, kPrologue, 8), "unhooking twice is not an error");
    check(hookEntry(intFn, kPrologue, 8, divertInt), "and the detour can go back on");
    check(five3(2, 3, 4, 5, 6) == 803, "working as it did the first time");
    unhookEntry(intFn, kPrologue, 8);
    unhookEntry(fltFn, kPrologue, 8);
    check(flo2(9, 1.5f, 2.25f, -4.0f) == 3.75f, "the float function is clean again too");

    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}

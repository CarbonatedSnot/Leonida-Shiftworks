#include <windows.h>
#include <xinput.h>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include "../src/lsw_padmask.h"
#include "../src/lsw_input.h"

namespace {
using namespace lsw;
int g_failures = 0;
void check(bool ok, const char* text) {
    std::printf("%s  %s\n", ok ? "[ok]" : "[FAIL]", text);
    if (!ok) ++g_failures;
}
constexpr uint8_t kXbytes[] = {0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x20};
constexpr uint8_t kSbytes[] = {0x48, 0x89, 0x5C, 0x24, 0x18, 0x57, 0x48, 0x83, 0xEC, 0x20};
using XFn = DWORD (*)(DWORD, XINPUT_STATE*);
using SFn = bool (*)(void*, int);
SFn g_sdl = nullptr;
DWORD g_error = 0;
thread_local bool g_recorded = false;
thread_local bool g_nested = false;
thread_local uint32_t g_rawButtons = 0;
bool g_disarmDuringRead = false;

DWORD rawXinput(DWORD user, XINPUT_STATE* state) {
    if (g_error) return g_error;
    if (!state) return ERROR_BAD_ARGUMENTS;
    state->dwPacketNumber = user + 10;
    state->Gamepad = {0xFFFF, 23, 241, -1234, 5678, 9012, -3456};
    if (g_disarmDuringRead) padmask::arm(0);
    if (g_nested) check(!g_sdl(nullptr, 9), "a nested SDL read returns through its own saved address");
    return ERROR_SUCCESS;
}
bool rawSdl(void*, int button) {
    const bool pressed = button >= 0 && button <= 20;
    if (button == 9) g_recorded = pressed;
    if (pressed) g_rawButtons |= 1u << button;
    if (g_disarmDuringRead) padmask::arm(0);
    return pressed;
}

uintptr_t wrapper(const uint8_t* prologue, bool xinput, uintptr_t original) {
    std::vector<uint8_t> code(prologue, prologue + 10);
    const uint8_t call[] = {0x48, 0xB8};
    code.insert(code.end(), call, call + sizeof call);
    const auto* address = reinterpret_cast<const uint8_t*>(&original);
    code.insert(code.end(), address, address + 8);
    code.push_back(0xFF); code.push_back(0xD0);
    const uint8_t epi[] = {0x48, 0x8B, static_cast<uint8_t>(xinput ? 0x74 : 0x5C), 0x24,
                          static_cast<uint8_t>(xinput ? 0x38 : 0x40),
                          0x48, 0x83, 0xC4, 0x20, 0x5F, 0xC3};
    code.insert(code.end(), epi, epi + sizeof epi);
    void* page = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!page) return 0;
    std::memcpy(page, code.data(), code.size());
    DWORD old;
    if (!VirtualProtect(page, 4096, PAGE_EXECUTE_READ, &old)) return 0;
    FlushInstructionCache(GetCurrentProcess(), page, code.size());
    return reinterpret_cast<uintptr_t>(page);
}
}  // namespace

int main() {
    const uintptr_t x = wrapper(kXbytes, true, reinterpret_cast<uintptr_t>(rawXinput));
    const uintptr_t s = wrapper(kSbytes, false, reinterpret_cast<uintptr_t>(rawSdl));
    check(x && s, "two stand-in game-only detours created");
    if (!x || !s) return 1;
    const auto gameX = reinterpret_cast<XFn>(x);
    g_sdl = reinterpret_cast<SFn>(s);
    XINPUT_STATE state{};
    char why[192];
    const padmask::Site xs{x, kXbytes, sizeof kXbytes}, ss{s, kSbytes, sizeof kSbytes};
    check(gameX(2, &state) == 0 && state.Gamepad.wButtons == 0xFFFF,
          "unhooked XInput has the physical buttons");
    check(g_sdl(nullptr, 9), "unhooked SDL has LB");
    uint8_t wrong[10] = {};
    check(!padmask::attachAt(xs, {s, wrong, 10}, why, sizeof why), "wrong SDL bytes refuse both hooks");
    check(std::memcmp(reinterpret_cast<void*>(x), kXbytes, 10) == 0,
          "refusing one path leaves the other untouched");
    check(!padmask::attachAt({x + 1, kXbytes, 10}, ss, why, sizeof why), "unaligned entries are refused");
    check(padmask::attachAt(xs, ss, why, sizeof why), "both game-only detours installed");
    check(padmask::attachAt(xs, ss, why, sizeof why), "installing twice changes nothing");
    check(std::memcmp(reinterpret_cast<void*>(x + 8), kXbytes + 8, 2) == 0 &&
          std::memcmp(reinterpret_cast<void*>(s + 8), kSbytes + 8, 2) == 0,
          "only the aligned first word is patched, not the instruction tail");
    check(g_sdl(nullptr, 9) && gameX(0, &state) == 0 && state.Gamepad.wButtons == 0xFFFF,
          "installed but disarmed means LB is the game's");

    padmask::arm(input::kPadLB);
    check(!g_sdl(nullptr, 9), "game-facing SDL sees LB released on the first armed read");
    check(g_recorded, "ViceHook's SDL recording still has physical LB for LSW");
    for (int button = -1; button <= 32; ++button)
        if (button != 9) check(g_sdl(nullptr, button) == rawSdl(nullptr, button), "unrelated SDL button unchanged");
    check(gameX(3, &state) == 0 && state.Gamepad.wButtons == 0xFEFF,
          "game-facing XInput loses only its left shoulder bit");
    check(state.dwPacketNumber == 13 && state.Gamepad.bLeftTrigger == 23 &&
          state.Gamepad.bRightTrigger == 241 && state.Gamepad.sThumbLX == -1234 &&
          state.Gamepad.sThumbLY == 5678 && state.Gamepad.sThumbRX == 9012 && state.Gamepad.sThumbRY == -3456,
          "packet, throttle, brake, steering and camera unchanged");
    check(rawXinput(3, &state) == 0 && state.Gamepad.wButtons == 0xFFFF,
          "LSW's original-read XInput path still has physical LB");
    g_error = ERROR_DEVICE_NOT_CONNECTED;
    state.Gamepad.wButtons = 0xFFFF;
    check(gameX(0, &state) == g_error && state.Gamepad.wButtons == 0xFFFF,
          "a failed XInput read is returned unchanged without touching its state");
    g_error = 0;
    check(gameX(0, nullptr) == ERROR_BAD_ARGUMENTS, "null output preserves the original error");
    g_nested = true;
    check(gameX(0, &state) == 0 && state.Gamepad.wButtons == 0xFEFF, "nested paths preserve the outer return");
    g_nested = false;
    bool workerOk = false;
    std::thread worker([&] {
        XINPUT_STATE other{};
        workerOk = !g_sdl(nullptr, 9) && g_recorded && gameX(0, &other) == 0 && other.Gamepad.wButtons == 0xFEFF;
    });
    worker.join();
    check(workerOk, "another input thread has its own return stack and still sees raw LB");
    check(padmask::info().sdl >= 3 && padmask::info().xinput >= 3, "both paths count real masked reads");

    for (const auto mask : {input::kPadX, input::kPadB}) {
        padmask::arm(static_cast<uint16_t>(mask));
        const int index = mask == input::kPadX ? 2 : 1;
        const uint16_t xbit = mask == input::kPadX ? 0x4000 : 0x2000;
        check(!g_sdl(nullptr, index) && g_sdl(nullptr, 9) && g_sdl(nullptr, index == 2 ? 1 : 2),
              "X and B can each be masked without taking the other button or LB");
        check(gameX(0, &state) == 0 && state.Gamepad.wButtons == static_cast<uint16_t>(0xFFFF & ~xbit),
              "each LSW button removes exactly its corresponding XInput bit");
    }
    padmask::arm(input::kGameReadButtons);
    check(!g_sdl(nullptr, 1) && !g_sdl(nullptr, 2) && !g_sdl(nullptr, 9),
          "the combined mask removes B, X and LB from SDL independently");
    check((g_rawButtons & ((1u << 1) | (1u << 2) | (1u << 9))) == ((1u << 1) | (1u << 2) | (1u << 9)),
          "ViceHook still records the three raw SDL buttons for LSW");
    check(gameX(0, &state) == 0 && state.Gamepad.wButtons == 0x9EFF,
          "the combined XInput mask removes only LB, X and B");
    check(rawXinput(0, &state) == 0 && state.Gamepad.wButtons == 0xFFFF,
          "the original XInput read retains all three physical buttons");
    check(padmask::info().buttons == input::kGameReadButtons,
          "proof flags name every button actually filtered");
    padmask::arm(input::kPadX | input::kPadA | input::kPadRT);
    check(g_sdl(nullptr, 0) && g_sdl(nullptr, 1) && g_sdl(nullptr, 9) && !g_sdl(nullptr, 2),
          "replacing the mask releases old claims and ignores unrelated button and trigger bits");
    g_disarmDuringRead = true;
    padmask::arm(input::kGameReadButtons);
    check(gameX(0, &state) == 0 && state.Gamepad.wButtons == 0xFFFF,
          "XInput rechecks the claim when the original read returns after disarming");
    padmask::arm(input::kGameReadButtons);
    check(g_sdl(nullptr, 2), "SDL also releases a claim withdrawn during the original read");
    g_disarmDuringRead = false;

    padmask::arm(0);
    check(g_sdl(nullptr, 9) && gameX(0, &state) == 0 && state.Gamepad.wButtons == 0xFFFF,
          "manual off restores LB immediately even while physically held");
    padmask::arm(input::kPadLB);
    Sleep(270);
    check(g_sdl(nullptr, 9) && gameX(0, &state) == 0 && state.Gamepad.wButtons == 0xFFFF,
          "a stopped frame loop lapses without leaving any input stuck");
    padmask::uninstall();
    check(!padmask::info().installed && std::memcmp(reinterpret_cast<void*>(x), kXbytes, 10) == 0 &&
          std::memcmp(reinterpret_cast<void*>(s), kSbytes, 10) == 0, "unload restores both original prologues");
    check(g_sdl(nullptr, 9) && gameX(0, &state) == 0, "both functions still work without the mask");
    padmask::uninstall();
    check(padmask::attachAt(xs, ss, why, sizeof why), "mask can be installed again");
    padmask::arm(input::kPadLB);
    check(!g_sdl(nullptr, 9), "reinstalled mask works");
    padmask::uninstall();
    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}

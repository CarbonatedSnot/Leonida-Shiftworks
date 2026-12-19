#include "lsw_padmask.h"
#include "lsw_hook.h"
#include "lsw_input.h"

#include <windows.h>
#include <cstdio>
#include <cstring>

namespace lsw::padmask {
namespace {

struct Button {
    uint16_t lsw, xinput;
    uint32_t sdl;
};
constexpr Button kButtons[] = {
    {input::kPadLB, 0x0100, 9},
    {input::kPadX, 0x4000, 2},
    {input::kPadB, 0x2000, 1},
};
constexpr uint64_t kLeaseMs = 250;
constexpr uint32_t kViceHookStamp = 1797021036;
constexpr uintptr_t kXinputRva = 0x22120;
constexpr uintptr_t kSdlRva = 0x22200;
constexpr uint8_t kXinputBytes[] = {
    0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x20,
    0x48, 0x8B, 0xF2, 0xFF, 0x15, 0x35, 0xDE, 0x0A, 0x00, 0x8B,
    0xF8, 0x85, 0xC0, 0x75, 0x3E
};
constexpr uint8_t kSdlBytes[] = {
    0x48, 0x89, 0x5C, 0x24, 0x18, 0x57, 0x48, 0x83, 0xEC, 0x20,
    0x48, 0x89, 0x74, 0x24, 0x38, 0x8B, 0xDA, 0x48, 0x8B, 0xF1,
    0xFF, 0x15, 0x6E, 0xDD, 0x0A, 0x00
};

Site g_xinput, g_sdl;
uint8_t g_xbytes[16], g_sbytes[16];
uintptr_t g_xstub = 0, g_sstub = 0;
volatile LONG64 g_claim = 0, g_xcount = 0, g_scount = 0;
volatile LONG g_buttons = 0;

struct Return {
    uint64_t address;
    uintptr_t state;
};
thread_local Return g_returns[16];
thread_local size_t g_depth = 0;

uint16_t active() {
    const auto claim = static_cast<uint64_t>(InterlockedCompareExchange64(&g_claim, 0, 0));
    return GetTickCount64() < (claim >> 16)
        ? static_cast<uint16_t>(claim) & input::kGameReadButtons : 0;
}

void divert(hook::Regs* r, uintptr_t stub, uintptr_t state) {
    if (!active() || g_depth == 16) return;
    g_returns[g_depth++] = {r->ret, state};
    r->ret = stub;
}

void xinputBefore(hook::Regs* r) { divert(r, g_xstub, static_cast<uintptr_t>(r->dx)); }
void sdlBefore(hook::Regs* r) {
    for (const auto& button : kButtons) {
        if (static_cast<uint32_t>(r->dx) == button.sdl && (active() & button.lsw)) {
            divert(r, g_sstub, button.lsw);
            break;
        }
    }
}

void xinputAfter(uint64_t value, uint64_t* slot) {
    const Return saved = g_returns[--g_depth];
    *slot = saved.address;
    if (static_cast<uint32_t>(value) != 0 || saved.state == 0) return;
    const uint16_t claim = active();
    auto* buttons = reinterpret_cast<uint16_t*>(saved.state + 4);
    uint16_t removed = 0;
    for (const auto& button : kButtons) {
        if ((claim & button.lsw) && (*buttons & button.xinput)) {
            *buttons = static_cast<uint16_t>(*buttons & ~button.xinput);
            removed |= button.lsw;
        }
    }
    if (removed) {
        InterlockedOr(&g_buttons, removed);
        InterlockedIncrement64(&g_xcount);
    }
}

uint64_t sdlAfter(uint64_t value, uint64_t* slot) {
    const Return saved = g_returns[--g_depth];
    *slot = saved.address;
    if ((value & 0xFF) != 0 && (active() & saved.state)) {
        InterlockedOr(&g_buttons, static_cast<LONG>(saved.state));
        InterlockedIncrement64(&g_scount);
        return 0;
    }
    return value;
}

bool readable(uintptr_t at, size_t len) {
    MEMORY_BASIC_INFORMATION m{};
    if (!at || VirtualQuery(reinterpret_cast<const void*>(at), &m, sizeof m) != sizeof m)
        return false;
    return m.State == MEM_COMMIT && !(m.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
           at - reinterpret_cast<uintptr_t>(m.BaseAddress) <= m.RegionSize &&
           len <= m.RegionSize - (at - reinterpret_cast<uintptr_t>(m.BaseAddress));
}

bool matches(const Site& s) {
    return s.bytes && s.len >= 8 && s.len <= 16 && !(s.entry & 7) &&
           readable(s.entry, s.len) &&
           std::memcmp(reinterpret_cast<const void*>(s.entry), s.bytes, s.len) == 0;
}

bool refuse(char* why, int cap, const char* text) {
    if (why && cap > 0) std::snprintf(why, cap, "LSW: LB/X/B game-read mask unavailable: %s", text);
    return false;
}

}  // namespace

bool attachAt(const Site& xinput, const Site& sdl, char* why, int cap) {
    if (why && cap > 0) why[0] = 0;
    if (g_xinput.entry && g_sdl.entry) return true;
    if (!matches(xinput) || !matches(sdl)) return refuse(why, cap, "detour bytes differ");
    g_xstub = hook::afterStub(xinputAfter);
    g_sstub = hook::afterValueStub(sdlAfter);
    if (!g_xstub || !g_sstub) return refuse(why, cap, "return stub allocation failed");
    std::memcpy(g_xbytes, xinput.bytes, xinput.len);
    std::memcpy(g_sbytes, sdl.bytes, sdl.len);
    if (!hook::hookEntry(xinput.entry, xinput.bytes, xinput.len, xinputBefore))
        return refuse(why, cap, "XInput detour refused");
    g_xinput = {xinput.entry, g_xbytes, xinput.len};
    if (!hook::hookEntry(sdl.entry, sdl.bytes, sdl.len, sdlBefore)) {
        uninstall();
        return refuse(why, cap, "SDL detour refused");
    }
    g_sdl = {sdl.entry, g_sbytes, sdl.len};
    InterlockedExchange64(&g_xcount, 0);
    InterlockedExchange64(&g_scount, 0);
    InterlockedExchange(&g_buttons, 0);
    return true;
}

bool install(char* why, int cap) {
    if (g_xinput.entry && g_sdl.entry) return true;
    const uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"ViceHook.dll"));
    if (!readable(base, sizeof(IMAGE_DOS_HEADER))) return refuse(why, cap, "ViceHook not loaded");
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || dos->e_lfanew > 0x100000)
        return refuse(why, cap, "invalid ViceHook image");
    const uintptr_t ntAddress = base + dos->e_lfanew;
    if (!readable(ntAddress, sizeof(IMAGE_NT_HEADERS64))) return refuse(why, cap, "invalid image header");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(ntAddress);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.TimeDateStamp != kViceHookStamp ||
        nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 || nt->OptionalHeader.SizeOfImage <= kSdlRva + sizeof kSdlBytes)
        return refuse(why, cap, "unsupported ViceHook build");
    // These are ViceHook's game-only detours, not its original-read trampolines.
    if (!readable(base + kXinputRva, sizeof kXinputBytes) ||
        !readable(base + kSdlRva, sizeof kSdlBytes) ||
        std::memcmp(reinterpret_cast<const void*>(base + kXinputRva), kXinputBytes, sizeof kXinputBytes) ||
        std::memcmp(reinterpret_cast<const void*>(base + kSdlRva), kSdlBytes, sizeof kSdlBytes))
        return refuse(why, cap, "unsupported or already changed pad detours");
    return attachAt({base + kXinputRva, kXinputBytes, 10}, {base + kSdlRva, kSdlBytes, 10}, why, cap);
}

void arm(uint16_t buttons) {
    buttons &= input::kGameReadButtons;
    const uint64_t claim = buttons && g_xinput.entry && g_sdl.entry
        ? ((GetTickCount64() + kLeaseMs) << 16) | buttons : 0;
    InterlockedExchange64(&g_claim, static_cast<LONG64>(claim));
}

void uninstall() {
    arm(0);
    if (g_sdl.entry && hook::unhookEntry(g_sdl.entry, g_sdl.bytes, g_sdl.len)) g_sdl = {};
    if (g_xinput.entry && hook::unhookEntry(g_xinput.entry, g_xinput.bytes, g_xinput.len)) g_xinput = {};
}

Info info() {
    return {g_xinput.entry != 0 && g_sdl.entry != 0,
            static_cast<uint64_t>(InterlockedCompareExchange64(&g_xcount, 0, 0)),
            static_cast<uint64_t>(InterlockedCompareExchange64(&g_scount, 0, 0)),
            static_cast<uint16_t>(InterlockedCompareExchange(&g_buttons, 0, 0))};
}

}  // namespace lsw::padmask

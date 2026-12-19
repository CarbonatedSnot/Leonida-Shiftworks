// Leonida ShiftWorks - the ViceHook plugin.
//
// This is the only file that knows the game is a process with an overlay in it. Everything behind
// it - the detour on the gearbox update, the clutch model, the bindings, the screens - is written
// against plain structs so it can be tested on a host without the game, and this file is thin on
// purpose: register, read what the driver is doing, hand it over, draw what came back, give the
// controls back.
//
// Linked against SDK/lib/ViceHook.lib and built as ShiftWorks.asi.
//
// Six of the SDK's functions are recent enough that a loader sitting beside the game may not have
// them - VODKA ships ViceHook 0.3.3, whose export table is 27 names, and a named import it cannot
// resolve means a plugin that never loads, with nothing said about why. So those six are looked up
// at run time instead of imported, and each one has an answer for a layer that cannot give it. See
// `Late` below.
#include <windows.h>
#include <xinput.h>  // only for the button bits: getPadState reports the XInput layout

#include <cstdint>
#include <cstdio>
#include <cstring>

#include <main.h>

#include "lsw_bridge.h"
#include "lsw_cfg.h"
#include "lsw_input.h"
#include "lsw_loop.h"
#include "lsw_nat.h"
#include "lsw_padmask.h"
#include "lsw_ui.h"

namespace {

using namespace lsw;

constexpr DWORD kBootWaitMs = 1500;  // the layer's own thread has to be up before it answers

// Pad buttons reach the keyboard handler as VK_GAMEPAD_* as well as through getPadState. They are
// kept out of the key table on purpose: a controller press that also counted as a key would answer
// to a keyboard binding, and §6 wants one device driving at a time, with the triggers' depth intact.
constexpr DWORD kVkPadFirst = 0xC3;  // VK_GAMEPAD_A
constexpr DWORD kVkPadLast = 0xD7;   // VK_GAMEPAD_RIGHT_THUMBSTICK_DOWN

HMODULE g_self = nullptr;
volatile LONG g_init = 0;
bool g_started = false;

uint8_t g_keys[256] = {0};
DWORD g_lastTick = 0;

cfg::Store g_store;
cfg::Settings g_set;
input::Map g_map;
loop::Loop g_loop(g_set, g_map, g_store);
char g_ini[MAX_PATH] = "";

// The functions that may not be there, and what happens when they are not.
struct Late {
    int (*getLogPath)(char*, int) = nullptr;
    int (*getGameBuildName)(char*, int) = nullptr;
    float (*getTextWidth)(const char*, float) = nullptr;
    void (*drawLine)(float, float, float, float, float, uint32_t) = nullptr;
    void (*blockGameKey)(int) = nullptr;
    void (*unloadHandlerRegister)(HMODULE, void (*)()) = nullptr;
    int missing = 0;
};

Late g_late;

// ViceHook is already in the process - this module imports it - so the handle is there to ask.
void loadLate() {
    const HMODULE vh = GetModuleHandleW(L"ViceHook.dll");
    if (vh == nullptr) {
        g_late.missing = 6;
        return;
    }
    g_late.getLogPath =
        reinterpret_cast<decltype(g_late.getLogPath)>(GetProcAddress(vh, "getLogPath"));
    g_late.getGameBuildName =
        reinterpret_cast<decltype(g_late.getGameBuildName)>(GetProcAddress(vh, "getGameBuildName"));
    g_late.getTextWidth =
        reinterpret_cast<decltype(g_late.getTextWidth)>(GetProcAddress(vh, "getTextWidth"));
    g_late.drawLine =
        reinterpret_cast<decltype(g_late.drawLine)>(GetProcAddress(vh, "drawLine"));
    g_late.blockGameKey =
        reinterpret_cast<decltype(g_late.blockGameKey)>(GetProcAddress(vh, "blockGameKey"));
    g_late.unloadHandlerRegister = reinterpret_cast<decltype(g_late.unloadHandlerRegister)>(
        GetProcAddress(vh, "unloadHandlerRegister"));
    g_late.missing = !g_late.getLogPath + !g_late.getGameBuildName + !g_late.getTextWidth +
                     !g_late.drawLine + !g_late.blockGameKey + !g_late.unloadHandlerRegister;
}

// --- the drawing adapter ------------------------------------------------------------------------
// ui paints with 0xAARRGGBB, the overlay takes 0xRRGGBBAA, and an alpha of 0 there means skip.

uint32_t toOverlay(uint32_t argb) {
    const uint32_t a = (argb >> 24) & 0xFFu;
    return ((argb & 0x00FFFFFFu) << 8) | a;
}

void pRect(void*, const ui::Rect& r, uint32_t argb) {
    drawRect(r.x, r.y, r.w, r.h, toOverlay(argb));
}

void pLine(void*, float x1, float y1, float x2, float y2, float thick, uint32_t argb) {
    if (g_late.drawLine) {
        g_late.drawLine(x1, y1, x2, y2, thick, toOverlay(argb));
        return;
    }
    // Every line the screens draw is flat or upright, so a thin box is the same pixels. A diagonal
    // would not be, and there is none: the frame's four edges and one separator under the title.
    const uint32_t c = toOverlay(argb);
    if (x1 == x2)
        drawRect(x1 - thick * 0.5f, y1 < y2 ? y1 : y2, thick, (y2 > y1 ? y2 - y1 : y1 - y2), c);
    else
        drawRect(x1 < x2 ? x1 : x2, y1 - thick * 0.5f, (x2 > x1 ? x2 - x1 : x1 - x2), thick, c);
}

void pText(void*, float x, float y, float size, ui::Align align, const char* s, uint32_t argb) {
    drawText(s, x, y, size, toOverlay(argb), static_cast<int>(align));
}

float pWidth(void*, const char* s, float size) { return g_late.getTextWidth(s, size); }

// --- the baked chrome ----------------------------------------------------------------------------

// The plate's curves come in as pictures, because the overlay has no curve in it: drawRect can only
// approach one, and at the sizes this plate is drawn at the approach is what reads as a staircase.
// createTexture and drawImage are both in the export table of the ViceHook this runs on, which is what makes
// it possible at all - the twenty-five shapes tools/make-chrome.py writes are loaded the first time a frame asks
// for one and kept by name.
//
// What no host test can settle is whether this build composites a PNG's alpha or paints its box. So a lookup
// that fails - no folder, no file, a colour off the palette, an id of -1 - leaves the ui drawing that shape
// out of rectangles, and the line below says which of the two the frame ended up with.
struct ChromeSlot {
    char key[40];
    int id;
};
// Twenty-five shapes in twelve colours is every key a session can name, with room for the shape names to grow
// before the table does. The layer keeps sixty-four decoded and re-decodes one that fell out when it is drawn
// again, so a driver who cycles the colour row a lot costs a little work on the first frame back rather than a
// wrong picture.
ChromeSlot g_chrome[320];
constexpr int kChromeMax = static_cast<int>(sizeof g_chrome / sizeof g_chrome[0]);
int g_chromeN = 0;
char g_chromeDir[MAX_PATH] = "";
bool g_chromeTried = false;

// The sprite files are baked in the eight colours a colour row can be set to, the three a settings file written
// before the palette existed can hold, and the one grey the shifter is machined in, because drawImage has no
// tint. Anything else has no picture to show, and the caller falls back to bands.
bool bakedColour(uint32_t argb) {
    const uint32_t rgb = argb & 0x00FFFFFFu;
    for (int i = 0; i < 8; ++i)
        if ((ui::kPalette[i] & 0x00FFFFFFu) == rgb) return true;
    static const uint32_t kLegacy[] = {0x000C0F13u, 0x002CE0C8u, 0x00FF6E9Cu};
    for (int i = 0; i < 3; ++i)
        if (kLegacy[i] == rgb) return true;
    return rgb == (ui::kGateMetal & 0x00FFFFFFu);
}

int pChrome(void*, const char* kind, uint32_t argb) {
    if (!bakedColour(argb) || g_chromeDir[0] == 0 || g_chromeN >= kChromeMax) return -1;
    char key[40];
    std::snprintf(key, sizeof key, "%s-%02X%02X%02X", kind, (argb >> 16) & 0xFFu,
                  (argb >> 8) & 0xFFu, argb & 0xFFu);
    for (int i = 0; i < g_chromeN; ++i)
        if (std::strcmp(g_chrome[i].key, key) == 0) return g_chrome[i].id;
    char path[MAX_PATH + 64];
    std::snprintf(path, sizeof path, "%s\\lsw-chrome\\lsw-%s.png", g_chromeDir, key);
    int id = -1;
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) {
        const int got = createTexture(path);
        id = got >= 0 ? got : -1;
    }
    std::strncpy(g_chrome[g_chromeN].key, key, sizeof g_chrome[g_chromeN].key - 1);
    g_chrome[g_chromeN].key[sizeof g_chrome[g_chromeN].key - 1] = 0;
    g_chrome[g_chromeN].id = id;
    ++g_chromeN;
    if (!g_chromeTried) {
        g_chromeTried = true;
        char line[MAX_PATH + 96];
        std::snprintf(line, sizeof line,
                      id >= 0 ? "LSW: chrome: %s is drawn from a baked curve, texture %d"
                              : "LSW: chrome: no %s - the plate is drawn from stacked rectangles",
                      id >= 0 ? key : "lsw-chrome", id);
        logLine(line);
    }
    return id;
}

void pImage(void*, int tex, const ui::Rect& r, float opacity) {
    if (r.w <= 0.0f || r.h <= 0.0f) return;  // a zero-size box is nothing to stretch a picture over
    drawImage(tex, r.x, r.y, r.w, r.h, opacity < 0.0f ? 0.0f : (opacity > 1.0f ? 1.0f : opacity));
}

ui::Painter painter() {
    ui::Painter p;
    p.rect = &pRect;
    p.line = &pLine;
    p.text = &pText;
    // Left null when the layer cannot measure: the screens then fall back to their own half-an-em
    // estimate, which is what the overlay's font actually measures, and the gauge loses its
    // right-alignment rather than losing its numbers.
    p.width = g_late.getTextWidth ? &pWidth : nullptr;
    // And null when the driver has turned the baked chrome off, which is the valve for the case the host
    // tests cannot cover: an image path that draws, but not the way the picture was made.
    if (g_set.hud.chrome) {
        p.chrome = &pChrome;
        p.image = &pImage;
    }
    return p;
}

// --- the driver's hands -------------------------------------------------------------------------

input::PadRaw padNow() {
    input::PadRaw out;
    VhPad pad;
    std::memset(&pad, 0, sizeof pad);
    if (!getPadState(&pad)) return out;  // no pad: the keyboard answers, and nothing is claimed
    out.present = true;
    struct Bit {
        WORD src;
        uint32_t dst;
    };
    static constexpr Bit kBits[] = {
        {XINPUT_GAMEPAD_DPAD_UP, input::kPadUp},
        {XINPUT_GAMEPAD_DPAD_DOWN, input::kPadDown},
        {XINPUT_GAMEPAD_DPAD_LEFT, input::kPadLeft},
        {XINPUT_GAMEPAD_DPAD_RIGHT, input::kPadRight},
        {XINPUT_GAMEPAD_START, input::kPadMenu},
        {XINPUT_GAMEPAD_BACK, input::kPadView},
        {XINPUT_GAMEPAD_LEFT_THUMB, input::kPadLS},
        {XINPUT_GAMEPAD_RIGHT_THUMB, input::kPadRS},
        {XINPUT_GAMEPAD_A, input::kPadA},
        {XINPUT_GAMEPAD_B, input::kPadB},
        {XINPUT_GAMEPAD_X, input::kPadX},
        {XINPUT_GAMEPAD_Y, input::kPadY},
        {XINPUT_GAMEPAD_LEFT_SHOULDER, input::kPadLB},
        {XINPUT_GAMEPAD_RIGHT_SHOULDER, input::kPadRB},
    };
    for (const Bit& b : kBits)
        if (pad.buttons & b.src) out.buttons = static_cast<uint16_t>(out.buttons | b.dst);
    out.lt = pad.leftTrigger / 255.0f;
    out.rt = pad.rightTrigger / 255.0f;
    // The sticks, as -1..1. Nothing LSW binds to them and nothing it writes touches them (§3's steering
    // and camera are never taken), but a frame with one deflected is not evidence about what a button turns
    // into: the layer's look keys move with it, and a pair learned from that frame takes the wrong key.
    out.lx = pad.thumbLX / 32767.0f;
    out.ly = pad.thumbLY / 32767.0f;
    out.rx = pad.thumbRX / 32767.0f;
    out.ry = pad.thumbRY / 32767.0f;
    return out;
}

void __stdcall onKeyboard(DWORD key, WORD, BYTE, BOOL, BOOL, BOOL, BOOL isUpNow) {
    if (key >= 256) return;
    if (key >= kVkPadFirst && key <= kVkPadLast) return;
    g_keys[key] = isUpNow ? 0 : 1;
}

// --- what the game must not see ------------------------------------------------------------------

void applyBlocked(const loop::Blocked& b) {
    padmask::arm(b.maskPad);
    uint32_t what = 0;
    if (b.keyboard) what |= VH_BLOCK_KEYBOARD;
    if (b.padNav) what |= VH_BLOCK_PAD_NAV;
    if (what) blockGameInput(what);  // it lapses on its own, so it is asked for every frame
    // The same lapse is what makes the ask safe to leave: a key is kept for the frame it was asked in and
    // the game has it again on the next one, so letting go, closing a screen and unloading each restore it
    // by stopping (§4). Where the export is older than this plugin - the ViceHook it ships on - the keys a
    // driver bound to the keyboard reach the game as well, and the frame's blank is the only lever; the
    // dashboard says which of the two is in play.
    if (g_late.blockGameKey) {
        for (int i = 0; i < b.nKeys; ++i) g_late.blockGameKey(static_cast<int>(b.keys[i]));
    }
}

bool canBlockKey(void*) { return g_late.blockGameKey != nullptr; }
uint16_t canMaskPad(void*) { return padmask::info().installed ? input::kGameReadButtons : 0; }

// --- settings ------------------------------------------------------------------------------------

// getLogPath names a file; the settings live beside it. A layer that cannot say where its log went
// still has this plugin's own path, and the .ini belongs next to the .asi that reads it.
void folderOfLog(char* out, int cap) {
    out[0] = 0;
    char path[MAX_PATH * 2] = "";
    if (g_late.getLogPath) {
        if (g_late.getLogPath(path, static_cast<int>(sizeof path)) <= 0) path[0] = 0;
    } else if (GetModuleFileNameA(g_self, path, static_cast<DWORD>(sizeof path)) == 0) {
        return;
    }
    char* cut = nullptr;
    for (char* p = path; *p; ++p)
        if (*p == '\\' || *p == '/') cut = p;
    const size_t keep = cut ? static_cast<size_t>(cut - path) : 0;
    if (keep == 0 || keep >= sizeof path || static_cast<int>(keep) >= cap) return;
    std::memcpy(out, path, keep);
    out[keep] = 0;
}

void logSink(void*, const char* text) { logLine(text); }

bool saveSink(void*) { return g_store.saveFile(g_ini); }

// --- what the log has to prove ---------------------------------------------------------------------
// "I pressed it and nothing happened" is two different faults - the press never reached the plugin,
// or it reached it and the mod declined to act - and the frame says nothing about either one. These
// lines settle which it was, once each, so the next report needs no second run to decode.
bool g_sawKey = false;
bool g_sawPad = false;
bool g_sawManual = false;
uint16_t g_sawPadMask = 0;

void noteInput(const loop::In& in) {
    char line[160];
    const auto mask = padmask::info();
    constexpr int maskBits[] = {input::kPadLB, input::kPadX, input::kPadB};
    for (const int bit : maskBits) {
        if ((mask.buttons & bit) && !(g_sawPadMask & bit)) {
            g_sawPadMask |= static_cast<uint16_t>(bit);
            std::snprintf(line, sizeof line,
                          "LSW: %s masked on game reads (SDL %llu, XInput %llu); LSW still reads the raw button",
                          input::padName(bit), static_cast<unsigned long long>(mask.sdl),
                          static_cast<unsigned long long>(mask.xinput));
            logLine(line);
        }
    }
    if (!g_sawKey) {
        for (int k = 0; k < 256; ++k) {
            if (!in.keys[k]) continue;
            g_sawKey = true;
            std::snprintf(line, sizeof line, "LSW: the keyboard reaches it (first key 0x%02X)", k);
            logLine(line);
            break;
        }
    }
    if (!g_sawPad && (in.pad.buttons || in.pad.lt > 0.02f || in.pad.rt > 0.02f)) {
        g_sawPad = true;
        std::snprintf(line, sizeof line, "LSW: the pad reaches it (buttons 0x%04X, RT %.2f)",
                      static_cast<unsigned>(in.pad.buttons), in.pad.rt);
        logLine(line);
    }
    // The switch the whole mod hangs on, said out loud, because the gauge is the only other way a
    // driver has of finding out whether it took - and the gauge only draws once it has.
    const bool man = g_loop.manual();
    if (man != g_sawManual) {
        g_sawManual = man;
        std::snprintf(line, sizeof line,
                      "LSW: manual mode %s - gears are %s. The binding is pad L3, keyboard M.",
                      man ? "on" : "off", man ? "LSW's to pick" : "the game's again");
        logLine(line);
    }
}

// Whether a window of this process is the one Windows sends keys to. This module runs inside the game's
// process, so the pid comparison is the game's own window: no SDK call, no version question.
bool keysInHand() {
    const HWND fg = GetForegroundWindow();
    if (fg == nullptr) return true;  // no foreground at all: keep whatever the driver last told us
    DWORD pid = 0;
    if (GetWindowThreadProcessId(fg, &pid) == 0) return true;
    return pid == GetCurrentProcessId();
}

// --- the script fiber ----------------------------------------------------------------------------

// Which fiber is allowed to drive. init() has already raised the hook by the time the layer starts this,
// so `g_started` cannot tell a second fiber from the first on its own - and a fiber that parked the first
// time round would silently stop the mod reading input, drawing, or answering a key. Keys arrive on this
// same fiber, so a parked one is a dead keyboard and a dead pad at once.
bool g_fiberRuns = false;

void scriptMain() {
    if (!g_started || g_fiberRuns) {
        for (;;) scriptWait(0);  // a second fiber would only fight the first for the gearbox
    }
    g_fiberRuns = true;
    // A fiber that never runs and a fiber that runs and is refused look identical from outside: no
    // gauge, no reaction, nothing in the log. This line is the difference, and it is worth one call.
    logLine("LSW: the script fiber is running - keys, pad and the gauge are read from here");
    for (;;) {
        const DWORD now = GetTickCount();
        loop::In in;
        in.ms = static_cast<int>(now);
        in.seconds = g_lastTick == 0 ? 0.016f : static_cast<float>(now - g_lastTick) / 1000.0f;
        g_lastTick = now;
        in.pad = padNow();
        // A key whose release never arrived - the window changed hands mid-press - would stay down
        // forever, and a control that sticks is the one failure §2 will not allow. Keys only reach a
        // plugin while a window of this process holds the foreground, so a game that does not hold it
        // cannot be holding anything. Win32 is asked rather than the layer's gameInView(), which on a
        // build this old cannot be trusted to mean the same thing - and getting it wrong here silences
        // the whole keyboard, which is the worse of the two ways to be wrong.
        if (!keysInHand()) std::memset(g_keys, 0, sizeof g_keys);
        in.keys = g_keys;

        g_loop.frame(in);
        noteInput(in);
        applyBlocked(g_loop.blocked());
        g_loop.draw(painter());

        scriptWait(0);
    }
}

void onUnload() {
    // Runs on the script thread just before a reload, where natives still work: this is the only
    // place the car can be handed back properly - controls allowed, order withdrawn, hook out.
    padmask::uninstall();
    g_loop.stop();
    g_started = false;
    g_fiberRuns = false;  // the fiber this runs on is the one that was driving
}

void init() {
    if (InterlockedCompareExchange(&g_init, 1, 0) != 0) return;

    loadLate();  // before anything that might reach for a function this build does not have
    nat::useRealNatives();
    bridge::Api api;
    api.getGameBase = &getGameBase;
    api.getGameVersion = &getGameVersion;
    api.logLine = &logLine;
    bridge::setApi(api);

    char dir[MAX_PATH] = "";
    folderOfLog(dir, static_cast<int>(sizeof dir));
    std::strncpy(g_chromeDir, dir, sizeof g_chromeDir - 1);
    g_chromeDir[sizeof g_chromeDir - 1] = 0;  // where lsw-chrome\ is looked for, next to the .asi
    cfg::configPath(dir, g_ini, static_cast<int>(sizeof g_ini));
    if (!g_store.loadFile(g_ini)) {
        char line[MAX_PATH + 64];
        std::snprintf(line, sizeof line, "LSW: no settings file yet at %s", g_ini);
        logLine(line);
    }
    cfg::readStore(g_store, g_set, g_map);

    loop::Sinks sinks;
    sinks.ctx = nullptr;
    sinks.log = &logSink;
    sinks.save = &saveSink;
    sinks.keyBlock = &canBlockKey;
    sinks.padMask = &canMaskPad;
    g_loop.setSinks(sinks);

    char why[192] = "";
    if (!g_loop.start(why, static_cast<int>(sizeof why))) {
        g_started = false;
        logLine(why);
        showNotification(why);  // the driver pressed a button and nothing happened: say why
        return;
    }
    if (padmask::install(why, static_cast<int>(sizeof why)))
        logLine("LSW: LB/X/B game-read mask installed for ViceHook 0.3.3 (SDL + XInput); only eligible bindings armed while manual driving");
    else
        logLine(why);
    g_started = true;

    keyboardHandlerRegister(&onKeyboard);
    if (g_late.unloadHandlerRegister) g_late.unloadHandlerRegister(g_self, &onUnload);

    char line[320];
    char build[96] = "";
    if (g_late.getGameBuildName)
        g_late.getGameBuildName(build, static_cast<int>(sizeof build));
    else
        std::snprintf(build, sizeof build, "image stamp %lu",
                      static_cast<unsigned long>(bridge::info().peTimestamp));
    bridge::describeInfo(line, static_cast<int>(sizeof line));
    logLine(line);
    std::snprintf(line, sizeof line, "LSW: take control. shift your way. (%s, hook %u.%u.%u)", build,
                  getHookVersion() >> 16, (getHookVersion() >> 8) & 0xFF, getHookVersion() & 0xFF);
    logLine(line);
    if (g_late.missing) {
        std::snprintf(line, sizeof line,
                      "LSW: this ViceHook build is missing %d of the 6 optional functions: the gauge "
                      "estimates text widths, keys are blocked as a whole keyboard, and a plugin "
                      "reload gives the car back on unload instead",
                      g_late.missing);
        logLine(line);
    }
}

DWORD WINAPI boot(LPVOID) {
    // DllMain holds the loader lock, so the SDK calls happen here instead.
    Sleep(kBootWaitMs);
    init();
    scriptRegister(g_self, &scriptMain);
    return 0;
}

}  // namespace

extern "C" __declspec(dllexport) void ViceHookOnLoad() {
    // The same entry point on a reload, when DllMain does not run again.
    init();
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID*) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        g_self = module;
        if (CreateThread(nullptr, 0, &boot, nullptr, 0, nullptr) == nullptr) init();
    } else if (reason == DLL_PROCESS_DETACH) {
        // No natives here: the reload handler above already gave the car back when it could. This is
        // only the patch, which needs nothing but the bytes it saved.
        padmask::uninstall();
        if (bridge::info().installed) bridge::uninstall();
        std::memset(g_keys, 0, sizeof g_keys);
        if (g_ini[0] && g_started) g_store.saveFile(g_ini);
    }
    return TRUE;
}

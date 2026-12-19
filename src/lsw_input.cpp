#include "lsw_input.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace lsw::input {
namespace {

// Windows virtual-key codes, spelled out so this file needs no platform header.
constexpr uint16_t kVkPrior = 0x21, kVkNext = 0x22, kVkHome = 0x24, kVkDelete = 0x2E;
constexpr uint16_t kVkLControl = 0xA2;
constexpr uint16_t kVk0 = 0x30;
constexpr int kMaxMods = 2;
constexpr float kTriggerPress = 0.30f;  // how far a trigger must be in to count as pressed

bool bound(const Chord& c) { return c.pad != kPadNone || c.key != 0; }

float approach(float v, float target, float step) {
    if (v < target) return v + step > target ? target : v + step;
    return v - step < target ? target : v - step;
}

// Gathers the controls the game must not see this frame.
struct Steal {
    uint16_t pad = 0;
    uint16_t keys[8];
    int n = 0;
    void add(const Chord& c) {
        if (c.pad != kPadNone && c.pad < kPadLT) pad |= static_cast<uint16_t>(c.pad);
        if (c.key != 0) {
            for (int i = 0; i < n; ++i)
                if (keys[i] == c.key) return;
            if (n < 8) keys[n++] = c.key;
        }
    }
};

}  // namespace

const char* nameOf(Fn f) {
    switch (f) {
        case Fn::kManual: return "manual";
        case Fn::kClutch: return "clutch";
        case Fn::kUp: return "shift_up";
        case Fn::kDown: return "shift_down";
        case Fn::kGear1: return "gear_1";
        case Fn::kGear2: return "gear_2";
        case Fn::kGear3: return "gear_3";
        case Fn::kGear4: return "gear_4";
        case Fn::kGear5: return "gear_5";
        case Fn::kGear6: return "gear_6";
        case Fn::kGear7: return "gear_7";
        case Fn::kGear8: return "gear_8";
        case Fn::kNeutral: return "neutral";
        case Fn::kReverse: return "reverse";
        case Fn::kThrottle: return "throttle";
        case Fn::kBrake: return "brake";
        case Fn::kRestart: return "restart";
        case Fn::kMenu: return "menu";
        case Fn::kHud: return "hud";
        default: return "?";
    }
}

// What a screen calls it. nameOf is the key in the settings file and cannot change without
// orphaning a driver's bindings; this is the row label, and it is allowed to read like English.
const char* labelOf(Fn f) {
    switch (f) {
        case Fn::kManual: return "manual mode";
        case Fn::kClutch: return "clutch";
        case Fn::kUp: return "shift up";
        case Fn::kDown: return "shift down";
        case Fn::kGear1: return "gear 1";
        case Fn::kGear2: return "gear 2";
        case Fn::kGear3: return "gear 3";
        case Fn::kGear4: return "gear 4";
        case Fn::kGear5: return "gear 5";
        case Fn::kGear6: return "gear 6";
        case Fn::kGear7: return "gear 7";
        case Fn::kGear8: return "gear 8";
        case Fn::kNeutral: return "neutral";
        case Fn::kReverse: return "reverse";
        case Fn::kThrottle: return "throttle, keyboard driving";
        case Fn::kBrake: return "brake, keyboard driving";
        case Fn::kRestart: return "restart after a stall";
        case Fn::kMenu: return "open these screens";
        case Fn::kHud: return "hide the gauge";
        default: return "a control";
    }
}

bool fnNamed(const char* name, Fn& out) {
    for (int i = 0; i < static_cast<int>(Fn::kCount); ++i)
        if (std::strcmp(nameOf(static_cast<Fn>(i)), name) == 0) {
            out = static_cast<Fn>(i);
            return true;
        }
    return false;
}

const char* padName(int bit) {
    switch (bit) {
        case kPadMenu: return "menu";
        case kPadView: return "view";
        case kPadA: return "a";
        case kPadB: return "b";
        case kPadX: return "x";
        case kPadY: return "y";
        case kPadUp: return "dpad_up";
        case kPadDown: return "dpad_down";
        case kPadLeft: return "dpad_left";
        case kPadRight: return "dpad_right";
        case kPadLB: return "lb";
        case kPadRB: return "rb";
        case kPadLS: return "l3";
        case kPadRS: return "r3";
        case kPadLT: return "lt";
        case kPadRT: return "rt";
        default: return "none";
    }
}

bool padNamed(const char* name, int& bit) {
    for (int i = 0; i < kPadCount; ++i)
        if (std::strcmp(padName(kPadBits[i]), name) == 0) {
            bit = kPadBits[i];
            return true;
        }
    return false;
}

bool sameChord(const Chord& x, const Chord& y) {
    if (!bound(x) || !bound(y)) return false;
    if (x.pad != y.pad || x.key != y.key) return false;
    for (int i = 0; i < kMaxMods; ++i)
        if (x.mods[i] != y.mods[i]) return false;
    return true;
}

// The pad chords a function carried in an earlier layout, newest generation first, for a settings file
// that can still name them. A file holding one of these is a file where the driver never touched the
// button, so the current default can take its place - and every generation has to be offered, because
// a layout-1 file upgrading straight to the newest one still has to be recognised as untouched.
int legacyPadChords(Fn f, Chord* out, int max) {
    int n = 0;
    const auto add = [&](int main, int mod) {
        if (n >= max) return;
        Chord c;
        c.pad = main;
        c.mods[0] = mod;
        c.holdThroughMs = 250;
        out[n++] = c;
    };
    switch (f) {
    case Fn::kUp:
        add(kPadX, 0);
        break;
    case Fn::kDown:
        add(kPadB, 0);
        break;
    case Fn::kClutch:
        add(kPadRB, 0);  // layout 3, the generation that moved the pedal to the right shoulder
        add(kPadLB, 0);  // layout 1, which is where it comes back to
        break;
    case Fn::kReverse:
        add(kPadX, kPadLB);  // layout 3, reverse with the pedal shoulder held
        add(kPadX, kPadRB);  // layout 1, and the default again
        add(kPadB, kPadRB);
        break;
    default:
        break;
    }
    return n;
}

void Map::loadDefaults() {
    std::memset(binds_, 0, sizeof(binds_));
    reset();

    auto pad = [](int main, int mod, bool toggle, bool analog, int holdThrough) {
        Chord c;
        c.pad = main;
        c.mods[0] = mod;
        c.toggle = toggle;
        c.analog = analog;
        c.holdThroughMs = holdThrough;
        return c;
    };
    auto key = [](uint16_t vk, bool toggle) {
        Chord c;
        c.key = vk;
        c.toggle = toggle;
        return c;
    };

    // §6's suggested pad layout, with two corrections from the game itself. Y is how a driver gets in
    // and out of a car, so a mod that takes it cannot be trusted with a vehicle: the switch sits on L3
    // instead - the horn while seated - and keeps that meaning for a hold, so a tap switches manual
    // mode and a press held past the window honks. B is the upshift and X the downshift, because B is
    // the button a thumb is already resting on. The pedal is back on LB, the shoulder §6 asked for:
    // a bound button's game key is taken for the frames its button is in LSW's hand, which is the
    // lever that was missing when the clutch was moved to RB for good. Reverse rides on the downshift
    // with the other shoulder, and so does a screen change - neither can borrow the pedal's.
    bind(Fn::kManual).pad = pad(kPadLS, 0, true, false, 500);
    bind(Fn::kClutch).pad = pad(kPadLB, 0, false, false, 0);
    bind(Fn::kUp).pad = pad(kPadB, 0, false, false, 250);
    bind(Fn::kDown).pad = pad(kPadX, 0, false, false, 250);
    bind(Fn::kNeutral).pad = pad(kPadA, 0, false, false, 250);  // A is the handbrake: a tap
                                                                 // finds neutral, a hold parks
    bind(Fn::kReverse).pad = pad(kPadX, kPadRB, false, false, 0);
    bind(Fn::kThrottle).pad = pad(kPadRT, 0, false, true, 0);
    bind(Fn::kBrake).pad = pad(kPadLT, 0, false, true, 0);
    bind(Fn::kMenu).pad = pad(kPadView, 0, true, false, 0);
    // Starting the engine after a stall is driving, so it gets a pad button of its own: the
    // d-pad is free while driving and belongs to the menu once a screen is open.
    bind(Fn::kRestart).pad = pad(kPadUp, 0, false, false, 0);

    // F6 stays clear of ViceMenu's F4 and the plugin-reload key, Insert.
    bind(Fn::kManual).kb = key('M', true);
    bind(Fn::kClutch).kb = key(kVkLControl, false);
    bind(Fn::kUp).kb = key(kVkPrior, false);
    bind(Fn::kDown).kb = key(kVkNext, false);
    bind(Fn::kNeutral).kb = key(kVkHome, false);
    bind(Fn::kReverse).kb = key(kVkDelete, false);
    bind(Fn::kThrottle).kb = key('T', false);
    bind(Fn::kBrake).kb = key('G', false);
    bind(Fn::kMenu).kb = key(0x75, true);
    bind(Fn::kHud).kb = key(0x77, true);
    bind(Fn::kRestart).kb = key('R', false);
    for (int g = 0; g < 8; ++g)
        bind(static_cast<Fn>(static_cast<int>(Fn::kGear1) + g)).kb =
            key(static_cast<uint16_t>(kVk0 + 1 + g), false);
}

void Map::reset() {
    for (auto& s : state_) {
        // Whatever is still physically in has to be released before LSW picks it up
        // again, otherwise the reset alone would read as a fresh press.
        s.waitingRelease = s.padDown || s.keyDown || s.down;
        s.down = false;
        s.fired = false;
        s.latched = false;
        s.sinceDown = 0;
        s.suppressed = false;
        s.padDown = false;
        s.keyDown = false;
        s.axis = 0;
    }
    lastMs_ = -1;
    axisThrottle_ = 0;
    axisBrake_ = 0;
}

bool Map::chordDown(const Chord& c, const PadRaw& pad, const uint8_t* keys, float* axis) const {
    if (!bound(c)) return false;

    bool mainDown = false;
    float mainAxis = 0;
    if (c.pad == kPadRT) {
        mainAxis = pad.rt;
        mainDown = pad.rt > kTriggerPress;
    } else if (c.pad == kPadLT) {
        mainAxis = pad.lt;
        mainDown = pad.lt > kTriggerPress;
    } else if (c.pad != kPadNone && c.pad < kKbBase) {
        mainDown = (pad.buttons & c.pad) != 0;
        mainAxis = mainDown ? 1.0f : 0.0f;
    } else if (c.key != 0 && keys) {
        mainDown = keys[c.key & 0xFF] != 0;
        mainAxis = mainDown ? 1.0f : 0.0f;
    }
    if (!mainDown) return false;

    for (int i = 0; i < kMaxMods; ++i) {
        const int mod = c.mods[i];
        if (mod == 0) continue;
        bool held = false;
        if (mod >= kKbBase) held = keys != nullptr && keys[mod & 0xFF] != 0;
        else if (mod == kPadRT) held = pad.rt > kTriggerPress;
        else if (mod == kPadLT) held = pad.lt > kTriggerPress;
        else held = (pad.buttons & mod) != 0;
        if (!held) return false;
    }
    if (axis) *axis = c.analog ? mainAxis : 1.0f;
    return true;
}

Map::Out Map::poll(int ms, const PadRaw& pad, const uint8_t* keys, int deviceForced) {
    Out out;
    const int dt = lastMs_ < 0 ? 16 : (ms > lastMs_ ? ms - lastMs_ : 0);
    lastMs_ = ms;
    const float dts = dt / 1000.0f;
    if (deviceForced >= 0) device_ = static_cast<Device>(deviceForced);

    // Which device the driver is on: the last one to press something, but never a
    // handover in the middle of a control that is being held.
    bool padEdge = false, keyEdge = false;
    int padHeld = 0, keyHeld = 0;
    for (int i = 0; i < static_cast<int>(Fn::kCount); ++i) {
        Slot& s = state_[i];
        float axis = 0;
        bool pd = chordDown(binds_[i].pad, pad, keys, &axis);
        bool kd = chordDown(binds_[i].kb, pad, keys, &axis);
        if (s.waitingRelease) {
            if (!pd && !kd) s.waitingRelease = false;
            else { pd = kd = false; }  // carried across a reset: not a press
        }
        if (pd && !s.padDown) padEdge = true;
        if (kd && !s.keyDown) keyEdge = true;
        s.padDown = pd;
        s.keyDown = kd;
        if (pd) ++padHeld;
        if (kd) ++keyHeld;
    }
    if (padEdge && keyHeld == 0) device_ = Device::kPad;
    else if (keyEdge && padHeld == 0) device_ = Device::kKeyboard;

    Steal driving;  // only taken while manual mode is on
    Steal always;   // the overlay's own keys, always
    bool manualOn = false;

    for (int i = 0; i < static_cast<int>(Fn::kCount); ++i) {
        const Fn f = static_cast<Fn>(i);
        Slot& s = state_[i];
        const Bind& b = binds_[i];

        // The device in use wins, so one function bound on both is not a clash.
        const Chord* use = nullptr;
        if (device_ == Device::kPad && bound(b.pad)) use = &b.pad;
        else if (bound(b.kb)) use = &b.kb;
        else if (bound(b.pad)) use = &b.pad;
        if (use == nullptr) continue;

        float axis = 0;
        const bool nowDown =
            s.waitingRelease ? false : chordDown(*use, pad, keys, &axis);
        const bool rising = nowDown && !s.down;
        const bool falling = !nowDown && s.down;
        s.down = nowDown;
        s.sinceDown = nowDown ? s.sinceDown + dt : 0;
        if (rising) out.rising = true;
        if (falling) s.fired = false;

        if (use->toggle && use->holdThroughMs > 0) {
            // The switch flips the moment the button is in. It used to flip on the way out, and only for a
            // press that ended inside the window, so a driver who leaned on L3 for a beat too long was told
            // nothing at all - and a stick click held half a second is the normal way to press it. The window
            // keeps its other job: past it the control goes back to the game, so leaning on it still honks.
            // What that costs is that a honk also changes the mode, which is the smaller of the two failures,
            // because the mode shows on the plate and a horn does not.
            if (rising) s.latched = !s.latched;
            s.suppressed = s.down && s.sinceDown <= use->holdThroughMs;
        } else if (use->toggle) {
            if (rising) s.latched = !s.latched;
            s.suppressed = s.down;  // a toggle is ours the whole time it is pressed
        } else if (s.down && use->holdThroughMs > 0 && s.sinceDown > use->holdThroughMs) {
            s.suppressed = false;  // held too long: give the control back mid-press
        } else {
            s.suppressed = s.down;
        }

        const bool active = use->toggle ? s.latched : s.down;
        const bool momentary = f != Fn::kManual && f != Fn::kClutch && f != Fn::kThrottle &&
                               f != Fn::kBrake && f != Fn::kMenu && f != Fn::kHud;

        if (f == Fn::kManual) manualOn = active;
        else if (f == Fn::kClutch) {
            if (active) out.clutch = use->analog ? axis : 1.0f;
        } else if (f == Fn::kThrottle) {
            if (use->pad == kPadRT || use->pad == kPadLT) axisThrottle_ = axis;
            else axisThrottle_ = approach(axisThrottle_, s.down ? 1.0f : 0.0f, keyRate * dts);
            out.throttle = axisThrottle_;
        } else if (f == Fn::kBrake) {
            if (use->pad == kPadLT || use->pad == kPadRT) axisBrake_ = axis;
            else axisBrake_ = approach(axisBrake_, s.down ? 1.0f : 0.0f, keyRate * dts);
            out.brake = axisBrake_;
        } else if (f == Fn::kMenu) {
            if (rising) out.menu = true;
        } else if (f == Fn::kHud) {
            if (rising) out.hud = true;
        } else if (momentary && rising && !s.fired) {
            s.fired = true;
            switch (f) {
                case Fn::kUp: out.action = sim::Action::kUp; break;
                case Fn::kDown: out.action = sim::Action::kDown; break;
                case Fn::kNeutral: out.action = sim::Action::kNeutral; break;
                case Fn::kReverse: out.action = sim::Action::kReverse; break;
                case Fn::kRestart: out.action = sim::Action::kRestart; out.restart = true; break;
                case Fn::kGear1: out.action = sim::Action::kGear; out.gear = 1; break;
                case Fn::kGear2: out.action = sim::Action::kGear; out.gear = 2; break;
                case Fn::kGear3: out.action = sim::Action::kGear; out.gear = 3; break;
                case Fn::kGear4: out.action = sim::Action::kGear; out.gear = 4; break;
                case Fn::kGear5: out.action = sim::Action::kGear; out.gear = 5; break;
                case Fn::kGear6: out.action = sim::Action::kGear; out.gear = 6; break;
                case Fn::kGear7: out.action = sim::Action::kGear; out.gear = 7; break;
                case Fn::kGear8: out.action = sim::Action::kGear; out.gear = 8; break;
                default: break;
            }
        }

        if (use == &b.pad && (use->pad & kGameReadButtons) && !s.waitingRelease &&
            (use->holdThroughMs == 0 || s.sinceDown <= use->holdThroughMs)) {
            // Arm before the next physical press reaches the game's read.
            PadRaw candidate = pad;
            candidate.buttons |= static_cast<uint16_t>(use->pad);
            if (chordDown(*use, candidate, keys, nullptr))
                out.capturePad |= static_cast<uint16_t>(use->pad);
        }
        if (use == &b.pad && s.down) out.usedPad = true;
        if (use == &b.kb && s.down) out.usedKeys = true;

        if (s.suppressed) {
            if (f == Fn::kMenu || f == Fn::kHud) always.add(*use);
            else driving.add(*use);
        }
    }

    out.manual = manualOn;
    out.suppressPad = always.pad | (manualOn ? driving.pad : 0);
    for (int i = 0; i < always.n; ++i) out.suppressKey[out.suppressKeys++] = always.keys[i];
    if (manualOn)
        for (int i = 0; i < driving.n && out.suppressKeys < 8; ++i)
            out.suppressKey[out.suppressKeys++] = driving.keys[i];

    return out;
}

bool Map::conflict(Fn& a, Fn& b, const char** why) const {
    for (int i = 0; i < static_cast<int>(Fn::kCount); ++i)
        for (int j = i + 1; j < static_cast<int>(Fn::kCount); ++j) {
            if (sameChord(binds_[i].pad, binds_[j].pad)) {
                a = static_cast<Fn>(i);
                b = static_cast<Fn>(j);
                *why = "the same pad button is bound twice";
                return true;
            }
            if (sameChord(binds_[i].kb, binds_[j].kb)) {
                a = static_cast<Fn>(i);
                b = static_cast<Fn>(j);
                *why = "the same key is bound twice";
                return true;
            }
        }
    return false;
}

bool Map::takenBy(Fn f, const Chord& c, Device dev) const {
    for (int i = 0; i < static_cast<int>(Fn::kCount); ++i) {
        if (i == static_cast<int>(f)) continue;
        if (dev == Device::kPad ? sameChord(binds_[i].pad, c) : sameChord(binds_[i].kb, c)) return true;
    }
    return false;
}

// --- naming, for the binding screens and the settings file ------------------------------

namespace {

struct KeyWord {
    uint16_t vk;
    const char* word;
};

const KeyWord kKeyWords[] = {
    {0x20, "space"},     {0x0D, "enter"},     {0x09, "tab"},      {0x1B, "esc"},
    {0x08, "backspace"}, {0x26, "up"},        {0x28, "down"},     {0x25, "left"},
    {0x27, "right"},     {0x2D, "insert"},    {0x2E, "del"},      {0x24, "home"},
    {0x23, "end"},       {0x21, "pgup"},      {0x22, "pgdn"},     {0xA0, "lshift"},
    {0xA1, "rshift"},    {0xA2, "lctrl"},     {0xA3, "rctrl"},    {0xA4, "lalt"},
    {0xA5, "ralt"},      {0x14, "caps"},      {0x13, "pause"},    {0xBC, "comma"},
    {0xBE, "period"},    {0xBF, "slash"},     {0xBA, "semicolon"}, {0xDE, "quote"},
    {0xDC, "backslash"}, {0xDB, "lbracket"},  {0xDD, "rbracket"}, {0xC0, "backtick"},
    {0xBD, "minus"},     {0xBB, "equals"},    {0x6A, "npmul"},    {0x6B, "npadd"},
    {0x6D, "npsub"},     {0x6F, "npdiv"},
};

void lower(const char* in, char* out, int cap) {
    int i = 0;
    for (; in[i] && i + 1 < cap; ++i)
        out[i] = (in[i] >= 'A' && in[i] <= 'Z') ? static_cast<char>(in[i] - 'A' + 'a') : in[i];
    out[i] = 0;
}

}  // namespace

void keyName(uint16_t vk, char* out, int cap) {
    if (cap <= 0) return;
    out[0] = 0;
    if (vk == 0) return;
    for (const auto& k : kKeyWords)
        if (k.vk == vk) {
            std::snprintf(out, cap, "%s", k.word);
            return;
        }
    if (vk >= 0x60 && vk <= 0x69) {
        std::snprintf(out, cap, "np%d", vk - 0x60);
        return;
    }
    if (vk >= 'A' && vk <= 'Z') {
        std::snprintf(out, cap, "%c", 'a' + (vk - 'A'));
        return;
    }
    if (vk >= '0' && vk <= '9') {
        std::snprintf(out, cap, "%c", '0' + (vk - '0'));
        return;
    }
    if (vk >= 0x70 && vk <= 0x87) {
        std::snprintf(out, cap, "f%d", vk - 0x6F);
        return;
    }
    std::snprintf(out, cap, "vk%02X", vk);
}

bool keyNamed(const char* name, uint16_t& vk) {
    char w[24];
    lower(name, w, sizeof(w));
    if (!w[0] || std::strcmp(w, "none") == 0) {
        vk = 0;
        return true;
    }
    if (std::strcmp(w, "shift") == 0) { vk = 0xA0; return true; }
    if (std::strcmp(w, "ctrl") == 0) { vk = 0xA2; return true; }
    if (std::strcmp(w, "alt") == 0) { vk = 0xA4; return true; }
    for (const auto& k : kKeyWords)
        if (std::strcmp(k.word, w) == 0) {
            vk = k.vk;
            return true;
        }
    if (w[0] >= 'a' && w[0] <= 'z' && !w[1]) {
        vk = static_cast<uint16_t>('A' + (w[0] - 'a'));
        return true;
    }
    if (w[0] >= '0' && w[0] <= '9' && !w[1]) {
        vk = static_cast<uint16_t>('0' + (w[0] - '0'));
        return true;
    }
    if (w[0] == 'f' && w[1] >= '1' && w[1] <= '9') {
        int n = w[1] - '0';
        if (w[2] >= '0' && w[2] <= '9' && !w[3]) n = n * 10 + (w[2] - '0');
        else if (w[2]) return false;
        if (n >= 1 && n <= 24) {
            vk = static_cast<uint16_t>(0x6F + n);
            return true;
        }
        return false;
    }
    if (w[0] == 'n' && w[1] == 'p' && w[2] >= '0' && w[2] <= '9' && !w[3]) {
        vk = static_cast<uint16_t>(0x60 + (w[2] - '0'));
        return true;
    }
    if (w[0] == 'v' && w[1] == 'k' && std::strlen(w) == 4) {
        int v = 0;
        for (int i = 2; i < 4; ++i) {
            const char c = w[i];
            if (c >= '0' && c <= '9') v = v * 16 + (c - '0');
            else if (c >= 'a' && c <= 'f') v = v * 16 + (c - 'a' + 10);
            else return false;
        }
        vk = static_cast<uint16_t>(v);
        return true;
    }
    return false;
}

namespace {

// One control as the file writes it, with the prefix that says which device it belongs
// to when it is not the one the chord is for: "lb+rt" is two pad buttons, "lb+kb:lshift"
// is a pad button held with a key.
void ctrlText(int bit, bool forPad, char* out, int cap) {
    if (bit == kPadNone) {
        out[0] = 0;
        return;
    }
    if (bit & kKbBase) {
        char key[16];
        keyName(static_cast<uint16_t>(bit & 0xFFFF), key, sizeof(key));
        std::snprintf(out, cap, forPad ? "kb:%s" : "%s", key);
        return;
    }
    if (!forPad) {
        std::snprintf(out, cap, "pad:%s", padName(bit));
        return;
    }
    std::snprintf(out, cap, "%s", padName(bit));
}

bool ctrlNamed(const char* token, bool forPad, int& bit) {
    if (!token[0] || std::strcmp(token, "none") == 0) {
        bit = kPadNone;
        return true;
    }
    if (std::strncmp(token, "kb:", 3) == 0) {
        uint16_t vk = 0;
        if (!keyNamed(token + 3, vk) || vk == 0) return false;
        bit = kKbBase | vk;
        return true;
    }
    if (std::strncmp(token, "pad:", 4) == 0) return padNamed(token + 4, bit);
    if (forPad) {
        if (padNamed(token, bit)) return true;
        return ctrlNamed(token, false, bit);
    }
    uint16_t vk = 0;
    if (keyNamed(token, vk) && vk != 0) {
        bit = vk;
        return true;
    }
    return false;
}

// The control a chord is bound to, which must belong to the chord's own device. Bare
// pad and key names overlap - "a" is both a button and a letter - so this never guesses:
// the caller says which device the chord is for.
bool mainNamed(const char* token, bool forPad, int& bit) {
    if (!token[0] || std::strcmp(token, "none") == 0) {
        bit = 0;
        return true;
    }
    if (forPad) {
        if (!padNamed(token, bit) || bit == kPadNone) return false;
        return true;
    }
    uint16_t vk = 0;
    if (!keyNamed(token, vk) || vk == 0) return false;
    bit = vk;
    return true;
}

}  // namespace

void chordText(const Chord& c, bool forPad, char* out, int cap) {
    if (cap <= 0) return;
    char head[24] = "";
    if (forPad)
        ctrlText(c.pad, true, head, sizeof(head));
    else
        keyName(c.key, head, sizeof(head));
    if (!head[0]) std::strcpy(head, "none");

    int used = std::snprintf(out, cap, "%s", head);
    if (used < 0 || used >= cap) return;
    int left = cap - used;
    char* at = out + used;

    // A modifier in the second slot has to keep its place, so an empty first one is
    // written out rather than dropped: "x+none+kb:lctrl" means ctrl alone.
    int lastMod = -1;
    for (int i = 0; i < 2; ++i)
        if (c.mods[i]) lastMod = i;
    for (int i = 0; i <= lastMod; ++i) {
        char mod[24];
        ctrlText(c.mods[i], forPad, mod, sizeof(mod));
        if (!mod[0] || std::strcmp(mod, "none") == 0) std::strcpy(mod, "none");
        const int n = std::snprintf(at, left, "+%s", mod);
        if (n < 0 || n >= left) return;
        at += n;
        left -= n;
    }
    if (c.toggle) {
        const int n = std::snprintf(at, left, "|toggle");
        if (n < 0 || n >= left) return;
        at += n;
        left -= n;
    }
    if (c.analog) {
        const int n = std::snprintf(at, left, "|analog");
        if (n < 0 || n >= left) return;
        at += n;
        left -= n;
    }
    if (c.holdThroughMs > 0) std::snprintf(at, left, "|through=%d", c.holdThroughMs);
}

bool chordNamed(const char* text, bool forPad, Chord& out) {
    out = Chord{};
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%s", text ? text : "");

    char* flags[3] = {nullptr, nullptr, nullptr};
    int flagCount = 0;
    char* body = buf;
    char* bar = std::strchr(buf, '|');
    while (bar && flagCount < 3) {
        *bar = 0;
        flags[flagCount++] = bar + 1;
        bar = std::strchr(flags[flagCount - 1], '|');
    }

    char* parts[3] = {body, nullptr, nullptr};
    int partCount = 1;
    char* plus = std::strchr(body, '+');
    while (plus && partCount < 3) {
        *plus = 0;
        parts[partCount++] = plus + 1;
        plus = std::strchr(parts[partCount - 1], '+');
    }

    int main_ = 0;
    if (!mainNamed(parts[0], forPad, main_)) return false;
    if (forPad) out.pad = main_;
    else out.key = static_cast<uint16_t>(main_);
    for (int i = 1; i < partCount; ++i) {
        int m = 0;
        if (!ctrlNamed(parts[i], forPad, m)) return false;
        out.mods[i - 1] = m;
    }
    for (int i = 0; i < flagCount; ++i) {
        if (std::strcmp(flags[i], "toggle") == 0) out.toggle = true;
        else if (std::strcmp(flags[i], "analog") == 0) out.analog = true;
        else if (std::strncmp(flags[i], "through=", 8) == 0) {
            const int ms = std::atoi(flags[i] + 8);
            if (ms < 0 || ms > 60000) return false;
            out.holdThroughMs = ms;
        } else if (flags[i][0]) return false;
    }
    return true;
}

// --- the keys a pad button turns into -------------------------------------------------------------

namespace {

// The pad's own virtual-key codes are the layer telling LSW about a press, not the key the game is being
// handed, so they are never a candidate. The plugin filters the same range out of its keyboard table.
bool isPadVk(int vk) { return vk >= 0xC3 && vk <= 0xD7; }

int keysHeld(const uint8_t* keys) {
    int n = 0;
    for (int k = 0; k < 256; ++k)
        if (keys[k] && !isPadVk(k)) ++n;
    return n;
}

}  // namespace

int Synth::slotOf(int bit) const {
    for (int i = 0; i < kPadCount; ++i)
        if (slots_[i].bit == bit) return i;
    return -1;
}

int Synth::find(int bit) {
    const int have = slotOf(bit);
    if (have >= 0) return have;
    for (int i = 0; i < kPadCount; ++i) {
        if (slots_[i].bit != 0) continue;
        slots_[i] = Slot{};
        slots_[i].bit = bit;
        return i;
    }
    return -1;
}

int Synth::take(int bit, uint16_t key) {
    if (bit == 0 || isPadVk(key)) return -1;
    const int idx = find(bit);
    if (idx < 0) return -1;
    Slot& s = slots_[idx];
    for (int i = 0; i < s.n; ++i) {
        if (s.c[i].key != key) continue;
        if (s.c[i].hits < 255) ++s.c[i].hits;
        return i;
    }
    if (s.n >= kMaxKeys) return -1;
    s.c[s.n] = Cand{};
    s.c[s.n].key = key;
    s.c[s.n].hits = 1;
    return s.n++;
}

void Synth::drop(Cand& c, int bit) {
    const int idx = find(bit);
    if (idx < 0) return;
    Slot& s = slots_[idx];
    char nm[16];
    keyName(c.key, nm, static_cast<int>(sizeof nm));
    std::snprintf(note_, sizeof note_, "%s turns up with %s released: LSW gives the key %s back to the game",
                  nm, padName(bit), nm);
    for (int i = 0; i < s.n; ++i) {
        if (&s.c[i] != &c) continue;
        for (int j = i; j + 1 < s.n; ++j) s.c[j] = s.c[j + 1];
        --s.n;
        break;
    }
    saidLearn_[idx] = false;  // worth saying again if it is ever learned a second time
    ++dropped_;
}

Synth::Out Synth::step(const In& in) {
    Out o;
    const uint8_t* keys = in.keys;
    if (keys == nullptr) {
        prevDown_ = in.down;
        return o;
    }

    // 1. The pairs already believed: their keys go to the blocker on the frames their button is in LSW's
    // hand and nowhere else, and a key that turns up with its button released has another source, which is
    // the one observation that can undo a pair. It has to happen more than once - a single frame can be the
    // driver pressing that key themselves, and a pair dropped on a fluke costs the takeover it was giving.
    for (int i = 0; i < kPadCount; ++i) {
        Slot& s = slots_[i];
        if (!s.bit) continue;
        const bool bitDown = (in.down & s.bit) != 0;
        const bool claimed = (in.claim & s.bit) != 0;
        for (int k = 0; k < s.n; ++k) {
            Cand& c = s.c[k];
            if (c.hits < kNeedAgree) continue;
            if (!keys[c.key]) continue;  // a frame with neither in hand says nothing about the pair
            if (bitDown) {
                c.drops = 0;  // the two turned up together again
                if (!claimed) continue;
                bool dup = false;
                for (int j = 0; j < o.nkeys; ++j)
                    if (o.key[j] == c.key) dup = true;
                if (!dup && o.nkeys < static_cast<int>(sizeof o.key / sizeof o.key[0]))
                    o.key[o.nkeys++] = c.key;
            } else if (++c.drops >= kLeakLimit) {
                // The key on its own, more than the odd frame: something else is sending it, and a pair
                // that cannot be relied on to mean this button is a pair that must not be acted on.
                drop(c, s.bit);
                o.note = note_;
                --k;
            }
        }
    }
    if (o.nkeys) ++blocked_;

    // 2. A press worth learning from: the one thing in hand, LSW's own claim on it, the keyboard quiet on
    // the frame before. Anything else says nothing about the mapping, and saying nothing is the safe answer.
    const uint16_t edges = static_cast<uint16_t>(in.down & ~prevDown_);
    if (win_ < 0 && in.learn && in.pad && in.alone && edges != 0 &&
        (edges & (edges - 1)) == 0 && (edges & in.claim) &&
        in.down == edges && keysHeld(prevKeys_) == 0) {
        const int idx = find(edges);
        if (idx >= 0) {
            win_ = idx;
            winUntil_ = in.ms + kWindowMs;
            winN_ = 0;
        }
    }

    // 3. Close the window and let it speak. It stays open while the button is held, since a key the layer
    // sends on a press can land a frame or two later; more than kMaxKeys of them, and the press was not the
    // one thing in hand after all, so the whole window is thrown away rather than guessed at.
    if (win_ >= 0) {
        for (int k = 0; k < 256; ++k) {
            if (!keys[k] || prevKeys_[k] || isPadVk(k)) continue;
            bool have = false;
            for (int j = 0; j < winN_; ++j)
                if (winKeys_[j] == k) have = true;
            if (!have && winN_ <= kMaxKeys) winKeys_[winN_++] = static_cast<uint16_t>(k);
        }
        if ((in.down & slots_[win_].bit) != 0 && in.ms < winUntil_) {
            std::memcpy(prevKeys_, keys, sizeof prevKeys_);
            prevDown_ = in.down;
            return o;
        }
        Slot& s = slots_[win_];
        const int idx = win_;
        const int bit = s.bit;
        const int n = winN_;
        win_ = -1;
        winN_ = 0;
        if (n <= kMaxKeys) {
            ++s.presses;
            if (n == 0) {
                // Two presses that bring no key at all is a verdict, not a gap: the button reaches the game
                // along a path this plugin has no lever on - or, if the layer's own bindings give it
                // nothing, no path at all, which is the one answer a driver would rather have.
                if (++s.empties >= kNeedAgree && !saidBarren_[idx]) {
                    saidBarren_[idx] = true;
                    std::snprintf(note_, sizeof note_,
                                  "no key follows %s: the layer sends it as a pad action, a mouse button or "
                                  "not at all, so there is no key for LSW to take and the button keeps "
                                  "reaching the game",
                                  padName(bit));
                    if (!o.note) o.note = note_;
                }
            } else {
                bool fresh = false;
                for (int j = 0; j < n; ++j) {
                    const int at = take(bit, winKeys_[j]);
                    if (at >= 0 && s.c[at].hits == kNeedAgree) fresh = true;
                }
                if (fresh && !saidLearn_[idx]) {
                    saidLearn_[idx] = true;
                    char list[64] = "";
                    for (int j = 0; j < s.n; ++j) {
                        if (s.c[j].hits < kNeedAgree) continue;
                        char nm[16];
                        keyName(s.c[j].key, nm, static_cast<int>(sizeof nm));
                        const int at = static_cast<int>(std::strlen(list));
                        if (at + static_cast<int>(std::strlen(nm)) + 3 < static_cast<int>(sizeof list))
                            std::snprintf(list + at, sizeof list - at, "%s%s", at ? ", " : "", nm);
                    }
                    std::snprintf(note_, sizeof note_, "%s reaches the game as the key %s: LSW takes it "
                                  "while you hold %s and gives it back when you let go",
                                  padName(bit), list, padName(bit));
                    if (!o.note) o.note = note_;
                }
            }
        }
    }

    std::memcpy(prevKeys_, keys, sizeof prevKeys_);
    prevDown_ = in.down;
    return o;
}

Synth::State Synth::stateOf(int bit) const {
    for (int i = 0; i < kPadCount; ++i) {
        const Slot& s = slots_[i];
        if (s.bit != bit) continue;
        for (int k = 0; k < s.n; ++k)
            if (s.c[k].hits >= kNeedAgree) return State::kTaken;
        if (s.empties >= kNeedAgree) return State::kBarren;
        return s.presses ? State::kLearning : State::kFree;
    }
    return State::kFree;
}

int Synth::keysOf(int bit, uint16_t* out, int cap) const {
    int n = 0;
    if (out == nullptr) return 0;
    for (int i = 0; i < kPadCount; ++i) {
        const Slot& s = slots_[i];
        if (s.bit != bit) continue;
        for (int k = 0; k < s.n && n < cap; ++k)
            if (s.c[k].hits >= kNeedAgree) out[n++] = s.c[k].key;
    }
    return n;
}

int Synth::learnedCount() const {
    int n = 0;
    for (int i = 0; i < kPadCount; ++i) {
        if (!slots_[i].bit) continue;
        for (int k = 0; k < slots_[i].n; ++k)
            if (slots_[i].c[k].hits >= kNeedAgree) {
                ++n;
                break;
            }
    }
    return n;
}

int Synth::barrenCount() const {
    int n = 0;
    for (int i = 0; i < kPadCount; ++i)
        if (slots_[i].bit && slots_[i].empties >= kNeedAgree && stateOf(slots_[i].bit) != State::kTaken) ++n;
    return n;
}

void Synth::reset() {
    win_ = -1;
    winN_ = 0;
    std::memset(prevKeys_, 0, sizeof prevKeys_);
    prevDown_ = 0;
}

void Synth::forget() {
    *this = Synth{};
}

void Synth::seed(int bit, const uint16_t* keys, int n) {
    if (bit == 0 || keys == nullptr) return;
    const int idx = find(bit);
    if (idx < 0) return;
    for (int i = 0; i < n; ++i) {
        const int at = take(bit, keys[i]);
        if (at < 0) continue;
        if (slots_[idx].c[at].hits < kNeedAgree) slots_[idx].c[at].hits = kNeedAgree;
    }
    saidLearn_[idx] = true;  // the session that learned it was the one that said so
}

}  // namespace lsw::input

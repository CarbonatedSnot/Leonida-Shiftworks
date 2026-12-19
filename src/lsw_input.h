// Bindings, hold/toggle/chord handling and the suppression of the game's own action
// behind a bound control. Nothing here reads the game: the raw state is handed in
// (the pad bits from ViceHook, the keys from its keyboard handler), and the answers
// come out. So the whole of §6 and §7 is testable on the host.
#pragma once
#include <cstdint>

#include "lsw_sim.h"

namespace lsw::input {

// LSW's own functions. Every one of them is rebindable on both devices.
enum class Fn : uint8_t {
    kManual,     // switch manual mode on and off
    kClutch,     // hold the pedal down
    kUp,         // one gear up
    kDown,       // one gear down
    kGear1,      // and the eight after it
    kGear2,
    kGear3,
    kGear4,
    kGear5,
    kGear6,
    kGear7,
    kGear8,
    kNeutral,
    kReverse,
    kThrottle,   // keyboard driving: ramps the value the model reads
    kBrake,
    kRestart,    // crank it after a stall
    kMenu,       // the LSW overlay
    kHud,        // hide and show the gauge
    kCount
};

// Physical pad buttons, named by position so the same word means the same place on
// an Xbox or a PlayStation pad. The button values are GameInput's bits; the two
// triggers are axes, so they get ids of their own above the bit range, and a keyboard
// modifier lives above those.
enum Pad : uint32_t {
    kPadNone = 0,
    kPadMenu = 0x0001,
    kPadView = 0x0002,
    kPadA = 0x0004,
    kPadB = 0x0008,
    kPadX = 0x10,
    kPadY = 0x20,
    kPadUp = 0x40,
    kPadDown = 0x80,
    kPadLeft = 0x100,
    kPadRight = 0x200,
    kPadLB = 0x400,
    kPadRB = 0x800,
    kPadLS = 0x1000,
    kPadRS = 0x2000,
    kPadLT = 0x4000,   // analog axis
    kPadRT = 0x8000,   // analog axis
    kKbBase = 0x10000  // a keyboard modifier is kKbBase | a virtual-key code
};
constexpr uint16_t kGameReadButtons = kPadLB | kPadX | kPadB;
constexpr int kPadBits[] = {kPadMenu, kPadView,  kPadA,    kPadB,   kPadX,  kPadY,
                            kPadUp,   kPadDown,  kPadLeft, kPadRight, kPadLB, kPadRB,
                            kPadLS,   kPadRS,    kPadLT,   kPadRT};
constexpr int kPadCount = static_cast<int>(sizeof(kPadBits) / sizeof(kPadBits[0]));

// One side of a binding.
struct Chord {
    int pad = kPadNone;   // a kPadBits value
    uint16_t key = 0;     // a Windows virtual-key code
    int mods[2] = {0, 0}; // pad bits or kKbBase | vk that must also be held
    bool toggle = false;  // press to flip, rather than hold
    bool analog = false;  // a trigger: the value is the press depth
    // Hand the control back to the game if it is held longer than this. 0 keeps it
    // for as long as it is down. This is what lets a bound button keep its own
    // meaning: a tap shifts, a hold does what the game does with it.
    int holdThroughMs = 0;
};

struct Bind {
    Chord pad;
    Chord kb;
};

// Which device the driver last used. Bindings are resolved on that device only, so
// an Xbox pad and a keyboard can each have a binding for the same function without
// fighting, and unplugging one needs no restart.
enum class Device : uint8_t { kPad, kKeyboard };

// Two chords mean the same thing when either side of them would.
bool sameChord(const Chord& a, const Chord& b);

// The pad chords a function carried in earlier layouts, newest generation first, written into `out`
// (at most `max`) and counted. Zero for a function that never moved.
int legacyPadChords(Fn f, Chord* out, int max);

struct PadRaw {
    uint16_t buttons = 0;
    float lt = 0;
    float rt = 0;
    // The sticks, as -1..1 with up and right positive. Nothing LSW binds to them, but a frame where the
    // driver is steering or looking around is not evidence about a button, and the takeover observer has
    // to be able to tell the two apart (§3's steering and camera are never taken).
    float lx = 0, ly = 0, rx = 0, ry = 0;
    bool present = false;  // a pad is connected and being read
};

class Map {
public:
    Map() { loadDefaults(); }

    Bind& bind(Fn f) { return binds_[static_cast<int>(f)]; }
    const Bind& bind(Fn f) const { return binds_[static_cast<int>(f)]; }
    void loadDefaults();

    // Fill `out` with the first conflict found, or return false when there are none.
    bool conflict(Fn& a, Fn& b, const char** why) const;
    // Whether either side of a binding already belongs to another function.
    bool takenBy(Fn f, const Chord& c, Device dev) const;

    void reset();  // clear every latch, for entering or leaving a vehicle

    // Feed one frame. `ms` is a monotonic clock in milliseconds.
    struct Out {
        bool manual = false;
        float clutch = 0;   // 0..1
        float throttle = 0; // 0..1, the pad trigger or the ramped key
        float brake = 0;
        sim::Action action = sim::Action::kNone;
        int gear = 0;
        // What the game must not see this frame.
        uint16_t suppressPad = 0;
        uint16_t capturePad = 0;
        uint16_t suppressKeys = 0;  // count of entries in suppressKey[]
        uint16_t suppressKey[8];
        bool menu = false;   // the overlay toggle fired
        bool hud = false;
        bool restart = false;
        bool rising = false;  // any bound control just went down, for the probe screen
        bool usedPad = false;
        bool usedKeys = false;
    };
    Out poll(int ms, const PadRaw& pad, const uint8_t* keys, int deviceForced);

    Device device() const { return device_; }
    void setDevice(Device d) { device_ = d; }
    bool held(Fn f) const { return state_[static_cast<int>(f)].down; }
    bool latched(Fn f) const { return state_[static_cast<int>(f)].latched; }
    // A latch the driver's switch did not move - the dashboard's own button, or the car going away
    // - has to be written back, or their next press lands on the wrong edge and un-does it twice.
    void setLatched(Fn f, bool on) { state_[static_cast<int>(f)].latched = on; }

    // Is this pad button bound to anything at all? Used to say which of the driver's buttons the
    // layer can keep from the game, and which of them the game will still see.
    bool usesPad(int bit) const {
        if (!bit) return false;
        for (int i = 0; i < static_cast<int>(Fn::kCount); ++i) {
            const Chord& c = bind(static_cast<Fn>(i)).pad;
            if (c.pad == bit || c.mods[0] == bit || c.mods[1] == bit) return true;
        }
        return false;
    }

    // Seconds per unit of travel for the keyboard accelerator and brake.
    float keyRate = 2.2f;

private:
    struct Slot {
        bool down = false;
        bool fired = false;
        bool latched = false;
        bool padDown = false;  // this chord, on each device, as of the last frame
        bool keyDown = false;
        // Set by reset() while a control is still physically in: LSW ignores it until
        // the driver lets go, so a button carried across a vehicle change cannot latch
        // itself on or hold the game's action down forever.
        bool waitingRelease = false;
        int sinceDown = 0;
        bool suppressed = false;
        float axis = 0;
    };

    bool chordDown(const Chord& c, const PadRaw& pad, const uint8_t* keys, float* axis) const;

    Bind binds_[static_cast<int>(Fn::kCount)];
    Slot state_[static_cast<int>(Fn::kCount)];
    Device device_ = Device::kPad;
    int lastMs_ = -1;
    float axisThrottle_ = 0;
    float axisBrake_ = 0;
};

// --- the keys a pad button turns into -------------------------------------------------------------
//
// LSW reads the pad through ViceHook's merged state, and that state is never blocked. It is not, though,
// the only way a pad button reaches the game. The layer this build runs under is a keyboard-and-mouse
// bridge for a console image, and its own bindings file spells the pad out as keys: `RB = Q, Mouse5`,
// `Menu = Esc`, `A = Shift, Enter`, `LookUp = I`. A button the driver bound to LSW therefore arrives at the
// game a second time, as a key - and a key is the one thing this plugin can keep from the game, per key,
// on the frames it is claimed. That is what makes §1's individual suppression possible at all: ViceHook's
// pad blocking is one group of three buttons (main.h: the d-pad, A and B, because the pads it reads are
// read through XInput or SDL rather than through the layer), and the per-key export arrived after the
// ViceHook LSW ships on.
//
// The pairs are learned, never read out of that file. Whether a button becomes a key depends on layer
// settings LSW cannot see (NativeActions, KeyboardDriving, which PlayStation mode is on), and blocking a
// key because somebody's config says a button sends it is how a mod takes the handbrake off a driver who
// bound neither. So one press is evidence only when it is the one thing in hand - a single claimed button
// down, no other button, the keyboard quiet - and the key that appeared with it appeared nowhere else. Two
// presses have to agree before LSW takes a key, and a key that turns up while its button is up loses the
// pair again. A button that brings no key at all is one the layer sends as a mouse button or a pad action,
// which is the answer §5 asked for, and the screens say it rather than hiding it.
//
// The pairs do a second job on the build this ships on, where the per-key export does not exist yet and a
// bound key can only be kept by blanking the whole keyboard. That blank is refused while a key the car is
// driven with is in hand - and a key the button in the driver's hand turns into this very frame is not the
// driver's foot, it is the press being claimed. So the pairs are what turns the one lever this build has from
// a risk into an answer. The relief lasts exactly as long as the press does: the same key with that button up
// is a foot on a pedal again, and the veto it always had comes back with it.
class Synth {
public:
    static constexpr int kMaxKeys = 4;     // keys one button may be seen to turn into
    static constexpr int kNeedAgree = 2;   // agreeing presses before a key is believed
    static constexpr int kWindowMs = 160;  // a key later than this is not this press's doing
    static constexpr int kLeakLimit = 3;   // appearances without the button before the pair is dropped

    struct In {
        int ms = 0;
        uint16_t down = 0;              // pad bits physically down
        uint16_t claim = 0;             // pad bits LSW is claiming this frame
        const uint8_t* keys = nullptr;  // the 256-entry keyboard table, as of this frame
        bool learn = false;             // interception is on, so a press is worth watching
        bool pad = false;               // and there is a pad to press
        // Nothing but buttons is in hand, and none of them arriving now: no stick deflected, and no trigger
        // on its way. A look key from a right stick, or a pedal squeezed in the same frame as the press,
        // would otherwise be read as the button's own, and a pair learned from the wrong source takes the
        // wrong key.
        bool alone = false;
    };

    struct Out {
        // The keys the game must not see this frame: the learned keys of every claimed button in hand.
        int nkeys = 0;
        uint16_t key[8];
        int learned = 0;   // bound buttons LSW takes a key for
        int barren = 0;    // bound buttons proved to bring no key with them
        int blocked = 0;   // frames on which LSW asked for at least one
        // One line to say out loud, for the log: a pair found, a pair dropped, a button given up on.
        const char* note = nullptr;
    };

    Out step(const In&);

    enum class State : uint8_t {
        kFree,      // the driver has not bound it, or has not pressed it enough to tell
        kLearning,  // bound, in hand sometimes, not yet agreed on
        kTaken,     // LSW knows a key for it and takes that key while it is held
        kBarren,    // presses of it bring no key: the game's path is one LSW cannot reach
    };
    State stateOf(int bit) const;
    // The learned keys of one button, into `out` (at most `cap`), counted.
    int keysOf(int bit, uint16_t* out, int cap) const;

    int learnedCount() const;
    int barrenCount() const;
    int blockedFrames() const { return blocked_; }
    int droppedCount() const { return dropped_; }

    void reset();   // forgetting what is in flight, not what was learned: leaving a vehicle
    void forget();  // a different build: every pair belongs to the layer that ran there

    // One pair, from the file or from a test, believed without the driver having to press it again. The
    // file's own shape lives in lsw_cfg, next to the bindings, and reads and writes these two calls.
    void seed(int bit, const uint16_t* keys, int n);

private:
    struct Cand {
        uint16_t key = 0;
        int hits = 0;    // presses that brought it
        int drops = 0;   // times it turned up with the button up
    };
    struct Slot {
        int bit = 0;
        Cand c[kMaxKeys];
        int n = 0;
        int presses = 0;
        int empties = 0;  // presses that brought no key
    };

    int find(int bit);
    int slotOf(int bit) const;
    int take(int bit, uint16_t key);
    void drop(Cand& c, int bit);

    Slot slots_[kPadCount];
    uint8_t prevKeys_[256] = {0};
    uint16_t prevDown_ = 0;
    int win_ = -1;  // the slot whose window is open, -1 for none
    int winUntil_ = 0;
    uint16_t winKeys_[kMaxKeys + 1] = {0};  // one past the cap, so a flood is visible as one
    int winN_ = 0;
    int blocked_ = 0;
    int dropped_ = 0;
    char note_[192] = {0};
    bool saidLearn_[kPadCount] = {false};
    bool saidBarren_[kPadCount] = {false};
};

const char* nameOf(Fn f);
// The same function as a menu row reads it, rather than as a key in the file.
const char* labelOf(Fn f);
bool fnNamed(const char* name, Fn& out);
bool padNamed(const char* name, int& bit);
const char* padName(int bit);

// Keyboard keys by word, for the binding screens and the settings file. Lower case,
// short, and both hands: "space", "f1", "lshift", "np5". keyNamed also takes the bare
// modifier words ("shift", "ctrl", "alt") and answers with the left-hand one.
void keyName(uint16_t vk, char* out, int cap);
bool keyNamed(const char* name, uint16_t& vk);

// One chord as text and back again: "rb+b|toggle|through=600". The mod list is joined
// with '+', so a chord needs no more than two of the pad bits or keys beside its main.
void chordText(const Chord& c, bool forPad, char* out, int cap);
bool chordNamed(const char* text, bool forPad, Chord& out);

}  // namespace lsw::input

// Unit tests for the binding layer: hold and toggle behaviour, chords, giving a
// control back mid-hold, device switching and the suppression set.
//
//   cl /std:c++17 /EHsc /W4 /Fe:build/test_input.exe tests/test_input.cpp src/lsw_input.cpp src/lsw_sim.cpp
#include <cstdio>
#include <cstring>

#include "../src/lsw_input.h"

namespace {

using namespace lsw::input;
using namespace lsw;  // for sim::Action

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "[ok]  " : "[FAIL]", what);
    if (!ok) ++g_failures;
}

constexpr uint16_t kPageUp = 0x21;

// A pad and a keyboard we drive by hand.
struct Rig {
    PadRaw pad;
    uint8_t keys[256] = {0};
    Map map;
    int ms = 0;
    Map::Out last;

    Rig() { last = step(16); }

    Map::Out step(int advance) {
        ms += advance;
        last = map.poll(ms, pad, keys, -1);
        return last;
    }
    Map::Out holdFor(int millis, int advance = 16) {
        Map::Out o = last;
        for (int t = 0; t < millis; t += advance) o = step(advance);
        return o;
    }
    void padDown(int bit) {
        pad.buttons |= static_cast<uint16_t>(bit);
        step(16);
    }
    void padUp(int bit) {
        pad.buttons &= ~static_cast<uint16_t>(bit);
        step(16);
    }
    void keyDown(uint16_t vk) {
        keys[vk] = 1;
        step(16);
    }
    void keyUp(uint16_t vk) {
        keys[vk] = 0;
        step(16);
    }
};

}  // namespace

int main() {
    std::printf("lsw_input\n");

    {
        Rig r;
        check(r.map.bind(Fn::kMenu).kb.key == 0x75 && r.map.bind(Fn::kClutch).pad.pad == kPadLB,
              "F6 opens the menu while LB remains the clutch");
        r.keyDown(0x75);
        check(r.last.menu && !r.last.manual, "F6 opens the menu without toggling manual mode");
        r.holdFor(200);
        check(!r.last.menu, "holding F6 does not repeatedly toggle the menu");
        r.keyUp(0x75);
        r.keyDown(0x75);
        check(r.last.menu, "a second F6 press toggles the menu again");
        r.keyUp(0x75);
        r.keyDown(0x76);
        check(!r.last.menu, "F7 is no longer the default menu shortcut");
    }

    {
        Rig r;
        check((r.last.capturePad & kPadLB), "default clutch arms LB before the physical press");
        r.padDown(kPadLB);
        check((r.last.capturePad & kPadLB) && r.last.clutch == 1.0f, "armed LB still reaches the clutch");
        r.map.bind(Fn::kClutch).pad.holdThroughMs = 100;
        r.holdFor(150);
        check(!(r.last.capturePad & kPadLB), "a configured long hold hands LB back to the game");
        r.padUp(kPadLB);
        check((r.last.capturePad & kPadLB), "release arms the next LB press again");
        r.map.bind(Fn::kClutch).pad.mods[0] = kPadRB;
        r.step(16);
        check(!(r.last.capturePad & kPadLB), "an unsatisfied modifier leaves LB with the game");
        r.padDown(kPadRB);
        check((r.last.capturePad & kPadLB), "a satisfied modifier arms the LB chord");
        r.padUp(kPadRB);
        r.map.bind(Fn::kClutch).pad.pad = kPadRB;
        r.step(16);
        check(!(r.last.capturePad & kPadLB), "rebinding the clutch away from LB restores LB");
    }

    {
        Rig r;
        check(r.last.capturePad == kGameReadButtons, "the default layout prearms LB, X and B only");
        r.padDown(kPadB);
        check((r.last.capturePad & kPadB) && r.last.action == sim::Action::kUp,
              "masked B still delivers the raw upshift press");
        r.holdFor(300);
        check(!(r.last.capturePad & kPadB) && (r.last.capturePad & kPadX),
              "B's long hold releases B without releasing X");
        r.padUp(kPadB);
        check(r.last.capturePad == kGameReadButtons, "releasing B rearms the next press");
        r.padDown(kPadX);
        check((r.last.capturePad & kPadX) && r.last.action == sim::Action::kDown,
              "masked X still delivers the raw downshift press");
        r.holdFor(300);
        check(!(r.last.capturePad & kPadX) && (r.last.capturePad & kPadB),
              "X's long hold releases X without releasing B");
        r.padUp(kPadX);
        r.map.bind(Fn::kUp).pad.pad = kPadY;
        r.map.bind(Fn::kDown).pad.pad = kPadA;
        r.step(16);
        check(r.last.capturePad == kPadLB, "rebinding both shifts restores X and B with reverse's modifier absent");
        r.padDown(kPadRB);
        check(r.last.capturePad == (kPadLB | kPadX), "RB arms the remaining X reverse chord only");
        r.padUp(kPadRB);
        const auto kb = r.map.poll(r.ms + 16, r.pad, r.keys, 1);
        check(kb.capturePad == 0, "forcing keyboard input does not claim any pad buttons");
    }

    // --- the shipped pad layout -------------------------------------------------------
    {
        Rig r;
        check(r.map.latched(Fn::kManual) == false, "manual mode starts off");
        r.padDown(kPadLS);
        check(r.last.manual, "the press itself switches it on, not the way the finger leaves");
        check(r.last.clutch == 0.0f, "and the switch is not a pedal");
        r.padUp(kPadLS);
        check(r.last.manual, "and it stays on after the finger leaves: it is a toggle");
        check((r.last.suppressPad & kPadLS) == 0, "and a released button is back with the game");
        r.padDown(kPadLS);
        check(!r.last.manual, "a second press switches L3 back off");
        r.padUp(kPadLS);
    }
    // The switch shares its button with the game's horn, so a hold has to reach the game. It used to be
    // bought by making the mode wait for a short release, which cost the driver every press they leaned on:
    // a stick click held past half a second is the normal way to press L3, and it switched nothing. The
    // window now only decides who owns the button, never whether the press is believed.
    {
        Rig r;
        r.map.setDevice(Device::kPad);
        r.padDown(kPadLS);
        check(r.last.manual, "the press switches manual mode on");
        check((r.last.suppressPad & kPadLS) != 0, "and the first half-second of it is LSW's");
        r.holdFor(600);
        check((r.last.suppressPad & kPadLS) == 0, "held past 500 ms the horn belongs to the game");
        check(r.last.manual, "and the mode stayed where the press put it");
        r.padUp(kPadLS);
        check(r.last.manual, "letting go late changes nothing a second time");
        r.padDown(kPadLS);
        check(!r.last.manual, "the next press switches it back off, however long it is held");
        r.holdFor(600);
        r.padUp(kPadLS);
        check(!r.last.manual, "and the honk on the way out of it does not flip the mode again");
    }
    {
        Rig r;
        r.map.setDevice(Device::kPad);
        r.padDown(kPadLB);
        check(r.last.clutch == 1.0f, "LB is the clutch, held");
        check((r.last.suppressPad & kPadLB) == 0, "with manual off, LB is still the game's");
        r.padUp(kPadLB);
        r.padDown(kPadLS);
        r.padUp(kPadLS);  // manual on
        r.padDown(kPadLB);
        check((r.last.suppressPad & kPadLB) != 0, "and the game never sees it while manual is on");
        r.padUp(kPadLB);
        check(r.last.clutch == 0.0f, "letting go releases the pedal");
    }

    // --- with manual mode off the game keeps its buttons --------------------------------
    {
        Rig r;
        r.map.setDevice(Device::kPad);
        r.padDown(kPadX);
        check((r.last.suppressPad & kPadX) == 0, "with manual off, X stays the game's");
        r.padDown(kPadLS);  // turns manual on
        r.padUp(kPadLS);
        r.padUp(kPadX);
        r.padDown(kPadX);
        check((r.last.suppressPad & kPadX) != 0, "with manual on, X is ours");
    }

    // --- a tap is ours, a hold is the game's ----------------------------------------------
    {
        Rig r;
        r.padDown(kPadLS);
        r.padUp(kPadLS);  // manual on
        r.padDown(kPadB);
        check(r.last.action == sim::Action::kUp, "a tap of B shifts up");
        check((r.last.suppressPad & kPadB) != 0, "and the tap is hidden from the game");
        Map::Out held = r.holdFor(300);
        check((held.suppressPad & kPadB) == 0, "held past the window, B goes back to the game");
        r.padUp(kPadB);
    }

    // --- chords ---------------------------------------------------------------------------
    {
        Rig r;
        r.padDown(kPadLS);
        r.padUp(kPadLS);
        r.padDown(kPadRB);
        check(r.last.action != sim::Action::kDown, "RB alone is not a shift");
        r.padDown(kPadX);
        check(r.last.action == sim::Action::kReverse, "RB with X is reverse");
        check((r.last.suppressPad & kPadX) != 0, "the chord hides X");
        r.padUp(kPadX);
        r.padUp(kPadRB);
    }
    {
        Rig r;
        r.map.setDevice(Device::kPad);
        r.padDown(kPadA);
        check(r.last.action == sim::Action::kNeutral, "A finds neutral");
        check((r.last.suppressPad & kPadA) == 0, "with manual off, the handbrake is untouched");
        r.padUp(kPadA);
        r.padDown(kPadLS);
        r.padUp(kPadLS);  // manual on
        r.padDown(kPadA);
        check((r.last.suppressPad & kPadA) != 0, "and a short A never pulls the handbrake");
        r.holdFor(300);
        check((r.last.suppressPad & kPadA) == 0, "a long A is the handbrake again");
        r.padUp(kPadA);
    }

    // --- the triggers are never stolen ------------------------------------------------------
    {
        Rig r;
        r.padDown(kPadLS);
        r.padUp(kPadLS);
        r.pad.rt = 0.8f;
        r.pad.lt = 0.3f;
        r.step(16);
        check(r.last.throttle > 0.79f && r.last.throttle < 0.81f, "RT reads as the throttle");
        check(r.last.brake == 0.0f, "and a brake lightly touched is not a brake");
        r.pad.lt = 0.9f;
        r.step(16);
        check(r.last.brake > 0.89f, "pushed home it reads as the brake");
        check((r.last.suppressPad & 0xC000) == 0, "neither trigger is ever intercepted");
    }

    // --- keyboard -----------------------------------------------------------------------------
    {
        Rig r;
        r.map.setDevice(Device::kKeyboard);
        r.keyDown('M');
        check(r.last.manual, "M switches manual mode on");
        check(r.last.suppressKeys > 0 && r.last.suppressKey[0] == 'M', "and M is taken from the game");
        r.keyDown(kPageUp);
        r.keyUp(kPageUp);
        check(r.map.device() == Device::kKeyboard, "the keyboard keeps the device");
        r.keyDown('1');
        check(r.last.action == sim::Action::kGear && r.last.gear == 1, "the number keys pick a gear");
        r.keyUp('1');
        r.keyDown(0xA2);
        check(r.last.clutch == 1.0f, "left control holds the clutch");
        r.keyUp(0xA2);
        r.keyDown('T');
        r.holdFor(500);
        check(r.last.throttle > 0.9f, "the keyboard accelerator ramps to full");
        r.keyUp('T');
        r.holdFor(500);
        check(r.last.throttle < 0.05f, "and back down when let go");
    }

    // --- switching device without a restart ------------------------------------------------------
    {
        Rig r;
        r.map.setDevice(Device::kPad);
        r.padDown(kPadLS);
        r.padUp(kPadLS);
        check(r.map.device() == Device::kPad, "a pad press keeps the pad");
        r.keyDown('M');
        check(r.map.device() == Device::kKeyboard, "a key press takes over with no restart");
        r.keyUp('M');
        r.padDown(kPadX);
        check(r.map.device() == Device::kPad, "and touching the pad takes it back");
        r.padUp(kPadX);
    }

    // --- nothing may stay latched -------------------------------------------------------------
    {
        Rig r;
        r.padDown(kPadLS);      // the press itself is what latches manual mode on
        r.padDown(kPadLB);      // and both are still physically in when the driver gets out
        check(r.last.manual && r.last.clutch == 1.0f, "both are held");
        r.map.reset();  // the driver got out of the car
        Map::Out after = r.step(16);
        check(!r.map.latched(Fn::kManual) && !r.map.held(Fn::kClutch), "a reset clears every latch");
        check(!after.manual && after.clutch == 0.0f && after.suppressPad == 0,
              "and no control is left intercepted");
        r.padUp(kPadLS);
        r.padUp(kPadLB);
        after = r.step(16);
        check(!after.manual, "letting go of a switch carried across the reset does not flip the mode");
        r.padDown(kPadLS);
        r.padUp(kPadLS);
        check(r.last.manual, "and the button works again once it has been released");
    }

    // --- hold and toggle on the same function ----------------------------------------------------
    {
        Rig r;
        Bind& b = r.map.bind(Fn::kClutch);
        b.pad.toggle = true;  // the driver prefers a clutch that stays down
        r.padDown(kPadLB);
        r.padUp(kPadLB);
        check(r.last.clutch == 1.0f, "a toggled clutch stays in after the button is let go");
        r.padDown(kPadLB);
        r.padUp(kPadLB);
        check(r.last.clutch == 0.0f, "and comes out again");
    }

    // --- an analog clutch binding ------------------------------------------------------------------
    {
        Rig r;
        Bind& b = r.map.bind(Fn::kClutch);
        b.pad = Chord{};
        b.pad.pad = kPadLT;
        b.pad.analog = true;
        r.pad.lt = 0.45f;
        r.step(16);
        check(r.last.clutch > 0.44f && r.last.clutch < 0.46f, "a trigger bound to the clutch reads its depth");
    }

    // --- conflicts ---------------------------------------------------------------------------------
    {
        Rig r;
        r.map.bind(Fn::kUp).pad = r.map.bind(Fn::kDown).pad;  // both on B
        Fn a = Fn::kManual, b = Fn::kManual;
        const char* why = "";
        check(r.map.conflict(a, b, &why), "binding the same button twice is detected");
        check((a == Fn::kUp && b == Fn::kDown) || (a == Fn::kDown && b == Fn::kUp), "and names both functions");
        r.map.loadDefaults();
        check(!r.map.conflict(a, b, &why), "the shipped defaults have no conflict");
        Chord taken;
        taken.pad = kPadB;
        check(r.map.takenBy(Fn::kNeutral, taken, Device::kPad), "a new binding sees what is already used");
        taken.pad = kPadUp;
        check(r.map.takenBy(Fn::kNeutral, taken, Device::kPad),
              "and the d-pad up the layout gives the starter is spoken for");
        taken.pad = kPadRight;
        check(!r.map.takenBy(Fn::kNeutral, taken, Device::kPad), "and what is free");
    }

    // --- the keys a pad button turns into ----------------------------------------------------------
    // The layer forwards most pad buttons to the game as keyboard, so the key is what a plugin can keep.
    // Which key, for which button, is watched for rather than assumed, and the watching is strict: a press
    // counts as evidence only when it is the one thing in hand, a pair needs two presses to agree, and a
    // key that turns up without its button loses the pair again.
    {
        uint8_t keys[256] = {0};
        int ms = 0;
        auto watch = [&](Synth& s, uint16_t down, uint16_t claim, bool alone = true) {
            ms += 16;
            Synth::In in;
            in.ms = ms;
            in.down = down;
            in.claim = claim;
            in.keys = keys;
            in.learn = true;
            in.pad = true;
            in.alone = alone;
            return s.step(in);
        };
        auto press = [&](Synth& s, int bit, int vk, int times = 1) {
            Synth::Out last;
            for (int i = 0; i < times; ++i) {
                if (vk) keys[vk] = 1;
                last = watch(s, static_cast<uint16_t>(bit), static_cast<uint16_t>(bit));
                watch(s, static_cast<uint16_t>(bit), static_cast<uint16_t>(bit));
                keys[vk] = 0;
                last = watch(s, 0, 0);
                watch(s, 0, 0);
            }
            return last;
        };
        const uint16_t rb = kPadRB, q = 'Q';

        Synth bare;
        check(watch(bare, 0, 0).nkeys == 0 && bare.learnedCount() == 0,
              "with nothing pressed, the watcher asks for no key at all");
        Synth one;
        press(one, rb, q, 1);
        check(one.stateOf(rb) == Synth::State::kLearning && one.learnedCount() == 0,
              "one press is a hint, not a pair: no key is taken");
        press(one, rb, q, 1);
        check(one.stateOf(rb) == Synth::State::kTaken && one.learnedCount() == 1,
              "and the second press that agrees proves it");

        Synth s;
        press(s, rb, q, 2);
        uint16_t got[4] = {0};
        check(s.keysOf(rb, got, 4) == 1 && got[0] == q, "the pair is the key the layer sent");
        check(s.keysOf(kPadX, got, 4) == 0 && s.learnedCount() == 1,
              "and a button nobody pressed the same way holds nothing");
        keys[q] = 1;
        const Synth::Out held = watch(s, rb, rb);
        check(held.nkeys == 1 && held.key[0] == q,
              "while the button is in hand, the game is not told the key it sent");  // §1
        const Synth::Out up = watch(s, 0, 0);
        check(up.nkeys == 0, "the frame it is released, the ask stops by itself: nothing is left held");  // §4
        keys[q] = 0;
        watch(s, 0, 0);
        watch(s, rb, 0);
        keys[q] = 1;
        check(watch(s, rb, 0).nkeys == 0,
              "a button LSW is not claiming this frame keeps its key - a menu open, or the mode off");
        keys[q] = 0;
        watch(s, 0, 0);
        check(s.blockedFrames() > 0, "and the frames it did ask for are counted for the screens");

        Synth other;
        keys[q] = 1;
        watch(other, rb | kPadX, rb | kPadX);   // a second button in hand as well
        watch(other, rb | kPadX, rb | kPadX);
        keys[q] = 0;
        watch(other, 0, 0);
        check(other.stateOf(rb) == Synth::State::kFree && other.learnedCount() == 0,
              "a press that is not the one thing in hand teaches it nothing");

        Synth stacked;
        watch(stacked, rb, rb);  // the clutch is held
        keys[q] = 1;
        watch(stacked, rb | kPadX, rb | kPadX);  // and a shift lands on top of it
        keys[q] = 0;
        watch(stacked, 0, 0);
        check(stacked.stateOf(kPadX) == Synth::State::kFree && stacked.keysOf(kPadX, got, 4) == 0,
              "a button pressed while another is already held is proved by nothing");

        Synth crowded;
        keys['W'] = 1;
        watch(crowded, 0, 0);  // the driver is on the throttle
        watch(crowded, rb, rb);
        watch(crowded, 0, 0);
        watch(crowded, rb, rb);
        watch(crowded, 0, 0);
        check(crowded.stateOf(rb) != Synth::State::kBarren && crowded.barrenCount() == 0,
              "a keyboard that was not quiet before the press is no witness, and says nothing at all");
        check(crowded.keysOf(rb, got, 4) == 0,
              "and a key that was already down is never credited to the press that followed it");
        keys['W'] = 0;
        watch(crowded, 0, 0);

        Synth aiming;
        watch(aiming, rb, rb, false);   // a stick is deflected: the layer's look keys could arrive with it
        keys['I'] = 1;
        watch(aiming, rb, rb, false);
        keys['I'] = 0;
        watch(aiming, 0, 0, false);
        check(aiming.stateOf(rb) == Synth::State::kFree, "and a press while steering proves nothing");

        Synth flooded;
        for (int t = 0; t < 2; ++t) {
            keys['A'] = keys['S'] = keys['D'] = keys['F'] = keys['G'] = 1;
            watch(flooded, rb, rb);
            watch(flooded, rb, rb);
            keys['A'] = keys['S'] = keys['D'] = keys['F'] = keys['G'] = 0;
            watch(flooded, 0, 0);
            watch(flooded, 0, 0);
        }
        check(flooded.keysOf(rb, got, 4) == 0 && flooded.stateOf(rb) == Synth::State::kFree,
              "a handful of keys at once is thrown away rather than guessed at");

        Synth barren;
        press(barren, rb, 0, 1);
        check(barren.stateOf(rb) != Synth::State::kBarren && barren.barrenCount() == 0,
              "one press that brings no key is a gap in what is known, not a verdict");
        press(barren, rb, 0, 1);
        check(barren.stateOf(rb) == Synth::State::kBarren && barren.barrenCount() == 1,
              "a button that brings no key at all is recorded as unreachable, not as unproven");
        check(barren.keysOf(rb, got, 4) == 0, "and no key is taken for it");

        Synth padVk;
        press(padVk, rb, 0xCC, 2);   // VK_GAMEPAD_Y: the pad's own code, not a synthesised key
        check(padVk.stateOf(rb) == Synth::State::kBarren,
              "and a key in the pad's own range does not count as one either");

        Synth leaky;
        press(leaky, rb, q, 2);
        check(leaky.stateOf(rb) == Synth::State::kTaken, "a pair stands until it is contradicted");
        Synth::Out said;
        for (int i = 0; i < Synth::kLeakLimit; ++i) {
            keys[q] = 1;
            said = watch(leaky, 0, 0);   // the key turns up with the button released
            keys[q] = 0;
            watch(leaky, 0, 0);
        }
        check(leaky.stateOf(rb) != Synth::State::kTaken && leaky.droppedCount() == 1,
              "the key arriving on its own is the contradiction that gives it back");  // §4
        check(said.note != nullptr && std::strstr(said.note, "back to the game") != nullptr,
              "and it says so, in words, rather than quietly losing the takeover");

        Synth split;
        for (int t = 0; t < 2; ++t) {   // two presses that do not agree on which key it was
            const int vk = t == 0 ? 'Q' : 'W';
            keys[vk] = 1;
            watch(split, rb, rb);
            watch(split, rb, rb);
            keys[vk] = 0;
            watch(split, 0, 0);
            watch(split, 0, 0);
        }
        check(split.keysOf(rb, got, 4) == 0 && split.stateOf(rb) == Synth::State::kLearning,
              "presses that name different keys agree on nothing and take nothing");

        Synth cached;
        const uint16_t seeded[1] = {q};
        cached.seed(kPadRB, seeded, 1);
        check(cached.stateOf(kPadRB) == Synth::State::kTaken && cached.keysOf(kPadRB, got, 4) == 1 &&
                  got[0] == q,
              "a pair from the settings file is believed without another press");
        keys[q] = 1;
        watch(cached, rb, rb);
        check(watch(cached, rb, rb).nkeys == 1, "and it is taken from the first frame of the first press");
        keys[q] = 0;
        cached.reset();
        check(cached.stateOf(kPadRB) == Synth::State::kTaken,
              "getting out of the car forgets what was in flight, not what was learned");
        cached.forget();
        check(cached.learnedCount() == 0 && cached.keysOf(kPadRB, got, 4) == 0,
              "a different layer build forgets the pairs: they belong to the file that made them");
        cached.seed(0, seeded, 1);
        check(cached.learnedCount() == 0, "and a pair with no button on it is refused");
    }

    // --- naming, for the profile files ----------------------------------------------------------------
    {
        for (int i = 0; i < static_cast<int>(Fn::kCount); ++i) {
            const Fn f = static_cast<Fn>(i);
            Fn back = Fn::kManual;
            if (!fnNamed(nameOf(f), back) || back != f) {
                check(false, "every function name round-trips");
                break;
            }
            if (i == static_cast<int>(Fn::kCount) - 1) check(true, "every function name round-trips");
        }
        int bit = 0;
        check(padNamed("lb", bit) && bit == kPadLB, "pad buttons are named for the profile files");
        check(!padNamed("nonsense", bit), "and an unknown name is refused");
    }

    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}

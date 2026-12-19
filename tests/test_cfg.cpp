// The settings file, on the host: the text format, the knobs, the bindings and the
// remembered gearboxes. A file a driver can open in Notepad has to survive being read
// back by us, and a key we do not know has to survive being written back by us.
//
//   cl /std:c++17 /EHsc /W4 /Fe:build/test_cfg.exe tests/test_cfg.cpp src/lsw_cfg.cpp src/lsw_input.cpp src/lsw_gbx.cpp
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../src/lsw_cfg.h"
#include "../src/lsw_input.h"

namespace {

using namespace lsw;
using namespace lsw::cfg;
using namespace lsw::input;

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "[ok]  " : "[FAIL]", what);
    if (!ok) ++g_failures;
}

const char* kSample =
    "; Leonida ShiftWorks\r\n"
    "[general]\r\n"
    "device = 1          # the pad\r\n"
    "intercept = yes\r\n"
    "made_up_by_a_newer_build = 47\r\n"
    "\r\n"
    "[transmission]\r\n"
    "shift_delay_ms = 90\r\n"
    "gear_limit = 6\r\n"
    "clutch_needed = 0.4\r\n"
    "clutchless = off\r\n"
    "garbage\r\n"
    "[clutch]\r\n"
    "bite_point = 0.22\r\n"
    "engage_rate = 2.5\r\n"
    "[engine]\r\n"
    "stalling = false\r\n"
    "[hud]\r\n"
    "x = 0.12\r\n"
    "scale = 1.25\r\n"
    "edge = 0xFFFF6E9C\r\n"
    "ink = 2CE0C8\r\n"
    "[bindings]\r\n"
    "manual.pad = y|toggle\r\n"
    "clutch.pad = lb\r\n"
    "reverse.pad = rb+b\r\n"
    "throttle.pad = rt|analog\r\n"
    "up.kb = e\r\n";

bool sameFull(const input::Chord& a, const input::Chord& b) {
    if (a.pad != b.pad || a.key != b.key) return false;
    if (a.toggle != b.toggle || a.analog != b.analog) return false;
    if (a.holdThroughMs != b.holdThroughMs) return false;
    return a.mods[0] == b.mods[0] && a.mods[1] == b.mods[1];
}

const char* tempPath() {
    static char path[260];
    std::snprintf(path, sizeof(path), "%s%s", getenv("TEMP") ? getenv("TEMP") : ".",
                  "\\lsw_cfg_test.ini");
    return path;
}

}  // namespace

int main() {
    std::printf("lsw_cfg\n");

    // --- the text -----------------------------------------------------------------------
    {
        Store st;
        st.parse(kSample, std::strlen(kSample));
        check(st.section("general") != nullptr && st.section("engine") != nullptr,
              "sections come out in the order they went in");
        check(st.integer("general", "device", -1) == 1, "an integer reads");
        check(st.boolean("general", "intercept", false), "and so does yes");
        check(!st.boolean("transmission", "clutchless", true), "and so does off");
        check(std::strcmp(st.str("transmission", "missing", "fallback"), "fallback") == 0,
              "a key that is not there takes the default");
        check(st.integer("transmission", "gear_limit", -1) == 6 &&
                  st.flt("transmission", "clutch_needed", 0) == 0.4f,
              "a trailing comment does not eat the value");
        check(st.section("transmission")->rows.size() == 4,
              "a line with no equals is skipped, not guessed at");
        check(st.color("hud", "edge", 0) == 0xFFFF6E9C, "an 0x colour reads");
        check(st.color("hud", "ink", 0) == 0x002CE0C8, "and so does a bare RRGGBB");
        check(st.color("hud", "back", 0xE6121417u) == 0xE6121417u,
              "a broken colour leaves the default alone");
        check(std::strcmp(st.str("general", "made_up_by_a_newer_build", ""), "47") == 0 &&
                  st.integer("general", "made_up_by_a_newer_build", -1) == 47,
              "a key LSW does not know is still kept");
    }

    // --- writing it back -------------------------------------------------------------------
    {
        Store st;
        st.parse(kSample, std::strlen(kSample));
        st.setFlt("clutch", "bite_point", 0.22f);
        st.setInt("clutch", "bite_point", 3);  // the same key twice does not double up
        const std::string first = st.text();
        Store again;
        again.parse(first.c_str(), first.size());
        check(again.integer("clutch", "bite_point", -1) == 3, "setting a key replaces it");
        check(again.text() == first, "read, write, read is stable");
        check(std::strstr(first.c_str(), "made_up_by_a_newer_build = 47") != nullptr,
              "and an unknown key is written straight back out");
        check(std::strstr(first.c_str(), "[vehicle_1234]") == nullptr,
              "nothing is invented on the way through");
        check(again.color("hud", "edge", 0) == 0xFFFF6E9C, "a colour survives the trip");

        Store keep;
        keep.setInt("general", "device", 2);
        keep.setBool("hud", "note", false);
        keep.setColor("hud", "warn", 0xFFFF6E9C);
        const char* path = tempPath();
        check(keep.saveFile(path), "the file writes");
        Store loaded;
        check(loaded.loadFile(path), "and reads back");
        check(loaded.integer("general", "device", -1) == 2 &&
                  !loaded.boolean("hud", "note", true) &&
                  loaded.color("hud", "warn", 0) == 0xFFFF6E9C,
              "the keys that went in are the keys that came out");
        check(!Store{}.loadFile("z:\\nope\\nope.ini"), "a file that is not there says so");
        std::remove(path);
    }

    // --- knobs, both ways --------------------------------------------------------------------
    {
        Settings a;
        input::Map ma;
        a.sim.shiftDelayMs = 90;
        a.sim.gearLimit = 6;
        a.sim.clutchNeeded = 0.4f;
        a.sim.clutchlessShifts = true;
        a.sim.bitePoint = 0.22f;
        a.sim.engageRate = 2.5f;
        a.sim.launchAssist = true;
        a.sim.stalling = false;
        a.sim.restartDelay = 1.75f;
        a.sim.shiftPatience = 2.25f;
        a.sim.clutchDump = false;
        a.sim.dumpWindow = 0.45f;
        a.sim.dumpHold = 1.1f;
        a.hud.x = 0.12f;
        a.hud.y = 0.33f;
        a.hud.scale = 1.25f;
        a.hud.edge = 0xFFFF6E9C;
        a.hud.clutch = false;
        a.hud.bar = true;
        a.hud.anim = false;
        a.device = 2;
        a.intercept = false;
        a.perVehicle = false;
        a.analogWanted = false;
        a.tab = 4;
        a.fallback = 4;
        a.killInstant = 7;  // a native BOOL read out of a hand-edited file
        a.killLast = 0;
        // A chord the driver put together, not one any layout ever shipped with, so the migration
        // below has no business re-seeding it.
        ma.bind(input::Fn::kReverse).pad = input::Chord{};
        ma.bind(input::Fn::kReverse).pad.pad = kPadY;
        ma.bind(input::Fn::kReverse).pad.mods[0] = kPadRB;
        ma.bind(input::Fn::kUp).pad.mods[1] = kKbBase | 0xA2;  // ctrl, held on the pad
        ma.bind(input::Fn::kUp).pad.holdThroughMs = 700;
        ma.bind(input::Fn::kDown).kb.key = 'S';
        ma.bind(input::Fn::kDown).kb.mods[0] = kPadLB;  // the pad's LB as a keyboard modifier

        Store st;
        writeStore(st, a, ma);
        Settings b;
        input::Map mb;
        readStore(st, b, mb);
        check(b.sim.shiftDelayMs == 90 && b.sim.gearLimit == 6 && b.sim.clutchNeeded == 0.4f &&
                  b.sim.clutchlessShifts && b.sim.bitePoint == 0.22f &&
                  b.sim.engageRate == 2.5f && b.sim.launchAssist && !b.sim.stalling &&
                  b.sim.restartDelay == 1.75f,
              "every transmission, clutch and engine knob keeps its value");
        // The other direction for the two newest: shipped on, and the file has to say so.
        Store rt;
        Settings d;
        input::Map dm;
        d.sim.clutchDump = true;
        d.sim.dumpHold = 0.8f;
        writeStore(rt, d, dm);
        Settings back;
        input::Map bm2;
        readStore(rt, back, bm2);
        check(back.sim.clutchDump && back.sim.dumpHold == 0.8f &&
                  back.sim.dumpPedal == sim::Config{}.dumpPedal &&
                  back.sim.dumpThrottle == sim::Config{}.dumpThrottle &&
                  back.sim.shiftPatience == sim::Config{}.shiftPatience,
              "a dump the driver left switched on is still on when the game is started again");  // §11
        check(b.hud.x == 0.12f && b.hud.y == 0.33f && b.hud.scale == 1.25f &&
                  b.hud.edge == 0xFFFF6E9C && !b.hud.clutch && b.hud.bar && !b.hud.anim,
              "and so does where the gauge sits and what it is painted");
        check(b.device == 2 && !b.intercept && !b.perVehicle && !b.analogWanted && b.tab == 4,
              "and the general switches");
        check(b.fallback == 4 && b.killInstant == 1 && b.killLast == 0,
              "including the fallback shape, with a native flag clamped to one bit");
        check(std::strcmp(fallbackName(b.fallback), "sedan") == 0 && fallbackNamed("sedan") == 4 &&
                  fallbackNamed("hot hatch") == kFallbackAuto && fallbackName(99) != nullptr,
              "a shape is named in the file, and an unknown word is not a shape");
        sim::Gears g;
        fallbackGears(1, g);
        check(g.count == 7 && g.first == 1 && g.reverse == 0 && g.top == 6 && !g.fromGame &&
                  g.ratio[0] < 0 && g.ratio[1] > g.ratio[6],
              "a fallback has a reverse, a ladder that comes down through the gears, and says it "
              "is not from the car");
        float last = 1e9f;
        bool spread = true;
        for (int i = 1; i <= g.top; ++i) {
            if (g.ratio[i] <= 0 || g.ratio[i] >= last) spread = false;
            last = g.ratio[i];
        }
        check(spread && g.ratio[1] / g.ratio[g.top] > 2.5f,
              "the steps are in order and wide enough to be a gearbox");
        sim::Gears same;
        fallbackGears(kFallbackAuto, same);
        check(same.count == g.count, "and asking for nothing picks one rather than failing");

        bool allSame = true;
        for (int i = 0; i < static_cast<int>(input::Fn::kCount); ++i) {
            const input::Fn f = static_cast<input::Fn>(i);
            if (!sameFull(ma.bind(f).pad, mb.bind(f).pad) ||
                !sameFull(ma.bind(f).kb, mb.bind(f).kb))
                allSame = false;
        }
        check(allSame, "every binding, its modifiers and its flags come back");
        check(mb.bind(input::Fn::kUp).pad.mods[1] == (kKbBase | 0xA2) &&
                  mb.bind(input::Fn::kUp).pad.holdThroughMs == 700,
              "including a key used as a pad modifier and a hold-through time");
        check(mb.bind(input::Fn::kDown).kb.mods[0] == kPadLB,
              "and a pad button used as a keyboard modifier");

        // A file written against the pad this shipped with before: X pulled the next gear up, B
        // dropped it, and reverse rode B. The stamps say which layout a line was left in.
        Store legacyStore;
        const char* legacy =
            "[bindings]\r\n"
            "shift_up.pad = x|through=250\r\n"
            "shift_down.pad = b|through=250\r\n"
            "reverse.pad = b+rb\r\n"
            "clutch.pad = y\r\n"
            "neutral.pad = a+lb\r\n";
        legacyStore.parse(legacy, std::strlen(legacy));
        Settings older;
        input::Map mo;
        readStore(legacyStore, older, mo);
        check(mo.bind(input::Fn::kUp).pad.pad == kPadB &&
                  mo.bind(input::Fn::kDown).pad.pad == kPadX &&
                  mo.bind(input::Fn::kReverse).pad.pad == kPadX &&
                  mo.bind(input::Fn::kReverse).pad.mods[0] == kPadRB,
              "a shift layout still on the old defaults adopts the new one");
        check(mo.bind(input::Fn::kClutch).pad.pad == kPadY &&
                  mo.bind(input::Fn::kNeutral).pad.pad == kPadA &&
                  mo.bind(input::Fn::kNeutral).pad.mods[0] == kPadLB,
              "and every button the driver moved stays on the button they moved it to");

        // The layout in between, where the pedal rode the right shoulder and reverse the left. A file
        // left on those defaults follows the pedal home to LB, and reverse has to move with it or the
        // clutch would be held every time the driver asked for reverse.
        Store middleStore;
        const char* middle =
            "[bindings]\r\n"
            "shift_up.pad = b|through=250\r\n"
            "shift_down.pad = x|through=250\r\n"
            "reverse.pad = x+lb\r\n"
            "clutch.pad = rb\r\n";
        middleStore.parse(middle, std::strlen(middle));
        Settings mid;
        input::Map midMap;
        readStore(middleStore, mid, midMap);
        check(midMap.bind(input::Fn::kClutch).pad.pad == kPadLB &&
                  midMap.bind(input::Fn::kReverse).pad.pad == kPadX &&
                  midMap.bind(input::Fn::kReverse).pad.mods[0] == kPadRB,
              "a clutch still sitting on the shoulder a layout moved it to comes back to the one it ships on");

        // The same upgrade read off a file that carries the stamp the driver's own settings have, rather
        // than an absent one: a stamped layout-3 file is the real thing on disk, and a file stamped with
        // the layout in the build is never re-seeded, even on a line that still names an old default.
        Store stampedStore;
        const char* stamped =
            "[general]\r\n"
            "pad_layout = 3\r\n"
            "[bindings]\r\n"
            "clutch.pad = rb\r\n"
            "reverse.pad = x+lb\r\n";
        stampedStore.parse(stamped, std::strlen(stamped));
        Settings stampedSet;
        input::Map stampedMap;
        readStore(stampedStore, stampedSet, stampedMap);
        check(stampedMap.bind(input::Fn::kClutch).pad.pad == kPadLB &&
                  stampedMap.bind(input::Fn::kReverse).pad.mods[0] == kPadRB,
              "a file written against the layout before this one follows the pedal home");

        Store currentStore;
        const char* current =
            "[general]\r\n"
            "pad_layout = 4\r\n"
            "[bindings]\r\n"
            "clutch.pad = rb\r\n"
            "reverse.pad = x+lb\r\n";
        currentStore.parse(current, std::strlen(current));
        Settings currentSet;
        input::Map currentMap;
        readStore(currentStore, currentSet, currentMap);
        check(currentMap.bind(input::Fn::kClutch).pad.pad == kPadRB &&
                  currentMap.bind(input::Fn::kReverse).pad.mods[0] == kPadLB,
              "and a driver who moved the pedal onto the right shoulder after the move keeps it there");

        Store movedStore;
        const char* moved =
            "[bindings]\r\n"
            "shift_down.pad = dpad_down\r\n";
        movedStore.parse(moved, std::strlen(moved));
        input::Map mm;
        Settings sm;
        readStore(movedStore, sm, mm);
        check(mm.bind(input::Fn::kDown).pad.pad == kPadDown &&
                  mm.bind(input::Fn::kUp).pad.pad == kPadB,
              "a shift button the driver picked is never read as an old default");

        // And a gauge written before the plate became a dash panel above the minimap.
        Store plateStore;
        const char* plate =
            "[hud]\r\n"
            "clutch = 0\r\n"
            "x = 0.22\r\n"
            "y = 0.44\r\n"
            "scale = 1.3\r\n"
            "back = FF0000FF\r\n";
        plateStore.parse(plate, std::strlen(plate));
        Settings ps;
        input::Map pmap;
        readStore(plateStore, ps, pmap);
        check(!ps.hud.clutch && ps.hud.gear && ps.hud.rpm,
              "the elements the driver switched off stay off across a layout change");
        check(ps.hud.x == Hud{}.x && ps.hud.y == Hud{}.y && ps.hud.back == Hud{}.back &&
                  ps.hud.edge == Hud{}.edge,
              "but the plate itself comes back at the new home, in the new palette");
        check(ps.hud.scale == Hud{}.scale,
              "and a plate from the old shape comes in at the new size, which is the smaller one");
        Store keptStore;
        char kept[160];
        std::snprintf(kept, sizeof kept,
                      "[hud]\r\nlayout = %d\r\nscale = 1.3\r\nx = 0.22\r\ny = 0.44\r\n", kHudLayout);
        const int keptLen = static_cast<int>(std::strlen(kept));
        keptStore.parse(kept, keptLen);
        Settings ks;
        input::Map kmap;
        readStore(keptStore, ks, kmap);
        check(ks.hud.scale == 1.3f && ks.hud.x == 0.22f,
              "but a plate the driver sized in this shape keeps its size and its home");

        // A file the driver edited by hand, with one bad line among the good ones.
        Store edited;
        const char* hand =
            "[transmission]\r\n"
            "gear_limit = 4\r\n"
            "gear_limit_wtf = forty\r\n"
            "[clutch]\r\n"
            "bite_point = not a number\r\n";
        edited.parse(hand, std::strlen(hand));
        Settings c;
        input::Map mc;
        readStore(edited, c, mc);
        check(c.sim.gearLimit == 4, "a hand-edited value lands");
        check(c.sim.bitePoint == sim::Config{}.bitePoint,
              "and a broken number leaves the knob on its default");
        check(std::strcmp(input::nameOf(input::Fn::kUp), "shift_up") == 0,
              "and the names in the file are the names the menu shows");
    }

    // --- control names ----------------------------------------------------------------------
    {
        bool ok = true;
        for (int i = 0; i < input::kPadCount; ++i) {
            const int bit = input::kPadBits[i];
            int back = 0;
            if (!input::padNamed(input::padName(bit), back) || back != bit) ok = false;
        }
        check(ok, "all sixteen pad controls name and unname");

        const uint16_t keys[] = {'A',      'M',      '0',    '7',    0x20,   0x0D,   0x1B,
                                 0x26,     0x28,     0x70,   0x7B,   0x63,   0xA2,   0xA5,
                                 0xBC,     0xC0};
        bool keysOk = true;
        char word[16];
        for (uint16_t vk : keys) {
            input::keyName(vk, word, sizeof(word));
            uint16_t back = 0;
            if (!input::keyNamed(word, back) || back != vk) {
                keysOk = false;
                std::printf("        '%s' for 0x%02X\n", word, vk);
            }
        }
        check(keysOk, "letters, digits, function keys, numpad, space and modifiers round-trip");
        uint16_t vk = 0;
        check(input::keyNamed("LCTRL", vk) && vk == 0xA2, "the names are not fussy about case");
        check(input::keyNamed("ctrl", vk) && vk == 0xA2, "and a bare modifier means the left one");
        check(!input::keyNamed("banana", vk), "a word that is not a key is refused");
        check(!input::keyNamed("f31", vk), "and so is a function key that does not exist");
        input::keyName(0, word, sizeof(word));
        check(word[0] == 0, "and an unset key has no name at all");
    }

    // --- one chord as a line of text -----------------------------------------------------------
    {
        input::Chord c;
        c.pad = kPadRB;
        c.mods[0] = kPadB;
        char text[96];
        input::chordText(c, true, text, sizeof(text));
        check(std::strcmp(text, "rb+b") == 0, "a combination writes as it reads");
        input::Chord back;
        check(input::chordNamed(text, true, back) && back.pad == kPadRB && back.mods[0] == kPadB,
              "and comes back as the same combination");

        c = input::Chord{};
        c.pad = kPadY;
        c.toggle = true;
        input::chordText(c, true, text, sizeof(text));
        check(std::strcmp(text, "y|toggle") == 0 && input::chordNamed(text, true, back) &&
                  back.toggle && back.pad == kPadY,
              "a flag rides on the end of it");

        c = input::Chord{};
        c.pad = kPadRT;
        c.analog = true;
        c.holdThroughMs = 600;
        input::chordText(c, true, text, sizeof(text));
        check(std::strcmp(text, "rt|analog|through=600") == 0 &&
                  input::chordNamed(text, true, back) && back.analog &&
                  back.holdThroughMs == 600,
              "and two of them can");

        c = input::Chord{};
        c.pad = kPadLB;
        c.mods[0] = kKbBase | 0xA2;
        input::chordText(c, true, text, sizeof(text));
        check(std::strcmp(text, "lb+kb:lctrl") == 0 && input::chordNamed(text, true, back) &&
                  back.mods[0] == (kKbBase | 0xA2),
              "a keyboard modifier inside a pad chord says so");

        c = input::Chord{};
        c.key = 'W';
        c.mods[0] = kPadRB;
        input::chordText(c, false, text, sizeof(text));
        check(std::strcmp(text, "w+pad:rb") == 0 && input::chordNamed(text, false, back) &&
                  back.key == 'W' && back.mods[0] == kPadRB,
              "and a pad button inside a keyboard chord says so");

        input::chordText(input::Chord{}, true, text, sizeof(text));
        check(std::strcmp(text, "none") == 0 && input::chordNamed("none", true, back) &&
                  back.pad == kPadNone,
              "an unbound chord is written and read as none");

        // The pad wins where a letter is also a button, because the line says which device it is.
        check(input::chordNamed("a", true, back) && back.pad == kPadA && back.key == 0,
              "in a pad chord, a is the button");
        check(input::chordNamed("a", false, back) && back.key == 'A' && back.pad == kPadNone,
              "and in a keyboard chord, it is the key");
        check(!input::chordNamed("kb:a", true, back),
              "a pad chord cannot be bound to a keyboard key");
        check(!input::chordNamed("y|mystery", true, back), "an unknown flag is refused");
        check(!input::chordNamed("y+shift+ctrl+alt", true, back),
              "and so is a third modifier when only two fit");
    }

    // --- putting a layout away and getting it back -----------------------------------------------
    {
        Store st;
        input::Map map;
        map.loadDefaults();
        input::Chord& pad = map.bind(input::Fn::kClutch).pad;
        pad.pad = kPadLS;
        pad.toggle = true;
        map.bind(input::Fn::kClutch).kb.key = 'Q';
        writeStore(st, Settings{}, map);

        char sec[32];
        slotSection(true, 3, sec, sizeof(sec));
        check(std::strcmp(sec, "bindings_pad_3") == 0, "a slot says which device it belongs to");
        check(!slotFilled(st, true, 3), "and is empty until something is saved in it");
        saveSlot(st, true, 3, map);
        check(slotFilled(st, true, 3), "saving puts that device's side of them away");
        check(!slotFilled(st, false, 3), "and never the other device's");
        const std::string text = st.text();
        check(text.find("[bindings_pad_3]") != std::string::npos &&
                  text.find("clutch = l3|toggle") != std::string::npos,
              "in the same words the live section uses, so the file can be edited by hand");

        // Two layouts on one machine: bringing back the pad one must not undo the keyboard one.
        input::Map back;
        back.loadDefaults();
        back.bind(input::Fn::kClutch).kb.key = 'J';
        check(loadSlot(st, true, 3, back) && back.bind(input::Fn::kClutch).pad.pad == kPadLS &&
                  back.bind(input::Fn::kClutch).pad.toggle &&
                  back.bind(input::Fn::kClutch).kb.key == 'J',
              "loading one device's set leaves the other exactly as the driver had it");
        input::Map untouched;
        untouched.loadDefaults();
        const int keep = untouched.bind(input::Fn::kClutch).pad.pad;
        check(!loadSlot(st, false, 2, untouched) &&
                  untouched.bind(input::Fn::kClutch).pad.pad == keep,
              "an empty slot loads nothing and changes nothing");

        st.set(sec, "clutch", "not a control");
        input::Map ruined;
        ruined.loadDefaults();
        check(!loadSlot(st, true, 3, ruined) && ruined.bind(input::Fn::kClutch).pad.pad == keep,
              "a line that no longer makes sense refuses the whole set rather than half of it");

        check(dropSection(st, sec) && !slotFilled(st, true, 3), "and a slot can be thrown away");
        check(!dropSection(st, "bindings_pad_4"), "asking for one that is not there says so");
    }

    // --- the keys the layer sends in a pad button's place ---------------------------------------------
    {
        Store st;
        input::Synth learned;
        const uint16_t q = 'Q';
        const uint16_t esc = 0x1B;
        learned.seed(kPadRB, &q, 1);
        learned.seed(kPadMenu, &esc, 1);
        writePadKeys(st, learned, 1234);
        const std::string text = st.text();
        check(text.find("[padkeys]") != std::string::npos &&
                  text.find("rb = q") != std::string::npos && text.find("menu = esc") != std::string::npos,
              "a proved pair is written in the words the screens use, so the file can be edited by hand");
        check(text.find("build = 1234") != std::string::npos,
              "with the layer it was seen on, because another build's file sends it elsewhere");

        input::Synth back;
        readPadKeys(st, back, 1234);
        uint16_t one[4] = {0}, two[4] = {0};
        check(back.stateOf(kPadRB) == input::Synth::State::kTaken &&
                  back.keysOf(kPadRB, one, 4) == 1 && one[0] == q &&
                  back.keysOf(kPadMenu, two, 4) == 1 && two[0] == 0x1B,
              "the next session believes them without another press");  // §11
        input::Synth other;
        readPadKeys(st, other, 4321);
        check(other.learnedCount() == 0 && other.keysOf(kPadRB, one, 4) == 0,
              "and refuses the whole section for a different one, rather than taking the wrong key");

        Store over;
        writePadKeys(over, input::Synth{}, 1234);
        input::Synth cleared;
        readPadKeys(over, cleared, 1234);
        check(cleared.keysOf(kPadRB, one, 4) == 0 && over.str(kPadKeys, "rb", "")[0] == 0,
              "a session that stopped believing a pair writes the line empty, so it does not come back");

        Store junk;
        junk.set(kPadKeys, "build", "1234");
        junk.set(kPadKeys, "rb", "notakey");
        junk.set(kPadKeys, "lb", "q, nonsense");
        input::Synth half;
        readPadKeys(junk, half, 1234);
        uint16_t got[4] = {0};
        check(half.keysOf(kPadRB, got, 4) == 0 && half.stateOf(kPadRB) == input::Synth::State::kFree &&
                  half.stateOf(kPadLB) == input::Synth::State::kTaken,
              "a hand-edited line that no longer makes sense seeds nothing, and the good one still does");
    }

    // --- a gearbox remembered for the model -------------------------------------------------------
    {
        Store st;
        const uint32_t model = 0x5A9C31;
        gbx::Readings r;
        r.valid = true;
        r.gearCount = 7;
        r.first = 1;
        r.reverse = 0;
        r.engaged = 2;
        r.wanted = 2;
        r.lowest = 0;
        r.highest = 6;
        r.driveState = 0;
        r.clutchNow = 1.0f;
        r.handling = 0x140012340;
        const float ratios[7] = {-3.2f, 3.6f, 2.4f, 1.8f, 1.4f, 1.1f, 0.9f};
        for (int i = 0; i < 7; ++i) r.ratio[i] = ratios[i];
        r.ratioCount = 7;

        char sec[32];
        vehicleSection(model, sec, sizeof(sec));
        check(std::strcmp(sec, "vehicle_5938225") == 0, "the profile is named after the model hash");
        SavedBox none;
        check(!readBox(st, model, none), "and there is no profile until one is read");

        saveBox(st, model, r);
        SavedBox b;
        check(readBox(st, model, b) && b.known && b.count == 7 && b.ratioCount == 7,
              "once it is read, the box comes back from the file");
        check(b.ask == -1, "and a box from a ride where nothing had to be asked has no answer on it");
        sim::Gears g;
        boxToGears(b, 8, g);
        const sim::Gears live = gbx::toGears(r, 8);
        check(g.count == live.count && g.first == live.first && g.reverse == live.reverse &&
                  g.top == live.top && g.fromGame,
              "and it maps to the same transmission the game reported");
        bool same = true;
        for (int i = 0; i < 7; ++i)
            if (g.ratio[i] != live.ratio[i]) same = false;
        check(same, "ratio for ratio");
        boxToGears(b, 5, g);
        check(g.top == 5, "and the driver's gear limit still applies to a remembered box");

        // Which question a box answered is part of what that car is, not a detail of the ride that found
        // it out: a gearbox that needed asking needs asking every shift, and a session that re-learns it
        // from the beginning every time the game starts is the complaint, not the answer.
        saveBox(st, model, r, 2);
        SavedBox ans;
        check(readBox(st, model, ans) && ans.ask == 2,
              "so the rung a box took its gear on is kept in its profile with its ratios");  // §11
        saveBox(st, model, r);
        check(readBox(st, model, ans) && ans.ask == 2,
              "and keeping the box again on a ride that asked nothing does not forget it");

        // A truncated profile: two ratios and nothing else.
        Store part;
        part.setInt("vehicle_99", "gears", 6);
        part.setInt("vehicle_99", "first", 1);
        part.setInt("vehicle_99", "reverse", -1);
        part.setFlt("vehicle_99", "ratio_0", 3.4f);
        SavedBox pb;
        check(readBox(part, 99, pb) && pb.count == 6 && pb.ratioCount == 1,
              "a half-written profile is usable, not fatal");
        check(!readBox(part, 12345, pb), "and an unknown model has none");
        Store junk;
        junk.setInt("vehicle_77", "gears", 99);
        check(!readBox(junk, 77, pb), "a profile claiming ninety-nine gears is refused");

        char path[260];
        configPath("C:\\games\\vice", path, sizeof(path));
        check(std::strcmp(path, "C:\\games\\vice\\LeonidaShiftWorks.ini") == 0,
              "the file lives beside the game's own log");
        configPath("C:\\games\\vice\\", path, sizeof(path));
        check(std::strcmp(path, "C:\\games\\vice\\LeonidaShiftWorks.ini") == 0,
              "whether or not the folder already ended in a slash");
    }

    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}

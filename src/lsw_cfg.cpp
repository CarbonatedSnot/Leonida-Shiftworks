#include "lsw_cfg.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace lsw::cfg {
namespace {

char* trim(char* s) {
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
    size_t n = std::strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) s[--n] = 0;
    return s;
}

// A comment starts the line, or follows a space: a value may keep its own punctuation.
void stripComment(char* s) {
    if (*s == ';' || *s == '#') {
        *s = 0;
        return;
    }
    for (char* p = s + 1; *p; ++p) {
        if ((*p == ';' || *p == '#') && (p[-1] == ' ' || p[-1] == '\t')) {
            *p = 0;
            return;
        }
    }
}

const Store::Row* find(const Store::Section* s, const std::string& key) {
    if (!s) return nullptr;
    for (const auto& r : s->rows)
        if (r.key == key) return &r;
    return nullptr;
}

float toFloat(const char* v, float def) {
    if (!v || !*v) return def;
    char* end = nullptr;
    const float f = std::strtof(v, &end);
    return end == v ? def : f;
}

int toInt(const char* v, int def) {
    if (!v || !*v) return def;
    char* end = nullptr;
    const long n = std::strtol(v, &end, 10);
    return end == v ? def : static_cast<int>(n);
}

bool flag(const char* v, int def) {
    if (!v || !*v) return def != 0;
    if (std::strcmp(v, "1") == 0 || _stricmp(v, "true") == 0 || _stricmp(v, "yes") == 0 ||
        _stricmp(v, "on") == 0)
        return true;
    if (std::strcmp(v, "0") == 0 || _stricmp(v, "false") == 0 || _stricmp(v, "no") == 0 ||
        _stricmp(v, "off") == 0)
        return false;
    return def != 0;
}

uint32_t toColor(const char* v, uint32_t def) {
    if (!v || !*v) return def;
    while (*v == ' ') ++v;
    if (v[0] == '0' && (v[1] == 'x' || v[1] == 'X')) v += 2;
    // Unsigned, because a colour with an alpha channel is over half of 0xFFFFFFFF, and a
    // signed long would round every opaque colour down to 0x7FFFFFFF.
    char* end = nullptr;
    const unsigned long n = std::strtoul(v, &end, 16);
    if (end == v) return def;
    return static_cast<uint32_t>(n);
}

}  // namespace

Store::Section& Store::want(const std::string& name) {
    for (auto& s : secs_)
        if (s.name == name) return s;
    secs_.push_back(Section{name, {}});
    return secs_.back();
}

const Store::Section* Store::section(const std::string& name) const {
    for (const auto& s : secs_)
        if (s.name == name) return &s;
    return nullptr;
}

const char* Store::str(const std::string& sec, const std::string& key, const char* def) const {
    const Row* r = find(section(sec), key);
    return r ? r->value.c_str() : def;
}

int Store::integer(const std::string& sec, const std::string& key, int def) const {
    return toInt(str(sec, key, nullptr), def);
}

float Store::flt(const std::string& sec, const std::string& key, float def) const {
    return toFloat(str(sec, key, nullptr), def);
}

bool Store::boolean(const std::string& sec, const std::string& key, bool def) const {
    const char* v = str(sec, key, nullptr);
    return v ? flag(v, def ? 1 : 0) : def;
}

uint32_t Store::color(const std::string& sec, const std::string& key, uint32_t def) const {
    const char* v = str(sec, key, nullptr);
    return v ? toColor(v, def) : def;
}

void Store::set(const std::string& sec, const std::string& key, const std::string& value) {
    Section& s = want(sec);
    for (auto& r : s.rows)
        if (r.key == key) {
            r.value = value;
            return;
        }
    s.rows.push_back(Row{key, value});
}

void Store::setInt(const std::string& sec, const std::string& key, int v) {
    char b[24];
    std::snprintf(b, sizeof(b), "%d", v);
    set(sec, key, b);
}

void Store::setFlt(const std::string& sec, const std::string& key, float v) {
    char b[32];
    std::snprintf(b, sizeof(b), "%g", static_cast<double>(v));
    set(sec, key, b);
}

void Store::setBool(const std::string& sec, const std::string& key, bool v) {
    set(sec, key, v ? "1" : "0");
}

void Store::setColor(const std::string& sec, const std::string& key, uint32_t v) {
    char b[12];
    std::snprintf(b, sizeof(b), "%08X", v);
    set(sec, key, b);
}

void Store::parse(const char* text, size_t len) {
    std::string section;
    size_t at = 0;
    while (at < len) {
        size_t e = at;
        while (e < len && text[e] != '\n') ++e;
        std::string line(text + at, e - at);
        at = e + (e < len ? 1 : 0);

        char* body = trim(&line[0]);
        stripComment(body);
        if (!*body) continue;
        if (*body == '[') {
            char* close = std::strchr(body, ']');
            if (close) {
                *close = 0;
                section = trim(body + 1);
            }
            continue;
        }
        char* eq = std::strchr(body, '=');
        if (!eq) continue;
        *eq = 0;
        const std::string key = trim(body);
        const std::string value = trim(eq + 1);
        if (key.empty()) continue;
        want(section).rows.push_back(Row{key, value});
    }
}

std::string Store::text() const {
    std::string out;
    for (const auto& s : secs_) {
        if (!out.empty()) out += "\r\n";
        out += "[" + s.name + "]\r\n";
        for (const auto& r : s.rows) out += r.key + " = " + r.value + "\r\n";
    }
    return out;
}

bool Store::loadFile(const char* path) {
    if (!path || !*path) return false;
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size < 0) size = 0;
    if (size > 4 << 20) size = 4 << 20;  // a settings file is small; do not trust a big one
    std::string buf(static_cast<size_t>(size), '\0');
    const size_t got = size ? std::fread(&buf[0], 1, static_cast<size_t>(size), f) : 0;
    std::fclose(f);
    buf.resize(got);
    parse(buf.data(), buf.size());
    return true;
}

bool Store::saveFile(const char* path) const {
    if (!path || !*path) return false;
    std::FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    const std::string body = text();
    const size_t wrote = body.empty() ? 0 : std::fwrite(body.data(), 1, body.size(), f);
    std::fclose(f);
    return wrote == body.size();
}

void vehicleSection(uint32_t model, char* out, int cap) {
    std::snprintf(out, cap, "%s%u", kVehicle, model);
}

// A native argument that the SDK calls a BOOL, kept honest: it is one or zero, whatever the file
// or the menu says.
int clampBit(int v) { return v ? 1 : 0; }

// --- the fallback shapes ----------------------------------------------------------------------

// Seven kinds of drivetrain, as numbers that behave like the class rather than like a particular
// car: index 0 is reverse and the ratios climb from there. A car whose gearbox LSW can read never
// uses these, and the vehicle screen says which cars did.
struct Shape {
    const char* name;
    int forward;
    float top;      // the tallest ratio, in 1st
    float tail;     // the last gear, for the overdrive a sedan has and a crawler does not
    float rev;
};

const Shape kShapes[7] = {
    {"sport", 6, 3.62f, 0.81f, -3.42f},
    {"supercar", 7, 3.15f, 0.72f, -3.71f},
    {"muscle", 5, 2.66f, 0.67f, -2.88f},
    {"sedan", 6, 3.79f, 0.58f, -3.16f},
    {"suv", 8, 4.70f, 0.62f, -3.39f},
    {"pickup", 6, 4.17f, 0.65f, -3.67f},
    {"offroad", 4, 3.64f, 1.00f, -3.24f},
};

const char* fallbackName(int which) {
    if (which == kFallbackAuto) return "auto";
    if (which < 0 || which >= kFallbackCount) return "auto";
    return kShapes[which - 1].name;
}

int fallbackNamed(const char* text) {
    if (!text || !*text) return kFallbackAuto;
    for (int i = 0; i < 7; ++i) {
        if (std::strcmp(text, kShapes[i].name) == 0) return i + 1;
    }
    return kFallbackAuto;
}

void fallbackGears(int which, sim::Gears& out) {
    const Shape& s = kShapes[which == kFallbackAuto ? 0 : (which - 1)];
    out = sim::Gears{};
    out.count = s.forward + 1;  // reverse takes index 0
    out.first = 1;
    out.reverse = 0;
    out.top = s.forward;
    out.fromGame = false;
    out.ratio[0] = s.rev;
    for (int i = 0; i < s.forward && i + 1 < sim::kMaxGears; ++i) {
        // Spread the rest geometrically between the two ends, which is what a real ladder does.
        const float t = s.forward > 1 ? static_cast<float>(i) / static_cast<float>(s.forward - 1)
                                      : 0.0f;
        out.ratio[i + 1] = s.top * std::pow(s.tail / s.top, t);
    }
}

void readStore(const Store& st, Settings& s, input::Map& map) {
    const char* g = kGeneral;
    s.device = st.integer(g, "device", s.device);
    s.intercept = st.boolean(g, "intercept", s.intercept);
    s.perVehicle = st.boolean(g, "per_vehicle", s.perVehicle);
    s.analogWanted = st.boolean(g, "analog_clutch", s.analogWanted);
    s.logFile = st.boolean(g, "log", s.logFile);
    s.tab = st.integer(g, "tab", s.tab);
    s.fallback = fallbackNamed(st.str(g, "fallback", "auto"));
    s.killInstant = clampBit(st.integer(g, "engine_instant", s.killInstant));
    s.killLast = clampBit(st.integer(g, "engine_last", s.killLast));

    sim::Config& c = s.sim;
    const char* t = kTransmission;
    c.shiftDelayMs = st.integer(t, "shift_delay_ms", c.shiftDelayMs);
    c.sequentialOnly = st.boolean(t, "sequential_only", c.sequentialOnly);
    c.gearLimit = st.integer(t, "gear_limit", c.gearLimit);
    c.allowReverse = st.boolean(t, "allow_reverse", c.allowReverse);
    c.allowNeutral = st.boolean(t, "allow_neutral", c.allowNeutral);
    c.clutchlessShifts = st.boolean(t, "clutchless", c.clutchlessShifts);
    c.clutchNeeded = st.flt(t, "clutch_needed", c.clutchNeeded);
    c.revMatch = st.boolean(t, "rev_match", c.revMatch);
    c.revMatchWindow = st.flt(t, "rev_match_window", c.revMatchWindow);
    c.overRevFactor = st.flt(t, "over_rev_factor", c.overRevFactor);
    c.shiftPatience = st.flt(t, "shift_patience", c.shiftPatience);

    const char* k = kClutch;
    c.bitePoint = st.flt(k, "bite_point", c.bitePoint);
    c.biteRange = st.flt(k, "bite_range", c.biteRange);
    c.sensitivity = st.flt(k, "sensitivity", c.sensitivity);
    c.engageRate = st.flt(k, "engage_rate", c.engageRate);
    c.releaseRate = st.flt(k, "release_rate", c.releaseRate);
    c.clutchAssist = st.boolean(k, "assist", c.clutchAssist);
    c.assistDepth = st.flt(k, "assist_depth", c.assistDepth);
    c.grindClutchless = st.boolean(k, "grind", c.grindClutchless);
    c.grindSeconds = st.flt(k, "grind_seconds", c.grindSeconds);
    c.clutchAtStandstill = st.boolean(k, "clutch_at_rest", c.clutchAtStandstill);
    c.clutchDump = st.boolean(k, "clutch_dump", c.clutchDump);
    c.dumpPedal = st.flt(k, "dump_pedal", c.dumpPedal);
    c.dumpWindow = st.flt(k, "dump_window", c.dumpWindow);
    c.dumpThrottle = st.flt(k, "dump_throttle", c.dumpThrottle);
    c.dumpHold = st.flt(k, "dump_hold", c.dumpHold);
    c.launchAssist = st.boolean(k, "launch_assist", c.launchAssist);
    c.launchAssistSpeed = st.flt(k, "launch_speed", c.launchAssistSpeed);
    c.launchSlipLimit = st.flt(k, "launch_slip", c.launchSlipLimit);

    const char* e = kEngine;
    c.stalling = st.boolean(e, "stalling", c.stalling);
    c.stallRpmFactor = st.flt(e, "stall_rpm_factor", c.stallRpmFactor);
    c.stallGrip = st.flt(e, "stall_grip", c.stallGrip);
    c.stallThrottle = st.flt(e, "stall_throttle", c.stallThrottle);
    c.restartAfterStall = st.boolean(e, "restart_after_stall", c.restartAfterStall);
    c.restartDelay = st.flt(e, "restart_delay", c.restartDelay);
    c.engineBraking = st.boolean(e, "engine_braking", c.engineBraking);

    const char* h = kHud;
    s.hud.show = st.boolean(h, "show", s.hud.show);
    s.hud.gear = st.boolean(h, "gear", s.hud.gear);
    s.hud.rpm = st.boolean(h, "rpm", s.hud.rpm);
    s.hud.clutch = st.boolean(h, "clutch", s.hud.clutch);
    s.hud.mode = st.boolean(h, "mode", s.hud.mode);
    s.hud.note = st.boolean(h, "note", s.hud.note);
    s.hud.speed = st.boolean(h, "speed", s.hud.speed);
    // Not plate geometry: a rendering valve. Whether the baked chrome reaches the screen at all is a thing
    // only a game session can say, so a driver who found it drawing black boxes keeps it off through a
    // layout change rather than having it handed back to them.
    s.hud.chrome = st.boolean(h, "chrome", s.hud.chrome);
    // The same kind of valve, and for the same reason it is not plate geometry: a driver who reads a needle
    // that trails as a needle that lies keeps it off, and the answer belongs in the file rather than in a
    // rebuild. Nothing else in [hud] is allowed to make the readings later than the car's.
    s.hud.anim = st.boolean(h, "anim", s.hud.anim);
    // The plate changed shape, so a file written before it holds the old silhouette's geometry and
    // palette. Those keys are not a choice worth keeping: the home along the minimap, the strip-or-dial
    // switch, the size and the four colours come from this build. What the driver decided about - which
    // elements are shown - is left exactly where they left it.
    const bool oldPlate = st.integer(h, "layout", 0) < kHudLayout;
    if (oldPlate) s.hud.scale = cfg::Hud{}.scale;
    else s.hud.scale = st.flt(h, "scale", s.hud.scale);
    if (!oldPlate) {
        s.hud.x = st.flt(h, "x", s.hud.x);
        s.hud.y = st.flt(h, "y", s.hud.y);
        s.hud.bar = st.boolean(h, "bar", s.hud.bar);
        s.hud.back = st.color(h, "back", s.hud.back);
        s.hud.edge = st.color(h, "edge", s.hud.edge);
        s.hud.ink = st.color(h, "ink", s.hud.ink);
        s.hud.cool = st.color(h, "cool", s.hud.cool);
        s.hud.violet = st.color(h, "violet", s.hud.violet);
        s.hud.warn = st.color(h, "warn", s.hud.warn);
    }

    map.loadDefaults();
    // A file written against an earlier pad layout keeps the current one wherever the driver never moved
    // the button: a stored chord that still names an old default is not a preference, and losing a shift
    // button or a pedal to a stale file is how a mod ends up "not working".
    const int padLayout = st.integer(kGeneral, "pad_layout", 0);
    for (int i = 0; i < static_cast<int>(input::Fn::kCount); ++i) {
        const input::Fn f = static_cast<input::Fn>(i);
        char key[48];
        std::snprintf(key, sizeof(key), "%s.pad", input::nameOf(f));
        const char* pad = st.str(kBindings, key, nullptr);
        if (pad) {
            input::Chord c2;
            input::Chord old[4];
            const bool named = input::chordNamed(pad, true, c2);
            // Read first, then judge: the chord has to exist before it can be recognised as the old
            // default it never moved from. The keyboard side below is loaded either way.
            bool untouched = false;
            if (named && padLayout < kPadLayout) {
                const int was = input::legacyPadChords(f, old, 4);
                for (int w = 0; w < was && !untouched; ++w)
                    untouched = input::sameChord(c2, old[w]);
            }
            if (named && !untouched) map.bind(f).pad = c2;
        }
        std::snprintf(key, sizeof(key), "%s.kb", input::nameOf(f));
        const char* kb = st.str(kBindings, key, nullptr);
        if (kb) {
            input::Chord c2;
            if (input::chordNamed(kb, false, c2)) map.bind(f).kb = c2;
        }
    }
}

// --- the knobs ----------------------------------------------------------------------------

void writeStore(Store& st, const Settings& s, const input::Map& map) {
    const char* g = kGeneral;
    st.setInt(g, "device", s.device);
    st.setBool(g, "intercept", s.intercept);
    st.setBool(g, "per_vehicle", s.perVehicle);
    st.setBool(g, "analog_clutch", s.analogWanted);
    st.setBool(g, "log", s.logFile);
    st.setInt(g, "tab", s.tab);
    st.setInt(g, "pad_layout", kPadLayout);  // which pad layout this file was written against
    st.set(g, "fallback", fallbackName(s.fallback));
    st.setInt(g, "engine_instant", clampBit(s.killInstant));
    st.setInt(g, "engine_last", clampBit(s.killLast));

    const sim::Config& c = s.sim;
    const char* t = kTransmission;
    st.setInt(t, "shift_delay_ms", c.shiftDelayMs);
    st.setBool(t, "sequential_only", c.sequentialOnly);
    st.setInt(t, "gear_limit", c.gearLimit);
    st.setBool(t, "allow_reverse", c.allowReverse);
    st.setBool(t, "allow_neutral", c.allowNeutral);
    st.setBool(t, "clutchless", c.clutchlessShifts);
    st.setFlt(t, "clutch_needed", c.clutchNeeded);
    st.setBool(t, "rev_match", c.revMatch);
    st.setFlt(t, "rev_match_window", c.revMatchWindow);
    st.setFlt(t, "over_rev_factor", c.overRevFactor);
    st.setFlt(t, "shift_patience", c.shiftPatience);

    const char* k = kClutch;
    st.setFlt(k, "bite_point", c.bitePoint);
    st.setFlt(k, "bite_range", c.biteRange);
    st.setFlt(k, "sensitivity", c.sensitivity);
    st.setFlt(k, "engage_rate", c.engageRate);
    st.setFlt(k, "release_rate", c.releaseRate);
    st.setBool(k, "assist", c.clutchAssist);
    st.setFlt(k, "assist_depth", c.assistDepth);
    st.setBool(k, "grind", c.grindClutchless);
    st.setFlt(k, "grind_seconds", c.grindSeconds);
    st.setBool(k, "clutch_at_rest", c.clutchAtStandstill);
    st.setBool(k, "clutch_dump", c.clutchDump);
    st.setFlt(k, "dump_pedal", c.dumpPedal);
    st.setFlt(k, "dump_window", c.dumpWindow);
    st.setFlt(k, "dump_throttle", c.dumpThrottle);
    st.setFlt(k, "dump_hold", c.dumpHold);
    st.setBool(k, "launch_assist", c.launchAssist);
    st.setFlt(k, "launch_speed", c.launchAssistSpeed);
    st.setFlt(k, "launch_slip", c.launchSlipLimit);

    const char* e = kEngine;
    st.setBool(e, "stalling", c.stalling);
    st.setFlt(e, "stall_rpm_factor", c.stallRpmFactor);
    st.setFlt(e, "stall_grip", c.stallGrip);
    st.setFlt(e, "stall_throttle", c.stallThrottle);
    st.setBool(e, "restart_after_stall", c.restartAfterStall);
    st.setFlt(e, "restart_delay", c.restartDelay);
    st.setBool(e, "engine_braking", c.engineBraking);

    const char* h = kHud;
    st.setInt(h, "layout", kHudLayout);
    st.setBool(h, "show", s.hud.show);
    st.setBool(h, "gear", s.hud.gear);
    st.setBool(h, "rpm", s.hud.rpm);
    st.setBool(h, "clutch", s.hud.clutch);
    st.setBool(h, "mode", s.hud.mode);
    st.setBool(h, "note", s.hud.note);
    st.setBool(h, "speed", s.hud.speed);
    st.setBool(h, "chrome", s.hud.chrome);
    st.setBool(h, "anim", s.hud.anim);
    st.setFlt(h, "x", s.hud.x);
    st.setFlt(h, "y", s.hud.y);
    st.setFlt(h, "scale", s.hud.scale);
    st.setBool(h, "bar", s.hud.bar);
    st.setColor(h, "back", s.hud.back);
    st.setColor(h, "edge", s.hud.edge);
    st.setColor(h, "ink", s.hud.ink);
    st.setColor(h, "cool", s.hud.cool);
    st.setColor(h, "violet", s.hud.violet);
    st.setColor(h, "warn", s.hud.warn);

    for (int i = 0; i < static_cast<int>(input::Fn::kCount); ++i) {
        const input::Fn f = static_cast<input::Fn>(i);
        char key[48], val[96];
        std::snprintf(key, sizeof(key), "%s.pad", input::nameOf(f));
        input::chordText(map.bind(f).pad, true, val, sizeof(val));
        st.set(kBindings, key, val);
        std::snprintf(key, sizeof(key), "%s.kb", input::nameOf(f));
        input::chordText(map.bind(f).kb, false, val, sizeof(val));
        st.set(kBindings, key, val);
    }
}

// --- the pad buttons the layer turns into keys -------------------------------------------------

// Read through lsw::input::Synth's own seeding call rather than by reaching into it: a pair the driver
// typed into the file by hand goes through the same door as one that was watched for, and a name that no
// longer makes sense is dropped there. The stamp is the layer's, because another build's bindings file
// sends the same button somewhere else, and taking the wrong key off the game is worse than taking none.
void readPadKeys(const Store& st, input::Synth& synth, uint32_t stamp) {
    if (st.integer(kPadKeys, "build", 0) != static_cast<int>(stamp)) return;
    for (int i = 0; i < input::kPadCount; ++i) {
        const int bit = input::kPadBits[i];
        const char* text = st.str(kPadKeys, input::padName(bit), "");
        if (text == nullptr || !*text) continue;
        uint16_t keys[input::Synth::kMaxKeys];
        int n = 0;
        for (const char* p = text; *p && n < input::Synth::kMaxKeys;) {
            while (*p == ' ' || *p == '\t' || *p == ',') ++p;
            char word[24];
            int w = 0;
            while (*p && *p != ',' && w + 1 < static_cast<int>(sizeof(word))) word[w++] = *p++;
            word[w] = 0;
            if (w == 0) break;
            uint16_t vk = 0;
            if (input::keyNamed(word, vk) && vk != 0) keys[n++] = vk;
        }
        if (n > 0) synth.seed(bit, keys, n);
    }
}

// Every button the file has ever been told about is written, including with nothing in it, so a pair LSW
// stopped believing does not survive the session that dropped it.
void writePadKeys(Store& st, const input::Synth& synth, uint32_t stamp) {
    st.setInt(kPadKeys, "build", static_cast<int>(stamp));
    for (int i = 0; i < input::kPadCount; ++i) {
        const int bit = input::kPadBits[i];
        uint16_t keys[input::Synth::kMaxKeys];
        const int n = synth.keysOf(bit, keys, input::Synth::kMaxKeys);
        char text[input::Synth::kMaxKeys * 12] = "";
        int at = 0;
        for (int k = 0; k < n; ++k) {
            char nm[24];
            input::keyName(keys[k], nm, static_cast<int>(sizeof(nm)));
            if (at + static_cast<int>(std::strlen(nm)) + 2 < static_cast<int>(sizeof(text)))
                at += std::snprintf(text + at, sizeof(text) - at, "%s%s", at ? ", " : "", nm);
        }
        st.set(kPadKeys, input::padName(bit), text);
    }
}

// --- the binding sets -----------------------------------------------------------------------

void slotSection(bool forPad, int slot, char* out, int cap) {
    if (slot < 1) slot = 1;
    if (slot > kBindSlots) slot = kBindSlots;
    // "bindings_pad_2", "bindings_kb_4": the device and the slot in the name, so a section list
    // read by hand says which is which.
    std::snprintf(out, cap, "bindings_%s_%d", forPad ? "pad" : "kb", slot);
}

// One device's side of [bindings], copied into a slot or read back out of one. The keys are the
// same words the active section uses, which is what makes a slot loadable by the same code.
void saveSlot(Store& st, bool forPad, int slot, const input::Map& map) {
    char sec[32], key[48], val[96];
    slotSection(forPad, slot, sec, sizeof(sec));
    for (int i = 0; i < static_cast<int>(input::Fn::kCount); ++i) {
        const input::Fn f = static_cast<input::Fn>(i);
        input::chordText(forPad ? map.bind(f).pad : map.bind(f).kb, forPad, val, sizeof(val));
        std::snprintf(key, sizeof(key), "%s", input::nameOf(f));
        st.set(sec, key, val);
    }
}

bool slotFilled(const Store& st, bool forPad, int slot) {
    char sec[32], key[48];
    slotSection(forPad, slot, sec, sizeof(sec));
    for (int i = 0; i < static_cast<int>(input::Fn::kCount); ++i) {
        const input::Fn f = static_cast<input::Fn>(i);
        std::snprintf(key, sizeof(key), "%s", input::nameOf(f));
        if (st.str(sec, key, nullptr) != nullptr) return true;
    }
    return false;
}

bool loadSlot(const Store& st, bool forPad, int slot, input::Map& map) {
    char sec[32], key[48];
    slotSection(forPad, slot, sec, sizeof(sec));
    if (!st.section(sec)) return false;
    // Read the whole slot before touching anything: a half-parsed set would leave the driver
    // with one button from each of two layouts.
    input::Map copy = map;
    int applied = 0;
    for (int i = 0; i < static_cast<int>(input::Fn::kCount); ++i) {
        const input::Fn f = static_cast<input::Fn>(i);
        std::snprintf(key, sizeof(key), "%s", input::nameOf(f));
        const char* text = st.str(sec, key, nullptr);
        if (!text) continue;
        input::Chord c;
        if (!input::chordNamed(text, forPad, c)) return false;
        if (forPad)
            copy.bind(f).pad = c;
        else
            copy.bind(f).kb = c;
        ++applied;
    }
    if (applied == 0) return false;
    map = copy;
    return true;
}

bool dropSection(Store& st, const std::string& name) {
    std::vector<Store::Section>& secs = st.mutableSections();
    for (size_t i = 0; i < secs.size(); ++i) {
        if (secs[i].name == name) {
            secs.erase(secs.begin() + static_cast<long>(i));
            return true;
        }
    }
    return false;
}

// --- what the box actually has --------------------------------------------------------------

void saveBox(Store& st, uint32_t model, const gbx::Readings& r, int ask) {
    char sec[32];
    vehicleSection(model, sec, sizeof(sec));
    st.setInt(sec, "gears", r.gearCount);
    st.setInt(sec, "first", r.first);
    st.setInt(sec, "reverse", r.reverse);
    st.setInt(sec, "top", r.gearCount > 0 ? r.gearCount - 1 : 0);
    // Only an answer is kept, never its absence: a box remembered on a ride where nothing had to be asked
    // has no right to erase the answer an earlier ride found.
    if (ask >= 0) st.setInt(sec, "ask", ask);
    for (int i = 0; i < r.ratioCount && i < sim::kMaxGears; ++i) {
        char key[24];
        std::snprintf(key, sizeof(key), "ratio_%d", i);
        st.setFlt(sec, key, r.ratio[i]);
    }
}

bool readBox(const Store& st, uint32_t model, SavedBox& out) {
    char sec[32];
    vehicleSection(model, sec, sizeof(sec));
    if (!st.section(sec)) return false;
    out = SavedBox{};
    out.count = st.integer(sec, "gears", 0);
    if (out.count < 1 || out.count > sim::kMaxGears) return false;
    out.first = st.integer(sec, "first", 1);
    out.reverse = st.integer(sec, "reverse", -1);
    out.top = st.integer(sec, "top", out.count - 1);
    out.ask = st.integer(sec, "ask", -1);
    for (int i = 0; i < out.count && i < sim::kMaxGears; ++i) {
        char key[24];
        std::snprintf(key, sizeof(key), "ratio_%d", i);
        const char* v = st.str(sec, key, nullptr);
        if (!v) break;
        out.ratio[i] = toFloat(v, 0);
        ++out.ratioCount;
    }
    out.known = true;
    return true;
}

void boxToGears(const SavedBox& b, int gearLimit, sim::Gears& out) {
    out = sim::Gears{};
    out.count = b.count;
    out.first = b.first;
    out.reverse = b.reverse;
    out.top = b.top;
    if (gearLimit > 0 && b.first + gearLimit - 1 < out.top) out.top = b.first + gearLimit - 1;
    for (int i = 0; i < b.ratioCount && i < sim::kMaxGears; ++i) out.ratio[i] = b.ratio[i];
    // A remembered table is still the game's own numbers, only read on an earlier drive.
    out.fromGame = b.ratioCount > 0;
}

void configPath(const char* dir, char* out, int cap) {
    if (!dir || !*dir) {
        std::snprintf(out, cap, "LeonidaShiftWorks.ini");
        return;
    }
    const size_t n = std::strlen(dir);
    const bool slash = n > 0 && (dir[n - 1] == '\\' || dir[n - 1] == '/');
    std::snprintf(out, cap, "%s%sLeonidaShiftWorks.ini", dir, slash ? "" : "\\");
}

}  // namespace lsw::cfg

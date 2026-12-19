// The settings that survive a session (§11). A store of sections and keys, the look of
// the HUD (§9), the toggles §5 asks to be independent, and the per-vehicle profiles §8
// needs once a gearbox has been read.
//
// Parsing and serialising are text work with no game in sight, so all of it runs as a
// host test; the plugin only hands over a file name, which it takes from ViceHook.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "lsw_gbx.h"
#include "lsw_input.h"
#include "lsw_sim.h"

namespace lsw::cfg {

// Order is kept, on sections and on keys, because the file is meant to be read by a
// person. A key that LSW does not know is carried through untouched, so an older build
// cannot destroy what a newer one wrote.
class Store {
public:
    struct Row {
        std::string key, value;
    };
    struct Section {
        std::string name;
        std::vector<Row> rows;
    };

    void clear() { secs_.clear(); }
    // False when the file could not be opened; a short or broken file is not an error,
    // the lines that parsed stand and the rest keeps its default.
    bool loadFile(const char* path);
    bool saveFile(const char* path) const;
    void parse(const char* text, size_t len);
    // The whole file, with CRLF endings, so Notepad is a reasonable editor.
    std::string text() const;

    const Section* section(const std::string& name) const;
    const char* str(const std::string& sec, const std::string& key, const char* def) const;
    int integer(const std::string& sec, const std::string& key, int def) const;
    float flt(const std::string& sec, const std::string& key, float def) const;
    bool boolean(const std::string& sec, const std::string& key, bool def) const;
    // 0xAARRGGBB, written as RRGGBB or AARRGGBB with or without 0x.
    uint32_t color(const std::string& sec, const std::string& key, uint32_t def) const;

    void set(const std::string& sec, const std::string& key, const std::string& value);
    void setInt(const std::string& sec, const std::string& key, int v);
    void setFlt(const std::string& sec, const std::string& key, float v);
    void setBool(const std::string& sec, const std::string& key, bool v);
    void setColor(const std::string& sec, const std::string& key, uint32_t v);

    const std::vector<Section>& sections() const { return secs_; }
    std::vector<Section>& mutableSections() { return secs_; }

private:
    Section& want(const std::string& name);
    std::vector<Section> secs_;
};

// Where the gauge sits and what it shows. Positions are a share of the frame, so the
// same settings land in the right place at 1080p and at 4K.
struct Hud {
    bool show = true;
    bool gear = true;
    bool rpm = true;
    bool clutch = true;
    bool mode = true;
    bool note = true;   // why a shift was refused
    bool speed = true;  // ground speed in mph, over the mode sign
    float x = 0.1795f;  // the plate's left edge, a hand's width right of the minimap's own right edge
    float y = 0.9741f;  // and its bottom, standing on the map's bottom rather than on top of it
    // One, because the plate is measured off the minimap: the map's width times this. Smaller shrinks it
    // away from the map it is meant to look like part of, larger grows it past the screen's left edge.
    float scale = 1.0f;
    bool bar = false;  // a strip along the bottom instead of the dial
    // Draw the plate's curves from the baked PNG chrome (tools/make-chrome.py) rather than out of stacked
    // rectangles. On by default because a rectangle can only approach a curve and it shows; off, or absent
    // on a layer that cannot load an image, and every shape falls back to the band-built one it had before.
    bool chrome = true;
    // Paint the plate's changes as changes: the lever thrown along its rails from one hole to the next, the
    // gear figure punched once as it lands, the revs and the speed wound onto their new values instead of
    // dropped on them. Off, the plate is drawn exactly as the readings stand, in the frame it is asked for.
    // On by default because a dial that jumps is a dial a driver has to look back at, and this one is meant to
    // be read out of the corner of an eye - which is also why the travel is short and why nothing here outlives
    // a frame's worth of the numbers it is drawn from.
    bool anim = true;
    uint32_t back = 0xE6121417;    // the plate: near black, so the neon on it is what the eye keeps. One of
                                   // the eight a colour row cycles through, which is what lets its curves be
                                   // baked: drawImage has no tint, so a colour with no file has no picture.
    uint32_t edge = 0xFFFF2E88;    // hot magenta: the knob, the gear, the lit part of the tach
    uint32_t cool = 0xFF22D3EE;    // cyan: the bottom of the tach, the gear's capsule, the hairline in the plate
    // The third accent the reference plate is drawn with: its own border, the mode sign, the top of the tach's
    // ramp. It is a colour the driver sets rather than one mixed out of the other two, because the mix of a
    // cyan and a magenta is a muddy purple and the reference's violet is a light.
    uint32_t violet = 0xFF9D5CFF;
    uint32_t ink = 0xFFFFFFFF;     // white: the numbers, the gate, the rails
    uint32_t warn = 0xFFFF4D5E;    // red-pink: redline, a stall, a refusal
};
// Bumped when the shape of the gauge changed, so a file written before it gets the new home and
// silhouette while keeping the toggles the driver had set. Three laid the plate along the top of the
// minimap as three columns; four stood it beside the map as one, with the bars running up; five sizes
// that column by the map instead of by its own contents, and takes the refusal sentence out of it. Six
// lays it across the top of the map as a cluster: the shifter drawn as the H it is, the revs, the speed
// and the mode in a row beside it. Seven keeps the cluster and gives it the map's own width and height,
// stood to the right of the map instead of above it, in the reference's chamfered neon.
constexpr int kHudLayout = 7;
// Bumped whenever a pad button changed what it is for (B up and X down, then the clutch to RB with
// reverse on LB+X, then the pedal home to LB with reverse and a screen change on RB). A stored chord
// that is still an old default is re-seeded; one the driver moved is left alone.
constexpr int kPadLayout = 4;

// Everything that is not a binding and not a per-vehicle transmission.
struct Settings {
    sim::Config sim;
    Hud hud;
    // 0 = whichever device the driver last touched, 1 = pad, 2 = keyboard.
    int device = 0;
    bool intercept = true;      // §2's takeover of the game's own controls
    bool perVehicle = true;     // remember a gearbox and a tune-up per model
    bool analogWanted = true;   // try the analog clutch before the binary fallback
    bool logFile = false;       // the verbose trail, for when something is wrong
    int tab = 0;                // the menu page the driver was last on
    // Which shape to fall back on when a car's gearbox cannot be read (kFallbackAuto and friends).
    int fallback = 0;
    // SET_VEHICLE_ENGINE_ON's two unnamed BOOLs, which the SDK does not describe: surfaced as
    // knobs rather than guessed at, because the difference is what makes a stall feel real.
    int killInstant = 1;
    int killLast = 0;
};

// The section names the file is made of.
inline constexpr const char* kGeneral = "general";
inline constexpr const char* kTransmission = "transmission";
inline constexpr const char* kClutch = "clutch";
inline constexpr const char* kEngine = "engine";
inline constexpr const char* kHud = "hud";
inline constexpr const char* kBindings = "bindings";
inline constexpr const char* kPadKeys = "padkeys";   // the layer's own pad button -> key pairs
inline constexpr const char* kVehicle = "vehicle_";  // plus the model hash

void vehicleSection(uint32_t model, char* out, int cap);

// Both directions, for the whole set of knobs.
void readStore(const Store&, Settings&, input::Map&);
void writeStore(Store&, const Settings&, const input::Map&);

// The pairs lsw::input::Synth learned between the driver's pad buttons and the keys the layer sends the
// game in their place (§1's individual suppression). They belong to the layer that was running when they
// were seen, so the build stamp is kept with them and a session from another one starts from nothing.
void readPadKeys(const Store&, input::Synth&, uint32_t stamp);
void writePadKeys(Store&, const input::Synth&, uint32_t stamp);

// §7's binding sets. The ones in play live in [bindings]; a slot keeps a copy of one device's
// side of them, so a pad layout and a keyboard layout can each be put away and brought back
// without disturbing the other. Four slots, because there is no way to type a name in a car.
constexpr int kBindSlots = 4;
void slotSection(bool forPad, int slot, char* out, int cap);
// False when nothing has ever been saved there, so the menu can grey the slot out.
bool slotFilled(const Store&, bool forPad, int slot);
void saveSlot(Store&, bool forPad, int slot, const input::Map&);
// False, and nothing changed, when the slot is empty or its lines no longer make sense.
bool loadSlot(const Store&, bool forPad, int slot, input::Map&);

// Forgetting one car's remembered gearbox, from the vehicle screen.
bool dropSection(Store&, const std::string& name);

// A gearbox that was read once is kept for the model, so the next time the car is
// driven the ratios are already right and the fallback profile is not needed.
struct SavedBox {
    bool known = false;
    int count = 0, first = 1, reverse = -1, top = 0;
    int ratioCount = 0;
    float ratio[sim::kMaxGears] = {0};
    // Which of the four questions this transmission answered, -1 while none is known. A box that needed
    // asking needs asking every shift, so the answer is worth as much as the ratios.
    int ask = -1;
};
void saveBox(Store&, uint32_t model, const gbx::Readings&, int ask = -1);
bool readBox(const Store&, uint32_t model, SavedBox&);
void boxToGears(const SavedBox&, int gearLimit, sim::Gears&);

// §8's fallbacks, for a car whose box this build cannot read. Each one is a shape - a number of
// gears and a spread of ratios that suits the kind of vehicle - not a claim about a specific
// car, which is why the screen says which one is in use instead of hiding it. "automatic" means
// the one LSW picks from what the gearbox did report; the rest are the driver's to choose.
enum : int { kFallbackAuto = 0, kFallbackCount = 8 };
const char* fallbackName(int which);
int fallbackNamed(const char* text);
void fallbackGears(int which, sim::Gears& out);

// The file the plugin uses. `dir` is ViceHook's own folder from getLogPath().
void configPath(const char* dir, char* out, int cap);

}  // namespace lsw::cfg

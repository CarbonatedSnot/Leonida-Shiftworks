// What the driver sees and touches: the gauge (§9) and the eight screens (§10), including the
// rebinding capture with its conflict check (§7) and the self-check screen that says what this
// build has and has not been able to prove (lsw_nat.h).
//
// Nothing in here calls the game. Drawing goes out through a Painter of function pointers -
// ViceHook's overlay calls in the plugin, a recorder in the host test - so where every box lands,
// what every row says, and what each press does to the settings can all be checked without a
// build of GTA 6 in front of them. Coordinates are shares of the frame, the same units the
// overlay takes, so the layout holds at 1080p and at 4K.
#pragma once
#include <cstdint>
#include <cstring>

#include "lsw_cfg.h"
#include "lsw_input.h"
#include "lsw_nat.h"
#include "lsw_sim.h"

namespace lsw::ui {

// Near-black, hot magenta, white, cyan, red-pink (§10). The menu and the gauge share them.
//
// The one colour on the plate a driver does not choose: the shifter's metal. It is drawn at full strength, and
// that is the whole reason it has to be its own - a gate built out of translucent rails, sockets and a cross bar
// comes out a different shade everywhere two of them overlap, which is what reads as a pile of parts rather
// than one machined track.
// Opaque metal laid over opaque metal is the same colour twice, so the crossings vanish and only the silhouette
// of the thing is left. The hue is the tone the old rail over the plate's black settled at, so the seams go
// without the brightness going with them.
constexpr uint32_t kGateMetal = 0xFF8C909Bu;

struct Theme {
    uint32_t back = 0xF20B0D10;
    uint32_t panel = 0xE6121417;
    uint32_t edge = 0xFFFF2E88;
    uint32_t ink = 0xFFFFFFFF;
    uint32_t dim = 0xB3E8ECF0;
    uint32_t warn = 0xFFFF4D5E;
    uint32_t good = 0xFFFF2E88;
    uint32_t pick = 0x2A2CE0C8;  // the menu's row highlight, in the accent
    // Three more, and the gauge is the only thing that uses them. The cool accent is the far end of the
    // tach's gradient, and the driver saves it; the dark a recess is sunk to is derived from a colour already on
    // the plate, so repainting the plate sinks its wells with it rather than leaving a box nobody set.
    uint32_t cool = 0xFF22D3EE;
    // The third accent, and the two edges that come off it. The reference plate is not one colour: its frame is
    // violet, the capsule the gear sits in is cyan, the speed's panel is the hot magenta, and the mode sign goes
    // back to violet. Each of those is a colour a driver can set and a file the bake carries, so a repaint moves
    // the whole plate's balance rather than one element out of four.
    uint32_t violet = 0xFF9D5CFF;
    uint32_t plate = 0xB89D5CFF;   // the plate's own border, and the ring the hairline is set inside of
    uint32_t hair = 0x4422D3EE;    // the second line just inside it, in the cool accent
    // The gate's metal, and the dark a lever head is cut in when nothing is driving it. Both are opaque: the
    // shifter is one piece of hardware, and two parts of it cannot be allowed to make a third colour.
    uint32_t metal = kGateMetal;
    uint32_t parked = 0xFF121417;
    uint32_t well = 0x1FFFFFFF;
    // The line a plate and its recessed boxes are drawn with: the two accents met halfway, kept quiet.
    uint32_t frame = 0x80FF2E88;
    // The edge colour a baked curve can be asked for in. The sprite set is one file per palette colour, and
    // `frame` is the two accents mixed - a hue no file carries. This is the same quietness reached on the hot
    // accent alone, so a plate drawn from curves and a plate drawn from bands agree on how loud its edge is.
    uint32_t curve = 0x80FF2E88;
};
Theme themeFor(const cfg::Hud&);
// The colours an entry can be cycled through, for the colour rows: no keyboard is needed to
// repaint the gauge.
extern const uint32_t kPalette[8];

enum class Section : uint8_t {
    kDashboard,
    kTransmission,
    kClutch,
    kPadBinds,
    kKbBinds,
    kVehicles,
    kHud,
    kAdvanced,
    kCount
};
const char* nameOf(Section);
// What the screen is for, in one line, shown under the title.
const char* blurbOf(Section);

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const {
        return px >= x && py >= y && px < x + w && py < y + h;
    }
    Rect inset(float dx, float dy) const {
        Rect r = *this;
        r.x += dx;
        r.y += dy;
        r.w -= 2 * dx;
        r.h -= 2 * dy;
        return r;
    }
};
bool stacked(const Rect& a, const Rect& b);  // neither overlaps the other

enum class Align : uint8_t { kLeft, kCenter, kRight };

// One overlay primitive each. A null entry means the build cannot draw that thing, and the layer
// works out what to leave out rather than assuming.
struct Painter {
    void* ctx = nullptr;
    void (*rect)(void*, const Rect&, uint32_t argb) = nullptr;
    void (*line)(void*, float x1, float y1, float x2, float y2, float thick, uint32_t argb) = nullptr;
    void (*text)(void*, float x, float y, float size, Align, const char* s, uint32_t argb) = nullptr;
    // How wide a string comes out, in frame shares, for right-aligning a value.
    float (*width)(void*, const char* s, float size) = nullptr;
    // The two that carry a curve. `chrome` names a shape from tools/make-chrome.py and answers the texture
    // it was loaded into, or -1 when there is no file for that shape in that colour; `image` draws it over
    // a box, at an opacity where 1 is the picture as baked. An overlay with one rectangle primitive can
    // only approach a curve, and at these sizes the approach is what reads as a staircase - a PNG is the
    // one thing that arrives with an anti-aliased edge already on it. Both null where the layer cannot load
    // an image, and the screens fall back to the shapes they are built out of.
    int (*chrome)(void*, const char* kind, uint32_t argb) = nullptr;
    void (*image)(void*, int tex, const Rect&, float opacity) = nullptr;
};

// The fields the screens edit. Every one is in the settings file, so a row that moves here moves
// there on the next save.
enum class F : uint8_t {
    kNone,
    // transmission
    kShiftDelay,
    kGearLimit,
    kSequential,
    kAllowReverse,
    kAllowNeutral,
    kClutchless,
    kClutchNeeded,
    kRevMatch,
    kRevWindow,
    kOverRev,
    kShiftPatience,
    // clutch
    kBite,
    kBiteRange,
    kSensitivity,
    kEngageRate,
    kReleaseRate,
    kAssist,
    kAssistDepth,
    kGrind,
    kGrindTime,
    kClutchAtRest,
    kDump,
    kDumpWindow,
    kDumpHold,
    kLaunch,
    kLaunchSpeed,
    kLaunchSlip,
    kAnalog,
    // engine
    kStalling,
    kStallRpm,
    kStallGrip,
    kStallThrottle,
    kRestart,
    kRestartDelay,
    kBraking,
    kKillInstant,
    kKillLast,
    // general
    kDevice,
    kIntercept,
    kPerVehicle,
    kLogFile,
    // hud
    kHudShow,
    kHudGear,
    kHudRpm,
    kHudClutch,
    kHudMode,
    kHudNote,
    kHudSpeed,
    kHudBar,
    kHudChrome,
    kHudAnim,  // the plate's motion: a lever that travels, and figures that wind onto their new value
    kHudX,
    kHudY,
    kHudScale,
    kHudBack,
    kHudEdge,  // the hot end of the gauge: knob, lit revs, mode sign
    kHudCool,  // the cool end of it: the bottom of the tach, the gear's capsule, the plate's hairline
    kHudViolet,  // the third accent: the plate's own border, the mode sign, the middle of the tach
    kHudInk,
    kHudWarn,
    // the rows that do something rather than hold something
    kActManual,
    kActHud,
    kActSelfCheck,
    kActSave,
    kActDefaults,
    kActFallback,  // cycles the shape used for a car whose box cannot be read
    kActProbe,       // one per control the game has not been asked about yet
    kActFindCar,
    kActStopProbe,
    kActSaveBox,
    kActForgetBox,
    kActForgetCar,
    kActResetSection,
    kActSlotSave,
    kActSlotLoad,
    kActSlotClear,
    kActUnbind,      // hand the button this function holds back to the game
    kInfo,           // a line of text with nothing to change
    kBind,           // one function's chord, on one device
    kBindOwner,      // which function the two rows under the list belong to
    kBindThrough     // how long that chord may be kept before the game gets it back
};

enum class Kind : uint8_t { kToggle, kNumber, kList, kColor, kAction, kText, kBind };
enum class Unit : uint8_t { kPlain, kMs, kPercent, kSec, kTimes, kPerSec, kGears, kSpeed };

// What the driver is doing, and what the mod has been able to prove about this build. The caller
// fills it every frame; the menu only reads it.
struct Live {
    // driving
    bool manual = false;
    // The mod is driving: in a vehicle, holding its gearbox, and able to read it.
    bool driving = false;
    // The player is sitting in a vehicle, whether or not LSW has hold of it yet. The overlay is
    // car information, so this is what it is hung on: standing on the pavement beside a running
    // car shows nothing, and the plate comes back the frame they sit down.
    bool inVehicle = false;
    bool hooked = false;     // the gearbox update is being held
    bool boxSeen = false;    // and has been read at least once
    bool stalled = false;
    bool engineRunning = true;
    int gear = 0;            // what the gauge shows
    sim::Display display = sim::Display::kOff;
    // The millisecond clock the frame is being painted at, on whatever count the host keeps. Zero is the
    // honest answer for a caller that has no clock - a rig painting one frame at a time - and a plate given
    // no time between two frames has nothing to put between them, so it is drawn exactly as the readings
    // stand. Only the gauge's own motion reads it, and nothing the plate reports is derived from it.
    int nowMs = 0;
    float rpm = 0;           // rpm as a number
    float rpmShare = 0;      // of redline, 0..1
    float clutch = 0;        // pedal travel, 0..1
    float grip = 1;          // how much the clutch is holding, 0..1
    float slip = 0;          // 0..1
    // The drivetrain is being held open on purpose after a dumped pedal. On the gauge it would
    // otherwise look exactly like a clutch that is simply not holding.
    bool dumping = false;
    // The gearbox is being driven with the answer it gave earlier, so the shift needs no patience and no
    // stuck note: the gauge does not show it, and a rig asserts on it.
    bool standing = false;
    float speed = 0;         // m/s
    const char* note = "";   // why a shift was refused, empty when nothing to say
    // the car
    const char* carName = "";
    uint32_t model = 0;
    bool fromGame = false;   // the box was read out of this car, not a fallback
    int gears = 0;
    int gearTop = 0;
    // How many forward gears the driver counts, which is the number of holes the shifter's gate has. It is not
    // `gears`: the box indexes its gears, and on a car index 0 is reverse, so a six-index box is a five-speed.
    int gateGears = 0;
    // Whether this box has a reverse for the shifter's knob to go to. A motorcycle's reports none, and a
    // gate that drew an R slot for it would be a hole in the picture that leads the driver to press a
    // gear that does not exist.
    bool hasReverse = false;
    const char* source = "";  // where the ratios came from
    // Of the pad buttons the driver bound: the ones this layer can keep from the game while they are
    // held, the ones it keeps by taking the key the layer sends to the game in their place, the ones
    // whose own game action LSW has proved and holds back by control id, and the ones the game goes on
    // seeing whatever LSW does. Empty until manual mode is on.
    const char* padKept = "";
    const char* padKeys = "";
    const char* padHeld = "";
    const char* padAlso = "";
    // Whether this ViceHook answers for one key at a time. Where it does not, a bound key can only be
    // kept by blanking the whole keyboard for the frame, which is worth saying on the same row.
    bool keyRoute = false;
    const char* device = "pad";
    bool analogClutch = false;  // the analog path is live, rather than the binary one
    // How many updates ended with the torque gate still where LSW left it, and how many with the game
    // having worked out its own during the update. The second number is what "I pressed the clutch and
    // nothing happened" is either proved or disproved with.
    int gateKept = 0;
    int gateFought = 0;
    // what lsw_nat knows
    bool natives = false;     // the game's calls are bound at all
    const nat::Controls* controls = nullptr;
    const nat::Scene* scene = nullptr;
    const nat::Engine* engine = nullptr;
    const nat::Scene::Offered* offered = nullptr;
    int offeredCount = 0;
    const char* hookNote = "";
    int profileCount = 0;     // cars remembered in the file
};

// One row on the screen.
struct Item {
    F field = F::kNone;
    Kind kind = Kind::kText;
    Unit unit = Unit::kPlain;
    const char* label = "";
    const char* hint = "";
    float lo = 0, hi = 0, inc = 1;
    int which = 0;             // an Fn, a slot, a vehicle index, a probe action
    char value[64] = "";
    bool warn = false;         // drawn in the warning colour
    bool grey = false;         // nothing can be done with it right now
    Rect box;                  // where it was drawn last, for a hit test
};

constexpr int kMaxItems = 64;
constexpr int kVisibleRows = 12;

// The keys the menu answers to. The caller turns the pad and the keyboard into these, so the same
// screen works on either, and the menu never has to know what a button is called.
struct Keys {
    bool up = false, down = false, left = false, right = false;
    bool enter = false, back = false;
    bool tabPrev = false, tabNext = false;
    bool pageUp = false, pageDown = false;
};

// A binding waiting to be taken: the screen says what to press and watches for the first thing
// that moves.
struct Capture {
    bool live = false;
    input::Fn fn = input::Fn::kManual;
    bool forPad = true;
    int ms = 0;
    char ask[96] = "";
};

// What the menu asks the caller to do. The screen never writes a file, kills an engine or reaches
// into the game: it says which of these the driver just asked for, and the plugin main loop - the
// only place that owns the real objects - does it. A host test hands in its own and counts them.
struct Hooks {
    void* ctx = nullptr;
    void (*manual)(void*) = nullptr;         // flip §2's activation
    void (*hud)(void*) = nullptr;            // hide the gauge for a screenshot
    void (*save)(void*) = nullptr;           // write the file now
    void (*defaults)(void*) = nullptr;       // every screen back to how it shipped
    void (*probe)(void*, int which) = nullptr;    // ask the game what a control is
    void (*unprobe)(void*) = nullptr;        // stop asking
    void (*findCar)(void*) = nullptr;        // the verification screen's handle search
    void (*saveBox)(void*) = nullptr;        // keep this car's gearbox for next time
    void (*forget)(void*, uint32_t model) = nullptr;  // and drop one that was remembered
    void (*changed)(void*, const char* what) = nullptr;  // re-apply and mark for saving
};

class Menu {
public:
    Menu(cfg::Settings& set, input::Map& map, cfg::Store& store)
        : set_(set), map_(map), store_(store) {}

    void setHooks(const Hooks& h) { hooks_ = h; }
    const Hooks& hooks() const { return hooks_; }

    bool open() const { return open_; }
    void setOpen(bool on);
    void toggle();
    Section section() const { return section_; }
    void setSection(Section s);

    // One frame. `keys` are edges (pressed since the last frame); the raw device state is what a
    // binding capture reads. Returns true while the menu wants the game's own input kept away.
    bool step(float seconds, const Keys&, const input::PadRaw&, const uint8_t* keys,
              const Live&);
    void draw(const Painter&) const;

    // --- for the tests, and for a caller that wants to drive it without a screen ---
    int itemCount() const { return nitems_; }
    const Item& item(int i) const { return items_[i < nitems_ ? i : nitems_ - 1]; }
    int selected() const { return sel_; }
    void select(int i);
    bool capturing() const { return cap_.live; }
    const Capture& capture() const { return cap_; }
    // Which function the rows under a bindings list belong to: the one the cursor last read.
    int bindOwner() const { return bindSel_; }
    bool checksOpen() const { return checks_; }
    void setChecksOpen(bool on) { checks_ = on; }
    // The line at the bottom: what just happened, or what to do next.
    const char* message() const { return msg_; }
    int scroll() const { return top_; }
    const Theme& theme() const { return theme_; }
    void setTheme(const Theme& t) { theme_ = t; }
    // A row's rect after the last draw.
    Rect rowBox(int i) const { return i >= 0 && i < nitems_ ? items_[i].box : Rect{}; }
    Rect contentBox() const { return content_; }

private:
    void rebuild(const Live&);
    void refresh(const Live&);
    void add(F, Kind, const char* label, const char* hint, int which = 0);
    void addBinds(bool forPad, const Live&);
    void addChecks(const Live&);
    void format(Item&, const Live&);
    bool adjust(Item&, int dir);
    void activate(Item&, const Live&);
    void cancelCapture(const char* why);
    bool takeChord(int ms, const input::PadRaw&, const uint8_t* keys);
    bool commit(const input::Chord&);
    void layout(const Live&);
    void setOwner(int fn);  // which function the rows under a bindings list belong to
    void say(const char* fmt, ...);
    void resetSection();
    int structKey(const Live&) const;

    cfg::Settings& set_;
    input::Map& map_;
    cfg::Store& store_;
    Hooks hooks_;
    Theme theme_;
    bool open_ = false;
    bool checks_ = false;  // the self-check panel, opened from the dashboard
    Section section_ = Section::kDashboard;
    int sel_ = 0;
    int selField_ = -1;    // the selection follows the row, not its place in the list
    int selWhich_ = -1;
    int top_ = 0;
    int nitems_ = 0;
    Item items_[kMaxItems];
    Capture cap_;
    char msg_[128] = "";
    float clock_ = 0;
    int struct_ = -1;
    int bindSel_ = 0;      // an input::Fn: the bindings row the cursor last read
    uint16_t prevPad_ = 0;
    uint8_t prevKeys_[256];
    bool havePrev_ = false;
    Rect content_;
};

// The screen the menu is laid out inside, as shares of the frame. Out here rather than only in the drawing
// because the corners are rounded against it, and a test that wants to say a corner is empty has to know
// where the corner is.
Rect menuPanel();

// --- the gauge ---------------------------------------------------------------------------------

// The game's own radar, measured off a full 1919x1079 frame of the shipped HUD rather than guessed:
// its green runs from x 0.0167 to x 0.1735 and from y 0.8193 to y 0.9741. The column is sized and
// parked against these numbers, so a test can say the plate lines up with the map instead of merely
// sitting somewhere near it. The map's size is the driver's own setting, so this is the default
// home, not a rule the plate is welded to.
constexpr float kRadarLeft = 0.0167f;
constexpr float kRadarRight = 0.1735f;
constexpr float kRadarTop = 0.8193f;
constexpr float kRadarBottom = 0.9741f;
constexpr float kRadarH = kRadarBottom - kRadarTop;

// Where the overlay's drawText actually puts the letters it is asked for. The y handed to it is the top of a
// line, not the top of the ink: measured off a live 1920x1080 frame at three sizes (11, 26 and 54 px), a mark
// inks from kInkTop of its own size below that y and comes out kInkCap of it tall. Anything that has to know
// whether two words touch - the plate's own centring, a rig asserting a number is inside its capsule, the
// offline preview - works in these two numbers, because the y on its own is not where the letters are.
constexpr float kInkTop = 0.38f;
constexpr float kInkCap = 0.70f;

// Where each element goes, as shares of the frame. Kept apart from the drawing so a test can say
// a panel that is half off the right edge has been pulled back, and that a hidden element takes
// no room.
struct Gauge {
    Rect panel;
    Rect head;    // the strip across its top the words live in, closed by the rule under them
    Rect gear;    // the big number, the mark you read from the corner of your eye
    Rect gate;    // and the H the knob of it sits in
    Rect rpm;     // the rev bar
    Rect rev;     // and the number beside it
    Rect clutch;
    Rect speed;
    Rect mode;
    // The refusal, which stands beside the plate rather than inside it. Only its position and height
    // are settled here; the width is the sentence's own and is measured when it is drawn.
    Rect note;
    // The shifter's own shape, so the drawing and a test count the same gates: `cols` columns of two
    // forward gears. `gates` is how many forward gears the box actually reported, which is what decides
    // whether the last column has a lower hole in it or only an upper one - and when it has only an upper
    // one and the box has a reverse, the reverse takes that free lower hole (`revShared`) instead of the
    // column of its own it gets when every column is full (`revCol`).
    int cols = 0;
    int gates = 0;
    bool revCol = false;
    bool revShared = false;
    float digit = 0.05f;  // the size the gear number is drawn at
};
Gauge gaugeOf(const cfg::Hud&, const Live&);
// The socket the knob of the H sits in for a gear: a forward number from 1, `kGateReverse` for the dog
// gear, and `kGateNeutral` for where the knob parks when nothing is selected - the middle of the rail,
// because that is where a real lever rests. An empty rect for a gear this car's gate has no hole for.
constexpr int kGateReverse = -1;
constexpr int kGateNeutral = 0;
// Six columns of two, so twelve forward gears: more than any gearbox this build has read, and the point
// where the plate would outgrow the screen rather than the point where a car stops having gears. A box
// that reports past it still shifts, and its gate simply stops at the cap.
constexpr int kGateMaxCols = 6;
Rect gateSlot(const Gauge&, int gear);
// False when there is nothing to show: turned off, or the driver is out of a car and only the
// mode line would be left standing there.
bool showGauge(const cfg::Hud&, const Live&);
void drawGauge(const Painter&, const cfg::Hud&, const Live&, const Theme&);
// Forget what the plate was in the middle of. The motion is held between frames on purpose, so a caller that
// is about to stop painting the plate - or is about to paint it for a car whose gate is a different shape -
// says so here, and the next frame arrives settled on its readings rather than finishing a trip nobody
// watched. Nothing else about the plate is kept from one frame to the next.
void resetGaugeAnim();
// How many of the plate's pictures the most recent gauge frame actually stretched into place, zero if it built
// its curves out of stacked bands instead. The self-check prints it: from the driver's seat a host that would
// not load a file and a mod that never asked look the same, and this is the line that tells them apart.
int curvesBaked();

}  // namespace lsw::ui

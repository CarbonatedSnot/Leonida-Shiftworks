// The gearbox object as a range of bytes. Everything LSW reads or writes at the
// offsets in lsw_game.h goes through here, so the same code runs against the real
// object inside the game's update and against a buffer in a host test.
//
// The hook itself only calls save/apply/restore around one update; nothing in this
// file touches the game, allocates, or blocks, which is what makes it safe to run on
// the physics thread.
#pragma once
#include <cstdint>

#include "lsw_game.h"
#include "lsw_sim.h"

namespace lsw::gbx {

// How far into the object we reach. Every field in lsw_game.h is below this.
constexpr int kObjectBytes = 0x100;

// How the engine's torque is held back for one update. The game picks the state and
// the gearbox reads it, so the mode is the choice between the proven and the
// plausible: kAnalog is the real slip path, kNone only pins the gears and leaves the
// game's own clutch alone.
enum class Mode : uint8_t {
    kNone,    // gear limits only - the game keeps its clutch and torque
    kAnalog,  // drive state 4: torque scaled by the clutch float at F_CLUTCH_NOW
    kBinary,  // drive state 1: torque on or off through the flag at F_NO_TORQUE
    kCut,     // drive state 3: nothing reaches the wheels for this update
};

// What the gearbox is told to do for the length of one update.
struct Order {
    Mode mode = Mode::kNone;
    int low = -1;              // F_LOWEST; -1 leaves the field alone
    int high = -1;             // F_HIGHEST
    int wanted = -1;           // F_WANTED
    float torque = 1.0f;       // 0..1, how much of the engine the clutch passes
    // F_LIMIT_GEAR: the top the box's own limiter will let it reach. A pin the limiter sits under is a
    // gear that can be recorded and never meshed, so a held range opens the limiter to its own top.
    int limitGear = -1;
    // F_SHIFT_TIMER: negative leaves it alone, zero ends a countdown the box stopped ticking, a positive
    // value starts one it never began.
    float shiftTimer = -1.0f;
    // F_CLUTCH_TARGET: for a box that meshes on the clutch it was *told* to press rather than the one it
    // has. Negative leaves the game's number alone; 0 means the drivetrain is open.
    float clutchTarget = -1.0f;
    // A closed window asked of this update only. The pin sits on the gear the driver picked with both
    // limits, so the update's own clamp drags the box's wanted there and the game starts its own shift -
    // and, unlike a standing pin, the box gets its own range back at the return, so the code between
    // updates never drives a gearbox whose physical gear sits outside its allowed window. During the ask
    // the box is the reference's to shift: the gear number is the clamp's to write and the torque path
    // the game's to cut, so an ask order carries limits, the limiter's widening, and nothing else.
    bool askPin = false;
};

// The fields an Order can overwrite, kept so the update's return puts them back.
struct Saved {
    int32_t low = 0, high = 0, wanted = 0, state = 0;
    uint8_t noTorque = 0;
    float clutch = 0;
    int32_t limit = 0;
    float timer = 0, clutchTarget = 0;
};

// Everything LSW wants to know about one gearbox, read in the update.
struct Readings {
    bool valid = false;
    uintptr_t self = 0;
    uintptr_t handling = 0;
    uintptr_t ratioTable = 0;
    int32_t gearCount = 0;  // reverse and forward indices together
    int32_t engaged = 0;    // what the car is in now
    int32_t wanted = 0;     // what the game is shifting to
    int32_t highest = 0, lowest = 0;
    int32_t limitGear = 0;  // the game's own speed limiter
    int32_t reverse = 0;    // -1 when the car has no reverse
    int32_t first = 0;      // the first forward index
    int32_t driveState = 0;
    uint8_t noTorque = 0;
    float clutchNow = 0, clutchTarget = 0, shiftTimer = 0;
    float ratio[sim::kMaxGears] = {0};
    int ratioCount = 0;
};

// Field access, unaligned-safe.
int32_t i32(const uint8_t* g, uint64_t off);
float f32(const uint8_t* g, uint64_t off);
void putI32(uint8_t* g, uint64_t off, int32_t v);
void putF32(uint8_t* g, uint64_t off, float v);

void save(const uint8_t* g, Saved& out);
// The gears and the torque gate, so a caller can put one down without the other. `apply` is both.
void putGears(uint8_t* g, const Order& o);
// Drive state, the no-torque flag and the clutch float: everything that decides how much of the
// engine reaches the wheels, and nothing that decides which gear the box is chasing.
void putGate(uint8_t* g, const Order& o);
void apply(uint8_t* g, const Order& o);
void restore(uint8_t* g, const Saved& was);
// Restore the clutch and gate only; gear fields, limiter and running countdown remain untouched.
void putClutch(uint8_t* g, const Saved& was);
// One field on its own: a pin that pressed the game's commanded clutch has to be able to stop pressing it
// without handing back the gear limits the pin exists to keep.
void putTarget(uint8_t* g, float value);

// The ratio table is a pointer into the handling data, so reading it can fault if the
// object is not a gearbox at all. plausible() first; the caller wraps the read in a
// guard (see lsw_bridge).
Readings read(const uint8_t* g, bool withRatios);

// Whether a block of memory looks like the object we expect, used to throw out the
// candidates the finder collects.
bool plausible(const Readings& r);

// The same facts in the shape the simulation takes.
sim::Gears toGears(const Readings& r, int gearLimit);

// A pair of words in the object that could be one script entity reference. No native gives LSW the
// vehicle a gearbox belongs to, and a stall needs one, so the handle is a question the game is
// asked: lsw_nat offers these one at a time and keeps only the pair it reads a driver and a
// model back from. A reference is 16 bytes wide - the SDK's Entity is two cells - so a candidate is
// two consecutive words, not one. This list is the asking, not an answer: nothing here is
// dereferenced, and a stale pair can only ever reach a native that answers for it.
struct Offer {
    uint64_t a = 0, b = 0;
    uint32_t from = 0;  // the offset the pair was read at, so the screen can say where
};
int offers(const uint8_t* g, int bytes, Offer* out, int cap);

// For the log and the verification screen: "7 gears, reverse at 0, first 1, 3.60..0.90".
int describe(const Readings& r, char* out, int cap);

}  // namespace lsw::gbx

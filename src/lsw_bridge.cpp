#include "lsw_bridge.h"

#include <windows.h>

#include <cstdio>
#include <cstring>

#include "lsw_game.h"
#include "lsw_hook.h"

namespace lsw::bridge {
namespace {

// A sighting is one gearbox the update ran for. The hook only records the pointer and
// the four floats it was handed: chasing the object's own pointers belongs on the
// script thread, where a bad address can be checked before it is read.
constexpr int kRing = 512;
constexpr int kRingMask = kRing - 1;
constexpr int kMaxListed = 64;  // what the verification screen can show at once
// How far back one frame is willing to walk the search ring. Traffic puts more gearboxes through the
// update than one pass can look at, and the walk - not the number taken - decides which of them the
// finder ever hears about.
constexpr LONG64 kSightWalk = 320;

struct RingSlot {
    uintptr_t gbx;
    float throttle, idleRad, topRad, engineRad;
    float demand, clock;
    volatile LONG64 stamp;  // the write number it was recorded under, 0 when empty
};

// The packed Order. One 64-bit store, so the physics thread can never see half of it.
constexpr int64_t kLiveBit = 1ll << 63;
// low 0..4, high 5..9, wanted 10..14, mode 15..17, torque 18..27, shift timer 29..38, limit gear
// 39..44, clutch target 45..51, ask pin 52. Three bits for the mode: the fourth one, kCut, does not fit in
// two. Each of the last three carries a value in the low bit too - zero means the field was left alone - so
// an order can ask for a timer of exactly nought seconds and still be distinguished from not asking.
constexpr int kTorqueShift = 18, kTorqueBits = 10;
constexpr int kTimerShift = 29, kTimerBits = 10;      // (n - 1) x 20 ms
constexpr int kLimitShift = 39, kLimitBits = 6;       // n - 1, or -1
constexpr int kTargetShift = 45, kTargetBits = 7;     // (n - 1) / 63
constexpr int64_t kAskPinBit = 1ll << 52;

struct State {
    Api api;
    Info info;

    volatile LONG64 target = 0;
    volatile LONG64 order = 0;
    volatile LONG busy = 0;
    volatile LONG64 poll = 0;
    volatile LONG64 lastHit = 0;
    volatile LONG64 hits = 0;     // updates of the aimed box that have gone through, whatever the aim was
    volatile LONG64 aimHits = 0;  // that count as of the moment this box was pointed at
    volatile LONG64 writeNo = 0;
    volatile LONG64 demandSample = 0xBF800000;
    volatile LONG64 seq = 0;  // odd while the snapshot is being written
    volatile LONG endFresh = 0;  // set by the return of an update we wrote to
    // Whether the update in flight found the box's own countdown still running when it finished, and the
    // number the order put in that field so the return can tell a change the game is making from LSW's own
    // write that nobody consumed.
    volatile LONG midShift = 0;
    float wroteTimer = 0.0f;
    float timerRequest = -1.0f;
    int timerWanted = -1;

    RingSlot ring[kRing];
    gbx::Readings seen;
    float args[4] = {0, 0, 0, 0};

    // What the last applied order wrote, so the return can tell whether the game kept it.
    gbx::Saved saved;
    // A held pin: the gear limits stay ours between updates instead of going back at the end of one,
    // which is the only way to stop the game's own gearbox logic shifting the car in manual mode. The
    // box's own three values are remembered so they can be handed back the moment the hold is dropped.
    volatile LONG holding = 0;
    uintptr_t holdGbx = 0;
    gbx::Saved holdOrig;
    gbx::Order lastApplied;
    bool hadApplied = false;
    // Whether the last applied order pressed the game's commanded clutch, and whether the one after it
    // stopped. A hold never hands the box its own numbers back, so a press LSW stops asking for has to be
    // lifted by hand or the transmission goes on being told it is disengaged.
    bool pressWas = false;
    bool pressLift = false;
    uintptr_t stashGbx = 0;
    uintptr_t stashRet = 0;
    // Which fields the last order put down, so the return judges the game by those and only those: a
    // binary order never claims the clutch float, and holding it against a number it never wrote would
    // call an honest build a dishonest one.
    bool gateWanted = false;
    bool gateState = false, gateFlag = false, gateFloat = false;
    int32_t wantState = 0;
    uint8_t wantFlag = 0;
    float wantFloat = 0.0f;
    uintptr_t afterStub = 0;
    uint8_t original[16] = {0};  // the bytes under our jump, for detachAt
    size_t originalLen = 0;
};

State& S() {
    static State s;
    return s;
}

void bump(unsigned long long& n) {
    InterlockedIncrement64(reinterpret_cast<volatile LONG64*>(&n));
}

void bumpBy(unsigned long long& n, unsigned long long k) {
    if (k) InterlockedAdd64(reinterpret_cast<volatile LONG64*>(&n), static_cast<LONG64>(k));
}

void log(const char* text) {
    if (S().api.logLine) S().api.logLine(text);
}

// --- the physics thread ---------------------------------------------------------------

void record(State& s, uintptr_t g, const hook::Regs* r) {
    if (g == 0 || (g & 7) != 0) return;
    const LONG64 n = InterlockedIncrement64(&s.writeNo);
    RingSlot& slot = s.ring[(n - 1) & kRingMask];  // drain() looks a sighting up by the same number
    slot.throttle = hook::savedXmm(r, 1);
    slot.idleRad = hook::savedXmm(r, 2);
    slot.topRad = hook::savedXmm(r, 3);
    slot.engineRad = hook::stackArgF32(r, 0);
    const LONG64 sample = InterlockedCompareExchange64(&s.demandSample, 0, 0);
    float pedal[2];
    std::memcpy(pedal, &sample, sizeof sample);
    slot.demand = pedal[0];
    slot.clock = pedal[1];
    slot.gbx = g;
    InterlockedExchange64(&slot.stamp, n);  // publishes the fields above
    bump(s.info.sightings);
}

// Which of the torque gate's three fields an order writes, and what it writes in them. The gate is
// the whole of what a clutch does to this gearbox, so the return needs to know exactly what was owed
// to it before it can say whether the game kept the promise.
void noteGate(State& s, const gbx::Order& o) {
    s.gateState = s.gateFlag = s.gateFloat = false;
    s.gateWanted = o.mode != gbx::Mode::kNone;
    const float t = o.torque < 0 ? 0 : (o.torque > 1 ? 1 : o.torque);
    if (o.mode == gbx::Mode::kAnalog) {
        s.gateState = s.gateFloat = true;
        s.wantState = game::kDriveScaled;
        s.wantFloat = t;
    } else if (o.mode == gbx::Mode::kBinary) {
        s.gateState = s.gateFlag = true;
        s.wantState = game::kDriveAllOrNone;
        s.wantFlag = t < 0.5f ? 1 : 0;
    } else if (o.mode == gbx::Mode::kCut) {
        s.gateState = true;
        s.wantState = game::kDriveNone;
    }
}

void onEnter(hook::Regs* r) {
    State& s = S();
    const uintptr_t g = static_cast<uintptr_t>(r->cx);
    if (g != static_cast<uintptr_t>(s.target)) {
        if (s.target == 0) record(s, g, r);  // searching: nothing is written anywhere
        return;
    }
    // One update at a time, and never over the stash of one already in flight.
    if (InterlockedCompareExchange(&s.busy, 1, 0) != 0) return;

    const uint8_t* p = reinterpret_cast<const uint8_t*>(g);
    bump(s.info.updates);
    s.lastHit = s.poll;
    InterlockedIncrement64(&s.hits);
    InterlockedExchange(&s.endFresh, 0);  // until an update of ours finishes, the entry pair is all there is

    // A box is left with LSW's gate down between updates, so an update begins by handing the game its
    // own numbers back. Read the entry state before that and the snapshot is our own leftover, and the
    // kept/fought tally below is judging the game against a number it was never given.
    if (s.holding && s.holdGbx == g) {
        // What the box held when the update arrived, which is the only evidence of what the game got up
        // to in the interval between two of them: a shift it made for itself, a clutch flag it cleared, a
        // limit it moved. Taken before the numbers below go back in, or the whole reading is our own
        // leftover and says nothing about anybody.
        Info& i = s.info;
        i.entryState = gbx::i32(p, game::F_DRIVE_STATE);
        i.entryClutch = gbx::f32(p, game::F_CLUTCH_NOW);
        i.entryNoTorque = p[game::F_NO_TORQUE];
        i.entryEngaged = gbx::i32(p, game::F_ENGAGED);
        i.entryWanted = gbx::i32(p, game::F_WANTED);
        i.entryLow = gbx::i32(p, game::F_LOWEST);
        i.entryHigh = gbx::i32(p, game::F_HIGHEST);
        // The limiter is the one field a hold leaves the game to run, so its entry value is the number worth
        // logging: whether the box thought it was allowed above the gear LSW was pinning is the difference
        // between a transmission that ignores an order and one that was clamped out of it.
        i.entryLimit = gbx::i32(p, game::F_LIMIT_GEAR);
        if (s.hadApplied && s.gateWanted) {
            bool held = true;
            if (s.gateState && i.entryState != s.wantState) held = false;
            if (s.gateFlag && i.entryNoTorque != s.wantFlag) held = false;
            if (s.gateFloat && i.entryClutch != s.wantFloat) held = false;
            if (held)
                ++i.gateHeld;
            else
                ++i.gateRewritten;
        }
    }
    // A hold hands the box its own numbers at the entry so its update runs on what it believes. An ask
    // sequence is the exception: the shift the closed window starts is driven by the game's own state-3/4
    // sequence, and restoring the pre-shift gate on the way in is a write over the countdown mid-flight -
    // which is what the live log watched restart every update for four seconds without ever meshing.
    // The first ask frame still hands the numbers back: the game's sequence has not begun yet.
    if (s.holding && s.holdGbx == g && s.hadApplied && !s.lastApplied.askPin)
        gbx::putClutch(const_cast<uint8_t*>(p), s.holdOrig);

    InterlockedIncrement64(&s.seq);  // odd: the snapshot is being written
    s.seen = gbx::read(p, false);
    s.args[0] = hook::savedXmm(r, 1);
    s.args[1] = hook::savedXmm(r, 2);
    s.args[2] = hook::savedXmm(r, 3);
    s.args[3] = hook::stackArgF32(r, 0);
    InterlockedIncrement64(&s.seq);  // even: readable again

    gbx::Order o;
    bool live = false;
    if (!gbx::plausible(s.seen) || !unpackOrder(s.order, o, live) || !live) {
        InterlockedExchange(&s.busy, 0);
        return;
    }

    gbx::save(p, s.saved);
    if (s.holding && s.holdGbx != g) {
        s.holdOrig = s.saved;  // the first pin of this box is the only one that sees its own numbers
        s.holdGbx = g;
        s.pressWas = false;    // a different box: whatever was pressed in the last one is not this one's
        s.pressLift = false;
        s.timerRequest = -1.0f;
        s.timerWanted = -1;
        s.wroteTimer = 0.0f;
    }
    // Keep the number the end of the hold hands back in F_WANTED current with where the box actually is.
    // It has to be the engaged gear: every other number on the box, LSW writes during a hold - a standing
    // pin writes its own window and its own wanted, and an ask leaves its wanted sitting there between
    // updates even where the game never took it - and a hold that ends by handing such a leftover back is
    // a shift the game never chose. The gear that meshed is the one field LSW has never written.
    if (s.holding && s.holdGbx == g && s.hadApplied) {
        s.holdOrig.wanted = gbx::i32(p, game::F_ENGAGED);
    }
    // A transient pin hands the box its own range back at the return, so in that regime the entry reading
    // *is* what the game holds between updates - including wherever its own controller has since moved it.
    // Keep those limits current too, so the window's end, and the end of the hold, hand back where the
    // game got to rather than where it started. Standing pins are excluded: their entry limits are LSW's
    // own number from the last frame, and learning them would hand the release a window still pinned to
    // one gear - the game leaving its car in first long after the mod was switched off.
    if (s.holding && s.holdGbx == g && s.hadApplied && s.lastApplied.askPin) {
        s.holdOrig.low = s.saved.low;
        s.holdOrig.high = s.saved.high;
    }
    const float requestedTimer = o.shiftTimer;
    if (s.holding && requestedTimer >= 0.0f && requestedTimer == s.timerRequest &&
        o.wanted == s.timerWanted)
        o.shiftTimer = -1.0f;
    s.timerRequest = requestedTimer;
    s.timerWanted = o.wanted;
    // Did the box still have what we left in it? A hold that the game honours is the whole point of
    // the feature, and a hold it fights has to be visible in the log rather than argued about later.
    // A transient pin is exempt: its entry reading is the box's own range on purpose, and judging the
    // game for not keeping a number it was never left holding would call the ask a fight every frame.
    if (s.hadApplied && !s.lastApplied.askPin) {
        const bool kept = (s.lastApplied.low < 0 || s.seen.lowest == s.lastApplied.low) &&
                          (s.lastApplied.high < 0 || s.seen.highest == s.lastApplied.high) &&
                          (s.lastApplied.wanted < 0 || s.seen.wanted == s.lastApplied.wanted);
        if (kept) ++s.info.pinKept; else ++s.info.pinFought;
    }
    // The limiter is opened to the top of the pin and never closed below the number the box came in with.
    // The game works this field out from speed on every update, so a car that thinks it may be in sixth is not
    // asking LSW to clamp it to the next gear it happens to be pinning - and pinning is continuous, so a plain
    // write of the pin's top would hold every car at second gear for the length of the ride. Opening is the only
    // case this write was ever for: a box whose limiter sits *under* the range it is pinned to can be told a
    // gear and never be allowed into it.
    if (o.limitGear >= 0 && s.saved.limit > o.limitGear) o.limitGear = s.saved.limit;
    gbx::apply(const_cast<uint8_t*>(p), o);
    s.lastApplied = o;
    // Keep an unconsumed kick identifiable even after its one-shot order has ended.
    if (o.shiftTimer >= 0.0f || !s.holding)
        s.wroteTimer = o.shiftTimer >= 0.0f ? o.shiftTimer : 0.0f;
    s.hadApplied = true;
    const bool pressing = o.clutchTarget >= 0.0f;
    s.pressLift = s.pressWas && !pressing;
    // One count per press, not one per update. The standing rung holds a press down for as long as the box is
    // short of the gear it was sent to, which is tens of updates, and a counter that runs once a frame can never be
    // compared with the lifts next to it. The pair has to answer one question - did every press LSW start, LSW also
    // finish - and that needs two numbers of the same kind.
    if (pressing && !s.pressWas) ++s.info.presses;
    s.pressWas = pressing;
    noteGate(s, o);
    s.stashGbx = g;
    s.stashRet = static_cast<uintptr_t>(r->ret);
    bump(s.info.applied);
    r->ret = static_cast<ULONG64>(s.afterStub);  // come back through onReturn
}

void onReturn(uint64_t, uint64_t* slot) {
    State& s = S();
    uint8_t* p = reinterpret_cast<uint8_t*>(s.stashGbx);
    if (p != nullptr) {
        // Did the game leave the gate we put down alone, or did it compute its own over ours during the
        // update? Both answers matter, and they mean different things: kept says the physics step ran on
        // LSW's numbers, fought says it ran on the game's and the only window left is the one after this
        // function returns - which is why the gate goes back in below rather than being taken out.
        if (s.gateWanted) {
            bool kept = true;
            if (s.gateState && gbx::i32(p, game::F_DRIVE_STATE) != s.wantState) kept = false;
            if (s.gateFlag && p[game::F_NO_TORQUE] != s.wantFlag) kept = false;
            if (s.gateFloat && gbx::f32(p, game::F_CLUTCH_NOW) != s.wantFloat) kept = false;
            if (kept)
                ++s.info.gateKept;
            else
                ++s.info.gateFought;
            // Does the game honour the analog clutch? If it puts its own number back in the field we
            // wrote, state 4 is not ours to use and the binary gate is the honest tier - which is what
            // the advanced menu switches on, and what the gauge says on the plate.
            if (s.gateState && s.gateFloat) {
                const int32_t state = gbx::i32(p, game::F_DRIVE_STATE);
                const float clutch = gbx::f32(p, game::F_CLUTCH_NOW);
                if (state == s.wantState && clutch == s.wantFloat) ++s.info.clutchKept;
                else
                    ++s.info.clutchOverruled;
            }
        }
        // What the box was holding when the update finished: the only reading of what the car was told,
        // taken before the gate goes back in so it says what the game itself left there.
        s.info.endState = gbx::i32(p, game::F_DRIVE_STATE);
        s.info.endClutch = gbx::f32(p, game::F_CLUTCH_NOW);
        s.info.endNoTorque = p[game::F_NO_TORQUE];
        s.info.endEngaged = gbx::i32(p, game::F_ENGAGED);
        s.info.endWanted = gbx::i32(p, game::F_WANTED);
        // The box's own countdown, read before this update's numbers go back in. A number still standing in it
        // that this frame's order did not write is the transmission saying it is between gears right now - which
        // is the only claim of a change LSW has any business believing, because an order the box has not filled
        // disagrees with it for as long as it goes unfilled.
        const float timer = gbx::f32(p, game::F_SHIFT_TIMER);
        InterlockedExchange(&s.midShift, timer != 0.0f && timer != s.wroteTimer ? 1 : 0);
        if (timer != s.wroteTimer) s.wroteTimer = 0.0f;
        s.info.endLow = gbx::i32(p, game::F_LOWEST);
        s.info.endLimit = gbx::i32(p, game::F_LIMIT_GEAR);
        s.info.endHigh = gbx::i32(p, game::F_HIGHEST);
        s.info.endEngine = s.args[3];  // the crankshaft speed this very update was handed
        InterlockedExchange(&s.endFresh, 1);  // this pair is what the physics step ran on
        if (s.holding) {
            // An ask frame hands back the window and nothing else: the shift this frame started runs on
            // the game's own torque path, and re-asserting LSW's gate over it at the return is where the
            // live countdown was being restarted every update.
            if (!s.lastApplied.askPin) gbx::putGate(p, s.lastApplied);
            // A transient ask lived for the length of this update. The box drives the interval to the next
            // one from its own numbers, so a gear that has just been left behind by its own shift is never
            // outside its own window - the state a standing closed pin can put it in, and the reason an
            // ask is handed back while a hold is not. Only the two limits, though: the gear the box is
            // heading for is the point of the ask, and a countdown the update started toward it is finished
            // by the code between updates. Winding that field back to where the hold began is how a shift
            // already under way gets told to go the other way. The countdown itself stays untouched.
            if (s.lastApplied.askPin) {
                gbx::putI32(p, game::F_LOWEST, s.holdOrig.low);
                gbx::putI32(p, game::F_HIGHEST, s.holdOrig.high);
            }
            // The press ends the way it started: one field, written on the frame the order stopped asking
            // for it. The gear limits stay pinned - that is what the hold is for. On an ask frame the lift
            // needs no write, only the count: the entry of the first ask already handed the box's own gate
            // back, and every later one leaves the game's sequence alone for the shift to finish in.
            if (s.pressLift) {
                if (!s.lastApplied.askPin) gbx::putTarget(p, s.holdOrig.clutchTarget);
                s.pressLift = false;
                ++s.info.lifts;
            }
        } else {
            gbx::restore(p, s.saved);
            bump(s.info.restores);
        }
    }
    if (slot != nullptr) *slot = static_cast<uint64_t>(s.stashRet);
    InterlockedExchange(&s.busy, 0);
}

// --- the script thread ----------------------------------------------------------------

struct Range {
    uintptr_t lo = 0, hi = 0;
    bool ok = false;
    unsigned long long until = 0;
};
Range g_ranges[8];
int g_rangesUsed = 0;

bool protectAllows(DWORD protect) {
    if (protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    return (protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                       PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

uintptr_t selfBase() {
    return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
}

uint32_t peStamp(uintptr_t base) {
    if (base == 0) return 0;
    if (!lsw::bridge::readable(base, sizeof(IMAGE_DOS_HEADER))) return 0;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    const uintptr_t nt = base + static_cast<uintptr_t>(dos->e_lfanew);
    if (!lsw::bridge::readable(nt, sizeof(IMAGE_NT_HEADERS))) return 0;
    const auto* hdr = reinterpret_cast<const IMAGE_NT_HEADERS*>(nt);
    if (hdr->Signature != IMAGE_NT_SIGNATURE) return 0;
    return hdr->FileHeader.TimeDateStamp;
}

}  // namespace

// Defined with the script-thread calls below, and needed by aim(): giving a box back.
void releaseHold(State& s);

int64_t packOrder(const gbx::Order& o, bool live) {
    const int low = o.low < 0 ? 0 : (o.low > 29 ? 30 : o.low + 1);
    const int high = o.high < 0 ? 0 : (o.high > 29 ? 30 : o.high + 1);
    const int wanted = o.wanted < 0 ? 0 : (o.wanted > 29 ? 30 : o.wanted + 1);
    float t = o.torque < 0 ? 0 : (o.torque > 1 ? 1 : o.torque);
    const int torque = static_cast<int>(t * ((1 << kTorqueBits) - 1) + 0.5f);
    const int timer = o.shiftTimer < 0.0f
                          ? 0
                          : 1 + static_cast<int>(o.shiftTimer * 50.0f + 0.5f);
    const int limit = o.limitGear < 0 ? 0 : (o.limitGear > 62 ? 63 : o.limitGear + 1);
    const int target = o.clutchTarget < 0.0f
                           ? 0
                           : 1 + static_cast<int>(o.clutchTarget * 63.0f + 0.5f);
    int64_t v = static_cast<int64_t>(low) | (static_cast<int64_t>(high) << 5) |
                (static_cast<int64_t>(wanted) << 10) |
                (static_cast<int64_t>(static_cast<int>(o.mode)) << 15) |
                (static_cast<int64_t>(torque) << kTorqueShift) |
                (static_cast<int64_t>(timer < (1 << kTimerBits) ? timer : (1 << kTimerBits) - 1)
                 << kTimerShift) |
                (static_cast<int64_t>(limit) << kLimitShift) |
                (static_cast<int64_t>(target < (1 << kTargetBits) ? target : (1 << kTargetBits) - 1)
                 << kTargetShift);
    if (o.askPin) v |= kAskPinBit;
    if (live) v |= kLiveBit;
    return v;
}

bool unpackOrder(int64_t packed, gbx::Order& out, bool& live) {
    live = (packed & kLiveBit) != 0;
    if (packed == 0) return false;
    const int low = static_cast<int>(packed & 31);
    const int high = static_cast<int>((packed >> 5) & 31);
    const int wanted = static_cast<int>((packed >> 10) & 31);
    const int mode = static_cast<int>((packed >> 15) & 7);
    const int torque = static_cast<int>((packed >> kTorqueShift) & ((1 << kTorqueBits) - 1));
    out.low = low ? low - 1 : -1;
    out.high = high ? high - 1 : -1;
    out.wanted = wanted ? wanted - 1 : -1;
    out.mode = mode <= static_cast<int>(gbx::Mode::kCut) ? static_cast<gbx::Mode>(mode)
                                                        : gbx::Mode::kNone;
    out.torque = static_cast<float>(torque) / static_cast<float>((1 << kTorqueBits) - 1);
    const int timer = static_cast<int>((packed >> kTimerShift) & ((1 << kTimerBits) - 1));
    const int limit = static_cast<int>((packed >> kLimitShift) & ((1 << kLimitBits) - 1));
    const int target = static_cast<int>((packed >> kTargetShift) & ((1 << kTargetBits) - 1));
    out.shiftTimer = timer ? static_cast<float>(timer - 1) * 0.02f : -1.0f;
    out.limitGear = limit ? limit - 1 : -1;
    out.clutchTarget = target ? static_cast<float>(target - 1) / 63.0f : -1.0f;
    out.askPin = (packed & kAskPinBit) != 0;
    return true;
}

void setApi(const Api& api) { S().api = api; }

const Info& info() {
    State& s = S();
    s.info.target = static_cast<uintptr_t>(s.target);
    return s.info;
}

int describeInfo(char* out, int cap) {
    const Info& i = info();
    if (cap <= 0) return 0;
    if (!i.installed) return std::snprintf(out, cap, "hook: not running (%s)", i.why);
    return std::snprintf(out, cap,
                         "hook at 0x%llX, %llu updates, %llu pinned, %llu released, "
                         "%llu gearboxes seen, %d on the ring (%llu too late to read), "
                         "clutch kept %d / overruled %d, gate kept %d / fought %d, "
                         "gate held %d / rewritten between %d, limits held %d / fought %d, "
                         "clutch pressed %d / lifted %d",
                         static_cast<unsigned long long>(i.entry), i.updates, i.applied,
                         i.restores, i.sightings, i.candidates, i.sightsLate,
                         i.clutchKept, i.clutchOverruled, i.gateKept,
                         i.gateFought, i.gateHeld, i.gateRewritten, i.pinKept, i.pinFought,
                         i.presses, i.lifts);
}

bool attachAt(uintptr_t entry, const uint8_t* prologue, size_t len, char* why, int cap) {
    State& s = S();
    if (why && cap > 0) why[0] = 0;
    if (s.info.installed) return true;
    if (entry == 0 || prologue == nullptr || len < 5) {
        if (why) std::snprintf(why, cap, "nothing to hook there");
        return false;
    }
    if (!readable(entry, len)) {
        if (why) std::snprintf(why, cap, "0x%llX is not readable",
                               static_cast<unsigned long long>(entry));
        return false;
    }
    // The bytes decide it. A different build is a different function, and a wrong detour
    // is a crash rather than a no-op.
    if (std::memcmp(reinterpret_cast<const void*>(entry), prologue, len) != 0) {
        if (why) std::snprintf(why, cap,
                               "the bytes at 0x%llX are not the update LSW was measured on",
                               static_cast<unsigned long long>(entry));
        return false;
    }
    s.afterStub = hook::afterStub(onReturn);
    if (s.afterStub == 0) {
        if (why) std::snprintf(why, cap, "no executable memory within reach of 0x%llX",
                               static_cast<unsigned long long>(entry));
        return false;
    }
    if (!hook::hookEntry(entry, prologue, len, onEnter)) {
        if (why) std::snprintf(why, cap, "the detour was refused");
        return false;
    }
    // hookEntry put our jump over these bytes; they are what detachAt gives back.
    s.originalLen = len;
    std::memcpy(s.original, prologue, len);
    s.info.entry = entry;
    s.info.installed = true;
    return true;
}

void detachAt() {
    State& s = S();
    sampleDemand(-1.0f, 0.0f);
    aim(0);
    silence();
    // Before the jump goes away: with the hook out nothing will ever write the box's own numbers back.
    holdLimits(false);
    if (!s.info.installed || s.originalLen == 0) return;
    hook::unhookEntry(s.info.entry, s.original, s.originalLen);
    s.originalLen = 0;
    s.info.installed = false;
}

bool install(char* why, int cap) {
    State& s = S();
    if (why && cap > 0) why[0] = 0;
    if (s.info.installed) return true;

    const uintptr_t base = s.api.getGameBase ? reinterpret_cast<uintptr_t>(s.api.getGameBase())
                                             : selfBase();
    if (base == 0) {
        if (why) std::snprintf(why, cap, "the game image was not found");
        return false;
    }
    uint32_t stamp = s.api.getGameVersion ? s.api.getGameVersion() : 0;
    if (stamp == 0) stamp = peStamp(base);
    s.info.peTimestamp = stamp;
    if (stamp != game::EXPECTED_PE_TIMESTAMP) {
        if (why) std::snprintf(why, cap,
                               "this build is stamped %u; LSW is measured against 1.0.2.1 (%u)",
                               stamp, game::EXPECTED_PE_TIMESTAMP);
        return false;
    }
    const uintptr_t entry = base + game::UPDATE_RVA;
    const bool ok = attachAt(entry, game::UPDATE_PROLOGUE, sizeof(game::UPDATE_PROLOGUE), why, cap);
    if (ok) {
        char text[192];
        std::snprintf(text, sizeof(text), "LSW: gearbox update hooked at 0x%llX",
                      static_cast<unsigned long long>(entry));
        log(text);
    }
    return ok;
}

void uninstall() {
    detachAt();
    State& s = S();
    InterlockedExchange64(&s.seq, 0);
    InterlockedExchange(&s.endFresh, 0);
    InterlockedExchange(&s.midShift, 0);
    s.wroteTimer = 0.0f;
    s.seen = gbx::Readings{};
    s.stashGbx = 0;
    s.hits = s.aimHits = 0;
    for (auto& slot : s.ring) slot.stamp = 0;
    s.writeNo = 0;
    log("LSW: hook removed");
}

void aim(uintptr_t gbx) {
    State& s = S();
    if (gbx != static_cast<uintptr_t>(s.target)) {
        s.hadApplied = false;  // a different box has different numbers to compare with
        // Silence since the last box answered is not evidence about this one. The count of polls without an
        // update belongs to an aim, so it starts with it; without that, a box pointed at again after a gap is
        // called gone on the next frame and the layer's waiting turns into a lapse every few frames.
        s.lastHit = s.poll;
        // Nothing of the new aim has gone through yet, so nothing about this box is known: the fields it was
        // left holding belong to the aim before. latest() withholds the reading until an update of this one
        // finishes, which is the difference between resuming a ride and acting on the last car's numbers.
        s.aimHits = s.hits;
        // A box left holding LSW's gate and its limits, with no further update aimed at it to put them
        // right, is a parked car that cannot be driven by the game. Moving on means giving up the hold
        // on the way out, not after it.
        if (s.holding) releaseHold(s);
    }
    s.stashGbx = 0;
    InterlockedExchange(&s.endFresh, 0);  // whatever the last car left in the exit pair is not this one's
    InterlockedExchange(&s.midShift, 0);  // and a change the last box was running is not this one's either
    InterlockedExchange64(&s.target, static_cast<LONG64>(gbx));
    s.info.target = gbx;
}

uintptr_t aimed() { return static_cast<uintptr_t>(S().target); }

void issue(const gbx::Order& o, bool live) {
    InterlockedExchange64(&S().order, packOrder(o, live));
}

void silence() { InterlockedExchange64(&S().order, 0); }

// Script thread only: this writes the box, and a bad address is a crash on the physics thread.
void releaseHold(State& s) {
    const uintptr_t g = s.holdGbx;
    if (g == 0) return;
    s.holdGbx = 0;
    s.gateWanted = false;
    if (!readable(g, gbx::kObjectBytes)) return;  // the box is gone; there is nothing to hand back
    uint8_t* p = reinterpret_cast<uint8_t*>(g);
    gbx::putI32(p, game::F_LOWEST, s.holdOrig.low);
    gbx::putI32(p, game::F_HIGHEST, s.holdOrig.high);
    gbx::putI32(p, game::F_WANTED, s.holdOrig.wanted);
    // And the torque gate with them. The held box was left with LSW's flag down after every update, so
    // this is the only place the game's own clutch path comes back: skip it and the last car LSW drove
    // goes on refusing to accelerate after the mod has been told to let go.
    gbx::putClutch(p, s.holdOrig);
    gbx::putF32(p, game::F_SHIFT_TIMER, s.holdOrig.timer);
    // The limiter is the one field the hold leaves the game to run, so it is the one field put back by hand:
    // if LSW opened it to let a pinned gear mesh, the box goes back with the ceiling it came in with rather
    // than one the plugin needed for a shift that is over.
    gbx::putI32(p, game::F_LIMIT_GEAR, s.holdOrig.limit);
    bump(s.info.restores);
}

void holdLimits(bool on) {
    State& s = S();
    if (static_cast<bool>(s.holding) == on) return;
    InterlockedExchange(&s.holding, on ? 1 : 0);
    if (!on) releaseHold(s);
}

bool holding() { return S().holding != 0; }

void tick() { InterlockedIncrement64(&S().poll); }

int sinceSeen() {
    State& s = S();
    if (s.target == 0) return -1;
    const LONG64 d = s.poll - s.lastHit;
    return d > 2147483647 ? 2147483647 : static_cast<int>(d);
}

bool latest(gbx::Readings& out, sim::Snapshot& snap) {
    State& s = S();
    // An update of the box LSW is aiming at, since the aim. Everything in the exit pair - the gear the
    // physics step ran on, whether it called itself mid-change, the pedals it was handed - is that box's
    // answer to that order, and a reading older than the aim is a different box's or a withdrawn order's.
    if (s.hits == s.aimHits) return false;
    for (int try_ = 0; try_ < 4; ++try_) {
        const LONG64 a = s.seq;
        if (a == 0 || (a & 1)) continue;  // never written, or mid-write
        const gbx::Readings r = s.seen;
        float args[4];
        std::memcpy(args, s.args, sizeof(args));
        if (s.seq != a) continue;  // the physics thread wrote while we read
        out = r;
        snap.throttle = args[0];
        snap.idleRad = args[1];
        snap.topRad = args[2];
        snap.engineRad = args[3];
        snap.engaged = r.engaged;
        snap.wanted = r.wanted;
        // Whether the box is between gears is what its own countdown field says after the physics step, and
        // only when the number in it is one the game moved. Neither the entry pair nor a gear the box has not
        // taken yet can claim a change: an order LSW sent is restored away on the way out, so between updates
        // the pair disagrees for as long as the box ignores it, and believing that is a countdown standing
        // still. In play it cost the driver a patience before the next gear could even be asked for, which is
        // what a ride did after its box went quiet and LSW pointed at it again.
        snap.shifting = s.endFresh && s.midShift != 0;
        snap.valid = gbx::plausible(r);
        return snap.valid;
    }
    return false;
}

unsigned long long drain(unsigned long long since, uintptr_t* gbxes, int cap, int* found) {
    State& s = S();
    const LONG64 now = s.writeNo;
    int n = 0;
    // Newest first, so a full list still carries what is on the road right now.
    for (LONG64 k = now; k > static_cast<LONG64>(since) && k > now - kRing && n < cap; --k) {
        const LONG64 idx = (k - 1) & kRingMask;
        RingSlot& slot = s.ring[idx];
        if (slot.stamp != k) continue;  // rewritten before we got to it
        const uintptr_t g = slot.gbx;
        if (g == 0) continue;
        bool dup = false;
        for (int i = 0; i < n; ++i)
            if (gbxes[i] == g) {
                dup = true;
                break;
            }
        if (!dup) gbxes[n++] = g;
    }
    if (found) *found = n;
    return static_cast<unsigned long long>(now);
}

void sampleDemand(float demand, float clock) {
    const float pedal[2] = {demand, clock};
    LONG64 sample;
    std::memcpy(&sample, pedal, sizeof sample);
    InterlockedExchange64(&S().demandSample, sample);
}

unsigned long long drainSights(unsigned long long since, Sighting* out, int cap, int* found) {
    State& s = S();
    const LONG64 now = s.writeNo;
    int n = 0;
    // Oldest unread first, and the cursor stops where this pass stopped. Taking the newest N and jumping
    // the cursor to the end is what made a car take half a minute to come alive: on a busy street the
    // boxes that update late in every physics step were never once looked at, and the finder can only
    // pick the player's gearbox out of the sightings it is given. Walking in order means a starved box
    // is seen on the next pass instead of on the day the traffic thins out.
    LONG64 k = static_cast<LONG64>(since) + 1;
    const LONG64 oldest = now - kRing + 1;  // anything older has been written over
    if (since == static_cast<unsigned long long>(now)) {
        if (found) *found = 0;
        return since;  // nothing has gone through the update since the last pass
    }
    if (since > static_cast<unsigned long long>(now)) {
        // The hook came out and went back in, so the updates are numbered from one again and a cursor
        // from the previous run is ahead of everything there is. Start at the beginning of the ring.
        k = oldest > 1 ? oldest : 1;
    } else if (k < oldest) {
        bumpBy(s.info.sightsLate, static_cast<unsigned long long>(oldest - k));
        k = oldest;
    }
    const LONG64 stop = k + kSightWalk;
    for (; k < stop && k <= now && n < cap; ++k) {
        const LONG64 idx = (k - 1) & kRingMask;
        RingSlot& slot = s.ring[idx];
        // A slot the physics thread has already moved on from holds two different updates, so it is
        // dropped rather than used - and counted, because this is the number that says the search is
        // losing updates to the frame budget instead of finding the driver's own box slowly.
        if (slot.stamp != k) {
            bump(s.info.sightsLate);
            continue;
        }
        const uintptr_t g = slot.gbx;
        if (g == 0) continue;
        Sighting sg;
        sg.gbx = g;
        sg.throttle = slot.throttle;
        sg.idleRad = slot.idleRad;
        sg.topRad = slot.topRad;
        sg.engineRad = slot.engineRad;
        sg.demand = slot.demand;
        sg.clock = slot.clock;
        if (slot.stamp != k) continue;  // overwritten while being read: two updates in one set of numbers
        bool dup = false;
        for (int i = 0; i < n; ++i)
            if (out[i].gbx == g) {
                dup = true;
                break;
            }
        if (!dup) out[n++] = sg;
    }
    if (found) *found = n;
    return static_cast<unsigned long long>(k - 1);
}

int ringCount() {
    State& s = S();
    uintptr_t seen[kMaxListed];
    int n = 0;
    for (auto& slot : s.ring) {
        if (slot.stamp == 0 || slot.gbx == 0) continue;
        bool dup = false;
        for (int i = 0; i < n; ++i)
            if (seen[i] == slot.gbx) {
                dup = true;
                break;
            }
        if (!dup && n < kMaxListed) seen[n++] = slot.gbx;
    }
    s.info.candidates = n;  // the verification screen shows this next to the list
    return n;
}

bool readable(uintptr_t at, size_t len) {
    if (at == 0 || len == 0 || at + len < at) return false;
    const unsigned long long now = GetTickCount64();
    for (int i = 0; i < 8; ++i) {
        Range& c = g_ranges[i];
        if (c.lo == 0 || c.until < now) continue;
        if (at >= c.lo && at + len <= c.hi) return c.ok;
    }
    MEMORY_BASIC_INFORMATION m;
    if (VirtualQuery(reinterpret_cast<LPCVOID>(at), &m, sizeof(m)) == 0) return false;
    const uintptr_t lo = reinterpret_cast<uintptr_t>(m.BaseAddress);
    const uintptr_t hi = lo + m.RegionSize;
    const bool ok = m.State == MEM_COMMIT && protectAllows(m.Protect) && at + len <= hi;
    Range* into = nullptr;
    for (int i = 0; i < 8; ++i)
        if (g_ranges[i].lo == 0 || g_ranges[i].until < now) {
            into = &g_ranges[i];
            break;
        }
    if (!into) into = &g_ranges[now & 7];
    into->lo = lo;
    into->hi = hi;
    into->ok = ok;
    into->until = now + 250;  // protections move; a stale answer is only trusted briefly
    return ok;
}

bool readOf(uintptr_t g, gbx::Readings& out) {
    if (!readable(g, gbx::kObjectBytes)) {
        out = gbx::Readings{};
        return false;
    }
    out = gbx::read(reinterpret_cast<const uint8_t*>(g), false);
    if (!gbx::plausible(out)) {
        out.valid = false;
        return false;
    }
    if (out.ratioTable != 0 && readable(out.ratioTable, sizeof(float) * sim::kMaxGears)) {
        const float* t = reinterpret_cast<const float*>(out.ratioTable);
        const int n = out.gearCount < sim::kMaxGears ? out.gearCount : sim::kMaxGears;
        for (int i = 0; i < n; ++i) out.ratio[i] = t[i];
        out.ratioCount = n;
    }
    return true;
}

}  // namespace lsw::bridge

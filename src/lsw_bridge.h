// The bridge: the detour on the gearbox update, and the handoff between the script
// thread that decides and the physics thread that acts.
//
// The game runs the update once per simulated vehicle per physics step, so the routine
// below is on the game's hottest path. It is allowed to: read three 64-bit values,
// compare one pointer, and write a handful of fields on the object it was already
// working on. Nothing else - no allocation, no lock, no native, no log line. Everything
// slow belongs to the script thread, which publishes an Order and reads back a snapshot.
//
// ViceHook's exports are looked up with GetProcAddress rather than linked, so this file
// builds into a host test as well as into the plugin, and so an older ViceHook that
// lacks a newer export still loads.
#pragma once
#include <cstddef>
#include <cstdint>

#include "lsw_gbx.h"
#include "lsw_sim.h"

namespace lsw::bridge {

// What the plugin hands over once, before install(). Null entries are fine: the bridge
// then works with what it can find itself.
struct Api {
    void* (__cdecl* getGameBase)() = nullptr;
    uint32_t(__cdecl* getGameVersion)() = nullptr;
    void (__cdecl* logLine)(const char*) = nullptr;
};
void setApi(const Api& api);

// Why the hook is not running, for the dashboard.
struct Info {
    bool installed = false;
    uintptr_t entry = 0;
    uint32_t peTimestamp = 0;
    char why[120] = "";
    unsigned long long updates = 0;    // our gearbox went through the hook
    unsigned long long applied = 0;    // and we pinned it
    unsigned long long restores = 0;   // and put its own values back
    unsigned long long sightings = 0;  // gearboxes seen while searching
    // Search-ring slots this frame could not get to before the physics thread wrote over them. While a
    // car is being looked for this climbs; once its gearbox is aimed at, the ring is not how it is read.
    unsigned long long sightsLate = 0;
    int clutchKept = 0;                // the game left our writes alone
    int clutchOverruled = 0;           // it rewrote them: the analog path is not ours
    // Across every tier, not just the analog one: how many updates ended with the torque gate still
    // where LSW put it, and how many ended with the game having computed its own over ours. The second
    // number is the answer to "I held the clutch and the car just kept pulling".
    int gateKept = 0;
    int gateFought = 0;
    // With the gear limits held between updates: how many times the box still had what we left in it
    // when the next update arrived, and how many times the game had moved them. The second number is
    // the one that says whether manual mode is really driving the transmission.
    int pinKept = 0;
    int pinFought = 0;
    // How many updates an order pressed the game's commanded clutch, and how many times LSW let the press
    // back out again while the pin was still holding. A press with no release after it is a control left
    // in the transmission, which is the one thing this mod is not allowed to do.
    int presses = 0;
    int lifts = 0;
    uintptr_t target = 0;
    int candidates = 0;                // distinct gearboxes on the search ring
    // What the fields held as the update finished: after the game's own pass through them, and before
    // LSW's gate goes back in for the interval that follows. Nothing outside the detour can find this
    // out any other way - so the dashboard can say what the car was actually told, and a test can drive
    // a car from it.
    int endState = 0;
    float endClutch = 0;
    uint8_t endNoTorque = 0;
    int endEngaged = 0, endWanted = 0;
    int endLow = 0, endHigh = 0;
    // The box's own gear limiter at the end of the update, which is the field that decides whether a gear
    // LSW pinned is a gear the box is allowed to reach.
    int endLimit = 0;
    float endEngine = 0;  // the crankshaft speed the same update was handed, rad/s
    // The same fields as the update began, read before LSW handed the box its own numbers back. Between
    // two updates the game has a window of its own in which it can shift the car and decide its torque
    // path, and nothing outside the detour can see into it - so a limit or a gate found moved here is a
    // thing the game did while manual mode was supposed to be holding it.
    int entryState = 0;
    float entryClutch = 0;
    uint8_t entryNoTorque = 0;
    int entryEngaged = 0, entryWanted = 0;
    int entryLow = 0, entryHigh = 0;
    // The limiter as the update found it, before LSW opened it: the game's own figure for how high this box
    // may go at this speed. `endLimit` is the number it ran on, which is the larger of the two.
    int entryLimit = 0;
    // Of the updates that started with LSW's gate still down: how many found it where it had been left,
    // and how many found the game had written its own in the interval. gateKept/gateFought only cover
    // what happens inside one update, so this pair is the one that says whether the clutch the driver is
    // holding was still down when the next step came round.
    int gateHeld = 0;
    int gateRewritten = 0;
};
const Info& info();
int describeInfo(char* out, int cap);

// Put the detour in. Refuses, changing nothing, unless the build and the bytes match.
bool install(char* why, int cap);
// Take it out again and put the game's own bytes back. Safe to call twice, and called
// from the unload handler so no hook outlives the plugin.
void uninstall();

// The same, on an address and prologue the caller supplies. install() uses the game's;
// a host test uses one it assembled itself, so the handoff, the pinning and the restore
// can be proved without the game running.
bool attachAt(uintptr_t entry, const uint8_t* prologue, size_t len, char* why, int cap);
void detachAt();

// Which gearbox to act on. 0 means: write nothing anywhere, only record sightings.
void aim(uintptr_t gbx);
uintptr_t aimed();

// The order for the next update. `live` false releases the gearbox to the game without
// waiting for the next order.
void issue(const gbx::Order& o, bool live);
void silence();

// Hold the gear limits, and the torque gate with them, on the aimed box between updates instead of
// putting the game's numbers back at the end of one. Off, the box's own values are written back from the
// script thread, so this is called from there and never from inside an update. While it is on, the
// game's gearbox logic has no window left to shift the car in - and the code that drives the wheels from
// the clutch flag runs in that same window, so a gate taken back out at the end of an update is a pedal
// that does nothing.
void holdLimits(bool on);
bool holding();

// The script thread calls this once per poll. The hook notes the last poll in which the
// gearbox it is aimed at updated, so a car that despawned is noticed and dropped.
void tick();
// Polls since the target last passed through the hook, or -1 when nothing is aimed.
int sinceSeen();

// The last update we passed through, as the game had it on entry. False until the hook
// has fired once.
bool latest(gbx::Readings& out, sim::Snapshot& args);

// Gearbox addresses recorded while searching, deduped, newest first. Returns how many
// were written; `since` is the counter to pass back next time.
unsigned long long drain(unsigned long long since, uintptr_t* gbxes, int cap, int* found);
// The same ring, with the numbers each update was handed. The throttle and the engine speed
// that came in as arguments are what lsw_find correlates against the driver's own pedal, and
// nothing outside the detour can see them any other way. One sighting per gearbox, newest
// first; a slot rewritten while it was being read is dropped rather than half trusted.
struct Sighting {
    uintptr_t gbx = 0;
    float throttle = 0, idleRad = 0, topRad = 0, engineRad = 0;
    float demand = -1, clock = 0;
};
// Publish before the next physics interval, so draining cannot pair it with a later input.
void sampleDemand(float demand, float clock);
unsigned long long drainSights(unsigned long long since, Sighting* out, int cap, int* found);
int ringCount();

// Whether `len` bytes at a pointer can be read without faulting: committed memory that
// holds the whole range, checked against the page map.
bool readable(uintptr_t at, size_t len);
// The deep read, ratios and all, from the script thread. False if the object is gone.
bool readOf(uintptr_t gbx, gbx::Readings& out);

// The 64-bit form of an Order, so one atomic store carries it to the physics thread.
int64_t packOrder(const gbx::Order& o, bool live);
bool unpackOrder(int64_t packed, gbx::Order& out, bool& live);

}  // namespace lsw::bridge

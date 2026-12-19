// Leonida ShiftWorks - one frame of the product.
//
// Every layer above was built to be asked a question without the game running: the bindings answer
// from raw bits (lsw_input), the model from numbers (lsw_sim), the gearbox from bytes (lsw_gbx), the
// handoff from a function this test assembled (lsw_bridge), the natives from a stand-in table
// (lsw_nat), the screens from a recorder (lsw_ui). What is left is the order they happen in, and the
// decisions nobody else owns: whether the mod is driving at all this frame, which gearbox that
// means, what the driver's pedals actually say, and when the game gets its car back.
//
// That is all this file is, so it is host-testable end to end: feed it a pad and a gearbox and it
// writes the pin, and §13's whole test plan - get in, switch on, launch, stall - happens in a
// process with no game in it.
//
// One instance, on the script thread, once per frame. Nothing here blocks, allocates per frame, or
// touches the gearbox from anything but the bridge and the reads lsw_gbx has already proven.
#pragma once
#include <cstdint>

#include "lsw_bridge.h"
#include "lsw_cfg.h"
#include "lsw_find.h"
#include "lsw_input.h"
#include "lsw_nat.h"
#include "lsw_sim.h"
#include "lsw_ui.h"

namespace lsw::loop {

// What the driver is doing, as far as the outside world can say. `keys` is the 256-entry table the
// keyboard handler maintains; `pad` is the raw button and trigger state.
struct In {
    float seconds = 0;
    int ms = 0;
    input::PadRaw pad;
    const uint8_t* keys = nullptr;
};

// Per-frame claims; maskPad arms the separate game-facing read filter.
struct Blocked {
    bool keyboard = false;
    bool padNav = false;
    int nKeys = 0;
    uint16_t keys[8];
    uint16_t padBits = 0;
    uint16_t maskPad = 0;
};

// The two things only the caller can do.
struct Sinks {
    void* ctx = nullptr;
    void (*log)(void*, const char*) = nullptr;
    // Write the settings file where the caller keeps it.
    bool (*save)(void*) = nullptr;
    // Whether this ViceHook answers for one key at a time, as opposed to the whole keyboard at once. The
    // pairs the layer's key synthesis is watched for are acted on through it where it exists; where it
    // does not, they are what makes the frame's blank safe to ask for. Only the caller can know: it is
    // the one that looked the export up.
    bool (*keyBlock)(void*) = nullptr;
    uint16_t (*padMask)(void*) = nullptr;
};

// The order for one update, given what the model decided and what this build has proven it may
// write. The least invasive answer that does the job: pins only when the game's own torque path is
// still wanted, the analog field when the game left it to us, the flag when it did not, and a full
// cut when the drivetrain is supposed to be open. Exposed because it is the one piece of policy a
// test should be able to ask about on its own.
gbx::Order orderFor(const sim::Command&, bool analogLive);

class Loop {
public:
    Loop(cfg::Settings& set, input::Map& map, cfg::Store& store)
        : set_(set), map_(map), store_(store), menu_(set, map, store) {}

    void setSinks(const Sinks& s) { sinks_ = s; }

    // The hook goes in, the control ids cached for this build come back, and the frame starts
    // deciding. False, with a reason, when the game is not the build the offsets were taken from.
    bool start(char* why, int cap);
    // The game's car, back to the game: controls released, order withdrawn, hook out, file written.
    void stop();

    // One frame.
    void frame(const In&);

    // The overlay: the menu when it is open and the gauge whenever it should be seen.
    void draw(const ui::Painter&) const;

    const ui::Live& live() const { return live_; }
    const Blocked& blocked() const { return blocked_; }
    // Of the pad buttons the driver bound, which this layer can keep from the game while they are
    // held, and which stay the game's too. Named in words, for the log and the self-check.
    const char* padKept() const { return keptNote_; }
    const char* padAlso() const { return alsoNote_; }
    // The bound buttons whose press the layer forwards to the game as a key, and which key that is.
    const char* padKeys() const { return keyNote_; }
    // The bound buttons held by a proved action or a game-read mask.
    const char* padHeld() const { return holdNote_; }
    bool menuOpen() const { return menu_.open(); }
    ui::Menu& menu() { return menu_; }
    bool driving() const { return manual_ && scene_.driving(); }

    // --- what the screens ask for ---
    void toggleManual();
    void toggleHud();
    void saveNow();
    void restoreDefaults();
    void probeControl(int which);
    void stopProbe();
    // Take the best candidate the finder has, or the one it is most sure of, and prove it by
    // pinning a gear and watching the car answer.
    void findCar();
    void saveBox();
    void forgetBox(uint32_t model);

    // For the tests and the dashboard.
    bool manual() const { return manual_; }
    const sim::Gears& gears() const { return gears_; }
    uint32_t signature() const { return sig_; }
    // Where the gears this frame came from, which the gauge and the vehicle screen both show.
    const char* gearSource() const { return source_; }
    // Whether the analog clutch is proven ours on this build, as opposed to merely being tried.
    bool analogProven() const { return analogLive_; }

private:
    // Orders go through the analog field until this build is caught rewriting it, which is the only
    // way the bridge can find out that it does.
    bool analogAsking() const { return set_.analogWanted && !analogDead_; }

    void hookMenu();
    // Manual mode, from whichever direction: the driver's switch or a screen. Both have to leave the
    // binding's latch agreeing with the mode, or the next press is read as a release.
    void setManual(bool on);
    // What this layer can and cannot take off the game, worked out from the bindings and said once.
    // `announce` writes the log line as well: the tally of proved buttons moves while the driver plays,
    // and the screens follow it without a line every time one does.
    void takeoverNote(bool announce = true);
    ui::Keys navOf(const In&);
    // The driver's own reading of the accelerator, which is what a gearbox's throttle argument is
    // compared against while looking for the car.
    float accelDemand(const input::Map::Out&, bool padPresent) const;
    // The game's number for a pedal it is still answering for, or the device's.
    float gamePedal(nat::Which w, float fallback) const;
    // What the driver is doing for the control being probed, from the device rather than the game.
    bool probeActive(const In&, const input::Map::Out&) const;
    void watchBox();
    void chooseGears();
    // Ask this model's profile what the box was standing on last time it was driven and hand the answer to
    // the sim. Once per car, and never over an answer this ride found - see the comment on the definition.
    void seedFromProfile();
    // This car's gearbox and the way it was made to shift, written into its profile. False when there is
    // nothing worth keeping yet, which is also the case for a car whose model is unknown.
    bool keepBox();
    // The words inside the gearbox that could name the vehicle, for the handle search.
    void collectOffers();
    // Whether this build lets a control be taken and given back, which decides what manual mode
    // is allowed to hold. See the comment on the definition: the pedals are not.
    void updateOwns();
    void fillLive(const sim::Snapshot&, const sim::Command&);
    void markSaved(const char* what);
    uint32_t rememberedModel() const;

    // menu callbacks
    static void onManual(void*);
    static void onHud(void*);
    static void onSave(void*);
    static void onDefaults(void*);
    static void onProbe(void*, int);
    static void onUnprobe(void*);
    static void onFindCar(void*);
    static void onSaveBox(void*);
    static void onForget(void*, uint32_t);
    static void onChanged(void*, const char*);

    cfg::Settings& set_;
    input::Map& map_;
    cfg::Store& store_;
    ui::Menu menu_;
    Sinks sinks_;


    sim::Sim sim_;
    find::Finder finder_;
    nat::Controls controls_;
    nat::Scene scene_;
    nat::Engine engine_;
    // The pad buttons the layer turns into keys, and the keys it was watched turning them into: the one
    // route this build has to a single button's game action.
    input::Synth synth_;
    // The game's own action behind each bound pad button, found by watching what the game reports when the
    // driver presses that button and nothing else. This is a lever on the action rather than on the button,
    // so it is the route that can take a single button on a build whose pad blocking is one group of three.
    nat::PadActions pads_;

    bool started_ = false;
    bool manual_ = false;
    // Whether the last frame had a readable gearbox in a car the driver is sitting in, which is what
    // the overlay is allowed to say it is driving.
    bool drivingNow_ = false;
    // The gearbox LSW stopped writing to because it went quiet with the driver still in the seat, and when the
    // lapse was noticed. It is what keeps one missed run of sightings from becoming a lapse every five frames
    // (see watchBox) and, with lapses_, how a ride reports a box that answers intermittently.
    uintptr_t dropped_ = 0;
    float droppedAt_ = 0;
    int lapses_ = 0;
    float lapseNote_ = 0;
    // How long the box LSW is aiming at has gone without an update, in seconds. The bridge counts that in
    // polls, and a poll is this fiber's beat, not the physics step's: four of them is a fifth of a second and
    // the two clocks drift further apart than that on their own. `silentGap_` is the count as of the frame
    // before, which is what makes a frame the box answered for one that did not.
    float silentSec_ = 0;
    int silentGap_ = 0;
    // The gearbox this ride has been driving, kept on the finder's list for as long as the driver is in the
    // car, so a hitch in the watching does not cost them the proof they already gave. See watchBox().
    uintptr_t rideBox_ = 0;
    bool engineOn_ = true;
    int nowMs_ = 0;
    input::Map::Out lastIo_;
    uint32_t sig_ = 0;
    sim::Gears gears_;
    char source_[40] = "";
    gbx::Readings last_;
    sim::Snapshot snap_;
    sim::Command lastCmd_;
    float beat_ = 0;       // seconds since the manual-mode heartbeat was written
    float waitBeat_ = 0;   // seconds since the line saying manual mode is on with no gearbox in hand
    bool boxSeen_ = false;
    // The ratio table, which is the one part of the reading the detour cannot do: it would have to
    // follow a pointer on the physics thread. It comes from lsw_bridge's guarded deep read instead,
    // once per gearbox. See frame().
    uintptr_t deepBox_ = 0;
    int deepGearCount_ = 0;
    int deepN_ = 0;
    float deepRatio_[sim::kMaxGears] = {0};
    bool analogLive_ = false;   // the game left the analog field alone twice: it is ours
    bool analogDead_ = false;   // or it rewrote it, and the binary tier is the honest one
    // The bridge's counters are the whole session's, so the clutch question is judged on what this
    // car answered rather than what the last one did.
    int keptAt0_ = 0, overAt0_ = 0;
    // Whether the pedal opens the drivetrain, measured off the car rather than off the fields LSW wrote.
    // A gate the game honours and a gate it never reads both show up as "rewritten 0", so the only
    // instrument left is what the revs and the speed do while the foot is on the floor. See frame(), 6c.
    float probeAt_ = -1.0f;     // the frame the pedal was found down, -1 while nothing is being watched
    float probeRpm_ = 0.0f;     // and the revs and speed it was standing at then
    float probeSpeed_ = 0.0f;
    float probeSlip_ = 0.0f;    // the widest the revs ever ran ahead of the wheels during it
    float probePull_ = 0.0f;    // and what the same throttle was worth in speed just before the foot went down
    float backSpeed_ = 0.0f;    // a rolling sample of the speed from a third of a second ago
    float backAt_ = -1.0f;
    int probeNotes_ = 0;        // verdicts said this ride - three is enough to answer with
    // The gearbox those numbers were taken against, so any way of aiming at one re-starts the count.
    uintptr_t proofBox_ = 0;
    unsigned long long since_ = 0;
    nat::Scene::Offered offered_[16];
    int noffers_ = 0;
    char carName_[40] = "";
    ui::Live live_;
    Blocked blocked_;
    bool dirty_ = false;
    float dirtyAge_ = 0;
    char lastNote_[120] = "";
    char lastShiftNote_[48] = "";  // the last reason a shift was refused, so it is logged once not per frame
    // Whether the gear map behind a handed-back gearbox has been written yet. One line per verdict, so a
    // rider who never touches the switch sees one entry rather than one every frame.
    bool unconfLogged_ = false;
    // Likewise which question a box answered, so a gearbox that takes its gears once its countdown is
    // started says so once per vehicle rather than once per shift.
    int unblockLogged_ = -1;
    // Whether this car's profile has been asked for its answer yet, so the lookup happens once per vehicle
    // rather than every frame - see seedFromProfile.
    bool seedTried_ = false;
    char keptNote_[96] = "";
    char alsoNote_[160] = "";
    // The bound buttons whose game key LSW proved and takes, in the same words, and the last thing the
    // key watcher had to say about it. The screens show both, because a button doing one thing rather than
    // two is the result the driver is looking for and cannot see from outside.
    char keyNote_[112] = "";
    char synthNote_[192] = "";
    // The last thing the control watcher had to say about a button's game action, and the buttons whose
    // action is proved: the same words the log gets, kept for the screens.
    char padNote_[192] = "";
    char holdNote_[112] = "";
    // The watcher's tally as of the last time the screens were told: proved buttons and unreachable ones,
    // in one number. -1 until the first pass, so opening manual mode always says something.
    int synthTally_ = -1;
    int padTally_ = -1;
    // The triggers as of the frame before this one, which is all the key watcher needs to know that a
    // pedal is not on its way somewhere in the same instant a button is pressed.
    float lastLt_ = 0;
    float lastRt_ = 0;
    float clock_ = 0;
    float carAt_ = 0;  // when the driver got into this car, for the time it takes to find its gearbox
    // The menu answers to edges, so the frame keeps what the driver had held a moment ago.
    uint16_t prevPad_ = 0;
    uint8_t prevKeys_[256] = {0};
    // Likewise the activation switch, which the map hands over as a latch rather than a press.
    bool lastManual_ = false;
};

}  // namespace lsw::loop

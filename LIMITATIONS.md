# Leonida ShiftWorks - limitations

Section 12 of the specification asks for the truth about what the game does and does not expose,
and for the closest reliable alternative instead of a guess. This file is that answer. It is also
the first place to look when something seems broken: several of these read as bugs from the
inside of a car.

Everything below describes the Xbox Series build **1.0.2.1** under ViceHook. Nothing here is
assumed to hold on another build, and LSW refuses to install rather than pretend otherwise.

---

## 1. There is no transmission API

The SDK's `natives.h` contains no gear, clutch, shift, torque or RPM call of any kind - not
"undocumented", absent. So:

- **No native can be told "third gear".** The gearbox is steered from inside its own update
  function, which the physics step calls per simulated vehicle, by pinning its high and low
  limits and the value it is heading for, and by setting the torque path the same call carries
  ([src/lsw_bridge.cpp](src/lsw_bridge.cpp)). Both are *held* between updates while manual mode is
  on, for two different reasons. The limits, because the game's own gearbox logic runs outside the
  update the hook sees and a pin that only lasted one call is what let it shift by itself a second
  later. The torque gate, because the code that decides how much engine reaches the wheels runs
  *after* the update returns, so a clutch written only on the way in is a pedal that does nothing on
  a build that works its own out during the call. Each update therefore starts by handing the game
  its own numbers back - so its shift logic runs on what it believes rather than on what LSW left
  there - and ends with LSW's put back in. Releasing manual mode, changing car, or unloading the
  plugin restores the values captured on the first pin, the gate along with the limits.
- **Whether the pin held is a number, not an impression.** `describeInfo` reports `limits held %d /
  fought %d`, `gate kept %d / fought %d` and `gate held %d / rewritten between %d` - the last one
  counting updates whose gate the game left in place all the way to the next update, which is the only
  way to see a build that recomputes torque *between* calls rather than inside one. While manual mode is
  driving the box a heartbeat line goes to `ViceHook.log` every four seconds: what was asked for, what the
  box was in and wanting at the end of the last update, the allowed range, `rpm` and redline, throttle,
  the share of torque actually reaching the wheels, one of `settled` / `mid-shift` / `grinding` /
  `dumping`, how much of the hold the game overrode, and how many updates ended with LSW's torque gate
  still in the box. "It shifted on itself", "the pedal did nothing" and "the car bogs down in second" are
  all answered from that one line rather than from what the driver thought they saw - the last of them
  needs revs, throttle and grip together, and none of the three can be read off a paused physics step.
- **A refused shift is logged, not just shown.** The gauge prints the reason for a moment, which is the
  right amount of noise while driving and no help afterwards, so a change of reason also writes `LSW:
  <reason> - asked %d, in %d wanting %d, allowed %d..%d, %.0f rpm, throttle %.2f, grip %.0f%%, %.1f m/s`
  once per reason. That is the line that turns "sometimes it doesn't let me downshift" into a refusal with
  a cause and a time on it.
- **No arbitrary torque value can be injected.** The game computes engine torque itself. LSW can
  only gate what that path produces: none, all, all-or-nothing, or scaled by the clutch field the
  game already reads. That is why the clutch has two tiers instead of one, and why "half-clutch"
  on the binary tier is a stepped approximation rather than a smooth slip.
- **Nothing can be written from outside the update.** A write made on the script thread between
  physics steps is simply overwritten by the next update. Every order therefore travels through
  the hook: the gears go in on the way through the entry, the torque gate on the way out, and the
  whole set is handed back to the game when LSW lets go of the car.
- **The ratio table cannot be followed on the physics thread.** Dereferencing a pointer from
  inside the detour means faulting the game if that pointer is wrong, so the deep read happens
  once per gearbox from the script thread through a guarded read
  ([lsw_bridge::readOf](src/lsw_bridge.h)), and a frame that has not had it yet uses the last
  table or the remembered one.

## 2. The analog clutch is unproven until it is proven

Drive state 4 (`torque x F_CLUTCH_NOW`, field `+0x58`) is the interesting part of the gearbox and
the one with the least external documentation. LSW does not claim it works. It writes the field,
then reads the field back on a later update: twice unmolested and the tier is called analog; once
rewritten by the game and the binary tier is used from then on, for that car, permanently. The
gauge labels the clutch accordingly, because until the promotion the driver has only been given
proof of the binary path.

The binary path is measured the same way, and it is the number to trust for "I held the pedal and the
car kept pulling". A gearbox update can decide its own torque path at the end of itself, which erases
a gate written on the way in before anything drives the wheels from it - so LSW writes the gate again
after the update returns, holds it there until the next one, and counts both outcomes: `kept` is an
update that ended with LSW's gate in the box, `rewritten` is one where the game had computed its own.
The pair is on the self-check screen and in the four-second log line, and it is the only way to know
from outside the game whether a held pedal reaches the wheels. Handing the car back - leaving manual
mode, aiming at another gearbox, unloading - restores the game's own gate as well as its limits, so a
car LSW drove cannot be left sitting on an open clutch.

## 3. There is no engine-on query, and `SET_VEHICLE_ENGINE_ON` is half-undocumented

- Nothing answers "is the engine running?", so a stall is inferred: LSW asks for the kill, then
  watches the reading of the crankshaft come down through the revs. A stall is reported only after
  it has held for **1.2 s** (`kKillSettle`), so a dumped clutch takes about a second and change to
  appear on the gauge. The torque cut happens immediately; only the *report* is late.
- The two `BOOL`s after the on/off argument have no names in the SDK. They are not called with
  invented values: they are exposed as `killInstant` and `killLast` in the ini and on the advanced
  screen, and left for a driver with a real car to tune.
- Whether a kill holds at all is build-dependent. LSW only ever says "stalled" after the game
  actually honoured one (`stallHolds()`), so the mod cannot claim a stall it has not been given.

## 4. The player's car is not something the game will say

No native turns a ped into the vehicle it is sitting in, and the entity a gearbox belongs to is not
handed over either. LSW therefore knows two different things, from two different places:

- **Which gearbox** is the player's, from the pedal and the revs
  ([src/lsw_find.cpp](src/lsw_find.cpp)). Driving is proven by the driver's own accelerator moving
  the throttle argument of that box's update; a candidate that never sees the pedal lift off is not
  taken over, because a demand that never moves proves nothing.
- **The search only knows what the frame reads.** Every gearbox the physics step runs goes on a ring
  the script thread drains, and the drain has to be *complete*: taking the newest dozen and moving on
  means the boxes that update late in every step are never once looked at, and a gearbox the finder
  never sees cannot be named - which is what it felt like as thirty seconds of a dead switch after
  getting in. It is read in order now, from the oldest sighting not yet reported, with a frame budget
  wide enough for a busy street; slots the physics thread overwrote before they could be read are
  counted in `sightsLate` and printed on the self-check line as `too late to read`. A number that stays
  at zero while driving is the proof the search is not being starved; one that climbs means this
  machine has more gearboxes per frame than the budget, and the fix is the budget, not the driver.
- **Fresh pedal evidence, not a lifetime average.** The older finder took 84.4 s in a recorded ride with no
  rev samples contributing score. Early pedal mismatches kept diluting later matches. The finder now uses at
  most 64 independent input polls from the last three seconds, so old errors and old pedal travel expire.
  Physics sightings retain the driver's latest published demand and its sample clock, rather than being
  compared to a later script frame's input; multiple physics updates under one input poll cannot inflate the
  sample count. A verified, unclaimed game accelerator reading is preferred to account for game smoothing,
  with the pad binding, including a fully released trigger, as the fallback. This is the latest measured
  script input, not a claim of perfectly simultaneous access to the game's physics input.
  The selection thresholds are unchanged: at least six samples, pedal movement, score 60 and a 25-point
  lead; pedal-only selection still requires error below 0.05, ten samples and 0.6 travel. Constant pedal
  demand and tied traffic responses still refuse takeover. Initial identification therefore is not guaranteed
  instant: a lift and reapply must produce distinctive evidence. A previously identified gearbox returning
  during the same seated ride can be resumed on a fresh sighting without proving the pedal again; a confirmed
  exit or vehicle change clears that identity. The batch 23 live log identifies the player in 3.7 and 1.9
  seconds; this confirms improvement in those rides, not instantaneous identification or all ownership edges.
- **Whether the player is in a seat anywhere** the game will say directly:
  `IS_PED_SITTING_IN_ANY_VEHICLE`, one documented argument. It is used as a *veto* and never as an
  answer, because it names no car - it can only end the belief that the driver is in the one LSW is
  holding, which is what the box updating on its own cannot tell. The richer call, `IS_PED_IN_ANY_VEHICLE`,
  takes three further BOOLs no header names; a wrong guess in there would decide whether a driver's
  overlay and their held controls stay switched on, so it is not called and the second or so of entry
  animation is left to the exit hysteresis instead.
- **Which entity** that car is, needed only for the stall and to read the engine's health back. A script entity
  reference is sixteen bytes - two cells - so the candidates are pairs of adjacent words read out
  of the gearbox, offered one per frame, and a pair is accepted only when the game itself answers
  `GET_DRIVER_OF_VEHICLE` with the player's ped, twice. Nothing read out of the object is ever
  dereferenced here. `GET_PLAYERS_LAST_VEHICLE` is rechecked each frame and believed only when the
  seat permits driving and the game names the player as that car's driver. A different confirmed
  two-cell entity switches immediately, even for the same model: the old gearbox aim, finder evidence,
  ratio cache and profile settling state are cleared, and the switch frame cannot issue its old snapshot.
  A confirmed exit also clears the entity, model and speed. Direct switches retain the manual choice;
  real exits turn it off, and a fresh L3 press works in the next car. Gearbox selection still needs fresh
  pedal evidence after an exit or vehicle change; this fixes stale identity, not §4's finder uncertainty.

Consequences worth knowing:

- Until a handle is proven, **a stall is a torque cut, not an engine kill**. The gauge note says
  which of the two the driver is feeling ("no handle for the engine: torque cut only").
- The handle search runs in the background from the frame a gearbox is held, while no handle exists -
  **one question per frame**, over a fixed list of pairs read out of that box and never beyond it -
  because handing an address to a native is the only thing in this layer that could fault. The
  verification screen's own row asks a different question entirely: which *gearbox* the finder ranks
  highest, from evidence it already collected. No screen offers an address to anything.
- If the driver names the car by hand, LSW proves it the only way it can: pin a gear and watch the
  player slow down.
- Getting out of a car that was left running ends the ride about six tenths of a second after the seat
  empties - manual mode off, every taken control given back, the gauge gone. The gearbox keeps updating
  for as long as that engine runs, so on its own it would say the driver was still in the car, and the
  plate would sit over an empty street for as long as the car was parked there.

## 5. Controls that cannot be taken back

- `blockGameInput` covers the whole keyboard, and for a pad only the d-pad, A and B. Most pad
  buttons cannot be suppressed **as buttons**, so LSW never promises it has taken one. The dashboard
  lists what is actually blocked. **This is the limitation that kept the pedal on RB for three batches
  instead of on the LB §6 asked for**: on the driver's build, LB brings a game menu up alongside the
  clutch, and there is no export that stops *that button*. What a button does have, on the layer this runs
  under, is a *key* - the keyboard the bridge sends to the game in the button's place - and a key is
  reachable one at a time, which is what §9 below is about, and why the pedal is back on LB. Reachable
  *per frame* on 0.3.3 and *per key* on 0.7.0 or newer, which is not the same thing: see §9. What manual
  mode can also hold back on a button it cannot suppress is the *game's own action* behind that button -
  shifting, and, since batch 17, whatever else the game answers for when the driver presses it and nothing
  else - by control id, which is the mechanism §9 describes. If a driver finds the left shoulder doing
  something they did not ask for too, there are three answers, and the bindings screen is only one of them:
  it can move the pedal or hand the button back entirely, `LB = none` in the layer's own
  `bindings.ini` stops the game being handed `Tab` in the first place, and pressing LB alone twice proves
  which action the game has behind it and holds that back while it is in hand. Only the last is a promise this
  layer can keep on its own, and it keeps it only for a button it has proved.
- **On the driver's build there is no key for some bound buttons at all, so the learned-key blocker has nothing
  to take there.** §9's first rule suppresses a button by holding back the *key* the layer synthesises in its
  place. One live session produced three barren verdicts - `lb` at 13:20:35, `l3` at 13:23:16 and `x` at 13:31:22 -
  and each is printed only after a learning window **opened and closed with no key found**, which means the alone
  guard was satisfied and the gap is upstream of LSW: the layer sends those buttons as pad actions and the game
  reads them natively. **Both VODKA levers were then tested and both are disproved.** With `NativeActions = 0`
  (14:24-14:26) the same three verdicts came back, and the only key LSW saw was `0x12` (Alt), which matches
  `RightStickMouse = Alt` - so the key path itself works, it just has nothing to do with a pad button. With
  `AutoPadLayout = 0` (14:30-14:33) the same three came back again, with only `0x5B` (the Windows key) seen.
  `bindings.ini` was restored byte-identical to the pristine backup afterwards
  (`F:\Gta VI\GTA VI\bindings.ini.bak-before-nativeactions-0`). VODKA logs `SDL 3 loaded by the layer ...
  SDL pad 1: the layer reads it`, which is the answer: the pad reaches the game as a pad, and no setting in that
  file turns a button press into a key. **So a bound button with no key behind it is reached a different way** -
  by the game's own action, by control id. See the next bullet and §9.
- **The second route is the game's own action behind the button, told to it as disabled by control id.** This is
  what batch 17 adds, and it is the only lever that works on a button the layer sends as nothing at all. It is
  learned rather than assumed, on the same evidence rule as the key above: the driver presses the button **alone**
  - nothing else in hand, no stick off centre, no trigger moving - the game's control state is watched for which
  of fourteen candidate names answers, a press shorter than 120 ms is a flick and proves nothing, and **two
  presses have to name the same control** before anything is disabled. Until then nothing is. What is disabled is
  re-asked every frame the button is in hand and simply stops the frame it is not, so a disable cannot lapse into
  a stuck one (§2), and leaving the car, opening a screen, switching manual mode off and unloading each give the
  action back by stopping rather than by a call that could fail. What is **not** true, and should not be assumed:
  the proved ids are **not** written to the settings file, because a control id belongs to the build it was read
  on and there is no evidence yet that this build's pool answers at all. Every claimed button therefore needs its
  two solo presses again after each restart. The candidate names are guesses at what this build calls them - they
  are settled by observation, and a wrong guess costs one native call that returns false and nothing else.
- **The game's pedals are never intercepted on a pad.** There is no way to put engine torque back
  in, so a mod that swallowed RT would be a car that cannot accelerate. LT and RT therefore stay
  the game's, and LSW works with the value the game reads. Holding the pedals back only happens
  once the self-test has proved the value can be restored - and if it cannot, the car keeps its
  automatic pedals and LSW only owns the gears.
- `IS_PED_IN_ANY_VEHICLE` takes three unnamed BOOLs, so it is never called. `IS_ENTITY_DEAD`
  answers for peds, not for a wrecked car: whether a car is finished is read from its speed and
  from the gearbox going quiet.
- **A control being probed is deliberately not suppressed during its round.** The probe works by
  watching the game answer for an id while the driver presses; if LSW blocked the action it could
  not see the answer. For the accelerator and the brake that means the car may respond once during
  a probe, which is the point of asking.

## 6. Buttons that belong to somebody else

- **Y stays the game's.** It is how a driver gets into and out of a car, so the mod's switch does not
  live there: manual mode is on **L3**, which is the horn once seated. A tap toggles manual mode and
  the game never sees that press; a hold past 500 ms hands the stick back, so leaning on it honks
  without disarming the mod. A toggle with no hold-through window keeps the whole press, as before.
- **View opens the game's quick menu** as well as LSW's screens. It is the only free pad button
  left once the d-pad is used for navigation, and the menu LSW opens is drawn over the game's own
  switcher. Pressing it twice quickly closes the game's.
- **A does double duty**: LSW's neutral and the game's handbrake. The handbrake control id can only
  be found by watching something that moves the rear wheels, and a tap of A is both the shortest
  path to neutral and the handbrake probe. The bindings screen says which is which and lets the
  driver move neutral somewhere else. A is inside the group the layer can keep (§9), so while manual
  mode is on a press of A is neutral and the game does not see it; the handbrake answers outside
  manual mode, and during the probe round, which is deliberately never suppressed.
- D-pad up is the starter, so the d-pad's other directions are the menu's while a screen is open.

## 7. Vehicle profiles

- Gear counts and ratios are remembered **per model hash**. Two cars of the same model with
  different tunes are, as far as LSW can tell, the same car.
- The remembered-profile branch is only taken when the live read never succeeded, which in a
  normal session means it is rarely used: a readable gearbox always answers for itself. It exists
  so a car that has been driven once still shifts correctly on a build where its box stops reading.
- A fallback transmission (sports, muscle, sedan, SUV/off-road, automatic) is a *shape*, not a
  claim about a specific car's internals. It is what an unreadable gearbox gets, and the vehicle
  screen says so.
- **An unreadable gearbox freezes orders.** If the numbers stop making sense - a plausible box
  another mod has moved under LSW, for instance - the gauge goes quiet and no order is sent. That
  looks like the mod switching itself off. It is the mod declining to drive a car it can no longer
  read.

## 8. Coexistence with other vehicle mods

LSW writes into one gearbox at a time and restores it on the way out, so a mod that works through
natives (`SET_VEHICLE_MAX_SPEED`, handling overrides, engine health) does not conflict with it. A
mod that writes the same fields LSW pins will fight it, and the outcome is decided by whichever
hook is closer to the game's own call. There is no arbitration to offer: whoever reads the box back
and finds it rewritten stops claiming it (that is what `clutchOverruled` is for), but a second
transmission mod is out of scope for what this layer can guarantee.

## 9. Where the input can and cannot be seen

**Batch 22: LB, X and B have individual game-read masks on the measured ViceHook 0.3.3.** The
actual GTA VI layer calls `SDL_GetGamepadButton` and `XInputGetState`; ViceHook detours those calls but
obtains its own pad state from the original XInput trampoline and the SDL bits recorded before returning
to the layer. LB maps to SDL button 9 / XInput bit `0x0100`, X to 2 / `0x4000`, and B to 1 / `0x2000`.
Only eligible buttons are removed from game-only returns; their raw presses still reach LSW. No GTA V
control id, layer binding change, whole-controller block or stick/trigger filtering is used. The DLL
timestamp and both detour signatures must match; unsupported or modified detours refuse with a log line.

Each mask is armed before a press, only while manual mode and interception are on, the current seat
answer permits driving, the pad is present, no LSW menu consumes input, and that button is the main
control of an eligible pad binding. Modifiers, rebinding and configured hold windows are respected:
the default X/B taps are claimed, but their holds past 250 ms pass through. Manual off, leaving the
seat and opening a menu disarm all three. A replaced claim releases its old buttons, and every claim
expires after 250 ms without a frame refresh. A masked B does not also request the d-pad/A/B group
block; unmasked navigation bindings retain their existing group route. Driver identity still has §4's
uncertainty until proven. Unobserved raw-HID and GameInput paths are not covered.

The player confirmed batch 20's LB suppression. The live batch 23 log also records masked SDL/XInput
reads for LB, X and B, confirming that the combined filter executes in GTA VI. Complete release, menu,
passenger, unrelated-control and vehicle-switch edge cases remain unverified in live gameplay. Look for
`LB/X/B game-read mask installed`, then each button's `masked on game reads` line in `ViceHook.log`.
Fully close the game before replacing the plugin; live unload with in-flight callbacks has not been verified.

- The pad state `getPadState` hands back is the **XInput layout**. A PlayStation pad therefore
  reaches LSW only as far as the game's own layer or the driver presents it in that layout - LSW
  makes no DualSense-specific call, because the SDK has none to make. What LSW does control is the
  naming: pad buttons are bound by *position* (`A B X Y LB RB L3 View Menu`), so a binding means the
  same place on either pad and the screens never show a glyph the driver cannot find.
- The keyboard handler runs only while a window of the game's process holds the foreground;
  `getPadState` is a script-thread call, and pad buttons keep arriving when the game is merely in
  plain view behind another program. LSW therefore watches the foreground window itself
  (`GetForegroundWindow` + pid, not the layer's `gameInView`, whose meaning only settled in a much
  later ViceHook) and clears its key table while another program holds the keyboard, so a key held
  down while alt-tabbing cannot stay latched - which also means a key pressed while the game is
  fully hidden is not seen at all.
- Whether a press ever reached the plugin is written to `ViceHook.log` once each: the first key, the
  first pad button, and every change of manual mode. "I pressed it and nothing happened" is
  therefore answerable from the log - no line means the press never arrived, a key line with no
  manual line means the binding is not what was pressed.
- **A toggle answers the press, and a held toggle still belongs to the game.** The switch used to flip on the way out,
  and only for a release inside the binding's window, so an L3 held three quarters of a second - the normal way a stick
  click is pressed - did nothing at all and logged nothing: the button arrived, the mode never moved. It flips as the
  button goes in now. What that buys back is the cost the window exists for: past it `s.suppressed` drops, so leaning on
  the switch honks the car, *and* the honk also changes the mode. That is the smaller of the two failures, because the
  mode is visible on the plate and a horn is not, and it is why the window is not simply removed - §2's promise that
  no control stays in LSW's hand is kept by giving the button back, not by swallowing it.
- **What the layer can keep from the game as a *button* is a group, not a button.** `blockGameInput` takes
  the whole keyboard, and for a pad only the d-pad, **A** and **B** - all three together, and only for the
  frame it is asked for. Blocking one control (`blockGameKey`) is ViceHook 0.7.0 and later; the layer this
  build was run against is 0.3.3, whose export table does not contain it. So **X, Y, LB, RB, L3, R3, View
  and Menu cannot be hidden by that export as individual buttons** (LB now has the separate mask above): LSW reads them, and on their own the game acts on
  them as well. What manual mode holds back there is the game's own *shifting*, through the control ids the
  probe names, not the button.
- **What can be hidden is the key the layer sends in the button's place.** VODKA's bridge is a
  keyboard-and-mouse layer under a console image, and its own `bindings.ini` turns pad buttons into keys
  (`RB = Q, Mouse5`, `Menu = Esc`, `A = Shift, Enter`), which is how a controller drives a game that has no
  controller path at all. A key is something a plugin can keep, so LSW watches which key follows which of
  the driver's bound buttons and takes *that* on the frames the button is in hand. Reading it out of
  `bindings.ini` instead was rejected: whether a button becomes a key depends on layer settings LSW cannot
  see (`NativeActions`, `KeyboardDriving`, which pad mode is on), and blocking a key no button of the
  driver's sends is how a mod takes the handbrake, the map or the chat. So a pair has to be seen twice
  before it is acted on, from a frame where the press was the only thing in hand, the keyboard quiet, no
  stick deflected and no trigger moving; a key that later turns up with its button released gives the pair
  back. **Nothing about a button is claimed until it has been proved**, and the self-check screen says which
  of the driver's buttons are proved, which are watched for, and which bring no key at all.
- **And what can be hidden is the game's own action behind the button, by control id.** The key above only
  exists on a layer that synthesises one, and on this build (§5) it does not - so the action itself is the
  second route, and the one that reaches a button the layer sends as nothing at all. `DISABLE_CONTROL_ACTION`
  takes a control group and a hash, and the hash is what has to be earned: LSW tries fourteen names it believes
  RAGE would use (`INPUT_HORN`, `INPUT_VEH_NEXT_RADIO`, `INPUT_COVER`, `INPUT_SPRINT`, `INPUT_JUMP`,
  `INPUT_ATTACK`, `INPUT_AIM` and the rest) while the driver presses the button and nothing else, watches which
  of them the game reports as down, and keeps the one that answered. A press held under 120 ms is a flick and
  is thrown away whole; a name has to answer for at least three frames; two names answering equally are a tie
  and LSW picks neither; and a control that is still down on the frame the button is released is dropped, because
  something that never lets go is not the button's. **Two presses that name the same control** are what makes it
  worth disabling anything, and until then the button is left alone. The ask is re-issued every frame the button
  is in hand rather than set once, because a disable lapses on its own - which is what makes "no button left
  logically held" structural instead of promised (§2). The pool is a guess at names, settled by observation; a
  wrong name costs one native call that returns false.
- **On a ViceHook with the per-key export, that is the whole of it**: one key, only on the frames its own
  button is down, and the rest of the keyboard and pad untouched. `blockGameKey` is looked up at run time,
  and where it answers, LSW never asks for the whole keyboard.
- **On 0.3.3, where it does not, a proved button is kept with the frame's whole-keyboard blank - and only on
  a frame the car is not being driven with.** While manual mode is on, a claimed key is in hand, nothing the
  car is driven with is (W A S D, space, shift, ctrl, the arrows, enter, escape) and no unproved button is
  being confused with a foot, LSW asks for the keyboard for that frame. A bound keyboard key gets the same
  treatment for the same reason. It is the narrowest thing 0.3.3 can do about "my binding fired and the game
  did something as well", and it is a fallback, not the design: the blank is the *whole keyboard* for one
  frame, so it is refused the moment a driving key is down, and a key LSW has proved belongs to the button in
  hand is the only driving key that does not refuse it.
- **The pedal is the worst case of that fallback, and the driver should know it.** On this layer the clutch's
  shoulder arrives as `Tab`, and `Tab` is not a driving key - but the layer drives the game's steering off
  `W A S D`, so a left stick pushed forward is `W` in hand, and a `W` in hand refuses the blank. So holding the
  clutch *while accelerating* can still bring the game's window up on 0.3.3, and it is the reason the pedal
  lived on the other shoulder for three batches. Two clean answers, neither of them LSW's alone: a ViceHook
  with `blockGameKey` (0.7.0 or newer) takes `Tab` per key on every frame the pedal is down, and
  `LB = none` in the layer's own `bindings.ini` - written while the game is closed - stops the game being
  handed the key at all, which leaves the pedal on LB with nothing to suppress. The bindings screen remains
  the third: the pedal can go back to RB, where the same limit applies to a different button.
- Because that group is all three at once, LSW asks for it only on the frames one of its own bound
  buttons is actually in the driver's hand, and stops the frame after. The cost is specific and worth
  knowing: with manual mode on, holding **A** for neutral means the game does not see A, so the
  handbrake does not answer for that press. Bind neutral to something outside the group to have both,
  and note the probe round that names the handbrake is deliberately never suppressed, so it can still
  see the press.
- All four lists - kept as buttons, kept as their key, kept by their own game action, still the game's - are
  named on the self-check screen and written to `ViceHook.log` when manual mode comes on and again whenever a
  button is proved or a pair is given back, which is where "my button does two things" is answered instead of
  being left to discover.
- Pad triggers are axes rather than buttons, and the analog clutch is built on that travel. A pad or
  a remapper that reports a trigger digitally gives a clutch that snaps in and out instead of
  slipping, which is one more reason the analog tier is earned per car rather than assumed.
- **The layer can take a control away. It cannot hand one over.** ViceHook 0.3.3 offers `blockGameInput`, and
  LSW's own pad mask sits on the game's SDL/XInput reads - both of which subtract. There is no documented
  export that writes a control *into* the game, so "hold the brake for me while I'm stopped and revving" is not
  something this build can do: it would mean forging an axis the driver's foot is not on, which is a stuck brake
  the moment the plugin dies, and the opposite of the rule that no button may be left logically held. The closest
  reliable alternative is the same lever the clutch screen already owns - keep the drivetrain apart, so the revs
  come up and the car does not move - which is what neutral now does from batch 29 and what a standstill launch
  hold would do in gear. That is not a brake, and the row should not be described as one.
- **Reverse runs into the same wall, and batch 38 measures it instead of arguing about it.** GTA VI's backwards
  motion comes from the brake pedal: `INPUT_VEH_MOVE_BACKWARD` sits in LSW's own brake candidate list
  (`src/lsw_nat.cpp:89-90`), which is why the driver's report is "I have to use the brake button, the game's
  reverse button, to make the car go backwards". Two rides on 2026-12-19 show LSW's reverse selection doing its
  job and the car still not moving - `reverse - asked 0, in 1 wanting 1, allowed 1..1` and then `asked for 0, in
  0 wanting 0, allowed 0..0, limiter 6, drive state 1 cut 0 clutch 1.00, rpm 924, throttle 1.00, grip 100%,
  pedal 0%, settled`: the box in reverse, the clutch up, LSW's own torque at its whole, the throttle down, and
  the car stationary at idle revs for the better part of a minute. A second car did the same, and there the only
  interval in which it moved at all was one with no throttle and no torque behind it - the brake. The ratio table
  was never the problem either: reverse already carries a negative ratio (`ratios 0:-2.85`), so the game holds
  the number it needs and is not spending it on the throttle. Nothing in this layer can supply the control that
  moves the car, so what ships is the sentence: when reverse is meshed, the clutch is up, the gas is down and the
  car has not moved for a second and a half, the plate reads `reverse - hold the brake to pull away` and the same
  line goes to `ViceHook.log` through the path a refusal uses, once per attempt. It is a statement about a
  control the driver has, not a claim about one LSW can press, and a car that does pull away in reverse never
  sees it.

## 10. What has not been tested

All ten test suites in [docs/testing.md](docs/testing.md) run against a stand-in game in a process
with no game in it. That proves the arithmetic, the state machines, the hook bytes, the ordering
and the refusals. It cannot prove:

- that `0x5199c60` is the gearbox update on any build other than 1.0.2.1;
- that drive state 4 is honoured on a shipped PC build, if one ever exists;
- that the torque gate survives a real update. LSW leaves it in the box after every update rather than
  only inside one - which is the fix for a pedal that frees nothing - and a host test can only prove
  that against builds assembled to behave each way. On the game's own update, the `gate kept /
  rewritten` pair is the first real reading of whether the flag is honoured across the interval or
  recomputed inside it, and it is the difference between a clutch that works and one that does not;
- what the two unnamed `SET_VEHICLE_ENGINE_ON` BOOLs do;
- whether `IS_PED_SITTING_IN_ANY_VEHICLE` is already true during the entry animation or only once the
  door is shut. LSW only ever uses it to *end* the belief that the driver is in the car, so a late true
  costs a fraction of a second of gauge and nothing else, and the 0.6 s gone limit absorbs an early
  false on the way out; neither direction can be seen from a host test;
- whether a motorcycle's gearbox obeys a gear order at all. LSW's index mapping now follows a box that
  puts its first gear at index 0, which is what a bike's does, and §13 covers what happens if the orders are
  ignored anyway; what it cannot cover from a host test is which of the two a given bike turns out to be;
- that the game's control-id groups match the ones the probe searched;
- how the overlay's font metrics look on a real 4K capture.

Those are the reason the advanced screen exists, the counters are surfaced, and the plugin
logs the evidence rather than only the conclusion.

## 11. A grind can be felt and seen. It cannot be heard

The 0.3.3 export table has 27 names, and not one of them plays a sound; the SDK's `natives.h` has no
audio call either - no `PLAY_SOUND`, no `PLAY_PED_AMBIENT`, nothing that takes a bank or a name. So
the clutchless shift LSW invents - the gear going in on the synchros - arrives with everything except
the thing a driver would notice first.

What it does have, all of it through mechanisms this build is known to answer for:

- the plate says GRINDING and fills a progress measure as the seconds go by;
- the box passes 45% of the torque while it argues, so the car squats and the revs hang instead of
  pulling;
- the gear is not in until `grind_seconds` (three by default) have gone, so a shift made on the
  clutch still beats one made without it.

That is the whole cost. A grind writes nothing to the engine: `SET_VEHICLE_ENGINE_HEALTH` is not
called from this path, and the mod's only use of it was the wear a grind used to charge, which the
driver asked for back out - a shift that quietly ate the engine over a lap of driving is a penalty
that reads as a bug. The health native stays read-only here, so the advanced screen can still show
what the car arrived with.

If a later layer exposes an audio call, the hook point is `cmd.grinding` in
[src/lsw_loop.cpp](src/lsw_loop.cpp), which already carries the same fraction the plate draws. Until
then, a grinding noise is not a feature LSW is missing so much as a sense the layer cannot reach.

## 12. A dump opens the drivetrain. It cannot add torque

The clutch dump is the one behaviour in this mod that the driver asks for by name: gas held, pedal to
the floor, foot off fast, wheels away. What LSW can actually do with the handles this layer gives it is
three things and no fourth - open the torque path, hold it open for `dump_hold` seconds while the engine
comes up on its own, and let the plates back together with the throttle still down. It cannot write a
torque value, an engine rev, or a wheel-slip request: the game computes engine torque itself (see §1),
so the revs that make the dump bite are the engine's, and the breakaway is the game's traction model
reacting to plates arriving closed with the crankshaft already above the wheels.

Three consequences worth stating out loud:

- **A dump is refused as a shift, not granted one.** Within `shift_patience` of a dumped release the
  gearbox is not asked to change: it is asserting full drive while doing so, and an order issued into
  that moment is what looked like "I touched the clutch and it suddenly went". A dump and a shift in the
  same beat is not a drivetrain, it is a coin flip.
- **It is timed on the pedal, not on travel.** Detection reads the raw demand - floor, then fully off
  inside `dump_window` - so a foot easing off over half a second is a normal engagement and a button
  released fast is a dump. One press is one dump: lifting twice inside the window cannot stack two holds.
- **The wheels only break away if the car's own grip model allows it.** On a vehicle with traction
  control doing its job the result is a hard shove rather than smoke. That is the game's number, not a
  setting LSW can override, which is why `dump_hold` is exposed on the clutch screen instead of the
  behaviour being tuned to one car and shipped as though it fitted all of them.

`cmd.dumping` in [src/lsw_loop.cpp](src/lsw_loop.cpp) is the hook point if a later layer can inject
torque or play a launch sound: the gauge, the heartbeat and the log all already carry the state.


## 13. A gearbox that ignores orders is handed back

LSW drives a transmission by writing four integers into it: the gear it wants, the range it is allowed in,
the clutch float, and the torque gate. On the cars in the session logs so far, the box *appears* to follow -
batch 25 is the story of what that appearance was worth, and the section below now says what a box actually
answers. Nothing in this layer can promise that about every vehicle in the game, and a motorcycle is the case
where it might not:
its box has no reverse, puts its first gear at index 0, and is shifted by the game's own bike logic on a
sequential path that a `wanted` write may not be part of at all. If that is so, no amount of holding will
make the box change gear - and holding is not harmless. A range pinned around an order that will never be
filled is a box the game is not allowed to be in, and a driver left with a vehicle that responds to nothing
but a dumped clutch. That was the report this section exists for.

So the model times the disagreement. A gear written with the clutch up and the pedal off the floor, and the
box still standing somewhere else `shift_patience` seconds after it stopped claiming the change was in
progress, is a box that has stopped answering rather than one that is slow. It is not given up on at that
moment, because a gearbox does not change gear because a plugin asked it to - it changes gear because
something started the change - and there are three fields beside the range that say so:

- **`F_LIMIT_GEAR` (`0xe0`), opened to the top of the pin and never closed below what the box had.** The game's
  own answer to "how high may this box be at this speed". A box pinned to 0..1 whose limiter still says 0 can be
  told second gear and never be allowed into it, so LSW raises it - and that is the only direction the write goes.
  It used to be written as the pin's top, full stop, which on a car is a clamp: a box that believed it may reach
  sixth was told every frame that it may not, and a pin that opens one gear at a time held the whole vehicle one
  gear above wherever the pin happened to start. Opening is a question the box can answer; narrowing is LSW
  overruling a game-side safety every update on no evidence that it needs to.
- **`F_SHIFT_TIMER` (`0x70`), started.** A countdown, applied once per timer/target phase. Ordinary held
  updates preserve its progress; only releasing the hold restores the original timer. Repeated physics
  updates or republished orders cannot keep restarting the same kick. Batch 23 restored the ride-start
  timer at every entry and could prevent completion; batch 24 removes that reset.
- **`F_SHIFT_TIMER`, ended**, for a countdown the box stalled halfway through instead of one it never began.
- **`F_CLUTCH_TARGET` (`0x60`), pressed**, alongside the first two, for a box that meshes on the clutch it was
  *told* to press rather than the one it has. Deliberately not the same field as `F_CLUTCH_NOW`, which is what
  the analog tier carries the grip in: pressing this asks the box's own logic to open without taking anything
  off the wheels, so the gauge keeps telling the truth about the drivetrain while the question is down.

Each is given one `shift_patience` to be answered in, in that order. The one a box answers is remembered for
that vehicle and asked first from then on, because a gearbox that needs asking does not stop needing it after
one shift; the log says which one, once per vehicle. Since batch 13 that memory survives the ride it was found on:
the rung is written into the vehicle's own profile as `ask = N` the frame the box answers, and re-applied once per
car before the first order of a later ride goes out, so the first change of a session is taken on an answer rather
than after two patiences of asking. See `docs/gearbox-notes.md`, and the same limitation applies: which rung a real
transmission answers is inferred from the box moving, never read out of the game.

Remembering the order they are asked in only helps the next shift if the answer is not left waiting for the
question, so from the shift after the one that answered, that rung's writes go out *with the order*: the
countdown is started in the first frames of the change and, on a rung that carries one, the press is held for
exactly as long as the box is short of the gear it was sent to. This path is deliberately not gated on the
box's own claim that a change is already running. A box that says it is shifting and then sits there for a
patience is the box the ladder exists for, and waiting that out before asking costs two patiences on every
change. Because the shift is being asked for the way the box takes it, the plate is not told anything is wrong
at all on this path, and the `gearbox unblocked` log line names the rung. Getting out of the saddle, or
switching manual mode off, drops the arrangement along with the verdict, so the next gearbox is asked from its
first question again.

What is written while a question is *down* used to read `shift stuck`, and a ride on a real motorcycle is the
reason it does not any more. The box lagged behind the order for seconds at a time - `shift stuck - asked 1, in 0
wanting 1`, then `asked 2, in 0 wanting 2`, `asked 3, in 0 wanting 3` - and by the end of the same ride it was
standing in index 5, which is to say it had gone all the way up. Nothing in that log said a rung had unblocked
anything: the line that would have said so, `this gearbox takes the gear it is sent once`, was never written. So
the plate had been calling a slow gearbox a broken one for the whole ride, which is a wrong report about LSW's own
behaviour rather than about the transmission. The note now reads `asking the gearbox`, which is what is happening,
and `gearbox not answering` stays reserved for the one case where there is nothing left to ask.

**Batch 21: an unanswered shift no longer hands manual mode back to automatic.** When none of the four
questions is answered:

- the failed request is cancelled and the actual engaged gear becomes the held selection;
- `low`, `high` and `wanted` close to that actual index, including reverse or an index above the configured
  gear-selection limit; LSW never fabricates a mesh by writing `engaged`;
- the timer experiments, clutch press and forced torque gate stop, but the held gear range remains;
- the game's identified shift controls remain suppressed while manual mode and interception are on;
- the plate reads `gearbox not answering - holding gear`, and one log line records the held gear and map.

Nothing retries on a timer. **The next gear press** clears the verdict and retries from the held actual gear;
neutral also clears it and opens the drivetrain without switching manual mode off. Turning manual mode off,
leaving the vehicle or stopping the plugin still restores the game's own limits and controls. The successful
`gearbox unblocked` path and saved rung are unchanged.

This requires the trustworthy gearbox already being driven. A gearbox that has never been identified, becomes
unreadable or genuinely disappears is a separate limitation: LSW cannot safely hold unidentified memory, and
§13b's loss-of-aim rules still apply. Retaining manual mode through an acknowledgement failure does not prove
that every game gearbox honours the held limits.

The verdict is about one order going unanswered inside one patience ladder, so the press path clears it and
the questions restart from the first rung. This is not a theory - one live session gave a box up at 13:20:46 and the
same box took the same gear 58 s later, the moment the switch was thrown, which is the report `it says gearbox not
answering then goes gearbox unlocked and works great after that`. Clearing the verdict is one field and one only.
The five the switch-off path clears are not: `askSlot_` and `orderAge_` are already written by the ladder on its way
out, and `standing_`/`prefer_` are the rung this box answered with - throwing those away would discard the one thing
the profile learned about it, and the standing rung is the fast route back. Getting out of the saddle still clears
everything. What this does *not* promise is that the box answers the second time; it promises the driver does not
have to find the switch to try.

**Batch 25: the question a box actually answers is a window closed for one update.** The report that led here
was `everytime it would say unlocked it would work great and then it would ask gearbox and not work the rest of
the time`, and the log under it said the ladder had been spending its questions on a box that was never going to
answer them that way. On the car being watched, no *held* order meshed a gear: the range pinned across a change
and the `wanted` left pointing at it were recorded and then overridden, and the shifts that looked like following
were the game's own automatic controller passing through a window LSW had merely left wide enough. The moment the
driver asked for a gear the game had not picked for itself, the box kept its place, the plate counted rungs, and
the ride ended in a handback - which is every clause of that report.

What the box does answer, taken from a playtested reference transmission mod rather than guessed, is the
reference's question: write `F_LOWEST` and `F_HIGHEST` to the gear asked for for *one* update, and hand the box its
own limits back on the return. The game clamps `wanted` into the range at the end of its own update, so a
one-frame closure is a squeeze the box cannot route around, and its own shift machinery - countdown, clutch,
torque cut - then takes the car there. LSW never writes the meshed gear; the game arrives at it. The closure is
transient deliberately: a *standing* one is a box the game is not allowed to leave, which is this section's
original hazard in its most literal form. The closed ask goes out first, before the ladder, and the ladder is what
a box that ignores even this question is put through.

Handing the box back at the end of a hold took a discipline of its own, because a closed question leaves its own
`wanted` sitting in the box between updates even on the frames where the game never took it. The number LSW hands
back as `wanted` now is the *meshed* gear - `F_ENGAGED`, the one field LSW has never written - tracked from the box
on every held frame, not the number the last order pointed at. Before that rule, switching manual mode off after a
shift restored the box's own field to wherever an ask had aimed it, which is a ghost shift the driver never asked
for in whichever direction the question went; the host rig caught it as a release that moved the car one gear away
from where it was standing.

What remains unproven is the same thing this section has always ended on: that every live box answers this question
the way the reference one does. A host gearbox now models the other personality - records through an open window,
meshes only under a closed one - and the ask is proven against it end to end, deletion included; but on a real car
the confirmation is a drive where the shifts keep arriving with no `asking the gearbox` between them, and that
drive is what batch 25 is waiting for.

**Batch 26: an ask that works has to keep its hands off the shift it started.** The drive happened, and it got
further than any order before it - `asked 1, in 0 wanting 1, allowed 1..1` followed by `in 0 wanting 1, mid-shift`
for four seconds at a time. The closed window was answered: the game clamped its own `wanted` and started its own
countdown. What never happened was the countdown running out, and the reason was ours. A shift on this box is
driven from its own torque-path fields - drive state 3, then 4, with the clutch float ramping between them - and a
held order hands the box back its saved gate at every entry and re-asserts the order's gate at every return. Across
an outstanding ask that is the same shift beginning again each frame: mid-shift forever, which is the driver's
`doesnt respond when asked and holds the previous gear`. So the ask writes limits and nothing else while the box is
shifting - the gear number stays the clamp's to write and the torque path the game's to cut - and the two rungs that
ride along (the countdown kick, the pedal's press) are the ones a box needs precisely when it has not started a
countdown of its own. The switch-off handback, the ghost-shift rule above, and every restore on a plain pin are
unchanged; what changed is that an ask frame no longer counts as a write to undo. A host gearbox now models this
seventh habit, and rig U fails ten checks the moment the stomping is put back. Still unproven, and still only a
drive can prove it: that a real box finishes the countdown it starts once it is left alone.

**And a shift made with the pedal held is not the shift that quiet ask serves.** The ask only goes out while the model
still has a clutch in it - `torque_ >= 1 - clutchNeeded`, about half the pedal's travel - so a driver who holds the
pedal down gets the plain held order instead, which is the shape batch 25 watched a live box refuse. Part of the
`hold in the clutch for to long` report lives here, and it was not worth untying blind: an ask frame writes two limits
and nothing else, so making the ask run pedal-down also stops LSW's own clutch, stall and torque-cut work from reaching
the box, which costs seventeen loop checks and three sim ones. Halving the threshold instead cuts the other way - a
shallower standstill acceptance and a narrower asking window. Both were tried, both were reverted, and the numbers were
left where they were; the decision is which path should own a shift made with the foot down, and it waits on the drive
above so that drive changes one thing.

Every one of those three writes is put back before LSW lets go of a box: they are saved with the range, the
gate and the clutch in `gbx::Saved`, restored when an order is released and again when a held pin is dropped or
the plugin is stopped. A clutch target left at nought in a box LSW has walked away from is a transmission the
game goes on being told is disengaged, which is a control stuck in the gearbox rather than in a menu.

A box that is *being held* never sees its own numbers back - that is what the pin is for - so the press has to
end on its own terms instead. The frame an order stops asking for it, `F_CLUTCH_TARGET` alone is written back to
what the box had when the pin went on, through a writer narrow enough that it cannot touch the limits, and the
gear range stays pinned. The log counts both halves of it (`clutch pressed N / lifted M`) because a press with no
release behind it is the one failure this mod is not permitted, and two counters that drift apart make it visible
in a session instead of in a repair. Switching boxes drops the memory of the press rather than lifting it: what
was held in the last transmission is not a number belonging to this one.

This field also carries the driver's pedal now, and that is the difference between LSW modelling a clutch and the
game being told there is one. The sim has always known what the foot was doing - `F_CLUTCH_TARGET` did not: the
press belonged to the four questions alone, so a ride with the pedal on the floor and a box that had never been
asked left the field exactly where the game put it, which is a transmission asked to change while it believes its
own clutch is engaged. Two reports said the same thing from opposite ends - `clutch pressed 0 / lifted 0` across
thousands of updates, and `as soon as the gearbox unblocked itself everything started working really good` for the
rare shift that did get a question down. So a pedal past its bite point sets the press for that frame, and the same
mechanism that ends a question ends it: the frame the order stops asking, the box's own number is written back, the
verdict that a box does not take LSW's writes stops them entirely, and `gbx::putClutch` still restores the target
after an update that overwrote it. What is unproven is the benefit - that a real box meshes sooner with its own
clutch field open is inferred from the same evidence as the ladder, and `clutch pressed N / lifted M` moving
together with the driver's foot is what a session can check it against.

The limiter is the one field a held box does *not* get back every frame, and that is a regression this section had
to earn. `it does work on other cars just takes a second but the gearbox change worked for a second and now it
doesnt`, on a build where the range and the gate were both being honoured (`limits kept 28391 / moved by the game 5`),
pointed at the only write in the pin whose effect depends on the vehicle's class: a car's own ceiling sits above the
gear being pinned, and the pin was writing its top over it every update. Whatever the game does with that field, a
mod that clamps it once per update is overruling a game-side figure on no evidence that it needs to, and a pin that
opens one gear at a time is a ceiling that follows the pin rather than the speed. So `gbx::putClutch`, which is what
a hold writes at the end of every update, leaves `F_LIMIT_GEAR` alone: the game is free to raise its own ceiling as
the vehicle speeds up, LSW's one widening survives for as long as the pin needs it, and the box's number comes back
from `releaseHold` when the pin ends, with the limits, the gate and the clutch. Both directions are host-proven on a
held box, and the give-up line prints them (`limiter 4, the game's own 1` says the ceiling was raised; equal numbers
say it was left where the game had it).

What this does *not* explain is in the same log, and it is the fault that is still open. The car that refused to
mesh second (`map 1..8 of 10, reverse 0, box says first 1, asked 2, it is in 1 wanting 2, held 1..2`) had its limiter
written to 2 at the time, which is the gear it was being asked for - so the clamp cannot be what stopped that change.
A different car of the same build took 0 → 1 → 2 → 3 within a tenth of a second of the countdown question each time,
and the box that failed took the same gear three and a half seconds after the mode was switched back on, without any
rung being credited. What the two had in common is the verdict rather than the mechanism: one unanswered order spends
four questions and ends with the box handed to the game. It used to stay handed over until the driver toggled the
switch, which is what a driver feels as "it worked for a second and now it doesn't". That stickiness has since been
narrowed to the length of one order - the next gear press asks again, as documented above - but the underlying gap is
unchanged: nothing in this build knows *why* a box refuses, only that it refused four times.

What is **not** claimed here: that every one of these writes has been seen to unblock a real gearbox. The fields and
their offsets are documented and the writes are proven to land, to be given back, and to be asked in the right
order - but which one a vehicle's box actually reads, if any, is a question only a session can answer, and the
log lines above are what will answer it.

What a session on the motorcycle has since shown is narrower, and it is worth having down exactly. From the log a
ride left behind:

- Batch 8's first-gear fix landed: `manual on - asked 0, in 0 wanting 0`, allowed `0..0`, and a plate reading `1`.
- The upshifts lagged the order rather than refusing it: `in 0 wanting 1`, then `wanting 2`, then `wanting 3`, each
  with a note on it, and `limits kept 2736 / moved by the game 0` throughout - the box never moved LSW's pin, and
  later in the same ride it was reported `in 5`, so the gears did arrive.
- **No rung was ever credited with one.** The line `this gearbox takes the gear it is sent once ...` was not written
  anywhere in that session, which means the standing arrangement described above has been proven in the stand-in
  world and never yet on a transmission. It may be a path this bike never takes.
- The failure that *is* reproducible is a downshift: `shift stuck - asked 3, in 5 wanting 3, allowed 3..5`, then
  `asked 0, in 5 wanting 0`, then `gearbox not answering` with all four questions spent and the box left standing in
  index 5. The range was opened down to the gear being asked for and the box stayed where it was. That is the next
  fault this section has no answer for, and a box that will come down is the difference between a mod that shifts and
  one that only ratchets upwards.
- The wake-up complaint from an earlier ride is still open and worse than reported: `this is my gearbox: 0x... -
  148.5 s after getting in, 0 candidates, 72644 sightings (0 too late to read)`. Zero candidates on that vehicle is
  the shape of it - the box was found by sighting its writes rather than by reading a list, so there is nothing to
  aim at until the sightings arrive.

Two of the three writes were reasoned about from a log that has since been overwritten by the next launch, and this
section says so rather than implying otherwise: the claim that the game rewrites `F_LIMIT_GEAR` back on the way out
of an update is not supported by anything still on disk. What the session that followed does hold is a car that answered
the countdown rung three shifts running (`gearbox unblocked - asked 1, in 1 wanting 1`, then 2, then 3) with the verdict
line naming the rung once: `this gearbox takes the gear it is sent once it was started a shift countdown it had never
begun - asked 1, now in 1, held 0..1, limiter 1`. That is the first time this build credited a question with a real
gear - and, on the limiter's side, a number equal to the pin rather than one the game had worked out for itself. `info.endLimit` is now on the heartbeat, the unblock line and the give-up line, and the entry reading is
on the last two, so the next session says which of those was LSW's own write and which was the game's. It is
deliberately not re-asserted from the return all the same: overriding a game-side safety once per update is a change
no evidence this project holds has asked for.

Still unproven, then: whether a motorcycle's box ignores orders at all when nothing is asked of it. The habits the
host tests stand in - `makeUpdateFn(..., ignoresGear)` for a box that cannot be moved, `(..., needsKick)` for one that
only meshes while a countdown is running, `(..., needsPress)` for one that only meshes with its own clutch field pressed
in - are shapes the mod has to survive, not shapes anybody has read out of the game. If a vehicle turns out to shift on
LSW's plain orders and merely takes its time, none of the ladder fires on it, the plate stays quiet, and §10's motorcycle
question closes.

## 13b. A box that stops answering is not a car that stopped existing

Three reports, one after another, from the same motorcycle: `it just sits there until i drive for like 30 secs`,
`sometimes it gets stuck on asking gearbox and the bike stalls down`, and - with a screenshot of the gauge showing a
dash where the gear goes, an rpm bar and the word `MANUAL` - `i have no manual mode now it says it for a second then
doesnt say anything but stuff like this`. The last one named the batch that caused it, and it was right: two of the
three mechanisms below were introduced while making batch 13's pedal reach the box.

Both halves of the complaint are in the reading layer rather than the game, and both are now bounded rather than
removed, which is what this section is for.

**A change LSW asked for was being counted as a change the box was running.** `snap.shifting` used to be derived from
the box's gear pair - `F_ENGAGED != F_WANTED` - and that pair is LSW's own writing: an order goes into the box on the
way through an update and is restored on the way out, so between updates it disagrees for exactly as long as the box
ignores it. The model therefore spent a whole `shift_patience` disbelieving a countdown that had never begun, on
every change, and two of them after a gap. The field is now read where the game puts it - `F_SHIFT_TIMER` after the
update, and only a number the frame's own order did not write - which in the rig takes a ride's first change from
**182 frames to 106** against a patience of 89, and the first change after a lapse from **179 to 13**. The limit that
remains is the one §13 has always had: whether a box is between gears is inferred from a number in its struct, and no
API says so. A build that leaves a countdown standing without meshing anything is believed for one patience and then
disbelieved, which is the right shape of wrong but is still a guess.

**Silence in the gearbox was reported as the driver getting out.** The frame an aimed box had gone quiet used to be a
full reset - sim, finder, scene, profile key, the gear on the plate - and the search
began again from no candidates. On one live motorcycle that fired eight times inside forty-one seconds, which is the
dash in the screenshot, the `asking the gearbox` that would not clear, and the stall that follows a bike whose
drivetrain LSW had stopped modelling while the driver was still riding it. Now the seat decides: `GET_DRIVER_OF_VEHICLE`
still names the player's ped, so the aim is dropped, the car is kept, and for `kLapseWait` (3 s) nothing is written to
the box at all - the game drives its own transmission through the gap, so no control is left held by a plugin that
cannot see it (§2). If the pointer comes back onto the ring, the aim goes straight back to it without asking the
finder, and the ride resumes with the gear it was showing. Past three seconds the car is treated as gone and the old
full reset happens, because a vehicle that is unloaded genuinely does need everything learned from it dropped.

Batch 15 moved the *clocks* those seconds are kept on, because two of them were not measuring time. `kGonePolls = 4`
was four script polls, and a poll is this fiber's beat - 28 to 31 a second - so a box that missed a frame or two of
updates was dead inside ~0.13 s, less than the drift between the fiber and the physics step; the field log has a
motorcycle's gearbox chosen 161.7 s after the driver got in and given up on 1.3 s later. The limits are seconds now
(`kGoneSeconds = 0.6f`, `kWreckSeconds = 0.4f`), and the log lines with them: `no answer for %.1f s`, `quiet for
%.1f s`. The other clock was the finder's: `prune()` ran only on frames that had sightings, so on a quiet road the
candidate ages never advanced, a silent box stayed fresh, and the loop re-aimed at it, dropped it and re-aimed at it
for the rest of the ride - which is the plate that "froze no matter what i do". Pruning is unconditional now, and the
box this ride has been driving is exempt from being forgotten while the driver is in the car (`finder_.keep(rideBox_)`)
so that a hitch costs the aim and not the 160 seconds it took to prove the pedal.

What is still not solved, and is the honest remainder of this limitation:

- **the wait has a number, not a reason.** `kGoneSeconds = 0.6f` and `kLapseWait = 3.0f` are chosen intervals, tuned
  against the rig and the session logs. A box silent for longer than three seconds while its driver is still sitting in
  it is treated as a different vehicle, and the plate goes back to being searched for. The line to look for is
  `LSW: the box went quiet - 0x..., no answer for N.N s, still in the seat. Keeping the car, dropping the aim. N
  times this ride`, and its partner `LSW: back on the box this ride was driving - 0x..., quiet for N.N s.` A ride whose
  log is all of the first line and none of the second is a box that is not coming back, and N tells the player how
  often it happened.
- **a ride that is given up on can be handed to somebody else's car.** After the three-second wait, if the street has
  other boxes being simulated and one of them correlates with the driver's pedal, that is what the search picks - and
  the correlation passed in the rig for the simplest bad reason: both boxes were being fed a similar throttle at the
  same moment. LSW then pins a stranger's transmission and never comes back to the player's. Nothing in batch 15
  changes *who* may be aimed at, only how long a box takes to be given up on. Until that is fixed, a `this is my
  gearbox` line naming a pointer different from the one in the earlier `the box went quiet` line, while the driver never
  left the seat, is this limitation and not a new one.
- **a lapse costs the shift, not the car.** Through the gap the game owns the gearbox, so whatever gear the box was
  talked into there is the gear LSW resumes at: on coming back, the plate's number becomes the box's `F_ENGAGED`
  rather than the one the driver had asked for. A driver who expected third across a lapse may be handed second, and
  that is deliberate - resuming at a remembered gear is how a ride starts by ordering a car into a gear it is not in,
  which is a shift that never happens.
- **the seat is only as good as the build.** On a build where the driver query is missing or unproven,
  `Scene::driving()` follows the box, so a lapse is indistinguishable from getting out and the old reset stays. That
  is §4's limitation applying here, and the rig has to build it on purpose: batch 14's tests do it by handing the
  native layer an ops table with no driver function, which is the only way to see what the fallback really costs.
- **Historical batch-14/15 popup limitation; batch 20 supersedes it for the measured SDL/XInput LB path (§9).** `and stuff still comes up when the stuff is supposed to be blocked` is §5 and
  §9's documented limit on ViceHook 0.3.3 - a pad button LSW takes over can still open the game's own menus - and the
  remedy is unchanged: `LB = none` in `F:\Gta VI\GTA VI\bindings.ini`, written while the game is closed, so the
  pedal's key stops reaching the game at all. Batch 14 touched no input at all; batch 15 changed only *when* the
  manual-mode toggle fires (§9), which moves the mode, not the blocking.

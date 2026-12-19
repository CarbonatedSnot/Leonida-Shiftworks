# Leonida ShiftWorks

Take Control. Shift Your Way.

A manual transmission and clutch conversion for GTA 6, driven from inside the game's own
gearbox update: real gear selection, a real slip clutch, stalling, rev matching, per-vehicle
gearboxes, remappable pad and keyboard controls, and a gauge that says what it has actually
proven rather than what it hoped for.

The reverse engineering this mod stands on is Manual-6's (and VIctory's before it); the game-facing
offsets in [src/lsw_game.h](src/lsw_game.h) come from that work and are credited there. LSW's own
sources are **MIT** - see [LICENSE](LICENSE), copyright carbonatedsnot. Two third-party notices stay
attached: the native identifiers in [SDK/inc/natives.h](SDK/inc/natives.h) are a CC BY 4.0 derivative
of the GTA VI NativeDB from ScriptHook VI, and `SDK/lib/ViceHook.lib` is the loader's own artifact
under whatever terms the ViceHook project ships it on.

---

## What this is running on

LSW runs under ViceHook for script-thread work and an inline hook for the gearbox. Everything
LSW claims to know about the game is either taken from the Manual-6 project's reverse
engineering, or proven at run time by the mod itself - and the difference between those two is
stated out loud in the overlay, the log file and [LIMITATIONS.md](LIMITATIONS.md).

The consequence worth understanding before reading further: **the game exposes no transmission,
clutch or RPM native at all.** There is nothing to call that says "put it in third". The only
door into the gearbox is the update function the physics step calls for every simulated vehicle,
and LSW works from inside it. That single fact shapes the whole design.

---

## Build

Requires Visual Studio 2022 (MSVC) and the ViceHook SDK in `SDK/`.

```
tools\build.cmd            ->  build\ShiftWorks.asi
tools\build-tests.cmd all  ->  build\test_*.exe   (host unit tests, no game needed)
```

`build.cmd` compiles with `/MT`, so the `.asi` carries no CRT dependency, and
`-DLSW_WITH_VH` is what switches the real natives on. Everything except
[src/lsw_plugin.cpp](src/lsw_plugin.cpp) builds and runs without the game or the SDK, which is
how all nine test suites are able to exercise the hook, the bridge and the input layer at all.

## Install

1. Drop `build\ShiftWorks.asi` into ViceHook's `plugins` folder.
2. Start the game. LSW waits 1.5 s, installs the hook, and logs to ViceHook's log file.
3. Open the screens: **View** on a pad, **F6** on the keyboard.
4. Get in a car, switch manual mode on: **L3** (press the left stick in - the horn) on a pad,
   **M** on the keyboard. The mode flips **as the button goes in**, so hold it as long as you like;
   holding it past half a second gives the button back to the game, which means it honks as well -
   the horn is not lost, and a hold past the window changes the mode once, not twice.
5. Settings are written to `<ViceHook log folder>\LeonidaShiftWorks.ini`, autosaved two seconds
   after anything changes and again on unload.

If the running build is not the one the offsets came from, `install()` refuses, says why on the
dashboard and in the log, and the game is left exactly as it was found.

---

## Default controls

The pad layout is the one the specification asked for, pedal on **LB** and all. It spent three batches on
**RB** because **LB** brings a game menu up with it and there was no lever to stop that; there is one now -
the key a bound button turns into is taken for the frames its button is in LSW's hand - so the pedal sits
where a left hand expects it. On the ViceHook this ships against that lever is per-frame, not per-key, so
see [LIMITATIONS.md](LIMITATIONS.md) §9 before deciding LB is settled: every line is rebindable from the
bindings screens, and nothing below needs a keyboard.

| Action | Xbox pad | Keyboard |
| --- | --- | --- |
| Manual mode (toggle) | L3 | M |
| Clutch (hold) | LB | Left Ctrl |
| Shift up | B | Page Up |
| Shift down | X | Page Down |
| Neutral | A (tap) | Home |
| Reverse | RB + X | Delete |
| Throttle | RT | T |
| Brake | LT | G |
| Gear 1-8 | - | 1-8 |
| Restart after a stall | D-pad up | R |
| Open screens | View | F6 |
| Hide/show the gauge | - | F8 |

**B** pulls the next gear up and **X** drops it back - the two face buttons a right thumb is already
resting on. Reverse needs the shoulder held into X, so a box cannot find reverse on the button a
driver uses to pull away; it is the right shoulder, the one the pedal left when it came home. The screens
change with that same shoulder held into left or right, which is why the pedal is not on it.

Steering, throttle and braking stay the game's own on a pad: LSW takes over the gears and the
clutch, not the footwell. On the keyboard, where the game's pedals would fight the mod's, T and G
drive the model's own throttle and brake.

D-pad up is the starter, which is why the d-pad's other directions stay with the menu, and why
**A** does double duty: it is LSW's neutral, and it is the game's handbrake that LSW needs in
order to prove the handbrake control id. The bindings screen says so rather than hiding it.

Of all of that, the buttons this layer can take away *as buttons* are the d-pad, **A** and **B**: it
offers exactly those three, as one group, and per-key blocking needs a newer layer than the one this was
run on. The other buttons are not simply left to the game, though. Two routes reach them, and which one
works depends on the build.

The first is **keyboard**. This layer forwards a pad button to the game as a key, which is how a
controller drives a console image at all, and a key is something a plugin can keep one at a time. So LSW
learns by watching which key follows which press that **LB** arrives as `Tab`, and takes that key on the
frames you hold the button: two agreeing presses make a pair, a key that turns up with its button
released undoes it, and a button the layer sends as a mouse button, a pad action, or not at all is named
out loud - `no key follows lb: ... so there is no key for LSW to take and the button keeps reaching the
game`. On one live session three bound buttons reached that verdict (**lb**, **l3** and **x**), each only
after a learning window had opened and closed with no key found, so the alone guard was satisfied and the
gap sits upstream of LSW. Both VODKA settings that could have closed it were tested on that build and
neither does - see [LIMITATIONS.md](LIMITATIONS.md) §5 - and the game's own `bindings.ini` says `LB = Tab`
while the layer still sends no key for it, so editing that file is not the lever either.

The second route is **the game's own action behind the button**, and it is the one that reaches a button
the layer sends nothing for. LSW watches which control id lights up when you press that button and nothing
else, then asks the game to ignore it for the frames you hold the button - `PAD::DISABLE_CONTROL_ACTION`,
re-issued every frame rather than set once, which is why nothing can be left logically held. The rules are
the same as the key's, deliberately: the button has to be pressed **alone**, held long enough to be a press
rather than a flick, and **twice**, with both presses agreeing on the same control. A tie between two
names is not believed, a control that never lets go is not believed, and until a button is proved nothing
is disabled at all - which is what keeps a wrong guess from taking your handbrake.

Nothing is guessed from the layer's own bindings file, because a wrong guess takes the handbrake. Until a
button is proved - and on the layer this ships on, where no per-key export exists - the fallback is the
frame's whole-keyboard blank, asked for only when a claimed key is in hand and no key the car is driven
with is. That last clause is the honest limit on the pedal: the layer drives the game's steering off
`W A S D`, so a stick pushed forward is a driving key in hand, and LSW will not blank the keyboard under it
to take `Tab`. Left stick, right stick, **LT** and **RT** are never in any of it: LSW reads their travel
for the clutch and writes nothing to them. The self-check screen lists the four groups - kept as buttons,
kept as their key, kept by their own game action, still the game's - and the log says it when manual mode
comes on and whenever a button is proved. One cost is worth naming before it is discovered: proved
control ids are **not** written to the settings file, so each claimed button needs its two solo presses
again after a restart. [LIMITATIONS.md](LIMITATIONS.md) §9 has the detail, and
[docs/testing.md](docs/testing.md) items 22 and 26 are the presses that show it working.

---

## What it does

**Manual mode.** One switch, hold-or-toggle configurable. In toggle form it answers the *press*: the mode
flips as the button goes in, not when the finger leaves, because a stick click held for three quarters of a
second is the normal way to press one and a latch that waits for a fast release leaves a driver pressing a
button that appears dead. The window on that binding keeps its other job - past it the control goes back to
the game, so leaning on the switch still honks - and the plate is the witness: `MANUAL` is up on the frame the
mode changed. While it is on, the game's own shifting
is held back; when it goes off - by the button, by a screen, by getting out of the car, by the
vehicle being destroyed, by unloading the plugin - every control is released, the pinned gear
limits are withdrawn and the car is the game's again. [src/lsw_loop.cpp](src/lsw_loop.cpp) owns
that promise and nothing else does, so there is one place where "give the car back" happens.

**Gears.** Sequential up/down, direct selection of 1st through 8th, neutral and reverse, per-vehicle
gear counts taken from the box itself, configurable shift delay, invalid requests refused with the
reason on the gauge. Down, the ladder runs the way an H-pattern does: **first, then neutral, then
reverse**. A tap down at the bottom is not a spent tap any more - it takes the box out of gear, and
one more reaches reverse. Reverse is a dog gear, so it only goes in with the car stopped and says
`stop first` while it is still rolling forward; a box forced into it at speed is a box that does not
survive the attempt. Up out of neutral gives back the gear the box was pinned in rather than stepping
to the next one, which is why pulling away from a light after coasting in N cannot launch you in
second. Both detents are switchable: with *allow neutral* off the ladder stops at first, with *allow
reverse* off it stops at neutral. **Stopped, the
pedal has to be held in**: at a standstill there is nothing for the synchros to match against, so a
shift asked for with the clutch untouched is refused - whatever the clutchless and assist settings
say - and the gauge says why. The tap is spent, so ask again once the foot is on the pedal.
And a pedal that is down while a change is running is now a clutch the *box* is told about, not only one the gauge
draws: past the bite point during a shift LSW writes the game's own clutch target for that frame and hands the
number back the frame the change is over, because a game that does not run LSW's model has to be told the foot is
on the pedal before it will let the gear in.
Neutral is now a drivetrain that is actually apart, not only one LSW declines to drive: on top of cutting the
torque it opens the game's own commanded clutch and stops offering the gear below first, because a car left in
first with its clutch closed is a stopped car in N that creeps - and a window still reaching reverse is one the
game's brake detent can walk backwards. Reverse, the one gear that needs the pedal down to go in at all, is now
asked of the box the way every other change is. It used to be shut out of that by the two conditions of the ask
(a gear at or above first, the clutch out), so a reverse tap went out as an order a live box was already known to
ignore and the plate simply held the gear it was in.
**And reverse still wants the brake.** The gear goes in - the box arrives at it and the range closes on it - but
GTA VI's backwards motion comes from the brake pedal rather than the throttle: `INPUT_VEH_MOVE_BACKWARD` is one of
the controls LSW's own brake list is built from, and two live rides left the car in reverse with the clutch up and
the gas down for the better part of a minute without moving, the only interval either car moved being one with no
throttle in it at all. ViceHook 0.3.3 has no export that writes a control *into* the game, so LSW cannot press the
brake for you and will not forge an axis your foot is not on - that would be a stuck brake the moment the plugin
dies. What it does instead is say so: once reverse is meshed, the clutch is up, the gas is down and the car has not
moved for a second and a half, the plate reads `reverse - hold the brake to pull away` and the same line goes to
`ViceHook.log`, once per attempt. A car that does pull away in reverse never sees it.
While a shift is actually in progress the allowed range spans the gear the box is *in* as well as the
one it was sent to, and closes behind it as it arrives; pinning both ends on the commanded gear is what
made a box that had not finished the change sit in a state it cannot drive from, which is second gear
bogging down and no later tap being answered. And a box that goes on reporting mid-shift past
*how long a shift is believed* (`shift_patience`, 1.5 s by default) stops being believed: the queued tap
is carried out, calibration and the stall tests resume, and one gearbox that hangs cannot veto every
shift for the rest of the session. A box that goes on refusing to *be* where it was sent - not slow, but
unanswered - is not held any longer either: its limits, its clutch and the game's own shifter all go back to
the game, the plate shows the gear the box reports instead of the one LSW asked for, and it reads
`gearbox not answering`. That verdict is about *one order* going unanswered, not about the gearbox, so it does not
outlive the order: the driver's next gear press is the same question asked a second time, and it brings the questions
back from the first rung without the switch having to be thrown again. Throwing the switch still works and still
starts the box from scratch; pressing a gear is simply no longer a dead end. Before it lets go, a box that will not mesh is asked
what is holding it - its own gear limiter opened when it sits *under* the range it is pinned to and never closed
below the ceiling the game worked out, a shift countdown started,
a stalled one ended, and both again with its clutch pressed in the game's own field - one question at a time, and
while it is being asked the plate says `asking the gearbox` rather than calling the shift broken. The answer a box
gives becomes how that box is driven from then on: the same write goes out with the gear rather
than one patience after it, so the second shift of a box that needed asking lands in a fraction of the frames the
first one took and the plate says nothing at all. The answer is kept with the rest of that vehicle's profile -
`ask = N` under its `[vehicle_...]` section - and put back into the sim the first time the car is sat in, so the
*first* shift of a later ride starts from it instead of spending two patiences finding the same answer out again:
13 frames against the 106 a ride that has to ask takes, on the rig that models a box needing the countdown (a
patience there is 89 frames). Two things end an answer, and they end it
differently: getting out drops it for that ride, and the next time that car is sat in its profile is read again;
throwing the manual-mode switch is a driver asking for a fresh experiment, so that box is worked out from its first
question for the rest of the ride, kept answer or no. *Forget a car* removes the kept answer with the rest of
the profile. A box that moves once it is asked
keeps being driven; only one that moves for none of them is given back, and the log says which happened. A box that
merely *stops answering* is the third case, and it is not the driver leaving: while the seat still has a driver in
it the aim is dropped and the car is kept - the gear on the plate, the rung this box answered, the verdict, the
pedal - for three seconds, the game drives its own transmission through the gap, and when the same box is seen
again the ride resumes on it without searching for one. Both of those clocks are measured **in seconds**, not in
script polls: a poll is this fiber's beat, twenty-eight to thirty-one a second, so a limit expressed in polls turns
into a fifth of a second and declares a gearbox dead inside the drift between two physics clocks. A box that goes
quiet also keeps its *evidence* - it stays on the candidate list, exempt from the prune, for as long as the driver is
in the car, though it stays stale to the decision, so nothing is aimed at a gearbox nobody is running. Past the three
seconds the plate stops holding up numbers it has no witness for: `finding the gearbox` replaces the gear, and every
eight seconds the log says what the search has - candidates, best score, **which measurement it is short of**, whether
the pedal is proved, how many lapses
this ride has had - because a ride with the mode on and nothing in hand used to write nothing at all, which made
"it is still looking" and "it froze" the same file. See §13 and §13b of
[LIMITATIONS.md](LIMITATIONS.md).

**Clutch.** Hold-to-engage, with adjustable bite point, bite range, engagement and release rates,
sensitivity, and an assist that works the pedal for you during a shift. Let it out slowly and it slips
and cooks; dump it, with the gas held down, and the wheels break away - see *Clutch dump* below. Two
tiers, and the mod tells you which one it is in:

- *binary* - the game's own all-or-nothing torque gate: a flag on the gearbox that says "nothing to the
  wheels this step". Available on every build LSW has been able to read, and held on the gearbox between
  updates rather than only inside one, because the code that drives the wheels runs after the update
  returns. Whether a given build leaves it there or works its own answer out during the update is
  measured, not assumed: the self-check screen counts the two, and a build that rewrites it gets the
  gate put back after every update until it does.
- *analog* - torque scaled by the clutch value the game itself reads. LSW only claims this tier
  after catching the game leaving its writes alone twice in a row, and per car: a second vehicle
  starts from zero evidence, not from the last one's.

**Clutch dump.** Gas held, pedal to the floor, foot off the pedal fast - the drivetrain is thrown back
in with the revs already up, so the wheels break away instead of the car pulling. It is detected on the
pedal itself, not on the rate-limited travel, so it works on either clutch tier and on a controller
button as well as an analog trigger; three presses do it: *clutch dump* (`clutch_dump`), *how fast it
has to be* (`dump_window`, how quickly the foot has to come off after it was down) and *how long it stays
open* (`dump_hold`, seconds the revs get to climb). The gauge's clutch bar goes solid and reads DUMPING
while it is held open. What LSW can do is open the drivetrain, hold it while the engine comes up, and
let the plates back together with the throttle still down; it cannot push extra torque into the wheels,
because nothing in the layer gives it a torque value to write - see §1 of
[LIMITATIONS.md](LIMITATIONS.md).

**Grinding.** With the clutch left alone, a gear still goes in - the synchros do the work the pedal
would have done, and it takes the seconds it really takes. About three of them by default
(`grind_seconds`), during which the plate says GRINDING and the box passes only part of the torque, so
the car squats and the revs hang. It costs time and drive, and nothing else: this build gives a plugin
no way to play a sound, so a grind is felt and seen rather than heard, and it is deliberately not
charged against the engine - see §11 of [LIMITATIONS.md](LIMITATIONS.md). Switch it off
and the assist works the pedal instead, which is the one path where the shift stays free.

**Engine.** Stalling when a starved engine is loaded past what it can hold, automatic restart
after a stall with a configurable crank delay, engine braking, RPM-dependent shift refusal, rev
matching, optional clutchless shifts, optional launch assist, and the consequences of picking the
wrong gear. All individually toggleable in `sim::Config`.

**Vehicles.** No forced uniformity: gear count, reverse index, first index and the ratio table are
read out of each car's gearbox and remembered per model hash, so the next time you get in the
ratios are already right. That includes the boxes that do not look like cars: a car keeps gear index 0 for
reverse and starts its gears at 1, a motorcycle has no reverse at all and puts first gear at index 0, and
the ladder, the gauge and the bindings all follow whichever number the box reports rather than the car
convention. Getting that wrong is what made a bike feel like a transmission that would not go into gear: the
mod was commanding its second as first and then waiting all ride for the change to finish. Which box on the street is yours is worked out from your own right foot, and
the search looks at every gearbox the physics step reported rather than the nearest dozen - on a busy
road that is the difference between taking over in about a second and waiting for the traffic to thin
out. `ViceHook.log` writes the wait when it ends: `LSW: this is my gearbox: 0x... - 0.8 s after getting
in, 26 candidates, 512 sightings (0 too late to read)`. While it is still waiting, the same file writes a line every
eight seconds that ends with `waiting on ...` and names the measurement that is short rather than only the score: more
pedal samples before the pedal can count, a lift-off wider than the pedal has travelled, the pedal disagreeing with
the driver, score short with the revs unmeasured or too spread to add anything, or the lead over the runner-up and by
how much it falls short. A score that climbs between two of those lines is a wait; one that does not is a dead end,
and the two now read differently. A car whose box cannot be read falls back to a
profile you choose (sports, muscle, sedan, SUV/off-road, or automatic), never to a silent guess. The clock that ages
candidates out runs on **every frame**, not only on frames that reported a gearbox: a sighting-driven clock stops on
a quiet road, and a box that stopped being simulated then stays "fresh" for the rest of the ride - LSW aims at it,
gives up, aims at it again, and the driver sees a plate that will not move. The same ride's own box is exempt from
being thrown away while the driver is still in the car, so a hitch costs the aim and not the minutes it took to
prove the pedal.

**Controls.** Pads through the pad state, with every button bound by position so the same layout means
the same place on an Xbox or a PlayStation controller, keyboard and mouse as a full alternative, modifier chords and hold-versus-toggle per binding, a per-binding window after which the button is
handed back to the game so a tap is LSW's and a hold is the game's, a row to give a button back
entirely, separate pad and keyboard sets,
four saved profiles for each device, conflict detection, and device switching without a restart -
the last device you touched is the one that answers, which is why switching never needs a menu. A bound
button is also kept from the game as the key this layer sends in its place, learned by watching rather than
read out of the layer's config, and the pair is remembered in the settings file under the layer's build
stamp so the next session starts with the buttons it already knows.

**Gauge.** A plate the size of the minimap and no bigger, parked to the right of it with its foot on the map's
bottom line - beside the radar, never over it, so it reads as HUD furniture rather than as a mod menu. The gear
is the word and the number inside a capsule on the left, with the pedal's travel under it; the revs are a figure
over a bar across the middle with this car's own H-gate drawn under them; the speed sits in a rounded panel on the
right, its own word and unit in there with the number, with
the mode pill under it. The gate is this car's pattern rather than a picture of one: two forward gears to a column,
odds up top, and reverse dropping into the last column's empty lower hole instead of asking for a rail of its own -
so a seven-speed is four rails wide, `1 3 5 7` over `2 4 6 R`, and neutral is the knob parked between third and
fourth. A box with an even count has no hole to spare and does get its own column; a motorcycle, which has no
reverse, gets neither. The track is one opaque metal that no colour row moves, because rails, sockets and a cross
bar laid down half-there came out three greys wherever they overlapped, and a driver watching the lever sees those
joins rather than the gate; a lit head is the accent at full strength and a parked one is cut in the plate's black.
The reason for a refusal is not in the plate:
a sentence is three times as wide as a gear number, and a plate that grew to hold one would slide the bars
sideways the moment the mod had something to say - sideways being the one direction the driver is watching. It
stands beside the plate in its own band instead, measured against the font the overlay is using, and the plate
is the same shape whether or not there is anything to say. What it prints as a reading is what it is standing on: a
gear, revs, clutch and grip appear while a gearbox LSW is aiming at is answering, and they stay through a short lapse
in that box's updates because the driver
has not stopped driving - but once the ride has given that box up the plate shows `finding the gearbox` rather than
the last number it held, since a frozen rpm is indistinguishable from a mod that stopped listening. Every element is
hideable, and the
plate shrinks to what is left; position and scale are sliders, colours are a palette, all in Leonida
midnight black, turquoise, cyan, violet, sunset pink and white. The three accents each own a part of the plate - the
edge the speed and the mode sign, the cool one the gear's capsule and the bottom of the tach, the violet the frame and
the middle of the ramp - so repainting one moves a band of the design rather than the whole of it. Drawn with the
overlay, no per-frame allocation. The corners of
both this and the menu are cut to a radius, because the game's own HUD plates are and a square one reads as
something bolted on - and the curve itself is real rather than suggested. ViceHook 0.3.3 hands a plugin rectangles,
text and pictures, nothing else: no arcs, no strokes, no lines, no rounded-rect primitive. So a curve can only
arrive as an image, and the images ship with the mod: twenty-five anti-aliased pieces baked at eight times the size
they are drawn at, in each of twelve colours - the palette's eight, plus the three that settings files written before
the palette existed still hold, plus the one grey the shifter is machined in, because the host's image call has no
tint and a colour with no file has no picture. They are loaded once through the host's image path and stretched into
place: the plate's frame, a pill's rounded end facing each of the four ways, a lit bar's cap, a panel's corner drawn
once as a ring and once as a fill, a straight run of glowing edge, and then the same three round marks with the light
taken out of them - a disc and a capsule end, which is what the gate's rails, sockets and lever head are cut from,
and why none of them shows a seam where it crosses another. The filled corner goes under the ringed one so the dark
inside a panel has corners too, instead of a notch just inside the neon. That is what makes the capsule ends, the
plate's corners and the gate's holes genuinely smooth rather than stair-stepped. If a file is missing, or you set
`[hud] chrome = 0`, the same shapes fall back to bands of rectangles and everything still draws; the self-check
screen tells you which of the two you are looking at, in pictures on the last frame. It is drawn while you are
sitting in a vehicle and not one frame sooner or later: get out
and it is gone, get back in and it is back, whichever way the mode switch is left. F8 stays yours for
hiding it inside a car.

What changes on the plate arrive as changes rather than as replacements, which is `[hud] anim = 1` and the default.
A gear the gate is lit for moves, and the lever is thrown: it comes out of the hole it was standing in along its own
rail, crosses on the one cross bar the gate has, and drops into the hole it was asked for, in about a sixth of a
second - and the head is drawn where the throw has it, not where the gear number is, so a driver watching the shifter
watches a shifter. The gear figure is punched as it lands, struck a fifth larger than it settles at and blended from
the plate's white into the accent it is lit in. The revs and the speed wind onto their new values instead of being
dropped on them, and the dial, its marks, the needle and the number printed over it are all read off the same smoothed
share, so a bar can never disagree with its own figure. Both are the car's own numbers again within half a second of a
change, which is all the motion costs. None of it is a reading: the sim, the menu, the self-check and the log are
handed the figures the car gave, and nothing that decides a shift looks at the plate. The clock it measures a frame gap
against is the one the loop already keeps, so a plate painted with no time on it - which is what every test rig here
does - is drawn exactly as the readings stand, and one that comes back after being off for more than half a second
finishes nothing nobody watched. Set `[hud] anim = 0` and the plate is the settled frame every time, because a driver
who reads a needle that trails as a needle that lies should be able to turn that off rather than argue with it.

---

## Layout

| File | Owns |
| --- | --- |
| [src/lsw_game.h](src/lsw_game.h) | every fact about the game binary: RVA, PE stamp, field offsets |
| [src/lsw_hook.h](src/lsw_hook.h), [src/lsw_hook.cpp](src/lsw_hook.cpp) | the x64 inline hook itself |
| [src/lsw_bridge.cpp](src/lsw_bridge.cpp) | one gearbox update: what to write, and the counters that prove it |
| [src/lsw_gbx.cpp](src/lsw_gbx.cpp) | the gearbox as bytes: readings, plausibility, the ratio table |
| [src/lsw_find.cpp](src/lsw_find.cpp) | which of the simulated gearboxes belongs to the player's car |
| [src/lsw_sim.cpp](src/lsw_sim.cpp) | clutch, engine and shift model - pure numbers |
| [src/lsw_input.cpp](src/lsw_input.cpp) | bindings, chords, latches, device switching, conflicts |
| [src/lsw_cfg.cpp](src/lsw_cfg.cpp) | settings, per-vehicle profiles, binding slots, the `.ini` |
| [src/lsw_nat.cpp](src/lsw_nat.cpp) | the natives that do exist, and the searches that find their ids |
| [src/lsw_ui.cpp](src/lsw_ui.cpp) | the eight screens and the gauge |
| [src/lsw_loop.cpp](src/lsw_loop.cpp) | one frame: the order things happen in, and the decisions nobody else owns |
| [src/lsw_plugin.cpp](src/lsw_plugin.cpp) | the only game-facing file: DllMain, the script fiber, the adapters |

Read them in that order and the design is a stack: each layer can be asked a question without the
one above it, which is what makes the whole product testable with no game running.

## More

- [docs/architecture.md](docs/architecture.md) - the frame, the hook, and why the bridge is the only writer.
- [docs/gearbox-notes.md](docs/gearbox-notes.md) - the offsets, how each one was arrived at, and the verification protocol.
- [docs/testing.md](docs/testing.md) - the specification's test plan mapped onto the host suites, plus what still needs a real car.
- [LIMITATIONS.md](LIMITATIONS.md) - read this before reporting a bug. Several apparent bugs are documented limits.


## Download

Prebuilt plugin and the 300 plate sprites: [v0.9.1](https://github.com/CarbonatedSnot/Leonida-Shiftworks/releases/tag/v0.9.1) - `ShiftWorks.asi` (419,840 bytes) and `lsw-chrome.zip` (2,955,574 bytes). v0.9.1 is the reverse report: the gear goes in, and when the car still will not pull away the plate names the brake that does. Building from this tree with `tools/build.cmd` produces the same plugin; the release carries both SHA-256 hashes so you can tell a build from source apart from the shipped one.

## Credit

This code is MIT-licensed and you may use it. What it is not is anonymous: the reverse engineering underneath it is Manual-6's and VIctory's, the plate art and the tagline belong to the driver, and every offset was earned off a live build. **If you use any of this code - the gearbox hook, the clutch model, the overlay - credit Leonida ShiftWorks and CarbonatedSnot**, in the repo you forked, the release you shipped, or an about screen. A name in a source header is enough; a link is better.

---

portwatch-verify-btsnxs3jtlqi

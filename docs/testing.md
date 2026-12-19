# Testing

```
tools\build-tests.cmd all      # builds and runs every suite, no game required
tools\build-tests.cmd loop     # one suite: hook|padmask|sim|input|gbx|bridge|cfg|nat|ui|loop|all
```

Ten suites, 1,662 assertions, all of them in a process with no game in it. They pass. What
"pass" means here matters more than the count: the game is replaced by a stand-in that answers the
same questions, so a suite fails when *LSW's* decision is wrong, not when the stand-in is
unfaithful - and where the stand-in is the only judge, this file says so.

| Suite | Source under test | The stand-in |
| --- | --- | --- |
| `test_hook` | the x64 inline hook | a function assembled in executable memory, with the gearbox update's real prologue |
| `test_padmask` | individual game-only LB/X/B suppression | assembled SDL/XInput detours, combined/replaced claims, raw reads, expiry, nested calls and another input thread |
| `test_sim` | clutch, engine, shift rules | nothing - it is arithmetic |
| `test_input` | bindings, chords, latches, devices | a pad state and a 256-entry key table |
| `test_gbx` | the gearbox as bytes, the finder | a `0x100`-byte object laid out with the real offsets |
| `test_bridge` | one update: pin, order, gate, restore | a fake update function called with the game's calling convention |
| `test_cfg` | settings, profiles, slots, the ini | a temporary file |
| `test_nat` | control-id search, scene, engine, handles | a `Fake` that answers for entities and pedals |
| `test_ui` | all eight screens and the gauge | a painter that records what was drawn |
| `test_loop` | the whole frame, end to end | all of the above, wired into one world |

## §13's objective, line by line

The specification's final checklist, and where each item is proven:

| Requirement | Where |
| --- | --- |
| enter any supported vehicle | `test_loop`: rig A builds a seven-index box (reverse plus six forward), the frame finds it among the cars on the road |
| activate LSW | "§2's switch, on the pad, with no keyboard in sight" - one L3 press, and the gauge lights up |
| operate the clutch on a controller | the launch block: `clutch > 0.97` from an LB hold, then the slip that moves the car |
| select gears manually | "shifting, up and down, while moving", plus neutral, plus the direct 1-8 keys |
| launch from a stop | the grip and revs after a controlled release, on the analog tier |
| **stall the engine by incorrectly operating the clutch** | "§13's hard part": off the throttle, into first, dump the pedal - and the engine goes out and stays out |
| shift while driving | covered, including the downshift that is refused for going over rev |
| customise every control and behaviour | "§7's menu, on the same pad": rebinding, conflicts, profiles, hold-versus-toggle, without a keyboard |

Four more blocks exist because the specification's other sections are about what happens at the
edges: getting out of the car (nothing stays held, and old identity and gearbox evidence are cleared
without losing saved profiles), coming back on the keyboard without a restart, an implausible gearbox freezing the
orders, and what a session leaves in the ini file. Seven gearbox builds are assembled in that file - one
that leaves the clutch float alone, one that rewrites it, one that computes its own torque path at the end
of every update, one that will not move unless the gear it is standing in is inside its own range, one that
takes an order into its `wanted` field and never meshes it, one that meshes only while a countdown it never
started is running, and one that meshes only while the game's own clutch target is pressed in - which is the
point of building them: a mod can be proven against the shapes it has actually seen.

## The parts that would be easy to fake and are not

- **The hook is tested against real machine code.** `test_bridge` assembles a function whose
  prologue is the game's, installs the detour on it, calls it through a pointer and asserts that the
  gearbox fields went out and came back. `hook::savedXmm` and `stackArgF32` - the offsets that decide
  whether LSW reads the throttle or the idle instead of the argument it wants - are checked against
  that assembly, not against a comment.
- **Refusals are asserted as hard as successes.** A build whose stamp does not match, a prologue that
  differs, a candidate box that fails `plausible()`, a last vehicle the player is not driving in, an
  analog field the game rewrote, a control id that answers while nothing is pressed, a binding slot
  whose lines no longer make sense, a crank in gear: each of those has a case that passes only if LSW
  declines.
- **The tier evidence belongs to a car, not to the process.** Rig A runs on a build that leaves the
  clutch float alone and is promoted to analog. Rig B then runs *in the same process, on top of rig
  A's accumulated counters*, against a dishonest build that puts its own number back over ours: it
  starts unproven, is caught, closes the analog tier for good, and still launches the car through the
  flag that is proven. Without that re-baselining, rig B would claim a tier it was never given.
- **A gearbox that stops making sense stops being driven.** Rig C has another mod's writes injected
  into the fields LSW is reading: the frame quits driving it, no further order goes in, and the gauge
  goes quiet rather than holding up numbers it is no longer standing behind.
- **A clutch is only proven if the physics looks where the game does.** Rig D hooks a third assembled
  build, one that works its own torque path out at the end of every update. The world in that file
  drives its wheels from the gearbox's *live* fields after the call returns - not from the snapshot the
  bridge kept inside the detour - so the failure a driver feels as "I held the pedal and the car just
  kept accelerating" is reproducible there, and is asserted against: revs free, car rooted, the gate
  counted as rewritten on every update, and the drive closing again when the pedal comes up with nothing
  else to press. Leaving manual mode has to close an open clutch too, which the same rig asserts on a car
  it is deliberately holding open at that moment.
- **A box that will not act on an order which excludes the gear it is in has its own rig.** Rig E is a
  fourth assembled build: it keeps its own gear inside its allowed range, which is the shape that turned
  one shift into a dead transmission in a real session - LSW pinned the box to the gear it had been asked
  for, the game left it standing in the old one, and a box somewhere it is not allowed to be answers
  nothing, that change or any after it. The three rigs above complete every shift, which is exactly why
  none of them caught it. Rig E asserts the fix (the window spans the gear the box is in and closes behind
  it), asserts the recovery when something *else* parks the box outside its range - a few updates and it
  has room again, and the next tap moves it - and asserts the car is still being driven throughout.
- **A box that says it is still shifting is not believed forever.** That rule is `test_sim`'s: inside
  `shift_patience` the claim is honoured and a queued tap waits; past it the claim is dropped, the order
  goes out, and calibration and the stall tests resume - so one gearbox that hangs cannot veto shifting for
  the rest of the session.
- **The pin spans where the box physically is.** `test_sim` asserts the allowed range while a change is in
  flight - `3..4`, not `4..4` - and that it closes to `4..4` on arrival, plus the reverse case, where the
  floor is the reverse index while the box travels there. Two earlier assertions demanded the buggy
  behaviour and were rewritten rather than left passing.
- **A dump is asserted at pad level, not only in arithmetic.** `test_loop` presses the buttons: gas held,
  pedal to the floor, released inside the window - and then that the gauge says `dumping`, that grip falls
  to almost nothing, that speed drops while revs climb, that the hold ends by itself, that grip comes back,
  and that the engine is still running afterwards. A pedal eased off over half a second is proven *not* to
  dump, and with `clutch_dump` off the same presses change nothing. `test_cfg` proves the switch and both
  timings survive a session, in either position; `test_ui` proves the four new rows are reachable and
  editable on the pad, clamp at their ends, and go back with *restore this screen*.
- **The search is proven against a street, not an empty lot.** `test_bridge` writes twenty-five distinct
  gearboxes through one update and drains the ring eight sightings at a time: the driver's own box has to
  be the first one back, all twenty-five have to turn up before the ring is dry, a reported sighting must
  never come back twice, and a cursor left over from a hook that was taken out and put back in must not
  strand the search on numbers that no longer exist. `test_loop` then runs a rig with thirty other cars
  updating after the player's in every step and asserts the gearbox is named inside a second of the pedal
  being worked, that it is the right one, and that `sightsLate` is still zero - the counter that says the
  frame kept up. Before this batch the same rig finds nothing at all: the ring was read newest-first and
  the cursor jumped to the end, so a box that updates early in the physics step was never once seen.
- **The gauge can only say what the frame proved.** `test_ui` drives the screens with a recorder and
  asserts the *wording*: which tier is named, when "binary" is shown instead of "analog", what the
  dashboard admits when nothing has been read out of the gearbox.
- **Being in the car is a question the game can answer.** `test_nat` runs a Scene against a seat that
  says no while the gearbox keeps updating, and asserts the exit arrives after the gone limit and not
  before it - a two-tenths blip off the seat changes nothing - plus the two directions the veto must not
  take: an absent native is unknown rather than a no, and a filled seat with nothing being held is not
  taken as driving. `test_loop` does it through the whole frame with the entity deliberately left
  unproven, and reads the overlay back out of the recorder: shapes drawn while seated, none on the
  pavement, and no control still held back on the frame the plate went.
- **A box's first gear is wherever the box says it is.** `test_sim` checks the rule that reads it - index 0
  is a gear when reverse is not sitting on it, and a car's `first 1, reverse 0` still means first is 1 - then
  drives a motorcycle's ladder on a box with six indices and no reverse: switching on adopts index 0, up
  gives index 1, down from 0 reaches the neutral detent, and nothing is believed to be mid-shift. `test_loop`
  runs the same box through the real hook and reads the plate back as `1`. Reverting the rule to "zero means
  one" fails seven sim checks and three loop ones, which is the shape of the bike report.
- **An unanswered shift stays manual.** `ignoresGear` takes the order into `wanted` but never meshes it.
  Batch 21 replaces the former automatic fallback: `test_sim` asserts all four questions run, then the
  request cancels and the actual gear remains pinned, with no timer, clutch press or forced torque cut.
  Reverse and actual gears above the configured selection limit keep their exact indices. An unsolicited
  change is not adopted as a new manual selection. The next gear press retries without a toggle, and
  neutral, manual off and exit retain their release rules. `test_loop` verifies the real hook holds the
  actual range between updates, keeps the game's shifter suppressed without taking throttle, and the
  vehicle still drives. A test-only automatic selector tries to upshift within the live allowed range:
  it cannot shift during the failure hold, but does shift after manual off. This is host evidence, not
  proof that the live GTA VI gearbox honours the same fields.
- **A box is asked before it is given up on, and the asking is not guessed.** A fifth stand-in habit,
  `needsKick`, is a gearbox that meshes a change only while it has one running - the shape a bike's box has when
  the game never decided to shift it. `test_loop` runs it through the real hook and asserts the order *lands*
  (index 1, then index 2, the plate with it), that the pin never came off, that the log names the countdown as
  the thing that worked, and that the box's own limiter, clutch target and timer are back where they were found
  when LSW stops. `test_sim` covers the shape of the ladder itself: four questions, one patience each, in the
  right order; a countdown started at the front of a dwell rather than held across it, since holding one is how
  a box that ticks it is stopped from ever finishing; the rung a box answered asked first on the next change; and
  a box that meshes without being asked never being asked at all. Reverting the limiter write fails the two loop
  rigs, holding the countdown instead of starting it fails one sim check, forgetting which rung answered fails
  two, asking only one question before giving up fails six, and leaving the questions written in the box after a
  release or a stop fails one each.
- **A box that answered is driven on the answer, and the press that got it is let go of.** A sixth stand-in habit,
  `needsPress`, meshes a change only while the game's own `F_CLUTCH_TARGET` is pressed in and never clears it
  itself - one of the shapes a real box might be, and the reason the release rule exists before any session has
  needed it. Two rigs run it through
  the real hook. The first asserts the gear arrives only with the press, that the field is back at the box's own
  number on the frame the change ends, that the pin stayed on throughout, that the log named the rung, and that the
  second change of the same box lands in a fraction of the frames the first took (measured: 364 against 13). The
  second does the same for a `needsKick` box, because the point of the standing rung is that it is applied while the
  box is still *claiming* a change - it asserts the first shift waited, the next one did not (182 against 13), and
  that neither of them was ever labelled a failure on the plate. `test_sim` holds the rules underneath: the answer goes out with
  the order instead of one patience later, no note at all appears on that path, and getting out or switching manual
  mode off hands both the answer and the order the questions are asked in back, so the next gearbox starts at its
  first question. `test_bridge` covers the release on its own, in binary mode where only the lift can move the field:
  a held box keeps a press until an order stops asking, the next frame its own number is written back through the one
  narrow writer, the gear limits stay pinned while that happens, the press does not outlive the pin, and a press in
  one box is never lifted in another. Reverting the standing block fails two sim checks and both rigs, letting the
  press ride on fails a sim check and three bridge ones, and lifting to a written nought rather than to what the box
  had fails one.
- **The driver's own pedal opens the game's clutch, for one frame at a time.** The standing rung above only presses
  when a box had to be asked; a foot on the pedal is a clutch the transmission has never been told about, and the two
  field reports that said so were `the bike starts to bog` with the pedal held down the whole time and
  `as soon as the gearbox unblocked itself everything started working really good`. The rule lives in
  `src/lsw_sim.cpp` as one line past the ladder, and four ways of getting it wrong are each held by an assertion: a
  pedal that never reaches the field (P1), a field held open whatever the foot is doing (P2), a press needing a pedal
  all the way to the floor rather than past the bite (P3), and a press that outlives the frame that asked for it (P4,
  mapped onto the pin rather than the order). `test_sim` runs the pedal through the same stand-in habits, and the
  second rig above asserts the release through the real hook; the four mutants fail 2, 10, 1 and 2 checks
  respectively (`build\_mut13.py`, record in `build\_mut13.out`). Batch 14 moved four more rules and the ids continue
  in `build\_mut14.py` (record in `build\_mut14.out`): L1-L3 and S4-S5 for the lapse, B1-B6 for what an update is
  allowed to say, S1-S3 for the pedal. Fourteen of the fifteen fail at least one assertion; the fifteenth (S6, the
  patience on a box's claimed change being left alone across a lapse) is recorded as uncaught, with the reason written
  next to it in the script: since the countdown rule above, a held box has its countdown handed back at the start of
  every update, so no box this rig builds is left holding a stale claim across a lapse for the two versions to differ
  on.
- **An answer outlives the ride it was found on.** A box that needed asking needs asking every shift, and until this
  batch each new ride started from nothing: the first change after getting in paid for the whole ladder again even
  when an earlier ride in the same car had already found the answer. So `cfg::SavedBox`
  carries `ask`, the rung is written the frame `cmd.answered` fires rather than whenever the profile is otherwise
  saved, and `Sim::seedAnswer` re-applies it once per vehicle before that ride's first order goes out. Six rules keep
  it honest, and all of them fail when broken: the answer has to reach the file (P5, 8 checks) and be recorded there
  in the first place (P7, 8), a file read must actually be used (P6, 7), a ride that measured its own answer outranks
  the file (P8), only a rung in `0..3` seeds anything (P9, 4), the profile speaks once rather than every frame (P10)
  and is not spent on an empty car (P11). `test_cfg` covers the round-trip and the fact that keeping a box on a ride
  that asked nothing does not forget an earlier answer; `test_sim` covers the seeded shift - the gear arrives with no
  note, no wait and no ladder - and the refusals; `test_loop` runs it end to end, one rig answering the ladder on a
  `needsKick` box and writing it out, a second one loaded from the file and landing its first change in 13 frames
  against the 106 the first ride waited, surviving a stop and a remount, and restarting from the first question when
  the driver throws the manual switch. That last one is the point: a remembered answer is a shortcut, not a verdict,
  and *Forget a car* is the escape hatch when a file is wrong.
- **A box that goes quiet is a lapse, not a new car.** Three reports were one mechanism: the frame an aimed box
  went quiet used to be a full reset, so a driver still sitting on a bike got a dash where the gear had
  been, with the answer, the verdict and the car's identity gone with it and a search starting from nothing - eight
  boxes aimed at inside forty-one seconds on one live motorcycle. `Loop::frame` now asks the seat before it asks the
  box: while `Scene::driving()` holds, the aim is dropped and everything else is kept for `kLapseWait` (3 s), and the
  return goes straight back to the same pointer without the finder being consulted. `test_loop` runs the whole shape,
  70 silent polls with the plate checked every frame that it never left `kDigit` and never changed gear, manual mode
  still on, nothing pinned or pressed while blind, the ride back on the box the frame it answers and the next tap
  landing in **13 frames** against the 179 that path used to take, with no `asking the gearbox` note anywhere. Four
  rules hold it and each fails when removed: the grace itself (L3, 14 checks), silence not being reported as getting
  out (L2, 6), the return not going through the search (L1, 8), and the sim being told it is holding rather than
  riding (S4, 2). The same rig then builds §4's fallback on purpose - an ops table with no driver function, so the
  seat cannot be answered for - and asserts the lapse still costs only the aim: the gear and the mode survive, the
  aim is let go, and the ride is back on four frames after the box speaks.
- **Mid-shift is the box's own countdown, not the gear pair.** `snap.shifting` used to be `endEngaged != endWanted`,
  and that pair is LSW's own writing: an order goes in on the way through an update and is restored on the way out,
  so between updates it disagrees for exactly as long as a box ignores an order. The model spent a patience
  disbelieving a change that had never started, on every shift, which is the `it just sits there until i drive for
  like 30 secs` in numbers: **182 frames to 106** for a ride's first change against a patience of 89. The field is now
  read at the end of an update and only counted when the number standing in it is not the one this frame's order
  wrote (`wroteTimer`), and both halves are held in `test_bridge` on a build that never writes the field at all - a
  countdown the game left is believed, an unconsumed one LSW started is not. Reverting to the pair (B4) and mistaking
  LSW's own kick for the game's (B5) each fail one check, and refusing the box its claim outright (B6) fails the other
  way round. The same rig then proves the press survives the change rather than the order: a box that has taken the
  gear and still reports a change running keeps the driver's foot down, and lifts it the update the claim stops (S3).
- **Aiming is not reading.** A box pointed at again after a gap is holding the previous aim's numbers, so `latest()`
  withholds the snapshot until one of *this* box's updates has finished (`hits` past `aimHits`), and the polls-without-
  an-update clock starts with the aim rather than inheriting the silence before it. Without the first, a ride orders
  the gear the car was in when watching stopped; without the second, a box that comes back and misses one poll is
  declared gone on the frame it returned, which is a plate flapping between aims. Each is one assertion - B1 and B2 -
  and counting the updates at all (B3) costs seven.
- **A shift LSW is still working on is not called a broken one.** A ride on a real motorcycle produced
  `shift stuck - asked 1, in 0 wanting 1` and then, in the same log, the box standing in index 5: the note was
  describing the mod's own ladder, not a failure, and the word was wrong. The note now reads `asking the gearbox`
  while a rung is down, and `gearbox not answering` remains the only wording that says something is wrong. `test_sim`
  asserts the change that needed asking was labelled as asking and never as failing, and that the change after it
  carries no note at all; the two rigs above assert the same through the hook and the plate.
- **The pin does not own the box's speed ceiling.** `F_LIMIT_GEAR` is opened to the top of a pin that sits above it
  and left where the game had it otherwise, and a held box no longer has its pin-start number handed back every frame
  - which is what let a car ride at second gear for the rest of a session while a motorcycle kept shifting.
  `test_bridge` proves both directions on a held box (a ceiling of 6 survives a pin around 2 and around 4, a ceiling
  of 1 is raised to the pin and stays raised, the game putting a lower one back is answered again), proves the pin
  itself is untouched by the widening, and proves the ceiling comes back with the limits when the hold ends.
  `test_loop` proves it through the detour and the real order handoff, on the rig that gives up on a box: the
  limiter question is one of the four things written before the verdict is allowed. Five mutants of the rule - clamp
  it back to the pin, never write it, restore it every frame, forget it on release, never read the entry value - each
  fail a check.
- **A bound pad button is taken as the key the layer sends in its place, and only on evidence.** §1 wants
  per-button suppression. `blockGameInput` is per-group, and the per-key export is newer than the ViceHook
  this ships on, so what is reachable is not the button - it is the *key* the layer synthesises for it. LSW
  watches for those pairs instead of reading them out of the layer's own `bindings.ini`, because a wrong
  guess takes the handbrake: one press teaches it nothing unless it was the only button in hand, the keyboard
  was quiet on the frame before, no stick is deflected and no trigger on its way (`test_input`, and
  `lsw_plugin.cpp` filling `PadRaw`'s axes so a steering frame is visibly one); two presses have to name the
  same key; and a key that turns up with its button released three times loses the pair again. Both directions
  of the ask are asserted, and the important one is the release - the ask lapses with its frame, so nothing
  can be left logically held (§4). `test_loop` asserts what the pairs are bought for: the frame's
  whole-keyboard blank stays refused while a key the car is driven with is in hand, and the button proved to
  send that very key is the one case where it is not - the relief lasting exactly as long as the press, since
  the same key with its button up is a foot on a pedal again. `test_cfg` asserts a pair survives the session
  under the layer's build stamp, that another stamp's file is refused whole, and that a line edited to junk
  seeds nothing rather than half a mapping. Twelve mutants of these rules - believe on one press, learn from
  a press that was not the only button in hand, learn from a keyboard that was not quiet before it, never hand
  back a key that leaks, turn one empty press into a verdict, believe a flood of keys, count the pad's own
  virtual keys, deny the relief to the press that earned it, let the relief outlive the press, hand a key over
  for a button LSW is not even claiming, blank the whole keyboard where one key at a time is available, learn
  while the driver is steering - each fail a check (`build\_mut11.py`, output in `build\_mut11.out`).
- **A toggle fires on the press, and its window still hands the button back.** `l3|toggle|through=500` used to flip on
  the way *out*, and only for a release inside the window, so the normal way of pressing a stick click - holding it most
  of a second - produced no mode change and no log line. `test_input` now asserts the five things that make that right:
  the press itself switches it on, the mode does not change twice when the finger leaves, held past 500 ms the horn
  belongs to the game again, a release after the window changes nothing, and the next press flips it off however long
  it is held. Putting the latch back on the release (I1) fails seven checks; letting a toggle keep a button past its own
  window (I2) fails one, and that one is §4's "no button stays logically held".
- **Silence is timed in seconds, because a poll is not a duration.** The gone limit was four polls - ~0.13 s at the
  28-to-31-poll beat this build measures - which is less than the drift between the script fiber and the physics step,
  so a box that missed a frame or two was dead. `test_loop` holds the five ways that can be wrong: dropping a box the
  frame it misses one poll (G1, 154 checks), never giving one up on at all (G2, 9), counting a frame the box *answered*
  as silence (G3, 45), letting the silence counter run without comparing it to the frame before (G4, 46), and treating a
  merely quiet box as an unloaded car (G5, 28). The constants themselves are asserted to sit above the observed drift
  rather than merely being different, so a future change has to say what it measured.
- **The finder's clock runs every frame.** With `prune()` inside the `if (n > 0)` guard, a quiet road froze the clock the
  candidate-age check reads, and the loop re-aimed at a dead box, dropped it 0.13 s later and re-aimed - for the rest of
  the ride, with the plate holding the last reading it had a witness for. The rig reproduces that exactly: ten seconds
  of it prints `5 lapses` and `standing by on the box this ride had`. Moving the prune back inside the guard (K3) fails
  four checks; the check that matters is the one that asserts the aim is *let go* and stays let go while nothing answers.
- **A lapse does not spend the proof.** `finder_.keep(rideBox_)` exempts this ride's box from the prune while the driver
  is in the car, and the assertion is the return, not the exemption: after 600 frames of nothing on the road to aim at,
  the ride has to be back on `boxHeld` **within 20 frames and with no fresh pedal proof**, which only passes if the
  evidence survived. Letting a lapse drop the ride's own box (K1) and pruning the kept candidate anyway (K2) each fail
  four. `rideBox_` is cleared on getting out, changing cars and losing the car, and those three are what keep the rule
  from becoming a claim that any old pointer is still this car's.
- **The plate says what it is standing on.** `reading = drivingNow_ || dropped_ != 0` gates the gear, revs, clutch,
  grip, slip, stall, dump and stand; a ride past its lapse wait prints `finding the gearbox`. Printing a gear with no
  box behind it (P1) fails one check, and blanking the plate *through* a lapse - batch 14's fix, which this could easily
  have undone - fails two. Both directions are needed: the dash was a report, and so was the number that never moved.
- **Waiting is a log line.** A ride with manual mode on and nothing in hand used to write nothing at all for three
  minutes, which is why "it froze" and "it is still looking" were the same file. `test_loop` asserts the line appears
  exactly once at 10 s and again at 18 s - exact counts, so either constant cannot be moved quietly - that it names the
  candidate count and the best score, and that it stops appearing the frame the box is back. Never writing it (P3) fails
  three checks. Its condition is `manual_ && scene_.driving() && !driving`, and the middle term is the one to keep an
  eye on: the first version used `si.manual`, which is false exactly when there is no box, so the line was dead code that
  no amount of green suite could have found.
- **One rule this batch deleted instead of testing.** Two mutants written for the silence clock were equivalent: the
  loop's own reset of `silentSec_` on a new aim duplicated `bridge::aim()`'s `lastHit = poll`, already held by batch 14's
  B2, and its `else` branch was unreachable in effect. The redundant state is gone from `src/lsw_loop.h` rather than kept
  behind a test that would pass either way (`build\_mut15.out` records both).
- **The next gear press retries a failed request.** A live ride gave one up at 13:20:46 and the same box took the same
  gear the moment the driver threw the switch, 58 s later - so the verdict was about one order going unanswered inside one
  ladder, and the build had been reading it as a claim about the gearbox. The press path in `src/lsw_sim.cpp` clears
  `unconfirmed_`, and `test_sim`'s jammed-box rig asserts the whole shape: the verdict lands, the actual gear stays
  pinned, a gear press retries, and the questions restart **from rung 0** rather than resuming. The bound is
  8 s, not the 4 s first written - the rig holds the clutch out, so the new order grinds for about three seconds before
  the ladder's own patience runs, and a 4 s window failed for that reason. The assertion was widened, not weakened.
  Mutant R1 (the verdict outliving the press) is caught. The other five fields the switch-off path clears are deliberately
  left: `askSlot_` and `orderAge_` are already written on the way out by the ladder, and `standing_`/`prefer_` are the one
  thing the profile learned about that box - mutants F1-F4 in `build\_mut16.out` cover the scoring side of the same batch.
- **The waiting line names the measurement that is short, and it is a pure function so it can be tested.** The score
  says how far the search is from deciding; it never said what it was waiting for, so `a score that climbs` and `a dead
  end` were indistinguishable from the log. `find::slowGate(best, second, out, cap)` answers one question at a time in a
  fixed order and `test_gbx` asserts all eight branches on their own - nothing to measure, a box that has stopped
  answering, too few pedal samples, a lift-off never wide enough to prove the pedal, the pedal disagreeing with the
  driver, score short with the revs unmeasured, score short with the revs too spread to add anything, and only the margin
  left - with the numbers each one quotes. `kDemandMove` and the new `kMinSamples` moved into `src/lsw_find.h` so the gate
  and `scoreOf` cannot drift apart, and the gate takes the runner-up's score because the margin is the one rule that needs
  a second car to fail. The lesson is in the loop rig: its best candidate is **stale** (score 70, pedal proved, and
  `decide()` still returns 0), and the gate was reporting `the 25 lead over the runner-up` for a box the game had stopped
  simulating. Mutant F1 (staleness not gating) fails that assertion, which is how the branch was found. `lastWait` went
  384 -> 640 so the longer line is not truncated in the capture.
- **A verdict that cannot be acted on says so.** Three bound buttons reached a barren verdict in one session - `lb`, `l3`,
  `x` - each printed only after a learning window opened and closed with no key found. The wording used to stop at
  `there is no key for LSW to take`, which makes a blocker that has nothing to take look like a bug. It now ends
  `and the button keeps reaching the game`, and `test_loop` asserts that tail. Mutant I1 (the consequence dropped) is
  caught. What the layer actually sends for those three buttons is still unknown, and is task #58 rather than a guess in
  a config file.

## What no host test can prove

The seven things in [LIMITATIONS.md §10](../LIMITATIONS.md), in short: that the RVA is the gearbox
update on any build but 1.0.2.1; that drive state 4 is honoured on a shipped PC build; that the torque
gate survives a real update rather than only a host-assembled one; what the two unnamed
`SET_VEHICLE_ENGINE_ON` BOOLs do; whether the seat native answers during the entry animation or only
once the door is shut; whether the control-id groups match; and how the overlay
looks at 4K. Everything else the mod claims at run time it verifies at run time, and the counters
those claims rest on are on the advanced screen. To that list batch 15 adds two numbers no host test can validate:
whether 0.6 s of silence is shorter than any real gap in a live box's updates, and whether 3 s is longer than any
real hitch - the rig can only prove the two windows behave consistently with each other, so `no answer for N.N s`
and `quiet for N.N s` in the field log are the measurements (§13b). Batch 31 adds a third kind: the plate's curves
come from PNGs, and a host test can prove the mod asked for the right picture at the right box and nothing about
whether ViceHook 0.3.3 composites its alpha, resamples a 108-pixel tile down to thirty, or keeps twenty of its
sixty-four decode slots warm while a frame asks for them. The self-check row's count is the only readout any of that
has, and it reads zero on a host that refuses the files.

## Driving it by hand

The checklist a build needs before it can be called done, with a controller and no keyboard:

1. Get in any car. The dashboard should say the hook is in, and no gear should be pinned.
2. Press L3 (the horn stick) and hold it the way a stick click is normally pressed. The plate's mode sign should read
   **MANUAL the moment the button goes in** - a small borderless column standing beside the minimap, which is where it
   is meant to look like the game's own HUD - and the game's own shifting
   stops answering. The plate itself is drawn whenever the driver is in a vehicle; L3 changes the mode, not the gauge
   (F8 on the keyboard hides it inside a car).
3. Hold LB, tap B once, release LB. That is first gear back - leaving neutral returns the gear the box
   was pinned in, and the next tap steps up from it.
4. Off the clutch with the throttle - it slips, catches, the car moves.
5. Stop. Clutch in, first, then dump the pedal with no throttle. The engine should die.
   The gauge's warning should say stall; about a second later the restart should catch and pull away.
6. Drive, shift up twice, then force a downshift into a gear that would overspin it. It should refuse,
   with the reason on the gauge.
7. **Down past the bottom.** Coast to a light in first and keep tapping the downshift. The plate should
   read `N` after one tap past first, and `R` after the next - the ladder is 1, N, R, the way an
   H-pattern lays it out, and it is one button rather than a binding to remember. Two things to watch:
   while the car is still rolling forward, the tap into reverse should refuse and say `stop first`
   rather than going; and once it does go, both limits in the log should sit on the reverse index.
   A tap up out of `N` returns first, not second.
8. Get out mid-throttle. Every control must come back; the game's own shifting should resume
   immediately, and the gauge should go with you rather than stay over an empty street - see item 20
   for doing it with the engine left running, which is the shape that used to never end. Re-enter,
   press L3, and it should work again without a restart.
9. Open the screens with View, rebind the clutch to Y, save a profile, switch to the keyboard,
   press M. Then unplug the pad. Nothing should stay held.
10. On the controller bindings screen, stand the cursor on **clutch** and read the three rows under the
   list: they should be about the clutch, not about whatever else. Move **give the button back after**
   to 0 and hold the clutch - the button is LSW's for as long as it is down. Move it to 300 and hold
   it past that: the game gets the press as well, which is how one button does two jobs. Then
   **give this button back** and the row should read `none`, with the keyboard screen untouched.
11. Switch manual mode on with the pad. `ViceHook.log` should name, in one line, which of the bound
    buttons this layer keeps from the game as a button, which it keeps by taking the key the layer sends in
    their place, and which stay the game's however LSW behaves; the same three lists are on the self-check
    screen. With a default layout, that is `a, b, dpad_up` kept as buttons, nothing yet under the key list
    until a press has been proved twice, and `view, x, lb, rb, l3, lt, rt` still the game's - `lb` because it is
    the pedal and unproved, `rb` because reverse is bound with it, the triggers and View because LSW reads them too.
12. **Grind one.** Cruising in a middle gear, take your foot off the clutch entirely and tap B. The
    gear should *not* go: the plate says GRINDING, the car squats and the revs hang, and roughly three
    seconds later the gear arrives. Engine health should be *unchanged* afterwards - a grind costs time
    and drive, never the engine (the self-check screen reads the health back, so you can look). Tap B
    again with the pedal held in and the same shift takes no time at all - that difference is the whole
    point of the feature.
13. **Stopped.** At a full standstill, in gear, clutch out, tap B. It should refuse, saying
    `clutch in at a standstill`, whatever the clutchless and assist settings say - and the tap is spent,
    so hold the pedal and ask again. Then brake to a stop from speed and watch it: the refusal belongs to
    under `standstill_speed`, not to a gear change you happened to dislike.
14. **It shifted by itself?** While manual mode is driving the box, `ViceHook.log` writes
    `LSW: holding the box - asked for 3, at the end of the last update it was in 2 wanting 2, allowed
    1..3, limiter 3, rpm 2480 (redline 6800), throttle 0.85, grip 96%, settled, limits kept 61 / moved by the game
    0, gate kept 74 / rewritten 0, clutch pressed 6 / lifted 6, 184 updates` every four seconds. `moved by the game` is the number that
    answers the complaint: if it stays at zero, the transmission is LSW's and something else moved the
    car; if it climbs, this build's gearbox logic is overriding the hold and that line is the evidence to
    report. `limiter` is the box's own speed ceiling at the end of that update; a build before this one wrote the
    gear being pinned into that field every frame, so a number above the pin is the game's own, and the give-up line
    says which of the two it was (`limiter 4, the game's own 1`). The last pair belongs to a box that only shifts
    when its own clutch is pressed in, counted once per press rather than once per update: the two
    numbers should track each other, and one that runs ahead of the other means LSW left a clutch engaged
    in a transmission it was driving, which is the one thing this mod is not allowed to do. A vehicle that
    never needed pressing has every reason to read `clutch pressed 0 / lifted 0`.
15. **The pedal does nothing?** The same line's second pair answers it, and the self-check screen has a
    row for it called *the pedal reaching the wheels*. `rewritten` counts updates that ended with the game
    having worked its own torque path out over the one LSW asked for; LSW answers such a build by putting
    its gate back after every update, so on the next line `rewritten` keeps climbing while the car
    nevertheless stops pulling with the pedal held. What to look for is the pair *together*: `rewritten`
    climbing **and** the revs freeing means it is being caught and held. `rewritten` climbing while the
    revs stay glued to the road speed and the car keeps away is the one case that is genuinely this
    build's problem, and that line is what to report - it says which of the two happened, instead of
    leaving it to be argued from how the drive felt.

### The complaints this batch was for

16. **Second gear used to bog down and refuse every shift after it.** Drive it the way the complaint was
    written: pull away in first, shift to second, keep the throttle on. Watch the `allowed` pair in the
    heartbeat while the change is happening - it should span both gears, `1..2`, and close behind the box
    to `2..2` once it arrives. A line showing a range that does not contain the gear the box says it is in
    (`it was in 2 wanting 3, allowed 3..3`) is the old bug: pinning both ends on the gear that was
    *commanded* is what left a box mid-change with no state it could drive from. Then keep going -
    third, fourth, and a downshift back - because the complaint was never only about second.
17. **A shift that never finishes must not veto the next one.** The state field in the heartbeat reads
    `mid-shift` while the box believes it is changing. If a build hangs there, `shift_patience`
    (**Transmission → how long a shift is believed**, 1.5 s) runs out, the claim stops being believed,
    the next tap is carried out and the state returns to `settled`. To test it without a broken build,
    set patience to its floor of 0.25 s and shift on the move: nothing should feel different, because
    the box normally finishes inside a quarter-second, and if it does feel different the heartbeat line
    shows which of the two happened. Set it back to 1.5 when done.
18. **Clutch dump.** Find some room, a middle gear, and try it in this order: hold **RT** (gas), hold    **LB** (clutch) until the pedal reads near full on the gauge, and while still holding RT let LB go
    fast. What should happen, in the log's own words: the gauge's clutch bar goes solid and the plate
    reads **DUMPING**, and on the next heartbeat line the state says `dumping`, the grip number falls
    toward 0%, the revs climb and the speed drops - that is the drivetrain being open while the engine
    comes up. Then the plates arrive with the throttle still down and the car is thrown forward.
    The two timings are **Clutch Settings → how fast it has to be** and **how long it stays open**; the
    switch above them, **clutch dump**, turns it off, and with it off the same three presses should do
    nothing special. A foot that eases off rather than leaving is *not* a dump - that is a normal
    engagement, and it is the reason `dump_window` exists.
19. **It took half a minute to wake up after getting in.** Park somewhere busy - a street with cars
    driving past, not an empty lot - get in, and start driving on the game's own automatic: press and
    release the gas a couple of times so the mod has a pedal to recognise. Within about a second
    `ViceHook.log` should write `LSW: this is my gearbox: 0x... - 0.9 s after getting in, 27 candidates,
    640 sightings (0 too late to read)`. Press L3 after that line and the gauge should come up at once.
    The two numbers decide what happened if it does not: **candidates** is how many gearboxes the search
    could see at all, and **too late to read** is how many updates the frame could not get to. Zero on the
    second one means the search is complete; a number climbing there while the first stays low is this
    machine putting more gearboxes through a physics step than one pass reads, and the line is what to
    report. Also worth trying: get out and straight back in, and into a different car - every entry starts
    a fresh search, so each should print its own line about as fast.
20. **The gauge belongs to the seat, not to the switch.** Get in a car, press **L3** so manual mode is on,
    then get out while leaving the engine running - drive away from the car if you have to, do not switch
    the mod off. The plate should disappear about half a second after you are out of the seat, on its own,
    with the mode switched back off along with it and every button given back to the game. Get back in and
    one press of **L3** puts it up again. The two things that must *not* happen are a plate standing over an
    empty street, and a control still held back after you are out. If the plate does stay up, the seat is
    not being answered for on this build: the self-check screen's car line says whether LSW has a proven
    handle, and the heartbeat's state field says `settled` when it still believes you are driving.
21. **A motorcycle shifts on its own gear numbers.** Get on a bike, start it, ride away on the automatic,
    press **L3**. The plate should read **1** with the bike rolling in its first gear - not 2, not a dash -
    and `ViceHook.log`'s `manual on` line should read `asked 0, in 0 wanting 0` - the gear it was standing in -
    rather than the `asked 1, in 0 wanting 1` that meant the mod was one index high. Take the gas up, let the clutch out normally, and the revs
    should come up *with* the speed instead of falling away under it. Tap up: it should go into the next
    gear and stay there, and a down tap should come back through 1st to N, since a bike has no reverse to
    find below it. Three readings matter, and they mean three different things.
    **`asking the gearbox`** on the plate while the gear has not arrived is LSW working out what makes this box
    mesh - it is not an error, and it is the wording a ride on a real motorcycle needed: the previous build called
    the same moment `shift stuck` and then went on to reach sixth gear, which reported a broken box that was only a
    slow one. If the box answers one of the four questions, one `this gearbox takes the gear it is sent once ...`
    line names which, and **every tap after that should carry no note at all** - the answer goes out with the order
    rather than being asked again, measured at 13 frames against the 103-106 a ride that has to walk the questions
    takes on this batch's rules (it read 13 against 364 before the countdown rule landed, and the 364 was mostly LSW
    waiting on a shift it had itself asked for). Since batch 13 the answer is also kept for the next
    time this car is driven: the vehicle's section in `LeonidaShiftWorks.ini` gains `ask = N` (0 started a countdown,
    1 ended one, 2 and 3 both with the game's clutch pressed), and getting back in should land the *first* tap without
    the plate ever reading `asking the gearbox`. Getting out and back in is the drive-it check for that - and if a
    remembered answer turns out to be wrong for a box, throw the manual-mode switch off and on, or *Forget a car*, and
    the questions start again from the first. **`gearbox not answering`** is the only wording
    that means LSW gave up: four questions asked, none answered, the box back to the game. The motorcycle's log has
    reached that line on a *downshift* while it was standing in index 5, with the range opened to `3..5`, and that is
    still an open fault rather than a solved one - so tap down as well as up, from speed and from a middle gear, and
    send the lines either way. What to look for alongside them is `clutch pressed N / lifted M` on the heartbeat: two
    numbers that track each other. Before batch 13 both being zero was a normal ride; now a held pedal past the bite
    point should move them, so `clutch pressed 0 / lifted 0` while the gauge shows the pedal down is the one line that
    says the driver's foot still is not reaching the box.
    On a car the two verdict lines carry one more pair - `limiter 4, the game's own 1` means the box's speed ceiling
    was under the gear being pinned and LSW opened it, `limiter 6, the game's own 6` means LSW left the ceiling the
    game had worked out alone. A build before this one wrote the ceiling down to the pin instead, which is the
    difference between a car that shifts and one that stops after a change or two, so both numbers are worth sending
    whether the vehicle obeyed or not.

### One button, one action

22. **Controller input priority.** Eight presses, on the pad, with the game's own bindings left exactly as they
    shipped. Two of the eight lines below are the whole point; the rest are what the fix must not break.
    1. **Upshift without the game upshifting too.** Tap the bound up button. One gear should move, not two, and no
       second game action should fire behind it. Then read the log: the first time a button is proved,
       `LSW: x reaches the game as the key space: LSW takes it while you hold x and gives it back when you let go`
       is what says the press was LSW's alone rather than both.
    2. **Downshift**, the same way, and past first into `N` and `R`.
    3. **Hold the clutch down for ten seconds.** Nothing unrelated may answer - no menu, no handbrake, no camera
       jump. On the default layout **LB** is the clutch, and the layer forwards it as `Tab`, which is the pair
       this press is about - and the one the fallback covers least well: `Tab` is only taken on a frame where no key
       the car is driven with is down, so a left stick pushed forward - the layer's own `W` - declines the ask. If a
       menu still comes up on this press, the setting that fixes it is the layer's, not LSW's: `LB = none` in
       `F:\Gta VI\GTA VI\bindings.ini`, written while the game is closed. LSW still reads the button; the game stops
       being handed the key.
    4. **Steer with the left stick while shifting.** The steering is LSW's never-taken control: it keeps working at
       full rate, and a shift on the same frame still counts as proved.
    5. **Throttle and brake while shifting.** RT and LT stay the game's - LSW reads their travel for the clutch
       model and writes nothing.
    6. **Two of LSW's own buttons at once** - clutch held, shift tapped. Both should land, once each, and the
       log should say nothing about a stuck pair.
    7. **Switch manual mode off mid-press and press the same buttons.** The game must answer them entirely as it
       did before the mod existed: no key held back, no keyboard blanked. The pairs are still being watched for -
       `reaches the game as the key` can still appear, and that is correct, because watching costs nothing - but
       nothing named on those lines is asked for until the mode is back on.
    8. **Unplug the pad, plug it back in** (or switch to the keyboard and back). The buttons come back working,
       the pairs already proved are still proved, and no button is left logically down.
    What "not proved yet" looks like, and why it is not a fault: a button the layer forwards as a mouse button or
    as a pad action brings the log line `LSW: no key follows x: the layer sends it as a pad action, a mouse button or
    not at all, so there is no key for LSW to take and the button keeps reaching the game`, and the self-check screen
    lists that button under *still the game's*. On one live session three bound buttons reached that verdict - `lb`,
    `l3` and `x` - each only after a learning window had opened and closed with no key found, so the alone guard was
    satisfied and the gap is upstream of LSW, and batch 17 stopped trying to close it. Both VODKA levers that could
    have been tested were tested on this build and both are dead ends, recorded in `LIMITATIONS.md` §5: `NativeActions = 0`
    yielded exactly one key, `0x12`, which is Alt and matches `RightStickMouse = Alt` in `bindings.ini` - not the bound
    button; `AutoPadLayout = 0` yielded exactly one key, `0x5B`, the Windows key. The layer synthesizes no keyboard key
    for these buttons at all. `bindings.ini` was restored byte-identical after each test, from
    `F:\Gta VI\GTA VI\bindings.ini.bak-before-nativeactions-0`.
    Between the first press and the second that agrees, LSW takes nothing - a hint is not a pair, and taking the
    wrong key is the one way this fix could stop the car.
    A button with no key behind it is still not suppressed by the *key* route, but since batch 17 it can be suppressed
    by the third route in item 26: the game's own action behind the button, told to the game as disabled by control id.
    Until that action is proved the button keeps reaching the game, and the barren line says so in as many words -
    `...so there is no key for LSW to take and the button keeps reaching the game` - because a line that names only the
    gap makes a blocker that cannot work look like a fault in it.

23. **A gearbox that goes quiet is not a car that went away.** This one cannot be staged on purpose - there is no way
    to *ask* the game to stop answering a box while its driver is still sitting on it - so it is watched for on the
    rides that used to produce the blank plate. What this batch promises instead is what should be seen: the gauge
    keeps the gear it was showing and the word `MANUAL`, the switch stays where the driver left it, and nothing is
    pinned or pressed while nothing is being seen. Past the gone limit - 0.6 s, not four polls - `ViceHook.log` writes
    `LSW: the box went quiet - 0x..., no answer for N.N s, still in the seat. Keeping the car, dropping the aim. N
    times this ride`, and when the box speaks again `LSW: back on the box this ride was driving - 0x..., quiet for
    N.N s.` - the ride is on that same pointer the frame it answers, without a search, and the next tap lands in a
    few frames (13 on the rig, against the 179 the same drive took before this batch). Two things may happen across a
    gap and are correct: the game drives its own transmission while LSW is blind, so the plate can come back showing
    the gear the car was talked into rather than the one that was asked for; and a silence past three seconds is
    treated as the vehicle being gone, which is the right answer for a car that has really been unloaded and the
    thing to report if it ever fires mid-ride. A `times this ride` count that keeps climbing on one vehicle, with no
    `back on the box` line after it, is a box that is not coming back, and that is §13's open fault rather than
    §13b's.

24. **The switch answers the press, and a plate that cannot see says so.** Batch 15's drive, and the one thing in it
    that can be staged: get on the motorcycle that produced the frozen screenshot, and press **L3** the way a stick
    click is normally pressed - down and held for most of a second. `MANUAL` should be on the plate **the moment the
    button goes in**, not when the finger leaves; a second press, held or not, should take it off. If it takes a
    *quick* tap to work at all, the build is not this one. Holding it past half a second will honk and change the mode
    anyway - that trade is §9's, and it is deliberate so the button is never left in LSW's hand.
    Then watch what the plate does when there is nothing to show. If it reads `finding the gearbox`, LSW has no
    transmission in hand and is saying so instead of holding a number; about every eight seconds `ViceHook.log` should
    write `LSW: manual mode is on with no gearbox in hand - N candidates, best score S (needs 60 and a 25 lead),
    waiting on <the gate>; pedal proved/not proved over N samples off by E, the foot moved D, revs spread K over N
    samples, N updates, N lapses`. That line is the whole answer to
    "is it still looking or has it frozen", so send it - and send two of them from the same ride if you can, because a
    score that climbs between the two is a wait and a score that does not is a dead end, and those are different bugs.
    Since batch 16 the line also says **which measurement is short**, and the eight readings mean eight different
    things: `nothing on the road to measure yet` (no candidate on the list), `a gearbox that has stopped answering`
    (the best one is stale, so it cannot be decided on), `N more pedal samples before the pedal can count`, `a lift-off
    wider than 0.40, and the foot has only moved D` (the pedal has never been lifted off, which is the shape of a flat
    foot on a bike), `the pedal to agree with the driver, and it is off by E`, `N more score, and the revs have not been
    measured` or `...the revs are too spread to add any`, and finally `the 25 lead over the runner-up, and it is only N
    clear`. A ride that reads `the foot has only moved 0.00` for a whole session is waiting for a measurement that will
    never arrive, and that is worth reporting rather than driving through.
    The failure this item is really watching for is the one it cannot prove: a plate whose numbers *stop* moving while
    the ride is still going. If revs or the gear sit unchanged for more than a second and the plate never says
    `finding the gearbox`, the ride is being displayed on a box nobody is answering, which is batch 15's fault rather
    than a new one - and the `N lapses` in the waiting line, climbing without a `back on the box this ride was
    driving` line in between, is the number to look at. §13b's open fault is nearby and different: a ride that is
    given up on can adopt a traffic car's gearbox, so a `this is my gearbox` line naming a pointer that was never in
    an earlier `the box went quiet` line, while the driver never left the seat, is that one.

25. **A gearbox that was given up on can be asked again, without the switch.** This one also cannot be staged on
    purpose - there is no way to make a box refuse four questions while its driver is sitting on it - so it is watched
    for on the rides that produced `gearbox not answering` and then worked anyway. What batch 16 promises is what
    should be seen: after that line, **tap a gear**. The actual gear stays pinned in batch 21, the plate shows the
    new manual request, and the questions start over from the first rung - the plate may read
    `asking the gearbox` for a moment, which is correct rather than a regression. Before this batch the only way back
    was the manual-mode switch, which is the report `it says gearbox not answering then goes gearbox unlocked and works
    great after that`: the same box took the same gear 58 s after being given up on, once the switch was thrown.
    Two things follow from the fix and are worth checking. First, a retry that fails again writes `gearbox not
    answering` **a second time** - the log line is not silenced by having been written once, so a repeated verdict is
    evidence rather than noise. Second, the box keeps whatever rung it answered with: if it had unblocked itself before,
    the next change should still land fast and with no note, because the press path deliberately does not throw the
    learned answer away. If a gear press brings nothing back at all - no pin, no note, no log line - that is this
    batch's fault and the frame count in `ViceHook.log` is what to send.

26. **A button the layer sends nothing for is held back by its own game action.** Batch 17, and the one drive here that
    can be staged on purpose, because what is being proved is LSW's own reasoning rather than the game's. Get in, put
    manual mode on with **L3**, then press one bound button - **LB**, the clutch - **alone**: no other pad button in
    hand, and held for most of a second rather than tapped. A tap too short to be a press proves nothing *and* throws
    the watch away with it, so it has to be a real press. Press it a second time. Two presses agreeing on the same
    control are the whole of the proof, and `ViceHook.log` should then carry:

        LSW: lb is the game's "INPUT_..." (0x........, group N) - two presses agreed, so while manual mode is on and
        the button is in LSW's hand the game is told to ignore it

    Three things follow, and each is a promise rather than a hope. **First**, the hold lasts exactly as long as the
    button is in hand and manual mode is on: the ask is re-issued every frame rather than set once, so whatever the
    button does in the game comes back the moment you let go and is kept out while you hold it. That is also why nothing
    can be left logically held - a disable that lapsed with the frame it was made in cannot stick. **Second**, the
    proof outlives the mode: turn manual mode off and on again and the log says
    `LSW: and lb now have their own game action held back by control id while you hold them - two presses of each,
    alone, agreeing on what the game answered for.` instead of asking for the two presses again. **Third**, the
    self-check screen carries a row of its own, *your buttons, kept by their own game action*, which reads
    `none proved yet - press each one alone, twice` until something is proved and then names it.

    What a failure looks like, and why it is a different thing: if none of the names LSW tries answers for the button,
    the log says `LSW: lb: ... - none of the names LSW tried answered` **once** and the button stays the game's. That
    is an honest verdict about a guess that was wrong, not a blocker that broke. The candidate names are a pool of
    fourteen, listed in `LIMITATIONS.md` §9, so a button whose real control is outside that pool cannot be proved on
    this build at all - and that is the first thing to suspect when a button refuses to learn.

    Two costs, both recorded rather than hidden. **Proved control ids are not written to the settings file**, unlike
    the five driving controls, so every claimed button needs its two solo presses again after each restart of the game.
    And the hold only covers buttons LSW has itself claimed; the pedals are never touched, because this build can take
    the accelerator away but cannot put engine torque back.

    One line that is **not** evidence either way, recorded because it was misread once:
    `LSW: the gearbox update is hooked; N of 5 game controls were named before.` counts the driving controls whose
    ids are **saved in the settings file**, not whether the game's control read answers. On a fresh or never-probed
    build it reads `0 of 5` and that means nothing - `[controls]` in `LeonidaShiftWorks.ini` is simply empty. The
    row that does answer it is on the self-check screen, *the game's control calls*, and the five rows under it,
    each with a **find it** action: probe the accelerator and if it gets named, the read is alive and the fourteen
    pad names are the thing to widen; if it says `not answered for`, the read is dead on this build and no
    control-id approach can work at all.

27. **The self-check screen is a screen, not a tail.** Batch 18. The panel used to be appended under the rows of the
    dashboard it was opened from, and the window draws twelve: its first evidence row landed past the twelfth, so
    activating *what this build can prove* changed the title and left the driver reading rows that looked untouched.
    Nothing was wrong with the evidence - none of it was ever on screen. The panel is now the whole list while it is
    open, it opens at the top with the cursor on *the gearbox update*, and **B** puts the driver back on the dashboard
    on the row they came from.

    The drive: open the menu with **View** or **F6** - there is no mouse anywhere in it - move to *what this build can
    prove* and press **A**. The first screen should read, top to bottom: *the gearbox update*, *the game's control
    calls*, then the five controls - *accelerator*, *brake*, *handbrake*, *shift up*, *shift down* - each saying
    `not asked yet`, with a **find it** action under every one nobody has named. Read *the game's control calls* first:
    `answering` means `PAD::IS_CONTROL_PRESSED` resolves on this build and the fourteen pad names are the thing to
    widen; `not available in this build` means no control-id approach can work here and a bound pad button stays the
    game's. Then move to the **find it** row under *accelerator* and press **A**, and press **RT** - the hint under the
    row is *press whatever makes this car speed up*. Naming a control proves the read is alive and puts the blame on
    the candidate names; `not answered for` proves the read is dead and closes the control-id route for good. That is
    the separating test item 26's negative field result left open.

28. **One control answering in both input groups is one control.** Batch 19, and the line that answers item 27's
    open question was already in the log when it was written: `LSW: accelerator: 2 controls moved together, so LSW
    will not pick one`, twice for the accelerator and three times for the brake, with the driver getting at each once
    - `F:\VODKA\mods\ViceHook.log`, 16:45 on 2026-12-17. A refusal like that is proof the game *can* be asked, so
    `PAD::IS_CONTROL_PRESSED` is alive on this build and item 27's negative reading is dead. What refused was LSW:
    every candidate name is tried in **both** input groups, because which group an action lives in is not
    documented, and a game that answers a control without regard to the group answers to both - so one correct name
    was two candidates with one control id, and the tally counted slots rather than controls and called that a tie.
    Only a second **control id** is a dispute now, which is why the count was always exactly 2 for two different
    actions and never 1 or 3.

    Two things changed for the driver as a result. **A probe that answered nothing is written to the log**, so the
    row can no longer be *not answered for* on the screen with nothing behind it:
    `LSW: brake: released - none of the names LSW tried answered`. Before this batch a failed probe left no trace at
    all and could not be told apart from one that never ran, which is what happened to the driver's shift-up
    attempt. **A genuine dispute names both controls**, `LSW: accelerator: 2 controls moved together, so LSW will
    not pick one - NAME in group N, NAME in group N`, which is the line to send when a control is refused and the
    driver needs to say which one the game means.

    The shift-up row needs a different drive than the pedals, and the reason is worth knowing rather than fighting:
    **B is the pad's shift-up button and the menu's back at the same time**, so one press answers the question and
    closes the panel. The panel now says `the question is still open - the panel is closed, so open it again to read
    the answer` when that happens, and the question keeps running - but with manual mode **on**, the layer keeps A,
    B and the d-pad away from the game, so the game never sees the press and no candidate can answer. To name shift
    up: turn manual mode **off** (**L3**), open the panel, press **find it** under *shift up*, and hold **B**. That
    names it only if the game's own shift-up binding is on B as well; if it is not, the log now says
    `none of the names LSW tried answered` instead of leaving the row stuck on *not asked yet*. The pedals need no
    such care - RT and LT stay the game's either way.

29. **LB must not open GTA VI's weapon wheel while it is the clutch.** Batch 20 adds a byte-verified
    filter on ViceHook 0.3.3's game-only SDL/XInput detours, not guessed GTA V control names. `test_padmask`
    checks the first armed read, physical LB in the original/recorded reads, unchanged unrelated buttons,
    packet number, sticks and triggers, failed XInput reads, nested returns, another thread, immediate
    disarm, 250 ms expiry, refusal on wrong bytes and removal/reinstall. `test_input` checks pre-arming,
    modifiers, long-hold release and rebinding; `test_loop` checks interception, menus, exit, passenger
    seat and manual off. None of these proves the live game has consumed the filtered return.

    Fully close and relaunch VODKA after installing. Enter a vehicle, press L3 once, then hold LB while
    using RT and steering. The clutch must react and the weapon wheel must stay closed. Release LB,
    turn manual off with one L3 press, then hold LB again: the game's normal action must return. Check
    `ViceHook.log` for `LB game-read mask installed` followed by `LB masked on game reads`. If there is
    only an unavailable line, the build refused safely; if installed but never masked, the live input
    path or arming condition has not been verified. Do not call either situation fixed.

    Six deliberately broken variants were rejected by assertions: returning physical SDL LB, clearing
    the wrong XInput shoulder, a claim that never expires, arming only after the press, masking with
    manual off, and using the seat's exit grace period instead of its immediate driver answer.

30. **An unanswered shift must not return to automatic.** Batch 21 cancels the rejected request and
    holds the actual engaged gear after all four questions fail. In a fresh session, leave manual mode
    on after `gearbox not answering - holding gear`: the gear must remain held, with steering, camera,
    RT and LT unaffected. Press the next gear once to retry without toggling manual mode; a second
    failure must return to the actual-gear hold. Neutral must still work. Turn manual off with L3:
    normal automatic shifting must return. The successful `gearbox unblocked` path must remain unchanged.
    Check the log for `manual mode is holding its actual gear`, followed by the held gear and range.

    Host verification passed all ten suites and 1,449 assertions. Eight broken variants were rejected
    by assertions: dropping the failed pin, retaining the rejected gear, clamping the actual gear,
    releasing the game shifter on failure, holding the failed timer, preventing the next-press retry,
    keeping the failure verdict in neutral, and failing to release limits on manual off. Sources were
    restored and the full suite rerun before building. Installation and live verification remain
    pending while VODKA is running. An unknown, unreadable or genuinely lost gearbox remains the
    separate limitation in `LIMITATIONS.md` §13; these checks do not prove control over such a box.

31. **X/B game actions and changing cars.** Batch 22 extends the measured LB filter to X and B.
    `test_padmask` checks each mapping separately, the combined mask, raw SDL/XInput preservation,
    replaced claims, unknown-bit exclusion, expiry and disarming during an original read. `test_input`
    checks raw shifts, independent hold-through windows, modifiers, rebinding and keyboard selection.
    Rig P verifies that a masked B does not also blank A and the d-pad as a group, and that menus,
    interception off, passengers, leaving the seat and manual off release the entire mask.

    `test_nat` verifies confirmed exit clears the entity/model/speed, new car adoption, immediate
    same-model switches with different two-cell entities, old-snapshot rejection, stale last-vehicle
    refusal and the seat veto. Rig Q keeps both gearboxes running: switching cars releases the old
    aim and original range, retains manual mode, selects the new gearbox from fresh evidence and
    uses its own seven-index ratio map. After an exit, one fresh L3 press activates the next car.
    Existing remount cases now supply fresh pedal evidence rather than assuming the old aim survives;
    saved response rungs and short seated gearbox lapses still pass their original regression checks.

    Ten suites and 1,496 assertions passed. Ten deliberately broken variants were rejected by
    assertions: wrong X/B XInput bits, wrong X SDL index, ignored lease expiry, manual-off masking,
    collateral B group blocking, stale current vehicle, retained exit identity, retained exit aim and
    issuing the old switch-frame snapshot. Exact source bytes were restored and hashes verified,
    then all suites passed again and the combined plugin built without warnings. The build includes
    batch 21's failed-shift hold; installation remains pending because VODKA is running.

    After safe installation, press L3 in a vehicle and tap X/B while driving: their LSW shifts must
    work without the game's secondary actions. Steer, look, accelerate and brake throughout. Turn
    manual off and verify the game gets those buttons again; default X/B holds past 250 ms still pass
    through by design. Switch cars, press L3 once after a real exit, and verify the new car and gearbox
    in the log. Direct confirmed switches retain manual mode. Fresh gearbox pedal evidence is still
    required; no host test proves finder latency or the new X/B suppression in live GTA VI.
    Look for `LB/X/B game-read mask installed`, `x masked on game reads`, `b masked on game reads`,
    `driver changed vehicles` and a new `this is my gearbox` line. The player already confirmed
    batch 20's LB manual-on behavior, with actual masked SDL/XInput reads in the log.

32. **Recent, time-aligned pedal evidence.** Batch 23 keeps the latest 64 independent pedal polls,
    limited to three seconds, instead of averaging every error since discovery. Tests cover recovery
    after 600 mismatched polls, recent travel expiring under constant throttle, time expiry, duplicate
    physics samples, tied traffic responses and reset. The physics ring atomically snapshots the
    published driver demand and sample clock; bridge tests prove later input cannot rewrite an earlier
    sighting and that zero and unavailable demand remain distinct. Verified game pedal readings are
    preferred; the connected pad's binding includes a fully released trigger when no control is known.

    Rig R has 34 gearboxes, no known accelerator control and no speed native: held throttle refuses
    selection, then a lift identifies the player's gearbox in nine frames (0.15 s in this host model).
    This is not a live GTA VI latency guarantee. Existing seated silence, manual-off, failed-shift hold,
    vehicle changes and LB/X/B/F6 tests pass. The integration executable reserves 4 MiB of stack because
    it instantiates many complete ride fixtures together; the actual plugin has one global loop.

    All ten suites passed 1,521 assertions. The combined plugin was built and installed into VODKA
    with both processes confirmed closed and matching source/destination SHA256
    `deb2ebac7a47154da93c8a4ffd2b2a42fbbdc14d2408662b62a7f1a1745dee7f`.
    The previous ASI and settings are backed up in `build`; only the saved menu shortcut changed from
    F7 to F6, with clutch LB and all other settings retained. Live X/B suppression, F6, vehicle switching,
    failed acknowledgement hold and finder latency remain to be checked after relaunch.

33. **Preserve the game's shift countdown.** Batch 24 removes `F_SHIFT_TIMER` from ordinary held
    clutch/gate restoration; the original timer is still returned when the hold ends. Repeated physics
    updates and republished orders cannot restart the same timer question. An unconsumed injected timer
    remains distinguishable after its pulse, and another timer or wanted gear rearms the question.
    Queued gear taps survive waiting on a game-owned shift; stall logic requires actual engagement of
    the requested gear, preventing an unanswered request from endlessly resetting the handshake.

    A new real-detour fixture requires multiple physics ticks to mesh. Before the fix, six bridge
    assertions failed; the valid pending-stall regression failed two assertions. All now pass. Rig S
    traverses all motorcycle gears in both directions on four combinations: commanded clutch needed
    or not, with one or four physics updates per poll. Later shifts finish within 60 polls; settled
    gears stay pinned with their countdown finished, clutch released and drive restored. Tests also
    cover interrupted shifts, original nonzero timers, unconsumed kicks and manual-off restoration.
    The fixture's 1/120-second tick is a host model, not exact reconstructed game countdown code.

    All ten suites passed 1,662 assertions. The combined plugin built without compiler warnings and
    was installed with both VODKA processes confirmed closed. Build and installed SHA256 match:
    `c3747e3d52f414b93a7868f336a32c7ca37e033ab1c6b16079426002f59b7956` (388,096 bytes).
    `build/ShiftWorks-pre-batch24-deb2ebac7a47.asi` and `build/LeonidaShiftWorks-pre-batch24.ini`
    preserve the previous deployment; the saved settings remain byte-identical.

    The preceding live batch 23 log confirms LB/X/B masked game reads and initial identification in
    3.7 and 1.9 seconds, but also confirms failed gear requests and an endless stalled mid-shift.
    Batch 24 has not yet been exercised in GTA VI. Release remains blocked until live up/down shifts
    engage and hold across the gear range without lost drive, stuck clutch or endless asking, and
    manual off/exit returns the gearbox and unrelated controls to the game. No release was published.

34. **Ask the box the way the gearbox that works answers.** The batch 24 log settled what the live
    box does with an order: nothing. Not one LSW-authored gear meshed while the driver's gear sat
    inside what the box already allowed - every change the gauge celebrated was the game's own
    controller reaching its own choice through LSW's merely-permissive window, and when the game ran
    out of its own reasons, the notes turned to "asking the gearbox" forever. The playtested reference
    build asks a different question: both limits closed on the chosen gear for the length of one
    update, its range handed back at the update's return. The end-of-update clamp does the rest - the
    box shifts because the window it just lost told it to, not because a stranger is holding the door.

    Batch 25 implements exactly that. The sim marks any honest shortfall (box in one gear, driver in
    another, drivetrain closed, not neutral, not grinding) with `askPin` and a window closed to the
    chosen gear; the bridge writes it and, at the return of that update only, puts the box's own
    limits back - never its `F_WANTED`, never its countdown, both of which belong to the shift the
    ask just started. The fake box gained the `onlyClosed` personality that models the live evidence:
    it records orders through an open window and meshes only when both limits close on the gear.
    Releasing a hold hands back the gear the box is actually standing in: `F_ENGAGED` is the one
    field LSW never writes, and a release that restored a remembered `F_WANTED` instead turned out -
    in tests, on the rig that first caught it - to resurrect an order the game had moved past.

    `test_bridge`'s new section proves the mechanism one update at a time: a span order on the
    meshing box records and does nothing more, a closed ask meshes, its limits are relearned from
    the box and handed back, `F_WANTED` and `F_SHIFT_TIMER` survive untouched, and pin-fighting
    statistics stay silent through asks. `test_loop`'s new rig drives an `onlyClosed` box through
    four upshifts and three downshifts: the first change meshes one poll after it is ordered, no
    note ever says "asking the gearbox" or "not answering", and switching off hands the full range
    back with `wanted == engaged`. Deleting the ask (`if (false && shortBox)`) fails ten checks,
    including every rig-T arrival - the suite now depends on the mechanism, not its paperwork. Two
    cached-keyboard checks asserted the pre-ask timing (the box *not yet arrived* within 40 polls)
    and now assert relative motion instead, which is what the keyboard carry-over is about.

    All ten suites passed 1,696 assertions. The combined plugin built without compiler warnings and
    was installed with both VODKA processes confirmed closed. Build and installed SHA256 match:
    `92af46426af820152c25da50ace613fa28dab69058402d529d16430b8f535648` (388,608 bytes).
    `build/ShiftWorks-pre-batch25-c3747e3d52f4.asi` and `build/LeonidaShiftWorks-pre-batch25.ini`
    preserve the previous deployment; the saved settings remain byte-identical.

    The host rigs still cannot prove the live box answers the ask the way `onlyClosed` does - they
    prove the mod asks correctly and hands back honestly. Release remains blocked on one live drive:
    repeated shifts that arrive when the gauge says they arrived, no "asking the gearbox" between
    them, and the gearbox returned to the game intact on the switch.

35. **A shift the game starts is a shift LSW must not finish writing over.** The batch 25 drive
    answered the open question and raised a sharper one. The closed ask reached the live box: the
    heartbeat showed `asking the gearbox - asked 1, in 0 wanting 1, allowed 1..1` - the game's own
    clamp had taken the gear number and the box had begun its own countdown, which is `mid-shift`
    and the first time a live transmission ever moved on what LSW wrote. It then sat in that
    countdown for over four seconds per attempt without ever meshing, spent the ladder, and handed
    the box back at `gearbox not answering - holding gear` - which is what the driver felt as "still
    asks gearbox, doesn't respond, holds the previous gear".

    The reference explains the stall. It never writes the torque path: the box shifts because "the
    game's own shift goes through 3 and 4", its own drive state and clutch fields, run by its own
    update. LSW's hold restores its own gate numbers at the entry of every held update and
    re-asserts them at the return, so every frame of the live countdown was the same shift starting
    over again. Batch 26 makes an outstanding ask quiet: `orderFor` hands the ask frame its limits,
    the limiter's widening, a ladder kick and the pedal's press - and no `wanted`, no drive state,
    no clutch float; the bridge skips the entry gate restore while the ask sequence runs (the first
    ask frame still hands the box its own numbers, before its sequence exists), writes the window
    and nothing else at the return, and counts a press-lift without performing the write it would
    be stomping. The heartbeat gained `the game left drive state %d cut %d clutch %.2f`, so the
    next session can see the box's own sequence surviving rather than infer it.

    `fake_game` gained the seventh personality to fail the old code for the right reason:
    `liveShiftUpdate` starts its change on the closed window, runs the countdown only while the
    numbers it left the torque path are still standing, and counts every overwrite as a restart -
    forever mid-shift, never meshed, exactly the log. Rig U drives it end to end: the first
    upshift arrives through the box's own countdown with `liveRestarts == 0`, the mesh lands with
    the game's completion write (state 4, clutch 1.0), three more upshifts and three downshifts
    follow, and switching off hands back the full range with `wanted == engaged`. Mutating the fix
    away - restoring the entry gate over the ask and the ask frame's own writes - fails ten rig U
    checks; restored, they pass.

    All ten suites passed 1,716 assertions (loop 629). The plugin built clean and installed with
    both VODKA processes confirmed closed: build and installed SHA256 match at
    `326595d81892d9a75fcf6f56fce5d9fbe3ea3895009c92589f065a081b1b1020` (388,608 bytes),
    `build/ShiftWorks-pre-batch26-92af46426af8.asi` preserves batch 25, and the saved settings are
    byte-identical. What remains unproven is the same remainder as before, narrowed: the model box
    is built from the live log's shape, and whether the real game completes its own countdown once
    nothing overwrites it is a question only the next drive answers - the new heartbeat field is
    written to say which way it went.

36. **The gauge stands up beside the radar, and the pedal knot is written down rather than untied.**
    The driver asked for the plate to move to the side of the map with the bars running up and down and the
    gear over them. The screenshot came back as a 1:1 crop of the bottom-left 499x333 of a 1920x1080 frame -
    the plate's own measured 310x40 px matched the geometry the config computes, which pinned the crop to
    screen (0, 747) - so the radar's box is measured rather than guessed: x 0.0146..0.1714, y 0.8056..0.9731.
    **Those two spans are the crop's best guess and batch 28 corrected them** off a full frame: the map runs
    x 0.0167..0.1735, y 0.8193..0.9741 (item 37).
    The dash silhouette in `gaugeOf` is now one column placed at x 0.1774 with its head on the map's top
    (bottom anchor y 0.9296): the gear band, the two bars side by side under it, the rev count, the mode sign,
    and a refusal band that widens the plate only while there is something to say. `drawGauge` fills a bar
    upward when it is taller than it is wide and to the right when it is wider, so the strip silhouette keeps
    its own shape and one function draws both. `cfg::kHudLayout` went to 4, which is how a saved file gets the
    new home and size while the driver's element toggles stay exactly where they set them. `test_ui` gained
    the two things that make this a checked layout rather than a taste: the bars stand up (`h > w`), and the
    default plate is clear of the radar's right edge and inside its height. The suite is 1,718 assertions,
    all ten green, and the build installed as `e90deb692a270bd7776efbf67418b3e7fc50ade3b972e9d4a4a95b839db3a02f`
    (388,608 bytes) with `build/ShiftWorks-pre-batch27-326595d81892.asi` keeping batch 26.

    The same message asked for the clutch hold to be halved, and that change was written, measured and taken
    back out. Dropping `torque_ >= 1 - clutchNeeded` from `shortBox` - so the closed window is asked whether or
    not the pedal is down - fails 17 loop assertions and 3 sim ones, and they are not incidental: an ask frame
    writes two limits and nothing else, so a shift made with the clutch in stops carrying LSW's own torque
    path, and the stall, the dump, the spanning window and the keyboard shifts all go with it. Halving
    `clutchNeeded` on its own cuts the other way as well - it makes the standstill acceptance shallower and the
    window in which the box is asked at all narrower. Both were reverted; the default stays 0.55. What the
    investigation established is recorded in the comment above the press section in `lsw_sim.cpp`: a driver who
    holds the pedal while tapping a gear gets nothing asked of the box, because the pedal switches the asking
    off and hands the shift to the plain order - the shape batch 25 watched a live box refuse. Fixing the feel
    properly means deciding which of the two paths owns a shift made with the pedal down, and that decision
    belongs after the batch 26 drive, not underneath it.

37. **The column is sized by the map, and the refusal stands outside it.**
    The next screenshot came back as a whole 1919x1079 frame with the driver's verdict on it - *a little bulky, and
    it is not lining up with the map*. Both were true, and the frame said by how much. Measuring a HUD element's own
    pixels is not a colour problem: a bounding box over "turquoise-ish" swallowed the plate's own dark-teal bars and
    reported the map's right edge at 0.2413, and a box over "dark-ish" swallowed the dim parking lot and reported
    x 0. So the map's box was taken by run-length along named rows and columns instead, which put it at
    **x 0.0167..0.1735, y 0.8193..0.9741** - 0.1568 wide, 0.1548 tall, and item 36's crop-derived numbers retired.
    Against that, the shipped plate was 0.102 wide with its head 0.033 above the map's top and its foot 0.044 above
    the map's bottom: floating, and three times as wide as it needed to be. The width was the refusal sentence -
    folded into the plate in batch 27 - and because the bars are centred, that sentence also *moved* them about
    0.03 sideways every time the mod had something to say.

    `gaugeOf`'s dash branch is now sized by the radar rather than by its own contents: `kRadarRight`, `kRadarTop`,
    `kRadarBottom` and `kRadarH` are the reference the column is parked against, the plate is ~0.035 wide, its foot
    sits on the map's bottom and the bars stretch to make it exactly as tall as the map. The sentence went outside,
    into its own band beside the plate, measured with the overlay's own width callback, given its own background and
    clamped back into the frame. `cfg::kHudLayout` is 5 and the defaults moved to x 0.1800 / y 0.9741, so a saved
    file gets the new home and silhouette while the driver's element toggles stay put.

    Writing the test found a bug in the first cut, which is the argument for the assertion staying. The bands were
    placed *before* the bars were stretched, so once the bars took the spare height the rev count landed inside
    them; `with actual air between the number, the two bars and the lines under them` failed on the first run.
    `gaugeOf` now settles the heights in one pass and places in the second, and the same check is what keeps that
    ordering from being undone. The suite is 1,720 assertions, all ten green, and the build is
    `4f8079ca7ee67631d05a6f76914806f7e752a71a1e558776fddaba43380317f9` (389,120 bytes) - **built, not installed**:
    the VODKA host and launcher were both running when it finished, and a loaded ASI is never swapped under a live
    game. `build/ShiftWorks-pre-batch28-e90deb692a27.asi` and `build/LeonidaShiftWorks-pre-batch28.ini` hold
    batch 27 as it stands. Whether the plate now lines up is still a screenshot's question, as is everything else in
    this item: the geometry is measured against a real frame, but the frame it will land on is the driver's own
    minimap size, which is a slider.

38. **Reverse was never ordered, and neutral was never apart.**
    Four reports came in after the batch 27 drive, and two of them were the same fault the driver had already
    described in other words. *Reverse isn't working, it just hangs.* The live log had it:
    `14:33:42 LSW: reverse - asked 0, in 6 wanting 1, allowed 0..6, 0.0 m/s` - LSW had picked the gear and the box
    had never been told to want it. Reading `shortBox` explained why: the closed ask - the only write a live box
    was ever watched obeying - requires `selected_ >= firstGear(gears)` **and** the clutch out, and reverse is a
    car's index 0 taken at a standstill with the pedal held down, so it failed both and fell back to the plain
    standing order. That is the same wall as the `hold in the clutch too long` report, and it is why reverse looked
    broken when every forward gear looked merely slow. The exception is confined to the dog gear: when the gear
    the driver picked *is* the box's reverse, the ask runs and closes `[reverse, reverse]` for the update, which is
    what makes the game's own clamp set the gear. Forward shifts, the grind and the standstill rule are untouched,
    and §13's wider question - which path should own a shift made with the pedal down - stays open on purpose.

    *In neutral the car moves a little when stopped, and the brake acts like the gas.* In neutral LSW cut its
    torque and left everything else alone: the box still sat in first with the game's own clutch closed, and
    `pinRange` still dropped the floor to reverse whenever the car was standing in first - which is exactly the
    state a stopped car creeps from, and a window the game's brake-to-reverse detent can walk out of gear on its
    own. Neutral now opens the game's commanded clutch as well as gating the torque, and its floor stops at the
    gear the box is in. `test_sim` gained both, and a mutant that removes them fails those two checks and nothing
    else (`build/_mut29.out`), which is the evidence the checks are load-bearing rather than descriptive.

    *The gear field in automatic is a dash - make it an A*, and *the clutch dump has a delay, I want it instant*.
    The dash was `Display::kOff`, which is also what the plate prints when manual mode is on and there is no
    gearbox yet, so the change is guarded on `live.manual`: `-` still means "nothing to report", `A` means the
    game is picking gears. The dump held the drivetrain apart for `dump_hold`, clamped to at least 0.05 s inside
    the sim and to at least 0.1 s on the menu row, so a driver who wanted none of it could not get there; the floor
    is gone from both and the row reaches 0.00. `dump_hold` keeps its 0.5 s default for now, because a saved file
    carries the driver's own number - the ask was for this driver's setting, which is written at install rather
    than shipped as everyone's default.

    The suite is 1,722 assertions, all ten green, and the build is
    `5fbfdaee034fb446c92ba8897c8033aea210b0498b6b7b2b39f2b9232225d45a` (389,120 bytes). It carries item 37's gauge
    as well, and it is **built, not installed**: the VODKA host and its launcher were still running when it
    finished. Nothing in this item is proven by a host test in the only way that matters here - whether reverse
    takes in the car the driver is actually sitting in, whether a stopped car in N still creeps, and whether the
    box obeys a closed window on index 0 the way it obeyed one on a forward gear. All three are the next drive.
    (Superseded on the deploy question by item 39, which went onto the driver's machine.)

39. **Both screens are rounded, out of bands, and the last two batches are installed.**
    The overlay draws rectangles and nothing else, so a rounded corner has to be built: the body of the shape in
    one box and a few rows over each end whose inset follows the arc (`roundFill`, and `roundPanel` where a
    border is wanted, since four straight lines around a rounded body would only put the corners back). Two
    things about this frame make it not just a matter of picking a radius. The coordinates are shares of the
    frame separately per axis and a frame is wider than it is tall, so a radius given as one number would be a
    visibly flatter curve across than down: it is measured vertically and divided by 1919/1079. And the fills
    carry alpha with nothing to erase into, so the shape is built additively rather than cut out of a square.
    The plate, its two bar tracks, both bar fills and the refusal pill use one radius; the menu's panel, the
    section tab under the cursor and the picked row use a slightly larger one. `stroke` is gone with this - the
    border it drew is now the outer band of the same silhouette - and the panel rect moved into `menuPanel()` so
    a test can measure the real thing instead of repeating the numbers.

    `test_ui`'s recorder keeps the boxes it is given now, not just their count and bounding box, because a
    silhouette is the only thing here that can be proved without eyes: seven new checks say the rounded panel
    still occupies the rect the layout computes, that its sides still reach it mid-span, and that none of its
    four corners is filled - and the same for the plate. A mutant that makes `roundFill` draw a plain box fails
    exactly the two corner checks and nothing else (`build/_mut30.out`), which is the proof the other five are
    not quietly doing the same job. Cost, measured with the prints then removed: a whole menu frame is 39 boxes
    and a whole gauge is 45, against the 4 and 6 this replaced - drawn on the overlay's own thread each frame,
    and nowhere near the band where a frame would notice.

    Suite: **1,729 assertions, all ten green** (`build/_all30b.out`), and the build is
    `5a1fd0b3e2662aaa6c0039ca324f782e4d3e18292004c1c97f9036422ad4782c` (389,632 bytes). The VODKA host and its
    launcher were both closed when it finished, so it is **installed** - the batch 27 file it replaced is kept
    at `build/ShiftWorks-pre-batch30-e90deb692a27.asi` and the settings at that moment are
    `build/LeonidaShiftWorks-pre-batch30.ini`. Building it a second time to check gave a different SHA256, and
    the two files differ in four bytes: the link-time timestamp, twice (PE header and debug directory). Same
    size, same code - which is worth writing down because a hash that moves every build is the reason an
    installed file has to be compared to the one that was tested rather than to a number in a document. That carries item 38's reverse, neutral and `A` as well, so none
    of those three has been seen in the game yet either: reverse taking from a standstill, a stopped car in N
    holding still, and the corners and the column reading as part of the HUD are all the next drive.

    Item 38's other ask was answered at install rather than in code. `dump_hold` in `mods\LeonidaShiftWorks.ini`
    is written to `0.0` for this driver, because that is what they asked for and the file is where their own
    number lives - the shipped default stays 0.5, so nobody else loses the half second. The live file was diffed
    against the backup taken a minute before: one line changed, every binding, key and toggle intact. A dump set
    to nought means the drivetrain comes back together on the frame the pedal lifts, and whether that reads as
    instant or as a jolt is the driver's to say, not a host test's.

40. **The plate's curves are pictures now, and the plate is a dashboard.**

    Two asks arrived as one change. The first was the shape of the thing: a reference picture of a dashboard plate -
    gear, revs, speed, an H-gate, a mode sign - with the constraint that it be exactly the minimap's width and never
    sit on top of the minimap. So the column became a plate the same size as the map, standing to the right of it:
    the gear in a capsule on the left with the pedal's travel under it, the rev figure over its bar across the middle
    with this car's own gate drawn under that, the speed in a panel and the mode pill down the right. A column the
    driver switched off now gives its share of the width back to its neighbours rather than leaving a hole. The
    driver's saved `x`, `y` and `scale` were left exactly as they were in `mods\LeonidaShiftWorks.ini`
    (0.1774 / 0.9296 / 0.8) - the plate moved, their placement did not.

    The second ask was the one that could not be met with rectangles: *genuinely* smooth, not more bands pretending.
    That is a host question before it is a design question, so it was answered from the export table of
    `mods\ViceHook.dll` rather than from the docs' impression of it: 0.3.3 gives a plugin `drawRect`, `drawText`,
    `createTexture`, `drawImage`, `blockGameInput`, `getPadState`, `nativeCall`, `logLine`, `spawn*` - twenty-seven
    names, and no `drawPoly`, no `drawLine`, no `beginMask`. Those three arrive in 0.11.0. On this host the only
    thing that can carry an anti-aliased curve into a frame is a PNG. `tools/make-chrome.py` bakes twenty shapes -
    the plate's frame, a pill's end facing each of four ways, a lit bar's cap facing four ways, a panel's corner
    facing four ways, the same corner filled instead of ringed, a straight run of glowing edge each way, and a disc -
    in eleven colours, 220 files, 3.2 MB, drawn at eight times the size they are displayed at and pulled down with
    Lanczos so what reaches the screen is a curve that was computed once, not one that was approximated per frame.

    Eleven colours and not eight because `drawImage` has no tint: a magenta rail and a cyan rail are two pictures,
    and a colour with no file has no picture. Eight is the palette a colour row cycles through; the other three are
    what every settings file written before the palette existed already holds, and a settings file is not something a
    mod gets to repaint on its own - this driver's own `[hud]` block is one of them.

    Three bugs showed up only in the offline render, which is the reason it exists. `pillPanel` looked its ring caps
    up and then never drew them, so a capsule had smooth ends in the code and square ones on screen (33 pictures a
    frame became 37). The default plate colour, `0A0C10`, was outside the bakeable set, so `solidPanel` declined and
    the dark inside a smooth border was still a staircase - the default is `121417` now, one of the eight, and the
    shipped default and the baked set are only allowed to disagree when a test says so. And the filled corners
    needed their own tiles: a border baked to remove a stair-step is worth nothing if the body behind it puts the
    step back just inside the neon.

    A fourth came out of the contact sheet rather than the plate. `neonRect` laid its straight runs down with
    `across(side - rad)` as their thickness - the conversion that turns a down-screen distance into an across-screen
    one for a *width* - so a lying edge was 1.78 times thinner than the corner it joins, and a panel read as a tube
    at its corners and a hairline along its sides. The margin is already measured down the screen, because every tile
    is square in pixels; converting it was the bug. `test_ui` now pins it: a strip's extent across the panel is
    28/54 of the corner tile it meets, which is the baked tile's own proportion, and putting the old conversion back
    fails that one check and no other (`build/_mut31.out`). No bounding-box assertion in this file could have found
    it - the strip was inside the panel either way.

    Whether a given machine is actually getting pictures is now something the driver can read rather than guess,
    because a host that will not composite a PNG and a mod that never asked look identical from the seat.
    `ui::curvesBaked()` reports the count for the last gauge frame, the self-check screen prints it as
    "N pictures on the last frame" or "stacked rectangles", and it is folded into the menu's structural key so the
    row refreshes when the answer changes. `test_ui` asserts both ends of it: that the recorder's own count of
    `drawImage` calls equals what the mod claims, and that a frame with no chrome to ask for claims nothing.

    Suite: **1,752 assertions, all ten green** (`build/_all31.out`). The recorder's frame budget moved with the
    design - 294 rectangles of bands, against 146 rectangles plus 37 pictures for the same frame with the chrome
    present. `tools/inspect-chrome.py` gained the row the plate needs to be judged on: a body and a border assembled
    the way the layer assembles them, and the same corner at three times with no interpolation. The shipped file is
    `412,160` bytes, `c877ba6215d18655c2cd1d44b3dd54d7e0f2c55501a910a762f7deaf80af8ff4`.
    The host and its launcher were closed, so it is **installed**, with the batch 30 file kept at
    `build/ShiftWorks-pre-batch31-5a1fd0b3e266.asi` and the settings at that moment at
    `build/LeonidaShiftWorks-pre-batch31.ini`; the 220 PNGs went to `mods\lsw-chrome\`, which is where the loader
    looks for them, beside the `.asi`.

    What is still not proven is the host, not the geometry. The picture above was an HTML render of the recorded
    frame (`build/_preview.html`), which shows the layout and the curves the code asked for and says nothing about
    how ViceHook blits alpha, how it resamples a 108-pixel tile down to thirty, or what happens when a frame wants
    twenty of the SDK's sixty-four decode slots. The last one is the live question to watch: the ids re-decode when
    drawn again, and if that turns into churn the plate will flicker rather than fail. So the next drive has four
    answers in it - the self-check row's count, whether the pill ends are round in motion as well as in the preview,
    whether anything stutters, and item 38's reverse, neutral and `A`, which this build also carries and nobody has
    seen in the game yet.

41. **The gate is four rails wide, and the plate is the picture that was handed over.**

    The mockup arrived twice: once as a screenshot and once as the HTML, CSS and JavaScript it was built from, which
    is the better of the two because it states its own numbers. That source went to `build/_uiref/` and the plate was
    measured off it - the border's weight, the radius, where the header sits, the four colour stops the tach walks
    through, the size of the gear digit as a share of the plate's height. Three of those stops are colours, and
    colours are the driver's to set, so `[hud]` gained a third accent next to the two it had (`violet`, defaulting to
    `9D5CFF`) and the menu's colour row gained a fourth entry. The plate's frame wears it, the mode sign wears it, and
    the middle of the tach ramp is it rather than a mix of the other two, because a straight mix of cyan and pink runs
    through grey.

    The gate is the part that was wrong, and it took the driver to say so: *put reverse in the empty line, don't keep
    adding lines in*. Seven forward gears had become five columns, because the fifth one existed only to hold the dog
    gear. Now two forward gears go to a column and a box with an odd count leaves its last column's lower hole empty -
    and reverse drops into that hole. It only gets a column of its own when every column is full, which is an even
    count or a box the layout had to cut short, and a motorcycle, which reports no reverse at all, gets neither. So a
    seven-speed reads `1 3 5 7` over `2 4 6 R` in four rails, and neutral is the socket resting in the column that
    carries third and fourth, between the two rows. `live.gateGears` is what drives all of it, so the pattern is this
    car's own and the test fixture moved to seven speeds to say so.

    Two things about the bake came out of looking rather than testing. The tube was four 1080p pixels wide, which on a
    301-pixel plate is twice the weight the mockup's borders are drawn at; `tools/make-chrome.py` now bakes it at two,
    and all 220 files went out again. And a colour the bake does not carry is not a colour the plate can wear: tinting
    a well by mixing two of the driver's accents produced a hue with no file behind it, `chromeId` returned -1, and the
    whole capsule fell back to bands - a teal stair-step where a smooth pill should have been. Every shape that needs
    a curve therefore has to be asked for in a colour the bake holds, which is a rule the code now follows and the
    reason the wells wear the plate's own dark rather than the mockup's violet cast.

    That cast was tried, and it is gone. The reference's plate is lit from above by a radial gradient with no edge to
    find; this host gives a rectangle a colour and four corners and nothing else - no gradient, no mask, no alpha ramp
    across a shape. Three stacked bands of a violet mix were laid under the wells as the approximation, and the driver
    found the seam inside a minute: *why's there a purple box around the rpms*. Sampling the render said why - the
    plate read `30,27,43` at one height and `19,21,24` twelve pixels later, which is not light falling off, it is the
    bottom edge of a rectangle. Flat bands cannot fade, so a gradient made of them is a set of boxes no matter how
    gently each one is tinted. The wash is deleted, the plate stays dark, and the violet lives in the frame, the
    hairline and the rule, where each of those three already had an edge to sit on. The lit-from-above look is now
    item 41's remaining honest gap and it belongs to #89's fixed-art path: a gradient is a picture, not a shape.

    A third bug was in the layout and only the render showed it. The header rule was placed at a hardcoded 19% of the
    plate's height while the wells started at 11.6% of it, so the line ran straight through the gear number and the
    speed, and the captions above it sat half on top of the plate's own border. Both now come out of one band,
    `Gauge::head`, which `gaugeOf` cuts across the plate's top and `drawGauge` closes with the rule. Three checks pin
    the band: that it is the plate's top and no deeper than a row of words, that it closes above both wells, and that
    the rev figure uses the same strip.

    Then the driver asked for the words *in* the shapes rather than above them, and the band turned out to be the easy
    half. `caption` now writes the word along the inside top of its own well and hands back the room left under it,
    which is the box the number is centred in. The order had to flip: a well paints a body, and a body painted after
    its label hides the label. That costs height, so the gear capsule went from 64% of the plate's body to 74% and the
    speed panel from 60% to 64%, with the pedal bar and the mode pill moved down to pay for it - three lines inside a
    panel eighty pixels tall is not something you get for free. The header strip is the revs' line now, alone under its
    rule, which is a plainer top row than the mockup's and the one trade the ask made. Four checks pin the move: that
    GEAR lies inside the capsule's own box on all four sides, that the number is under the word and still above the
    capsule's floor, that SPEED lies inside the speed panel, and that neither word is left up in the header.

    The preview could not be looked at in a browser this time - the host reported no visible surface - so
    `build/_render.py` composites `build/_preview.html` with PIL instead: every recorded `drawImage` resized and
    alpha-blended, every rectangle pasted, every label set in Segoe UI at the size the frame asked for. It is the same
    list of calls the game receives, drawn by something else, which is exactly why it catches what a bounding-box
    assertion cannot.

    Suite: **1,760 assertions, all ten green** (`build/_all7.out`). Three files came out of this item, and the frame's
    cost moved once: 338 rectangles when no chrome loads and 160 rectangles plus 51 pictures when it does, which is
    what batches 32 and 33 shipped; dropping the wash took the baked frame to 157 rectangles and left the pictures
    alone, still inside the 360-rectangle budget the seven-speed gate would have broken on its own. Batch 32 - the
    gate, the accents, the thinner tube - is `414,720` bytes, `4f5c507dfdddf2a36134ae2e62d98cbcd6eaf4a6aa471b9c821055958eae05c9`;
    batch 33, with the words moved into their wells, is `415,232` bytes,
    `cdf0e369d2a8c017529cb3abdd48fa9334273d5957c712bd973ea9b09836f295`; batch 34, with the wash deleted, is `414,208`
    bytes, `22aa7f800b5f798e631deefcf0aeb6413321b17e6bf78b7f14f989cf6f6f13a3`, and is what is installed. The host and
    its launcher were closed for all three. Batch 31 is kept at `build/ShiftWorks-pre-batch32-c877ba6215d1.asi`, its
    settings at `build/LeonidaShiftWorks-pre-batch32.ini` and its 220 sprites at `build/lsw-chrome-pre-batch32.zip`;
    batch 32 at `build/ShiftWorks-pre-batch33-4f5c507dfddd.asi` and batch 33 at
    `build/ShiftWorks-pre-batch34-cdf0e369d2a8.asi`. The re-baked sprites went over the old ones in
    `mods\lsw-chrome\`, which the byte-for-byte check confirms.

    The driver's `[hud]` block was left exactly as it was, and that is worth knowing before the next drive: their
    `edge` is the legacy turquoise and their `warn` the legacy pink, so the speed well and the mode sign wear turquoise
    where the mockup wears pink, while the plate's frame and the tach's middle arrive in the new violet at its default.
    Two colour rows move them onto the mockup's hues without touching anything else they set.

    Still unproven, and unchanged in kind: the host. The render shows what the code asked for and says nothing about
    how ViceHook resamples a 108-pixel tile down to thirty or what sixty-four decode slots do when a frame wants
    fifty-one pictures. So the next drive still owes the same answers item 40 listed - the self-check row's picture
    count, whether the curves hold in motion, whether anything stutters - plus one new one: whether a four-rail gate
    with reverse under seventh is readable at speed, which is the question the driver asked by asking for it.

42. **The gate is one piece of metal, because a track you can see through is a track you see the joins in.**

    The driver sent a zoom of the shifter and said *here we can see overlapping, can we make it all the same colour
    so it looks like it's not overlapping*. They were right, and the cause was not a wrong colour: every part of the
    track already wore the same one. `themeFor` had set `soft` to the text colour seen through 55% of itself, and the
    gate is rails, a cross bar and eight sockets laid on top of each other. One layer over the plate's black came out
    at about `#888B8E`, two came out nearer `#BCBFC3` and three lighter still, so a socket sitting on a rail that
    crosses the bar was a different grey from a rail on its own. The knob added a second seam of its own: a 30% halo
    disc laid under the head, which changed colour where it ran past the rails.

    The fix is opaqueness rather than a colour. Two shapes of the same opaque colour overlapping are that colour
    twice, which is the same colour once, so the crossings stop existing as anything to look at. That needed art:
    `tools/make-chrome.py` now writes five matte shapes - `ball` and `capL/R/T/B`, the same tiles at the same centres
    as `disc` and `fillL/R/T/B` with the `throw()` taken out of them - in a twelfth colour, `8C909B`, which is not one
    of the eight a colour row cycles but is the tone the old single layer of ink over the plate settled at. So the
    gate keeps the brightness it had and loses the seams, and the bake went from 220 files to **300** (25 shapes x 12
    colours). `capsuleFill` and `discSprite` grew a `matte` argument that picks the flat kind names, and a matte end
    has no tube in it, so it is allowed down to `0.0022` of the screen where a neon one refuses below `0.006` - which
    matters, because the rails are four pixels across and had been falling back to stacked bands.

    `Theme::soft` is gone: the gate was its only user. `Theme::metal` and `Theme::parked` replaced it, and the knob is
    one disc now instead of two - the driver's accent at full strength when the mod is driving, the plate's own black
    when nothing is, so the socket the lever rests in still reads. The glow the lit head has is the light its sprite
    is baked with, which falls off instead of ending on a circle. The band fallbacks are unaffected by the change and
    come out uniform too, because opaque bands of one colour stacked on each other are still that colour.

    Tests: the baked pass counts the shapes standing inside the gate's own box, gathers the six hex digits from their
    file names - a picture has no tint, so that is the only colour a picture has - and asserts there are **two** hues
    in the block, that the rails' caps and the sockets' balls are both asked for in `8C909B`, and that not one of the
    nineteen is drawn at less than full opacity. Suite: **1,762 assertions, all ten green** (`build/_all8.out`). The
    baked frame's cost moved again: 117 rectangles and 60 pictures against 320 rectangles of bands, and 34 distinct
    textures, still inside the host's sixty-four. `build/_render.py` settled it the way item 41's wash was settled -
    swept across the cross bar and down a rail through both sockets, every metal pixel reads exactly `(140,144,155)`,
    with two pixels of `(147,151,162)` where the knob's light falls past it. Before, the same sweep passed through
    three tones.

    Batch 35 is `414,720` bytes,
    `249b00c1cd439d722f96ea4ae9f649b291ae103d15f9f524ac4427cf753fbf3e`, installed with the host and its launcher
    closed, with batch 34
    kept at `build/ShiftWorks-pre-batch35-22aa7f800b5f.asi` and all 300 sprites copied over the 220 already in
    `mods\lsw-chrome\`. What the next drive owes is unchanged from item 41 plus one thing the offline render cannot
    answer: whether ViceHook composites a matte PNG's alpha the way the preview does. If it paints the tile's box
    instead, the gate will arrive as grey squares, and the self-check row's picture count is what says so.

43. **A shift is thrown rather than replaced, and the plate is the only thing that moves slowly.**

    The driver asked for *animation switching gears on the h shifter and the rpms and gear and speed should also be
    animated*. That is the first UI request in this project whose subject is time rather than shape, and it arrives
    against the standing rule that nothing may make a reading later than the car's. So the whole of it lives in the
    painter, and the rule the code is written to is that none of it is a reading: `sim`, the menu, the self-check and
    the log are handed the numbers the gearbox and the natives gave, and every smoothed figure is derived after the
    plate has been laid out and is never handed back to anything that decides a shift. The clutch pedal is deliberately
    left alone for the same reason - a driver who stomps the pad wants the mod to have stomped it that frame.

    The state is one file-static `Motion` in `src/lsw_ui.cpp`, reset by `ui::resetGaugeAnim()`, which `Loop::draw`
    calls on every frame the plate is not being painted so a throw is never left running behind a hidden gauge. It
    measures a frame gap off `ui::Live::nowMs`, which `fillLive` copies straight out of the clock the loop already
    keeps for its own timing. That gives the rig its determinism for free: **no clock means no animation**, so all 205
    pre-existing gauge assertions still see the settled plate and none of them had to be special-cased. A gap over
    half a second is treated the same way, because a plate that comes back after being off has no business finishing a
    trip nobody was watching.

    The lever travels, it does not slide. The gate has exactly one horizontal rail, so a head that went from the third
    hole to the fifth in a straight diagonal line would read as a sticker dragged over the metal. `planThrow` measures
    the three runs a hand actually makes - out of the hole to the cross bar, along it, into the destination - and
    `routePoint` walks them by arc length, so the head moves at one speed the whole way instead of tearing across a
    short column. It is drawn at `fx/fy`, the position the throw is at, and the gate's labels stay lit for the gear the
    car is actually in, so the plate can show a shift as underway without ever claiming a gear the box has not got.
    `kThrowMs` is 150; a change seen mid-throw retargets from where the head is rather than yanking it back to the
    hole it left.

    The figures follow rather than lead. `followTo` is an exponential approach with a hard settle deadline bolted on,
    because an exponential never arrives exactly and a rig that asserts `7600 RPM` cannot be satisfied with 7599. The
    printed revs are `g_motion.revs` scaled back onto the car's own redline, which is what makes the dial, its marks,
    the needle and the number over them one reading instead of four that disagree; the speed well prints the same
    share of the smoothed mph. Revs settle in 280 ms, speed in 400 ms, and the gear digit is punched at the moment it
    lands - struck 22% oversized and blended from the plate's white into the accent it is lit in over `kPopMs`, which
    is the one place the animation is deliberately a flash rather than a glide, because a gear change is an event.
    `[hud] anim = 0`, and the `shift animation` row on the HUD page, turn all of it off and the plate is drawn exactly
    as the readings stand, frame for frame.

    Tests: 18 new checks, and the ones worth reading are *the frame a change is seen on still paints the old hole
    rather than teleporting into the new one*, *and mid-throw it is on a rail and down out of the row the two holes
    share* (the gate's geometry is measured out of the recorded frame rather than assumed, so the check cannot pass by
    luck on a layout change), and *and a frame caught mid-throw is still the gate's two colours with nothing laid half
    there* - item 42's invariant, asserted again while the lever is moving rather than only when it is parked. Then
    *a plate given no clock at all is drawn on its readings*, *and one that comes back after the plate was off finishes
    nothing it was not there for*, and the pair that proves the valve: *with shift animation off a moving clock still
    paints the settled plate* and *so the revs and the speed come back exactly as the car has them, with nothing
    trailed*. Suite: **1,779 assertions, all ten green** (`build/_all36.out`), up from 1,762. The settled frame's cost
    is unchanged at 117 rectangles, 60 pictures and 34 distinct textures - motion moves existing pictures, it adds no
    primitives, so the host's sixty-four decode slots are no tighter than they were.

    Batch 36 is `418,816` bytes,
    `8d5cf07c477d3b1ecfbc6c83bd29e9abceee84dd3ddc4eaf037509a10e1ccc98`, with batch 35 kept at
    `build/ShiftWorks-pre-batch36-249b00c1cd43.asi`. It is **built and verified offline, not yet installed**: the
    launcher was still running when the build finished, and the ASI is not overwritten while VODKA is open. Everything
    item 42 owes the next drive is still owed, plus two things only a live frame rate can answer - whether 150 ms reads
    as a shifter being thrown rather than as a stutter, and whether anyone perceives a needle that settles in 280 ms as
    the mod being late about the engine.

44. **The automatic's letter sat low, reverse killed the engine standing still, and the pedal got an instrument.**

    One screenshot, three complaints: *when in auto the a is not in the right spot also reverse isnt working and when
    pulling in clutch the car still goes it doesnt free rev like its supposed to*. Two were faults in this layer's own
    code. The third was a question the layer has never been able to answer, so it got a measurement rather than an
    assumption.

    **The `A` was low because a line box is not the ink in it.** The host lays a line taller than the size it is
    handed, and the plate had been centring the box. Measured off the driver's own 1920x1080 frame at three sizes
    (10.8, 25.9 and 54 px, agreeing within +/-3 px), the ink occupies `[y + 0.38*size, y + 1.08*size]`: the cap height
    is 0.70 of the size and it starts 0.38 below the coordinate the call is given, so centring a box of `size` leaves
    every mark 0.23 of a size low. That is `ui::kInkTop` and `ui::kInkCap` in `src/lsw_ui.h`, and `lineTop()` in
    `src/lsw_ui.cpp` now centres the ink instead of the box - which moves every centred mark on the plate up, not just
    the letter, and is why the gauge assertion that watched raw `y` values was rewritten to watch ink extents. The
    automatic's frame is where it shows, because there the letter owns the capsule on its own with no number above it
    to hide behind: rendered offline, the capsule runs 912..1005, `GEAR`'s ink 926..933 and the `A`'s 949..985 - 16 px
    clear of the word above it and 20 of the capsule's floor below. At the old position the same glyph ran 962..999,
    six pixels off
    the floor of the thing it is drawn inside of. `LSW_PREVIEW_AUTO` dumps that frame and `build/_render.py` draws its
    text at `kInkTop`, so this class of fault is now visible without the game running - which is the only reason it
    could be measured at all.

    **Reverse was killed by the stall test, not by the box.** The log said `reverse - asked 0` and then, on the next
    line, `stalled - asked 0, in 0 wanting 0`: the gear arrived, the pedal came back up and the engine died. The
    `starved` arm of the stall rule (`src/lsw_sim.cpp`) was missing the `selected_ >= firstGear(gears)` guard the other
    two stall tests carry, and reverse is a dog gear - a ratio tall enough that standing still with the clutch dumped
    forces an engine speed below idle *by construction*, which is what that arm reads as a lugging engine. Fixed, and
    the new test is the interesting half: it runs the identical rig twice, once into reverse and once into first, and
    asserts the reverse dump does not kill the engine while the first-gear dump does, so the gear is the only thing
    that differs. Take the guard back out and the reverse check fails fifteen frames in while the control still
    passes.

    **The pedal is the one complaint the log contradicted.** `gate kept 15503 / rewritten 0` for the whole session,
    and every one of the 22 frames at pedal >= 93% reads `drive state 3` with `grip 0%` - the drivetrain was open and
    the car was coasting, which is what an open clutch is for. So either the driver was describing coasting, or this
    build drives the wheels from something other than the fields LSW writes. The second cannot be ruled out from the
    fields, and it is not even surprising: `src/lsw_nat.h:3` records that no transmission native exists on this build,
    and a field the game never reads is also a field it never rewrites, so `rewritten 0` is the same number for both.
    What answers it is the car, so section 6c of `Loop::frame` now watches the car. On the driver's own foot -
    `sim_.clutchPosition()`, which separates a real pedal from the assist's - at >= 90% with the model's torque under
    12%, throttle >= 50% and the car moving, it samples a third of a second and writes one line. Two witnesses, both
    taken off the car: whether the speed gain collapsed against what the same throttle was worth over the same stretch
    *before* the press (a rolling sample, kept whether or not a probe is running, because the baseline has to already
    be there when the foot goes down), and whether the revs rose while the throttle did not. Once per press, three per
    ride, and re-armed by a new box, a new car or getting out.

    The slip figure is printed and deliberately not judged, and the rig is what taught that. It is the sim's own model
    of the gap between the revs and the gear the box is in - one of the two things under test - and a stand-in that
    drives straight through the gate reports 8% slip with the revs dead flat, so a verdict that read it called a pedal
    which did nothing "opened". The new `gateIgnored` rig flag models exactly the case the driver described (fields
    written, fields left alone, car still pulling) and the negative test asserts the line says so, which is the only
    reason the positive one means anything: an instrument that can only answer "fine" is a reassurance.

    The tier line that closes the analog clutch says what changes for the driver instead of restating a counter, and is
    written on the frame it is decided. Silent, a driver who was slipping the clutch to pull away smoothly finds the
    car joining in steps and has nothing to read it against, because `a half-raised foot is not a half-open clutch` is
    a rule change no row on the plate mentions.

    Tests: 12 new checks - 4 sim (the reverse dump and its first-gear control), 7 loop (one line per press, said once
    rather than per frame, the honest verdict, the dishonest verdict, and the tier line) and the gauge assertion
    rewritten in ink terms. Suite: **1,791 assertions, all ten green** (`build/_all38b.out`), up from 1,779.

    Batch 37 is `420,864` bytes,
    `5e5ba578309bca5ff49778f0b7284a93693a1e3dd9ccc5556a4fcf16dbea1bc8` (420,864 bytes; an earlier 23:24 build of the
    same tree, `04f322a3400b`, sat in `F:\VODKA\mods` for five minutes and differs from it only in the section labels
    of a comment), installed over batch 35's
    (`build/ShiftWorks-pre-batch36-249b00c1cd43.asi`) with the launcher, the host and the game all closed; batch 36,
    built but never installed, is at `build/ShiftWorks-pre-batch37-8d5cf07c477d.asi`. The chrome sprites are the same
    300 files and `LeonidaShiftWorks.ini` was left alone, so the driver's bindings and the animation valve came
    through untouched. Items 42 and 43's field questions are still owed, and this batch adds three of its own: the `A`
    on the plate, `reverse` with no `stalled` after it, and the new pedal line read against what the car did - the
    first answer this build can give to "I pulled the clutch in and it still went".

45. **Reverse meshed, the clutch came up, the gas went down, and the car stayed put - so the plate now says what
    pulls it away.**

    The driver's report: *i have to use the brake button aka the games reverse button without the mod to make the
    car go backwards*. The first thing to settle was whether LSW's reverse selection was even working, because
    `LSW: reverse - asked 0` reads like a refusal. It is not - it is the acceptance note `accept()` writes for a
    gear that went in, and the line after it in `F:\VODKA\mods\ViceHook.log` proves the box arrived: `asked for
    0, in 0 wanting 0, allowed 0..0, limiter 6, drive state 1 cut 0 clutch 1.00, rpm 924, throttle 1.00, grip
    100%, pedal 0%, settled`. Reverse was in, the clutch was up, LSW's own torque was at its whole and the
    throttle was down - and lines 95 to 126 hold that state, stationary at idle revs, for the better part of a
    minute. A second car did the same (`0x260D72740`), and there the only interval in which it moved at all was
    one with `throttle 0.00` and `cut 1`: the brake.

    So the fault was never in the ask, and four hypotheses died on the evidence rather than on argument. The ask
    window reached the bridge (`allowed 0..0`). The limiter was not clamping reverse (`limiter 6` left alone while
    pinned 0..0). The ratio was not positive (`ratios 0:-2.85` - the game already holds the number it needs). And
    LSW was not cutting torque or stalling the engine (`cut 0`, `grip 100%`, and reverse is exempt from `starved`,
    `dumpedAtRest` and `lugging` since batch 37). At full torque `orderFor` writes `Mode::kNone`, so the game keeps
    its own torque path and LSW is not in the way of it at all.

    What the game does instead is reverse on the brake pedal, which is why `INPUT_VEH_MOVE_BACKWARD` sits in LSW's
    own brake candidate list (`src/lsw_nat.cpp:89-90`). §9's rule covers this exactly: **the layer can take a
    control away, it cannot hand one over.** ViceHook 0.3.3 offers `blockGameInput` and nothing that writes a
    control *into* the game, so pressing the brake for the driver would mean forging an axis their foot is not on -
    a stuck brake the moment the plugin dies, and the opposite of the rule that no button may be left logically
    held. The sim already reads `in.brake` and deliberately does nothing with it, and that is still the right
    answer: there is no write available that would make using it safe.

    So batch 38 ships the closest thing the layer can reach, measured rather than assumed
    (`src/lsw_sim.cpp`, the `does the game pull away in reverse?` block at the foot of `Sim::step`). When reverse
    is meshed, the box has arrived at it, the clutch is up, the throttle is down and the car has not moved past
    `cfg.standstillSpeed` for a second and a half, the plate reads `reverse - hold the brake to pull away` and the
    line goes to `ViceHook.log` through the same path a refusal uses. It is reported once per attempt: the latch
    clears when any term of the test stops holding, so getting out, switching manual off, taking the foot off the
    gas or simply pulling away all re-arm it. A car that creeps off in reverse never sees the sentence, because
    the speed term stops being true on the first frame it moves.

    Tests: 4 new checks. The positive rig runs the real ask - pedal down at a standstill, `Action::kReverse`, the
    box arriving at 0 - then brings the pedal up and puts the foot down, and asserts the sentence arrives and does
    not arrive before the wait has elapsed. A second rig runs the identical sequence with the wheels turning and
    asserts the sentence never comes. Both mutants were run: fire the report with no wait and the timing check and
    the moving control both fail; drop the speed term and the moving control fails as well, along with fourteen
    rigs that hold the gas while rolling. Suite: **1,795 assertions, all ten green**, up from 1,791.

    Batch 38 is `419,840` bytes,
    `b6562db38e9186aba716ec3c2b596fbc8ffcb5ecd6d61f6a40285bc5ed310495`. Not installed: `F:\VODKA\mods` was left
    alone, so the field question this batch adds is whether the sentence appears on a car that will not pull away
    and stays silent on one that does.

### When a press seems to do nothing

`ViceHook.log` answers it in lines like these, each written once:

- `LSW: the script fiber is running - keys, pad and the gauge are read from here` comes from the first
  frame of the script thread. Its absence means the mod loaded and hooked but nothing is being read or
  drawn at all - the keys are delivered on that same fiber, so a fiber that never runs is a dead
  keyboard and a dead pad together, with the hook counters still looking healthy.
- `LSW: the keyboard reaches it (first key 0xNN)` and `LSW: the pad reaches it (buttons 0xNNNN, RT x.xx)`
  prove the press arrived at the plugin at all. No key line means it never did: keys only reach a
  plugin while a window of the game's process holds the foreground, and LSW forgets its key table while
  another program holds it, so clicking the game window is part of the test.
- `LSW: manual mode on - gears are LSW's to pick. The binding is pad L3, keyboard M.` is written on every
  flip of the switch. A key line with no manual line means the key pressed is not the bound one, which
  is the most common reading of "nothing happened": the pad's L3 and the keyboard's M are one function.
- `LSW: of the pad buttons you bound, this layer keeps a, b, dpad_up from the game as its own group, and lb by
  taking the key the layer sends in their place while you hold them. x, view, l3, lt, rt stay the game's as well.`
  answers "my button does two things" instead of leaving it to discover. It is written when manual mode comes on and
  again whenever the watcher's tally moves, so the lists are what the layer was proved to do rather than what the
  documentation expects. Two of the three buckets can be empty, and the third half of the line names what LSW has no
  lever on at all.
- `LSW: accelerator = "vehicle_accelerate" (0x........, group 0)` is what a probe that answered looks like, and
  `LSW: brake: released - none of the names LSW tried answered` (batch 19) is what one that answered nothing looks
  like. Both are written the moment the question is refused or accepted, so the row on the self-check screen is never
  ahead of the log.
- `LSW: lb is the game's "INPUT_HORN" (0x35DF1D4E, group 0) - two presses agreed, so while manual mode is on and the
  button is in LSW's hand the game is told to ignore it` is batch 17's proof line, and it is the only record this build
  keeps of what a pad button's own game action turned out to be. Its counterpart is
  `LSW: lb: ... - none of the names LSW tried answered`, written once per button, which means the fourteen candidates
  were all wrong for it rather than that the hold failed. The line that comes with them is
  `LSW: and lb now have their own game action held back by control id while you hold them - two presses of each, alone,
  agreeing on what the game answered for.`, written when manual mode comes on **and only when something has been
  proved** - so its absence on a start is not a fault, it is the state of a build nobody has taught yet (item 26).
  A proved button is named in that line and is **not** also named among the ones that stay the game's, so the two
  lists cannot contradict each other.
- `LSW: lb reaches the game as the key tab: LSW takes it while you hold lb and gives it back when you let go` is
  written once the second agreeing press lands, and is the line that says a pad button's press belongs to LSW alone
  on this ViceHook. Its counterpart for a button that never brings a key is
  `LSW: no key follows x: the layer sends it as a pad action, a mouse button or not at all, so there is no
  key for LSW to take and the button keeps reaching the game`; if a proved key later turns up on its own, `LSW: tab turns up with lb released: LSW gives the
  key tab back to the game` says the pair was thrown out, which is the safe direction - a pair nobody can rely on
  takes nothing.
- `LSW: pedal down with 100% throttle for 0.35s - revs 1930 to 1933 rpm, speed -0.9 m/s against the -0.2 m/s the
  same throttle was worth before the press, engine 4% of the dial ahead of the wheels: the drivetrain opened (gate left
  alone 127 / rewritten 0).` is the answer to "I pull the clutch in and it still goes", written once per press, for a
  press of the driver's own foot, three at most per ride. Read the clause before the parentheses rather than the
  counters in them: a gate the game never reads is also a gate it never rewrites, so `rewritten 0` looks the same for
  both. `the drivetrain opened` means the car stopped pulling, or the revs rose, for as long as the foot was down;
  `the drivetrain is still being driven by the wheels` means it kept pulling at the same revs - that is the fault, and
  that line is the evidence to bring.
- `LSW: the game put its own clutch back over ours (0x........, honoured N / rewritten M) - this box runs on the
  all-or-nothing gate from here, so the pedal joins or opens the drive for an update at a time instead of slipping,
  and a half-raised foot is not a half-open clutch.` is written once per ride, on the frame the analog tier is closed.
  After it a pedal halfway up is a clutch fully in or fully out, so a driver who was slipping the clutch to pull away
  smoothly will find the car joins in steps; this line is the only record that the rule changed under them.
- `LSW: revs too high - asked 2, in 4 wanting 4, allowed 1..4, 6120 rpm, throttle 0.40, grip 88%,
  21.4 m/s` is written whenever a gear you asked for was refused, with the reason the gauge only had for a
  moment. This is the line for "sometimes it doesn't let me downshift": the reason is on it, and so are the
  revs, throttle, grip and speed the model was actually looking at when it said no.
- `LSW: this gearbox takes the gear it is sent once it was started a shift countdown it had never begun` (or
  one of the three other wordings) is written once per vehicle, and is the only record this build keeps of *how*
  a given transmission shifts. The counterpart, `asked about its shift countdown and its clutch`, means none of
  the four worked. Since batch 21 that line also says `manual mode is holding its actual gear`; it no longer
  means automatic shifting was restored. The success line carries the requested gear; the failure line carries
  the held actual gear and the box's reported state. The counterpart is **not** the end of the matter: it is about one order, so the driver's
  next gear press asks the same question again and the questions restart from the first rung (item 25). If it is
  written twice for one vehicle, the second is a retry that failed too, which is worth more than the first.
- `LSW: the box went quiet - 0x1451A2B30, no answer for 1.4 s, still in the seat. Keeping the car, dropping the aim.
  2 times this ride` and `LSW: back on the box this ride was driving - 0x1451A2B30, quiet for 1.4 s` are one pair, and
  they are the only lines that say what happened to a plate that blanked. The first means the box LSW was driving
  stopped answering while somebody was still in the car: the aim is let go, everything else - gear, answer, verdict,
  pedal - is kept, and the game drives its own transmission until it speaks. The second means it did, on the same
  pointer, with no search in between. A ride with the first line and none of the second is a box that stopped for
  good, which is §13's open fault rather than §13b's, and the pointer and the count are what to send.
- A pad line naming the wrong bit means the layer's `VhPad` layout is not this SDK header's, which is
  one of the six things no host test can reach (LIMITATIONS §10).
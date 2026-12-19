# Handoff — the unblock becomes the drivetrain (batch 13)

Written 2026-12-17, straight after batch 12. Code-complete, test-green, **deployed** to
`F:\VODKA\mods\ShiftWorks.asi` (00:45, md5 `360219b91e7e65e39009e2fe080d4f88`, 369,664 bytes, identical to
`build\ShiftWorks.asi`; it replaces batch 12's `490327433b766e0337865d37156b8836`, kept at
`build\ShiftWorks-batch12-49032743.asi`). Nine host suites, **1,209 assertions**, all passing
(`build\_all13.out`), plus an eleven-mutant pass over every rule this batch moved (`build\_mut13.py`, record in
`build\_mut13.out`: P1–P11, "all mutants caught").

**The game was closed when this was deployed** (`tasklist` has no launcher or game process; the last log line is
`[00:21:50.735]`). The next start is a batch-13 start - a hot swap does not reload the module.

Runtime: VODKA `F:\VODKA\vodka-launcher.exe`, mod folder `F:\VODKA\mods`,
log `F:\VODKA\mods\ViceHook.log`, settings `F:\VODKA\mods\LeonidaShiftWorks.ini`.
Repo `F:\Leonida ShiftWorks` is not a git repo, so there is no commit to diff against.

---

## 1. The two reports

> "also first gear and second gear work now so i think you need to do the fix that you did for second to all the
> gears like second gear doesnt bog but the others do so its recognizing im shifting i think and it goes into gear
> but it bogs down again"

> "as soon as the gearbox unblocked itself everything started working really good"

Read together they are one sentence about one mechanism: **the ride works on the shift that the ladder won**, and
everything that is not that shift is the old fault. Batch 11 and 12's rides were the same shape both times - first
gear fine, later gears bog, `clutch pressed 0 / lifted 0` for thousands of updates - and the second report says what
breaks the pattern. So the ask was never "make second gear's fix apply to first": it was "make the thing that fixes a
box happen for every box, and stop losing it".

## 2. What the diagnosis turned up

Two losses, both real, both in code rather than in the layer.

1. **The driver's foot never reached the transmission.** `F_CLUTCH_TARGET` (`0x60`) had exactly two writers: the
   third and fourth rungs of the unblock ladder, and the analog tier's own grip - which only exists on a build LSW
   has proven can carry it, and never on the binary tier. So on the boxes these rides were on, a pedal held to the
   floor was a number in LSW's model and nothing in the game's. The box was asked to change while it believed its
   own clutch was engaged, which is the bog: the gear is written, `F_ENGAGED` never follows, torque is modelled as
   leaving the wheels, and the revs fall away under throttle. The ladder's press worked because it *is* the field
   the box reads - `as soon as the gearbox unblocked itself everything started working really good` is that event
   reported by the only driver who has been able to see it.
2. **An answer died with the ride it was found on.** `standing_` and `prefer_` lived in `Sim` and were cleared by
   `Sim::reset()` on getting out, switching vehicles, and switching manual mode off. The vehicle profile kept
   `gears / first / reverse / top / ratio_N` and nothing else, so every remount paid the ladder again: the first
   shift of a session cost up to two patiences, and on a box where the answer is found late, the ride begins looking
   broken even though the car was diagnosed an hour earlier.

## 3. The changes

| rule | where | what it does |
| --- | --- | --- |
| the pedal is a press | [`src/lsw_sim.cpp:596`](../src/lsw_sim.cpp) | a sensitivity-shaped pedal past `bite_point`, while not `unconfirmed_`, sets `cmd.pressClutch`; `orderFor` maps it to `F_CLUTCH_TARGET = 0.0f` for that frame ([`src/lsw_loop.cpp:84`](../src/lsw_loop.cpp)) |
| the press is still a frame | unchanged, `gbx::putClutch` / `releaseHold` | the field goes back to the box's own number the frame the order stops asking, on a give-up, and on getting out (§2's no-stuck-control promise) |
| the answer is a profile key | [`src/lsw_cfg.h:153`](../src/lsw_cfg.h), [`src/lsw_cfg.cpp:600-622`](../src/lsw_cfg.cpp) | `SavedBox::ask`, written as `ask = N` in `[vehicle_<n>]` the frame the box answers, never written as an absence |
| the answer is applied | [`src/lsw_sim.cpp:59-64`](../src/lsw_sim.cpp) `seedAnswer`, [`src/lsw_loop.cpp:962`](../src/lsw_loop.cpp) `seedFromProfile` | once per vehicle, before that ride's first order: refuses a rung outside `0..3`, refuses to cover an answer this ride measured, refuses an empty car, and retries while the model hash has not arrived |
| where the seed happens | [`src/lsw_loop.cpp:257`](../src/lsw_loop.cpp) | *after* `chooseGears()`, which is where a box found to be a different transmission calls `sim_.reset()` - seeding before it was wiped with the reset (see §5) |

Layout is untouched: batch 12's pedal stays on **LB**, reverse on **X + RB**, pages on **RB + d-pad**.

## 4. Coverage

- `test_sim`: a foot past the bite is a clutch the box is told about, a floor-only pedal is not needed, a lifted
  pedal is not held, a seeded shift lands with no note and no wait, and `seedAnswer` refuses out-of-range, `-1` and
  anything arriving over a `standing_` sim.
- `test_cfg`: `ask` round-trips through the ini, and keeping a box on a ride that asked nothing does not forget the
  answer an earlier ride found.
- `test_loop`: two new rigs. **rigM** walks a `needsKick` box's ladder on a `fake::kBike`, records the rung, saves;
  the file is read back off disk and asserted to hold `ask = 0`. **rigN** starts from that file with no fresh
  knowledge at all and asserts the first change lands in **16 frames against the 182** the first ride waited, with no
  `asking the gearbox` note and no second `gearbox unblocked` log line; then the same through a stop and a remount;
  then that throwing the manual-mode switch restarts the questions from the first, because that is what the switch
  is for.
- **Eleven mutants** (`build\_mut13.py`): P1 pedal never reaches the field, P2 field held open whatever the foot does,
  P3 press needs the floor rather than the bite, P4 press outlives its frame, P5 the rung is never written, P6 a kept
  answer is read and thrown away, P7 nothing records it, P8 a file outranks a measurement, P9 any number is a rung,
  P10 the profile speaks every frame, P11 the lookup is spent on an empty car. Every one fails at least one
  assertion; P2 fails ten. Sources were restored and the suite re-run green afterwards.

## 5. What this batch had to learn the hard way

Two of the eleven mutants were not test gaps - they were the implementation, found only because the assertions were
written first:

- **Ordering.** `seedFromProfile()` was originally called before `chooseGears()`. `chooseGears()` resets the sim when
  the gearbox signature changes, which is the common case on a remount, so the seed was applied and then wiped: the
  rig failed with `stand=0` on a box whose profile was correct on disk.
- **Who the answer is for.** Re-arming `seedTried_` on `ch.left` let the very next frame - still an empty car - spend
  the lookup, and the sim's `!inVehicle` branch then cleared `standing_` anyway. The fix is two gates rather than one:
  a seed only happens while somebody is driving, and the lookup stays open until the game has actually named the car
  (`seedTried_ = scene_.model() != 0`). P10 and P11 hold both.

## 6. What to look for in game

Start the game through VODKA (`F:\VODKA\vodka-launcher.exe`), get in the vehicle that bogs, manual mode on with **L3**.

1. **Hold LB and shift with B/Y, and watch the heartbeat line.** `clutch pressed N / lifted M` should now climb while
   the pedal is down and track each other. Before this batch `pressed 0 / lifted 0` was a normal ride; with the pedal
   held and both numbers still 0, the foot is still not reaching the box, and that is the line to send.
2. **The gears that used to bog should go in with the pedal down**, in first through eighth, up and down - not only
   the second gear that happened to catch a ladder answer.
3. One `this gearbox takes the gear it is sent once ...` line per vehicle names the rung that worked; **every tap
   after it should carry no note at all**.
4. **Get out, wait, get back in the same car and shift once.** This is the new part: the plate should *not* read
   `asking the gearbox`, and the gear should arrive without the ~30-second wait the old builds had. The proof is in
   `F:\VODKA\mods\LeonidaShiftWorks.ini` - the car's `[vehicle_...]` section gains a line `ask = N` (0, 1, 2 or 3).
   Send that section if a remount still waits.
5. If one car starts misbehaving on its remembered answer, the two levers are the manual-mode switch (re-asks that
   box from question one, for the rest of the ride) and *Forget a car* in the menu (removes the section, answer
   included).
6. `gearbox not answering` remains the only wording that means LSW gave up, and the batch-12 question from
   §7 of the last handoff - whether `lb reaches the game as the key tab` or `no key follows lb` appears when LB is
   pressed twice on its own - is still worth checking, since batch 13 does not touch the takeover.

## 7. Still open

1. **The benefit is inferred, not measured.** That a real box meshes sooner with its own clutch field open rests on
   the same evidence as the ladder does: a box moving. Steps 1-2 above are the first chance to see the press counters
   and the bog in the same ride.
2. **`ask` has never been written by a real game yet.** The key is new; every existing `[vehicle_...]` section in the
   ini has none, so the first shift of each car on batch 13 is still a diagnosis. Step 4 is the experiment.
3. **Whether a layer-synthesized key is visible to `isKeyDown` on 0.3.3** - batch 12's §5 question, unchanged, and the
   `no key follows lb` remedy (`LB = none` in `F:\Gta VI\GTA VI\bindings.ini`, written while the game is closed)
   stands. Task #39.
4. **Batch 10/11/12 engine evidence is still uncollected** (task #34): `limiter 5, rpm 13630 (redline 13750)` and
   `allowed 0..0` for thousands of updates are numbers a four-stroke should not make. A drivetrain that now gets told
   its clutch is open may change both, which is exactly why the log lines are worth reading after this batch rather
   than before it.
5. **Task #33** - a gearbox given up on should be retried on the driver's next gear press; now that an answer is
   durable, the *absence* of one (`unconfirmed_`) is still only cleared by the switch or by getting out.
6. **The sixteenth drive item** - testing.md items 16-22 have still never been driven by a human.
7. Older and unchanged: the sixth `DISABLE_CONTROL_ACTION` for the clutch, the `asked 2, in 1 wanting 2` fault,
   downshifts unproven in game, gearbox-discovery latency and `0 candidates`, `F_ENGAGED` never written,
   drive-state-4 proofs limited to 1.0.2.1, `CBikeGearbox`, the stray `ratio_6 = 0.75` in `[vehicle_3212211729]`,
   and the optional GPL-3.0 LICENSE.

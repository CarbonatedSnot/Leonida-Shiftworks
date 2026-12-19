# Handoff — a lapse keeps the car, and an update says only what it did (batch 14)

Written 2026-12-17, straight after batch 13. Code-complete, test-green, **deployed** to
`F:\VODKA\mods\ShiftWorks.asi` (02:08, md5 `730a4b6407f744abbb87ba856cae14f5`, 371,712 bytes, byte-identical to
`build\ShiftWorks.asi`; it replaces batch 13's `360219b91e7e65e39009e2fe080d4f88`, kept at
`build\ShiftWorks-batch13-360219b9.asi`). Nine host suites, **1,250 assertions**, all passing
(`build\_all14e.out`), plus a fifteen-mutant pass over every rule this batch moved (`build\_mut14.py`, record in
`build\_mut14.out`: L1-L3, B1-B6, S1-S6 - fourteen caught, one recorded as uncaught with its reason).

One thing worth knowing before trusting a hash: two `tools\build.cmd` runs on this batch, four minutes apart with no
source change between them, produced same-size binaries that differ byte for byte (`58cec8db…` then `730a4b64…`). The
linker is not reproducible here, so a hash identifies a *file*, not a build - `cmp` against `build\ShiftWorks.asi` is
what proves the deployed one is the current one. The archived batch names above are how a shipped file is dated.

**The game was closed when this was deployed** (`tasklist` has no launcher or game process; the last log line is
`[00:54:14.878] LSW: manual mode off - gears are the game's again.`). The next start is a batch-14 start - a hot swap
does not reload the module.

Runtime: VODKA `F:\VODKA\vodka-launcher.exe`, mod folder `F:\VODKA\mods`,
log `F:\VODKA\mods\ViceHook.log`, settings `F:\VODKA\mods\LeonidaShiftWorks.ini`.
Repo `F:\Leonida ShiftWorks` is not a git repo, so there is no commit to diff against.

---

## 1. The four reports

> "still takes a long time before working i want it so when i get on the bike and turn on manual mode it comes on but
> it just sits there until i drive for like 30 secs also sometimes it gets stuck on asking gearbox and the bike stalls
> down also i clicked all the buttons like you asked me to"

> "also the patch you did made stuff worse like i have no manual mode now it says it for a second then doesnt say
> anything but stuff like this" - with a screenshot of the gauge showing a **dash** where the gear goes, an rpm bar,
> `2202`, and `MANUAL`.

> "and stuff still comes up when the stuff is supposed to be blocked when the manual thing is on"

The second one is the important one and it is an accusation about batch 13. It was right: two of the three mechanisms
below were made worse, not better, by making batch 13's pedal reach the box. "It says manual for a second then doesn't
say anything" and "it gets stuck on asking gearbox and the bike stalls" are the same event seen from the plate and
from the seat - the frame the box missed was being treated as the frame the driver stopped existing.

## 2. What the diagnosis turned up

1. **LSW was believing its own order.** `snap.shifting` was derived from the exit gear pair, `endEngaged != endWanted`
   ([src/lsw_bridge.cpp:606](../src/lsw_bridge.cpp) region, `latest`). That pair is LSW's writing: the order goes in on
   the way through an update and `gbx::restore` takes it back out on the way out, so between two updates it disagrees
   for exactly as long as the box ignores the order. The model read that disagreement as a change in progress and spent
   a whole `shift_patience` (89 frames) disbelieving a countdown nobody had started, on every shift, before the ask
   ladder could even begin. Measured on the rig: **182 frames for a ride's first change**. This is the "sits there for
   30 seconds", and it is why the fix had to be in the reading layer rather than in the patience setting.
2. **Silence was reported as getting out.** `bridge::sinceSeen() >= kGonePolls` went to one branch that reset the sim,
   the finder, the scene, the profile key, `dropped_`, the gear and the verdict, then started the search again from no
   candidates ([src/lsw_loop.cpp:642](../src/lsw_loop.cpp)). A live session aimed at eight different boxes inside
   forty-one seconds on one motorcycle. That is the dash in the screenshot, the `asking the gearbox` that would not
   clear, and the stall that follows a bike whose drivetrain LSW stopped modelling while the driver was riding it.
   Batch 13's press made it worse: a wipe on a frame where the pedal was down meant the press was released *and* the
   car was forgotten on the same frame.
3. **A press outlived the change it was for.** Batch 13 gated the driver's pedal on nothing but `!unconfirmed_` and the
   bite point, so while the box was held at LSW's gear the field was written open on every update of the ride: the
   drivetrain never joined, the revs climbed with nothing behind them, and the engine went out. That was the stall from
   the other direction.

## 3. The changes

| rule | where | what it does |
| --- | --- | --- |
| mid-shift comes from the countdown | [`src/lsw_bridge.cpp:297`](../src/lsw_bridge.cpp) and `:627` | `F_SHIFT_TIMER` is read at the end of the update and counted only when the number in it is not the one this frame's order wrote (`wroteTimer`, [`:240`](../src/lsw_bridge.cpp)); `snap.shifting = endFresh && midShift` |
| aiming is not reading | [`src/lsw_bridge.cpp:606`](../src/lsw_bridge.cpp) | `latest()` returns nothing until an update of *this* aim has finished (`hits` past `aimHits`, both set in `aim()` at [`:536-548`](../src/lsw_bridge.cpp)) |
| the silence clock belongs to the aim | [`src/lsw_bridge.cpp:536`](../src/lsw_bridge.cpp) | `aim()` sets `lastHit = poll`, so a box taken up again gets its own polls rather than the gap it came back through |
| a quiet box is a lapse, not an exit | [`src/lsw_loop.cpp:642-681`](../src/lsw_loop.cpp) | the gone branch splits on `scene_.driving()`: seated → drop the aim, keep the car, log once a second with a running count; unseated → the old full reset |
| the lapse has a length | [`src/lsw_loop.cpp:27`](../src/lsw_loop.cpp), [`:228`](../src/lsw_loop.cpp) | `kLapseWait = 3.0f`; `f.riding = read \|\| (dropped_ != 0 && …)`, so the seat outlives the box and the frame is still reported as riding |
| the ride goes back to its own box | [`src/lsw_loop.cpp:592-607`](../src/lsw_loop.cpp) | on the frame the dropped pointer is on the ring again, `bridge::aim(back)` - the finder is not consulted, and past the wait the car is treated as gone |
| the sim is told it is holding | [`src/lsw_loop.cpp:298`](../src/lsw_loop.cpp), [`src/lsw_sim.cpp:218`](../src/lsw_sim.cpp) | `si.holding`, and a branch that keeps the gear, the mode and the verdict, drops the outstanding order, and writes no pin, no press and no gate at all (§2's no-stuck-control promise) |
| the switch still means it, but not while blind | [`src/lsw_sim.cpp:188`](../src/lsw_sim.cpp) | manual-off clears the ride only when a box is in hand; a lapse's answer survives, because the ride that measured it has not ended |
| the pedal is for a change | [`src/lsw_sim.cpp:657-660`](../src/lsw_sim.cpp) | `reaching` - the box standing somewhere other than the gear the driver holds, **or** the box reporting a change running - plus `!unconfirmed_`, plus not the analog tier |

Layout is untouched: the pedal stays on **LB**, reverse on **X + RB**, pages on **RB + d-pad**. No config key, no menu
row and no ini field changed in this batch, so an existing `LeonidaShiftWorks.ini` is read exactly as it was written.

## 4. Coverage, and what the rig timed

`test_loop` prints the measurements now, so a future batch cannot quietly move them:

```
frames to a change: first of a ride 106, after a stop and remount 13, after the box went quiet 13,
after the switch 103 (a patience is 89)
```

- **rigM** (a box that needs a countdown, learned from nothing): the first change is bounded at
  `askedFirst * 2 < kPatienceFrames * 3` - one patience plus the frames the rung takes, never two. 106 frames.
- **rigN** (the same car, opened from the file batch 13 wrote): 13 frames after a stop and remount, 13 after a 70-poll
  lapse with no `asking the gearbox` note anywhere in between, and 103 when the driver throws the manual switch,
  because that is what the switch asks for.
- The lapse is asserted frame by frame: 70 silent polls, the plate never leaves `kDigit`, never changes gear, manual
  mode stays on, the aim is let go, and the ride is back on `boxHeld` the frame it answers. A new check gives the box
  *its own* polls: 20 silent, one answering, two silent again, and the aim still standing.
- **§4's fallback is built on purpose**: `nat::setOps()` with `driver = nullptr`, which is what an undocumented build
  looks like to LSW - no answer rather than a negative one - and the same lapse still costs only the aim.
- **`test_bridge`** holds the countdown rule both ways on a build that never writes the field: a number the game left
  standing reads as a change, an unconsumed number LSW wrote does not; and a box pointed at again is not read until one
  of its updates has gone through.
- **`test_sim`** holds the pedal: a foot past the bite with nothing outstanding asks for nothing, the same foot while
  the box is short of the gear is a press, on the analog tier the float is what carries the pedal, the foot stays down
  the updates after the gear arrives while the box still claims a change, and it goes back to the game the update the
  claim stops or the driver lifts.

**Fifteen mutants** (`build\_mut14.py`): L1 a quiet box handed back to the search (8 checks), L2 box silence reported
as getting out (6), L3 a box abandoned the frame it stops answering (14), B1 a stale reading answering for the box just
pointed at (1), B2 the lapse clock inherited across an aim (1), B3 updates of the aimed box never counted (7), B4 an
unfilled order believed as a running change (1), B5 LSW's own kick mistaken for the game's (1), B6 the box's own
countdown never believed (1), S1 the pedal pressed for every order (2), S2 the pedal forced on the analog tier (1),
S3 the box's claim not keeping the press alive (1), S4 a lapse not being a state the sim is told about (2), S5 the
switch wiping a ride whose box is missing (2).

**S6 is uncaught, and that is recorded rather than hidden.** The rule it removes is the deliberate *non*-reset of
`busyAge_` in the hold branch. Since the countdown rule landed, a held box has its `F_SHIFT_TIMER` handed back at the
start of every update (`gbx::putClutch`), so no box this rig can build is left holding a stale claim across a lapse -
the two versions of the code cannot be told apart by anything downstream. The non-reset stays because it is the
conservative half (a gap gives LSW no reason to believe a claim afresh), and its comment in
[src/lsw_sim.cpp:227](../src/lsw_sim.cpp) no longer claims a measured field effect it cannot support: the "waited a
second and a half after every lapse" figure belongs to the pair-based rule that this batch deleted.

## 5. What this batch had to learn the hard way

- **Two edits silently did not land**, and one of them was the central rule. An edit whose parameter block was
  malformed reported nothing, and `snap.shifting = s.endFresh && s.midShift != 0;` was not in the file while the suite
  was being run green against it. The rule now reads: after any edit to a production source in this repository, grep
  for the new token before trusting a test result. A green run over an edit that never landed is the worst possible
  outcome of a verification pass.
- **The test premise was wrong before the code was.** The first version of the rig's lapse assertion failed at 179
  frames and the diagnosis was heading for `kLapseWait`. The actual cause: the manual-switch block, which deliberately
  throws the standing answer away, ran *before* the lapse block, so "the answer outlived the lapse" was being measured
  on a ride whose answer had just been deleted. Moving the block, not the code, took it to 13.
- **`g_w.veh = 0` is not a blind build.** It makes the layer answer "not your car", which is a *negative* answer. The
  fallback path needs the native layer to be unable to answer at all, which is `blind.driver = nullptr` through
  `nat::setOps()` - the distinction §4 makes between "the game says no" and "the game cannot say".
- **The countdown cannot be poked on a held box**, which is why `test_bridge` reads it after `holdLimits(false)`: a hold
  restores the box's own countdown on entry, so a test that pokes it there proves the hold works rather than that the
  rule works.

## 6. What to look for in game

Nothing to configure, and the `.ini` is untouched; this is a **relaunch**, not a reload.

1. **Close the game completely**, then start it through `F:\VODKA\vodka-launcher.exe`. Get on the motorcycle that
   produced the screenshot, ride away on the game's own automatic and press **L3**.
2. **Time the first upshift.** Hold **LB**, tap **B**. The gear should move within about two seconds of the tap, not
   thirty, and the plate should not read `asking the gearbox` on a box that has already answered once. If it reads
   `asking the gearbox` on the *first* tap of a session, that is batch 13's `ask` question rather than batch 14's - the
   vehicle's `[vehicle_...]` section in `F:\VODKA\mods\LeonidaShiftWorks.ini` should hold a line `ask = N`. Send that
   section if it does not.
3. **Watch the plate during a ride.** A dash where the gear was is now the thing to report rather than the thing that
   happens: if the box goes quiet, the number should stay on the plate, `MANUAL` should stay up, and about a second
   later `F:\VODKA\mods\ViceHook.log` should hold `LSW: the box went quiet - 0x..., no answer for N polls, still in the
   seat. Keeping the car, dropping the aim. N times this ride`, followed - when it comes back - by
   `LSW: back on the box this ride was driving - 0x..., quiet for N.N s.` Those two lines and the seconds around them
   are the whole evidence for this batch, so send both if the plate blanks again.
4. **Hold the pedal down for ten seconds on the road and let go.** The revs should come up with the speed once it is
   out, and the heartbeat's `clutch pressed N / lifted M` should be close to each other. A press count that runs far
   ahead of the lift count is a pedal being held open, which was this batch's third fault.
5. **The popups are a different fix and it is one setting.** `stuff still comes up when the stuff is supposed to be
   blocked` is the documented limit in LIMITATIONS §5 and §9: on ViceHook 0.3.3 a pad button LSW takes over can still
   have its synthesised key reach the game. The one thing that changes it is opening
   `F:\Gta VI\GTA VI\bindings.ini` in Notepad **while the game is closed** and setting the clutch row to `none`, then
   saving. LSW still reads LB as its own button; the game stops being handed `Tab`, so nothing opens. No other binding
   needs touching, and nothing in this batch changes that answer.
6. **Stalling, if it is still there.** If the bike still dies with the pedal held, the line that decides which fault it
   is: `LSW: revs too high - ...` versus a `clutch pressed / lifted` pair that never moves. One of those says the
   drivetrain is being held open, the other says the model is refusing a gear, and they are fixed in different places.

## 7. Still open

1. **A box that goes quiet for more than three seconds is still lost.** `kLapseWait` is a chosen interval, not a
   measured one; the `times this ride` count is what turns it into a measurement. Task #42 stays closed and this is its
   successor.
2. **Whether a real box's countdown survives an update is unobserved.** The rig's `(..., needsKick)` boxes zero the
   field when they take a gear and leave it when they bail; no session log has ever shown a game-side number standing
   in `F_SHIFT_TIMER` on entry. If a real build never writes it, `snap.shifting` will sit false and the change-detection
   rests on the gear arriving - which is the safe direction, but it means the rule above is unproven in the field.
3. **`ask` has still never been written by a real game** (batch 13's §7.2, unchanged): every `[vehicle_...]` section on
   disk predates the key, so the first shift of each car is still a diagnosis.
4. **The popups themselves** - task #39, the sixth `DISABLE_CONTROL_ACTION` for the clutch, and §9's unproven
   key-takeover route on 0.3.3.
5. **Batch 10/11/12/13 engine and downshift evidence is still uncollected** (tasks #34, #41): `asked 2, in 1 wanting 2`
   and the limiter pairs are still waiting on a session, and downshifts remain unproven in game.
6. **Task #33** - a gearbox given up on should be retried on the driver's next gear press; `unconfirmed_` is still only
   cleared by the switch or by getting out.
7. **Drive items 16-23** in testing.md have still never been driven by a human. Item 23 is this batch's, and it cannot
   be staged - it is watched for.
8. Older and unchanged: `F_ENGAGED` never written, drive-state-4 proofs limited to 1.0.2.1, `CBikeGearbox`, the stray
   `ratio_6 = 0.75` in `[vehicle_3212211729]`, and the optional GPL-3.0 LICENSE.

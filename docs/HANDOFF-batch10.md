# Handoff — the "the pin does not own the ceiling" batch (batch 10)

Written 2026-12-16, straight after batch 9. Code-complete, test-green, deployed to
`F:\VODKA\mods\ShiftWorks.asi` (22:56:40, md5 `6d361f925ab0e3dbf0b50c8c1c8a2a55`, 356,864 bytes, identical to
`build\ShiftWorks.asi`; it replaces batch 9's `4bf90e23f061c2b599c3b0a0a1f4bf75`, which replaced batch 8's
`bcce66f101260d71f91533c21bc6cdc1`). Nine host suites, **1,096 assertions**, all passing, plus a six-mutant pass over
every rule this batch added (`build\_mut10.py`, output in `build\_mut10.out`).

**A game was running while this was deployed.** The log was being written at 22:56 and the process never stopped, so
the loaded module is still batch 9. The next change in game needs the game closed and started again through VODKA
(`F:\VODKA\vodka-launcher.exe`), and until that happens every log line below is batch-9 output.

Runtime: VODKA `F:\VODKA\vodka-launcher.exe`, mod folder `F:\VODKA\mods`,
log `F:\VODKA\mods\ViceHook.log`, settings `F:\VODKA\mods\LeonidaShiftWorks.ini`.
Repo `F:\Leonida ShiftWorks` is not a git repo, so there is no commit to diff against.

---

## 1. The two reports, and the session that answered them

Batch 9 arrived as: **also its not working on every car now only the bike**, then, while that was being worked on,
**it does work on other cars just takes a second but the gearbox change worked for a second and now it doesnt**. The
session log the second report came out of (22:29-22:50, batch 9) is still on disk and it contains both halves of the
answer - one car that shifted, and three that did not.

```
[22:30:54] LSW: this is my gearbox: 0x26CC68218 - 21.8 s after getting in, 0 candidates, 12576 sightings
[22:31:03] LSW: asking the gearbox - asked 1, in 0 wanting 1, allowed 0..1, 8018 rpm, throttle 1.00, 21.6 m/s
[22:31:03] LSW: gearbox unblocked - asked 1, in 1 wanting 1, allowed 0..1, 7994 rpm, throttle 1.00, 21.5 m/s
[22:31:03] LSW: this gearbox takes the gear it is sent once it was started a shift countdown it had never begun -
               asked 1, now in 1, held 0..1, limiter 1
[22:31:09] LSW: gearbox unblocked - asked 2, in 2 wanting 2, allowed 1..2, 8716 rpm, throttle 0.00, 27.7 m/s
[22:31:16] LSW: gearbox unblocked - asked 3, in 3 wanting 3, allowed 2..3, 9708 rpm, throttle 1.00, 33.9 m/s
```

That is the first time this build has credited one of the four questions with a real gear on a real transmission -
the countdown rung, within 40 ms, on model `0xBF767611`. The standing arrangement batch 9 added is no longer only
host-proven. Note the verdict line itself appears once, not three times: it is written when a *different* rung answers
(`unblockLogged_ != cmd.ask`), so the two later unblocks are the same rung being applied quietly, which is exactly what
the standing path is for.

Then a second car, model `0x86103679`, gearbox `0x26CC6FEE0`, ten indices:

```
[22:33:27] LSW: asking the gearbox - asked 2, in 1 wanting 2, allowed 1..2, 4279 rpm, throttle 1.00, 7.2 m/s
[22:33:33] LSW: gearbox not answering - asked 2, in 1 wanting 2, allowed 1..2, 6266 rpm, throttle 1.00, grip 0%, 3.1 m/s
[22:33:33] LSW: this gearbox will not take the gear it is sent, so the game is driving it - ... -
               map 1..8 of 10, reverse 0, box says first 1, asked 2, it is in 1 wanting 2, held 1..2, ratios 0:-2.85 1:4.25 ...
[22:33:51] LSW: gearbox not answering - asked 2, in 3 wanting 2, allowed 2..3   (the downshift, again)
[22:34:01] LSW: manual on - asked 2, in 3 wanting 2, allowed 2..3
[22:34:04] LSW: grinding - asked 2, in 2 wanting 2, allowed 2..2               (the gear arrived, no rung credited)
```

Four things come out of that pair of sessions, in order of how much they change the plan:

1. **The switch is the only retry.** The verdict is sticky by design, so after 22:33:33 LSW stopped driving that box
   entirely and the driver had to throw the switch off and on to get a second attempt - which is precisely what
   "worked for a second and now it doesn't" describes. It then worked for another three and a half seconds. The
   stickiness is a decision (README, LIMITATIONS §13), not a law, and it is the most likely cause of the report.
2. **A box that will not take a *second* gear is the fault, not a box that will not take a *sixth*.** Every give-up in
   this log is `asked 2, in 1 wanting 2` with the range already opened to `1..2`. The gear is one step away, the
   limiter written was not below it, the pin was obeyed (`limits kept 32782 / moved by the game 5`) and the box stayed
   in 1.
3. **The limiter was being pinned, and that had to stop regardless.** Batch 9 wrote the top of the pin into
   `F_LIMIT_GEAR` on every update, and `gbx::putClutch` handed the box its pin-start number back immediately before
   that - so during a hold the field was never anything but the pin's top. On a car whose own ceiling rides well above
   the gear being pinned, that is a clamp the game never asked for, applied continuously, for the length of the ride.
   It is the one write in the pin whose effect depends on the vehicle's class, which is what made the report read
   "cars no, bike yes".
4. **Gearbox discovery has improved a lot on a warm ring.** `17.5 s`, `9.3 s`, `2.4 s`, `1.9 s` in one session, against
   the 51.7 s and 148.5 s of the earlier rides - still not the first frame after mounting, and still `0 candidates`.

## 2. The change

- **`F_LIMIT_GEAR` is opened, never closed** (`lsw_bridge.cpp`, immediately before `gbx::apply`). An order whose pin
  top sits under the number the box came in with carries the box's number instead, which is the same as not writing
  it. The case the write exists for - a limiter *under* the pinned range, a gear that can be recorded and never
  meshed - is unchanged.
- **A held box no longer has its limiter handed back every frame** (`gbx::putClutch`). The function still returns the
  drive state, the no-torque flag, the clutch float, the countdown and the clutch target; the ceiling is left as the
  game last had it, so it can rise with speed while the pin lasts. This is the half that actually frees a car: with it
  in place the widen-only guard above would still have been comparing against a number LSW itself had written.
- **`releaseHold` gives the ceiling back** when the pin ends, from `holdOrig`, together with the limits, the gate and
  the clutch. Nothing LSW opened is left open in a box it has walked away from (§2 of the spec).
- **`bridge::Info` gained `entryLimit`**, read in `onEnter` before LSW writes anything, and the three gearbox verdict
  lines print the pair: `limiter 4, the game's own 1` is a ceiling LSW raised, equal numbers are a ceiling it left
  alone. It is on the four-second heartbeat (single value), the unblock line and the give-up line.
- **`clutch pressed N` now counts presses, not updates.** The standing rung holds a press down for as long as the box
  is short of its gear, so the counter ran once per update and could never be read against `lifted`, which counts one
  event. A real session showed the shape of the mistake: `clutch pressed 1337 / lifted 2`. Both numbers are now
  episodes, and "a press with no lift behind it" is the comparison the docs already claimed it was.

## 3. Coverage

| rule | proven by | mutant |
| --- | --- | --- |
| open the ceiling, never close it | `test_bridge` (held box: 6 survives a pin at 2 and at 4), `test_bridge` non-held block, `test_loop` rigI through the detour | L1 killed, 5 checks |
| the ceiling is written at all | `test_bridge` (a box clamped at 1 is raised to the pin and stays), `test_loop` rigI's `opened` counter | L2 killed, 2 checks |
| no per-frame hand-back under a hold | `test_bridge` (an opened ceiling stays open across updates), `test_loop` rigI | L3 killed, 4 checks |
| the ceiling comes back with the hold | `test_bridge` release checks, both held and non-held | L4 killed, 1 check |
| the entry reading exists | `test_bridge` (`entryLimit 6/endLimit 6`, `entryLimit 1/endLimit 4`) | L5 killed, 2 checks |
| presses count episodes | `test_bridge` (a press held over a second update is still one press) | L6 killed, 1 check |

rigI in `test_loop` is the one rig that seeds a limiter *under* its pin (`F_LIMIT_GEAR = 0`), because that is the only
case the write is for. It used to seed 5 and expect LSW to narrow it to 1, which is this batch's bug written into a
test - the reason the regression reached a car in the first place. Both directions are now asserted where they belong.

## 4. What to look for in game

After a full restart, on a car that batch 9 refused to shift:

- a `holding the box` line with `limiter` **above** the pin (`asked for 2, ... allowed 1..2, limiter 6`) - the clamp is
  gone and the car is allowed to rev into the gears the game thinks it has reached;
- `this gearbox takes the gear it is sent once ... - asked N, now in N, held a..b, limiter X, the game's own Y` -
  the rung that worked, and whether the ceiling was LSW's doing or the game's;
- `clutch pressed N / lifted M` close to each other, both possibly zero;
- and, if a change still fails, `gearbox not answering` followed by toggling the switch - the give-up is still sticky,
  and how often it fires per minute is now the number that decides whether to make the next shift re-arm it by itself.

## 5. Still open

1. **The sticky verdict is the report.** One unanswered order ends LSW's hold on that box until the driver toggles the
   switch, and a driver who does not know that reads it as the mod dying mid-ride. Candidate: the driver's *next*
   gear press re-arms the ladder (still handing the box back in between), so the retry is the press rather than the
   switch. Not done in this batch: it reverses a documented decision and needs its own drivability evidence, and the
   22:33-22:34 log shows a fresh attempt can also stall the car.
2. **`asked 2, in 1 wanting 2` does not mesh on three of four vehicles** while a fourth took 0→1→2→3 in 40 ms. Not
   explained. The revs in the same lines are impossible (`12343 rpm` against `redline 6600`, `8018 rpm` at 21 m/s in
   the box's own first), which points at LSW's crank model rather than at the transmission: a shift the game's own
   logic would refuse for rev-matching is indistinguishable, from here, from a box that ignores orders. That is the
   next thing worth measuring, and `limiter` plus `rpm` on the heartbeat is what makes it measurable.
3. **Downshifts** are still unproven on any vehicle: `asked 3, in 5 wanting 3` (batch 9's session) and `asked 2, in 3
   wanting 2` (batch 10's) both reached the verdict, and in the second case the gear arrived only after a switch
   toggle, with no rung credited.
4. **Gearbox discovery** still takes seconds after mounting (2.4-17.5 s on a warm ring, 51.7 s cold) and reports
   `0 candidates` on every vehicle so far: the finder is working from sightings of LSW-shaped writes, not from a list.
5. The **sixth `DISABLE_CONTROL_ACTION`** so the clutch stops opening the game's own menus - awaiting a go-ahead.
6. Whether the **standing arrangement** now fires in play on the vehicles that need asking: the batch-9 log had none,
   this one has three unblock lines, and none of them was reached through the standing path.
7. `F_ENGAGED` is still never written (recorded decision), the **drive state 4** and **RVA** proofs are still
   1.0.2.1-only, the `CBikeGearbox` question is open, `ratio_6 = 0.75` is still residue in
   `[vehicle_3212211729]`, the optional GPL-3.0 LICENSE is unwritten, and `docs/testing.md` items 16-21 remain
   undriven by a human.

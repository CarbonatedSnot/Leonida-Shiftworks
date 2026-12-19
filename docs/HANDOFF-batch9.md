# Handoff — the "drive the box on the answer it gave" batch (batch 9)

> **Superseded by [HANDOFF-batch10.md](HANDOFF-batch10.md).** The standing rung and the clutch-press release both
> worked as written - a car in batch 9's own follow-up session answered the countdown rung three shifts running, the
> first time this build credited a question with a real gear. What batch 9 left behind was a write it had inherited:
> the pin put the top of its own range into `F_LIMIT_GEAR` on every update and handed the box its pin-start number back
> just before that, so a held car never had a ceiling of its own, and `clutch pressed` counted updates instead of
> presses. Batch 10 makes the limiter widening one-way, stops the per-frame hand-back, gives the ceiling back on
> release, prints the game's own number beside LSW's, and counts a press once. Read batch 9 for the standing rung, the
> press lift and the wording change; read batch 10 for the car report and for what the 22:29-22:50 session showed.

Written 2026-12-16, straight after batch 8. Code-complete, test-green, deployed to
`F:\VODKA\mods\ShiftWorks.asi` (22:28:39, md5 `4bf90e23f061c2b599c3b0a0a1f4bf75`, 356,864 bytes, same bytes as
`build\ShiftWorks.asi`; it replaces the 21:43 batch-8 file, md5 `bcce66f101260d71f91533c21bc6cdc1`). Nine host
suites, **1,080 assertions**, all passing, plus an 18-mutant pass over every
rule this batch added. **Not yet loaded by a running game** - no VODKA or game process was running at deploy time,
so the next launch takes it in.

Runtime: VODKA `F:\VODKA\vodka-launcher.exe`, mod folder `F:\VODKA\mods`,
log `F:\VODKA\mods\ViceHook.log`, settings `F:\VODKA\mods\LeonidaShiftWorks.ini`.
Repo `F:\Leonida ShiftWorks` is not a git repo, so there is no commit to diff against.

---

## 1. What batch 8 proved, and what the report actually was

Batch 8's build *was* loaded, and the player's complaint came back as: **shift stuck in all gears from 2-6**. The
session log (written 21:44-21:56, model `0xBF767611`, gearbox `0x26CC69190`, redline 13750) is still on disk, and it
does not say what the report sounded like:

```
[21:46:29] LSW: this is my gearbox: 0x26CC69190 - 24.2 s after getting in, 0 candidates, 12587 sightings
[21:46:29] LSW: manual on - asked 0, in 0 wanting 0, allowed 0..0, 13619 rpm, throttle 1.00, grip 100%, 0.0 m/s
[21:46:39] LSW: shift stuck - asked 1, in 0 wanting 1, allowed 0..1, 9816 rpm, ... 21.2 m/s
[21:46:45] LSW: shift stuck - asked 2, in 0 wanting 2, allowed 0..2, 7413 rpm, ... 15.9 m/s
[21:46:49] LSW: shift stuck - asked 3, in 0 wanting 3, allowed 0..3, 7041 rpm, ... 15.1 m/s
[21:46:55] LSW: shift stuck - asked 5, in 0 wanting 5, allowed 0..5, 4817 rpm, ... 10.6 m/s
[21:48:23] LSW: holding the box - asked for 5, ... in 0 wanting 5, allowed 0..5, ... limits kept 6195 / moved by the game 0,
               gate kept 3639 / rewritten 0, 6200 updates
[21:56:13] LSW: shift stuck - asked 3, in 5 wanting 3, allowed 3..5, 8821 rpm, ... 46.7 m/s
[21:56:28] LSW: gearbox not answering - asked 0, in 5 wanting 0, allowed 0..5, 9719 rpm, ... 14.3 m/s
[21:56:28] LSW: this gearbox will not take the gear it is sent, so the game is driving it - asked about its shift
               countdown and its clutch - map 0..5 of 6, reverse -1, box says first 0, ... ratios 0:2.59 ... 5:1.00
```

Four things to read off that, in order of how much they change the plan:

1. **The box got to index 5.** At 21:46 it was `in 0 wanting 5`; at 21:56 it was `in 5`. Every gear from second to
   sixth arrived, so this is not a transmission that ignores orders. It is one that takes seconds to run them, and
   `shift_patience` (still 1.5, the default) is shorter than that.
2. **No rung was ever credited.** The line `this gearbox takes the gear it is sent once ...` appears nowhere in the
   file, which means the mesh never coincided with a question being down. Whatever moved that box, LSW's ladder did
   not observe itself doing it. Everything in this batch about "the answer a box gave" is therefore proven in the
   stand-in world and **never yet on a real transmission** - including the note that the previous version of these
   docs quoted as coming from this log, which did not survive re-reading the log.
3. **`shift stuck` was a lie about LSW, not about the bike.** The note is written on every frame a rung is down
   (`lsw_sim.cpp`, the `askSlot_ >= 0` branch), so the plate called a working gearbox broken for as long as it took
   the box to answer, and the log line the player pasted was that wording. This is the single change in this batch
   that the report asked for directly.
4. **A downshift genuinely failed.** `asked 3, in 5 wanting 3, allowed 3..5`: the range was opened down to the gear
   being asked for, the box stayed in 5, and after all four questions LSW handed it back. Up had worked; down did
   not. That is the open fault, and nothing in this batch fixes it.

Also still there, and worse than reported: `24.2 s after getting in` and, on the second mount,
**`148.5 s after getting in, 0 candidates, 72644 sightings`**. The bike's box is found by sighting writes, not by a
candidate list, and the player cannot use manual mode until that finishes.

## 2. The three changes

### 2a. `asking the gearbox`, not `shift stuck`

`src/lsw_sim.cpp`, the ladder branch. A shift that LSW is currently working on is described as what it is;
`gearbox not answering` stays the only wording that says something is wrong, and it is only reached with all four
questions spent. Because the beat line in `docs/testing.md` and section 6c of the log are both built from
`cmd.note`, one string fixes the plate, the log and the pasted evidence at once. Nothing else keys on the wording:
no UI branch, no config value, no other test.

### 2b. The standing rung

Batch 8 remembered *which* question a box answered and asked it first from then on. That still left every later
change waiting a patience before anything was written, then another before the box was believed - so a box that
needed asking cost about two patiences every single shift. Now the answered rung's writes go out with the order
(`src/lsw_sim.cpp`, the `standing_` block):

- keyed on `shortBox` / `wantAge_` rather than `ordered` / `orderAge_`, i.e. on the box being short of the gear it was
  sent, **not** on the box's own claim that a change is already running. Gating it on `busy` as well was the first
  attempt here and it was removed: `snap.shifting` is simply `engaged != wanted`, so a box that is late is by
  definition "busy", and a fix that waits for the box to stop claiming it is shifting waits for the very thing it is
  meant to work around. A mutant putting the `!busy` gate back is caught (M5).
- the countdown is *started*, on the first frames only, exactly as the ladder starts one; the press, on a rung that
  carries one, is held while the box is short and no longer.
- `standing_` and `prefer_` are dropped on leaving the vehicle and on switching manual mode off. A settled arrangement
  carried into a different transmission is a guess dressed as a measurement, and the switch is the player's way of
  asking for another try. `prefer_` had no reset before this batch - found while writing the tests, not in play.

### 2c. The press is let go of while the pin stays on

The leak batch 8 left: with `bridge::holding()` true, nothing ever lifted a `F_CLUTCH_TARGET` that an earlier order
had pressed, because a held box is deliberately never handed its own bytes back. Now:

- `gbx::putTarget` writes that one field and cannot reach the limits, so lifting the clutch does not unpin the gear;
- `State::pressWas` / `pressLift` notice the frame an order stops asking, and `onReturn` writes back
  `s.holdOrig.clutchTarget` - what the box had when the pin went on;
- changing gearbox objects drops the memory rather than lifting anything (what was pressed in the last transmission
  is not a number belonging to this one);
- `Info::presses` / `lifts` are counted and printed in the heartbeat as `clutch pressed N / lifted M`, so a press with
  no release behind it is visible in a session instead of in a repair.

Measured in the stand-in world: first change on a box needing the press 364 frames, the next one 13; on a box
needing a countdown started, 182 against 13.

## 3. Coverage

| new coverage | breaks if |
| --- | --- |
| `pressShift` helper in `test_sim`: the change that needed asking is labelled as asking and never as failing; the change after it carries no note, lands inside one patience, and is a fraction of the frames of the first; getting out and switching manual off both hand back the answer and the question order | standing block off: 4; answer not latched: 6; `!busy` gate put back: 2; `wantAge_` never reset: 4; any of the four resets: 1 each |
| rig `K` in `test_loop` (`needsPress` box): the gear arrives only with the press, the field is back at the box's own number the frame the change ends, the pin never came off, presses and lifts both move, the log names the rung, and `live().standing` is seen | never lifted: 2; lifted to a written nought: 1; press not remembered: 2; `standing` not published: 2 |
| rig `L` (a second `needsKick` box, this one read through the standing path): the first change waited and said `asking the gearbox`, the second landed while the box still claimed it was mid-shift, and the plate stayed silent through it | standing countdown not started: 2; box-change reset removed: 1 |
| `test_bridge`, binary mode so only the lift can move the field: a held press survives the hold, is released on the frame asking stops, leaves the limits pinned at 2/2/2, does not outlive the pin, and is never lifted in another box | same as rig K, plus the counters |
| `L.standing` published to `ui::Live` and asserted in both rigs, rather than existing as a field nothing reads | not publishing it: 2 |

All 18 mutants in `build/_mut9.py` are caught; none of them is caught only by a message change.

## 4. What to look for in game

The rider-facing steps are in the reply to this batch. Expected on the same bike, same keys:

1. The first up tap may sit for a second or two and read **`asking the gearbox`** instead of a failure, then take the
   gear. That wording is the fix, not a new symptom.
2. If a line `this gearbox takes the gear it is sent once ...` appears, every later change should arrive with **no note
   at all**, quickly. If it never appears - as in the 21:46 session - the standing path is not what makes this bike
   shift, and the ride is still governed by `shift_patience` against however long the box actually takes.
3. **Downshift is the thing to test on purpose.** From speed, in a middle gear, tap down and watch whether the box
   comes down at all. `asked 3, in 5 wanting 3` followed by `gearbox not answering` is the failure to reproduce.
4. `clutch pressed N / lifted M` on the heartbeat should track each other. Both zero is normal for a box that never
   needed pressing.

Raising `shift_patience` to 3 in the ini is *not* a fix worth asking the player to make: the plate now says what is
happening during the wait, and a patience long enough for this box would delay the questions that may be the only way
another box ever shifts. It stays a knob for the player to try, not a step in the instructions.

## 5. Still open

- **The downshift that never meshes** (section 1, point 4). No hypothesis yet: the range is opened to `3..5`, the pin
  holds, the game is not moving it (`moved by the game 0`), and the box stays in 5. The next batch needs either a
  session log that shows what the box does with `wanted` on the way down, or a rig that models a box that only obeys
  one direction, which is cheap to add to `fake_game.h`.
- **The bike taking 24-148 s to be found.** `0 candidates` on that vehicle means the finder's candidate pass sees no
  gearbox and only the sightings accumulate. This is the same report as "it doesn't load up as soon as i enter a
  vehicle", now measured on two mounts.
- **Whether the standing path ever fires in play.** No real box has been observed answering a rung. If none ever does,
  the ladder is dead code kept alive by host rigs, and the honest change is to stop asking and raise the patience
  instead - which the log for one more ride would settle.
- `F_ENGAGED` is still never written (batch 8's reasoning stands: forcing the index would be spoofing, not shifting).
- The `F_LIMIT_GEAR` re-clamp question from batch 8 is **unresolved and its supporting log is gone** - the field is
  only printed on the unblock line, and no session has produced one.
- A sixth `DISABLE_CONTROL_ACTION` so the clutch stops opening the game's own menus - batch 2's open item, still
  awaiting the go-ahead.
- On-vehicle proof of drive state 4 and the RVA on builds other than 1.0.2.1 (LIMITATIONS §10); whether the bike has a
  second gearbox object (`CBikeGearbox`); stray `ratio_6 = 0.75` residue in `[vehicle_3212211729]` of the ini.
- `docs/testing.md` drives 16-21 are still un-driven by the player; item 21 now asks for the downshift specifically.

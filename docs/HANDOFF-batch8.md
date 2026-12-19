# Handoff — the "ask the gearbox" batch (batch 8)

> **Superseded by [HANDOFF-batch9.md](HANDOFF-batch9.md).** The ladder this batch added works as designed, but two
> things about it turned out wrong in play. It only *reordered* the questions, so a box that answered still waited a
> patience before the answer was applied on every change after that; and the note it writes while a question is down
> read `shift stuck`, which a real motorcycle showed to be a false report - the box reached sixth gear with that note
> on it and no rung ever credited with the change. Batch 9 applies the answer as the order goes out, lifts the clutch
> press it stops asking for, and renames the note to `asking the gearbox`. Read batch 8 for the four questions and the
> give-back; read batch 9 for what happens after a box answers, for the held-pin release rule this batch left in
> `F_CLUTCH_TARGET`, and for what the 21:46 session log actually showed.

Written 2026-12-16, straight after batch 7. Code-complete, test-green, deployed to
`F:\VODKA\mods\ShiftWorks.asi` (21:43, md5 `bcce66f101260d71f91533c21bc6cdc1`, same bytes as
`build\ShiftWorks.asi`). Nine host suites, **1,029 assertions**, all passing. **Not yet loaded by a running
game** - a full VODKA quit and relaunch is what takes it in.

Runtime: VODKA `F:\VODKA\vodka-launcher.exe`, mod folder `F:\VODKA\mods`,
log `F:\VODKA\mods\ViceHook.log`, settings `F:\VODKA\mods\LeonidaShiftWorks.ini`.
Repo `F:\Leonida ShiftWorks` is not a git repo, so there is no commit to diff against.

---

## 1. What batch 7 proved, from the live log

Batch 7's build *was* loaded (log written 21:22), and the report that came back was narrower than the last
one: **first gear works**. `manual on - asked 0, in 0 wanting 0` and a plate reading `1` are the
`F_FIRST = 0` fix landing on a motorcycle, and `limits kept 1320 / moved by the game 0` plus
`gate kept 419 / rewritten 0` say the box is honouring everything LSW writes to it.

What does not work is one thing: the upshift.

```
LSW: holding the box - asked for 1, at the end of the last update it was in 0 wanting 1, allowed 0..1,
     rpm 12174 (redline 13750), throttle 1.00, grip 100%, mid-shift, limits kept 1320 / moved by the game 0,
     gate kept 419 / rewritten 0, 1325 updates
LSW: gearbox not answering - asked 1, in 0 wanting 1, allowed 0..1, 11618 rpm, ... 25.1 m/s
LSW: this gearbox will not take the gear it is sent, so the game is driving it - map 0..5 of 6, reverse -1,
     box says first 0, asked 1, it is in 0 wanting 1, held 0..1, ratios 0:2.59 1:2.06 2:1.74 3:1.46 4:1.19 5:1.00
```

The order reaches `F_WANTED`, is never copied to `F_ENGAGED`, and the new safety net fires exactly as
designed. The rider's words for it - *"the bike starts to bog and then gives that error"* - are the same
event: the box is holding the bike in its first ratio at the rev limiter, so the speed stops coming and the
verdict follows. The bogging is not a second fault.

So batch 7 answered "is the mod asking for the right gear". This batch is for the question left over: **why
does the box not change gear, and can it be made to.**

## 2. The three fields the pin was missing

A gearbox does not mesh a gear because a plugin wrote one. Something has to *start the change*, and until
now LSW never touched the fields that say so (`src/lsw_game.h:36,42` and the clutch target at `0x60`):

| field | what LSW did before | what it does now | where |
| --- | --- | --- | --- |
| `F_LIMIT_GEAR` `0xe0` | never written, never saved | opened to the top of the pin, on every pinned order, from the first frame of manual mode | `src/lsw_loop.cpp` `orderFor()` |
| `F_SHIFT_TIMER` `0x70` | `Order::clearShiftTimer` existed and nothing ever set it | started (`0.12f`) for a few frames, and separately ended (`0.0f`) | `src/lsw_gbx.cpp` `putGears()` |
| `F_CLUTCH_TARGET` `0x60` | only written by the analog tier, as the grip | pressed to `0.0f` for the length of a dwell, on any tier, ahead of the analog write | `src/lsw_gbx.cpp` `putGate()` |

The limiter is the strongest candidate for this bike: `F_HIGHEST` was being pinned to 1 while the box's own
limiter was free to still say 0, which is a gear that can be recorded and never taken. It is written as part
of the pin rather than as a probe, because a limiter that contradicts a range LSW has already decided is not
a question, it is a bug in the pin.

## 3. The ladder, and what it does not do

`src/lsw_sim.cpp` keeps batch 7's patience timer and inserts four questions ahead of the verdict, one
`shift_patience` (1.5 s) each: start the countdown · end a stalled one · start it with the clutch pressed ·
end it with the clutch pressed (`kAsks`, `askAt()`). The state is `askSlot_ / askAge_ / prefer_`.

Four rules in it matter, and each is the reason a naive version would have made things worse:

- **A countdown is started, not held.** The timer is written only inside the first 0.05 s of a dwell
  (`if (askAge_ < 0.05f)`). Re-asserting `0.12f` every frame would stop a box that ticks it from ever
  reaching nought - the probe would have prevented the very mechanism it was looking for.
- **The press is the game's clutch, not LSW's.** `F_CLUTCH_TARGET` is written after the mode switch in
  `putGate()`, and `F_CLUTCH_NOW` is left to whatever tier is carrying torque, so the gauge keeps reporting
  the real drivetrain state while the question is down.
- **The rung a box answered is asked first from then on** (`prefer_`), and is per-vehicle: `Sim::reset()`
  runs when the signature changes, and `accept()`, a stall, manual-off and getting out all close the ladder.
  A box that meshes on its own is never asked at all.
- **Every one of the three is put back.** They are saved with the range in `gbx::Saved` and restored by
  both `restore()` and `putClutch()` - so a release, a hand-back, a `stop()` or an `aim()` change leaves the
  box with the limiter, timer and clutch target it was found holding. A `F_CLUTCH_TARGET` left at nought is a
  transmission the game goes on being told is disengaged: a control stuck in the gearbox (§2 of the spec).

The verdict itself is unchanged: sticky per vehicle, pin dropped, controls released, plate switched to the
gear the box reports, one log line with the whole gear map - now also naming what was tried
(`asked about its shift countdown and its clutch`).

## 4. Plumbing that the ladder needed

- `gbx::Order` gained `shiftTimer / limitGear / clutchTarget`; `clearShiftTimer` is gone (a float expresses
  both "leave it" and "nought" now).
- The packed handoff in `src/lsw_bridge.cpp` carries them across the single 64-bit store: timer as 10 bits of
  20 ms at bit 29, limiter as 6 bits at 39, clutch target as 7 bits at 45, each with nought meaning "not
  asked" so that a timer of exactly `0.0f` stays distinguishable from silence.
- `bridge::Info` gained `endLimit`, the limiter as the box was holding it when the update finished, and it is
  on the unblock log line - which is how a session will say whether the write stuck or the game re-clamped it.
- `sim::Command` gained `shiftTimer / pressClutch / ask / answered`; `Loop::orderFor()` maps them onto the
  `Order`, and `Loop` logs the answered rung once per vehicle (`unblockLogged_`).

## 5. Coverage added, and what each rule fails without it

| new coverage | breaks if |
| --- | --- |
| `firstGear` rule table, the bike ladder, the four questions asked in order, started-vs-held countdown, the answered rung remembered, an answering box never asked (20 sim checks) | asking one question then giving up: 6 fail; holding the countdown: 1; forgetting the rung: 2 |
| `needsKick` rig `J` in `test_loop`: a box that meshes once its countdown is started shifts to index 1 then 2, keeps its pin, keeps its plate, logs the rung, and is left with its own limiter/timer/clutch after `stop()` | removing the limiter write: 2 fail (this rig and rig I) |
| rig `I` extended: all four questions are seen written into a real box through the hook before anything is handed back, and the verdict line names them | not saving the timer: 1; not restoring the three on release: 1 each |
| `packOrder`/`unpackOrder` round-trips for the three fields, including "none asked" and "exactly nought" | - |
| `putGears`/`putGate`/`restore` writes and put-backs in `test_gbx`, and the released-order target in `test_bridge` | - |

One test had to be *corrected* rather than extended, and it is worth knowing: `test_bridge` used to assert
that an unheld analog order left its grip in `F_CLUTCH_TARGET` after the update. Now that the target is
restored with everything else, that assertion is the bug - a box still being told LSW's grip after LSW let go.
It checks the grip the update *ran on* (`info().endClutch`) and that the target comes back to the box's own
number instead.

## 6. What to look for in game

The rider-facing steps are in the reply to this batch; the short version is relaunch VODKA, get on the bike,
stall it, take first, tap up. Three outcomes, all of them useful and all of them logged:

1. **It goes into 2nd.** Either the limiter write fixed it on the first frame - nothing says so, the bike just
   shifts, and `manual on` shows `asked 0, in 0 wanting 0` with no `shift stuck` - or the plate reads
   `shift stuck` for a second and the gear lands, with one line naming which question the box answered.
2. **It says `shift stuck`, fails all four, and reads `gearbox not answering`** - batch 7's behaviour, now with
   the record of what was tried.
3. **Something else**: the plate, the `holding the box` heartbeat and the verdict line together.

Send `ViceHook.log` from a ride either way. The two lines to look for are
`LSW: this gearbox takes the gear it is sent once ...` and `LSW: ... asked about its shift countdown and its clutch`.
`F_LIMIT_GEAR` is on the first of them as `limiter N`, which is the number this batch most wants to see.

## 7. Still open

- **Which of the four writes a real box needs, if any.** No host test can say; §6 is the experiment.
- **`F_ENGAGED` is still never written.** Forcing the gear index would make the plate and the game agree on a
  box that has not meshed, which is spoofing rather than shifting, and would leave the physics step driving a
  gear that is not there. Held back deliberately until the questions are known to be exhausted on a vehicle.
- A bike's `F_LIMIT_GEAR` being *re-clamped* by the game between updates is not yet distinguished from it
  holding LSW's value: `info().endLimit` is written after each update, so a session can tell the two apart, but
  no host rig models the re-clamp. If the log shows `limiter 0` while pinned `0..1`, that is the next fault.
- The second gearbox object question (`CBikeGearbox` vs the box being aimed at) is untouched: the log line
  `candidate list empty, 8113 sightings` from the finder still suggests the player's box is named by a
  stationary search rather than by the candidates. A box that answers none of the four questions makes that the
  next investigation.
- A sixth `DISABLE_CONTROL_ACTION` so the clutch stops opening the game's own menus - still batch 2's open item,
  still awaiting the go-ahead.
- `docs/gearbox-notes.md` now documents the three writes; the deep-read ratio table and drive state 4 still
  want an on-vehicle proof on other builds (LIMITATIONS §10).
- Stray `ratio_6 = 0.75` residue in `[vehicle_3212211729]` of the ini (noted in batch 7).
- Manual drives 16-20 in `docs/testing.md` are still un-driven by the player; item 21 now includes this
  batch's two outcomes and item 22 was not needed.

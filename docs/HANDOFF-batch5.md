# Handoff — LSW driveability batch (batch 5)

Superseded as the current build by [HANDOFF-batch6.md](HANDOFF-batch6.md); the md5 below is the bytes
this batch deployed, not the ones in `F:\VODKA\mods` now.

Written 2026-12-16. This batch is code-complete, test-green, and deployed to
`F:\VODKA\mods\ShiftWorks.asi` (20:23, md5 `2bddeb1ce16b93c692b31e44f5cd7d2a`, same bytes as
`build\ShiftWorks.asi`). Nine host suites, ~900 assertions, all passing.

Runtime: VODKA `F:\VODKA\vodka-launcher.exe`, mod folder `F:\VODKA\mods`,
log `F:\VODKA\mods\ViceHook.log`, settings `F:\VODKA\mods\LeonidaShiftWorks.ini`.
Repo `F:\Leonida ShiftWorks` is not a git repo, so there is no commit to diff against.

---

## 1. The report this batch answered

> now when pressing gas it goe sbut the car dies out and the clutch does work but now when im
> pressign gas and i click clutch it speeds up a little and when i switch to neatral its like another
> first gear and sometimes when i want to downshift it doesnt let me i also want to be able to clutch
> dump basically when i hold gas and clutch and let off clutch fast theres alot of wheelspin

narrowed by the driver to: *"ok it works really good in first gear then second it bogs down stops going
and doesnt downshift after that"*.

| # | Symptom | Outcome |
| --- | --- | --- |
| S4 | downshifts refused, car dead after second | **fixed** — the pin now spans the gear the box is standing in |
| S2 | touching the pedal made the car *speed up* | **addressed** — no shift is ordered inside the patience window of a dumped release |
| S1 | pulls under throttle, then dies out | consequence of S4; the lugging and stall tests resume once the box is believed honestly |
| F1 | clutch dump ⇒ wheelspin | **implemented**, within what the layer allows — see §3 |
| S3 | neutral drove like another first gear | explained by S4 (a box outside its own range answers nothing); no separate cause found |
| S5 | "takes about 30 seconds before i can use manual mode" after getting in | **fixed** — the search ring was drained newest-first with the cursor jumping to the end, so a box that updates early in the physics step was never read at all |

## 2. What carries the fix

- `sim::Sim::pinRange` in [src/lsw_sim.cpp](../src/lsw_sim.cpp) replaces both pin sites. While a change is
  in flight the window runs from the box's *engaged* gear to the one it was sent to, and closes behind it.
  In first with reverse available the floor stays the reverse index by design.
- `busyAge_` / `cfg.shiftPatience` (1.5 s default): `snap.shifting` is only believed for that long. All four
  former uses of the flag now read `busy`, so a hung claim expires instead of vetoing the rest of the session.
- The dump: `rawInAge_` / `dumpHold_`, gated on `cfg.clutchDump && geared && throttle >= dumpThrottle`,
  detected on the raw pedal demand (floor → fully off inside `dumpWindow`), one hold per press.
- New config keys, all round-tripped through the ini: `shift_patience`, `clutch_dump`, `dump_pedal`,
  `dump_window`, `dump_throttle`, `dump_hold`.
- New rows: **Transmission → how long a shift is believed**; **Clutch Settings → clutch dump / how fast it
  has to be / how long it stays open**. All four are in the per-screen reset.
- Gauge: the clutch bar goes solid and the note reads DUMPING while the drivetrain is held apart.
- Logging: the heartbeat carries `rpm`/redline/`throttle`/`grip`/state (`settled` `mid-shift` `grinding`
  `dumping`); a refused shift writes its reason once with the same numbers; `describeInfo` gained
  `gate held %d / rewritten between %d`.
- `tests/fake_game.h`: `makeUpdateFn(keepsAnalog, reassertsGate, needsRoom)` — the fourth gearbox shape, the
  one that will not move unless its own gear is inside its own range. That shape is what the field session hit.
- **S5** was in `bridge::drainSights`, not in the model: it walked the sighting ring newest-first, took
  `kSights` distinct boxes and set the cursor to the end. The physics step updates the player's box among the
  first of them on a busy street, so it was outside the window on every single frame and the finder could not
  score what it never saw. It now walks **oldest-unread-first**, returns the cursor where the pass stopped,
  and counts slots the writer overwrote before they were read as `info().sightsLate`. `kSights` went 16 → 48
  so one pass keeps pace with traffic instead of falling behind it. Two restart cases are handled explicitly:
  `since == writeNo` means nothing new (return the cursor unchanged), `since > writeNo` means the hook came
  out and went back in (start again at the oldest live slot) — without that second case a stale cursor strands
  the search permanently, which the new `test_bridge` block asserts.
- The aim line in [src/lsw_loop.cpp](../src/lsw_loop.cpp) now carries the wait: `0.9 s after getting in,
  27 candidates, 640 sightings (0 too late to read)`, from `carAt_` set on `ch.entered`/`ch.switched`.

## 3. What this build cannot do, and does not claim

LSW opens the torque path, holds it while the revs come up, and lets the plates back together with the
throttle down. It cannot write a torque value, an engine rev or a slip request — the game computes engine
torque itself. So a dump's breakaway is the game's traction model reacting to plates arriving closed with
the crankshaft above the wheels; on a car whose traction control is doing its job the result is a shove
rather than smoke. Full statement: [LIMITATIONS.md §12](../LIMITATIONS.md).

## 4. Evidence, and how it was checked

Three mutation checks were run by reverting the fix and rebuilding, so the new tests are known to be load
bearing: with the old pin, 5 loop + 4 sim assertions fail; with infinite patience, 2 sim; with the dump
default off, 3 sim. Removing `{F::kShiftPatience, 0}` and `{F::kDumpWindow, 0}` from the UI plans fails 4
`test_ui` assertions. Reverting the drain to newest-first with a 16-box budget fails 5 of the new
busy-street checks in `test_loop` — the rig reproduces S5 rather than merely describing it.

## 5. Still open from earlier batches

- a sixth `DISABLE_CONTROL_ACTION` held back in `nat::Controls`, so the clutch stops opening the game's own
  menus while it is held — waiting on the driver's go-ahead (batch 2).
- on-vehicle proof that the gear digit sits where it should relative to the minimap, and that
  drive state 4 is honoured on a shipped PC build (LIMITATIONS §10).
- optional GPL-3.0 `LICENSE`.

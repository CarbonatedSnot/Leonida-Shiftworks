# Handoff — the motorcycle batch (batch 7)

Superseded as the current build by [HANDOFF-batch8.md](HANDOFF-batch8.md); the md5 below is the bytes this
batch deployed, not the ones in `F:\VODKA\mods` now. The correction that matters: the last paragraph's
"Not yet driven in game" turned out to be wrong - the build *was* loaded, and the session that followed is what
batch 8 was written from. First gear works on the bike now; the upshift is the remaining fault.

Written 2026-12-16, straight after batch 6. Code-complete, test-green, deployed to
`F:\VODKA\mods\ShiftWorks.asi` (20:59, md5 `4c57eedab1525c04a2e95ea1c0625ba0`, same bytes as
`build\ShiftWorks.asi`). Nine host suites, 987 assertions, all passing. **Not yet driven in game**:
the launcher (`vodka-launcher.exe`, PID 23200) was up with no game process at deploy time, so nothing
after batch 4 has been loaded by a running game.

Runtime: VODKA `F:\VODKA\vodka-launcher.exe`, mod folder `F:\VODKA\mods`,
log `F:\VODKA\mods\ViceHook.log`, settings `F:\VODKA\mods\LeonidaShiftWorks.ini`.
Repo `F:\Leonida ShiftWorks` is not a git repo, so there is no commit to diff against.

---

## 1. The report this batch answered

> once again the rpms decrease when letting off clutch and bike is moving in gear full throttle and only
> goes when i engage the clutch and do clutch dump but then rpms go right down again and the car bogs down
> until stall

## 2. What it actually was

**LSW was one gear tall on every motorcycle.** Nothing in the code distinguished bikes from cars; the fault
was in how a gearbox's *first gear index* was read.

- `F_FIRST` (+0xe8) is the index of the first forward gear. A car keeps index 0 for reverse, so its first
  gear is index 1. A motorcycle has no reverse and its first gear **is index 0**.
- `LeonidaShiftWorks.ini`'s two bike-shaped profiles say so directly: `[vehicle_3212211729]` and
  `[vehicle_3734309829]` both carry `gears = 6, first = 0, reverse = -1`, while the car profiles carry
  `first = 1, reverse = 0` with a negative `ratio_0`.
- Four places in the code read that zero as a failed read: `sim::clampGear`, the clutch-dump `geared` test,
  the down-ladder's `first`, `Loop`'s binding→index mapping and its index→plate-number mapping, each with
  `gears.first > 0 ? gears.first : 1`.
- So `Sim::step`'s manual-on adoption (`selected_ = clampGear(snap.engaged)`, lsw_sim.cpp:147) turned a bike
  sitting in index 0 into LSW believing it was in index 1 — and the log shows exactly that:
  `LSW: manual on - asked 1, in 0 wanting 1, allowed 0..1, 13178 rpm, throttle 1.00, grip 100%, 31.2 m/s`.
- From that frame the box forever reported `engaged != wanted`, which the bridge turns into `shifting`, which
  turns into `busy`, which is what suspends a queued tap, freezes calibration and vetoes the stall tests — and
  keeps `pinRange` wide at `0..1` so the box is never allowed to close on anything. `mid-shift` across 968
  updates, with `limits kept 963 / moved by the game 0`, is a mod waiting on a change it had itself misnumbered.
  Revs falling away under full throttle, drive only from a dumped clutch, then bogging to a stall, follow.

Retro-explains batch 5's *S3 — "when i switch to neatral its like another first gear"*: on a box with
`first = 0` there is no index below first for neutral to occupy, which the earlier batch attributed solely to
the pin range.

## 3. What carries the fix

1. **`sim::firstGear(const Gears&)`** ([src/lsw_sim.h](src/lsw_sim.h), added at the `Gears` struct). Honours a
   box's own zero, and only a trustworthy one: `first == 0` is a gear unless `reverse == 0` already sits there,
   in which case the car layout wins; a negative `first` falls back past the reverse. All five old clamps now
   call it (lsw_sim.cpp:31, 57, 125, 249, plus the lug/stall guards at 444/453; lsw_loop.cpp:238, 597).
2. **A box that never takes the gear is handed back** (lsw_sim.cpp, the new block after the slip calculation;
   `Command::unconfirmed`, `Sim::unconfirmed()`). `snap.engaged != selected_` with the clutch up, not busy, not
   grinding, counted for `max(shift_patience, 0.5 s)` ⇒ latch: `cmd.pin = false`, torque 1, no analog write,
   so the existing `else { holdLimits(false); silence(); }` at lsw_loop.cpp:251 does the releasing. The plate
   switches to the gear the box reports and reads `gearbox not answering`. Sticky per vehicle; cleared by the
   activation switch (lsw_sim.cpp, the `!in.manual && engagedManual_` branch) and by getting out.
3. **The game's controls go back with its gearbox** (lsw_loop.cpp section 8). Holding the game's shifter for a
   box LSW is no longer ordering around would leave the bike unshiftable by anybody, so `cmd.unconfirmed` is in
   that condition. This is the §2 promise applied to a new exit path, not a new toggle.
4. **One diagnostic line per verdict** (lsw_loop.cpp, section 6d):
   `LSW: this gearbox will not take the gear it is sent, so the game is driving it - map 0..5 of 6, reverse -1,
   box says first 0, asked 1, it is in 0 wanting 1, held 0..1, ratios 0:2.59 1:2.06 …`. It is the line that
   settles, on the next bike session, whether the box ignores orders or was only being mis-indexed.

## 4. Proof

`tests/fake_game.h` gained a fourth gearbox habit, `ignoresGear` — the update copies the order into
`F_WANTED` and never meshes it — which is the shape the bike log showed, plus `kBike` ratios and
`count()/first()/reverse()` accessors. `World::step` in `test_loop.cpp` now derives the meshed-gear pull from
the box's own `F_FIRST` and index count rather than assuming index 0 is not a gear, so the stand-in can express
a motorcycle at all.

Mutations, each reverted after use (`build/m_*.bak`, all three files restored and re-verified green):

| Reverted | Failed |
| --- | --- |
| `firstGear` → `g.first > 0 ? g.first : 1` | 7 sim checks (the bike ladder, both numbering claims) |
| the latch condition → `false &&` | 6 sim checks (give-back, stickiness, display switch) |
| lsw_loop.cpp section 8's `&& !cmd.unconfirmed` | 2 loop checks (controls returned, nothing left held) |
| the two loop-side `firstGear` calls → the old clamp | 3 loop checks (the plate's gear number on a bike) |

New coverage: 24 sim assertions (`motorBike()` gears, the `firstGear` rule table, the bike ladder, the latch
timings, the sticky verdict, open-clutch is-not-dead-box, exit clears it) and 34 loop assertions in two rigs —
`rigH` on a bike-shaped box with an honest update (the map keeps first 0, the plate reads 1, a tap meshes index
1 and the plate reads 2, nothing is handed back), and `rigI` on the same box ignoring orders (latch, pin
released, shifter returned, plate switched to the box's gear, log line once with the map in it, the bike still
ridden by the game, no crank spam, the switch retries).

## 5. What to look for in game

Batch 5's items 16-19, batch 6's item 20 and this batch's item 21 ([docs/testing.md](docs/testing.md)) are all
still un-driven. On a bike, after a full VODKA quit and relaunch:

- `manual on - asked 0, in 0 wanting 0` in the log, and the plate reading **1** while rolling in first;
- revs rising with speed instead of falling away, and a tap up that stays up;
- if the plate instead says `gearbox not answering`, the `will not take the gear` line — send it.

## 6. Still open

- Whether a motorcycle's box takes LSW's gear writes at all (§13's unproven half; only a session can say).
- Whether `first = 0` is real data or the tail of a mis-aimed box: both bike profiles agree on it, and one of
  them also carries a stray `ratio_6 = 0.75` from an earlier 7-index read of the same model hash, which is the
  kind of residue worth a second look at `cfg::writeBox`.
- Batch 2's sixth `DISABLE_CONTROL_ACTION` hold, still waiting on the driver's go-ahead.
- The gear-digit anchor (one real screenshot), drive state 4 on a shipped build, the RVA on other builds
  (LIMITATIONS §10).
- `docs/HANDOFF-batch5.md` and `-batch6.md` are historical; batch 6's md5 is no longer the deployed file.

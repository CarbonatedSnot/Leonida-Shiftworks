# Handoff — the seat batch (batch 6)

Superseded as the current build by [HANDOFF-batch7.md](HANDOFF-batch7.md); the md5 below is the bytes this
batch deployed, not the ones in `F:\VODKA\mods` now.

Written 2026-12-16, straight after batch 5. Code-complete, test-green, deployed to
`F:\VODKA\mods\ShiftWorks.asi` (20:40, md5 `057f9c694f37862c14c65f5d23b73511`, same bytes as
`build\ShiftWorks.asi`). Nine host suites, ~930 assertions, all passing. **Not yet driven in game**:
the launcher was up at deploy time, so nothing after batch 4 has been loaded by a running game.

Runtime: VODKA `F:\VODKA\vodka-launcher.exe`, mod folder `F:\VODKA\mods`,
log `F:\VODKA\mods\ViceHook.log`, settings `F:\VODKA\mods\LeonidaShiftWorks.ini`.
Repo `F:\Leonida ShiftWorks` is not a git repo, so there is no commit to diff against.

---

## 1. The report this batch answered

> also the hud we made stays on screen no matter what id like it to only show if in a vehicle

**Fixed, and it was never only cosmetic.** `nat::Scene` decided whether the player was in the car from
two signals, and both of them survive getting out of a car whose engine is still running:

- `f.riding`, which is the caller saying "the gearbox I hold updated this frame" - true for as long as
  that car is simulated, parked or not;
- `GET_DRIVER_OF_VEHICLE(car_) == ped_`, which only answers once an entity handle has been proven, and
  a handle is a question LSW can only answer from inside the box.

So `ch.left` never fired, and everything that hangs off it stayed on: manual mode, the held controls
(§2's promise, unkept), the profile key, and the gauge. The driver saw a plate over an empty street;
the sharper problem is buttons the game never got back.

## 2. What carries the fix

- **`Ops::sitting`** in [src/lsw_nat.h](../src/lsw_nat.h), wired to
  `PED::IS_PED_SITTING_IN_ANY_VEHICLE` in `useRealNatives()` ([src/lsw_nat.cpp](../src/lsw_nat.cpp)).
  One documented argument, which is the whole reason it is the seat question LSW asks:
  `IS_PED_IN_ANY_VEHICLE` takes three unnamed BOOLs, and guessing one of them would decide whether a
  driver's overlay and their taken controls stay on. §12 of the spec is satisfied by the header entry,
  not by invention.
- **The seat is a veto, never a claim.** `Scene::step` now computes
  `seated && (proven ? driver == ped : riding)`. It can end the belief that the driver is in this car;
  it cannot start it, because it names no vehicle. A null op, or no ped yet, is unknown and vetoes
  nothing - a build that cannot answer keeps the old behaviour rather than a worse one.
  `goneLimit` (0.6 s) still decides *when* the exit lands, so a door opened for two tenths of a second
  is not getting out.
- **`ui::Live::inVehicle`**, filled from `scene_.driving()` in `Loop::fillLive`
  ([src/lsw_loop.cpp](../src/lsw_loop.cpp)), and `ui::showGauge`
  ([src/lsw_ui.cpp](../src/lsw_ui.cpp)) returns false without it, ahead of the driving/manual test that
  used to be the whole gate. F8 remains the driver's own switch; this is the automatic half, and the
  **show the gauge** row now says so in its hint, so a plate that vanishes on the pavement is not read
  as a broken toggle.
- **Test rigs**: `test_nat`'s Fake gained `seated` and `seatCalls`; `test_loop`'s World gained
  `o_sitting` (agreeing with its own driver answer, so existing rigs are untouched) and a new **rigG**
  that drives the frame with `g_w.veh = 0` - the handle deliberately unproven, the box still updating,
  which is the shape that used to never end.

## 3. Evidence

Both halves are load bearing, checked by reverting each and rebuilding:

- seat veto removed from `Scene::step`: **3** `test_nat` and **5** `test_loop` assertions fail - including
  "getting out of a running car is noticed with nothing to prove it but the seat" and the control-leak
  check on the frame the plate went;
- `if (!live.inVehicle) return false;` removed from `showGauge`: **2** `test_ui` assertions fail.

rigG asserts the whole arc: seat + no handle ⇒ believed in the car, shapes drawn; out ⇒ `inVehicle`
false, manual off, `showGauge` false, **zero** rects and texts drawn, `enables == disables`; back in ⇒
found again with no driver action, and one press of the switch puts the plate up (§6 stays true).

## 4. What to look for in game

The launcher was running when this deployed, so it has to be quit and started again before any of
batch 5 or 6 is live. Then: item 20 of [docs/testing.md](testing.md) is the check - get out of a running
car and watch the plate go within about half a second, with the mode switched back off by itself.
If it stays up, the seat is not being answered for, and the self-check's car line plus the heartbeat's
state field say which of the two signals is lying.

## 5. Still open from earlier batches

- a sixth `DISABLE_CONTROL_ACTION` held back in `nat::Controls`, so the clutch stops opening the game's own
  menus while it is held - waiting on the driver's go-ahead (batch 2).
- on-vehicle proof that the gear digit sits where it should relative to the minimap, and that
  drive state 4 is honoured on a shipped PC build (LIMITATIONS §10, now seven items).
- batch 5's own in-game pass (items 16 to 19) has still not been driven; nothing after batch 4 has.
- optional GPL-3.0 `LICENSE`.
- fixed on the way through: LIMITATIONS §4 claimed the handle search only runs while the verification
  screen is open. `Loop::collectOffers` has been asking one candidate per frame since batch 3, and the
  screen asks about gearboxes rather than entities. The text now says what the code does.

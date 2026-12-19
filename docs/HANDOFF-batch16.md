# Handoff — a gear press asks again, and the waiting line says what it is waiting for (batch 16)

Written 2026-12-17, straight after batch 15. Code-complete, test-green, **deployed** to
`F:\VODKA\mods\ShiftWorks.asi` (13:47, md5 `2f06b9022bdb749ded14f6841d7a5994`, 374,272 bytes, byte-identical to
`build\ShiftWorks.asi` by `cmp`; kept at `build\ShiftWorks-batch16-2f06b9022bdb.asi`). Nine host suites,
**1,271 assertions**, all passing (`build\_all16.out`), plus a six-mutant pass over every rule this batch moved
(`build\_mut16.py`, record in `build\_mut16.out`: R1, F1-F4, I1 - **all caught**).

The first build of this batch went out at 13:45 as `222bff362864c05151b25e17c49e1626` and was replaced at 13:47:
one source edit landed after it, `c.kN >= 6` becoming `c.kN >= kMinSamples` at
[`src/lsw_find.cpp:126`](../src/lsw_find.cpp), which is the same number under a name. The deployed file is the
tree, not a near-match to it.

**A process miss, recorded rather than hidden.** Batch 15's binary was never copied aside before this batch
overwrote `build\ShiftWorks.asi`, so the `7a6704ca8416bd4a93780ff5b5c22f79` that `HANDOFF-batch15.md` names no
longer exists as a file. The source it came from is in the tree minus batch 16's three edits. The copy-aside step
belongs *before* the build, not after.

**The game was closed when this was deployed** (13:44; only `vodka-launcher.exe`, pid 3520, was running). The log
that covers the last launch runs 13:17:20 to 13:32 and **is on disk right now**; ViceHook rewrites it on every
start, so everything quoted below was read during the diagnosis and is recorded here rather than re-findable.
The next start is a batch-16 start - a hot swap does not reload the module.

Runtime: VODKA `F:\VODKA\vodka-launcher.exe`, mod folder `F:\VODKA\mods`,
log `F:\VODKA\mods\ViceHook.log`, settings `F:\VODKA\mods\LeonidaShiftWorks.ini`.
Repo `F:\Leonida ShiftWorks` is not a git repo, so there is no commit to diff against.

---

## 1. The three reports

> "whys it take so long to find gearbox"

> "and then gearbox doesnt answer after / also our button blocker still isnt working"

> "it says gearbox not answering then goes gearbox unlocked and works great after that"

The second and third are one fault seen from two sides, and the third is the one that names it: the verdict was
wrong, not the gearbox.

## 2. What the session on disk turned up

One ride, 13:17:20 to 13:32, on a motorcycle and then on a car.

**The wait was evidence-gated, not stuck.** The waiting line at 13:20:14.734 and 13:20:22.768 both read
`12 candidates, best score 50 (needs 60 and a 25 lead over the runner-up), pedal proved, revs spread 0.00, 0
updates`, and the takeover came at 13:20:30.247:

```
LSW: this is my gearbox: 0x26CC6B5A8 - 80.6 s after getting in, 13 gearboxes on the list, score 70,
pedal off by 0.05 over 0.69 of travel, revs spread 0.00, 28833 sightings (0 too late to read)
```

Score 50 is `throttleError < 0.10` ([`src/lsw_find.cpp:120-124`](../src/lsw_find.cpp)); score 70 is
`throttleError < 0.05 && errN >= 10 && demandSeen >= 0.6`, and 70 clears 60 with a 25 lead on its own. So the
80.6 s was the pedal measurement tightening, exactly as the scoring is written. `revs spread 0.00` throughout means
the rev channel contributed nothing the whole ride - `kSamples` never reached `kMinSamples`, so no rev points were
ever scored. That is the honest reading of "why so long", and it is a wait, not a freeze.

**The verdict was false.** The box was asked down 5 -> 4 -> 3 -> 2 between 13:20:30 and 13:20:40 and never meshed,
and at 13:20:46.959 LSW handed it back:

```
LSW: this gearbox will not take the gear it is sent, so the game is driving it - asked about its shift countdown
and its clutch - map 1..7 of 8, reverse 0, box says first 1, asked 2, it is in 5 wanting 2, held 2..5, limiter 7,
the game's own 7, ratios ...
```

Then, after the driver threw the manual-mode switch, at 13:21:44.509:

```
LSW: gearbox unblocked - asked 2, in 2 wanting 2, allowed 1..2, 5235 rpm, throttle 1.00, grip 100%, 15.0 m/s
LSW: this gearbox takes the gear it is sent once it was started a shift countdown it had never begun - asked 2,
now in 2, held 1..2, limiter 7, the game's own 7
```

`in 2` - the same box, the same gear, 58 s later. The verdict was about one order going unanswered inside one
patience ladder, and the build read it as a claim about the gearbox that outlived the order. The driver's own
report is the same sentence: *"it says gearbox not answering then goes gearbox unlocked and works great after
that."*

**It happened twice more on a second vehicle**, at 13:27:02.883 (`map 1..6 of 7`, `asked 2, it is in 1 wanting 2`)
and 13:27:28.647 (`asked 1, it is in 3 wanting 1`). Both after batch 15 was deployed and before batch 16 was, so
this is the fault the player was still hitting.

**The blocker has nothing to take.** Three bound buttons each reached a barren verdict in this one session:

| time | line |
| --- | --- |
| 13:20:35.970 | `LSW: no key follows lb: ...` |
| 13:23:16.368 | `LSW: no key follows l3: ...` |
| 13:31:22.281 | `LSW: no key follows x: ...` |

That verdict is printed only after a learning window **opened and closed with no key found** - and the window only
opens when the alone guard is satisfied ([`src/lsw_input.cpp:827-836`](../src/lsw_input.cpp)). So the guard is not
what is stopping LB's key being learned while the clutch and throttle are in hand: the layer sends no keyboard key
for these buttons at all. `F:\Gta VI\GTA VI\bindings.ini` has `LB = Tab` (line 46) and `NativeActions = 1` (line
17). `NativeActions` is a real VODKA setting - `vodka-launcher.exe` validates it, alongside `Sensitivity`,
`NativeAim`, `KeyboardDriving` and eleven others - but its behaviour is in neither VODKA's `README.md` nor its
`CHANGELOG.md`, so editing it would be a guess and was not done. Task #58 now asks the question instead of
assuming the answer.

## 3. What changed

### 3a. A gear press asks again (`src/lsw_sim.cpp:405-410`)

```cpp
if (request >= 0) {
    // A box handed back is not handed back forever: the verdict was about one order going unanswered, not
    // about the gearbox, and the driver pressing a gear again is asking the same question a second time.
    if (unconfirmed_) unconfirmed_ = false;
    pendingGear_ = request;  // a new tap supersedes one still waiting
    pendingAge_ = 0;
}
```

One field, deliberately. The switch-off path at [`src/lsw_sim.cpp:188-203`](../src/lsw_sim.cpp) clears six; the
press path needs only the verdict, because the verdict itself already left the rest clean - `askSlot_ = -1` and
`orderAge_ = 0.0f` are written on the way out at [`src/lsw_sim.cpp:609-611`](../src/lsw_sim.cpp).
`standing_` and `prefer_` are left alone on purpose: a box that has answered once carries the rung it answered
with, and the standing path at [`src/lsw_sim.cpp:587`](../src/lsw_sim.cpp) applies that answer as the order goes
out, which is the fast route back. Clearing them would throw away the one thing the profile learned.

`unconfLogged_` in the loop resets on `!cmd.unconfirmed`
([`src/lsw_loop.cpp:448-450`](../src/lsw_loop.cpp)), so a retry that fails again prints the verdict a second time
rather than going quiet. The retry is not a promise that the box answers - it is a promise that the driver does
not have to find the switch to try.

### 3b. The waiting line names the gate (`src/lsw_find.cpp:17-44`, `src/lsw_loop.cpp:376-404`)

`find::slowGate(best, second, out, cap)` answers one question in order: is there anything to measure, is the best
candidate still being seen, has the pedal been sampled at all, has it been lifted off, does it agree with the
driver, is the score short and the revs unmeasured or too spread, or is only the margin left. The line now reads:

```
LSW: manual mode is on with no gearbox in hand - N candidates, best score S (needs 60 and a 25 lead),
waiting on <gate>; pedal proved/not proved over N samples off by E, the foot moved D, revs spread K over N
samples, N updates, N lapses[, standing by on the box this ride had]
```

`kDemandMove` and a new `kMinSamples` moved out of the anonymous namespace into
[`src/lsw_find.h:33-34`](../src/lsw_find.h) so the gate and the score cannot drift apart: `scoreOf` now tests
`c.errN >= kMinSamples` (`:112`) and `c.kN >= kMinSamples` (`:126`) where it used to test two literals. The gate
takes the runner-up's score because the margin is the one rule that needs a second car to fail, and saying "the
25 lead" without saying by how much it falls short is the same omission batch 15 was written for.

The loop now ranks two rather than one to get that number
([`src/lsw_loop.cpp:388-392`](../src/lsw_loop.cpp)), and the buffer went 320 -> 512 with the gate at 160.

### 3c. A barren verdict says what it costs (`src/lsw_input.cpp:866-874`)

`...so there is no key for LSW to take` became `...so there is no key for LSW to take and the button keeps
reaching the game`. A line that names only the gap leaves a blocker that cannot work looking like a bug, which is
what the player reported it as. `note_` is 192 bytes and the longest name is `dpad_right`, so the new text fits
with room.

## 4. Tests

- [`tests/test_sim.cpp:874-892`](../tests/test_sim.cpp) - on the jammed-box rig: a gear press after the verdict
  clears it and brings the pin back, and the questions start over from the first rung. The bound is 8 s, not 4:
  the rig holds the pedal out, so the new order grinds for about three seconds before the ladder's own 1.5 s
  patience runs. A 4 s window failed for that reason and the assertion was widened rather than weakened.
- [`tests/test_gbx.cpp:335-410`](../tests/test_gbx.cpp) - one check on a real finder run (a pedal never lifted
  off names the lift-off), then eight pure ones over every branch of `slowGate`, including a stale candidate and
  a margin that falls 15 short of 25.
- [`tests/test_loop.cpp:2132-2137`](../tests/test_loop.cpp) - the waiting line from the rig names the gate, and
  `:952-957` asserts the barren verdict says the button keeps reaching the game. The rig's best candidate is
  stale, which is the case the gate has to get right: it was reporting `the 25 lead over the runner-up` for a box
  the game had stopped simulating.
- `tests/test_loop.cpp:102` - `lastWait` went 384 -> 640 so the longer line is not truncated in the capture.

## 5. What is still open

- **#58** - why the layer sends no key for `lb`, `l3` and `x`. `NativeActions = 0` in `bindings.ini` is the one
  lever worth testing and it is unverified; the game has to be closed to edit it, and a wrong guess would mislead.
- **#54** - a seated ride taking over another car's gearbox.
- **#39, #41, #46** - field verification of batches 13, 14 and the learned-key pair. This session is the first
  field evidence for batch 15's switch and it is good evidence: the toggle answered the press.
- **#47** - a rig for a box that runs its own countdown.
- The sixth `DISABLE_CONTROL_ACTION` for the clutch, `F_ENGAGED` never written, downshifts still unproven in game.

## 6. What the driver will see

Start the game. Get in, turn manual mode on with the switch. If a box is given up on, **press a gear again** -
the questions start over instead of the ride staying handed back. The waiting line every eight seconds now ends
with `waiting on ...`, which names the measurement that is short: more pedal samples, a lift-off wide enough to
prove the pedal, the pedal disagreeing with the driver, score short with the revs unmeasured, or the margin.
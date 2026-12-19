# Handoff — the switch answers the press, and a plate says what it is standing on (batch 15)

Written 2026-12-17, straight after batch 14. Code-complete, test-green, **deployed** to
`F:\VODKA\mods\ShiftWorks.asi` (02:56, md5 `7a6704ca8416bd4a93780ff5b5c22f79`, 373,248 bytes, byte-identical to
`build\ShiftWorks.asi`; it replaces batch 14's `730a4b6407f744abbb87ba856cae14f5`, kept at
`build\ShiftWorks-batch14-730a4b64.asi`). Nine host suites, **1,258 assertions**, all passing
(`build\_all15.out`), plus a thirteen-mutant pass over every rule this batch moved (`build\_mut15.py`, record in
`build\_mut15.out`: I1-I2, P1-P3, G1-G5, K1-K3 - **all caught**, with two mutants replaced once they turned out to
remove a rule the surrounding code already guaranteed).

As batch 14 learned: the linker here is not reproducible, so a hash names a *file*, not a build - `cmp` against
`build\ShiftWorks.asi` is what proves the deployed one is the current one, and it does.

**The game was closed when this was deployed**, and the log that covers the last launch runs 02:21:55 to 02:25:27 -
eighty-four lines, of which the LSW ones are the load banner and three `overlay: a menu is drawn but not shown` notes.
ViceHook rewrites the file on every start, so **the session this batch was diagnosed from is no longer on disk**.
Anything below quoted from it - the `161.7 s`, the toggle edges, the `5 lapses` - was read during the diagnosis and is
recorded here rather than re-findable; do not go looking for it in `ViceHook.log`. The next start is a batch-15 start -
a hot swap does not reload the module.

Runtime: VODKA `F:\VODKA\vodka-launcher.exe`, mod folder `F:\VODKA\mods`,
log `F:\VODKA\mods\ViceHook.log`, settings `F:\VODKA\mods\LeonidaShiftWorks.ini`.
Repo `F:\Leonida ShiftWorks` is not a git repo, so there is no commit to diff against.

---

## 1. The two reports

> "nothing gets blocked also when i press l3 i want manual mode on right now its off and i cant turn it on and the
> overlay shows if the overlay is off then that means manual mode is off to" - with a screenshot of the gauge showing
> **R / 0 / MANUAL**.

> "also it froze no matter what i do its the same thing" - with a second screenshot showing **1 / 2125 / MANUAL**, the
> same numbers it had held for the previous two and a half minutes.

The first is the switch. The second is the plate, and it is a different fault from the one batch 14 was written for:
batch 14 made a *lapse* keep the car, and this is a ride that never got a box at all and looked exactly like a ride
that had.

## 2. What the diagnosis turned up

1. **L3 only answered a release, and only a fast one.** `manual.pad = l3|toggle|through=500` flipped the latch on the
   way *out*, and only if the finger left inside 500 ms. A stick click held three quarters of a second - which is how a
   stick click is pressed - changed nothing and said nothing. The log proved the presses were arriving (five toggle edges
   in the session) and the mode never moved.
2. **A gearbox could be declared gone on a fifth of a second of silence.** `kGonePolls = 4`, and a poll is this fiber's
   beat - 28 to 31 a second as this build measures it - so four polls is ~0.13 s, less than the drift between two
   physics clocks. Measured in the field log: the box was chosen at **161.7 s** and declared dead **1.3 s** later.
3. **A silent box stayed "fresh" for ever, and LSW kept going back to it.** This is the one that froze the plate. The
   finder's clock advanced only inside `add()`/`prune()`, and `watchBox()` called `prune()` **only on frames that had
   sightings** ([`src/lsw_loop.cpp:611-631`](../src/lsw_loop.cpp)). With the player's box the only one being simulated,
   or on a quiet road, `clock_` froze: `Evidence::stale` (a 1 s window) never became true, `decide()` returned the dead
   pointer, LSW aimed at it, waited 0.13 s, dropped it, and aimed at it again. The rig reproduces it exactly and printed
   **`5 lapses` in ten seconds** with `standing by on the box this ride had` - a plate holding the last reading of a box
   nobody was running, which is the screenshot.
4. **The plate printed a reading it had no witness for.** `fillLive` took the gear, the rpm, the clutch and the grip from
   the last snapshot whether or not that snapshot came from an update of a box LSW was aiming at. "Frozen at 2125 rpm"
   and "the mod stopped listening" are the same picture.
5. **Nothing was written while waiting.** The heartbeat at [`src/lsw_loop.cpp:351`](../src/lsw_loop.cpp) runs only
   `if (si.manual && cmd.pin)`, so a ride with the mode on and no box in hand logged *nothing at all* for three minutes.
   "It froze" was unanswerable from the file afterwards.

## 3. The changes

| rule | where | what it does |
| --- | --- | --- |
| the switch answers the press | [`src/lsw_input.cpp:353`](../src/lsw_input.cpp) | `if (rising) s.latched = !s.latched;` - the mode changes as the button goes in. `through=500` keeps its other job: past it `s.suppressed` drops, so leaning on L3 still honks (§2's no-stuck-control promise). What it costs is that a honk also changes the mode - the smaller failure, because the mode is on the plate and a horn is not |
| silence is measured in seconds | [`src/lsw_loop.cpp:26`](../src/lsw_loop.cpp), [`:229-242`](../src/lsw_loop.cpp) | `kGoneSeconds = 0.6f` and `kWreckSeconds = 0.4f` replace the poll counts; `silentSec_` grows only on a frame in which `bridge::sinceSeen()` grew, and resets on one in which it did not. That a new aim starts from nothing is the bridge's rule (`aim()` at [`src/lsw_bridge.cpp:536`](../src/lsw_bridge.cpp)), not a second copy here |
| the finder's clock runs every frame | [`src/lsw_loop.cpp:632-636`](../src/lsw_loop.cpp) | `finder_.prune(clock_, 1.5f)` moved out of the `if (n > 0)` block, so a box that has stopped being sighted ages out instead of staying fresh, and a silent gearbox is no longer re-adopted for the rest of the ride |
| a lapse does not spend the proof | [`src/lsw_loop.cpp:637-642`](../src/lsw_loop.cpp), [`src/lsw_find.h:70-75`](../src/lsw_find.h) | `finder_.keep(rideBox_)`: the box this ride has been driving is exempt from the prune while the driver is in the car (`rideBox_` is set from the aim and cleared on getting out, switching cars, or losing the car). It stays *stale* to `decide()` while nobody answers it, so this keeps the evidence, never the aim |
| the plate only prints what it is standing on | [`src/lsw_loop.cpp:905`](../src/lsw_loop.cpp), [`:925-926`](../src/lsw_loop.cpp) | `reading = drivingNow_ \|\| dropped_ != 0` gates gear, rpm, clutch, grip, slip, stall, dump and stand; a ride past its lapse wait prints `finding the gearbox` instead of the last number it held |
| the wait is a log line | [`src/lsw_loop.cpp:376-402`](../src/lsw_loop.cpp) | every 8 s, `LSW: manual mode is on with no gearbox in hand - N candidates, best score S (needs 60 and a 25 lead over the runner-up), pedal proved/not proved, revs spread K, N updates, N lapses[, standing by on the box this ride had]` |

Layout is untouched: the pedal stays on **LB**, reverse on **X + RB**, pages on **RB + d-pad**, the switch on **L3**. No
config key, no menu row and no ini field changed in this batch, so an existing `LeonidaShiftWorks.ini` is read exactly
as it was written.

## 4. Coverage, and what the rig timed

```
frames to a change: first of a ride 104, after a stop and remount 13, after the box went quiet 13,
after the switch 103 (a patience is 89)
```

- **`test_input`** holds the new switch: the press itself switches it on, the mode does not change twice when the finger
  leaves, held past 500 ms the horn belongs to the game again, a late release changes nothing, and the next press flips
  it off however long it is held.
- **`test_loop` rigK** now proves the press came *with* the order rather than after a patience, by ordering the two
  counters the bridge owns: the frame `info().presses` rises must be at or before the frame the box reports the gear
  meshed. (The first version sampled `F_CLUTCH_TARGET` between updates, which cannot see a press the box hands back on
  the way out - a phase-sensitive test is not a test.)
- **`test_loop` rigN** gained a waiting block: the ride's box and the whole street muted behind it, 10 s. It asserts the
  aim is let go, that exactly one line appears at the beat and a second at 18 s, that the line names the candidate
  count and the score, that the plate says `finding the gearbox`, and that when the box starts answering again the ride
  is back on it **within 20 frames and with no fresh pedal proof** - which is the assertion that makes
  `finder_.keep(rideBox_)` load-bearing rather than decorative.
- The rig grew `muteStreet` for this: `muteCar` alone leaves the traffic boxes running, and a ride that has been given up
  on will happily adopt one of them (§7.1).

**Thirteen mutants** (`build\_mut15.py`), all killed: I1 the switch back on the release (7 checks), I2 the control held
past its own window (1), P1 a gear printed with no box behind it (1), P2 a plate blanking through a lapse (2), P3 the
wait never written (3), G1 a box dropped the frame it misses a poll (154), G2 a box never given up on (9), G3 answering
counted as silence (45), G4 the silence count never compared with the frame before (46), G5 a quiet box treated as an
unloaded car (28), K1 a lapse dropping the ride's own box (4), K2 the kept candidate pruned anyway (4), K3 the finder's
clock only moving when something is sighted (4).

## 5. What this batch had to learn the hard way

- **Two of the mutants I wrote were equivalent, and the honest answer was to delete the rules they removed rather than
  invent checks for them.** The loop carried its own reset of the silence count "when a new box is aimed at", but
  `bridge::aim()` already puts `lastHit` back on the frame it is called on, and a batch-14 mutant (B2) covers that
  line. `silentAimed_` is gone from the header; `frame()` says who owns the rule. See `build\_mut15.out`.
- **The first test of the press ordering passed for the wrong reason and failed for the right one.** Batch 14's
  assertion looked for `F_CLUTCH_TARGET == 0` from the test thread. The box hands the field back on the way out of an
  update, so that reading was a race the old frame phase happened to win. Making L3 fire on the press shifted the phase
  by one frame and the assertion failed - correctly. Sampling a field LSW only holds during a call is not evidence.
- **A test premise can be wrong in the direction of "too generous".** The waiting block was first written with the
  street left running, and the ride - given three seconds and a traffic car - adopted that car's gearbox and pinned it.
  The block looked like it was failing; it was reporting §7.1. `muteStreet` made the intended state reachable.
- **The 8 s beat needed 600 frames, not 500.** Silence starts being counted when the box is noticed gone (0.6 s), so a
  budget that looks round is a budget that fails by 0.27 s. Both beat assertions are exact counts now, so a future
  change to either constant has to say so.

## 6. What to look for in game

Nothing to configure, and the `.ini` is untouched; this is a **relaunch**, not a reload.

1. **Start the game through `F:\VODKA\vodka-launcher.exe`**, get on the motorcycle from the screenshots, and press
   **L3** - press it the way a stick click is normally pressed, and hold it a moment if you like. The plate should say
   **MANUAL the moment the button goes in**, not when you let go. If you hold it past half a second the horn will sound
   and the mode will still have changed.
2. **Then look at what the plate says next.** `finding the gearbox` means LSW has no box: that is honest now, and it is
   the thing to send me. About eight seconds later `F:\VODKA\mods\ViceHook.log` should hold a line starting
   `LSW: manual mode is on with no gearbox in hand -` naming how many gearboxes it can see, the best score, whether the
   pedal is proved and how many lapses it has had. That one line answers "is it still looking or is it stuck", which
   nothing in batch 14 could.
3. **A hitch should cost nothing now.** While you ride, the gear should stay on the plate, and if the box goes quiet the
   log line says `no answer for N.N s` (seconds, not polls). When it comes back the ride should be on it inside a second
   without you having to prove the pedal again - `LSW: back on the box this ride was driving - 0x…, quiet for N.N s`.
4. **The popups are still the other fix, and it is still one setting you make while the game is closed.** Open
   `F:\Gta VI\GTA VI\bindings.ini` in Notepad, find line 46 `LB = Tab`, change it to `LB = none`, save. LSW keeps
   reading LB as its own pedal; the game stops being handed `Tab`, so nothing pops. The game is closed right now, so
   this can be done before the next start. Say the word and I will make that edit.
5. **If it still sits for 30 seconds**, send the waiting line and the `this is my gearbox: 0x… - N.N s after getting
   in, …` line together. A score that climbs between two waiting lines is a wait; one that does not is a dead end, and
   they need different fixes.

## 7. Still open

1. **A ride that is given up on can take over somebody else's gearbox.** The rig showed it directly (§5.3): after the
   3 s lapse wait, with the player's box still quiet and the street running, LSW aimed at the *other* car's box, pinned
   it, and never came back to its own. The pedal correlation is supposed to veto that and did not, because both boxes
   were being fed a similar throttle at the same moment. Task #54. Batch 15 changes how long a box takes to be given up
   on, not who may be aimed at afterwards.
2. **`kGoneSeconds = 0.6f` and `kLapseWait = 3.0f` are chosen, not measured.** The first is comfortably above the
   observed poll-vs-physics drift; the second is a loaded street's worth of hitching. The new lines in §6.2 and §6.3 are
   what turns either into a measurement.
3. **Whether a real box's countdown survives an update is still unobserved** (batch 14 §7.2, unchanged), and **`ask`
   has still never been written by a real game** (batch 13 §7.2).
4. **The popups themselves** - task #39, the sixth `DISABLE_CONTROL_ACTION` for the clutch, and §9's unproven
   key-takeover route on ViceHook 0.3.3, which has no per-key export at all (the log says so: `keys are blocked as a
   whole keyboard`).
5. **Batch 10-14 field evidence is still uncollected** (tasks #34, #41, #46): `asked 2, in 1 wanting 2`, the limiter
   pairs, downshifts, and the lapse timings.
6. **Task #33** - a gearbox given up on should be retried on the driver's next gear press; `unconfirmed_` is still only
   cleared by the switch or by getting out.
7. **Drive items 16-24** in testing.md have still never been driven by a human. Item 24 is this batch's.
8. Older and unchanged: `F_ENGAGED` never written, drive-state-4 proofs limited to 1.0.2.1, `CBikeGearbox`, the stray
   `ratio_6 = 0.75` in `[vehicle_3212211729]`, and the optional GPL-3.0 LICENSE.

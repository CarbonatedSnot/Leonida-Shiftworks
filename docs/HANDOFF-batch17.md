# Handoff — a button the layer sends nothing for is held back by its own game action (batch 17)

Written 2026-12-17, straight after batch 16. Code-complete, test-green, **deployed** to
`F:\VODKA\mods\ShiftWorks.asi` (15:48, md5 `3506bce0e09cb23a5308bcdfe9653dfd`, 379,904 bytes, byte-identical to
`build\ShiftWorks.asi` by `cmp`; kept at `build\ShiftWorks-batch17-3506bce0e09c.asi`). Nine host suites,
**1,337 assertions**, all passing (`build\_all17.out`), plus a thirteen-mutant pass over every rule this batch
moved (`build\_mut17.py`, record in `build\_mut17.out`: P1-P13 - **all caught**).

The first build of this batch went out at 15:37 as `a6c4488f6298681fea4ad4450906b837` and was replaced at 15:48.
The source edits after it were in `src/lsw_loop.cpp` - the four-list rule below - with their checks in
`tests/test_loop.cpp` and the two new mutants in `build\_mut17.py`.

**One real defect, found by reading rather than by a failing test.** A button whose own game action had been
proved was *also* named among the ones that stay the game's: the takeover line and the self-check row listed it
under both headings, so the driver was told a button LSW keeps was one the game still gets. That is the same class
of stale sentence batch 16's waiting line was written to stop, and it only became possible with this batch, since
before it nothing could be proved by control id at all. The fix names a proved button in the held list only, and
mutant **P12** puts the contradiction back and is killed by the one check that was added for it. Both builds are
kept aside; the copy-aside step ran before the overwrite this time, which batch 16's did not.

**The game was closed when this was deployed** (15:48; neither `GTA6.exe` nor `vodka-launcher.exe` was running).
ViceHook rewrites `F:\VODKA\mods\ViceHook.log` on every start, so the next start is a batch-17 start - a hot swap
does not reload the module.

Batch 16 was 1,271 assertions, so this batch added 66.

Runtime: VODKA `F:\VODKA\vodka-launcher.exe`, mod folder `F:\VODKA\mods`,
log `F:\VODKA\mods\ViceHook.log`, settings `F:\VODKA\mods\LeonidaShiftWorks.ini`.
Repo `F:\Leonida ShiftWorks` is not a git repo, so there is no commit to diff against.

---

## 1. The report

> "and then gearbox doesnt answer after / also our button blocker still isnt working"

> "i pressed everything everything felt normal still but the games mechanics were still activating with the
> buttons"

> "nothing gets blocked also when i press l3 i want manual mode on right now its off and I cant turn it on"

Batch 16 fixed the gearbox half and left the blocker half as an open question, recorded as **#58**: three bound
buttons - `lb`, `l3` and `x` - each reached the verdict `no key follows ...` on one live session, and the
verdict is only printed after a learning window had **opened and closed with no key found**, so the alone
guard was satisfied and the gap was upstream of LSW. The batch said plainly that the question was being asked
rather than answered, because two settings in the layer's own reach might have changed it and a wrong guess
would mislead.

## 2. Both levers were tested, and both are dead ends

This is the part worth reading, because it closes a question rather than leaving it open, and because
`bindings.ini` was edited to do it and had to be put back.

| setting | tested | what came back |
| --- | --- | --- |
| `NativeActions = 0` in `bindings.ini` | 14:24-14:26 | exactly one key, `0x12` - Alt, which is `RightStickMouse = Alt`. Not the bound button. |
| `AutoPadLayout = 0` in `bindings.ini` | 14:30-14:33 | exactly one key, `0x5B` - the Windows key. Not the bound button. |

`bindings.ini` was restored byte-identical to
`F:\Gta VI\GTA VI\bindings.ini.bak-before-nativeactions-0` after each test. `NativeActions` is a real VODKA
setting that `vodka-launcher.exe` validates, but its behaviour is in neither VODKA's `README.md` nor its
`CHANGELOG.md`, so both were guesses about the lever rather than readings of it - and neither moved the answer.

The conclusion is the one the log had been pointing at all along: **VODKA reads the pad through SDL3 and hands
the game the button natively, and synthesizes no keyboard key for it.** `ViceHook.getPadState` is documented
"Never blocked", `blockGameInput` covers the d-pad, A and B only, and `blockGameKey(int vk)` does not exist
before ViceHook 0.7.0 - the build in `F:\VODKA` is 0.3.3. So the key route cannot be made to work on this
build by any setting, and batch 17 does not try to make it work. It goes around it.

## 3. What changed

### 3a. A pad button's own game action is learned by observation (`src/lsw_nat.cpp`, `src/lsw_nat.h`)

`nat::PadActions` is the same shape as the control watcher that already named the five driving actions, and
it earns its answer the same way. While manual mode is on and the driver presses a bound button **and
nothing else**, the watcher tries fourteen names it believes RAGE would use - `INPUT_HORN`,
`INPUT_VEH_NEXT_RADIO`, `INPUT_COVER`, `INPUT_SPRINT`, `INPUT_JUMP`, `INPUT_ATTACK`, `INPUT_AIM` and the rest
(`kPadPool[]` at [`src/lsw_nat.cpp:490`](../src/lsw_nat.cpp)) - hashing each with the documented `INPUT_`
prefix, and watches which one the game's control state reports as down for at least three frames.

What is believed, and what is not. **Two presses have to name the same control**
(`kNeedAgree = 2`) before anything is disabled; a name has to answer for three frames (`kNeedHits = 3`) so a
stray bit cannot win; a press held under 120 ms (`kMinHoldMs`) is a flick and is thrown away *whole*; two
names answering equally is a tie and is not resolved by picking one; a control that never lets go is not
believed, because a stuck disable is exactly what §2 forbids. Until a button is proved, nothing is disabled -
which is the whole of the safety argument, and the reason a wrong guess cannot take the handbrake away.

### 3b. A disable is re-asked every frame, not set once

`PAD::DISABLE_CONTROL_ACTION` lapses with the frame it is made in, so the hold is re-issued while the button
is in hand and simply stops the frame it is not. That makes "no button left logically held" structural rather
than something a release path has to remember: leaving the car, opening a screen, switching manual mode off,
the gearbox being given up on and unloading the plugin all end up with nothing held, and `test_loop.cpp`
holds the build to `enables == disables` on stop.

### 3c. The blip that parked the watch (`src/lsw_nat.cpp:676-686`)

The one real defect this batch found in itself. A press too short to be one used to leave the window open on
the button it flicked, until the 900 ms deadline ran - and **the manual-mode switch is a bound button too, so
every tap of L3 is a blip**. A watch left parked on it keeps every other bound button unlearned for the rest
of the tap, which is the whole of the switch's own press, so the driver would never get past it. The window now
goes with the flick, clock and candidate names together.

This was found by a host test failing, not by reading: the test pressed LB and nothing happened, and temporary
instrumentation showed the window had opened on `0x1000` - L3 - with no matching decision. The frames the flick
answered for are thrown away with it, which is honest: the game *did* answer for the flick, so LSW has no right
to say it did not, and the button is not given up on either.

### 3d. The loop, the screen and the four lists (`src/lsw_loop.cpp`, `src/lsw_ui.cpp`, `src/lsw_ui.h`)

`pads_.step(pi)` runs beside the key watcher, its note is copied into `padNote_` for the screens and **not
logged twice** - `PadActions::decide` already has the log it was given, and the test holds it to that. `ui::Live`
gained `padHeld` and the self-check screen gained a row, *your buttons, kept by their own game action*, which
reads `none proved yet - press each one alone, twice` until something is proved.

And the two lists were made unable to contradict each other: a button whose own action is proved is named in
the held list and **not** among the ones that stay the game's. Before this it appeared in both, and the takeover
line would have told the driver that a button LSW does keep was one the game still gets - the same class of
stale sentence batch 16's waiting line was written to stop.

### 3e. What is deliberately not there

Proved control ids are **not** written to the settings file, unlike the five driving controls
(`controls_.save`). Each claimed button therefore needs its two solo presses again after every restart of the
game. That is recorded in `LIMITATIONS.md` §5 and §9 rather than fixed silently, because persisting an id
learned from one build's control state into another's is the kind of guess this batch exists to avoid.

The pedals are never touched by any of it: this build can take the accelerator away from the game but cannot
put engine torque back, so a dead car would be a worse failure than an automatic one.

## 4. Tests

- [`tests/test_nat.cpp`](../tests/test_nat.cpp) - the watcher on its own: a flick proves nothing and gives the
  button up for nothing, a tie is not believed, a control that never lets go is not believed, and **a real press
  of another button is still learned after a flick on the first** - the regression for 3c, written as its own
  block rather than folded into the flick's.
- [`tests/test_loop.cpp:2205-2302`](../tests/test_loop.cpp) - one rig running the whole route: LSW starts on a
  bike gearbox, manual mode comes on, the stand-in says LB is the game's `INPUT_HORN` and nothing else in the
  pool answers for it, and LB is pressed alone twice. It asserts that a two-frame hold proves nothing, that one
  press proves nothing, that two agreeing presses prove it and say so once, that the ask is re-issued every
  frame, that the horn is the game's again the frame the button is up, that a proved button is **not** also
  listed among the ones the game keeps, that the proof outlives the mode and the line that comes back on names
  it, and that stopping leaves nothing held.
- The rig's clock is not the watcher's: `test_loop.cpp` advances 17 ms a frame and `test_nat.cpp` 16 ms, so
  nine loop frames is 136 ms - a press - and eight nat frames is 112 ms - a flick. Both thresholds are on the
  right side of that seam, which is why the rig taps for two frames and the watcher's own test presses for
  eight.
- [`tests/test_ui.cpp:713`](../tests/test_ui.cpp) - the fourth list renders on the self-check screen.

## 5. What is still open

- **#62** - field verification of this batch. The candidate names are *guesses* that have to be proved on the
  driver's own build; nothing in this batch has been seen working in the game yet.
- **#54** - a seated ride taking over another car's gearbox.
- **#39, #41, #46** - field verification of batches 13, 14 and the learned-key pair. On the learned-key pair the
  answer is now known and it is negative: §2 shows this build synthesizes no key for a pad button at all, so there
  is no pair to prove and **#39 has no affirmative answer available on it**. It is left open rather than closed,
  because closing it would claim a verification that never happened; what replaces it is #62.
- **#47** - a rig for a box that runs its own countdown.
- The sixth `DISABLE_CONTROL_ACTION` for the clutch, `F_ENGAGED` never written, downshifts still unproven in
  game.
- Persistence of proved control ids across sessions (3e).

## 6. What the driver will see

Start the game - **the module does not hot-swap, so the start is what loads this build.** Get in, turn manual
mode on with **L3**.

To teach a button: press it **alone** - no other pad button in hand, no stick off centre, no trigger moving -
and hold it for most of a second rather than tapping. A tap is too short to be a press and proves nothing.
Press it **a second time**, alone, the same way. If the two agree, `ViceHook.log` says:

```
LSW: lb is the game's "INPUT_..." (0x........, group N) - two presses agreed, so while manual mode is on
and the button is in LSW's hand the game is told to ignore it
```

and the self-check screen's row *your buttons, kept by their own game action* names it instead of reading
`none proved yet`. While you hold it the game is told to ignore that action, and the frame you let go it is the
game's again. Turn manual mode off and on and the log says what is already held rather than asking for the two
presses again - but a **restart** of the game asks again, because proved ids are not saved.

If a button refuses to learn, the log says `LSW: lb: ... - none of the names LSW tried answered` once. That is
a verdict about a wrong guess, not a broken blocker, and the first thing to suspect is that the button's real
control is outside the fourteen names tried.

One line is **not** evidence either way, and it was misread here first: `LSW: the gearbox update is hooked;
N of 5 game controls were named before.` counts the driving controls whose ids are **saved in the settings
file**. On a build nobody has probed it reads `0 of 5` and that means nothing - `[controls]` in
`LeonidaShiftWorks.ini` is empty. The row that answers the real question is on the self-check screen, *the
game's control calls*, with the five driving actions under it, each carrying a **find it** action.

---

## 7. The first field result, and it is negative

The driver started at 15:52:47 on the 15:48 build and pressed the bound buttons as asked. `ViceHook.log`
carries the verdict at 15:54:30.853:

```
LSW: no game control answers for lb - the window ended, so the button keeps reaching the game by a path
LSW has no lever on
```

So the watcher **ran**: a window opened on `lb`, it polled all twenty-eight candidates - fourteen names in two
input groups - every frame for the whole 900 ms while the button was in hand, and not one of them was ever
reported as pressed. The hold therefore never engaged, and nothing was disabled. That is the honest shape of a
negative result rather than a crash: the route is live and the answer was no.

Two causes are left and the log does not separate them. **Either** the fourteen names are wrong for this
build's `lb` - which is fixable by widening `kPadPool` - **or** `PAD::IS_CONTROL_PRESSED`
([`SDK/inc/natives.h:3195`](../SDK/inc/natives.h), hash `0x6A8DA5B50C5DE432`) does not answer at all, in which
case no control-id approach can work and batch 17's premise is wrong rather than its pool.

The evidence leans toward the second, and it is worth stating plainly: **`[controls]` in
`F:\VODKA\mods\LeonidaShiftWorks.ini` is empty for all five driving actions**, and those have been probed across
several batches by a watcher using the *same* read. No control id has ever been proven on this build by anything.
That is not proof - the five may simply never have been probed to completion - but it is the first thing to
separate before another batch is written on top of it.

The separating test is the accelerator's **find it** row on the self-check screen: it uses the same read with a
different name list, so a named accelerator means the read is alive and the pool is the problem, and
`not answered for` means the read is dead.
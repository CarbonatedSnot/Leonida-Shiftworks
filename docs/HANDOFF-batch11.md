# Handoff — the "reading a button and consuming it are different things" batch (batch 11)

Written 2026-12-16, straight after batch 10. Code-complete, test-green, deployed to
`F:\VODKA\mods\ShiftWorks.asi` (23:44:20, md5 `28d71e56416aa86f4d20a198555be5ae`, 368,128 bytes, identical to
`build\ShiftWorks.asi`; it replaces batch 10's `6d361f925ab0e3dbf0b50c8c1c8a2a55`, kept at
`build\ShiftWorks-batch10-6d361f92.asi`). Nine host suites, **1,145 assertions**, all passing, plus a twelve-mutant pass
over every evidence rule this batch added (`build\_mut11.py`, output in `build\_mut11.out`).

**No game was running when this was deployed** (`tasklist` shows no VODKA or game process; the last log line is
`[23:18:39] LSW: manual mode off` and the `.ini` was autosaved at 23:18:41). The next session starts on batch 11 -
but only if the game is closed and started again through VODKA (`F:\VODKA\vodka-launcher.exe`). A hot swap does not
reload the module.

Runtime: VODKA `F:\VODKA\vodka-launcher.exe`, mod folder `F:\VODKA\mods`,
log `F:\VODKA\mods\ViceHook.log`, settings `F:\VODKA\mods\LeonidaShiftWorks.ini`.
Repo `F:\Leonida ShiftWorks` is not a git repo, so there is no commit to diff against.

---

## 1. The request, and what the investigation actually came back with

The batch was driven by a written ask: make LSW take priority over the game whenever a pad button is assigned to an
active LSW function - per button, never the whole controller, with steering, camera, both triggers and unrelated
buttons untouched, nothing left logically held when the mode goes off, and no code injected into the game. The
sharpest line in it, quoted from the driver's friend, was the one worth taking seriously: *"Reading a controller
button and consuming it are two different things. The fix needs to prevent GTA 6 from receiving the conflicting
button, not just detect it."* That is correct, and it is exactly the thing the previous eight batches could not do.

So the ask was investigated before anything was written, and the honest answers are:

1. **There is no XInput or DirectInput read anywhere in the path.** LSW asks ViceHook for the pad (`getPadState`),
   and the layer's own header says that state is *"Never blocked."* It is a copy of what the game already took.
   Consuming a pad button at that layer does not exist as an export.
2. **`blockGameInput` is group-only**, exactly as the ask suspected it might be: the gamepad group, d-pad, A, B. It
   cannot take RB. Batch 11 was not allowed to assume otherwise, and it doesn't - the deployed log line proves the
   limit from the game itself:
   ```
   [23:11:41] LSW: of the pad buttons you bound, this layer keeps a, b, dpad_up from the game while you hold them.
                  view, x, lb, rb, l3, lt, rt stay the game's as well: no plugin of this build has been able to take
                  a single pad button beyond that group ...
   ```
   Every button the driver complained about - the clutch on RB, reverse on LB+X, the mode switch on L3, the screens on
   View - is in the second half of that sentence.
3. **The pad buttons the group does not cover are not pad buttons to the game at all.** Under a console image, the
   layer is a keyboard-and-mouse bridge: `F:\Gta VI\GTA VI\bindings.ini` maps each button to keys - `RB = Q, Mouse5`,
   `A = Shift, Enter`, `RT = Mouse1`, `Menu = Esc`, `LookUp = I`. That is why a controller drives the game at all, and
   it means the conflicting input the game receives is a **key**. A key is something a plugin can keep one at a time:
   ViceHook's newer `blockGameKey(int vk)` takes a single virtual key. It resolves to `nullptr` on the deployed 0.3.3
   (checked at load in `src/lsw_plugin.cpp:85`, and reported as `canBlockKey() == false`), so it is used when present
   and never claimed when not.
4. **No injection, no patching of anything input-related, no anti-cheat surface touched.** The whole mechanism is
   "ask the layer, by its own documented export, to not deliver one key for the frames LSW is holding that button."

The consequence that shaped the design: which pad bit becomes which key is the layer's business, written in a file
LSW must not read (a wrong guess there takes the handbrake - `A` is also the game's handbrake, and the `kDriven[]`
list in `src/lsw_loop.cpp` is precisely the keys a car is driven with). So the pairs are **learned by watching the
game's own keyboard state**, and only under strict evidence rules.

## 2. The change

- **`input::Synth`** (`src/lsw_input.h`, `src/lsw_input.cpp`) - a small observer that turns "I am holding RB" into
  "the key the layer is about to send is `q`, and the game may not have it this frame". Rules, each one there because
  a specific failure would otherwise be possible:
  - a press opens a `kWindowMs = 160` ms window only when it is **one claimed button, alone, with the keyboard quiet
    when it arrived** - a press inside a chord, a press while W is already down, or a press made while steering or
    squeezing a trigger proves nothing;
  - a key is believed after **two agreeing presses** (`kNeedAgree = 2`), not one;
  - a press that brings **more keys than one press can explain** (`> kMaxKeys = 4`) is thrown away rather than guessed
    at - a handful of keys at once has no single owner;
  - a key that turns up with its **button released** is handed back after `kLeakLimit = 3` contradictions;
  - a button that has produced **no key across two clean presses** is marked barren and named out loud as unreachable
    - one empty press is a gap in what is known, not a verdict;
  - keys in the pad's own virtual-key range (0xC3-0xD7) never count as a synthesis - that is the layer's own plumbing,
    not the game receiving a key;
  - learning is gated on `In::learn` (interception on and manual mode on), so an unpressed-in-passing button never
    accumulates a belief.
- **`bridge`-free, `loop`-side ask** (`src/lsw_loop.cpp:479-510`): the claimed keys are handed to the layer every
  frame - one `blockGameKey` per key where the export exists, and where it does not (0.3.3) a **single frame's whole
  keyboard blank**, asked for only when a proved key is actually in hand and no key the car is driven with is.
- **The relief is frame-scoped.** `drivingKeys(in.keys, proved, nProved)` ignores only the keys this frame's answer
  handed over (`Synth::Out.key[]`), *not* every learned pair. This was a real bug caught by a pre-existing assertion
  (`tests/test_loop.cpp:1120`): with the wider reading, a driver pressing W on the keyboard blanked their own
  keyboard, because a pad button happened to have been proved to send W. The relief now lasts exactly as long as the
  press does - the same key with its button up is a foot on a pedal again and gets its veto back. `Synth::holdsKey`
  existed only to support the wider reading, so it is gone.
- **Nothing is left held.** Every ask is frame-scoped: a frame that does not make one lapses by construction. Manual
  mode off, screens open, a stale pad, unload - the path is the same one that releases the gearbox, and `Loop` still
  owns it alone.
- **Remembered across sessions** - `[padkeys]` in `F:\VODKA\mods\LeonidaShiftWorks.ini`, written by
  `cfg::writePadKeys` (`src/lsw_cfg.cpp:499`) and read back by `cfg::readPadKeys` (`:480`), stamped with the running
  build's PE timestamp (`bridge::info().peTimestamp`). A different layer build invalidates the whole table rather than
  trusting stale pairs.
- **Said out loud**: three buckets on the self-check screen (`src/lsw_ui.cpp:846-870`) - *your buttons, kept from the
  game* / *kept as their key* / *still the game's* - and one log line at manual-mode-on
  (`src/lsw_loop.cpp`, the `of the pad buttons you bound` sentence) that now distinguishes all three, plus the
  per-button learn/leak/barren notes.

## 3. Coverage

| rule | proven by | mutant |
| --- | --- | --- |
| two agreeing presses make a pair, one does not | `test_input` (`one press is a hint, not a pair`), `test_loop` | K1 killed, 3 checks |
| a lone claimed press is the only thing that opens a window | `test_input` (`stacked`: rb held, then rb+X), `test_input` chord cases | K2 killed, 1 check |
| a keyboard that was already busy is no witness | `test_input` (`a keyboard that was not quiet before the press is no witness`), `test_input` steering/trigger cases | K3, K11 killed |
| a key that arrives with its button released is given back | `test_input` (`the key arriving on its own is the contradiction that gives it back`) | K4 killed, 2 checks |
| one empty press is a gap, not a verdict | `test_input` (one-press vs two-press barren pair) | K5 killed, 1 check |
| more keys than one press can explain are discarded | `test_input` (`a handful of keys at once is thrown away rather than guessed at`) | K6 killed, 1 check |
| pad virtual keys are not evidence of a synthesis | `test_input` (`a key in the pad's own range does not count`) | K7 killed, 1 check |
| the blank covers the button's own key and no other foot | `test_loop` (the new relief block, `run(2)` under a proved `y`+W), `test_loop:1120` | K8 killed, 1 check |
| the relief dies with the press | `test_loop` (`and letting go hands the keyboard straight back`) | K8b killed, 2 checks |
| a button LSW is not claiming keeps its key | `test_loop` (mode off / screens open), `test_input` (`crowded`) | K8c killed, 1 check |
| with the per-key export, only that key is taken | `test_loop` (`with the per-key export, only the button's own key is taken`), `test_plugin`-side `canBlockKey` | K9 killed, 1 check |
| pairs survive a restart, but not a layer change | `test_cfg` (`[padkeys]` stamp / junk / round-trip) | - (no mutant; the stamp comparison is asserted directly) |

`tests/test_input.cpp`'s `crowded` case was rewritten rather than relaxed: it used to release the window early and
assert a state the K3 mutant could not reach, which is why K3 survived the first recorded pass. It now keeps W down
across two full press cycles and asserts the button is *not* called barren and nothing is leaked.

## 4. What to look for in game

Start the game through VODKA (it must be a fresh start - close it first), get in a car, switch manual mode on, then
press each bound button at least twice while driving normally. In `F:\VODKA\mods\ViceHook.log`:

- `LSW: rb reaches the game as the key q: LSW takes it while you hold rb and gives it back when you let go` - the pair
  was proved. Expect one per bound button, roughly the second press.
- `LSW: q turns up with rb released: LSW gives the key q back to the game` - a contradiction was counted; if it repeats,
  the pairing was wrong and LSW stops taking it. That is the safe direction.
- `LSW: no key follows x: the layer sends it to the game as a pad action or a mouse button, which this build cannot
  take` - an honest limit, named, not a silent failure.
- the manual-mode line, which should now read `... keeps a, b, dpad_up from the game as its own group, and rb, x, l3
  by taking the key the layer sends in their place while you hold them. ... stay the game's ...` If the middle group
  stays empty, the buttons never got two clean presses.
- in `F:\VODKA\mods\LeonidaShiftWorks.ini`, a new `[padkeys]` section with `build = ...` and one line per button; it
  should still be there (and prove instantly) after a restart.
- the driver-side check: hold RB and shift with B/X - the game's own menu should no longer come up on the buttons
  that are proved, and releasing everything should leave no key stuck.

## 5. Still open

1. **On the deployed 0.3.3 the fallback is per-frame, not per-key.** The blank is asked for only on a frame where a
   proved key is in hand and no driving key is down, so a chord made while accelerating declines the takeover and the
   game's action can fire. Getting `blockGameKey` (ViceHook >= 0.7.0) is the one change that removes the tradeoff
   entirely; the code path is already written and host-proven (K9).
2. **A barren button is only barren for this build.** `RT = Mouse1` in `bindings.ini` means the throttle arrives as a
   mouse button this plugin cannot take - deliberately excluded from every ask, and now listed as such.
3. **The sticky gearbox verdict is still batch 10's open item** (task: the driver's next gear press should re-arm the
   four-question ladder instead of the mode switch). Batch 11 does not touch it.
4. **`asked 2, in 1 wanting 2`** on three of four vehicles, **downshifts**, **discovery latency / `0 candidates`**, the
   **sixth `DISABLE_CONTROL_ACTION`** for the clutch, `F_ENGAGED`, the drive-state-4/RVA proofs being 1.0.2.1-only,
   `CBikeGearbox`, the stray `ratio_6 = 0.75` in `[vehicle_3212211729]`, the optional GPL-3.0 `LICENSE`, and
   `docs/testing.md` items 16-22 remaining undriven by a human - all unchanged from batch 10.
5. **Batch 10's runtime evidence has not been collected yet**: no session has run with the `limiter X, the game's own
   Y` heartbeat or the per-episode `clutch pressed N / lifted M` counters. The 23:11-23:18 ride above is batch-10
   output and shows the input complaint (`rb, lb, l3 ... stay the game's`) rather than the transmission question.

# Handoff — the pedal goes home to LB (batch 12)

Written 2026-12-17, straight after batch 11. Code-complete, test-green, deployed to
`F:\VODKA\mods\ShiftWorks.asi` (00:03:47, md5 `490327433b766e0337865d37156b8836`, 368,640 bytes, identical to
`build\ShiftWorks.asi`; it replaces batch 11's `28d71e56416aa86f4d20a198555be5ae`, kept at
`build\ShiftWorks-batch11-28d71e56.asi`). Nine host suites, **1,154 assertions**, all passing, plus a seven-mutant
pass over every rule this batch moved (`build\_mut12.py`, record in `build\_mut12.out`: "7 mutants, all caught").

**No game was running when this was deployed** (`tasklist` shows no VODKA or game process). The next session starts
on batch 12 - but only if the game is closed and started again through VODKA
(`F:\VODKA\vodka-launcher.exe`). A hot swap does not reload the module.

Runtime: VODKA `F:\VODKA\vodka-launcher.exe`, mod folder `F:\VODKA\mods`,
log `F:\VODKA\mods\ViceHook.log`, settings `F:\VODKA\mods\LeonidaShiftWorks.ini`.
Repo `F:\Leonida ShiftWorks` is not a git repo, so there is no commit to diff against.

---

## 1. The request

> "if you fix it change the keybind from rb for clutch back to LB"

Conditional, and the condition matters: the pedal was moved to RB in batch 8 because a held LB opened game windows,
and the ask was never "put it back whenever" - it was "put it back once holding a bound button stops reaching the
game". Batch 11 built that lever (§1's individual suppression, done as per-button key takeover on a build whose pad
blocking is one group). So the condition is met as far as this layer allows, and the pedal moves.

Layout 4, then:

| function | layout 1 (batches 1-7) | layout 3 (batch 8) | **layout 4 (this batch)** |
| --- | --- | --- | --- |
| clutch | LB | RB | **LB** |
| reverse | X + RB | X + LB | **X + RB** |
| menu page up/down | LB + d-pad | LB + d-pad | **RB + d-pad** |
| manual mode | L3 | L3 | L3 |
| upshift / downshift | B / Y | B / Y | B / Y |
| neutral / clutch dump | X / RS | X / RS | X / RS |

## 2. What the investigation turned up

`F:\Gta VI\GTA VI\bindings.ini` - the layer's own pad→keyboard/mouse bridge, read in full this batch - is the reason
the pedal was ever moved and the reason it can come back:

- **`LB = Tab`**. That is the whole menu problem: the pedal shoulder is not a pad action to the game, it is the Tab
  key, and Tab is a window key. LSW reading the button changes nothing about that - the game still gets Tab.
- **`RB = Q, Mouse5`** - the batch-8 pedal was never safe either, it just opened something less visible.
- **`MoveUp/Down/Left/Right = W/S/A/D`, `KeyboardDriving = 1`** - the layer drives the game's steering *off the
  keyboard*. A left stick pushed forward is a `W` in the game's hand, which is why the keyboard blank is
  frame-scoped rather than always-on (batch 11's K8b rule).
- **`RT = Mouse1`, `LT = Mouse2`, `A = Shift, Enter`, `B = R, Backspace`, `X = Space, X`, `Y = F`, `LS = Ctrl`,
  `RS = C, Mouse3`, `Menu = Esc`, `View = V`, `DpadRight = E, Right`, `LookUp/Down/Left/Right = I/K/J/L`** - a
  shoulder's key is never only a key; half of them are mouse buttons, which no key-level API can take back.
- **`Sprint = none`** proves the file accepts a binding that hands the game nothing, and the header says
  *"Edit while the game is closed, or live via F10 -> Controls."* So `LB = none` is a supported, one-line, no-code
  answer for a driver who wants the button off the game entirely while LSW still reads it.

LSW still never parses this file. It learns the pairs by watching presses, and the layout table above is the only
place the defaults live.

## 3. The changes

- **`src/lsw_input.cpp`** - `Map::loadDefaults()` puts `Fn::kClutch` on `kPadLB` and `Fn::kReverse` on
  `X + kPadRB`. `legacyPadChords()` grew the layout-3 chords (clutch RB, reverse `X + LB`) so an untouched file from
  the batch-8/11 generation is recognised as a default the driver never moved, and re-seeded; layout-1 and layout-2
  entries stay registered.
- **`src/lsw_cfg.h`** - `kPadLayout` 3 → 4, with the comment naming the whole chain (the takeover, then the pedal
  home, then reverse and a screen change onto the other shoulder).
- **`src/lsw_loop.cpp`** - menu paging moved to the **right** shoulder, both directions. It cannot stay on the
  pedal's: a page turn that pulls the clutch in would be a menu that shifts the car.
- **`src/lsw_input.cpp`** - the barren note now says what the last ride proved about the layer
  ("`as a pad action, a mouse button, or not at all, so there is no key for LSW to take`").
- **`src/lsw_ui.cpp`** - the "still the game's" hint widened to mouse buttons and to a button the game is handed
  nothing for; the `rb+b for reverse` comment is now `x+rb`.
- **README.md / LIMITATIONS.md / docs/testing.md** - default controls, the §5 and §9 limitation bullets, and drive
  items 3, 11, 18, 22 all rewritten for the new layout, including the honest case where the takeover cannot reach.

## 4. Coverage

| rule | proven by | mutant |
| --- | --- | --- |
| the shipped pedal is LB | `test_input` (`LB is the clutch, held`), `test_ui` (clutch row reads `lb`) | M1 killed |
| shipped reverse rides the *other* shoulder | `test_input` (`RB with X is reverse`), `test_cfg` defaults | M2 killed |
| a layout-3 file upgrades instead of keeping a stale default | `test_cfg` (middle block: `clutch.pad = rb` + `pad_layout = 3` → `lb`) | M3, M4 killed |
| the file is stamped with the layout it was written against | `test_cfg` (`pad_layout` in the saved text) | M5 killed |
| a file already stamped 4 is never re-seeded | `test_cfg` (`pad_layout = 4` with `clutch.pad = rb` keeps `rb`) | M6 killed |
| paging lives on RB and the pedal shoulder turns no page | `test_loop` (the new paging block, both directions, plus `not even with the pedal to the floor`) | M7 killed, 2 checks |
| nothing else about the takeover moved | batch 11's K1-K11 pass still stands | - |

## 5. What batch 11 actually did in the field (the 23:51-23:54 ride)

This is the part worth reading before deciding batch 12 "works". Batch 11 was deployed at 23:44 and driven once. The
log and the ini say:

- **zero pairs got proved.** `[padkeys]` was written with `build = 1794606036` and every button empty.
- Two buttons were called barren: `no key follows rb` (23:53:09) and `no key follows x` (23:53:19) - two presses each
  with nothing else in hand and no key turning up in the window.
- The mode line reads `this layer keeps a, b, dpad_up from the game as its own group, and none by taking the key the
  layer sends in their place` - the group path works, the key path caught nothing.
- `the keyboard reaches it (first key 0x41)` - a physical key *is* visible to LSW. So the read is not blind; either
  the layer did not hand the game a key in those windows (`RB = Q, Mouse5` may well be a menu-context key), or the
  layer's synthesized keys never appear in the state LSW reads.
- A window needs a lot to line up, which the ride did not supply: one button down and nothing else, sticks
  centered, both triggers still, the keyboard quiet the frame before. `clutch pressed 0 / lifted 0` over 7,235
  updates says the pedal was never touched while driving.
- The old complaints are still live and unexplained: `this is my gearbox: ... 46.0 s after getting in, 0 candidates`,
  `holding the box - asked for 0, allowed 0..0` for the whole ride, `limiter 5, rpm 13630 (redline 13750)` - a car
  pinned in neutral at eleven and a half thousand revs.

So the takeover is *proved in the harness and unproved on the layer*. Batch 12 does not change any of its rules; it
changes which button the driver is holding when those rules get their next chance.

## 6. What to look for in game

Close the game, start it through VODKA, get in a car, switch manual mode on with **L3**. Then:

1. `LSW: clutch ... LB` - the bindings screen, first row, should read `lb`. The ini is currently stamped
   `pad_layout = 3` with `clutch.pad = rb`, and it re-seeds itself on load; if it still reads `rb` after a start, the
   upgrade did not run.
2. Park, engine on, sticks back, feet off the triggers, and **press LB twice by itself**. Then look for
   `LSW: lb reaches the game as the key tab: LSW takes it while you hold lb and gives it back when you let go`.
   That line is the whole question from §5: prove it and the takeover is real on this layer; get
   `no key follows lb` instead and synthesized keys are invisible to LSW, which means no version of this plugin can
   take the pedal's game input back on 0.3.3.
3. The manual-mode line should name LB in the middle group: `... and none by taking the key the layer sends in their
   place while you hold them` becomes `... and lb by taking the key ...`.
4. Drive it: hold **LB** to shift with **B/Y**. The game's window/tab behaviour should stay away while the pedal is
   held, and letting go should leave nothing stuck - Tab working normally again afterwards.
5. **RB + d-pad left/right** now turns menu pages; LB + d-pad must not. If a page turn ever feels like a shift, that
   is this rule broken and the log will show it.
6. If step 2 gives `no key follows lb` and the menus still come up on a held pedal, the fix is outside this mod and
   is one line: with the game closed, edit `F:\Gta VI\GTA VI\bindings.ini`, change `LB = Tab` to `LB = none`. LSW
   keeps reading the button through the pad state; the game stops being handed the key at all.

## 7. Still open

1. **Whether a layer-synthesized key is visible to `isKeyDown` on 0.3.3** - §5's question, and step 2 above is the
   experiment that answers it. Until then the LB pedal inherits the batch-8 problem it was moved away from.
2. **Per-frame vs per-key on 0.3.3.** `blockGameKey` resolves to null here; the blank is all-or-nothing per frame and
   is declined whenever a driving key is in hand - which, with `KeyboardDriving = 1`, is most frames under power on
   the stick. ViceHook 0.7.0+ makes the same ask per key.
3. **Batch 10/11 engine evidence is still uncollected** (task #34): the revs in §5 are the second ride in a row with
   numbers that a four-stroke should not make, and `allowed 0..0` for 7,000+ updates looks like the neutral pin
   holding a car still. The crank-model suspicion from batch 10 stands.
4. **Task #33** - a gearbox given up on should be retried on the driver's next gear press; `0 candidates, 8188
   sightings` says discovery is still the weak link.
5. **The sixteenth drive item** - testing.md items 16-22 have never been driven by a human, and the pedal question in
   item 22 now has two branches depending on §5.
6. Older and unchanged: the sixth `DISABLE_CONTROL_ACTION` for the clutch, the `asked 2, in 1 wanting 2` fault,
   downshifts unproven in game, `F_ENGAGED` never written, drive-state proofs limited to 1.0.2.1, `CBikeGearbox`,
   the stray `ratio_6 = 0.75` in `[vehicle_3212211729]`, and the optional GPL-3.0 LICENSE.
